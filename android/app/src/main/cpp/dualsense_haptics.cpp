// DualSense haptics over USB audio. On USB the pad is also a sound card: its output stream has four
// channels at 48 kHz, the first two for the speaker or headset, the third and fourth driving the left and
// right voice coil actuators directly (the "rumble" of its HID report is only an emulation the firmware
// makes from two motor levels). Android gives apps no isochronous transfers, so DualSenseUsb.java claims the
// audio streaming interface, selects the alternate setting with the endpoint and hands the connection's
// usbfs descriptor here; a thread keeps a few isochronous URBs in flight, each refilled with waveforms made
// from the player's car (engine firing, road texture, wheelspin, gear changes) and the game's own force
// feedback (knocks), plus the game's SMS sound on the pad's speaker.
#include <jni.h>
#include <android/log.h>
#include <linux/usbdevice_fs.h>
#include <linux/usb/ch9.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <errno.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "guest_runtime.h"

namespace {
constexpr float rate=48000.f, pi2=6.2831853f;
std::atomic<float> gain{0},strongLevel{0},weakLevel{0};
std::atomic<bool> driving{false},running{false};
std::atomic<float> speakerGain{1};
std::thread worker;

// The pad's speaker (channels 1 and 2; the pad plays the right one when its output path is the speaker):
// the game's own SMS sound when a new SMS comes in while driving (the phone widget's envelope appears).
// The sound is entry 15 of SOUND/GLOBAL/FE_COMMON_MB.abk, the bank the game keeps loaded in the city
// (picked by ear; the enum value of FE_SOUND_SMS_POPUP is 16, so the bank is not in enum order), decoded here from EA-XA and taken to 48 kHz.
std::vector<float> loadBankSound(const std::string& path,unsigned index){
    std::vector<float> out;
    FILE* f=std::fopen(path.c_str(),"rb");if(!f)return out;
    std::vector<uint8_t> d;uint8_t buf[65536];size_t n;
    while((n=std::fread(buf,1,sizeof buf,f))>0)d.insert(d.end(),buf,buf+n);
    std::fclose(f);
    size_t bnk=0;while(bnk+8<=d.size()&&std::memcmp(&d[bnk],"BNKl",4)!=0)++bnk;
    if(bnk+8>d.size())return out;
    unsigned count=d[bnk+6]|(d[bnk+7]<<8);if(index>=count)return out;
    size_t entry=bnk+0x18+4*index;if(entry+4>d.size())return out;
    uint32_t rel=d[entry]|(d[entry+1]<<8)|(d[entry+2]<<16)|(uint32_t(d[entry+3])<<24);
    size_t p=entry+rel;if(!rel||p+4>d.size()||std::memcmp(&d[p],"PT\0\0",4)!=0)return out;
    p+=4;uint32_t samples=0,sampleRate=22050,dataOffset=0;
    while(p<d.size()){
        uint8_t tag=d[p++];if(tag==0xff)break;if(tag>=0xfc)continue;
        if(p>=d.size())return out;uint8_t len=d[p++];uint32_t v=0;
        for(uint8_t i=0;i<len&&p<d.size();++i)v=(v<<8)|d[p++];
        if(tag==0x85)samples=v;else if(tag==0x84)sampleRate=v;else if(tag==0x88)dataOffset=v;
    }
    static const int c1t[4]={0,240,460,392},c2t[4]={0,0,-208,-220};
    std::vector<int16_t> pcm;pcm.reserve(samples);int h1=0,h2=0;p=bnk+dataOffset;
    while(pcm.size()<samples){
        if(p>=d.size())return out;
        uint8_t fi=d[p];
        if(fi==0xEE){
            if(p+0x3d>d.size())return out;
            h1=int16_t((d[p+1]<<8)|d[p+2]);h2=int16_t((d[p+3]<<8)|d[p+4]);
            for(int k=0;k<28;++k)pcm.push_back(int16_t((d[p+5+2*k]<<8)|d[p+6+2*k]));
            p+=0x3d;
        }else{
            if(p+0x0f>d.size())return out;
            int c1=c1t[(fi>>4)&3],c2=c2t[(fi>>4)&3],shift=(fi&15)+8;
            for(int k=0;k<28;++k){
                int nib=(d[p+1+k/2]>>(k%2?0:4))&15;
                int s=int32_t(uint32_t(nib)<<28)>>shift;
                s=std::max(-32768,std::min(32767,(s+c1*h1+c2*h2+128)>>8));
                pcm.push_back(int16_t(s));h2=h1;h1=s;
            }
            p+=0x0f;
        }
    }
    pcm.resize(samples);
    if(!sampleRate||pcm.empty())return out;
    double step=double(sampleRate)/rate;size_t frames=size_t(pcm.size()/step);out.reserve(frames);
    for(size_t i=0;i<frames;++i){double x=i*step;size_t a=size_t(x);double t=x-a;
        float s0=pcm[a],s1=a+1<pcm.size()?pcm[a+1]:s0;out.push_back(float((s0+(s1-s0)*t)/32768.));}
    return out;
}

struct Speaker{
    std::vector<float> sms;bool loaded=false;size_t at=0;bool playing=false;
    void load(){
        if(loaded)return;std::string root=guestGameRoot();if(root.empty())return;
        loaded=true;sms=loadBankSound(root+"/SOUND/GLOBAL/FE_COMMON_MB.abk",15);
        if(sms.empty()){std::string upper=root+"/Sound/Global/FE_COMMON_MB.abk";sms=loadBankSound(upper,15);}
        __android_log_print(ANDROID_LOG_INFO,"NFS","DualSense speaker: SMS sound %zu samples at 48 kHz from FE_COMMON_MB.abk",sms.size());
    }
    void play(){if(sms.empty())return;at=0;playing=true;__android_log_print(ANDROID_LOG_INFO,"NFS","DualSense speaker: SMS");}
    float next(){
        if(!playing)return 0;
        if(at>=sms.size()){playing=false;return 0;}
        return sms[at++];
    }
};

struct Synth{
    Speaker speaker;
    float drivenFor=0;int smsCheck=0;bool smsShown=true;
    float enginePhase=0,knockPhase=0,weakPhase=0,spinPhase=0,shiftPhase=0,stripPhase=0;
    float roadL=0,roadR=0,rpm=0,topRpm=0,shiftLeft=0,stripLeft=0,limiterPhase=0;
    int gear=-1;uint32_t noise=0x12345678u;
    float car[6]{};
    float white(){noise^=noise<<13;noise^=noise>>17;noise^=noise<<5;return int32_t(noise)*(1.f/2147483648.f);}
    // One packet of frames: haptic channels hl and hr, others silent.
    void render(int16_t* out,unsigned frames,unsigned channels,unsigned hl,unsigned hr){
        bool drive=driving.load();float g=gain.load(),strong=strongLevel.load(),weak=weakLevel.load();
        if(drive)guestCarState(car);
        float speed=drive?std::max(0.f,car[0]):0,throttle=drive?car[3]:0,slip=drive?car[4]:0;int surface=drive?int(car[5]):0;
        int nowGear=drive?int(car[1]):-1;
        if(drive&&car[2]>0)rpm+=(car[2]-rpm)*.2f;else if(!drive)rpm=0;
        if(drive&&nowGear>=2&&rpm>topRpm)topRpm=rpm;
        if(gear>=2&&nowGear>=2&&nowGear!=gear){shiftLeft=.035f;shiftPhase=0;}
        gear=nowGear;
        float packet=frames/rate;
        drivenFor=drive?drivenFor+packet:0;
        // A new SMS: the envelope shows after driving has gone on for 3 s (not the one there from the start).
        if(++smsCheck>=50){smsCheck=0;bool shown=drive&&guestSmsEnvelopeShown();
            if(drive)speaker.load();
            if(shown&&!smsShown&&drivenFor>3)speaker.play();
            smsShown=drive?shown:true;}
        bool limiter=drive&&topRpm>3000&&rpm>=.985f*topRpm&&throttle>.9f&&gear>=2;
        bool spin=drive&&slip>.15f&&throttle>.4f;
        // Engine: a four-cylinder four-stroke fires twice a turn, rpm/30 Hz (27 Hz at idle, 265 Hz at 7950).
        float engineHz=std::min(300.f,std::max(20.f,rpm/30.f));
        float engineAmp=drive&&rpm>300?.05f+.11f*throttle:0;
        // Road: noise through a low pass that opens with speed, heavier on rough surfaces.
        float rough=surface==17?.4f:surface==11||surface==16?.3f:surface==10?.25f:surface==8||surface==9?.22f:surface==15?.12f:.05f;
        float roadAmp=drive?rough*std::min(1.f,speed/50.f):0;
        float roadCut=std::min(.2f,(60.f+speed*4.f)*pi2/rate);
        // Rumble strip: a thump every 0.6 m.
        float stripHz=surface==13?speed/.6f:0;
        float spinAmp=spin?.3f*std::min(1.f,(slip-.15f)*3.f):0;
        for(unsigned i=0;i<frames;++i){
            float e=0;
            if(engineAmp>0){
                enginePhase+=engineHz/rate;if(enginePhase>=1)enginePhase-=1;
                e=engineAmp*(std::sin(pi2*enginePhase)+.35f*std::sin(2*pi2*enginePhase));
                if(limiter){limiterPhase+=18.f/rate;if(limiterPhase>=1)limiterPhase-=1;if(limiterPhase<.5f)e*=.15f;else e*=1.6f;}
            }
            roadL+=(white()-roadL)*roadCut;roadR+=(white()-roadR)*roadCut;
            float l=e+roadAmp*roadL*4.f,r=e+roadAmp*roadR*4.f;
            if(stripHz>0){stripPhase+=stripHz/rate;if(stripPhase>=1){stripPhase-=1;stripLeft=.012f;}}
            if(stripLeft>0){stripLeft-=1/rate;float t=std::sin(pi2*70.f*(.012f-stripLeft))*.5f;l+=t;r+=t;}
            if(spinAmp>0){spinPhase+=75.f/rate;if(spinPhase>=1)spinPhase-=1;float t=spinAmp*std::sin(pi2*spinPhase);l+=t;r+=t;}
            if(shiftLeft>0){shiftLeft-=1/rate;shiftPhase+=55.f/rate;float k=shiftLeft/.035f;float t=.8f*k*std::sin(pi2*shiftPhase);l+=t;r+=t;}
            // The game's force feedback: strong (knocks) as a deep shake in both, weak (its road texture) light.
            if(strong>0){knockPhase+=38.f/rate;if(knockPhase>=1)knockPhase-=1;float t=strong*std::sin(pi2*knockPhase);l+=t;r+=t;}
            if(weak>0){weakPhase+=140.f/rate;if(weakPhase>=1)weakPhase-=1;r+=.35f*weak*std::sin(pi2*weakPhase);}
            l=std::tanh(l*g);r=std::tanh(r*g);
            int16_t* f=out+i*channels;for(unsigned c=0;c<channels;++c)f[c]=0;
            int16_t sp=int16_t(std::lround(speaker.next()*speakerGain.load()*30000.f));f[0]=f[1]=sp;
            f[hl]=int16_t(std::lround(l*30000.f));f[hr]=int16_t(std::lround(r*30000.f));
        }
    }
};

void stream(int fd,unsigned endpoint,unsigned frames,unsigned packetBytes,unsigned channels){
    constexpr int urbCount=6,packets=8;
    struct Slot{usbdevfs_urb* urb;std::vector<int16_t> pcm;};
    std::vector<Slot> slots(urbCount);
    Synth synth;
    for(auto& s:slots){
        s.urb=static_cast<usbdevfs_urb*>(std::calloc(1,sizeof(usbdevfs_urb)+packets*sizeof(usbdevfs_iso_packet_desc)));
        s.pcm.assign(size_t(frames)*channels*packets,0);
    }
    auto submit=[&](Slot& s)->bool{
        for(int p=0;p<packets;++p)synth.render(s.pcm.data()+size_t(p)*frames*channels,frames,channels,2,3);
        usbdevfs_urb* u=s.urb;std::memset(u,0,sizeof(usbdevfs_urb)+packets*sizeof(usbdevfs_iso_packet_desc));
        u->type=USBDEVFS_URB_TYPE_ISO;u->endpoint=static_cast<unsigned char>(endpoint);u->flags=USBDEVFS_URB_ISO_ASAP;
        u->buffer=s.pcm.data();u->buffer_length=int(packetBytes*packets);u->number_of_packets=packets;u->usercontext=&s;
        for(int p=0;p<packets;++p)u->iso_frame_desc[p].length=packetBytes;
        return ioctl(fd,USBDEVFS_SUBMITURB,u)==0;
    };
    int inFlight=0;
    for(auto& s:slots)if(submit(s))++inFlight;
    __android_log_print(ANDROID_LOG_INFO,"NFS","DualSense haptics: streaming, %d URBs of %d x %u bytes in flight (errno %d)",inFlight,packets,packetBytes,inFlight?0:errno);
    unsigned long done=0,failed=0;auto logged=std::chrono::steady_clock::now();
    while(running.load()&&inFlight>0){
        pollfd p{fd,POLLOUT,0};poll(&p,1,100);
        void* reaped=nullptr;
        while(ioctl(fd,USBDEVFS_REAPURBNDELAY,&reaped)==0&&reaped){
            --inFlight;auto* u=static_cast<usbdevfs_urb*>(reaped);++done;if(u->status)++failed;
            if(u->status==-ENODEV||u->status==-ESHUTDOWN){running=false;break;}
            if(running.load()&&submit(*static_cast<Slot*>(u->usercontext)))++inFlight;
            reaped=nullptr;
        }
        if(errno==ENODEV)break;
        if(std::chrono::steady_clock::now()-logged>std::chrono::seconds(10)){logged=std::chrono::steady_clock::now();
            __android_log_print(ANDROID_LOG_INFO,"NFS","DualSense haptics: %lu URBs done, %lu with errors, gain %.2f",done,failed,gain.load());}
    }
    for(auto& s:slots)ioctl(fd,USBDEVFS_DISCARDURB,s.urb);
    for(int tries=0;inFlight>0&&tries<20;++tries){
        void* reaped=nullptr;
        if(ioctl(fd,USBDEVFS_REAPURBNDELAY,&reaped)==0&&reaped){--inFlight;continue;}
        pollfd p{fd,POLLOUT,0};poll(&p,1,20);
    }
    if(inFlight==0)for(auto& s:slots)std::free(s.urb);   // else the kernel may still touch them: leaked on purpose
    __android_log_print(ANDROID_LOG_INFO,"NFS","DualSense haptics: stopped after %lu URBs (%lu with errors)",done,failed);
}
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_nfsu2_androidevolved_DualSenseUsb_nativeHapticsStart(JNIEnv*,jclass,jint fd,jint endpoint,jint maxPacket,jint interval,jint channels,jint sampleBytes){
    if(running.load()||channels<4||sampleBytes!=2)return JNI_FALSE;
    int speed=ioctl(fd,USBDEVFS_GET_SPEED);
    // Isochronous period: 2^(bInterval-1) frames of 1 ms at full speed, microframes of 125 us at high speed.
    unsigned periodUs=(speed>=USB_SPEED_HIGH?125u:1000u)<<std::max(0,std::min(15,int(interval)-1));
    unsigned frames=unsigned(48000ull*periodUs/1000000ull);
    unsigned packetBytes=frames*unsigned(channels)*2u;
    __android_log_print(ANDROID_LOG_INFO,"NFS","DualSense haptics: endpoint %02x, max packet %d, interval %d, speed %d, %u frames (%u bytes) a packet",endpoint,maxPacket,interval,speed,frames,packetBytes);
    if(!frames||packetBytes>unsigned(maxPacket))return JNI_FALSE;
    running=true;
    worker=std::thread(stream,int(fd),unsigned(endpoint),frames,packetBytes,unsigned(channels));
    return JNI_TRUE;
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_DualSenseUsb_nativeHapticsStop(JNIEnv*,jclass){
    running=false;if(worker.joinable())worker.join();
}
// gain 0..1 (0: silent), the game's strong and weak force feedback 0..1, and whether the player drives.
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_DualSenseUsb_nativeHaptics(JNIEnv*,jclass,jfloat g,jfloat strong,jfloat weak,jboolean drive){
    gain=g;strongLevel=strong;weakLevel=weak;driving=drive==JNI_TRUE;
}
// The speaker's volume 0..1 from the overlay (0: off), kept across pad connections.
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_DualSenseUsb_nativeSpeakerVolume(JNIEnv*,jclass,jfloat volume){
    speakerGain=std::max(0.f,std::min(1.f,float(volume)));
}
