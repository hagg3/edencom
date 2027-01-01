// Input_native.cpp — SDL3 keyboard/mouse -> the engine's `eden_*` input exports.
// Phase N Stage 2 (WORKING/native-migration-plan-2026-09-04.md, "Input" row).
//
// The plan's instruction was: "SDL events -> the existing eden_input_pointer_event /
// eden_set_move_input / eden_apply_look_delta / eden_click_begin exports. `public/eden-input.js`
// is the reference for the mapping, `eden-keybinds.js` for the defaults." That is exactly what
// this file is — a translator, not a second input model. **Every behavioural decision below is
// already made in port/src/seam/Input.cpp**, which this target compiles unchanged; nothing here
// reimplements a rule, it only decides which SDL event means which existing call.
//
// THE PLAN ALSO SAYS: "Split Input.cpp (783 lines) into a shared core + a thin SDL translator
// only once both callers exist." Both callers now exist, and the answer that fell out is that no
// split is needed: Input.cpp is already the shared core (the synthetic-touch construction, the
// hold-to-act mode tracking, the block preview, the HUD tap rects) and the browser-shaped part was
// never in it — it is in public/eden-input.js, which is a host-page file. So this is the SDL twin
// of eden-input.js, not of Input.cpp.
//
// FOUR RULES INHERITED FROM THE WEB HOST, all of which have cost that port real time:
//
//  1. **Never write a `hud->` input flag directly.** Every one of them is re-derived from the live
//     touch set each frame, so a direct write is silently overwritten. Drive the HUD with the
//     synthetic-touch exports (`eden_tap_hud_button_*`, `eden_set_jump`, `eden_click_*`). This has
//     bitten the web port three times (web/CLAUDE.md's fast facts).
//  2. **A begin/end pair must straddle at least one engine tick.** `eden_click_begin` posts a
//     touch that `Hud::update` consumes on the NEXT frame; ending it in the same frame means the
//     engine never sees a click at all. Hence `g_pendingClickEnd` below rather than a
//     begin-then-end pulse.
//  3. **Movement is recomputed EVERY frame from held keys**, not pushed per keystroke.
//     `eden_set_move_input` takes raw -1..1 axes, and Movement.cpp's frame-rate normalisation
//     wants a value every tick.
//  4. **Look deltas are relative-mouse deltas, unscaled here.** Sensitivity and the smoothing that
//     fixed "Mouse look feels laggy" both live behind `eden_apply_look_delta` itself — applying a
//     second factor here would double-count them. (The controller has its own: eden_turn_view.)
//
// THE CONTROLLER IS HERE TOO, by the same rule: SDL_Gamepad (its database maps the pads) through the
// button table in Settings.cpp, onto the calls the keyboard makes.

#include "Input_native.h"
#include "AppLifecycle.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#if defined(EDEN_PLATFORM_ANDROID)
#include <jni.h>
#endif

// The engine-side input surface. All of it is port/src/seam/Input.cpp, compiled into this target
// unchanged — see this file's header.
extern "C" {
void eden_input_pointer_event(int phase, int identity, float x, float y);
void eden_look_trace_set_win_per_pt(float r);
void eden_set_move_input(float forward, float strafe, float speedMul);
void eden_set_fly_thrust(int up, int down);
void eden_set_crouch(int on);
void eden_set_jump(int on);
void eden_apply_look_delta(float dx, float dy);
void eden_turn_view(float dx, float dy);        // the turn alone: no mouse sensitivity or invert
void eden_set_pad_crouch(int on);
void eden_click_begin(int isBuild);
void eden_click_end(int isBuild);
void eden_hotbar_scroll(int dir);
void eden_hotbar_key(int n);            // Input.cpp (UX.8-5): number key (assign / activate)
int  eden_hotbar_right_click(float x, float yUp);   // Input.cpp (UX.8-5)
int  eden_pick_block_at_crosshair(void);
void eden_crosshair_target(int out[4]);
void eden_tap_hud_button_begin(int which);
int  eden_picker_page_step(int delta);   // Input.cpp (D.2p)
void eden_tap_hud_button_end(int which);
int  eden_menu_back(void);              // Menu.cpp (QA.22): Escape over any menu screen = Menu::back()
int  eden_menu_at_home(void);           // Menu.cpp: the home screen with nothing over it
int  eden_picker_close(void);           // Input.cpp (PAD.1): 1 = a block / colour picker was open
int  eden_picker_assign(void);          // Input.cpp (PAD.6): 1 = the highlighted cell went into a slot
int  eden_picker_switch(void);          // Input.cpp: 1 = a picker was open, and is the other one now
void eden_open_tool_menu(void);         // Input.cpp: the colours with paint in hand, else the blocks
int  eden_pad_lost_step(void);          // Input.cpp (PAD.3): what a lost pad asks of the next tick
int  eden_ui_focus_key(int key);        // Classes/GLWidgetsFocus.cpp (GLW::Focus::key)
int  eden_ui_focus_scrolls(void);       // same file: the screen has more to show
int  eden_chat_open(int slash);          // Menu.cpp (MP.7): the Console screen on its Chat tile, in a session
int  eden_console_menu_toggle(void);     // Menu.cpp (C.3): the `console` key
int  eden_ui_captures_keys(void);        // Menu.cpp (C.3): the Console owns the keyboard, field focused or not
#if defined(EDEN_PLATFORM_IOS)
float    eden_ios_keyboard_cover(void);  // IOSKeyboard_native.mm (C.4): docked keyboard height, window points
unsigned eden_ios_keyboard_serial(void); // ... and how many frame notifications it has seen
#endif
void eden_ui_tick(void);
int  eden_get_hold_to_act(void);
double eden_platform_now_ms(void);
// Movement.cpp's frame-interval EMA. On web the host page polls it once per rAF; here the
// frame loop does. Without it the normalisation factor is stuck at its seed, which is survivable
// but wrong — and on this target that factor is also what gives walk_dir its magnitude at all.
void eden_movement_tick(void);
int  eden_ui_wants_cursor(void);
int  eden_hud_in_menu(void);
void eden_cycle_fly_mode(void);
void eden_toggle_fly_mode(void);
int  eden_get_fly_mode(void);
void eden_set_block_preview(int on);
int  eden_get_block_preview(void);
void eden_toggle_hide_hud(void);
void eden_take_screenshot(void);
void eden_window_fullscreen_toggle(void);   // WindowState_native.cpp (UX.5)
void eden_cycle_camera_view(void);   // H.12, Settings.cpp
void eden_cycle_build_size(void);    // MB.4, Input.cpp
void eden_gl_context_get_drawable_size(int* width, int* height);
void eden_native_gl_get_letterbox(int* x, int* y, int* w, int* h);

// The keybind model (Stage 5.2), in port/src/seam/Settings.cpp — a SHARED seam file, so this
// is the same table the web build reads. Its codes are USB HID usage IDs, which is exactly what
// SDL_Scancode values are; see the static_asserts below, which are this file's half of that claim.
// Declared in eden_settings.h (QA.19), with eden_settings_menu_back (U.3: Escape over the settings screen).
}
#include "eden_settings.h"
#include "ActiveInput.h"
#include "PadGlyphs.h"
#include "GLDialog.h"
#include "eden_prefs.h"
#include "Hud.h"
#include "BuildTools.h"
#include "MapScreen.h"
#include "ServerMenu.h"
#include "ModMenuScreen.h"
#include "ToolWheel.h"
#include "UseAction.h"
#include "DisplayProfile.h"

// Classes/Globals.h's point space. The engine lays every HUD and menu element out in it, and it is
// DERIVED (window aspect x ui_scale) and can change mid-session — so read it live, never cache it.
extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;

// The Controller page's rows (Settings.cpp). Live values: the player can change them mid-session, so they are
// read per tick, never cached.
extern float eden_gamepad_enabled;
extern float eden_gamepad_look_sensitivity;
extern float eden_gamepad_look_sensitivity_y;
extern float eden_gamepad_invert_look;
extern float eden_gamepad_deadzone;
extern float eden_gamepad_deadzone_right;
extern float eden_gamepad_trigger_point;
extern float eden_gamepad_toggle_crouch;
extern float eden_gamepad_vibration;
extern float eden_gamepad_aim_slowdown;
extern float eden_gamepad_pictures;
extern bool SMALL_BLOCKS_ENABLED;   // Classes/Hud.cpp

namespace {

// ---------------------------------------------------------------------------------------------
// Bindings — eden-keybinds.js's DEFAULT_KEYMAP, transliterated to SDL scancodes
// ---------------------------------------------------------------------------------------------
// Scancodes, not keycodes: they are physical positions, so WASD stays WASD on an AZERTY keyboard,
// which is the same thing `KeyW`/`KeyA` mean in the browser's `event.code`. Using SDL_Keycode here
// would silently make the layout locale-dependent — a class of bug that only ever shows up on
// someone else's machine.
enum Action {
    A_FORWARD, A_BACK, A_LEFT, A_RIGHT, A_SPRINT, A_WALK,
    A_JUMP, A_FLYDOWN, A_CROUCH, A_COUNT
};

bool g_down[A_COUNT] = {false};       // the keyboard's
bool g_padHolds[A_COUNT] = {false};   // a controller button's; kept apart so neither device lets go of the other's
bool held(int action) { return g_down[action] || g_padHolds[action]; }

// The left stick's contribution, written by gamepad_tick() (far below, next to the rest of the
// pad code) and read by recompute_move() (just below). Declared HERE rather than there so the
// read site needs no forward declaration — an `extern` inside an unnamed namespace is legal but
// reads like two variables, and getting it subtly wrong is a silent "the stick does nothing".
float g_padForward = 0.0f;
float g_padStrafe = 0.0f;
float g_padSpeedMul = 1.0f;

// SDL_Scancode IS the USB HID usage ID, and Settings.cpp's keybind table stores HID usage IDs
// so that one integer means the same physical key in the browser (`event.code`) and here. That
// identity is the whole reason a binding fits in the settings model's int-only persistence — so
// assert it at compile time on a spread of ranges rather than trust a sentence in a comment. An
// SDL that ever renumbered scancodes must break the build, not silently rebind every keyboard.
static_assert((int)SDL_SCANCODE_A == 4,        "SDL scancodes are no longer HID usage IDs");
static_assert((int)SDL_SCANCODE_W == 26,       "SDL scancodes are no longer HID usage IDs");
static_assert((int)SDL_SCANCODE_1 == 30,       "SDL scancodes are no longer HID usage IDs");
static_assert((int)SDL_SCANCODE_ESCAPE == 41,  "SDL scancodes are no longer HID usage IDs");
static_assert((int)SDL_SCANCODE_SPACE == 44,   "SDL scancodes are no longer HID usage IDs");
static_assert((int)SDL_SCANCODE_UP == 82,      "SDL scancodes are no longer HID usage IDs");
static_assert((int)SDL_SCANCODE_LCTRL == 224,  "SDL scancodes are no longer HID usage IDs");
static_assert((int)SDL_SCANCODE_RALT == 230,   "SDL scancodes are no longer HID usage IDs");

// ---------------------------------------------------------------------------------------------
// The model -> this file's dispatch, resolved once
// ---------------------------------------------------------------------------------------------
// Until Stage 5.2 this was a `switch (sc)` over hard-coded scancodes in two places (a continuous
// one here and a one-shot one in the KEY_DOWN handler), transliterated by hand from
// eden-keybinds.js. Both are gone: the bindings live in the shared table, and this file only says
// what each ACTION does. Resolution is BY NAME, never by assuming the table's row order — the
// table is append-friendly on purpose and its indexes are not API.
constexpr int kMaxModelActions = 64;
int  g_contAction[kMaxModelActions];   // model row -> Action, or -1
int  g_miHotbar[9];
int  g_miConsole = -1, g_miChat = -1, g_miChatCmd = -1, g_miServerMenu = -1;   // MP.7
int  g_miMenu = -1, g_miBlockPicker = -1, g_miColorPicker = -1, g_miFireTool = -1;
int  g_miMap = -1, g_miTools = -1, g_miToolsUndo = -1, g_miToolsRedo = -1, g_miToolsMove = -1, g_miToolsPolygon = -1, g_miToolsOut = -1, g_miToolsIn = -1,
     g_miToolsTurn = -1, g_miToolsFlip = -1, g_miToolsPlace = -1;
int  g_miUse = -1, g_miFlyToggle = -1, g_miBlockPreview = -1, g_miHideHud = -1, g_miScreenshot = -1, g_miCameraView = -1, g_miFullscreen = -1, g_miBuildSize = -1;
bool g_modelResolved = false;

void resolve_model(void) {
    if (g_modelResolved) return;
    g_modelResolved = true;
    for (int i = 0; i < kMaxModelActions; ++i) g_contAction[i] = -1;
    // Continuous actions: a held STATE, tracked in g_down[] and read by recompute_move()/tick().
    static const struct { const char* action; int act; } kCont[] = {
        { "moveForward", A_FORWARD }, { "moveBack",  A_BACK  },
        { "moveLeft",    A_LEFT    }, { "moveRight", A_RIGHT },
        { "sprint",      A_SPRINT  }, { "walk",      A_WALK  },
        { "jump",        A_JUMP    }, { "flyDown",   A_FLYDOWN },
        { "crouch",      A_CROUCH  },
    };
    for (const auto& e : kCont) {
        const int i = eden_keybind_index(e.action);
        if (i >= 0 && i < kMaxModelActions) g_contAction[i] = e.act;
    }
    // One-shot actions: an EDGE, dispatched at the keydown site.
    g_miMenu         = eden_keybind_index("menu");
    g_miConsole      = eden_keybind_index("console");
    g_miChat         = eden_keybind_index("chat");
    g_miChatCmd      = eden_keybind_index("chatCommand");
    g_miServerMenu   = eden_keybind_index("serverMenu");
    g_miBlockPicker  = eden_keybind_index("blockPicker");
    g_miColorPicker  = eden_keybind_index("colorPicker");
    g_miFireTool     = eden_keybind_index("fireTool");
    g_miUse          = eden_keybind_index("use");
    g_miMap          = eden_keybind_index("map");
    g_miTools        = eden_keybind_index("buildTools");
    g_miToolsUndo    = eden_keybind_index("toolsUndo");
    g_miToolsRedo    = eden_keybind_index("toolsRedo");
    g_miToolsMove    = eden_keybind_index("toolsMove");
    g_miToolsPolygon = eden_keybind_index("toolsPolygon");
    g_miToolsOut     = eden_keybind_index("toolsOut");
    g_miToolsIn      = eden_keybind_index("toolsIn");
    g_miToolsTurn    = eden_keybind_index("toolsTurn");
    g_miToolsFlip    = eden_keybind_index("toolsFlip");
    g_miToolsPlace   = eden_keybind_index("toolsPlace");
    g_miFlyToggle    = eden_keybind_index("flyToggle");
    g_miBlockPreview = eden_keybind_index("blockPreview");
    g_miHideHud      = eden_keybind_index("hideHud");
    g_miScreenshot   = eden_keybind_index("screenshot");
    g_miFullscreen   = eden_keybind_index("fullscreen");   // UX.5
    g_miCameraView   = eden_keybind_index("cameraView");
    g_miBuildSize    = eden_keybind_index("buildSize");   // MB.4
    // Resolved one by one rather than as "hotbar1 + n": the table's rows happen to be contiguous
    // today and nothing promises they stay that way.
    for (int n = 0; n < 9; ++n) {
        char name[16];
        std::snprintf(name, sizeof(name), "hotbar%d", n + 1);
        g_miHotbar[n] = eden_keybind_index(name);
    }
}

// `mi` is a model row; -1 if it is not one of the continuous nine.
int continuous_action(int mi) {
    return (mi >= 0 && mi < kMaxModelActions) ? g_contAction[mi] : -1;
}

// ---------------------------------------------------------------------------------------------
// Mouse / pointer state
// ---------------------------------------------------------------------------------------------
bool g_relativeMouse = false;
bool g_haveWindow = false;
SDL_Window* g_window = nullptr;

// THE iOS DEVICE PASS'S "ONE TAP BREAKS A BLOCK IN TWO PLACES AT ONCE", and half of "the joystick
// is broken" (STATUS §2.0.12). SDL_HINT_TOUCH_MOUSE_EVENTS defaults to "1" on every platform, so
// **every finger also arrives a second time as a mouse** — down/motion/up with
// `which == SDL_TOUCH_MOUSEID`. On a desktop leg that is invisible (there are no fingers) and in
// --touch-selftest it is invisible too (SDL_PushEvent synthesises nothing), which is why four
// green CI jobs and a passing gate said nothing about it. On a device it means:
//   * a tap mines/builds where the finger landed (the touch path) AND at the crosshair (the mouse
//     path's hold-to-act, because while playing `g_relativeMouse` is true) — two edits, one tap;
//   * dragging the on-screen joystick also feeds eden_apply_look_delta, so the camera swings
//     while you are trying to walk.
// The hint is turned off in main() as well, but a hint is a request and this is the assertion: a
// mouse event that is really a finger has already been handled by the finger path, and the reverse
// (SDL_MOUSE_TOUCHID, a mouse pretending to be a finger) would double the desktop path the same
// way if SDL_HINT_MOUSE_TOUCH_EVENTS were ever switched on.
bool is_synthetic_mouse(SDL_MouseID which) { return which == SDL_TOUCH_MOUSEID; }
bool is_synthetic_finger(SDL_TouchID which) { return which == SDL_MOUSE_TOUCHID; }

// ---------------------------------------------------------------------------------------------
// Hold-to-mine/build — a transliteration of public/eden-input.js's holdAct* state machine
// ---------------------------------------------------------------------------------------------
// **Mining is a per-TAP action in this engine, not a per-hold one.** Input.cpp's tap-mine/build
// fires on M_DOWN and then M_RELEASE, so one begin held down forever removes at most one block's
// worth of progress. The web host answers that with a repeating pulse — fire immediately on
// mousedown, then after a ~250 ms initial delay repeat on a ~200 ms period, **each repeat spending
// one frame in "begin" and the next in "end"** so the pair always straddles an engine tick
// (rule 2). A first native attempt held a single begin instead, and the symptom was exactly what
// you would expect if you did not know the above: the click registered (hud->mode became
// MODE_MINE) and the block simply never broke, on about half of runs.
//
// The numbers and the structure are eden-input.js's, not new ones — including honouring the
// `hold_to_act` setting, which when off makes a press exactly one shot.
constexpr double kHoldInitialDelayMs = 250.0;
constexpr double kHoldRepeatPeriodMs = 200.0;

struct HoldAction {
    bool active = false;
    bool isBuild = false;
    bool pendingEnd = false;
    bool firstFireDone = false;
    double nextFireAtMs = 0.0;
};
HoldAction g_hold;

// eden_set_jump is a synthetic touch held on the jump button's rect, so it has the same
// straddle-a-tick requirement.
int  g_jumpFrames = 0;

// A GL text field has the keyboard, and the bytes waiting for it (see "Text input" below).
bool        g_textActive = false;
std::string g_textQueue;

// Lets go of everything the keyboard and mouse are holding: the hold-to-act pulse (closing an
// outstanding begin), every continuous key, the jump touch. Called when a GL text field takes the
// keyboard: from then on the field swallows key-downs AND the mouse is out of capture, so the
// releases that would have ended these never reach the game. Found the hard way (D.4b, the user on
// the Mac): a right-click that opened the sign prompt left the build pulse running, so the prompt
// re-opened every 200 ms, and a key held at the time kept walking the player after it closed.
void release_held_input() {
    if (g_hold.active) {
        if (g_hold.pendingEnd) eden_click_end(g_hold.isBuild ? 1 : 0);
        g_hold = HoldAction{};
    }
    for (int a = 0; a < A_COUNT; ++a) g_down[a] = g_padHolds[a] = false;
    BuildTools::letGo(BuildTools::BY_KEY);
    if (g_jumpFrames <= 0) eden_set_jump(0);   // else the tick's deferred end does it
}

// The mouse identity the menu path uses. Negative on purpose: EdenTouch::isReal (Input.h) is
// "identity >= 0", which is how engine code (Hud.cpp, Joystick.cpp) tells a real touchscreen gesture
// from one this layer manufactures. Matches Input.cpp's own MOUSE_IDENTITY convention.
constexpr int kMouseIdentity = -20;

// TOUCH (Phase N Stage 4.3, first half — the SDL translator). `eden_input_pointer_event` takes an
// `int` identity and SDL_FingerID is a Uint64 that is not small and not dense, so fingers get a
// slot rather than a cast: a cast can alias two live fingers onto one slot (and, on the mouse's
// value, onto the mouse), which the shared touch core would read as one pointer teleporting.
//
// Eight slots, because the engine's own touch table (Classes/Input.h) is finite and nobody plays
// a voxel game with nine fingers. A ninth finger is DROPPED rather than given a recycled slot —
// silently reusing one is how a stuck touch happens, and Input.cpp's header is emphatic about
// that class of bug.
constexpr int kMaxFingers = 8;
SDL_FingerID g_fingerSlot[kMaxFingers] = {0};

int finger_slot(SDL_FingerID id, bool acquire) {
    for (int i = 0; i < kMaxFingers; ++i) if (g_fingerSlot[i] == id) return i;
    if (!acquire) return -1;
    for (int i = 0; i < kMaxFingers; ++i) {
        if (g_fingerSlot[i] == 0) { g_fingerSlot[i] = id; return i; }
    }
    return -1;
}

void finger_release(SDL_FingerID id) {
    for (int i = 0; i < kMaxFingers; ++i) if (g_fingerSlot[i] == id) { g_fingerSlot[i] = 0; return; }
}

// Window pixels -> the engine's POINT space. The browser does this with getBoundingClientRect();
// here the drawable size is the box. It must be recomputed per event rather than cached, because
// the point space is derived and moves with the window (web/CLAUDE.md's display-profile rule).
// Window coordinates -> the engine's point space, THROUGH THE LETTERBOX.
//
// Phase N Stage 4.3: this used to scale the window's full size onto the point space, which is only
// right when the rendered box IS the whole window. Since the box is now fitted to the engine's
// aspect (src/seam/DisplayMode_native.cpp), a touch has to be measured against the box — otherwise
// every coordinate is stretched by exactly the ratio the letterbox exists to remove, which is what
// an iPad Air 2 reported as "switches don't respond to touch at all".
//
// A point outside the box (a tap on a black bar) maps outside the point space, which is correct:
// the engine's hit tests will find nothing there, which is what is under the finger.
void window_to_point(float px, float py, float* ox, float* oy) {
    int bx = 0, by = 0, bw = 0, bh = 0;
    eden_native_gl_get_letterbox(&bx, &by, &bw, &bh);
    if (bw <= 0 || bh <= 0) { *ox = px; *oy = py; return; }

    // The box is in PIXELS and SDL reports the pointer in POINTS, so convert the box into points
    // with the window's own pixel/point ratio rather than assuming a scale factor.
    int ww = 0, wh = 0, pw = 0, ph = 0;
    if (g_window) {
        SDL_GetWindowSize(g_window, &ww, &wh);
        SDL_GetWindowSizeInPixels(g_window, &pw, &ph);
    }
    float sx = (pw > 0 && ww > 0) ? (float)pw / (float)ww : 1.0f;
    float sy = (ph > 0 && wh > 0) ? (float)ph / (float)wh : 1.0f;
    if (sx <= 0.0f) sx = 1.0f;
    if (sy <= 0.0f) sy = 1.0f;

    const float boxX = (float)bx / sx, boxY = (float)by / sy;
    const float boxW = (float)bw / sx, boxH = (float)bh / sy;
    if (boxW <= 0.0f || boxH <= 0.0f) { *ox = px; *oy = py; return; }

    *ox = (px - boxX) / boxW * SCREEN_WIDTH;
    *oy = (py - boxY) / boxH * SCREEN_HEIGHT;
}

// ---------------------------------------------------------------------------------------------
// Input in use (ActiveInput.h)
// ---------------------------------------------------------------------------------------------
int g_activeInput = -1;                  // EdenActiveInput, or -1 before any input
constexpr float  kNudgePx = 8.0f;        // a mouse moved less than this, in one go, was only bumped
constexpr Uint64 kNudgeGapMs = 250;
constexpr Uint64 kCaptureQuietMs = 200;
float  g_mouseTravel = 0.0f;
Uint64 g_mouseLastMs = 0;
Uint64 g_mouseQuietUntilMs = 0;          // changing capture warps the cursor, which arrives as motion

void use_input(int input) {
    g_activeInput = input;
    g_mouseTravel = 0.0f;
}

void note_mouse_motion(float dx, float dy) {
    if (g_activeInput == EDEN_INPUT_KEYS) return;
    const Uint64 now = SDL_GetTicks();
    if (now < g_mouseQuietUntilMs) return;
    if (now - g_mouseLastMs > kNudgeGapMs) g_mouseTravel = 0.0f;
    g_mouseLastMs = now;
    g_mouseTravel += std::sqrt(dx * dx + dy * dy);
    if (g_mouseTravel < kNudgePx) return;
    eden_ui_focus_key(9);                // K_POINTER: the focus ring goes, as at a click
    use_input(EDEN_INPUT_KEYS);
}

bool finger_down() {
    for (int i = 0; i < kMaxFingers; ++i) if (g_fingerSlot[i] != 0) return true;
    return false;
}

// The cursor is hidden while a pad is in use. (Mouse-look hides it by itself.)
void sync_cursor() {
    static bool hidden = false;
    const bool want = g_activeInput == EDEN_INPUT_PAD;
    if (!g_haveWindow || want == hidden) return;
    hidden = want;
    if (want) SDL_HideCursor(); else SDL_ShowCursor();
}

void recompute_move() {
    float forward = (g_down[A_FORWARD] ? 1.0f : 0.0f) - (g_down[A_BACK] ? 1.0f : 0.0f);
    float strafe  = (g_down[A_RIGHT] ? 1.0f : 0.0f) - (g_down[A_LEFT] ? 1.0f : 0.0f);
    // 1.3 / 0.5 are eden-input.js's multipliers, not new numbers.
    float speedMul = g_down[A_SPRINT] ? 1.3f : (g_down[A_WALK] ? 0.5f : 1.0f);
    // Fold in the stick. Whichever source is asking for more wins per axis, rather than summing —
    // a summed pair would let "W plus full-forward stick" ask for 2.0, and eden_set_move_input's
    // axes are -1..1 by contract. This is the one place the two sources compose, which is the
    // same guarantee eden-st.html's recomputeMove() gives on web.
    if (std::fabs(g_padForward) > std::fabs(forward)) forward = g_padForward;
    if (std::fabs(g_padStrafe)  > std::fabs(strafe))  strafe  = g_padStrafe;
    if (g_padSpeedMul > speedMul) speedMul = g_padSpeedMul;
    eden_set_move_input(forward, strafe, speedMul);
}

#if defined(EDEN_PLATFORM_ANDROID)
constexpr Uint32 kCommandLift = 0x8002, kCommandPlaying = 0x8003, kCommandKeyboard = 0x8004;   // EmodActivity.COMMAND_*
#endif

// Pointer capture. `SDL_SetWindowRelativeMouseMode` is SDL3's spelling, and it incidentally
// resolves the A8 pointer-lock item the web port could never test — browser automation gets
// WrongDocumentError on requestPointerLock(), so only a real human click could ever exercise it
// there. Here it is just an API call.
//
// The predicate is the engine's own: eden_ui_wants_cursor() is true in the menu and in the block/
// colour pickers, false while playing. Driving capture from that (rather than from a key) means
// the cursor appears exactly when something is there to point at.
// NOTE THE SPLIT: `g_relativeMouse` is the LOGICAL mode ("is the mouse driving the camera?"), and
// the SDL capture call is the platform effect of it. They are separated so the logical half is
// still correct with no window at all — which is what makes --input-selftest possible headlessly,
// and is also just the more honest model.
void sync_mouse_capture() {
    // `eden_ui_wants_cursor()` covers the main menu and the block/colour pickers. It deliberately
    // does NOT cover the in-game (ESC) menu, because on web that menu is a DOM overlay
    // (public/eden-pausemenu.js) which releases pointer lock itself. Native's pause menu IS the
    // engine's own GL one — drawn inside the captured window — so without this second term the
    // player opens the menu and then cannot point at it. Found by reading the capture predicate
    // against the native UI rather than by playing, which is the kind of thing a headless
    // self-test cannot catch.
    const bool wantRelative = (eden_ui_wants_cursor() == 0) && (eden_hud_in_menu() == 0);
    if (wantRelative == g_relativeMouse) return;
    g_relativeMouse = wantRelative;
    if (g_haveWindow && g_window) {
        SDL_SetWindowRelativeMouseMode(g_window, wantRelative);
#if defined(EDEN_PLATFORM_ANDROID)
        SDL_SendAndroidMessage(kCommandPlaying, wantRelative);   // no Back gesture from the screen's edges in play
#endif
        g_mouseQuietUntilMs = SDL_GetTicks() + kCaptureQuietMs;
    }
}

// A one-shot HUD tap. Begin and end must straddle a tick (rule 2), so this posts the begin and
// leaves the end to the next tick — same shape as the click path.
int g_pendingHudTapEnd = -1;
int g_pendingHudTapWhich = 0;

void hud_tap(int which) {
    if (g_pendingHudTapEnd >= 0) return;   // one at a time; the engine consumes one per frame
    eden_tap_hud_button_begin(which);
    g_pendingHudTapWhich = which;
    g_pendingHudTapEnd = 2;                // >= 1 engine tick, with a frame of slack
}


// ---------------------------------------------------------------------------------------------
// Controller
// ---------------------------------------------------------------------------------------------
// Which button does what is the eden_padbind_* table (Settings.cpp); what an action does is here. The menus'
// buttons (B, Start, Back) are fixed, so no rebind can lock a player out.
// GLW::Focus::Key's numbers.
enum { kFocusTab = 1, kFocusBackTab, kFocusUp, kFocusDown, kFocusLeft, kFocusRight, kFocusReturn, kFocusSpace, kFocusPointer,
       kFocusPrevTab, kFocusNextTab, kFocusSecond };
float g_uiWheel = 0.0f;                  // rows for the screen's list to scroll by: eden_ui_take_scroll()

SDL_Gamepad* g_pad = nullptr;
SDL_JoystickID g_padId = 0;

constexpr float kLookRate = 225.0f;      // eden_apply_look_delta units/second at full tilt
constexpr float kLookExpo = 2.0f;
constexpr double kMaxLookDtMs = 100.0;   // a long stall must not snap the camera around
constexpr float kTriggerGap = 0.1f;      // a pulled trigger is let go this far below its point, so it can't flutter
constexpr double kDoubleTapMs = 350.0;

static_assert((int)SDL_GAMEPAD_BUTTON_COUNT <= (int)EDEN_PAD_LT, "the trigger codes collide with SDL's buttons");
static_assert(SDL_GAMEPAD_BUTTON_SOUTH == 0 && SDL_GAMEPAD_BUTTON_NORTH == 3 && SDL_GAMEPAD_BUTTON_BACK == 4 &&
              SDL_GAMEPAD_BUTTON_START == 6 && SDL_GAMEPAD_BUTTON_LEFT_STICK == 7 && SDL_GAMEPAD_BUTTON_LEFT_SHOULDER == 9 &&
              SDL_GAMEPAD_BUTTON_DPAD_UP == 11 && SDL_GAMEPAD_BUTTON_DPAD_RIGHT == 14 && SDL_GAMEPAD_BUTTON_MISC1 == 15 &&
              SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 == 16 && SDL_GAMEPAD_BUTTON_TOUCHPAD == 20,
              "SDL's button numbers changed: stored bindings would move");

double g_padLastLookMs = 0.0;
bool g_padPrev[EDEN_PAD_CODES] = {false};   // by code: every button, and the triggers past their point
int  g_padTool = -1;                     // the mine (0) or build (1) action that owns g_hold, or -1
bool g_padPushed[2] = {false};           // left stick, right stick: out of rest last frame
bool g_padSprint = false;                // press to sprint, until the stick is let go
bool g_padCrouch = false;                // Toggle crouch: standing or crouched
double g_padLastJumpMs = 0.0;            // the last press of jump, for the double-tap
bool g_padLost = false;                  // the pad in use went away: pause, once the game can

// The tool wheel: its button opens it. Let go of sooner than this, it stays open; held longer, letting go takes the aim.
constexpr double kWheelHoldMs = 200.0;
constexpr float kWheelPush = 0.5f;       // how far the stick is pushed to aim
constexpr double kWheelKeepMs = 150.0;   // the aim outlives the stick's spring back to the middle: flick, then let go
constexpr double kWheelLookMs = 300.0;   // after it closes, a stick not yet back at rest does not turn the view for this long
double g_padWheelMs = 0.0;               // when the press that opened it began, 0 = let go of (or no wheel)
double g_padAimMs = 0.0;                 // the last time the stick aimed
double g_padLookAfterMs = 0.0;           // the stick turns nothing until then, or until it has been at rest

// Aim slowdown: as the crosshair reaches a new target, turning drops by kSlowMost and is back to full speed kSlowMs later.
constexpr float  kSlowMost = 0.4f;
constexpr double kSlowMs = 150.0;
constexpr float  kSlowTilt = 0.5f;       // none at full tilt (turning around, not aiming), all of it from this tilt down
int    g_padTarget[4];                   // what the crosshair was on (eden_crosshair_target)
bool   g_padAiming = false;              // g_padTarget is known: the stick was already turning last frame
double g_padSlowMs = 0.0;                // when the crosshair last reached a new one

double g_rumbleEndMs = 0.0;              // the vibration under way, and how strong it is
float  g_rumbleLevel = 0.0f;
bool   g_rumblePaused = false;           // the app is not running frames

constexpr double kNavFirstMs = 400.0, kNavRepeatMs = 100.0;   // a held direction in a menu
constexpr float kNavPush = 0.5f, kNavKeep = 0.35f;            // how far the stick is pushed to move, and to go on moving
constexpr float kScrollRate = 18.0f;                          // rows a second at full tilt
int    g_padNav = 0;                     // the direction held (kFocusUp...), 0 = none
double g_padNavNextMs = 0.0;             // when it moves the highlight again

bool gamepad_on() { return g_pad != nullptr && eden_gamepad_enabled != 0.0f; }

float axis01(SDL_GamepadAxis a) {
    // SDL reports sticks as -32768..32767 and triggers as 0..32767.
    return (float)SDL_GetGamepadAxis(g_pad, a) / 32767.0f;
}

// Radial deadzone with rescaling, applied to a stick as a PAIR. Per-axis deadzones notch the
// diagonals; rescaling keeps full speed reachable at the deadzone edge.
void apply_deadzone(float x, float y, float dz, float* ox, float* oy, float* omag) {
    const float mag = std::sqrt(x * x + y * y);
    if (mag <= dz || mag <= 0.0f) { *ox = *oy = *omag = 0.0f; return; }
    float scaled = (mag - dz) / (1.0f - dz);
    if (scaled > 1.0f) scaled = 1.0f;
    const float k = scaled / mag;
    *ox = x * k;
    *oy = y * k;
    *omag = scaled;
}

// A held action. Set on a press, never from the level: a button still down when a menu closes is not a new press.
// Jump also owns a synthetic touch (eden_set_jump), which tick() ends itself while g_jumpFrames is still counting.
void pad_hold(int action, bool down) {
    if (down == g_padHolds[action]) return;
    g_padHolds[action] = down;
    if (action != A_JUMP) return;
    if (down) { eden_set_jump(1); g_jumpFrames = 2; }
    else if (g_jumpFrames <= 0 && !held(A_JUMP)) eden_set_jump(0);
}

// Crouch from the controller works on foot only: flying, its button is usually Fly down too. A toggled crouch
// ends when another input takes over, which has no button to end it with.
bool pad_crouching() {
    const bool flying = eden_get_fly_mode() != 0;
    if (flying || eden_gamepad_toggle_crouch == 0.0f || g_activeInput != EDEN_INPUT_PAD || eden_world_loading()) g_padCrouch = false;
    return g_padCrouch || (!flying && eden_gamepad_toggle_crouch == 0.0f && g_padHolds[A_CROUCH]);
}

void pad_rumble_stop() {
    if (g_rumbleEndMs <= 0.0) return;
    g_rumbleEndMs = 0.0;
    if (g_pad) SDL_RumbleGamepad(g_pad, 0, 0, 0);
}

// How much of its speed a look at this tilt keeps, 1 = all. It only ever scales a turn the stick asked for.
float pad_aim_speed(float mag, double now) {
    const float fine = std::min((1.0f - mag) / (1.0f - kSlowTilt), 1.0f);
    if (eden_gamepad_aim_slowdown == 0.0f || fine <= 0.0f || eden_world_loading()) { g_padAiming = false; return 1.0f; }
    int target[4];
    eden_crosshair_target(target);
    const bool none = target[0] == -1 && target[1] == -1;
    if (g_padAiming && !none && std::memcmp(target, g_padTarget, sizeof(target))) g_padSlowMs = now;
    std::memcpy(g_padTarget, target, sizeof(target));
    g_padAiming = true;
    const double left = 1.0 - (now - g_padSlowMs) / kSlowMs;
    return g_padSlowMs > 0.0 && left > 0.0 ? 1.0f - kSlowMost * fine * (float)left : 1.0f;
}

void pad_end_tool() {
    if (g_padTool < 0) return;
    if (g_hold.active) {
        if (g_hold.pendingEnd) eden_click_end(g_hold.isBuild ? 1 : 0);
        g_hold = HoldAction{};
    }
    g_padTool = -1;
}

// Let go of the sticks, the held buttons and a held mine / build pulse, and stop vibrating.
void gamepad_drop_holds() {
    pad_rumble_stop();
    g_padAiming = false;
    for (int a = 0; a < A_COUNT; ++a) pad_hold(a, false);
    pad_end_tool();
    BuildTools::letGo(BuildTools::BY_PAD);
    g_padForward = g_padStrafe = 0.0f;
    g_padSpeedMul = 1.0f;
    g_padSprint = false;
    g_padLastJumpMs = 0.0;
    g_padLastLookMs = 0.0;
    ToolWheel::close();
    g_padWheelMs = 0.0;
}

// Fires on disconnect and when *Use controller* goes off: leaving a stick latched behind a
// closed menu is the same stuck-input bug Input.cpp's header warns about for touches.
void gamepad_release_all() {
    for (bool& p : g_padPrev) p = false;
    for (bool& p : g_padPushed) p = false;
    gamepad_drop_holds();
    if (g_activeInput == EDEN_INPUT_PAD) use_input(-1);
}

void gamepad_open(SDL_JoystickID id) {
    if (g_pad) return;                        // first pad wins
    SDL_Gamepad* p = SDL_OpenGamepad(id);
    if (!p) return;
    g_pad = p;
    g_padId = id;
    const char* name = SDL_GetGamepadName(p);
    std::fprintf(stderr, "[eden-input] gamepad connected: %s\n", name ? name : "?");
}

void gamepad_close(SDL_JoystickID id) {
    if (!g_pad || id != g_padId) return;
    const bool inUse = g_activeInput == EDEN_INPUT_PAD;
    gamepad_release_all();
    SDL_CloseGamepad(g_pad);
    g_pad = nullptr;
    g_padId = 0;
    std::fprintf(stderr, "[eden-input] gamepad disconnected\n");
    // Another pad that was plugged in all along takes over (its ADDED event is long gone).
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) if (ids[i] != id) gamepad_open(ids[i]);
        SDL_free(ids);
    }
    if (!inUse) return;
    if (g_pad) use_input(EDEN_INPUT_PAD);
    else g_padLost = true;
}

// Losing the pad in use pauses the game (a multiplayer world runs on under the menu).
void gamepad_lost_tick() {
    if (!g_padLost || g_pendingHudTapEnd >= 0 || eden_world_loading()) return;
    const int step = eden_pad_lost_step();
    if (step == 2) return;               // a picker is closing: ask again
    if (step == 1) hud_tap(0);
    g_padLost = false;
}

// A press, or a stick leaving its rest, makes the pad the input in use. Edges, so a stick that rests outside its
// deadzone does not take over again and again. A finger on the glass keeps touch: the on-screen stick it may be
// holding must see its release.
void gamepad_note_use(const bool* down, const bool* was) {
    bool used = false;
    for (int c = 0; c < EDEN_PAD_CODES; ++c) used = used || (down[c] && !was[c]);
    const bool pushed[2] = {
        std::hypot(axis01(SDL_GAMEPAD_AXIS_LEFTX), axis01(SDL_GAMEPAD_AXIS_LEFTY)) > eden_gamepad_deadzone,
        std::hypot(axis01(SDL_GAMEPAD_AXIS_RIGHTX), axis01(SDL_GAMEPAD_AXIS_RIGHTY)) > eden_gamepad_deadzone_right,
    };
    for (int i = 0; i < 2; ++i) {
        used = used || (pushed[i] && !g_padPushed[i]);
        g_padPushed[i] = pushed[i];
    }
    if (used && !finger_down()) use_input(EDEN_INPUT_PAD);
}

// The actions that act once per press. HUD taps go through the real buttons' rects, as the keyboard's do.
const struct { const char* action; void (*run)(); } kPadOneShots[] = {
    { "menu",         [] { hud_tap(0); } },
    { "toolMenu",     [] { eden_open_tool_menu(); } },
    { "blockPicker",  [] { hud_tap(1); } },
    { "colorPicker",  [] { hud_tap(2); } },
    { "fireTool",     [] { hud_tap(7); } },
    { "use",          [] { UseAction::press(); } },
    { "pickBlock",    [] { eden_pick_block_at_crosshair(); } },
    { "buildSize",    [] { if (SMALL_BLOCKS_ENABLED) eden_cycle_build_size(); } },   // off: no toast about it
    { "hotbarPrev",   [] { eden_hotbar_scroll(-1); } },
    { "hotbarNext",   [] { eden_hotbar_scroll(1); } },
    { "flyToggle",    [] { eden_cycle_fly_mode(); } },
    { "cameraView",   [] { eden_cycle_camera_view(); } },
    { "chat",         [] { eden_chat_open(0); } },
    { "serverMenu",   [] { ServerMenu::toggle(); } },
    { "console",      [] { eden_console_menu_toggle(); } },
    { "hideHud",      [] { eden_toggle_hide_hud(); } },
    { "screenshot",   [] { eden_take_screenshot(); } },
    { "blockPreview", [] { eden_set_block_preview(eden_get_block_preview() ? 0 : 1); } },
    { "buildTools",   [] { BuildTools::toggle(); } },
    { "map",          [] { MapScreen::toggle(); } },
};
// In Select mode these mean something else; Out and In are held (gamepad_tick).
const struct { const char* action; void (*run)(); } kPadTools[] = {
    { "use",          [] { BuildTools::press(BuildTools::HERE); } },
    { "pickBlock",    [] { BuildTools::press(BuildTools::UNDO); } },
    { "cameraView",   [] { BuildTools::press(BuildTools::pasting() ? BuildTools::TURN : BuildTools::MOVE); } },
    { "hotbarPrev",   [] { BuildTools::moveFocus(-1); } },
    { "hotbarNext",   [] { BuildTools::moveFocus(1); } },
    { "toolMenu",     [] { BuildTools::pressFocus(); } },
};
const struct { const char* action; int held; } kPadNudges[] = { { "chat", BuildTools::OUT }, { "fireTool", BuildTools::IN } };

// B, Start and Back over a menu or a picker: what Escape does there, then close the pause menu or
// the picker. No pad button taps the HUD in one: that would press a button hidden under the screen.
void gamepad_menu_back() {
    if (g_textActive) { g_textQueue += '\x1b'; return; }   // the field's cancel first, as the key does
    if (eden_menu_back()) return;
    if (eden_hud_in_menu()) hud_tap(0);
    else eden_picker_close();
}

// Android's Back button or gesture. It arrives as the AC_BACK key; other platforms' keyboards have that key too, and
// there it is an ordinary, bindable one.
#if defined(EDEN_PLATFORM_ANDROID)
bool g_systemBack = true;
#else
bool g_systemBack = false;   // --input-selftest turns it on
#endif
int g_backLeaves = 0;        // times Back asked to leave the app

// What Escape does, whatever the menu key is bound to; on the home screen it leaves the app.
void back_button() {
    if (eden_keybind_capture_feed((int)SDL_SCANCODE_ESCAPE)) return;
    if (g_textActive) { g_textQueue += '\x1b'; return; }
    if (eden_menu_back()) return;
    if (eden_menu_at_home()) {
        ++g_backLeaves;
        std::fprintf(stderr, "[eden-input] Back on the home screen: leaving the app\n");
        if (g_window) SDL_MinimizeWindow(g_window);
        return;
    }
    if (eden_hud_in_menu() || !eden_ui_wants_cursor()) hud_tap(0);   // the pause menu, both ways
    else eden_picker_close();
}

// The D-pad or the left stick as one of four directions, 0 = neither.
int pad_direction(const bool* down) {
    if (down[SDL_GAMEPAD_BUTTON_DPAD_UP])    return kFocusUp;
    if (down[SDL_GAMEPAD_BUTTON_DPAD_DOWN])  return kFocusDown;
    if (down[SDL_GAMEPAD_BUTTON_DPAD_LEFT])  return kFocusLeft;
    if (down[SDL_GAMEPAD_BUTTON_DPAD_RIGHT]) return kFocusRight;
    const float x = axis01(SDL_GAMEPAD_AXIS_LEFTX), y = axis01(SDL_GAMEPAD_AXIS_LEFTY);
    const int d = std::fabs(x) > std::fabs(y) ? (x < 0 ? kFocusLeft : kFocusRight) : (y < 0 ? kFocusUp : kFocusDown);
    return std::max(std::fabs(x), std::fabs(y)) > (d == g_padNav ? kNavKeep : kNavPush) ? d : 0;
}

// The highlight's step this frame, 0 = none. Outside a menu the direction is only noted, so a stick still pushed
// from walking moves nothing in the menu that opens.
int pad_navigate(const bool* down, bool menu, double now) {
    const int d = pad_direction(down);
    if (!menu) { g_padNav = d; g_padNavNextMs = 1e300; return 0; }
    if (d != g_padNav) { g_padNav = d; g_padNavNextMs = now + kNavFirstMs; return d; }
    if (!d || now < g_padNavNextMs) return 0;
    g_padNavNextMs = now + kNavRepeatMs;
    return d;
}

// A menu with the pad: everything goes through GLW::Focus. The block and colour pickers also take LT / RT (page)
// and X (into the slot), and LB / RB switch between the two; anywhere else X is the screen's second action (Focus::hint).
void gamepad_menu_tick(const bool* down, const bool* was, double now, double dtMs) {
    const auto pressed = [&](int b) { return down[b] && !was[b]; };
    if (MapScreen::isOpen() && !ModMenuScreen::isOpen() && !GLDialog::active()) {   // the stick and the D-pad move the map; A goes through Focus as elsewhere
        pad_navigate(down, false, now);
        float x = 0.0f, y = 0.0f, mag = 0.0f;
        apply_deadzone(axis01(SDL_GAMEPAD_AXIS_LEFTX), axis01(SDL_GAMEPAD_AXIS_LEFTY), eden_gamepad_deadzone, &x, &y, &mag);
        x += (float)(down[SDL_GAMEPAD_BUTTON_DPAD_RIGHT] - down[SDL_GAMEPAD_BUTTON_DPAD_LEFT]);
        y += (float)(down[SDL_GAMEPAD_BUTTON_DPAD_DOWN] - down[SDL_GAMEPAD_BUTTON_DPAD_UP]);
        if (eden_pad_in_use()) MapScreen::steer(x, -y, (float)(down[EDEN_PAD_RT] - down[EDEN_PAD_LT]), (float)(dtMs / 1000.0));
        if (pressed(SDL_GAMEPAD_BUTTON_EAST) || pressed(SDL_GAMEPAD_BUTTON_START) || pressed(SDL_GAMEPAD_BUTTON_BACK)) gamepad_menu_back();
        else if (pressed(SDL_GAMEPAD_BUTTON_SOUTH)) eden_ui_focus_key(kFocusSpace);
        else if (pressed(SDL_GAMEPAD_BUTTON_WEST)) { if (MapScreen::spot(NULL, NULL)) eden_ui_focus_key(kFocusSecond); else MapScreen::toPlayer(); }
        else if (pressed(SDL_GAMEPAD_BUTTON_NORTH)) MapScreen::places();
        return;
    }
    const int step = pad_navigate(down, eden_pad_in_use() != 0, now);
    if (step) eden_ui_focus_key(step);
    if (pressed(SDL_GAMEPAD_BUTTON_EAST) || pressed(SDL_GAMEPAD_BUTTON_START) || pressed(SDL_GAMEPAD_BUTTON_BACK))
        gamepad_menu_back();
    else if (pressed(SDL_GAMEPAD_BUTTON_SOUTH))          eden_ui_focus_key(kFocusSpace);
    else if (pressed(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) || pressed(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) {
        if (GLDialog::active() || !eden_picker_switch())
            eden_ui_focus_key(pressed(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ? kFocusPrevTab : kFocusNextTab);
    }
    else if (pressed(SDL_GAMEPAD_BUTTON_NORTH) && !eden_hud_in_menu())
        eden_picker_close();             // Y opened it, by default
    else if (pressed(SDL_GAMEPAD_BUTTON_WEST))           { if (!eden_picker_assign()) eden_ui_focus_key(kFocusSecond); }
    else if (pressed(EDEN_PAD_LT))                       eden_picker_page_step(-1);
    else if (pressed(EDEN_PAD_RT))                       eden_picker_page_step(1);
    float rx = 0.0f, ry = 0.0f, rmag = 0.0f;
    apply_deadzone(axis01(SDL_GAMEPAD_AXIS_RIGHTX), axis01(SDL_GAMEPAD_AXIS_RIGHTY), eden_gamepad_deadzone_right, &rx, &ry, &rmag);
    if (ry != 0.0f && eden_pad_in_use() && eden_ui_focus_scrolls()) g_uiWheel -= ry * rmag * kScrollRate * (float)(dtMs / 1000.0);
}

// The tool wheel (docs/ui.md "Tool wheel"). true = it has the stick, the hand and the buttons this frame, the one it
// closes in too. `press` / `held`: its own button.
bool pad_wheel_tick(bool press, bool held, bool take, bool cancel, float x, float y, float mag, double now) {
    if (!ToolWheel::isOpen()) {
        if (!press || !eden_pad_in_use() || !ToolWheel::canOpen()) return false;
        ToolWheel::open();
        pad_end_tool();
        BuildTools::letGo(BuildTools::BY_PAD);
        g_padWheelMs = now;
        g_padAimMs = 0.0;
        return true;
    }
    if (mag >= kWheelPush) { ToolWheel::aim(x, y); g_padAimMs = now; }
    else if (now - g_padAimMs > kWheelKeepMs) ToolWheel::aim(0.0f, 0.0f);
    const bool letGo = g_padWheelMs > 0.0 && !held, flicked = letGo && now - g_padWheelMs >= kWheelHoldMs;
    if (letGo) g_padWheelMs = 0.0;
    if (cancel || press || !eden_pad_in_use() || !ToolWheel::canOpen()) ToolWheel::close();   // or another input took over
    else if (take || flicked) ToolWheel::choose();
    if (!ToolWheel::isOpen()) { g_padWheelMs = 0.0; g_padLookAfterMs = now + kWheelLookMs; }
    return true;
}

void gamepad_tick() {
    if (!g_pad) return;
    if (!gamepad_on()) { gamepad_release_all(); return; }

    // Read every button once a frame, in menus too, so one still held when a menu closes is not a
    // new press in play.
    bool down[EDEN_PAD_CODES] = {false}, was[EDEN_PAD_CODES];
    std::memcpy(was, g_padPrev, sizeof(was));
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) down[b] = SDL_GetGamepadButton(g_pad, (SDL_GamepadButton)b);
    const auto pulled = [&](SDL_GamepadAxis a, int code) {
        return axis01(a) > eden_gamepad_trigger_point - (was[code] ? kTriggerGap : 0.0f) && axis01(a) > 0.02f;
    };
    down[EDEN_PAD_LT] = pulled(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, EDEN_PAD_LT);
    down[EDEN_PAD_RT] = pulled(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, EDEN_PAD_RT);
    std::memcpy(g_padPrev, down, sizeof(down));
    const auto pressed = [&](int code) { return code >= 0 && down[code] && !was[code]; };

    gamepad_note_use(down, was);
    const double now = eden_platform_now_ms();
    double dtMs = (g_padLastLookMs > 0.0) ? (now - g_padLastLookMs) : 0.0;   // the right stick's: look or scroll
    if (dtMs > kMaxLookDtMs) dtMs = kMaxLookDtMs;
    g_padLastLookMs = now;

    // The Controller page is waiting for a button: it gets the next press, whatever that does elsewhere.
    if (eden_padbind_capture_active() >= 0) {
        gamepad_drop_holds();
        pad_navigate(down, false, now);
        for (int c = 0; c < EDEN_PAD_CODES; ++c) if (pressed(c)) { eden_padbind_capture_feed(c); break; }
        return;
    }

    // The engine's own menus own input while they are up.
    if (eden_ui_wants_cursor() != 0 || eden_hud_in_menu() != 0) {
        gamepad_drop_holds();
        g_padLastLookMs = now;               // (dropped with the holds) the right stick scrolls here
        gamepad_menu_tick(down, was, now, dtMs);
        return;
    }
    pad_navigate(down, false, now);

    // PAD.12: the first time a controller is what's playing, its controls. The press that got here does nothing else.
    if (eden_pad_in_use() && ToolWheel::canOpen() && !GLDialog::active() && !eden_prefs_has("pad_card_v1")) {
        eden_prefs_set_int("pad_card_v1", 1000);
        gamepad_drop_holds();
        eden_pad_card_show();
        return;
    }

    const auto action_down = [&](int i) {
        const int c = eden_padbind_get(i), f = eden_padbind_fixed(i);
        return (c >= 0 && down[c]) || (f >= 0 && down[f]);
    };
    const auto action_pressed = [&](int i) { return pressed(eden_padbind_get(i)) || pressed(eden_padbind_fixed(i)); };

    // --- left stick: move ---
    float sx = 0.0f, sy = 0.0f, smag = 0.0f;
    apply_deadzone(axis01(SDL_GAMEPAD_AXIS_LEFTX), axis01(SDL_GAMEPAD_AXIS_LEFTY),
                   eden_gamepad_deadzone, &sx, &sy, &smag);
    g_padStrafe  = sx;
    g_padForward = -sy;                       // stick Y is +down
    static const int iSprint = eden_padbind_index("sprint");
    g_padSprint = smag > 0.0f && (g_padSprint || action_down(iSprint));
    g_padSpeedMul = g_padSprint ? 1.3f : 1.0f;

    // --- right stick: the tool wheel's while it is open, else look, integrated against real elapsed time ---
    float rx = 0.0f, ry = 0.0f, rmag = 0.0f;
    apply_deadzone(axis01(SDL_GAMEPAD_AXIS_RIGHTX), axis01(SDL_GAMEPAD_AXIS_RIGHTY),
                   eden_gamepad_deadzone_right, &rx, &ry, &rmag);
    static const int iWheel = eden_padbind_index("toolWheel");
    const bool wheel = pad_wheel_tick(action_pressed(iWheel), action_down(iWheel), pressed(SDL_GAMEPAD_BUTTON_SOUTH),
                                      pressed(SDL_GAMEPAD_BUTTON_EAST), rx, ry, rmag, now);
    if (wheel)                                // its buttons are not a jump or a crouch as well
        for (int c : { (int)SDL_GAMEPAD_BUTTON_SOUTH, (int)SDL_GAMEPAD_BUTTON_EAST, eden_padbind_get(iWheel) })
            if (c >= 0 && down[c]) was[c] = true;
    if (rmag <= 0.0f) { g_padLookAfterMs = 0.0; g_padAiming = false; }
    if (!wheel && now >= g_padLookAfterMs && dtMs > 0.0 && rmag > 0.0f) {
        // Scale the MAGNITUDE by the response curve and keep the direction — powf on the pair
        // separately would bend diagonals.
        const float curve = std::pow(rmag, kLookExpo) / rmag;
        const float rate = kLookRate * (float)(dtMs / 1000.0) * curve * pad_aim_speed(rmag, now);
        const float invert = eden_gamepad_invert_look != 0.0f ? -1.0f : 1.0f;
        eden_turn_view(rx * rate * eden_gamepad_look_sensitivity, invert * ry * rate * eden_gamepad_look_sensitivity_y);
    }

    // --- held actions, and what belongs to their press ---
    static const int iJump = eden_padbind_index("jump"), iCrouch = eden_padbind_index("crouch"),
                     iFlyDown = eden_padbind_index("flyDown");
    if (action_pressed(iJump)) {
        const bool twice = g_padLastJumpMs > 0.0 && now - g_padLastJumpMs <= kDoubleTapMs;
        if (twice) eden_toggle_fly_mode();    // nothing unless Allow fly is on
        g_padLastJumpMs = twice ? 0.0 : now;  // a third tap starts over
    }
    if (action_pressed(iCrouch) && eden_gamepad_toggle_crouch != 0.0f) g_padCrouch = !g_padCrouch;
    const struct { int bind, action; } kHeld[] = { {iJump, A_JUMP}, {iCrouch, A_CROUCH}, {iFlyDown, A_FLYDOWN} };
    for (const auto& h : kHeld) {
        if (action_pressed(h.bind)) pad_hold(h.action, true);
        else if (!action_down(h.bind)) pad_hold(h.action, false);
    }

    // --- one-shots ---
    const bool select = BuildTools::active();   // asked once: a press that leaves Select mode is not also its action in play
    if (select && !wheel) {
        for (const auto& n : kPadNudges) {
            const int i = eden_padbind_index(n.action);
            if (action_pressed(i)) BuildTools::hold(n.held, true, BuildTools::BY_PAD);
            else if (!action_down(i)) BuildTools::hold(n.held, false, BuildTools::BY_PAD);
        }
        for (const auto& t : kPadTools) if (action_pressed(eden_padbind_index(t.action))) t.run();
    }
    const auto selects = [](const char* action) {
        for (const auto& n : kPadNudges) if (!std::strcmp(n.action, action)) return true;
        for (const auto& t : kPadTools) if (!std::strcmp(t.action, action)) return true;
        return false;
    };
    for (const auto& o : kPadOneShots) {
        const int i = eden_padbind_index(o.action);
        if (select && selects(o.action)) continue;
        if (action_pressed(i) && (!wheel || !std::strcmp(o.action, "menu"))) o.run();
    }
    if (wheel) return;                       // the hand is being chosen: nothing else changes or uses it
    static const int iHotbar1 = eden_padbind_index("hotbar1");
    for (int n = 0; n < 9; ++n) if (action_pressed(iHotbar1 + n)) eden_hotbar_key(n);

    // --- mine and build, through the MOUSE's hold-to-act machine ---
    // One at a time, and the one that started it is the one that ends it: g_hold ignores a second press while
    // one is held, so without the owner the wrong release would clear it.
    static const int iTool[2] = { eden_padbind_index("mine"), eden_padbind_index("build") };
    if (g_padTool >= 0 && !action_down(iTool[g_padTool])) pad_end_tool();
    for (int t = 0; t < 2 && g_padTool < 0 && !g_hold.active; ++t) {
        if (!action_down(iTool[t])) continue;
        g_padTool = t;
        g_hold = HoldAction{};
        g_hold.active = true;
        g_hold.isBuild = t == 1;
    }
}

}  // namespace

// For Joystick::update (the on-screen stick): while the pad's left stick is pushed, an untouched
// screen stick must not zero the speed it set (PAD.1, B1).
int eden_pad_stick_moving(void) { return g_padForward != 0.0f || g_padStrafe != 0.0f; }

int eden_active_input(void) {
    if (g_activeInput >= 0) return g_activeInput;
    return eden_effective_input_is_touch() ? EDEN_INPUT_TOUCH : EDEN_INPUT_KEYS;
}
int  eden_pad_in_use(void) { return g_activeInput == EDEN_INPUT_PAD; }

// A new vibration replaces the one under way unless it is weaker: a block breaking does not cut an explosion short.
// SDL ends it when its time is up. Menus, a lost pad and Use controller off stop it in gamepad_drop_holds().
void eden_pad_rumble(int what, float amount) {
    static const struct { float low, high; int ms; } kRumbles[] = {   // the heavy motor, the light one
        { 0.15f, 0.35f, 60 },    // EDEN_RUMBLE_BREAK
        { 0.60f, 0.60f, 200 },   // EDEN_RUMBLE_DAMAGE
        { 1.00f, 0.70f, 450 },   // EDEN_RUMBLE_EXPLOSION
    };
    if (!gamepad_on() || !eden_pad_in_use() || g_rumblePaused || eden_gamepad_vibration == 0.0f) return;
    if (eden_ui_wants_cursor() || eden_hud_in_menu()) return;
    const auto& r = kRumbles[what];
    const float k = std::clamp(amount, 0.0f, 1.0f) * (eden_gamepad_vibration == 1.0f ? 0.5f : 1.0f);
    const float level = std::max(r.low, r.high) * k;
    const double now = eden_platform_now_ms();
    if (level <= 0.0f || (now < g_rumbleEndMs && level < g_rumbleLevel)) return;
    g_rumbleEndMs = now + r.ms;
    g_rumbleLevel = level;
    SDL_RumbleGamepad(g_pad, (Uint16)(r.low * k * 65535.0f), (Uint16)(r.high * k * 65535.0f), (Uint32)r.ms);
}
void eden_pad_rumble_pause(int on) {
    g_rumblePaused = on != 0;
    if (on) pad_rumble_stop();
}
// SDL knows the pad by its ids. A face button goes by what is printed on it, which a pad's mapping can say apart
// from its type. An unknown pad, or none, is an Xbox one.
int eden_pad_kind(int code) {
    const int set = (int)eden_gamepad_pictures;
    if (set > 0) return std::min(set, (int)PAD_KINDS) - 1;
    if (!g_pad) return PAD_KIND_XBOX;
    if (code >= SDL_GAMEPAD_BUTTON_SOUTH && code <= SDL_GAMEPAD_BUTTON_NORTH)
        switch (SDL_GetGamepadButtonLabel(g_pad, SDL_GAMEPAD_BUTTON_SOUTH)) {
            case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return PAD_KIND_PLAYSTATION;
            case SDL_GAMEPAD_BUTTON_LABEL_B:     return PAD_KIND_SWITCH;
            default:                             return PAD_KIND_XBOX;
        }
    switch (SDL_GetRealGamepadType(g_pad)) {
        case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return PAD_KIND_PLAYSTATION;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PAD_KIND_SWITCH;
        default: return PAD_KIND_XBOX;
    }
}
int  eden_touch_controls_shown(void) { return eden_profile_touch_chrome() && !eden_pad_in_use(); }
void eden_debug_set_active_input(int input) { use_input(input); }
// iOS always; Linux with Steam's keyboard, or on Wayland with no keyboard attached. SDL has none for Windows or a Mac,
// whatever SDL_HINT_ENABLE_SCREEN_KEYBOARD says.
static int g_screenKeyboard = -1;
int  eden_screen_keyboard(void) { return g_screenKeyboard >= 0 ? g_screenKeyboard : SDL_HasScreenKeyboardSupport() ? 1 : 0; }
void eden_debug_set_screen_keyboard(int on) { g_screenKeyboard = on; }

// For --touch-selftest, and only for it: the mouse hold-to-act slot's state. A touch-synthesised
// mouse button claiming this slot IS the "one tap, two block edits" bug, and there is no other way
// to see it from outside without waiting for a terrain diff.
int eden_native_debug_system_back(int on) { g_systemBack = on != 0; return g_backLeaves; }
int eden_native_input_debug_hold_active(void) { return g_hold.active ? 1 : 0; }

// ---------------------------------------------------------------------------------------------
// Text input (N.4.5) — the platform half of GLW::TextField
// ---------------------------------------------------------------------------------------------
// The engine has had no text entry on any port target: Classes/VKeyboard.mm overlays a UIKit
// UITextField and is seam-excluded everywhere. SDL's text input is the cross-platform answer —
// composed UTF-8 from the OS (dead keys, IMEs, the iOS system keyboard, which SDL_StartTextInput
// raises) — and the field draws itself in GL. This is a byte queue between the two: TEXT_INPUT
// appends, the three editing keys append as control bytes ('\b', '\r', 0x1b), and the field
// drains it once a frame. Kept as OUR flag rather than only SDL_TextInputActive() so the headless
// --text-input-selftest (no window) drives exactly the path a real keyboard does.
namespace {
// C.4: Classes/GLWidgets.h's EDEN_TEXT_KEY_* (that header is Objective-C++; this file is not).
const char kKeyTab = 0x09, kKeyUp = 0x11, kKeyDown = 0x12, kKeyBackTab = 0x13;   // 0x13: Shift-Tab (UX.7)
bool        g_dropGrave = false;        // C.3: see SDL_EVENT_TEXT_INPUT
char        g_dropChat = 0;             // MP.7: the one 't' / '/' the chat key may deliver after the field took focus
float       g_keep[4] = {0, 0, 0, 0};   // eden_text_input_keep_visible(), point space
float       g_kbOverride = -2.0f;       // C.4: --ui-selftest / --shot's fake keyboard top; -2 = none
#if defined(EDEN_PLATFORM_MOBILE)
Uint64      g_textStartMs = 0;          // C.4: when text input last started, and the observer's
unsigned    g_textStartSerial = 0;      //      notification count then (keyboard_top's "pending")
#endif
#if defined(EDEN_PLATFORM_ANDROID)
std::atomic<int>      g_kbCover{0};     // written on Android's UI thread, read on the engine's
std::atomic<unsigned> g_kbSerial{0};
SDL_Rect    g_liftField = {0, 0, 0, 0}; // the field, and the field plus its keep-visible rect; window units
SDL_Rect    g_liftArea = {0, 0, 0, 0};
bool        g_screenAvoids = false;     // the screen asked for the keyboard's top, so it lays itself out above it
float    keyboard_cover()  { return (float)g_kbCover.load(); }
unsigned keyboard_serial() { return g_kbSerial.load(); }
#elif defined(EDEN_PLATFORM_IOS)
float    keyboard_cover()  { return eden_ios_keyboard_cover(); }
unsigned keyboard_serial() { return eden_ios_keyboard_serial(); }
#endif

// Point space (y up) -> window points (y down), the inverse of window_to_point(). Only used to
// tell the IME / iOS keyboard where the field is, so a little slop is harmless.
void point_rect_to_window(float x, float y, float w, float h, SDL_Rect* out) {
    int bx = 0, by = 0, bw = 0, bh = 0;
    eden_native_gl_get_letterbox(&bx, &by, &bw, &bh);
    int ww = 0, wh = 0, pw = 0, ph = 0;
    if (g_window) {
        SDL_GetWindowSize(g_window, &ww, &wh);
        SDL_GetWindowSizeInPixels(g_window, &pw, &ph);
    }
    const float sx = (pw > 0 && ww > 0) ? (float)pw / (float)ww : 1.0f;
    const float sy = (ph > 0 && wh > 0) ? (float)ph / (float)wh : 1.0f;
    const float boxX = (float)bx / sx, boxY = (float)by / sy;
    const float boxW = bw > 0 ? (float)bw / sx : (float)ww, boxH = bh > 0 ? (float)bh / sy : (float)wh;
    const float kx = SCREEN_WIDTH  > 0 ? boxW / SCREEN_WIDTH  : 1.0f;
    const float ky = SCREEN_HEIGHT > 0 ? boxH / SCREEN_HEIGHT : 1.0f;
    out->x = (int)(boxX + x * kx);
    out->y = (int)(boxY + (SCREEN_HEIGHT - (y + h)) * ky);
    out->w = (int)(w * kx);
    out->h = (int)(h * ky);
}
}  // namespace

extern "C" int eden_text_input_available(void) { return 1; }
extern "C" int eden_text_input_active(void);

// FT.6: SDL's UIKit controller slides the view up until the BOTTOM of the announced area meets the
// keyboard's top. A keep-visible panel taller than the room above the keyboard (a phone in landscape)
// therefore pushed a field near its top off the screen. The keyboard's height is not known when text
// input starts, so the area is capped to the field plus what fits above a keyboard covering ~62% of the
// screen (iPhone landscape, the tallest): rows below the field first (buttons), then above. Point space,
// y up; (fy,fh) the field, (ky,kh) the keep rect, rewritten in place. Pure, so the Mac can test it.
extern "C" void eden_text_input_clamp_keep(float fy, float fh, float* ky, float* kh) {
    const float cap = std::max(fh, SCREEN_HEIGHT * 0.38f);
    if (*kh <= cap) return;
    float lo = std::min(*ky, fy), hi = std::max(*ky + *kh, fy + fh);
    float extra = cap - fh;
    const float down = std::min(fy - lo, extra);   // room below the field, kept first
    extra -= down;
    const float up = std::min(hi - (fy + fh), extra);
    *ky = fy - down;
    *kh = fh + down + up;
}

// How far the picture has to move up for the area's bottom to clear an on-screen keyboard that covers `cover` of the
// window's bottom, without pushing the field's top off the screen. Window units, y down. iOS: SDL does this itself.
extern "C" float eden_text_input_lift(float fieldTop, float areaBottom, float windowH, float cover) {
    if (cover <= 0.0f) return 0.0f;
    return std::max(0.0f, std::min(areaBottom - (windowH - cover), fieldTop));
}

extern "C" void eden_text_input_keep_visible(float x, float y, float w, float h) {
    g_keep[0] = x; g_keep[1] = y; g_keep[2] = w; g_keep[3] = h;
}

// C.4: `code` asks the system keyboard for no autocorrect and no autocapitalisation (the Console:
// `set 0 0 0 stone` must not become "Set 0 0 0 stone"). It only matters where text input STARTS --
// a re-announce of a running session keeps its keyboard -- and desktops ignore the properties.
// kind: EDEN_TEXT_KIND_* (Classes/GLWidgets.h): 0 plain, 1 code, 2 username, 3 password.
static void text_input_start(float x, float y, float w, float h, int kind) {
    if (!g_textActive) release_held_input();   // the field owns the keyboard from here (D.4b)
    g_textActive = true;
    if (!g_window) return;
#if defined(EDEN_PLATFORM_ANDROID)
    point_rect_to_window(x, y, w, h, &g_liftField);
#endif
#if defined(EDEN_PLATFORM_MOBILE)
    // SDL's UIKit controller shifts the whole view up until the BOTTOM of the text-input area meets
    // the keyboard's top (SDL_uikitviewcontroller.m, updateKeyboard), and that is all the keyboard
    // avoidance iOS gets (on Android android_keyboard_tick() does the same). With only the field announced, a dialog's buttons below it stayed covered
    // (T.B1, 2026-10-08), so the area is the field plus whatever the screen asked to keep visible.
    // Desktops skip this: there the area anchors the IME candidate window, which belongs on the field.
    if (g_keep[2] > 0.0f && g_keep[3] > 0.0f) {
        float ky = g_keep[1], kh = g_keep[3];
        eden_text_input_clamp_keep(y, h, &ky, &kh);   // FT.6: never so tall that the shift lifts the field off the top
        const float x1 = std::max(x + w, g_keep[0] + g_keep[2]);
        const float y1 = std::max(y + h, ky + kh);
        x = std::min(x, g_keep[0]);
        y = std::min(y, ky);
        w = x1 - x;
        h = y1 - y;
    }
#endif
    SDL_Rect r;
    point_rect_to_window(x, y, w, h, &r);
#if defined(EDEN_PLATFORM_ANDROID)
    g_liftArea = r;
#endif
    SDL_SetTextInputArea(g_window, &r, 0);
    if (SDL_TextInputActive(g_window)) return;
#if defined(EDEN_PLATFORM_MOBILE)
    g_textStartMs = SDL_GetTicks();
    g_textStartSerial = keyboard_serial();
#endif
    if (kind == 0) { SDL_StartTextInput(g_window); return; }
    // MP.6 (UI plan U12): an address or name is a username field, a password a hidden one; all
    // three non-plain kinds have autocorrect and capitalisation off.
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER,
                          kind == 3 ? SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN
                                    : kind == 2 ? SDL_TEXTINPUT_TYPE_TEXT_USERNAME : SDL_TEXTINPUT_TYPE_TEXT);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, SDL_CAPITALIZE_NONE);
    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_MULTILINE_BOOLEAN, false);
    SDL_StartTextInputWithProperties(g_window, props);
    SDL_DestroyProperties(props);
}

extern "C" void eden_text_input_start(float x, float y, float w, float h)      { text_input_start(x, y, w, h, 0); }
extern "C" void eden_text_input_start_code(float x, float y, float w, float h) { text_input_start(x, y, w, h, 1); }
extern "C" void eden_text_input_start_kind(int kind, float x, float y, float w, float h) {
    text_input_start(x, y, w, h, kind < 0 || kind > 3 ? 0 : kind);
}

// C.4: the on-screen keyboard's top edge in point space (y up). Phones only: the observer in
// IOSKeyboard_native.mm, or EmodActivity on Android, reports how much of the window's bottom the docked
// keyboard covers, in window units, and this maps it through the letterbox exactly as point_rect_to_window() maps the
// other way. A floating or undocked iPad keyboard covers no bottom strip and reads as 0.
// "Pending" (-1) is the gap between starting text input and the keyboard's first frame
// notification; it gives up after 600 ms, so an iPad with a hardware keyboard (no soft keyboard,
// maybe no notification) falls back to 0.
extern "C" float eden_text_input_keyboard_top(void) {
    if (g_kbOverride > -2.0f) return g_kbOverride;
    if (!eden_text_input_active()) return 0.0f;
#if defined(EDEN_PLATFORM_MOBILE)
#if defined(EDEN_PLATFORM_ANDROID)
    g_screenAvoids = true;
#endif
    const float cover = keyboard_cover();
    if (cover <= 0.0f) {
        if (keyboard_serial() == g_textStartSerial && SDL_GetTicks() - g_textStartMs < 600) return -1.0f;
        return 0.0f;
    }
    int bx = 0, by = 0, bw = 0, bh = 0;
    eden_native_gl_get_letterbox(&bx, &by, &bw, &bh);
    int ww = 0, wh = 0, ph = 0, pw = 0;
    SDL_GetWindowSize(g_window, &ww, &wh);
    SDL_GetWindowSizeInPixels(g_window, &pw, &ph);
    if (wh <= 0) return 0.0f;
    const float sy = ph > 0 ? (float)ph / (float)wh : 1.0f;
    const float boxY = (float)by / sy, boxH = bh > 0 ? (float)bh / sy : (float)wh;
    const float topWin = (float)wh - cover;                       // window points, y down
    float top = SCREEN_HEIGHT - (topWin - boxY) / boxH * SCREEN_HEIGHT;
    if (top < 0.0f) top = 0.0f;
    if (top > SCREEN_HEIGHT) top = SCREEN_HEIGHT;
    return top;
#else
    return 0.0f;
#endif
}

// For --ui-selftest and --shot: pretend an on-screen keyboard's top is at `top` (point space; 0 =
// none, -1 = pending); -2 restores the platform's answer.
void eden_native_debug_set_keyboard_top(float top) { g_kbOverride = top; }

extern "C" void eden_text_input_stop(void) {
    g_textActive = false;
    g_textQueue.clear();
    g_keep[0] = g_keep[1] = g_keep[2] = g_keep[3] = 0.0f;
#if defined(EDEN_PLATFORM_ANDROID)
    g_screenAvoids = false;
#endif
    if (g_window && SDL_TextInputActive(g_window)) SDL_StopTextInput(g_window);
}

// On iOS, dismissing the system keyboard stops SDL's text input without asking us; the field
// reads that as "done". On a desktop the two never disagree.
extern "C" int eden_text_input_active(void) {
    if (!g_textActive) return 0;
    if (g_window && !SDL_TextInputActive(g_window)) return 0;
    return 1;
}

#if defined(EDEN_PLATFORM_ANDROID)
// EmodActivity, on the UI thread: the window pixels the keyboard covers at the bottom, 0 = no keyboard.
extern "C" JNIEXPORT void JNICALL Java_io_github_hagg3_emod_EmodActivity_nativeKeyboard(JNIEnv*, jclass, jint cover) {
    g_kbCover.store(cover);
    g_kbSerial.fetch_add(1);
}

// Android moves nothing for the keyboard (adjustNothing: its own panning follows the place where typing began, not a
// field that moves), so EmodActivity is told how far to lift the picture. And a keyboard the player put away ends
// the typing, as on iOS; the wait is for one that only changes hands between two fields. One that goes just after typing
// began was not the player's doing (Back ends the typing by itself): Android 16 drops a request made while it is still
// hiding the keyboard of the field before. It is asked for once more.
static void android_keyboard_tick() {
    static bool seen = false;
    static Uint64 goneMs = 0, askedAgainFor = 0;
    static int sentLift = 0, loggedCover = 0;
    if (!g_window) return;
    const int cover = g_kbCover.load();
    const bool typing = eden_text_input_active() != 0;
    if (!typing) seen = false;
    if (!typing || cover > 0) goneMs = 0;
    if (typing && cover > 0) seen = true;
    if (typing && cover == 0 && seen) {
        if (!goneMs) goneMs = SDL_GetTicks();
        else if (SDL_GetTicks() - goneMs > 400) {
            seen = false;
            goneMs = 0;
            if (askedAgainFor != g_textStartMs && SDL_GetTicks() - g_textStartMs < 3000) {
                askedAgainFor = g_textStartMs;
                std::fprintf(stderr, "[eden-input] the keyboard went away by itself: asking again\n");
                SDL_SendAndroidMessage(kCommandKeyboard, 0);
            } else {
                SDL_StopTextInput(g_window);
            }
        }
    }
    int wh = 0;
    SDL_GetWindowSize(g_window, nullptr, &wh);
    const SDL_Rect& area = g_screenAvoids ? g_liftField : g_liftArea;
    const int lift = typing ? (int)std::ceil(eden_text_input_lift((float)g_liftField.y, (float)(area.y + area.h), (float)wh, (float)cover)) : 0;
    if (lift == sentLift && cover == loggedCover) return;
    std::fprintf(stderr, "[eden-input] keyboard %d of %d px, field %d..%d, lift %d\n", cover, wh, g_liftField.y,
                 g_liftField.y + g_liftField.h, lift);
    loggedCover = cover;
    if (lift != sentLift) SDL_SendAndroidMessage(kCommandLift, lift);
    sentLift = lift;
}
#endif

extern "C" int eden_text_input_take(char* buf, int cap) {
    if (!buf || cap <= 0 || g_textQueue.empty()) return 0;
    const int n = (int)g_textQueue.size() < cap ? (int)g_textQueue.size() : cap;
    std::memcpy(buf, g_textQueue.data(), (size_t)n);
    g_textQueue.erase(0, (size_t)n);
    return n;
}

// Stage 5.6: wheel notches for the GL UI (the main menu's world list). Accumulated only while the
// mouse is NOT captured — in mouse-look the wheel is the hotbar's — and drained by the screen.
extern "C" int eden_ui_take_wheel(void) {
    const int n = (int)g_uiWheel;          // whole notches; a trackpad's fraction carries over
    g_uiWheel -= (float)n;
    return n;
}
extern "C" float eden_ui_take_scroll(void) {   // UI.23: a list scrolls by the fraction too
    const float n = g_uiWheel;
    g_uiWheel = 0.0f;
    return n;
}

// UX.7: the mouse pointer, for the kit's hover tint. Point space, y UP. Known only from a real mouse
// motion with the cursor free; a finger, a held button, mouse-look or the cursor leaving the window
// all mean "no pointer", so a touch never leaves a tint behind.
static bool  g_ptrValid = false, g_ptrDown = false;
static float g_ptrX = 0.0f, g_ptrY = 0.0f;
static int   g_ptrOverride = -1;           // --ui-selftest: 0/1 force the answer, -1 the real one
extern "C" int eden_ui_pointer(float* x, float* y) {
    if (x) *x = g_ptrX;
    if (y) *y = g_ptrY;
    if (g_ptrOverride >= 0) return g_ptrOverride;
    return (g_ptrValid && !g_ptrDown && !g_relativeMouse && !eden_pad_in_use()) ? 1 : 0;
}
void eden_native_debug_set_pointer(float x, float yUp, int valid) {
    g_ptrX = x; g_ptrY = yUp; g_ptrOverride = valid;
}
extern "C" void eden_ui_focus_frame(void);
static int focus_key_for(const SDL_Event& e) {
    switch (e.key.scancode) {
        case SDL_SCANCODE_TAB:      return (e.key.mod & SDL_KMOD_SHIFT) ? kFocusBackTab : kFocusTab;
        case SDL_SCANCODE_UP:       return kFocusUp;
        case SDL_SCANCODE_DOWN:     return kFocusDown;
        case SDL_SCANCODE_LEFT:     return kFocusLeft;
        case SDL_SCANCODE_RIGHT:    return kFocusRight;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER: return kFocusReturn;
        case SDL_SCANCODE_SPACE:    return kFocusSpace;
        default:                    return 0;
    }
}

void eden_native_input_init(SDL_Window* window) {
    g_window = window;
    g_haveWindow = (window != nullptr);

    // A finger must arrive ONCE. See is_synthetic_mouse() above for what SDL's default does
    // otherwise and what it cost on a device. Set here rather than in main() so it travels with
    // the translator that depends on it; the `which`-field guards are the real defence, this is
    // just not asking SDL to generate the events in the first place.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");

    // GAMEPAD is its own SDL subsystem and is initialised HERE rather than in main's
    // SDL_InitSubSystem(EVENTS) block, because it is this file's dependency and nothing else's.
    // A failure is not fatal: no pad, keyboard and mouse unaffected.
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "[eden-input] SDL_InitSubSystem(GAMEPAD) failed: %s\n", SDL_GetError());
        return;
    }
    // Pads already plugged in when we started do NOT generate an ADDED event on every platform,
    // so enumerate once as well as listening. (SDL3 does post ADDED for these on macOS, which is
    // why gamepad_open() is a no-op once one is held — belt and braces, cheap.)
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids) {
        for (int i = 0; i < count; ++i) gamepad_open(ids[i]);
        SDL_free(ids);
    }
}

void eden_native_input_handle_event(const SDL_Event& e) {
    switch (e.type) {
        case SDL_EVENT_TEXT_INPUT: {
            // C.3: the key that opened the Console can deliver its own character after the field took
            // focus (a platform that composes text after the key event): drop that one backquote.
            if (g_dropGrave) {
                g_dropGrave = false;
                if (e.text.text && (std::strcmp(e.text.text, "`") == 0 || std::strcmp(e.text.text, "~") == 0)) return;
            }
            if (g_dropChat) {   // MP.7
                const char want = g_dropChat;
                g_dropChat = 0;
                if (e.text.text && e.text.text[0] && !e.text.text[1] &&
                    (e.text.text[0] == want || (want != '/' && (e.text.text[0] | 0x20) == want))) return;
            }
            if (g_textActive && e.text.text) g_textQueue += e.text.text;
            return;
        }
        case SDL_EVENT_KEY_DOWN: {
            if (g_systemBack && e.key.scancode == SDL_SCANCODE_AC_BACK) {
                if (!e.key.repeat) back_button();
                return;
            }
            // N.4.5: while a GL text field has focus EVERY key is the field's — Escape must cancel
            // the edit rather than open the pause menu, and typing "w" must not walk. Ahead of the
            // repeat filter on purpose: a held Backspace should keep deleting.
            if (g_textActive) {
                const SDL_Scancode sc = e.key.scancode;
                if (sc == SDL_SCANCODE_BACKSPACE) g_textQueue += '\b';
                else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) { if (!e.key.repeat) g_textQueue += '\r'; }
                else if (sc == SDL_SCANCODE_ESCAPE) { if (!e.key.repeat) g_textQueue += '\x1b'; }
                // C.4: a hardware keyboard's completion and history keys (the Console). Up/Down
                // repeat, so holding one walks the history; a field not in code mode drops them.
                else if (sc == SDL_SCANCODE_TAB)  { if (!e.key.repeat) g_textQueue += (e.key.mod & SDL_KMOD_SHIFT) ? kKeyBackTab : kKeyTab; }
                else if (sc == SDL_SCANCODE_UP)   g_textQueue += kKeyUp;
                else if (sc == SDL_SCANCODE_DOWN) g_textQueue += kKeyDown;
                return;
            }
            // Not while a field has focus (above): a system on-screen keyboard sends key events too.
            use_input(EDEN_INPUT_KEYS);
            // UX.7: over a kit screen (cursor free, GLW::Focus live) Tab, the arrows, Return and Space
            // are the focus model's, whatever they are bound to in play. Arrows and Tab repeat.
            const int focusKey = g_relativeMouse ? 0 : focus_key_for(e);
            if (e.key.repeat) {                // held keys are state, not repeated edges
                if (focusKey && focusKey != kFocusReturn && focusKey != kFocusSpace && eden_keybind_capture_active() < 0)
                    eden_ui_focus_key(focusKey);
                return;
            }
            // Stage 5.3: the GL keybinds screen arms the model's one capture slot and the next
            // key belongs to IT, not to the game. This has to sit ahead of every dispatch below
            // — including the continuous ones — or binding a key would also walk the player.
            if (eden_keybind_capture_feed((int)e.key.scancode)) return;
            // D.2p: `[` / `]` page the open block picker. Fixed keys, not keybind rows: they only
            // mean anything while the picker is up, and then nothing else is bound to them.
            if (e.key.scancode == SDL_SCANCODE_LEFTBRACKET  && eden_picker_page_step(-1)) return;
            if (e.key.scancode == SDL_SCANCODE_RIGHTBRACKET && eden_picker_page_step(1))  return;
            if (focusKey && eden_ui_focus_key(focusKey)) return;
            resolve_model();
            // ITERATE, do not take the first match. "One key, two actions" is shipped
            // configuration (Ctrl is flyDown AND crouch out of the box) and a rebind can create
            // more of them at any time, so the old `if (action == A_FLYDOWN) g_down[A_CROUCH]`
            // special case is replaced by simply honouring every row bound to this key.
            const int code = (int)e.key.scancode;
            // C.3: with the Console open and its field blurred (Escape once), the keys still belong to
            // it -- typing must never walk -- except the two that close it.
            const bool consoleKeys = eden_ui_captures_keys() != 0;
            for (int mi = eden_keybind_action_after(-1, code); mi >= 0;
                 mi = eden_keybind_action_after(mi, code)) {
                if (consoleKeys && mi != g_miMenu && mi != g_miConsole && !(mi == g_miMap && MapScreen::isOpen()) && !(mi == g_miServerMenu && ServerMenu::isOpen())) continue;
                const int action = continuous_action(mi);
                if (action >= 0) {
                    g_down[action] = true;
                    if (action == A_JUMP) { eden_set_jump(1); g_jumpFrames = 2; }
                    continue;
                }
                // The one-shot actions. Tools and pickers go through the REAL HUD button rects
                // rather than reimplementing Hud.cpp's mode toggles, which live inline in
                // Hud::update's touch loop — tapping the rect tracks any future layout or
                // behaviour change for free. Indices are Input.cpp's: 0=menu, 1=blocks,
                // 2=colours, 7=fire/burn.
                // U.3: over the settings screen the menu key is its Back, not a HUD tap (which
                // the screen claimed as a touch of its own and dropped). U.5: likewise New World.
                if      (mi == g_miMenu)         { if (!eden_menu_back()) hud_tap(0); }
                else if (mi == g_miConsole)      { if (eden_console_menu_toggle() && eden_ui_captures_keys()) g_dropGrave = true; }
                else if (mi == g_miChat)         { if (eden_chat_open(0)) g_dropChat = 't'; }
                else if (mi == g_miChatCmd)      { if (eden_chat_open(1)) g_dropChat = '/'; }
                else if (mi == g_miServerMenu)   ServerMenu::toggle();
                else if (mi == g_miBlockPicker)  hud_tap(1);
                else if (mi == g_miColorPicker)  hud_tap(2);
                else if (mi == g_miFireTool)     hud_tap(7);
                else if (mi == g_miUse)          { if (BuildTools::active()) BuildTools::press(BuildTools::HERE); else UseAction::press(); }
                else if (mi == g_miMap)          MapScreen::toggle();
                else if (mi == g_miTools)        BuildTools::toggle();
                else if (mi == g_miToolsUndo)    BuildTools::press(BuildTools::UNDO);
                else if (mi == g_miToolsRedo)    BuildTools::press(BuildTools::REDO);
                else if (mi == g_miToolsMove)    BuildTools::press(BuildTools::MOVE);
                else if (mi == g_miToolsPolygon) BuildTools::press(BuildTools::POLYGON);
                else if (mi == g_miToolsTurn)    BuildTools::press(BuildTools::TURN);
                else if (mi == g_miToolsFlip)    BuildTools::press(BuildTools::FLIP);
                else if (mi == g_miToolsPlace)   BuildTools::press(BuildTools::PLACE);
                else if (mi == g_miToolsOut)     BuildTools::hold(BuildTools::OUT, true, BuildTools::BY_KEY);
                else if (mi == g_miToolsIn)      BuildTools::hold(BuildTools::IN, true, BuildTools::BY_KEY);
                else if (mi == g_miFlyToggle)    eden_cycle_fly_mode();
                else if (mi == g_miBlockPreview) eden_set_block_preview(eden_get_block_preview() ? 0 : 1);
                else if (mi == g_miHideHud)      eden_toggle_hide_hud();
                else if (mi == g_miScreenshot)   eden_take_screenshot();
                else if (mi == g_miFullscreen)   eden_window_fullscreen_toggle();   // UX.5
                else if (mi == g_miCameraView)   eden_cycle_camera_view();
                else if (mi == g_miBuildSize)    eden_cycle_build_size();   // MB.4
                else {
                    for (int n = 0; n < 9; ++n)
                        if (mi == g_miHotbar[n]) { eden_hotbar_key(n); break; }
                }
            }
            return;
        }
        case SDL_EVENT_KEY_UP: {
            if (g_systemBack && e.key.scancode == SDL_SCANCODE_AC_BACK) return;
            // Not filtered while a text field is up: the field swallowed this key's DOWN edge, so
            // clearing a continuous action here is at worst a no-op -- and it is the release of a
            // key that was already held when the field opened (release_held_input covers that too).
            resolve_model();
            const int code = (int)e.key.scancode;
            for (int mi = eden_keybind_action_after(-1, code); mi >= 0;
                 mi = eden_keybind_action_after(mi, code)) {
                if (mi == g_miToolsOut) BuildTools::hold(BuildTools::OUT, false, BuildTools::BY_KEY);
                if (mi == g_miToolsIn)  BuildTools::hold(BuildTools::IN, false, BuildTools::BY_KEY);
                const int action = continuous_action(mi);
                if (action < 0) continue;      // the other one-shot actions have no release edge
                g_down[action] = false;
                if (action == A_JUMP && g_jumpFrames <= 0 && !held(A_JUMP)) eden_set_jump(0);
            }
            return;
        }

        case SDL_EVENT_MOUSE_MOTION: {
            if (is_synthetic_mouse(e.motion.which)) return;
            note_mouse_motion(e.motion.xrel, e.motion.yrel);
            if (g_relativeMouse) {
                // Rule 4: hand the raw relative delta over; the sensitivity is inside.
                eden_apply_look_delta(e.motion.xrel, e.motion.yrel);
            } else {
                // Cursor mode: this is the MENU and the pickers, which are real touch UI. Forward
                // as a pointer MOVE so a drag (the world list scrolls by dragging) works.
                float x, y;
                window_to_point(e.motion.x, e.motion.y, &x, &y);
                g_ptrValid = true; g_ptrX = x; g_ptrY = SCREEN_HEIGHT - y;   // UX.7 (hover)
                eden_input_pointer_event(1, kMouseIdentity, x, y);
            }
            return;
        }

        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if (is_synthetic_mouse(e.button.which)) return;
            use_input(EDEN_INPUT_KEYS);
            if (!g_relativeMouse) {
                float x, y;
                window_to_point(e.button.x, e.button.y, &x, &y);
                if (e.button.button == SDL_BUTTON_RIGHT && eden_hotbar_right_click(x, SCREEN_HEIGHT - y)) return;   // UX.8-5: clear a slot
                g_ptrDown = true;                        // UX.7: no hover while a button is held,
                eden_ui_focus_key(kFocusPointer);        // and a click hides the focus ring
                eden_input_pointer_event(0, kMouseIdentity, x, y);
                return;
            }
            // Playing: left mines, right builds, middle picks the block under the crosshair.
            if (e.button.button == SDL_BUTTON_MIDDLE) {
                if (BuildTools::active()) BuildTools::pickFromView();
                else eden_pick_block_at_crosshair();
                return;
            }
            if (g_hold.active) return;               // a second button while one is held: ignore
            g_hold = HoldAction{};
            g_hold.active = true;
            g_hold.isBuild = (e.button.button == SDL_BUTTON_RIGHT);
            return;
        }

        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (is_synthetic_mouse(e.button.which)) return;
            g_ptrDown = false;
            const bool isBuild = (e.button.button == SDL_BUTTON_RIGHT);
            // The hold ends on its button's release WHEREVER the cursor is: the press that began it
            // can open a dialog or a picker, which drops capture before this release arrives.
            // Routing it to the menu path only (as until D.4b) left the pulse running forever.
            const bool endsHold = g_hold.active && isBuild == g_hold.isBuild &&
                                  e.button.button != SDL_BUTTON_MIDDLE;
            if (!g_relativeMouse) {
                if (endsHold) {
                    if (g_hold.pendingEnd) eden_click_end(g_hold.isBuild ? 1 : 0);
                    g_hold = HoldAction{};
                }
                float x, y;
                window_to_point(e.button.x, e.button.y, &x, &y);
                eden_input_pointer_event(2, kMouseIdentity, x, y);
                return;
            }
            if (!endsHold) return;
            // eden-input.js's holdActStop: if a begin is still outstanding, close it, then drop
            // the action. Leaving an unmatched begin behind is a stuck touch — the same class of
            // bug as the stuck-jump one Input.cpp's header warns about.
            if (g_hold.pendingEnd) eden_click_end(g_hold.isBuild ? 1 : 0);
            g_hold = HoldAction{};
            return;
        }

        // TOUCH. Four events, one line of real work each, because the touch HALF of this port's
        // input is already shared and already exercised: port/src/seam/Input.cpp builds the
        // EdenTouch structs (UITouch objects before G.2b-1) and hands them to Input::touchesBegan/Moved/Ended as EAGLView.mm
        // did in 2010, and `public/eden-input.js` drives it from DOM touch events. This is the
        // same call from SDL. So the iOS control scheme is not new code — it is the original one,
        // reached from a different event source.
        //
        // SDL3 reports finger positions NORMALISED to the window (0..1), unlike the mouse's
        // window coordinates, so this multiplies by the engine's point space directly rather than
        // going through window_to_point().
        //
        // NOT GATED ON g_relativeMouse: that flag is the desktop's mouse-look capture, and a
        // touchscreen has no cursor to capture. Every finger goes to the shared core, which is
        // what makes the on-screen sticks, the look-drag and tap-to-mine work.
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            if (is_synthetic_finger(e.tfinger.touchID)) return;
            const bool down   = (e.type == SDL_EVENT_FINGER_DOWN);
            const bool ending = (e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED);
            g_ptrValid = false;                          // UX.7: a finger is not a pointer to hover with
            if (down) { use_input(EDEN_INPUT_TOUCH); eden_ui_focus_key(kFocusPointer); }
            const int slot = finger_slot(e.tfinger.fingerID, down);
            if (slot < 0) return;                       // ninth finger, or a move with no begin
            const int phase = down ? 0 : (ending ? (e.type == SDL_EVENT_FINGER_UP ? 2 : 3) : 1);
            // SDL reports fingers NORMALISED to the window (0..1). Convert to window points and
            // then through window_to_point(), so touch and mouse share ONE mapping — including the
            // letterbox. Multiplying straight into the point space (which this did until the first
            // device pass) silently assumes the rendered box fills the window, and on a 4:3 screen
            // running a 16:9 layout it does not.
            // HEADLESS FALLBACK, and it is not a formality: --touch-selftest runs with no window
            // at all, so "the window" has to be something. The point space is the honest answer —
            // it makes a normalised finger land exactly where the same fraction of the engine's
            // own screen is, which is what the test asserts against. A `1x1` fallback would make
            // every synthetic tap land on the origin and the test would pass by being near enough
            // to a corner button, which is worse than failing.
            int ww = 0, wh = 0;
            if (g_window) SDL_GetWindowSize(g_window, &ww, &wh);
            if (ww <= 0 || wh <= 0) { ww = (int)SCREEN_WIDTH; wh = (int)SCREEN_HEIGHT; }
            float x = 0.0f, y = 0.0f;
            window_to_point(e.tfinger.x * (float)ww, e.tfinger.y * (float)wh, &x, &y);
            if (down) {   // L.0 --look-trace: window points per engine point, through the letterbox
                float x0 = 0.0f, x1 = 0.0f, yy = 0.0f;
                window_to_point(0.0f, 0.0f, &x0, &yy);
                window_to_point((float)ww, 0.0f, &x1, &yy);
                float density = 1.0f;
#if defined(EDEN_PLATFORM_ANDROID)
                if (g_window) density = SDL_GetWindowDisplayScale(g_window);   // window units are pixels
                if (!(density > 0.0f)) density = 1.0f;
#endif
                if (x1 > x0) eden_look_trace_set_win_per_pt((float)ww / density / (x1 - x0));
            }
            eden_input_pointer_event(phase, slot, x, y);
            // AFTER the event, not before: the core needs the slot to still resolve while it is
            // closing the touch out.
            if (ending) finger_release(e.tfinger.fingerID);
            return;
        }

        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            g_ptrValid = false;
            return;

        case SDL_EVENT_GAMEPAD_ADDED:
            gamepad_open(e.gdevice.which);
            return;
        case SDL_EVENT_GAMEPAD_REMOVED:
            gamepad_close(e.gdevice.which);
            return;

        case SDL_EVENT_MOUSE_WHEEL:
            // Captured (playing): the hotbar. Free cursor (menus): the GL UI's lists, through
            // eden_ui_take_wheel() above. SDL's y is positive away from the user, unless the
            // platform flips it ("natural" scrolling), which SDL reports in `direction`.
            if (is_synthetic_mouse(e.wheel.which)) return;
            use_input(EDEN_INPUT_KEYS);
            if (g_relativeMouse) {
                if (e.wheel.y != 0) eden_hotbar_scroll(e.wheel.y > 0 ? 1 : -1);
            } else {
                g_uiWheel += (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -e.wheel.y : e.wheel.y;
            }
            return;

        default:
            return;
    }
}

void eden_native_input_tick() {
    // UX.7: the kit's focus model acts on this frame's keys (and ends a synthetic tap) before the
    // engine reads its touches.
    eden_ui_focus_frame();
    // Before recompute_move(), because that is what consumes the factor this updates.
    eden_movement_tick();
    // Before recompute_move() as well: the stick axes it records are read by recompute_move() below, so a
    // pad moved this frame is acted on this frame rather than one late.
    gamepad_tick();
    gamepad_lost_tick();
    // QA.14 (A2-03): not while a world loads. The load pthread is placing the player (pos, yaw), and
    // nothing reads these writes until the world is in; the first tick after the load re-sends them
    // (rule 3 below is "every frame"), so a key held through "Loading World..." still acts.
    if (!eden_world_loading()) {
    // Rule 3: every frame, unconditionally.
    recompute_move();
    eden_set_fly_thrust(held(A_JUMP) ? 1 : 0, held(A_FLYDOWN) ? 1 : 0);
    eden_set_crouch(g_down[A_CROUCH] ? 1 : 0);
    }
    eden_set_pad_crouch(pad_crouching() ? 1 : 0);

    // The deferred halves of the synthetic-touch pairs (rule 2).
    if (g_jumpFrames > 0 && --g_jumpFrames == 0 && !held(A_JUMP)) eden_set_jump(0);

    // eden-input.js's holdActTick, verbatim in structure.
    if (g_hold.active) {
        const double now = eden_platform_now_ms();
        if (g_hold.pendingEnd) {
            eden_click_end(g_hold.isBuild ? 1 : 0);
            g_hold.pendingEnd = false;
            const bool wasFirst = !g_hold.firstFireDone;
            g_hold.firstFireDone = true;
            g_hold.nextFireAtMs = eden_get_hold_to_act() && !BuildTools::active()   // a held click is one corner
                ? now + (wasFirst ? kHoldInitialDelayMs : kHoldRepeatPeriodMs)
                : 1e300;   // hold-to-act off: one shot per press, exactly like a plain click
        } else if (!g_hold.firstFireDone || now >= g_hold.nextFireAtMs) {
            eden_click_begin(g_hold.isBuild ? 1 : 0);
            g_hold.pendingEnd = true;
        }
    }
    if (g_pendingHudTapEnd >= 0 && g_pendingHudTapEnd-- == 0) {
        eden_tap_hud_button_end(g_pendingHudTapWhich);
        g_pendingHudTapEnd = -1;
    }

    // Block preview + the tool-mode tracking the pickers need. Input.cpp owns all of it; the
    // host's only job is to call this once a frame, which is what public/eden-input.js does too.
    eden_ui_tick();

#if defined(EDEN_PLATFORM_ANDROID)
    android_keyboard_tick();
#endif
    // Last, because it reads the mode eden_ui_tick() may just have changed.
    sync_mouse_capture();
    sync_cursor();
}

// ---------------------------------------------------------------------------------------------
// The system's file dialogs: a mod pack's .zip (K.3-6, desktop and Android), and on Android a world
// to import or a place to save an export (AND.8). All are asynchronous and answer on another thread:
// the answer is parked under a mutex and the screen that asked takes it on a later frame. One at a
// time. Desktops use SDL's dialog for the .zip. Android goes through EmodActivity, which copies what
// was picked into a real file (the picker gives a content:// URI, and the engine opens paths). iOS
// has neither (players use the Files app).
// EDEN_TEST_PICK=<file> and EDEN_TEST_SAVE_DIR=<dir> stand in for the world dialogs elsewhere; the
// picked file is moved into the world list, so give a copy.
// ---------------------------------------------------------------------------------------------
#include <mutex>
#include <string>
namespace {
std::mutex g_pickMu;
std::string g_pickPath;
bool g_pickOpen = false;
int g_saveResult = 0;   // eden_pick_save_take()'s

#if defined(EDEN_PLATFORM_ANDROID)
// EmodActivity.pickFile(null, null) opens a file; (source, suggested name) saves one. False: not shown.
bool android_pick(const char* src, const char* name) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return false;
    bool ok = false;
    if (env->PushLocalFrame(8) == 0) {
        auto bytes = [env](const char* s) -> jbyteArray {
            if (!s) return nullptr;
            const jsize n = static_cast<jsize>(std::strlen(s));
            jbyteArray a = env->NewByteArray(n);
            if (a) env->SetByteArrayRegion(a, 0, n, reinterpret_cast<const jbyte*>(s));
            return a;
        };
        jmethodID m = env->GetMethodID(env->GetObjectClass(activity), "pickFile", "([B[B)V");
        if (m) {
            env->CallVoidMethod(activity, m, bytes(src), bytes(name));
            ok = !env->ExceptionCheck();
        }
        if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
        env->PopLocalFrame(nullptr);
    }
    env->DeleteLocalRef(activity);
    return ok;
}
#else
void SDLCALL pick_cb(void*, const char* const* list, int) {
    std::lock_guard<std::mutex> lk(g_pickMu);
    g_pickOpen = false;
    if (list && list[0]) g_pickPath = list[0];
}
#endif

bool pick_open() {   // claims the one dialog
    std::lock_guard<std::mutex> lk(g_pickMu);
    if (g_pickOpen) return false;
    g_pickOpen = true;
    g_pickPath.clear();
    g_saveResult = 0;
    return true;
}
void pick_done(const char* path, int saveResult) {
    std::lock_guard<std::mutex> lk(g_pickMu);
    g_pickOpen = false;
    g_pickPath = path;
    g_saveResult = saveResult;
}
}  // namespace

#if defined(EDEN_PLATFORM_ANDROID)
// EmodActivity, on the UI thread or its copying thread: the copy of the picked file ("" = none), or how a save went.
extern "C" JNIEXPORT void JNICALL Java_io_github_hagg3_emod_EmodActivity_nativePicked(JNIEnv* env, jclass, jbyteArray path,
                                                                                     jint saveResult) {
    std::string p;
    if (path) {
        p.resize(static_cast<size_t>(env->GetArrayLength(path)));
        env->GetByteArrayRegion(path, 0, static_cast<jsize>(p.size()), reinterpret_cast<jbyte*>(&p[0]));
    }
    pick_done(p.c_str(), saveResult);
}
#endif

extern "C" int eden_pick_zip_available(void) {
#if defined(EDEN_PLATFORM_IOS)
    return 0;
#else
    return g_window != nullptr;
#endif
}
extern "C" void eden_pick_zip_begin(void) {
    if (!eden_pick_zip_available() || !pick_open()) return;
#if defined(EDEN_PLATFORM_ANDROID)
    if (!android_pick(nullptr, nullptr)) pick_done("", 0);
#else
    static const SDL_DialogFileFilter filters[] = {{"Mod pack (.zip)", "zip"}, {"All files", "*"}};
    SDL_ShowOpenFileDialog(pick_cb, nullptr, g_window, filters, 2, nullptr, false);
#endif
}
extern "C" int eden_pick_world_available(void) {
#if defined(EDEN_PLATFORM_ANDROID)
    return g_window != nullptr;
#else
    return std::getenv("EDEN_TEST_PICK") != nullptr;
#endif
}
extern "C" void eden_pick_world_begin(void) {
    if (!eden_pick_world_available() || !pick_open()) return;
#if defined(EDEN_PLATFORM_ANDROID)
    if (!android_pick(nullptr, nullptr)) pick_done("", 0);
#else
    pick_done(std::getenv("EDEN_TEST_PICK"), 0);
#endif
}
extern "C" int eden_pick_save_available(void) {
#if defined(EDEN_PLATFORM_ANDROID)
    return g_window != nullptr;
#else
    return std::getenv("EDEN_TEST_SAVE_DIR") != nullptr;
#endif
}
extern "C" void eden_pick_save_begin(const char* src, const char* name) {
    if (!pick_open()) { return; }
#if defined(EDEN_PLATFORM_ANDROID)
    if (!android_pick(src, name)) pick_done("", -1);
#else
    const char* dir = std::getenv("EDEN_TEST_SAVE_DIR");
    pick_done("", dir && SDL_CopyFile(src, (std::string(dir) + "/" + name).c_str()) ? 1 : -1);
#endif
}
// Once, after eden_pick_zip_busy() is 0: 1 saved, 0 cancelled, -1 failed.
extern "C" int eden_pick_save_take(void) {
    std::lock_guard<std::mutex> lk(g_pickMu);
    const int r = g_saveResult;
    g_saveResult = 0;
    return r;
}
// The chosen path (once), or "" while the dialog is open / cancelled.
extern "C" const char* eden_pick_zip_take(void) {
    static std::string out;
    std::lock_guard<std::mutex> lk(g_pickMu);
    out = g_pickPath;
    g_pickPath.clear();
    return out.c_str();
}
extern "C" int eden_pick_zip_busy(void) {
    std::lock_guard<std::mutex> lk(g_pickMu);
    return g_pickOpen ? 1 : 0;
}
