// --move-dump[=FILE] (port/docs/harness-modes.md). Headless, a new world in --docs.
//
// A movement oracle for refactors of Player and Model: position, velocity and state of the player and of one creature of
// each type, every tick, over a set of courses ("legs"). Two runs of one binary write the same bytes, so a pure move of
// code is checked by comparing the file from before with the file from after. Numbers are printed so that they read back
// exactly; compare files from one machine only (libm differs).
//
// Each leg builds its course on one platform high over the map's centre, walks the player through a script, then sends the
// seven creatures over the same course: launched along it, then hit, so some rage and some run. What keeps it repeatable:
// a fixed step, the RNG seeded per leg, Player::setSpeed called directly (the keyboard path scales by measured frame time).
// The run fails if a leg stops reaching what it is there for (an ice slide, a portal, ...): a course nobody walks pins nothing.
//
// --move-mutate=friction changes the player's ground friction; the dump must then differ (the gate "move dump").
#include "harness.h"
#include "../../../Classes/Globals.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/Model.h"
#include "../../../Classes/Player.h"
#include "../../../Classes/Terrain.h"
#include <cmath>

extern double PLAYER_GROUND_FRICTION;   // Player.cpp
extern float yawanimation, player_eye_offset;
extern bool CROUCH_PAD, FLY_UP, FLY_DOWN;

using namespace harness;

namespace harness {
namespace g_move {
namespace {

constexpr int NX = 24, NZ = 7;                  // the platform's floor, inside its walls
constexpr int X0 = 65536 + 4, Z0 = 65536 + 4;   // its corner, by the map's centre
int Y = 0;                                      // the first voxel above the floor
FILE* g_out = nullptr;
const char* g_leg = "";
int g_tickNo = 0;
int g_slots[NUM_CREATURES];
bool g_creatures = false;   // this tick dumps creatures too
std::set<std::string> g_seen;
bool g_expectBounce = false;

Player* P() { return World::getWorld->player; }
Terrain* T() { return World::getWorld->terrain; }

// (x, z, y) from the platform's corner; y 0 is the first voxel above the floor. Liquids go in as still blocks: a source
// would flow, which is Liquids' business and not movement's.
void put(int x, int z, int y, int type, int paint = 0) {
    const int wx = X0 + x, wz = Z0 + z, wy = Y + y;
    if (T()->getLand(wx, wz, wy) == type && T()->getColor(wx, wz, wy) == paint) return;
    if (type > 0 && blockinfo[type] & IS_LIQUID) T()->updateChunks(wx, wz, wy, type);
    else T()->setCellState(wx, wz, wy, type, paint);
}
void box(int x0, int x1, int z0, int z1, int y0, int y1, int type) {
    for (int x = x0; x <= x1; ++x)
        for (int z = z0; z <= z1; ++z)
            for (int y = y0; y <= y1; ++y) put(x, z, y, type);
}
void small(int x, int z, int y, int m, int cx, int cz, int cy) {
    std::string why;
    if (!T()->setCell(X0 + x, Z0 + z, Y + y, m, cx, cz, cy, TYPE_STONE, 0, &why)) check(false, "a small block can be placed", why.c_str());
}
void pair(int x, int z, int bottom, int top, int paint = 0) {   // a door or a portal
    put(x, z, 1, TYPE_NONE);
    put(x, z, 0, TYPE_NONE);
    put(x, z, 0, bottom, paint);
    put(x, z, 1, top, paint);
}
void platform() {
    for (int x = -1; x <= NX; ++x)
        for (int z = -1; z <= NZ; ++z)
            for (int y = 6; y >= -4; --y) {
                const bool wall = x < 0 || x == NX || z < 0 || z == NZ;
                put(x, z, y, y < 0 || (wall && y < 5) ? TYPE_STONE : TYPE_NONE);
            }
}

void line_player() {
    const Player* p = P();
    const Hud* h = World::getWorld->hud;
    bool ground, ramp;
    player_ground_state(&ground, &ramp);
    std::fprintf(g_out, "%s %d P pos %.9g %.9g %.9g vel %.9g %.9g %.9g acc %.9g %.9g %.9g look %.9g %.9g box %.9g eye %.9g turn %.9g life %.9g flash %.9g "
                 "ground %d ramp %d ice %d liquid %d under %d climb %d jump %d portal %d dead %d fly %d cubes %d\n",
                 g_leg, g_tickNo, p->pos.x - X0, p->pos.y - Y, p->pos.z - Z0, p->vel.x, p->vel.y, p->vel.z, p->accel.x, p->accel.y, p->accel.z,
                 p->yaw, p->pitch, p->boxheight, player_eye_offset, yawanimation, p->life, p->flash, ground, ramp, p->onIce, p->inLiquid,
                 (int)h->underLiquid, p->climbing, p->jumping, p->inPortal, p->dead, fly_get_state(), h->goldencubes);
    const auto saw = [](bool b, const char* what) { if (b) g_seen.insert(std::string("player ") + what); };
    const bool flying = fly_get_state() != 0;
    saw(ground, "ground"); saw(ramp, "ramp"); saw(p->onIce, "ice"); saw(p->inLiquid, "water"); saw(h->underLiquid, "under water");
    saw(p->climbing, "climb"); saw(p->jumping, "jump"); saw(p->inPortal, "portal"); saw(p->crouching, "crouch");
    saw(player_eye_offset < 0, "step"); saw(yawanimation != 0, "ice turn"); saw(p->life < 1, "hurt");
    saw(g_expectBounce && !flying && p->vel.y > 7.5f, "bounce");   // over a jump's 6.7
    saw(fly_get_state() == 1, "fly"); saw(fly_get_state() == 2, "noclip"); saw(h->goldencubes > 0, "golden cube");
}
void line_creature(int type) {
    CreatureMotion m;
    if (!CreatureMotionRead(g_slots[type], &m)) return;
    std::fprintf(g_out, "%s %d C%d pos %.9g %.9g %.9g vel %.9g %.9g %.9g turn %.9g %.9g state %d frame %.9g timer %.9g run %.9g rage %.9g blink %.9g "
                 "life %.9g flash %.9g knock %.9g alive %d update %d view %d ground %d ice %d liquid %d fire %d hit %d greeted %d goto %d\n",
                 g_leg, g_tickNo, type, m.pos.x - X0, m.pos.y - Y, m.pos.z - Z0, m.vel.x, m.vel.y, m.vel.z, m.angle, m.targetangle, m.state, m.frame,
                 m.timer, m.runaway, m.ragetimer, m.blinktimer, m.life, m.flash, m.knock, m.alive, m.update, m.insideView, m.onground, m.onIce,
                 m.inLiquid, m.onfire, m.justhit, m.greeted, m.gotoDest);
    if (!m.alive) { g_seen.insert("creature died"); return; }
    const std::string who = std::string(kCreatureDefs[type].name) + " ";
    const auto saw = [&](bool b, const char* what) { if (b) { g_seen.insert(who + what); g_seen.insert(std::string("creature ") + what); } };
    saw(m.onground, "ground"); saw(m.onIce, "ice"); saw(m.inLiquid, "water"); saw(m.insideView, "in view"); saw(m.knock > 0, "launch");
    saw(m.ragetimer > 0, "rage"); saw(m.runaway > 0, "run away"); saw(m.onfire, "fire"); saw(m.greeted, "greet"); saw(m.gotoDest, "go to water");
    saw(m.walking, "walk"); saw(m.leaping, "leap");
}
void step(int n) {
    for (int i = 0; i < n; ++i) {
        World::getWorld->hud->use_joystick = false;   // an idle stick would zero the walk each frame
        tick(1);
        line_player();
        if (g_creatures) for (int t = 0; t < NUM_CREATURES; ++t) line_creature(t);
        ++g_tickNo;
    }
}
void stand(float x, float z, float yaw = 0, float feet = 0.05f) {
    Player* p = P();
    p->pos = MakeVector(X0 + x, Y + feet + p->boxheight / 2, Z0 + z);
    p->lpos = p->pos;
    p->vel = MakeVector(0, 0, 0);
    p->yaw = yaw; p->pitch = 0; p->life = 1;
    yawanimation = 0;
}
// n ticks of walking: forward and sideways (-1..1), at `pace` times the walking speed.
void walk(int n, float fwd, float side = 0, float pace = 1) {
    P()->setSpeed(MakeVector(side * pace, fwd * pace, 0), fwd || side ? pace : 0);
    step(n);
    P()->setSpeed(MakeVector(0, 0, 0), 0);
}
void jump(bool down) { if (down) eden_tap_hud_button_begin(8); else eden_tap_hud_button_end(8); }
void hop(int n, float fwd, float side = 0) { jump(true); walk(4, fwd, side); jump(false); walk(n, fwd, side); }

void begin(const char* leg) {
    g_leg = leg;
    g_tickNo = 0;
    g_creatures = false;
    for (int i = 0; i < CreatureSlots(); ++i) RemoveCreature(i);
    fly_set_state(0);
    stand(2.5f, 3.5f);
    eden_rng_seed(1);
}

// ---- the courses ------------------------------------------------------------------------------------------------
void none() {}
void ramps(int first) {   // up and down along x, then along z; the first of four rises toward +z, the fourth toward +x
    box(6, 6, 0, 6, 0, 0, first + 3);
    box(7, 9, 0, 6, 0, 0, TYPE_STONE);
    box(10, 10, 0, 6, 0, 0, first + 1);
    box(14, 17, 2, 2, 0, 0, first);
    box(14, 17, 3, 3, 0, 0, TYPE_STONE);
    box(14, 17, 4, 4, 0, 0, first + 2);
}
void stone_ramps() { ramps(TYPE_STONE_RAMP1); }
void ice_ramps() { box(4, 20, 0, 6, -1, -1, TYPE_ICE); ramps(TYPE_ICE_RAMP1); }
void sides(int first) { for (int i = 0; i < 4; ++i) put(5 + 4 * i, 3, 0, first + i); }
void stone_sides() { sides(TYPE_STONE_SIDE1); }
void ice_sides() { box(3, 20, 0, 6, -1, -1, TYPE_ICE); sides(TYPE_ICE_SIDE1); }
void water() {
    box(6, 13, 0, 6, -3, -1, TYPE_WATER);
    for (int i = 0; i < 4; ++i) box(16 + i, 16 + i, 0, 6, 0, 0, i ? TYPE_WATER3 + i - 1 : TYPE_WATER);   // a stream toward +x
}
void lava() { box(8, 10, 0, 6, -1, -1, TYPE_LAVA); }
void ladders() {
    box(9, 11, 0, 6, 0, 3, TYPE_STONE);
    box(8, 8, 0, 6, 0, 3, TYPE_LADDER);
    box(12, 12, 0, 6, 0, 3, TYPE_VINE);
}
void trampolines() { box(7, 14, 0, 6, -1, -1, TYPE_TRAMPOLINE); }
void doors() {
    for (int i = 0; i < 4; ++i) {
        box(5 + 4 * i, 5 + 4 * i, 0, 6, 0, 2, TYPE_STONE);
        pair(5 + 4 * i, 3, TYPE_DOOR1 + i, TYPE_DOOR_TOP);
    }
}
void small_blocks() {
    for (int z = 0; z < NZ; ++z)
        for (int a = 0; a < 2; ++a) {
            for (int b = 0; b < 2; ++b) { small(6, z, 0, 2, a, b, 0); small(8, z, 0, 2, a, b, 0); small(16, z, 1, 2, a, b, 1); }
            small(8, z, 0, 2, 1, a, 1);   // 6: a slab; 8: a stair; 16: a ceiling 1.5 up
        }
    for (int c = 0; c < 4; ++c)
        for (int cz = 0; cz < 4; ++cz)
            for (int cy = 0; cy <= c; ++cy) small(12, 3, 0, 4, c, cz, cy);   // quarter steps
    small(14, 2, 0, 4, 0, 0, 0);
    small(14, 4, 0, 4, 2, 2, 3);   // a cell in the air
}
void portals(int exit) {
    pair(8, 3, TYPE_PORTAL4, TYPE_PORTAL_TOP, 5);
    pair(17, 3, TYPE_PORTAL1 + exit, TYPE_PORTAL_TOP, 5);
}
void portal_course() { portals(3); }
void low_ceiling() { box(6, 12, 0, 6, 1, 1, TYPE_STONE); }
void pickups() { put(6, 3, 0, TYPE_FLOWER); put(9, 3, 0, TYPE_GOLDEN_CUBE); put(9, 3, 1, TYPE_NONE); }

// ---- the player's scripts ---------------------------------------------------------------------------------------
void on_flat() {
    step(10);
    walk(40, 1); step(15);
    walk(30, -1); walk(30, 0, 1); walk(30, 0, -1); walk(25, 1, 0, 1.3f); walk(15, .4f, .2f, .5f);
    for (float yaw : {0.f, 45.f, 135.f, 200.f, 290.f}) {   // air control is not the same in every direction
        stand(11.5f, 3.5f, yaw);
        walk(8, 1); hop(25, 1); hop(25, 1, 1); hop(30, -.5f, -1);
    }
    put(8, 3, 0, TYPE_STONE); put(9, 3, 0, TYPE_STONE); put(9, 3, 1, TYPE_STONE);   // autojump, twice
    stand(4.5f, 3.5f); walk(90, 1);
    P()->autojump_option = false;
    stand(4.5f, 3.5f); walk(50, 1); walk(50, 1, .4f);   // stopped by it, then along it
    P()->autojump_option = true;
    stand(21.5f, 5.5f, 30); walk(60, 1);                // into a corner
}
void on_ramps() {
    walk(130, 1); walk(90, -1);
    stand(4.5f, 3.5f, 20); walk(50, 1, 0, 1.3f); hop(40, 1);
    stand(6.5f, 3.5f, 0, .6f); step(40);        // left standing on a slope
    stand(15.5f, .6f, 90); walk(80, 1); walk(80, -1);
    stand(12.5f, 2.5f); walk(60, 1); stand(19.5f, 4.5f, 180); walk(60, 1);   // a ramp's side
}
void on_sides() {
    for (int i = 0; i < 4; ++i)
        for (float yaw : {0.f, 90.f, 180.f, 270.f}) {
            const float r = yaw * (float)M_PI / 180;
            stand(5.5f + 4 * i - 1.6f * std::cos(r), 3.5f - 1.6f * std::sin(r), yaw);
            P()->vel = MakeVector(4 * std::cos(r), 0, 4 * std::sin(r));
            walk(35, 1);
        }
}
void on_ice() { step(5); walk(60, 1); step(40); walk(40, -1, 1); on_ramps(); }
void in_water() {
    walk(70, 1);
    P()->pitch = -40; walk(50, 1); P()->pitch = 50; walk(50, 1);
    P()->pitch = 0; hop(40, 1); step(60); walk(90, 1);
    stand(9.5f, 3.5f, 0, 5); step(60);          // dropped in
    stand(16.5f, 3.5f, 0, .1f); step(90);       // carried by the stream
    stand(18.5f, 3.5f, 180); walk(50, 1);       // against it
}
void on_lava() {
    walk(70, 1);
    stand(9.5f, 3.5f, 0, 3); step(50);
    stand(12.5f, 3.5f, 180); hop(50, 1);
}
void on_ladders() {
    walk(120, 1); step(10); walk(20, -1); step(10); walk(150, 1);
    stand(14.5f, 3.5f, 180); walk(70, 1); step(20); walk(30, -1); hop(40, -1);
    stand(7.4f, 3.5f, 0, 3); step(60);          // slides down past it
}
void on_trampolines() {
    g_expectBounce = true;
    stand(9.5f, 3.5f, 0, 4.5f); step(150);
    stand(4.5f, 3.5f); walk(60, 1); hop(60, 1); walk(60, -1);
    g_expectBounce = false;
}
void at_doors() {
    for (int open = 0; open < 2; ++open)
        for (int i = 0; i < 4; ++i) {
            const int x = 5 + 4 * i;
            stand(x - 1.4f, 3.5f);
            if (open) T()->toggleDoor(X0 + x, Z0 + 3, Y);
            walk(35, 1);
            stand(x + 2.4f, 3.3f, 180); walk(35, 1);
        }
}
void on_small_blocks() {
    walk(170, 1); walk(150, -1);
    stand(10.5f, 3.4f, 5); walk(40, 1); hop(40, 1);
    stand(12.5f, 1.5f, 90); walk(50, 1);        // the steps from the side
    stand(13.2f, 4.6f); walk(50, 1);
    stand(6.5f, 3.5f, 0, 2); step(40);          // dropped on the slab
}
void in_portals() {
    for (int exit = 0; exit < 4; ++exit) {
        platform();
        portals(exit);
        stand(4.5f, 3.5f);
        step(20);                               // a portal is known once its chunk has meshed
        walk(70, 1); walk(40, -1);
    }
    stand(11.5f, 3.5f, 180); walk(60, 1);       // from behind
}
void crouching() {
    walk(50, 1);                                // too low to walk under
    CROUCH_PAD = true;  walk(60, 1);
    CROUCH_PAD = false; walk(40, 1);            // cannot stand up in there
    CROUCH_PAD = true;  walk(90, 1); hop(30, 1);
    CROUCH_PAD = false; step(40);
}
void on_pickups() { walk(130, 1); }
void in_fly() {
    fly_set_state(1);
    stand(2.5f, 3.5f, 0, 1);
    walk(25, 1); step(20); walk(20, 0, 1); walk(40, -1, .3f);
    FLY_UP = true;  step(20); FLY_UP = false; step(5);
    FLY_DOWN = true; step(60); FLY_DOWN = false;
    stand(2.5f, 3.5f, 180, 7); walk(70, 1, 0, 1.3f); step(60);   // out over the map, over the 0.1-block sub-step split
    stand(12.5f, 3.5f, 0, 3); fly_set_state(0); step(40);        // switched off in the air
}
void in_noclip() {
    fly_set_state(2);
    stand(12.5f, 3.5f, 0, 1);
    walk(30, 1); step(20); walk(30, -1, .5f, 1.3f); P()->pitch = 45; walk(15, 1); P()->pitch = -80; walk(20, 1);
    FLY_UP = true; walk(15, 1); FLY_UP = false; step(20);
    stand(12.5f, 3.5f, 0, -3);
    fly_set_state(0);                                             // inside the floor
    step(30);
}

// ---- the creatures on the same course ----------------------------------------------------------------------------
void creatures(bool meet, bool burn, bool openDoors) {
    stand(21.5f, 3.5f, 180);
    P()->pitch = -10;
    for (int t = 0; t < NUM_CREATURES; ++t) {
        g_slots[t] = -1;
        if (SpawnCreatureAt(t, MakeVector(X0 + 2.f + (t & 1), Y + 1.2f, Z0 + 1.f + t * .8f))) CreatureSpawns(&g_slots[t]);
        else check(false, "a creature spawns", kCreatureDefs[t].name);
    }
    g_creatures = true;
    step(20);
    const auto at = [](int t) { Vector p = MakeVector(0, 0, 0); CreatureRead(g_slots[t], nullptr, &p); return p; };
    for (int i = 0; i < 7; ++i) {   // launched along the course: the physics alone
        for (int t = 0; t < NUM_CREATURES; ++t) CreatureSetVel(g_slots[t], MakeVector(5, i == 4 ? 5 : 0, (t - 3) * .3f));
        step(18);
        if (openDoors && i == 1) for (int d = 0; d < 4; ++d) T()->toggleDoor(X0 + 5 + 4 * d, Z0 + 3, Y);
    }
    if (meet) stand(std::fmin(at(M_GREEN).x - X0 + 2.5f, 22.f), at(M_GREEN).z - Z0, 180);   // near enough to be greeted
    step(90);                       // left to themselves
    P()->life = 1;
    for (int t = 0; t < NUM_CREATURES; ++t) { const Vector p = at(t); HitModel(g_slots[t], MakeVector(p.x + 1, p.y, p.z)); }
    step(60);
    if (burn) for (int t = 0; t < NUM_CREATURES; ++t) { Vector p; if (CreatureRead(g_slots[t], nullptr, &p)) BurnModel(g_slots[t]); }
    step(200);
    g_creatures = false;
}

struct Leg { const char* name; void (*build)(); void (*player)(); };
const Leg kLegs[] = {
    {"flat", none, on_flat}, {"ramps", stone_ramps, on_ramps}, {"sides", stone_sides, on_sides}, {"ice", ice_ramps, on_ice},
    {"ice-sides", ice_sides, on_sides}, {"water", water, in_water}, {"lava", lava, on_lava}, {"ladders", ladders, on_ladders},
    {"trampolines", trampolines, on_trampolines}, {"doors", doors, at_doors}, {"small", small_blocks, on_small_blocks},
    {"portals", portal_course, in_portals}, {"crouch", low_ceiling, crouching}, {"pickups", pickups, on_pickups},
    {"fly", none, in_fly}, {"noclip", none, in_noclip},
};

}  // namespace

int run_move_dump() {
    g_selftestTag = "eden-move";
    if (!mutation_known("eden-move", "--move-mutate", g_opt.moveMutate, {"friction"})) return 2;
    if (g_opt.moveMutate == "friction") PLAYER_GROUND_FRICTION = .91;
    g_ignoreUserInput = true;
    g_opt.noYield = true;   // nothing here waits on the clock
    g_app->setFixedEtime(1.0f / 60.0f);
    CREATURES_ON = true;   // before the load: it reads the models
    eden_rng_seed(1);
    if (!open_world(g_opt.world.empty() ? "move-dump" : g_opt.world.c_str(), g_opt.height)) return 1;
    g_out = g_opt.moveDump.empty() ? stdout : std::fopen(g_opt.moveDump.c_str(), "wb");
    if (!g_out) { std::fprintf(stderr, "[eden-move] cannot write %s\n", g_opt.moveDump.c_str()); return 1; }

    Y = g_world_height - 14;
    Player* p = P();
    p->autojump_option = true;
    p->health_option = false;   // hurt, never dead
    World::getWorld->hud->mode = MODE_NONE;
    fly_set_state(2);           // stay up while the window streams in and the platform goes in
    eden_console_teleport(X0 + 2.5f, Y + 1.0f, Z0 + 3.5f);
    tick(200);
    platform();
    // A reused creature slot keeps its last in-water flag for a frame: give the slots the legs use one history.
    begin("prime");
    for (int t = 0; t < NUM_CREATURES; ++t) SpawnCreatureAt(t, MakeVector(X0 + 12.f, Y + 4.f, Z0 + 1.f + t * .8f));
    tick(10);

    for (const Leg& l : kLegs) {
        platform();
        l.build();
        begin(l.name);
        tick(20);   // the edits mesh; the player lands
        eden_rng_seed(1);
        l.player();
        if (l.player == in_fly || l.player == in_noclip) continue;
        const std::string name = std::string(l.name) + "-creatures";
        platform();
        l.build();
        begin(name.c_str());
        tick(20);
        eden_rng_seed(1);
        creatures(l.player == on_flat, l.build == water, l.build == doors);
    }
    fly_set_state(0);
    std::fflush(g_out);
    if (g_out != stdout) std::fclose(g_out);
    eden_rng_unpin();
    g_ignoreUserInput = false;

    std::string missing;
    const auto want = [&](const std::string& s) { if (!g_seen.count(s)) missing += " [" + s + "]"; };
    for (const char* s : {"ground", "ramp", "ice", "ice turn", "water", "under water", "climb", "jump", "portal", "crouch", "step", "hurt", "bounce",
                          "fly", "noclip", "golden cube"}) want(std::string("player ") + s);
    for (int t = 0; t < NUM_CREATURES; ++t)
        for (const char* s : {"ground", "ice", "water", "in view", "launch", "walk"}) want(std::string(kCreatureDefs[t].name) + " " + s);
    for (const char* s : {"rage", "run away", "fire", "greet", "go to water", "leap", "died"}) want(std::string("creature ") + s);
    check(missing.empty(), "the courses reach every kind of movement", missing.empty() ? "all seen" : ("missing:" + missing).c_str());
    return g_selftestFailures ? 1 : 0;
}

}  // namespace g_move
}  // namespace harness
