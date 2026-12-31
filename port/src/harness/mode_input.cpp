// G.4: split out of the old eden_main_native.cpp (see harness.h). Mode group "input".
#include "harness.h"
#include "../../../Classes/Terrain.h"      // getLandc2
#include "../../../Classes/Util.h"         // findWorldCoords (FIX.3 legs)
#include "../../../Classes/Hud.h"          // --gamepad-selftest reads mode, inmenu, m_jump
#include "../../../Classes/Hotbar.h"
#include "../../../Classes/ToolWheel.h"
#include "../../../Classes/UseAction.h"
#include "../../../Classes/CmdScript.h"
#include "../../../Classes/FileManager.h"
#include "../../../Classes/Model.h"
#include "../../../Classes/ModScript.h"
#include "../../../Classes/Globals.h"
#include "../../../Classes/Joystick.h"
#include "../../../Classes/GLWidgets.h"    // GLW::Focus
#include "../../../Classes/GLDialog.h"
#include "eden_prefs.h"
#include "../../../Classes/SettingsMenu.h"
#include "../../../Classes/NewWorldMenu.h"
#include "../../../Classes/ServerFormMenu.h"
#include "../../../Classes/ServerListMenu.h"
#include "../../../Classes/ModMenuScreen.h"
#include "../../../Classes/ConsoleMenu.h"
#include "../seam/ActiveInput.h"
#include "PadGlyphs.h"
#include "../seam/eden_settings.h"
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace harness;

// What a held pad button drives (Player.cpp's globals), for --gamepad-selftest.
extern bool FLY_UP;
extern bool FLY_DOWN;
extern bool CROUCH_HELD;
extern bool CROUCH_PAD;
extern "C" int eden_get_crouch_enabled(void);
extern "C" void eden_crosshair_target(int out[4]);   // Input.cpp
extern int CAMERA_VIEW;
extern bool CREATURES_ON;
extern CGRect padbounds;                      // Joystick.cpp: the on-screen stick
extern "C" int eden_get_crosshair(void);      // Settings.cpp
extern "C" int eden_get_hotbar_shown(void);

namespace harness {
namespace g_input {


// ---------------------------------------------------------------------------------------------
// The bundled map has a HARD BORDER, and this harness's default origin sits exactly on it.
// ---------------------------------------------------------------------------------------------
// Classes/Player.cpp's preupdate clamps pos.x and pos.z into
//     [4096*CHUNK_SIZE - GSIZE/2, 4096*CHUNK_SIZE + GSIZE/2]
// on every world carrying DEFAULT_LEVEL_SEED — which is every world these selftests create. GSIZE
// is T_SIZE*10 = 2880 and 4096*CHUNK_SIZE is 65536, so the playable square is [64096, 66976] on
// both axes, and this file's default `--at=1440,40,1440` (shared, verbatim, with
// web-port-final:web/tools/headless-mesh-checksum.js) is OUTSIDE it on both axes. The engine clamps it to exactly
// the south-west corner, 64096,64096 — which is where every scripted run has been standing.
//
// THAT CLAMP, NOT THE INPUT PATH AND NOT TERRAIN, IS THE "moved 0.00 blocks" FLAKE. A player on
// the corner cannot move in -X or -Z at all: `pos.x += vel.x*etime` runs, the clamp puts pos.x
// straight back, and the reported displacement is EXACTLY zero — the tell that separates this from
// a blocked player, who always drifts a fraction. Measured with a per-frame dump: velocity built
// normally to -112 blocks/s while pos.x and pos.z never left 64096.0000, with the whole 9x9
// neighbourhood reading air. Whether a run passed was decided by the spawn's random yaw: the ~half
// of the circle pointing into the map moved 40-70 blocks, the other half moved 0.00 or a fraction.
// That is the "1 in 6" both movement selftests have been flaking at, and the previous sessions'
// hill-and-retry story was fitting a curve to it.
//
// So the movement selftests start at the map's CENTRE instead — 1440 blocks of clearance in every
// direction, which no 300-frame push can reach. An explicit --at still wins: a human debugging a
// specific spot is entitled to stand on the border.
//
// The CHECKSUM modes deliberately keep the corner origin. It is a fixed, in-bounds-after-clamping
// position that every platform lands on identically, which is all criterion 2 asks of it, and
// re-recording c26fa4fd2a5b2660 / 49b71a4e16afb125 / b19d3e33a8717c60 across four platforms buys
// nothing. What was wrong was the belief about where it was, not the number. (B.5b-1a did
// re-record them, for a different reason: it changed which columns are meshed. The current values
// live in .github/scripts/check-stage1.py.)
// X.6: the clamp is skipped on "unbounded" worlds (FileManager::worldUnbounded); fresh worlds still clamp.
constexpr float kMapCentre = (float)(4096 * CHUNK_SIZE);
constexpr float kMapHalf   = (float)(GSIZE / 2);

// Teleport for a movement check: the map centre unless the caller named a spot.
void teleport_for_movement() {
    if (g_opt.haveAt) {
        eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
        return;
    }
    eden_console_teleport(kMapCentre, g_opt.at[1], kMapCentre);
}

// ...and then SAY SO if we are on the border anyway. Without this the failure mode above is
// indistinguishable from a dead translator, which is what cost two sessions; with it, a run that
// somehow ends up clamped names itself. 64 blocks is comfortably more than the ~70 a 300-frame
// full-speed fly push covers.
void check_clear_of_map_border(const char* what) {
    const PlayerState p = player_state();
    const float marginX = std::fmin(p.x - (kMapCentre - kMapHalf), (kMapCentre + kMapHalf) - p.x);
    const float marginZ = std::fmin(p.z - (kMapCentre - kMapHalf), (kMapCentre + kMapHalf) - p.z);
    char detail[160];
    std::snprintf(detail, sizeof(detail), "at %.1f,%.1f — %.0f/%.0f blocks from the X/Z border",
                  p.x, p.z, marginX, marginZ);
    check(marginX > 64.0f && marginZ > 64.0f, what, detail);
}

// Rise until nothing can be in the way. Shared by --input-selftest and --gamepad-selftest.
// A player standing INSIDE a hill cannot walk, which is a correct engine behaviour that reads as
// "input is broken" from here — so ascend until y stops rising (the world ceiling, or a slab
// overhead) rather than for a fixed count. Uses the real key path so it still exercises the
// translator.
//
// THIS IS NOT THE FIX FOR THE "moved 0.00 blocks" FLAKE, though two sessions believed it was and
// this comment used to say so. That was the map-border clamp; see teleport_for_movement() above.
// The tell those sessions had and did not read: a player pressed against rock still drifts a
// fraction, and the flake reported EXACTLY zero. Clearing the terrain is still worth doing — it is
// why the check can use a 0.5-block threshold instead of arguing about scenery — but it is
// housekeeping, not the cure.
void rise_until_clear(int maxFrames) {
    if (!eden_get_fly_mode()) {
        set_setting_by_key("fly", 1);   // FM.1: V only cycles when "Allow fly" is on
        push_key(SDL_SCANCODE_V, true);
        push_key(SDL_SCANCODE_V, false);
        tick(10);
    }
    // ...but NOT past the top of the world. Fly mode has no ceiling of its own, so "rise until it
    // stops" can park the player above the block array entirely (y 93 in a 64-tall world was
    // reached here), and horizontal travel is much slower up there — MEASURED, not explained:
    // 0.8 blocks in the same 300 frames that cover 44 lower down, with the same axes reaching
    // eden_set_move_input either way. Worth knowing if a future session sees "the player barely
    // moves" while flying high; it is not a state normal play reaches, so the harness just stays
    // out of it rather than this being chased here.
    const float ceiling = (float)g_opt.height - 8.0f;
    push_key(SDL_SCANCODE_SPACE, true);
    float lastY = player_state().y;
    int spent = 0;
    while (spent < maxFrames) {
        tick(60);
        spent += 60;
        const float y = player_state().y;
        if (y >= ceiling) break;           // high enough; do not leave the world
        if (y - lastY < 0.05f) break;      // stopped climbing: something solid overhead
        lastY = y;
    }
    push_key(SDL_SCANCODE_SPACE, false);
    tick(60);
}

// ---------------------------------------------------------------------------------------------
// --fly-selftest (FM.2): noclip physics, WORKING/fly-modes-plan-2026-10-23.md §3.2–3.4. Fixed
// 1/60 s etime, W and Space through the real key path, look set on the Player. Measures Fly's
// real cruise (what NOCLIP_SPEED was chosen against), then noclip: cruise, pitch steers, crisp
// stop, passes a wall Fly stops at, lava does nothing, the y floor, unstick in stone vs no drop
// in open air, and a long run that streaming keeps up with (run it at --radius=9 and 16).
// FM.4 adds the cycle/toast and touch gates; --fly-mutate=move calls move() in noclip again and
// the wall gate must FAIL (native.yml runs it on linux/windows).
// ---------------------------------------------------------------------------------------------
int run_fly_selftest() {
    g_selftestTag = "eden-fly";
    g_tickInput = true;   // W/Space/Ctrl/Shift reach the engine through the input tick
    const char* name = g_opt.world.empty() ? "fly-selftest" : g_opt.world.c_str();
    if (!open_world(name, g_opt.height)) return 1;
    g_app->setFixedEtime(1.0f / 60.0f);
    tick(60);
    Player* pl = World::getWorld->player;
    char d[240];
    auto fill = [](int x0, int x1, int z0, int z1, int y0, int y1, int type) {
        for (int x = x0; x <= x1; ++x)
            for (int z = z0; z <= z1; ++z)
                for (int y = y0; y <= y1; ++y) eden_console_setblock(x, z, y, type);
    };
    auto at = [&](float x, float y, float z) {
        eden_console_teleport(x, y, z);
        tick(2);
        pl->vel = MakeVector(0, 0, 0);
        pl->yaw = 0; pl->pitch = 0;   // yaw 0 faces +x
    };
    auto speed_over = [&](int n) {   // blocks/s over the next n ticks, 3D
        const Vector a = pl->pos;
        tick(n);
        const Vector b = pl->pos;
        const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz) * 60.0f / (float)n;
    };
    const int bx = (int)kMapCentre, bz = (int)kMapCentre, by = g_opt.height - 8;
    fill(bx - 2, bx + 90, bz - 2, bz + 2, by - 2, by + 3, TYPE_NONE);   // an open corridor along +x


    if (!mutation_known("eden-fly", "--fly-mutate", g_opt.flyMutate, {"move"})) return 2;
    NOCLIP_MUTATE_MOVE = g_opt.flyMutate == "move";
    auto press = [&](SDL_Scancode k) { push_key(k, true); tick(2); push_key(k, false); tick(2); };
    auto toast = [&]() -> std::string {
        const std::string* t = World::getWorld->hud->sb->current();
        return t ? *t : std::string("(none)");
    };

    // UX.5: F11 flips the Fullscreen setting (headless has no window: the wanted flag is the state
    // the window follows), and flips it back.
    {
        const int f0 = eden_window_fullscreen_wanted();
        press(SDL_SCANCODE_F11);
        const int f1 = eden_window_fullscreen_wanted();
        press(SDL_SCANCODE_F11);
        const int f2 = eden_window_fullscreen_wanted();
        std::snprintf(d, sizeof(d), "wanted %d -> %d -> %d", f0, f1, f2);
        check(f0 == 0 && f1 == 1 && f2 == 0, "UX.5: F11 toggles fullscreen", d);
    }

    // FM.4 gate 1: V cycles Off -> Fly -> Noclip -> Off and the toast says so.
    set_setting_by_key("fly", 1);
    fly_set_state(0);
    at(bx + 0.5f, by + 0.5f, bz + 0.5f);
    std::string tt[3]; int st[3];
    for (int i = 0; i < 3; ++i) { press(SDL_SCANCODE_V); tt[i] = toast(); st[i] = fly_get_state(); }
    std::snprintf(d, sizeof(d), "states %d %d %d, toasts '%s' '%s' '%s'", st[0], st[1], st[2], tt[0].c_str(), tt[1].c_str(), tt[2].c_str());
    check(st[0] == 1 && st[1] == 2 && st[2] == 0 && tt[0] == "Fly ON" && tt[1] == "NOCLIP on" && tt[2] == "Fly OFF",
          "V cycles Off -> Fly -> Noclip -> Off with the toast", d);

    // Gate 2: Allow fly off pins Off, no toast; turning it off in noclip leaves noclip, clear of solids.
    set_setting_by_key("fly", 0);
    World::getWorld->hud->sb->clear();
    for (int i = 0; i < 3; ++i) press(SDL_SCANCODE_V);
    std::snprintf(d, sizeof(d), "state %d, toast '%s'", fly_get_state(), toast().c_str());
    check(fly_get_state() == 0 && toast() == "(none)", "Allow fly off: V does nothing, no toast", d);
    set_setting_by_key("fly", 1);
    fill(bx + 30, bx + 32, bz - 1, bz + 1, by - 1, by + 1, TYPE_STONE);
    fly_set_state(2);
    at(bx + 31.5f, by + 0.5f, bz + 0.5f);   // inside the block
    tick(5);
    set_setting_by_key("fly", 0);
    tick(2);
    std::snprintf(d, sizeof(d), "state %d, blocked %d", fly_get_state(), (int)pl->boxBlocked());
    check(fly_get_state() == 0 && !pl->boxBlocked(), "turning Allow fly off in noclip leaves it, clear of solids", d);
    fill(bx + 30, bx + 32, bz - 1, bz + 1, by - 1, by + 1, TYPE_NONE);
    set_setting_by_key("fly", 1);

    // Gate 7: touch. Jump/crouch slots are fly up/down (m_jump never set), fire/pickaxe taps no
    // longer move y, the cycle button cycles only when allowed.
    fly_set_state(1);
    at(bx + 0.5f, by + 0.5f, bz + 0.5f);
    tick(30);
    Hud* hud = World::getWorld->hud;
    bool jumpSeen = false;
    float ty = pl->pos.y;
    eden_tap_hud_button_begin(8);
    for (int i = 0; i < 60; ++i) { tick(1); if (hud->m_jump) jumpSeen = true; }
    const bool upFlag = hud->m_flyup;
    eden_tap_hud_button_end(8);
    tick(30);
    const float up = pl->pos.y - ty;
    ty = pl->pos.y;
    eden_tap_hud_button_begin(9);
    for (int i = 0; i < 60; ++i) { tick(1); if (hud->m_jump) jumpSeen = true; }
    const bool downFlag = hud->m_flydown;
    eden_tap_hud_button_end(9);
    tick(30);
    const float down = pl->pos.y - ty;
    std::snprintf(d, sizeof(d), "hold jump slot: dy %+.2f (m_flyup %d); crouch slot: dy %+.2f (m_flydown %d); m_jump seen %d",
                  up, (int)upFlag, down, (int)downFlag, (int)jumpSeen);
    check(up > 2.0f && down < -2.0f && upFlag && downFlag && !jumpSeen, "touch: jump/crouch slots are fly up/down while flying", d);
    tick(60);
    ty = pl->pos.y;
    for (int b : {7, 1, 7, 1}) { eden_tap_hud_button_begin(b); tick(4); eden_tap_hud_button_end(b); tick(4); }   // fire x2, blocks x2 (each toggles back)
    tick(30);
    std::snprintf(d, sizeof(d), "dy %+.3f after tapping fire/blocks in Fly", pl->pos.y - ty);
    check(std::fabs(pl->pos.y - ty) < 0.05f, "touch: fire and block taps no longer move y", d);
    fly_set_state(0);
    eden_tap_hud_button_begin(10); tick(4); eden_tap_hud_button_end(10); tick(4);
    const int s1 = fly_get_state();
    eden_tap_hud_button_begin(10); tick(4); eden_tap_hud_button_end(10); tick(4);
    const int s2 = fly_get_state();
    set_setting_by_key("fly", 0);
    fly_set_state(0);
    tick(2);
    eden_tap_hud_button_begin(10); tick(4); eden_tap_hud_button_end(10); tick(4);
    const int s3 = fly_get_state();
    set_setting_by_key("fly", 1);
    std::snprintf(d, sizeof(d), "allowed: %d then %d; not allowed: %d", s1, s2, s3);
    check(s1 == 1 && s2 == 2 && s3 == 0, "touch: the cycle button cycles only when Allow fly is on", d);
    fly_set_state(0);

    // EFF.14: noclip leaves the player's box where it was switched on; an angry creature there must
    // push nobody. The standing player first, so a creature that never got angry fails too.
    {
        const bool creatures = CREATURES_ON;
        CREATURES_ON = true;
        const int sx = bx + 10;
        fill(sx - 6, sx + 6, bz - 2, bz + 2, by - 3, by - 3, TYPE_STONE);
        const float sy = by - 2 + 0.95f;
        auto hardest_push = [&](bool noclip) {
            float best = 0;
            for (int n = 0; n < 4; ++n) {
                fly_set_state(0);
                at(sx + 0.5f, sy, bz + 0.5f);
                tick(30);
                const Vector spot = pl->pos;   // the box is here
                if (noclip) {
                    fly_set_state(2);
                    at(spot.x + 9, spot.y + 2, spot.z);
                }
                int slot = -1;
                if (!SpawnCreatureAt(M_CHARGER, MakeVector(spot.x + 4, spot.y, spot.z))) return -1.0f;
                CreatureSpawns(&slot);
                tick(2);
                HitModel(slot, MakeVector(spot.x + 6, spot.y, spot.z));   // a charger always gets angry
                tick(90);
                CreatureSetPos(slot, spot);
                for (int i = 0; i < 5; ++i) {
                    tick(1);
                    const float v = std::sqrt(pl->vel.x * pl->vel.x + pl->vel.z * pl->vel.z);
                    if (v > best) best = v;
                }
                RemoveCreature(slot);
                pl->life = 1; pl->dead = false;
            }
            return best;
        };
        const float standing = hardest_push(false), ghost = hardest_push(true);
        CREATURES_ON = creatures;
        fly_set_state(0);
        fill(sx - 6, sx + 6, bz - 2, bz + 2, by - 3, by - 3, TYPE_NONE);
        std::snprintf(d, sizeof(d), "hardest push: standing %.2f b/s, noclip 9 blocks away %.2f b/s", standing, ghost);
        check(standing > 2.0f && ghost >= 0 && ghost < 0.1f, "EFF.14: noclip leaves no box for creatures to hit", d);
    }

    // Fly's real cruise (plan §3.2: measure before choosing NOCLIP_SPEED).
    fly_set_state(1);
    at(bx + 0.5f, by + 0.5f, bz + 0.5f);
    push_key(SDL_SCANCODE_W, true);
    tick(240);
    const float flyCruise = speed_over(60);
    push_key(SDL_SCANCODE_W, false);
    std::printf("[eden-fly] Fly cruise (W, fly_accel 1, 60 Hz): %.1f b/s; NOCLIP_SPEED %.1f\n",
                flyCruise, NOCLIP_SPEED);

    // Noclip cruise and crisp stop.
    fly_set_state(2);
    at(bx + 0.5f, by + 0.5f, bz + 0.5f);
    push_key(SDL_SCANCODE_W, true);
    tick(60);
    const float ncCruise = speed_over(30);
    push_key(SDL_SCANCODE_W, false);
    tick(30);
    const float ncStopped = speed_over(6);
    std::snprintf(d, sizeof(d), "%.1f b/s (NOCLIP_SPEED %.1f)", ncCruise, NOCLIP_SPEED);
    check(std::fabs(ncCruise - NOCLIP_SPEED) < NOCLIP_SPEED * 0.05f, "noclip cruise is NOCLIP_SPEED", d);
    std::snprintf(d, sizeof(d), "%.3f b/s 0.5 s after release", ncStopped);
    check(ncStopped < 0.5f, "noclip stops crisply on release", d);

    // Pitch steers: +45 rises, 0 stays level.
    at(bx + 0.5f, by - 1.5f - 10.0f, bz + 0.5f);   // start lower so the rise fits under the clamp
    pl->pitch = 45;
    float y0 = pl->pos.y;
    push_key(SDL_SCANCODE_W, true);
    tick(60);
    const float riseUp = pl->pos.y - y0;
    pl->pitch = 0;
    tick(30);   // let vel.y decay
    y0 = pl->pos.y;
    tick(60);
    const float riseLevel = pl->pos.y - y0;
    push_key(SDL_SCANCODE_W, false);
    tick(30);
    std::snprintf(d, sizeof(d), "pitch +45: dy %.2f in 1 s; pitch 0: dy %.3f", riseUp, riseLevel);
    check(riseUp > 2.0f && std::fabs(riseLevel) < 0.1f, "noclip: look pitch steers the movement", d);

    // A wall Fly stops at, noclip passes.
    const int wx = bx + 8;
    fill(wx, wx, bz - 2, bz + 2, by - 2, by + 3, TYPE_STONE);
    fly_set_state(1);
    at(bx + 0.5f, by + 0.5f, bz + 0.5f);
    push_key(SDL_SCANCODE_W, true);
    tick(120);
    push_key(SDL_SCANCODE_W, false);
    const float flyX = pl->pos.x;
    fly_set_state(2);
    at(bx + 0.5f, by + 0.5f, bz + 0.5f);
    push_key(SDL_SCANCODE_W, true);
    tick(120);
    push_key(SDL_SCANCODE_W, false);
    const float ncX = pl->pos.x;
    std::snprintf(d, sizeof(d), "wall at x+%d: Fly reached x+%.1f, noclip x+%.1f", wx - bx, flyX - bx, ncX - bx);
    check(flyX < wx && ncX > wx + 2, "noclip passes a wall Fly stops at", d);

    // Unstick: inside solid stone pops up to air; in open air leaving noclip moves nothing.
    tick(30);
    at(wx + 0.5f, by + 0.5f, bz + 0.5f);   // inside the wall (noclip still on)
    tick(10);
    y0 = pl->pos.y;
    const bool wasBlocked = pl->boxBlocked();
    fly_set_state(0);
    std::snprintf(d, sizeof(d), "blocked %d -> %d, y %.2f -> %.2f", wasBlocked, (int)pl->boxBlocked(), y0, pl->pos.y);
    check(wasBlocked && !pl->boxBlocked() && pl->pos.y - y0 <= 7.0f && pl->pos.y > y0,
          "leaving noclip inside stone pops up to air", d);
    fly_set_state(2);
    at(bx + 40.5f, by + 0.5f, bz + 0.5f);
    tick(10);
    y0 = pl->pos.y;
    fly_set_state(0);
    std::snprintf(d, sizeof(d), "y %.3f -> %.3f", y0, pl->pos.y);
    check(pl->pos.y == y0, "leaving noclip in open air does not drop to the floor", d);

    // SRC.0: momentum carries out of noclip in open air (an unstick above still zeroes it).
    fly_set_state(2);
    at(bx + 40.5f, by + 0.5f, bz + 0.5f);
    pl->vel = MakeVector(6.0f, 0.0f, 3.0f);
    const float vx0 = pl->vel.x, vz0 = pl->vel.z;
    fly_set_state(0);
    std::snprintf(d, sizeof(d), "vel (%.3f, %.3f, %.3f) from (%.3f, 0, %.3f)", pl->vel.x, pl->vel.y, pl->vel.z, vx0, vz0);
    check(std::fabs(pl->vel.x - vx0) < vx0 * 0.01f && std::fabs(pl->vel.z - vz0) < vz0 * 0.01f,
          "leaving noclip in open air keeps horizontal momentum", d);

    // Lava: noclip is invulnerable, Fly is not.
    const int lx = bx + 60;
    fill(lx - 1, lx + 1, bz - 1, bz + 1, by - 1, by + 2, TYPE_LAVA);
    auto lava_life = [&](int state) {
        fly_set_state(state);
        at(lx + 0.5f, by + 0.5f, bz + 0.5f);
        pl->life = 1; pl->dead = false;
        float lo = 1;
        for (int i = 0; i < 120; ++i) { tick(1); if (pl->life < lo) lo = pl->life; }
        return lo;
    };
    const float ncLife = lava_life(2), flyLife = lava_life(1);
    fill(lx - 1, lx + 1, bz - 1, bz + 1, by - 1, by + 2, TYPE_NONE);
    fly_set_state(0);
    pl->life = 1; pl->dead = false;
    tick(10);
    std::snprintf(d, sizeof(d), "lowest life in 2 s of lava: noclip %.3f, Fly %.3f", ncLife, flyLife);
    check(ncLife == 1.0f && flyLife < 0.99f, "noclip is invulnerable (lava), Fly is not", d);

    // The y floor: diving down through the ground stops at y 1, no fall-out respawn.
    fly_set_state(2);
    at(bx + 20.5f, 12.0f, bz + 0.5f);
    pl->pitch = -80;
    push_key(SDL_SCANCODE_W, true);
    push_key(SDL_SCANCODE_LCTRL, true);
    float yMin = 1e9f, yMax = -1e9f;
    for (int i = 0; i < 180; ++i) {
        tick(1);
        if (pl->pos.y < yMin) yMin = pl->pos.y;
        if (pl->pos.y > yMax) yMax = pl->pos.y;
    }
    push_key(SDL_SCANCODE_W, false);
    push_key(SDL_SCANCODE_LCTRL, false);
    std::snprintf(d, sizeof(d), "y stayed in [%.2f, %.2f] diving for 3 s from y 12", yMin, yMax);
    check(yMin >= 1.0f && yMin < 1.5f && yMax <= 12.5f, "noclip is clamped at y 1 (no respawn)", d);

    // A long noclip run: streaming keeps up, no stall inside solids. Sprint along +x at mid height
    // (through hills) for 20 s; the player must cover the distance and land in loaded columns.
    at(kMapCentre - 300.0f, (float)g_opt.height / 3.0f, kMapCentre + 0.5f);
    tick(30);
    const float lx0 = pl->pos.x;
    push_key(SDL_SCANCODE_W, true);
    push_key(SDL_SCANCODE_LSHIFT, true);
    const Uint64 t0 = SDL_GetTicks();
    int unloaded = 0;   // frames whose own column was not resident yet (stream behind the player)
    for (int i = 0; i < 1200; ++i) {
        tick(1);
        if (getLandc2((int)pl->pos.x, (int)pl->pos.z, 0) <= 0) ++unloaded;
    }
    const Uint64 ms = SDL_GetTicks() - t0;
    push_key(SDL_SCANCODE_W, false);
    push_key(SDL_SCANCODE_LSHIFT, false);
    tick(120);
    const float ran = pl->pos.x - lx0;
    const int below = getLandc2((int)pl->pos.x, (int)pl->pos.z, 0);
    std::snprintf(d, sizeof(d), "%.0f blocks in 20 s engine time (%.1f s wall), own column unloaded "
                  "%d/1200 frames, bedrock below after = %d", ran, ms / 1000.0f, unloaded, below);
    check(ran > NOCLIP_SPEED * 18.0f && unloaded == 0 && below > 0, "a long noclip run: streaming keeps up", d);
    // FIX.3: the pick ray's two misses. Inside solid stone (noclip) no face is entered, so FC_PLACE
    // used to index fx[-1]; at the sky getLand answers -1 and the preview indexed blockinfo[-1]. Both
    // must answer "no hit" (all -1), not stack garbage; ASan/UBSan in the sanitize job catch the UB.
    {
        fly_set_state(2);
        const int sx = bx + 40;
        fill(sx - 4, sx + 4, bz - 4, bz + 4, by - 4, by + 4, TYPE_STONE);
        at(sx + 0.5f, by + 0.5f, bz + 0.5f);
        Point3D p = findWorldCoords((int)(SCREEN_HEIGHT / 2), (int)(SCREEN_WIDTH / 2), FC_PLACE);
        std::snprintf(d, sizeof(d), "FC_PLACE from inside stone -> (%d,%d,%d)", (int)p.x, (int)p.y, (int)p.z);
        check(p.x == -1 && p.y == -1 && p.z == -1, "FIX.3: a pick from inside stone is a clean miss", d);
        fill(sx - 4, sx + 4, bz - 4, bz + 4, by - 4, by + 4, TYPE_NONE);
        at(bx + 60.5f, (float)g_opt.height - 3.0f, bz + 0.5f);
        pl->pitch = 85;
        p = findWorldCoords((int)(SCREEN_HEIGHT / 2), (int)(SCREEN_WIDTH / 2), FC_PLACE);
        std::snprintf(d, sizeof(d), "FC_PLACE at the sky -> (%d,%d,%d)", (int)p.x, (int)p.y, (int)p.z);
        check(p.x == -1 && p.y == -1 && p.z == -1, "FIX.3: a pick at the sky is a clean miss", d);
        pl->pitch = 0;
    }
    fly_set_state(0);

    g_app->setFixedEtime(0.0f);
    std::printf("[eden-fly] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

// ---------------------------------------------------------------------------------------------
// --gamepad-selftest: the menus, by highlight alone (GLW::Focus)
// ---------------------------------------------------------------------------------------------
struct MenuPad {
    SDL_Joystick* vj;
    typedef GLW::Focus::DebugItem Item;
    typedef std::pair<const void*, int> Id;

    void tap(SDL_GamepadButton b) {          // the press, and the frames a synthetic tap or a scroll needs
        SDL_SetJoystickVirtualButton(vj, b, true);
        tick(2);
        SDL_SetJoystickVirtualButton(vj, b, false);
        tick(7);
    }
    static bool on(CGRect want) {            // the highlighted control's centre is in `want`
        Item f;
        if (!GLW::Focus::debugFocused(&f)) return false;
        const float x = f.r.origin.x + f.r.size.width * 0.5f, y = f.r.origin.y + f.r.size.height * 0.5f;
        return GLW::Focus::ringShown() && x >= want.origin.x && x <= want.origin.x + want.size.width && y >= want.origin.y &&
               y <= want.origin.y + want.size.height;
    }
    // Move the highlight onto `want`, by the D-pad.
    bool go(CGRect want) {
        for (int n = 0; n < 60 && !on(want); ++n) {
            Item f;
            if (!GLW::Focus::debugFocused(&f)) return false;
            const float dx = want.origin.x + want.size.width * 0.5f - (f.r.origin.x + f.r.size.width * 0.5f);
            const float dy = want.origin.y + want.size.height * 0.5f - (f.r.origin.y + f.r.size.height * 0.5f);
            const bool vert = std::fabs(dy) > (f.r.size.height + want.size.height) * 0.25f;
            tap(vert ? (dy > 0 ? SDL_GAMEPAD_BUTTON_DPAD_UP : SDL_GAMEPAD_BUTTON_DPAD_DOWN)
                     : (dx > 0 ? SDL_GAMEPAD_BUTTON_DPAD_RIGHT : SDL_GAMEPAD_BUTTON_DPAD_LEFT));
        }
        return on(want);
    }

    // Walks the whole screen with the D-pad: every control that ever registers must take the highlight.
    void sweep(const char* name) {
        static const SDL_GamepadButton kDir[4] = {SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_UP,
                                                  SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_LEFT};
        struct Node { int to[4]; bool tried[4]; bool reached; CGRect r; };
        std::map<Id, int> ids;
        std::vector<Node> nodes;
        const auto node = [&](const Item& it) {
            const Id id(it.obj, it.sub);
            auto f = ids.find(id);
            if (f != ids.end()) return f->second;
            Node n = {{-1, -1, -1, -1}, {false, false, false, false}, false, it.r};
            if (it.slider) n.tried[2] = n.tried[3] = true;   // Left / Right change its value
            ids[id] = (int)nodes.size();
            nodes.push_back(n);
            return (int)nodes.size() - 1;
        };
        int presses = 0, lost = 0;
        const auto look = [&]() {
            std::vector<Item> all;
            GLW::Focus::debugItems(&all);
            for (const Item& it : all) node(it);
            Item f;
            if (!GLW::Focus::debugFocused(&f) || !GLW::Focus::ringShown()) { ++lost; return -1; }
            const int at = node(f);
            nodes[(size_t)at].reached = true;
            return at;
        };
        tick(4);
        int at = look();
        while (at >= 0 && presses < 1500) {
            // the nearest control with a direction not tried yet, over the steps already seen
            std::vector<int> from(nodes.size(), -2), dir(nodes.size(), -1), queue(1, at);
            from[(size_t)at] = -1;
            int goal = -1;
            for (size_t q = 0; q < queue.size() && goal < 0; ++q) {
                const Node& n = nodes[(size_t)queue[q]];
                for (int k = 0; k < 4 && goal < 0; ++k) {
                    if (!n.tried[k]) goal = queue[q];
                    else if (n.to[k] >= 0 && from[(size_t)n.to[k]] == -2) { from[(size_t)n.to[k]] = queue[q]; dir[(size_t)n.to[k]] = k; queue.push_back(n.to[k]); }
                }
            }
            if (goal < 0) break;
            int k = -1;
            if (goal == at) { for (k = 0; nodes[(size_t)at].tried[k]; ++k) {} }
            else for (int n = goal; n != at; n = from[(size_t)n]) k = dir[(size_t)n];
            tap(kDir[k]);
            ++presses;
            const int next = look();
            nodes[(size_t)at].tried[k] = true;
            nodes[(size_t)at].to[k] = next;
            at = next;
        }
        int missed = 0;
        std::string where;
        for (const Node& n : nodes) if (!n.reached) {
            char b[48];
            std::snprintf(b, sizeof b, " %.0f,%.0f(%.0fx%.0f)", n.r.origin.x, n.r.origin.y, n.r.size.width, n.r.size.height);
            if (++missed <= 6) where += b;
        }
        std::snprintf(detail, sizeof detail, "%s: %d controls, %d presses, missed %d%s, highlight lost %d", name, (int)nodes.size(), presses,
                      missed, where.c_str(), lost);
        check(!nodes.empty() && missed == 0 && lost == 0, "the D-pad reaches every control", detail);
        // The hint bar: there, inside the screen, and clear of every control.
        const CGRect bar = GLW::Focus::hintBar();
        std::vector<Item> all;
        GLW::Focus::debugItems(&all);
        int under = 0;
        for (const Item& it : all)
            if (it.r.origin.y < bar.origin.y + bar.size.height && it.r.origin.y + it.r.size.height > bar.origin.y &&
                it.r.origin.x < bar.origin.x + bar.size.width && it.r.origin.x + it.r.size.width > bar.origin.x) ++under;
        std::snprintf(detail, sizeof detail, "%s: [%s] at %.0f,%.0f %.0fx%.0f, controls under it %d", name, GLW::Focus::debugHints().c_str(),
                      bar.origin.x, bar.origin.y, bar.size.width, bar.size.height, under);
        check(bar.size.width > 0 && bar.origin.x >= 0 && bar.origin.y >= 0 && bar.origin.x + bar.size.width <= SCREEN_WIDTH && under == 0,
              "the hint bar is drawn clear of the controls", detail);
    }
    char detail[400];
};

void pad_menu_checks(SDL_Joystick* vj) {
    MenuPad p;
    p.vj = vj;
    char* detail = p.detail;
    const size_t cap = sizeof p.detail;
    World* w = World::getWorld;
    Menu* m = w->menu;
    SettingsMenu* sm = m->settings;
    CGRect r;
    const auto axis = [&](SDL_GamepadAxis a, Sint16 v) { SDL_SetJoystickVirtualAxis(vj, a, v); };
    const std::string noNet = g_opt.docs + "/no-net";
    eden_net_set_fixture_root(noNet.c_str());      // every request is a 404: the lists settle at once, and the same everywhere

    // --- the pause menu ---
    axis(SDL_GAMEPAD_AXIS_LEFTY, 32767);           // walking backwards...
    tick(5);
    p.tap(SDL_GAMEPAD_BUTTON_START);
    GLW::Focus::DebugItem a, b;
    const bool f0 = GLW::Focus::debugFocused(&a);
    SDL_Delay(600);
    tick(5);
    const bool f1 = GLW::Focus::debugFocused(&b);
    axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    tick(3);
    check(eden_hud_in_menu() && f0 && f1 && a.obj == b.obj, "a stick still pushed from walking moves nothing in the menu that opens", "");
    axis(SDL_GAMEPAD_AXIS_LEFTY, 32767);
    tick(5);
    axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    tick(3);
    check(GLW::Focus::debugFocused(&b) && a.obj != b.obj, "the left stick moves the highlight", "");
    p.sweep("pause menu");
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    check(!eden_hud_in_menu(), "B leaves the pause menu", "");

    // --- the Console: the caret first, then its buttons and tabs ---
    eden_console_menu_open();
    tick(5);
    ConsoleMenu* cm = m->console;
    check(cm->inputFocused() && p.on(cm->controlRect("input")), "the Console opens on its field", "");
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    check(cm->isOpen() && !cm->inputFocused(), "B first leaves the field", "");
    p.sweep("Console");
    for (int n = 0; n < 2; ++n) {
        const int was = cm->tab();
        p.tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        check(cm->tab() != was && !cm->inputFocused(), "RB shows the Console's next tab", "");
        if (n) p.sweep("Console, Help");
    }
    const int tabLast = cm->tab();
    p.tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    check(cm->tab() == tabLast, "RB stops at the last tab", "");
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    check(!cm->isOpen(), "B closes the Console", "");

    // --- a mod's menu, with a tab strip and with an icon rail taller than a phone ---
    for (int icons = 0; icons < 2; ++icons) {
        ModMenu::Spec spec;
        spec.id = spec.title = spec.pack = "pad";
        for (int t = 0; t < (icons ? 8 : 3); ++t) {
            ModMenu::Tab tab;
            tab.id = tab.label = "t" + std::to_string(t);
            tab.icon = icons ? t : -1;
            for (int i = 0; i < 14; ++i) {
                ModMenu::Row row;
                row.type = i % 7;
                row.id = row.label = "row" + std::to_string(i);
                row.action = "Go";
                row.max = 10;
                for (int o = 0; o < (i > 6 ? 9 : 3); ++o) row.options.push_back("option " + std::to_string(o));
                row.choice = 1;
                tab.rows.push_back(row);
            }
            spec.tabs.push_back(tab);
        }
        ModMenuScreen::open(9999, spec, 0);
        tick(4);
        p.sweep(icons ? "mod menu, icons" : "mod menu, tabs");
        for (int t = 1; t < (int)spec.tabs.size(); ++t) p.tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        check(ModMenuScreen::tab() == (int)spec.tabs.size() - 1, "RB walks a mod menu's tabs to the last", icons ? "icons" : "tabs");
        p.tap(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        check(ModMenuScreen::tab() == (int)spec.tabs.size() - 2, "LB goes back one", icons ? "icons" : "tabs");
        p.tap(SDL_GAMEPAD_BUTTON_EAST);
        check(!ModMenuScreen::isOpen(), "B closes a mod's menu", "");
    }

    save_world();
    if (!quit_to_menu()) { check(false, "back to the menu", ""); return; }
    tick(30);

    // --- A presses the highlight, B goes back to what opened the screen ---
    m->showHome(true);
    tick(5);
    p.tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);           // the pad is in use
    p.sweep("home");
    check(p.go(m->controlRect("settings")), "the D-pad gets to Settings", "");
    p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    check(m->showsettings && m->showhome, "A opens Settings, not the default button", "");
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    check(!m->showsettings && p.on(m->controlRect("settings")), "B leaves, and Settings is highlighted again", "");

    // --- Settings: every tab, a choice page, a slider, a held direction, the right stick ---
    p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    {
        CGRect row;
        bool there = sm->showRow("gamepad_card", &row);
        tick(3);
        there = there && p.go(row);
        p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
        const bool shown = there && GLDialog::active();
        p.tap(SDL_GAMEPAD_BUTTON_EAST);
        std::snprintf(detail, cap, "at the row %d, shown %d", there, shown);
        check(shown && !GLDialog::active() && m->showsettings, "Settings > Controller shows the card, and B returns", detail);
        sm->resetView();
        tick(5);
    }
    for (int t = 0; t < sm->railTabCount(); ++t) {
        if (t) p.tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        p.sweep(sm->tabName(t));
    }
    {
        const char* const choice = "camera_view";   // too long for a segmented group on every screen
        set_setting_by_key(choice, 2);
        CGRect row;
        bool there = sm->showRow(choice, &row);
        tick(3);
        there = there && p.go(row);
        p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
        const bool cur = there && sm->choiceRect(2, &r) && p.on(r);
        p.tap(SDL_GAMEPAD_BUTTON_EAST);
        const bool back = !sm->choiceRect(2, &r) && p.on(row);
        set_setting_by_key(choice, 0);
        std::snprintf(detail, cap, "at the row %d, on the choice %d, back %d", there, cur, back);
        check(cur && m->showsettings, "a page of choices opens on the current one", detail);
        check(back && m->showsettings, "and B returns to the row that opened it", detail);
    }
    {
        CGRect c;
        const int si = eden_settings_index_of("gamepad_look_sensitivity");
        const float was = eden_settings_get(si);
        const bool there = sm->showRow("gamepad_look_sensitivity", &c);
        tick(3);
        const bool at = there && p.go(c);
        p.tap(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        const float up = eden_settings_get(si);
        p.tap(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        std::snprintf(detail, cap, "at %d, %.2f -> %.2f -> %.2f", at, was, up, eden_settings_get(si));
        check(at && up > was && eden_settings_get(si) == was, "Right and Left change a slider", detail);

        const auto places = [&]() {        // where every control is: changes when the list scrolls
            std::vector<GLW::Focus::DebugItem> v;
            GLW::Focus::debugItems(&v);
            float sum = 0.0f;
            for (const auto& it : v) sum += it.r.origin.y;
            return sum;
        };
        const auto scroll = [&](Sint16 to) {
            axis(SDL_GAMEPAD_AXIS_RIGHTY, to);
            for (const Uint64 t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < 500;) tick(1);
            axis(SDL_GAMEPAD_AXIS_RIGHTY, 0);
            tick(5);
            return places();
        };
        int moves = 0;
        GLW::Focus::DebugItem last, f;
        GLW::Focus::debugFocused(&last);
        SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
        for (const Uint64 t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < 900;) {
            tick(1);
            if (GLW::Focus::debugFocused(&f) && f.obj != last.obj) { ++moves; last = f; }
        }
        SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
        tick(7);
        std::snprintf(detail, cap, "%d moves in 0.9 s", moves);
        check(moves >= 3 && moves <= 7, "a held direction repeats", detail);

        const float bottom = scroll(32767), top = scroll(-32767);
        std::snprintf(detail, cap, "down %.0f, up %.0f, scrolls %d, ring %d, settings %d", bottom, top, GLW::Focus::scrolls(), GLW::Focus::ringShown(), m->showsettings);
        check(bottom != top && GLW::Focus::ringShown() && GLW::Focus::debugFocused(&f), "the right stick scrolls, and the highlight stays in view", detail);
        for (int n = 0; n < 3 && m->showsettings; ++n) p.tap(SDL_GAMEPAD_BUTTON_EAST);
        check(!m->showsettings, "B leaves Settings", "");
    }

    // --- My Worlds: arriving on the selected world does not open it ---
    m->showHome(false);
    while (eden_menu_world_count() < 3) { eden_menu_create_world(); tick(2); }
    eden_menu_select(0);
    tick(5);
    if (m->rowRect(eden_menu_selected_index(), &r)) {
        const bool at = p.go(r);
        std::snprintf(detail, cap, "at %d, loading %d", at, m->loading);
        check(at && m->loading == 0, "arriving on the selected world does not open it", detail);
    }
    p.sweep("My Worlds");
    eden_menu_select(0);

    // --- confirms start on Cancel, one after another too; a prompt's B cancels from anywhere ---
    {
        static int chosen;
        static const char* const kBtn[] = {"Delete", "Cancel"};
        const auto cb = [](int j) { chosen = j; };
        const auto chain = [](int j) {
            chosen = j;
            GLDialog::show("Second", "Sure?", kBtn, 2, [](int k) { chosen = 10 + k; });
        };
        chosen = -1;
        GLDialog::show("First", "Sure?", kBtn, 2, chain);
        tick(4);
        GLDialog::buttonRect(1, &r);
        const bool c1 = p.on(r);
        p.sweep("confirm");
        GLDialog::buttonRect(0, &r);
        p.go(r);
        p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
        GLDialog::buttonRect(1, &r);
        const bool c2 = chosen == 0 && GLDialog::active() && p.on(r);
        p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
        std::snprintf(detail, cap, "first %d second %d chosen %d", c1, c2, chosen);
        check(c1 && c2 && chosen == 11 && !GLDialog::active(), "a confirm starts on Cancel, and so does the next one", detail);
        GLDialog::show("Third", "Sure?", kBtn, 2, cb);
        tick(4);
        p.tap(SDL_GAMEPAD_BUTTON_EAST);
        check(chosen == 1 && !GLDialog::active(), "B is Cancel", "");
        for (int leave = 0; leave < 2; ++leave) {
            chosen = -1;
            static const char* const kSave[] = {"Save", "Cancel"};
            GLDialog::prompt("Name", "", "x", 20, kSave, 2, [](int j, const char*) { chosen = j; });
            tick(4);
            const bool caret = GLDialog::promptField() && p.on(GLDialog::promptField()->rect());
            if (leave) p.tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
            p.tap(SDL_GAMEPAD_BUTTON_EAST);
            check(caret && chosen == 1 && !GLDialog::active(), leave ? "B cancels a prompt from its buttons" : "B cancels a prompt from its field", "");
            if (GLDialog::active()) GLDialog::dismiss();
        }
    }

    // --- New World: the field is passed over, and A types in it ---
    m->openNewWorld();
    tick(5);
    {
        NewWorldMenu* nw = m->newworld;
        const bool quiet = !nw->focused("name");
        const bool there = p.go(nw->controlRect("name"));
        const bool passed = there && !nw->focused("name");
        p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
        const bool typing = nw->focused("name");
        static const char* const kNeed = "Use a keyboard to type";
        eden_debug_set_screen_keyboard(0);
        const std::string without = GLW::Focus::debugHints();
        eden_debug_set_screen_keyboard(1);
        const std::string with = GLW::Focus::debugHints();
        eden_debug_set_screen_keyboard(0);
        p.tap(SDL_GAMEPAD_BUTTON_EAST);
        const std::string after = GLW::Focus::debugHints();
        eden_debug_set_screen_keyboard(-1);
        std::snprintf(detail, cap, "none [%s], system's [%s], not typing [%s]", without.c_str(), with.c_str(), after.c_str());
        check(without.find(kNeed) != std::string::npos && without.find("0:Select") == std::string::npos && with.find(kNeed) == std::string::npos &&
              with.find("0:Select") != std::string::npos && after.find(kNeed) == std::string::npos,
              "the bar asks for a keyboard only while typing with no system keyboard", detail);
        std::snprintf(detail, cap, "opened quiet %d, highlighted %d, still quiet %d, A types %d", quiet, there, passed, typing);
        check(quiet && passed && typing && !nw->focused("name") && m->shownewworld, "New World: only A starts typing, B stops it", detail);
        p.tap(SDL_GAMEPAD_BUTTON_EAST);
    }

    // --- every screen in Menu.cpp's table: reach everything, leave with B ---
    struct Open { bool Menu::*flag; const char* name; void (*open)(Menu*); };
    const Open kOpen[] = {
        {&Menu::shownewworld, "New World", [](Menu* x) { x->openNewWorld(); }},
        {&Menu::showprops, "World Properties", [](Menu* x) { x->openProperties(); }},
        {&Menu::showservers, "Multiplayer", [](Menu* x) { x->openServers(); }},
        {&Menu::showbrowser, "Get Worlds", [](Menu* x) { x->openBrowser(); }},
        {&Menu::showabout, "About", [](Menu* x) { x->showabout = true; }},
        {&Menu::showmods, "Mods", [](Menu* x) { x->openMods(); }},
    };
    for (int i = 0; i < Menu::screenCount(); ++i) {
        const auto flag = Menu::screenFlag(i);
        if (flag == &Menu::showconsole || flag == &Menu::showsettings) continue;   // above
        const Open* o = NULL;
        for (const Open& k : kOpen) if (k.flag == flag) o = &k;
        std::snprintf(detail, cap, "screen %d", i);
        check(o != NULL, "the sweep knows how to open every screen", detail);
        if (!o || (flag == &Menu::showbrowser && !m->browserOffered())) continue;
        m->showHome(false);
        for (int k = 0; flag == &Menu::showprops && k < eden_menu_world_count(); ++k) {   // the one with a file
            eden_menu_select(k);
            o->open(m);
            if (m->showprops) break;
        }
        if (!(m->*flag)) o->open(m);
        tick(20);
        check(m->*flag, "it opens", o->name);
        if (!(m->*flag)) { if (GLDialog::active()) GLDialog::dismiss(); continue; }
        p.sweep(o->name);
        for (int n = 0; n < 2 && m->*flag; ++n) p.tap(SDL_GAMEPAD_BUTTON_EAST);   // one for a field, if the sweep ended in it
        check(!(m->*flag) && !GLDialog::active(), "B leaves it", o->name);
    }
    m->openServers();
    tick(5);
    m->servers->form()->openAdd();
    tick(5);
    p.sweep("server form");
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    check(!m->servers->form()->isOpen() && m->showservers, "B leaves the server form for the list", "");

    // --- X is what the hint bar says it is ---
    const auto says = [&](const char* want) {
        const std::string s = " " + GLW::Focus::debugHints() + " ";
        std::snprintf(detail, cap, "[%s]", s.c_str());
        return s.find(std::string(" ") + want + " ") != std::string::npos;
    };
    bool said = says("2:Add server");
    p.tap(SDL_GAMEPAD_BUTTON_WEST);
    check(said && m->servers->form()->isOpen(), "Multiplayer: X adds a server", detail);
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    if (m->servers->form()->isOpen()) p.tap(SDL_GAMEPAD_BUTTON_EAST);   // out of a field first
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    m->showHome(false);
    tick(5);
    said = says("2:New world");
    p.tap(SDL_GAMEPAD_BUTTON_WEST);
    check(said && m->shownewworld, "My Worlds: X makes a new world", detail);
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    m->showHome(true);
    tick(5);
    check(!says("1:Back") && says("0:Select"), "home has nothing to go back to", detail);
    p.tap(SDL_GAMEPAD_BUTTON_WEST);
    check(m->showhome && !m->shownewworld && !m->showsettings && m->loading == 0, "X does nothing where the bar has no X", "");
    m->showsettings = true;
    tick(5);
    if (sm->showRow("fov", &r)) {
        tick(3);
        const bool at = p.go(r);
        check(at && says("13+14:Change") && !says("0:Select"), "on a slider the bar says Left and Right, not A", detail);
    }
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    const float roomPad = GLW::menuRect().size.height;
    eden_debug_set_active_input(EDEN_INPUT_KEYS);
    tick(3);
    std::snprintf(detail, cap, "bar %.0f wide, room %.0f -> %.0f", GLW::Focus::hintBar().size.width, roomPad, GLW::menuRect().size.height);
    check(GLW::Focus::hintBar().size.width == 0 && GLW::menuRect().size.height > roomPad, "no pad in use: no bar, and the windows get its room", detail);
    eden_debug_set_active_input(EDEN_INPUT_PAD);
    tick(3);
}

// ---------------------------------------------------------------------------------------------
// --gamepad-selftest: whose pictures the buttons get, by the ids a pad reports, and that they follow a rebind.
// ---------------------------------------------------------------------------------------------
int glyph_in_sheet(int kind, int code) {
    for (const PadGlyph* g = kPadGlyphs[kind]; g->code >= 0; ++g) if (g->code == code) return g->cell;
    return -1;
}
void pad_picture_checks(SDL_VirtualJoystickDesc desc) {
    char detail[200];
    const struct { const char* name; Uint16 vendor, product; int kind; } kPads[] = {
        {"an unknown pad", 0, 0, PAD_KIND_XBOX}, {"an Xbox One pad", 0x045e, 0x02ea, PAD_KIND_XBOX},
        {"a DualShock 4", 0x054c, 0x09cc, PAD_KIND_PLAYSTATION}, {"a DualSense", 0x054c, 0x0ce6, PAD_KIND_PLAYSTATION},
        {"a Switch Pro", 0x057e, 0x2009, PAD_KIND_SWITCH},
    };
    for (const auto& k : kPads) {
        desc.vendor_id = k.vendor;
        desc.product_id = k.product;
        const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
        tick(20);
        const int a = GLW::padGlyphOf(SDL_GAMEPAD_BUTTON_SOUTH), rt = GLW::padGlyphOf(EDEN_PAD_RT);
        std::snprintf(detail, sizeof detail, "%s: face kind %d, trigger kind %d, want %d", k.name, eden_pad_kind(SDL_GAMEPAD_BUTTON_SOUTH),
                      eden_pad_kind(EDEN_PAD_RT), k.kind);
        check(id != 0 && a >= 0 && a == glyph_in_sheet(k.kind, SDL_GAMEPAD_BUTTON_SOUTH) && rt >= 0 && rt == glyph_in_sheet(k.kind, EDEN_PAD_RT),
              "the pictures match the pad", detail);
        SDL_DetachVirtualJoystick(id);
        tick(5);
    }
    set_setting_by_key("gamepad_pictures", 1 + PAD_KIND_SWITCH);
    check(GLW::padGlyphOf(EDEN_PAD_LT) == glyph_in_sheet(PAD_KIND_SWITCH, EDEN_PAD_LT), "the setting overrides the pad", "");
    set_setting_by_key("gamepad_pictures", 0);
    const int jump = eden_padbind_index("jump"), had = eden_padbind_get(jump), before = GLW::padGlyph("jump");
    eden_padbind_set(jump, SDL_GAMEPAD_BUTTON_NORTH);
    const int moved = GLW::padGlyph("jump");
    eden_padbind_set(jump, EDEN_PAD_NONE);
    const int none = GLW::padGlyph("jump");
    eden_padbind_set(jump, had);
    std::snprintf(detail, sizeof detail, "%d -> %d -> %d", before, moved, none);
    check(before >= 0 && moved == GLW::padGlyphOf(SDL_GAMEPAD_BUTTON_NORTH) && moved != before && none == -1, "an action's picture follows a rebind", detail);
}

// ---------------------------------------------------------------------------------------------
// --gamepad-selftest: the block and colour pickers by highlight. Enters and leaves in MODE_PAINT.
// ---------------------------------------------------------------------------------------------
void pad_picker_checks(SDL_Joystick* vj, Hud* hud) {
    MenuPad p;
    p.vj = vj;
    char* detail = p.detail;
    const size_t cap = sizeof p.detail;
    Hotbar& hb = Hotbar::get();
    const int slot = std::max(hb.selected(), 0);
    const HotbarSlot had = hb.slot(slot);
    const int hadBlock = hud->blocktype, hadColour = hud->paintColor, hadBlockColour = hud->block_paintcolor;

    const auto cell = [&]() {
        for (int i = 0; i < NUM_DISPLAY_BLOCKS; ++i) if (GLW::Focus::focused() == &hud->blockBounds[i]) return i;
        return -1;
    };
    const auto swatch = [&]() {
        for (int i = 0; i < NUM_COLORS; ++i) if (GLW::Focus::focused() == &hud->colorBounds[i]) return i;
        return -1;
    };
    const auto trigger = [&](SDL_GamepadAxis a) {
        SDL_SetJoystickVirtualAxis(vj, a, SDL_JOYSTICK_AXIS_MAX);
        tick(2);
        SDL_SetJoystickVirtualAxis(vj, a, SDL_JOYSTICK_AXIS_MIN);
        tick(7);
    };
    const auto open = [&]() {   // Y; from the paint tool that is the colours, and RB the blocks
        p.tap(SDL_GAMEPAD_BUTTON_NORTH);
        if (hud->mode == MODE_PICK_COLOR) p.tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        tick(4);
    };
    const auto at = [&]() {
        std::snprintf(detail, cap, "mode %d, page %d, cell %d, swatch %d, block %d, colour %d", (int)hud->mode, hud->pickerPage,
                      cell(), swatch(), hud->blocktype, (int)hud->paintColor);
        return detail;
    };
    const int pages = Hud::pickerPageCount();

    hud->blocktype = Hud::pickerCell(1, 2);
    open();
    check(hud->mode == MODE_PICK_BLOCK && hud->pickerPage == 1 && cell() == 2 && GLW::Focus::ringShown(),
          "the block picker opens with the current block highlighted", at());
    trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    check(hud->pickerPage == 2 % pages, "RT turns the page forward", at());
    trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    check(hud->pickerPage == 0 && cell() >= 0, "LT turns it back", at());
    check(p.go(hud->blockBounds[13]), "the D-pad walks the cells", at());
    p.tap(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    check(hud->pickerPage == 1 && cell() == 7, "Right off a row's end: the next page, same row", at());
    p.tap(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    check(hud->pickerPage == 0 && cell() == 13, "Left off a row's start: the page before", at());
    p.go(hud->blockBounds[0]);
    p.tap(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    check(hud->pickerPage == pages - 1 && cell() >= 0, "Left from the first page wraps to the last", at());
    for (int n = 0; n < pages && hud->pickerPage != 0; ++n) trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);

    p.go(hud->blockBounds[1]);
    p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    check(hud->mode == MODE_BUILD && hud->blocktype == Hud::pickerCell(0, 1), "A picks the highlighted block", at());
    open();
    check(cell() == 1, "and it is highlighted next time", at());
    p.go(hud->blockBounds[2]);
    const int into = std::max(hb.selected(), 0);
    p.tap(SDL_GAMEPAD_BUTTON_WEST);
    check(hud->mode == MODE_PICK_BLOCK && hb.slot(into).kind == HOTBAR_BLOCK && hb.slot(into).type == Hud::pickerCell(0, 2),
          "X puts it in the selected slot and the picker stays", at());
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    check(hud->mode == MODE_BUILD && (hb.selected() != into || hud->blocktype == Hud::pickerCell(0, 2)),
          "closing: the selected slot's block is in hand", at());

    int tntPage = -1, tnt = -1;
    for (int pg = 0; pg < pages; ++pg)
        for (int i = 0; i < Hud::pickerCellCount(pg); ++i)
            if (Hud::pickerCell(pg, i) == TYPE_BLOCK_TNT) { tntPage = pg; tnt = i; }
    open();
    for (int n = 0; n < pages && hud->pickerPage != tntPage; ++n) trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    check(tnt >= 0 && p.go(hud->blockBounds[tnt]), "the Block TNT cell is reached", at());
    p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    tick(4);
    {
        std::vector<GLW::Focus::DebugItem> items;
        GLW::Focus::debugItems(&items);
        int cells = 0;
        bool tntStop = false;
        for (const auto& it : items)
            for (int i = 0; i < NUM_DISPLAY_BLOCKS; ++i)
                if (it.obj == &hud->blockBounds[i]) { ++cells; tntStop = tntStop || i == tnt; }
        std::snprintf(detail, cap, "%d of %d cells, TNT %d, highlight on %d", cells, Hud::pickerCellCount(tntPage), tntStop, cell());
        check(hud->mode == MODE_PICK_BLOCK && cells > 0 && cells < Hud::pickerCellCount(tntPage) && !tntStop && cell() >= 0,
              "the second pick only visits the blocks it takes", detail);
    }
    p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    check(hud->mode == MODE_BUILD && hud->blocktype >= TYPE_BTGRASS && hud->blocktype <= TYPE_BTSTEEL, "A makes that Block TNT", at());

    hud->paintColor = 5;
    open();
    p.tap(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    tick(4);
    check(hud->mode == MODE_PICK_COLOR && swatch() == 4, "the colour picker opens with the current colour highlighted", at());
    p.tap(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    p.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    check(hud->mode == MODE_PAINT && hud->paintColor == 6, "A picks the highlighted colour", at());
    p.tap(SDL_GAMEPAD_BUTTON_NORTH);
    tick(4);
    check(hud->mode == MODE_PICK_COLOR, "with paint in hand Y opens the colours", at());
    p.go(hud->colorBounds[0]);
    const int paintInto = std::max(hb.selected(), 0);
    p.tap(SDL_GAMEPAD_BUTTON_WEST);
    check(hud->mode == MODE_PICK_COLOR && hb.slot(paintInto).kind == HOTBAR_COLOUR && hb.slot(paintInto).colour == 1,
          "X puts the colour in the selected slot", at());
    p.tap(SDL_GAMEPAD_BUTTON_EAST);
    check(hud->mode == MODE_PAINT && (hb.selected() != paintInto || hud->paintColor == 1), "B closes it", at());

    // Closing without a pick gives the hand back as it was, whichever picker is up by then.
    const auto visit = [&](int tool, int opens, const char* what) {
        hud->mode = tool == MODE_MINE ? MODE_PAINT : tool;
        tick(3);
        hud->mode = tool;                    // MODE_MINE: mining with paint in hand
        tick(3);
        const int back = tool == MODE_MINE ? MODE_PAINT : tool, other = opens == MODE_PICK_BLOCK ? MODE_PICK_COLOR : MODE_PICK_BLOCK;
        p.tap(SDL_GAMEPAD_BUTTON_NORTH);
        const int first = hud->mode;
        p.tap(SDL_GAMEPAD_BUTTON_EAST);
        const int closed = hud->mode;
        p.tap(SDL_GAMEPAD_BUTTON_NORTH);
        p.tap(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        const int second = hud->mode;
        const std::string bar = GLW::Focus::debugHints();
        p.tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        const int third = hud->mode;
        p.tap(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        p.tap(SDL_GAMEPAD_BUTTON_NORTH);
        std::snprintf(detail, cap, "mode %d: Y %d, B %d, LB %d, RB %d, Y %d, bar \"%s\"", tool, first, closed, second, third, (int)hud->mode, bar.c_str());
        check(first == opens && closed == back && second == other && third == opens && hud->mode == back &&
              bar.find(other == MODE_PICK_COLOR ? "9+10:Blocks" : "9+10:Colours") != std::string::npos, what, detail);
    };
    visit(MODE_BUILD, MODE_PICK_BLOCK, "Y with a block: the blocks, LB / RB the colours, and closing keeps the block");
    visit(MODE_PAINT, MODE_PICK_COLOR, "Y with paint: the colours, LB / RB the blocks, and closing keeps the paint");
    visit(MODE_MINE, MODE_PICK_COLOR, "Y after mining with paint in hand: still the colours");
    visit(MODE_BURN, MODE_PICK_BLOCK, "Y with fire: the blocks, and closing keeps the fire");
    visit(MODE_NONE, MODE_PICK_BLOCK, "Y with no tool: the blocks, and closing leaves the hand empty");
    hud->mode = MODE_PAINT;
    tick(3);

    hb.setSlot(slot, had);
    hud->blocktype = hadBlock;
    hud->block_paintcolor = hadBlockColour;
    hud->paintColor = hadColour;
}

// --gamepad-selftest: the tool wheel. In play, with the pad in use and nothing held.
void pad_wheel_checks(SDL_Joystick* vj, Hud* hud) {
    using namespace ToolWheel;
    char d[200];
    Hotbar& hb = Hotbar::get();
    const auto button = [&](SDL_GamepadButton b, bool down) { SDL_SetJoystickVirtualButton(vj, b, down); tick(2); };
    const auto tap = [&](SDL_GamepadButton b) { button(b, true); button(b, false); };
    const auto wheel = [&](bool down) { button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, down); };
    const auto stick = [&](float x, float y) {
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, (Sint16)(32767 * x));
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, (Sint16)(32767 * y));
        tick(2);
    };
    const auto point = [&](int item) {
        const float a = (float)M_PI / 3 * (item - BUILD);
        stick(std::sin(a), -std::cos(a));
    };
    const auto hold = [&] { wheel(true); SDL_Delay(220); tick(2); };
    const auto flick = [&](int item) { hold(); point(item); stick(0, 0); wheel(false); tick(3); };
    const auto take = [&](int item) { tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN); point(item); tap(SDL_GAMEPAD_BUTTON_SOUTH); stick(0, 0); tick(3); };
    const auto state = [&] {
        std::snprintf(d, sizeof(d), "open %d, aimed %d, slot %d, mode %d, size %d", ToolWheel::isOpen(), aimed(), hb.selected(), hud->mode, hud->buildDiv);
        return d;
    };
    const auto arm = [&](int mode) { hud->mode = mode; tick(3); };
    const int mode = hud->mode, colour = hud->paintColor, sel = hb.selected(), div = hud->buildDiv;

    hb.select(4);
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
    const int pressed = hb.selected();
    SDL_Delay(220);
    tick(2);
    const bool byLB = ToolWheel::isOpen();
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false);
    check(pressed == 3 && !byLB && hb.selected() == 3, "LB steps the hotbar on the press, and holding it opens nothing", state());

    // --- a tap: it stays open ---
    wheel(true);
    check(ToolWheel::isOpen() && aimed() == -1, "D-pad Down opens the tool wheel on the press", state());
    wheel(false);
    SDL_Delay(220);
    tick(2);
    check(ToolWheel::isOpen() && hud->padHints() == "prev next Take Cancel ", "after a tap it stays open, with its own hints", hud->padHints().c_str());
    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    check(!ToolWheel::isOpen() && hb.selected() == 3 && hud->mode == MODE_BUILD, "D-pad Down again closes it and changes nothing", state());

    // --- what the stick reaches, with the sizes and without ---
    const auto reach = [&] {
        std::string s;
        tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        for (int i = PAINT; i <= WHOLE; ++i) { point(i); s += std::to_string(aimed()) + " "; }
        stick(0, 0);
        tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        return s;
    };
    const std::string without = reach();
    set_setting_by_key("small_blocks", 1);
    const std::string with = reach();
    set_setting_by_key("small_blocks", 0);
    std::snprintf(d, sizeof(d), "off: %s, on: %s", without.c_str(), with.c_str());
    check(without == "0 1 2 -1 -1 -1 " && with == "0 1 2 3 4 5 ", "paint, build, no tool; the sizes only with Small blocks on, the tools in place", d);

    // --- a tap, then A ---
    hud->paintColor = 7;
    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    point(PAINT);
    button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    tick(5);
    const bool jumped = hud->m_jump;
    button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    stick(0, 0);
    state();
    check(!jumped && !ToolWheel::isOpen() && hud->mode == MODE_PAINT, "A takes what is aimed at, and is not a jump", d);
    check(hud->paintColor == 7 && hb.selected() == 3 && hb.slot(3).kind == HOTBAR_BLOCK, "paint, in the last colour, leaves the hotbar alone", state());
    check(current(PAINT) && !current(BUILD) && !current(NO_TOOL), "and is marked as the tool in hand", state());
    arm(MODE_MINE);
    check(current(PAINT), "after mining too", state());
    take(BUILD);
    check(hud->mode == MODE_BUILD && hb.selected() == 3 && current(BUILD), "build takes the last block", state());
    {
        const HotbarSlot was = hb.slot(6);
        hb.setSlot(6, HotbarSlot::paint(7));
        take(PAINT);
        check(hud->mode == MODE_PAINT && hb.selected() == 6, "a slot that holds the colour is selected", state());
        take(BUILD);
        check(hud->mode == MODE_BUILD && hb.selected() == 3, "as is the block's", state());
        hb.setSlot(6, was);
    }
    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    check(!ToolWheel::isOpen() && hud->mode == MODE_BUILD, "A with nothing aimed at closes it and changes nothing", state());

    // --- a hold: letting go takes ---
    hold();
    wheel(false);
    check(!ToolWheel::isOpen() && hud->mode == MODE_BUILD, "letting go of a hold with the stick centred changes nothing", state());
    flick(PAINT);
    check(!ToolWheel::isOpen() && hud->mode == MODE_PAINT, "a flick is taken when letting go follows at once", state());
    hold();
    point(BUILD);
    stick(0, 0);
    SDL_Delay(170);
    tick(2);
    wheel(false);
    check(!ToolWheel::isOpen() && hud->mode == MODE_PAINT, "an aim given up is not taken", state());
    arm(MODE_BUILD);

    // --- play goes on under it: walking, not mining or looking ---
    {
        const PlayerState before = player_state();
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, -32767);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
        tick(5);
        const bool mining = eden_native_input_debug_hold_active() != 0;
        tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        const float yaw = player_state().yaw, pitch = player_state().pitch;
        point(PAINT);
        tick(60);
        const bool mines = eden_native_input_debug_hold_active() != 0;
        const PlayerState during = player_state();
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
        tick(2);
        tap(SDL_GAMEPAD_BUTTON_SOUTH);      // the stick is still pushed
        const PlayerState after = player_state();
        stick(0, 0);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 0);
        tick(5);
        const float walked = std::hypot(during.x - before.x, during.z - before.z);
        std::snprintf(d, sizeof(d), "walked %.2f, yaw %.2f -> %.2f -> %.2f, mining %d -> %d", walked, yaw, during.yaw, after.yaw, mining, mines);
        check(walked > 0.5f && mining && !mines, "walking goes on under the wheel, mining stops", d);
        check(during.yaw == yaw && during.pitch == pitch && after.yaw == yaw && after.pitch == pitch,
              "the stick does not turn the view, nor while it springs back", d);
        check(hud->mode == MODE_PAINT, "what was aimed at is taken", state());
        stick(1, 0);
        tick(20);
        stick(0, 0);
        check(player_state().yaw != yaw, "and then the stick turns the view again", "");
    }

    // --- B ---
    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    point(BUILD);
    button(SDL_GAMEPAD_BUTTON_EAST, true);
    const bool down = FLY_DOWN || CROUCH_PAD;
    button(SDL_GAMEPAD_BUTTON_EAST, false);
    stick(0, 0);
    std::snprintf(d, sizeof(d), "crouch or down %d, open %d, mode %d", down, ToolWheel::isOpen(), hud->mode);
    check(!down && !ToolWheel::isOpen() && hud->mode == MODE_PAINT, "B cancels, and is not a crouch", d);

    // --- no tool, and the ways back ---
    hb.select(3);
    tick(3);
    take(NO_TOOL);
    check(hud->mode == MODE_NONE && current(NO_TOOL) && hud->padHints() == "Tools " && hud->hotbarButton(3).size.width == 0,
          "no tool empties the hand, hides the hotbar and hints at the wheel", state());
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
    tick(10);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
    tick(10);
    check(hud->mode == MODE_NONE, "the triggers do nothing then", state());
    tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    const int back = hb.selected();
    const bool armed = hud->mode == MODE_BUILD;
    tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    std::snprintf(d, sizeof(d), "slot %d, armed %d, then slot %d", back, armed, hb.selected());
    check(back == 3 && armed && hb.selected() == 4, "the first RB brings back the slot that was in hand, the next steps", d);
    take(NO_TOOL);
    take(BUILD);
    check(hud->mode == MODE_BUILD, "the wheel opens with an empty hand and arms build", state());

    // --- the sizes ---
    set_setting_by_key("small_blocks", 1);
    arm(MODE_PAINT);
    take(QUARTER);
    const int quarter = hud->buildDiv;
    take(HALF);
    const int half = hud->buildDiv;
    take(HALF);
    std::snprintf(d, sizeof(d), "1/4: %d, 1/2: %d, again: %d, mode %d", quarter, half, hud->buildDiv, hud->mode);
    check(quarter == 4 && half == 2 && hud->buildDiv == 2 && current(HALF) && hud->mode == MODE_PAINT, "a size is set, not cycled, and keeps the tool", d);
    take(NO_TOOL);
    take(WHOLE);
    check(hud->buildDiv == 1 && hud->mode == MODE_BUILD, "a size with an empty hand arms build", state());
    set_setting_by_key("small_blocks", 0);

    // --- where it does not open, and what closes it ---
    const int bind = eden_padbind_index("toolWheel");
    eden_padbind_set(bind, SDL_GAMEPAD_BUTTON_LEFT_STICK);
    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    const bool old = ToolWheel::isOpen();
    tap(SDL_GAMEPAD_BUTTON_LEFT_STICK);
    const bool moved = ToolWheel::isOpen();
    tap(SDL_GAMEPAD_BUTTON_LEFT_STICK);
    eden_padbind_set(bind, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    check(!old && moved && !ToolWheel::isOpen(), "the wheel moves with its button", "");

    hud->hideui = true;
    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    const bool hidden = ToolWheel::isOpen();
    hud->hideui = false;
    check(!hidden, "with the HUD hidden there is no wheel", state());

    tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    point(PAINT);
    tap(SDL_GAMEPAD_BUTTON_START);
    tick(20);
    const bool paused = eden_hud_in_menu() != 0 && !ToolWheel::isOpen();
    stick(0, 0);
    tap(SDL_GAMEPAD_BUTTON_START);
    tick(20);
    check(paused && eden_hud_in_menu() == 0 && hud->mode == MODE_BUILD, "Start pauses from the wheel, which takes nothing", state());

    if (sel >= 0) hb.select(sel);
    hud->mode = mode;
    hud->paintColor = colour;
    hud->buildDiv = div;
    tick(3);
}

void face_from(float x, float y, float z, float dist) {
    Player* pl = World::getWorld->player;
    Camera* cam = World::getWorld->cam;
    float eye = 0;                       // above pos: it eases, so measure it
    for (int k = 0; k < 4; ++k) {
        pl->pos = MakeVector(x, y - eye, z + dist);
        pl->vel = MakeVector(0, 0, 0);
        tick(1);
        eye = cam->py - pl->pos.y;
        const float dx = x - cam->px, dy = y - cam->py, dz = z - cam->pz;
        pl->yaw = std::atan2(dz, dx) * 180.0f / (float)M_PI;
        pl->pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz)) * 180.0f / (float)M_PI;
    }
    tick(1);
}

// ---------------------------------------------------------------------------------------------
// --gamepad-selftest: *Use* on a command block, by controller, keyboard and touch. In the air, flying.
// ---------------------------------------------------------------------------------------------
struct UsedSink : CmdScript::Sink {   // the console's `return Used`
    int n = -1;
    void line(int kind, const std::string& t) override { if (kind == OUT) n = std::atoi(t.c_str()); }
};
void use_checks(SDL_Joystick* vj, Hud* hud) {
    char d[240];
    Player* pl = World::getWorld->player;
    Terrain* ter = World::getWorld->terrain;
    WorldTrailer* trailer = World::getWorld->fm->trailer();
    const Vector home = pl->pos;
    const float homeYaw = pl->yaw, homePitch = pl->pitch;
    const int mode = hud->mode, type = hud->blocktype, flew = eden_get_fly_mode();
    eden_set_fly_mode(1);
    const int X = (int)home.x, Y = T_HEIGHT - 8, Z = (int)home.z;
    const auto put = [&](int x, int y, int z, int t) { ter->updateChunks(x, z, y, t); };
    const auto command = [&](int x, int y, int z) {
        put(x, y, z, TYPE_STEEL);
        trailer->addCmd(TrailerPos::fromEngine(x, y, z), "");
    };
    for (int x = X - 5; x <= X + 5; ++x)
        for (int z = Z - 5; z <= Z + 5; ++z)
            for (int y = Y - 4; y <= Y + 4; ++y) if (ter->getLand(x, z, y) > 0) put(x, y, z, TYPE_NONE);
    command(X, Y, Z);
    const auto presses = [] { return CmdScript::stats().presses; };
    const auto front = [&] { return ter->getLand(X, Z + 1, Y); };
    const auto face = [&](float dist) { face_from(X + 0.5f, Y + 0.5f, Z + 1.0f, dist); };
    const auto button = [&](SDL_GamepadButton b, bool down) { SDL_SetJoystickVirtualButton(vj, b, down); tick(3); };
    const auto x_tap = [&] { button(SDL_GAMEPAD_BUTTON_WEST, true); button(SDL_GAMEPAD_BUTTON_WEST, false); };
    const auto state = [&](int was) {
        std::snprintf(d, sizeof(d), "presses +%d, target %d, hint \"%s\", button %.0fx%.0f at %.0f,%.0f, front %d", presses() - was,
                      UseAction::target().kind, hud->useHint().c_str(), hud->ruse.size.width, hud->ruse.size.height,
                      hud->ruse.origin.x, hud->ruse.origin.y, front());
        return d;
    };

    // --- the controller ---
    button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
    hud->mode = MODE_NONE;
    face(2.5f);
    int was = presses();
    const bool hinted = hud->useHint() == "X Use";
    x_tap();
    state(was);
    check(hinted && presses() == was + 1, "X uses a command block 2.5 blocks away with no tool in hand, and the hint says so", d);
    was = presses();
    button(SDL_GAMEPAD_BUTTON_WEST, true);
    SDL_Delay(500);
    tick(40);
    button(SDL_GAMEPAD_BUTTON_WEST, false);
    check(presses() == was + 1, "held, it acts once", state(was));
    face(3.5f);
    was = presses();
    x_tap();
    check(presses() == was && hud->useHint().empty(), "3.5 blocks away is out of reach: no hint", state(was));
    face(2.5f);
    const int use = eden_padbind_index("use");
    eden_padbind_set(use, EDEN_PAD_NONE);
    tick(3);
    x_tap();
    check(presses() == was && hud->useHint().empty() && UseAction::target().kind, "an unbound Use has no hint and does nothing", state(was));
    eden_padbind_set(use, SDL_GAMEPAD_BUTTON_WEST);
    set_setting_by_key("gamepad_hints", 0);
    tick(3);
    check(hud->useHint().empty(), "Button hints in play off hides it", state(was));
    set_setting_by_key("gamepad_hints", 1);

    // --- what stops it ---
    {
        World* w = World::getWorld;
        const auto refused = [&] {   // no frame in between, so nothing else sees the state
            was = presses();
            UseAction::press();
            UseAction::update();
            return !UseAction::target().kind && presses() == was;
        };
        w->fm->sessionWorld = true;
        const bool session = refused();
        w->fm->sessionWorld = false;
        pl->dead = true;
        const bool dead = refused();
        pl->dead = false;
        hud->mode = MODE_CAMERA;
        const bool photo = refused();
        hud->mode = MODE_NONE;
        ToolWheel::open();
        const bool wheel = refused();
        ToolWheel::close();
        std::snprintf(d, sizeof(d), "refused: session %d, dead %d, photo mode %d, wheel %d", session, dead, photo, wheel);
        check(session && dead && photo && wheel && !refused(), "nothing to use in a session, while dead, in photo mode or under the wheel", d);

        const bool creatures = CREATURES_ON;
        CREATURES_ON = true;
        Vector at = MakeVector(X + 0.5f, Y - 0.5f, Z + 2.0f);   // its body starts half a block up
        const bool spawned = SpawnCreatureAt(0, at);
        int slot = -1;
        CreatureSpawns(&slot);
        tick(1);                          // it can be hit once it has had an update
        const bool blocked = spawned && refused();
        if (spawned) RemoveCreature(slot);
        CREATURES_ON = creatures;
        std::snprintf(d, sizeof(d), "spawned %d, blocked %d", spawned, blocked);
        check(blocked, "a creature in front blocks it", d);
    }
    button(SDL_GAMEPAD_BUTTON_START, true);
    button(SDL_GAMEPAD_BUTTON_START, false);
    tick(20);
    was = presses();
    x_tap();
    check(eden_hud_in_menu() && presses() == was && !UseAction::target().kind, "X uses nothing under the pause menu", state(was));
    button(SDL_GAMEPAD_BUTTON_START, true);
    button(SDL_GAMEPAD_BUTTON_START, false);
    tick(20);

    // --- the build button builds against it ---
    hud->mode = MODE_BUILD;
    hud->blocktype = TYPE_STONE;
    face(2.5f);
    was = presses();
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
    tick(6);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
    tick(6);
    check(presses() == was && front() == TYPE_STONE, "building on a command block builds, and does not use it", state(was));
    put(X, Y, Z + 1, TYPE_NONE);
    tick(2);

    // --- the keyboard ---
    face(2.5f);
    was = presses();
    push_key(SDL_SCANCODE_E, true);
    push_key(SDL_SCANCODE_E, false);
    tick(3);
    state(was);
    const bool touch = eden_effective_input_is_touch() != 0;
    check(presses() == was + 1 && hud->mode == MODE_BUILD && (touch || hud->useHint() == "E Use"), "E uses it, and the hint names the key", d);
    if (!touch) {
        set_setting_by_key("key_hints", 0);
        tick(2);
        check(hud->useHint().empty() && hud->ruse.size.width == 0, "Key hints in play off hides it; no touch button on a computer", state(was));
        set_setting_by_key("key_hints", 1);
    } else {
        // --- the touch button ---
        const auto mid = [&](float* x, float* y) {
            *x = hud->ruse.origin.x + hud->ruse.size.width * 0.5f;
            *y = hud->ruse.origin.y + hud->ruse.size.height * 0.5f;
        };
        float x, y;
        eden_debug_set_active_input(EDEN_INPUT_TOUCH);
        tick(2);
        mid(&x, &y);
        was = presses();
        const float yaw = pl->yaw, pitch = pl->pitch;
        const bool there = hud->ruse.size.width > 0 && std::fabs(x - SCREEN_WIDTH / 2) < 12 && std::fabs(y - SCREEN_HEIGHT / 2) < 12;
        ui_tap(x, y);
        state(was);
        check(there && presses() == was + 1 && front() == TYPE_NONE && pl->yaw == yaw && pl->pitch == pitch && hud->useHint().empty(),
              "a tap on the button uses the block, builds nothing and does not turn the view", d);
        was = presses();
        ui_pointer(0, x, y); tick(2);
        ui_pointer(1, x + 80, y); tick(2);
        ui_pointer(2, x + 80, y); tick(2);
        check(presses() == was && front() == TYPE_NONE && pl->yaw == yaw, "sliding off the button does nothing", state(was));

        for (int i = -1; i <= 1; ++i) for (int j = -1; j <= 1; ++j) put(X + i, Y + j, Z + 1, TYPE_STONE);
        face(2.5f);
        check(!UseAction::target().kind && hud->ruse.size.width == 0, "no button through a wall", state(was));
        for (int i = -1; i <= 1; ++i) for (int j = -1; j <= 1; ++j) put(X + i, Y + j, Z + 1, TYPE_NONE);

        command(X + 2, Y, Z);
        face(2.5f);
        const int first = UseAction::target().x;
        const auto turn = [&](float to) { pl->yaw = to; tick(2); return UseAction::target().x; };   // degrees right of the first
        const int near1 = turn(yaw + 18), second = turn(yaw + 34), back = turn(yaw + 20);
        mid(&x, &y);
        ui_pointer(0, x, y); tick(2);
        const int held = turn(yaw);
        ui_pointer(2, x, y); tick(2);
        const int freed = turn(yaw);
        std::snprintf(d, sizeof(d), "at 0: %d, 18: %d, 34: %d, back at 20: %d, held at 0: %d, let go: %d", first - X, near1 - X, second - X,
                      back - X, held - X, freed - X);
        check(first == X && near1 == X && second == X + 2 && back == X + 2 && held == X + 2 && freed == X,
              "of two in reach the centred one has the button; it moves only when another is clearly closer, and not under a finger", d);
        put(X + 2, Y, Z, TYPE_NONE);

        // Wherever the block is on the screen, the button is on the screen and clear of the others.
        const Button* others[] = {&hud->rmine, &hud->rburn, &hud->rbuild, &hud->rpaint, &hud->rmenu, &hud->rjumphit};
        int seen = 0, bad = 0;
        for (float a = -44; a <= 44; a += 4)
            for (float b = -28; b <= 28; b += 4) {
                pl->yaw = yaw + a;
                pl->pitch = pitch + b;
                tick(1);
                const Button& u = hud->ruse;
                if (u.size.width <= 0) continue;
                ++seen;
                const auto hits = [&](CGPoint o, CGSize s) {
                    return u.origin.x < o.x + s.width && u.origin.x + u.size.width > o.x && u.origin.y < o.y + s.height && u.origin.y + u.size.height > o.y;
                };
                bool wrong = u.origin.x < 0 || u.origin.y < 0 || u.origin.x + u.size.width > SCREEN_WIDTH || u.origin.y + u.size.height > SCREEN_HEIGHT ||
                             hits(padbounds.origin, padbounds.size);
                for (const Button* o : others) wrong = wrong || hits(o->origin, o->size);
                bad += wrong;
            }
        std::snprintf(d, sizeof(d), "%d places, %d wrong", seen, bad);
        check(seen > 100 && bad == 0, "the button stays on the screen and off the stick and the other buttons", d);
        pl->yaw = yaw;
        pl->pitch = pitch;
        button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
        button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
        check(hud->ruse.size.width == 0 && hud->useHint() == "X Use", "with a controller in use the hint replaces the button", state(was));
    }

    // --- a door: the same action opens and shuts it, on either half ---
    put(X, Y, Z, TYPE_NONE);
    put(X, Y + 1, Z, TYPE_DOOR_TOP);
    put(X, Y, Z, TYPE_DOOR1 + 2);             // shut, its panel is on the near side (z max)
    const auto open = [&] { return ter->doorIsOpen(X, Z, Y); };
    const auto at_half = [&](int half, float dist) { face_from(X + 0.5f, Y + half + 0.5f, Z + 1.0f, dist); };
    const auto door_state = [&](const char* step) {
        std::snprintf(d, sizeof(d), "%s: open %d, target %d, hint \"%s\", button %.0f", step, open(), UseAction::target().kind,
                      hud->useHint().c_str(), hud->ruse.size.width);
        return d;
    };
    button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
    hud->mode = MODE_NONE;
    at_half(0, 1.0f);
    tick(30);
    check(!open(), "standing at a door does not open it", door_state("1 block off"));
    at_half(0, 3.5f);
    x_tap();
    check(!open() && hud->useHint().empty(), "a door 3.5 blocks away is out of reach", door_state("after X"));
    at_half(0, 2.5f);
    const bool offers = hud->useHint() == "X Open";
    x_tap();
    const bool opened = open() && hud->useHint() == "X Close";
    door_state("after X");
    at_half(1, 2.5f);
    x_tap();
    check(offers && opened && !open() && hud->useHint() == "X Open", "X opens a door and shuts it again, on either half, and the hint says which", d);
    if (!touch) {
        push_key(SDL_SCANCODE_E, true);
        push_key(SDL_SCANCODE_E, false);
        tick(3);
        check(open() && hud->useHint() == "E Close", "E opens a door", door_state("after E"));
    } else {
        eden_debug_set_active_input(EDEN_INPUT_TOUCH);
        const auto press_button = [&] { ui_tap(hud->ruse.origin.x + 22, hud->ruse.origin.y + 22); tick(2); };
        at_half(0, 2.5f);
        const bool one = UseAction::target().kind == UseAction::DOOR && UseAction::target().y == Y && hud->ruse.size.width > 0;
        press_button();
        const bool by = open();
        door_state("after a tap");
        at_half(1, 2.5f);
        const bool same = UseAction::target().y == Y;
        press_button();
        check(one && by && same && !open(), "a door has one touch button, which opens and shuts it", d);
    }
    put(X, Y + 1, Z, TYPE_NONE);
    put(X, Y, Z, TYPE_NONE);

    // --- MX.3b: a creature a script made usable ---
    {
        const bool keepCreatures = CREATURES_ON;
        CREATURES_ON = true;
        put(X, Y - 1, Z, TYPE_STONE);
        SpawnCreatureAt(M_GREEN, MakeVector(X + 0.5f, Y + 0.6f, Z + 0.5f));
        int s = -1;
        CreatureSpawns(&s);
        tick(60);   // let it land
        Vector spot = MakeVector(0, 0, 0), lo, hi;
        CreatureRead(s, NULL, &spot);
        static UsedSink quiet;   // outlives every coroutine it is given to
        const std::string near = std::to_string(X) + ", " + std::to_string(Y) + ", " + std::to_string(Z);
        ModScript::runConsole("Used = 0 eden.on('interact', function(h) if h == C then Used = Used + 1 end end) "
                              "C = eden.creatures(" + near + ", 3)[1]", &quiet);
        tick(2);
        const auto aim = [&](float dist) {   // at its middle, wherever the AI has wandered it: put it back first
            CreatureSetPos(s, spot);
            CreatureBounds(s, &lo, &hi);
            face_from((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, hi.z, dist);
        };
        const auto used = [] {
            static UsedSink out;
            out.n = -1;
            ModScript::runConsole("return Used", &out);
            return out.n;
        };
        hud->mode = MODE_NONE;
        aim(1.5f);
        x_tap();
        check(!UseAction::target().kind && hud->useHint().empty() && used() == 0, "a creature no script made usable is not a Use target",
              state(presses()));
        ModScript::runConsole("C:usable('Talk')", &quiet);
        aim(1.5f);
        const bool offered = UseAction::target().kind == UseAction::CREATURE;
        if (!touch) {
            const std::string hint = hud->useHint();
            x_tap();
            std::snprintf(d, sizeof(d), "slot %d offered %d hint '%s' used %d", s, offered, hint.c_str(), used());
            check(offered && hint == "X Talk" && used() == 1, "X on a usable creature fires `interact` once, and the hint says its verb", d);
        } else {
            eden_debug_set_active_input(EDEN_INPUT_TOUCH);
            aim(1.5f);
            const Button b = hud->ruse;
            ui_tap(b.origin.x + b.size.width * 0.5f, b.origin.y + b.size.height * 0.5f);
            tick(3);
            std::snprintf(d, sizeof(d), "slot %d offered %d button %.0fx%.0f used %d", s, offered, b.size.width, b.size.height, used());
            check(offered && b.size.width > 0 && used() == 1, "a usable creature has the touch button; a tap fires `interact` once", d);
        }
        aim(3.6f);
        check(!UseAction::target().kind, "a usable creature out of reach is not a target", state(presses()));
        for (int x = -1; x <= 1; ++x) for (int y = 0; y <= 2; ++y) put(X + x, Y + y, Z + 1, TYPE_STONE);
        aim(2.0f);
        check(UseAction::target().kind != UseAction::CREATURE, "nor through a wall", state(presses()));
        for (int x = -1; x <= 1; ++x) for (int y = 0; y <= 2; ++y) put(X + x, Y + y, Z + 1, TYPE_NONE);
        RemoveCreature(s);
        put(X, Y - 1, Z, TYPE_NONE);
        CREATURES_ON = keepCreatures;
    }

    pl->pos = home;
    pl->yaw = homeYaw;
    pl->pitch = homePitch;
    eden_set_fly_mode(flew);
    hud->mode = mode;
    hud->blocktype = type;
    button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
    tick(60);
}

// ---------------------------------------------------------------------------------------------
// --gamepad-selftest
// ---------------------------------------------------------------------------------------------
// Drives a REAL SDL virtual gamepad rather than calling the translator's internals, so the state
// travels the same path a physical controller's does — SDL's own joystick layer, the gamepad
// mapping database, SDL_GetGamepadAxis/Button — and then asserts the ENGINE moved. Same contract
// as --input-selftest, and the native counterpart of web-port-final:web/tools/headless-gamepad-test.js.
//
// SDL_AttachVirtualJoystick + the SDL_GAMEPAD_* masks is what makes SDL treat it as a mapped
// gamepad; without the masks it arrives as a bare joystick and SDL_IsGamepad() is false, which is
// exactly the "unknown layout" case the translator (and eden-gamepad.js before it) refuses to
// guess at.
extern "C" int eden_display_menu_pct(void);

int run_gamepad_selftest() {
    g_selftestTag = "eden-gamepad";
    g_tickInput = true;

    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    // THE MASKS AND THE COUNTS MUST AGREE, AND CONTIGUOUSLY. SDL builds the virtual pad's mapping
    // by walking the mask and assigning joystick indices IN ORDER, so a mask with a hole in it
    // (e.g. omitting GUIDE) shifts every later button: SDL_SetJoystickVirtualButton(…,
    // RIGHT_SHOULDER) would then set the joystick button that the mapping calls DPAD_UP, and the
    // test would report a dead shoulder button with nothing else wrong. Bits 0..DPAD_RIGHT is the
    // whole d-pad-and-face block with no gaps, so index == SDL_GamepadButton value throughout.
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
    desc.button_mask = (Uint32)((1u << (SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1)) - 1u);
    desc.axis_mask = (Uint32)((1u << SDL_GAMEPAD_AXIS_COUNT) - 1u);
    desc.name = "Eden virtual pad";
    struct Motors { int starts, low, high; } felt = {0, 0, 0};   // vibrations begun, and what the motors do now
    desc.userdata = &felt;
    desc.Rumble = [](void* u, Uint16 low, Uint16 high) {
        Motors& m = *(Motors*)u;
        if (low || high) ++m.starts;
        m.low = low;
        m.high = high;
        return true;
    };

    const SDL_JoystickID vid = SDL_AttachVirtualJoystick(&desc);
    if (!vid) {
        std::fprintf(stderr, "[eden-gamepad] SDL_AttachVirtualJoystick failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Joystick* vj = SDL_OpenJoystick(vid);
    if (!vj) {
        std::fprintf(stderr, "[eden-gamepad] SDL_OpenJoystick failed: %s\n", SDL_GetError());
        return 1;
    }
    check(SDL_IsGamepad(vid), "SDL maps the virtual pad as a gamepad", SDL_GetGamepadNameForID(vid));

    auto hold = [&](SDL_Joystick* j, SDL_GamepadButton b, bool down) {
        SDL_SetJoystickVirtualButton(j, b, down);
        tick(20);
    };
    auto press = [&](SDL_GamepadButton b) {
        hold(vj, b, true);
        hold(vj, b, false);
        tick(20);
    };

    const bool touch = eden_effective_input_is_touch() != 0;
    const int idle = touch ? EDEN_INPUT_TOUCH : EDEN_INPUT_KEYS;   // what the profile suggests
    auto mouse_move = [&](float dx) {
        SDL_Event ev;
        SDL_zero(ev);
        ev.type = SDL_EVENT_MOUSE_MOTION;
        ev.motion.which = 1;
        ev.motion.x = ev.motion.y = 5.0f;
        ev.motion.xrel = dx;
        SDL_PushEvent(&ev);
        tick(3);
    };
    auto finger = [&](Uint32 type) {
        SDL_Event ev;
        SDL_zero(ev);
        ev.type = type;
        ev.tfinger.touchID = 1;
        ev.tfinger.fingerID = 77;
        ev.tfinger.x = 0.5f;
        ev.tfinger.y = 0.6f;
        ev.tfinger.pressure = 1.0f;
        SDL_PushEvent(&ev);
        tick(3);
    };

    // --- the input in use: menus ---
    {
        char d[200];
        CGRect r;
        World::getWorld->menu->showHome(false);        // My Worlds
        tick(30);
        check(eden_active_input() == idle && !GLW::Focus::ringShown(), "a connected pad nobody touched is not in use", "");
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, (Sint16)(32767 * 0.10f));
        tick(10);
        check(eden_active_input() == idle, "a stick inside its deadzone does not take over", "");
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 32767);
        tick(10);
        const CGRect play = World::getWorld->menu->controlRect("play");
        const bool have = GLW::Focus::focusedRect(&r);
        std::snprintf(d, sizeof(d), "input %d live %d ring %d at %.0f,%.0f play %.0f,%.0f", eden_active_input(), GLW::Focus::live(),
                      GLW::Focus::ringShown(), have ? r.origin.x : -1, have ? r.origin.y : -1, play.origin.x, play.origin.y);
        check(eden_active_input() == EDEN_INPUT_PAD && GLW::Focus::live() && GLW::Focus::ringShown() && have,
              "a pushed stick takes over and the ring shows", d);
        int rings = 0;
        GLW::Focus::debugCounts(NULL, NULL, true);
        tick(3);
        GLW::Focus::debugCounts(&rings, NULL, true);
        check(rings > 0, "the ring is drawn", d);
        World::getWorld->menu->showHome(true);
        tick(10);
        check(GLW::Focus::ringShown(), "the ring is there when another screen opens", "");

        mouse_move(3.0f);
        check(eden_active_input() == EDEN_INPUT_PAD, "a nudged mouse does not take over", "");
        mouse_move(40.0f);
        check(eden_active_input() == EDEN_INPUT_KEYS && !GLW::Focus::ringShown(), "a moved mouse does, and the ring goes", "");
        tick(20);
        check(eden_active_input() == EDEN_INPUT_KEYS, "a stick still held does not take over again", "");
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 0);
        tick(10);
        eden_debug_set_active_input(-1);
    }

    // --- the main menu: no button taps the hidden HUD, B goes back ---
    {
        Menu* m = World::getWorld->menu;
        m->showHome(false);        // My Worlds
        tick(30);
        press(SDL_GAMEPAD_BUTTON_DPAD_UP);
        check(!m->shownewworld && !m->showhome, "D-pad Up on My Worlds opens nothing", "");
        if (m->shownewworld) eden_menu_back();
        press(SDL_GAMEPAD_BUTTON_EAST);
        check(m->showhome && !m->shownewworld, "B on My Worlds goes home", "");
        eden_debug_set_active_input(-1);   // nobody is on the pad yet as the world opens
    }

    const char* name = g_opt.world.empty() ? "gamepad-selftest" : g_opt.world.c_str();
    if (!open_world(name, g_opt.height)) return 1;
    teleport_for_movement();   // the map CENTRE, not --at's corner-clamped default
    tick(240);

    char detail[200];

    // --- PAD.12: the controls card, the first time the pad plays ---
    {
        check(!GLDialog::active(), "no card before the pad is used in play", "");
        const int jumpState = eden_get_fly_mode();
        press(SDL_GAMEPAD_BUTTON_SOUTH);
        CGRect b;
        const bool up = GLDialog::active() && GLDialog::buttonRect(0, &b) && !GLDialog::buttonRect(1, &b);
        std::snprintf(detail, sizeof(detail), "dialog %d, fly %d -> %d", GLDialog::active(), jumpState, eden_get_fly_mode());
        check(up && eden_prefs_has("pad_card_v1"), "the first press in play shows the card, with one button in a window", detail);
        press(SDL_GAMEPAD_BUTTON_SOUTH);
        check(!GLDialog::active(), "A closes the card", "");
        press(SDL_GAMEPAD_BUTTON_SOUTH);
        check(!GLDialog::active(), "the card shows once", "");

        const int full = eden_settings_index_of("fullscreen"), scale = eden_settings_index_of("ui_scale");
        const float wasScale = eden_settings_get(scale);
        set_setting_by_key("fullscreen", 1);
        eden_pad_card_show();
        tick(5);
        const bool two = GLDialog::buttonRect(1, &b);
        if (touch) check(!two, "touch is never offered Bigger text", "");
        else {
            const int pct = eden_display_menu_pct();
            press(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
            press(SDL_GAMEPAD_BUTTON_SOUTH);
            std::snprintf(detail, sizeof(detail), "two %d, %d%% -> %d%%", two, pct, eden_display_menu_pct());
            check(two && eden_display_menu_pct() > pct && GLDialog::active(), "Bigger text raises the UI scale a step and shows the card again", detail);
        }
        press(SDL_GAMEPAD_BUTTON_EAST);
        check(!GLDialog::active(), "B closes the card", "");
        set_setting_by_key("fullscreen", 0);
        eden_settings_set(scale, wasScale);
        tick(10);
    }

    // Clear the terrain first — see rise_until_clear(). A buried or hill-blocked player who
    // cannot walk reads as "the stick is not wired", and that is what this used to report.
    rise_until_clear(1800);
    check(eden_get_fly_mode() != 0, "fly mode is on for the movement checks", "");
    check_clear_of_map_border("the player is clear of the map border");

    // --- left stick moves ---
    // Retried once, for the one reason that survives teleport_for_movement(): the direction the
    // spawn happens to face may be into a hill. (The retry was ALSO credited with covering "the
    // virtual axis reads 0 on the first batch of ticks". It never did anything of the sort — the
    // axis was always arriving, and per-frame dumps show g_padForward at a clean 1.000 through
    // every one of the 0.00-block runs. Kept for the hill; the assertion and threshold are
    // unchanged.)
    {
        auto push_stick = [&](float* outDist) {
            PlayerState before = player_state();
            SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, -32767); // full forward (Y is +down)
            tick(300);
            SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 0);
            tick(10);
            PlayerState after = player_state();
            const float dx = after.x - before.x, dz = after.z - before.z;
            *outDist = std::sqrt(dx * dx + dz * dz);
            return after;
        };

        float dist = 0.0f;
        PlayerState after = push_stick(&dist);
        if (dist <= 0.5f) {
            SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
            tick(120);                                  // roughly half a turn
            SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
            rise_until_clear(600);
            after = push_stick(&dist);
        }
        std::snprintf(detail, sizeof(detail), "moved %.2f blocks (-> %.1f,%.1f,%.1f yaw %.0f)",
                      dist, after.x, after.y, after.z, after.yaw);
        check(dist > 0.5f, "left stick moves the player", detail);
    }

    // --- right stick looks ---
    {
        PlayerState before = player_state();
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
        tick(60);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
        tick(10);
        PlayerState after = player_state();
        std::snprintf(detail, sizeof(detail), "yaw %.2f -> %.2f", before.yaw, after.yaw);
        check(after.yaw != before.yaw, "right stick turns the camera", detail);
    }

    // --- deadzone: a stick inside it must produce NOTHING ---
    // The one assertion that would fail silently in the other direction: a drifting stick that
    // never rests at exactly zero turns the camera on its own forever, which is the single most
    // common controller complaint there is.
    {
        PlayerState before = player_state();
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, (Sint16)(32767 * 0.10f));
        tick(120);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
        tick(10);
        PlayerState after = player_state();
        std::snprintf(detail, sizeof(detail), "0.10 tilt vs %.2f deadzone: yaw %.2f -> %.2f",
                      eden_gamepad_deadzone, before.yaw, after.yaw);
        check(after.yaw == before.yaw, "inside the deadzone nothing moves", detail);
    }

    // --- shoulder scrolls the hotbar ---
    {
        PlayerState before = player_state();
        SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
        tick(20);
        SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
        tick(20);
        PlayerState after = player_state();
        std::snprintf(detail, sizeof(detail), "blocktype %d -> %d", before.blocktype, after.blocktype);
        check(after.blocktype != before.blocktype, "shoulder scrolls the hotbar", detail);
    }

    Hud* hud = World::getWorld->hud;

    // --- the input in use: play ---
    {
        const auto seen = [&]() {
            std::snprintf(detail, sizeof(detail), "input %d, crosshair %d, hotbar %d, touch controls %d", eden_active_input(),
                          eden_get_crosshair(), eden_get_hotbar_shown(), eden_touch_controls_shown());
            return detail;
        };
        seen();
        check(eden_pad_in_use() && eden_get_crosshair() && eden_get_hotbar_shown() && !eden_touch_controls_shown(),
              "a pad shows the crosshair and hotbar, and no touch controls", detail);
        finger(SDL_EVENT_FINGER_DOWN);
        press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        check(eden_active_input() == EDEN_INPUT_TOUCH, "a held finger keeps touch in use", seen());
        finger(SDL_EVENT_FINGER_UP);
        seen();
        check(eden_touch_controls_shown() == touch && eden_get_crosshair() == !touch && eden_get_hotbar_shown() == !touch,
              "touching the screen puts the profile's own back", detail);
        press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        check(eden_pad_in_use(), "a pad button takes over again", seen());

        // PAD.8: the hints in play
        const auto hinted = [&](const char* want, const char* what) {
            tick(3);
            std::snprintf(detail, sizeof(detail), "\"%s\"", hud->padHints().c_str());
            check(hud->padHints() == want, what, detail);
        };
        const int was = hud->mode;
        hud->mode = MODE_BUILD;
        hinted("prev next Mine Build Pick ", "a pad in use shows its buttons in play");
        hud->mode = MODE_PAINT;
        hinted("prev next Mine Paint Pick ", "the build trigger is named by the tool");
        hud->mode = MODE_BURN;
        hinted("prev next Mine Burn Pick ", "the build trigger burns with fire in hand");
        hud->mode = MODE_NONE;
        hinted("Tools ", "with no tool in hand: the wheel's button alone");
        const int tools = eden_padbind_index("toolWheel");
        eden_padbind_set(tools, EDEN_PAD_NONE);
        hinted("", "and nothing when the wheel has no button");
        eden_padbind_set(tools, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        hud->mode = MODE_BUILD;
        const int pick = eden_padbind_index("pickBlock"), had = eden_padbind_get(pick);
        eden_padbind_set(pick, EDEN_PAD_NONE);
        hinted("prev next Mine Build ", "an unbound action has no hint");
        eden_padbind_set(pick, had);
        set_setting_by_key("hotbar", 0);
        hinted("Mine Build Pick ", "no hotbar: no shoulder pictures");
        set_setting_by_key("hotbar", 1);
        hud->hideui = true;
        hinted("", "a hidden HUD hides the hints");
        hud->hideui = false;
        set_setting_by_key("gamepad_hints", 0);
        hinted("", "Button hints in play off hides them");
        set_setting_by_key("gamepad_hints", 1);
        finger(SDL_EVENT_FINGER_DOWN);
        finger(SDL_EVENT_FINGER_UP);
        hinted("", "no pad in use: no hints");
        press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        hud->mode = was;
        set_setting_by_key("crosshair", 0);
        set_setting_by_key("hotbar", 0);
        check(!eden_get_crosshair() && !eden_get_hotbar_shown(), "the player's own Off holds with a pad", seen());
        set_setting_by_key("crosshair", 1);
        set_setting_by_key("hotbar", 1);
    }

    pad_wheel_checks(vj, hud);
    g_tools::pad_checks(vj);
    g_map::pad_checks(vj);
    use_checks(vj, hud);

    // --- Start opens the in-game menu (the HUD-tap path, same rects the keyboard uses) ---
    press(SDL_GAMEPAD_BUTTON_START);
    check(eden_hud_in_menu() != 0, "Start opens the in-game menu", "");

    // --- in the pause menu: nothing but back ---
    {
        const int mode = hud->mode;
        press(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        press(SDL_GAMEPAD_BUTTON_WEST);
        press(SDL_GAMEPAD_BUTTON_NORTH);
        std::snprintf(detail, sizeof(detail), "in_menu %d, mode %d -> %d", eden_hud_in_menu(), mode, (int)hud->mode);
        check(eden_hud_in_menu() != 0 && hud->mode == mode, "D-pad Down, X and Y do nothing in the pause menu", detail);
    }
    press(SDL_GAMEPAD_BUTTON_START);
    check(eden_hud_in_menu() == 0, "Start closes the pause menu", "");
    press(SDL_GAMEPAD_BUTTON_BACK);
    check(eden_hud_in_menu() != 0, "Back opens the pause menu", "");
    {
        hold(vj, SDL_GAMEPAD_BUTTON_EAST, true);
        tick(40);
        check(eden_hud_in_menu() == 0, "B closes the pause menu", "");
        check(!CROUCH_PAD, "the B that closed the menu does not crouch", "");
        hold(vj, SDL_GAMEPAD_BUTTON_EAST, false);
    }

    // --- the pickers: B and Y close, the D-pad leaves them alone ---
    hud->mode = MODE_BUILD;
    tick(3);
    press(SDL_GAMEPAD_BUTTON_WEST);
    check(hud->mode == MODE_BUILD, "X does nothing in play", "");
    press(SDL_GAMEPAD_BUTTON_NORTH);
    check(hud->mode == MODE_PICK_BLOCK, "Y opens the block picker", "");
    press(SDL_GAMEPAD_BUTTON_NORTH);
    check(hud->mode == MODE_BUILD, "Y closes the block picker", "");
    press(SDL_GAMEPAD_BUTTON_NORTH);
    press(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    check(hud->mode == MODE_PICK_BLOCK, "D-pad Right leaves the block picker open", "");
    press(SDL_GAMEPAD_BUTTON_EAST);
    std::snprintf(detail, sizeof(detail), "mode %d, in_menu %d", (int)hud->mode, eden_hud_in_menu());
    check(hud->mode == MODE_BUILD && eden_hud_in_menu() == 0, "B closes the block picker", detail);
    {   // the colour picker's own action, which has no button by default
        const int colours = eden_padbind_index("colorPicker");
        eden_padbind_set(colours, SDL_GAMEPAD_BUTTON_WEST);
        press(SDL_GAMEPAD_BUTTON_WEST);
        check(hud->mode == MODE_PICK_COLOR, "a button bound to the colour picker opens it", "");
        eden_padbind_set(colours, EDEN_PAD_NONE);
        press(SDL_GAMEPAD_BUTTON_EAST);
        std::snprintf(detail, sizeof(detail), "mode %d, in_menu %d", (int)hud->mode, eden_hud_in_menu());
        check(hud->mode == MODE_PAINT && eden_hud_in_menu() == 0, "B closes the colour picker", detail);
    }
    pad_picker_checks(vj, hud);

    // --- a trigger at nothing keeps the tool; paint still reaches the sky ---
    {
        Terrain* t = World::getWorld->terrain;
        auto pull = [&](SDL_GamepadAxis a) {
            SDL_SetJoystickVirtualAxis(vj, a, SDL_JOYSTICK_AXIS_MAX);
            tick(20);
            SDL_SetJoystickVirtualAxis(vj, a, SDL_JOYSTICK_AXIS_MIN);
            tick(40);
        };
        rise_until_clear(600);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, -32767);   // look straight up
        tick(120);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, 0);
        tick(10);

        hud->mode = MODE_BUILD;
        tick(3);
        for (SDL_GamepadAxis a : {SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_GAMEPAD_AXIS_LEFT_TRIGGER}) {
            pull(a);
            std::snprintf(detail, sizeof(detail), "mode %d", (int)hud->mode);
            check(hud->mode == MODE_BUILD, a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER ?
                  "mining at the sky keeps the tool" : "building at the sky keeps the tool", detail);
        }

        hud->mode = MODE_PAINT;
        tick(3);
        hud->paintColor = hud->paintColor == 3 ? 4 : 3;
        const Vector sky = t->final_skycolor;
        pull(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
        const Vector now = t->final_skycolor;
        std::snprintf(detail, sizeof(detail), "mode %d, sky %.2f,%.2f,%.2f -> %.2f,%.2f,%.2f",
                      (int)hud->mode, sky.x, sky.y, sky.z, now.x, now.y, now.z);
        check(hud->mode == MODE_PAINT && (sky.x != now.x || sky.y != now.y || sky.z != now.z),
              "paint at the sky still paints it", detail);
    }

    // --- letting go of A ends the jump ---
    set_setting_by_key("fly", 0);
    eden_set_fly_mode(0);
    tick(60);
    hold(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
    check(hud->m_jump, "A holds jump", "");
    hold(vj, SDL_GAMEPAD_BUTTON_SOUTH, false);
    tick(40);
    check(!hud->m_jump, "releasing A ends the jump", "");

    // --- crouch: on B without the experiment, held or toggled ---
    {
        Player* pl = World::getWorld->player;
        teleport_for_movement();
        tick(240);
        check(!eden_get_crouch_enabled(), "the Crouch mode experiment is off", "");
        const float stand = pl->boxheight;
        g_app->setFixedEtime(1.0f / 60.0f);      // the animation is 0.25 s of engine time
        hold(vj, SDL_GAMEPAD_BUTTON_EAST, true);
        tick(120);
        const float low = pl->boxheight;
        hold(vj, SDL_GAMEPAD_BUTTON_EAST, false);
        tick(120);
        std::snprintf(detail, sizeof(detail), "height %.2f -> %.2f -> %.2f", stand, low, pl->boxheight);
        g_app->setFixedEtime(0.0f);
        check(low < stand * 0.75f && pl->boxheight == stand && !CROUCH_HELD, "holding B crouches, letting go stands", detail);

        set_setting_by_key("gamepad_toggle_crouch", 1);
        press(SDL_GAMEPAD_BUTTON_EAST);
        const bool on = CROUCH_PAD;
        press(SDL_GAMEPAD_BUTTON_START);
        press(SDL_GAMEPAD_BUTTON_EAST);          // closes the pause menu; not a crouch press
        const bool kept = CROUCH_PAD && eden_hud_in_menu() == 0;
        press(SDL_GAMEPAD_BUTTON_EAST);
        std::snprintf(detail, sizeof(detail), "on %d, after a menu %d, then %d", on, kept, CROUCH_PAD);
        check(on && kept && !CROUCH_PAD, "Toggle crouch: one press crouches, the next stands, a menu keeps it", detail);
        press(SDL_GAMEPAD_BUTTON_EAST);
        push_key(SDL_SCANCODE_LALT, true);
        push_key(SDL_SCANCODE_LALT, false);
        tick(3);
        check(!CROUCH_PAD, "a toggled crouch ends when the keyboard takes over", "");
        set_setting_by_key("gamepad_toggle_crouch", 0);
    }

    // --- double-tap A flies, only when Allow fly is on ---
    {
        const auto double_tap = [&]() {
            for (int n = 0; n < 2; ++n) {
                SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
                tick(2);
                SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, false);
                tick(2);
            }
            const int s = fly_get_state();
            SDL_Delay(400);                      // past the double-tap window
            tick(5);
            return s;
        };
        const int off = double_tap();
        set_setting_by_key("fly", 1);
        const int first = double_tap(), second = double_tap();
        fly_set_state(2);
        const int fromNoclip = double_tap();
        press(SDL_GAMEPAD_BUTTON_SOUTH);
        SDL_Delay(400);
        press(SDL_GAMEPAD_BUTTON_SOUTH);
        std::snprintf(detail, sizeof(detail), "not allowed %d; allowed %d, %d; from noclip %d; slow taps %d", off, first, second,
                      fromNoclip, fly_get_state());
        check(off == 0 && first == 1 && second == 0 && fromNoclip == 0 && fly_get_state() == 0,
              "double-tap A starts and stops flying when Allow fly is on", detail);
        set_setting_by_key("fly", 0);
    }

    // --- L3 sprints until the stick is let go ---
    {
        Player* pl = World::getWorld->player;
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, -32767);
        tick(10);
        const float walk = pl->max_walk_speed;
        press(SDL_GAMEPAD_BUTTON_LEFT_STICK);
        const float sprint = pl->max_walk_speed;
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 0);
        tick(10);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, -32767);
        tick(10);
        const float again = pl->max_walk_speed;
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 0);
        tick(10);
        std::snprintf(detail, sizeof(detail), "speed %.2f, L3 %.2f, after letting go %.2f", walk, sprint, again);
        check(sprint > walk * 1.2f && again == walk, "one press of L3 sprints until the stick is let go", detail);
    }

    // --- the D-pad's jobs, and pick block ---
    {
        const int view = CAMERA_VIEW;
        press(SDL_GAMEPAD_BUTTON_DPAD_UP);
        check(CAMERA_VIEW == (view + 1) % 3, "D-pad Up changes the camera view", "");
        set_setting_by_key("camera_view", (float)view);
        set_setting_by_key("small_blocks", 1);
        const int div = hud->buildDiv, size = eden_padbind_index("buildSize");
        eden_padbind_set(size, SDL_GAMEPAD_BUTTON_WEST);
        press(SDL_GAMEPAD_BUTTON_WEST);
        check(hud->buildDiv != div, "a button bound to it changes the block size", "");
        set_setting_by_key("small_blocks", 0);
        const int off = hud->buildDiv;
        press(SDL_GAMEPAD_BUTTON_WEST);
        check(hud->buildDiv == off, "and does nothing with Small blocks off", "");
        eden_padbind_set(size, EDEN_PAD_NONE);
        press(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        check(hud->mode == MODE_BURN, "D-pad Left takes the fire tool", "");
        press(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        Player* pl = World::getWorld->player;
        pl->pitch = -89;
        tick(5);
        hud->blocktype = TYPE_TNT;
        press(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
        std::snprintf(detail, sizeof(detail), "block in hand %d", hud->blocktype);
        check(hud->blocktype != TYPE_TNT, "R3 picks the block looked at", detail);
        pl->pitch = 0;
    }

    // --- look: the pad's own speed and invert, not the mouse's ---
    {
        Player* pl = World::getWorld->player;
        set_setting_by_key("gamepad_aim_slowdown", 0);
        const auto look = [&](SDL_GamepadAxis a) {   // degrees per ms of wall clock at full tilt
            pl->yaw = 0; pl->pitch = 0;
            SDL_SetJoystickVirtualAxis(vj, a, 12000);
            tick(2);
            const float from = a == SDL_GAMEPAD_AXIS_RIGHTX ? pl->yaw : pl->pitch;
            const double t0 = eden_platform_now_ms();
            tick(30);
            const float to = a == SDL_GAMEPAD_AXIS_RIGHTX ? pl->yaw : pl->pitch;
            const float rate = (to - from) / (float)(eden_platform_now_ms() - t0);
            SDL_SetJoystickVirtualAxis(vj, a, 0);
            tick(3);
            return rate;
        };
        const float x = look(SDL_GAMEPAD_AXIS_RIGHTX), y = look(SDL_GAMEPAD_AXIS_RIGHTY);
        set_setting_by_key("mouse_sensitivity", 3);
        set_setting_by_key("mouse_sensitivity_y", 3);
        set_setting_by_key("invert_look", 1);
        const float xMouse = look(SDL_GAMEPAD_AXIS_RIGHTX), yMouse = look(SDL_GAMEPAD_AXIS_RIGHTY);
        set_setting_by_key("mouse_sensitivity", 1);
        set_setting_by_key("mouse_sensitivity_y", 1);
        set_setting_by_key("invert_look", 0);
        std::snprintf(detail, sizeof(detail), "x %.3f -> %.3f, y %.3f -> %.3f", x, xMouse, y, yMouse);
        check(x > 0 && y < 0 && std::fabs(xMouse / x - 1) < 0.3f && std::fabs(yMouse / y - 1) < 0.3f,
              "the mouse's speed and invert leave the pad alone", detail);
        set_setting_by_key("gamepad_look_sensitivity_y", 2);
        set_setting_by_key("gamepad_invert_look", 1);
        const float x2 = look(SDL_GAMEPAD_AXIS_RIGHTX), y2 = look(SDL_GAMEPAD_AXIS_RIGHTY);
        set_setting_by_key("gamepad_look_sensitivity_y", 1);
        set_setting_by_key("gamepad_invert_look", 0);
        std::snprintf(detail, sizeof(detail), "x %.3f -> %.3f, y %.3f -> %.3f", x, x2, y, y2);
        check(std::fabs(x2 / x - 1) < 0.3f && y2 / y < -1.5f && y2 / y > -2.6f, "its own Y speed and invert work, and leave X alone", detail);
        set_setting_by_key("gamepad_aim_slowdown", 1);
    }

    // --- aim slowdown: a new target every frame holds it at its most; the same one, the sky or Off does nothing ---
    {
        Player* pl = World::getWorld->player;
        const auto rate = [&](float pitchA, float pitchB) {   // degrees per ms of wall clock at a small tilt
            SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 12000);
            pl->pitch = pitchA;
            tick(2);
            const float from = pl->yaw;
            const double t0 = eden_platform_now_ms();
            for (int i = 0; i < 60; ++i) { pl->pitch = i % 2 ? pitchA : pitchB; tick(1); }
            const float r = (pl->yaw - from) / (float)(eden_platform_now_ms() - t0);
            SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
            SDL_Delay(200);
            tick(3);
            return r;
        };
        const auto target = [&](float pitch) {
            std::array<int, 4> t;
            pl->pitch = pitch;
            tick(2);
            eden_crosshair_target(t.data());
            return t;
        };
        teleport_for_movement();                 // the legs above may have walked into water: one target everywhere
        g_app->setFixedEtime(1.0f / 60.0f);      // to land in engine time, not wall clock
        tick(300);
        g_app->setFixedEtime(0.0f);
        const auto feet = target(-89);
        float ahead = -80;                       // the first angle up from the feet that is on another block
        while (ahead < 0 && (target(ahead) == feet || target(ahead)[1] == -1)) ahead += 5;
        std::snprintf(detail, sizeof(detail), "at %.1f,%.1f,%.1f on %d,%d,%d (type %d), the other at pitch %.0f", pl->pos.x, pl->pos.y, pl->pos.z,
                      feet[1], feet[2], feet[3], World::getWorld->terrain->getLand(feet[1], feet[3], feet[2]), ahead);
        check(ahead < 0, "two blocks to look at", detail);
        const float on = rate(-89, ahead), same = rate(-89, -89), sky = rate(60, 80);
        set_setting_by_key("gamepad_aim_slowdown", 0);
        const float off = rate(-89, ahead);
        set_setting_by_key("gamepad_aim_slowdown", 1);
        const float still = pl->yaw;
        for (int i = 0; i < 20; ++i) { pl->pitch = i % 2 ? -89 : ahead; tick(1); }
        std::snprintf(detail, sizeof(detail), "off %.4f, new targets %.2f of it, one target %.2f, sky %.2f", off, on / off, same / off, sky / off);
        check(off > 0 && on / off > 0.5f && on / off < 0.75f, "aim slowdown slows a turn onto new targets", detail);
        check(same / off > 0.85f && sky / off > 0.85f, "and only then", detail);
        check(pl->yaw == still, "it never turns the camera by itself", "");
        pl->pitch = 0;
    }

    // --- vibration ---
    {
        Player* pl = World::getWorld->player;
        const auto settle = [&]() { SDL_Delay(500); tick(3); felt.starts = 0; };
        const auto hurt = [&]() { pl->life = 1; pl->takeDamage(0.3f); pl->life = 1; };
        const auto blast = [&](float dist) {   // in the air, so it breaks nothing
            World::getWorld->terrain->explode((int)(pl->pos.x + dist), (int)pl->pos.z, T_HEIGHT - 8);
            const int low = felt.low;
            pl->life = 1;
            settle();
            return low;
        };
        settle();
        pl->pitch = -89;
        tick(5);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
        tick(10);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
        tick(5);
        std::snprintf(detail, sizeof(detail), "%d vibrations", felt.starts);
        check(felt.starts > 0, "breaking a block vibrates", detail);
        settle();
        check(felt.low == 0 && felt.high == 0, "and it ends", "");

        hurt();
        const int high = felt.low;
        eden_pad_rumble(EDEN_RUMBLE_BREAK, 1);
        check(high > 0 && felt.low == high, "damage vibrates, and a weaker one does not cut it short", "");
        settle();
        set_setting_by_key("gamepad_vibration", 1);
        hurt();
        const int low = felt.low;
        settle();
        set_setting_by_key("gamepad_vibration", 0);
        hurt();
        std::snprintf(detail, sizeof(detail), "High %d, Low %d, Off %d", high, low, felt.low);
        check(low > 0 && std::abs(high - 2 * low) <= 2 && felt.starts == 0, "Low is half of High, and Off is nothing", detail);
        set_setting_by_key("gamepad_vibration", 2);

        const float up = pl->pos.y;
        pl->pos.y = T_HEIGHT - 14.0f;
        const int nearBy = blast(0), farther = blast(24), none = blast(60);
        pl->pos.y = up;
        std::snprintf(detail, sizeof(detail), "6 blocks away %d, 25 %d, 60 %d", nearBy, farther, none);
        check(nearBy > farther && farther > 0 && none == 0, "an explosion fades with distance", detail);

        hurt();
        eden_pad_rumble_pause(1);                // what App::stopAnimation does
        const bool stopped = felt.low == 0 && felt.high == 0;
        felt.starts = 0;
        hurt();
        check(stopped && felt.starts == 0, "an unfocused window stops it and starts none", "");
        eden_pad_rumble_pause(0);
        hurt();
        SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_START, true);
        const double t0 = eden_platform_now_ms();
        for (int i = 0; i < 20 && felt.low; ++i) tick(1);
        std::snprintf(detail, sizeof(detail), "in_menu %d, stopped after %.0f ms", eden_hud_in_menu(), eden_platform_now_ms() - t0);
        check(eden_hud_in_menu() && felt.low == 0 && eden_platform_now_ms() - t0 < 180, "the pause menu stops it", detail);
        SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_START, false);
        tick(20);
        felt.starts = 0;
        hurt();
        check(felt.starts == 0, "and starts none", "");
        press(SDL_GAMEPAD_BUTTON_START);
        push_key(SDL_SCANCODE_LALT, true);
        push_key(SDL_SCANCODE_LALT, false);
        tick(3);
        hurt();
        check(!eden_pad_in_use() && felt.starts == 0, "no pad in use: no vibration", "");
        press(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        press(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        check(eden_pad_in_use() && eden_hud_in_menu() == 0, "back in play with the pad", "");
        pl->pitch = 0;
        tick(60);
    }

    // --- rebinding: a captured button is not played, the old one stops, a trigger point holds ---
    {
        SettingsMenu* sm = World::getWorld->menu->settings;
        const int jump = eden_padbind_index("jump"), menu = eden_padbind_index("menu");
        const auto trigger = [&](float pull) {
            SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, (Sint16)(pull * 65535.0f - 32768.0f));
            tick(4);
        };
        const auto capture_with = [&](int row, const auto& act) {
            CGRect r;
            if (!sm->padRect(row, &r)) return false;
            tick(2);
            ui_tap_rect(r);
            const bool armed = eden_padbind_capture_active() == row;
            act();
            return armed && eden_padbind_capture_active() < 0;
        };
        press(SDL_GAMEPAD_BUTTON_START);
        eden_settings_menu_open_now();
        tick(5);
        const bool a1 = capture_with(jump, [&] { trigger(1.0f); trigger(0.0f); });
        check(a1 && eden_padbind_get(jump) == EDEN_PAD_LT, "the Controller page binds the next press, a trigger too", eden_padbind_code_label(eden_padbind_get(jump)));
        const bool a2 = capture_with(jump, [&] { press(SDL_GAMEPAD_BUTTON_EAST); });
        check(a2 && eden_padbind_get(jump) == SDL_GAMEPAD_BUTTON_EAST && eden_settings_menu_open(), "B can be bound: it does not go back", "");
        const bool a3 = capture_with(jump, [&] { press(SDL_GAMEPAD_BUTTON_START); });
        check(a3 && eden_padbind_get(jump) == SDL_GAMEPAD_BUTTON_EAST && eden_settings_menu_open(), "Start cancels", "");
        const bool a4 = capture_with(jump, [&] { press(SDL_GAMEPAD_BUTTON_EAST); });
        check(a4 && eden_padbind_get(jump) == EDEN_PAD_NONE, "the button it already has clears it", "");
        const bool a5 = capture_with(jump, [&] { eden_settings_menu_back(); tick(2); });
        check(a5 && eden_settings_menu_open(), "Escape cancels and stays on the page", "");
        const bool a6 = capture_with(jump, [&] { SDL_Delay(5100); tick(2); });
        check(a6 && eden_padbind_get(jump) == EDEN_PAD_NONE, "five seconds with no press give up", "");

        eden_padbind_set(jump, EDEN_PAD_LT);
        eden_padbind_set(eden_padbind_index("build"), EDEN_PAD_NONE);
        eden_padbind_set(menu, EDEN_PAD_NONE);
        eden_settings_menu_close();
        tick(5);
        press(SDL_GAMEPAD_BUTTON_START);
        check(eden_hud_in_menu() == 0, "Start still leaves the pause menu", "");
        hold(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
        const bool oldStops = !hud->m_jump;
        hold(vj, SDL_GAMEPAD_BUTTON_SOUTH, false);
        trigger(0.45f);
        const bool below = hud->m_jump;
        trigger(0.55f);
        const bool past = hud->m_jump;
        trigger(0.45f);
        const bool gap = hud->m_jump;
        trigger(0.0f);
        const bool let = hud->m_jump;
        std::snprintf(detail, sizeof(detail), "A quiet %d; LT at .45 %d, .55 %d, back to .45 %d, 0 %d", oldStops, below, past, gap, let);
        check(oldStops && !below && past && gap && !let, "jump moved to LT: A is quiet, and the trigger has a gap", detail);
        press(SDL_GAMEPAD_BUTTON_BACK);
        const bool backQuiet = eden_hud_in_menu() == 0;
        press(SDL_GAMEPAD_BUTTON_START);
        check(backQuiet && eden_hud_in_menu() != 0, "with Menu cleared Back is quiet, and Start still pauses", "");

        set_setting_by_key("gamepad_trigger_point", 0.8f);
        eden_settings_menu_open_now();
        tick(5);
        CGRect r;
        sm->padRect(jump, &r);
        tick(2);
        ui_tap_rect(sm->defaultsRect());
        check(eden_padbind_get(jump) == SDL_GAMEPAD_BUTTON_SOUTH && eden_padbind_get(menu) == SDL_GAMEPAD_BUTTON_BACK &&
              eden_settings_get(eden_settings_index_of("gamepad_trigger_point")) == 0.5f, "Defaults resets the page and the buttons", "");
        eden_settings_menu_close();
        tick(5);
        press(SDL_GAMEPAD_BUTTON_START);
        check(eden_hud_in_menu() == 0, "back in play", "");
    }

    // --- unplugging lets go of everything, and the other pad takes over ---
    {
        const SDL_JoystickID vid2 = SDL_AttachVirtualJoystick(&desc);
        SDL_Joystick* vj2 = vid2 ? SDL_OpenJoystick(vid2) : nullptr;
        if (!vj2) { std::fprintf(stderr, "[eden-gamepad] second virtual pad failed: %s\n", SDL_GetError()); return 1; }
        tick(20);
        eden_set_fly_mode(1);
        hold(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
        hold(vj, SDL_GAMEPAD_BUTTON_EAST, true);
        check(FLY_UP && FLY_DOWN && !CROUCH_PAD, "A and B are fly up and down, and B does not crouch in the air", "");
        eden_set_fly_mode(0);
        tick(2);
        check(CROUCH_PAD, "A and B are held before the unplug", "");
        SDL_CloseJoystick(vj);
        SDL_DetachVirtualJoystick(vid);
        tick(40);
        std::snprintf(detail, sizeof(detail), "fly up %d, fly down %d, crouch %d", FLY_UP, FLY_DOWN, CROUCH_PAD);
        check(!FLY_UP && !FLY_DOWN && !CROUCH_PAD, "unplugging lets go of held buttons", detail);

        const PlayerState before = player_state();
        SDL_SetJoystickVirtualAxis(vj2, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
        tick(60);
        SDL_SetJoystickVirtualAxis(vj2, SDL_GAMEPAD_AXIS_RIGHTX, 0);
        tick(10);
        const PlayerState after = player_state();
        std::snprintf(detail, sizeof(detail), "yaw %.2f -> %.2f", before.yaw, after.yaw);
        check(after.yaw != before.yaw, "the second pad takes over", detail);
        check(eden_pad_in_use() && eden_hud_in_menu() == 0, "with a second pad the game does not pause", "");

        // --- losing the last pad pauses, out of a picker too ---
        for (int n = 0; n < 2 && hud->mode != MODE_PICK_BLOCK; ++n) {   // the build tool first, if another is in hand
            hold(vj2, SDL_GAMEPAD_BUTTON_NORTH, true);
            hold(vj2, SDL_GAMEPAD_BUTTON_NORTH, false);
            tick(20);
        }
        std::snprintf(detail, sizeof(detail), "mode %d, in_menu %d", (int)hud->mode, eden_hud_in_menu());
        check(hud->mode == MODE_PICK_BLOCK, "the second pad opens the block picker", detail);
        SDL_CloseJoystick(vj2);
        SDL_DetachVirtualJoystick(vid2);
        tick(40);
        const std::string* msg = hud->sb->current();
        std::snprintf(detail, sizeof(detail), "in_menu %d, mode %d, input %d, \"%s\"", eden_hud_in_menu(), (int)hud->mode,
                      eden_active_input(), msg ? msg->c_str() : "");
        check(eden_hud_in_menu() != 0 && hud->mode != MODE_PICK_BLOCK && msg && *msg == "Controller disconnected",
              "losing the pad in use opens the pause menu and says why", detail);
        check(eden_active_input() == idle, "the profile's input is back in use", detail);
        eden_tap_hud_button_begin(0);
        tick(3);
        eden_tap_hud_button_end(0);
        tick(20);
        check(eden_hud_in_menu() == 0, "the pause menu closes again", "");
    }

    // --- losing a pad that is not in use changes nothing ---
    {
        const SDL_JoystickID vid3 = SDL_AttachVirtualJoystick(&desc);
        tick(20);
        check(vid3 != 0 && SDL_IsGamepad(vid3), "a third pad connects", "");
        SDL_DetachVirtualJoystick(vid3);
        tick(40);
        check(eden_hud_in_menu() == 0, "losing an idle pad does not pause", "");
    }

    // --- every menu, with the pad alone ---
    {
        const SDL_JoystickID vid4 = SDL_AttachVirtualJoystick(&desc);
        SDL_Joystick* vj4 = vid4 ? SDL_OpenJoystick(vid4) : nullptr;
        if (!vj4) { std::fprintf(stderr, "[eden-gamepad] fourth virtual pad failed: %s\n", SDL_GetError()); return 1; }
        tick(20);
        pad_menu_checks(vj4);
        SDL_CloseJoystick(vj4);
        SDL_DetachVirtualJoystick(vid4);
        tick(5);
        pad_picture_checks(desc);
        tick(5);
    }

    std::printf("[eden-gamepad] %s (%d failure(s))\n",
                g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

}  // namespace g_input
}  // namespace harness
