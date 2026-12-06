package com.nfsu2.androidevolved;

import android.annotation.SuppressLint;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import java.util.UUID;

/**
 * GameSir's own channel to the X3 Pro: Bluetooth LE, even while the pad is plugged in by USB. The GameHub
 * app knows the X3 Pro only by its Bluetooth name (no USB id of it is in the app) and writes its commands
 * to characteristic 0x865F of service 0x8650 (write with response); 0x8655 notifies the replies. The
 * vibration command is the nine bytes 04 leftGrip 01 rightGrip 01 leftTrigger 01 rightTrigger 01
 * (0..255), resent while it runs; all zeros stops.
 */
@SuppressLint("MissingPermission")
final class GameSirBle {
    private static final UUID SERVICE=uuid(0x8650),COMMAND=uuid(0x865f),NOTIFY=uuid(0x8655),CCCD=uuid(0x2902);
    private static final long SCAN_MS=15000;
    private final Context context;
    private final Handler main=new Handler(Looper.getMainLooper());
    private BluetoothGatt gatt;
    private BluetoothGattCharacteristic command;
    private volatile boolean ready,busy,running;
    private byte[] pending;
    private ScanCallback scan;
    private final Runnable onReady;
    private int written,failed,notified;

    GameSirBle(Context context,Runnable onReady){this.context=context.getApplicationContext();this.onReady=onReady;}

    private static UUID uuid(int s){return UUID.fromString(String.format("%08x-0000-1000-8000-00805f9b34fb",s));}
    /** The pad's own name; "GameSir-X3 OTA" is its firmware-update module, which has no command service. */
    static boolean isX3(String name){return name!=null&&(name.equalsIgnoreCase("GameSir-X3 Pro")||name.equalsIgnoreCase("X3PRO")||name.startsWith("X3Pro"));}
    private final java.util.HashSet<String> seen=new java.util.HashSet<>();

    boolean ready(){return ready;}

    boolean permitted(){
        if(Build.VERSION.SDK_INT<31)return true;
        return context.checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT)==PackageManager.PERMISSION_GRANTED
            &&context.checkSelfPermission(android.Manifest.permission.BLUETOOTH_SCAN)==PackageManager.PERMISSION_GRANTED;
    }

    /** Looks for the pad among the bonded and connected devices, then by a short scan. */
    void start(){
        if(running)return;
        BluetoothManager bm=(BluetoothManager)context.getSystemService(Context.BLUETOOTH_SERVICE);
        BluetoothAdapter adapter=bm==null?null:bm.getAdapter();
        if(adapter==null){Log.i("NFS","GameSir BLE: no Bluetooth");return;}
        if(!permitted()){Log.i("NFS","GameSir BLE: no Bluetooth permission");return;}
        if(!adapter.isEnabled()){Log.i("NFS","GameSir BLE: Bluetooth is off");return;}
        running=true;
        for(BluetoothDevice d:bm.getConnectedDevices(BluetoothProfile.GATT))if(isX3(d.getName())){connect(d,"connected");return;}
        for(BluetoothDevice d:adapter.getBondedDevices())if(isX3(d.getName())){connect(d,"bonded");return;}
        if(adapter.getBluetoothLeScanner()==null){running=false;return;}
        scan=new ScanCallback(){
            @Override public void onScanResult(int type,ScanResult r){
                String name=r.getScanRecord()!=null&&r.getScanRecord().getDeviceName()!=null?r.getScanRecord().getDeviceName():r.getDevice().getName();
                if(name!=null&&seen.add(name+" "+r.getDevice().getAddress()))Log.i("NFS","GameSir BLE seen: "+name+" rssi "+r.getRssi()+" "+r.getScanRecord().getServiceUuids());
                if(!isX3(name)||scan==null)return;
                stopScan(adapter);connect(r.getDevice(),"scan "+name+" rssi "+r.getRssi());
            }
            @Override public void onScanFailed(int code){Log.w("NFS","GameSir BLE scan failed "+code);running=false;}
        };
        Log.i("NFS","GameSir BLE: scanning");
        adapter.getBluetoothLeScanner().startScan(null,new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),scan);
        main.postDelayed(()->{if(scan!=null){stopScan(adapter);running=false;Log.i("NFS","GameSir BLE: pad not found");}},SCAN_MS);
    }
    private void stopScan(BluetoothAdapter adapter){
        ScanCallback s=scan;scan=null;
        if(s!=null&&adapter.getBluetoothLeScanner()!=null)try{adapter.getBluetoothLeScanner().stopScan(s);}catch(RuntimeException ignored){}
    }

    private void connect(BluetoothDevice d,String how){
        Log.i("NFS","GameSir BLE: connecting ("+how+")");
        gatt=d.connectGatt(context,false,callback,BluetoothDevice.TRANSPORT_LE);
    }

    void stop(){
        running=false;ready=false;command=null;pending=null;busy=false;
        BluetoothAdapter adapter=BluetoothAdapter.getDefaultAdapter();
        if(adapter!=null)stopScan(adapter);
        BluetoothGatt g=gatt;gatt=null;
        if(g!=null){try{g.disconnect();g.close();}catch(RuntimeException ignored){}}
    }

    /** Queues a command; while one write is in flight only the newest waits. */
    synchronized void send(byte[] packet){
        if(!ready)return;
        if(busy){pending=packet;return;}
        write(packet);
    }
    private synchronized void write(byte[] packet){
        BluetoothGatt g=gatt;BluetoothGattCharacteristic c=command;
        if(g==null||c==null)return;
        boolean ok;
        if(Build.VERSION.SDK_INT>=33)ok=g.writeCharacteristic(c,packet,BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT)==0;
        else{c.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);c.setValue(packet);ok=g.writeCharacteristic(c);}
        busy=ok;
        if(!ok&&failed++<5)Log.w("NFS","GameSir BLE write refused");
    }

    static byte[] rumble(int l,int r){
        if(l==0&&r==0)return new byte[]{0x04,0,0,0,0,0,0,0,0};
        return new byte[]{0x04,(byte)l,0x01,(byte)r,0x01,0,0x01,0,0x01};
    }

    private final BluetoothGattCallback callback=new BluetoothGattCallback(){
        @Override public void onConnectionStateChange(BluetoothGatt g,int status,int state){
            Log.i("NFS","GameSir BLE: state "+state+" status "+status);
            if(state==BluetoothProfile.STATE_CONNECTED)g.discoverServices();
            else if(state==BluetoothProfile.STATE_DISCONNECTED){ready=false;busy=false;g.close();if(gatt==g)gatt=null;running=false;}
        }
        @Override public void onServicesDiscovered(BluetoothGatt g,int status){
            BluetoothGattService s=g.getService(SERVICE);
            StringBuilder all=new StringBuilder();
            for(BluetoothGattService x:g.getServices())all.append(' ').append(x.getUuid().toString(),4,8);
            Log.i("NFS","GameSir BLE: services"+all+(s==null?" (no 8650)":""));
            if(s==null)return;
            command=s.getCharacteristic(COMMAND);
            BluetoothGattCharacteristic n=s.getCharacteristic(NOTIFY);
            if(n!=null){
                g.setCharacteristicNotification(n,true);
                BluetoothGattDescriptor d=n.getDescriptor(CCCD);
                if(d!=null){
                    if(Build.VERSION.SDK_INT>=33)g.writeDescriptor(d,BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                    else{d.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);g.writeDescriptor(d);}
                    return;   // ready after the descriptor write
                }
            }
            becomeReady();
        }
        @Override public void onDescriptorWrite(BluetoothGatt g,BluetoothGattDescriptor d,int status){becomeReady();}
        @Override public void onCharacteristicWrite(BluetoothGatt g,BluetoothGattCharacteristic c,int status){
            byte[] next;
            synchronized(GameSirBle.this){
                busy=false;written++;
                if(status!=0&&failed++<5)Log.w("NFS","GameSir BLE write status "+status);
                next=pending;pending=null;
            }
            if(next!=null)write(next);
        }
        @Override public void onCharacteristicChanged(BluetoothGatt g,BluetoothGattCharacteristic c,byte[] v){
            // The pad streams encrypted reports here; only the first few are logged.
            if(notified++>=4)return;
            StringBuilder hex=new StringBuilder();
            for(int i=0;i<Math.min(v.length,16);i++)hex.append(String.format(" %02x",v[i]&255));
            Log.i("NFS","GameSir BLE notify"+hex);
        }
    };
    private void becomeReady(){
        if(ready)return;
        ready=command!=null;
        Log.i("NFS","GameSir BLE: "+(ready?"ready":"no command characteristic"));
        if(ready&&onReady!=null)main.post(onReady);
    }
}
