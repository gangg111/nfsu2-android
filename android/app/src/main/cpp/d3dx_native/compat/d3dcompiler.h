/*
 * d3dx_native: stand-in for d3dcompiler.h / d3dcommon.h.
 * HLSL compilation from source is not supported: D3DCompile is a stub that
 * returns E_NOTIMPL, so D3DXCreateEffect* on ASCII HLSL fails cleanly while
 * pre-compiled binary fx_2_0 effects (tag 0xfeff0901) load normally.
 * D3D_SHADER_MACRO / ID3DInclude / ID3DBlob have the same layout and vtables
 * as D3DXMACRO / ID3DXInclude / ID3DXBuffer, which Wine relies on as well.
 * LGPL-2.1+.
 */
#ifndef D3DX_NATIVE_D3DCOMPILER_H
#define D3DX_NATIVE_D3DCOMPILER_H

#include "d3dx9.h"

typedef D3DXMACRO D3D_SHADER_MACRO;
typedef ID3DXInclude ID3DInclude;
typedef ID3DXBuffer ID3DBlob;
typedef ID3DXBuffer ID3D10Blob;

#define ID3D10Blob_Release(p) ID3DXBuffer_Release(p)
#define ID3D10Blob_GetBufferPointer(p) ID3DXBuffer_GetBufferPointer(p)
#define ID3D10Blob_GetBufferSize(p) ID3DXBuffer_GetBufferSize(p)

#define D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY 0x00001000

static inline HRESULT D3DCompile(const void *data, SIZE_T data_size, const char *filename,
        const D3D_SHADER_MACRO *defines, ID3DInclude *include, const char *entrypoint,
        const char *target, UINT sflags, UINT eflags, ID3DBlob **shader, ID3DBlob **error_messages)
{
    (void)data; (void)data_size; (void)filename; (void)defines; (void)include;
    (void)entrypoint; (void)target; (void)sflags; (void)eflags;
    if (shader)
        *shader = NULL;
    if (error_messages)
        *error_messages = NULL;
    return E_NOTIMPL;
}

#endif
