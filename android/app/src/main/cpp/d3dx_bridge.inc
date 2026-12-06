// Native ID3DXEffect (Wine's effect.c built in d3dx_native/) behind guest COM objects.
// Included by d3d9_bridge.cpp: shares pointer(), write(), wrap(), nativeObject().
//
// SPEED2.EXE links D3DX statically: the game creates its effects (23 fx_2_0
// binaries in its RCDATA resources) with the built-in D3DXCreateEffectFromResourceA
// at 0x640C02 and one pool with D3DXCreateEffectPool at 0x640AAC, both
// intercepted (config/intercepts.txt) so the native effect talks to DXVK
// directly instead of the translated D3DX running in the game thread.
//
// Guest view: an effect is a 4-byte object whose vtable holds tokens
// fxMethodBase + kind*4096 + slot*16 (kind 1 = ID3DXEffect, 79 slots in the
// order of the game's own static D3DX, see fxNativeSlot; kind 2 =
// ID3DXEffectPool, 3 slots). D3DXHANDLEs the native
// effect returns become ids in fxHandleBase.. (inside 0x7c000000-0x80000000,
// which no guest allocation reaches); any other non-zero handle the game
// passes is a pointer to a name string in guest memory.
namespace {
constexpr uint32_t fxMethodBase=0x7d800000u,fxHandleBase=0x7da00000u,fxHandleLimit=0x00600000u;
constexpr uint32_t fxEffectSlots=79,fxPoolSlots=3;
// The static D3DX of SPEED2.EXE predates d3dx9_26 (its vtable at 0x7B6FE0,
// argument sizes read from each method's ret): slots 0-53 as in 26, then
// SetPixelShader, GetPixelShader, SetVertexShader, GetVertexShader,
// SetArrayRange, and the ID3DXEffect methods two slots later than in 26,
// without DeleteParameterBlock (CloneEffect is 78). Maps a guest slot to the
// native (SDK 26) slot; the two shader setters have no native slot.
constexpr uint32_t fxNoNativeSlot=~0u;
constexpr uint32_t fxNativeSlot(uint32_t slot){
    return slot<54?slot:slot==54||slot==56?fxNoNativeSlot:slot==55?54:slot==57?55:slot==58?56:slot==78?77:slot-2;
}
static_assert(fxNativeSlot(60)==58&&fxNativeSlot(62)==60&&fxNativeSlot(67)==65&&fxNativeSlot(77)==75&&fxNativeSlot(78)==77,"legacy D3DX slots");
struct FxObject {void* native;uint32_t kind;};
std::unordered_map<uint32_t,FxObject> fxObjects;
std::unordered_map<void*,uint32_t> fxAddresses;
std::vector<const void*> fxHandles;
std::unordered_map<const void*,uint32_t> fxHandleIds;
std::unordered_map<const void*,uint32_t> fxGuestStrings;
uint32_t fxMethodCalls[fxEffectSlots];

using Vtbl=void* const*;
inline Vtbl fxVtbl(void* object){return *static_cast<Vtbl*>(object);}
template<class R,class... A>R fxCall(void* object,uint32_t slot,A... args){
    return reinterpret_cast<R(*)(void*,A...)>(fxVtbl(object)[slot])(object,args...);
}

uint32_t fxWrap(void* native,uint32_t kind){
    if(!native)return 0;
    auto found=fxAddresses.find(native);if(found!=fxAddresses.end())return found->second;
    uint32_t count=kind==1?fxEffectSlots:fxPoolSlots;
    uint32_t table=allocateGuest(count*4),object=allocateGuest(4);
    for(uint32_t i=0;i<count;++i)write(table+i*4,fxMethodBase+kind*4096+i*16);
    write(object,table);fxObjects.emplace(object,FxObject{native,kind});fxAddresses.emplace(native,object);return object;
}
void* fxNative(uint32_t address,uint32_t kind){
    if(!address)return nullptr;auto found=fxObjects.find(address);
    if(found==fxObjects.end()||found->second.kind!=kind)throw std::runtime_error("Unknown D3DX guest object");
    return found->second.native;
}
const char* fxHandleIn(uint32_t value){
    if(!value)return nullptr;
    if(value-fxHandleBase<fxHandleLimit){uint32_t index=value-fxHandleBase;
        if(index>=fxHandles.size())throw std::runtime_error("Unknown D3DX handle");
        return static_cast<const char*>(fxHandles[index]);}
    return static_cast<const char*>(pointer(value));
}
uint32_t fxHandleOut(const void* handle){
    if(!handle)return 0;
    auto found=fxHandleIds.find(handle);if(found!=fxHandleIds.end())return found->second;
    if(fxHandles.size()>=fxHandleLimit)throw std::runtime_error("D3DX handle table full");
    uint32_t id=fxHandleBase+uint32_t(fxHandles.size());fxHandles.push_back(handle);fxHandleIds.emplace(handle,id);return id;
}
// Guest copies of strings and shader bytecode the native effects own. Keyed by
// content: effects are released and recreated (device reset), and the heap
// reuses the freed addresses for different names, so a pointer key would hand
// the game another parameter's name. Content dedup keeps it to a few hundred.
std::unordered_map<std::string,uint32_t> fxGuestCopies;
uint32_t fxStalePointerHits=0;
uint32_t fxGuestBytes(const void* data,uint32_t size){
    if(!data)return 0;
    std::string key(static_cast<const char*>(data),size);
    auto found=fxGuestCopies.find(key);
    // Diagnostic: the old pointer-keyed cache would have returned different content here.
    auto old=fxGuestStrings.find(data);
    if(old!=fxGuestStrings.end()&&(found==fxGuestCopies.end()||found->second!=old->second)&&++fxStalePointerHits<=8)
        NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","D3DX reused address %p now holds different data (%u bytes, '%.40s')",data,size,size<=64?static_cast<const char*>(data):"<bytecode>");
    uint32_t address;
    if(found!=fxGuestCopies.end())address=found->second;
    else{address=allocateGuest(size);std::memcpy(pointer(address),data,size);fxGuestCopies.emplace(std::move(key),address);}
    fxGuestStrings[data]=address;return address;
}
uint32_t fxGuestString(const char* text){
    return text?fxGuestBytes(text,uint32_t(std::strlen(text))+1):0;
}
uint32_t shaderSize(const DWORD* function){
    if(!function)return 0;uint32_t i=1;
    while(function[i]!=0x0000FFFFu){uint32_t token=function[i];
        if((token&0xFFFF)==0xFFFE)i+=1+(token>>16);   // comment
        else ++i;}
    return (i+1)*4;
}

// Host layouts (64-bit pointers) of the D3DX descriptions; the guest ones are
// the same fields with 4-byte pointers.
struct HostEffectDesc {const char* creator;UINT parameters,techniques,functions;};
struct HostParameterDesc {const char* name;const char* semantic;UINT cls,type,rows,columns,elements,annotations,members,flags,bytes;};
struct HostTechniqueDesc {const char* name;UINT passes,annotations;};
struct HostPassDesc {const char* name;UINT annotations;const DWORD* vs;const DWORD* ps;};
struct HostFunctionDesc {const char* name;UINT annotations;};
enum : UINT {fxTexture=5,fxTexture1D,fxTexture2D,fxTexture3D,fxTextureCube,fxPixelShader=15,fxVertexShader=16};

void fxParameterDesc(void* effect,const char* handle,HostParameterDesc* desc){
    std::memset(desc,0,sizeof(*desc));
    if(fxCall<HRESULT>(effect,4,handle,static_cast<void*>(desc))<0)desc->type=0;
}
bool fxObjectType(UINT type){return (type>=fxTexture&&type<=fxTextureCube)||type==fxPixelShader||type==fxVertexShader;}
}  // namespace

extern "C" HRESULT D3DXCreateEffect(IDirect3DDevice9* device,const void* data,UINT size,const void* defines,void* include,DWORD flags,void* pool,void** effect,void** errors);
extern "C" HRESULT D3DXCreateEffectPool(void** pool);

// Called from the D3DXCreateEffectFromResourceA override with the effect binary
// already located in the guest image.
uint32_t createGuestD3DXEffect(uint32_t device,uint32_t data,uint32_t size,uint32_t flags,uint32_t pool,uint32_t output,uint32_t errors){
    if(errors)write(errors,0);
    void* effect=nullptr;
    HRESULT status=D3DXCreateEffect(nativeObject<IDirect3DDevice9>(device),pointer(data),size,nullptr,nullptr,flags,
        pool?fxNative(pool,2):nullptr,&effect,nullptr);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Native D3DX effect %u bytes flags=%08x pool=%08x status=%08x",size,flags,pool,uint32_t(status));
    if(output)write(output,SUCCEEDED(status)?fxWrap(effect,1):0);
    return uint32_t(status);
}
uint32_t createGuestD3DXEffectPool(uint32_t output){
    void* pool=nullptr;HRESULT status=D3DXCreateEffectPool(&pool);
    if(output)write(output,SUCCEEDED(status)?fxWrap(pool,2):0);
    return uint32_t(status);
}

uint32_t dispatchGuestD3DX(uint32_t token,const uint32_t* args,uint32_t* argumentCount){
    uint32_t kind=(token-fxMethodBase)/4096,method=((token-fxMethodBase)%4096)/16;
    void* object=fxNative(args[0],kind);
    if(method==1){*argumentCount=1;return fxCall<ULONG>(object,1);}
    if(method==2){*argumentCount=1;ULONG left=fxCall<ULONG>(object,2);
        if(!left){fxObjects.erase(args[0]);fxAddresses.erase(object);}
        return left;}
    if(method==0){*argumentCount=3;
        // The game only asks for the interface it already has (or IUnknown).
        fxCall<ULONG>(object,1);write(args[2],args[0]);return 0;}
    if(kind==2)throw std::runtime_error("D3DX pool method pending: "+std::to_string(method));
    if(method<fxEffectSlots&&++fxMethodCalls[method]==1)
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Native D3DX first call of slot %u",method);
    auto h=[&](unsigned i){return fxHandleIn(args[i]);};
    auto p=[&](unsigned i){return pointer(args[i]);};
    if(method==54||method==56){*argumentCount=3;   // Set{Pixel,Vertex}Shader(handle, shader): a one-object SetValue
        void* shader=method==54?static_cast<void*>(nativeObject<IDirect3DPixelShader9>(args[2])):static_cast<void*>(nativeObject<IDirect3DVertexShader9>(args[2]));
        return fxCall<HRESULT>(object,20,h(1),static_cast<const void*>(&shader),UINT(sizeof(void*)));}
    if(method>=fxEffectSlots)throw std::runtime_error("D3DX effect slot out of range: "+std::to_string(method));
    method=fxNativeSlot(method);
    switch(method){
    case 3:{*argumentCount=2;HostEffectDesc d{};HRESULT s=fxCall<HRESULT>(object,3,static_cast<void*>(&d));
        if(SUCCEEDED(s)){uint32_t out[4]={fxGuestString(d.creator),d.parameters,d.techniques,d.functions};std::memcpy(p(1),out,16);}return s;}
    case 4:{*argumentCount=3;HostParameterDesc d{};HRESULT s=fxCall<HRESULT>(object,4,h(1),static_cast<void*>(&d));
        if(SUCCEEDED(s)){uint32_t out[11]={fxGuestString(d.name),fxGuestString(d.semantic),d.cls,d.type,d.rows,d.columns,d.elements,d.annotations,d.members,d.flags,d.bytes};std::memcpy(p(2),out,44);}return s;}
    case 5:{*argumentCount=3;HostTechniqueDesc d{};HRESULT s=fxCall<HRESULT>(object,5,h(1),static_cast<void*>(&d));
        if(SUCCEEDED(s)){uint32_t out[3]={fxGuestString(d.name),d.passes,d.annotations};std::memcpy(p(2),out,12);}return s;}
    case 6:{*argumentCount=3;HostPassDesc d{};HRESULT s=fxCall<HRESULT>(object,6,h(1),static_cast<void*>(&d));
        if(SUCCEEDED(s)){uint32_t out[4]={fxGuestString(d.name),d.annotations,fxGuestBytes(d.vs,shaderSize(d.vs)),fxGuestBytes(d.ps,shaderSize(d.ps))};std::memcpy(p(2),out,16);}return s;}
    case 7:{*argumentCount=3;HostFunctionDesc d{};HRESULT s=fxCall<HRESULT>(object,7,h(1),static_cast<void*>(&d));
        if(SUCCEEDED(s)){uint32_t out[2]={fxGuestString(d.name),d.annotations};std::memcpy(p(2),out,8);}return s;}
    case 8: case 11: case 14: case 18:   // (handle, UINT index)
        *argumentCount=3;return fxHandleOut(fxCall<const char*>(object,method,h(1),UINT(args[2])));
    case 9: case 10: case 15: case 19:   // (handle, name)
        *argumentCount=3;return fxHandleOut(fxCall<const char*>(object,method,h(1),static_cast<const char*>(p(2))));
    case 12: case 16:                    // (UINT index)
        *argumentCount=2;return fxHandleOut(fxCall<const char*>(object,method,UINT(args[1])));
    case 13: case 17:                    // (name)
        *argumentCount=2;return fxHandleOut(fxCall<const char*>(object,method,static_cast<const char*>(p(1))));
    case 20: case 21:{*argumentCount=4;  // SetValue/GetValue(handle, data, bytes)
        HostParameterDesc d;fxParameterDesc(object,h(1),&d);
        if(!fxObjectType(d.type))return fxCall<HRESULT>(object,method,h(1),p(2),UINT(args[3]));
        // Objects travel as guest pointers: translate each element.
        UINT count=args[3]/4;std::vector<void*> natives(count);uint32_t* guest=static_cast<uint32_t*>(p(2));
        if(method==20){for(UINT i=0;i<count;++i)natives[i]=d.type==fxPixelShader?static_cast<void*>(nativeObject<IDirect3DPixelShader9>(guest[i]))
            :d.type==fxVertexShader?static_cast<void*>(nativeObject<IDirect3DVertexShader9>(guest[i])):static_cast<void*>(nativeObject<IDirect3DBaseTexture9>(guest[i]));
            return fxCall<HRESULT>(object,20,h(1),static_cast<const void*>(natives.data()),UINT(count*sizeof(void*)));}
        HRESULT s=fxCall<HRESULT>(object,21,h(1),static_cast<void*>(natives.data()),UINT(count*sizeof(void*)));
        if(SUCCEEDED(s))for(UINT i=0;i<count;++i)guest[i]=!natives[i]?0:d.type==fxPixelShader?wrap(static_cast<IUnknown*>(natives[i]),Kind::PixelShader)
            :d.type==fxVertexShader?wrap(static_cast<IUnknown*>(natives[i]),Kind::VertexShader):wrapTexture(static_cast<IDirect3DBaseTexture9*>(natives[i]));
        return s;}
    case 22: case 26: case 30:           // SetBool/SetInt/SetFloat(handle, 32-bit value)
        *argumentCount=3;
        if(method==30)return fxCall<HRESULT>(object,30,h(1),floatValue(args[2]));
        return fxCall<HRESULT>(object,method,h(1),int32_t(args[2]));
    case 23: case 27: case 31: case 34: case 35: case 38: case 39: case 44: case 45:   // (handle, pointer)
        *argumentCount=3;return fxCall<HRESULT>(object,method,h(1),p(2));
    case 24: case 25: case 28: case 29: case 32: case 33: case 36: case 37: case 40: case 41: case 46: case 47:   // (handle, pointer, count)
        *argumentCount=4;return fxCall<HRESULT>(object,method,h(1),p(2),UINT(args[3]));
    case 42: case 48:{*argumentCount=4;  // Set*PointerArray: guest pointers to matrices
        std::vector<const void*> matrices(args[3]);const uint32_t* guest=static_cast<const uint32_t*>(p(2));
        for(uint32_t i=0;i<args[3];++i)matrices[i]=pointer(guest[i]);
        return fxCall<HRESULT>(object,method,h(1),static_cast<const void*>(matrices.data()),UINT(args[3]));}
    case 43: case 49:{*argumentCount=4;  // Get*PointerArray: fill the matrices the guest points to
        std::vector<void*> matrices(args[3]);const uint32_t* guest=static_cast<const uint32_t*>(p(2));
        for(uint32_t i=0;i<args[3];++i)matrices[i]=pointer(guest[i]);
        return fxCall<HRESULT>(object,method,h(1),static_cast<void*>(matrices.data()),UINT(args[3]));}
    case 50:*argumentCount=3;return fxCall<HRESULT>(object,50,h(1),static_cast<const char*>(p(2)));
    case 51:{*argumentCount=3;const char* text=nullptr;HRESULT s=fxCall<HRESULT>(object,51,h(1),&text);if(SUCCEEDED(s))write(args[2],fxGuestString(text));return s;}
    case 52:*argumentCount=3;return fxCall<HRESULT>(object,52,h(1),static_cast<void*>(nativeObject<IDirect3DBaseTexture9>(args[2])));
    case 53:{*argumentCount=3;IDirect3DBaseTexture9* texture=nullptr;HRESULT s=fxCall<HRESULT>(object,53,h(1),&texture);
        write(args[2],SUCCEEDED(s)&&texture?wrapTexture(texture):0);return s;}
    case 54: case 55:{*argumentCount=3;IUnknown* shader=nullptr;HRESULT s=fxCall<HRESULT>(object,method,h(1),&shader);
        write(args[2],SUCCEEDED(s)&&shader?wrap(shader,method==54?Kind::PixelShader:Kind::VertexShader):0);return s;}
    case 56:*argumentCount=4;return fxCall<HRESULT>(object,56,h(1),UINT(args[2]),UINT(args[3]));
    case 57:{*argumentCount=2;void* pool=nullptr;HRESULT s=fxCall<HRESULT>(object,57,&pool);
        // GetPool AddRefs the pool; the guest object for it already exists.
        write(args[1],SUCCEEDED(s)&&pool?fxWrap(pool,2):0);return s;}
    case 58: case 60: case 75: case 76:*argumentCount=2;return fxCall<HRESULT>(object,method,h(1));
    case 59: case 74:*argumentCount=1;return fxHandleOut(fxCall<const char*>(object,method));
    case 61:{*argumentCount=3;const char* next=nullptr;HRESULT s=fxCall<HRESULT>(object,61,h(1),&next);if(args[2])write(args[2],fxHandleOut(next));return s;}
    case 62:*argumentCount=3;return fxCall<BOOL>(object,62,h(1),h(2));
    case 63:{*argumentCount=3;UINT passes=0;HRESULT s=fxCall<HRESULT>(object,63,args[1]?&passes:nullptr,DWORD(args[2]));if(args[1])write(args[1],passes);
        static bool logged=false;if(!logged){logged=true;NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Native D3DX Begin flags=%08x",args[2]);}
        return s;}
    case 64:*argumentCount=2;return fxCall<HRESULT>(object,64,UINT(args[1]));
    case 65: case 66: case 67: case 69: case 70: case 73:*argumentCount=1;return fxCall<HRESULT>(object,method);
    case 68:{*argumentCount=2;IDirect3DDevice9* device=nullptr;HRESULT s=fxCall<HRESULT>(object,68,&device);
        write(args[1],SUCCEEDED(s)&&device?wrap(device,Kind::Device):0);return s;}
    case 71:*argumentCount=2;if(args[1])throw std::runtime_error("D3DX effect state manager from the guest is not supported");return fxCall<HRESULT>(object,71,static_cast<void*>(nullptr));
    case 72:*argumentCount=2;write(args[1],0);return 0;
    case 77:{*argumentCount=3;void* clone=nullptr;HRESULT s=fxCall<HRESULT>(object,77,static_cast<void*>(nativeObject<IDirect3DDevice9>(args[1])),&clone);
        write(args[2],SUCCEEDED(s)?fxWrap(clone,1):0);return s;}
    }
    throw std::runtime_error("D3DX effect method pending: "+std::to_string(method));
}

// Differential self-test support (guest_runtime.cpp, /sdcard/nfsmw/fx_selftest):
// both effects run on the real device; after each step the whole device state
// the effects can touch is read back and compared.
namespace {
IDirect3DStateBlock9* fxBaseline=nullptr;
std::vector<std::string> fxSnapshotLabels;
uint32_t fxHash(const void* data,size_t size){uint32_t h=2166136261u;auto b=static_cast<const uint8_t*>(data);for(size_t i=0;i<size;++i)h=(h^b[i])*16777619u;return h;}
}
uint32_t d3d9TestTexture(uint32_t guestDevice,unsigned seed){
    auto device=nativeObject<IDirect3DDevice9>(guestDevice);IDirect3DTexture9* texture=nullptr;
    if(FAILED(device->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr)))throw std::runtime_error("D3DX self-test texture");
    D3DLOCKED_RECT rect;if(SUCCEEDED(texture->LockRect(0,&rect,nullptr,0))){std::memset(rect.pBits,int(seed*37),rect.Pitch*4);texture->UnlockRect(0);}
    return wrap(texture,Kind::Texture);
}
void d3d9TestBaseline(uint32_t guestDevice,bool capture){
    auto device=nativeObject<IDirect3DDevice9>(guestDevice);
    if(capture){if(fxBaseline)fxBaseline->Release();fxBaseline=nullptr;device->CreateStateBlock(D3DSBT_ALL,&fxBaseline);}
    else if(fxBaseline){fxBaseline->Apply();nfs_shadow_invalidate();}
}
const std::string& d3d9TestLabel(size_t index){static const std::string none="?";return index<fxSnapshotLabels.size()?fxSnapshotLabels[index]:none;}
std::vector<uint32_t> d3d9TestSnapshot(uint32_t guestDevice){
    auto device=nativeObject<IDirect3DDevice9>(guestDevice);std::vector<uint32_t> v;bool label=fxSnapshotLabels.empty();
    auto add=[&](uint32_t value,const char* kind,unsigned a,unsigned b){v.push_back(value);
        if(label)fxSnapshotLabels.push_back(std::string(kind)+" "+std::to_string(a)+"."+std::to_string(b));};
    DWORD value;
    for(unsigned s=0;s<256;++s){value=0xDEADBEEFu;if(SUCCEEDED(device->GetRenderState(D3DRENDERSTATETYPE(s),&value)))add(value,"RS",s,0);else add(0xFFFFFFFFu,"RS-",s,0);}
    const unsigned samplers[]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,257,258,259,260};
    for(unsigned s:samplers){for(unsigned t=1;t<=13;++t){value=0;device->GetSamplerState(s,D3DSAMPLERSTATETYPE(t),&value);add(value,"SS",s,t);}
        IDirect3DBaseTexture9* texture=nullptr;device->GetTexture(s,&texture);
        add(texture?(addresses.count(texture)?addresses[texture]:0xFFFFFFFEu):0,"TEX",s,0);if(texture)texture->Release();}
    for(unsigned s=0;s<8;++s)for(unsigned t=1;t<=32;++t){value=0;device->GetTextureStageState(s,D3DTEXTURESTAGESTATETYPE(t),&value);add(value,"TSS",s,t);}
    const unsigned transforms[]={2,3,16,17,18,19,20,21,22,23,256};
    for(unsigned t:transforms){D3DMATRIX m{};device->GetTransform(D3DTRANSFORMSTATETYPE(t),&m);
        for(unsigned e=0;e<16;++e){uint32_t bits;std::memcpy(&bits,&m.m[e/4][e%4],4);add(bits,"XFORM",t,e);}}
    {IDirect3DVertexShader9* vs=nullptr;device->GetVertexShader(&vs);UINT size=0;std::vector<uint8_t> code;
     if(vs){vs->GetFunction(nullptr,&size);code.resize(size);vs->GetFunction(code.data(),&size);vs->Release();}
     add(vs?fxHash(code.data(),code.size()):0,"VS",0,0);}
    {IDirect3DPixelShader9* ps=nullptr;device->GetPixelShader(&ps);UINT size=0;std::vector<uint8_t> code;
     if(ps){ps->GetFunction(nullptr,&size);code.resize(size);ps->GetFunction(code.data(),&size);ps->Release();}
     add(ps?fxHash(code.data(),code.size()):0,"PS",0,0);}
    float f[4];int n[4];BOOL b;
    for(unsigned r=0;r<256;++r){device->GetVertexShaderConstantF(r,f,1);for(unsigned c=0;c<4;++c){uint32_t bits;std::memcpy(&bits,&f[c],4);add(bits,"VSF",r,c);}}
    for(unsigned r=0;r<224;++r){device->GetPixelShaderConstantF(r,f,1);for(unsigned c=0;c<4;++c){uint32_t bits;std::memcpy(&bits,&f[c],4);add(bits,"PSF",r,c);}}
    for(unsigned r=0;r<16;++r){device->GetVertexShaderConstantI(r,n,1);for(unsigned c=0;c<4;++c)add(uint32_t(n[c]),"VSI",r,c);
        device->GetPixelShaderConstantI(r,n,1);for(unsigned c=0;c<4;++c)add(uint32_t(n[c]),"PSI",r,c);
        device->GetVertexShaderConstantB(r,&b,1);add(uint32_t(b),"VSB",r,0);device->GetPixelShaderConstantB(r,&b,1);add(uint32_t(b),"PSB",r,0);}
    return v;
}
