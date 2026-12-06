package com.nfsu2.androidevolved;

import android.content.Context;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbInterface;

/**
 * A DualSense (or DualSense Edge) on USB: its HID interface read and written by the app, for the adaptive
 * triggers no Android API reaches. Input report 0x01 (64 bytes), output report 0x02 (48 bytes): flags,
 * the two rumble motors, and from byte 11 and 22 the R2 and L2 trigger effects (11 bytes each; formats in
 * Nielk1's DualSense trigger effect notes: Off 0x05, Feedback 0x21, Vibration 0x26).
 */
final class DualSenseUsb extends UsbPad {
    private static final byte[] OFF={0x05,0,0,0,0,0,0,0,0,0,0};
    private int left,right;
    private byte[] l2=OFF,r2=OFF;
    private boolean sent;
    private int rgb=-1;
    private volatile float brake;
    /** The audio streaming interface (alternate 0) while its haptic channels stream, else null. */
    private UsbInterface audio;
    private static native boolean nativeHapticsStart(int fd,int endpoint,int maxPacket,int interval,int channels,int sampleBytes);
    private static native void nativeHapticsStop();
    private static native void nativeHaptics(float gain,float strong,float weak,boolean driving);
    private static native void nativeSpeakerVolume(float volume);
    /** The pad speaker's volume, 0 (silent) .. 1; kept across connections. */
    static void speakerVolume(float volume){nativeSpeakerVolume(Math.max(0,Math.min(1,volume)));}

    DualSenseUsb(Context context,Runnable changed){super(context,changed);}
    @Override protected String kind(){return "DualSense";}

    @Override protected UsbInterface match(UsbDevice candidate){
        if(candidate.getVendorId()!=0x054c)return null;
        int product=candidate.getProductId();
        if(product!=0x0ce6&&product!=0x0df2)return null;   // DualSense, DualSense Edge
        for(int i=0;i<candidate.getInterfaceCount();i++){
            UsbInterface intf=candidate.getInterface(i);
            if(intf.getInterfaceClass()==3)return intf;     // HID (the others are audio)
        }
        return null;
    }

    // Byte 1..4 sticks (0..255, y down), 5 and 6 L2 and R2, 8 d-pad hat (low nibble, 8: none) and the face
    // buttons, 9 shoulders, create, options and stick clicks, 10 PS and touchpad click.
    @Override protected void report(byte[] b,int n){
        if(n<11||b[0]!=0x01)return;
        int b8=b[8]&255,b9=b[9]&255,b10=b[10]&255,buttons=0;
        if((b8&0x20)!=0)buttons|=1;          // cross: A
        if((b8&0x40)!=0)buttons|=1<<1;       // circle: B
        if((b8&0x10)!=0)buttons|=1<<2;       // square: X
        if((b8&0x80)!=0)buttons|=1<<3;       // triangle: Y
        if((b9&0x01)!=0)buttons|=1<<4;       // L1
        if((b9&0x02)!=0)buttons|=1<<5;       // R1
        if((b9&0x20)!=0)buttons|=1<<8;       // options: Start
        if((b9&0x10)!=0||(b10&0x02)!=0)buttons|=1<<9;   // create or touchpad click: Select
        if((b9&0x40)!=0)buttons|=1<<10;      // L3
        if((b9&0x80)!=0)buttons|=1<<11;      // R3
        int hat=b8&0x0f;
        if(hat==7||hat==0||hat==1)buttons|=1<<12;   // up
        if(hat>=3&&hat<=5)buttons|=1<<13;           // down
        if(hat>=5&&hat<=7)buttons|=1<<14;           // left
        if(hat>=1&&hat<=3)buttons|=1<<15;           // right
        float[] axes={axis(b[1]),axis(b[2]),axis(b[3]),axis(b[4]),(b[5]&255)/255f,(b[6]&255)/255f};
        brake=axes[4];
        guide((b10&0x01)!=0);   // PS
        deliver(buttons,axes);
    }
    private static float axis(byte v){return stick(((v&255)-127.5f)/127.5f,.08f);}

    private byte[] output(int strong,int weak,byte[] left2,byte[] right2){
        byte[] r=new byte[48];
        r[0]=0x02;
        // Rumble in compatible mode (motor levels, not audio haptics) only while the audio stream is not ours.
        r[1]=(byte)(audio!=null?0x04|0x08:0x01|0x02|0x04|0x08);
        if(audio==null){r[3]=(byte)weak;r[4]=(byte)strong;}
        System.arraycopy(right2,0,r,11,11);
        System.arraycopy(left2,0,r,22,11);
        if(audio==null)r[39]=0x04;     // rumble emulation v2, which firmware 2.24 and later wants
        else{
            // The speaker plays the sounds of the audio stream: speaker volume and audio control valid,
            // output path 3 (the speaker, from the right channel), volume 0x64, speaker preamp gain 2.
            r[1]|=(byte)(0x20|0x80);r[6]=0x64;r[8]=0x30;
            r[2]|=(byte)0x80;r[38]=0x02;
        }
        if(rgb>=0){r[2]|=0x04;r[45]=(byte)(rgb>>16);r[46]=(byte)(rgb>>8);r[47]=(byte)rgb;}   // light bar
        return r;
    }
    @Override protected byte[] quiet(){return output(0,0,OFF,OFF);}

    /** Haptics over the pad's sound card: the streaming interface with an isochronous OUT endpoint and four
     *  channels (speaker left and right, then the left and right actuators), found in the raw descriptors
     *  because Android keeps the audio class ones to itself. */
    @Override protected void opened(){
        android.hardware.usb.UsbDeviceConnection c=connection();android.hardware.usb.UsbDevice d=device();
        byte[] raw=c!=null?c.getRawDescriptors():null;if(raw==null)return;
        int intfNumber=-1,alt=-1,cls=0,sub=0,channels=0,sampleBytes=0,endpoint=-1,maxPacket=0,interval=0;
        int foundIntf=-1,foundAlt=-1,foundChannels=0,foundBytes=0,foundEp=-1,foundMax=0,foundInterval=0;
        for(int i=0;i+1<raw.length&&(raw[i]&255)>=2;i+=raw[i]&255){
            int len=raw[i]&255,type=raw[i+1]&255;if(i+len>raw.length)break;
            if(type==4&&len>=9){intfNumber=raw[i+2]&255;alt=raw[i+3]&255;cls=raw[i+5]&255;sub=raw[i+6]&255;channels=sampleBytes=0;}
            else if(type==0x24&&cls==1&&sub==2&&len>=8&&(raw[i+2]&255)==2){channels=raw[i+4]&255;sampleBytes=raw[i+5]&255;}
            else if(type==5&&len>=7&&cls==1&&sub==2){
                int address=raw[i+2]&255,attributes=raw[i+3]&255;
                if((address&0x80)==0&&(attributes&3)==1&&channels>=4&&foundEp<0){
                    foundIntf=intfNumber;foundAlt=alt;foundChannels=channels;foundBytes=sampleBytes;foundEp=address;
                    foundMax=(raw[i+4]&255)|((raw[i+5]&7)<<8);foundInterval=raw[i+6]&255;
                }
            }
        }
        if(foundEp<0){android.util.Log.i("NFS","DualSense haptics: no four-channel audio output, motor rumble only");return;}
        UsbInterface zero=null,streaming=null;
        for(int i=0;i<d.getInterfaceCount();i++){
            UsbInterface intf=d.getInterface(i);
            if(intf.getId()!=foundIntf)continue;
            if(intf.getAlternateSetting()==0)zero=intf;else if(intf.getAlternateSetting()==foundAlt)streaming=intf;
        }
        if(zero==null||streaming==null||!c.claimInterface(zero,true)){android.util.Log.w("NFS","DualSense haptics: cannot claim audio interface "+foundIntf);return;}
        if(!c.setInterface(streaming)){c.releaseInterface(zero);android.util.Log.w("NFS","DualSense haptics: cannot select alternate "+foundAlt);return;}
        // 48 kHz, the only rate it has (UAC1 SET_CUR sampling frequency on the endpoint).
        c.controlTransfer(0x22,0x01,0x0100,foundEp,new byte[]{(byte)0x80,(byte)0xBB,0},3,100);
        if(!nativeHapticsStart(c.getFileDescriptor(),foundEp,foundMax,foundInterval,foundChannels,foundBytes)){
            c.setInterface(zero);c.releaseInterface(zero);android.util.Log.w("NFS","DualSense haptics: stream not started");return;
        }
        audio=zero;
        android.util.Log.i("NFS","DualSense haptics: interface "+foundIntf+" alternate "+foundAlt+", "+foundChannels+" channels of "+foundBytes+" bytes");
    }
    @Override protected void closing(){
        if(audio==null)return;
        nativeHapticsStop();
        android.hardware.usb.UsbDeviceConnection c=connection();
        if(c!=null){c.setInterface(audio);c.releaseInterface(audio);}
        audio=null;
    }
    @Override boolean hasHaptics(){return audio!=null;}
    @Override void haptics(float gain,float strong,float weak,boolean driving){if(audio!=null)nativeHaptics(gain,strong,weak,driving);}
    @Override protected void reset(){left=right=0;l2=r2=OFF;sent=false;rgb=-1;brake=0;}
    @Override float brakePressed(){return brake;}
    @Override void light(int color){if(color==rgb&&sent)return;rgb=color&0xffffff;flush();}
    @Override boolean hasAdaptiveTriggers(){return true;}

    @Override void motors(int strong,int weak,int leftTrigger,int rightTrigger){
        if(strong==left&&weak==right&&sent)return;
        left=strong;right=weak;flush();
    }
    @Override void triggers(byte[] left2,byte[] right2){
        if(left2==null)left2=OFF;if(right2==null)right2=OFF;
        if(java.util.Arrays.equals(left2,l2)&&java.util.Arrays.equals(right2,r2)&&sent)return;
        l2=left2;r2=right2;flush();
    }
    private void flush(){if(!active())return;sent=true;post(output(left,right,l2,r2));}

    /** Resistance from zone position (0..9 of the travel) to the end, strength 1..8. */
    static byte[] feedback(int position,int strength){
        if(strength<=0)return OFF;
        position=Math.max(0,Math.min(9,position));strength=Math.min(8,strength);
        int force=(strength-1)&7;long zones=0;int active=0;
        for(int i=position;i<10;i++){zones|=(long)force<<(3*i);active|=1<<i;}
        return new byte[]{0x21,(byte)active,(byte)(active>>8),(byte)zones,(byte)(zones>>8),(byte)(zones>>16),(byte)(zones>>24),0,0,0,0};
    }
    /** The trigger shakes from zone position to the end, amplitude 1..8, frequency in Hz. */
    static byte[] vibration(int position,int amplitude,int frequency){
        if(amplitude<=0||frequency<=0)return OFF;
        position=Math.max(0,Math.min(9,position));amplitude=Math.min(8,amplitude);
        int strength=(amplitude-1)&7;long zones=0;int active=0;
        for(int i=position;i<10;i++){zones|=(long)strength<<(3*i);active|=1<<i;}
        return new byte[]{0x26,(byte)active,(byte)(active>>8),(byte)zones,(byte)(zones>>8),(byte)(zones>>16),(byte)(zones>>24),0,0,(byte)frequency,0};
    }
}
