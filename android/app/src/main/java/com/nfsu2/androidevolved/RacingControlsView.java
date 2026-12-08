package com.nfsu2.androidevolved;

import android.content.Context;
import android.content.SharedPreferences;
import org.json.JSONObject;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import java.util.ArrayList;
import java.util.HashMap;

/**
 * On-screen controls drawn as icons, in the style of the MW port: round buttons, pedals and a steering
 * stick, no captions. One surface tracks independent fingers so steering and pedals can be held together.
 */
final class RacingControlsView extends View {
    interface Keys { void set(int scan, boolean down); }
    /** Touches outside every control drive the game's mouse: x/y as fractions of the view, phase 0 down, 1 move, 2 up. */
    interface Pointer { void touch(float x, float y, int phase); }
    // Special controls that do not map to a DirectInput scan code.
    private static final int MODE = -1, TEXT = -2, STICK = -3, EDIT = -5, GEARS = -6;
    private static final int ROUND = 0, PEDAL = 1, WHEEL = 2, SHIFTER = 3;
    // The gear shifter: one tall button, its upper half shifts up (Left Shift), the lower half down (Left Ctrl).
    private static final int SHIFT_UP = 0x2a, SHIFT_DOWN = 0x1d;
    private final Keys keys;
    private Pointer pointer;
    private int pointerId=-1;
    private float pointerX, pointerY;
    private final Runnable textInput;
    private final Runnable openOptions;   // the activity's options menu (GameMenu)
    private String style;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint toolbarText = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final ArrayList<Control> controls = new ArrayList<>();
    private final HashMap<Integer, Control> fingers = new HashMap<>();
    private boolean racing;
    private boolean lastGameMode;
    private boolean editing;
    // With a physical pad only the menu button shows, for 3 s after the last touch (or while the menu is open).
    private boolean padMenuShown, padMenuPress;
    private long padMenuUntil;
    private final java.util.function.BooleanSupplier menuOpen;
    private boolean gamepadConnected;
    private Control selected;
    private int dragPointer = -1;
    private float dragX, dragY;
    private final SharedPreferences layouts;
    private float scale;
    private float opacity;   // how visible the controls are while playing, 0.2 to 1 (the editor shows them fully)
    private static final int ACCENT = Color.rgb(255, 154, 50);
    private static final class Control {
        final RectF area;
        final String icon;
        final int scan, shape, color;
        final RectF original;
        String id;
        int held;
        int gearKey;      // the shifter: the key its press sends, by the half it started in
        boolean hidden;   // not drawn or touchable outside the editor
        float steering;
        Control(float x, float y, float w, float h, int shape, String icon, int scan, int color) {
            area = new RectF(x, y, x+w, y+h); original=new RectF(area); this.shape=shape; this.icon=icon; this.scan=scan; this.color=color;
        }
    }
    RacingControlsView(Context context, Keys keys, Runnable textInput, Runnable openOptions, java.util.function.BooleanSupplier menuOpen) {
        super(context); this.keys=keys; this.textInput=textInput; this.menuOpen=menuOpen;
        layouts=context.getSharedPreferences("touch_layouts_v1",Context.MODE_PRIVATE);
        style=layouts.getString("style","classic");this.openOptions=openOptions;
        opacity=Math.max(.2f,Math.min(1,layouts.getFloat("controls.opacity",1)));
        setContentDescription(context.getString(R.string.controls_description));
        setHapticFeedbackEnabled(true);
        line.setStyle(Paint.Style.STROKE);line.setStrokeCap(Paint.Cap.ROUND);line.setStrokeJoin(Paint.Join.ROUND);
        text.setTextAlign(Paint.Align.CENTER);text.setTypeface(Typeface.create("sans-serif-condensed",Typeface.BOLD));
        toolbarText.setTextAlign(Paint.Align.CENTER);toolbarText.setTypeface(GameMenu.font(context,true));
    }
    private void add(float x, float y, float size, String icon, int scan) {add(x,y,size,size,ROUND,icon,scan,0);}
    private void add(float x, float y, float w, float h, int shape, String icon, int scan, int color) {
        Control c=new Control(x,y,w,h,shape,icon,scan,color);
        // v2: icon layout; positions saved for the old captioned buttons do not apply.
        // The menu's pause sends Esc like its back button, so it gets its own id to be moved and hidden apart.
        c.id="v2."+(racing?"race."+(style.equals("classic")?"":style+"."):"menu.")+(!racing&&icon.equals("pause")?"pause":String.valueOf(scan));
        float factor=layouts.getFloat(c.id+".size",1);
        float sw=getWidth()/scale,sh=getHeight()/scale,cx=c.area.centerX(),cy=c.area.centerY();
        if(layouts.contains(c.id+".ex")) {   // distance from the nearest edge: same spot on every screen shape
            cx=fromEdge(layouts.getFloat(c.id+".ex",cx),sw);cy=fromEdge(layouts.getFloat(c.id+".ey",cy),sh);
        } else if(layouts.contains(c.id+".x")) {
            // Older layouts are fractions of a phone-shaped screen; on a squarer (unfolded) one keep their
            // distance from the nearest edge instead of stretching them over the taller screen.
            float rh=Math.min(sh,sw/2.2f);
            cx=layouts.getFloat(c.id+".x",.5f)*sw;
            cy=fromEdge(toEdge(layouts.getFloat(c.id+".y",.5f)*rh,rh),sh);
        }
        c.area.set(cx-w*factor/2,cy-h*factor/2,cx+w*factor/2,cy+h*factor/2);
        c.hidden=c.scan!=EDIT&&layouts.getBoolean(c.id+".hidden",false);
        clamp(c);controls.add(c);
    }
    private void clamp(Control c) {
        float w=getWidth()/scale,h=getHeight()/scale;
        float dx=c.area.left<4?4-c.area.left:c.area.right>w-4?w-4-c.area.right:0;
        float dy=c.area.top<4?4-c.area.top:c.area.bottom>h-4?h-4-c.area.bottom:0;
        c.area.offset(dx,dy);
    }
    @Override protected void onSizeChanged(int w,int h,int oldw,int oldh) { layoutControls(); }
    void setGameMode(boolean driving) {
        if(editing||lastGameMode==driving)return;
        lastGameMode=driving;racing=driving;layoutControls();
    }
    boolean isDriving() {return racing&&!editing&&!gamepadConnected;}
    /** A physical gamepad is connected: only the menu button, shown after a touch. */
    void setGamepadConnected(boolean connected) {
        if(gamepadConnected==connected)return;
        gamepadConnected=connected;
        releaseAll();padMenuPress=false;
        if(connected)showPadMenu();
        else{padMenuShown=false;removeCallbacks(padMenuTimer);}
        invalidate();
    }
    private void showPadMenu() {
        padMenuUntil=android.os.SystemClock.uptimeMillis()+3000;
        if(!padMenuShown){padMenuShown=true;invalidate();}
        removeCallbacks(padMenuTimer);postDelayed(padMenuTimer,250);
    }
    private final Runnable padMenuTimer=new Runnable() {
        @Override public void run() {
            if(!gamepadConnected){padMenuShown=false;invalidate();return;}
            long now=android.os.SystemClock.uptimeMillis();
            if(editing||menuOpen.getAsBoolean())padMenuUntil=now+3000;   // the 3 s count from closing it
            if(now<padMenuUntil){postDelayed(this,Math.min(250,padMenuUntil-now));return;}
            padMenuShown=false;padMenuPress=false;invalidate();
        }
    };
    private boolean onPadMenu(float x,float y) {
        for(Control c:controls)if(c.scan==EDIT){RectF r=new RectF(c.area);r.inset(-8,-8);return r.contains(x/scale,y/scale);}
        return false;
    }
    private static final int PEDAL_GREY = 0xFF141C26;   // gas and brake: the same dark fill as the round buttons
    private void layoutControls() {
        releaseAll(); controls.clear();selected=null;dragPointer=-1;
        if(getWidth()==0)return;
        scale=Math.min(getResources().getDisplayMetrics().density, getWidth()/820f);
        float w=getWidth()/scale, h=getHeight()/scale, bottom=h-20;
        add(w-62,16,46,"settings",EDIT);
        add(w-118,16,46,racing?"menu":"wheel",MODE);
        if(racing) {
            add(16,16,46,"pause",1);
            // Free-roam actions of the PC keyboard defaults (Opciones > Controles).
            add(72,16,46,"map",0x32);     // Mapa del mundo: M
            add(128,16,46,"sms",0x0f);    // Leer SMS: Tab
            add(184,16,46,"reset",0x13);  // Reiniciar coche: R
            if(style.equals("classic")) {
                add(20,bottom-92,92,"left",0xcb);
                add(124,bottom-92,92,"right",0xcd);
                add(228,bottom-66,62,"handbrake",0x39);
                add(34,bottom-230,58,128,SHIFTER,"shifter",GEARS,0);
                add(154,bottom-160,52,"camera",0x2e);
                add(w-110,bottom-150,90,150,PEDAL,"gas",0xc8,PEDAL_GREY);
                add(w-217,bottom-74,104,74,PEDAL,"brake",0xd0,PEDAL_GREY);   // wide, like a real brake pedal
            } else {
                boolean xbox=style.equals("xbox");
                add(24,bottom-160,160,160,WHEEL,"stick",STICK,0);
                add(w-106,bottom-150,86,150,PEDAL,"gas",0xc8,PEDAL_GREY);
                add(w-209,bottom-72,100,72,PEDAL,"brake",0xd0,PEDAL_GREY);
                add(w-252,bottom-178,58,xbox?"A":"×",0x39);
                add(w-186,bottom-238,58,xbox?"B":"○",0x38);
                add(w-318,bottom-238,58,xbox?"X":"□",0x2e);
                add(w-252,bottom-298,58,xbox?"Y":"△",0x30);
                add(40,bottom-292,56,120,SHIFTER,"shifter",GEARS,0);
            }
        } else {
            add(16,16,46,"pause",1);   // Esc, in the same spot as while driving
            float pad=60,cx=24+pad*1.5f,cy=bottom-pad*1.5f;
            add(cx-pad/2,cy-pad*1.5f,pad,"up",0xc8);
            add(cx-pad/2,cy+pad*.5f,pad,"down",0xd0);
            add(cx-pad*1.5f,cy-pad/2,pad,"left",0xcb);
            add(cx+pad*.5f,cy-pad/2,pad,"right",0xcd);
            add(w-96,bottom-110,76,"accept",0x1c);
            add(w-176,bottom-62,56,"back",1);
            add(w/2-23,bottom-46,46,"keyboard",TEXT);
        }
        invalidate();
    }

    // ---- Drawing -----------------------------------------------------------------------------------------

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if(hudEditing){   // the game HUD editor: the controls faint, the game's zones to drag
            int saved=canvas.save();canvas.scale(scale,scale);
            canvas.saveLayerAlpha(null,60);for(Control c:controls)if(!c.hidden&&!gearsOff(c))drawControl(canvas,c);canvas.restore();
            drawGrid(canvas);drawHudEditor(canvas);canvas.restoreToCount(saved);return;
        }
        if(gamepadConnected&&!editing) {
            if(!padMenuShown)return;
            int padSaved=canvas.save();canvas.scale(scale,scale);
            for(Control c:controls)if(c.scan==EDIT)drawControl(canvas,c);
            canvas.restoreToCount(padSaved);return;
        }
        int saved=canvas.save(); canvas.scale(scale,scale);
        if(!editing&&opacity<1)canvas.saveLayerAlpha(null,Math.round(opacity*255));
        if(editing){canvas.drawColor(0x55000000);drawGrid(canvas);}
        if(editing&&racing){RectF map=hudTarget(0),engage=hudTarget(1),phone=hudTarget(2);float width=line.getStrokeWidth();   // the tap zones, to check them
            line.setColor(0xAACCF08C);line.setStrokeWidth(2f);line.setPathEffect(new android.graphics.DashPathEffect(new float[]{8,6},0));
            if(map!=null)canvas.drawCircle(map.centerX()/scale,map.centerY()/scale,map.width()/2/scale,line);
            for(RectF zone:new RectF[]{engage,phone})if(zone!=null)canvas.drawRoundRect(new RectF(zone.left/scale,zone.top/scale,zone.right/scale,zone.bottom/scale),8,8,line);
            line.setPathEffect(null);line.setStrokeWidth(width);}
        for(Control c:controls) {
            if(gearsOff(c)&&!editing)continue;
            if(!c.hidden){drawControl(canvas,c);continue;}
            if(!editing)continue;
            canvas.saveLayerAlpha(null,70);drawControl(canvas,c);canvas.restore();   // hidden: faint ghost in the editor
        }
        if(editing)drawEditorPanel(canvas);
        canvas.restoreToCount(saved);
    }
    private void drawControl(Canvas canvas,Control c) {
        boolean on=c.held>0||(c==nitroLatched), picked=editing&&c==selected;
        float cx=c.area.centerX(),cy=c.area.centerY(),r=Math.min(c.area.width(),c.area.height())/2;
        int ink=on?ACCENT:0xE6FFFFFF;
        line.setStrokeWidth(Math.max(1.6f,r*.06f));
        if(c.shape==PEDAL) {
            boolean gas=c.icon.equals("gas"),nos=racing&&isGas(c), fire=nos&&nitroKeyDown&&!editing;
            float corner=c.area.width()*(gas?.27f:.16f);
            Path outline=pedalOutline(c,corner,0);
            // The same two layers as a round button (shadow, then the dark fill), so both read as one colour.
            if(!on){fill.setColor(0x55000000);canvas.drawPath(pedalOutline(c,corner,r*.06f),fill);}
            fill.setColor(on?0xD09EA4AB:(c.color&0x00FFFFFF)|0x8C000000);   // pressed: light grey
            canvas.drawPath(outline,fill);
            if(fire)drawBlueFire(canvas,c,corner);   // floods the gas pedal from its centre, then keeps burning
            // Diagonal grip ridges like a real pedal, on top of the flame.
            line.setColor(fire?0xCCFFFFFF:on?0xFFFFFFFF:0xB3FFFFFF);
            drawRidges(canvas,c,gas);
            line.setStrokeWidth(Math.max(1.6f,r*.06f));
            line.setColor(picked?0xFFFFCF69:fire?0xFFA8E4FF:on?0xFFE4E7EA:0x99FFFFFF);
            canvas.drawPath(outline,line);
            if(nos)drawNos(canvas,c,fire||on?0xFFFFFFFF:0xE6FFFFFF);
            if(fire)postInvalidateOnAnimation();
            return;
        }
        if(c.shape==SHIFTER){drawShifter(canvas,c,picked);return;}
        if(c.icon.equals("camera")) {   // the camera alone, without the round button under it
            if(picked){line.setColor(0xFFFFCF69);canvas.drawCircle(cx,cy,r-line.getStrokeWidth()/2,line);}
            line.setColor(ink);fill.setColor(ink);line.setStrokeWidth(Math.max(2.2f,r*.1f));
            drawIcon(canvas,c,cx,cy,r*1.6f,on);return;
        }
        fill.setColor(0x55000000);canvas.drawCircle(cx,cy+r*.06f,r,fill);
        fill.setColor(on?0xD0FF9A32:0x8C141C26);canvas.drawCircle(cx,cy,r,fill);
        int ring=faceColor(c);
        line.setColor(picked?0xFFFFCF69:on?0xFFFFD18A:ring!=0?ring:0x8CFFFFFF);
        canvas.drawCircle(cx,cy,r-line.getStrokeWidth()/2,line);
        if(c.shape==WHEEL) {
            fill.setColor(on?ACCENT:0xCC3A4654);
            float knob=r*.4f,kx=cx+c.steering*(r-knob);
            canvas.drawCircle(kx,cy,knob,fill);line.setColor(0xB3FFFFFF);canvas.drawCircle(kx,cy,knob,line);
            line.setColor(0x80FFFFFF);chevronSide(canvas,cx-r*.78f,cy,r*.12f,true);chevronSide(canvas,cx+r*.78f,cy,r*.12f,false);
            return;
        }
        line.setColor(ink);fill.setColor(ink);line.setStrokeWidth(Math.max(2.2f,r*.1f));
        drawIcon(canvas,c,cx,cy,r,on);
    }
    /** The gear shifter: a pill with outlined double chevrons up top (shift up), the H gate of a manual
     *  gearbox in the middle and the chevrons pointing down at the bottom (shift down). The pressed half lights. */
    private void drawShifter(Canvas canvas,Control c,boolean picked) {
        RectF a=c.area;float w=a.width(),h=a.height(),cx=a.centerX(),cy=a.centerY(),corner=w/2;
        fill.setColor(0x55000000);canvas.drawRoundRect(a.left,a.top+w*.03f,a.right,a.bottom+w*.03f,corner,corner,fill);
        fill.setColor(0x8C141C26);canvas.drawRoundRect(a,corner,corner,fill);
        line.setStrokeWidth(Math.max(1.6f,w*.03f));
        line.setColor(picked?0xFFFFCF69:0x8CFFFFFF);
        float in=line.getStrokeWidth()/2;
        canvas.drawRoundRect(a.left+in,a.top+in,a.right-in,a.bottom-in,corner-in,corner-in,line);
        boolean up=c.held>0&&c.gearKey==SHIFT_UP,down=c.held>0&&c.gearKey==SHIFT_DOWN;
        // The H gate: 1 3 5 on top, 2 4 below, reverse beside 5 left out like the picture.
        float gw=w*.30f,gh=h*.10f,dot=w*.075f,x0=cx-gw,x2=cx+gw,y0=cy-gh,y1=cy+gh;
        // The chevrons as wide as the gate (its outer dots), flatter than 45 degrees to fit the height, and
        // with a hollow at least three strokes thick so no tiny empty squares are left inside.
        float s=gw+dot,stroke=Math.max(1.2f,w*.026f),t=Math.max(s*.28f,stroke*3.2f);
        // Pressed: only the arrows of that half turn blue, the button itself stays as it is.
        doubleChevron(canvas,cx,a.top+h*.06f,s,s*.6f,t,stroke,true,up?0xFF3D9BFF:0xE6FFFFFF);
        doubleChevron(canvas,cx,a.bottom-h*.06f,s,s*.6f,t,stroke,false,down?0xFF3D9BFF:0xE6FFFFFF);
        fill.setColor(0xE6FFFFFF);line.setColor(0xE6FFFFFF);line.setStrokeWidth(dot*.9f);
        Paint.Cap cap=line.getStrokeCap();line.setStrokeCap(Paint.Cap.BUTT);
        canvas.drawLine(x0,y0,x0,y1,line);canvas.drawLine(cx,y0,cx,y1,line);
        canvas.drawLine(x0,cy,x2+dot*.45f,cy,line);canvas.drawLine(x2,y0,x2,cy,line);
        line.setStrokeCap(cap);
        for(float x:new float[]{x0,cx,x2})canvas.drawCircle(x,y0,dot,fill);
        for(float x:new float[]{x0,cx})canvas.drawCircle(x,y1,dot,fill);
    }
    /** Two outlined chevrons, apex at y (pointing up) or the tip at y (pointing down): arms s to each side
     *  dropping by rise, t thick. */
    private void doubleChevron(Canvas canvas,float cx,float y,float s,float rise,float t,float stroke,boolean up,int color) {
        line.setColor(color);line.setStrokeWidth(stroke);Paint.Join join=line.getStrokeJoin();line.setStrokeJoin(Paint.Join.MITER);
        float d=up?1:-1;
        for(int i=0;i<2;++i) {
            float ay=y+d*i*(t+stroke*2.2f);   // the second one just below (above) the first, a stroke apart
            path.reset();path.moveTo(cx,ay);path.lineTo(cx+s,ay+d*rise);path.lineTo(cx+s,ay+d*(rise+t));path.lineTo(cx,ay+d*t);
            path.lineTo(cx-s,ay+d*(rise+t));path.lineTo(cx-s,ay+d*rise);path.close();
            canvas.drawPath(path,line);
        }
        line.setStrokeJoin(join);
    }
    /** The pedal's outline, moved down by dy: the gas a tall rounded rectangle, the brake a rounded trapezoid
     *  narrowing towards the bottom. */
    private Path pedalOutline(Control c,float corner,float dy) {
        RectF a=c.area;Path p=new Path();
        if(c.icon.equals("gas")){p.addRoundRect(a.left,a.top+dy,a.right,a.bottom+dy,corner,corner,Path.Direction.CW);return p;}
        float w=a.width(),h=a.height(),in=w*.09f,top=a.top+dy,bottom=a.bottom+dy;
        // Corners rounded with quadratic joins: top corners square-ish, bottom ones follow the slanted sides.
        float k=Math.min(corner,h*.3f),slope=in/h;
        p.moveTo(a.left+k,top);p.lineTo(a.right-k,top);p.quadTo(a.right,top,a.right-slope*k,top+k);
        p.lineTo(a.right-in+slope*k,bottom-k);p.quadTo(a.right-in,bottom,a.right-in-k,bottom);
        p.lineTo(a.left+in+k,bottom);p.quadTo(a.left+in,bottom,a.left+in-slope*k,bottom-k);
        p.lineTo(a.left+slope*k,top+k);p.quadTo(a.left,top,a.left+k,top);p.close();
        return p;
    }
    /** Five diagonal ridges with round ends, rising to the right: under the NOS logo on the gas,
     *  across the middle of the brake. The first and last are short, cut by the ridge area's corners. */
    private void drawRidges(Canvas canvas,Control c,boolean gas) {
        RectF a=c.area;float w=a.width(),h=a.height();
        float x0=a.left+w*(gas?.21f:.15f),x1=a.left+w*(gas?.80f:.83f),y0=a.top+h*(gas?.30f:.22f),y1=a.top+h*(gas?.90f:.78f);
        line.setStrokeWidth(w*(gas?.075f:.055f));Paint.Cap cap=line.getStrokeCap();line.setStrokeCap(Paint.Cap.ROUND);
        final int n=5;float from=x0+y0,to=x1+y1;
        for(int i=0;i<n;++i) {   // the line x + y = k, cut to the ridge area
            float k=from+(i+.5f)*(to-from)/n,xa=Math.max(x0,k-y1),xb=Math.min(x1,k-y0);
            if(xb>xa)canvas.drawLine(xa,k-xa,xb,k-xb,line);
        }
        line.setStrokeCap(cap);
    }
    private int faceColor(Control c) {
        if(!racing||style.equals("classic")||c.icon.length()!=1)return 0;
        if(c.scan==0x39)return style.equals("xbox")?0xff74df8e:0xff80b8ff;
        if(c.scan==0x38)return 0xffff7f86;
        if(c.scan==0x2e)return style.equals("xbox")?0xff80b8ff:0xffdd9cf4;
        return style.equals("xbox")?0xffffd778:0xff74dfb3;
    }
    private void drawIcon(Canvas canvas,Control c,float cx,float cy,float r,boolean on) {
        float s=r*.42f;
        switch(c.icon) {
            case "up": chevron(canvas,cx,cy,s,true);break;
            case "down": chevron(canvas,cx,cy,s,false);break;
            case "left": chevronSide(canvas,cx,cy,s,true);break;
            case "right": chevronSide(canvas,cx,cy,s,false);break;
            case "shiftUp": chevron(canvas,cx,cy-s*.3f,s*.8f,true);chevron(canvas,cx,cy+s*.35f,s*.8f,true);break;
            case "shiftDown": chevron(canvas,cx,cy-s*.35f,s*.8f,false);chevron(canvas,cx,cy+s*.3f,s*.8f,false);break;
            case "pause":
                // Esc goes back: an arrow pointing left, a shaft with an open head.
                canvas.drawLine(cx-s*.75f,cy,cx+s*.75f,cy,line);
                path.reset();path.moveTo(cx-s*.2f,cy-s*.6f);path.lineTo(cx-s*.75f,cy);path.lineTo(cx-s*.2f,cy+s*.6f);
                canvas.drawPath(path,line);break;
            case "settings":
                for(int i=-1;i<=1;++i){float y=cy+i*s*.62f,k=cx+(i==0?s*.35f:-s*.35f);
                    canvas.drawLine(cx-s*.85f,y,cx+s*.85f,y,line);canvas.drawCircle(k,y,s*.22f,fill);}break;
            case "menu":
                for(int i=0;i<4;++i){float x=cx+(i%2==0?-s*.5f:s*.5f),y=cy+(i<2?-s*.5f:s*.5f);
                    canvas.drawRoundRect(x-s*.36f,y-s*.36f,x+s*.36f,y+s*.36f,s*.1f,s*.1f,fill);}break;
            case "wheel":
                canvas.drawCircle(cx,cy,s*.9f,line);canvas.drawCircle(cx,cy,s*.2f,fill);
                canvas.drawLine(cx-s*.9f,cy,cx+s*.9f,cy,line);canvas.drawLine(cx,cy,cx,cy+s*.9f,line);break;
            case "camera":
                // The game's camera view (C): a filled video camera, a rounded body and the lens widening to the right.
                canvas.drawRoundRect(cx-s*.95f,cy-s*.52f,cx+s*.49f,cy+s*.52f,s*.2f,s*.2f,fill);
                path.reset();path.moveTo(cx+s*.42f,cy-s*.26f);path.lineTo(cx+s*.95f,cy-s*.52f);
                path.lineTo(cx+s*.95f,cy+s*.52f);path.lineTo(cx+s*.42f,cy+s*.26f);path.close();canvas.drawPath(path,fill);break;
            case "handbrake":
                canvas.drawCircle(cx,cy,s*.62f,line);
                canvas.drawArc(cx-s*.95f,cy-s*.95f,cx+s*.95f,cy+s*.95f,130,100,false,line);
                canvas.drawArc(cx-s*.95f,cy-s*.95f,cx+s*.95f,cy+s*.95f,-50,100,false,line);
                glyph(canvas,"P",cx,cy,s*.9f,on);break;
            case "nitro": glyph(canvas,"N₂O",cx,cy,s*.9f,on);break;
            case "accept":
                path.reset();path.moveTo(cx-s*.7f,cy);path.lineTo(cx-s*.15f,cy+s*.55f);path.lineTo(cx+s*.75f,cy-s*.5f);
                canvas.drawPath(path,line);break;
            case "map":
                path.reset();path.moveTo(cx-s*.9f,cy-s*.55f);path.lineTo(cx-s*.3f,cy-s*.8f);path.lineTo(cx+s*.3f,cy-s*.55f);
                path.lineTo(cx+s*.9f,cy-s*.8f);path.lineTo(cx+s*.9f,cy+s*.55f);path.lineTo(cx+s*.3f,cy+s*.8f);
                path.lineTo(cx-s*.3f,cy+s*.55f);path.lineTo(cx-s*.9f,cy+s*.8f);path.close();canvas.drawPath(path,line);
                canvas.drawLine(cx-s*.3f,cy-s*.8f,cx-s*.3f,cy+s*.55f,line);canvas.drawLine(cx+s*.3f,cy-s*.55f,cx+s*.3f,cy+s*.8f,line);break;
            case "sms":
                canvas.drawRoundRect(cx-s*.9f,cy-s*.7f,cx+s*.9f,cy+s*.4f,s*.25f,s*.25f,line);
                path.reset();path.moveTo(cx-s*.45f,cy+s*.4f);path.lineTo(cx-s*.6f,cy+s*.85f);path.lineTo(cx-s*.05f,cy+s*.4f);
                canvas.drawPath(path,line);
                for(int dot=-1;dot<=1;++dot)canvas.drawCircle(cx+dot*s*.4f,cy-s*.15f,s*.1f,fill);break;
            case "reset":
                canvas.drawArc(cx-s*.75f,cy-s*.75f,cx+s*.75f,cy+s*.75f,-60,290,false,line);
                path.reset();path.moveTo(cx+s*.2f,cy-s*.95f);path.lineTo(cx+s*.55f,cy-s*.62f);path.lineTo(cx+s*.08f,cy-s*.42f);
                canvas.drawPath(path,line);break;
            case "back":
                canvas.drawLine(cx-s*.5f,cy-s*.5f,cx+s*.5f,cy+s*.5f,line);canvas.drawLine(cx+s*.5f,cy-s*.5f,cx-s*.5f,cy+s*.5f,line);break;
            case "keyboard":
                canvas.drawRoundRect(cx-s*.95f,cy-s*.6f,cx+s*.95f,cy+s*.6f,s*.15f,s*.15f,line);
                for(int row=0;row<2;++row)for(int col=0;col<4;++col)
                    canvas.drawCircle(cx-s*.54f+col*s*.36f,cy-s*.22f+row*s*.3f,s*.07f,fill);
                canvas.drawLine(cx-s*.4f,cy+s*.34f,cx+s*.4f,cy+s*.34f,line);break;
            default: {
                int color=faceColor(c);
                glyph(canvas,c.icon,cx,cy,r*(c.icon.length()==1?1.0f:.6f),on,color!=0&&!on?color:0);
            }
        }
    }
    /** The NOS logo at the top of the gas pedal (block N, o, s under an arrow), drawn in a
     *  100x40 box scaled to NOS_WIDTH of the pedal; sliding past the pedal's top edge adds nitrous. */
    private void drawNos(Canvas canvas,Control c,int color) {
        float w=c.area.width()*NOS_WIDTH,k=w/100f,x0=c.area.centerX()-w/2,y0=c.area.top+c.area.height()*NOS_TOP;
        Paint p=fillOf(color);
        // Arrow over the word: shaft and head.
        canvas.drawRect(x0,y0+3*k,x0+86*k,y0+9*k,p);
        path.reset();path.moveTo(x0+84*k,y0);path.lineTo(x0+100*k,y0+6*k);path.lineTo(x0+84*k,y0+12*k);path.close();
        canvas.drawPath(path,p);
        // N: two stems and the diagonal, joined to the shaft.
        path.reset();path.moveTo(x0,y0+40*k);path.lineTo(x0,y0+9*k);path.lineTo(x0+9*k,y0+9*k);path.lineTo(x0+16*k,y0+25*k);
        path.lineTo(x0+16*k,y0+9*k);path.lineTo(x0+24*k,y0+9*k);path.lineTo(x0+24*k,y0+40*k);path.lineTo(x0+15*k,y0+40*k);
        path.lineTo(x0+8*k,y0+24*k);path.lineTo(x0+8*k,y0+40*k);path.close();
        canvas.drawPath(path,p);
        // o: a block ring.
        path.reset();path.setFillType(Path.FillType.EVEN_ODD);
        path.addRect(x0+28*k,y0+17*k,x0+52*k,y0+40*k,Path.Direction.CW);
        path.addRect(x0+35*k,y0+24*k,x0+45*k,y0+33*k,Path.Direction.CW);
        canvas.drawPath(path,p);
        // s: five blocks.
        canvas.drawRect(x0+56*k,y0+17*k,x0+82*k,y0+23*k,p);
        canvas.drawRect(x0+56*k,y0+17*k,x0+62*k,y0+31*k,p);
        canvas.drawRect(x0+56*k,y0+26*k,x0+82*k,y0+31*k,p);
        canvas.drawRect(x0+76*k,y0+26*k,x0+82*k,y0+40*k,p);
        canvas.drawRect(x0+56*k,y0+34*k,x0+82*k,y0+40*k,p);
        path.setFillType(Path.FillType.WINDING);
    }
    /** Blue nitrous flame filling the gas pedal while nitrous is on: four layers (deep blue to white
     *  core) of three flickering tongues rising from the pedal's bottom, clipped to its outline. */
    private void drawBlueFire(Canvas canvas,Control c,float corner) {
        final int[] colors={0xF01250B8,0xF02A8CFF,0xF077D3FF,0xFFE8F8FF};
        final float[] reach={.97f,.78f,.56f,.34f};
        long now=android.os.SystemClock.uptimeMillis();
        RectF a=c.area;float w=a.width(),h=a.height(),t=now/1000f;
        if(android.os.Build.VERSION.SDK_INT>=33&&!agslFailed) {   // per-pixel fire (AgslFire), same burst
            try {
                if(agslFire==null)agslFire=new AgslFire();
                canvas.save();
                clip.reset();clip.addRoundRect(a,corner,corner,Path.Direction.CW);canvas.clipPath(clip);
                canvas.drawRect(a,((AgslFire)agslFire).update(a.left,a.top,w,h,(now%600000L)/1000f,now-fireStart,FIRE_BURST_MS));
                canvas.restore();
                return;
            } catch(RuntimeException e) {
                agslFailed=true;android.util.Log.w("NFSU2","AGSL fire unavailable, using vector flame",e);
            }
        }
        // Activation: a spiky burst grows from the pedal's centre and floods it in FIRE_BURST_MS.
        float p=Math.min(1f,(now-fireStart)/(float)FIRE_BURST_MS),e=1f-(1f-p)*(1f-p)*(1f-p);
        float cx=a.centerX(),cy=a.centerY(),burst=(float)Math.hypot(w,h)/2f/.7f*1.05f;
        if(p<1f&&e<=0f)return;
        canvas.save();
        clip.reset();clip.addRoundRect(a,corner,corner,Path.Direction.CW);canvas.clipPath(clip);
        if(p<1f) {
            clip.reset();
            final int spikes=14;
            for(int i=0;i<spikes*2;++i) {
                double ang=Math.PI*i/spikes+t*3f;
                float r=burst*e*(i%2==0?1f-.12f*(float)Math.sin(i*1.7f+t*20f):.7f);
                float x=cx+(float)Math.cos(ang)*r,y=cy+(float)Math.sin(ang)*r;
                if(i==0)clip.moveTo(x,y);else clip.lineTo(x,y);
            }
            clip.close();canvas.clipPath(clip);
        }
        fill.setColor(0xF0081838);canvas.drawRect(a,fill);
        for(int layer=0;layer<4;++layer) {
            flame.reset();
            float body=h*reach[layer]*.3f;
            flame.addRect(a.left,a.bottom-body,a.right,a.bottom+1,Path.Direction.CW);
            for(int i=0;i<3;++i) {
                float bx=a.left+w*(.2f+.3f*i),hw=w*(.3f-.04f*layer);
                float flick=.82f+.18f*(float)Math.sin(t*(9f+i*2.3f+layer*1.7f)+i*2.1f+layer);
                float top=h*reach[layer]*(i==1?1f:.74f)*flick;
                float sway=w*.07f*(float)Math.sin(t*6.5f+i*1.9f+layer*.8f);
                float y0=a.bottom-body*.5f,tip=a.bottom-top;
                flame.moveTo(bx-hw,y0);
                flame.cubicTo(bx-hw,y0-(y0-tip)*.45f,bx+sway-hw*.35f,y0-(y0-tip)*.75f,bx+sway,tip);
                flame.cubicTo(bx+sway+hw*.35f,y0-(y0-tip)*.75f,bx+hw,y0-(y0-tip)*.45f,bx+hw,y0);
                flame.close();
            }
            fill.setColor(colors[layer]);canvas.drawPath(flame,fill);
        }
        if(p<1f) {   // white-hot flash at the burst's core, fading as the fire spreads
            fill.setColor(((int)(230*(1f-p))<<24)|0x00E8F8FF);
            canvas.drawCircle(cx,cy,burst*e*.45f,fill);
        }
        canvas.restore();
    }
    private static final int FIRE_BURST_MS=220;
    private long fireStart;
    private Object agslFire;   // AgslFire, typed as Object so pre-33 devices never resolve RuntimeShader
    private boolean agslFailed;
    private final Path flame=new Path(), clip=new Path();
    private Paint fillOf(int color) { fill.setColor(color); return fill; }
    private void chevron(Canvas canvas,float x,float y,float s,boolean up) {
        float d=up?-1:1;path.reset();path.moveTo(x-s,y-d*s*.45f);path.lineTo(x,y+d*s*.45f);path.lineTo(x+s,y-d*s*.45f);
        canvas.drawPath(path,line);
    }
    private void chevronSide(Canvas canvas,float x,float y,float s,boolean left) {
        float d=left?-1:1;path.reset();path.moveTo(x-d*s*.45f,y-s);path.lineTo(x+d*s*.45f,y);path.lineTo(x-d*s*.45f,y+s);
        canvas.drawPath(path,line);
    }
    private void glyph(Canvas canvas,String value,float x,float y,float size,boolean on) {glyph(canvas,value,x,y,size,on,0);}
    private void glyph(Canvas canvas,String value,float x,float y,float size,boolean on,int color) {
        text.setTextSize(size);text.setColor(color!=0?color:on?ACCENT:0xF0FFFFFF);
        canvas.drawText(value,x,y-(text.ascent()+text.descent())/2,text);
    }
    // ---- Editor panel -------------------------------------------------------------------------------------
    // The layout editor's tools in the overlay menu's look (GameMenu): a black frame with the title in lime,
    // a grey panel with the selected control's size on the game's green volume bar and its visibility as a
    // Yes/No choice with round arrows, and outlined buttons under it. It starts in the middle of the screen,
    // where the controls are not, and its title bar drags it anywhere (at the top edge it hid the pause,
    // map, SMS and reset buttons, which then could not be picked).
    private static final float PANEL_W=300, TITLE_H=34, ROW_H=34, BUTTON_H=30;
    private static final int ROWS=3;   // size, pixels (the exact width, a pixel per arrow tap), visible
    private static final int LIME=0xFFCCF08C, PANEL=0xFF7C7878, ROW_SELECTED=0xFF404040, ROW_TEXT=0xFF303030, CIRCLE=0xFFA8A8A8;
    private float panelX=Float.NaN, panelY;   // top left, in layout units; NaN: not placed yet
    private boolean panelDrag, sizeDrag; private float panelGrabX, panelGrabY;
    private RectF panelRect() {
        float w=getWidth()/scale,h=getHeight()/scale,height=TITLE_H+ROWS*ROW_H+16+2*BUTTON_H+18;
        if(Float.isNaN(panelX)){panelX=(w-PANEL_W)/2;panelY=(h-height)/2;}
        panelX=Math.max(0,Math.min(w-PANEL_W,panelX));panelY=Math.max(0,Math.min(h-height,panelY));
        return new RectF(panelX,panelY,panelX+PANEL_W,panelY+height);
    }
    private RectF panelRow(int i) { RectF p=panelRect(); float top=p.top+TITLE_H+6+i*ROW_H; return new RectF(p.left+10,top,p.right-10,top+ROW_H); }
    private RectF panelButton(int i) {   // 0 Save, 1 Cancel, 2 Reset, 3 Options: two rows of two
        RectF p=panelRect(); float top=p.top+TITLE_H+ROWS*ROW_H+16+(i/2)*(BUTTON_H+6), half=(PANEL_W-26)/2, left=p.left+8+(i%2)*(half+10);
        return new RectF(left,top,left+half,top+BUTTON_H);
    }
    private RectF sizeBar(RectF row) { return new RectF(row.left+row.width()*.42f,row.top,row.right-8,row.bottom); }
    private RectF leftArrow(RectF row) { return new RectF(row.left+row.width()*.42f,row.top+5,row.left+row.width()*.42f+24,row.bottom-5); }
    private RectF rightArrow(RectF row) { return new RectF(row.right-30,row.top+5,row.right-6,row.bottom-5); }
    private float sizeFactor() { return selected==null?1:selected.area.width()/selected.original.width(); }
    private void setSizeFactor(float factor) {
        if(selected==null)return;
        resizeSelected(Math.max(.55f,Math.min(2.5f,factor))-sizeFactor());
    }
    private void drawEditorPanel(Canvas canvas) {
        RectF p=panelRect();
        float width=line.getStrokeWidth();
        fill.setColor(0xF0040404);canvas.drawRoundRect(p,8,8,fill);
        panelText(canvas,getContext().getString(R.string.editor_title),p.left+12,p.top+TITLE_H/2,19,LIME,Paint.Align.LEFT);
        fill.setColor(PANEL);canvas.drawRoundRect(new RectF(p.left+6,p.top+TITLE_H,p.right-6,p.top+TITLE_H+ROWS*ROW_H+12),10,10,fill);
        boolean picked=selected!=null&&selected.scan!=EDIT;
        // Size: the green bar (the knob at the smallest size on the left).
        RectF row=panelRow(0);
        if(picked){fill.setColor(ROW_SELECTED);canvas.drawRoundRect(row,8,8,fill);}
        panelText(canvas,getContext().getString(R.string.editor_size),row.left+10,row.centerY(),16,picked?LIME:ROW_TEXT,Paint.Align.LEFT);
        RectF bar=sizeBar(row);float cy=bar.centerY(),h=8,x=bar.left+6+(bar.width()-12)*(picked?(sizeFactor()-.55f)/(2.5f-.55f):0);
        fill.setColor(0xFF60605E);canvas.drawRoundRect(new RectF(bar.left,cy-h/2,bar.right,cy+h/2),h/2,h/2,fill);
        if(picked){
            if(x>bar.left+7){fill.setColor(0xFF68BA28);canvas.drawRoundRect(new RectF(bar.left+2,cy-h/2+1.5f,x,cy+h/2-1.5f),h/2,h/2,fill);}
            fill.setColor(0xFFFCFCFC);canvas.drawCircle(x,cy,6,fill);fill.setColor(0xFF464646);canvas.drawCircle(x,cy,2.5f,fill);
        }
        // Pixels: the control's width on the screen, a pixel smaller or bigger per arrow, so several can be
        // made exactly the same size (the bar alone could not hit the same width twice).
        row=panelRow(1);
        panelText(canvas,getContext().getString(R.string.editor_pixels),row.left+10,row.centerY(),16,ROW_TEXT,Paint.Align.LEFT);
        if(picked){
            panelText(canvas,Math.round(selected.area.width()*scale)+" px",(leftArrow(row).right+rightArrow(row).left)/2,row.centerY(),16,ROW_TEXT,Paint.Align.CENTER);
            roundArrow(canvas,leftArrow(row),-1);roundArrow(canvas,rightArrow(row),1);
        }
        // Visible: Yes/No between the game's round arrows.
        row=panelRow(2);
        panelText(canvas,getContext().getString(R.string.editor_visible),row.left+10,row.centerY(),16,ROW_TEXT,Paint.Align.LEFT);
        if(picked){
            panelText(canvas,getContext().getString(selected.hidden?R.string.no:R.string.yes),(leftArrow(row).right+rightArrow(row).left)/2,row.centerY(),16,ROW_TEXT,Paint.Align.CENTER);
            roundArrow(canvas,leftArrow(row),-1);roundArrow(canvas,rightArrow(row),1);
        }
        String[] labels={getContext().getString(R.string.save),getContext().getString(R.string.cancel),
                getContext().getString(R.string.editor_reset),getContext().getString(R.string.editor_options)};
        for(int i=0;i<4;i++){
            RectF b=panelButton(i);
            fill.setColor(0xFF060604);canvas.drawRoundRect(b,6,6,fill);
            line.setStrokeWidth(1.6f);line.setColor(0xFF888888);canvas.drawRoundRect(new RectF(b.left+.8f,b.top+.8f,b.right-.8f,b.bottom-.8f),6,6,line);
            panelText(canvas,labels[i],b.centerX(),b.centerY(),16,0xFFFCFCFC,Paint.Align.CENTER);
        }
        line.setStrokeWidth(width);
    }
    private void panelText(Canvas canvas,String value,float x,float centerY,float size,int color,Paint.Align align) {
        toolbarText.setTextSize(size);toolbarText.setColor(color);toolbarText.setTextAlign(align);
        canvas.drawText(value,x,centerY-(toolbarText.ascent()+toolbarText.descent())/2,toolbarText);
    }
    /** The game's round arrow button: a thin circle with an arrow inside. */
    private void roundArrow(Canvas canvas,RectF r,int direction) {
        float cx=r.centerX(),cy=r.centerY(),radius=Math.min(r.width(),r.height())/2-1,s=radius*.5f,d=direction;
        line.setStrokeWidth(1.6f);line.setColor(CIRCLE);
        canvas.drawCircle(cx,cy,radius,line);
        canvas.drawLine(cx-s*d,cy,cx+s*d,cy,line);
        canvas.drawLine(cx+s*d,cy,cx+s*d-s*.7f*d,cy-s*.7f,line);
        canvas.drawLine(cx+s*d,cy,cx+s*d-s*.7f*d,cy+s*.7f,line);
    }
    /** A touch on the panel: true when it took it (the finger then belongs to the panel until it lifts). */
    private boolean panelTouch(int action,float x,float y) {
        if(action==MotionEvent.ACTION_DOWN){
            RectF p=panelRect();
            if(!p.contains(x,y))return false;
            if(y<p.top+TITLE_H){panelDrag=true;panelGrabX=x-panelX;panelGrabY=y-panelY;return true;}
            boolean picked=selected!=null&&selected.scan!=EDIT;
            RectF row=panelRow(0);
            if(picked&&sizeBar(row).contains(x,y)){sizeDrag=true;slideSize(x);return true;}
            row=panelRow(1);
            if(picked&&leftArrow(row).contains(x,y)){stepPixels(-1);return true;}
            if(picked&&rightArrow(row).contains(x,y)){stepPixels(1);return true;}
            row=panelRow(2);
            if(picked&&(leftArrow(row).contains(x,y)||rightArrow(row).contains(x,y))){selected.hidden=!selected.hidden;return true;}
            for(int i=0;i<4;i++)if(panelButton(i).contains(x,y)){
                if(i==0){saveLayout();editing=false;layoutControls();}
                else if(i==1){editing=false;layoutControls();}
                else if(i==2){for(Control c:controls){c.area.set(c.original);c.hidden=false;}selected=null;}
                else showOptions();
                return true;
            }
            return true;   // the panel's background: nothing under it is picked
        }
        if(action==MotionEvent.ACTION_MOVE){
            if(panelDrag){panelX=x-panelGrabX;panelY=y-panelGrabY;return true;}
            if(sizeDrag){slideSize(x);return true;}
            return false;
        }
        if(action==MotionEvent.ACTION_UP||action==MotionEvent.ACTION_CANCEL){boolean mine=panelDrag||sizeDrag;panelDrag=sizeDrag=false;return mine;}
        return false;
    }
    /** One screen pixel narrower or wider (rounded to whole pixels first), the height in proportion. */
    private void stepPixels(int step) {
        if(selected==null)return;
        float px=Math.round(selected.area.width()*scale)+step;
        setSizeFactor(px/scale/selected.original.width());
    }
    private void slideSize(float x) {
        RectF bar=sizeBar(panelRow(0));
        setSizeFactor(.55f+(2.5f-.55f)*Math.max(0,Math.min(1,(x-bar.left-6)/(bar.width()-12))));
    }

    // ---- Editor ------------------------------------------------------------------------------------------

    private void resizeSelected(float change) {
        if(selected==null)return;
        float factor=Math.max(.55f,Math.min(2.5f,selected.area.width()/selected.original.width()+change));
        float cx=selected.area.centerX(),cy=selected.area.centerY();
        float w=selected.original.width()*factor,h=selected.original.height()*factor;
        selected.area.set(cx-w/2,cy-h/2,cx+w/2,cy+h/2);clamp(selected);
    }
    private void saveLayout() {
        SharedPreferences.Editor save=layouts.edit();
        float sw=getWidth()/scale,sh=getHeight()/scale;
        for(Control c:controls)save.putFloat(c.id+".x",c.area.centerX()/sw)
                .putFloat(c.id+".y",c.area.centerY()/sh)
                .putFloat(c.id+".ex",toEdge(c.area.centerX(),sw)).putFloat(c.id+".ey",toEdge(c.area.centerY(),sh))
                .putFloat(c.id+".size",c.area.width()/c.original.width()).putBoolean(c.id+".hidden",c.hidden);
        save.apply();
    }
    /** Editor grid, GRID dp apart. Each half of the screen counts from its own edge, like the saved
     *  positions, so a control snapped next to the right or bottom edge sits on a line on every screen. */
    private static final float GRID=12f;
    private float freeX, freeY;   // unsnapped centre of the dragged control
    private static float snap(float v,float span) {
        return v<=span/2?Math.round(v/GRID)*GRID:span-Math.round((span-v)/GRID)*GRID;
    }
    private void drawGrid(Canvas canvas) {
        float w=getWidth()/scale,h=getHeight()/scale,width=line.getStrokeWidth();
        line.setStrokeWidth(1f);
        for(int i=0;i*GRID<=w/2;++i) {
            line.setColor(i%4==0?0x40FFFFFF:0x1CFFFFFF);
            canvas.drawLine(i*GRID,0,i*GRID,h,line);canvas.drawLine(w-i*GRID,0,w-i*GRID,h,line);
        }
        for(int i=0;i*GRID<=h/2;++i) {
            line.setColor(i%4==0?0x40FFFFFF:0x1CFFFFFF);
            canvas.drawLine(0,i*GRID,w,i*GRID,line);canvas.drawLine(0,h-i*GRID,w,h-i*GRID,line);
        }
        line.setStrokeWidth(width);
    }
    /** Position as distance from the nearer edge: positive from the left/top, negative from the right/bottom. */
    private static float toEdge(float v,float span) { return v<=span/2?v:v-span; }
    private static float fromEdge(float e,float span) { return e>=0?e:span+e; }
    private boolean editTouch(MotionEvent e) {
        int action=e.getActionMasked(),index=e.getActionIndex();
        float x=e.getX(index)/scale,y=e.getY(index)/scale,w=getWidth()/scale;
        if(e.getPointerCount()==1||action==MotionEvent.ACTION_DOWN)if(panelTouch(action,x,y)){invalidate();return true;}
        if(action==MotionEvent.ACTION_DOWN) {
            selected=hit(e.getX(index),e.getY(index));
            dragPointer=e.getPointerId(index);dragX=x;dragY=y;
            if(selected!=null){freeX=selected.area.centerX();freeY=selected.area.centerY();}
        } else if(action==MotionEvent.ACTION_MOVE&&selected!=null&&dragPointer>=0) {
            int i=e.findPointerIndex(dragPointer);
            if(i>=0) {   // the centre follows the finger, snapped to the nearest grid crossing
                x=e.getX(i)/scale;y=e.getY(i)/scale;freeX+=x-dragX;freeY+=y-dragY;dragX=x;dragY=y;
                selected.area.offset(snap(freeX,w)-selected.area.centerX(),snap(freeY,getHeight()/scale)-selected.area.centerY());
                clamp(selected);
            }
        } else if(action==MotionEvent.ACTION_CANCEL||action==MotionEvent.ACTION_UP||
                (action==MotionEvent.ACTION_POINTER_UP&&e.getPointerId(index)==dragPointer))dragPointer=-1;
        invalidate();return true;
    }
    private void showOptions() { releaseAll(); openOptions.run(); }

    // For the options menu: the driving style and the named layouts of the current mode.
    String style() { return style; }
    void setStyle(String value) { style=value;layouts.edit().putString("style",style).apply();layoutControls(); }
    boolean isRacing() { return racing; }
    boolean isEditing() { return editing||hudEditing; }

    // ---- Game HUD editor ---------------------------------------------------------------------------------
    // The game's HUD in four corner zones (widescreen.c, "The player's HUD layout"), dragged with a finger
    // while the game runs: each move goes to the game at once. The activity keeps one layout per screen
    // shape (folded, unfolded) and game mode.
    interface HudEditor { void moved(float[] offsets); void done(boolean save); }
    private boolean hudEditing; private HudEditor hudEditor;
    private final float[] hudBoxes=new float[16],hudFetched=new float[8],hudOffsets=new float[8];
    private int hudZone=-1; private float hudLastX,hudLastY;
    boolean isHudEditing() { return hudEditing; }
    void startHudEditing(float[] offsets,HudEditor editor) {
        releaseAll();hudEditing=true;hudEditor=editor;hudZone=-1;
        System.arraycopy(offsets,0,hudOffsets,0,8);invalidate();
    }
    /** The zones' boxes as the game drew them, and the offsets it drew them with. */
    void setHudLayout(float[] boxes,float[] applied) {
        System.arraycopy(boxes,0,hudBoxes,0,16);System.arraycopy(applied,0,hudFetched,0,8);
        if(hudEditing)invalidate();
    }
    /** HUD units (640x480 from the screen centre) to view pixels: the height's 480 lines, or the width's 640. */
    private float hudUnit() { float w=getWidth(),h=getHeight(); return w/h>=4f/3?h/480f:w/640f; }
    private RectF hudZoneRect(int zone) {
        if(Float.isNaN(hudBoxes[zone*4])||getWidth()==0)return null;
        float u=hudUnit(),cx=getWidth()/2f,cy=getHeight()/2f;
        float dx=hudOffsets[zone*2]-hudFetched[zone*2],dy=hudOffsets[zone*2+1]-hudFetched[zone*2+1];
        return new RectF(cx+(hudBoxes[zone*4]+dx)*u-6,cy+(hudBoxes[zone*4+1]+dy)*u-6,
                cx+(hudBoxes[zone*4+2]+dx)*u+6,cy+(hudBoxes[zone*4+3]+dy)*u+6);
    }
    /** Save, Cancel, Default: a row in the middle of the screen (view units / scale), clear of the corners. */
    private RectF hudButton(int i) {
        float w=getWidth()/scale,h=getHeight()/scale,bw=118,bh=34,gap=10,left=w/2-(3*bw+2*gap)/2,top=h*0.42f;
        return new RectF(left+i*(bw+gap),top,left+i*(bw+gap)+bw,top+bh);
    }
    private void drawHudEditor(Canvas canvas) {
        float width=line.getStrokeWidth();
        for(int z=0;z<4;z++){RectF r=hudZoneRect(z);if(r==null)continue;
            RectF s=new RectF(r.left/scale,r.top/scale,r.right/scale,r.bottom/scale);
            fill.setColor(z==hudZone?0x33CCF08C:0x1ACCF08C);canvas.drawRoundRect(s,8,8,fill);
            line.setColor(LIME);line.setStrokeWidth(z==hudZone?2.4f:1.6f);
            if(z!=hudZone)line.setPathEffect(new android.graphics.DashPathEffect(new float[]{8,6},0));
            canvas.drawRoundRect(s,8,8,line);line.setPathEffect(null);}
        String[] labels={getContext().getString(R.string.save),getContext().getString(R.string.cancel),getContext().getString(R.string.editor_reset)};
        for(int i=0;i<3;i++){RectF b=hudButton(i);
            fill.setColor(0xFF060604);canvas.drawRoundRect(b,6,6,fill);
            line.setStrokeWidth(1.6f);line.setColor(0xFF888888);canvas.drawRoundRect(new RectF(b.left+.8f,b.top+.8f,b.right-.8f,b.bottom-.8f),6,6,line);
            panelText(canvas,labels[i],b.centerX(),b.centerY(),16,0xFFFCFCFC,Paint.Align.CENTER);}
        line.setStrokeWidth(width);
    }
    private float hudFreeX,hudFreeY;   // the dragged zone's move before snapping
    private boolean hudTouch(MotionEvent e) {
        int action=e.getActionMasked();float x=e.getX(),y=e.getY();
        if(action==MotionEvent.ACTION_DOWN){
            for(int i=0;i<3;i++)if(hudButton(i).contains(x/scale,y/scale)){
                if(i==2){java.util.Arrays.fill(hudOffsets,0);hudEditor.moved(hudOffsets);invalidate();return true;}
                hudEditing=false;hudZone=-1;hudEditor.done(i==0);invalidate();return true;
            }
            hudZone=-1;
            for(int z=0;z<4;z++){RectF r=hudZoneRect(z);if(r!=null&&r.contains(x,y)){hudZone=z;break;}}
            if(hudZone>=0){hudFreeX=hudOffsets[hudZone*2];hudFreeY=hudOffsets[hudZone*2+1];}
            hudLastX=x;hudLastY=y;invalidate();return true;
        }
        if(action==MotionEvent.ACTION_MOVE&&hudZone>=0){
            float u=hudUnit();
            hudFreeX+=(x-hudLastX)/u;hudFreeY+=(y-hudLastY)/u;hudLastX=x;hudLastY=y;
            hudOffsets[hudZone*2]=hudFreeX;hudOffsets[hudZone*2+1]=hudFreeY;
            // The zone's nearer edges snap to the editor grid, as the buttons' centres do.
            RectF g=hudZoneRect(hudZone);
            if(g!=null){
                float w=getWidth()/scale,h=getHeight()/scale;
                float ex=(g.centerX()<getWidth()/2f?g.left+6:g.right-6)/scale,ey=(g.centerY()<getHeight()/2f?g.top+6:g.bottom-6)/scale;
                hudOffsets[hudZone*2]+=(snap(ex,w)-ex)*scale/u;hudOffsets[hudZone*2+1]+=(snap(ey,h)-ey)*scale/u;
            }
            // A zone may go past the edge (its box counts clear parts of the game's textures), but a quarter
            // of it, at least 48 px, stays on the screen so it can still be grabbed.
            RectF r=hudZoneRect(hudZone);
            if(r!=null){
                float keepX=Math.max(48,r.width()/4),keepY=Math.max(48,r.height()/4);
                if(r.right<keepX)hudOffsets[hudZone*2]+=(keepX-r.right)/u;else if(r.left>getWidth()-keepX)hudOffsets[hudZone*2]-=(r.left-getWidth()+keepX)/u;
                if(r.bottom<keepY)hudOffsets[hudZone*2+1]+=(keepY-r.bottom)/u;else if(r.top>getHeight()-keepY)hudOffsets[hudZone*2+1]-=(r.top-getHeight()+keepY)/u;
            }
            hudEditor.moved(hudOffsets);invalidate();return true;
        }
        if(action==MotionEvent.ACTION_UP||action==MotionEvent.ACTION_CANCEL){hudZone=-1;invalidate();}
        return true;
    }
    float opacity() { return opacity; }
    void setOpacity(float value) { opacity=Math.max(.2f,Math.min(1,value));layouts.edit().putFloat("controls.opacity",opacity).apply();invalidate(); }
    /** The layout editor (grid, drag, toolbar), from the menu's "Edit button layout" row. */
    void startEditing() { releaseAll();editing=true;selected=null;invalidate(); }
    /** Saves the current layout under a name (and as the current one); false when it cannot. */
    boolean saveNamedLayout(String value) {
        try {
            JSONObject data=new JSONObject();data.put("style",style);data.put("opacity",opacity);
            for(Control c:controls) {JSONObject item=new JSONObject();
                item.put("x",c.area.centerX()/(getWidth()/scale));item.put("y",c.area.centerY()/(getHeight()/scale));
                item.put("ex",toEdge(c.area.centerX(),getWidth()/scale));item.put("ey",toEdge(c.area.centerY(),getHeight()/scale));
                item.put("size",c.area.width()/c.original.width());item.put("hidden",c.hidden);data.put(c.id,item);}
            layouts.edit().putString("preset."+(racing?"race.":"menu.")+value,data.toString()).apply();
            saveLayout();return true;
        }catch(org.json.JSONException exception) {return false;}
    }
    ArrayList<String> layoutNames() {
        String prefix="preset."+(racing?"race.":"menu.");ArrayList<String> names=new ArrayList<>();
        for(String key:layouts.getAll().keySet())if(key.startsWith(prefix))names.add(key.substring(prefix.length()));
        java.util.Collections.sort(names);return names;
    }
    boolean loadNamedLayout(String name) {
        try {
            JSONObject data=new JSONObject(layouts.getString("preset."+(racing?"race.":"menu.")+name,"{}"));
            style=data.getString("style");SharedPreferences.Editor save=layouts.edit().putString("style",style);
            if(data.has("opacity")){opacity=Math.max(.2f,Math.min(1,(float)data.getDouble("opacity")));save.putFloat("controls.opacity",opacity);}
            java.util.Iterator<String> ids=data.keys();while(ids.hasNext()) {String id=ids.next();if(id.equals("style")||id.equals("opacity"))continue;
                JSONObject item=data.getJSONObject(id);save.putFloat(id+".x",(float)item.getDouble("x"))
                        .putFloat(id+".y",(float)item.getDouble("y")).putFloat(id+".size",(float)item.getDouble("size"));
                if(item.has("ex"))save.putFloat(id+".ex",(float)item.getDouble("ex")).putFloat(id+".ey",(float)item.getDouble("ey"));
                else save.remove(id+".ex").remove(id+".ey");
                save.putBoolean(id+".hidden",item.optBoolean("hidden",false));}
            save.apply();layoutControls();return true;
        }catch(org.json.JSONException exception) {return false;}
    }

    // ---- Input -------------------------------------------------------------------------------------------

    /** The control under a point; round controls use their circle, with a little slack. */
    private Control hit(float x,float y) {
        x/=scale;y/=scale;Control best=null;double bestDistance=Double.MAX_VALUE;
        for(Control c:controls) {
            if((c.hidden||gearsOff(c))&&!editing)continue;
            float cx=c.area.centerX(),cy=c.area.centerY();
            double d;
            if(c.shape==PEDAL||c.shape==SHIFTER) {
                if(Math.abs(x-cx)>c.area.width()*.56f||Math.abs(y-cy)>c.area.height()*.56f)continue;
                d=Math.hypot((x-cx)/c.area.width(),(y-cy)/c.area.height());
            } else {
                float r=Math.min(c.area.width(),c.area.height())/2;
                d=Math.hypot(x-cx,y-cy)/r;if(d>(c.shape==WHEEL?1.15:1.12))continue;
            }
            if(d<bestDistance){bestDistance=d;best=c;}
        }
        return best;
    }
    private void hold(Control c) {
        if(c==null||++c.held!=1)return;
        if(c.scan>=0)keys.set(c.scan,true);
        else if(c.scan==GEARS)keys.set(c.gearKey,true);
        performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
    }
    private void release(Control c) { if(c!=null && --c.held==0) {
        if(c.scan>=0)keys.set(c.scan,false);
        else if(c.scan==GEARS)keys.set(c.gearKey,false);
        else if(c.scan==STICK) {c.steering=0;keys.set(0xcb,false);keys.set(0xcd,false);}
    } }
    private void steer(Control c,float x) {
        c.steering=Math.max(-1,Math.min(1,(x/scale-c.area.centerX())/(c.area.width()/2)));
        keys.set(0xcb,c.steering<-.18f);keys.set(0xcd,c.steering>.18f);
    }
    void setPointer(Pointer pointer) { this.pointer=pointer; }

    // ---- HUD targets -----------------------------------------------------------------------------------
    // While driving, a tap on the game's minimap opens the world map (M, like the map button), on the engage
    // icon enters the place under the marker (Engage: Enter in the driving key map, after Reset R and before
    // World map M, Read SMS Tab, as the game lists its controls) and on the SMS envelope opens the messages
    // (Tab, like the SMS button). The game
    // reports where it draws them and whether they are shown (GameActivity.nativeHudTargets): boxes in
    // 640x480 units from the screen centre. Those units are the height/480 on screens wider than 4:3 and
    // the width/640 on narrower ones (Vert+). Controls on top of them win.
    private static final int MAP_SCAN = 0x32, ENGAGE_SCAN = 0x1c, SMS_SCAN = 0x0f;
    private final float[] hudTargets = new float[21];   // minimap, engage icon, envelope, menu left arrow: visible, x0, y0, x1, y1; then the transmission
    /** The gear buttons only matter with the manual transmission (the game's own setting, read from its
     *  memory: 1 manual, 0 automatic, -1 not read yet, then they stay). The layout editor shows them always. */
    private boolean gearsOff(Control c) {
        return hudTargets[20]==0&&c.scan==GEARS;
    }
    // The menus' left scroll arrow (car lot and the other UI_* screens): the game takes a mouse press on the
    // right arrow, but a press on the left one opened the purchase dialog instead of the previous car, so a
    // tap on it sends the left arrow key, which goes back. Menus fill the width (the game turns the cursor
    // into width/640 units) with the 480 lines Vert+ centred on narrower screens.
    private static final int LEFT_SCAN = 0xcb;
    private boolean onMenuLeftArrow(float x,float y) {
        if(hudTargets[15]==0||getWidth()==0)return false;
        float w=getWidth(),h=getHeight(),unitX=w/640f,unitY=w/h>=4f/3?h/480f:w/640f,top=w/h>=4f/3?0:(h-480*unitY)/2;
        return new RectF((hudTargets[16]+320)*unitX,top+(hudTargets[17]+240)*unitY,(hudTargets[18]+320)*unitX,top+(hudTargets[19]+240)*unitY).contains(x,y);
    }
    void setHudTargets(float[] values) {
        boolean changed=!java.util.Arrays.equals(values,hudTargets),gears=values[20]!=hudTargets[20];
        System.arraycopy(values,0,hudTargets,0,hudTargets.length);
        if(gears||changed&&editing)invalidate();
    }
    /** Target i (0 minimap, 1 engage icon, 2 SMS envelope) in view pixels, null while the game does not show it. */
    private RectF hudTarget(int i) {
        if(hudTargets[i*5]==0||getWidth()==0)return null;
        // From the screen centre, like the HUD zones (hudZoneRect): the HUD is drawn around the centre and
        // the player's layout moves it from there (left-anchored, taps missed on the folded screen, test 27).
        float unit=hudUnit(),cx=getWidth()/2f,cy=getHeight()/2f;
        return new RectF(cx+hudTargets[i*5+1]*unit,cy+hudTargets[i*5+2]*unit,
                cx+hudTargets[i*5+3]*unit,cy+hudTargets[i*5+4]*unit);
    }
    private boolean onHudTarget(int i,float x,float y) {
        RectF r=racing&&lastGameMode?hudTarget(i):null;   // only while the game itself says it is driving
        if(r==null)return false;
        if(i!=0)return r.contains(x,y);
        float dx=x-r.centerX(),dy=y-r.centerY(),radius=r.width()/2;   // the minimap is round
        return dx*dx+dy*dy<=radius*radius;
    }
    private void tapKey(int scan) {
        keys.set(scan,true);postDelayed(()->keys.set(scan,false),80);
        performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
    }
    private void pointerTouch(float x,float y,int phase) {
        if(pointer==null||getWidth()==0||getHeight()==0)return;
        pointerX=x;pointerY=y;pointer.touch(x/getWidth(),y/getHeight(),phase);
    }
    private void pointerRelease() { if(pointerId>=0){pointerId=-1;pointerTouch(pointerX,pointerY,2);} }
    /** Releases fingers the event no longer carries (their ACTION_POINTER_UP never arrived). */
    private boolean releaseLiftedFingers(MotionEvent e) {
        boolean released=false;
        java.util.Iterator<java.util.Map.Entry<Integer,Control>> it=fingers.entrySet().iterator();
        while(it.hasNext()) {
            java.util.Map.Entry<Integer,Control> finger=it.next();
            if(e.findPointerIndex(finger.getKey())<0){release(finger.getValue());setNitroFinger(finger.getKey(),false);it.remove();released=true;}
        }
        if(pointerId>=0&&e.findPointerIndex(pointerId)<0){pointerRelease();released=true;}
        return released;
    }
    // N2O is a toggle: one tap holds it, the next tap lets go, so a thumb can stay on the gas.
    private Control nitroLatched;
    private static boolean isNitro(Control c) { return c!=null&&"nitro".equals(c.icon); }
    private void toggleNitro(Control c) {
        nitroLatched=nitroLatched==c?null:c;
        updateNitroKey();
        performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
    }
    private void dropNitro() { if(nitroLatched!=null){nitroLatched=null;updateNitroKey();} }
    // Gas pedal NOS zone: a finger on the gas at or above the pedal's top edge
    // holds gas and nitrous together (a thumb sliding up past the edge keeps the
    // gas, see onTouchEvent); sliding back down keeps the gas and lets the
    // nitrous go. The zone and the N2O toggle share the one nitrous key.
    private static final int NITRO_SCAN = 0x38;           // Nitrous: Left Alt
    private static final float NOS_TOP = .05f, NOS_WIDTH = .70f;   // logo box: fractions of the pedal
    private final java.util.HashSet<Integer> nitroFingers = new java.util.HashSet<>();
    private boolean nitroKeyDown;
    private static boolean isGas(Control c) { return c!=null&&"gas".equals(c.icon); }
    private boolean inNosZone(Control c,float x,float y) {
        return racing&&isGas(c)&&y/scale<=c.area.top+c.area.height()*NOS_TOP+c.area.width()*NOS_WIDTH*.2f;
    }
    /** A finger holding the gas that slid above the pedal (up to one pedal width to either side) stays on the gas. */
    private boolean aboveGas(Control c,float x,float y) {
        return racing&&isGas(c)&&y/scale<c.area.top&&Math.abs(x/scale-c.area.centerX())<=c.area.width();
    }
    private void updateNitroKey() {
        boolean down=nitroLatched!=null||!nitroFingers.isEmpty();
        if(down!=nitroKeyDown){
            if(down)fireStart=android.os.SystemClock.uptimeMillis();
            nitroKeyDown=down;keys.set(NITRO_SCAN,down);invalidate();
        }
    }
    /** Returns whether the finger's NOS state changed. */
    private boolean setNitroFinger(int pointer,boolean on) {
        boolean changed=on?nitroFingers.add(pointer):nitroFingers.remove(pointer);
        if(changed){updateNitroKey();if(on)performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);}
        return changed;
    }
    /** Fingers only: the N2O toggle survives lifting all fingers. */
    private void releaseFingers() { for(Control c:fingers.values()) release(c); fingers.clear(); nitroFingers.clear(); updateNitroKey(); pointerRelease(); invalidate(); }
    void releaseAll() { releaseFingers(); dropNitro(); }
    @Override public boolean onTouchEvent(MotionEvent e) {
        if(hudEditing)return hudTouch(e);
        if(editing)return editTouch(e);
        int action=e.getActionMasked(),index=e.getActionIndex(),id=e.getPointerId(index);
        if(gamepadConnected) {   // the pad drives; a touch brings up the menu button
            boolean shown=padMenuShown;showPadMenu();
            if(action==MotionEvent.ACTION_DOWN)padMenuPress=shown&&onPadMenu(e.getX(index),e.getY(index));
            else if(action==MotionEvent.ACTION_CANCEL){padMenuPress=false;pointerRelease();}
            else if(action==MotionEvent.ACTION_UP&&padMenuPress){
                padMenuPress=false;
                if(onPadMenu(e.getX(index),e.getY(index))){openOptions.run();performClick();}
            }
            // Elsewhere the touch is still the game's mouse: on handhelds with built-in controls (AYANEO)
            // a tap on the game's text field is the only way to bring up the keyboard for a profile name.
            if(padMenuPress)return true;
            if(action==MotionEvent.ACTION_DOWN&&pointerId<0){pointerId=id;pointerTouch(e.getX(index),e.getY(index),0);}
            else if(action==MotionEvent.ACTION_MOVE&&pointerId>=0){int i=e.findPointerIndex(pointerId);if(i>=0)pointerTouch(e.getX(i),e.getY(i),1);}
            else if((action==MotionEvent.ACTION_UP||action==MotionEvent.ACTION_POINTER_UP)&&id==pointerId){pointerId=-1;pointerTouch(e.getX(index),e.getY(index),2);}
            return true;
        }
        if(action==MotionEvent.ACTION_CANCEL) { releaseAll(); return true; }
        // A new gesture means no finger is down: anything still held lost its
        // ACTION_UP (edge gestures, palm rejection, overlays) and would stay
        // pressed forever, e.g. the left arrow steering by itself.
        boolean lifted=false;
        if(action==MotionEvent.ACTION_DOWN)releaseFingers();
        else lifted=releaseLiftedFingers(e);
        if(action==MotionEvent.ACTION_DOWN||action==MotionEvent.ACTION_POINTER_DOWN) {
            Control c=hit(e.getX(index),e.getY(index));if(c!=null&&c.scan==STICK&&c.held>0)c=null;
            if(isNitro(c)){toggleNitro(c);release(fingers.put(id,null));invalidate();return true;}
            if(c==null&&onHudTarget(0,e.getX(index),e.getY(index))){tapKey(MAP_SCAN);fingers.put(id,null);return true;}
            if(c==null&&onHudTarget(1,e.getX(index),e.getY(index))){tapKey(ENGAGE_SCAN);fingers.put(id,null);return true;}
            if(c==null&&onHudTarget(2,e.getX(index),e.getY(index))){tapKey(SMS_SCAN);fingers.put(id,null);return true;}
            if(c==null&&onMenuLeftArrow(e.getX(index),e.getY(index))){tapKey(LEFT_SCAN);fingers.put(id,null);return true;}
            if(c==null&&pointerId<0&&hit(e.getX(index),e.getY(index))==null){pointerId=id;pointerTouch(e.getX(index),e.getY(index),0);}
            if(c!=null&&c.scan==GEARS&&c.held==0)c.gearKey=e.getY(index)/scale<c.area.centerY()?SHIFT_UP:SHIFT_DOWN;
            release(fingers.put(id,c));hold(c);if(c!=null&&c.scan==STICK)steer(c,e.getX(index));
            setNitroFinger(id,inNosZone(c,e.getX(index),e.getY(index)));
        } else if(action==MotionEvent.ACTION_MOVE) {
            // A thumb resting on the gas sends MOVE events at the touch rate
            // (120-240 Hz): redraw only when a finger changed control or steered,
            // otherwise the overlay costs ~10% of a core in RenderThread.
            boolean changed=lifted;
            for(int i=0;i<e.getPointerCount();++i) {
                int pointer=e.getPointerId(i);
                if(pointer==pointerId){pointerTouch(e.getX(i),e.getY(i),1);continue;}
                Control old=fingers.get(pointer),next=hit(e.getX(i),e.getY(i));
                if(old!=null&&old.scan==STICK) {steer(old,e.getX(i));changed=true;continue;}
                // Menu-style buttons do not slide; pedals and arrows follow the thumb.
                if(old!=null&&old.scan<0)continue;
                if(next!=null&&(next.scan==STICK&&next.held>0||next.scan<0&&next.scan!=STICK||isNitro(next)))next=null;
                if(aboveGas(old,e.getX(i),e.getY(i)))next=old;
                if(old!=next) {release(old);fingers.put(pointer,next);hold(next);if(next!=null&&next.scan==STICK)steer(next,e.getX(i));changed=true;}
                if(setNitroFinger(pointer,inNosZone(next,e.getX(i),e.getY(i))))changed=true;
            }
            if(!changed)return true;
        } else if(action==MotionEvent.ACTION_UP||action==MotionEvent.ACTION_POINTER_UP) {
            if(id==pointerId){pointerId=-1;pointerTouch(e.getX(index),e.getY(index),2);}
            Control c=fingers.remove(id); release(c); setNitroFinger(id,false);
            if(c!=null && c==hit(e.getX(index),e.getY(index))) {
                if(c.scan==MODE) {racing=!racing;layoutControls();}
                else if(c.scan==TEXT) {releaseAll();textInput.run();}
                else if(c.scan==EDIT) {releaseAll();openOptions.run();}   // the menu; editing is one of its rows
                performClick();
            }
            if(action==MotionEvent.ACTION_UP)releaseFingers();  // the last finger left
        }
        invalidate();return true;
    }
    @Override public boolean performClick() { super.performClick();return true; }
}
