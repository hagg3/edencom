// UseAction.cpp - see UseAction.h.
#include "UseAction.h"
#include "ActiveInput.h"
#include "Camera.h"
#include "CmdScript.h"
#include "FileManager.h"
#include "Hud.h"
#include "Input.h"
#include "ModScript.h"
#include "Model.h"
#include "MpWorld.h"
#include "Player.h"
#include "SmallPick.h"
#include "Terrain.h"
#include "ToolWheel.h"
#include "Util.h"
#include "World.h"
#include "WorldTrailer.h"
#include <cmath>

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
extern int fwc_result;      // Util.cpp: the creature the last pick hit, or -1
extern Vector fpoint;       // Util.cpp: a point of the last pick's ray, where it hit
extern "C" int eden_ui_wants_cursor(void);   // Input.cpp

namespace UseAction {

static Target s_target;
static bool s_press = false, s_hold = false;

const Target& target() { return s_target; }
const char* verb() {
    if (s_target.kind == CREATURE) {
        const char* v = CreatureUseVerb(s_target.slot);
        return v ? v : "Use";
    }
    if (s_target.kind != DOOR) return "Use";
    return World::getWorld->terrain->doorIsOpen(s_target.x, s_target.z, s_target.y) ? "Close" : "Open";
}
void hold() { s_hold = true; }
bool held() { return s_hold; }

static bool canUse() {
    const World* w = World::getWorld;
    if (!w || w->game_mode != GAME_MODE_PLAY || !w->terrain || !w->terrain->loaded || !w->hud || !w->player) return false;
    const Hud* h = w->hud;
    return !MpWorld::active() && !w->player->dead && !h->inmenu && h->mode != MODE_CAMERA && h->mode != MODE_SELECT && !ToolWheel::isOpen() &&
           !eden_ui_wants_cursor();   // the pickers, dialogs, the Console and mod menus
}

void press() { s_press = canUse(); }

static int kindAt(int x, int z, int y) {
    World* w = World::getWorld;
    const int type = w->terrain->getLand(x, z, y);
    if (type <= TYPE_NONE) return NONE;
    const WorldTrailer* t = w->fm->trailer();
    if (t->cmdCount() && t->findCmd(TrailerPos::fromTerrainArgs(x, z, y)) >= 0) return COMMAND;
    if (blockinfo[type] & IS_DOOR) return DOOR;
    return (blockinfo[type] & IS_USABLE) ? BLOCK : NONE;
}

// What a build tap at the screen's centre would pick, if that is within reach. In third person the ray starts level
// with the player, so the reach is the player's there too.
static Target atCrosshair() {
    Target t;
    const int cx = (int)(SCREEN_WIDTH / 2), cy = (int)(Input::getInput()->scr_height - SCREEN_HEIGHT / 2);
    const Point3D p = findWorldCoords(cy, cx, FC_DESTROY, (int)REACH + 1);
    if (p.x == -1) return t;
    const int creature = fwc_result;
    if (creature != -1) {   // only one a script made usable; any other just stands in the way
        const Camera* eye = World::getWorld->cam;
        const float d2 = (fpoint.x - eye->px) * (fpoint.x - eye->px) + (fpoint.y - eye->py) * (fpoint.y - eye->py) +
                         (fpoint.z - eye->pz) * (fpoint.z - eye->pz);
        if (d2 <= REACH * REACH && CreatureUseVerb(creature)) {
            t.kind = CREATURE;
            t.slot = creature;
            t.gen = CreatureGen(creature);
        }
        return t;
    }
    const Camera* c = World::getWorld->cam;
    const float o[3] = {c->px, c->py, c->pz};
    float d[3] = {fpoint.x - o[0], fpoint.y - o[1], fpoint.z - o[2]};
    const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len > 0) {   // the pick marches in 1/8 steps: measure to the face itself
        for (float& a : d) a /= len;
        const float lo[3] = {(float)p.x, (float)p.y, (float)p.z}, hi[3] = {p.x + 1.0f, p.y + 1.0f, p.z + 1.0f};
        float far;
        int face;
        if (sp_rayBox(o, d, lo, hi, &far, &face) && far > REACH) return t;
    }
    t.kind = kindAt(p.x, p.z, p.y);
    t.x = p.x; t.z = p.z; t.y = p.y;
    if (t.kind == DOOR && World::getWorld->terrain->getLand(p.x, p.z, p.y) == TYPE_DOOR_TOP) t.y--;
    return t;
}

// Touch: of everything in reach whose centre can be seen, the one nearest the middle of the screen. The one already
// chosen stays until another is clearly closer, or for as long as a finger is on its button.
static Target nearestCentre(const Target& was, bool locked) {
    World* w = World::getWorld;
    const Camera* c = w->cam;
    const float eye[3] = {c->px, c->py, c->pz};
    const WorldToScreen screen;

    Target best, kept;
    float bestD = 0, keptD = 0;
    const auto offer = [&](const Target& t, bool same) {   // one that passed the checks: nearest the screen's middle wins
        const float d = hypotf(t.sx - SCREEN_WIDTH / 2, t.sy - SCREEN_HEIGHT / 2);
        if (same) { kept = t; keptD = d; }
        if (!best.kind || d < bestD) { best = t; bestD = d; }
    };
    const auto consider = [&](int kind, int x, int z, int y) {
        const bool same = was.kind == kind && was.x == x && was.z == z && was.y == y;
        if (locked && !same) return;
        const int cell[3] = {x, y, z}, size[3] = {1, kind == DOOR ? 2 : 1, 1};
        float d2 = 0;
        for (int a = 0; a < 3; a++) {
            const float out = fmaxf(fmaxf(cell[a] - eye[a], eye[a] - (cell[a] + size[a])), 0);
            d2 += out * out;
        }
        if (d2 > REACH * REACH) return;
        float sx, sy;
        if (!screen.at(x + 0.5, y + size[1] * 0.5, z + 0.5, &sx, &sy)) return;
        if (sx < 0 || sy < 0 || sx >= SCREEN_WIDTH || sy >= SCREEN_HEIGHT) return;
        const Point3D hit = findWorldCoords((int)sy, (int)sx, FC_DESTROY, (int)REACH + 2);   // nothing in the way
        if (fwc_result != -1 || hit.x != x || hit.z != z || hit.y < y || hit.y >= y + size[1]) return;
        Target t;
        t.kind = kind; t.x = x; t.z = z; t.y = y; t.sx = sx; t.sy = sy;
        offer(t, same);
    };

    for (int s = 0, n = CreatureSlots(); s < n; ++s) {   // the creatures a script made usable
        if (!CreatureUseVerb(s)) continue;
        const uint32_t gen = CreatureGen(s);
        const bool same = was.kind == CREATURE && was.slot == s && was.gen == gen;
        Vector lo, hi;
        if ((locked && !same) || !CreatureBounds(s, &lo, &hi)) continue;
        const float ox = fmaxf(fmaxf(lo.x - eye[0], eye[0] - hi.x), 0), oy = fmaxf(fmaxf(lo.y - eye[1], eye[1] - hi.y), 0),
                    oz = fmaxf(fmaxf(lo.z - eye[2], eye[2] - hi.z), 0);
        if (ox * ox + oy * oy + oz * oz > REACH * REACH) continue;
        Target t;
        if (!screen.at((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f, &t.sx, &t.sy)) continue;
        if (t.sx < 0 || t.sy < 0 || t.sx >= SCREEN_WIDTH || t.sy >= SCREEN_HEIGHT) continue;
        findWorldCoords((int)t.sy, (int)t.sx, FC_DESTROY, (int)REACH + 2);
        if (fwc_result != s) continue;   // something in the way
        t.kind = CREATURE; t.slot = s; t.gen = gen;
        offer(t, same);
    }

    const WorldTrailer* t = w->fm->trailer();
    for (size_t i = 0; i < t->cmdCount(); i++) {
        int x, y, z;
        t->cmd(i).pos().toEngine(&x, &y, &z);
        if (fabsf(x - eye[0]) > REACH + 1 || fabsf(y - eye[1]) > REACH + 1 || fabsf(z - eye[2]) > REACH + 1) continue;
        if (kindAt(x, z, y) == COMMAND) consider(COMMAND, x, z, y);
    }
    int lo[3], hi[3];
    for (int a = 0; a < 3; a++) { lo[a] = (int)floorf(eye[a] - REACH); hi[a] = (int)floorf(eye[a] + REACH); }
    for (int x = lo[0]; x <= hi[0]; x++)
        for (int z = lo[2]; z <= hi[2]; z++)
            for (int y = lo[1] - 1; y <= hi[1]; y++) {   // -1: a door's bottom half, when only its top is in reach
                const int type = w->terrain->getLand(x, z, y);
                if (type > 0 && type != TYPE_DOOR_TOP && (blockinfo[type] & IS_DOOR) && kindAt(x, z, y) == DOOR) consider(DOOR, x, z, y);
                if (type > STOCK_BLOCK_MAX && (blockinfo[type] & IS_USABLE) && kindAt(x, z, y) == BLOCK) consider(BLOCK, x, z, y);
            }
    return kept.kind && bestD > keptD * 0.7f ? kept : best;
}

static void use(const Target& t) {
    if (t.kind == CREATURE) ModScript::noteInteract(t.slot, t.gen);
    else if (t.kind == COMMAND) CmdScript::press(TrailerPos::fromTerrainArgs(t.x, t.z, t.y));
    else if (t.kind == BLOCK) MpWorld::intentUse(t.x, t.z, t.y);
    else if (t.kind == DOOR) World::getWorld->terrain->toggleDoor(t.x, t.z, t.y);
}

void update() {
    s_target = !canUse() ? Target() : eden_touch_controls_shown() ? nearestCentre(s_target, s_hold) : atCrosshair();
    if (s_press) use(s_target);
    if (World::getWorld->hud) World::getWorld->hud->placeUseButton();
    s_press = s_hold = false;
}

}
