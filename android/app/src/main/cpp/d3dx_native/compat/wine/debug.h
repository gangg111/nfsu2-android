/*
 * d3dx_native: replacement for Wine's include/wine/debug.h.
 * All debug channels are compiled out (TRACE/WARN/FIXME/ERR are no-ops,
 * their arguments are not evaluated, exactly like a disabled Wine channel).
 * The debugstr_* helpers still exist and return readable strings.
 *
 * Distributed under the GNU Lesser General Public License version 2.1 or later.
 */

#ifndef D3DX_NATIVE_WINE_DEBUG_H
#define D3DX_NATIVE_WINE_DEBUG_H

#include "wine_compat.h"

#define WINE_DEFAULT_DEBUG_CHANNEL(ch) struct d3dx_native_dummy_channel_##ch
#define WINE_DECLARE_DEBUG_CHANNEL(ch) struct d3dx_native_dummy_channel2_##ch

#define D3DX_NATIVE_DBG_NOOP(...) do { if (0) d3dx_native_dbg_printf(__VA_ARGS__); } while (0)

#define TRACE(...) D3DX_NATIVE_DBG_NOOP(__VA_ARGS__)
#define WARN(...)  D3DX_NATIVE_DBG_NOOP(__VA_ARGS__)
#define FIXME(...) D3DX_NATIVE_DBG_NOOP(__VA_ARGS__)
#define ERR(...)   D3DX_NATIVE_DBG_NOOP(__VA_ARGS__)
#define MESSAGE(...) D3DX_NATIVE_DBG_NOOP(__VA_ARGS__)
#define TRACE_(ch) TRACE
#define WARN_(ch)  WARN
#define FIXME_(ch) FIXME
#define ERR_(ch)   ERR

#define TRACE_ON(ch) 0
#define WARN_ON(ch)  0
#define FIXME_ON(ch) 0
#define ERR_ON(ch)   0

/* Never called at run time (only inside 'if (0)'); declared with printf-like
 * signature so the arguments stay type-checked loosely and nothing is emitted. */
static inline int d3dx_native_dbg_printf(const char *format, ...)
{
    (void)format;
    return 0;
}
#define wine_dbg_printf d3dx_native_dbg_printf

const char *d3dx_native_dbg_sprintf(const char *format, ...);
const char *d3dx_native_debugstr_an(const char *str, int n);
const char *d3dx_native_debugstr_wn(const WCHAR *str, int n);
const char *d3dx_native_debugstr_guid(const GUID *id);

#define wine_dbg_sprintf d3dx_native_dbg_sprintf
#define wine_dbgstr_an(s, n) d3dx_native_debugstr_an((s), (n))
#define wine_dbgstr_a(s) d3dx_native_debugstr_an((s), -1)
#define wine_dbgstr_wn(s, n) d3dx_native_debugstr_wn((s), (n))
#define wine_dbgstr_w(s) d3dx_native_debugstr_wn((s), -1)
#define wine_dbgstr_guid(id) d3dx_native_debugstr_guid(id)
#define debugstr_an(s, n) wine_dbgstr_an(s, n)
#define debugstr_a(s) wine_dbgstr_a(s)
#define debugstr_wn(s, n) wine_dbgstr_wn(s, n)
#define debugstr_w(s) wine_dbgstr_w(s)
#define debugstr_guid(id) wine_dbgstr_guid(id)

static inline const char *wine_dbgstr_point(const POINT *pt)
{
    return pt ? wine_dbg_sprintf("(%d,%d)", (int)pt->x, (int)pt->y) : "(null)";
}

static inline const char *wine_dbgstr_rect(const RECT *rect)
{
    return rect ? wine_dbg_sprintf("(%d,%d)-(%d,%d)", (int)rect->left, (int)rect->top,
            (int)rect->right, (int)rect->bottom) : "(null)";
}

#endif /* D3DX_NATIVE_WINE_DEBUG_H */
