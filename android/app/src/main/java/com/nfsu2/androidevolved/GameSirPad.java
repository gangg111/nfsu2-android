package com.nfsu2.androidevolved;

import android.app.Activity;
import android.content.Context;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbInterface;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;

/**
 * The GameSir X3 Pro's motors. Android reads the pad (USB HID, vendor 0x3537) but gives it no vibrator, and
 * its USB interfaces ignore motor commands: the motors answer only GameSir's Bluetooth LE channel, which the
 * pad keeps up while it is plugged in (see GameSirBle). Nothing is taken from Android's USB side, so no USB
 * permission is asked; the player grants Bluetooth "nearby devices" once.
 */
final class GameSirPad extends UsbPad {
    private static final int VENDOR=0x3537,REFRESH=150,PERMISSION_REQUEST=7;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final Runnable changed;
    private final GameSirBle ble;
    private volatile int left,right;
    private int sentLeft=-1,sentRight=-1;
    private boolean resumed,asked,wasReady;
    private long lastLog;
    private final Runnable tick=new Runnable(){@Override public void run(){
        if(!ble.ready())return;
        // Each command runs only briefly (GameHub resends it every 200 ms), so a held level is refreshed.
        if(left>0||right>0)ble.send(GameSirBle.rumble(left,right));
        main.postDelayed(this,REFRESH);
    }};

    GameSirPad(Context context,Runnable changed){
        super(context,changed);this.changed=changed;
        ble=new GameSirBle(context,this::connected);
    }
    @Override protected String kind(){return "GameSir";}
    @Override protected UsbInterface match(UsbDevice candidate){return null;}
    @Override protected void report(byte[] b,int n){}
    @Override protected byte[] quiet(){return GameSirBle.rumble(0,0);}
    @Override boolean active(){return ble.ready();}
    @Override boolean steadyMix(){return true;}
    @Override protected boolean feedsGame(){return false;}

    /** An X3 Pro among Android's input devices. */
    private static boolean present(){
        for(int id:InputDevice.getDeviceIds()){
            InputDevice d=InputDevice.getDevice(id);
            if(d!=null&&!d.isVirtual()&&d.getVendorId()==VENDOR&&d.getName()!=null&&d.getName().contains("X3"))return true;
        }
        return false;
    }

    /** From onResume and whenever Android's pads change. */
    @Override void start(){
        resumed=true;
        if(ble.ready()||!present())return;
        if(!ble.permitted()){
            if(!asked&&Build.VERSION.SDK_INT>=31&&context instanceof Activity){
                asked=true;
                android.util.Log.i("NFS","GameSir pad found, asking for the Bluetooth permission (its motors are on Bluetooth LE)");
                ((Activity)context).requestPermissions(new String[]{android.Manifest.permission.BLUETOOTH_SCAN,android.Manifest.permission.BLUETOOTH_CONNECT},PERMISSION_REQUEST);
            }
            return;
        }
        ble.start();
    }
    /** Android's pads changed (from GameActivity.updateGamepads): connects to a pad plugged in meanwhile. */
    void devicesChanged(){if(resumed)start();}
    @Override void stop(){
        resumed=false;
        main.removeCallbacks(tick);
        if(ble.ready())ble.send(quiet());
        ble.stop();
        left=right=0;sentLeft=sentRight=-1;
        if(wasReady){wasReady=false;main.post(changed);}
    }

    private void connected(){
        if(!resumed){ble.stop();return;}
        wasReady=true;sentLeft=sentRight=-1;
        // A short buzz, so the player knows the motors answer.
        ble.send(GameSirBle.rumble(160,160));
        main.postDelayed(()->{if(ble.ready()&&left==0&&right==0)ble.send(quiet());},300);
        main.removeCallbacks(tick);main.postDelayed(tick,REFRESH);
        main.post(changed);
    }

    /** Steady handle levels, from Rumble's mix for pads Android reads; sent at once on a change. */
    @Override void motors(int l,int r,int lt,int rt){
        left=Math.max(0,Math.min(255,l));right=Math.max(0,Math.min(255,r));
        if(left==sentLeft&&right==sentRight)return;
        sentLeft=left;sentRight=right;
        ble.send(GameSirBle.rumble(left,right));
        long now=System.currentTimeMillis();
        if((left|right)!=0&&now-lastLog>2000){lastLog=now;android.util.Log.i("NFS","GameSir motors "+left+"/"+right);}
    }
}
