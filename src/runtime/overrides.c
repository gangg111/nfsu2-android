/*
 * overrides.c - guest functions replaced by hand-written C.
 *
 * Every entry needs a reason that is a fact about the hardware or the host,
 * not "it crashed": an override hides whatever the original did.
 *
 * Calling convention inside the lifted model: the caller has pushed a return
 * slot, arguments are at g_esp+4.., the body leaves its result in g_eax and
 * pops what `ret N` would (g_esp += 4 + N).
 */
#include <string.h>
#include "recomp_types.h"
#include "nfs_runtime.h"

/* 0x006F5FC5: Cyrix detection.
 *   xor eax,eax; sahf; mov eax,5; mov ebx,2; div bl; lahf; cmp ah,2; ...
 * Cyrix parts leave the flags untouched across DIV, so AH reads back 2 (the
 * value SAHF loaded, plus the always-set bit 1); Intel/AMD do not. DIV's flags
 * are architecturally undefined and the lifter does not model them, so the
 * lifted probe always answers "Cyrix". The host is never a Cyrix: return 0. */
static void ov_is_cyrix(void) {
    g_eax = 0;
    g_esp += 4;
}

/* 0x0075CFD0: the static CRT memcpy/memmove(dst, src, n) (cdecl, returns dst).
 * It handles overlap by copying backward, and reaches its unrolled dword moves
 * through computed jumps into the middle of straight-line blocks (tables at
 * 0x75D11C, 0x75D268, 0x75D2B8...). Not every target is a lifted entry, so an
 * overlapping move with 8+ dwords stopped at "ITAIL unresolved 0x0075D27C".
 * Its contract is exactly the host memmove over guest memory. */
static void ov_crt_memmove(void) {
    uint32_t dst = MEM32(g_esp + 4), src = MEM32(g_esp + 8), n = MEM32(g_esp + 12);
    if (n) memmove((void *)ADDR(dst), (const void *)ADDR(src), n);
    g_eax = dst;
    g_esp += 4;
}

/* SPEED2.EXE 0x50B460 draws the front-end mouse arrow at (x, y) (texture hash
 * 0x6B6A294F, the same routine as Most Wanted's 0x56FDB0); its only caller is
 * 0x5378C0 (cdecl, plain ret). Its state (0x838498, 0x83849C, 0x8384A0,
 * 0x83A9CC) is read nowhere else, so touch keeps working with no arrow drawn. */
static void ov_no_mouse_arrow(void) { g_esp += 4; }

/* 0x0050CD00: bool PointInRect(float x, float y, const float pos[2], const float size[2])
 * (cdecl), the frontend's mouse hit test, in 640x480 units centred on the
 * screen. Buttons test only their label, so on a touch screen a finger on the
 * button plate around a short word ("Dalej") misses. A point inside no rect
 * tested in the previous frame snaps to the nearest one within a wide
 * horizontal and a narrow vertical reach (labels are wide, rows are close);
 * the nearest wins, so neighbouring items keep their own taps. */
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include "nfs_widescreen.h"
#define HIT_REACH_X 120.0f
#define HIT_REACH_Y 10.0f
#define HIT_SLOTS 64
typedef struct { float x, y, w, h; } hit_rect;
static hit_rect s_hit_cur[HIT_SLOTS], s_hit_prev[HIT_SLOTS];
static unsigned s_hit_cur_n, s_hit_prev_n, s_hit_frame;
static float rd_float(uint32_t va) { float v; uint32_t bits = MEM32(va); memcpy(&v, &bits, sizeof v); return v; }
static float hit_score(const hit_rect *r, float x, float y) {
    float dx = x < r->x ? r->x - x : x > r->x + r->w ? x - (r->x + r->w) : 0.0f;
    float dy = y < r->y ? r->y - y : y > r->y + r->h ? y - (r->y + r->h) : 0.0f;
    if (dx > HIT_REACH_X || dy > HIT_REACH_Y) return -1.0f;
    return dx / HIT_REACH_X + dy / HIT_REACH_Y;
}
static int hit_decide(hit_rect r, float x, float y, uint32_t from) {
    unsigned frame = nfs_widescreen_frame();
    if (frame != s_hit_frame) {
        memcpy(s_hit_prev, s_hit_cur, sizeof s_hit_cur); s_hit_prev_n = s_hit_cur_n;
        s_hit_cur_n = 0; s_hit_frame = frame;
    }
    if (s_hit_cur_n < HIT_SLOTS) s_hit_cur[s_hit_cur_n++] = r;
    int inside = x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h, snapped = 0;
    if (!inside) {
        float mine = hit_score(&r, x, y), best = -1.0f;
        if (mine > 0.0f) {
            for (unsigned i = 0; i < s_hit_prev_n; i++) {
                float s = hit_score(&s_hit_prev[i], x, y);
                if (s >= 0.0f && (best < 0.0f || s < best)) best = s;
            }
            snapped = best > 0.0f && mine <= best + 1e-4f;
        }
    }
#if defined(__ANDROID__) && defined(NFS_DIAGNOSTICS)
    static unsigned logged;
    if ((MEM8(0x008763F1u) || MEM8(0x008763F2u)) && logged < 200) {
        logged++;
        __android_log_print(ANDROID_LOG_INFO, "NFSU2", "Hit test from %08x: point %.1f,%.1f rect %.1f,%.1f %.1fx%.1f -> %s",
                            from, x, y, r.x, r.y, r.w, r.h, inside ? "inside" : snapped ? "snapped" : "miss");
    }
#endif
#if !(defined(__ANDROID__) && defined(NFS_DIAGNOSTICS))
    (void)from;
#endif
    return inside || snapped;
}

/* 0x50CD00 PointInRect(x, y, const float pos[2], const float size[2]): list widgets. */
static void ov_point_in_rect(void) {
    float x = rd_float(g_esp + 4), y = rd_float(g_esp + 8);
    uint32_t pos = MEM32(g_esp + 12), size = MEM32(g_esp + 16);
    hit_rect r = { rd_float(pos), rd_float(pos + 4), rd_float(size), rd_float(size + 4) };
    g_eax = (g_eax & 0xFFFFFF00u) | (uint32_t)hit_decide(r, x, y, MEM32(g_esp));
    g_esp += 4;
}

/* 0x52D020 IsPointOverObject(x, y, FEObject*): the hit test of every FE button
 * (about forty callers, the "Dalej" plate included). The object's screen rect
 * {left, top, right, bottom} comes from the game's own 0x51D9F0. */
void sub_0051D9F0(void);
static void ov_point_over_object(void) {
    uint32_t sp0 = g_esp, from = MEM32(sp0);
    float x = rd_float(sp0 + 4), y = rd_float(sp0 + 8);
    uint32_t obj = MEM32(sp0 + 12), buf = sp0 - 16, caller = g_cur_func;
    int ok = 0;
    hit_rect r;
    if (obj) {
        g_esp = buf;
        g_esp -= 4; MEM32(g_esp) = buf;
        g_esp -= 4; MEM32(g_esp) = obj;
        g_esp -= 4; MEM32(g_esp) = RECOMP_RETADDR;
        sub_0051D9F0();
        g_cur_func = caller;
        if (g_eax & 0xFFu) {
            float left = rd_float(buf), top = rd_float(buf + 4);
            r.x = left; r.y = top; r.w = rd_float(buf + 8) - left; r.h = rd_float(buf + 12) - top;
            ok = hit_decide(r, x, y, from);
        }
    }
    g_esp = sp0 + 4;
    g_eax = (g_eax & 0xFFFFFF00u) | (uint32_t)ok;
}

static const struct { uint32_t va; nfs_override_fn fn; } k_overrides[] = {
    { 0x006F5FC5u, ov_is_cyrix },
    { 0x0075CFD0u, ov_crt_memmove },
    { 0x0050B460u, ov_no_mouse_arrow },
    { 0x0050CD00u, ov_point_in_rect },
    { 0x0052D020u, ov_point_over_object },
};

nfs_override_fn nfs_override_lookup(uint32_t va) {
    for (unsigned i = 0; i < sizeof k_overrides / sizeof k_overrides[0]; i++)
        if (k_overrides[i].va == va) return k_overrides[i].fn;
    return 0;
}

int nfs_override_count(void) { return (int)(sizeof k_overrides / sizeof k_overrides[0]); }
