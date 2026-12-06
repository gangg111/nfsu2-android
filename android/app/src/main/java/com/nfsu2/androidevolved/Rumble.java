package com.nfsu2.androidevolved;

import android.content.Context;
import android.os.Build;
import android.os.CombinedVibration;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.view.InputDevice;

/**
 * The game's force feedback (knocks, road surface; GameActivity.nativeRumble gives the strong and weak
 * motor levels) on the controller's motors, the phone's vibrator or both. The game always sees a controller
 * (resting without a real one), so its force feedback comes in touch play too. A level is held as a repeating
 * waveform and replaced only when it changes by a step, so the motors are not restarted 30 times a second;
 * zero cancels (an amplitude of 0 is not a valid vibration).
 */
final class Rumble {
    static final int OFF=0,AUTO=1,CONTROLLER=2,PHONE=3,BOTH=4,MODES=5;
    private static final int STEP=16;
    private final Context context;
    private int[] pads=new int[0];
    private int[] padSent=new int[4];
    private int strong=-1,weak=-1,phone=-1;
    private long logged;
    private final java.util.HashSet<Integer> silent=new java.util.HashSet<>();

    private final UsbPad[] usb;
    // Peak power (0..1) of the handle motors and of the trigger motors (Xbox One / Series), from the options.
    private float handlePeak=1f,triggerPeak=.2f;
    void setPeaks(float handles,float triggers){
        handlePeak=Math.max(0,Math.min(1,handles));triggerPeak=Math.max(0,Math.min(1,triggers));
        strong=weak=-1;padSent=new int[]{-1,-1,-1,-1};   // the next update sends the new power
    }
    /** A pad whose motors the game can drive (the handle slider is shown for it). */
    boolean padHasMotors(){
        if(usbActive())return true;
        for(int id:pads)if(vibratorCount(id)>0)return true;
        return false;
    }
    /** A pad with motors in the triggers too, Xbox One / Series style (the trigger slider). */
    boolean padHasTriggers(){
        for(UsbPad pad:usb)if(pad.active()&&pad.hasTriggerMotors())return true;
        for(int id:pads)if(vibratorCount(id)>=4)return true;
        return false;
    }
    private static int vibratorCount(int id){
        InputDevice device=InputDevice.getDevice(id);if(device==null)return 0;
        if(Build.VERSION.SDK_INT>=31)return device.getVibratorManager().getVibratorIds().length;
        @SuppressWarnings("deprecation") boolean has=device.getVibrator().hasVibrator();
        return has?1:0;
    }
    Rumble(Context context,UsbPad... usb){this.context=context;this.usb=usb;}
    // DualSense adaptive triggers, 0 (off) .. 1.
    private float adaptive=.6f;
    void setAdaptive(float strength){adaptive=Math.max(0,Math.min(1,strength));}
    /** A pad with adaptive triggers (the DualSense on USB), for the option's slider. */
    boolean padHasAdaptiveTriggers(){for(UsbPad pad:usb)if(pad.active()&&pad.hasAdaptiveTriggers())return true;return false;}
    private boolean usbActive(){for(UsbPad pad:usb)if(pad.active())return true;return false;}

    void setPads(int[] ids){stop();pads=ids.clone();}

    /** levels: strong in bits 8..15, weak in 0..7 (0..255); strength 0..1. */
    /** car: speed m/s, gear (0 R, 1 N, 2.. first; -1 none), RPM, throttle 0..1, driven wheel slip, surface type. */
    void update(int levels,int mode,float strength,boolean drivingNow,float[] car){
        int s=quantize(((levels>>8)&255)*strength),w=quantize((levels&255)*strength);
        // Auto: the controller while one is connected, otherwise the phone (touch play).
        boolean toPad=mode==CONTROLLER||mode==BOTH||mode==AUTO&&hasPad(),toPhone=mode==PHONE||mode==BOTH||mode==AUTO&&!hasPad();
        if(!toPad){s=w=0;}
        carFeel(car);
        if(s!=strong||w!=weak){strong=s;weak=w;usbVibrate(s,w);}
        xboxMotors(toPad&&drivingNow,strength,s,w);
        // Pads Android drives (Bluetooth): the same mix, held steady (no 15 Hz pulses through its API), resent
        // only when a motor changes by a step.
        int[] mix=carMotors(toPad&&drivingNow,strength,s,w,false,true);
        for(int i=0;i<4;i++)mix[i]=mix[i]<STEP/2?0:Math.min(255,Math.round(mix[i]/(float)STEP)*STEP);
        if(!java.util.Arrays.equals(mix,padSent)){padSent=mix;for(int id:pads)padVibrate(id,mix);
            for(UsbPad pad:usb)if(pad.active()&&pad.steadyMix())pad.motors(mix[0],mix[1],mix[2],mix[3]);}
        float hapticGain=toPad?strength*handlePeak:0;
        for(UsbPad pad:usb)if(pad.active()&&pad.hasHaptics())pad.haptics(hapticGain,((levels>>8)&255)/255f*strength,(levels&255)/255f*strength,drivingNow);
        adaptiveTriggers(drivingNow,(levels>>8)&255,levels&255,car);
        // A phone's single motor: knocks at full weight, road texture lighter.
        int p=toPhone?quantize(Math.max((levels>>8)&255,(levels&255)*.6f)*strength):0;
        if(p!=phone){phone=p;phoneVibrate(p);}
        if((s|w|p)!=0&&System.currentTimeMillis()-logged>2000){logged=System.currentTimeMillis();
            android.util.Log.i("NFS","Rumble strong="+s+" weak="+w+" phone="+p+" pads="+pads.length);}
    }

    void stop(){
        if(strong>0||weak>0)usbVibrate(0,0);
        for(int v:padSent)if(v>0){for(int id:pads)padVibrate(id,new int[4]);break;}
        padSent=new int[4];
        for(UsbPad pad:usb){pad.triggers(null,null);pad.haptics(0,0,0,false);if(pad.hasTriggerMotors()||pad.steadyMix())pad.motors(0,0,0,0);}
        if(phone>0)phoneVibrate(0);
        strong=weak=phone=0;
    }

    private static int quantize(float value){
        int v=Math.round(value);if(v<STEP/2)return 0;
        return Math.min(255,Math.round(v/(float)STEP)*STEP);
    }
    private static VibrationEffect hold(int amplitude){
        return VibrationEffect.createWaveform(new long[]{1000},new int[]{Math.max(1,Math.min(255,amplitude))},0);
    }
    /** power: left (heavy) handle, right (light) handle, left and right trigger, 0..255 final motor power. */
    private void padVibrate(int id,int[] power){
        InputDevice device=InputDevice.getDevice(id);if(device==null)return;
        try{
            if(Build.VERSION.SDK_INT>=31){
                VibratorManager manager=device.getVibratorManager();int[] ids=manager.getVibratorIds();
                if(ids.length==0){
                    // Android sees no motor when the kernel driver has no force feedback (Samsung's xpad over USB).
                    if(silent.add(id))android.util.Log.i("NFS","Controller "+device.getName()+" has no vibrator for Android");
                    return;
                }
                if(silent.add(-id))android.util.Log.i("NFS","Controller "+device.getName()+": "+ids.length+" vibrators for Android");
                if(power[0]==0&&power[1]==0&&power[2]==0&&power[3]==0){manager.cancel();return;}
                // Two motors: the first is the heavy left one on Xbox and PlayStation pads under Linux;
                // four: the third and fourth are the triggers.
                CombinedVibration.ParallelCombination both=CombinedVibration.startParallel();boolean any=false;
                for(int i=0;i<ids.length;i++){
                    int level=ids.length==1?Math.max(power[0],power[1]):i<4?power[i]:Math.max(power[0],power[1]);
                    if(level>0){both.addVibrator(ids[i],hold(level));any=true;}
                }
                if(any)manager.vibrate(both.combine());else manager.cancel();
            }else{
                @SuppressWarnings("deprecation") Vibrator vibrator=device.getVibrator();
                if(!vibrator.hasVibrator())return;
                int level=Math.max(power[0],power[1]);
                if(level==0)vibrator.cancel();else vibrator.vibrate(hold(level));
            }
        }catch(RuntimeException e){android.util.Log.w("NFS","Controller vibration failed",e);}
    }
    private boolean hasPad(){return pads.length>0||usbActive();}
    /** Pads on USB (UsbPad): knocks in the heavy handle and the Xbox trigger motors, road texture in the light handle. */
    private void usbVibrate(int strongLevel,int weakLevel){
        int trigger=triggerLevel(strongLevel);
        for(UsbPad pad:usb)if(pad.active()&&!pad.hasTriggerMotors()&&!pad.steadyMix())pad.motors(handleLevel(strongLevel),handleLevel(weakLevel),trigger,trigger);
    }
    /**
     * DualSense adaptive triggers and light bar while driving. The gas (R2) gives a light resistance past the
     * first fifth of its travel. The brake (L2) is free while standing, then firms up in step with speed and
     * starts earlier in its travel the faster the car goes; braking hard enough to lose speed like a locking
     * wheel turns it into the ABS pulse. A knock (the game's strong force feedback) shakes both triggers,
     * harder the bigger the hit; rough road (the weak force feedback) shivers the gas. The light bar runs
     * green, yellow, red with speed and flashes white on a knock. In menus the triggers are free.
     */
    private long speedLogged,lastTick;
    private float lastSpeed,decel;
    private int lastGear=-1;private long shiftUntil;
    private float topRpm;
    private float speed,rpm,throttle,slip;private int gear=-1,surface,texture,textureHz;
    private boolean shift,limiter,spin;
    /** What the car does this tick (speed, deceleration, gear change, limiter, wheelspin, surface), for the
     *  DualSense triggers and the Xbox motors alike. */
    private void carFeel(float[] car){
        speed=car[0];rpm=car[2];throttle=car[3];slip=car[4];gear=Math.round(car[1]);surface=Math.round(car[5]);
        long now=System.nanoTime();
        float dt=lastTick==0?0:(now-lastTick)/1e9f;lastTick=now;
        // Deceleration in m/s per second, smoothed: the game's speed is per frame, sampled every 33 ms.
        if(dt>0&&dt<.2f)decel+=((lastSpeed-speed)/dt-decel)*.35f;
        lastSpeed=speed;
        // A gear change (between driving gears, 2..7 = first to sixth) kicks the gas trigger for 120 ms.
        if(gear>=2&&lastGear>=2&&gear!=lastGear)shiftUntil=System.currentTimeMillis()+120;
        lastGear=gear;
        shift=System.currentTimeMillis()<shiftUntil;
        // The rev limiter: the engine's top RPM is learnt while driving (it sits there on the limiter, about
        // 7960 on the test car), so full throttle at 98.5% of it is the limiter.
        if(gear<0)topRpm=0;else if(rpm<20000)topRpm=Math.max(topRpm,rpm);
        limiter=gear>=2&&topRpm>4000&&rpm>=topRpm*.985f&&throttle>.9f;
        // Wheelspin: the driven wheels slip (0.35 to 0.85 in a burnout, under 0.01 gripping) under throttle.
        spin=slip>.15f&&throttle>.4f;
        // The surface under the roughest wheel, with the game's own rumble strength and waveform for it
        // (0x406460): gravel-like types 8 to 11 and 16 to 17, 15 a light one, 13 the rumble strip.
        texture=0;textureHz=0;
        switch(surface){case 8:case 9:texture=3;textureHz=18;break;case 10:texture=3;textureHz=24;break;
            case 11:case 16:texture=4;textureHz=24;break;case 17:texture=5;textureHz=24;break;
            case 15:texture=2;textureHz=40;break;case 13:texture=speed>6.4f?5:0;textureHz=12;break;}
    }
    private void adaptiveTriggers(boolean on,int knock,int road,float[] car){
        DualSenseUsb pad=null;for(UsbPad p:usb)if(p.active()&&p.hasAdaptiveTriggers())pad=(DualSenseUsb)p;
        if(pad==null)return;
        byte[] l2=null,r2=null;int brake=0;boolean abs=false;
        if(on&&adaptive>0){
            int resist=Math.max(1,Math.round(8*adaptive));
            float fast=Math.min(1f,speed/55f);   // 200 km/h
            if(knock>=8){
                int amplitude=Math.max(1,Math.min(8,Math.round((2+6*(float)Math.sqrt(knock/255f))*adaptive)));
                l2=DualSenseUsb.vibration(1,amplitude,35);r2=DualSenseUsb.vibration(1,amplitude,35);
            }else{
                // ABS: the pedal pulses while the brake is held hard and the car sheds speed faster than
                // about 1 g, above 20 km/h.
                abs=pad.brakePressed()>.6f&&speed>5.5f&&decel>9f;
                if(abs)l2=DualSenseUsb.vibration(0,Math.max(2,Math.round(6*adaptive)),22);
                else{
                    // Free while standing (below 5 km/h; the weakest zone force is already a clear stop).
                    if(speed>=1.4f)brake=Math.max(1,Math.round(resist*fast));
                    l2=DualSenseUsb.feedback(Math.round(3-2*fast),brake);   // from 30% of the travel down to 10%
                }
                // The gas, by priority: the shift kick, the limiter buzz, wheelspin (harder the more the
                // wheels slip), the surface texture, rough road, then the pedal's light resistance.
                if(shift)r2=DualSenseUsb.vibration(0,Math.max(3,Math.round(8*adaptive)),10);
                else if(limiter)r2=DualSenseUsb.vibration(1,Math.max(2,Math.round(6*adaptive)),45);
                else if(spin)r2=DualSenseUsb.vibration(1,Math.max(1,Math.round((2+6*Math.min(1f,slip))*adaptive)),14);
                else if(texture>0&&speed>1.4f)r2=DualSenseUsb.vibration(2,Math.max(1,Math.round(texture*adaptive)),textureHz);
                else r2=road>=8?DualSenseUsb.vibration(2,Math.max(1,Math.round(3*adaptive)),20)
                               :DualSenseUsb.feedback(2,Math.max(1,Math.round(resist*.45f)));
            }
        }
        if(on&&System.currentTimeMillis()-speedLogged>2000){speedLogged=System.currentTimeMillis();
            android.util.Log.i("NFS","Adaptive triggers speed="+Math.round(speed*3.6f)+" km/h gear="+gear+" rpm="+Math.round(rpm)+"/"+Math.round(topRpm)+" slip="+Math.round(slip*100)+"% surface="+surface+" brake="+brake+(shift?" SHIFT":"")+(limiter?" LIMITER":"")+(spin?" SPIN":"")+" decel="+Math.round(decel)+(abs?" ABS":"")+(knock>=8?" knock":""));}
        pad.triggers(l2,r2);
        pad.light(on&&adaptive>0?(knock>=8?0xffffff:speedColour(speed)):0x0020ff);
    }
    /**
     * The Xbox pad's four motors on USB, set every tick (30 a second): the game's knocks in the heavy handle
     * and both triggers, its road texture in the light handle, and on top of them what the car does. The
     * brake trigger pulses with ABS; the gas trigger kicks on a gear change, buzzes on the limiter and
     * shakes with wheelspin; the handles carry the surface (the rumble strip as a pulse), the engine under
     * throttle (light handle) and the shift thump (heavy handle). Pulses alternate on and off per tick
     * (15 Hz). Power follows the handle and trigger sliders and the vibration strength.
     */
    private int xboxTick;private long xboxLogged;private boolean absNow;
    private void xboxMotors(boolean drive,float strength,int gameStrong,int gameWeak){
        UsbPad pad=null;for(UsbPad p:usb)if(p.active()&&p.hasTriggerMotors())pad=p;
        if(pad==null)return;
        int[] m=carMotors(drive,strength,gameStrong,gameWeak,true,false);
        pad.motors(m[0],m[1],m[2],m[3]);
        if(drive&&System.currentTimeMillis()-xboxLogged>2000){xboxLogged=System.currentTimeMillis();
            android.util.Log.i("NFS","Xbox motors handles="+m[0]+"/"+m[1]+" triggers="+m[2]+"/"+m[3]+" speed="+Math.round(speed*3.6f)+" rpm="+Math.round(rpm)+"/"+Math.round(topRpm)+" surface="+surface
                +(shift?" SHIFT":"")+(limiter?" LIMITER":"")+(spin?" SPIN":"")+(absNow?" ABS":""));}
    }
    /** Motor powers {left handle, right handle, left trigger, right trigger}: the game's force feedback and
     *  the car's effects. pulse: alternate on and off per tick (USB, 15 Hz), else steady; androidPad: a pad
     *  Android reads, whose brake axis is not seen here (no ABS). */
    private int[] carMotors(boolean drive,float strength,int gameStrong,int gameWeak,boolean pulse,boolean androidPad){
        boolean on=!pulse||(++xboxTick&1)==0;
        int left=handleLevel(gameStrong),right=handleLevel(gameWeak),lt=triggerLevel(gameStrong),rt=lt;
        boolean abs=false;
        if(drive&&strength>0){
            float h=255*handlePeak*strength,t=255*triggerPeak*strength;
            if(texture>0&&speed>1.4f){
                int level=surface==13&&pulse?(on?Math.round(h*.55f):0):Math.round(h*texture*.07f);
                left=Math.max(left,level);right=Math.max(right,level);
            }
            if(rpm>300&&throttle>.3f&&topRpm>0)right=Math.max(right,Math.round(h*(.12f+.18f*throttle*Math.min(1f,rpm/topRpm))));
            float pedal=0;if(!androidPad)for(UsbPad p:usb)if(p.active()&&p.hasTriggerMotors())pedal=p.brakePressed();
            abs=pedal>.6f&&speed>5.5f&&decel>9f;
            if(abs)lt=Math.max(lt,on?Math.round(t*.9f):0);
            if(shift){rt=Math.max(rt,Math.round(t));left=Math.max(left,Math.round(h*.6f));}
            else if(limiter){rt=Math.max(rt,on?Math.round(t*.7f):0);right=Math.max(right,on?Math.round(h*(pulse?.45f:.3f)):0);}
            else if(spin)rt=Math.max(rt,Math.round(t*(.3f+.6f*Math.min(1f,slip))));
        }
        absNow=abs;
        return new int[]{Math.min(255,left),Math.min(255,right),Math.min(255,lt),Math.min(255,rt)};
    }
    /** Green at a standstill, yellow at 100 km/h, red from 200 km/h; in steps, so it is not resent each tick. */
    private static int speedColour(float speed){
        float t=Math.round(Math.min(1f,speed/55f)*16)/16f;
        int r=Math.round(255*Math.min(1f,2*t)),g=Math.round(255*Math.min(1f,2-2*t));
        return r<<16|g<<8;
    }
    /** Handle motors are weights that barely turn below half power during a 150 ms knock, so the game's
     *  levels (knocks 6 to 20%) map to 50..100% of the chosen peak. */
    private int handleLevel(int level){
        if(level<=0)return 0;
        return Math.min(255,Math.round(255*handlePeak*(.5f+.5f*(float)Math.sqrt(level/255f))));
    }
    /** Trigger motors are small and right under the fingers: 40..100% of their own, much lower peak. */
    private int triggerLevel(int level){
        if(level<=0)return 0;
        return Math.min(255,Math.round(255*triggerPeak*(.4f+.6f*(float)Math.sqrt(level/255f))));
    }
    private void phoneVibrate(int level){
        Vibrator vibrator=Build.VERSION.SDK_INT>=31
                ?((VibratorManager)context.getSystemService(Context.VIBRATOR_MANAGER_SERVICE)).getDefaultVibrator()
                :(Vibrator)context.getSystemService(Context.VIBRATOR_SERVICE);
        if(vibrator==null||!vibrator.hasVibrator())return;
        try{if(level==0)vibrator.cancel();else vibrator.vibrate(hold(level));}
        catch(RuntimeException e){android.util.Log.w("NFS","Phone vibration failed",e);}
    }
}
