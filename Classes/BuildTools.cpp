// BuildTools.cpp - see BuildTools.h.
#include "BuildTools.h"
#include "ActiveInput.h"
#include "BuildGhost.h"
#include "Camera.h"
#include "FileManager.h"
#include "GLDialog.h"
#include "GLWidgets.h"
#include "GLWidgetsInternal.h"
#include "Hotbar.h"
#include "BlockRegistry.h"
#include "Hud.h"
#include "MpWorld.h"
#include "Player.h"
#include "PrefabMenu.h"
#include "RegionUndo.h"
#include "Renderer.h"
#include "Resources.h"
#include "SmallPick.h"
#include "Terrain.h"
#include "ToolWheel.h"
#include "UIIcons.h"
#include "World.h"
#include "eden_settings.h"
#include <algorithm>
#include <iterator>
#include <cmath>

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
extern int fwc_result;                       // Util.cpp: the creature the last pick hit, or -1
extern float eden_key_hints, eden_gamepad_hints;   // Settings.cpp
extern bool DEV_TOOLS_ALLOWED, FLY_ALLOWED, FLY_MODE, CROUCH_ENABLED;
extern CGRect padbounds;                     // Joystick.cpp
int yawQuadrant();                           // TerrainOps.cpp: the way a ramp built now would face
extern "C" int eden_ui_wants_cursor(void);   // Input.cpp

namespace BuildTools {

namespace {

const int REACH = 64;                 // a corner may be further off than a block to mine
const float REPEAT_AFTER = 0.4f, REPEAT_EVERY = 0.1f;

const int MAX_COPIES = 64, MAX_GAP = 32;

const int kSelectBar[] = {COPY, CUT, PASTE, STACK, FILL, REPLACE, REPAINT, CLEAR, PREFABS, DONE};
const int kNarrowBar[] = {COPY, STACK, FILL, CLEAR, MORE, DONE};   // where the whole of it doesn't fit
const int kMoreBar[] = {CUT, PASTE, REPLACE, REPAINT, PREFABS, MORE, DONE};
const int kPasteBar[] = {TURN, FLIP, AIR, AGAIN, UNLOCK, DONE};
const int kStackBar[] = {GAP_LESS, GAP_MORE, AIR, UNLOCK, DONE};
const int kReplaceBar[] = {THIS, WITH, DONE};
struct Bar { const int* tool; int n; };

bool g_on = false;
int  g_back = MODE_BUILD;             // the tool to go back to
int  g_corners = 0;
Region::Box g_box;
bool g_whole = false;
int  g_side = 0;
Region::Clip g_clip;                  // what was copied last; it outlives the world
enum Step { BOX, PASTING, STACKING, REPLACING };
int  g_step = BOX;                    // PASTING: g_clip at g_paste. STACKING: g_source in a row beside the box
bool g_locked = false;                // the paste's place or the stack's direction no longer follows the view
Region::Box g_paste;
bool g_air = true, g_again = true;    // paste the air too; stay in the step after Place
Region::Clip g_source;                // what Stack repeats: the box, as it was when the step began
int  g_copies = 1, g_gap = 0;
int  g_axis = 0;                      // the stack's way: an axis (x, y, z), and toward its high end or not
bool g_up = true;
struct Block { int type = 0, paint = 0; };   // type 0: not chosen
Block g_this, g_with;                 // Replace
int  g_pick = THIS;                   // the one a tap sets
bool g_more = false;                  // the narrow toolbar's second page
bool g_roomy = true;                  // the whole toolbar fits beside the gear: measured once a frame, it asks for every button's width
bool g_fits = true;
int  g_queued = -1;                   // a tool that edits, for update()
int  g_held[2] = {0, 0};              // OUT, IN: a bit per Source
float g_repeat = 0;
int  g_focus = 0;
int  g_touched = -1;
bool g_labelOk = false;               // the top of the box is in front of the camera, at:
float g_labelX = 0, g_labelY = 0;

Hud* hud() { return World::getWorld ? World::getWorld->hud : NULL; }
void say(const std::string& s) { hud()->sb->setStatus(s, 3); }
void click() { Resources::getResources->playSound(S_MENU_BUTTON_PRESS); }

std::string blocks(int n) { return n == 1 ? "1 block" : strf("%d blocks", n); }

bool selectFits();   // the whole toolbar, beside the gear
template <int N> Bar barOf(const int (&a)[N]) { return Bar{a, N}; }
Bar bar() {
    if (g_step == PASTING) return barOf(kPasteBar);
    if (g_step == STACKING) return barOf(kStackBar);
    if (g_step == REPLACING) return barOf(kReplaceBar);
    if (g_roomy) return barOf(kSelectBar);
    return g_more ? barOf(kMoreBar) : barOf(kNarrowBar);
}
int focusStops() { return bar().n + 2; }   // then Undo, Redo
int focusStop(int i) { const Bar b = bar(); return i < b.n ? b.tool[i] : i == b.n ? UNDO : REDO; }
bool shown(int a) {   // is it a button of this step?
    if (a == UNDO || a == REDO) return true;
    if (a == OUT || a == IN) return g_step != REPLACING;
    if (a == MOVE || a == HERE) return g_step == BOX;
    if (a == PLACE) return g_step != BOX;
    const Bar b = bar();
    return std::find(b.tool, b.tool + b.n, a) != b.tool + b.n;
}

Region::Box& current() { return g_step == PASTING ? g_paste : g_box; }
bool moving() { return g_step == PASTING || (g_step == BOX && g_whole); }   // Out and In shift the box instead of one side
int* start(int axis) { Region::Box& b = current(); return axis == 0 ? &b.x : axis == 1 ? &b.y : &b.z; }
int* length(int axis) { Region::Box& b = current(); return axis == 0 ? &b.nx : axis == 1 ? &b.ny : &b.nz; }
bool tooBig() { return (long long)g_box.nx * g_box.nz * g_box.ny > Region::maxCells(); }

struct View { float eye[3], dir[3]; int axis; };   // axis: the one looked along most
View view() {
    const Camera* c = World::getWorld->cam;
    Vector d;
    World::getWorld->cam->viewDir(&d);
    View v = {{c->px, c->py, c->pz}, {d.x, d.y, d.z}, 0};
    for (int a = 1; a < 3; a++) if (fabsf(v.dir[a]) > fabsf(v.dir[v.axis])) v.axis = a;
    return v;
}

// The side looked at: the one the view enters the box through or, from inside, leaves it by. Looking past the box, the
// one that faces the player.
int lookedAt() {
    const View v = view();
    if (moving()) return 2 * v.axis + (v.dir[v.axis] > 0);
    float lo[3], hi[3];
    bool inside = true;
    for (int a = 0; a < 3; a++) {
        lo[a] = (float)*start(a);
        hi[a] = lo[a] + *length(a);
        inside = inside && v.eye[a] > lo[a] && v.eye[a] < hi[a];
    }
    float t;
    int face = 0;
    if (inside) {
        float best = 1e30f;
        for (int a = 0; a < 3; a++) {
            if (fabsf(v.dir[a]) < 1e-6f) continue;
            const bool up = v.dir[a] > 0;
            const float out = ((up ? hi[a] : lo[a]) - v.eye[a]) / v.dir[a];
            if (out < best) { best = out; face = 2 * a + up; }
        }
        return face;
    }
    if (sp_rayBox(v.eye, v.dir, lo, hi, &t, &face)) return face;
    const int a = v.axis;
    return 2 * a + (v.dir[a] > 0 ? v.eye[a] >= lo[a] : v.eye[a] > hi[a]);
}

void nudge(int by) {   // 1 = out, -1 = in
    if (g_step == STACKING) { g_copies = std::max(1, std::min(g_copies + by, MAX_COPIES)); return; }
    const int a = g_side / 2;
    const bool high = g_side & 1;
    int lo = *start(a), n = *length(a);
    if (moving()) lo += high ? by : -by;
    else {
        n += by;
        if (!high) lo -= by;
    }
    if (n < 1 || lo < 0 || (a == 1 && lo + n > T_HEIGHT)) return;
    *start(a) = lo;
    *length(a) = n;
}

void corner(int x, int z, int y) {
    click();
    if (g_corners != 1) {
        g_box = {x, z, y, 1, 1, 1};
        g_corners = 1;
        g_whole = false;
        return;
    }
    const int to[3] = {x, y, z};
    for (int a = 0; a < 3; a++) {
        const int from = *start(a);
        *start(a) = std::min(from, to[a]);
        *length(a) = abs(from - to[a]) + 1;
    }
    g_corners = 2;
    std::string why;
    if (!Region::fits(g_box, &why)) say(why);
}

// Every cell of the box made one block; 0 = air.
bool setAll(int type, int paint, Region::Result* r) {
    std::string why;
    Region::Clip k;
    if (!Region::fits(g_box, &why)) { say(why); return false; }   // before the clip: it may be far too big to make
    k.size(g_box.nx, g_box.nz, g_box.ny);
    if (type) {
        std::fill(k.types.begin(), k.types.end(), (uint8_t)type);
        std::fill(k.paints.begin(), k.paints.end(), (uint8_t)paint);
    }
    // EXACT: the ids are this world's own, a mod block's included. fits() above was the cap.
    if (!RegionUndo::edit(g_box.x, g_box.z, g_box.y, k, Region::EXACT, NULL, r, &why)) { say(why); return false; }
    return true;
}

void clear() {
    Region::Result r;
    if (setAll(TYPE_NONE, 0, &r)) say(r.cells ? "Cleared " + blocks(r.cells) : "Nothing to clear there");
}

bool isRampBase(int t) { return t >= TYPE_STONE_RAMP1 && t < TYPE_STONE_SIDE1 && !(t & 3); }
int colourInHand() { return g_back == MODE_PAINT ? hud()->paintColor : hud()->block_paintcolor; }

// The block in hand, for Fill and Replace. A ramp comes as the first of its four. False: said why, or a dialog is asking.
bool handBlock(Block* out) {
    Hud* h = hud();
    if (hud_picker_is_mod(h->blocktype) && !h->resolveModBlock()) return false;
    const int t = h->blocktype;
    const char* why = NULL;
    if (hud_picker_is_tool(t) || t <= 0 || (t == TYPE_CLOUD && h->holding_creature)) why = "Hold a block first";
    else if ((t >= TYPE_DOOR1 && t <= TYPE_DOOR_TOP) || (t >= TYPE_PORTAL1 && t <= TYPE_PORTAL_TOP))
        why = "Doors and portals are placed one at a time";
    else if (t == TYPE_GOLDEN_CUBE) why = "Golden cubes are placed one at a time";
    if (why) { say(why); return false; }
    *out = {t, colourInHand()};
    return true;
}
int facing(int type) { return isRampBase(type) ? type + yawQuadrant() : type; }   // as one built now would

void fill() {
    Block b;
    Region::Result r;
    if (!handBlock(&b) || !setAll(facing(b.type), b.paint, &r)) return;
    say(r.cells ? "Filled " + blocks(r.cells) : "It is all that already");
}

// Repaint and Replace: the box read as it is, changed, and the cells that differ written back.
template <class Change> void rewrite(const char* did, const char* none, Change change) {
    std::string why;
    Region::Clip k;
    std::vector<uint8_t> mask;
    Region::Result r;
    if (!Region::fits(g_box, &why) || !Region::read(g_box, &k, Region::EXACT, &why)) { say(why); return; }
    change(k, &mask);
    if (std::find(mask.begin(), mask.end(), 1) == mask.end()) { say(none); return; }
    if (!RegionUndo::edit(g_box.x, g_box.z, g_box.y, k, Region::EXACT, mask.data(), &r, &why)) { say(why); return; }
    say(did + (" " + blocks(r.cells)));
}

void repaint() {
    const int c = colourInHand();
    rewrite(c ? "Repainted" : "Took the paint off", "Nothing to repaint there",
            [c](Region::Clip& k, std::vector<uint8_t>* mask) { Region::repaint(k, c, mask); });
}

// ---- the paste step -------------------------------------------------------------------------------------------------

// The block looked at, by the line from the player's eye: its cell (x, y, z) and the side the line enters it by.
bool lookedAtBlock(const View& v, int cell[3], int* face) {
    float next[3], step[3];   // along the line: to the next cell, and from one to the next
    for (int a = 0; a < 3; a++) {
        cell[a] = (int)floorf(v.eye[a]);
        step[a] = fabsf(v.dir[a]) < 1e-6f ? 1e30f : 1 / fabsf(v.dir[a]);
        next[a] = step[a] == 1e30f ? 1e30f : (v.dir[a] > 0 ? cell[a] + 1 - v.eye[a] : v.eye[a] - cell[a]) * step[a];
    }
    for (;;) {
        const int a = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : next[1] < next[2] ? 1 : 2;
        if (next[a] > REACH) return false;
        next[a] += step[a];
        cell[a] += v.dir[a] > 0 ? 1 : -1;
        *face = 2 * a + (v.dir[a] < 0);
        if (cell[1] < 0) return false;
        if (cell[1] >= T_HEIGHT) continue;
        if (!isColumnResident(cell[0], cell[2])) return false;
        if (World::getWorld->terrain->getLand(cell[0], cell[2], cell[1]) != TYPE_NONE) return true;
    }
}

// The copy rests against the block looked at and reaches away from the player; with none in reach it hangs in front of them.
void follow() {
    const View v = view();
    const int n[3] = {g_clip.nx, g_clip.ny, g_clip.nz};
    const int ahead = fabsf(v.dir[0]) > fabsf(v.dir[2]) ? 0 : 2;
    int at[3], cell[3], face;
    if (lookedAtBlock(v, cell, &face)) {
        const int against = face / 2;
        cell[against] += face & 1 ? 1 : -1;
        for (int a = 0; a < 3; a++) at[a] = cell[a] - n[a] / 2;
        at[1] = cell[1];
        if (against == 1) at[ahead] = v.dir[ahead] > 0 ? cell[ahead] : cell[ahead] - n[ahead] + 1;
        at[against] = face & 1 ? cell[against] : cell[against] - n[against] + 1;
    } else {
        const float far = 6 + std::max(n[0], std::max(n[1], n[2])) * 0.5f;
        for (int a = 0; a < 3; a++) at[a] = (int)floorf(v.eye[a] + v.dir[a] * far - n[a] * 0.5f);
    }
    at[1] = std::max(0, std::min(at[1], T_HEIGHT - n[1]));
    g_paste = {std::max(at[0], 0), std::max(at[2], 0), at[1], n[0], n[2], n[1]};
}

void startStep(int step) {
    g_step = step;
    g_locked = false;
    g_focus = 0;
}
void startPaste() {
    startStep(PASTING);
    BuildGhost::set(g_clip);
}
void endStep() {
    if (g_step == BOX) return;
    startStep(BOX);
    g_source = Region::Clip();
    BuildGhost::drop();
}

// ---- Stack and Replace ----------------------------------------------------------------------------------------------

// All the copies and gaps, beside the box on the side the stack goes.
Region::Box stackSpan() {
    Region::Box b = g_box;
    int* at = g_axis == 0 ? &b.x : g_axis == 1 ? &b.y : &b.z;
    int* n = g_axis == 0 ? &b.nx : g_axis == 1 ? &b.ny : &b.nz;
    const int step = *n + g_gap;
    *at += g_up ? step : -g_copies * step;
    *n = g_copies * step - g_gap;
    return b;
}
void aimStack() {
    const View v = view();
    g_axis = v.axis;
    g_up = v.dir[v.axis] > 0;
}
bool readSource() {
    std::string why;
    if (!Region::read(g_box, &g_source, 0, &why)) { say(why); return false; }
    if (std::count(g_source.types.begin(), g_source.types.end(), TYPE_NONE) == (long)g_source.cells()) { say("Nothing to stack there"); return false; }
    return true;
}
void startStack() {
    if (!readSource()) return;
    startStep(STACKING);
    aimStack();
    BuildGhost::set(g_source);
}
void stack() {
    const Region::Box to = stackSpan();
    std::string why;
    Region::Clip k;
    std::vector<uint8_t> mask;
    Region::Result r;
    if (!Region::fits(to, &why) || !readSource()) { if (!why.empty()) say(why); return; }
    Region::repeat(g_source, g_axis, g_copies, g_gap, &k, &mask);
    if (!RegionUndo::edit(to.x, to.z, to.y, k, g_air ? 0 : Region::SKIP_AIR, mask.data(), &r, &why)) { say(why); return; }
    std::string did = r.cells ? "Stacked " + std::string(g_copies == 1 ? "1 copy" : strf("%d copies", g_copies)) : "It is all there already";
    if (k.signs || k.cmds) did += ", without signs and commands";
    say(did);
    endStep();
}

std::string nameOfBlock(const Block& b) {
    if (!b.type) return "?";
    const char* mod = b.type >= BlockRegistry::FIRST_LOCAL ? BlockRegistry::nameOf(b.type) : NULL;
    const int t = b.type >= TYPE_STONE_RAMP1 && b.type <= TYPE_ICE_SIDE4 ? b.type & ~3 : b.type;   // not which way it faces
    std::string n = Hotbar::label(mod ? HotbarSlot::modBlock(mod) : HotbarSlot::block(t));
    if (t != b.type || isRampBase(t)) if (n.size() > 2 && n.compare(n.size() - 2, 2, " 1") == 0) n.resize(n.size() - 2);
    if (b.paint) n += strf(" (colour %d)", b.paint);
    return n;
}
// The block of a cell, for This and With. False: said why.
bool pickBlock(int x, int z, int y) {
    Terrain* t = World::getWorld->terrain;
    const int type = t->getLand(x, z, y);
    if (type == TYPE_CUSTOM) { say("Tap a whole block, not small ones"); return false; }
    if (g_pick == WITH && ((type >= TYPE_DOOR1 && type <= TYPE_DOOR_TOP) || (type >= TYPE_PORTAL1 && type <= TYPE_PORTAL_TOP))) {
        say("Doors and portals are placed one at a time");
        return false;
    }
    (g_pick == THIS ? g_this : g_with) = {type, t->getColor(x, z, y)};
    return true;
}
void startReplace() {
    startStep(REPLACING);
    g_this = g_with = Block();
    handBlock(&g_with);
    g_pick = THIS;
    int cell[3], face;
    if (lookedAtBlock(view(), cell, &face) && World::getWorld->terrain->getLand(cell[0], cell[2], cell[1]) != TYPE_CUSTOM)
        pickBlock(cell[0], cell[2], cell[1]);
}
void replace() {
    if (!g_this.type || !g_with.type) { say(!g_this.type ? "Tap the block to replace" : "Choose With, then tap a block"); return; }
    const Block from = g_this, to = g_with;
    const int with = facing(to.type);
    rewrite("Replaced", "None of that block in the box", [&](Region::Clip& k, std::vector<uint8_t>* mask) {
        Region::replace(k, from.type, from.paint, with, to.paint, mask);
    });
    endStep();
}

void rotateOrFlip(bool turn) {
    if (turn) Region::turn(g_clip);
    else Region::flip(g_clip, fabsf(view().dir[0]) < fabsf(view().dir[2]));   // left and right, as the player sees it
    g_paste.x += (g_paste.nx - g_clip.nx) / 2;   // round its middle
    g_paste.z += (g_paste.nz - g_clip.nz) / 2;
    g_paste.nx = g_clip.nx;
    g_paste.nz = g_clip.nz;
    BuildGhost::set(g_clip);
}

void copy(bool cut) {
    std::string why;
    Region::Clip k;
    if (!Region::read(g_box, &k, 0, &why)) { say(why); return; }
    const int n = (int)(k.cells() - std::count(k.types.begin(), k.types.end(), TYPE_NONE));
    if (!n) { say(cut ? "Nothing to cut there" : "Nothing to copy there"); return; }
    if (cut) {
        Region::Clip air;
        air.size(k.nx, k.nz, k.ny);
        if (!RegionUndo::edit(g_box.x, g_box.z, g_box.y, air, 0, NULL, NULL, &why)) { say(why); return; }
    }
    std::string left;   // signs and command blocks stay behind
    if (k.signs) left = strf("%d sign%s", k.signs, k.signs == 1 ? "" : "s");
    if (k.cmds) left += strf("%s%d command%s", k.signs ? " and " : "", k.cmds, k.cmds == 1 ? "" : "s");
    if (!left.empty()) left = ", without " + left + (cut ? ". Undo brings them back" : "");
    g_clip = std::move(k);
    startPaste();
    say((cut ? "Cut " : "Copied ") + blocks(n) + left);
}

void place() {
    std::string why;
    Region::Result r;
    const std::vector<uint8_t> shape = Region::shapeMask(g_clip);
    if (!RegionUndo::edit(g_paste.x, g_paste.z, g_paste.y, g_clip, g_air ? 0 : Region::SKIP_AIR, shape.empty() ? NULL : shape.data(), &r, &why)) { say(why); return; }
    std::string did = r.cells ? "Placed" : "It is all there already";
    if (r.standIns) did += ". Replaced " + blocks(r.standIns) + " this world doesn't have";
    say(did);
    if (g_again) g_locked = false;
    else endStep();
}

bool needsBox(int a) {
    return g_step == BOX && (a == OUT || a == IN || a == MOVE || a == COPY || a == CUT || a == CLEAR || a == STACK || a == FILL ||
                             a == REPLACE || a == REPAINT);
}
bool ready(int a) {
    if (a == UNDO || a == REDO) return RegionUndo::can(a == REDO);
    if (a == PASTE) return g_clip.cells() > 0;
    if (a == UNLOCK) return g_locked;
    if (a == GAP_LESS) return g_gap > 0;
    return g_corners == 2 || !needsBox(a);
}
bool haveBox() {
    if (g_corners == 2) return true;
    say("Set two corners first");
    return false;
}

// In Select mode, alive, with nothing over it: no pause menu, dialog or Console.
bool live() { return active() && !World::getWorld->player->dead && !hud()->inmenu && !eden_ui_wants_cursor(); }

}  // namespace

// The mode is over, however it ended: nothing half done waits for the next time.
static void ended() {
    PrefabMenu::close();
    endStep();
    g_more = false;
    g_queued = g_touched = -1;
    g_held[0] = g_held[1] = 0;
}

// ---- the mode -------------------------------------------------------------------------------------------------------

bool enabled() { return g_on; }
bool available() { return g_on && !MpWorld::active(); }
bool active() { return hud() && hud()->mode == MODE_SELECT; }
int corners() { return g_corners; }
Region::Box box() { return g_box; }
int side() { return g_side; }
int numberOf(int a) {
    const Bar b = bar();
    for (int i = 0; i < b.n; i++) if (b.tool[i] == a) return i;
    return -1;
}
bool wholeBox() { return g_whole; }
bool pasting() { return g_step == PASTING; }
bool stacking() { return g_step == STACKING; }
bool replacing() { return g_step == REPLACING; }
Region::Box stackBox() { return stackSpan(); }
bool locked() { return g_locked; }
Region::Box pasteBox() { return g_paste; }
const Region::Clip& clipboard() { return g_clip; }
int focused() { return focusStop(g_focus); }
int touched() { return g_touched; }
void setTouched(int a) { g_touched = a; }

void setEnabled(bool on) {
    if (on == g_on) return;
    g_on = on;
    if (on) return;
    reset();
    g_copies = 1;
    g_gap = 0;
    RegionUndo::reset();
    g_clip = Region::Clip();
}

void reset() {
    if (active()) hud()->mode = g_back;
    ended();
    g_corners = 0;
    g_whole = false;
    g_focus = 0;
}

void enter() {
    World* w = World::getWorld;
    Hud* h = hud();
    if (!g_on || active() || !h || w->game_mode != GAME_MODE_PLAY || !w->terrain->loaded || w->player->dead || h->hideui ||
        h->inmenu || h->mode == MODE_CAMERA || GLDialog::active()) return;
    if (MpWorld::active()) { say("Building tools are single-player only"); return; }
    h->closePicker();
    if (eden_ui_wants_cursor()) return;   // the Console, a mod's menu
    g_back = h->mode;
    h->mode = MODE_SELECT;
    g_roomy = selectFits();
    g_focus = 0;
    click();
}

void leave() {
    if (!active()) return;
    hud()->mode = g_back;
    ended();
    click();
}

void toggle() {
    if (live()) leave();
    else if (!active()) enter();
}

// ---- input ----------------------------------------------------------------------------------------------------------

void press(int a) {
    if (!live()) return;
    if (g_step != BOX && a == HERE) a = PLACE;   // one key and one button for the two
    if (!shown(a) || (needsBox(a) && !haveBox())) return;
    switch (a) {
    case HERE: {
        const Player* p = World::getWorld->player;
        const int y = (int)floorf(p->pos.y - p->boxheight / 2 + 0.05f);   // 0.05: feet rest a hair inside the floor
        corner((int)floorf(p->pos.x), (int)floorf(p->pos.z), std::min(std::max(y, 0), T_HEIGHT - 1));
        return;
    }
    case DONE:
        if (g_step == BOX) { leave(); return; }
        endStep();
        break;
    case PASTE:
        if (!ready(PASTE)) { say("Copy something first"); return; }
        startPaste();
        break;
    case PLACE:
        if (g_step == REPLACING || g_locked) g_queued = PLACE;
        else g_locked = true;
        break;
    case PREFABS: PrefabMenu::open(); break;
    case STACK: startStack(); break;
    case REPLACE: startReplace(); break;
    case MORE: g_more = !g_more; g_focus = 0; break;
    case GAP_LESS: g_gap = std::max(g_gap - 1, 0); break;
    case GAP_MORE: g_gap = std::min(g_gap + 1, MAX_GAP); break;
    case THIS: case WITH: g_pick = a; break;
    case UNLOCK: g_locked = false; break;
    case TURN: case FLIP: rotateOrFlip(a == TURN); break;
    case AIR: g_air = !g_air; break;
    case AGAIN: g_again = !g_again; break;
    case MOVE: g_whole = !g_whole; break;
    case OUT: case IN:
        if (g_step == PASTING) g_locked = true;   // moved by hand: it stops following
        nudge(a == OUT ? 1 : -1);
        break;
    default: g_queued = a; break;
    }
    click();
}

void hold(int a, bool down, Source by) {
    int& held = g_held[a == IN];
    if (!down) { held &= ~(1 << by); return; }
    if (held & (1 << by)) return;
    if (live() && shown(a) && (g_step != BOX || g_corners == 2)) {
        held |= 1 << by;
        g_repeat = REPEAT_AFTER;
    }
    press(a);
}

void paste(Region::Clip&& k, const std::string& what) {
    if (!active() || g_step != BOX) return;
    g_clip = std::move(k);
    startPaste();
    say(what);
}

void letGo(Source by) { for (int& h : g_held) h &= ~(1 << by); }
void pressNumber(int n) { if (n >= 0 && n < bar().n) press(bar().tool[n]); }
void moveFocus(int by) { g_focus = (g_focus + by + focusStops()) % focusStops(); }
void pressFocus() { press(focused()); }

void tap(const itouch& t) {
    if (!live()) return;
    if (g_step == PASTING || g_step == STACKING) {
        if (g_locked) say(g_step == PASTING ? "Locked. Place it, or Unlock it to aim again" : "Locked. Stack it, or Unlock it to aim again");
        else press(PLACE);
        return;
    }
    const Point3D p = findWorldCoords(t.my, t.mx, FC_DESTROY, REACH);
    if (fwc_result != -1) { say("A creature is in the way"); return; }
    if (p.x == -1 || !Region::loaded({p.x, p.z, p.y, 1, 1, 1})) { say("No block there. Go closer, or use Corner here"); return; }
    if (g_step == REPLACING) { if (pickBlock(p.x, p.z, p.y)) click(); }
    else corner(p.x, p.z, p.y);
}

void update(float etime) {
    if (!g_on) return;
    if (!active()) { ended(); return; }   // another tool from the wheel, or a photo, ends it too
    g_roomy = selectFits();
    PrefabMenu::update();
    const int a = g_queued;
    g_queued = -1;
    if (a == CLEAR) clear();
    else if (a == FILL) fill();
    else if (a == REPAINT) repaint();
    else if (a == COPY || a == CUT) copy(a == CUT);
    else if (a == PLACE) {
        if (g_step == PASTING) place();
        else if (g_step == STACKING) stack();
        else if (g_step == REPLACING) replace();
    } else if (a == UNDO || a == REDO) {
        RegionUndo::press(a == REDO);
        if (g_step == STACKING && !g_queued && readSource()) BuildGhost::set(g_source);   // the preview is of what is there
    }
    if (g_step == PASTING && !g_locked) follow();
    if (g_step == STACKING && !g_locked) aimStack();
    if (g_step != PASTING && !g_corners) return;
    const int dir = (g_held[0] != 0) - (g_held[1] != 0);
    if (g_held[0] || g_held[1]) {   // the side stays the one it was while a button is held
        g_repeat -= etime;
        if (g_repeat <= 0) {
            g_repeat += REPEAT_EVERY;
            nudge(dir);
        }
    } else g_side = lookedAt();
    const Region::Box b = g_step == STACKING ? stackSpan() : current();
    g_fits = g_step == BOX || g_step == REPLACING ? !tooBig() : Region::fits(b, NULL);
    g_labelOk = WorldToScreen().at(b.x + b.nx * 0.5, b.y + b.ny, b.z + b.nz * 0.5, &g_labelX, &g_labelY);
}

// ---- the box in the world ---------------------------------------------------------------------------------------------

namespace {

struct Vert { float x, y, z; unsigned char c[4]; };
const R::VertexFormat kFmt = {sizeof(Vert), {R::A_F32, 3, 0}, {R::A_U8N, 4, 12}, {}, {}, {}, {}, {}};
std::vector<Vert> g_verts;

void quad(const float p[4][3], unsigned rgb, float alpha) {
    static const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int i : order)
        g_verts.push_back({p[i][0], p[i][1], p[i][2],
                           {(unsigned char)(rgb >> 16), (unsigned char)(rgb >> 8), (unsigned char)rgb, (unsigned char)(alpha * 255)}});
}

// An edge as a ribbon that faces the eye, as wide on the screen wherever it is: in pieces, each end sized by its distance.
void edge(const float a[3], const float b[3], const float eye[3], unsigned rgb, float alpha) {
    const float len = fabsf(b[0] - a[0]) + fabsf(b[1] - a[1]) + fabsf(b[2] - a[2]);   // along one axis
    const int n = std::min(std::max((int)(len / 8), 1), 16);
    float was[2][3];
    for (int i = 0; i <= n; i++) {
        float p[3], to[3], along[3];
        for (int k = 0; k < 3; k++) {
            p[k] = a[k] + (b[k] - a[k]) * i / n;
            to[k] = eye[k] - p[k];
            along[k] = (b[k] - a[k]) / len;
        }
        const float s[3] = {along[1] * to[2] - along[2] * to[1], along[2] * to[0] - along[0] * to[2], along[0] * to[1] - along[1] * to[0]};
        const float sl = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]), far = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
        const float half = sl > 1e-5f ? 0.0022f * far / sl : 0;
        float now[2][3];
        for (int k = 0; k < 3; k++) { now[0][k] = p[k] - s[k] * half; now[1][k] = p[k] + s[k] * half; }
        if (i) {
            float q[4][3];
            for (int k = 0; k < 3; k++) { q[0][k] = was[0][k]; q[1][k] = was[1][k]; q[2][k] = now[1][k]; q[3][k] = now[0][k]; }
            quad(q, rgb, alpha);
        }
        memcpy(was, now, sizeof was);
    }
}

void draw(const R::State& s) {
    R::setState(s);
    const R::Geometry g = {&kFmt, 0, g_verts.data(), 0, nullptr, R::I_NONE, 0, (int)g_verts.size(), R::TRIANGLES};
    R::drawWorld(g, 0, R::Rgba{1, 1, 1, 1});
}

// One box: faint through what is in front of it, then its faces, by `alpha(face)`, and edges.
template <class Alpha> void outline(const Region::Box& b, unsigned rgb, Alpha alpha) {
    World* w = World::getWorld;
    const int ox = w->fm->chunkOffsetX * CHUNK_SIZE, oz = w->fm->chunkOffsetZ * CHUNK_SIZE;   // int first: x and z reach 65536
    Vector e, at;
    w->cam->viewPoints(&e, &at);
    const float eye[3] = {e.x - ox, e.y, e.z - oz}, out = 0.02f;   // clear of the blocks' own faces
    const float lo[3] = {b.x - ox - out, b.y - out, b.z - oz - out};
    const float hi[3] = {b.x - ox + b.nx + out, b.y + b.ny + out, b.z - oz + b.nz + out};
    const auto edges = [&](float a0) {
        g_verts.clear();
        for (int a = 0; a < 3; a++)
            for (int i = 0; i < 4; i++) {
                float p[3], q[3];
                const int b = (a + 1) % 3, c = (a + 2) % 3;
                p[a] = lo[a]; q[a] = hi[a];
                p[b] = q[b] = i & 1 ? hi[b] : lo[b];
                p[c] = q[c] = i & 2 ? hi[c] : lo[c];
                edge(p, q, eye, rgb, a0);
            }
    };
    edges(0.35f);
    draw({R::B_ALPHA, false, false, false, 0, 0});   // what is behind something, faintly
    g_verts.clear();
    for (int f = 0; f < 6; f++) {
        const int a = f / 2, b = (a + 1) % 3, c = (a + 2) % 3;
        float q[4][3];
        for (int i = 0; i < 4; i++) {
            q[i][a] = f & 1 ? hi[a] : lo[a];
            q[i][b] = i == 1 || i == 2 ? hi[b] : lo[b];
            q[i][c] = i >= 2 ? hi[c] : lo[c];
        }
        quad(q, rgb, alpha(f));
    }
    draw({R::B_ALPHA, true, false, false, -1, -2});
    edges(1);
    draw({R::B_ALPHA, true, false, false, -1, -2});
}

// The preview's copies: as many as come to four copies' worth of the largest, the box round them shows the rest.
void ghosts() {
    const Region::Box b = current();
    World* w = World::getWorld;
    const int ox = w->fm->chunkOffsetX * CHUNK_SIZE, oz = w->fm->chunkOffsetZ * CHUNK_SIZE;
    if (g_step == PASTING) { BuildGhost::render((float)(b.x - ox), (float)b.y, (float)(b.z - oz)); return; }
    if (!BuildGhost::quads()) return;
    const Region::Box all = stackSpan();
    const int len = g_axis == 0 ? b.nx : g_axis == 1 ? b.ny : b.nz;
    const int n = std::min(g_copies, std::max(1, 4 * BuildGhost::MAX_QUADS / BuildGhost::quads()));
    for (int i = 0; i < n; i++) {
        int at[3] = {all.x - ox, all.y, all.z - oz};
        at[g_axis] += (g_up ? i : g_copies - 1 - i) * (len + g_gap);   // the nearest ones first
        BuildGhost::render((float)at[0], (float)at[1], (float)at[2]);
    }
}

}  // namespace

void renderBox() {
    if (!active() || (g_step != PASTING && !g_corners) || hud()->hideui) return;
    const unsigned green = 0xc6f175, blue = 0x8cc8ff, red = 0xe05040;
    R::fogOff();
    if (g_step == PASTING || g_step == STACKING) ghosts();
    if (g_step == PASTING)   // its footprint, for a copy too large to preview
        outline(g_paste, g_fits ? blue : red, [](int f) { return f == 2 && !BuildGhost::quads() ? 0.4f : 0.1f; });
    else if (g_step == STACKING) {
        outline(g_box, green, [](int) { return 0.1f; });
        outline(stackSpan(), g_fits ? blue : red, [](int) { return 0.1f; });
    } else
        outline(g_box, g_fits ? green : red,
                [](int f) { return g_step == REPLACING ? 0.1f : g_corners < 2 ? 0.25f : g_whole ? 0.2f : f == g_side ? 0.35f : 0.1f; });
}

// ---- the buttons ------------------------------------------------------------------------------------------------------

namespace {

using namespace GLW;

const Color kPlate = rgb(0x000000, 0.65f);   // behind words over the world

std::string nameOf(int a) {
    if (g_step == STACKING && (a == OUT || a == IN)) return a == OUT ? "Add" : "Remove";
    switch (a) {
    case UNDO: return "Undo";
    case REDO: return "Redo";
    case OUT:  return moving() ? "Away" : "Out";
    case IN:   return moving() ? "Closer" : "In";
    case MOVE: return "Move box";
    case HERE: return "Corner here";
    case PLACE: return g_step == REPLACING ? "Replace" : !g_locked ? "Lock" : g_step == STACKING ? "Stack" : "Place";
    case STACK: return "Stack";
    case FILL: return "Fill";
    case REPLACE: return "Replace";
    case REPAINT: return "Repaint";
    case PREFABS: return "Prefabs";
    case MORE: return g_more ? "Back" : "More";
    case GAP_LESS: return "Gap -";
    case GAP_MORE: return "Gap +";
    case THIS: return "This: " + nameOfBlock(g_this);
    case WITH: return "With: " + nameOfBlock(g_with);
    case COPY: return "Copy";
    case CUT: return "Cut";
    case PASTE: return "Paste";
    case CLEAR: return "Clear";
    case TURN: return "Rotate";
    case FLIP: return "Flip";
    case AIR: return "With air";
    case AGAIN: return "Place again";
    case UNLOCK: return "Unlock";
    default:   return "Done";
    }
}
int iconOf(int a) {
    switch (a) {
    case UNDO: case REDO: return UIICON_ROTATE_CW;
    case OUT: return moving() ? UIICON_ARROW_UP : UIICON_PLUS;
    case IN:  return moving() ? UIICON_ARROW_DOWN : UIICON_MINUS;
    default:  return UIICON_ARROW_RIGHT;
    }
}

// Text without end (sizes, block names) in one texture; hintLabel keeps every text it is given.
class LiveLabel {
public:
    const Label& of(const std::string& s) {
        if (s != text_ || label_.empty()) label_.set((text_ = s).c_str(), TXT_BTN, UITextAlignmentLeft);
        return label_;
    }
private:
    Label label_;
    std::string text_;
};
const Label& labelOf(int a) {
    static LiveLabel pick[2];
    return a == THIS || a == WITH ? pick[a == WITH].of(nameOf(a)) : hintLabel(nameOf(a).c_str());
}

bool byTouch() { return eden_touch_controls_shown() != 0; }
bool byPad() { return eden_pad_in_use() != 0; }
// The key or controller button that does it, by the live binding; 0 or less = none to show. `b` is the toolbar it is on.
int codeOf(int a, const Bar& b, bool underFocus) {
    if (byTouch()) return -1;
    if (byPad()) {
        if (eden_gamepad_hints == 0) return -1;
        const char* act = underFocus ? "toolMenu" : a == HERE || a == PLACE ? "use" : a == OUT ? "chat" : a == IN ? "fireTool" :
                          a == MOVE || a == TURN ? "cameraView" : a == UNDO ? "pickBlock" : NULL;
        return act ? eden_padbind_get(eden_padbind_index(act)) : -1;
    }
    if (eden_key_hints == 0) return -1;
    std::string act = a == HERE ? "use" : a == OUT ? "toolsOut" : a == IN ? "toolsIn" : a == MOVE ? "toolsMove" :
                      a == UNDO ? "toolsUndo" : a == REDO ? "toolsRedo" :
                      a == PLACE ? "toolsPlace" : a == TURN ? "toolsTurn" : a == FLIP ? "toolsFlip" : a == DONE && g_step == BOX ? "buildTools" : "";
    if (act.empty()) for (int i = 0; i < b.n; i++) if (b.tool[i] == a) act = "hotbar" + std::to_string(i + 1);
    const int code = eden_keybind_get(eden_keybind_index(act.c_str()));
    return code > 0 ? code : -1;
}
float hintRoom(int a, const Bar& b) {   // on a controller the highlight brings its button along: the room is there before it comes
    const int code = codeOf(a, b, false), focus = byPad() && eden_gamepad_hints != 0 && a != HERE && a != PLACE ? eden_padbind_get(eden_padbind_index("toolMenu")) : -1;
    const float w = std::max(code >= 0 ? hintButtonWidth(code, byPad()) : 0, focus >= 0 ? hintButtonWidth(focus, true) : 0);
    return w > 0 ? w + osPt(4) : 0;
}
float wide(int a, const Bar& b) { return hintRoom(a, b) + labelOf(a).width(); }
float toolWidth(int a, const Bar& b) { return std::max(osPt(52), wide(a, b) + osPt(20)); }
// Where the toolbar may go: right of the gear, with room for LB and RB.
void barSpan(float* lo, float* hi) {
    const Hud* h = hud();
    const CGRect s = safeRect();
    const float gap = osPt(4), edge = osPt(6);
    const ::Button& last = DEV_TOOLS_ALLOWED ? h->rcons : h->rmenu;
    const float ends = byPad() && eden_gamepad_hints != 0 ? padGlyphSize() + gap : 0;
    *lo = last.origin.x + last.size.width + 2 * gap + ends;
    *hi = s.origin.x + s.size.width - edge - ends;
}
bool selectFits() {
    const Bar b = barOf(kSelectBar);
    float lo, hi, all = -osPt(4);
    barSpan(&lo, &hi);
    for (int i = 0; i < b.n; i++) all += osPt(4) + toolWidth(b.tool[i], b);
    return all <= hi - lo;
}

struct Caption { std::string pre, post; int code = -1; };   // "Corner 1: tap a block, or": a controller's has a picture in it
Caption caption() {
    Caption c;
    if (g_step == REPLACING) {
        const char* which = g_pick == THIS ? "This" : "With";
        if (byPad()) {
            c.code = eden_padbind_get(eden_padbind_index("mine"));
            c.pre = c.code >= 0 ? "Press" : "Aim at a block";
            c.post = std::string("on a block to set ") + which;
        } else c.pre = std::string(byTouch() ? "Tap" : "Click") + " a block to set " + which;
        return c;
    }
    if (g_step != BOX) {
        if (g_locked) { c.pre = g_step == PASTING ? "Locked: nudge it, then Place" : "Locked: add or remove, then Stack"; return c; }
        if (byPad()) c.code = eden_padbind_get(eden_padbind_index("mine"));
        c.pre = byTouch() ? "Aim, then tap" : !byPad() ? "Aim, then click" : c.code >= 0 ? "Aim and press" : "Aim, then";
        c.post = g_step == STACKING ? "to lock the way" : "to lock it";
        return c;
    }
    const std::string step = g_corners == 0 ? "Corner 1: " : g_corners == 1 ? "Corner 2: " : "New box: ";
    if (byPad()) {
        c.code = eden_padbind_get(eden_padbind_index("mine"));
        c.pre = step + (c.code >= 0 ? "aim and press" : "aim at a block");
        c.post = "or";
    } else c.pre = step + (byTouch() ? "tap a block, or" : "click a block, or");
    return c;
}
float captionWidth(const Caption& c) {
    return hintLabel(c.pre.c_str()).width() + (c.code >= 0 ? hintButtonWidth(c.code, true) + osPt(8) : 0) +
           (c.post.empty() ? 0 : hintLabel(c.post.c_str()).width() + (c.code >= 0 ? 0 : osPt(4)));
}

struct Layout {
    CGRect b[ACTIONS];
    CGPoint side, caption;   // "This side": its centre and top. The bottom caption: its left and middle
    float bottom, top;       // the tops of the bottom group and the bottom of the toolbar: what is between is the box's label's
    float left, right;       // the toolbar's ends
};

// The toolbar right of the gear; Undo, Redo and the nudges down the right edge, two across where one column would reach
// Jump; Corner here at the bottom.
Layout layout() {
    Layout L;
    const Hud* h = hud();
    const CGRect s = safeRect();
    const float sR = s.origin.x + s.size.width, sT = s.origin.y + s.size.height;
    const float gap = osPt(4), edge = osPt(6), barH = std::max(touchFloor(), osPt(28));
    float lo, hi;
    barSpan(&lo, &hi);

    const Bar tools = bar();
    float w[ACTIONS], all = -gap;
    for (int i = 0; i < tools.n; i++) all += gap + (w[i] = toolWidth(tools.tool[i], tools));
    float x = floorf(std::max(lo, std::min(SCREEN_WIDTH * 0.5f - all * 0.5f, hi - all)));
    const float y = sT - gap - barH;
    L.left = x;
    for (int i = 0; i < tools.n; i++) { L.b[tools.tool[i]] = CGRectMake(x, y, w[i], barH); x += w[i] + gap; }
    L.right = x - gap;
    L.top = y;

    const bool icons = byTouch();
    const float bh = icons ? std::max(touchFloor(), osPt(38)) : osPt(26), capH = osPt(18);
    float bw = std::max(hintLabel("This side").width(), hintLabel("Whole box").width());
    for (int a = UNDO; a <= PLACE; a++) if (a != HERE) bw = std::max(bw, wide(a, tools) + osPt(12));
    const float colTop = y - 2 * gap, colBottom = h->rjumphit.origin.y + h->rjumphit.size.height + 2 * gap;
    const bool two = colTop - colBottom < 5 * bh + 3 * gap + capH;
    const float x1 = sR - edge - bw, x0 = two ? x1 - gap - bw : x1;
    float at = colTop - bh;
    L.b[UNDO] = CGRectMake(x0, at, bw, bh);
    if (!two) at -= gap + bh;
    L.b[REDO] = CGRectMake(x1, at, bw, bh);
    L.side = CGPointMake((x0 + x1 + bw) * 0.5f, at - osPt(3));
    at -= capH + bh;
    L.b[OUT] = CGRectMake(x0, at, bw, bh);
    if (!two) at -= gap + bh;
    L.b[IN] = CGRectMake(x1, at, bw, bh);
    at -= gap + bh;
    L.b[MOVE] = CGRectMake(x0, at, x1 + bw - x0, bh);
    L.b[PLACE] = CGRectMake(x0, icons ? std::min(at, colBottom) : at, x1 + bw - x0, bh);   // by touch: above Jump

    float bl = s.origin.x, br = sR;   // between the stick and the jump, crouch and fly buttons
    if (icons) {
        if (h->use_joystick) bl = padbounds.origin.x + padbounds.size.width;
        br = h->rjumphit.origin.x;
    }
    if (CROUCH_ENABLED || FLY_MODE) br = h->rcrouchhit.origin.x;
    if (FLY_ALLOWED) br = h->rflyhit.origin.x;
    bl += 2 * gap; br -= 2 * gap;
    const Caption c = caption();
    const float hw = wide(HERE, tools) + osPt(20), cw = captionWidth(c), textH = hintLabel(c.pre.c_str()).height(), by = s.origin.y + edge;
    if (g_step != BOX) {   // no Corner here
        L.caption = CGPointMake(floorf(std::max(bl, std::min(SCREEN_WIDTH * 0.5f - cw * 0.5f, br - cw))), by + barH * 0.5f);
        L.bottom = by + barH;
        return L;
    }
    const bool beside = cw + 2 * gap + hw <= br - bl;
    const float group = beside ? cw + 2 * gap + hw : std::max(cw, hw);
    const float gx = floorf(std::max(bl, std::min(SCREEN_WIDTH * 0.5f - group * 0.5f, br - group)));
    L.b[HERE] = CGRectMake(beside ? gx + cw + 2 * gap : gx + (group - hw) * 0.5f, by, hw, barH);
    L.caption = CGPointMake(beside ? gx : gx + (group - cw) * 0.5f, beside ? by + barH * 0.5f : by + barH + gap + textH * 0.5f);
    L.bottom = beside ? by + barH : by + barH + gap + textH;
    return L;
}

// Drawn twice: with `under`, its rectangles go into that batch; without, what is written on it.
void plate(int a, const CGRect& r, const Bar& tools, FillBatch* under) {
    const bool on = ready(a), icons = byTouch() && a <= MOVE;
    const Color ink = on ? kWhite : rgb(0x8a8a8a);
    const Label& text = labelOf(a);
    const float cx = r.origin.x + r.size.width * 0.5f, cy = r.origin.y + r.size.height * 0.5f;
    const int code = icons ? -1 : codeOf(a, tools, a == focused());
    const float hint = code >= 0 ? hintButtonWidth(code, byPad()) + osPt(4) : 0;
    const float x = cx - (hint + text.width()) * 0.5f;
    if (under) {
        const bool down = on && (g_touched == a || (a <= IN && a >= OUT && g_held[a == IN]));
        const bool lit = (a == MOVE && g_whole && on) || (a == AIR && g_air) || (a == AGAIN && g_again) || (a == MORE && g_more) ||
                         ((a == THIS || a == WITH) && g_pick == a), focus = byPad() && focused() == a;
        under->add(r.origin.x, r.origin.y, r.size.width, r.size.height, rgb(down ? 0x000000 : a == DONE || a == PLACE ? 0x3f5a2a : 0x2c2b2b, 0.85f));
        under->border(r, keyline(focus ? 2.5f : 1.5f), rgb(focus ? 0xffffff : lit ? 0x89c31f : 0x646464));
        if (code >= 0) addHintFrame(*under, code, byPad(), x, cy);
        debugRecord(nameOf(a).c_str(), r);
        return;
    }
    if (icons) {
        const float side = osPt(15), all = side + text.height(), top = cy + all * 0.5f;
        icon(iconOf(a), CGRectMake(cx - side * 0.5f, top - side, side, side), ink, a == UNDO);
        text.draw(cx - text.width() * 0.5f, top - side, ink);
        return;
    }
    if (code >= 0) drawHintButton(code, byPad(), x, cy, ink, true);
    Pen::textured(true);
    text.draw(x + hint, cy + text.height() * 0.5f, ink);
}

void tag(const std::string& s, const Layout& L) {   // the box's size, on its top or as near as the buttons leave room
    static LiveLabel label;
    const Label& t = label.of(s);
    const CGRect area = safeRect();
    const float w = t.width() + osPt(10), h = t.height() + osPt(4), g = osPt(4);
    const float x0 = area.origin.x + g, x1 = std::min(L.b[UNDO].origin.x, L.b[OUT].origin.x) - g - w;
    const float y0 = L.bottom + g, y1 = L.top - g - h;
    const float x = std::max(x0, std::min(g_labelOk ? g_labelX - w * 0.5f : (x0 + x1) * 0.5f, x1));
    const float y = std::max(y0, std::min(g_labelOk ? g_labelY + g : y1, y1));
    fill(x, y, w, h, kPlate);
    Pen::textured(true);
    t.draw(x + osPt(5), y + osPt(2) + t.height(), g_fits ? kWhite : rgb(0xff8a75));
}

}  // namespace

CGRect buttonRect(int a) {
    if (!active() || hud()->inmenu || a < 0 || a >= ACTIONS || !shown(a)) return CGRectMake(0, 0, 0, 0);
    return layout().b[a];
}

int hit(float x, float y) {
    if (!active() || hud()->inmenu) return -1;
    const Layout L = layout();
    const float slop = osPt(2);   // half the gap
    for (int a = 0; a < ACTIONS; a++) {
        if (!shown(a)) continue;
        const CGRect& r = L.b[a];
        if (x >= r.origin.x - slop && x < r.origin.x + r.size.width + slop && y >= r.origin.y - slop && y < r.origin.y + r.size.height + slop) return a;
    }
    return -1;
}

void render() {
    if (!active() || hud()->inmenu || PrefabMenu::isOpen()) return;
    const Layout L = layout();
    const auto behind = [](float x, float yMid, float w, float h) {   // white words must read on sky and snow
        fill(x - osPt(5), yMid - h * 0.5f, w + osPt(10), h, kPlate);
        Pen::textured(true);
    };
    Pen::color(1, 1, 1, 1);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    const Bar tools = bar();
    const auto plates = [&](FillBatch* under) {
        for (int a = 0; a < ACTIONS; a++) if (shown(a) && (a != HERE || !ToolWheel::isOpen())) plate(a, L.b[a], tools, under);
    };
    FillBatch under;   // one draw for them all, not nine a button
    plates(&under);
    under.flush();
    Pen::textured(true);
    plates(NULL);
    if (byPad() && eden_gamepad_hints != 0) {
        const float mid = L.top + L.b[DONE].size.height * 0.5f;
        const int prev = eden_padbind_get(eden_padbind_index("hotbarPrev")), next = eden_padbind_get(eden_padbind_index("hotbarNext"));
        if (prev >= 0) drawHintButton(prev, true, L.left - osPt(4) - hintButtonWidth(prev, true), mid, kWhite);
        if (next >= 0) drawHintButton(next, true, L.right + osPt(4), mid, kWhite);
    }
    const Label& side = hintLabel(g_step == STACKING ? "Copies" : g_whole ? "Whole box" : "This side");
    if (g_step == BOX || g_step == STACKING) {
        behind(L.side.x - side.width() * 0.5f, L.side.y - side.height() * 0.5f, side.width(), side.height());
        side.draw(L.side.x - side.width() * 0.5f, L.side.y, g_corners == 2 ? kWhite : rgb(0xb0b0b0));
    }
    if (!ToolWheel::isOpen()) {   // the wheel's own hints go there
        const Caption c = caption();
        float x = L.caption.x;
        behind(x, L.caption.y, captionWidth(c), std::max(hintLabel(c.pre.c_str()).height() + osPt(4), c.code >= 0 ? padGlyphSize() + osPt(4) : 0));
        const auto word = [&](const std::string& s) {
            const Label& t = hintLabel(s.c_str());
            t.draw(x, L.caption.y + t.height() * 0.5f, kWhite);
            x += t.width() + osPt(4);
        };
        word(c.pre);
        if (c.code >= 0) { drawHintButton(c.code, true, x, L.caption.y, kWhite); x += hintButtonWidth(c.code, true) + osPt(4); }
        if (!c.post.empty()) word(c.post);
    }
    const Region::Box& b = current();
    const bool aimed = g_step == PASTING || g_step == STACKING;
    const char* more = aimed ? (!g_fits ? ": doesn't fit here" : g_locked ? ": locked" : "") : g_fits ? "" : ": too big";
    if (g_step == STACKING) tag(strf("%d %s, gap %d%s", g_copies, g_copies == 1 ? "copy" : "copies", g_gap, more), L);
    else if (g_step == PASTING || g_corners == 2) tag(strf("%d x %d x %d%s", b.nx, b.nz, b.ny, more), L);
    Toast::setLift(L.bottom - safeRect().origin.y);
    Pen::textured(true);
    Pen::color(1, 1, 1, 1);
}

}  // namespace BuildTools
