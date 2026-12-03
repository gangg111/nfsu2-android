// Markers for a Perfetto system trace (Android's "System tracing" in the developer options, with
// "Trace debuggable applications" on): which guest thread holds the guest machine, who waits for it,
// the pacer's wait, Present and the D3DX effect calls, next to the kernel's scheduling, CPU clocks
// and the DXVK and frame-generator threads. game.log could only sum the waits: in test 10 the render
// thread waited 21-27 ms in a frame while the other guest threads held the machine 5 ms.
// Without a trace being recorded each marker costs one ATrace_isEnabled() check.
#pragma once
#include <android/trace.h>

// Diagnostic builds only (-PnfsDiagnostics=ON); elsewhere on() is false and the markers compile away.
namespace guest_trace {
#ifdef NFS_DIAGNOSTICS
inline bool on(){return ATrace_isEnabled();}
struct Scope {
    bool open;
    explicit Scope(const char* name):open(ATrace_isEnabled()){if(open)ATrace_beginSection(name);}
    ~Scope(){if(open)ATrace_endSection();}
    Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;
};
#else
constexpr bool on(){return false;}
struct Scope {explicit Scope(const char*){}};
#endif
}
