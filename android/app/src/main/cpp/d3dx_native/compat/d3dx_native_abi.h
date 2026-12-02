/*
 * d3dx_native: compile-time ABI checks for the D3DX effect API on 64-bit
 * targets (aarch64 Android, also valid for x86_64). Include after d3dx9.h.
 * A successful compile of a file including this header means the layout
 * matches the Win64 (LLP64) D3DX9 layout: 32-bit LONG/DWORD/BOOL/HRESULT/UINT,
 * 64-bit pointers, 4-byte enums, and the vtables have the expected number of
 * slots for D3DX_SDK_VERSION 26 (d3dx9_26.dll).
 *
 * Distributed under the GNU Lesser General Public License version 2.1 or later.
 */

#ifndef D3DX_NATIVE_ABI_H
#define D3DX_NATIVE_ABI_H

#include <stddef.h>

#define D3DX_NATIVE_ASSERT_SIZE(type, size) \
    _Static_assert(sizeof(type) == (size), "sizeof(" #type ") != " #size)
#define D3DX_NATIVE_ASSERT_OFFSET(type, field, off) \
    _Static_assert(offsetof(type, field) == (off), "offsetof(" #type ", " #field ") != " #off)
#define D3DX_NATIVE_ASSERT_VTBL(vtbl, slots) \
    _Static_assert(sizeof(vtbl) == (slots) * sizeof(void *), #vtbl " does not have " #slots " slots")

#if defined(__aarch64__) || defined(__x86_64__)

_Static_assert(D3DX_SDK_VERSION == 26, "d3dx_native targets d3dx9_26 (D3DX_SDK_VERSION=26)");

/* D3DXHANDLE must be exactly 'const char *'. */
_Static_assert(_Generic((D3DXHANDLE)0, const char *: 1, default: 0), "D3DXHANDLE must be const char *");
D3DX_NATIVE_ASSERT_SIZE(D3DXHANDLE, 8);

D3DX_NATIVE_ASSERT_SIZE(D3DXPARAMETER_CLASS, 4);
D3DX_NATIVE_ASSERT_SIZE(D3DXPARAMETER_TYPE, 4);
D3DX_NATIVE_ASSERT_SIZE(D3DXREGISTER_SET, 4);
D3DX_NATIVE_ASSERT_SIZE(D3DRENDERSTATETYPE, 4);
D3DX_NATIVE_ASSERT_SIZE(D3DFORMAT, 4);

D3DX_NATIVE_ASSERT_SIZE(D3DXEFFECT_DESC, 24);
D3DX_NATIVE_ASSERT_OFFSET(D3DXEFFECT_DESC, Parameters, 8);
D3DX_NATIVE_ASSERT_OFFSET(D3DXEFFECT_DESC, Functions, 16);

D3DX_NATIVE_ASSERT_SIZE(D3DXPARAMETER_DESC, 56);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPARAMETER_DESC, Semantic, 8);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPARAMETER_DESC, Class, 16);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPARAMETER_DESC, Type, 20);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPARAMETER_DESC, Flags, 44);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPARAMETER_DESC, Bytes, 48);

D3DX_NATIVE_ASSERT_SIZE(D3DXTECHNIQUE_DESC, 16);
D3DX_NATIVE_ASSERT_OFFSET(D3DXTECHNIQUE_DESC, Passes, 8);
D3DX_NATIVE_ASSERT_OFFSET(D3DXTECHNIQUE_DESC, Annotations, 12);

D3DX_NATIVE_ASSERT_SIZE(D3DXPASS_DESC, 32);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPASS_DESC, Annotations, 8);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPASS_DESC, pVertexShaderFunction, 16);
D3DX_NATIVE_ASSERT_OFFSET(D3DXPASS_DESC, pPixelShaderFunction, 24);

D3DX_NATIVE_ASSERT_SIZE(D3DXFUNCTION_DESC, 16);

D3DX_NATIVE_ASSERT_SIZE(D3DXCONSTANTTABLE_DESC, 16);
D3DX_NATIVE_ASSERT_SIZE(D3DXCONSTANT_DESC, 56);
D3DX_NATIVE_ASSERT_OFFSET(D3DXCONSTANT_DESC, RegisterSet, 8);
D3DX_NATIVE_ASSERT_OFFSET(D3DXCONSTANT_DESC, Bytes, 44);
D3DX_NATIVE_ASSERT_OFFSET(D3DXCONSTANT_DESC, DefaultValue, 48);

D3DX_NATIVE_ASSERT_SIZE(D3DXMACRO, 16);
D3DX_NATIVE_ASSERT_SIZE(D3DXSEMANTIC, 8);
D3DX_NATIVE_ASSERT_SIZE(D3DXMATRIX, 64);
D3DX_NATIVE_ASSERT_SIZE(D3DXVECTOR4, 16);
D3DX_NATIVE_ASSERT_SIZE(D3DMATRIX, 64);
D3DX_NATIVE_ASSERT_SIZE(D3DLIGHT9, 104);
D3DX_NATIVE_ASSERT_SIZE(D3DMATERIAL9, 68);

/* COM objects: a single vtable pointer, functions take 'This' first. */
D3DX_NATIVE_ASSERT_SIZE(ID3DXEffect, 8);
D3DX_NATIVE_ASSERT_VTBL(ID3DXBufferVtbl, 5);
D3DX_NATIVE_ASSERT_VTBL(ID3DXIncludeVtbl, 2);
D3DX_NATIVE_ASSERT_VTBL(ID3DXBaseEffectVtbl, 57);
D3DX_NATIVE_ASSERT_VTBL(ID3DXEffectVtbl, 78);          /* SDK 26: + DeleteParameterBlock, no SetRawValue */
D3DX_NATIVE_ASSERT_VTBL(ID3DXEffectPoolVtbl, 3);
D3DX_NATIVE_ASSERT_VTBL(ID3DXEffectStateManagerVtbl, 21);
D3DX_NATIVE_ASSERT_VTBL(ID3DXConstantTableVtbl, 27);
D3DX_NATIVE_ASSERT_VTBL(IDirect3DDevice9Vtbl, 119);    /* 3 IUnknown + 116 IDirect3DDevice9 */
D3DX_NATIVE_ASSERT_VTBL(IDirect3DBaseTexture9Vtbl, 17);

/* Slot positions the effect code depends on (counted from the vtable start). */
D3DX_NATIVE_ASSERT_OFFSET(ID3DXEffectVtbl, GetPool, 57 * 8);
D3DX_NATIVE_ASSERT_OFFSET(ID3DXEffectVtbl, Begin, 63 * 8);
D3DX_NATIVE_ASSERT_OFFSET(ID3DXEffectVtbl, CloneEffect, 77 * 8);
D3DX_NATIVE_ASSERT_OFFSET(IDirect3DDevice9Vtbl, SetRenderState, 57 * 8);
D3DX_NATIVE_ASSERT_OFFSET(IDirect3DDevice9Vtbl, SetTexture, 65 * 8);
D3DX_NATIVE_ASSERT_OFFSET(IDirect3DDevice9Vtbl, SetSamplerState, 69 * 8);
D3DX_NATIVE_ASSERT_OFFSET(IDirect3DDevice9Vtbl, SetVertexShader, 92 * 8);
D3DX_NATIVE_ASSERT_OFFSET(IDirect3DDevice9Vtbl, SetVertexShaderConstantF, 94 * 8);
D3DX_NATIVE_ASSERT_OFFSET(IDirect3DDevice9Vtbl, SetPixelShader, 107 * 8);
D3DX_NATIVE_ASSERT_OFFSET(IDirect3DDevice9Vtbl, SetPixelShaderConstantF, 109 * 8);

/* The C vtables must pass the object pointer first (THIS_ fix in wine_compat.h);
 * DXVK-native alone would declare these without it. */
_Static_assert(_Generic(((IDirect3DDevice9Vtbl *)0)->SetRenderState,
        HRESULT (*)(IDirect3DDevice9 *, D3DRENDERSTATETYPE, DWORD): 1, default: 0),
        "IDirect3DDevice9::SetRenderState must take This first");
_Static_assert(_Generic(((IDirect3DDevice9Vtbl *)0)->AddRef, ULONG (*)(IDirect3DDevice9 *): 1, default: 0),
        "IDirect3DDevice9::AddRef must take This");
_Static_assert(_Generic(((ID3DXEffectVtbl *)0)->Begin, HRESULT (*)(ID3DXEffect *, UINT *, DWORD): 1, default: 0),
        "ID3DXEffect::Begin must take This first");

#endif /* 64-bit */

#endif /* D3DX_NATIVE_ABI_H */
