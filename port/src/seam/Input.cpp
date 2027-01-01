// Input.cpp — Stage P3 seam: the JS-side half of touch/mouse input.
//
// `Classes/Input.h` declares `touchesBegan(const EdenTouch* const* touches, int n)` etc. (G.2b-1,
// de-ObjC plan D10; it took `NSSet*`/`UIEvent*` of `UITouch`s before). There is no CoreOSTouch
// here to hand the engine touches, so this file builds `EdenTouch`es from plain numbers the host
// (Input_native.cpp; the browser's pointer listener before) supplies, and calls
// `Input::getInput()` directly. Nothing else delivers touches to the engine.
//
// Exposed to JS as a single Emscripten-exported C function, `eden_input_pointer_event` —
// EDEN_EXPORT is sufficient by itself (no CMakeLists.txt link-flag change needed): emcc
// auto-adds KEEPALIVE'd symbols to the export list, reachable from JS as `Module._eden_input_
// pointer_event(phase, identity, x, y)` — a raw wasm export call (plain numbers only, no
// ccall/cwrap marshaling needed, so nothing else in the build had to change). See public/
// eden-st.html for the JS-side listener that calls this.
//
// COORDINATE CONTRACT: `x`/`y` must already be in the engine's POINT space (SCREEN_WIDTH ×
// SCREEN_HEIGHT, top-left origin, Y increasing downward) — exactly what a real UIKit
// `-locationInView:` would have returned, and what `EdenTouch::location` holds. `Input::touchesBegan/Moved` do their own `scr_height -
// point.y` flip (Classes/Input.cpp) and, on an `IS_IPAD&&!IS_RETINA` profile, their own
// `/SCALE_WIDTH` — this port's profile is retina-iPhone (IS_IPAD&&IS_RETINA both
// true), which takes neither of those branches, so callers must NOT pre-divide by SCALE_WIDTH/
// SCALE_HEIGHT themselves. The JS side's only job is DOM-pixel -> point-space (CSS display size
// -> SCREEN_WIDTH x SCREEN_HEIGHT), nothing else.
//
// THAT POINT SPACE IS NO LONGER A CONSTANT (audit D1/D4). It was pinned at 568x320; it is now
// derived from the window aspect and the `ui_scale` setting by src/seam/DisplayProfile.cpp,
// and can change mid-session (window resize, settings change). Nothing in THIS file may cache it:
// every use below reads SCREEN_WIDTH/SCREEN_HEIGHT or `input->scr_*` live, and the page's
// toEnginePoint() re-reads it from eden_display_point_width/height on every layout pass.
//
// TOUCH IDENTITY: Input::touchesMoved/Ended match by `EdenTouch*` POINTER IDENTITY (Classes/
// Input.h: `const EdenTouch* touch_id`, compared via `==`) — so the SAME EdenTouch must be reused
// across a begin/move/.../end sequence, not a fresh one per call. That is what `activeTouches()` is
// for: it owns one heap EdenTouch per live pointer identity (mouse's constant sentinel, or a
// touch's id) from "start" until "end"/"cancel", then deletes it. This is the SAME shape as
// Input::touches[MAX_TOUCHES]'s own slot table one layer up — this map is just what feeds it a
// stable pointer per gesture.
// Seam files are NOT force-included with eden_prefix.h (CMakeLists.txt: "reproduces Xcode's
// prefix header for ENGINE sources only"), so this file pulls in what the engine headers need itself.
#include "../shim/foundation/eden_base.h"
#include "../../../Classes/Input.h"
// Pulled in for pass 23 (desktop keyboard/mouse controls) — World.h transitively brings in
// Hud.h/Player.h (MODE_* defines, Hud's public rmenu/rbuild/rpaint Buttons, Player's public
// yaw/pitch/invertcam/setSpeed). Constants.h is NOT reachable through those (Terrain.h only
// comments it out) and, per this file's header comment, seam files don't get the engine's
// force-included prefix header, so it has to be pulled in explicitly for the TYPE_* hotbar list.
#include "../../../Classes/World.h"
#include "../../../Classes/Constants.h"
#include "../../../Classes/Hotbar.h"   // UX.8-3
#include "../../../Classes/BuildTools.h"
#include "../../../Classes/MapScreen.h"
#include "../../../Classes/SmallPick.h"   // MB.4
#include "../../../Classes/Util.h"
#include "../../../Classes/GLDialog.h"
#include "../../../Classes/ServerMenu.h"
#include "../../../Classes/ModMenuScreen.h"   // K.7-3a
#include "../../../Classes/TouchLook.h"
#include "eden_settings.h"
#include "../shim/foundation/platform_shims.h"   // (Phase N Stage 1)
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

std::unordered_map<int, EdenTouch*> &activeTouches() {
    static std::unordered_map<int, EdenTouch*> touches;
    return touches;
}

// Audit row B4 pooled the NSSet/UIEvent this file handed the engine per event; since G.2b-1 the
// engine takes a plain `const EdenTouch* const*` array, so a one-element stack array is the "set".

// ---------------------------------------------------------------------------------------------
// `--look-trace` (WORKING/touch-camera-plan-2026-10-17.md). L.0 measured what stock's touch look
// threw away; since L.1-L.4 it measures the new path (Classes/TouchLook), so a device re-trace
// shows whether anything is still lost. A plain arg, not EDEN_DIAGNOSTICS: the CI ipa has none.
//
// Per touch, per frame (the frame closes in eden_look_trace_frame(), called by the host loop after
// the event pump and before drawFrame, i.e. exactly what Player::processInput is about to see):
//   raw     = the sum of every event's FLOAT delta this frame (engine points, the same flip/scale
//             Input.cpp applies, before its int truncation),
//   applied = what TouchLook consumed from that frame, read one frame later (the drawFrame after
//             this call is the one that consumes it), and what its slop discarded on purpose.
// Sums are per axis (|dx|+|dy|), so an axis-alternating step is not measured as a diagonal (L.0's
// negative "lost" on slow drags was that artefact). lost = raw travel neither applied nor
// discarded by the slop; err = the per-frame mismatch on look frames (the jitter); zero = look
// frames with motion that turned nothing (the staircase).
// At the frame after the release is consumed, one `look.trace` line goes to stderr
// (emod-last-run.log on iOS).
int g_lookTrace = 0;
float g_lookTraceWinPerPt = 0.0f;   // window points per engine point (Input_native, D3)

struct LookTraceSlot {
    const EdenTouch* touch = nullptr;   // borrowed: identity only, for finding the engine slot
    int engineSlot = -1;
    bool ending = false, endSeen = false, cam = true, fresh = true;
    float lx = 0, ly = 0;       // last raw position, float engine points (engine y-up)
    double t0 = 0;
    int fev = 0;                // this frame
    float fdx = 0, fdy = 0;
    int pev = 0;                // the previous frame, which the last drawFrame consumed
    float pdx = 0, pdy = 0;
    double last[4] = {0, 0, 0, 0};   // touchlook_stats at the previous call
    int events = 0, frames = 0, multi = 0, maxEv = 0;   // totals
    int slopFrames = 0, lookFrames = 0, zeroStep = 0, motionFrames = 0;
    double raw = 0, applied = 0, err = 0, slopRaw = 0, lookRaw = 0;
    std::vector<float> dt;
};
std::unordered_map<int, LookTraceSlot> &lookSlots() {
    static std::unordered_map<int, LookTraceSlot> s;
    return s;
}
double g_lookLastFrameMs = 0;
// The last summary's counters, for --look-selftest.
int g_lookLast[6];   // events, frames, multi, lookFrames, zeroStep, motionFrames
float g_lookLastLostPct = 0;

void look_raw_point(float x, float y, float* ox, float* oy) {
    // Input.cpp's own mapping: y flipped against scr_height, then the IS_IPAD&&!IS_RETINA scale.
    float px = x, py = (float)Input::getInput()->scr_height - y;
    if (IS_IPAD && !IS_RETINA) { px /= SCALE_WIDTH; py /= SCALE_HEIGHT; }
    *ox = px; *oy = py;
}

void look_trace_event(int phase, int identity, const EdenTouch* touch, float x, float y) {
    float px, py;
    look_raw_point(x, y, &px, &py);
    itouch* t = Input::getInput()->touches;
    std::unordered_map<int, LookTraceSlot> &slots = lookSlots();
    if (phase == 0) {
        LookTraceSlot s;
        s.touch = touch;
        for (int i = 0; i < MAX_TOUCHES; i++)
            if (t[i].touch_id == touch) { s.engineSlot = i; break; }
        if (s.engineSlot < 0) return;   // the engine ignored it (all slots busy)
        s.lx = px; s.ly = py;
        s.t0 = eden_platform_now_ms();
        slots[identity] = s;
        return;
    }
    std::unordered_map<int, LookTraceSlot>::iterator it = slots.find(identity);
    if (it == slots.end()) return;
    LookTraceSlot &s = it->second;
    if (phase == 3) { slots.erase(it); return; }   // cancel: Input::clearAll, no look applied
    s.fev++;
    s.events++;
    s.fdx += px - s.lx; s.fdy += py - s.ly;
    s.lx = px; s.ly = py;
    if (phase == 2) s.ending = true;
}

float look_pct(std::vector<float> &v, float p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t i = (size_t)(p * (float)(v.size() - 1) + 0.5f);
    return v[i < v.size() ? i : v.size() - 1];
}

} // namespace

extern "C" {

void eden_look_trace_enable(int on) { g_lookTrace = on; }
void eden_look_trace_set_win_per_pt(float r) { g_lookTraceWinPerPt = r; }
void eden_look_trace_last(int out[6], float* lostPct) {
    for (int i = 0; i < 6; i++) out[i] = g_lookLast[i];
    *lostPct = g_lookLastLostPct;
}

// Once per frame, after the event pump, before drawFrame. Cheap no-op when the trace is off.
void eden_look_trace_frame(void) {
    if (!g_lookTrace) return;
    const double now = eden_platform_now_ms();
    const float dt = g_lookLastFrameMs > 0 ? (float)(now - g_lookLastFrameMs) : 0.0f;
    g_lookLastFrameMs = now;
    itouch* t = Input::getInput()->touches;
    std::unordered_map<int, LookTraceSlot> &slots = lookSlots();
    for (std::unordered_map<int, LookTraceSlot>::iterator it = slots.begin(); it != slots.end();) {
        LookTraceSlot &s = it->second;
        const itouch &e = t[s.engineSlot];
        if (dt > 0) s.dt.push_back(dt);
        if (!s.ending) s.cam = e.movecam;   // HUD claims clear it in the previous drawFrame

        // What the last drawFrame consumed: the previous frame's events. The first call precedes
        // the drawFrame whose touchlook_begin zeroes the stats, so it reads nothing.
        double st[4] = {0, 0, 0, 0};
        if (!s.fresh) touchlook_stats(s.engineSlot, st);
        s.fresh = false;
        const double dc = st[0] - s.last[0], dd = st[1] - s.last[1];
        const double dcx = st[2] - s.last[2], dcy = st[3] - s.last[3];
        for (int k = 0; k < 4; k++) s.last[k] = st[k];
        if (s.pev > 0) {
            const double mag = std::fabs((double)s.pdx) + std::fabs((double)s.pdy);
            s.raw += mag;
            if (dd > 0 && dc == 0) {   // wholly inside the slop
                s.slopFrames++;
            } else {
                s.lookFrames++;
                if (dd == 0) {   // the crossing frame splits its motion: no per-frame error
                    s.lookRaw += mag;
                    s.err += std::fabs(s.pdx - dcx) + std::fabs(s.pdy - dcy);
                }
                if (mag >= 0.05) {
                    s.motionFrames++;
                    if (dc == 0) s.zeroStep++;
                }
            }
        }
        s.applied = st[0];
        s.slopRaw = st[1];
        s.pev = s.fev; s.pdx = s.fdx; s.pdy = s.fdy;
        if (s.fev > 0) {
            s.frames++;
            if (s.fev >= 2) s.multi++;
            if (s.fev > s.maxEv) s.maxEv = s.fev;
        }
        s.fev = 0; s.fdx = s.fdy = 0;
        // The release frame's events are consumed by the NEXT drawFrame (touchlook_end), so the
        // line waits one more call for them.
        if (!s.ending || !s.endSeen) { if (s.ending) s.endSeen = true; ++it; continue; }

        // A touch that never looked (a tap, a HUD press) consumed nothing: lost is not defined.
        const bool looked = s.applied > 0;
        const float lostPct = looked && s.raw > 0 ? (float)(100.0 * (1.0 - (s.applied + s.slopRaw) / s.raw)) : 0.0f;
        const float errPct = s.lookRaw > 0 ? (float)(100.0 * s.err / s.lookRaw) : 0.0f;
        const float p50 = look_pct(s.dt, 0.50f), p99 = look_pct(s.dt, 0.99f);
        std::fprintf(stderr,
            "look.trace id=%d cam=%d dur=%.2fs events=%d frames=%d multi=%.1f%% maxev=%d"
            " slop_frames=%d slop_pt=%.1f look_frames=%d raw_pt=%.1f applied_pt=%.1f lost=%.1f%%"
            " err=%.1f%% zero=%.1f%% (%d/%d) dt_p50=%.1fms dt_p99=%.1fms win_per_pt=%.3f pt_scale=%.3f"
            " slop_win=%.1f deg_per_pt=%.3f smooth=%.2f glide=%.2f\n",
            it->first, (int)s.cam, (now - s.t0) / 1000.0, s.events, s.frames,
            s.frames ? 100.0f * s.multi / s.frames : 0.0f, s.maxEv, s.slopFrames, s.slopRaw,
            s.lookFrames, s.raw, s.applied, lostPct, errPct,
            s.motionFrames ? 100.0f * s.zeroStep / s.motionFrames : 0.0f, s.zeroStep, s.motionFrames,
            p50, p99, g_lookTraceWinPerPt, TOUCH_PT_SCALE, TOUCH_SLOP_PT, TOUCH_LOOK_DEG_PER_PT,
            TOUCH_LOOK_SMOOTH, TOUCH_LOOK_GLIDE);
        g_lookLast[0] = s.events; g_lookLast[1] = s.frames; g_lookLast[2] = s.multi;
        g_lookLast[3] = s.lookFrames; g_lookLast[4] = s.zeroStep; g_lookLast[5] = s.motionFrames;
        g_lookLastLostPct = lostPct;
        it = slots.erase(it);
    }
}

// `phase`: 0=start, 1=move, 2=end, 3=cancel — EdenTouch::phase uses the same numbering. (It began as
// a small JS-facing enum of our own rather than UITouchPhase's numbering, matching how DOM event
// NAMES, not phase numbers, are what JS has on hand: touchstart/touchmove/touchend/touchcancel.)
void eden_input_pointer_event(int phase, int identity, float x, float y) {
    std::unordered_map<int, EdenTouch*> &touches = activeTouches();
    std::unordered_map<int, EdenTouch*>::iterator it = touches.find(identity);
    EdenTouch* touch = nullptr;

    if (phase == 0) {
        if (it != touches.end()) {
            // A stale slot (e.g. a dropped touchend during a fast gesture — browsers do not
            // guarantee delivery under all conditions — or OS key-repeat re-firing a "begin" for
            // an action that never got a matching release, e.g. held Space/jump). Must tell the
            // ENGINE this touch ended, not just drop our own bookkeeping: Input::touchesBegan
            // (Classes/Input.cpp) claims the first `touches[i].down==M_NONE` slot and only frees it
            // again on a matching touchesEnded/Cancelled keyed by EdenTouch* pointer identity. Just
            // releasing our side's touch and erasing the map left that engine-side slot
            // permanently down==M_DOWN (a stuck, unmatchable pointer) — and since Hud::update
            // derives m_jump/etc. by scanning ALL touches for down==M_DOWN inside a hit-box
            // regardless of whose pointer it is, a single leaked slot at the jump button was
            // enough to make the player jump forever, one extra phantom slot per repeat keydown.
            // touchesEnded (not Cancelled, which is Input::clearAll() — wipes every live touch,
            // collateral damage to unrelated ones like movement) frees just this one slot.
            const EdenTouch* stale[1] = { it->second };
            Input::getInput()->touchesEnded(stale, 1);
            delete it->second;
            touches.erase(it);
        }
        touch = new EdenTouch();
        touch->identity = identity;
        touch->isReal = identity >= 0;   // the synthetic keyboard/mouse/HUD identities are negative
        touches[identity] = touch; // owned here until end/cancel below
    } else {
        if (it == touches.end()) {
            // move/end/cancel with no matching start — e.g. a move that arrived after we already
            // released on end. Nothing to update; ignore rather than inventing a touch.
            return;
        }
        touch = it->second;
    }

    touch->location = CGPointMake(x, y);
    touch->timestamp = eden_platform_now_ms() / 1000.0;
    touch->phase = (phase >= 0 && phase <= 3) ? phase : 3;

    const EdenTouch* set[1] = { touch };

    Input* input = Input::getInput();
    switch (phase) {
        case 0: input->touchesBegan(set, 1); break;
        case 1: input->touchesMoved(set, 1); break;
        case 2: input->touchesEnded(set, 1); break;
        default: input->touchesCancelled(set, 1); break;
    }
    if (g_lookTrace) look_trace_event(phase, identity, touch, x, y);   // L.0

    if (phase == 2 || phase == 3) {
        touches.erase(identity);
        delete touch; // balances this function's own new on "start"
    }
}

// ---------------------------------------------------------------------------------------------
// Pass 23: desktop keyboard/mouse controls (WASD/mouse-look/click mine-build/hotbar/pointer-lock).
// Full spec: web-port-final:web/docs/archive/PORT-STATUS-2026-08-13.md "Next tasks (pass 23) §1". These are additional small
// entry points alongside eden_input_pointer_event above, not a replacement for it — the DOM
// mousedown/move/up + touch listeners in public/eden-st.html keep driving the menu/HUD-button
// hit-testing UI exactly as before; these only cover gameplay input that has no natural touch
// equivalent (a real keyboard, or a pointer-locked mouse with no absolute position).
//
// Reserved synthetic touch identities distinct from public/eden-st.html's MOUSE_IDENTITY(-1) and
// from real touch identifiers (always >= 0): -2 for the mine/build crosshair click, -3 for
// keyboard-driven HUD button taps (E/C/ESC). Only one of each is ever live at a time, so sharing
// one identity per category (rather than minting one per key) is safe.
static const int kClickIdentity = -2;
static const int kHudTapIdentity = -3;

// Movement: bypasses Joystick/touch entirely and drives Player::setSpeed directly (the same public
// API Joystick::update calls, Classes/Joystick.cpp) — walking a WASD key-state into a synthetic
// touch inside the joystick's 88x88 screen region would work too, but would fight any real touch
// landing in that region and adds no fidelity; setSpeed is already the engine's normalized
// direction + magnitude entry point once you're past the touch bookkeeping. `forward`/`strafe`
// are in [-1,1] (JS pre-combines W/S and A/D into net -1/0/1 before calling); `speedMul` is the
// walk_speed engine parameter Joystick.cpp feeds after its own NormalizeVector+magnitude clamp
// (SPRINT ~1.3 matches Joystick's clamp ceiling, WALK ~0.5 is this port's own choice for Alt).
//
// hud->use_joystick MUST be off for this to have any effect: Classes/SettingsMenu.cpp
// unconditionally sets it TRUE on every settings load (not a saved preference — hardcoded), and
// Hud::update (Classes/Hud.cpp) runs Joystick::update() every single frame whenever it's on;
// with no real touch ever landing in the joystick's screen region, Joystick::update's "not
// handled" branch (Classes/Joystick.cpp) calls setSpeed(zero,0) and silently stomps
// whatever we just set here one line later in the same World::update pipeline (Hud::update runs
// before Player::preupdate — Classes/World.cpp) — found by a headless test showing zero
// displacement after 60 real-time-ticked frames of forward input despite max_walk_speed reading
// correctly right after the call.
//
// Phase 2 (input mode): only force it off in the DESKTOP profile — eden_effective_input_is_touch()
// (Settings.cpp) arbitrates Auto/Touch/Keyboard+Mouse. In the Touch profile the real on-screen
// joystick owns use_joystick and this keyboard path should not fight it (desktop keys are not
// expected to be live in a touch session, but a stray call here must not stomp the joystick).
void eden_set_move_input(float forward, float strafe, float speedMul) {
    if (!World::getWorld || !World::getWorld->player || !World::getWorld->hud) return;
    extern int eden_effective_input_is_touch(void);
    if (!eden_effective_input_is_touch()) World::getWorld->hud->use_joystick = false;
    float len = sqrtf(forward * forward + strafe * strafe);
    if (len < 0.0001f) {
        World::getWorld->player->setSpeed(MakeVector(0, 0, 0), 0);
        return;
    }
    // Player::setSpeed remaps its arg's y -> walk_force.z (forward) and x -> walk_force.x
    // (strafe), see Classes/Player.cpp — pass a Vector in that (x=strafe, y=forward) shape.
    float vx = strafe / len, vy = forward / len, vz = 0.0f;
    // setSpeed reads walk_dir's MAGNITUDE as the target velocity — a unit vector means a player
    // who does not move at all — so scale it (frame-rate normalisation + the walk_speed fold).
    extern void eden_movement_scale_walk_dir(float*, float*, float*, float);
    eden_movement_scale_walk_dir(&vx, &vy, &vz, speedMul);
    World::getWorld->player->setSpeed(MakeVector(vx, vy, vz), speedMul);
}

// Fly up/down (keyboard). FLY_UP/FLY_DOWN are momentary key state; the touch HUD's jump/crouch
// slots drive the separate frame-derived hud->m_flyup/m_flydown while flying (FM.3: the old
// fire/pickaxe tap-latch is gone) and Player ORs the two. In Player.cpp vel.y gets +thrust if up,
// -thrust if down, so both-false or both-true net to a hover, and exactly one true gives clean
// ascend/descend.
void eden_set_fly_thrust(int up, int down) {
    extern bool FLY_UP;
    extern bool FLY_DOWN;
    FLY_UP = up != 0;
    FLY_DOWN = down != 0;
}

// Crouch (held), Source-engine style — halves Player::boxheight (Classes/Player.cpp's preupdate)
// so the player fits through 1-block gaps/vents. Plain bool, same shape as FLY_UP/FLY_DOWN above.
// Setting CROUCH_HELD when the "Crouch mode" experiment is off is harmless: Player::preupdate
// ANDs it with CROUCH_ENABLED, so this can stay wired unconditionally on the keyboard side.
void eden_set_crouch(int down) {
    extern bool CROUCH_HELD;
    CROUCH_HELD = down != 0;
}

// Experiments tab: "Crouch mode" toggle. Mirrors eden_set_fly_mode/eden_get_fly_mode below.
void eden_set_crouch_enabled(int on) {
    extern bool CROUCH_ENABLED;
    CROUCH_ENABLED = on != 0;
}

void eden_set_pad_crouch(int on) {   // a controller's crouch, which needs no experiment
    extern bool CROUCH_PAD;
    CROUCH_PAD = on != 0;
}

int eden_get_crouch_enabled(void) {
    extern bool CROUCH_ENABLED;
    return CROUCH_ENABLED ? 1 : 0;
}

// Mouse look while pointer-locked. A locked pointer only ever reports relative movement (no
// absolute position to diff against a touch's first-down point), so this can't reuse
// eden_input_pointer_event's touch path — Player::processInput's movecam branch (Classes/
// Player.cpp ~568-588) both needs an absolute mx/my AND applies a 15px tap-vs-drag deadzone
// relative to the touch's own start point, neither of which makes sense for a stream of deltas.
// This instead reimplements just that branch's yaw/pitch math against Player's public fields.
// dx/dy are DOM MouseEvent.movementX/Y (positive = pointer moved right/down). YAW_SPEED/
// PITCH_SPEED (.4f) and the IS_IPAD ×2 scale are copied from Classes/Player.cpp,572-576 —
// both #define'd there, not exported, so they're duplicated here; keep them in sync if changed.
// eden_turn_view is the turn alone, for a caller with its own sensitivity (the controller).
void eden_turn_view(float dx, float dy) {
    if (!World::getWorld || !World::getWorld->player) return;
    Player* p = World::getWorld->player;
    const float YAW_SPEED = 0.4f, PITCH_SPEED = 0.4f;
    const float ipadScale = IS_IPAD ? 2.0f : 1.0f;
    p->yaw += ipadScale * dx * YAW_SPEED;
    p->pitch -= ipadScale * dy * PITCH_SPEED;
}
void eden_apply_look_delta(float dx, float dy) {
    if (!World::getWorld || !World::getWorld->player) return;
    // Owned by the settings panel (src/seam/Settings.cpp); 1.0 until it initialises. Separate
    // X/Y sensitivity (PC controls audit F9g) — Y defaults to the same 1.0 as X, so a player who
    // never opens that row gets identical behaviour to before this setting existed.
    extern float eden_look_sensitivity;
    extern float eden_mouse_sensitivity_y;
    const float sign = World::getWorld->player->invertcam ? -1.0f : 1.0f;
    eden_turn_view(sign * eden_look_sensitivity * dx, sign * eden_mouse_sensitivity_y * dy);
}

// Which action right-click performs. Mirrors whatever tool is currently selected via the fire (F)
// or paint (C, after a colour is picked) HUD buttons, falling back to MODE_BUILD. Read/written
// only through eden_track_tool_mode() below — NOT sampled directly from hud->mode at click time,
// because eden_click_begin/eden_click_end themselves overwrite hud->mode for the duration of the
// click (see below), so hud->mode alone can't tell "the tool the player selected" apart from "the
// tool our own last click happened to use".
static int g_toolMode = MODE_BUILD;
int eden_build_tool_mode(void) { return g_toolMode; }   // what the build button does now, for the HUD's hint

// Called once per frame (from eden_ui_tick) with the engine's current hud->mode, BEFORE any click
// this frame has a chance to overwrite it. MODE_BUILD/MODE_BURN/MODE_PAINT are real tool
// selections, captured as-is. MODE_NONE comes from the HUD's own toggle-offs (Classes/Hud.cpp: a second
// tap on the active fire or mine button) and means "no tool selected right now", so the remembered
// right-click tool reverts to the default build tool rather than staying stuck on the last one.
// MODE_MINE/MODE_CAMERA/the pickers are deliberately ignored — they are not right-click tools.
static void eden_track_tool_mode(int hudMode) {
    if (hudMode == MODE_BUILD || hudMode == MODE_BURN || hudMode == MODE_PAINT) {
        g_toolMode = hudMode;
    } else if (hudMode == MODE_NONE) {
        g_toolMode = MODE_BUILD;
    }
}

// Same crosshair raycast eden_pick_block_at_crosshair uses (see its comment for why FC_DESTROY
// and the swapped mx/my are correct here) — factored out so eden_click_begin below can ask "is
// there anything under the crosshair at all" without duplicating the unproject math. A miss
// (sky, or nothing within range) comes back with x==-1, exactly Util.cpp's own "no hit" contract.
static Point3D eden_crosshair_raycast(void) {
    Point3D miss; miss.x = -1; miss.y = 0; miss.z = 0;
    Input* input = Input::getInput();
    if (!input) return miss;
    const int cx = (int)(SCREEN_WIDTH / 2.0f);
    const int cy = (int)(input->scr_height - SCREEN_HEIGHT / 2.0f);
    return findWorldCoords(cy, cx, FC_DESTROY);
}

extern int fwc_result;   // Util.cpp: the creature findWorldCoords hit, or -1
// The creature or block under the crosshair within reach, as four numbers that differ between any two; all -1 = none.
void eden_crosshair_target(int out[4]) {
    const Point3D p = eden_crosshair_raycast();
    out[0] = fwc_result;
    const bool block = fwc_result == -1 && p.x != -1;   // a creature is one target wherever it is hit
    out[1] = block ? p.x : -1;
    out[2] = block ? p.y : -1;
    out[3] = block ? p.z : -1;
}

// Left-click always mines. Right-click performs whichever tool is currently selected — normally
// MODE_BUILD, but MODE_BURN/MODE_PAINT while the fire/paint tool is active, so right-click burns
// or paints instead of blindly placing a block over top of what the player meant to torch/paint.
// Synthesizes an ordinary tap at the crosshair (screen center) through the SAME touch path as a
// real tap — Player::processInput's tap-build/mine/paint/burn logic (Classes/Player.cpp ~236-420)
// fires on M_DOWN then M_RELEASE of one touch, so the begin and end calls below must land on
// separate engine ticks (JS mousedown/mouseup naturally straddle at least one frame; the headless
// driver must tick between them too).
//
// A click on nothing (sky, or beyond raycast range) does nothing and keeps the tool in hand. In
// MODE_NONE (touch's "empty hand") every click is swallowed until a tool is selected again.
//
// MODE_PAINT is exempt from the miss check: Player::processInput's own point.x==-1 branch
// (Classes/Player.cpp) is what paints the SKY, so a paint click always forwards regardless of what
// (if anything) is under the crosshair.
void eden_click_begin(int isBuild) {
    if (!World::getWorld || !World::getWorld->hud) return;
    Hud* hud = World::getWorld->hud;
    if (hud->mode == MODE_NONE) return;
    // Select mode: a corner, from either button. Photo mode: the click IS the shutter (Player::processInput takes the
    // photo on the release while mode == MODE_CAMERA). Do not resolve a tool mode: that left camera mode before the
    // release, so a mouse click never took a photo (F2 did).
    if (hud->mode == MODE_CAMERA || hud->mode == MODE_SELECT) {
        eden_input_pointer_event(0, kClickIdentity, SCREEN_WIDTH / 2.0f, SCREEN_HEIGHT / 2.0f);
        return;
    }
    const int resolvedMode = isBuild ? g_toolMode : MODE_MINE;
    if (resolvedMode != MODE_PAINT && eden_crosshair_raycast().x == -1) return;
    hud->mode = resolvedMode;
    eden_input_pointer_event(0, kClickIdentity, SCREEN_WIDTH / 2.0f, SCREEN_HEIGHT / 2.0f);
}
void eden_click_end(int isBuild) {
    eden_input_pointer_event(2, kClickIdentity, SCREEN_WIDTH / 2.0f, SCREEN_HEIGHT / 2.0f);
}

// E/C/ESC: synthesize a tap on the real HUD button rects (Hud's public rbuild/rpaint/rmenu
// Buttons) rather than duplicating Hud.cpp's mode-toggle logic here — that logic lives inline in
// Hud::update's touch-handling loop (not a standalone function), so reusing the actual button
// hit-test via a real tap tracks any future layout/behavior change for free. `which`: 0=menu
// (ESC/rmenu, Classes/Hud.cpp), 1=blocks (E/rbuild, toggles MODE_PICK_BLOCK/MODE_BUILD,
// Classes/Hud.cpp), 2=colors (C/rpaint, toggles MODE_PICK_COLOR/MODE_PAINT, Classes/
// Hud.cpp).
// 3=save, 4=warp home, 5=photo, 6=exit (rsave/rhome/rcam/rexit — Hud::handlePickMenu,
// Classes/Hud.mm:878-931) — pass 30, the DOM pause menu (public/eden-pausemenu.js) that replaced
// the engine's own tiny 4-icon renderMenuScreen. Only take effect while hud->inmenu is true
// (handlePickMenu is itself only reachable from Hud::update's `if(inmenu)` guard), which the
// pause menu's own open()/close() keep in lockstep with by tapping `which=0` (rmenu) first.
// Hud's Button rects are in itouch's bottom-left-origin Y-up space (same space
// Hud.cpp's own inbox2(touches[i].mx,...) checks use) — eden_input_pointer_event's contract is
// top-left Y-down (see this file's header comment), and Input::touchesBegan flips Y for us, so
// feed it SCREEN_HEIGHT-y to land back on the button's real Y-up y after that flip.
static Button hudTapButtonRect(Hud* hud, int which) {
    switch (which) {
        case 0: return hud->rmenu;
        case 1: return hud->rbuild;
        case 2: return hud->rpaint;
        case 3: return hud->rsave;
        case 4: return hud->rhome;
        case 5: return hud->rcam;
        case 6: return hud->rexit;
        // 7 = fire/burn tool (rburn) — added so the web port can bind a key to it (F, by
        // default); Hud::update's own tap handler toggles MODE_BURN on/off exactly like a real
        // tap here would (Classes/Hud.cpp). One quirk inherited as-is from that same
        // handler (it no longer touches fly thrust since FM.3).
        case 7: return hud->rburn;
        case 8: return hud->rjumphit;     // FM.4: fly up while flying
        case 9: return hud->rcrouchhit;   // FM.4: fly down while flying
        case 10: return hud->rflyhit;     // FM.4: the fly-mode cycle button
        // UX.8-5: 11-19 the hotbar's nine cells, 20/21 its left/right chevrons (zero-sized while the strip
        // is hidden or the cell is outside the window, so a tap lands nowhere).
        case 11: case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19:
            return hud->hotbarButton(which - 11);
        case 20: return hud->hotbarButton(9);
        case 21: return hud->hotbarButton(10);
        default: return hud->rmenu;
    }
}
void eden_tap_hud_button_begin(int which) {
    if (!World::getWorld || !World::getWorld->hud) return;
    if (which < 0 || which > 21) return;
    // Select mode has no tool buttons: the block and colour keys open its pickers. Picking, they are the real buttons.
    if (BuildTools::active() && (which == 1 || which == 2)) { BuildTools::openPicker(which == 2); return; }
    if (BuildTools::inMode() && which == 7) return;
    Button b = hudTapButtonRect(World::getWorld->hud, which);
    float cx = b.origin.x + b.size.width / 2.0f;
    float cy = b.origin.y + b.size.height / 2.0f;
    eden_input_pointer_event(0, kHudTapIdentity, cx, SCREEN_HEIGHT - cy);
}
void eden_tap_hud_button_end(int which) {
    if (!World::getWorld || !World::getWorld->hud) return;
    if (which < 0 || which > 21) return;
    Button b = hudTapButtonRect(World::getWorld->hud, which);
    float cx = b.origin.x + b.size.width / 2.0f;
    float cy = b.origin.y + b.size.height / 2.0f;
    eden_input_pointer_event(2, kHudTapIdentity, cx, SCREEN_HEIGHT - cy);
}

// D.2p: turn the open block picker's page by `delta` (wraps). 1 = consumed (the picker was open),
// 0 = not open, so the caller's own meaning for the key/wheel applies. Native: `[` / `]` in
// Input_native.cpp. Web: `[` / `]` and the wheel in eden-input.js. Native's wheel goes through
// eden_ui_take_wheel() in Hud::update instead.
int eden_picker_page_step(int delta) {
    if (!World::getWorld || !World::getWorld->hud) return 0;
    return World::getWorld->hud->pickerPageStep(delta) ? 1 : 0;
}

// PAD.1: a pad's B / Start over an open picker. 1 = one was open.
int eden_picker_close(void) {
    if (!World::getWorld || !World::getWorld->hud) return 0;
    return World::getWorld->hud->closePicker() ? 1 : 0;
}

// A pad's LB / RB over a picker: blocks <-> colours. 1 = one was open.
int eden_picker_switch(void) {
    if (!World::getWorld || !World::getWorld->hud) return 0;
    return World::getWorld->hud->switchPicker() ? 1 : 0;
}
// A pad's Y in play: what the tool in hand uses, colours or blocks.
void eden_open_tool_menu(void) { if (World::getWorld && World::getWorld->hud && !BuildTools::inMode()) World::getWorld->hud->openToolMenu(); }

// PAD.6: a pad's X over a picker.
int eden_picker_assign(void) {
    if (!World::getWorld || !World::getWorld->hud) return 0;
    return World::getWorld->hud->pickerAssignFocused() ? 1 : 0;
}

// PAD.3: the pad in use went away. 0 = nothing to pause (no world, or a menu is up already), 1 = tap the menu
// button now, 2 = a picker was open and is closing, ask again.
int eden_ui_wants_cursor(void);
int eden_pad_lost_step(void) {
    World* w = World::getWorld;
    if (!w || w->game_mode == 0 || !w->hud) return 0;
    if (!w->hud->inmenu && w->hud->closePicker()) return 2;
    w->hud->sb->setStatus("Controller disconnected", 4.0f);
    return w->hud->inmenu || eden_ui_wants_cursor() ? 0 : 1;
}

// Is the engine's own pause-menu state (Hud::inmenu, toggled by a tap on rmenu) currently on?
// The DOM pause menu (public/eden-pausemenu.js) polls this each frame to know when the player
// tapped the in-game menu corner icon directly on the canvas (bypassing our DOM entirely, same as
// any other HUD button) so it can show its overlay in lockstep with the engine's real state
// rather than keeping its own parallel copy that could drift.
int eden_hud_in_menu(void) {
    if (!World::getWorld || !World::getWorld->hud) return 0;
    return World::getWorld->hud->inmenu ? 1 : 0;
}


// UX.8-3: the hotbar is the engine's (Classes/Hotbar: nine slots of block / painted block / colour, per
// world). These are the thin wrappers the key, wheel and pad translators and the selftests call.

void eden_hotbar_scroll(int dir) { if (!BuildTools::inMode()) Hotbar::get().scroll(dir); }

// UX.8-5: a hotbar number key. With a picker open and the mouse over one of its cells, that cell is
// assigned to slot n; otherwise Hud::hotbarActivate (select, re-select/empty opens the picker, retarget).
extern "C" int eden_ui_pointer(float* x, float* y);   // Input_native.cpp
void eden_hotbar_key(int n) {
    if (!World::getWorld || !World::getWorld->hud) return;
    Hud* hud = World::getWorld->hud;
    if (BuildTools::active()) { BuildTools::pressNumber(n); return; }   // the hotbar is not there; its toolbar is
    if (BuildTools::picking()) return;
    if (hud->mode == MODE_PICK_BLOCK || hud->mode == MODE_PICK_COLOR) {
        float x = 0, y = 0;
        if (eden_ui_pointer(&x, &y) && hud->hotbarAssignAt(n, (int)x, (int)y)) return;
    }
    hud->hotbarActivate(n);
}

// UX.8-5: right-click on the strip (cursor free) clears that slot. 1 = it was on the strip.
int eden_hotbar_right_click(float x, float yUp) {
    if (!World::getWorld || !World::getWorld->hud) return 0;
    const int c = World::getWorld->hud->hotbarCellAt(x, yUp);
    if (c == -1) return 0;
    if (c >= 0) {
        Hotbar::get().clear(c);
        World::getWorld->hud->sb->setStatus("Slot " + std::to_string(c + 1) + " cleared", 2.0f);
    }
    return 1;
}

int eden_get_hotbar_index(void) { return Hotbar::get().selected(); }

// The slot's block id or tool sentinel; TYPE_NONE for an empty, colour or mod-block slot.
int eden_get_hotbar_slot_type(int slot) {
    const HotbarSlot& s = Hotbar::get().slot(slot);
    return (s.kind == HOTBAR_BLOCK && s.mod.empty()) ? s.type : TYPE_NONE;
}

// Project audit 2026-07-30, row F3 — middle-click "pick block" (standard voxel-game affordance,
// requested from play, audit row 31). Reads whatever block is under the crosshair via the EXACT
// same raycast Player::processInput's MODE_MINE/PAINT/BURN branch uses (Classes/Player.cpp ~313:
// `findWorldCoords(touches[i].my, touches[i].mx, FC_DESTROY)` — note the swapped arg names, matched
// here rather than guessed, and `terrain->getLand(point.x, point.z, point.y)` with NO /2, which is
// specifically the FC_DESTROY-mode reading). No Classes/ edit: findWorldCoords computes its own camera matrices via
// cam->render2() inside the call rather than reading render-loop leftovers, so it's safe to call
// from any point in the frame, including here (a JS-invoked seam function, not the update/render
// pipeline itself).
int eden_pick_block_at_crosshair(void) {
    if (!World::getWorld || !World::getWorld->hud || !World::getWorld->terrain || BuildTools::inMode()) return TYPE_NONE;
    Point3D point = eden_crosshair_raycast();
    if (point.x == -1) return TYPE_NONE;
    int type = World::getWorld->terrain->getLand(point.x, point.z, point.y);
    int paint = World::getWorld->terrain->getColor(point.x, point.z, point.y);
    if (type == TYPE_CUSTOM) {   // MB.4: a host is never the held block; take the cell the crosshair is on (or its first one), with its paint (MB.10)
        const SmallHost* h = World::getWorld->terrain->hostAt(point.x, point.z, point.y);
        type = TYPE_NONE; paint = 0;
        if (h && fwc_cell.m) {
            type = sp_cellType(*h, fwc_cell.m, fwc_cell.cx, fwc_cell.cz, fwc_cell.cy);
            paint = sp_cellPaint(*h, fwc_cell.m, fwc_cell.cx, fwc_cell.cz, fwc_cell.cy);
        } else if (h) {
            type = h->type(0); paint = h->paint(0);
        }
        for (int i = 1; h && !type && i < h->count(); i++) { type = h->type(i); paint = h->paint(i); }
    }
    if (type == TYPE_NONE || type == -1 || type == TYPE_BEDROCK) return TYPE_NONE;   // FT.1: bedrock is never pickable
    World::getWorld->hud->blocktype = type;
    // The 35-cell picker only ever sets a fixed color (0, or 20 for doors) since it picks from a
    // fixed palette, not a placed block. This eyedropper picks a real in-world block, so carry its
    // actual paint color along too — otherwise middle-click-picking a painted block silently drops
    // the color and the next placed block comes out unpainted.
    World::getWorld->hud->block_paintcolor = paint;
    World::getWorld->hud->mode = MODE_BUILD;
    World::getWorld->hud->noteHand();   // UX.8-3: smart replace into the hotbar (painted blocks and mod blocks too)
    return type;
}

// Does the UI currently need a real, visible mouse cursor? True in the menu and in the block and
// colour pickers, which are grid-of-swatches screens you point at — pointer lock hides the cursor
// and converts mousemove to look deltas, so with it held the pickers are unusable. This is the
// Minecraft convention (inventory releases the mouse, closing it re-grabs). Polled from JS each
// frame rather than pushed, because the pickers can also be opened/closed by engine-side paths
// (the HUD buttons) that never route through our key handlers.
extern "C" int eden_console_menu_active(void);   // Menu.cpp (C.3)

int eden_ui_wants_cursor(void) {
    // A GLDialog (native's world-type/height chooser, the ESC-menu Home popup) is a modal you
    // point at, and it can be raised from an in-game path that has already cleared hud->inmenu
    // (Hud::handlePickMenu sets inmenu=false in the same breath as showAlertWarpHome()). Without
    // this term the native mouse-capture predicate re-grabs the pointer the instant the dialog
    // opens and its buttons become unclickable. Permanently false on web (DOM overlays instead).
    if (GLDialog::active()) return 1;
    if (eden_console_menu_active()) return 1;   // C.3: the Console is pointed at and typed into
    if (ModMenuScreen::isOpen()) return 1;      // K.7-3a: a mod's menu is pointed at
    if (MapScreen::isOpen() || ServerMenu::isOpen()) return 1;
    if (!World::getWorld) return 1;
    if (World::getWorld->game_mode == 0) return 1;  // menu
    if (!World::getWorld->hud) return 1;
    const int m = World::getWorld->hud->mode;
    return (m == MODE_PICK_BLOCK || m == MODE_PICK_COLOR) ? 1 : 0;
}

// Fly mode. Plain mutable globals in Classes/Player.cpp (Off at reset; Settings > Allow fly gates
// the V / HUD cycle, FM.1). FLY_UP/FLY_DOWN move with it; they gate the vertical controls, which
// are meaningless on foot.
// Jump. Player::preupdate reads `hud->m_jump` (Classes/Player.cpp) — it is the HUD jump
// button's state, not an input event, so it has to be held for as long as the key is down. With
// fly mode off (now the default) Space had no effect at all, because the only thing bound to it
// was fly thrust.
// Held for as long as the key is down, via a SYNTHETIC TOUCH on the HUD's jump button rather than
// by writing hud->m_jump. Writing the flag directly does nothing: Hud::update clears m_jump at the
// top of every frame (Hud.cpp) and re-derives it purely from whether a touch is inside
// `rjumphit` — so a value set from JS between frames is gone before Player::preupdate reads it.
// (Exactly the same trap as `use_joystick`; assume any hud-> input flag is frame-derived.)
static const int kJumpTouchIdentity = -7;  // distinct from the mouse (-1) and the HUD-tap identity

void eden_set_jump(int down) {
    if (!World::getWorld || !World::getWorld->hud) return;
    extern bool FLY_MODE;
    // While flying, Space is the ascend control (eden_set_fly_thrust owns it) and must not also
    // jump — the two would fight over vertical velocity. Only gate the PRESS: if fly mode toggles
    // on while the synthetic touch is down, the release must still go through, or the touch is
    // stranded on rjumphit and Hud::update re-derives m_jump as held forever once fly toggles
    // back off (the touch never began per FLY_MODE's eyes, so it can never "end" either).
    if (down && FLY_MODE) return;
    Button b = World::getWorld->hud->rjumphit;
    float cx = b.origin.x + b.size.width / 2.0f;
    float cy = b.origin.y + b.size.height / 2.0f;
    eden_input_pointer_event(down ? 0 : 2, kJumpTouchIdentity, cx, SCREEN_HEIGHT - cy);
}

// Per-frame UI bookkeeping, polled from the page alongside eden_ui_wants_cursor().
//
// Opening a picker sets hud->mode to MODE_PICK_BLOCK/MODE_PICK_COLOR, and closing it drops back to
// MODE_CAMERA — so a player who had selected build (or mine/paint/burn) loses that mode just by
// glancing at the block picker, and has to re-pick it every time. On touch that is survivable
// because the mode buttons are right there; with a mouse and a crosshair it makes click-to-build
// unusable. So: remember the last real action mode and restore it on the picker -> camera edge,
// and only on that edge, so any deliberate switch to MODE_CAMERA still sticks.
// ---------------------------------------------------------------------------------------------
// Translucent block preview ("ghost block"), pass 27 — an OPT-IN toggle, default OFF.
//
// The engine already draws this: Player::render (Classes/Player.cpp) draws a translucent
// Graphics::drawCube at `touches[i].preview` for any touch that is inuse-by-Player, still DOWN,
// still counts as a tap (`placeBlock`), has a latched `previewtype`, and has been held for a
// nonzero time. On a touchscreen that is a press-and-hold: you see where the block will land
// before you lift. With a mouse a click is a press and a release in the same gesture, so the
// preview only ever flashed — which is why it looked like an undiscoverable quirk rather than a
// feature. This makes it a persistent crosshair ghost instead.
//
// The mechanism is a PERSISTENT SYNTHETIC TOUCH parked at the crosshair, never released:
//   * `inuse` is set to Player's usage_id directly, so Hud::update never gets a chance to claim
//     it (Hud only takes touches with inuse==0) and it cannot trip a HUD button.
//   * `moved` stays TRUE with `movecam` FALSE, which puts it in Player::processInput's re-latch
//     branch (Classes/Player.cpp) EVERY frame — that is what makes the ghost follow the
//     crosshair instead of freezing where it was first placed. (The claim branch at :240 only
//     runs for inuse==0 and would latch once.)
//   * it is never given M_RELEASE, and M_RELEASE is the ONLY thing that places/mines a block
//     (Classes/Player.cpp), so this can never edit the world by itself.
// It occupies the LAST touch slot; Input::touchesBegan allocates from index 0 upward, so real
// touches keep four slots and only collide here under a 5-finger gesture (the setup below
// declines to claim the slot if a real touch already holds it).
//
// ONE KNOWN SIDE EFFECT, and why it is opt-in rather than on by default: a second live touch
// makes Player::processInput's `num > 1` branch (Classes/Player.cpp) clear `movecam` on
// EVERY down touch, which disables touch drag-to-look for as long as the ghost is showing. That
// costs nothing on the desktop control scheme this ships with (looking is pointer-lock mouse
// deltas, which bypass touches entirely — eden_apply_look_delta), but it would matter on a real
// touchscreen, so the setting stays off unless the player asks for it.
//
// Applies to build AND the destructive modes because that is exactly what the engine's own
// preview does: MODE_BUILD ghosts the selected block type at the placement cell, MODE_MINE/
// PAINT/BURN outline the targeted cell with TYPE_CLOUD (Classes/Player.cpp).
static const int kPreviewSlot = MAX_TOUCHES - 1;
static const int kPlayerUsageId = TOUCH_PLAYER;

static bool g_blockPreview = false;   // opt-in; the page persists the user's choice
static bool g_previewLive = false;    // do we currently own kPreviewSlot?

static void eden_clear_preview_touch(itouch& t) {
    t.down = M_NONE;
    t.inuse = 0;
    t.moved = 0;
    t.movecam = false;
    t.placeBlock = false;
    t.previewtype = TYPE_NONE;
    t.etime = 0;
    t.touch_id = NULL;
}

static void eden_update_block_preview(void) {
    Input* input = Input::getInput();
    if (!input) return;
    itouch& t = input->touches[kPreviewSlot];

    bool want = false;
    if (g_blockPreview && World::getWorld && World::getWorld->hud &&
        World::getWorld->game_mode != 0) {
        const int m = World::getWorld->hud->mode;
        want = (m == MODE_BUILD || m == MODE_MINE || m == MODE_PAINT || m == MODE_BURN);
    }

    if (!want) {
        if (g_previewLive) { eden_clear_preview_touch(t); g_previewLive = false; }
        return;
    }
    if (!g_previewLive) {
        if (t.down != M_NONE) return;   // a real touch holds the slot; try again next frame
        eden_clear_preview_touch(t);    // start from a known state (previewtype/etime cleared)
        g_previewLive = true;
    }

    // Crosshair = screen centre, in the BOTTOM-LEFT-ORIGIN, Y-UP space `itouch` stores (see this
    // file's COORDINATE CONTRACT note): a real touch's y goes through Input::touchesBegan's
    // `scr_height - point.y` flip before it lands in mx/my, and this writes mx/my directly.
    const int cx = (int)(SCREEN_WIDTH / 2.0f);
    const int cy = (int)(input->scr_height - SCREEN_HEIGHT / 2.0f);
    t.touch_id = NULL;
    t.inuse = kPlayerUsageId;
    t.down = M_DOWN;
    t.movecam = false;
    t.placeBlock = true;
    t.moved = 1;
    t.mx = t.pmx = t.fx = cx;
    t.my = t.pmy = t.fy = cy;
    // Clear the latched type every frame so the ghost DISAPPEARS when the crosshair is on nothing
    // placeable (sky, or a cell that is already solid). Player::processInput only ever writes
    // `previewtype` on a successful raycast, never clears it, so without this the ghost would
    // freeze at the last valid cell — which is right for a held finger (the engine's own
    // press-and-drag behaviour) but wrong for a crosshair that is always on. Safe in either rAF
    // ordering: this runs between engine frames, so the clear is always followed by a fresh
    // processInput latch before the next Player::render.
    t.previewtype = TYPE_NONE;
}

void eden_set_block_preview(int on) {
    g_blockPreview = (on != 0);
    eden_update_block_preview();
}

int eden_get_block_preview(void) { return g_blockPreview ? 1 : 0; }

// H.5: the F1 / F2 keybinds. Screenshot reuses the camera mode's own path (Hud::render takes the
// shot, plays the shutter, and drops back to build mode), so it stays one code path with the button.
void eden_toggle_hide_hud(void) {
    if (World::getWorld && World::getWorld->hud) World::getWorld->hud->hideui = !World::getWorld->hud->hideui;
}
void eden_take_screenshot(void) {
    if (!World::getWorld || !World::getWorld->hud) return;
    World::getWorld->hud->mode = MODE_CAMERA;
    World::getWorld->hud->take_screenshot = true;
}

void eden_ui_tick(void) {
    if (!World::getWorld || !World::getWorld->hud) return;
    if (World::getWorld->game_mode == 0) {
        if (g_previewLive) eden_update_block_preview();  // tears the ghost touch down on menu exit
        return;
    }
    eden_update_block_preview();
    static int lastActionMode = -1;
    static int prevMode = -1;
    const int m = World::getWorld->hud->mode;
    eden_track_tool_mode(m);
    if (m == MODE_BUILD || m == MODE_MINE || m == MODE_PAINT || m == MODE_BURN) lastActionMode = m;
    const bool leftPicker = (prevMode == MODE_PICK_BLOCK || prevMode == MODE_PICK_COLOR);
    if (leftPicker && m == MODE_CAMERA && lastActionMode != -1) {
        World::getWorld->hud->mode = lastActionMode;
    }
    prevMode = World::getWorld->hud->mode;
}

void eden_set_fly_mode(int on) {   // programmatic: ignores FLY_ALLOWED (selftests rely on it)
    fly_set_state(on ? 1 : 0);
}

int eden_get_fly_mode(void) {      // flying (Fly or Noclip)
    extern bool FLY_MODE;
    return FLY_MODE ? 1 : 0;
}

void eden_cycle_build_size(void) { if (World::getWorld && World::getWorld->hud) World::getWorld->hud->cycleBuildDiv(); }   // MB.4: the buildSize key
void eden_toggle_fly_mode(void) { fly_toggle_state(); }   // Off <-> Fly; likewise
void eden_cycle_fly_mode(void) { fly_cycle_state(); }   // Off -> Fly -> Noclip -> Off; no-op unless allowed



void eden_set_fly_allowed(int on) {
    extern bool FLY_ALLOWED;
    FLY_ALLOWED = (on != 0);
    if (!FLY_ALLOWED && fly_get_state() != 0) fly_set_state(0);
}

int eden_get_fly_allowed(void) {
    extern bool FLY_ALLOWED;
    return FLY_ALLOWED ? 1 : 0;
}

// H.12: Video › Camera view (0 first person, 1 third behind, 2 third front). Set through
// Settings.cpp's camera_view row; the F5 key cycles that row (eden_cycle_camera_view).
void eden_set_camera_view(int view) {   // CAMERA_VIEW: Classes/Globals.h
    CAMERA_VIEW = (view >= 0 && view <= 2) ? view : 0;
}

int eden_get_camera_view(void) {
    return CAMERA_VIEW;
}





} // extern "C"
