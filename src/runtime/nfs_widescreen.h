/* nfs_widescreen.h - wide-display HUD/FOV geometry (see widescreen.c). */
#ifndef NFS_WIDESCREEN_H
#define NFS_WIDESCREEN_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Enable the fix; reads <game_root>/scripts/NFSUnderground2.WidescreenFix.dat. */
void nfs_widescreen_init(const char* game_root);
/* The game's render size; call before its HUD draws and on every change. */
void nfs_widescreen_set_resolution(unsigned width, unsigned height);
/* HUD offset entries loaded from the .dat (0: elements keep 4:3 anchors). */
int nfs_widescreen_hud_entries(void);
/* Touch pointer Y (0..1 of the window) as the game should see it (Vert+ band). */
float nfs_widescreen_pointer_y(float y);
/* Vertical offset (480-line HUD units, negative = up) added to the minimap. */
void nfs_widescreen_set_minimap_offset(float dy);
/* The player's HUD layout (widescreen.c): elements by their data pointer in four corner zones
 * (0 top left, 1 top right, 2 bottom left, 3 bottom right), rebuilt each frame (reset, then add);
 * the player's offsets per zone as dx,dy pairs in 640x480 units; a zone's whole move. */
void nfs_hud_zones_reset(void);
void nfs_hud_zones_add(uint32_t data, int zone);
void nfs_hud_set_zone_offsets(const float* dxdy);
void nfs_hud_zone_delta(int zone, float* dx, float* dy);
int nfs_hud_zone_of(uint32_t data);   /* the zone set for a data block this frame, -1 none */
/* Diagnostics: called at the HUD hooks (0 HudHook, 1 HudHook2, 2 BlipsHook) with the object's data
 * pointer and the position it is drawn at, when set. */
extern void (*nfs_hud_probe)(int site, uint32_t data, float x, float y);
extern void (*nfs_hud_draw)(uint32_t cache);   /* right before an FE object's kept geometry is drawn */
/* Where a HUD element centred at (x, y), in 640x480 units from the screen centre, is drawn. */
void nfs_widescreen_hud_point(float* x, float* y);
/* Game frame pacing (the game caps itself at 60): fps >= 30 replaces its 1/60 s
 * frame time; 0 keeps the original. apply() re-asserts it once per frame,
 * since the game re-sets 1/60 on mode changes. */
void nfs_widescreen_set_frame_rate(unsigned fps);
void nfs_widescreen_apply_frame_rate(void);
/* Frames presented so far (counted by apply_frame_rate, called once per present). */
unsigned nfs_widescreen_frame(void);

#ifdef __cplusplus
}
#endif
#endif
