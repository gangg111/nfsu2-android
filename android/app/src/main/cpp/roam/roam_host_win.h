/* roam_host_win.h (Android port): what roam_game.c needs from its host.
 *
 * roam_game.c is the upstream file unchanged, built with -DROAM_HOST_WIN, so it takes this header in place of the
 * upstream win/roam_asi/roam_host_win.h (the Windows companion's). The extras the companion leaves out (horn, damage,
 * plates, drift, races between players) are left out here as well: the stubs below are the companion's.
 *
 * Here the game's memory is the recompiled guest's: a guest address plus g_mem_base (pcrecomp recomp_types.h), read
 * with byte-aligned types because guest data is not aligned the way the ARM64 compiler would assume. Game functions
 * are the lifted ones, called through nfs_guest_call_any (guest_runtime.cpp) with ecx/edx and stack arguments, any
 * calling convention: the whole guest register and x87 state comes back as it was after the call.
 */
#ifndef ROAM_HOST_WIN_H
#define ROAM_HOST_WIN_H
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct CPU CPU;                  /* the web port's guest CPU: not used here (always 0) */

/* ---- guest memory --------------------------------------------------------------------------------- */
extern ptrdiff_t g_mem_base;
typedef uint16_t __attribute__((aligned(1))) roam_u16_una;
typedef uint32_t __attribute__((aligned(1))) roam_u32_una;
typedef float    __attribute__((aligned(1))) roam_f32_una;
#define ROAM_GA(a) ((uintptr_t)(uint32_t)(a) + (uintptr_t)g_mem_base)
#define MR8(a)   (*(volatile uint8_t      *)ROAM_GA(a))
#define MR16(a)  (*(volatile roam_u16_una *)ROAM_GA(a))
#define MR32(a)  (*(volatile roam_u32_una *)ROAM_GA(a))
#define MRF32(a) (*(volatile roam_f32_una *)ROAM_GA(a))
#define GPTR(a)  ((uint8_t *)ROAM_GA(a))
#define SPLIT_PLAYERS_INDEX 0x008900acu   /* the game's Player index (upstream splitscreen_mem.h, native builds) */
int      nfs_guest_readable(uint32_t va, uint32_t len);   /* guest_runtime.cpp: mapped and committed */
#define rh_committed(a) nfs_guest_readable((uint32_t)(a), 1u)

/* ---- guest calls ------------------------------------------------------------------------------------ */
uint32_t nfs_guest_call_any(uint32_t fn, uint32_t ecx, uint32_t edx, int n, const uint32_t *args);
#define rh_call(c, fn, ecx, edx, n, args) ((void)(c), nfs_guest_call_any((fn), (ecx), (edx), (n), (args)))

/* ---- options, log, clocks (roam_android.c) ------------------------------------------------------------ */
const char *roam_opt(const char *name);
void        roam_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
long        roam_win_frame_no(void);
uint64_t    roam_win_ns(void);
#define rlog(...)        roam_log(__VA_ARGS__)
#define rh_opt(k)        roam_opt(k)
#define rh_frame()       roam_win_frame_no()
#define rh_heap_mb()     0u
#define rh_hud_marker(x, y) ((void)(x), (void)(y))
#define RH_FE_NODES      512
#define rh_ns()          roam_win_ns()
#define rh_horn_held(stick) ((void)(stick), 0)
#define rh_horn_mine()   (-1)
#define rh_horn_name(k)  ((void)(k), "another")
#define rh_horn_begin(pos, fwd, vel)   ((void)(pos), (void)(fwd), (void)(vel))
#define rh_horn_sound(who, name, kind, p, v) ((void)(who), (void)(name), (void)(kind), (void)(p), (void)(v))
#define rh_horn_end()    ((void)0)
#define rh_carsfx_begin(pos, fwd, vel)    ((void)(pos), (void)(fwd), (void)(vel))
#define rh_carsfx_car(who, name, p, v, st) ((void)(who), (void)(name), (void)(p), (void)(v), (void)(st))
#define rh_carsfx_end()  ((void)0)
#define rh_showoff_mine() ((uint8_t)0)
#define rh_showoff_car(c, k, car, open) ((void)(c), (void)(k), (void)(car), (void)(open))
#define rh_lights_mine() 0
#define rh_lights_car(k, car, st) ((void)(k), (void)(car), (void)(st))
#define rh_damage_on()   0
#define rh_damage_rev()  0u
#define rh_damage_mine(e, f, d, m) ((void)(e), (void)(f), (void)(d), (void)(m), 0)
#define rh_damage_car(c, k, car, peer, e, f, n, d) \
    ((void)(c), (void)(k), (void)(car), (void)(peer), (void)(e), (void)(f), (void)(n), (void)(d))
#define rh_plate_mine()  ""
#define rh_plate_car(k, car, text) ((void)(k), (void)(car), (void)(text))
#define rh_plates_forget() ((void)0)
#define rh_stance_mine(v) ((void)(v), 0)
#define rh_stance_car(k, car, has, v) ((void)(k), (void)(car), (void)(has), (void)(v))
#define rh_stance_forget() ((void)0)
#define rh_no_profile(name) (!strcasecmp((name), "No Profile"))
#define rh_drift_tuning(out) ((void)(out), 0)
#define ROAM_HOST_DRIFT  0
#define rh_drift_want()  0
#define rh_travel_room() 0u
#define rh_drift_begin() ((void)0)
#define rh_drift_go(c)   ((void)(c))
#define rh_drift_score(b, p) (*(b) = 0, *(p) = 0)
#define rh_drift_x()     0u
#define rh_drift_end()   ((void)0)

/* the pose log (a test aid): not on Android */
typedef struct rh_file rh_file;
#define rh_fopen(path)          ((void)(path), (rh_file *)0)
#define rh_fprintf(f, ...)      ((void)(f), 0)
#define rh_fflush(f)            ((void)(f))
#endif
