package com.nfsu2.androidevolved;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.os.Build;

/**
 * A pad on USB read and driven by the app itself, for what Android cannot do with it: phone kernels build
 * xpad without force feedback (no motors at all for an Xbox pad), and no Android API reaches the Xbox
 * trigger motors or the DualSense adaptive triggers. With the player's USB permission the app takes the
 * pad's interface from the kernel, reads its input reports (to the game through nativeUsbPad, the same path
 * as an Android pad) and writes its output reports. Subclasses know one protocol.
 */
abstract class UsbPad {
    private final String permission;
    protected final Context context;
    private final UsbManager manager;
    private final Runnable changed;
    private UsbDevice device;
    private UsbDeviceConnection connection;
    private UsbInterface intf;
    private UsbEndpoint in,out;
    private Thread reader;
    private volatile boolean active,running;
    private boolean asked,registered,pending;
    private long refusedAt;
    protected final java.util.concurrent.ExecutorService writer=java.util.concurrent.Executors.newSingleThreadExecutor();

    /** buttons: GamepadInput::Button bits; axes: left x, y, right x, y (-1..1, y down), L2, R2 (0..1). */
    protected static native void nativeUsbPad(int buttons,float[] axes);

    /** changed: runs on the main thread when the pad comes or goes (GameActivity.updateGamepads). */
    UsbPad(Context context,Runnable changed){
        this.context=context;this.changed=changed;
        permission="com.nfsu2.androidevolved.USB_PAD."+getClass().getSimpleName();
        manager=(UsbManager)context.getSystemService(Context.USB_SERVICE);
    }
    boolean active(){return active;}
    protected UsbDeviceConnection connection(){return connection;}
    protected UsbDevice device(){return device;}

    /** The interface this protocol talks to on the device, or null when it is not such a pad. */
    protected abstract UsbInterface match(UsbDevice candidate);
    /** Right after the interface is claimed (power-on packets and the like). */
    protected void opened(){}
    /** Before the connection is let go (other interfaces the subclass took, native users of its descriptor). */
    protected void closing(){}
    /** One input report of n bytes. */
    protected abstract void report(byte[] b,int n);
    /** The output report that stops every motor and effect, sent before letting go. */
    protected abstract byte[] quiet();
    protected abstract String kind();

    /** Gets Rumble's steady mix for pads Android reads (left, right handle) instead of the game's levels. */
    boolean steadyMix(){return false;}
    /** Whether its input reaches the game through nativeUsbPad (not for a pad Android still reads). */
    protected boolean feedsGame(){return true;}
    /** Handle motors (left heavy, right light) and the Xbox trigger motors, 0..255. */
    void motors(int left,int right,int leftTrigger,int rightTrigger){}
    boolean hasTriggerMotors(){return false;}
    boolean hasAdaptiveTriggers(){return false;}
    /** DualSense trigger effects (11 bytes each, see DualSenseUsb), null: off. */
    void triggers(byte[] l2,byte[] r2){}
    /** Light bar colour 0xRRGGBB (DualSense). */
    void light(int rgb){}
    /** Haptic actuators fed with waveforms (DualSense audio), instead of motor levels. */
    boolean hasHaptics(){return false;}
    /** gain 0..1, the game's strong and weak force feedback 0..1, whether the player drives. */
    void haptics(float gain,float strong,float weak,boolean driving){}
    /** How far L2 is pressed, 0..1, from the last input report. */
    float brakePressed(){return 0;}

    private final BroadcastReceiver receiver=new BroadcastReceiver(){
        @Override public void onReceive(Context c,Intent intent){
            UsbDevice which=intent.getParcelableExtra(UsbManager.EXTRA_DEVICE);
            String action=intent.getAction();
            if(UsbManager.ACTION_USB_DEVICE_DETACHED.equals(action)){
                if(which!=null&&device!=null&&which.getDeviceId()==device.getDeviceId())close();
                asked=pending=false;refusedAt=0;return;
            }
            if(UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(action)){asked=false;if(resumed)start();return;}
            if(permission.equals(action)&&which!=null){
                boolean granted=intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED,false);
                android.util.Log.i("NFS",kind()+" USB permission "+(granted?"granted":"refused")+" for "+which.getProductName());
                pending=false;
                if(granted)open(which);else refusedAt=android.os.SystemClock.uptimeMillis();
                if(!resumed&&!active)unregister();
            }
        }
    };

    /** Looks for the pad on USB and asks once per plug-in; from onResume. */
    void start(){
        if(manager==null)return;
        if(!registered){
            IntentFilter filter=new IntentFilter(permission);
            filter.addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED);filter.addAction(UsbManager.ACTION_USB_DEVICE_DETACHED);
            if(Build.VERSION.SDK_INT>=33)context.registerReceiver(receiver,filter,Context.RECEIVER_NOT_EXPORTED);
            else context.registerReceiver(receiver,filter);
            registered=true;
        }
        resumed=true;
        if(active)return;
        // A refused (or touched-away: an outside tap cancels Android's dialog) request is asked again when the
        // player comes back to the game later, not on the resume the dialog itself caused.
        if(asked&&!pending&&refusedAt>0&&android.os.SystemClock.uptimeMillis()-refusedAt>3000){asked=false;refusedAt=0;}
        for(UsbDevice candidate:manager.getDeviceList().values()){
            if(match(candidate)==null)continue;
            if(manager.hasPermission(candidate)){open(candidate);return;}
            if(asked)return;
            asked=true;pending=true;refusedAt=0;
            Intent intent=new Intent(permission).setPackage(context.getPackageName());
            int flags=Build.VERSION.SDK_INT>=31?PendingIntent.FLAG_MUTABLE:0;
            manager.requestPermission(candidate,PendingIntent.getBroadcast(context,permission.hashCode(),intent,flags));
            android.util.Log.i("NFS",kind()+" USB pad found: "+candidate.getProductName()+", asking for permission");
            return;
        }
    }
    /** From onPause. The receiver stays while Android's permission dialog (which pauses the game) is up, or
     *  its answer would be lost. */
    void stop(){
        resumed=false;
        close();
        if(!pending)unregister();
    }
    private boolean resumed;
    private void unregister(){
        if(registered){try{context.unregisterReceiver(receiver);}catch(IllegalArgumentException ignored){}registered=false;}
    }

    private void open(UsbDevice candidate){
        if(active)return;
        UsbInterface found=match(candidate);if(found==null)return;
        UsbEndpoint input=null,output=null;
        for(int i=0;i<found.getEndpointCount();i++){
            UsbEndpoint e=found.getEndpoint(i);
            if(e.getType()!=UsbConstants.USB_ENDPOINT_XFER_INT)continue;
            if(e.getDirection()==UsbConstants.USB_DIR_IN)input=e;else output=e;
        }
        UsbDeviceConnection opened=manager.openDevice(candidate);
        if(opened==null||input==null||output==null){if(opened!=null)opened.close();android.util.Log.w("NFS",kind()+" USB pad: cannot open");return;}
        // force: the kernel driver lets go of the pad; Android stops seeing it as an input device.
        if(!opened.claimInterface(found,true)){opened.close();android.util.Log.w("NFS",kind()+" USB pad: interface busy");return;}
        device=candidate;connection=opened;intf=found;in=input;out=output;
        opened();
        running=true;active=true;
        reader=new Thread(this::read,kind()+"Usb");reader.start();
        android.util.Log.i("NFS",kind()+" USB pad opened: "+candidate.getProductName()+" (in "+in.getAddress()+", out "+out.getAddress()+")");
        new android.os.Handler(android.os.Looper.getMainLooper()).post(changed);
    }
    private void close(){
        boolean was=active;
        running=false;active=false;
        if(reader!=null){try{reader.join(300);}catch(InterruptedException ignored){}reader=null;}
        if(connection!=null){
            if(was)send(quiet());
            closing();
            synchronized(this){connection.releaseInterface(intf);connection.close();connection=null;}
        }
        reset();
        guideDown=rested=false;menuNav=swallow=0;menuState=0;
        device=null;
        if(was){if(feedsGame())nativeUsbPad(0,new float[6]);new android.os.Handler(android.os.Looper.getMainLooper()).post(changed);}
    }
    /** Forgets what was last sent, after the pad is let go. */
    protected void reset(){}

    /** Returns the bytes written, -1 on a failure. */
    protected synchronized int send(byte[] packet){
        UsbDeviceConnection c=connection;if(c==null||out==null)return -1;
        int n=c.bulkTransfer(out,packet,packet.length,100);
        ++sent;if(n!=packet.length)++failed;
        long now=System.currentTimeMillis();
        if(now-sendLogged>5000){sendLogged=now;
            android.util.Log.i("NFS",kind()+" USB output: "+sent+" reports, "+failed+" failed (last "+n+" of "+packet.length+" bytes)");}
        return n;
    }
    private int sent,failed;private long sendLogged;
    /** Sends from the writer thread, so the caller (the main thread) never waits for USB. */
    protected void post(byte[] packet){if(active)writer.execute(()->send(packet));}

    private void read(){
        byte[] buffer=new byte[64];int failures=0;
        while(running){
            UsbDeviceConnection c=connection;if(c==null)break;
            long asked=System.nanoTime();
            int n=c.bulkTransfer(in,buffer,buffer.length,200);
            // A timeout is not a failure: an Xbox pad reports only on a change, so an untouched pad stays silent
            // for as long as it lies there. Only quick failures (the pad gone, the endpoint broken) count.
            if(n<0){
                if(System.nanoTime()-asked>=150_000_000L){failures=0;continue;}
                if(++failures>50&&running){android.util.Log.w("NFS",kind()+" USB pad stopped answering");break;}
                try{Thread.sleep(5);}catch(InterruptedException e){break;}
                continue;
            }
            failures=0;
            report(buffer,n);
        }
        if(running){running=false;new android.os.Handler(android.os.Looper.getMainLooper()).post(this::close);}
    }

    // The overlay driven by a pad on USB (GameActivity polls menuState every tick, the same bits as
    // main.cpp's padMenuInput: 1 up, 2 down, 4 left, 8 right, 16 accept, 32 back, 64 the Xbox/PS button).
    // While the overlay is open the game gets a resting pad; buttons still held when it closes reach the
    // game only after they are let go (the A that closed it must not press anything in the game).
    static volatile boolean menuOpen,capturing;
    static volatile int menuState;
    private int menuNav,swallow;private boolean guideDown,rested;
    /** The pad's Xbox/PS button, from whichever report carries it. */
    /** Presses of the Xbox/PS button so far: a tap shorter than the overlay's 33 ms poll still counts. */
    static final java.util.concurrent.atomic.AtomicInteger guidePresses=new java.util.concurrent.atomic.AtomicInteger();
    protected void guide(boolean down){
        if(down&&!guideDown){guidePresses.incrementAndGet();android.util.Log.i("NFS",kind()+" USB guide button");}
        guideDown=down;menuState=menuNav|(down?64:0);
    }
    /** One input report's state (as nativeUsbPad takes it), to the game or to the overlay. */
    protected void deliver(int buttons,float[] axes){
        if(menuOpen&&!capturing){
            int nav=0;
            if((buttons&1<<12)!=0||axes[1]<-.6f)nav|=1;
            if((buttons&1<<13)!=0||axes[1]>.6f)nav|=2;
            if((buttons&1<<14)!=0||axes[0]<-.6f)nav|=4;
            if((buttons&1<<15)!=0||axes[0]>.6f)nav|=8;
            if((buttons&1)!=0)nav|=16;
            if((buttons&2)!=0)nav|=32;
            menuNav=nav;menuState=nav|(guideDown?64:0);
            if(!rested){rested=true;nativeUsbPad(0,new float[6]);}
            swallow=buttons;return;
        }
        menuNav=0;menuState=guideDown?64:0;rested=false;
        swallow&=buttons;
        nativeUsbPad(buttons&~swallow,axes);
    }

    protected static float stick(float v,float dead){
        if(Math.abs(v)<dead)return 0;
        return Math.max(-1,Math.min(1,(Math.abs(v)-dead)/(1-dead)))*Math.signum(v);
    }
    protected static int percent(int level){return Math.max(0,Math.min(100,Math.round(level*100/255f)));}
}
