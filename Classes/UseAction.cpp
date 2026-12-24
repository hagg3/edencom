// UseAction.cpp - see UseAction.h.
#include "UseAction.h"
#include "ActiveInput.h"
#include "Camera.h"
#include "CmdScript.h"
#include "FileManager.h"
#include "Hud.h"
#include "Input.h"
#include "MpWorld.h"
#include "Player.h"
#include "Renderer.h"
#include "SmallPick.h"
#include "Terrain.h"
#include "ToolWheel.h"
#include "Util.h"
#include "World.h"
#include "WorldTrailer.h"
#include "glu.h"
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
    if (s_target.kind != DOOR) return "Use";
    return World::getWorld->terrain->doorIsOpen(s_target.x, s_target.z, s_target.y) ? "Close" : "Open";
}
void hold() { s_hold = true; }
bool held() { return s_hold; }

static bool canUse() {
    const World* w = World::getWorld;
    if (!w || w->game_mode != GAME_MODE_PLAY || !w->terrain || !w->terrain->loaded || !w->hud || !w->player) return false;
    const Hud* h = w->hud;
    return !MpWorld::active() && !w->player->dead && !h->inmenu && h->mode != MODE_CAMERA && !ToolWheel::isOpen() &&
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
    if (p.x == -1 || fwc_result != -1) return t;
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
    GLdouble mv[16], proj[16];
    int vp[4];
    R::mv().loadIdentity();   // the pick's own matrices (findWorldCoords)
    w->cam->render2();
    R::pickViewport(vp);
    for (int i = 0; i < 16; i++) { mv[i] = R::mv().top().m[i]; proj[i] = R::proj().top().m[i]; }

    Target best, kept;
    float bestD = 0, keptD = 0;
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
        GLdouble wx, wy, wz;
        if (!gluProject(x + 0.5, y + size[1] * 0.5, z + 0.5, mv, proj, vp, &wx, &wy, &wz) || wz <= 0 || wz >= 1) return;
        const float sx = (float)((wx - vp[0]) / vp[2]) * SCREEN_WIDTH, sy = (float)((wy - vp[1]) / vp[3]) * SCREEN_HEIGHT;
        if (sx < 0 || sy < 0 || sx >= SCREEN_WIDTH || sy >= SCREEN_HEIGHT) return;
        const Point3D hit = findWorldCoords((int)sy, (int)sx, FC_DESTROY, (int)REACH + 2);   // nothing in the way
        if (fwc_result != -1 || hit.x != x || hit.z != z || hit.y < y || hit.y >= y + size[1]) return;
        Target t;
        t.kind = kind; t.x = x; t.z = z; t.y = y; t.sx = sx; t.sy = sy;
        const float d = hypotf(sx - SCREEN_WIDTH / 2, sy - SCREEN_HEIGHT / 2);
        if (same) { kept = t; keptD = d; }
        if (!best.kind || d < bestD) { best = t; bestD = d; }
    };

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
    if (t.kind == COMMAND) CmdScript::press(TrailerPos::fromTerrainArgs(t.x, t.z, t.y));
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
