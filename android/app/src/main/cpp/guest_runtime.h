#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
// Maps the owner's PE data, binds imports, tests lifted code and attempts CRT
// entry until the first unsupported host service. Returns an honest status.
std::string connectGuestRuntime(const char* executable);
void requestGuestRuntimeStop();
/** The game quit on its own (exit menu); the activity should finish. */
bool guestQuitRequested();
void setGuestPaused(bool paused);
void setGuestDisplaySize(unsigned width,unsigned height);
// The window changed its size while the game runs: a new render size and the game's own mode change.
void guestDisplayResized(unsigned width,unsigned height);
void setGuestKey(unsigned scan,bool down);
/** A movie is playing: ends it (the press is the player's skip and should not reach the game). */
bool requestGuestMovieSkip();
void clearGuestInput();
bool guestDrivingControls();
/** A game text field (profile name and the like) is waiting for typed characters. */
bool guestTextFieldActive();
// A message for the player that does not stop the game (shown by GameActivity); empty when none.
std::string takeGuestNotice();
// Physical gamepad seen by the game as a DirectInput joystick: axes X, Y, Z
// (triggers), Rx, Ry, Rz in -1..1; buttons A B X Y LB RB Back Start LS RS as bits.
void setGuestPad(const float axes[6],uint32_t buttons,int hatX,int hatY);
void setGuestPadConnected(bool connected);
// True while the game has the joystick acquired (then the pad stops emulating keys).
bool guestGamepadInUse();
// Force feedback the game plays on the gamepad, as two motor levels 0..1 (strong low, weak high).
void guestRumble(float& strong,float& weak);
float guestCarSpeed();
int guestCarGear();
// speed m/s, gear (0 R, 1 N, 2.. first; -1 none), RPM, throttle 0..1, driven wheel slip, surface type
void guestCarState(float out[6]);
bool guestSmsEnvelopeShown();   // the phone widget's SMS envelope is on screen
std::string guestGameRoot();     // host folder of the game data (SPEED2.EXE), empty before it loads
#ifdef NFS_DIAGNOSTICS
void guestDumpCarObject();
extern std::atomic<uint32_t> guestDumpPadButtons;   // the USB pad's buttons, for the dump
#endif
// Launcher option; only before the guest boots.
void setGuestWidescreen(bool enabled);
void setGuestOnlineServer(const std::string& host);
/** Touch as mouse: x/y as a fraction of the game view; phase 0 down, 1 move, 2 up (left button). */
void setGuestPointer(float x,float y,int phase);
/** Posts WM_CHAR messages (the game's text fields read those); 8 is backspace. */
void typeGuestText(const std::vector<uint32_t>& characters);
void setGuestLanguage(const char* language);
// percent: share of the window's size the render takes (0 = 720 lines), fitted to the window once it is known.
void setGuestResolution(unsigned width,unsigned height,int percent=-1);
void setGuestFrameLimit(unsigned framesPerSecond);
/** Automatic GPU turbo (gpu_turbo.h) on, or never; from the overlay. */
void setGuestGpuTurbo(bool automatic);
/** Frames the game has presented so far (the overlay's FPS counter takes differences). */
unsigned guestPresentedFrames();
/** HUD elements for the touch overlay: [visible, x0, y0, x1, y1] for the minimap, the engage icon and the
 *  SMS envelope, in 640x480 units from the screen centre after the widescreen move. */
void guestHudTargets(float out[21]);   // then [20]: the player's transmission, 1 manual, 0 automatic, -1 not read
/** The player's HUD layout (the overlay's game HUD editor): the four corner zones' current boxes as
 *  [x0, y0, x1, y1] in 640x480 units from the screen centre (NaN for a zone with nothing drawn), and the
 *  HUD package of the game mode (HUD_SingleRace, HUD_Drag...), empty outside driving. */
void guestHudLayout(float out[16],std::string& mode);
/** The player's move of each zone, dx,dy pairs in 640x480 units (widescreen.c). */
void setGuestHudOffsets(const float dxdy[8]);
/** The most recent intervals between presented frames (microseconds, oldest first); returns how many. */
unsigned guestFrameIntervals(uint32_t* out,unsigned capacity);
