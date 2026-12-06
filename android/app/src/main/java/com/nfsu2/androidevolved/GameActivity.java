package com.nfsu2.androidevolved;

import android.app.NativeActivity;
import android.os.Build;
import android.os.Environment;
import android.provider.Settings;
import android.content.Intent;
import android.net.Uri;
import android.Manifest;
import android.content.pm.PackageManager;
import android.widget.Toast;
import android.widget.TextView;
import android.os.Bundle;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.PopupWindow;
import android.graphics.Color;
import android.widget.LinearLayout;
import android.widget.EditText;
import android.widget.CheckBox;
import android.app.AlertDialog;
import android.text.InputFilter;
import android.text.InputType;
import android.view.inputmethod.EditorInfo;
import android.util.DisplayMetrics;

/** Storage permission gateway for the fixed Internal storage/nfsu2 directory. */
public final class GameActivity extends NativeActivity {
    static { System.loadLibrary("nfsu2_android"); }
    private boolean requested;
    private boolean foreground;
    // Power log (with the bridge profile flag): the battery's instantaneous
    // current every 5 s, which adb cannot read without root. Samsung reports
    // CURRENT_NOW in mA or uA depending on the model, so the raw value is logged.
    private final android.os.Handler powerHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private final Runnable powerSample = new Runnable() {
        @Override public void run() {
            android.os.BatteryManager battery = (android.os.BatteryManager) getSystemService(BATTERY_SERVICE);
            Intent state = registerReceiver(null, new android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            int voltage = state == null ? -1 : state.getIntExtra(android.os.BatteryManager.EXTRA_VOLTAGE, -1);
            int plugged = state == null ? -1 : state.getIntExtra(android.os.BatteryManager.EXTRA_PLUGGED, -1);
            android.util.Log.i("NFSU2", "Power sample: current_now=" + battery.getIntProperty(android.os.BatteryManager.BATTERY_PROPERTY_CURRENT_NOW)
                    + " voltage_mV=" + voltage + " plugged=" + plugged);
            powerHandler.postDelayed(this, 5000);
        }
    };
    private static boolean powerLogEnabled() { return new java.io.File("/sdcard/nfsu2/bridge_profile").exists(); }
    private TextView status;
    private PopupWindow statusWindow;
    private PopupWindow controlsWindow;
    private RacingControlsView touchControls;
    private boolean statusHidden = true;   // status messages go to logcat only, never on screen
    private Runnable statusHideTask;
    private static native void nativeKey(int scan, boolean down);
    private static native boolean nativeDrivingControls();
    /** A movie is playing: ends it and returns true (the touch is the skip, not the game's). */
    private static native boolean nativeMovieSkip();
    private static native boolean nativeTextFieldActive();
    private boolean textFieldActive;
    private static native boolean nativeGamepadUsed();
    private static native String nativeTakeNotice();
    private final boolean[] touchKeys=new boolean[256],sentKeys=new boolean[256];
    private boolean tiltLeft,tiltRight,tiltEnabled,tiltCalibrate=true;
    private float tiltFiltered,tiltNeutral,tiltSensitivity=1;
    private boolean tiltInvert;
    private android.hardware.SensorManager tiltSensors;
    private android.hardware.Sensor tiltSensor;
    private final android.hardware.SensorEventListener tiltListener=new android.hardware.SensorEventListener() {
        @Override public void onAccuracyChanged(android.hardware.Sensor sensor,int accuracy) {}
        @Override public void onSensorChanged(android.hardware.SensorEvent event) {
            int rotation=getWindowManager().getDefaultDisplay().getRotation();
            float horizontal=rotation==android.view.Surface.ROTATION_90?-event.values[1]:
                    rotation==android.view.Surface.ROTATION_270?event.values[1]:event.values[0];
            if(tiltCalibrate) {tiltNeutral=horizontal;tiltFiltered=horizontal;tiltCalibrate=false;}
            tiltFiltered+=.2f*(horizontal-tiltFiltered);
            float turn=(tiltFiltered-tiltNeutral)*tiltSensitivity*(tiltInvert?-1:1);
            if(!foreground||!hasWindowFocus()||!tiltEnabled||touchControls==null||!touchControls.isDriving()) {setTiltKeys(false,false);return;}
            setTiltKeys(turn<-(tiltLeft?.5f:.8f),turn>(tiltRight?.5f:.8f));
        }
    };
    private void sendCombinedKey(int scan) {
        boolean held=touchKeys[scan]||(scan==0xcb&&tiltLeft)||(scan==0xcd&&tiltRight);
        if(sentKeys[scan]!=held) {sentKeys[scan]=held;nativeKey(scan,held);}
    }
    private void setTouchKey(int scan,boolean down) {
        // The game's text field (0x551270) cancels only on the typed character 27, not on the DirectInput
        // Escape key: with the field open, X types Esc into it instead (and puts the keyboard away).
        // A touch button pressed while a movie plays only skips the movie.
        if(down&&nativeMovieSkip())return;
        if(scan==0x01&&(down?nativeTextFieldActive():escTyped)) {
            if(down){escTyped=true;nativeTypeChars(new int[]{27});hideTyping();}else escTyped=false;
            return;
        }
        touchKeys[scan]=down;sendCombinedKey(scan);
    }
    private boolean escTyped,skipTap;
    private void setTiltKeys(boolean left,boolean right) {tiltLeft=left;tiltRight=right;sendCombinedKey(0xcb);sendCombinedKey(0xcd);}
    private void updateTiltSensor() {
        if(tiltSensors==null)return;tiltSensors.unregisterListener(tiltListener);setTiltKeys(false,false);
        if(foreground&&tiltEnabled&&tiltSensor!=null) {
            tiltCalibrate=true;tiltSensors.registerListener(tiltListener,tiltSensor,android.hardware.SensorManager.SENSOR_DELAY_GAME);
        }
    }
    private android.hardware.input.InputManager inputManager;
    private final android.hardware.input.InputManager.InputDeviceListener gamepadListener=new android.hardware.input.InputManager.InputDeviceListener() {
        @Override public void onInputDeviceAdded(int id) {updateGamepads();}
        @Override public void onInputDeviceRemoved(int id) {updateGamepads();}
        @Override public void onInputDeviceChanged(int id) {updateGamepads();}
    };
    /**
     * Physical gamepads (Bluetooth or USB) drive the game; the touch layer hides while one is connected.
     * Only external devices count: built-in sensors and side keys of several MediaTek phones report
     * themselves as joysticks with X/Y axes, and their resting value used to steer the car by itself.
     * Pads in "keyboard" mode report only KEYBOARD but still have gamepad buttons.
     */
    private void updateGamepads() {
        boolean connected=false;padPointer=false;int glyph=0;
        java.util.ArrayList<Integer> accepted=new java.util.ArrayList<>(),axes=new java.util.ArrayList<>();
        StringBuilder seen=new StringBuilder();
        for(int id:android.view.InputDevice.getDeviceIds()) {
            android.view.InputDevice device=android.view.InputDevice.getDevice(id);
            if(device==null||device.isVirtual())continue;
            int sources=device.getSources();
            boolean buttons=(sources&android.view.InputDevice.SOURCE_GAMEPAD)==android.view.InputDevice.SOURCE_GAMEPAD;
            // Some fingerprint sensors advertise JOYSTICK with only a Z axis.
            boolean stick=(sources&android.view.InputDevice.SOURCE_JOYSTICK)==android.view.InputDevice.SOURCE_JOYSTICK&&
                    device.getMotionRange(android.view.MotionEvent.AXIS_X)!=null&&
                    device.getMotionRange(android.view.MotionEvent.AXIS_Y)!=null;
            boolean keys=(sources&android.view.InputDevice.SOURCE_KEYBOARD)==android.view.InputDevice.SOURCE_KEYBOARD&&
                    device.getKeyboardType()!=android.view.InputDevice.KEYBOARD_TYPE_ALPHABETIC&&
                    device.hasKeys(android.view.KeyEvent.KEYCODE_BUTTON_A)[0];
            // Built-in controls count when they come from a pad maker (the Steam Deck's are internal); the
            // motion sensors and touchpads of DualSense, DualShock 4, Switch and Steam Deck pads are separate
            // devices that look like joysticks on Android 10 and 11 and would steer by themselves.
            String name=device.getName()==null?"":device.getName().toLowerCase(java.util.Locale.ROOT);
            boolean sensor=name.contains("motion sensors")||name.contains("touchpad")||name.contains("imu");
            boolean pad=(device.isExternal()||padVendor(device.getVendorId()))&&!sensor&&(buttons||stick||keys);
            seen.append(seen.length()==0?"":"; ").append(device.getName()).append(" [").append(Integer.toHexString(sources))
                    .append(device.isExternal()?" external":" internal").append(pad?" pad":"").append(']');
            if(pad){connected=true;accepted.add(id);glyph=device.getVendorId()==0x054c?2:Math.max(glyph,1);for(int v:padAxes(device,seen))axes.add(v);}
            // The touchpad of a PlayStation pad (and the Steam Deck's mouse mode) is a pointer of its own:
            // it would move a cursor and tap the phone.
            int pointer=android.view.InputDevice.SOURCE_MOUSE|android.view.InputDevice.SOURCE_TOUCHPAD;
            if(!pad&&(sources&pointer)!=0&&(padVendor(device.getVendorId())||name.contains("touchpad"))&&(device.isExternal()||padVendor(device.getVendorId())))
                padPointer=true;
        }
        updatePadPointer();
        int[] flat=new int[axes.size()];for(int i=0;i<flat.length;++i)flat[i]=axes.get(i);
        nativeGamepadAxes(flat);
        android.util.Log.i("NFS","Input devices: "+seen);
        // Only these devices may move the guest's stick or press its keys.
        int[] ids=new int[accepted.size()];for(int i=0;i<ids.length;++i)ids[i]=accepted.get(i);
        nativeGamepadDevices(ids);
        if(rumble!=null)rumble.setPads(ids);
        // The Xbox pad the app reads over USB itself is no Android input device any more.
        if(xboxUsb!=null&&xboxUsb.active()||dualSenseUsb!=null&&dualSenseUsb.active())connected=true;
        if(dualSenseUsb!=null&&dualSenseUsb.active())glyph=2;else if(xboxUsb!=null&&xboxUsb.active())glyph=1;
        padGlyph=glyph;if(menu!=null)menu.refresh();
        if(touchControls!=null)touchControls.setGamepadConnected(connected);
        nativeGamepadConnected(connected);
        // A GameSir pad plugged in while playing: its motors are reached over Bluetooth.
        if(gameSirUsb!=null)gameSirUsb.devicesChanged();
    }
    private int padGlyph;   // the back button the overlay shows: 0 none, 1 Xbox B, 2 PlayStation circle
    private static native void nativeGamepadAxes(int[] flat);
    /** Xbox, PlayStation, Nintendo and Valve: pads even when built in. */
    private static boolean padVendor(int vendor){return vendor==0x045e||vendor==0x054c||vendor==0x057e||vendor==0x28de;}
    /**
     * Where this pad reports LT, RT and the right stick ({id, LT, RT, right X, right Y, flags}, main.cpp
     * nativeGamepadAxes). Pads with a key layout give LTRIGGER/BRAKE and RTRIGGER/GAS (-1 = those). Without
     * one the triggers land on a pair of Z/RZ and RX/RY: the pair that only goes 0..1 is the triggers;
     * if both go -1..1, Sony pads put them on RX/RY (L2/R2 resting at -1), the rest on Z/RZ (as an Xbox pad
     * under Linux). Otherwise LT would reach the game as the right stick.
     */
    private static int[] padAxes(android.view.InputDevice device,StringBuilder log){
        final int Z=android.view.MotionEvent.AXIS_Z,RZ=android.view.MotionEvent.AXIS_RZ,
                RX=android.view.MotionEvent.AXIS_RX,RY=android.view.MotionEvent.AXIS_RY;
        java.util.function.IntFunction<android.view.InputDevice.MotionRange> range=
                a->device.getMotionRange(a,android.view.InputDevice.SOURCE_JOYSTICK);
        boolean dedicated=range.apply(android.view.MotionEvent.AXIS_LTRIGGER)!=null||range.apply(android.view.MotionEvent.AXIS_BRAKE)!=null;
        boolean zPair=range.apply(Z)!=null&&range.apply(RZ)!=null,rPair=range.apply(RX)!=null&&range.apply(RY)!=null;
        int lt=-1,rt=-1,rx=zPair?Z:rPair?RX:-1,ry=zPair?RZ:rPair?RY:-1;boolean auto=false;
        if(!dedicated&&zPair&&rPair){
            boolean zHalf=range.apply(Z).getMin()>-.1f&&range.apply(RZ).getMin()>-.1f,rHalf=range.apply(RX).getMin()>-.1f&&range.apply(RY).getMin()>-.1f;
            boolean triggersOnR=rHalf&&!zHalf||(!zHalf&&!rHalf&&device.getVendorId()==0x054c);
            if(triggersOnR){lt=RX;rt=RY;rx=Z;ry=RZ;}else{lt=Z;rt=RZ;rx=RX;ry=RY;}
            if(!zHalf&&!rHalf)auto=true;   // settled by which pair rests at -1 (main.cpp, PadAxes.autoPair)
        }else if(dedicated&&!zPair&&rPair){rx=RX;ry=RY;}
        // Steam Deck under hid-steam: triggers on ABS_HAT2X/HAT2Y, which Android has no name for and numbers
        // as generic axes after the right touchpad's HAT1X/HAT1Y (right trigger, then left).
        if(!dedicated&&device.getVendorId()==0x28de){
            java.util.ArrayList<Integer> generic=new java.util.ArrayList<>();
            for(int g=android.view.MotionEvent.AXIS_GENERIC_1;g<=android.view.MotionEvent.AXIS_GENERIC_16;g++)if(range.apply(g)!=null)generic.add(g);
            if(generic.size()>=2){lt=generic.get(generic.size()-1);rt=generic.get(generic.size()-2);}
        }
        int flags=auto?4:0;
        if(device.getVendorId()==0x054c)flags|=(device.hasKeys(android.view.KeyEvent.KEYCODE_BUTTON_A)[0]?2:1)<<3;
        if(lt>=0&&range.apply(lt).getMin()<-.5f)flags|=1;
        if(rt>=0&&range.apply(rt).getMin()<-.5f)flags|=2;
        log.append(" axes LT=").append(lt<0?"LTRIGGER":android.view.MotionEvent.axisToString(lt))
                .append(" RT=").append(rt<0?"RTRIGGER":android.view.MotionEvent.axisToString(rt))
                .append(" R=").append(rx<0?"none":android.view.MotionEvent.axisToString(rx)).append(" vendor=").append(Integer.toHexString(device.getVendorId()));
        return new int[]{device.getId(),lt,rt,rx,ry,flags};
    }
    private final Runnable updateControlMode = new Runnable() {
        @Override public void run() {
            if(!foreground||touchControls==null)return;
            touchControls.setGameMode(nativeDrivingControls());
            nativeHudTargets(hudTargets);touchControls.setHudTargets(hudTargets);   // minimap, engage icon and SMS envelope, from the game
            updateHudLayout();
            // The game's text field closed (name confirmed, screen left): put the keyboard away too.
            boolean field=nativeTextFieldActive();
            if(textFieldActive&&!field)hideTyping();
            textFieldActive=field;
            if("server.dll".equals(nativeTakeNotice()))showNotice(getString(R.string.lan_title),getString(R.string.lan_server_dll));
            touchControls.postDelayed(this,250);
        }
    };
    private void showNotice(String title,String text){
        menu.ask(title+"\n\n"+text,new String[]{getString(R.string.ok)},0,null);
    }
    private static native void nativeTypeText(String value, boolean replace);
    private static native void nativeTypeChars(int[] codes);
    private static native void nativePointer(float x, float y, int phase);
    private static native void nativeLanguage(String language);
    // percent: the share of the game window's size (0 = 720 lines); the port fits the size to the window.
    private static native void nativeResolution(int width, int height, int percent);
    // The window's real size: the native window reports the buffer size once DXVK sets it.
    private static native void nativeWindowSize(int width, int height);
    private static native void nativeFrameLimit(int framesPerSecond);
    private static native boolean nativeFrameGenerationPrepare(String losslessDll);
    private static native void nativeFrameGeneration(int multiplier,boolean performance,int flowPercent);
    private static native int nativeFrameGenerationShown();
    private static native void nativeGpuTurbo(boolean automatic);
    // GPU turbo (gpu_turbo.h): the GPU at its top clock while frames come late, back to the governor after.
    private boolean gpuTurbo=true;
    // The game's force feedback (nativeRumble) on the controller, the phone or both.
    private Rumble rumble;
    private XboxUsb xboxUsb;
    private DualSenseUsb dualSenseUsb;
    private GameSirPad gameSirUsb;
    private int rumbleMode=Rumble.AUTO;
    private float rumbleStrength=1f,rumbleHandles=1f,rumbleTriggers=.2f,rumbleAdaptive=.6f,padSpeaker=1f;
    private boolean padSpeakerOn=true;
    private static native int nativeRumble();
    // speed m/s, gear (0 R, 1 N, 2.. first; -1 none), RPM, throttle 0..1, driven wheel slip, surface type
    private static native void nativeCarState(float[] values);
    private final float[] carState=new float[6];
    private final Runnable rumbleTick=new Runnable(){
        @Override public void run(){
            if(!foreground||touchControls==null||rumble==null)return;
            padMenuTick();
            boolean paused=menu!=null&&menu.isOpen()||GameMenu.promptOpen;
            // Off still updates: the DualSense adaptive triggers have their own setting.
            if(paused)rumble.stop();
            else {nativeCarState(carState);rumble.update(nativeRumble(),rumbleMode,rumbleStrength,nativeDrivingControls(),carState);}
            touchControls.postDelayed(this,33);
        }
    };
    private static native void nativePadMenu(boolean open);
    private static native int nativePadMenuState();
    private int padNavHeld,padGuideSeen;private long padNavNext;
    /** The overlay from a pad (main.cpp padMenuInput for pads Android reads, UsbPad.deliver for ours): the
     *  Xbox/PS button opens or closes it, the d-pad or left stick moves (held: repeats), A accepts, B goes
     *  back. While it is open the pads' input goes to it and the game sees them at rest. */
    private void padMenuTick(){
        boolean open=menu!=null&&menu.isOpen()&&!GameMenu.promptOpen;
        UsbPad.menuOpen=open;nativePadMenu(open);
        int state=nativePadMenuState()|(UsbPad.menuState&~64);   // USB guide presses come counted (guidePresses)
        int pressed=state&~padNavHeld;padNavHeld=state;
        int presses=UsbPad.guidePresses.get();if(presses!=padGuideSeen){padGuideSeen=presses;pressed|=64;}
        // After a button capture the captured button is still down: nothing counts until all are let go.
        if(padNavMute){pressed=0;if(state==0)padNavMute=false;}
        if(menu==null||UsbPad.capturing||GameMenu.promptOpen)return;
        if((pressed&64)!=0){if(menu.isOpen())menu.close();else openOptions();return;}
        if(!menu.isOpen())return;
        if((pressed&GameMenu.PAD_ACCEPT)!=0){menu.pad(GameMenu.PAD_ACCEPT);return;}
        if((pressed&GameMenu.PAD_BACK)!=0){menu.pad(GameMenu.PAD_BACK);return;}
        long now=android.os.SystemClock.uptimeMillis();int dirs=state&15;
        if((pressed&15)!=0){menu.pad(Integer.lowestOneBit(pressed&15));padNavNext=now+400;}
        else if(dirs!=0&&now>=padNavNext){menu.pad(Integer.lowestOneBit(dirs));padNavNext=now+110;}
    }
    private static boolean padNavMute;
    private static void padCapture(boolean start){UsbPad.capturing=start;if(!start)padNavMute=true;nativePadCapture(start);}
    private void saveRumble(){
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putInt("rumble.mode",rumbleMode).putFloat("rumble.strength",rumbleStrength)
                .putFloat("rumble.handles",rumbleHandles).putFloat("rumble.triggers",rumbleTriggers).putFloat("rumble.adaptive",rumbleAdaptive).putFloat("pad.speaker",padSpeaker).putBoolean("pad.speaker.on",padSpeakerOn).apply();
        DualSenseUsb.speakerVolume(padSpeakerOn?padSpeaker:0);
        if(rumble!=null){rumble.setPeaks(rumbleHandles,rumbleTriggers);rumble.setAdaptive(rumbleAdaptive);}
    }

    // Frame generation (Lossless Scaling's LSFG, lsfg_bridge.cpp): the player copies their own Lossless.dll
    // into the game folder. N frames out per game frame, so the game is held at the screen's rate / N for
    // even pacing; off gives the FPS limit back.
    private boolean frameGenerationReady;
    private int frameGeneration=1;
    private boolean frameGenerationPerformance;
    private int frameGenerationFlow=100;   // flow scale, %: the size LSFG measures motion at (lower: lighter)
    private int screenRefresh=60;
    private void applyFrameGeneration(){
        nativeFrameGeneration(frameGenerationReady?frameGeneration:1,frameGenerationPerformance,frameGenerationFlow);
        nativeFrameLimit(frameGenerationReady&&frameGeneration>1?Math.max(20,screenRefresh/frameGeneration)
                :Integer.parseInt(GameOptions.get(this,GameOptions.FPS)));
    }
    /** The owner's private build carries Lossless.dll in its assets (build.gradle, nfsLosslessDll): copied
     *  once into the app's own files, kept while its size matches. A missing file in other builds. */
    private java.io.File bundledLosslessDll(){
        java.io.File copy=new java.io.File(getFilesDir(),"Lossless.dll");
        try(android.content.res.AssetFileDescriptor asset=getAssets().openFd("lossless/Lossless.dll")){
            if(copy.isFile()&&copy.length()==asset.getLength())return copy;
        }catch(java.io.IOException uncompressedOnly){/* compressed asset: no length, copy below */}
        try(java.io.InputStream in=getAssets().open("lossless/Lossless.dll");
            java.io.OutputStream out=new java.io.FileOutputStream(copy)){
            byte[] buffer=new byte[1<<16];int read;
            while((read=in.read(buffer))>0)out.write(buffer,0,read);
        }catch(java.io.IOException noAsset){copy.delete();}
        return copy;
    }
    /** A new process for settings the game reads only at start: the launch intent from a fresh task, then
     *  this process ends (the game's memory and driver state cannot be reset in place). */
    private void restartGame(){
        Intent again=getPackageManager().getLaunchIntentForPackage(getPackageName());
        if(again==null)return;
        again.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TASK);
        startActivity(again);
        finishAffinity();
        Runtime.getRuntime().exit(0);
    }
    private static int indexOfInt(int[] values,int value){for(int i=0;i<values.length;i++)if(values[i]==value)return i;return 0;}
    private void setFrameGeneration(int multiplier,boolean performance){
        frameGeneration=multiplier;frameGenerationPerformance=performance;
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putInt("framegen.multiplier",multiplier)
                .putBoolean("framegen.performance",performance).putInt("framegen.flow",frameGenerationFlow).apply();
        applyFrameGeneration();
    }
    private static native void nativeWidescreen(boolean enabled);
    private static native void nativeOnlineServer(String host);
    private static native void nativeGamepadConnected(boolean connected);
    private static native void nativeGamepadDevices(int[] ids);
    private static native void nativeMinimapTop(boolean top);
    private static native void nativeHudTargets(float[] out);
    // The game HUD editor (RacingControlsView, widescreen.c): the four corner zones' boxes and the HUD
    // package of the current game mode, and the player's move of each zone. One layout per screen shape
    // (folded: wider than 4:3, unfolded) and mode (HUD_SingleRace, HUD_Drag, HUD_Drift...).
    private static native String nativeHudLayout(float[] out);
    private static native void nativeSetHudOffsets(float[] dxdy);
    private final float[] hudBoxes=new float[16],hudOffsets=new float[8],hudSent=new float[8];
    private String hudMode="",hudKey="";
    private void updateHudLayout(){
        float[] applied=hudSent.clone();
        hudMode=nativeHudLayout(hudBoxes);
        if(!hudMode.isEmpty()&&!touchControls.isHudEditing()&&touchControls.getWidth()>0){
            String key="hud."+(touchControls.getWidth()>=touchControls.getHeight()*4f/3?"wide":"tall")+"."+hudMode;
            if(!key.equals(hudKey)){hudKey=key;loadHudOffsets();}
        }
        touchControls.setHudLayout(hudBoxes,applied);
    }
    private void loadHudOffsets(){
        android.content.SharedPreferences prefs=getSharedPreferences("touch_layouts_v1",MODE_PRIVATE);
        for(int i=0;i<8;i++)hudOffsets[i]=prefs.getFloat(hudKey+"."+i,0);
        sendHudOffsets();
    }
    private void sendHudOffsets(){System.arraycopy(hudOffsets,0,hudSent,0,8);nativeSetHudOffsets(hudSent);}
    private void startHudEditing(){
        touchControls.startHudEditing(hudOffsets,new RacingControlsView.HudEditor(){
            @Override public void moved(float[] offsets){System.arraycopy(offsets,0,hudOffsets,0,8);sendHudOffsets();}
            @Override public void done(boolean save){
                if(!save){loadHudOffsets();return;}
                android.content.SharedPreferences.Editor edit=getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit();
                for(int i=0;i<8;i++)edit.putFloat(hudKey+"."+i,hudOffsets[i]);
                edit.apply();
            }
        });
    }
    private final float[] hudTargets=new float[21];
    private static native void nativeBackBuffers(int count);
    private static native void nativeCpuTextures(boolean enabled);
    private static native void nativeGpuDriver(String hooks, String temp, String directory, String library);
    private GameMenu menu;
    // FPS and temperatures in the top left corner, switched in the options (off by default).
    private TelemetryView telemetry;
    private static native int nativePresentedFrames();
    private static native int nativeFrameIntervals(int[] out);
    private final Runnable telemetrySample = new Runnable() {
        @Override public void run() {
            if(telemetry==null||telemetry.getVisibility()!=android.view.View.VISIBLE||!foreground)return;
            telemetry.sample(nativePresentedFrames(),frameGenerationReady?nativeFrameGenerationShown():0,GameActivity::nativeFrameIntervals);
            telemetry.setAlpha(touchControls!=null&&touchControls.isEditing()?0:1);   // the editor's toolbar sits there
            telemetry.postDelayed(this,250);
        }
    };
    /** Telemetry detail: TelemetryView.OFF, FPS, TEMPERATURES or FULL (with the frame-time graph). The
     *  first build had an on/off switch, which showed FPS and temperatures. */
    private int telemetryLevel(){
        android.content.SharedPreferences options=getSharedPreferences("touch_layouts_v1",MODE_PRIVATE);
        if(options.contains("telemetry.level"))return Math.max(0,Math.min(TelemetryView.FULL,options.getInt("telemetry.level",0)));
        return options.getBoolean("telemetry",false)?TelemetryView.TEMPERATURES:TelemetryView.OFF;
    }
    private boolean telemetryStacked(){return getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).getBoolean("telemetry.stacked",true);}
    private void setTelemetryStacked(boolean stacked){
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putBoolean("telemetry.stacked",stacked).apply();
        telemetry.setStacked(stacked);
    }
    private int telemetryCorner(){return Math.max(0,Math.min(3,getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).getInt("telemetry.corner",TelemetryView.TOP_LEFT)));}
    private void setTelemetryCorner(int corner){
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putInt("telemetry.corner",corner).apply();
        telemetry.setCorner(corner);
    }
    private void showTelemetry(int level){
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putInt("telemetry.level",level).remove("telemetry").apply();
        telemetry.setLevel(level);
        telemetry.setVisibility(level!=TelemetryView.OFF?android.view.View.VISIBLE:android.view.View.GONE);
        telemetry.removeCallbacks(telemetrySample);
        if(level!=TelemetryView.OFF&&foreground)telemetry.post(telemetrySample);
    }
    private static int indexOf(String[] values,String value){for(int i=0;i<values.length;i++)if(values[i].equals(value))return i;return 0;}
    private void saveTilt(){
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putBoolean("tilt.enabled",tiltEnabled)
                .putBoolean("tilt.invert",tiltInvert).putFloat("tilt.sensitivity",tiltSensitivity).apply();
    }
    /**
     * The controls' options, in the game's menu style. Every change applies at once, like the game's own
     * option screens; closing recalibrates tilt, so the phone is held as for playing when Back is pressed.
     */
    // The overlay's language, chosen in its options: "" follows the phone. Each is named in itself; zh is
    // Traditional (Taiwan), like the game's Chinese. The game's own text keeps its language.
    private static final String[][] OVERLAY_LANGUAGES={{"",null},{"en","English"},{"pl","Polski"},{"es","Español"},
        {"fr","Français"},{"de","Deutsch"},{"it","Italiano"},{"nl","Nederlands"},{"sv","Svenska"},{"da","Dansk"},
        {"ja","日本語"},{"ko","한국어"},{"zh-TW","繁體中文"},{"th","ไทย"}};
    private String overlayLanguage="";
    private android.content.res.Resources overlayResources;
    /** Every overlay text comes through here (getString of this activity and of its views), so a chosen
     *  language takes effect at once, without restarting the game. */
    @Override public android.content.res.Resources getResources(){
        if(overlayLanguage.isEmpty())return super.getResources();
        if(overlayResources==null){
            android.content.res.Configuration config=new android.content.res.Configuration(super.getResources().getConfiguration());
            config.setLocale(java.util.Locale.forLanguageTag(overlayLanguage));
            overlayResources=createConfigurationContext(config).getResources();
        }
        return overlayResources;
    }
    private int overlayLanguageIndex(){
        for(int i=0;i<OVERLAY_LANGUAGES.length;i++)if(OVERLAY_LANGUAGES[i][0].equals(overlayLanguage))return i;
        return 0;
    }
    private void setOverlayLanguage(int index){
        overlayLanguage=OVERLAY_LANGUAGES[index][0];overlayResources=null;
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putString("overlay.language",overlayLanguage).apply();
        menu.replace(optionsScreen());touchControls.invalidate();
    }
    private void openOptions(){menu.open(optionsScreen(),this::updateTiltSensor);}
    private GameMenu.Screen optionsScreen(){
        String[] styles={"classic","xbox","playstation"};
        String[] styleNames={getString(R.string.style_classic_short),"Xbox","PlayStation"};
        GameOptions.Option fps=GameOptions.find(GameOptions.FPS);
        GameMenu.Screen screen=new GameMenu.Screen(getString(R.string.options_title));
        if(!touchControls.isEditing())
            screen.add(getString(R.string.edit_layout)).activate=()->{menu.close();touchControls.startEditing();};
        // Only while driving: the game draws its HUD only then.
        if(!touchControls.isEditing()&&touchControls.isRacing()&&!hudMode.isEmpty()&&!hudKey.isEmpty())
            screen.add(getString(R.string.hud_layout)).activate=()->{menu.close();startHudEditing();};
        screen.add(getString(R.string.controller_section)).activate=this::openController;
        GameMenu.Item vibration=screen.add(getString(R.string.rumble));
        int[] rumbleNames={R.string.rumble_off,R.string.rumble_auto,R.string.rumble_controller,R.string.rumble_phone,R.string.rumble_both};
        vibration.value=()->getString(rumbleNames[rumbleMode]);
        vibration.left=()->{rumbleMode=(rumbleMode+Rumble.MODES-1)%Rumble.MODES;saveRumble();};
        vibration.right=()->{rumbleMode=(rumbleMode+1)%Rumble.MODES;saveRumble();};
        GameMenu.Item vibrationStrength=screen.add(getString(R.string.rumble_strength));
        vibrationStrength.visible=()->rumbleMode!=Rumble.OFF;
        vibrationStrength.amount=()->(rumbleStrength-.2f)/.8f;   // 20% to 100%
        vibrationStrength.setAmount=v->{rumbleStrength=.2f+.8f*Math.max(0,Math.min(1,v));saveRumble();};
        GameMenu.Item style=screen.add(getString(R.string.style_title));
        style.value=()->styleNames[indexOf(styles,touchControls.style())];
        style.left=()->touchControls.setStyle(styles[(indexOf(styles,touchControls.style())+2)%3]);
        style.right=()->touchControls.setStyle(styles[(indexOf(styles,touchControls.style())+1)%3]);
        GameMenu.Item language=screen.add(getString(R.string.language));
        language.value=()->{String name=OVERLAY_LANGUAGES[overlayLanguageIndex()][1];return name!=null?name:getString(R.string.language_system);};
        language.left=()->setOverlayLanguage((overlayLanguageIndex()+OVERLAY_LANGUAGES.length-1)%OVERLAY_LANGUAGES.length);
        language.right=()->setOverlayLanguage((overlayLanguageIndex()+1)%OVERLAY_LANGUAGES.length);
        if(tiltSensor!=null){
            GameMenu.Item tilt=screen.add(getString(R.string.option_tilt));
            tilt.value=()->getString(tiltEnabled?R.string.yes:R.string.no);
            tilt.left=tilt.right=()->{tiltEnabled=!tiltEnabled;saveTilt();updateTiltSensor();};
            GameMenu.Item sensitivity=screen.add(getString(R.string.tilt_sensitivity_row));
            sensitivity.amount=()->(tiltSensitivity-1)/3f;   // 1x to 4x
            sensitivity.visible=()->tiltEnabled;
            sensitivity.setAmount=v->{tiltSensitivity=Math.round((1+3*Math.max(0,Math.min(1,v)))*10)/10f;saveTilt();};
            GameMenu.Item invert=screen.add(getString(R.string.tilt_invert));
            invert.value=()->getString(tiltInvert?R.string.yes:R.string.no);
            invert.left=invert.right=()->{tiltInvert=!tiltInvert;saveTilt();};
        }
        GameMenu.Item visibility=screen.add(getString(R.string.controls_opacity));
        visibility.amount=()->(touchControls.opacity()-.2f)/.8f;
        visibility.setAmount=v->touchControls.setOpacity(.2f+.8f*Math.max(0,Math.min(1,v)));
        // Render resolution: the game takes it at start, so a change asks to restart (frame generation works
        // at this size too, so a lower one lightens both).
        GameOptions.Option resolution=GameOptions.find(GameOptions.RESOLUTION);
        GameMenu.Item size=screen.add(getString(R.string.render_resolution));
        size.value=()->{String v=GameOptions.get(this,GameOptions.RESOLUTION);return v.equals("720")?"720p":v+"%";};
        Runnable[] resize=new Runnable[2];
        for(int d=0;d<2;d++){int by=d==0?resolution.values.length-1:1;resize[d]=()->{
            String value=resolution.values[(indexOf(resolution.values,GameOptions.get(this,GameOptions.RESOLUTION))+by)%resolution.values.length];
            GameOptions.set(this,GameOptions.RESOLUTION,value);
            menu.ask(getString(R.string.render_resolution_restart),new String[]{getString(R.string.restart),getString(R.string.later)},1,
                    b->{if(b==0)restartGame();});};}
        size.left=resize[0];size.right=resize[1];
        GameMenu.Item generation=screen.add(getString(R.string.frame_generation));
        // Without Lossless.dll (the builder's row left empty, none on the phone) the row is greyed out.
        generation.enabled=()->frameGenerationReady;
        generation.value=()->!frameGenerationReady?getString(R.string.frame_generation_missing)
                :frameGeneration<=1?getString(R.string.telemetry_off):frameGeneration+"×";
        if(frameGenerationReady){
            generation.left=()->setFrameGeneration(frameGeneration<=1?3:frameGeneration-1,frameGenerationPerformance);
            generation.right=()->setFrameGeneration(frameGeneration>=3?1:frameGeneration+1,frameGenerationPerformance);
        }
        GameMenu.Item lighter=screen.add(getString(R.string.frame_generation_performance));
        lighter.visible=()->frameGenerationReady&&frameGeneration>1;
        lighter.value=()->getString(frameGenerationPerformance?R.string.yes:R.string.no);
        lighter.left=lighter.right=()->setFrameGeneration(frameGeneration,!frameGenerationPerformance);
        GameMenu.Item flow=screen.add(getString(R.string.frame_generation_flow));
        int[] flows={100,75,50};
        flow.visible=()->frameGenerationReady&&frameGeneration>1;
        flow.value=()->frameGenerationFlow+"%";
        flow.left=()->{frameGenerationFlow=flows[(indexOfInt(flows,frameGenerationFlow)+flows.length-1)%flows.length];setFrameGeneration(frameGeneration,frameGenerationPerformance);};
        flow.right=()->{frameGenerationFlow=flows[(indexOfInt(flows,frameGenerationFlow)+1)%flows.length];setFrameGeneration(frameGeneration,frameGenerationPerformance);};
        GameMenu.Item turbo=screen.add(getString(R.string.gpu_turbo));
        turbo.value=()->getString(gpuTurbo?R.string.gpu_turbo_auto:R.string.telemetry_off);
        turbo.left=turbo.right=()->{gpuTurbo=!gpuTurbo;nativeGpuTurbo(gpuTurbo);
            getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putBoolean("gputurbo.auto",gpuTurbo).apply();};
        GameMenu.Item frames=screen.add(getString(R.string.option_fps));
        frames.visible=()->!(frameGenerationReady&&frameGeneration>1);   // held at the screen's rate / N then
        frames.value=()->{String v=GameOptions.get(this,GameOptions.FPS);return v.equals("0")?getString(R.string.fps_unlimited):v+" FPS";};
        Runnable[] step=new Runnable[2];
        for(int d=0;d<2;d++){int by=d==0?fps.values.length-1:1;step[d]=()->{
            String value=fps.values[(indexOf(fps.values,GameOptions.get(this,GameOptions.FPS))+by)%fps.values.length];
            GameOptions.set(this,GameOptions.FPS,value);nativeFrameLimit(Integer.parseInt(value));};}
        frames.left=step[0];frames.right=step[1];
        GameMenu.Item stats=screen.add(getString(R.string.telemetry));
        int[] levelNames={R.string.telemetry_off,R.string.telemetry_fps,R.string.telemetry_temperatures,R.string.telemetry_full};
        stats.value=()->getString(levelNames[telemetryLevel()]);
        stats.left=()->showTelemetry((telemetryLevel()+3)%4);
        stats.right=()->showTelemetry((telemetryLevel()+1)%4);
        int[] cornerNames={R.string.corner_top_left,R.string.corner_top_right,R.string.corner_bottom_left,R.string.corner_bottom_right};
        GameMenu.Item arrangement=screen.add(getString(R.string.telemetry_layout));
        arrangement.visible=()->telemetryLevel()!=TelemetryView.OFF;
        arrangement.value=()->getString(telemetryStacked()?R.string.telemetry_stacked:R.string.telemetry_line);
        arrangement.left=arrangement.right=()->setTelemetryStacked(!telemetryStacked());
        GameMenu.Item corner=screen.add(getString(R.string.telemetry_corner));
        corner.visible=()->telemetryLevel()!=TelemetryView.OFF;
        corner.value=()->getString(cornerNames[telemetryCorner()]);
        corner.left=()->setTelemetryCorner((telemetryCorner()+3)%4);
        corner.right=()->setTelemetryCorner((telemetryCorner()+1)%4);
        // Free-roam multiplayer (cpp/roam): Off is the original game; a relay takes effect at once.
        String[] relayNames={getString(R.string.roam_off),"nfsu2.xyz"};
        GameMenu.Item roam=screen.add(getString(R.string.roam_title));
        roam.value=()->relayNames[RoamLink.relay()];
        roam.left=()->{RoamLink.setRelay(RoamLink.relay()==RoamLink.OFF?RoamLink.XYZ:RoamLink.OFF,true);menu.refresh();};
        roam.right=roam.left;
        GameMenu.Item roamState=screen.add(getString(R.string.roam_state));
        roamState.visible=()->RoamLink.relay()!=RoamLink.OFF;
        roamState.value=()->RoamLink.status(this);
        GameMenu.Item roamCars=screen.add(getString(R.string.roam_cars));
        roamCars.visible=()->RoamLink.relay()!=RoamLink.OFF;
        roamCars.value=()->getString(RoamLink.solid()?R.string.roam_cars_solid:R.string.roam_cars_ghost);
        roamCars.left=roamCars.right=()->{RoamLink.setSolid(!RoamLink.solid());menu.refresh();};
        // the session's size: even numbers 2 to 64, one step per pad press
        GameMenu.Item roamPlayers=screen.add(getString(R.string.roam_session));
        roamPlayers.visible=()->RoamLink.relay()!=RoamLink.OFF;
        int playerSteps=(RoamLink.PLAYERS_MAX-RoamLink.PLAYERS_MIN)/2;
        roamPlayers.value=()->Integer.toString(RoamLink.players());
        roamPlayers.amount=()->(RoamLink.players()-RoamLink.PLAYERS_MIN)/(2f*playerSteps);
        roamPlayers.setAmount=v->RoamLink.setPlayers(RoamLink.PLAYERS_MIN+2*Math.round(Math.max(0,Math.min(1,v))*playerSteps));
        roamPlayers.step=1f/playerSteps;
        screen.add(getString(R.string.option_save_layout)).activate=this::promptLayoutName;
        screen.add(getString(R.string.option_load_layout)).activate=this::showLayouts;
        // Leaving the game from here (the system gesture is the only other way); the activity's end kills its process.
        screen.add(getString(R.string.exit_game)).activate=()->menu.ask(getString(R.string.ask_exit_game),
                new String[]{getString(R.string.exit),getString(R.string.cancel)},1,b->{if(b==0){menu.close();finish();}});
        screen.buttons=new String[]{getString(R.string.back)};
        screen.pressed=b->menu.close();
        return screen;
    }
    // Physical controller buttons while driving (gamepad_input.h, GamepadInput::Action order): the action's
    // label and its default button (GamepadInput::Button: A 0, B 1, X 2, Y 3, L1 4, R1 5, L2 6, R2 7,
    // L3 10, R3 11). Android names the PlayStation pad's cross A, circle B, square X, triangle Y.
    private static final int[] PAD_ACTIONS={R.string.pad_gas,R.string.pad_brake,R.string.pad_handbrake,R.string.pad_camera,
            R.string.pad_shift_down,R.string.pad_shift_up,R.string.pad_nitrous,R.string.pad_look_back,R.string.pad_sms,
            R.string.pad_map,R.string.pad_pause,R.string.pad_engage};
    // Start 8, Select 9, d-pad up 12, down 13, left 14, right 15.
    // The last one, Engage, is Enter: into the garage, shop or race under the marker.
    private static final int[] PAD_DEFAULTS={7,6,1,3,4,5,0,2,15,9,8,12};
    private static final int[] PAD_BUTTONS={0,1,2,3,4,5,6,7,10,11,8,9,12,13,14,15,-1};   // the order the arrows step through
    private final int[] padActions=PAD_DEFAULTS.clone();
    private static native void nativeGamepadActions(int[] buttons);
    private void loadPadActions(String saved){
        String[] parts=saved.split(",");
        int[] loaded=PAD_DEFAULTS.clone();
        if(parts.length<=PAD_DEFAULTS.length&&!saved.isEmpty())try{   // older saves: the actions added since keep their defaults
            for(int i=0;i<parts.length;i++){int b=Integer.parseInt(parts[i].trim());for(int known:PAD_BUTTONS)if(known==b)loaded[i]=b;}
        }catch(NumberFormatException broken){loaded=PAD_DEFAULTS.clone();}
        System.arraycopy(loaded,0,padActions,0,loaded.length);
        nativeGamepadActions(padActions);
    }
    private void savePadActions(){
        StringBuilder value=new StringBuilder();
        for(int b:padActions)value.append(value.length()==0?"":",").append(b);
        getSharedPreferences("touch_layouts_v1",MODE_PRIVATE).edit().putString("pad.actions",value.toString()).apply();
        nativeGamepadActions(padActions);
    }
    /** One button does one thing: taking a button another action has gives that action this one's old button. */
    private void assignPadButton(int action,int button){
        if(button>=0)for(int other=0;other<padActions.length;other++)if(other!=action&&padActions[other]==button)padActions[other]=padActions[action];
        padActions[action]=button;
        savePadActions();
    }
    private String padButtonName(int button){
        if(button<0)return getString(R.string.pad_none);
        boolean playstation="playstation".equals(touchControls.style());
        switch(button){
            case 0:return playstation?getString(R.string.pad_cross):"A";
            case 1:return playstation?getString(R.string.pad_circle):"B";
            case 2:return playstation?getString(R.string.pad_square):"X";
            case 3:return playstation?getString(R.string.pad_triangle):"Y";
            case 4:return playstation?"L1":"LB";
            case 5:return playstation?"R1":"RB";
            case 6:return playstation?"L2":"LT";
            case 7:return playstation?"R2":"RT";
            case 8:return playstation?"Options":"Menu";
            case 9:return playstation?"Share":"View";
            case 10:return playstation?"L3":"LS";
            case 11:return playstation?"R3":"RS";
            case 12:return getString(R.string.pad_dpad_up);
            case 13:return getString(R.string.pad_dpad_down);
            case 14:return getString(R.string.pad_dpad_left);
            default:return getString(R.string.pad_dpad_right);
        }
    }
    private static native void nativePadCapture(boolean start);
    private static native int nativePadCaptured();
    /** Tapping an action waits for the button pressed on the controller (main.cpp, capturePad); Cancel or
     *  leaving the game stops waiting. */
    private void capturePadButton(int action){
        padCapture(true);
        menu.ask(getString(R.string.pad_press,getString(PAD_ACTIONS[action])),new String[]{getString(R.string.cancel)},0,b->padCapture(false));
        touchControls.postDelayed(new Runnable(){
            @Override public void run(){
                if(!menu.dialogOpen()){padCapture(false);return;}
                int button=nativePadCaptured();
                if(button<0){touchControls.postDelayed(this,40);return;}
                padCapture(false);
                assignPadButton(action,button);
                menu.dismissDialog();
            }
        },40);
    }
    /** Everything about physical pads in one section: the button map, and the per-pad vibration controls
     *  that show only while such a pad is connected (handles and triggers, DualSense adaptive triggers). */
    private void openController(){
        GameMenu.Screen screen=new GameMenu.Screen(getString(R.string.controller_section));
        screen.add(getString(R.string.pad_buttons)).activate=this::openPadButtons;
        // Per-motor power, shown while a pad with motors is connected (Xbox One / Series style: handles and triggers).
        GameMenu.Item handles=screen.add(getString(R.string.rumble_handles));
        handles.visible=()->(rumbleMode==Rumble.AUTO||rumbleMode==Rumble.CONTROLLER||rumbleMode==Rumble.BOTH)&&rumble!=null&&rumble.padHasMotors();
        handles.amount=()->rumbleHandles;
        handles.setAmount=v->{rumbleHandles=Math.max(0,Math.min(1,v));saveRumble();};
        GameMenu.Item triggers=screen.add(getString(R.string.rumble_triggers));
        triggers.visible=()->(rumbleMode==Rumble.AUTO||rumbleMode==Rumble.CONTROLLER||rumbleMode==Rumble.BOTH)&&rumble!=null&&rumble.padHasTriggers();
        triggers.amount=()->rumbleTriggers;
        triggers.setAmount=v->{rumbleTriggers=Math.max(0,Math.min(1,v));saveRumble();};
        // DualSense adaptive triggers (resistance and shake), independent of the vibration mode; empty bar: off.
        GameMenu.Item adaptive=screen.add(getString(R.string.rumble_adaptive));
        adaptive.visible=()->rumble!=null&&rumble.padHasAdaptiveTriggers();
        adaptive.amount=()->rumbleAdaptive;
        adaptive.setAmount=v->{rumbleAdaptive=Math.max(0,Math.min(1,v));saveRumble();};
        // The DualSense speaker (the game's SMS sound), while its audio stream is ours; empty bar: silent.
        GameMenu.Item speaker=screen.add(getString(R.string.pad_speaker));
        speaker.visible=()->dualSenseUsb!=null&&dualSenseUsb.hasHaptics();
        speaker.value=()->getString(padSpeakerOn?R.string.pad_speaker_on:R.string.telemetry_off);
        speaker.left=speaker.right=()->{padSpeakerOn=!padSpeakerOn;saveRumble();};
        GameMenu.Item volume=screen.add(getString(R.string.pad_speaker_volume));
        volume.visible=()->padSpeakerOn&&dualSenseUsb!=null&&dualSenseUsb.hasHaptics();
        volume.amount=()->padSpeaker;
        volume.setAmount=v->{padSpeaker=Math.max(0,Math.min(1,v));saveRumble();};
        screen.buttons=new String[]{getString(R.string.back)};
        screen.pressed=b->openOptions();
        menu.open(screen,this::updateTiltSensor);
    }
    private void openPadButtons(){
        GameMenu.Screen screen=new GameMenu.Screen(getString(R.string.pad_buttons));
        for(int a=0;a<PAD_ACTIONS.length;a++){
            int action=a;
            GameMenu.Item item=screen.add(getString(PAD_ACTIONS[action]));
            item.value=()->padButtonName(padActions[action]);
            item.activate=()->capturePadButton(action);
            item.left=()->assignPadButton(action,PAD_BUTTONS[(indexOfInt(PAD_BUTTONS,padActions[action])+PAD_BUTTONS.length-1)%PAD_BUTTONS.length]);
            item.right=()->assignPadButton(action,PAD_BUTTONS[(indexOfInt(PAD_BUTTONS,padActions[action])+1)%PAD_BUTTONS.length]);
        }
        screen.add(getString(R.string.pad_defaults)).activate=()->{System.arraycopy(PAD_DEFAULTS,0,padActions,0,PAD_DEFAULTS.length);savePadActions();};
        screen.buttons=new String[]{getString(R.string.back)};
        screen.pressed=b->openController();
        menu.open(screen,this::updateTiltSensor);
    }
    private void promptLayoutName(){
        GameMenu.prompt(this,getString(touchControls.isRacing()?R.string.layout_save_driving:R.string.layout_save_menu),
                getString(R.string.layout_name_hint),24,new String[]{getString(R.string.save),getString(R.string.cancel)},(button,name)->{
                    if(button!=0)return;
                    if(name.isEmpty()){menu.ask(getString(R.string.layout_type_name),new String[]{getString(R.string.ok)},0,null);return;}
                    boolean saved=touchControls.saveNamedLayout(name);
                    menu.ask(saved?getString(R.string.layout_saved,name):getString(R.string.layout_save_failed),new String[]{getString(R.string.ok)},0,null);
                });
    }
    private void showLayouts(){
        java.util.ArrayList<String> names=touchControls.layoutNames();
        if(names.isEmpty()){menu.ask(getString(R.string.layout_none_saved),new String[]{getString(R.string.ok)},0,null);return;}
        GameMenu.Screen list=new GameMenu.Screen(getString(R.string.layout_load_title));
        for(String name:names)list.add(name).activate=()->{
            if(touchControls.loadNamedLayout(name))openOptions();
            else menu.ask(getString(R.string.layout_load_failed),new String[]{getString(R.string.ok)},0,null);
        };
        list.buttons=new String[]{getString(R.string.back)};
        list.pressed=b->openOptions();
        menu.open(list,this::updateTiltSensor);
    }
    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }
    private DirectTyping typing;
    private boolean swallowTap;
    /** Keyboard button: the system keyboard slides up and types straight into the game's text field;
     *  pressing it again (or Enter/Done on the keyboard) puts the keyboard away. */
    private void showTextInput() {
        android.view.inputmethod.InputMethodManager ime=
                (android.view.inputmethod.InputMethodManager)getSystemService(INPUT_METHOD_SERVICE);
        if(typing==null){
            typing=new DirectTyping(this,new DirectTyping.Sink(){
                @Override public void characters(int[] codes){nativeTypeChars(codes);}
                @Override public void enter(){
                    nativeKey(0x1c,true);typing.postDelayed(()->nativeKey(0x1c,false),80);hideTyping();
                }
            });
            addContentView(typing,new ViewGroup.LayoutParams(1,1));
        }
        if(typing.hasFocus()){hideTyping();return;}
        showTyping();
    }
    private void showTyping(){
        if(typing==null){showTextInput();return;}
        android.view.inputmethod.InputMethodManager ime=
                (android.view.inputmethod.InputMethodManager)getSystemService(INPUT_METHOD_SERVICE);
        boolean focused=typing.requestFocus();
        typing.post(()->{
            // The touch landed on the controls popup, not this window, so ask firmly: the IME otherwise
            // treats an implicit request without a touch on the target as optional.
            boolean shown=ime.showSoftInput(typing,android.view.inputmethod.InputMethodManager.SHOW_FORCED);
            if(Build.VERSION.SDK_INT>=30){android.view.WindowInsetsController insets=getWindow().getInsetsController();
                if(insets!=null)insets.show(android.view.WindowInsets.Type.ime());}
            android.util.Log.i("NFSU2","Typing: keyboard requested, focus="+focused+" shown="+shown);
        });
    }
    private void hideTyping(){
        if(typing==null)return;
        ((android.view.inputmethod.InputMethodManager)getSystemService(INPUT_METHOD_SERVICE))
                .hideSoftInputFromWindow(typing.getWindowToken(),0);
        typing.clearFocus();
    }
    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        // NativeActivity asks for adjustResize; the keyboard must slide over the game, not shrink it.
        getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING);
        getWindow().getDecorView().addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
            if (right - left > 0 && bottom - top > 0 && (right - left != oldRight - oldLeft || bottom - top != oldBottom - oldTop))
                nativeWindowSize(right - left, bottom - top);
        });
        inputManager=(android.hardware.input.InputManager)getSystemService(INPUT_SERVICE);
        tiltSensors=(android.hardware.SensorManager)getSystemService(SENSOR_SERVICE);
        tiltSensor=tiltSensors==null?null:tiltSensors.getDefaultSensor(android.hardware.Sensor.TYPE_ACCELEROMETER);
        android.content.SharedPreferences options=getSharedPreferences("touch_layouts_v1",MODE_PRIVATE);
        tiltEnabled=options.getBoolean("tilt.enabled",false);tiltInvert=options.getBoolean("tilt.invert",false);
        tiltSensitivity=options.getFloat("tilt.sensitivity",1);
        overlayLanguage=options.getString("overlay.language","");
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        android.view.Display display=getWindowManager().getDefaultDisplay();
        android.view.Display.Mode current=display.getMode();float refresh=60;
        for(android.view.Display.Mode mode:display.getSupportedModes())
            if(mode.getPhysicalWidth()==current.getPhysicalWidth()&&mode.getPhysicalHeight()==current.getPhysicalHeight())
                refresh=Math.max(refresh,mode.getRefreshRate());
        android.view.WindowManager.LayoutParams windowParams=getWindow().getAttributes();
        windowParams.preferredRefreshRate=Math.min(120,refresh);getWindow().setAttributes(windowParams);
        // Launcher options travel as extras; a direct start (adb, recents) falls back to the saved ones.
        Intent launch = getIntent();
        DisplayMetrics metrics = new DisplayMetrics(); getWindowManager().getDefaultDisplay().getRealMetrics(metrics);
        int[] size = GameOptions.renderSize(this, Math.max(metrics.widthPixels, metrics.heightPixels),
                Math.min(metrics.widthPixels, metrics.heightPixels));
        String resolution = GameOptions.get(this, GameOptions.RESOLUTION);
        nativeResolution(launch.getIntExtra("renderWidth", size[0]), launch.getIntExtra("renderHeight", size[1]),
                resolution.equals("720") ? 0 : Integer.parseInt(resolution));
        String language = launch.getStringExtra("language");
        nativeLanguage(language != null ? language : GameOptions.language(this));
        nativeFrameLimit(launch.getIntExtra("frameCap", Integer.parseInt(GameOptions.get(this, GameOptions.FPS))));
        // Before the game makes its Vulkan device: the shared images need extensions on it.
        screenRefresh=Math.round(Math.min(120,refresh));
        java.io.File losslessDll=new java.io.File(android.os.Environment.getExternalStorageDirectory(),"nfsu2/Lossless.dll");
        if(!losslessDll.isFile())losslessDll=bundledLosslessDll();
        frameGenerationReady=losslessDll.isFile()&&nativeFrameGenerationPrepare(losslessDll.getPath());
        frameGeneration=options.getInt("framegen.multiplier",1);
        frameGenerationPerformance=options.getBoolean("framegen.performance",false);
        frameGenerationFlow=options.getInt("framegen.flow",100);
        gpuTurbo=options.getBoolean("gputurbo.auto",true);
        rumbleMode=Math.max(0,Math.min(Rumble.MODES-1,options.getInt("rumble.mode",Rumble.AUTO)));
        rumbleStrength=options.getFloat("rumble.strength",1f);
        rumbleHandles=options.getFloat("rumble.handles",1f);rumbleTriggers=options.getFloat("rumble.triggers",.2f);
        rumbleAdaptive=options.getFloat("rumble.adaptive",.6f);
        padSpeaker=options.getFloat("pad.speaker",1f);padSpeakerOn=options.getBoolean("pad.speaker.on",true);
        DualSenseUsb.speakerVolume(padSpeakerOn?padSpeaker:0);
        xboxUsb=new XboxUsb(this,this::updateGamepads);
        dualSenseUsb=new DualSenseUsb(this,this::updateGamepads);
        gameSirUsb=new GameSirPad(this,this::updateGamepads);
        rumble=new Rumble(this,xboxUsb,dualSenseUsb,gameSirUsb);rumble.setPeaks(rumbleHandles,rumbleTriggers);rumble.setAdaptive(rumbleAdaptive);
        nativeGpuTurbo(gpuTurbo);
        loadPadActions(options.getString("pad.actions",""));
        if(frameGenerationReady&&frameGeneration>1)applyFrameGeneration();
        nativeWidescreen(launch.getBooleanExtra("widescreen", GameOptions.get(this, GameOptions.WIDESCREEN).equals("on")));
        String server = launch.getStringExtra("onlineServer");
        nativeOnlineServer(GameOptions.validServer(server) ? server : GameOptions.onlineServer(this));
        RoamLink.start(this);
        nativeMinimapTop(launch.getBooleanExtra("minimapTop", GameOptions.get(this, GameOptions.MINIMAP).equals("top")));
        nativeBackBuffers(launch.getIntExtra("backBuffers", Integer.parseInt(GameOptions.get(this, GameOptions.LATENCY))));
        nativeCpuTextures(launch.getBooleanExtra("cpuTextures", GameOptions.get(this, GameOptions.TEXTURES).equals("cpu")));
        String[] loader = launch.getStringArrayExtra("driverLoader");
        if (loader == null || loader.length != 4) loader = GpuDrivers.loaderArguments(this);
        nativeGpuDriver(loader[0], loader[1], loader[2], loader[3]);
        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setBackgroundColor(0xb0000000);
        status.setTextSize(18);
        status.setPadding(24, 16, 24, 16);
        status.setText(R.string.status_checking);
        // NativeActivity gives its main window surface to Vulkan; use a separate
        // non-interactive popup surface for the diagnostic text.
        statusWindow = new PopupWindow(status, ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, false);
        statusWindow.setTouchable(false);
        touchControls = new RacingControlsView(this, this::setTouchKey, this::showTextInput,this::openOptions,
                ()->menu!=null&&menu.isOpen()||GameMenu.promptOpen);
        menu = new GameMenu(this);
        menu.padGlyph=()->padGlyph;
        telemetry = new TelemetryView(this);
        // Tapping the game's text field slides the system keyboard up to type straight into it.
        // The game treats a click on its text field as confirming it, so that tap is kept from the game:
        // the whole gesture (down, moves, up) only brings the keyboard up. Once the keyboard is out,
        // taps reach the game again (its buttons, or a click to confirm).
        touchControls.setPointer((x,y,phase)->{
            if(phase==0&&nativeMovieSkip()){swallowTap=true;skipTap=true;return;}
            if(phase==0){swallowTap=nativeTextFieldActive()&&(typing==null||!typing.hasFocus());skipTap=false;}
            if(swallowTap){if(phase==0&&!skipTap)showTyping();return;}
            nativePointer(x,y,phase);
        });
        // The menus share the controls' window: drawn over them, and invisible to touches while closed.
        android.widget.FrameLayout overlay = new android.widget.FrameLayout(this);
        overlay.addView(touchControls, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        overlay.addView(telemetry, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        overlay.addView(menu, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        telemetry.setLevel(telemetryLevel());telemetry.setCorner(telemetryCorner());telemetry.setStacked(telemetryStacked());
        telemetry.setVisibility(telemetryLevel()!=TelemetryView.OFF?android.view.View.VISIBLE:android.view.View.GONE);
        controlsWindow = new PopupWindow(overlay, ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT, false);
        controlsWindow.setClippingEnabled(false);
        // A non-focusable popup is stacked above the soft keyboard and would take its taps (they reached the
        // game as mouse clicks, confirming the text field); keep it below the keyboard and never resized by it.
        controlsWindow.setInputMethodMode(PopupWindow.INPUT_METHOD_NEEDED);
        controlsWindow.setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING);
    }
    private boolean padPointer;
    /** While a pad's touchpad is paired the game holds the pointer: its swipes and clicks go nowhere
     *  instead of to the phone (the touch screen is not a pointer and still works). Lost with the
     *  window's focus (a prompt, the system), taken back when it returns. */
    private void updatePadPointer(){
        android.view.View view=getWindow().getDecorView();
        view.setOnCapturedPointerListener((v,e)->true);
        if(padPointer&&hasWindowFocus()){if(!view.hasPointerCapture())view.requestPointerCapture();}
        else if(view.hasPointerCapture())view.releasePointerCapture();
    }
    public void setStatus(String message) {
        android.util.Log.i("NFSU2", "Status: " + message);
    }
    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        updatePadPointer();
        if(!focused) {
            if(touchControls!=null)touchControls.releaseAll();
            setTiltKeys(false,false);
            // A name prompt holds the focus over the menu: the controls' window (with the menu) stays.
            if(controlsWindow!=null&&!GameMenu.promptOpen)controlsWindow.dismiss();
        }
        if(focused){
            if(Build.VERSION.SDK_INT>=30){
                android.view.WindowInsetsController insets=getWindow().getInsetsController();
                if(insets!=null){insets.hide(android.view.WindowInsets.Type.systemBars());
                    insets.setSystemBarsBehavior(android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);}
            }else getWindow().getDecorView().setSystemUiVisibility(android.view.View.SYSTEM_UI_FLAG_FULLSCREEN |
                    android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
        if (focused && foreground && statusWindow != null && !statusHidden && !statusWindow.isShowing()) {
            statusWindow.showAtLocation(getWindow().getDecorView(), Gravity.TOP | Gravity.START, 0, 0);
        }
        if (focused && foreground && controlsWindow != null && !controlsWindow.isShowing()) {
            controlsWindow.showAtLocation(getWindow().getDecorView(), Gravity.TOP | Gravity.START, 0, 0);
        }
    }
    // LAN games announce and discover themselves with UDP broadcasts on port 9999;
    // without this lock many devices drop incoming Wi-Fi broadcasts to save power.
    private android.net.wifi.WifiManager.MulticastLock lanBroadcasts;
    private void holdLanBroadcasts(boolean hold) {
        if (lanBroadcasts == null) {
            android.net.wifi.WifiManager wifi = (android.net.wifi.WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
            if (wifi == null) return;
            lanBroadcasts = wifi.createMulticastLock("nfsu2-lan");
            lanBroadcasts.setReferenceCounted(false);
        }
        if (hold) lanBroadcasts.acquire(); else lanBroadcasts.release();
    }
    @Override protected void onPause() {
        foreground=false;
        powerHandler.removeCallbacks(powerSample);
        holdLanBroadcasts(false);
        updateTiltSensor();
        if(inputManager!=null)inputManager.unregisterInputDeviceListener(gamepadListener);
        if (statusWindow != null) statusWindow.dismiss();
        if (touchControls != null) {touchControls.removeCallbacks(updateControlMode);touchControls.removeCallbacks(rumbleTick);touchControls.releaseAll();}
        if (rumble != null) rumble.stop();
        if (xboxUsb != null) xboxUsb.stop();
        if (dualSenseUsb != null) dualSenseUsb.stop();
        if (gameSirUsb != null) gameSirUsb.stop();
        if (controlsWindow != null) controlsWindow.dismiss();
        super.onPause();
    }
    @Override protected void onResume() {
        super.onResume();
        foreground=true;
        if(powerLogEnabled()){powerHandler.removeCallbacks(powerSample);powerHandler.post(powerSample);}
        holdLanBroadcasts(true);
        updateTiltSensor();
        if(inputManager!=null){inputManager.registerInputDeviceListener(gamepadListener,null);updateGamepads();}
        if(xboxUsb!=null)xboxUsb.start();
        if(dualSenseUsb!=null)dualSenseUsb.start();
        if(gameSirUsb!=null)gameSirUsb.start();
        if(touchControls!=null) {touchControls.removeCallbacks(updateControlMode);touchControls.post(updateControlMode);
            touchControls.removeCallbacks(rumbleTick);touchControls.post(rumbleTick);}
        if(telemetry!=null){telemetry.removeCallbacks(telemetrySample);telemetry.post(telemetrySample);}
        boolean allowed = Build.VERSION.SDK_INT >= 30
                ? Environment.isExternalStorageManager()
                : checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
                    && checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
        if (!allowed && !requested) {
            requested = true;
            Toast.makeText(this, R.string.storage_access, Toast.LENGTH_LONG).show();
            if (Build.VERSION.SDK_INT >= 30) {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
            } else {
                requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE}, 1);
            }
        }
    }
    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        // NativeActivity may stay resumed when a runtime permission dialog closes.
        if (code == 1 && results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED) recreate();
        if (code == 7 && gameSirUsb != null) gameSirUsb.devicesChanged();   // Bluetooth, for the GameSir motors
    }
    @Override protected void onDestroy() {
        super.onDestroy();
        // Each launch uses a fresh guest machine in the dedicated :game process.
        android.os.Process.killProcess(android.os.Process.myPid());
    }
}
