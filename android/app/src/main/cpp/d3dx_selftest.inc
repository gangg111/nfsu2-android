// Differential test: native ID3DXEffect (Wine, d3dx_bridge.inc) against the
// translated static D3DX of SPEED2.EXE, on the game's own effects and the real
// device. Enabled by /sdcard/nfsu2/fx_selftest; runs once per effect the game creates.
//
// Both effects are driven through their guest COM objects (so the native side
// includes the marshaling) with identical random parameter values. After
// BeginPass+CommitChanges, after a second CommitChanges with new values, and
// after End, the device state the effects can touch is read back (render,
// sampler and texture stage states, textures, transforms, shader bytecode,
// every shader constant) and compared bit for bit. A control comparison with
// one perturbed value must report a mismatch, or the test proves nothing.
// Effect pools are not exercised (both sides run without a pool).
bool fxSelftestBypass=false;
bool fxSelftestEnabled(){static const bool enabled=access("/sdcard/nfsu2/fx_selftest",F_OK)==0;return enabled;}
uint32_t fxSelftestCases=0,fxSelftestMismatches=0,fxSelftestEffects=0;
bool fxSelftestControlDone=false;
uint32_t guestMethod(uint32_t object,uint32_t slot){return read32(read32(object)+slot*4);}
uint32_t guestInvoke(uint32_t object,uint32_t slot,std::initializer_list<uint32_t> rest){
    std::vector<uint32_t> args{object};args.insert(args.end(),rest);return callGuest(guestMethod(object,slot),args);
}
uint32_t compareSnapshots(const char* step,uint32_t technique,uint32_t pass,const std::vector<uint32_t>& a,const std::vector<uint32_t>& b){
    uint32_t differences=0;
    for(size_t i=0;i<a.size()&&i<b.size();++i)if(a[i]!=b[i]){
        if(++differences<=16)NFS_RUNTIME_LOG(ANDROID_LOG_ERROR,"NFSU2","FX selftest %s t%u p%u: %s translated=%08x native=%08x",
            step,technique,pass,d3d9TestLabel(i).c_str(),a[i],b[i]);}
    if(a.size()!=b.size())++differences;
    return differences;
}
void fxSelftest(uint32_t device,uint32_t module,uint32_t resource,uint32_t flags,uint32_t data,uint32_t size){
    uint32_t out=allocate(16);write32(out,0);write32(out+4,0);
    fxSelftestBypass=true;uint32_t status=callGuest(0x00640C02u,{device,module,resource,0,0,flags,0,out,0});fxSelftestBypass=false;
    uint32_t translated=read32(out);
    createGuestD3DXEffect(device,data,size,flags,0,out+4,0);uint32_t native=read32(out+4);
    if(!translated||!native){NFS_RUNTIME_LOG(ANDROID_LOG_ERROR,"NFSU2","FX selftest: create failed translated=%08x(%08x) native=%08x",translated,status,native);return;}
    ++fxSelftestEffects;
    static uint32_t textures[2]={};if(!textures[0]){textures[0]=d3d9TestTexture(device,1);textures[1]=d3d9TestTexture(device,2);}
    uint32_t desc=allocate(64);
    // GetDesc (slot 3): Creator, Parameters, Techniques, Functions.
    guestInvoke(native,3,{desc});uint32_t parameters=read32(desc+4),techniques=read32(desc+8);
    struct Parameter{uint32_t a,b,type,cls,bytes;};std::vector<Parameter> params;
    for(uint32_t i=0;i<parameters;++i){
        Parameter p{guestInvoke(translated,8,{0,i}),guestInvoke(native,8,{0,i}),0,0,0};
        guestInvoke(native,4,{p.b,desc});p.cls=read32(desc+8);p.type=read32(desc+12);p.bytes=read32(desc+40);params.push_back(p);}
    uint32_t buffer=allocate(4096);uint32_t seed=0x1234567u+fxSelftestEffects;
    auto setParameters=[&](){
        for(auto& p:params){
            if(p.type>=5&&p.type<=9){uint32_t t=textures[(seed>>3)&1];seed=seed*1103515245u+12345u;
                guestInvoke(translated,52,{p.a,t});guestInvoke(native,52,{p.b,t});continue;}
            if(p.type>3||!p.bytes||p.bytes>4096)continue;   // bool/int/float data only
            for(uint32_t o=0;o<p.bytes;o+=4){seed=seed*1103515245u+12345u;
                float value=float(int32_t(seed>>8)%2000)/100.0f;uint32_t bits;std::memcpy(&bits,&value,4);
                write32(buffer+o,p.type==1?(seed>>20)&1:p.type==2?(seed>>16)%16:bits);}
            guestInvoke(translated,20,{p.a,buffer,p.bytes});guestInvoke(native,20,{p.b,buffer,p.bytes});
        }};
    d3d9TestBaseline(device,true);
    for(uint32_t t=0;t<techniques;++t){
        uint32_t ta=guestInvoke(translated,12,{t}),tb=guestInvoke(native,12,{t});
        guestInvoke(translated,60,{ta});guestInvoke(native,60,{tb});   // SetTechnique
        guestInvoke(native,5,{tb,desc});uint32_t passes=read32(desc+4);
        for(uint32_t p=0;p<passes;++p){
            uint32_t savedSeed=seed;std::vector<uint32_t> snapshots[2][3];
            for(int side=0;side<2;++side){
                uint32_t effect=side?native:translated;seed=savedSeed;
                d3d9TestBaseline(device,false);setParameters();
                guestInvoke(effect,65,{out+8,0});guestInvoke(effect,66,{p});guestInvoke(effect,67,{});   // Begin, BeginPass, CommitChanges
                snapshots[side][0]=d3d9TestSnapshot(device);
                setParameters();guestInvoke(effect,67,{});snapshots[side][1]=d3d9TestSnapshot(device);
                guestInvoke(effect,68,{});guestInvoke(effect,69,{});snapshots[side][2]=d3d9TestSnapshot(device);   // EndPass, End
                // The other side starts from the same parameter values.
                if(!side){seed=savedSeed;}
            }
            const char* steps[3]={"commit","recommit","end"};
            for(int s=0;s<3;++s){++fxSelftestCases;fxSelftestMismatches+=compareSnapshots(steps[s],t,p,snapshots[0][s],snapshots[1][s])?1:0;}
            if(!fxSelftestControlDone&&snapshots[1][0].size()>2000){fxSelftestControlDone=true;
                auto perturbed=snapshots[1][0];perturbed[perturbed.size()-1500]^=1u;
                NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","FX selftest control (one perturbed bit): %u differences",
                    compareSnapshots("control",t,p,snapshots[1][0],perturbed));}
        }
    }
    d3d9TestBaseline(device,false);
    guestInvoke(translated,2,{});guestInvoke(native,2,{});
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","FX selftest: %u effects, %u cases, %u mismatches (effect %u bytes, %u parameters, %u techniques)",
        fxSelftestEffects,fxSelftestCases,fxSelftestMismatches,size,parameters,techniques);
}
