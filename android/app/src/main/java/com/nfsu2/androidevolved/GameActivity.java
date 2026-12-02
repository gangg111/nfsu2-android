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
        if(scan==0x01&&(down?nativeTextFieldActive():escTyped)) {
            if(down){escTyped=true;nativeTypeChars(new int[]{27});hideTyping();}else escTyped=false;
            return;
        }
        touchKeys[scan]=down;sendCombinedKey(scan);
    }
    private boolean escTyped;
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
        boolean connected=false;
        java.util.ArrayList<Integer> accepted=new java.util.ArrayList<>();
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
            boolean pad=device.isExternal()&&(buttons||stick||keys);
            seen.append(seen.length()==0?"":"; ").append(device.getName()).append(" [").append(Integer.toHexString(sources))
                    .append(device.isExternal()?" external":" internal").append(pad?" pad":"").append(']');
            if(pad){connected=true;accepted.add(id);}
        }
        android.util.Log.i("NFS","Input devices: "+seen);
        // Only these devices may move the guest's stick or press its keys.
        int[] ids=new int[accepted.size()];for(int i=0;i<ids.length;++i)ids[i]=accepted.get(i);
        nativeGamepadDevices(ids);
        if(touchControls!=null)touchControls.setGamepadConnected(connected);
        nativeGamepadConnected(connected);
    }
    private final Runnable updateControlMode = new Runnable() {
        @Override public void run() {
            if(!foreground||touchControls==null)return;
            touchControls.setGameMode(nativeDrivingControls());
            nativeHudTargets(hudTargets);touchControls.setHudTargets(hudTargets);   // minimap, engage icon and SMS envelope, from the game
            // The game's text field closed (name confirmed, screen left): put the keyboard away too.
            boolean field=nativeTextFieldActive();
            if(textFieldActive&&!field)hideTyping();
            textFieldActive=field;
            // Playing on with the pad after a touch revealed the controls hides them again.
            if(nativeGamepadUsed())touchControls.gamepadUsed();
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
    private static native void nativeResolution(int width, int height);
    private static native void nativeFrameLimit(int framesPerSecond);
    private static native void nativeWidescreen(boolean enabled);
    private static native void nativeOnlineServer(String host);
    private static native void nativeGamepadConnected(boolean connected);
    private static native void nativeGamepadDevices(int[] ids);
    private static native void nativeMinimapTop(boolean top);
    private static native void nativeHudTargets(float[] out);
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
            telemetry.sample(nativePresentedFrames(),GameActivity::nativeFrameIntervals);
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
    private void openOptions(){
        String[] styles={"classic","xbox","playstation"};
        String[] styleNames={getString(R.string.style_classic_short),"Xbox","PlayStation"};
        GameOptions.Option fps=GameOptions.find(GameOptions.FPS);
        GameMenu.Screen screen=new GameMenu.Screen(getString(R.string.options_title));
        if(!touchControls.isEditing())
            screen.add(getString(R.string.edit_layout)).activate=()->{menu.close();touchControls.startEditing();};
        GameMenu.Item style=screen.add(getString(R.string.style_title));
        style.value=()->styleNames[indexOf(styles,touchControls.style())];
        style.left=()->touchControls.setStyle(styles[(indexOf(styles,touchControls.style())+2)%3]);
        style.right=()->touchControls.setStyle(styles[(indexOf(styles,touchControls.style())+1)%3]);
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
        GameMenu.Item frames=screen.add(getString(R.string.option_fps));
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
        screen.add(getString(R.string.option_save_layout)).activate=this::promptLayoutName;
        screen.add(getString(R.string.option_load_layout)).activate=this::showLayouts;
        // Leaving the game from here (the system gesture is the only other way); the activity's end kills its process.
        screen.add(getString(R.string.exit_game)).activate=()->menu.ask(getString(R.string.ask_exit_game),
                new String[]{getString(R.string.exit),getString(R.string.cancel)},1,b->{if(b==0){menu.close();finish();}});
        screen.buttons=new String[]{getString(R.string.back)};
        screen.pressed=b->menu.close();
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
        inputManager=(android.hardware.input.InputManager)getSystemService(INPUT_SERVICE);
        tiltSensors=(android.hardware.SensorManager)getSystemService(SENSOR_SERVICE);
        tiltSensor=tiltSensors==null?null:tiltSensors.getDefaultSensor(android.hardware.Sensor.TYPE_ACCELEROMETER);
        android.content.SharedPreferences options=getSharedPreferences("touch_layouts_v1",MODE_PRIVATE);
        tiltEnabled=options.getBoolean("tilt.enabled",false);tiltInvert=options.getBoolean("tilt.invert",false);
        tiltSensitivity=options.getFloat("tilt.sensitivity",1);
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
        nativeResolution(launch.getIntExtra("renderWidth", size[0]), launch.getIntExtra("renderHeight", size[1]));
        String language = launch.getStringExtra("language");
        nativeLanguage(language != null ? language : GameOptions.language(this));
        nativeFrameLimit(launch.getIntExtra("frameCap", Integer.parseInt(GameOptions.get(this, GameOptions.FPS))));
        nativeWidescreen(launch.getBooleanExtra("widescreen", GameOptions.get(this, GameOptions.WIDESCREEN).equals("on")));
        String server = launch.getStringExtra("onlineServer");
        nativeOnlineServer(GameOptions.validServer(server) ? server : GameOptions.onlineServer(this));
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
        touchControls = new RacingControlsView(this, this::setTouchKey, this::showTextInput,this::openOptions);
        menu = new GameMenu(this);
        telemetry = new TelemetryView(this);
        // Tapping the game's text field slides the system keyboard up to type straight into it.
        // The game treats a click on its text field as confirming it, so that tap is kept from the game:
        // the whole gesture (down, moves, up) only brings the keyboard up. Once the keyboard is out,
        // taps reach the game again (its buttons, or a click to confirm).
        touchControls.setPointer((x,y,phase)->{
            if(phase==0)swallowTap=nativeTextFieldActive()&&(typing==null||!typing.hasFocus());
            if(swallowTap){if(phase==0)showTyping();return;}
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
    public void setStatus(String message) {
        android.util.Log.i("NFSU2", "Status: " + message);
    }
    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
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
        if (touchControls != null) {touchControls.removeCallbacks(updateControlMode);touchControls.releaseAll();}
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
        if(touchControls!=null) {touchControls.removeCallbacks(updateControlMode);touchControls.post(updateControlMode);}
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
    }
    @Override protected void onDestroy() {
        super.onDestroy();
        // Each launch uses a fresh guest machine in the dedicated :game process.
        android.os.Process.killProcess(android.os.Process.myPid());
    }
}
