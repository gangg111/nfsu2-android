package com.nfsu2.androidevolved;

import android.content.Context;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbInterface;

/**
 * An Xbox One / Series pad on USB (GIP protocol). Phone kernels often build xpad without force feedback (the
 * Galaxy Z Fold7: no FF events on the pad, Android lists no vibrator), so only the app can rumble it, and
 * then all four motors: both handles and both triggers.
 */
final class XboxUsb extends UsbPad {
    private int sequence;
    private int[] motors={0,0,0,0};
    private volatile float brake;
    private int otherLogged;
    @Override float brakePressed(){return brake;}

    XboxUsb(Context context,Runnable changed){super(context,changed);}
    @Override protected String kind(){return "Xbox";}

    /** The GIP interface (class 0xFF, subclass 0x47, protocol 0xD0) of a Microsoft pad, or null. */
    @Override protected UsbInterface match(UsbDevice candidate){
        if(candidate.getVendorId()!=0x045e)return null;
        for(int i=0;i<candidate.getInterfaceCount();i++){
            UsbInterface intf=candidate.getInterface(i);
            if(intf.getInterfaceClass()==0xff&&intf.getInterfaceSubclass()==0x47&&intf.getInterfaceProtocol()==0xd0)return intf;
        }
        return null;
    }
    @Override protected void opened(){
        sequence=0;
        // Power on, as xpad does for every Xbox One pad (harmless when it already is).
        send(packet(new byte[]{0x05,0x20,0,0x01,0x00}));
        send(packet(new byte[]{0x05,0x20,0,0x0f,0x06}));
    }
    private synchronized byte[] packet(byte[] p){p[2]=(byte)(sequence++);return p;}

    @Override protected void report(byte[] b,int n){
        if(n<4)return;
        // Packets with the "needs ack" bit (the guide button) are acknowledged, or the pad repeats them.
        if((b[1]&0x10)!=0)send(packet(new byte[]{0x01,0x20,b[2],0x09,0x00,b[0],0x20,b[3],0,0,0,0,0}));
        // GIP 0x07: the Xbox button, byte 4 bit 0 (its own packet, acknowledged above).
        if(b[0]!=0x20&&otherLogged<40){otherLogged++;StringBuilder hex=new StringBuilder();
            for(int i=0;i<Math.min(n,12);i++)hex.append(String.format(" %02x",b[i]&255));
            android.util.Log.i("NFS","Xbox USB packet"+hex+" ("+n+" bytes)");}
        if(b[0]==0x07&&n>=5){guide((b[4]&3)!=0);return;}
        if(b[0]!=0x20||n<18)return;
        // GIP input report 0x20: byte 4 menu/view/A/B/X/Y, byte 5 d-pad, bumpers and stick clicks, LT and RT
        // 0..1023, then the sticks as signed 16-bit (Y up).
        int b4=b[4]&255,b5=b[5]&255,buttons=0;
        if((b4&0x10)!=0)buttons|=1;          // A
        if((b4&0x20)!=0)buttons|=1<<1;       // B
        if((b4&0x40)!=0)buttons|=1<<2;       // X
        if((b4&0x80)!=0)buttons|=1<<3;       // Y
        if((b5&0x10)!=0)buttons|=1<<4;       // LB
        if((b5&0x20)!=0)buttons|=1<<5;       // RB
        if((b4&0x04)!=0)buttons|=1<<8;       // Menu: Start
        if((b4&0x08)!=0)buttons|=1<<9;       // View: Select
        if((b5&0x40)!=0)buttons|=1<<10;      // left stick click
        if((b5&0x80)!=0)buttons|=1<<11;      // right stick click
        if((b5&0x01)!=0)buttons|=1<<12;      // d-pad up
        if((b5&0x02)!=0)buttons|=1<<13;      // down
        if((b5&0x04)!=0)buttons|=1<<14;      // left
        if((b5&0x08)!=0)buttons|=1<<15;      // right
        float[] axes={axis(b,10),-axis(b,12),axis(b,14),-axis(b,16),trigger(b,6),trigger(b,8)};
        brake=axes[4];
        deliver(buttons,axes);
    }
    private static float axis(byte[] b,int at){return stick((short)((b[at]&255)|(b[at+1]<<8))/32767f,.08f);}
    private static float trigger(byte[] b,int at){return Math.min(1023,(b[at]&255)|((b[at+1]&255)<<8))/1023f;}

    /** Motor levels 0..100: left trigger, right trigger, left (heavy) handle, right (light) handle. */
    private static byte[] rumblePacket(int lt,int rt,int left,int right){
        // 0x0f enables all four motors; on 0xff x10 ms, off 0, repeat 0xeb: held until the next packet.
        return new byte[]{0x09,0x00,0,0x09,0x00,0x0f,(byte)lt,(byte)rt,(byte)left,(byte)right,(byte)0xff,0x00,(byte)0xeb};
    }
    @Override protected byte[] quiet(){return packet(rumblePacket(0,0,0,0));}
    @Override protected void reset(){motors=new int[]{0,0,0,0};brake=0;}
    @Override boolean hasTriggerMotors(){return true;}
    /** Sends only changes. */
    @Override void motors(int left,int right,int leftTrigger,int rightTrigger){
        int[] want={percent(leftTrigger),percent(rightTrigger),percent(left),percent(right)};
        if(!active()||java.util.Arrays.equals(want,motors))return;
        motors=want;
        post(packet(rumblePacket(want[0],want[1],want[2],want[3])));
    }
}
