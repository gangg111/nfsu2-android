/*
 * d3dx_native: support code for the native (Android arm64) build of Wine's
 * D3DX9 effect framework.
 *
 *  - D3DXMatrixTranspose: copied unchanged from Wine dlls/d3dx9_36/math.c
 *    (Copyright (C) 2008 David Adam, Luis Busquets, Jérôme Gardou,
 *    Philip Nilsson, Henri Verbeet).
 *  - debugstr helpers used by the (compiled-out) Wine debug macros.
 *  - E_NOTIMPL stubs for the effect loaders that need files, PE resources or
 *    the HLSL compiler (they are compiled out of effect.c with D3DX_NATIVE).
 *  - compile-time ABI checks (compat/d3dx_native_abi.h).
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "d3dx9_private.h"
#include "d3dx_native_abi.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3dx);

/* From Wine dlls/d3dx9_36/math.c (unchanged). */
D3DXMATRIX* WINAPI D3DXMatrixTranspose(D3DXMATRIX *out, const D3DXMATRIX *in)
{
    unsigned int i, j;
    D3DXMATRIX m;

    TRACE("out %p, in %p.\n", out, in);

    m = *in;

    for (i = 0; i < 4; ++i)
        for (j = 0; j < 4; ++j) out->m[i][j] = m.m[j][i];

    return out;
}

/* debugstr helpers: small thread-local ring buffer, like Wine's. */
#define D3DX_NATIVE_DBG_BUFS 8
#define D3DX_NATIVE_DBG_BUF_SIZE 256

static char *d3dx_native_dbg_buffer(void)
{
    static __thread char buffers[D3DX_NATIVE_DBG_BUFS][D3DX_NATIVE_DBG_BUF_SIZE];
    static __thread unsigned int index;

    return buffers[index++ % D3DX_NATIVE_DBG_BUFS];
}

const char *d3dx_native_dbg_sprintf(const char *format, ...)
{
    char *buf = d3dx_native_dbg_buffer();
    va_list args;

    va_start(args, format);
    vsnprintf(buf, D3DX_NATIVE_DBG_BUF_SIZE, format, args);
    va_end(args);
    return buf;
}

const char *d3dx_native_debugstr_an(const char *str, int n)
{
    if (!str)
        return "(null)";
    if (n < 0)
        n = (int)strlen(str);
    if (n > D3DX_NATIVE_DBG_BUF_SIZE - 3)
        n = D3DX_NATIVE_DBG_BUF_SIZE - 3;
    return d3dx_native_dbg_sprintf("\"%.*s\"", n, str);
}

const char *d3dx_native_debugstr_wn(const WCHAR *str, int n)
{
    char *buf;
    int i, j = 0;

    if (!str)
        return "(null)";
    buf = d3dx_native_dbg_buffer();
    buf[j++] = '"';
    for (i = 0; (n < 0 || i < n) && str[i] && j < D3DX_NATIVE_DBG_BUF_SIZE - 2; ++i)
        buf[j++] = (str[i] >= 0x20 && str[i] < 0x7f) ? (char)str[i] : '?';
    buf[j++] = '"';
    buf[j] = 0;
    return buf;
}

const char *d3dx_native_debugstr_guid(const GUID *id)
{
    if (!id)
        return "(null)";
    return d3dx_native_dbg_sprintf("{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
            (unsigned int)id->Data1, id->Data2, id->Data3, id->Data4[0], id->Data4[1], id->Data4[2],
            id->Data4[3], id->Data4[4], id->Data4[5], id->Data4[6], id->Data4[7]);
}

/* Loaders that need the file system, PE resources or the HLSL compiler.
 * Effects have to be created from memory with D3DXCreateEffect[Ex]. */
#define D3DX_NATIVE_NOTIMPL(outptr) do { if (outptr) *(outptr) = NULL; return E_NOTIMPL; } while (0)

HRESULT WINAPI D3DXCreateEffectFromFileExW(struct IDirect3DDevice9 *device, const WCHAR *srcfile,
        const D3DXMACRO *defines, struct ID3DXInclude *include, const char *skipconstants, DWORD flags,
        struct ID3DXEffectPool *pool, struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(effect);
}

HRESULT WINAPI D3DXCreateEffectFromFileExA(struct IDirect3DDevice9 *device, const char *srcfile,
        const D3DXMACRO *defines, struct ID3DXInclude *include, const char *skipconstants, DWORD flags,
        struct ID3DXEffectPool *pool, struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(effect);
}

HRESULT WINAPI D3DXCreateEffectFromFileW(struct IDirect3DDevice9 *device, const WCHAR *srcfile,
        const D3DXMACRO *defines, struct ID3DXInclude *include, DWORD flags, struct ID3DXEffectPool *pool,
        struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    return D3DXCreateEffectFromFileExW(device, srcfile, defines, include, NULL, flags, pool, effect, messages);
}

HRESULT WINAPI D3DXCreateEffectFromFileA(struct IDirect3DDevice9 *device, const char *srcfile,
        const D3DXMACRO *defines, struct ID3DXInclude *include, DWORD flags, struct ID3DXEffectPool *pool,
        struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    return D3DXCreateEffectFromFileExA(device, srcfile, defines, include, NULL, flags, pool, effect, messages);
}

HRESULT WINAPI D3DXCreateEffectFromResourceExW(struct IDirect3DDevice9 *device, HMODULE srcmodule,
        const WCHAR *srcresource, const D3DXMACRO *defines, struct ID3DXInclude *include,
        const char *skipconstants, DWORD flags, struct ID3DXEffectPool *pool,
        struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(effect);
}

HRESULT WINAPI D3DXCreateEffectFromResourceExA(struct IDirect3DDevice9 *device, HMODULE srcmodule,
        const char *srcresource, const D3DXMACRO *defines, struct ID3DXInclude *include,
        const char *skipconstants, DWORD flags, struct ID3DXEffectPool *pool,
        struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(effect);
}

HRESULT WINAPI D3DXCreateEffectFromResourceW(struct IDirect3DDevice9 *device, HMODULE srcmodule,
        const WCHAR *srcresource, const D3DXMACRO *defines, struct ID3DXInclude *include, DWORD flags,
        struct ID3DXEffectPool *pool, struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    return D3DXCreateEffectFromResourceExW(device, srcmodule, srcresource, defines, include, NULL,
            flags, pool, effect, messages);
}

HRESULT WINAPI D3DXCreateEffectFromResourceA(struct IDirect3DDevice9 *device, HMODULE srcmodule,
        const char *srcresource, const D3DXMACRO *defines, struct ID3DXInclude *include, DWORD flags,
        struct ID3DXEffectPool *pool, struct ID3DXEffect **effect, struct ID3DXBuffer **messages)
{
    return D3DXCreateEffectFromResourceExA(device, srcmodule, srcresource, defines, include, NULL,
            flags, pool, effect, messages);
}

HRESULT WINAPI D3DXCreateEffectCompilerFromFileW(const WCHAR *srcfile, const D3DXMACRO *defines,
        ID3DXInclude *include, DWORD flags, ID3DXEffectCompiler **compiler, ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(compiler);
}

HRESULT WINAPI D3DXCreateEffectCompilerFromFileA(const char *srcfile, const D3DXMACRO *defines,
        ID3DXInclude *include, DWORD flags, ID3DXEffectCompiler **compiler, ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(compiler);
}

HRESULT WINAPI D3DXCreateEffectCompilerFromResourceA(HMODULE srcmodule, const char *srcresource,
        const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags,
        ID3DXEffectCompiler **compiler, ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(compiler);
}

HRESULT WINAPI D3DXCreateEffectCompilerFromResourceW(HMODULE srcmodule, const WCHAR *srcresource,
        const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags,
        ID3DXEffectCompiler **compiler, ID3DXBuffer **messages)
{
    if (messages)
        *messages = NULL;
    D3DX_NATIVE_NOTIMPL(compiler);
}
