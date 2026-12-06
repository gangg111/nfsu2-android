package com.nfsu2.androidevolved;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

/** Diagnostics without the game: connects to the X3 Pro over Bluetooth LE and plays a short vibration
 *  pattern (both grips, left only, right only). Started by adb: am start -n <package>/.GameSirProbeActivity */
public final class GameSirProbeActivity extends Activity {
    private final Handler h=new Handler(Looper.getMainLooper());
    private GameSirBle ble;
    private int step;

    @Override protected void onCreate(Bundle b){
        super.onCreate(b);
        android.hardware.usb.UsbManager um=(android.hardware.usb.UsbManager)getSystemService(USB_SERVICE);
        for(android.hardware.usb.UsbDevice d:um.getDeviceList().values()){
            Log.i("NFS","GameSir probe USB "+Integer.toHexString(d.getVendorId())+":"+Integer.toHexString(d.getProductId())+" "+d.getProductName()+" interfaces "+d.getInterfaceCount());
            for(int i=0;i<d.getInterfaceCount();i++){
                android.hardware.usb.UsbInterface f=d.getInterface(i);
                StringBuilder e=new StringBuilder();
                for(int k=0;k<f.getEndpointCount();k++){android.hardware.usb.UsbEndpoint p=f.getEndpoint(k);e.append(String.format(" %02x/t%d/%d",p.getAddress(),p.getType(),p.getMaxPacketSize()));}
                Log.i("NFS","GameSir probe   if"+f.getId()+" alt"+f.getAlternateSetting()+" class "+f.getInterfaceClass()+"/"+f.getInterfaceSubclass()+"/"+f.getInterfaceProtocol()+e);
            }
        }
        ble=new GameSirBle(this,this::play);
        if(!ble.permitted()&&android.os.Build.VERSION.SDK_INT>=31){
            requestPermissions(new String[]{android.Manifest.permission.BLUETOOTH_SCAN,android.Manifest.permission.BLUETOOTH_CONNECT},1);
            return;
        }
        ble.start();
    }
    @Override public void onRequestPermissionsResult(int code,String[] p,int[] r){ble.start();}

    private static final int[][] PATTERN={{200,200},{0,0},{255,0},{0,0},{0,255},{0,0}};
    private void play(){
        if(step>=PATTERN.length*10){Log.i("NFS","GameSir probe: done");ble.stop();finish();return;}
        int[] p=PATTERN[step/10];
        if(step%10==0)Log.i("NFS","GameSir probe: "+p[0]+"/"+p[1]);
        ble.send(GameSirBle.rumble(p[0],p[1]));
        step++;
        h.postDelayed(this::play,150);
    }
    @Override protected void onDestroy(){h.removeCallbacksAndMessages(null);if(ble!=null)ble.stop();super.onDestroy();}
}
