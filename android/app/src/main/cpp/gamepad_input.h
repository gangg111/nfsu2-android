#pragma once
#include <android/input.h>
#include <android/keycodes.h>
#include <android/log.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <utility>

// Raw pad state for the guest's DirectInput joystick (guest_input.inc): sticks
// and triggers in -1..1 / 0..1, buttons in the XInput-for-DirectInput order
// (A B X Y LB RB Back Start LS RS) and the d-pad as a hat.
// Where one pad reports its triggers and right stick (GameActivity.padAxes, from the device's axis
// ranges). Most pads: LTRIGGER/BRAKE, RTRIGGER/GAS and Z/RZ; generic HID and older PlayStation pads put
// the triggers on Z/RZ or RX/RY instead. full: the trigger rests at -1 (range -1..1), counted only after
// it was seen resting, since some pads report 0 until the first press.
struct PadAxes {
    int32_t lt=-1,rt=-1,rx=AMOTION_EVENT_AXIS_Z,ry=AMOTION_EVENT_AXIS_RZ;   // -1: LTRIGGER/BRAKE (RTRIGGER/GAS)
    bool ltFull=false,rtFull=false,ltArmed=false,rtArmed=false;
    // Both pairs Z/RZ and RX/RY go -1..1 and nothing says which holds the triggers: the pair seen resting
    // at -1 together is them (sticks rest at 0), swapped in on first sight.
    bool autoPair=false;
    // How BUTTON_1..14 read on this pad (GamepadInput::buttonFor): 0 positional (generic HID, the Switch
    // Pro Controller without its driver), 1 PlayStation without a key layout (square, cross, circle,
    // triangle...), 2 PlayStation with one (BUTTON_1 is the touchpad click, not a face button).
    uint8_t order=0;
};
struct GuestPadState {
    float leftX=0,leftY=0,rightX=0,rightY=0,leftTrigger=0,rightTrigger=0;
    uint32_t buttons=0;
    int hatX=0,hatY=0;
};

// Physical gamepads (Bluetooth or USB). The game reads them as a DirectInput
// joystick (GuestPadState). Until it acquires that joystick, and on screens that
// only take the keyboard, buttons, sticks, triggers and the hat are also folded
// into DirectInput scan codes, with a racing layout while driving and a menu
// layout elsewhere. Keys are recomputed from the whole pad state on every
// event, so a button and a stick that both mean "left" never release each other.
class GamepadInput {
public:
    enum Button : unsigned {A,B,X,Y,L1,R1,L2,R2,Start,Select,ThumbL,ThumbR,Up,Down,Left,Right,ButtonCount};
    // Driving actions the player assigns to pad buttons in the overlay (GameActivity.PAD_ACTIONS, same
    // order), with the game's keyboard key for each. -1: no button.
    enum Action : unsigned {Gas,Brake,Handbrake,Camera,ShiftDown,ShiftUp,Nitrous,LookBack,Sms,Map,Pause,Engage,ActionCount};
    static constexpr uint8_t actionScan[ActionCount]={0xc8,0xd0,0x39,0x2e,0x1d,0x2a,0x38,0x30,0x0f,0x32,0x01,0x1c};
    // Set from the Java UI thread, read on the input thread; version bumps make refresh() reapply.
    static inline std::array<std::atomic<int>,ActionCount> actionButton{{{R2},{L2},{B},{Y},{L1},{R1},{A},{X},{Right},{Select},{Start},{Up}}};
    static inline std::atomic<unsigned> actionVersion{0};
    static void setActions(const int* buttons,unsigned count){
        for(unsigned i=0;i<ActionCount&&i<count;++i)actionButton[i]=buttons[i]>=0&&buttons[i]<int(ButtonCount)?buttons[i]:-1;
        ++actionVersion;
    }
    template<class SetKey>
    bool key(const AInputEvent* event,const PadAxes& pad,bool driving,SetKey&& setKey){
        int32_t code=AKeyEvent_getKeyCode(event),action=AKeyEvent_getAction(event);
        int button=buttonFor(code,pad.order);
        if(button<0){
            if(isGamepad(event)&&action==AKEY_EVENT_ACTION_DOWN&&AKeyEvent_getRepeatCount(event)==0)
                __android_log_print(ANDROID_LOG_INFO,"NFSU2","Gamepad key %d not mapped (device %d)",code,AInputEvent_getDeviceId(event));
            return false;
        }
        if(action!=AKEY_EVENT_ACTION_DOWN&&action!=AKEY_EVENT_ACTION_UP)return true;
        buttons_[button]=action==AKEY_EVENT_ACTION_DOWN;
        apply(driving,setKey);return true;
    }
    // Both triggers 0..1 as this pad reports them.
    static void triggers(const AInputEvent* event,PadAxes& pad,float& left,float& right){
        auto axis=[&](int32_t which){return AMotionEvent_getAxisValue(event,which,0);};
        if(pad.autoPair&&pad.lt>=0&&pad.rx>=0){
            if(axis(pad.rx)<-.95f&&axis(pad.ry)<-.95f){
                std::swap(pad.lt,pad.rx);std::swap(pad.rt,pad.ry);pad.ltFull=pad.rtFull=true;pad.autoPair=false;
                __android_log_print(ANDROID_LOG_INFO,"NFSU2","Pad %d: triggers are on axes %d/%d",AInputEvent_getDeviceId(event),pad.lt,pad.rt);
            }else if(axis(pad.lt)<-.95f&&axis(pad.rt)<-.95f)pad.autoPair=false;
        }
        auto one=[&](int32_t which,bool full,bool& armed,int32_t usual,int32_t alias){
            if(which<0)return std::fmax(axis(usual),axis(alias));
            float v=axis(which);if(!full)return std::fmax(0.f,v);
            if(v<-.5f)armed=true;
            return armed?std::fmax(0.f,(v+1.f)*.5f):0.f;
        };
        left=one(pad.lt,pad.ltFull,pad.ltArmed,AMOTION_EVENT_AXIS_LTRIGGER,AMOTION_EVENT_AXIS_BRAKE);
        right=one(pad.rt,pad.rtFull,pad.rtArmed,AMOTION_EVENT_AXIS_RTRIGGER,AMOTION_EVENT_AXIS_GAS);
    }
    template<class SetKey>
    bool motion(const AInputEvent* event,PadAxes& pad,bool driving,SetKey&& setKey){
        if(!(AInputEvent_getSource(event)&AINPUT_SOURCE_CLASS_JOYSTICK))return false;
        auto axis=[&](int32_t which){return AMotionEvent_getAxisValue(event,which,0);};
        stickX_=axis(AMOTION_EVENT_AXIS_X);stickY_=axis(AMOTION_EVENT_AXIS_Y);
        hatX_=axis(AMOTION_EVENT_AXIS_HAT_X);hatY_=axis(AMOTION_EVENT_AXIS_HAT_Y);
        rightX_=pad.rx<0?0.f:axis(pad.rx);rightY_=pad.ry<0?0.f:axis(pad.ry);
        triggers(event,pad,leftTrigger_,rightTrigger_);
        apply(driving,setKey);return true;
    }
    // A pad read by the app itself (XboxUsb.java, an Xbox pad on USB whose kernel driver has no rumble):
    // buttons as bits of Button, axes {left X, left Y, right X, right Y, LT, RT}; the d-pad comes as buttons.
    template<class SetKey>
    void raw(uint32_t buttons,const float axes[6],bool driving,SetKey&& setKey){
        for(unsigned b=0;b<ButtonCount;++b)buttons_[b]=(buttons>>b)&1u;
        stickX_=axes[0];stickY_=axes[1];rightX_=axes[2];rightY_=axes[3];leftTrigger_=axes[4];rightTrigger_=axes[5];hatX_=hatY_=0;
        apply(driving,setKey);
    }
    // The game switched between menus and driving, or started/stopped reading
    // the pad as a joystick: remap whatever is held.
    // Also after the player reassigned the driving buttons. true when it remapped (the joystick the game
    // sees changes with driving too: padState).
    template<class SetKey> bool refresh(bool driving,SetKey&& setKey){
        if(driving==driving_&&emulate_==sentEmulation_&&actionVersion.load()==sentVersion_)return false;
        apply(driving,setKey);return true;
    }
    template<class SetKey> void releaseAll(SetKey&& setKey){
        buttons_.fill(false);stickX_=stickY_=rightX_=rightY_=hatX_=hatY_=leftTrigger_=rightTrigger_=0;apply(driving_,setKey);
    }
    // false while the game reads the pad as a DirectInput joystick.
    void setKeyEmulation(bool emulate){emulate_=emulate;}
    // While driving the game's joystick keeps only the sticks' steering and look axes: buttons, triggers,
    // the hat and the left stick's Y reach the game as the keys the player assigned (apply), so the
    // overlay's layout holds whatever the game's own controller setup says.
    GuestPadState padState()const{
        GuestPadState state;
        state.leftX=stickX_;state.rightX=rightX_;state.rightY=rightY_;
        if(driving_)return state;
        state.leftY=stickY_;
        state.leftTrigger=std::fmax(leftTrigger_,buttons_[L2]?1.f:0.f);
        state.rightTrigger=std::fmax(rightTrigger_,buttons_[R2]?1.f:0.f);
        static constexpr Button order[]={A,B,X,Y,L1,R1,Select,Start,ThumbL,ThumbR};
        for(unsigned i=0;i<10;++i)if(buttons_[order[i]])state.buttons|=1u<<i;
        state.hatX=buttons_[Left]||hatX_<-.5f?-1:buttons_[Right]||hatX_>.5f?1:0;
        state.hatY=buttons_[Up]||hatY_<-.5f?-1:buttons_[Down]||hatY_>.5f?1:0;
        return state;
    }
    static bool isGamepad(const AInputEvent* event){
        int32_t source=AInputEvent_getSource(event);
        return (source&AINPUT_SOURCE_GAMEPAD)==AINPUT_SOURCE_GAMEPAD||(source&AINPUT_SOURCE_JOYSTICK)==AINPUT_SOURCE_JOYSTICK;
    }
private:
    std::array<bool,ButtonCount> buttons_{};
    float stickX_=0,stickY_=0,rightX_=0,rightY_=0,hatX_=0,hatY_=0,leftTrigger_=0,rightTrigger_=0;
    std::array<bool,256> sent_{};
    bool driving_=false,emulate_=true,sentEmulation_=true;
    unsigned sentVersion_=0;

public:
    static int buttonFor(int32_t code,int order=0){
        if(order==1)switch(code){
        case AKEYCODE_BUTTON_1:return X;case AKEYCODE_BUTTON_2:return A;case AKEYCODE_BUTTON_3:return B;
        case AKEYCODE_BUTTON_4:return Y;case AKEYCODE_BUTTON_13:case AKEYCODE_BUTTON_14:return -1;
        default:break;
        }
        if(order==2&&code==AKEYCODE_BUTTON_1)return -1;
        switch(code){
        case AKEYCODE_BUTTON_A:case AKEYCODE_BUTTON_1:return A;
        case AKEYCODE_BUTTON_B:case AKEYCODE_BUTTON_2:return B;
        case AKEYCODE_BUTTON_X:case AKEYCODE_BUTTON_3:return X;
        case AKEYCODE_BUTTON_Y:case AKEYCODE_BUTTON_4:return Y;
        case AKEYCODE_BUTTON_L1:case AKEYCODE_BUTTON_5:return L1;
        case AKEYCODE_BUTTON_R1:case AKEYCODE_BUTTON_6:return R1;
        case AKEYCODE_BUTTON_L2:case AKEYCODE_BUTTON_7:return L2;
        case AKEYCODE_BUTTON_R2:case AKEYCODE_BUTTON_8:return R2;
        case AKEYCODE_BUTTON_SELECT:case AKEYCODE_BUTTON_9:case AKEYCODE_BACK:return Select;
        case AKEYCODE_BUTTON_START:case AKEYCODE_BUTTON_10:case AKEYCODE_MENU:return Start;
        case AKEYCODE_BUTTON_THUMBL:case AKEYCODE_BUTTON_11:return ThumbL;
        case AKEYCODE_BUTTON_THUMBR:case AKEYCODE_BUTTON_12:return ThumbR;
        case AKEYCODE_DPAD_UP:return Up;case AKEYCODE_DPAD_DOWN:return Down;
        case AKEYCODE_DPAD_LEFT:return Left;case AKEYCODE_DPAD_RIGHT:return Right;
        case AKEYCODE_DPAD_CENTER:return A;
        default:return -1;
        }
    }
private:
    template<class SetKey> void apply(bool driving,SetKey& setKey){
        std::array<bool,256> want{};
        // Hysteresis keeps a stick resting near the threshold from chattering.
        auto past=[&](float value,unsigned scan){return value>(sent_[scan]?.25f:.4f);};
        bool left=buttons_[Left]||hatX_<-.5f||past(-stickX_,0xcb),right=buttons_[Right]||hatX_>.5f||past(stickX_,0xcd);
        bool up=buttons_[Up]||hatY_<-.5f,down=buttons_[Down]||hatY_>.5f;
        want[0xcb]=left;want[0xcd]=right;
        if(driving){
            // The overlay's assignment (default: R2 gas, L2 brake/reverse, B/circle handbrake,
            // Y/triangle camera, L1/R1 shift down/up, A/cross nitrous, X/square look back, d-pad right
            // SMS, Select map, Start pause, d-pad up
            // Engage: Enter, which goes into the garage, shop or race under the marker). A d-pad direction nobody took still steers, drives or brakes.
            bool taken[ButtonCount]={};
            for(unsigned action=0;action<ActionCount;++action){
                int b=actionButton[action].load();unsigned scan=actionScan[action];
                if(b<0)continue;
                taken[b]=true;
                bool held=buttons_[b]||(b==R2&&past(rightTrigger_,scan))||(b==L2&&past(leftTrigger_,scan))||
                        (b==Left&&hatX_<-.5f)||(b==Right&&hatX_>.5f)||(b==Up&&hatY_<-.5f)||(b==Down&&hatY_>.5f);
                want[scan]=want[scan]||held;
            }
            bool padLeft=!taken[Left]&&(buttons_[Left]||hatX_<-.5f),padRight=!taken[Right]&&(buttons_[Right]||hatX_>.5f);
            want[0xcb]=want[0xcb]||padLeft||(emulate_&&past(-stickX_,0xcb));
            want[0xcd]=want[0xcd]||padRight||(emulate_&&past(stickX_,0xcd));
            // The game reads the stick as its joystick's X axis when it holds the pad (padState), not as keys too.
            want[0xc8]=want[0xc8]||(!taken[Up]&&up);want[0xd0]=want[0xd0]||(!taken[Down]&&down);
        }else{
            want[0xc8]=up||past(-stickY_,0xc8);want[0xd0]=down||past(stickY_,0xd0);
            want[0x1c]=buttons_[A]||buttons_[Start];want[0x01]=buttons_[B]||buttons_[Select];
            want[0x39]=buttons_[X];want[0x2a]=buttons_[Y];
        }
        driving_=driving;sentEmulation_=emulate_;sentVersion_=actionVersion.load();
        if(!emulate_&&!driving)want.fill(false);
        for(unsigned scan=0;scan<256;++scan)if(want[scan]!=sent_[scan]){sent_[scan]=want[scan];setKey(scan,want[scan]);}
    }
};
