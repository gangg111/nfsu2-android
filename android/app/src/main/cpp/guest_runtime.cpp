#include "game_log.h"
#include "host_performance.h"
#include "gpu_turbo.h"
#include <initializer_list>
#include <set>
#include <condition_variable>
#include "guest_runtime.h"
#include "android_resolution.h"
#include "guest_memory.h"
#include "guest_heap.h"
#include "runtime_log.h"
#include "frame_pacer.h"
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
#include "d3d9_bridge.h"
#include "nfs_widescreen.h"
#endif
#include <array>
#include <unordered_map>
#include <cstring>
#include <unordered_set>
#include <vector>
#include <map>
#include <memory>
#include <mutex>
#include <fstream>
#include <iterator>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <thread>
#include <atomic>
#include <unistd.h>
#include <pthread.h>
#include <filesystem>
#include <fcntl.h>
#include <sys/stat.h>
#include <cerrno>
#include <deque>
#include <cmath>
#ifdef __ANDROID__
#include <aaudio/AAudio.h>
#endif
extern "C" {
#include "recomp_types.h"
#include "guest_trace.h"
#ifdef NFS_DIAGNOSTICS
#include "thread_sched_stats.h"
#include <sched.h>
#endif
#include "pe_format.h"
#include "nfs_runtime.h"

uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp;
#ifndef RECOMP_X87_WINDOW
double g_st[8];
#endif
int g_fp_top;
uint16_t g_fpu_cw = 0x027f;
uint16_t g_seg_cs, g_seg_ds, g_seg_es, g_seg_fs, g_seg_gs, g_seg_ss;
uint64_t g_mm[8];
V128 g_xmm[8];
uint32_t g_mxcsr = 0x1f80;
uint32_t g_fs_base, g_gs_base, g_cur_func;
ptrdiff_t g_mem_base;
uint32_t g_icall_trace[ICALL_TRACE_SIZE], g_icall_from[ICALL_TRACE_SIZE];
uint32_t g_icall_trace_idx, g_icall_count;
}

// Defined with guestDrivingControls; guest_modules.inc posts a notice for the player.
void postGuestNotice(const std::string& text);
namespace hud_targets{void update();void updateLayout();void requestRebuild();
#ifdef NFS_DIAGNOSTICS
void hudChangesTick();
#endif
}  // defined after guestPresentedFrames
namespace car_state{void update();}  // defined after guestCarSpeed
namespace {
std::atomic<uint32_t> displayWidth{1280},displayHeight{720};
std::atomic<uint32_t> renderWidth{0},renderHeight{0};
std::atomic<unsigned> frameLimit{0};
GpuTurbo gpuTurbo;   // automatic Adreno turbo from the frame intervals (gpu_turbo.h)
std::atomic<uint32_t> presentedFrames{0};  // frames the game presented, for the on-screen telemetry
// The last 256 intervals between presented frames in microseconds, for the telemetry's frame-time graph
// (written by the render thread, read by the UI thread: each slot is atomic, a torn read is harmless).
std::array<std::atomic<uint32_t>,256> frameIntervals{};
std::atomic<uint32_t> frameIntervalNext{0};
std::string hex(uint32_t va) {
    std::ostringstream out; out << "0x" << std::hex << std::setw(8) << std::setfill('0') << va;
    return out.str();
}
struct GuestStop : std::runtime_error { using std::runtime_error::runtime_error; };
struct State {
    uint32_t eax{}, ecx{}, edx{}, esp{}, ebx{}, esi{}, edi{}, ebp{}, fs{}, gs{}, cur{};
    uint32_t flags[4]{}, mxcsr{0x1f80};
    uint16_t segments[6]{}, cw{0x027f};
    double st[8]{}; int top{};
    uint64_t mm[8]{}; V128 xmm[8]{};
    void save() {
        eax=g_eax; ecx=g_ecx; edx=g_edx; esp=g_esp; ebx=g_ebx; esi=g_esi; edi=g_edi; ebp=g_ebp;
        fs=g_fs_base; gs=g_gs_base; cur=g_cur_func; mxcsr=g_mxcsr;
        flags[0]=g_flag_k; flags[1]=g_flag_a; flags[2]=g_flag_b; flags[3]=g_flag_cf;
        segments[0]=g_seg_cs; segments[1]=g_seg_ds; segments[2]=g_seg_es;
        segments[3]=g_seg_fs; segments[4]=g_seg_gs; segments[5]=g_seg_ss;
        std::memcpy(st,g_st,sizeof st); top=g_fp_top; cw=g_fpu_cw;
        std::memcpy(mm,g_mm,sizeof mm); std::memcpy(xmm,g_xmm,sizeof xmm);
    }
    void load() const {
        g_eax=eax; g_ecx=ecx; g_edx=edx; g_esp=esp; g_ebx=ebx; g_esi=esi; g_edi=edi; g_ebp=ebp;
        g_fs_base=fs; g_gs_base=gs; g_cur_func=cur; g_mxcsr=mxcsr;
        g_flag_k=flags[0]; g_flag_a=flags[1]; g_flag_b=flags[2]; g_flag_cf=flags[3];
        g_seg_cs=segments[0]; g_seg_ds=segments[1]; g_seg_es=segments[2];
        g_seg_fs=segments[3]; g_seg_gs=segments[4]; g_seg_ss=segments[5];
        std::memcpy(g_st,st,sizeof st); g_fp_top=top; g_fpu_cw=cw;
        std::memcpy(g_mm,mm,sizeof mm); std::memcpy(g_xmm,xmm,sizeof xmm);
    }
};
struct Import { std::string name; recomp_func_t function{}; uint64_t calls{}; };
std::unique_ptr<GuestMemory> memory;
std::unique_ptr<GuestHeaps> heaps;
// The guest machine lock: FIFO by ticket and recursive per thread, with the
// std::recursive_mutex interface the scheduler code already uses.
//
// std::recursive_mutex is not fair. The game thread releases the machine
// around imports and every 500 us, then asks for it again at once and usually
// wins; the guest audio mixer thread waited behind it, filled its DirectSound
// ring too late, and the mixer replayed stale data ("the sound loops"). The
// same starvation made the Windows build stutter until native32 got a ticket
// lock. Here every unlock hands the machine to the longest waiter.
//
// A thread with spinWait set (the render thread) polls for its turn for up to 2 ms before
// sleeping. The CPU governor sets a core's clock from how busy it is: the render thread slept
// about a third of each frame waiting for the machine, so the 4.47 GHz core it ran on stayed at
// 1.40 GHz while the thread needed 19-23 ms of CPU a frame (game.log, test 12, Galaxy Z Fold7).
thread_local bool spinWait=false;
class MachineMutex {
    std::mutex m_;
    std::condition_variable cv_;
    uint64_t next_=0,serving_=0;
    std::atomic<uint64_t> servingNow_{0};   // serving_, readable without m_ while spinning
    std::thread::id owner_{};
    unsigned depth_=0;
public:
    void lock(){
        const auto me=std::this_thread::get_id();
        std::unique_lock<std::mutex> l(m_);
        if(owner_==me){++depth_;return;}
        const uint64_t ticket=next_++;
        if(spinWait&&serving_!=ticket){
            l.unlock();
            auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(2);
            for(unsigned spins=0;servingNow_.load(std::memory_order_acquire)!=ticket;++spins){
#if defined(__aarch64__)
                asm volatile("yield");
#endif
                if((spins&255u)==0&&std::chrono::steady_clock::now()>=until)break;
            }
            l.lock();
        }
        cv_.wait(l,[&]{return serving_==ticket;});
        owner_=me;depth_=1;acquired=std::chrono::steady_clock::now();
    }
    // When the current owner got the machine; only the owner reads it.
    std::chrono::steady_clock::time_point acquired{};
    bool try_lock(){
        const auto me=std::this_thread::get_id();
        std::lock_guard<std::mutex> l(m_);
        if(owner_==me){++depth_;return true;}
        if(next_!=serving_)return false;
        ++next_;owner_=me;depth_=1;acquired=std::chrono::steady_clock::now();return true;
    }
    bool hasWaiters(){
        std::lock_guard<std::mutex> lock(m_);
        return next_>serving_+1; // the current owner already holds one ticket
    }
    void unlock(){
        {
            std::lock_guard<std::mutex> l(m_);
            if(--depth_)return;
            owner_={};++serving_;servingNow_.store(serving_,std::memory_order_release);
            if(next_==serving_)return;          // nobody waiting
        }
        cv_.notify_all();
    }
};
MachineMutex machine;
thread_local std::unique_lock<MachineMutex>* machineLease=nullptr;
thread_local uint32_t guestThreadId=1;
std::vector<Import> imports;
std::map<std::string,uint32_t> modules;
thread_local uint32_t lastError=0;
uint32_t imageBase{}, imageSize{}, entry{};
uint32_t resourceRva{},resourceSize{};
// Set and read under the machine lock with no yield in between (lookup -> call):
// plain globals, not thread_local, which cost a TLS descriptor call per COM call.
uint32_t lastImport{};
std::string hostGameRoot;
std::string guestLanguage="Spanish";
bool guestWidescreen=true;
std::atomic<bool> stopRequested{false};
std::atomic<bool> guestPaused{false};
// Set once the executable image is mapped: the Android UI thread polls the text field
// and must not touch guest memory before its pages are committed.
std::atomic<bool> guestImageLoaded{false};
// The game asked to quit ("Wyjście": DestroyWindow, then ExitProcess); the activity closes.
std::atomic<bool> guestQuit{false};
} // namespace
bool guestQuitRequested(){return guestQuit.load();}
std::string guestGameRoot(){return hostGameRoot;}
void advanceDeferredPointer();  // touch press pacing, defined with setGuestPointer
void applyDisplayResize();
namespace {
std::chrono::steady_clock::time_point bootDeadline;
std::string guestThreadFault;
bool timerTestActive=false;std::vector<uint32_t> timerTestCalls;
constexpr uint32_t timerTestAddress=0x7b000010u;
bool generatedTestActive=false;unsigned generatedTestCalls=0;
constexpr uint32_t generatedTestTarget=0x7b000020u;
uint32_t read32(uint32_t va);
// Stall diagnostics: where each guest thread last handed the machine over and
// what it was waiting for, dumped when the game stops presenting frames.
struct GuestThreadTrace {
    std::atomic<uint32_t> func{0},handle{0},esp{0};std::atomic<const char*> wait{nullptr};
    std::array<std::atomic<uint32_t>,8> held{};  // critical sections this thread owns (outermost entries)
    void hold(uint32_t cs){for(auto& slot:held){uint32_t empty=0;if(slot.compare_exchange_strong(empty,cs))return;}}
    void release(uint32_t cs){for(auto& slot:held){uint32_t value=cs;if(slot.compare_exchange_strong(value,0))return;}}
};
std::mutex threadTracesMutex;
std::map<uint32_t,std::shared_ptr<GuestThreadTrace>> threadTraces;
thread_local std::shared_ptr<GuestThreadTrace> threadTrace;
GuestThreadTrace& currentTrace(){
    if(!threadTrace){threadTrace=std::make_shared<GuestThreadTrace>();std::lock_guard<std::mutex> lock(threadTracesMutex);threadTraces[guestThreadId]=threadTrace;}
    return *threadTrace;
}
void forgetThreadTrace(){std::lock_guard<std::mutex> lock(threadTracesMutex);threadTraces.erase(guestThreadId);threadTrace.reset();}
struct WaitScope {
    WaitScope(const char* what,uint32_t handle){auto& trace=currentTrace();trace.wait=what;trace.handle=handle;}
    ~WaitScope(){currentTrace().wait=nullptr;}
};
std::atomic<int64_t> lastPresentMs{0};
int64_t steadyMs(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
void startStallWatch(){
    static std::once_flag started;
    std::call_once(started,[]{std::thread([]{
        int64_t reportedFor=0;
        while(!stopRequested.load()){
            std::this_thread::sleep_for(std::chrono::seconds(2));
            int64_t last=lastPresentMs.load(),idle=steadyMs()-last;
            if(guestPaused.load()||idle<12000||reportedFor==last)continue;
            reportedFor=last;
            NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Guest stall: no frame for %lld s; guest threads:",static_cast<long long>(idle/1000));
            std::lock_guard<std::mutex> lock(threadTracesMutex);
            for(auto& [id,trace]:threadTraces){
                const char* wait=trace->wait.load();uint32_t handle=trace->handle.load();
                std::string detail,held,callers;
                // Read-only peeks at guest memory from this host thread: stable while the guest is stuck.
                if(wait&&!std::strcmp(wait,"EnterCriticalSection")&&memory&&memory->readable(handle,24))
                    detail=" (owner thread "+std::to_string(read32(handle+12))+", count "+std::to_string(read32(handle+8))+")";
                for(auto& slot:trace->held)if(uint32_t cs=slot.load())held+=" "+hex(cs);
                uint32_t esp=trace->esp.load();
                for(unsigned i=0,found=0;memory&&i<256&&found<10;++i){
                    if(!memory->readable(esp+i*4,4))break;
                    uint32_t value=read32(esp+i*4);
                    if(value>=0x401000u&&value<0x75d000u&&recomp_lookup(value)==nullptr){callers+=" "+hex(value);++found;}
                }
                NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","  thread %u at %08x %s %08x%s; holds:%s; stack:%s",id,trace->func.load(),
                    wait?wait:"running",wait?handle:0u,detail.c_str(),held.empty()?" none":held.c_str(),callers.c_str());
            }
        }
    }).detach();});
}
thread_local bool renderThread=false;
// Render-thread slice handovers and the time spent getting the machine back.
uint64_t renderYields=0;std::chrono::nanoseconds renderWait{};
// Where one frame's time went, for the frames that miss the display ("Frame spike" lines in game.log):
// render-thread handovers to the other guest threads, guest file reads (any thread: one guest thread
// holds the machine at a time, so a read blocks the frame too), D3D9 calls (sampled estimate) and Present.
// otherHold*: how long the other guest threads held the machine while the render thread waited for it,
// the longest hold with its thread and the guest function it handed the machine back from.
struct FrameCost{std::chrono::nanoseconds wait{},read{},bridge{},present{},paced{},otherHold{},otherHoldMax{};uint64_t readBytes=0;
    unsigned yields=0,reads=0,otherHolds=0;uint32_t otherHoldThread=0,otherHoldFunc=0;};
FrameCost frameCost;
// The render thread handed the machine over and waits to get it back (not the pacer's wait). Written by the
// render thread while it holds the machine, read by whichever thread holds it.
bool renderWaitsForMachine=false;
// A lifted loop reaches the hook once per RECOMP_YIELD_EVERY (65536) back edges, which in the
// streaming and audio threads was 4-5 ms of work: their 500 us slice was never checked while the
// render thread waited (thread 6 and 8 holds in game.log, test 9). The counter is a plain global
// (only the machine holder runs lifted code), so another thread starts its countdown near the
// threshold and reaches the hook every 2048 back edges. The render thread keeps the full count.
void shortenBackEdgeCountdown(){if(!renderThread&&g_backedges<RECOMP_YIELD_EVERY-2048u)g_backedges=RECOMP_YIELD_EVERY-2048u;}
// Trace section while this thread holds the guest machine (see guest_trace.h). Opened after each
// acquisition in yieldGuestMachine and at a guest thread's start; a thread that never yielded has none.
thread_local bool machineHoldOpen=false;
void beginMachineHold(){if(guest_trace::on()){ATrace_beginSection(renderThread?"render holds machine":"guest holds machine");machineHoldOpen=true;}}
void endMachineHold(){if(machineHoldOpen){ATrace_endSection();machineHoldOpen=false;}}
void yieldGuestMachine(unsigned milliseconds=0,std::chrono::steady_clock::time_point deadline={}) {
    if(!machineLease||!machineLease->owns_lock())throw GuestStop("Guest scheduler ownership missing");
    {auto& trace=currentTrace();trace.func=g_cur_func;trace.esp=g_esp;}
#ifdef NFS_DIAGNOSTICS
    if(renderWaitsForMachine&&!renderThread){auto held=std::chrono::steady_clock::now()-machine.acquired;
        frameCost.otherHold+=held;++frameCost.otherHolds;
        if(held>frameCost.otherHoldMax){frameCost.otherHoldMax=held;frameCost.otherHoldThread=guestThreadId;frameCost.otherHoldFunc=g_cur_func;}}
#endif
    State saved;saved.save();endMachineHold();machineLease->unlock();
    if(deadline!=std::chrono::steady_clock::time_point{}){guest_trace::Scope pace("pacer wait");std::this_thread::sleep_until(deadline);}
    else if(milliseconds)std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));else std::this_thread::yield();
    {guest_trace::Scope wait("machine wait");machineLease->lock();}
    beginMachineHold();saved.load();shortenBackEdgeCountdown();
}
// The render thread hands the machine to the threads waiting for it and counts the wait for this frame.
void renderHandover(){
    auto before=std::chrono::steady_clock::now();
    renderWaitsForMachine=true;yieldGuestMachine();renderWaitsForMachine=false;
    auto waited=std::chrono::steady_clock::now()-before;
    ++renderYields;renderWait+=waited;frameCost.wait+=waited;++frameCost.yields;
}
void checkGuestProgressEvery(unsigned mask);
void checkGuestProgress(){checkGuestProgressEvery(63u);}
// Lifted loops call the hook once per 65536 back edges (RECOMP_YIELD_EVERY), so one more
// in 64 of those calls was 4M back edges between clock reads: a streaming thread kept the
// machine 4-5 ms past its 500 us slice while the render thread waited (game.log, December
// 2026). From a back edge the slice is checked on every call.
void checkGuestProgressBackEdge(){checkGuestProgressEvery(0u);}
void checkGuestProgressEvery(unsigned mask) {
    while(guestPaused.load()&&!stopRequested.load())yieldGuestMachine(20);
    if(stopRequested.load())throw GuestStop("Guest execution cancelled");
    // Imports and lifted back edges can reach this hook many times per frame.
    // Keep cancellation immediate, but amortize full register saves and native
    // scheduler handovers over a short time slice rather than every call.
    // One time slice for whichever guest thread holds the machine.
    //
    // The render thread (the one that presents) gets 3 ms slices, the others
    // 500 us. Every handover wakes the queued threads one after another; on the
    // Redmi Note 8 profile the render thread spent 56% of its wall time waiting
    // to get the machine back after 500 us slices, while the other guest
    // threads used ~10% of a CPU. It also yields once after each Present.
    // Slices count from when this thread acquired the machine: a shared
    // deadline left the incoming thread an expired slice, so it handed the
    // machine straight back after a few checkpoints (ping-pong).
    static unsigned checkpoints=0;
    if((++checkpoints&mask)==0){
        auto now=std::chrono::steady_clock::now();
        if(now>bootDeadline)throw GuestStop("CRT bring-up time budget reached at "+hex(g_cur_func));
        auto slice=renderThread?std::chrono::microseconds(3000):std::chrono::microseconds(500);
        if(now-machine.acquired>=slice&&machine.hasWaiters()){
            if(renderThread)renderHandover();else yieldGuestMachine();
        }
    }
    shortenBackEdgeCountdown();
    if(!guestThreadFault.empty())throw GuestStop(guestThreadFault);
}
constexpr uint32_t importBase = 0x7f000000u;
constexpr uint32_t stackBase = 0x20000000u, stackSize = 16u << 20, tib = 0x21000000u;

void* ptr(uint32_t va, uint64_t bytes) { return memory->address(va, bytes); }
uint32_t read32(uint32_t va) { uint32_t v; std::memcpy(&v, ptr(va,4),4); return v; }
void write32(uint32_t va, uint32_t v) { std::memcpy(ptr(va,4),&v,4); }
uint32_t arg(uint32_t index) { return read32(g_esp + 4 + index*4); }
void ret(uint32_t value, uint32_t argc) { g_eax=value; g_esp+=4+argc*4; }
std::string guestString(uint32_t address) {
    if(!address) return {};
    std::string s;
    for(uint32_t i=0;i<32768;++i) {
        char c=*static_cast<char*>(ptr(address+i,1));
        if(!c) return s;
        s.push_back(c);
    }
    throw GuestStop("Unterminated guest string at "+hex(address));
}
std::string lower(std::string s) {
    std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return char(std::tolower(c));}); return s;
}
uint32_t allocate(uint32_t bytes) {
    uint32_t result=heaps->alloc(GuestHeaps::process,8,bytes);
    if(!result) throw GuestStop("Guest allocator exhausted");
    return result;
}
void unsupported() {
    uint32_t index = (lastImport-importBase)/16;
    throw GuestStop("HLE pendiente: " + imports.at(index).name + " desde " + hex(g_cur_func));
}
void getVersion() {
    uint32_t out = arg(0), bytes=read32(out);
    if (bytes != 148 && bytes != 156) { ret(0,1); return; }
    std::memset(ptr(out+4,bytes-4),0,bytes-4);
    write32(out+4,5); write32(out+8,1); write32(out+12,2600); write32(out+16,2);
    if (bytes==156) { auto* p=static_cast<unsigned char*>(ptr(out+148,8)); p[6]=1; }
    ret(1,1);
}
// guest_modules.inc (game DLLs run as lifted code) needs callGuest, so it comes later.
uint32_t loadGuestModule(const std::string& name);
bool freeGuestModule(uint32_t handle);
uint32_t guestModuleHandle(const std::string& name);
bool guestModuleExport(uint32_t handle,const std::string& name,uint32_t& va);
bool isGuestModule(uint32_t handle);
void moduleHandle() {
    if(!arg(0)) { ret(imageBase,1); return; }
    auto name=lower(guestString(arg(0)));
    auto separator=name.find_last_of("/\\"); if(separator!=std::string::npos) name=name.substr(separator+1);
    if(name=="speed2.exe") { ret(imageBase,1); return; }
    if(name.find('.')==std::string::npos) name+=".dll";
    if(uint32_t loaded=guestModuleHandle(name)) { ret(loaded,1); return; }
    auto module=modules.find(name);
    static std::set<std::string> loggedLookups;
    if(loggedLookups.insert(name).second)
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Module lookup %s",name.c_str());
    if(module==modules.end()) lastError=126;
    ret(module==modules.end()?0:module->second,1);
}
void heapCreate() {
    ret(heaps->create(arg(0),arg(1),arg(2)),3);
}
void heapAlloc() { ret(heaps->alloc(arg(0),arg(1),arg(2)),3); }
void heapFree() { ret(heaps->free(arg(0),arg(2)),3); }
void heapRealloc() { ret(heaps->realloc(arg(0),arg(1),arg(2),arg(3)),4); }
void heapSize() { ret(heaps->size(arg(0),arg(2)),3); }
void heapDestroy() { ret(heaps->destroy(arg(0)),1); }
void getProcessHeap() { ret(GuestHeaps::process,0); }
void getProcAddress();
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
uint32_t d3dToken{};
void direct3DCreate(){ret(createGuestD3D9(arg(0)),1);}
void freeD3DGuest(uint32_t address){heaps->free(GuestHeaps::process,address);}
void serviceGuestSound();
#ifdef NFS_HOST_DIVERGENCE
#include <dlfcn.h>
// Host-divergence detector (CMakeLists.txt, NFS_HOST_DIVERGENCE): the lifted code
// calls these sanitizer handlers (minimal runtime, our own definitions) for each
// out-of-range float->int conversion, where ARM64 and x86 give different results.
// Hits are counted per call site (return address) and logged as offsets in this
// library, with the guest function that was current, for
// scripts/host_divergence_sites.py. Lock-free: guest threads and the audio
// callback may run lifted code.
namespace host_divergence {
constexpr size_t slots=1024;
std::atomic<uintptr_t> site[slots];
std::atomic<uint32_t> hits[slots],function[slots];
std::atomic<uint32_t> dropped{0};
uint32_t reported[slots];
void record(uintptr_t pc){
    size_t first=(pc>>2)%slots;
    for(size_t probe=0;probe<slots;++probe){
        size_t i=(first+probe)%slots;uintptr_t current=site[i].load(std::memory_order_acquire);
        if(!current){uintptr_t expected=0;
            if(site[i].compare_exchange_strong(expected,pc,std::memory_order_acq_rel)){function[i].store(g_cur_func,std::memory_order_relaxed);current=pc;}
            else current=expected;}
        if(current==pc){hits[i].fetch_add(1,std::memory_order_relaxed);return;}
    }
    dropped.fetch_add(1,std::memory_order_relaxed);
}
// Sites with new hits since the last report: "lib+offset hits=total new=..".
void report(){
    Dl_info self{};if(!dladdr(reinterpret_cast<void*>(&report),&self))return;
    uintptr_t base=reinterpret_cast<uintptr_t>(self.dli_fbase);
    for(size_t i=0;i<slots;++i){uint32_t total=hits[i].load(std::memory_order_relaxed);
        if(total==reported[i])continue;
        NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Host divergence float-cast-overflow site=+0x%zx func=%08x hits=%u new=%u",
            size_t(site[i].load()-base),function[i].load(std::memory_order_relaxed),total,total-reported[i]);
        reported[i]=total;}
    if(uint32_t lost=dropped.exchange(0))NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Host divergence: %u hits beyond the site table",lost);
}
}
extern "C" __attribute__((noinline,used,visibility("default"))) void __ubsan_handle_float_cast_overflow_minimal(){
    host_divergence::record(reinterpret_cast<uintptr_t>(__builtin_return_address(0)));}
extern "C" __attribute__((noinline,used,visibility("default"))) void __ubsan_handle_float_cast_overflow_minimal_abort(){
    host_divergence::record(reinterpret_cast<uintptr_t>(__builtin_return_address(0)));}
#endif
// Bridge profile (flag file /sdcard/nfsu2/bridge_profile, read once at start):
// every D3D9/D3DX call is timed, including what DXVK does inside it, and every
// 120 frames the most expensive methods are logged per frame, with the frame's
// own work time (game code + bridge, without the pacer's wait). Tokens:
// 0x7e000000 + kind*0x1000 + method*16 (D3D9), 0x7d800000 + ... (D3DX).
// Layout of struct d3dx_native_profile (d3dx_native/d3dx9_private.h).
extern "C" struct D3dxNativeProfile{
    int enabled;
    unsigned long long deviceCalls,deviceNs,constantCalls,constantNs,preshaderRuns,preshaderNs,preshaderInstructions,setConstantsCalls,setConstantsNs;
    unsigned long long commits,emptyCommits,statesVisited,inputsScanned,constsScanned;
} d3dx_native_profile;
namespace bridge_profile {
// Also from the game's folder in Downloads, where a file manager can create the flag without adb.
bool enabled(){static const bool on=access("/sdcard/nfsu2/bridge_profile",F_OK)==0||access("/sdcard/Download/NFSU2/bridge_profile",F_OK)==0;
    if(on)d3dx_native_profile.enabled=1;return on;}
struct Entry{uint64_t calls=0,ns=0;};
Entry entries[8192];
uint64_t workNs=0,maxWorkNs=0;
unsigned index(uint32_t token){
    if(token-0x7e000000u<0x10000u)return (token-0x7e000000u)/16;
    if(token-0x7d800000u<0x10000u)return 4096+(token-0x7d800000u)/16;
    return 8191;
}
void report(unsigned frames){
    std::vector<unsigned> order;uint64_t total=0,calls=0;
    for(unsigned i=0;i<8192;++i)if(entries[i].calls){order.push_back(i);total+=entries[i].ns;calls+=entries[i].calls;}
    std::sort(order.begin(),order.end(),[](unsigned a,unsigned b){return entries[a].ns>entries[b].ns;});
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Bridge profile: %.3f ms/frame in %.0f calls/frame; frame work %.2f ms avg, %.2f ms max",
        total/1e6/frames,double(calls)/frames,workNs/1e6/frames,maxWorkNs/1e6);
    for(size_t rank=0;rank<order.size()&&rank<20;++rank){unsigned i=order[rank];
        const char* api=i<4096?"d3d9":"d3dx";unsigned local=i%4096;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Bridge profile %s kind=%u method=%u: %.3f ms/frame, %.1f calls/frame, %.2f us/call",
            api,local/256,local%256,entries[i].ns/1e6/frames,double(entries[i].calls)/frames,entries[i].ns/1e3/entries[i].calls);}
    const auto& fx=d3dx_native_profile;
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Bridge profile d3dx inside: device calls %.3f ms/frame (%.0f calls), of them shader constants %.3f ms (%.0f calls); "
        "set_constants %.3f ms (%.0f calls, device uploads included); preshader %.3f ms (%.0f runs, %.0f instructions)",
        fx.deviceNs/1e6/frames,double(fx.deviceCalls)/frames,fx.constantNs/1e6/frames,double(fx.constantCalls)/frames,
        fx.setConstantsNs/1e6/frames,double(fx.setConstantsCalls)/frames,fx.preshaderNs/1e6/frames,double(fx.preshaderRuns)/frames,
        double(fx.preshaderInstructions)/frames);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Bridge profile d3dx commits: %.0f/frame, %.0f with no device call or preshader; per frame %.0f pass states visited, %.0f inputs and %.0f constant sets scanned",
        double(fx.commits)/frames,double(fx.emptyCommits)/frames,double(fx.statesVisited)/frames,double(fx.inputsScanned)/frames,double(fx.constsScanned)/frames);
    d3dx_native_profile=D3dxNativeProfile{};d3dx_native_profile.enabled=1;
    for(auto& entry:entries)entry=Entry{};
    workNs=maxWorkNs=0;
}
}
#ifdef NFS_DIAGNOSTICS
// Repeated D3D9 state calls (diagnostic builds). One shadow of the device state, fed by the game's own
// calls (d3dDispatch, guest handles turned into native objects) and by the state calls the native
// effects make in BeginPass/CommitChanges (d3dx_native, SET_D3D_STATE): a call that sets every value it
// touches to what the shadow already holds is a repeat, i.e. what a filter in front of the device could
// drop. Reset and state blocks clear the shadow. Effects run on the guest thread, like d3dDispatch.
extern "C" uintptr_t nfs_d3d9_native_of(uint32_t address);
extern "C" int nfs_shadow_stats(unsigned long long* repeats,unsigned long long* stored);
namespace d3d_repeats {
// Off unless the flag file state_repeats exists (Download/NFSU2): the hashing would skew the bridge timings.
bool on(){static const bool enabled=access("/sdcard/Download/NFSU2/state_repeats",F_OK)==0;return enabled;}
uint64_t calls[2][256],repeats[2][256];   // [0] the game, [1] the effects; by device method
std::unordered_map<uint64_t,uint64_t> shadow;
uint64_t hashBytes(const void* data,size_t size){uint64_t h=1469598103934665603ull;auto p=static_cast<const uint8_t*>(data);
    for(size_t i=0;i<size;++i){h^=p[i];h*=1099511628211ull;}return h;}
// One value of the call: stays a repeat only while every value matches the shadow.
void note(unsigned group,uint64_t key,uint64_t value,bool& repeat){
    auto [it,fresh]=shadow.try_emplace((uint64_t(group)<<48)^key,value);
    if(fresh){repeat=false;return;}
    if(it->second!=value){repeat=false;it->second=value;}
}
void count(int source,unsigned method,bool repeat){++calls[source][method];if(repeat)++repeats[source][method];}
void single(int source,unsigned method,unsigned group,uint64_t key,uint64_t value){if(!on())return;bool r=true;note(group,key,value,r);count(source,method,r);}
// Shader constants: registers of 16 bytes (F, I) or 4 (B).
void constants(int source,unsigned method,uint32_t start,const void* data,uint32_t registers,uint32_t size){if(!on())return;
    if(!data||!registers||registers>4096)return;bool r=true;auto bytes=static_cast<const uint8_t*>(data);
    for(uint32_t i=0;i<registers;++i)note(method,start+i,hashBytes(bytes+i*size,size),r);
    count(source,method,r);
}
void observe(uint32_t token,const uint32_t* a){if(!on())return;
    if(token-0x7e000000u>=0x10000u)return;
    unsigned kind=(token-0x7e000000u)/0x1000u,method=((token-0x7e000000u)/16u)&255u;
    if(kind==11){shadow.clear();return;}                              // a state block Apply or Capture
    if(kind!=2)return;
    auto native=[](uint32_t handle){return uint64_t(nfs_d3d9_native_of(handle));};
    switch(method){
    case 16:shadow.clear();return;                                    // Reset
    case 57:single(0,method,method,a[1],a[2]);break;                  // SetRenderState
    case 65:single(0,method,method,a[1],native(a[2]));break;          // SetTexture
    case 67:case 69:single(0,method,method,(uint64_t(a[1])<<32)|a[2],a[3]);break;   // texture stage / sampler state
    case 87:single(0,method,87,0,native(a[1]));break;                // the input layout: declaration...
    case 89:single(0,method,87,0,(uint64_t(1)<<63)|a[1]);break;      // ...or FVF
    case 92:case 107:case 104:case 39:single(0,method,method,0,native(a[1]));break;   // shaders, indices, depth surface
    case 37:single(0,method,method,a[1],native(a[2]));break;          // SetRenderTarget
    case 100:single(0,method,method,a[1],native(a[2])^(uint64_t(a[3])<<40)^(uint64_t(a[4])<<52));break;   // SetStreamSource
    case 53:single(0,method,method,a[1],a[2]);break;                  // LightEnable
    case 44:if(a[2])single(0,method,method,a[1],hashBytes(ptr(a[2],64),64));break;     // SetTransform
    case 47:if(a[1])single(0,method,method,0,hashBytes(ptr(a[1],24),24));break;        // SetViewport
    case 49:if(a[1])single(0,method,method,0,hashBytes(ptr(a[1],68),68));break;        // SetMaterial
    case 51:if(a[2])single(0,method,method,a[1],hashBytes(ptr(a[2],104),104));break;   // SetLight
    case 94:case 96:case 109:case 111:if(a[2]&&a[3]<=4096)constants(0,method,a[1],ptr(a[2],uint64_t(a[3])*16),a[3],16);break;
    case 98:case 113:if(a[2]&&a[3]<=4096)constants(0,method,a[1],ptr(a[2],uint64_t(a[3])*4),a[3],4);break;
    default:++calls[0][method];}
}
const char* name(unsigned m){switch(m){case 57:return "RenderState";case 65:return "Texture";case 67:return "TextureStageState";
    case 69:return "SamplerState";case 87:return "VertexDeclaration";case 89:return "FVF";case 92:return "VertexShader";
    case 107:return "PixelShader";case 104:return "Indices";case 39:return "DepthStencil";case 37:return "RenderTarget";
    case 100:return "StreamSource";case 44:return "Transform";case 47:return "Viewport";case 49:return "Material";
    case 51:return "Light";case 53:return "LightEnable";case 79:return "NPatchMode";
    case 94:return "VSConstantF";case 96:return "VSConstantI";case 98:return "VSConstantB";
    case 109:return "PSConstantF";case 111:return "PSConstantI";case 113:return "PSConstantB";
    case 81:return "DrawPrimitive";case 82:return "DrawIndexedPrimitive";case 83:return "DrawPrimitiveUP";case 84:return "DrawIndexedPrimitiveUP";
    default:return "other";}}
void report(unsigned frames){if(!on())return;
    uint64_t all[2]={},rep[2]={};
    for(int s=0;s<2;++s)for(unsigned m=0;m<256;++m){all[s]+=calls[s][m];rep[s]+=repeats[s][m];}
    if(!all[0]&&!all[1])return;
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","D3D9 repeats: game %.0f device calls/frame, %.0f repeats (%.1f%%); effects %.0f state calls/frame, %.0f repeats (%.1f%%); %zu state keys",
        double(all[0])/frames,double(rep[0])/frames,all[0]?100.0*rep[0]/all[0]:0.0,double(all[1])/frames,double(rep[1])/frames,all[1]?100.0*rep[1]/all[1]:0.0,shadow.size());
    std::vector<unsigned> order;   // source*256+method, by repeats
    for(unsigned i=0;i<512;++i)if(calls[i/256][i%256])order.push_back(i);
    std::sort(order.begin(),order.end(),[](unsigned x,unsigned y){return repeats[x/256][x%256]!=repeats[y/256][y%256]?
        repeats[x/256][x%256]>repeats[y/256][y%256]:calls[x/256][x%256]>calls[y/256][y%256];});
    for(size_t rank=0;rank<order.size()&&rank<14;++rank){unsigned s=order[rank]/256,m=order[rank]%256;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","D3D9 repeats %s %u %s: %.0f calls/frame, %.0f repeats (%.1f%%)",
            s?"effects":"game",m,name(m),double(calls[s][m])/frames,double(repeats[s][m])/frames,100.0*repeats[s][m]/calls[s][m]);}
    for(int s=0;s<2;++s){std::fill(std::begin(calls[s]),std::end(calls[s]),0);std::fill(std::begin(repeats[s]),std::end(repeats[s]),0);}
}
}
// The native effects' state calls (d3dx9_private.h, SET_D3D_STATE): one function per device method.
extern "C" {
void nfs_d3dx_note_SetRenderState(unsigned long state,unsigned long value){d3d_repeats::single(1,57,57,state,value);}
void nfs_d3dx_note_SetFVF(unsigned long fvf){d3d_repeats::single(1,89,87,0,(uint64_t(1)<<63)|fvf);}
void nfs_d3dx_note_SetTexture(unsigned long unit,const void* texture){d3d_repeats::single(1,65,65,unit,uint64_t(uintptr_t(texture)));}
void nfs_d3dx_note_SetTextureStageState(unsigned long stage,unsigned long type,unsigned long value){d3d_repeats::single(1,67,67,(uint64_t(stage)<<32)|type,value);}
void nfs_d3dx_note_SetSamplerState(unsigned long sampler,unsigned long type,unsigned long value){d3d_repeats::single(1,69,69,(uint64_t(sampler)<<32)|type,value);}
void nfs_d3dx_note_SetVertexShader(const void* shader){d3d_repeats::single(1,92,92,0,uint64_t(uintptr_t(shader)));}
void nfs_d3dx_note_SetPixelShader(const void* shader){d3d_repeats::single(1,107,107,0,uint64_t(uintptr_t(shader)));}
void nfs_d3dx_note_SetTransform(unsigned long state,const void* matrix){if(matrix)d3d_repeats::single(1,44,44,state,d3d_repeats::hashBytes(matrix,64));}
void nfs_d3dx_note_LightEnable(unsigned long index,int enable){d3d_repeats::single(1,53,53,index,uint32_t(enable));}
void nfs_d3dx_note_SetLight(unsigned long index,const void* light){if(light)d3d_repeats::single(1,51,51,index,d3d_repeats::hashBytes(light,104));}
void nfs_d3dx_note_SetMaterial(const void* material){if(material)d3d_repeats::single(1,49,49,0,d3d_repeats::hashBytes(material,68));}
void nfs_d3dx_note_SetNPatchMode(float segments){uint32_t bits;std::memcpy(&bits,&segments,4);d3d_repeats::single(1,79,79,0,bits);}
void nfs_d3dx_note_SetVertexShaderConstantF(unsigned start,const void* data,unsigned count){d3d_repeats::constants(1,94,start,data,count,16);}
void nfs_d3dx_note_SetVertexShaderConstantI(unsigned start,const void* data,unsigned count){d3d_repeats::constants(1,96,start,data,count,16);}
void nfs_d3dx_note_SetVertexShaderConstantB(unsigned start,const void* data,unsigned count){d3d_repeats::constants(1,98,start,data,count,4);}
void nfs_d3dx_note_SetPixelShaderConstantF(unsigned start,const void* data,unsigned count){d3d_repeats::constants(1,109,start,data,count,16);}
void nfs_d3dx_note_SetPixelShaderConstantI(unsigned start,const void* data,unsigned count){d3d_repeats::constants(1,111,start,data,count,16);}
void nfs_d3dx_note_SetPixelShaderConstantB(unsigned start,const void* data,unsigned count){d3d_repeats::constants(1,113,start,data,count,4);}
}
#endif
void d3dDispatch(){
    // The arguments are read in place on the guest stack (one bounds check)
    // instead of copying 128 bytes for each of the ~40k calls of a race frame.
    const uint32_t* args=static_cast<const uint32_t*>(ptr(g_esp+4,128));uint32_t count=0;uint32_t token=d3dToken;
    static uint64_t bridgeCalls=0;static std::chrono::nanoseconds bridgeTime{},presentTime{};
    // Time one call in 64 (and every Present) so the statistic does not cost
    // two clock reads on each of the ~40k calls in a race frame.
    const bool profiling=bridge_profile::enabled(),sampled=(++bridgeCalls&63u)==0;
    bool timed=profiling||sampled||token==0x7e002110u;
    std::chrono::steady_clock::time_point bridgeStart;if(timed)bridgeStart=std::chrono::steady_clock::now();uint32_t result;
    // Trace sections for the D3DX effect calls and Present (the ~15k D3D9 state and draw calls a frame are left out).
    const char* traceName=nullptr;
    if(guest_trace::on()){if(token==0x7e002110u)traceName="Present";
        else if(token-0x7d801000u<0x1000u){uint32_t slot=(token-0x7d801000u)/16;
            traceName=slot==66?"fx BeginPass":slot==67?"fx CommitChanges":slot==65?"fx Begin":slot==68?"fx EndPass":slot==69?"fx End":"fx other";}}
#ifdef NFS_DIAGNOSTICS
    d3d_repeats::observe(token,args);   // before the call: the arguments are the game's, on its stack
#endif
    try{if(traceName)ATrace_beginSection(traceName);
        try{result=dispatchGuestD3D9(token,args,&count);}catch(...){if(traceName)ATrace_endSection();throw;}
        if(traceName)ATrace_endSection();}catch(...){
        NFS_RUNTIME_LOG(ANDROID_LOG_ERROR,"NFSU2","D3D9 guest caller=%08x stack=%08x token=%08x self=%08x",g_cur_func,g_esp,token,args[0]);throw;}
    // Per method (kind*256+method), to name the calls that block the frame.
    static std::array<std::chrono::nanoseconds,4096> methodTime{};
    if(timed){auto spent=std::chrono::steady_clock::now()-bridgeStart;
        if(profiling){auto& entry=bridge_profile::entries[bridge_profile::index(token)];++entry.calls;
            entry.ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(spent).count());}
        if(token==0x7e002110u||sampled){auto weighted=token==0x7e002110u?spent:spent*64;bridgeTime+=weighted;
            if(token==0x7e002110u){presentTime+=spent;frameCost.present+=spent;}frameCost.bridge+=weighted;methodTime[((token-0x7e000000u)/16u)&4095u]+=weighted;}}
    if(token==0x7e002110u){nfs_widescreen_apply_frame_rate();advanceDeferredPointer();lastPresentMs=steadyMs();startStallWatch();}
    if(token==0x7e002110u&&result==0){
        presentedFrames.fetch_add(1,std::memory_order_relaxed);
        if(presentedFrames.load(std::memory_order_relaxed)%30==0)hud_targets::update();   // twice a second, while driving
#ifdef NFS_DIAGNOSTICS
        if(presentedFrames.load(std::memory_order_relaxed)%30==15)hud_targets::hudChangesTick();   // twice a second, between the updates
#endif
        hud_targets::updateLayout();   // the HUD zones the player can move, every frame (a few us)
        car_state::update();   // the player car's gear and the like, for the DualSense triggers
        applyDisplayResize();   // a fold or an unfold: the game changes its mode itself
        {static std::chrono::steady_clock::time_point lastPresent;auto at=std::chrono::steady_clock::now();
         if(lastPresent.time_since_epoch().count()){
             auto us=std::chrono::duration_cast<std::chrono::microseconds>(at-lastPresent).count();
             uint32_t slot=frameIntervalNext.fetch_add(1,std::memory_order_relaxed);
             frameIntervals[slot%frameIntervals.size()].store(uint32_t(std::min<long long>(us,0xffffffffll)),std::memory_order_relaxed);
             gpuTurbo.frame(us,frameLimit.load(std::memory_order_relaxed));}
         lastPresent=at;}
        static FramePacer pacer;
        auto now=std::chrono::steady_clock::now();
        // Work since the frame began, without the pacer's wait, for the system's frame hints.
        static FrameWorkHint frameHint;static std::chrono::steady_clock::time_point frameBegan=now;
        [[maybe_unused]] static long long overshootUs=0;   // how late the pacer's wait before this frame gave the machine back
        {unsigned limit=frameLimit.load(std::memory_order_relaxed);
         auto work=std::chrono::duration_cast<std::chrono::nanoseconds>(now-frameBegan).count();
         frameHint.reportFrame(work,1000000000ll/(limit?limit:60));
         if(profiling){bridge_profile::workNs+=uint64_t(work);bridge_profile::maxWorkNs=std::max<uint64_t>(bridge_profile::maxWorkNs,uint64_t(work));}
#ifdef NFS_DIAGNOSTICS   // the "Frame spike" lines: diagnostic builds only
         // A frame more than 1.8 periods after the one before missed the display: log where its time went.
         int64_t interval=frameIntervalNext.load(std::memory_order_relaxed)?int64_t(frameIntervals[(frameIntervalNext.load(std::memory_order_relaxed)-1)%frameIntervals.size()].load(std::memory_order_relaxed)):0;
         int64_t periodUs=1000000/(limit?limit:60);
         static auto lastSpikeLog=now;static unsigned spikesHeld=0;
         static ThreadSchedStats schedStats;schedStats.sample();   // CPU and run-queue time of every thread since the last frame
         if(interval>periodUs*9/5){
             if(now-lastSpikeLog>=std::chrono::milliseconds(200)){
                 auto readSys=[](const char* path){char text[32]={};int fd=open(path,O_RDONLY|O_CLOEXEC);if(fd<0)return -1L;
                     ssize_t n=::read(fd,text,sizeof text-1);close(fd);return n>0?std::strtol(text,nullptr,10):-1L;};
                 long clock=readSys("/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq"),busy=readSys("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage");
                 auto ms=[](std::chrono::nanoseconds t){return double(t.count())/1e6;};
                 NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Frame spike: %.1f ms after the last (period %.1f): pacer wait %.1f ms (%.1f ms late), "
                     "work %.1f ms = D3D9 ~%.1f (present %.1f) + handovers %u waiting %.1f (other threads held it %u times %.1f ms, "
                     "longest %.1f ms thread %u at %08x) + file reads %u %.1f ms %llu KB; GPU %ld MHz %ld%%%s",
                     interval/1e3,periodUs/1e3,ms(frameCost.paced),overshootUs/1e3,work/1e6,ms(frameCost.bridge),ms(frameCost.present),
                     frameCost.yields,ms(frameCost.wait),frameCost.otherHolds,ms(frameCost.otherHold),ms(frameCost.otherHoldMax),
                     frameCost.otherHoldThread,frameCost.otherHoldFunc,frameCost.reads,ms(frameCost.read),(unsigned long long)(frameCost.readBytes>>10),
                     clock>0?clock/1000000:-1,busy,spikesHeld?" (more spikes since the last line)":"");
                 {int cpu=sched_getcpu();char path[80];std::snprintf(path,sizeof path,"/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq",cpu);
                  long khz=cpu>=0?readSys(path):-1;
                  // Per thread "CPU/waiting for a core" in ms over this frame, busiest first.
                  NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Frame spike threads (render on CPU %d at %ld MHz): %s",cpu,khz>0?khz/1000:-1,schedStats.busiest(12).c_str());}
                 lastSpikeLog=now;spikesHeld=0;
             }else ++spikesHeld;
         }
#endif
         }
        frameCost=FrameCost{};
        auto deadline=pacer.deadline(now,frameLimit.load(std::memory_order_relaxed));
        // The renderer has returned; guest audio/streaming workers can use the
        // machine while this thread waits. Late frames incur no extra delay.
        // No spinning with only two fast cores: on a Galaxy A22 (Helio G80, 2+6) about 15% of the
        // render thread's samples were the spin below (simpleperf, test 93), holding one of the two
        // fast cores the DXVK thread and the guest worker owning the machine also need.
        if(!renderThread){
            renderThread=true;CorePolicy policy=CorePolicy::none;performanceCores(&policy);
            spinWait=policy!=CorePolicy::mainThread;pthread_setname_np(pthread_self(),"nfs-render");
            NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Render thread waits for the machine by %s",spinWait?"spinning up to 2 ms":"sleeping");
        }
        if(deadline>now){yieldGuestMachine(0,deadline);auto back=std::chrono::steady_clock::now();frameCost.paced=back-now;
            overshootUs=std::chrono::duration_cast<std::chrono::microseconds>(back-deadline).count();}
        else{overshootUs=0;if(machine.hasWaiters()){auto before=std::chrono::steady_clock::now();yieldGuestMachine();++renderYields;renderWait+=std::chrono::steady_clock::now()-before;frameCost.paced=std::chrono::steady_clock::now()-before;}}
        frameBegan=std::chrono::steady_clock::now();
        static unsigned frames=0;static auto since=std::chrono::steady_clock::now();
        if(++frames==120){serviceGuestSound();
#ifdef NFS_HOST_DIVERGENCE
            host_divergence::report();
#endif
            if(profiling)bridge_profile::report(frames);
#ifdef NFS_DIAGNOSTICS
            d3d_repeats::report(frames);
            {unsigned long long repeats=0,stored=0;int filtering=nfs_shadow_stats(&repeats,&stored);
             NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","State filter %s: %.0f redundant calls/frame %s, %.0f values set/frame",
                 filtering?"on":"off",double(repeats)/frames,filtering?"skipped":"passed on",double(stored)/frames);}
#endif
            auto now=std::chrono::steady_clock::now();double seconds=std::chrono::duration<double>(now-since).count();
            NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest D3D9 presentation %.1f FPS over %.2f seconds; bridge ~%.2f ms/frame (present %.2f), %.0f calls/frame",
                frames/seconds,seconds,double(bridgeTime.count())/1e6/frames,double(presentTime.count())/1e6/frames,double(bridgeCalls)/frames);
            std::array<unsigned,5> top{};
            for(unsigned slot=0;slot<4096u;++slot)for(unsigned rank=0;rank<top.size();++rank)
                if(methodTime[slot]>methodTime[top[rank]]){std::copy_backward(top.begin()+rank,top.end()-1,top.end());top[rank]=slot;break;}
            char detail[256];int used=0;
            for(unsigned slot:top)if(methodTime[slot].count()>0&&used<200)
                used+=std::snprintf(detail+used,sizeof detail-used," %u.%u=%.2f",slot/256u,slot%256u,double(methodTime[slot].count())/1e6/frames);
            NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Bridge ms/frame by kind.method:%s; render handovers %.1f/frame, waiting %.2f ms/frame",used?detail:" none",
                double(renderYields)/frames,double(renderWait.count())/1e6/frames);
            renderYields=0;renderWait=std::chrono::nanoseconds{};
            methodTime.fill(std::chrono::nanoseconds{});
            frames=0;since=now;bridgeTime=presentTime=std::chrono::nanoseconds{};bridgeCalls=0;}
    }ret(result,count);}
#endif
// threadStart: a thread procedure may be stdcall or cdecl; Windows exits the thread right after either.
uint32_t callGuest(uint32_t va,const uint32_t* args,size_t count,uint32_t cleanup,bool threadStart);
// Braced argument lists stay on the host stack: audio and timer callbacks run
// many times a frame and a std::vector per call cost a malloc/free pair.
inline uint32_t callGuest(uint32_t va,std::initializer_list<uint32_t> args,uint32_t cleanup=0,bool threadStart=false){return callGuest(va,args.begin(),args.size(),cleanup,threadStart);}
inline uint32_t callGuest(uint32_t va,const std::vector<uint32_t>& args,uint32_t cleanup=0,bool threadStart=false){return callGuest(va,args.data(),args.size(),cleanup,threadStart);}
#include "guest_threads.inc"
#include "guest_files.inc"
#include "guest_kernel.inc"
#include "guest_input.inc"
#include "guest_audio.inc"
#include "guest_network.inc"
void testGuestScheduling(){
    State original;original.save();uint32_t savedError=lastError,savedTLS=tlsValues[1087];
    g_eax=0x11223344;g_fs_base=0x21000000;g_st[0]=123.5;g_xmm[7].u64[0]=0x123456789abcdef0ull;
    lastError=111;tlsValues[1087]=0x55;
    bool done=false;std::string failure;
    std::thread worker([&]{
        std::unique_lock<MachineMutex> lease(machine);machineLease=&lease;guestThreadId=9000;
        State fresh;fresh.eax=0xaabbccdd;fresh.fs=0xdead1000;fresh.st[0]=-456.25;fresh.xmm[7].u64[0]=0xfedcba9876543210ull;fresh.load();
        lastError=222;tlsValues[1087]=0xaa;
        try{for(unsigned i=0;i<100;++i){checkGuestProgress();yieldGuestMachine();
            if(g_eax!=0xaabbccdd||g_fs_base!=0xdead1000||g_st[0]!=-456.25||g_xmm[7].u64[0]!=0xfedcba9876543210ull||lastError!=222||tlsValues[1087]!=0xaa)
                throw GuestStop("Guest worker context was not isolated");}}
        catch(const std::exception& error){failure=error.what();}
        forgetThreadTrace();done=true;machineLease=nullptr;
    });
    try{while(!done){checkGuestProgress();yieldGuestMachine(0,std::chrono::steady_clock::now()+std::chrono::milliseconds(1));
        if(g_eax!=0x11223344||g_fs_base!=0x21000000||g_st[0]!=123.5||g_xmm[7].u64[0]!=0x123456789abcdef0ull||lastError!=111||tlsValues[1087]!=0x55)
            failure="Main guest context was not preserved during handover";
    }}catch(const std::exception& error){failure=error.what();}
    machineLease->unlock();worker.join();machineLease->lock();original.load();lastError=savedError;tlsValues[1087]=savedTLS;
    if(!failure.empty())throw GuestStop(failure);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest scheduler passed 100 handovers with separate integer, FS, x87, XMM, TLS and last-error state");
}
void testGuestSoundCaps(){
    State saved;saved.save();
    uint32_t output=allocate(96),device=createSoundObject(1);
    write32(output,96);
    uint32_t result=callGuest(soundMethodBase+0x1000+4*16,{device,output});
    bool ok=result==0&&read32(output)==96&&read32(output+4)==0xf1f&&read32(output+8)==100&&
        read32(output+12)==200000&&read32(output+16)==1&&read32(output+20)==0;
    callGuest(soundMethodBase+0x1000+2*16,{device});heaps->free(GuestHeaps::process,output);saved.load();
    if(!ok)throw GuestStop("DirectSound PCM capabilities regression");
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSMW","DirectSound caps passed: mono/stereo, 8/16-bit, continuous rates, software buffers and guest ABI");
}
recomp_func_t resolveFunction(const std::string& dll, const std::string& name) {
    if((dll=="shfolder.dll"||dll=="shell32.dll")&&name=="SHGetFolderPathA")return shellFolderPath;
    if(dll=="dsound.dll"&&(name=="#1"||name=="DirectSoundCreate"))return directSoundCreate;
    if(dll=="dinput8.dll"&&name=="DirectInput8Create")return directInputCreate;
    if(dll=="gdi32.dll"&&name=="DeleteObject")return deleteGdiObject;
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
    if(dll=="d3d9.dll"&&name=="Direct3DCreate9")return direct3DCreate;
#endif
    if(dll=="advapi32.dll"&&name=="RegOpenKeyA")return regOpenKeyA;
    if(dll=="advapi32.dll"&&name=="RegOpenKeyExA")return regOpenKeyExA;
    if(dll=="advapi32.dll"&&name=="RegCloseKey")return regCloseKey;
    if(dll=="advapi32.dll"&&name=="RegQueryValueExA")return regQueryValueExA;
    if(dll=="advapi32.dll"&&name=="RegSetValueExA")return regSetValueExA;
    if(dll=="ws2_32.dll"||dll=="wsock32.dll"){auto found=networkFunctions.find(name);if(found!=networkFunctions.end())return found->second;}
    if(dll=="netapi32.dll"&&name=="Netbios")return netbios;
    if(dll=="tapi32.dll"&&name=="lineInitialize")return lineInitialize;
    if(dll=="tapi32.dll"&&name=="lineShutdown")return lineShutdown;
    if(dll=="user32.dll") {auto found=windowFunctions.find(name);if(found!=windowFunctions.end())return found->second;}
    if(dll=="winmm.dll") {auto found=timerFunctions.find(name);if(found!=timerFunctions.end())return found->second;}
    if (dll == "kernel32.dll") {
        auto resource=resourceFunctions.find(name);if(resource!=resourceFunctions.end())return resource->second;
        auto file=fileFunctions.find(name);if(file!=fileFunctions.end())return file->second;
        auto kernel=kernelFunctions.find(name); if(kernel!=kernelFunctions.end()) return kernel->second;
        if (name=="GetVersionExA") return getVersion;
        if (name=="GetModuleHandleA") return moduleHandle;
        if (name=="HeapCreate") return heapCreate;
        if (name=="HeapAlloc") return heapAlloc;
        if (name=="HeapFree") return heapFree;
        if (name=="HeapReAlloc") return heapRealloc;
        if (name=="HeapSize") return heapSize;
        if (name=="HeapDestroy") return heapDestroy;
        if (name=="GetProcessHeap") return getProcessHeap;
    }
    return unsupported;
}
void getProcAddress() {
    uint32_t module=arg(0),namePointer=arg(1);
    auto found=std::find_if(modules.begin(),modules.end(),[&](auto& m){return m.second==module;});
    auto name=namePointer<=0xffff?"#"+std::to_string(namePointer):guestString(namePointer);
    if(uint32_t va;found==modules.end()&&guestModuleExport(module,name,va)) { ret(va,2); return; }
    if(found==modules.end()) { lastError=isGuestModule(module)?127:126; ret(0,2); return; }
    auto full=found->first+"!"+name;
    for(uint32_t i=0;i<imports.size();++i) if(imports[i].name==full) { ret(importBase+i*16,2); return; }
    // Only advertise exports that are actually implemented, not permissive stubs.
    auto fn=resolveFunction(found->first,name);
    if(fn==unsupported) { lastError=127; ret(0,2); return; }
    uint32_t va=importBase+uint32_t(imports.size())*16;
    imports.push_back({full,fn}); ret(va,2);
}

template<class T> T fileStruct(const std::vector<unsigned char>& file, uint64_t offset) {
    if (offset > file.size() || sizeof(T) > file.size()-offset) throw GuestStop("Truncated PE structure");
    T value{}; std::memcpy(&value,file.data()+offset,sizeof value); return value;
}
void moduleRange(uint32_t size, uint32_t rva, uint64_t bytes) {
    if (rva > size || bytes > uint64_t(size)-rva) throw GuestStop("PE image range invalid");
}
std::string moduleString(uint32_t base, uint32_t size, uint32_t rva) {
    moduleRange(size,rva,1); std::string value;
    for (uint32_t i=rva; i<size && value.size()<512; ++i) {
        char c = *static_cast<char*>(ptr(base+i,1)); if (!c) return value; value.push_back(c);
    }
    throw GuestStop("Unterminated PE import name");
}
void imageRange(uint32_t rva, uint64_t bytes) { moduleRange(imageSize,rva,bytes); }
// Writes an import token into every IAT slot of a mapped image (SPEED2.EXE or a game DLL).
void bindImports(uint32_t base, uint32_t size, uint32_t directoryRva, uint32_t directorySize) {
    moduleRange(size,directoryRva,directorySize);
    bool terminated=false;
    for (uint32_t offset=0; uint64_t(offset)+sizeof(pe_import_descriptor)<=directorySize; offset+=sizeof(pe_import_descriptor)) {
        pe_import_descriptor descriptor{};
        std::memcpy(&descriptor,ptr(base+directoryRva+offset,sizeof descriptor),sizeof descriptor);
        if (!descriptor.Name && !descriptor.FirstThunk) { terminated=true; break; }
        auto dll=moduleString(base,size,descriptor.Name);
        std::transform(dll.begin(),dll.end(),dll.begin(),[](unsigned char c){return char(std::tolower(c));});
        if(!modules.count(dll)) modules[dll]=0x71000000u+uint32_t(modules.size())*0x10000u;
        uint32_t names=descriptor.OriginalFirstThunk ? descriptor.OriginalFirstThunk : descriptor.FirstThunk;
        for (uint32_t i=0;;++i) {
            uint64_t nameRva=uint64_t(names)+i*4ull, iatRva=uint64_t(descriptor.FirstThunk)+i*4ull;
            if (nameRva>UINT32_MAX || iatRva>UINT32_MAX) throw GuestStop("PE thunk overflow");
            moduleRange(size,uint32_t(nameRva),4); moduleRange(size,uint32_t(iatRva),4);
            uint32_t thunk=read32(base+uint32_t(nameRva)); if (!thunk) break;
            std::string name;
            if (thunk&PE_ORDINAL_FLAG) name="#"+std::to_string(thunk&0xffff);
            else { moduleRange(size,thunk,3); name=moduleString(base,size,thunk+2); }
            if (imports.size()>=4096) throw GuestStop("Too many PE imports");
            uint32_t va=importBase+uint32_t(imports.size())*16;
            imports.push_back({dll+"!"+name,resolveFunction(dll,name)});
            write32(base+uint32_t(iatRva),va);
        }
    }
    if (!terminated) throw GuestStop("Unterminated PE import descriptors");
}
void loadImage(const char* path) {
    std::ifstream stream(path,std::ios::binary);
    if (!stream) throw GuestStop("Cannot open game PE");
    std::vector<unsigned char> file((std::istreambuf_iterator<char>(stream)),{});
    auto dos=fileStruct<pe_dos_header>(file,0);
    if (dos.e_magic!=0x5a4d || dos.e_lfanew<0) throw GuestStop("Invalid DOS header");
    auto nt=fileStruct<pe_nt_headers32>(file,dos.e_lfanew);
    if (nt.Signature!=0x4550 || nt.FileHeader.Machine!=0x14c || nt.OptionalHeader.Magic!=0x10b ||
        nt.FileHeader.SizeOfOptionalHeader<sizeof(pe_opt_header32)) throw GuestStop("Expected x86 PE32");
    auto opt=nt.OptionalHeader; imageBase=opt.ImageBase; imageSize=opt.SizeOfImage;
    resourceRva=opt.DataDirectory[2].VirtualAddress;resourceSize=opt.DataDirectory[2].Size;
    if (imageBase!=0x400000 || imageSize!=0x532000 || opt.AddressOfEntryPoint!=0x35bcc7)
        throw GuestStop("PE layout does not match generated NFSU2 code");
    memory->commit(imageBase,imageSize);
    imageRange(0,opt.SizeOfHeaders);
    if (opt.SizeOfHeaders>file.size()) throw GuestStop("Truncated PE headers");
    std::memcpy(ptr(imageBase,opt.SizeOfHeaders),file.data(),opt.SizeOfHeaders);
    uint64_t sections=uint64_t(dos.e_lfanew)+24+nt.FileHeader.SizeOfOptionalHeader;
    for (uint32_t i=0;i<nt.FileHeader.NumberOfSections;++i) {
        auto sec=fileStruct<pe_section_header>(file,sections+i*sizeof(pe_section_header));
        imageRange(sec.VirtualAddress,std::max(sec.VirtualSize,sec.SizeOfRawData));
        if (uint64_t(sec.PointerToRawData)+sec.SizeOfRawData>file.size()) throw GuestStop("Truncated PE section");
        std::memcpy(ptr(imageBase+sec.VirtualAddress,sec.SizeOfRawData),file.data()+sec.PointerToRawData,sec.SizeOfRawData);
    }
    entry=imageBase+opt.AddressOfEntryPoint;
    // Guest VAs stay fixed; the 64-bit host base is ADDR's offset. No PE
    // relocation toward the host address and no executable x86 mapping.
    auto directory=opt.DataDirectory[PE_DIR_IMPORT];
    bindImports(imageBase,imageSize,directory.VirtualAddress,directory.Size);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest PE mapped: base=%08x size=%08x entry=%08x; %zu imports bound; %u lifted functions",
        imageBase,imageSize,entry,imports.size(),recomp_dispatch_count);
}
uint32_t callGuest(uint32_t va, const uint32_t* args, size_t count, uint32_t cleanup, bool threadStart) {
    State saved; saved.save();
    try {
        recomp_func_t fn=recomp_lookup_manual(va);if(!fn)fn=recomp_lookup(va);
        if (!fn) fn=recomp_lookup_import(va);
        if (!fn) throw GuestStop("No guest function at " + hex(va));
        for (size_t i=count;i--;) { g_esp-=4; write32(g_esp,args[i]); }
        g_esp-=4; write32(g_esp,RECOMP_RETADDR);
        fn(); g_esp+=cleanup;
        if (g_esp!=saved.esp&&!(threadStart&&g_esp+4u*uint32_t(count)==saved.esp)) throw GuestStop("Guest call stack imbalance at " + hex(va));
        uint32_t result=g_eax; saved.load(); return result;
    } catch (...) { saved.load(); throw; }
}
#include "guest_modules.inc"
void testLiftedCopy() {
    uint32_t source=allocate(128), dest=allocate(128);
    for (unsigned i=0;i<128;++i) static_cast<unsigned char*>(ptr(source,128))[i]=static_cast<unsigned char>(i^0xa5);
    g_esi=0x11111111; g_edi=0x22222222; g_xmm[7].u64[0]=0xfedcba9876543210ull;
    auto stack=g_esp;
    for (uint32_t length : {0u,1u,3u,4u,7u,63u,127u}) {
        std::memset(ptr(dest,128),0xcc,128);
        auto result=callGuest(0x401000,{dest,source,length},12);
        if (result!=length || std::memcmp(ptr(dest,length),ptr(source,length),length) ||
            static_cast<unsigned char*>(ptr(dest,128))[length]!=0xcc || g_esp!=stack ||
            g_esi!=0x11111111 || g_edi!=0x22222222 || g_xmm[7].u64[0]!=0xfedcba9876543210ull)
            throw GuestStop("Lifted copy/callback state validation failed");
    }
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Real lifted sub_00401000 passed 7 copy/cdecl stack cases on a 64-bit host");
}
void timerTestCallback(){timerTestCalls.push_back(arg(0));ret(0,5);}
void testGuestTimers(){
    auto imported=[&](const std::string& name){for(uint32_t i=0;i<imports.size();++i)if(imports[i].name==name)return importBase+i*16;throw GuestStop("Timer test import unavailable");};
    uint32_t set=imported("winmm.dll!timeSetEvent"),kill=imported("winmm.dll!timeKillEvent");
    auto wait=[&](unsigned count){auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);while(timerTestCalls.size()<count){if(std::chrono::steady_clock::now()>until)throw GuestStop("Timer callback deadline failed");checkGuestProgress();yieldGuestMachine(1);}};
    timerTestActive=true;timerTestCalls.clear();
    try{
        auto first=callGuest(set,{2,0,timerTestAddress,0,0x100});if(!first)throw GuestStop("Timer creation failed");wait(1);
        if(timerTestCalls[0]!=first||timerHandles.count(first))throw GuestStop("One-shot timer retirement failed");
        auto worker=timerWorker->id;
        auto periodic=callGuest(set,{2,0,timerTestAddress,0,0x101});wait(3);
        if(callGuest(kill,{periodic})||timerHandles.count(periodic))throw GuestStop("Periodic timer cancellation failed");
        size_t after=timerTestCalls.size();auto cancelled=callGuest(set,{20,0,timerTestAddress,0,0x100});
        if(callGuest(kill,{cancelled}))throw GuestStop("Pending timer cancellation failed");
        auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(25);while(std::chrono::steady_clock::now()<until){checkGuestProgress();yieldGuestMachine(1);}
        if(timerTestCalls.size()!=after||!timerHandles.empty()||timerWorker->id!=worker||guestThreads.size()!=1)throw GuestStop("Timer cancellation/worker reuse failed");
        timerTestActive=false;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Timer worker passed: one-shot, periodic, synchronous cancel, pending cancel, retirement and single-thread reuse");
    }catch(...){timerTestActive=false;for(auto& timer:timerHandles)timer.second->cancelled=true;timerHandles.clear();throw;}
}
void testGuestFileTime(){
    auto imported=[&](const std::string& name){for(uint32_t i=0;i<imports.size();++i)if(imports[i].name==name)return importBase+i*16;throw GuestStop("File-time import unavailable");};
    uint32_t local=imported("kernel32.dll!FileTimeToLocalFileTime"),system=imported("kernel32.dll!FileTimeToSystemTime");
    uint32_t data=allocate(48);uint64_t epoch=116444736000000000ull+1234ull*10000ull;
    std::memset(ptr(data,48),0xa5,48);std::memcpy(ptr(data,8),&epoch,8);
    bool okay=callGuest(local,{data,data+8})==1&&read32(data+8)==uint32_t(epoch)&&read32(data+12)==uint32_t(epoch>>32)
        &&callGuest(system,{data+8,data+16})==1;
    const uint16_t expected[]={1970,1,4,1,0,0,1,234};
    okay=okay&&!std::memcmp(ptr(data+16,16),expected,16)&&read32(data+32)==0xa5a5a5a5u;
    okay=okay&&callGuest(local,{data,data})==0;
    uint64_t invalid=0x8000000000000000ull;std::memcpy(ptr(data,8),&invalid,8);
    okay=okay&&callGuest(system,{data,data+16})==0;
    heaps->free(GuestHeaps::process,data);
    if(!okay)throw GuestStop("Guest file-time conversion self-check failed");
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest UTC FILETIME conversions passed: epoch, milliseconds, guards and invalid input");
}
void testGuestCriticalSections(){
    auto imported=[&](const std::string& name){for(uint32_t i=0;i<imports.size();++i)if(imports[i].name=="kernel32.dll!"+name)return importBase+i*16;throw GuestStop("Critical-section import unavailable");};
    uint32_t initialize=imported("InitializeCriticalSection"),enter=imported("EnterCriticalSection"),leave=imported("LeaveCriticalSection"),remove=imported("DeleteCriticalSection");
    uint32_t data=allocate(32);std::memset(ptr(data,32),0xa5,32);
    callGuest(initialize,{data});callGuest(enter,{data});callGuest(enter,{data});
    bool okay=read32(data+8)==2&&read32(data+12)==guestThreadId&&read32(data+24)==0xa5a5a5a5u;
    callGuest(remove,{data});okay=okay&&criticalSections.count(data)&&pendingCriticalDeletes.count(data);
    callGuest(leave,{data});okay=okay&&read32(data+8)==1&&criticalSections.count(data);
    callGuest(leave,{data});okay=okay&&!criticalSections.count(data)&&!pendingCriticalDeletes.count(data)&&read32(data+8)==0;
    callGuest(initialize,{data});callGuest(remove,{data});okay=okay&&!criticalSections.count(data);
    heaps->free(GuestHeaps::process,data);
    if(!okay)throw GuestStop("Guest critical-section retirement self-check failed");
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest critical sections passed recursion, owner, guards, deferred retirement and reinitialization");
}
uint32_t dynamicThunkAddress{};
void generatedTestCallback(){++generatedTestCalls;ret(read32(arg(0)),0);}
void dynamicThunk(){
    uint32_t start=dynamicThunkAddress,pc=start;
    if(!memory->readable(start,5)||read32(start)!=0x24748b56u||*static_cast<uint8_t*>(ptr(start+4,1))!=8)
        throw GuestStop("Invalid generated callback at "+hex(start));
    uint32_t originalEsi=g_esi,esi=0,eax=g_eax,ecx=g_ecx,originalEsp=g_esp;
    unsigned saved=0,arguments=0,totalArguments=0;bool pending=false,stackCleared=false,popped=false,compared=false;int comparison=0;
    auto byte=[&](){return *static_cast<const uint8_t*>(ptr(pc++,1));};
    auto word=[&](){uint32_t value=read32(pc);pc+=4;return value;};
    for(unsigned steps=0;steps<4096&&pc-start<65536;++steps){
        uint32_t instruction=pc;uint8_t op=byte();
        if(op==0x56){if(!saved){saved=1;}else{++arguments;++totalArguments;pending=true;stackCleared=false;}continue;}
        if(op==0xe8&&pending){int32_t delta=static_cast<int32_t>(word());uint32_t target=pc+delta;
            recomp_func_t fn=generatedTestActive&&target==generatedTestTarget?generatedTestCallback:recomp_lookup(target);
            if(!fn)throw GuestStop("Generated callback calls unlifted "+hex(target));
            // A plain cdecl call, as the x86 code does: the lifted callee keeps
            // ebx/esi/edi/ebp itself. callGuest's full register/x87/SSE save and
            // restore around each of these ~100 calls per mix dominated the
            // audio thread, which holds the guest machine the renderer waits on.
            uint32_t caller=g_cur_func,stack=g_esp;
            g_esp-=4;write32(g_esp,esi);g_esp-=4;write32(g_esp,RECOMP_RETADDR);
            fn();g_esp+=4;g_cur_func=caller;
            if(g_esp!=stack)throw GuestStop("Generated callback stack imbalance calling "+hex(target));
            eax=g_eax;pending=false;continue;}
        if(op==0x83){uint8_t form=byte(),delta=byte();
            if(form==0xc6){esi+=int8_t(delta);compared=false;continue;}
            if(form==0xc4&&uint32_t(int32_t(int8_t(delta)))==arguments*4&&!pending){stackCleared=true;arguments=0;compared=false;continue;}
        }
        if(op==0x81){uint8_t form=byte();uint32_t delta=word();
            if(form==0xc6){esi+=delta;compared=false;continue;}
            if(form==0xc4&&delta==arguments*4&&!pending){stackCleared=true;arguments=0;compared=false;continue;}
        }
        if(op==0x89){uint8_t form=byte();uint32_t offset;
            if(form==0x86)offset=word();else if(form==0x46)offset=byte();else throw GuestStop("Generated callback store form pending");
            write32(esi+offset,eax);continue;}
        if(op==0x8b){uint8_t form=byte();
            if(form==0x74||form==0xb4){uint8_t sib=byte();uint32_t offset=form==0x74?uint32_t(int32_t(int8_t(byte()))):word();
                if(sib==0x24&&saved&&offset==4*(saved+arguments)+4){esi=read32(originalEsp+4);continue;}}
            if(form==0x46){eax=read32(esi+byte());continue;}
            if(form==0x06){eax=read32(esi);continue;}
            if(form==0x4e){ecx=read32(esi+uint32_t(int32_t(int8_t(byte()))));continue;}
            if(form==0x8e){ecx=read32(esi+word());continue;}
            if(form==0x0e){ecx=read32(esi);continue;}
            if(form==0xc1){eax=ecx;continue;}
        }
        if(op==0x3b&&byte()==0xc1){comparison=int32_t(eax)<int32_t(ecx)?-1:int32_t(eax)>int32_t(ecx)?1:0;compared=true;continue;}
        if(op==0x0f&&byte()==0xaf){uint8_t form=byte();
            if(form==0x46){eax*=read32(esi+uint32_t(int32_t(int8_t(byte()))));compared=false;continue;}
            if(form==0x86){eax*=read32(esi+word());compared=false;continue;}
            if(form==0x06){eax*=read32(esi);compared=false;continue;}
        }
        if(op>=0x7c&&op<=0x7f&&compared){int8_t delta=int8_t(byte());bool taken=op==0x7c?comparison<0:op==0x7d?comparison>=0:op==0x7e?comparison<=0:comparison>0;
            if(taken){uint32_t target=pc+int32_t(delta);if(target<start||target-start>=65536)throw GuestStop("Generated callback branch outside budget");pc=target;}continue;}
        if(op==0xc6&&byte()==0x46&&byte()==0&&byte()==0){*static_cast<uint8_t*>(ptr(esi,1))=0;continue;}
        if(op==0x03||op==0x2b){uint8_t form=byte();uint32_t offset;
            if(form==0x46)offset=uint32_t(int32_t(int8_t(byte())));else if(form==0x86)offset=word();else if(form==0x06)offset=0;else throw GuestStop("Generated callback arithmetic form pending");
            if(op==0x03)eax+=read32(esi+offset);else eax-=read32(esi+offset);compared=false;continue;}
        if(op==0x5e&&stackCleared&&!pending){popped=true;continue;}
        if(op==0xc3&&popped&&saved&&totalArguments>0&&!arguments){g_eax=eax;g_ecx=ecx;g_esi=originalEsi;g_esp=originalEsp+4;
            static unsigned completed=0;if(++completed<=3)NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Generated x86 callback translated: %08x, %u operations",start,steps+1);
            return;}
        uint32_t fault=instruction;
        if(memory->readable(fault,32)){
            const auto* raw=static_cast<const uint8_t*>(ptr(fault,32));std::ostringstream dump;
            for(unsigned i=0;i<32;++i)dump<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(raw[i]);
            NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Generated callback start=%08x offset=%03x bytes=%s",start,fault-start,dump.str().c_str());
        }
        throw GuestStop("Generated callback opcode pending at "+hex(fault));
    }
    NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Generated callback budget reached start=%08x pc=%08x arguments=%u",start,pc,arguments);
    throw GuestStop("Generated callback did not return at "+hex(start));
}
void testGeneratedCallbacks(){
    uint32_t code=allocate(2048),data=allocate(840);std::vector<uint8_t> bytes;
    auto emit=[&](std::initializer_list<uint8_t> values){bytes.insert(bytes.end(),values.begin(),values.end());};
    auto word=[&](uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(uint8_t(value>>(i*8)));};
    emit({0x56,0x8b,0x74,0x24,0x08});
    for(unsigned i=0;i<100;++i){emit({0x56,0xe8});word(generatedTestTarget-(code+uint32_t(bytes.size())+4));emit({0x89,0x46,0x04,0x83,0xc6,0x08});}
    emit({0x8b,0xb4,0x24});word(408);emit({0x81,0xc6});word(804);
    emit({0x8b,0x06,0x8b,0x4e,0x04,0x3b,0xc1,0x7f,0x02,0x8b,0xc1,0x0f,0xaf,0x46,0x04,0x89,0x46,0x14,
        0x03,0x46,0x04,0x89,0x46,0x18,0x2b,0x46,0x04,0x89,0x46,0x1c,0x81,0xc4});word(400);emit({0x5e,0xc3});
    std::memcpy(ptr(code,bytes.size()),bytes.data(),bytes.size());std::memset(ptr(data,840),0xa5,840);
    generatedTestActive=true;generatedTestCalls=0;
    try{
        for(auto values:{std::array<int32_t,2>{-4,5},std::array<int32_t,2>{-2,-5},std::array<int32_t,2>{INT32_MAX,2}}){
            write32(data+804,uint32_t(values[0]));write32(data+808,uint32_t(values[1]));
            uint32_t expected=uint32_t(std::max(values[0],values[1]))*uint32_t(values[1]);
            if(callGuest(code,{data},4)!=expected||read32(data+824)!=expected||read32(data+828)!=expected+uint32_t(values[1])||read32(data+832)!=expected||read32(data+836)!=0xa5a5a5a5u)
                throw GuestStop("Generated callback long routine/signed clamp failed");
        }
        if(generatedTestCalls!=300)throw GuestStop("Generated callback call count failed");
    }catch(...){generatedTestActive=false;heaps->free(GuestHeaps::process,code);heaps->free(GuestHeaps::process,data);throw;}
    generatedTestActive=false;heaps->free(GuestHeaps::process,code);heaps->free(GuestHeaps::process,data);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Generated callbacks passed 300 calls, long context reload, signed clamps, 32-bit multiply/add/subtract, stack cleanup and guards");
}
std::chrono::steady_clock::time_point acctSentAt{};
uint32_t acctLostText=0;
} // namespace

// 0x8383AC is set while a movie plays and 0x8383A4 holds its player (0x566020 starts one,
// 0x5660F0 updates it every frame and ends it when 0x531DF0 says it finished).
static std::atomic<uint32_t> movieSkipPlayer{0};   // the player the press was meant for
static std::atomic<int64_t> movieSkipAt{0};
static int64_t movieClockMs(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
bool requestGuestMovieSkip(){
    if(!memory||!read32(0x8383ACu))return false;
    uint32_t player=read32(0x8383A4u);if(!player)return false;
    movieSkipAt=movieClockMs();
    if(movieSkipPlayer.exchange(player)!=player)NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Movie skip requested");
    return true;
}
// A request left over from a movie that ended on its own does not skip the next one.
extern "C" int nfs_movie_skip_take(void){
    uint32_t player=movieSkipPlayer.exchange(0);
    if(!player||player!=read32(0x8383A4u)||movieClockMs()-movieSkipAt.load()>500)return 0;
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Movie skipped");
    return 1;
}

// Free-roam multiplayer (roam/: the upstream nfsu2-web mod's game layer, built as its Windows companion is). It runs in
// the frame hook at 0x581475 (GameLoop's empty debug call between World::DoTimestep and the camera, audio and render)
// on the game thread, and calls the game's lifted functions with ecx/edx and stack arguments in any calling
// convention: the guest registers, flags and x87 stack come back as they were, so a callee that pops its arguments,
// one that leaves them and one that returns a float in st(0) all leave the game's state as the hook found it.
extern "C" int nfs_guest_readable(uint32_t va,uint32_t len){return memory&&va>=0x10000u&&memory->readable(va,len);}
extern "C" uint32_t nfs_guest_call_any(uint32_t va,uint32_t ecx,uint32_t edx,int count,const uint32_t* args){
    State saved; saved.save();
    try{
        recomp_func_t fn=recomp_lookup_manual(va);if(!fn)fn=recomp_lookup(va);
        if(!fn)throw GuestStop("No guest function at "+hex(va));
        g_esp=(g_esp-64u)&~15u;   // below anything the hooked function keeps under its stack pointer
        for(int i=count;i-->0;){g_esp-=4;write32(g_esp,args[i]);}
        g_esp-=4;write32(g_esp,RECOMP_RETADDR);
        g_ecx=ecx;g_edx=edx;
        fn();
        uint32_t result=g_eax;saved.load();return result;
    }catch(...){saved.load();throw;}
}
struct CPU;
extern "C" void roam_game_frame(CPU*);
extern "C" int nfs_roam_wanted(void);
extern "C" void nfs_roam_count_frame(void);
extern "C" void nfs_roam_fault_unlock(void);
extern "C" void roam_plat_stop(uint8_t reason);
// A fault in the mod's frame step (its code, or a game function it called) switches free roam off for this run and
// the game goes on, as the Windows companion's fault guard does. Nothing runs while the overlay says Off.
extern "C" void nfs_roam_frame(void){
    static bool dead=false,busy=false;
    if(dead||busy||!nfs_roam_wanted())return;
    busy=true;nfs_roam_count_frame();
    try{roam_game_frame(nullptr);}
    catch(const std::exception& e){
        if(guestQuit)throw;
        dead=true;nfs_roam_fault_unlock();
        NFS_RUNTIME_LOG(ANDROID_LOG_ERROR,"NFSU2","Free roam multiplayer OFF until the game restarts: %s",e.what());
        roam_plat_stop(1);
    }
    busy=false;
}

// The eahub.eu community server answers an "acct" (create account) request for a
// name that is already taken by dropping the connection instead of with "dupl",
// so the game showed "lost connection to the EA Server". For a minute after that
// request the lost-connection text (hash 0x3F920248) names the likely cause.
extern "C" void nfs_note_acct_request(void){acctSentAt=std::chrono::steady_clock::now();}
extern "C" uint32_t nfs_acct_lost_text(void){
    if(acctSentAt==std::chrono::steady_clock::time_point{}||std::chrono::steady_clock::now()-acctSentAt>std::chrono::seconds(60))return 0;
    if(!acctLostText){
        // The Polish text bank's own code page (not Windows-1250): l-stroke EE,
        // a-ogonek E7, e-ogonek BF, z-acute EB; '^' is the game's line break.
        static const char text[]="Serwer zerwa\xEE po\xEE\xE7" "czenie podczas zak\xEE" "adania konta.^"
            "Nazwa konta mo\xE1" "e by\xE9 zaj\xBFta albo has\xEE" "a si\xBF nie zgadzaj\xE7.^"
            "Podaj inn\xE7 nazw\xBF i sprawd\xEB oba has\xEE" "a.";
        acctLostText=allocate(sizeof text);std::memcpy(ptr(acctLostText,sizeof text),text,sizeof text);
    }
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","EA Nation: connection lost right after an acct request, showing the taken-name hint");
    return acctLostText;
}

#ifdef NFS_SERVER_DLL
extern "C" const recomp_dispatch_entry_t server_recomp_dispatch_table[];
extern "C" const uint32_t server_recomp_dispatch_count;
#endif
namespace {
// Every indirect call and virtual method resolves its target here, so use an
// open-addressing table (built once, read-only afterwards) instead of a binary
// search over ~28k entries with a cache miss per step.
struct DispatchHash {
    static constexpr uint32_t slots=1u<<16;
    std::unique_ptr<uint32_t[]> keys{new uint32_t[slots]()};
    std::unique_ptr<recomp_func_t[]> funcs{new recomp_func_t[slots]()};
    static uint32_t slot(uint32_t va){return (va*0x9e3779b1u)>>16;}
    void add(const recomp_dispatch_entry_t* table,uint32_t count){
        for(uint32_t i=0;i<count;++i){
            uint32_t va=table[i].address,s=slot(va);
            if(va-0x7c000000u<0x04000000u)throw GuestStop("Lifted function overlaps reserved native dispatch stubs");
            while(keys[s])s=(s+1)&(slots-1);
            keys[s]=va;funcs[s]=table[i].func;
        }
    }
    DispatchHash(){
        static_assert(slots>2*(27742+1531),"dispatch hash load factor");
        add(recomp_dispatch_table,recomp_dispatch_count);
#ifdef NFS_SERVER_DLL
        add(server_recomp_dispatch_table,server_recomp_dispatch_count);
#endif
        uint32_t used=0;for(uint32_t i=0;i<slots;++i)used+=keys[i]!=0;
        if(used>slots/2)throw GuestStop("Dispatch hash over half full: "+std::to_string(used));
    }
    recomp_func_t find(uint32_t va)const{
        if(!va)return nullptr;
        for(uint32_t s=slot(va);keys[s];s=(s+1)&(slots-1))if(keys[s]==va)return funcs[s];
        return nullptr;
    }
};
}
extern "C" recomp_func_t recomp_lookup(uint32_t va) {
    // Sound/input/D3D COM and import stubs resolve in recomp_lookup_import.
    // Avoid an always-failing hash probe on every native method call. The
    // table constructor checks that no lifted module occupies this range.
    if(va-0x7c000000u<0x04000000u)return nullptr;
    static const DispatchHash hash;
    return hash.find(va);
}
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
// Native ID3DXEffect (d3dx_bridge.inc) instead of the translated static D3DX of
// SPEED2.EXE. /sdcard/nfsu2/fx_translated switches back to the translated code
// (A/B tests): the intercepted functions keep their lifted bodies.
bool nativeEffects(){static const bool enabled=access("/sdcard/nfsu2/fx_translated",F_OK)!=0;return enabled;}
#include "d3dx_selftest.inc"
// 0x640C02 D3DXCreateEffectFromResourceA(device, module, resource, defines, include, flags, pool, effect, errors), stdcall
void createEffectFromResource(){
    uint32_t handle=locateResource(arg(1),arg(2),10,0x409);   // RT_RCDATA, as D3DX looks it up
    auto found=handle?resourceHandles.find(handle):resourceHandles.end();
    if(found==resourceHandles.end()){
        NFS_RUNTIME_LOG(ANDROID_LOG_ERROR,"NFSU2","D3DX effect resource %08x not found",arg(2));
        if(arg(7))write32(arg(7),0);if(arg(8))write32(arg(8),0);ret(0x80004005u,9);return;}
    if(fxSelftestEnabled()){uint32_t a0=arg(0),a1=arg(1),a2=arg(2),a5=arg(5);uint32_t esp=g_esp;
        fxSelftest(a0,a1,a2,a5,found->second.address,found->second.size);g_esp=esp;}
    ret(createGuestD3DXEffect(arg(0),found->second.address,found->second.size,arg(5),arg(6),arg(7),arg(8)),9);
}
// 0x640AAC D3DXCreateEffectPool(pool), stdcall
void createEffectPool(){ret(createGuestD3DXEffectPool(arg(0)),1);}
#endif
extern "C" recomp_func_t recomp_lookup_manual(uint32_t va) {
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
    if((va==0x00640C02u||va==0x00640AACu)&&nativeEffects()&&!fxSelftestBypass)return va==0x00640C02u?createEffectFromResource:createEffectPool;
#endif
    if(timerTestActive&&va==timerTestAddress)return timerTestCallback;
    if(generatedTestActive&&va==generatedTestTarget)return generatedTestCallback;
    if(va>=GuestHeaps::firstArena&&va<GuestHeaps::firstArenaEnd&&memory&&memory->readable(va,5)&&read32(va)==0x24748b56u&&*static_cast<const uint8_t*>(ptr(va+4,1))==8){
        dynamicThunkAddress=va;return dynamicThunk;
    }
    return nfs_override_lookup(va);
}
extern "C" recomp_func_t recomp_lookup_import(uint32_t va) {
    checkGuestProgress();
    if(va>=soundMethodBase+0x1000&&va<soundMethodBase+0x3000&&!(va%16)){soundToken=va;return soundDispatch;}
    if(va>=inputMethodBase+0x1000&&va<inputMethodBase+0x6000&&!(va%16)){inputToken=va;return inputDispatch;}  // kinds 1-5: DirectInput, keyboard, mouse, gamepad, FF effect
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
    if(va>=0x7e001000u&&va<0x7e010000u&&!(va%16)){d3dToken=va;return d3dDispatch;}
    if(va>=0x7d801000u&&va<0x7d803000u&&!(va%16)){d3dToken=va;return d3dDispatch;}   // native D3DX effects
#endif
    if (va<importBase || (va-importBase)%16) return nullptr;
    uint32_t index=(va-importBase)/16;
    if (index>=imports.size()) return nullptr;
    lastImport=va;
    if(++imports[index].calls<=3)
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest import %s from %08x",imports[index].name.c_str(),g_cur_func);
    return imports[index].function;
}
extern "C" void recomp_unresolved(const char* kind,uint32_t va,uint32_t from) {
    if(from==0x00725520u&&memory){
        uint32_t node=read32(0x8b446c);
        for(unsigned i=0;i<12&&node&&memory->readable(node,16);++i){
            NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Audio callback node=%08x next=%08x prev=%08x function=%08x data=%08x",node,read32(node),read32(node+4),read32(node+8),read32(node+12));
            node=read32(node);
        }
        if(memory->readable(va,24)){
            auto bytes=static_cast<const uint8_t*>(ptr(va,24));
            NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Unlifted callback bytes %08x: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",va,
                bytes[0],bytes[1],bytes[2],bytes[3],bytes[4],bytes[5],bytes[6],bytes[7],bytes[8],bytes[9],bytes[10],bytes[11],bytes[12],bytes[13],bytes[14],bytes[15]);
            if(memory->readable(va,512))for(unsigned part=0;part<8;++part){
                std::ostringstream dump;for(unsigned i=part*64;i<(part+1)*64;++i)dump<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(bytes[i]);
                NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Unlifted callback %03x: %s",part*64,dump.str().c_str());
            }
        }
    }
    throw GuestStop(std::string(kind)+" unresolved "+hex(va)+" from "+hex(from));
}
extern "C" void recomp_unimpl(uint32_t va,const char* what) {
    throw GuestStop("Instruction unsupported at "+hex(va)+": "+what);
}
extern "C" void recomp_dump_trace(const char*) {}
std::array<AndroidRenderMode,6> guestRenderModes{};
bool firstGameResolution=true;
void configureAndroidResolutionModes(bool first=true){
    guestRenderModes=androidRenderModes(displayWidth.load(),displayHeight.load(),renderWidth.load(),renderHeight.load());
    const uint32_t labels[]={0x78fa1c,0x78fa14,0x78fa08,0x78f9fc,0x78f9f0,0x78f9e4};
    const char* original[]={"640x480","800x600","1024x768","1280x960","1280x1024","1600x1200"};
    for(unsigned i=0;i<6;++i){
        uint32_t capacity=i<2?8:12;
        if(first&&std::strcmp(static_cast<const char*>(ptr(labels[i],capacity)),original[i]))throw GuestStop("Unexpected original resolution label");
        std::memset(ptr(labels[i],capacity),0,capacity);
        if(i<4)std::snprintf(static_cast<char*>(ptr(labels[i],capacity)),capacity,"%u%%",(i+1)*25);
        else std::snprintf(static_cast<char*>(ptr(labels[i],capacity)),capacity,"%ux%u",guestRenderModes[i].width,guestRenderModes[i].height);
        write32(0x800538+i*4,guestRenderModes[i].width);write32(0x800550+i*4,guestRenderModes[i].height);
    }
    if(first)write32(0x870d1c,5);
}
// A foldable folded or unfolded while the game runs: Android keeps the window and changes its size. The
// render size keeps its share of the screen's pixels and the game changes its mode itself: 0x5D2850,
// called every frame, sees [0x8709D1], asks the selector (nfs_android_resolution) and resets the device
// (0x5D1C40), as after a resolution change in its options. Without it the old frame was stretched or
// squeezed onto the new screen.
std::atomic<bool> displayResizePending{false};
std::atomic<int> renderPercent{-1};   // from the options; -1: keep the size Java gave
// The render size for a window: its share of the window (or 720 lines at the window's shape), even, at
// least 320x240 and not over the window.
bool fitRenderSize(unsigned width,unsigned height,unsigned& w,unsigned& h){
    int percent=renderPercent.load();
    if(percent<0||!width||!height)return false;
    double fw=percent?width*percent/100.0:720.0*width/height,fh=percent?height*percent/100.0:720.0;
    w=std::min(width,std::max(320u,unsigned(std::lround(fw/2))*2u));
    h=std::min(height,std::max(240u,unsigned(std::lround(fh/2))*2u));
    return true;
}
void guestDisplayResized(unsigned width,unsigned height){
    unsigned oldWidth=displayWidth.load(),oldHeight=displayHeight.load();
    if(!width||!height||(width==oldWidth&&height==oldHeight))return;
    unsigned w=renderWidth.load(),h=renderHeight.load();
    if(w&&h&&fitRenderSize(width,height,w,h)){renderWidth=w;renderHeight=h;}
    displayWidth=width;displayHeight=height;
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
    setD3D9WindowResized(width,height,w,h);
#endif
    displayResizePending=true;
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Display resized %ux%u -> %ux%u, render %ux%u",oldWidth,oldHeight,width,height,w,h);
}
// Guest thread, once per presented frame.
void applyDisplayResize(){
    if(!displayResizePending.load(std::memory_order_relaxed)||!renderWidth.load()||firstGameResolution)return;
    displayResizePending=false;
    configureAndroidResolutionModes(false);
    firstGameResolution=true;   // the selector takes slot 5 (the window's size): the game's own pick was 4, 1280x720 (test 31)
    *static_cast<uint8_t*>(ptr(0x008709D1u,1))=1;   // [0x8709D1]: resolution change pending, as from the options
}
extern "C" int nfs_android_resolution(){
    uint32_t width=renderWidth.load(),height=renderHeight.load();if(!width||!height)return 0;
    if(firstGameResolution){write32(0x870d1c,5);firstGameResolution=false;}
    uint32_t index=read32(0x870d1c);if(index>=guestRenderModes.size())throw GuestStop("Invalid Android resolution index");
    width=guestRenderModes[index].width;height=guestRenderModes[index].height;
    if(!memory->writable(arg(0),4)||!memory->writable(arg(1),4))throw GuestStop("Invalid guest resolution outputs");
    write32(arg(0),width);write32(arg(1),height);ret(0,2);nfs_widescreen_set_resolution(width,height);
    hud_targets::requestRebuild();   // the kept menu geometry was made for the old shape
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest render resolution %ux%u slot=%u via original selector",width,height,index);
    return 1;
}

std::string connectGuestRuntime(const char* executable) {
    stayOnPerformanceCores(true);  // the guest main thread
    std::unique_lock<MachineMutex> guard(machine);machineLease=&guard;
    if (memory) return "Runtime guest ya inicializado";
    State original; original.save();
    try {
        stopRequested=false;
        // Interactive Android sessions stop through lifecycle cancellation.
#ifdef __ANDROID__
        bootDeadline=std::chrono::steady_clock::time_point::max();
#else
        bootDeadline=std::chrono::steady_clock::now()+std::chrono::minutes(5);
#endif
        recomp_yield_hook=checkGuestProgressBackEdge;
        memory=std::make_unique<GuestMemory>();
        hostGameRoot=std::string(executable); hostGameRoot=hostGameRoot.substr(0,hostGameRoot.find_last_of('/'));
        g_mem_base=reinterpret_cast<ptrdiff_t>(memory->base());
        testGuestHeaps(*memory);
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest heaps passed ownership, realloc preservation, zero tail, in-place failure and reuse checks");
        heaps=std::make_unique<GuestHeaps>(*memory);
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
        configureD3D9Bridge(memory->base(),allocate,freeD3DGuest);
#endif
        loadImage(executable);
        guestImageLoaded=true;  // the UI thread may read guest data from now on
        if(guestWidescreen){
            nfs_widescreen_init(hostGameRoot.c_str());
            NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Widescreen: %d HUD offsets from scripts/NFSUnderground2.WidescreenFix.dat",nfs_widescreen_hud_entries());
        }else NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Widescreen disabled: original 4:3 geometry");
        if(renderWidth.load()&&renderHeight.load())configureAndroidResolutionModes();
        memory->commit(stackBase,stackSize); memory->commit(tib,0x1000);
        State fresh; fresh.esp=stackBase+stackSize-64; fresh.fs=tib; fresh.load();
        write32(tib,0xffffffff); write32(tib+4,stackBase+stackSize); write32(tib+8,stackBase); write32(tib+0x18,tib);
        testLiftedCopy();
        testGuestScheduling();
        testGuestInput();
        testGuestSoundCaps();
        testGuestTimers();
        testGuestFileTime();
        testGuestCriticalSections();
        testGeneratedCallbacks();
        if(renderWidth.load()&&renderHeight.load()){
            uint32_t outputs=allocate(12);write32(outputs+8,0xdeadbeef);
            callGuest(0x005bf610,{outputs,outputs+4});
            if(read32(outputs)!=renderWidth.load()||read32(outputs+4)!=renderHeight.load()||read32(outputs+8)!=0xdeadbeef)throw GuestStop("Guest resolution ABI failed");
            for(uint32_t i=0;i<6;++i){write32(0x870d1c,i);callGuest(0x005bf610,{outputs,outputs+4});
                if(read32(outputs)!=guestRenderModes[i].width||read32(outputs+4)!=guestRenderModes[i].height||read32(outputs+8)!=0xdeadbeef)throw GuestStop("Guest resolution slot/guard check failed");}
            write32(0x870d1c,5);firstGameResolution=true;
            heaps->free(GuestHeaps::process,outputs);
            NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Guest resolution outputs, guard and stdcall stack passed");
        }
        // Restore a clean CPU state before executing the real CRT entry.
        fresh.load();
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Entering actual lifted CRT entry %08x",entry);
        uint32_t result=callGuest(entry,{});
        joinGuestThreads(guard);machineLease=nullptr;shutdownGuestSound();
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
        shutdownD3D9Bridge();
#endif
        original.load();
        return "Entrada guest terminada: "+std::to_string(result);
    } catch (const std::exception& e) {
        NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Guest integration boundary: %s",e.what());
        joinGuestThreads(guard);machineLease=nullptr;shutdownGuestSound();
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
        shutdownD3D9Bridge();
#endif
        original.load();
        return std::string("Arranque guest detenido: ")+e.what();
    }
}
void requestGuestRuntimeStop() {stopRequested=true;}
void setGuestPaused(bool paused) {
    // The AAudio stream keeps pulling from looping voices while the guest is
    // paused: in the background the last mixed sound repeated until the app
    // closed. Pause the output with the guest and restart it on resume.
    bool previous=guestPaused.exchange(paused);
    if(paused)gpuTurbo.release();   // the KGSL property is device-wide and outlives the app
    std::lock_guard<std::mutex> soundLock(soundStreamMutex);
    if(previous!=paused&&soundStream){
        aaudio_result_t status=paused?AAudioStream_requestPause(soundStream):AAudioStream_requestStart(soundStream);
        if(status!=AAUDIO_OK)NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFS","Audio %s failed: %d",paused?"pause":"resume",int(status));
    }
}
// Dialogs the game opens over free roam while the driving key map stays installed: 0x4976B0 opens an
// SMS message (UI_EngageMessageDialog.fng, 0x83632C = 1) or the SMS mailbox (UI_SMS_Mailbox.fng,
// 0x83632C = 2); 0x4977C0 closes either and clears 0x83632C, while 0x497730 closes the mailbox and
// leaves it at 2. So the state is followed through hooks in those functions, not read from 0x83632C,
// which would keep the overlay in menu mode after such a close. They are answered like menus.
std::atomic<int> worldDialog{0};
extern "C" void nfs_world_dialog(int state){
    int before=worldDialog.load();
    if(state==-2){if(before!=2)return;state=0;}   // the mailbox closes: only if it is the one open
    worldDialog=state;
    if(state!=before)__android_log_print(ANDROID_LOG_INFO,"NFSU2","Free-roam dialog %d (1 SMS message, 2 SMS mailbox, 0 closed)",state);
}
bool guestWorldDialogOpen() {return worldDialog.load()!=0;}
bool guestDrivingControls() {return inputDrivingMode.load()&&!guestWorldDialogOpen();}
// The window procedure (0x5CCD60) hands WM_CHAR to 0x55DBD0, which types into the frontend text field
// object 0x83A7B0 (0x551270) only while its byte +0x210 (0x83A9C0) and dword +0x214 (0x83A9C4) are set.
bool guestTextFieldActive() {
    if(!guestImageLoaded.load())return false;
    bool active=(read32(0x0083A9C0u)&0xffu)!=0&&read32(0x0083A9C4u)!=0;static bool last=false;
    if(active!=last){last=active;__android_log_print(ANDROID_LOG_INFO,"NFSU2","Game text field %s",active?"active":"closed");}
    return active;
}
std::mutex guestNoticeMutex;std::string guestNotice;
void postGuestNotice(const std::string& text){std::lock_guard<std::mutex> lock(guestNoticeMutex);guestNotice=text;}
std::string takeGuestNotice(){std::lock_guard<std::mutex> lock(guestNoticeMutex);std::string text;text.swap(guestNotice);return text;}
void setGuestPad(const float axes[6],uint32_t buttons,int hatX,int hatY){
    std::lock_guard<std::mutex> lock(inputMutex);
    for(unsigned i=0;i<6;++i)inputPad.axis[i]=std::max(-1.f,std::min(1.f,axes[i]));
    inputPad.buttons=buttons;inputPad.hatX=hatX;inputPad.hatY=hatY;
}
void setGuestPadConnected(bool connected){
    std::lock_guard<std::mutex> lock(inputMutex);
    if(connected!=inputPadConnected)NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Gamepad %s",connected?"connected":"disconnected");
    inputPadConnected=connected;if(!connected)inputPad=InputPad{};
}
bool guestGamepadInUse(){return inputPadAcquired.load()>0;}
void guestRumble(float& strong,float& weak){ffRumbleLevels(strong,weak);}
// The player car's speed in m/s. The game's force feedback update (0x406460, run every frame while a pad
// with force feedback is acquired, which the emulated pad always is) takes the length of the car's velocity
// (car+0x70) and keeps it for the next frame at 0x827AAC + player*4, to knock the pad when the speed drops by
// more than 4 in a frame. A float in the EXE's data section: always mapped, a torn read is harmless.
float guestCarSpeed(){
    constexpr uint32_t lastSpeed=0x00827AACu;
    if(!memory||!memory->readable(lastSpeed,4))return 0;
    uint32_t v=read32(lastSpeed);float speed;std::memcpy(&speed,&v,4);
    return std::isfinite(speed)?std::fabs(speed):0.f;
}
// The player's car object (CAR). The force feedback update 0x406460 gets it as *ECX, ECX being +0x220 of
// the player's input controller (class of vtable 0x784FC8, size 0x320, constructor 0x425FC0), which also
// keeps CAR at +0x2A8 and its pad port at +0x2AC (-1: none). No global points to it, so once per race the
// committed guest memory is scanned for controllers (a few tens of ms, while the countdown runs) and the
// one on port 0 whose CAR moves at the speed the game keeps at 0x827AAC is taken. Runs on the render thread
// after a present, which holds the guest machine, so the committed map does not change meanwhile.
namespace car_state {
std::atomic<uint32_t> car{0};
std::atomic<int> gear{-1},surface{0};
std::atomic<float> rpm{0},slip{0},throttle{0},speed{-1};
float vectorLength(uint32_t va){
    float v[3];for(int i=0;i<3;++i){uint32_t w=read32(va+4*i);std::memcpy(&v[i],&w,4);}
    float l=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);return std::isfinite(l)?l:-1.f;
}
// A car object: readable, a gear 0..7 at +0x434 and idle-or-more RPM at +0x440 (both seen on the phone).
bool matches(uint32_t candidate){
    if(!candidate||!memory->readable(candidate,0x800))return false;
    uint32_t g=read32(candidate+0x434);uint32_t r=read32(candidate+0x440);float revs;std::memcpy(&revs,&r,4);
    return g<=7&&std::isfinite(revs)&&revs>=0.f&&revs<20000.f&&vectorLength(candidate+0x70)>=0;
}
float readFloat(uint32_t va){uint32_t w=read32(va);float f;std::memcpy(&f,&w,4);return std::isfinite(f)?f:0.f;}
uint32_t scan(){
    uint32_t found=0;unsigned controllers=0;
    for(auto [start,end]:memory->committed()){
        if(start<0x01000000u||end>GuestMemory::size)continue;   // the heap, not the EXE image
        auto* words=static_cast<const uint32_t*>(ptr(uint32_t(start),end-start));
        for(uint64_t i=0,n=(end-start)/4;i<n;++i){
            if(words[i]!=0x00784FC8u)continue;
            uint32_t controller=uint32_t(start+i*4);
            if(!memory->readable(controller,0x2B0))continue;
            ++controllers;
            if(read32(controller+0x2AC)!=0)continue;   // the player's pad port
            uint32_t candidate=read32(controller+0x2A8);
            if(matches(candidate)){found=candidate;break;}
        }
        if(found)break;
    }
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Car scan: %u controllers, player car %08x",controllers,found);
    return found;
}
void update(){
    static unsigned lastScan=0;
    if(!inputDrivingMode.load()){car=0;gear=-1;speed=-1;return;}
    uint32_t c=car.load();
    if(c&&!memory->readable(c,0x800))c=0;
    if(c&&!matches(c))c=0;
    if(!c){
        unsigned frame=guestPresentedFrames();
        if(lastScan&&frame-lastScan<120){gear=-1;return;}   // at most every 2 s
        lastScan=frame;c=scan();car=c;
        if(!c){gear=-1;speed=-1;return;}
    }
    // Fields found by logging them on the phone while driving (test 62): +0x440 engine RPM (800 idle to
    // about 7960 on the limiter), +0x418 throttle 0..1, +0x3EC and +0x3F0 slip of the driven wheels (to 0.85
    // in a burnout, under 0.01 when gripping), +0x394..+0x3A0 the surface under each wheel (1 tarmac, 16 a
    // rough one), the index the force feedback update 0x406460 turns into road rumble.
    gear=int(read32(c+0x434));
    speed=vectorLength(c+0x70);   // m/s, the same length 0x406460 takes
    rpm=readFloat(c+0x440);
    throttle=readFloat(c+0x418);
    slip=std::max(std::fabs(readFloat(c+0x3EC)),std::fabs(readFloat(c+0x3F0)));
    int rough=0;   // the wheel on the roughest surface, by the game's own rumble strength for it
    auto strength=[](int type){switch(type){case 8:case 9:return 80;case 10:return 90;case 11:case 16:return 100;case 15:return 40;case 17:return 140;case 13:return 60;default:return 0;}};
    for(uint32_t at=0x394;at<=0x3A0;at+=4){int type=int(read32(c+at));if(strength(type)>strength(rough))rough=type;}
    surface=rough;
}
}
// The player's gear: 0 reverse, 1 neutral, 2..7 first to sixth; -1 when not driving. CAR+0x434, written by
// the car's drivetrain at 0x5F527D and read by the dashboard's gear digit at 0x4C6A6D (which clod44's NFSU2
// Clutch, MIT, hides; that table reaches it differently, through a pointer our port lays out otherwise).
int guestCarGear(){return car_state::gear.load();}
void guestCarState(float out[6]){
    float own=car_state::speed.load();out[0]=own>=0?own:guestCarSpeed();out[1]=float(car_state::gear.load());out[2]=car_state::rpm.load();
    out[3]=car_state::throttle.load();out[4]=car_state::slip.load();out[5]=float(car_state::surface.load());
}
#ifdef NFS_DIAGNOSTICS
// Looking for nitrous in CAR: every call (0.2 s while driving) one binary record appended to
// Download/NFSU2/cardump.bin: header {magic 'CARD', ms, pad buttons, Left Alt key, speed m/s, gear, car,
// driver, holder} then CAR (0x2000 bytes), its driver (CAR+0x2C, 0x800) and the driver's holder (+8,
// 0x800), zeros where unreadable. Read offline next to the nitrous presses. Called from the Java thread:
// it reads only a heap object the render thread has found and checked, best effort.
std::atomic<uint32_t> guestDumpPadButtons{0};
void guestDumpCarObject(){
    static FILE* out=nullptr;static long written=0;static auto start=std::chrono::steady_clock::now();
    uint32_t car=car_state::car.load();
    if(!car||!memory->readable(car,0x2000)||written>60l*1024*1024)return;
    if(!out){out=std::fopen("/sdcard/Download/NFSU2/cardump.bin","wb");if(!out)return;}
    uint32_t driver=read32(car+0x2C);uint32_t holder=memory->readable(driver,0x10)?read32(driver+8):0;
    uint32_t keyAlt;{std::lock_guard<std::mutex> lock(inputMutex);keyAlt=inputKeys[0x38];}
    float speed=car_state::speed.load();uint32_t speedBits;std::memcpy(&speedBits,&speed,4);
    uint32_t header[9]={0x44524143u,uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count()),
        guestDumpPadButtons.load(),keyAlt,speedBits,uint32_t(guestCarGear()),car,driver,holder};
    std::fwrite(header,4,9,out);
    const uint32_t objects[3]={car,driver,holder},sizes[3]={0x2000,0x800,0x800};
    for(int k=0;k<3;++k){
        std::vector<uint32_t> words(sizes[k]/4,0);
        if(objects[k]&&memory->readable(objects[k],sizes[k]))for(uint32_t i=0;i<words.size();++i)words[i]=read32(objects[k]+i*4);
        std::fwrite(words.data(),4,words.size(),out);
    }
    std::fflush(out);written+=36+0x3000;
}
#endif
// The window's own size decides the render size: Java's display metrics on a foldable can be the other
// screen's (test 29: a 2520x1080 window got 1638x1476, 75% of the unfolded screen, and the frame was
// squeezed onto it).
void setGuestDisplaySize(unsigned width,unsigned height){
    if(guestImageLoaded.load()){guestDisplayResized(width,height);return;}
    displayWidth=width;displayHeight=height;
    unsigned w,h;
    if(width&&height&&renderWidth.load()&&fitRenderSize(width,height,w,h)&&(w!=renderWidth.load()||h!=renderHeight.load())){
        renderWidth=w;renderHeight=h;
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
        setD3D9RenderSize(w,h);
#endif
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Render resolution fitted to the %ux%u window: %ux%u",width,height,w,h);
    }
}
void setGuestResolution(unsigned width,unsigned height,int percent){
    std::lock_guard<MachineMutex> lock(machine);if(memory)return;
    if(width<320||height<240||width>8192||height>8192){renderWidth=renderHeight=0;return;}
    renderWidth=width;renderHeight=height;renderPercent=percent;
#if defined(__ANDROID__) || defined(NFS_D3D9_BACKEND)
    setD3D9RenderSize(width,height);
#endif
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Selected render resolution %ux%u",width,height);
}
unsigned guestPresentedFrames(){return presentedFrames.load(std::memory_order_relaxed);}
// HUD objects the touch overlay follows (found with an FEng probe on the running game). The FE manager
// *(*(0x8384C4)+8) lists loaded packages from +0xE4 and +0xF4 (next +4, name hash +0x10, objects +0x4C);
// an object has next +4, name hash +0x10 (FEHashUpper, 0x505450), type +0x18 (5 = group, children from
// +0x64), flags +0x1C (bit 0 hidden) and data +0x2C with its centre at +0x1C/+0x20 and its size at
// +0x38/+0x3C, in 640x480 units from the screen centre, relative to the group it is in. The widescreen
// fix moves HUD elements as the game draws them (the data keeps the 4:3 layout), so the centres are
// passed through the same move before they are published.
namespace hud_targets {
constexpr uint32_t MINIMAP_MASK=0x40CDC515u;   // "Minimap_Mask", 128 x 128
// The engage icon (enter the place under the marker: Engage, Enter in the driving key map) and the SMS
// envelope (read messages: ReadSMS, Tab) of the phone widget.
constexpr uint32_t ENGAGE_ICON=0xB996A84Cu, SMS_ENVELOPE=0x4B9B8F5Au;
// The big icon that pops up over the phone widget at a place the car can enter (three cars at a car lot),
// about 100 x 50 and growing as it appears: a tap on it enters too.
constexpr uint32_t ENGAGE_POPUP=0x3B1B624Au;
// The menus' left scroll arrow (26 x 26 at -268,-144 in UI_CareerCarLot.fng; the right one is 0x42AA46BD):
// a mouse press on it opens the purchase dialog instead of the previous car, so the overlay sends the left
// arrow key there.
constexpr uint32_t MENU_LEFT_ARROW=0x42AA46BCu;
struct Box{bool visible=false;float x0=0,y0=0,x1=0,y1=0;};
std::mutex mutex;Box minimap,engage,envelope,menuLeft;
// The player's transmission: a byte at 0x83AA79 + player * 0x28 (the player at 0x836364), 1 manual and 0
// automatic. The race pause menu's Transmission option writes it: TRANSMISSION_MANUAL (hash 0x5F5E3886)
// stores 1, TRANSMISSION_AUTO (0x1A2826E1) stores 0, in FUN_004fc1f0. -1 until read: the gear buttons show.
// A drag race (its HUD_Drag.fng is loaded) counts as manual whatever the setting: the shifter showed nowhere
// in a drag with the automatic chosen.
int manualGears=-1;
// Reads only committed, readable guest memory. GuestMemory::address checks the 4 GB range, not that the
// page is committed: a pointer the game has not set up yet (packages while a level loads) points into the
// reserved PROT_NONE space and a plain read faults the process (the 34a70a6 hang at loading). This runs
// on the render thread while it holds the guest machine, so the committed map does not change meanwhile.
struct Reader{
    bool ok=true;
    uint32_t u(uint32_t va){if(!ok||!memory->readable(va,4)){ok=false;return 0;}return read32(va);}
    float f(uint32_t va){uint32_t v=u(va);float x;std::memcpy(&x,&v,4);return x;}
};
struct Found{bool seen=false,visible=false;float x=0,y=0,w=0,h=0;int copy=0,copies=0;uint32_t object=0;};
void walk(Reader& r,uint32_t object,int depth,float px,float py,bool parentHidden,Found& mask,Found& icon,Found& envelope,Found& popup,Found& arrow,int& budget){
    for(int guard=0;object&&r.ok&&guard<2000&&budget-->0;++guard,object=r.u(object+4)){
        uint32_t hash=r.u(object+0x10),type=r.u(object+0x18),data=r.u(object+0x2c);
        bool hidden=parentHidden||(r.u(object+0x1c)&1u);
        float x=px+(data?r.f(data+0x1c):0),y=py+(data?r.f(data+0x20):0);
        if(!r.ok)return;
        Found* hit=hash==MINIMAP_MASK?&mask:hash==ENGAGE_ICON?&icon:hash==SMS_ENVELOPE?&envelope:hash==ENGAGE_POPUP?&popup:hash==MENU_LEFT_ARROW?&arrow:nullptr;
        // A name can be on several objects: the first shown one counts, otherwise the first one. The engage
        // pop-up (three cars) sits in a group whose hidden bit stays set while it is drawn; only its own bit
        // follows it (clear exactly while the car is in the place's circle, logged on the phone).
        bool shown=hit==&popup?!(r.u(object+0x1c)&1u):!hidden;
        if(hit&&data){++hit->copies;
            if(!hit->seen||(!hit->visible&&shown)){float w=r.f(data+0x38),h=r.f(data+0x3c);
                if(r.ok){int copies=hit->copies;*hit={true,shown,x,y,w,h,copies,copies,object};}}}
        if(type==5&&depth<8)walk(r,r.u(object+0x64),depth+1,x,y,hidden,mask,icon,envelope,popup,arrow,budget);
    }
}
// The zone a point of the HUD belongs to, as updateLayout sorts whole elements: none across the middle.
int zoneAt(float x,float y){return std::fabs(x)<80?-1:(x<0?0:1)+(y<0?0:2);}
bool drawnMove(Reader& r,uint32_t object,float& dx,float& dy);   // with updateLayout, below
Box box(const Found& f,float grow){
    Box b;if(!f.seen)return b;
    float x=f.x,y=f.y;nfs_widescreen_hud_point(&x,&y);
    // The player's HUD layout: the move the piece is drawn with (its block's zone, which the anchor's own
    // corner is not always: on the folded screen the minimap and SMS taps missed, test 26).
    {Reader r;float dx,dy;if(!drawnMove(r,f.object,dx,dy))nfs_hud_zone_delta(zoneAt(f.x,f.y),&dx,&dy);x+=dx;y+=dy;}
    b.visible=f.visible;b.x0=x-f.w/2-grow;b.y0=y-f.h/2-grow;b.x1=x+f.w/2+grow;b.y1=y+f.h/2+grow;return b;
}
#ifdef NFS_DIAGNOSTICS
// HUD layout research (moving the game's HUD on wide screens): every object of the HUD_* packages with
// its position, size and whether it passes the widescreen hooks, where the port can move it. Written a
// few times while driving.
struct Probe{unsigned hits=0;int site=-1;float x=0,y=0;};
std::unordered_map<uint32_t,Probe> probes;   // render thread only (hooks and update run there)
void probe(int site,uint32_t data,float x,float y){Probe& p=probes[data];++p.hits;p.site=site;p.x=x;p.y=y;}
void dumpObjects(Reader& r,const char* package,uint32_t object,int depth,float px,float py,int& lines){
    for(int guard=0;object&&r.ok&&guard<500&&lines<400;++guard,object=r.u(object+4)){
        uint32_t hash=r.u(object+0x10),type=r.u(object+0x18),flags=r.u(object+0x1c),data=r.u(object+0x2c);
        float lx=data?r.f(data+0x1c):0,ly=data?r.f(data+0x20):0,x=px+lx,y=py+ly;
        float s0=data?r.f(data+0x38):0,s1=data?r.f(data+0x3c):0,s2=data?r.f(data+0x40):0;
        if(!r.ok)return;
        auto found=probes.find(data);
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD dump %s d%d hash=%08x type=%u flags=%x local=(%.1f,%.1f) abs=(%.1f,%.1f) size=(%.1f,%.1f,%.1f) data=%08x hook=%d n=%u at=(%.1f,%.1f)",
            package,depth,hash,type,flags,lx,ly,x,y,s0,s1,s2,data,found!=probes.end()?found->second.site:-1,
            found!=probes.end()?found->second.hits:0u,found!=probes.end()?found->second.x:0.f,found!=probes.end()?found->second.y:0.f);
        ++lines;
        if(type==5&&depth<8)dumpObjects(r,package,r.u(object+0x64),depth+1,x,y,lines);
    }
}
void dumpHud(){
    static int calls=0;static std::map<std::string,int> dumpsPerMode;
    if(++calls%6)return;   // every 3 s, three times per set of HUD packages (free roam, drag, drift...)
    Reader r;int lines=0;
    uint32_t manager=r.u(0x008384C4u),engine=manager?r.u(manager+8):0;
    std::string modes;   // the set of HUD packages, by their name pointers
    if(engine)for(uint32_t list:{0xe4u,0xf4u})
        for(uint32_t package=r.u(engine+list),guard=0;r.ok&&package&&guard<64;package=r.u(package+4),++guard){
            uint32_t name=r.u(package+0x0c);
            if(!r.ok||!name||r.u(name)!=0x5F445548u)continue;
            modes+=std::to_string(r.u(name+4))+std::to_string(r.u(name+8))+" ";
        }
    int& dumps=dumpsPerMode[modes];
    if(dumps>=3){probes.clear();return;}
    ++dumps;
    if(engine)for(uint32_t list:{0xe4u,0xf4u})
        for(uint32_t package=r.u(engine+list),guard=0;r.ok&&package&&guard<64;package=r.u(package+4),++guard){
            uint32_t name=r.u(package+0x0c);
            if(!r.ok||!name||r.u(name)!=0x5F445548u)continue;
            char text[48]={};for(int i=0;i<47;++i){uint32_t word=r.u((name+i)&~3u);if(!r.ok)break;char c=char(word>>(8*((name+i)&3u)));if(!c)break;text[i]=c;}
            dumpObjects(r,text,r.u(package+0x4c),0,0,0,lines);
        }
    unsigned outside=0,hits=0;for(auto& [data,p]:probes){hits+=p.hits;(void)data;}
    for(auto& [data,p]:probes)if(p.hits)++outside;
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD dump %d: %d objects, %u hooked objects, %u hook calls in 3 s",dumps,lines,outside,hits);
    for(auto& [data,p]:probes)if(p.hits)NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD hook data=%08x site=%d n=%u at=(%.1f,%.1f)",data,p.site,p.hits,p.x,p.y);
    probes.clear();
}
#endif
#ifdef NFS_DIAGNOSTICS
// Looking for the start countdown (3, 2, 1, GO), which runs before the driving key map is installed:
// ten times a second, in or out of driving, the objects of the HUD_* packages whose own hidden bit or
// type-2 text changes, and the set of HUD_* packages when it changes. At most 1500 lines a session.
std::unordered_map<uint32_t,uint32_t> hudSeen;   // object -> flags
std::string hudPackagesSeen;int hudChangeLines=0;
void hudChanges(int& lines,Reader& r,uint32_t object,int depth,const char* package){
    for(int guard=0;object&&r.ok&&guard<500;++guard,object=r.u(object+4)){
        uint32_t hash=r.u(object+0x10),type=r.u(object+0x18),flags=r.u(object+0x1c)&1u;
        if(!r.ok)return;
        auto it=hudSeen.find(object);
        if(it==hudSeen.end())hudSeen[object]=flags;
        else if(it->second!=flags){it->second=flags;
            if(hudChangeLines<1500){++hudChangeLines;
                NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD change %s %08x d%d type=%u %s driving=%d",package,hash,depth,type,flags?"hidden":"shown",int(inputDrivingMode.load()));}}
        if(type==5&&depth<8)hudChanges(lines,r,r.u(object+0x64),depth+1,package);
    }
}
void hudChangesTick(){
    if(hudChangeLines>=1500)return;
    Reader r;uint32_t manager=r.u(0x008384C4u),engine=manager?r.u(manager+8):0;if(!engine)return;
    std::string packages;int lines=0;
    for(uint32_t list:{0xe4u,0xf4u})
        for(uint32_t package=r.u(engine+list),guard=0;r.ok&&package&&guard<64;package=r.u(package+4),++guard){
            uint32_t name=r.u(package+0x0c);if(!r.ok||!name)break;
            uint32_t prefix=r.u(name);if(!r.ok)break;
            char text[40]={};for(int i=0;i<39;++i){uint32_t word=r.u((name+i)&~3u);if(!r.ok)break;char c=char(word>>(8*((name+i)&3u)));if(!c)break;text[i]=c;}
            packages+=text;packages+=" ";
            // Only the race HUDs, and not while a level loads (test 68 hung loading a career with this
            // reading every package ten times a second; a guest lock order, cause not proven).
            if(prefix==0x5F445548u&&std::strncmp(text,"HUD_World_Loading",17)!=0)hudChanges(lines,r,r.u(package+0x4c),0,text);
        }
    if(packages!=hudPackagesSeen&&hudChangeLines<1500){hudPackagesSeen=packages;++hudChangeLines;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD packages now: %s driving=%d",packages.c_str(),int(inputDrivingMode.load()));}
}
#endif
// Only while driving (the driving key map is installed: no level is loading) and only packages named
// HUD_* (HUD_SingleRace.fng and the other modes' HUDs), twice a second.
void update(){
#ifdef NFS_DIAGNOSTICS
    if(inputDrivingMode.load())dumpHud();
#endif
    // Outside driving the boxes go: the last engage pop-up stayed over the dealer's left arrow and a tap
    // there sent Enter (buy) instead of the previous car.
    bool driving=inputDrivingMode.load();
    auto started=std::chrono::steady_clock::now();
    Reader r;Found mask,icon,envelope,popup,arrow;int seen=0;bool drag=false;
    uint32_t manager=r.u(0x008384C4u),engine=manager?r.u(manager+8):0;
    if(engine)for(uint32_t list:{0xe4u,0xf4u})
        for(uint32_t package=r.u(engine+list),guard=0;r.ok&&package&&guard<64;package=r.u(package+4),++guard){
            uint32_t name=r.u(package+0x0c);
            if(!r.ok||!name)break;
            uint32_t prefix=r.u(name);   // "HUD_" as a little-endian word
            if(!r.ok)break;
            // HUD_* while driving; UI_* (the menus) for the left arrow, in either key map (the car lot has
            // both).
            if(!(driving&&prefix==0x5F445548u)&&(prefix&0xFFFFFFu)!=0x5F4955u)continue;
            if(prefix==0x5F445548u&&r.u(name+4)==0x67617244u)drag=true;   // HUD_Drag.fng: drag races shift by hand
            int budget=3000;walk(r,r.u(package+0x4c),0,0,0,false,mask,icon,envelope,popup,arrow,budget);seen+=3000-budget;
        }
#ifdef NFS_DIAGNOSTICS
    {static int logged=0;if(logged<40){++logged;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD targets scan: %d objects, %lld us, %s",seen,
            (long long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count(),r.ok?"ok":"stopped at an unreadable pointer");}}
#else
    (void)started;(void)seen;
#endif
    if(!r.ok)return;   // keep the last boxes
    uint32_t player=r.u(0x00836364u),settings=player<2?r.u(0x0083AA78u+player*0x28u):0;   // the byte at +1
    if(r.ok&&player<2){std::lock_guard<std::mutex> lock(mutex);manualGears=(settings>>8&0xFFu)==1||drag;}
    if(!r.ok)return;
    Box left;   // menus are not moved by the widescreen fix
    if(arrow.seen&&arrow.visible){left.visible=true;left.x0=arrow.x-arrow.w/2-6;left.y0=arrow.y-arrow.h/2-6;left.x1=arrow.x+arrow.w/2+6;left.y1=arrow.y+arrow.h/2+6;}
    // Outside driving the HUD boxes go: the last engage pop-up stayed over the dealer's left arrow and a
    // tap there sent Enter (buy) instead of the previous car.
    if(!driving){std::lock_guard<std::mutex> lock(mutex);minimap=engage=hud_targets::envelope=Box{};menuLeft=left;return;}
    Box map=box(mask,10);   // the ring around the mask
    Box enter=box(icon,4),pop=box(popup,4);   // the engage icon, and the pop-up over it when shown
    if(pop.visible&&enter.visible){enter.x0=std::min(enter.x0,pop.x0);enter.y0=std::min(enter.y0,pop.y0);enter.x1=std::max(enter.x1,pop.x1);enter.y1=std::max(enter.y1,pop.y1);}
    else if(pop.visible)enter=pop;
    std::lock_guard<std::mutex> lock(mutex);minimap=map;engage=enter;hud_targets::envelope=box(envelope,4);menuLeft=left;
}
}
// The phone widget's SMS envelope is on screen (it shows with unread messages), for the DualSense speaker.
bool guestSmsEnvelopeShown(){std::lock_guard<std::mutex> lock(hud_targets::mutex);return hud_targets::envelope.visible;}
namespace hud_targets {
// The player's HUD layout (widescreen.c, "The player's HUD layout"): every frame, while driving, the top
// elements of the HUD_* packages are sorted into the four corner zones by the box they and their children
// are drawn in; an element across the middle (a full-width group, a centred counter) is split into its
// children, a centred leaf stays put. Hidden elements are left out until they show.
// How the HUD is drawn (SPEED2.EXE): each object keeps its drawn geometry (object+0x58) and the draw at
// 0x5370A0 reuses it until the game itself marks the object dirty; then the type's builder (0x536A50
// images, 0x536C80 texts...) makes it again through 0x51B0B0, where the HUD hook moves it. The speedometer
// dial, the cash counter and most of the HUD are built once at load and never again (tests 18-20: setting
// the dirty bit from the port did not make them built again), so the geometry itself is moved: the
// cache's list of quads (cache+0x18, a ring with the sentinel in the cache) holds four vertices per node
// at node+0x10, x and y every 0x10 bytes, in the HUD's own units (0x5C5020 turns them into clip space).
// The geometry is moved at its draw (0x51A5D0, hook at 0x51A5D6 with ecx = the cache), so pieces the
// game builds again every frame (the minimap, the pulse around a blip) move too, scaled or not (test 22:
// moved at the build hook, the pulse went off its blip). A node's first vertex tells which geometry it
// holds: the one moved here last time, or a new one from the game.
//
// Which pieces are drawn: the HUD keeps unused pieces as hidden objects and parks others off the screen.
// The draw of a cache counts at cache+0x10, so a piece is drawn when that count changed lately.
struct Drawn{uint32_t count,changed;};
std::unordered_map<uint32_t,Drawn> draws;    // by cache
uint32_t layoutFrames=0;
std::atomic<bool> censusWanted{true};        // a new layout to log (diagnostics)
void observe(int site,uint32_t data,float x,float y){
    (void)site;(void)data;
#ifdef NFS_DIAGNOSTICS
    probe(site,data,x,y);
#else
    (void)x;(void)y;
#endif
}
bool drawnNow(Reader& r,uint32_t object){
    uint32_t cache=r.u(object+0x58);
    if(!r.ok||!cache)return false;
    uint32_t count=r.u(cache+0x10);
    if(!r.ok)return false;
    auto it=draws.find(cache);
    if(it==draws.end()){draws[cache]={count,layoutFrames-1000};return false;}
    if(it->second.count!=count){it->second.count=count;it->second.changed=layoutFrames;}
    return layoutFrames-it->second.changed<=10;
}
struct Bounds{float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f;
    bool any()const{return x1>=x0;}
    void add(float a,float b,float c,float d){x0=std::min(x0,a);y0=std::min(y0,b);x1=std::max(x1,c);y1=std::max(y1,d);}
    void add(const Bounds& o){if(o.any())add(o.x0,o.y0,o.x1,o.y1);}};
bool onScreen(float x,float y){return std::fabs(y)<=250&&std::fabs(x)<=460;}
// What the first vertex of each node was left at here, and the move it carries then.
struct Moved{float x,y,dx,dy;uint32_t frame;};
std::unordered_map<uint32_t,Moved> moved;    // by node
uint32_t movedNodes=0;
void carried(uint32_t node,float x,float y,float& dx,float& dy);
bool ringOk(Reader& r,uint32_t cache);
struct DrawnBox{Bounds b,soft;uint32_t frame;};
std::unordered_map<uint32_t,DrawnBox> drawnBoxes;   // by cache: its box at its last draw
// Where a kept geometry is drawn, without the move (dx,dy) it carries, in the units of the anchors
// (centred: x runs from 0 to 2/[0x79AC10]; y is centred on 240 at any height, because on screens
// narrower than 4:3 the Vert+ offset after 0x79AC14 keeps 240 in the middle, test 25 unfolded).
// Read at its draw, right after it got its move, so the move it carries is known (test 23: read between
// frames, a text the game had made again counted its move twice).
bool geometryBounds(Reader& r,uint32_t cache,Bounds& b,Bounds& soft,float dx,float dy){
    if(!cache)return false;
    float sx=r.f(0x0079AC10u);
    if(!r.ok||!(sx>0)||!ringOk(r,cache))return false;
    float cx=1/sx,cy=240;
    uint32_t ring=cache+0x18;
    for(uint32_t node=r.u(ring),guard=0;node&&node!=ring&&r.ok&&guard<256;node=r.u(node),++guard){
        uint32_t q=node+0x10;
        // A quad whose four colours (quad+0x60, one per vertex, alpha in the last byte: 0x5C5020) are
        // all clear shows nothing: the gauges the player has not picked in the game's HUD tuning.
        uint32_t alpha=0;for(uint32_t k=0;k<4;++k)alpha|=r.u(q+0x60+k*4)>>24;
        if(!alpha)continue;
        Bounds quad;
        for(uint32_t k=0;k<4;++k){float vx=r.f(q+k*0x10)-dx-cx,vy=r.f(q+k*0x10+4)-dy-cy;
            if(r.ok&&std::fabs(vx)<2000&&std::fabs(vy)<2000)quad.add(vx,vy,vx,vy);}
        // A texture page drawn whole (256x256 behind the speedometer, test 24) is mostly clear in its
        // texture: no HUD piece in a corner is that big, so it does not size the zone. On the unfolded
        // Fold (Vert+) the same page is drawn 292x241 and passed the old "either side under 250" test,
        // so the speedometer's zone took its whole square (test 40): a quad big both ways is the page.
        bool page=quad.any()&&quad.x1-quad.x0>=220&&quad.y1-quad.y0>=220;
#ifdef NFS_DIAGNOSTICS
        if(page){static int pages=0;if(pages<8){++pages;NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD page left out of its zone: cache=%08x box=%.0f,%.0f-%.0f,%.0f",cache,quad.x0,quad.y0,quad.x1,quad.y1);}}
#endif
        // A strip of a page (256 wide, test 42 unfolded: the speedometer's two arcs, 256x128, clear on
        // their right third) only tells how high its piece reaches: see sortZones.
        float w=quad.x1-quad.x0,h=quad.y1-quad.y0;
        bool strip=!page&&quad.any()&&std::max(w,h)>=250&&std::min(w,h)>=100;
        if(strip)soft.add(quad);
        else if(quad.any()&&!page)b.add(quad);
    }
    return r.ok;   // kept geometry read, even when nothing of it shows
}
// What an object and its children show on the screen: drawn pieces inside the 640x480 area (wider
// screens included). An image's size is its width and height; a text's is a scale, so it counts as a
// 40x16 box around its anchor (game.log HUD dump, test 17).
Bounds subtree(Reader& r,uint32_t object,float px,float py,int depth,int& budget,Bounds& soft){
    Bounds b;
    if(budget--<=0)return b;
    uint32_t type=r.u(object+0x18),data=r.u(object+0x2c);
    float x=px+(data?r.f(data+0x1c):0),y=py+(data?r.f(data+0x20):0);
    bool drawnHere=data&&onScreen(x,y)&&(type==1||type==2)&&drawnNow(r,object);
    if(drawnHere){auto g=drawnBoxes.find(r.u(object+0x58));if(g!=drawnBoxes.end()){b.add(g->second.b);soft.add(g->second.soft);}
        else if(type==1){float w=r.f(data+0x38),h=r.f(data+0x3c);if(r.ok&&w>0&&h>0&&w<600&&h<600)b.add(x-w/2,y-h/2,x+w/2,y+h/2);}
        else b.add(x-20,y-8,x+20,y+8);}
    if(type==5&&depth<8)for(uint32_t child=r.u(object+0x64),guard=0;child&&r.ok&&guard<500;child=r.u(child+4),++guard)
        b.add(subtree(r,child,x,y,depth+1,budget,soft));
    return b;
}
// The pieces the player moves: the top elements of the HUD_* packages, a group whole unless its drawn
// pieces spread wider than a corner (then its children). A unit with nothing drawn now is placed by its
// anchor, so a piece that shows up later is already in its corner.
struct Unit{uint32_t object,data;Bounds b;float x,y;Bounds soft;};
void collectUnits(Reader& r,uint32_t first,float px,float py,int depth,int& budget,std::vector<Unit>& units){
    for(uint32_t object=first,guard=0;object&&r.ok&&guard<500&&budget>0;object=r.u(object+4),++guard){
        uint32_t type=r.u(object+0x18),data=r.u(object+0x2c);
        float x=px+(data?r.f(data+0x1c):0),y=py+(data?r.f(data+0x20):0);
        Bounds soft;Bounds b=subtree(r,object,px,py,depth,budget,soft);
        if(!r.ok)return;
        bool group=type==5&&depth<8;
        if(group&&(b.any()?(b.x1-b.x0>300||b.y1-b.y0>220):!onScreen(x,y)))collectUnits(r,r.u(object+0x64),x,y,depth+1,budget,units);
        else if(data&&(b.any()||onScreen(x,y)))units.push_back({object,data,b,x,y,soft});
    }
}
// The speedometer, the minimap with its compass, the cash counter: each is many separate objects (game.log
// HUD dump, test 18: the dial, the needle and a group of seven pieces of the speedometer are siblings).
// Units whose drawn boxes touch are glued into one block and the block goes to the corner of its centre,
// so no piece of it stays behind; a block across the middle stays put. A chain spreading over more than
// a corner (pieces touching across the screen) is not glued.
std::unordered_map<uint32_t,int> placed;     // unit object -> zone
std::unordered_map<uint32_t,Bounds> placedBox;   // unit object -> its drawn box (diagnostics)
void sortZones(std::vector<Unit>& units,Bounds zones[4]){
    size_t n=units.size();std::vector<size_t> root(n);
    for(size_t i=0;i<n;++i)root[i]=i;
    auto find=[&](size_t i){while(root[i]!=i)i=root[i]=root[root[i]];return i;};
    const float gap=6;
    for(size_t i=0;i<n;++i)if(units[i].b.any())for(size_t j=i+1;j<n;++j)if(units[j].b.any()){
        const Bounds &p=units[i].b,&q=units[j].b;
        if(p.x0-gap<=q.x1&&q.x0-gap<=p.x1&&p.y0-gap<=q.y1&&q.y0-gap<=p.y1)root[find(i)]=find(j);
    }
    std::vector<Bounds> blocks(n);Bounds softs[4];
    for(size_t i=0;i<n;++i)blocks[find(i)].add(units[i].b);
    for(size_t i=0;i<n;++i){
        const Unit& u=units[i];
        Bounds block=blocks[find(i)];
        if(block.any()&&(block.x1-block.x0>360||block.y1-block.y0>260))block=u.b;   // not glued
        if(!block.any())block=u.soft;
        float cx=block.any()?(block.x0+block.x1)/2:u.x,cy=block.any()?(block.y0+block.y1)/2:u.y;
        if(std::fabs(cx)<80)continue;
        int zone=(cx<0?0:1)+(cy<0?0:2);
        placed[u.object]=zone;placedBox[u.object]=u.b;
        zones[zone].add(u.b);softs[zone].add(u.soft);
    }
    // Strips of a page reach only as far sideways as the zone's solid pieces; they can raise or lower it.
    for(int z=0;z<4;++z){const Bounds& t=softs[z];if(!t.any())continue;
        if(!zones[z].any()){zones[z]=t;continue;}
        if(t.x1<zones[z].x0||t.x0>zones[z].x1)continue;
        zones[z].y0=std::min(zones[z].y0,t.y0);zones[z].y1=std::max(zones[z].y1,t.y1);}
}
void writeFloat(uint32_t va,float v){uint32_t u;std::memcpy(&u,&v,4);write32(va,u);}
// The ring of quads of a kept geometry, when it closes (the cache may be half made or freed).
bool ringOk(Reader& r,uint32_t cache){
    uint32_t ring=cache+0x18,node=r.u(ring),guard=0;
    while(node&&node!=ring&&r.ok&&guard<256){node=r.u(node);++guard;}
    return r.ok&&node==ring;
}
// The move the geometry of a node carries now: the one given here, unless the game made it again.
void carried(uint32_t node,float x,float y,float& dx,float& dy){
    auto m=moved.find(node);
    if(m!=moved.end()&&m->second.x==x&&m->second.y==y){dx=m->second.dx;dy=m->second.dy;}else dx=dy=0;
}
void moveGeometry(Reader& r,uint32_t cache,float dx,float dy){
    if(!ringOk(r,cache))return;
    uint32_t ring=cache+0x18;
    for(uint32_t node=r.u(ring),guard=0;node&&node!=ring&&r.ok&&guard<256;node=r.u(node),++guard){
        uint32_t q=node+0x10;
        float x=r.f(q),y=r.f(q+4);
        if(!r.ok)return;
        float hx,hy;carried(node,x,y,hx,hy);
        float mx=dx-hx,my=dy-hy;
        if(mx!=0||my!=0){
            for(uint32_t k=0;k<4;++k){uint32_t v=q+k*0x10;
                float vx=r.f(v),vy=r.f(v+4);if(!r.ok)return;
                writeFloat(v,vx+mx);writeFloat(v+4,vy+my);}
            ++movedNodes;
        }
        moved[node]={x+mx,y+my,dx,dy,layoutFrames};
    }
}
// The move of every kept geometry of the HUD packages, for its draw: the zone's move of the unit it
// belongs to, none outside the units (so a piece that left a unit goes back where the game put it).
struct Target{float dx,dy;};
std::unordered_map<uint32_t,Target> targets;   // by cache
bool drawnMove(Reader& r,uint32_t object,float& dx,float& dy){
    uint32_t cache=object?r.u(object+0x58):0;
    auto t=r.ok&&cache?targets.find(cache):targets.end();
    if(t==targets.end())return false;
    dx=t->second.dx;dy=t->second.dy;return true;
}
void drawGeometry(uint32_t cache){
    auto t=targets.find(cache);
    if(t==targets.end())return;
    Reader r;moveGeometry(r,cache,t->second.dx,t->second.dy);
    Bounds b,soft;if(geometryBounds(r,cache,b,soft,t->second.dx,t->second.dy))drawnBoxes[cache]={b,soft,layoutFrames};
}
void moveAll(Reader& r,uint32_t first,int zone,int depth,int& budget){
    for(uint32_t object=first,guard=0;object&&r.ok&&guard<500&&budget>0;object=r.u(object+4),++guard,--budget){
        auto p=placed.find(object);
        int z=p!=placed.end()?p->second:zone;
        uint32_t type=r.u(object+0x18),cache=r.u(object+0x58);
        if(!r.ok)return;
        float dx=0,dy=0;if(z>=0)nfs_hud_zone_delta(z,&dx,&dy);
        if(type!=5&&cache)targets[cache]={dx,dy};
        if(type==5&&depth<8)moveAll(r,r.u(object+0x64),z,depth+1,budget);
    }
}
std::mutex layoutMutex;Bounds layoutZones[4];std::string layoutMode;
std::string lastKey;
// After a change of the screen's shape (a fold or an unfold) the FE scale is new, but every object keeps
// the geometry it was built with (0x5370A0, see markRebuild): the menu stayed laid out for the other
// screen until another screen was opened (tests 33-38). For a few frames every object of every loaded
// package is made to build its geometry again (test 39: UI_Main at x=205 folded, -35 unfolded, at once).
std::atomic<int> rebuildFrames{0};
void requestRebuild(){rebuildFrames=3;}
void markRebuild(Reader& r,uint32_t first,int depth,int& budget){
    for(uint32_t object=first,guard=0;object&&r.ok&&guard<1000&&budget-->0;object=r.u(object+4),++guard){
        uint32_t flags=r.u(object+0x1c);if(!r.ok)return;
        if(!(flags&0x02000000u))write32(object+0x1c,flags|0x02000000u);
        // 0x5370A0 draws the kept geometry while its cache is valid (cache+0x0C bit 1) and the object has
        // no rebuild bit; the bit alone did not do it (test 38: UI_Main kept x=-35 on the folded screen
        // until another screen was opened), so the cache is made invalid too.
        if(uint32_t cache=r.u(object+0x58);cache){uint32_t state=r.u(cache+0x0c);if(r.ok&&(state&2u))write32(cache+0x0c,state&~2u);}
        if(r.u(object+0x18)==5&&depth<12)markRebuild(r,r.u(object+0x64),depth+1,budget);
    }
}
void rebuildFrontend(){
    Reader r;int budget=40000;
    uint32_t manager=r.u(0x008384C4u),engine=manager?r.u(manager+8):0;
    if(engine)for(uint32_t list:{0xe4u,0xf4u})
        for(uint32_t package=r.u(engine+list),guard=0;r.ok&&package&&guard<64;package=r.u(package+4),++guard)
            markRebuild(r,r.u(package+0x4c),0,budget);
}
void updateLayout(){
    if(rebuildFrames.load()>0){rebuildFrontend();--rebuildFrames;}
    nfs_hud_probe=observe;
    nfs_hud_draw=drawGeometry;
    ++layoutFrames;
    Bounds zones[4];std::string mode;
    placed.clear();placedBox.clear();
    std::vector<uint32_t> packages;
    if(inputDrivingMode.load()){
        Reader r;int budget=4000;
        uint32_t manager=r.u(0x008384C4u),engine=manager?r.u(manager+8):0;
        if(engine)for(uint32_t list:{0xe4u,0xf4u})
            for(uint32_t package=r.u(engine+list),guard=0;r.ok&&package&&guard<64;package=r.u(package+4),++guard){
                uint32_t name=r.u(package+0x0c);
                if(!r.ok||!name||r.u(name)!=0x5F445548u)continue;   // "HUD_"
                if(mode.empty())for(uint32_t i=0;i<40;++i){uint32_t word=r.u((name+i)&~3u);if(!r.ok)break;
                    char c=char(word>>(8*((name+i)&3u)));if(!c||c=='.')break;mode+=c;}
                packages.push_back(package);
            }
        std::string key=mode;for(uint32_t package:packages)key+=" "+std::to_string(package);
        if(key!=lastKey){lastKey=key;censusWanted=true;}
        std::vector<Unit> units;
        for(uint32_t package:packages)collectUnits(r,r.u(package+0x4c),0,0,0,budget,units);
        if(r.ok){
            sortZones(units,zones);
            int moveBudget=6000;
            targets.clear();for(uint32_t package:packages)moveAll(r,r.u(package+0x4c),-1,0,moveBudget);
        }else mode.clear();
    }else{lastKey.clear();targets.clear();}
    // Forget nodes and caches not seen for a while (freed with their package).
    if(layoutFrames%600==0){
        for(auto it=moved.begin();it!=moved.end();)it=layoutFrames-it->second.frame>600?moved.erase(it):std::next(it);
        if(draws.size()>4096)draws.clear();
        for(auto it=drawnBoxes.begin();it!=drawnBoxes.end();)it=layoutFrames-it->second.frame>600?drawnBoxes.erase(it):std::next(it);
    }
#ifdef NFS_DIAGNOSTICS
    {static int logged=0;static uint32_t next=0;
     bool now=censusWanted.exchange(false)||int32_t(layoutFrames-next)>=0;
     if(now&&!mode.empty()&&logged<60){++logged;next=layoutFrames+300;
        size_t drawnCount=0;for(auto& [c,d]:draws)if(layoutFrames-d.changed<=10)++drawnCount;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD layout %s: %zu drawn, %zu placed, %u nodes moved so far, %zu nodes kept; scale %.5f,%.5f; zones %.0f,%.0f-%.0f,%.0f | %.0f,%.0f-%.0f,%.0f | %.0f,%.0f-%.0f,%.0f | %.0f,%.0f-%.0f,%.0f",
            mode.c_str(),drawnCount,placed.size(),movedNodes,moved.size(),Reader{}.f(0x0079AC10u),Reader{}.f(0x0079AC14u),
            zones[0].x0,zones[0].y0,zones[0].x1,zones[0].y1,zones[1].x0,zones[1].y0,zones[1].x1,zones[1].y1,
            zones[2].x0,zones[2].y0,zones[2].x1,zones[2].y1,zones[3].x0,zones[3].y0,zones[3].x1,zones[3].y1);
        static int unitLogs=0;
        if(drawnCount>0&&unitLogs<3&&++unitLogs)for(auto& [object,zone]:placed){Reader r;uint32_t data=r.u(object+0x2c),cache=r.u(object+0x58);
            float dx,dy;nfs_hud_zone_delta(zone,&dx,&dy);
            uint32_t node=cache?r.u(cache+0x18):0;float vx=node&&node!=cache+0x18?r.f(node+0x10):0,vy=node&&node!=cache+0x18?r.f(node+0x14):0;
            Bounds g;{auto d=placedBox.find(object);if(d!=placedBox.end())g=d->second;}(void)data;
            if(!g.any())continue;
            NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","HUD placed object=%08x hash=%08x type=%u zone=%d move=(%.0f,%.0f) cache=%08x v0=(%.1f,%.1f) box=%.0f,%.0f-%.0f,%.0f",
                object,r.u(object+0x10),r.u(object+0x18),zone,dx,dy,cache,vx,vy,g.x0,g.y0,g.x1,g.y1);}
    }}
#endif
    std::lock_guard<std::mutex> lock(layoutMutex);
    for(int i=0;i<4;++i)layoutZones[i]=zones[i];
    layoutMode=mode;
}
}
void guestHudLayout(float out[16],std::string& mode){
    std::lock_guard<std::mutex> lock(hud_targets::layoutMutex);
    for(int i=0;i<4;++i){const auto& b=hud_targets::layoutZones[i];float dx,dy;nfs_hud_zone_delta(i,&dx,&dy);
        float* o=out+i*4;
        if(!b.any()){o[0]=o[1]=o[2]=o[3]=std::nanf("");continue;}
        o[0]=b.x0+dx;o[1]=b.y0+dy;o[2]=b.x1+dx;o[3]=b.y1+dy;}
    mode=hud_targets::layoutMode;
}
void setGuestHudOffsets(const float dxdy[8]){nfs_hud_set_zone_offsets(dxdy);hud_targets::censusWanted=true;}
void guestHudTargets(float out[21]){
    std::lock_guard<std::mutex> lock(hud_targets::mutex);
    const hud_targets::Box* boxes[4]={&hud_targets::minimap,&hud_targets::engage,&hud_targets::envelope,&hud_targets::menuLeft};
    for(int i=0;i<4;++i){out[i*5]=boxes[i]->visible?1.f:0.f;out[i*5+1]=boxes[i]->x0;out[i*5+2]=boxes[i]->y0;out[i*5+3]=boxes[i]->x1;out[i*5+4]=boxes[i]->y1;}
    out[20]=float(hud_targets::manualGears);
}
unsigned guestFrameIntervals(uint32_t* out,unsigned capacity){
    uint32_t next=frameIntervalNext.load(std::memory_order_relaxed);
    unsigned count=std::min<unsigned>({capacity,unsigned(frameIntervals.size()),next});
    for(unsigned i=0;i<count;++i)out[i]=frameIntervals[(next-count+i)%frameIntervals.size()].load(std::memory_order_relaxed);
    return count;
}
void setGuestGpuTurbo(bool automatic){gpuTurbo.enabled=automatic;}
void setGuestFrameLimit(unsigned framesPerSecond){
    frameLimit=(framesPerSecond>=30&&framesPerSecond<=240)?framesPerSecond:0;
    // The game paces itself to 1/60 s; let it run at the cap (uncapped: the 120 Hz display).
    nfs_widescreen_set_frame_rate(frameLimit.load()?frameLimit.load():120);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Android frame limit %u FPS (0 means uncapped)",frameLimit.load());
}
void setGuestKey(unsigned scan,bool down){if(scan>=256)return;std::lock_guard<std::mutex> lock(inputMutex);if(bool(inputKeys[scan])==down)return;inputKeys[scan]=down?0x80:0;recordInputKey(scan,down);enqueueGuestKey(scan,down);}
void clearGuestInput(){std::lock_guard<std::mutex> lock(inputMutex);for(unsigned scan=0;scan<256;++scan)if(inputKeys[scan]){recordInputKey(scan,false);enqueueGuestKey(scan,false);}inputKeys.fill(0);inputMouseButtons.fill(0);inputMouseX=inputMouseY=inputMouseZ=0;}
// The frontend polls the cursor once per frame (0x5BF750) and only presses the element the
// cursor already hovers: a press that arrives in the same frame as the jump to a new spot is
// lost (a still finger never registers, a moving one does). So a touch first moves the
// cursor and presses it two presented frames later; a release waits for the press.
struct DeferredPointer{bool press=false,release=false;uint32_t frame=0;};
DeferredPointer deferredPointer;uint32_t pointerFrames=0;
void advanceDeferredPointer(){
    std::lock_guard<std::mutex> lock(inputMutex);++pointerFrames;
    auto& state=deferredPointer;
    if(state.press&&int32_t(pointerFrames-state.frame)>=0){
        state.press=false;inputMouseButtons[0]=0x80;enqueueGuestPointer(0);state.frame=pointerFrames+2;
    }else if(!state.press&&state.release&&int32_t(pointerFrames-state.frame)>=0){
        state.release=false;inputMouseButtons[0]=0;enqueueGuestPointer(2);
    }
}
void setGuestPointer(float x,float y,int phase){
    guestPointerX=std::clamp(x,0.f,1.f);guestPointerY=std::clamp(y,0.f,1.f);
    std::lock_guard<std::mutex> lock(inputMutex);auto& state=deferredPointer;
    if(phase==0){state.press=true;state.release=false;state.frame=pointerFrames+2;inputMouseButtons[0]=0;enqueueGuestPointer(1);return;}
    if(phase==2&&(state.press||state.release||int32_t(pointerFrames-state.frame)<0)){state.release=true;return;}
    if(phase==2)inputMouseButtons[0]=0;
    enqueueGuestPointer(phase);
}
void typeGuestText(const std::vector<uint32_t>& characters){enqueueGuestText(characters);}
void setGuestOnlineServer(const std::string& host){std::lock_guard<MachineMutex> lock(machine);if(!memory&&!host.empty())onlineServer=host;}
void setGuestWidescreen(bool enabled){std::lock_guard<MachineMutex> lock(machine);if(!memory)guestWidescreen=enabled;}
void setGuestLanguage(const char* language){
    std::lock_guard<MachineMutex> lock(machine);if(memory)return;
    for(const char* known:{"Spanish","English UK","French","German","Italian","Dutch","Swedish","Danish","Japanese","Korean","Chinese (Traditional)","Thai"})
        if(language&&std::strcmp(known,language)==0){guestLanguage=known;NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Selected guest language: %s",known);return;}
    guestLanguage="Spanish";
}
