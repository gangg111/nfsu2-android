/*
 * d3dx_native: compatibility layer that lets Wine's d3dx9 effect code
 * (effect.c, preshader.c, shader_ctab.c) build as a plain native C library
 * on top of the DXVK-native Windows headers (windows_base.h, d3d9.h).
 *
 * Wine's own windows.h/objbase.h are NOT used (they need IDL-generated files).
 *
 * The code built with this header is derived from Wine and is distributed
 * under the GNU Lesser General Public License version 2.1 or later.
 */

#ifndef D3DX_NATIVE_WINE_COMPAT_H
#define D3DX_NATIVE_WINE_COMPAT_H

#ifdef __cplusplus
#error "d3dx_native is C code: the Wine COM headers are used in their C (lpVtbl) form"
#endif

#ifndef D3DX_NATIVE
#define D3DX_NATIVE 1
#endif

#ifndef D3DX_SDK_VERSION
#define D3DX_SDK_VERSION 26
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <limits.h>
#include <math.h>
#include <ctype.h>
#include <strings.h>
#include <malloc.h>

#include "windows_base.h" /* DXVK-native */

/* DXVK-native defines THIS/THIS_ as empty because its C++ path does not need
 * them. In C the vtable function pointers must take the object pointer as the
 * first argument (exactly what the Itanium C++ ABI passes in x0 as 'this'),
 * so redefine them the way Wine/MinGW do for C. Every interface header sets
 * '#define INTERFACE <name>' before DECLARE_INTERFACE. */
#undef THIS_
#undef THIS
#define THIS_ INTERFACE *This,
#define THIS  INTERFACE *This

/* Calling conventions: all empty on arm64. */
#ifndef WINAPI
#define WINAPI
#endif
#ifndef CDECL
#define CDECL
#endif
#ifndef __stdcall
#define __stdcall
#endif
#ifndef __cdecl
#define __cdecl
#endif
#ifndef DECLSPEC_HIDDEN
#define DECLSPEC_HIDDEN
#endif
#ifndef DECLSPEC_HOTPATCH
#define DECLSPEC_HOTPATCH
#endif
#ifndef DECLSPEC_EXPORT
#define DECLSPEC_EXPORT __attribute__((visibility("default")))
#endif
#ifndef __WINE_ALLOC_SIZE
#define __WINE_ALLOC_SIZE(...)
#endif
#ifndef __WINE_DEALLOC
#define __WINE_DEALLOC(...)
#endif
#ifndef __WINE_MALLOC
#define __WINE_MALLOC
#endif

/* Base types missing from windows_base.h. */
typedef char CHAR;
typedef unsigned char UCHAR;
typedef BYTE BOOLEAN;
typedef double DOUBLE;
typedef int64_t LONG64;
typedef uint64_t ULONG64;
typedef int64_t INT64;
typedef uint64_t DWORD64;
typedef intptr_t INT_PTR;
typedef uintptr_t UINT_PTR;
typedef intptr_t LONG_PTR;
typedef uintptr_t ULONG_PTR;
typedef uintptr_t DWORD_PTR;
typedef wchar_t *LPWSTR;
typedef DWORD *LPDWORD;
typedef DWORD *PDWORD;
typedef BYTE *LPBYTE;
typedef HANDLE HRSRC;
typedef HANDLE HGLOBAL;
typedef HANDLE HINSTANCE;
typedef HANDLE HFONT;
typedef DWORD LCID;

typedef struct d3dx_native_critical_section
{
    void *opaque;
} CRITICAL_SECTION;

typedef struct d3dx_native_init_once
{
    void *opaque;
} INIT_ONCE;

/* COM declaration helpers missing from DXVK-native (objbase.h). */
#ifndef DECLARE_INTERFACE_IID_
#define DECLARE_INTERFACE_IID_(x, y, iid) DECLARE_INTERFACE(x)
#endif
#ifndef DECLARE_INTERFACE_IID
#define DECLARE_INTERFACE_IID(x, iid) DECLARE_INTERFACE(x)
#endif
#ifndef STDAPI
#define STDAPI HRESULT WINAPI
#endif
#ifndef STDAPI_
#define STDAPI_(type) type WINAPI
#endif
#ifndef STDMETHODIMP
#define STDMETHODIMP HRESULT STDMETHODCALLTYPE
#endif
#ifndef STDMETHODIMP_
#define STDMETHODIMP_(type) type STDMETHODCALLTYPE
#endif

/* Winelib A/W selection: no UNICODE build, so the generic name is the A one. */
#ifndef DECL_WINELIB_TYPE_AW
#define DECL_WINELIB_TYPE_AW(type) typedef type##A type;
#endif
#ifndef WINELIB_NAME_AW
#define WINELIB_NAME_AW(func) func##A
#endif

typedef GUID *LPGUID;
typedef const GUID *LPCGUID;
typedef struct IStream IStream; /* only named through pointers (d3dx9mesh.h) */

/* wingdi.h bits named by d3dx9core.h / d3dx9shape.h (used through pointers only). */
#ifndef LF_FACESIZE
#define LF_FACESIZE 32
#endif
typedef struct tagTEXTMETRICA TEXTMETRICA;
typedef struct tagTEXTMETRICW TEXTMETRICW;
typedef struct _GLYPHMETRICSFLOAT GLYPHMETRICSFLOAT, *LPGLYPHMETRICSFLOAT;

#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#ifndef CP_ACP
#define CP_ACP 0
#endif

/* HRESULTs used by Wine code and not provided by windows_base.h. */
#ifndef E_UNEXPECTED
#define E_UNEXPECTED ((HRESULT)0x8000FFFF)
#endif
#ifndef E_ABORT
#define E_ABORT ((HRESULT)0x80004004)
#endif
#ifndef FACILITY_WIN32
#define FACILITY_WIN32 7
#endif
#ifndef SEVERITY_ERROR
#define SEVERITY_ERROR 1
#endif

/* Helpers from winnt.h / windef.h / guiddef.h. */
#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) \
    ((type *)((char *)(address) - offsetof(type, field)))
#endif
#ifndef FIELD_OFFSET
#define FIELD_OFFSET(type, field) ((LONG)offsetof(type, field))
#endif
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif

#define IsEqualGUID(a, b) (!memcmp((a), (b), sizeof(GUID)))
#define IsEqualIID(a, b) IsEqualGUID(a, b)
#define InlineIsEqualGUID(a, b) IsEqualGUID(a, b)

/* Interlocked*: Wine uses them on LONG reference counters. */
static inline LONG InterlockedIncrement(LONG volatile *dest)
{
    return __atomic_add_fetch(dest, 1, __ATOMIC_SEQ_CST);
}

static inline LONG InterlockedDecrement(LONG volatile *dest)
{
    return __atomic_sub_fetch(dest, 1, __ATOMIC_SEQ_CST);
}

static inline LONG InterlockedExchangeAdd(LONG volatile *dest, LONG incr)
{
    return __atomic_fetch_add(dest, incr, __ATOMIC_SEQ_CST);
}

static inline LONG InterlockedCompareExchange(LONG volatile *dest, LONG xchg, LONG compare)
{
    __atomic_compare_exchange_n(dest, &compare, xchg, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return compare;
}

static inline BOOLEAN BitScanReverse(DWORD *index, DWORD mask)
{
    if (!mask)
        return 0;
    *index = 31 - __builtin_clz(mask);
    return 1;
}

static inline BOOLEAN BitScanForward(DWORD *index, DWORD mask)
{
    if (!mask)
        return 0;
    *index = __builtin_ctz(mask);
    return 1;
}

/* Heap / CRT mapping (current Wine already uses malloc/free directly). */
#define GetProcessHeap() ((HANDLE)0)
#define HEAP_ZERO_MEMORY 0x00000008
static inline void *HeapAlloc(HANDLE heap, DWORD flags, SIZE_T size)
{
    (void)heap;
    return (flags & HEAP_ZERO_MEMORY) ? calloc(1, size) : malloc(size);
}
static inline void *HeapReAlloc(HANDLE heap, DWORD flags, void *ptr, SIZE_T size)
{
    (void)heap; (void)flags;
    return realloc(ptr, size);
}
static inline BOOL HeapFree(HANDLE heap, DWORD flags, void *ptr)
{
    (void)heap; (void)flags;
    free(ptr);
    return TRUE;
}
/* msvcrt _recalloc(): realloc that zero-fills the grown part. MSVCRT knows the
 * exact old size (_msize); bionic only knows the usable size. To get exact
 * semantics, every calloc() in this library zero-fills the whole usable block
 * (d3dx_native_calloc), and _recalloc() allocates a fresh zeroed block and
 * copies the old usable block (whose slack is therefore known to be zero). */
static inline void *d3dx_native_calloc(size_t count, size_t size)
{
    void *ptr;

    if (size && count > SIZE_MAX / size)
        return NULL;
    if ((ptr = (calloc)(count, size)))
    {
        /* The block is larger than asked for; at -O2 FORTIFY knows the asked size from calloc's
         * alloc_size and aborts the memset of the usable size ("prevented 48-byte write into
         * 40-byte buffer"), so the pointer is hidden from the compiler first. */
        __asm__("" : "+r"(ptr));
        memset(ptr, 0, malloc_usable_size(ptr));
    }
    return ptr;
}
#define calloc(count, size) d3dx_native_calloc((count), (size))

static inline void *_recalloc(void *ptr, size_t count, size_t size)
{
    size_t new_size, old_size;
    void *new_ptr;

    if (size && count > SIZE_MAX / size)
        return NULL;
    new_size = count * size;
    if (!new_size)
    {
        free(ptr);
        return NULL;
    }
    if (!(new_ptr = d3dx_native_calloc(1, new_size)))
        return NULL;
    if (ptr)
    {
        old_size = malloc_usable_size(ptr);
        memcpy(new_ptr, ptr, old_size < new_size ? old_size : new_size);
        free(ptr);
    }
    return new_ptr;
}

#define stricmp(a, b) strcasecmp((a), (b))
#define _stricmp(a, b) strcasecmp((a), (b))
#define strnicmp(a, b, n) strncasecmp((a), (b), (n))
#define _strnicmp(a, b, n) strncasecmp((a), (b), (n))

#define heap_alloc(size) malloc(size)
#define heap_alloc_zero(size) calloc(1, (size))
#define heap_realloc(ptr, size) realloc((ptr), (size))
#define heap_free(ptr) free(ptr)

/* Critical sections: only used by the file loaders, which are compiled out
 * (D3DX_NATIVE). Kept as no-ops so any leftover reference still builds. */
#define EnterCriticalSection(cs) ((void)(cs))
#define LeaveCriticalSection(cs) ((void)(cs))

/* Static assertions: the effect API structures must have the Win32 layout
 * that DXVK-native and the callers expect (32-bit LONG/DWORD/BOOL/HRESULT/UINT,
 * 64-bit pointers). The D3DX structure checks live in d3dx_native_abi.c. */
_Static_assert(sizeof(LONG) == 4, "LONG must be 32-bit");
_Static_assert(sizeof(ULONG) == 4, "ULONG must be 32-bit");
_Static_assert(sizeof(DWORD) == 4, "DWORD must be 32-bit");
_Static_assert(sizeof(BOOL) == 4, "BOOL must be 32-bit");
_Static_assert(sizeof(HRESULT) == 4, "HRESULT must be 32-bit");
_Static_assert(sizeof(UINT) == 4, "UINT must be 32-bit");
_Static_assert(sizeof(INT) == 4, "INT must be 32-bit");
_Static_assert(sizeof(WORD) == 2, "WORD must be 16-bit");
_Static_assert(sizeof(FLOAT) == 4, "FLOAT must be 32-bit");
_Static_assert(sizeof(ULONG64) == 8, "ULONG64 must be 64-bit");
_Static_assert(sizeof(GUID) == 16, "GUID must be 16 bytes");
#if defined(__aarch64__) || defined(__x86_64__)
_Static_assert(sizeof(void *) == 8, "pointers must be 64-bit");
#endif

#endif /* D3DX_NATIVE_WINE_COMPAT_H */
