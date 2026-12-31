// BuildTools.cpp - see BuildTools.h.
#include "BuildToolsState.h"
#include "BuildGhost.h"
#include "Camera.h"
#include "FileManager.h"
#include "GLDialog.h"
#include "Hotbar.h"
#include "BlockRegistry.h"
#include "Hud.h"
#include "MpWorld.h"
#include "Player.h"
#include "PrefabMenu.h"
#include "RegionUndo.h"
#include "Resources.h"
#include "SmallPick.h"
#include "Terrain.h"
#include "World.h"
#include "eden_settings.h"
#include <algorithm>
#include <iterator>
#include <cmath>

extern int fwc_result;                       // Util.cpp: the creature the last pick hit, or -1
int yawQuadrant();                           // TerrainOps.cpp: the way a ramp built now would face
extern "C" int eden_ui_wants_cursor(void);   // Input.cpp

namespace BuildTools {

namespace {

State g;

const int REACH = 64;                 // a corner may be further off than a block to mine
const float REPEAT_AFTER = 0.4f, REPEAT_EVERY = 0.1f;

const int MAX_COPIES = 64, MAX_GAP = 32;

const int kSelectBar[] = {COPY, CUT, PASTE, STACK, FILL, REPLACE, REPAINT, CLEAR, PREFABS, DONE};
const int kNarrowBar[] = {COPY, STACK, FILL, CLEAR, MORE, DONE};   // where the whole of it doesn't fit
const int kMoreBar[] = {CUT, PASTE, REPLACE, REPAINT, PREFABS, MORE, DONE};
const int kPasteBar[] = {TURN, FLIP, AIR, AGAIN, UNLOCK, DONE};
const int kStackBar[] = {GAP_LESS, GAP_MORE, AIR, UNLOCK, DONE};
const int kReplaceBar[] = {THIS, WITH, DONE};
const int kFillBar[] = {STYLE, EMPTY, DONE};
const int kOutlineBar[] = {DONE};

bool g_on = false;
int  g_back = MODE_BUILD;             // the tool to go back to
Region::Clip g_clip;                  // what was copied last; it outlives the world
Region::Clip g_source;                // what Stack repeats: the box, as it was when the step began
bool g_roomy = true;                  // the whole toolbar fits beside the gear: measured once a frame, it asks for every button's width
int  g_touched = -1;
int  g_queued = -1;                   // a tool that edits, for update()
float g_repeat = 0;
int  g_focus = 0;

void say(const std::string& s) { hud()->sb->setStatus(s, 3); }
void click() { Resources::getResources->playSound(S_MENU_BUTTON_PRESS); }

std::string blocks(int n) { return n == 1 ? "1 block" : strf("%d blocks", n); }

std::string cantTake(const Region::Result& r) {
    const std::string left = recordsText(r.leftSigns, r.leftCmds);
    return left.empty() ? left : ". This world can't take " + left;
}

template <int N> Bar barOf(const int (&a)[N]) { return Bar{a, N}; }
}  // namespace

std::string recordsText(int signs, int cmds) {
    std::string s;
    if (signs) s = strf("%d sign%s", signs, signs == 1 ? "" : "s");
    if (cmds) s += strf("%s%d command%s", signs ? " and " : "", cmds, cmds == 1 ? "" : "s");
    return s;
}

const State& state() { return g; }
Hud* hud() { return World::getWorld ? World::getWorld->hud : NULL; }
Bar bar() {
    if (g.step == PASTING) return barOf(kPasteBar);
    if (g.step == STACKING) return barOf(kStackBar);
    if (g.step == REPLACING) return barOf(kReplaceBar);
    if (g.step == FILLING) return barOf(kFillBar);
    if (g.step == OUTLINING) return barOf(kOutlineBar);
    if (g_roomy) return barOf(kSelectBar);
    return g.more ? barOf(kMoreBar) : barOf(kNarrowBar);
}
bool shown(int a) {   // is it a button of this step?
    if (a == UNDO || a == REDO || a == BLOCK) return true;
    if (a == OUT || a == IN) return g.step != REPLACING && g.step != FILLING && g.step != OUTLINING;
    if (a == MOVE || a == POLYGON) return g.step == BOX;
    if (a == HERE) return g.step == BOX || g.step == OUTLINING;
    if (a == PLACE) return g.step != BOX;
    const Bar b = bar();
    return std::find(b.tool, b.tool + b.n, a) != b.tool + b.n;
}
bool moving() { return g.step == PASTING || (g.step == BOX && g.whole); }   // Out and In shift the box instead of one side
bool isRampBase(int t) { return t >= TYPE_STONE_RAMP1 && t < TYPE_STONE_SIDE1 && !(t & 3); }

namespace {

// The toolbar, then Undo, Redo, the block, and Polygon or its Close.
int focusStops() { return bar().n + (g.step == BOX || g.step == OUTLINING ? 4 : 3); }
int focusStop(int i) {
    const Bar b = bar();
    const int rest[] = {UNDO, REDO, BLOCK, g.step == OUTLINING ? PLACE : POLYGON};
    return i < b.n ? b.tool[i] : rest[i - b.n];
}

Region::Box& current() { return g.step == PASTING ? g.paste : g.box; }
int* start(int axis) { Region::Box& b = current(); return axis == 0 ? &b.x : axis == 1 ? &b.y : &b.z; }
int* length(int axis) { Region::Box& b = current(); return axis == 0 ? &b.nx : axis == 1 ? &b.ny : &b.nz; }
bool tooBig() { return (long long)g.box.nx * g.box.nz * g.box.ny > Region::maxCells(); }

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
    const bool shaped = !g.columns.empty();   // then its top or bottom
    if (inside && !shaped) {
        float best = 1e30f;
        for (int a = 0; a < 3; a++) {
            if (fabsf(v.dir[a]) < 1e-6f) continue;
            const bool up = v.dir[a] > 0;
            const float out = ((up ? hi[a] : lo[a]) - v.eye[a]) / v.dir[a];
            if (out < best) { best = out; face = 2 * a + up; }
        }
        return face;
    }
    if (!shaped && sp_rayBox(v.eye, v.dir, lo, hi, &t, &face)) return face;
    const int a = shaped ? 1 : v.axis;
    return 2 * a + (v.dir[a] > 0 ? v.eye[a] >= lo[a] : v.eye[a] > hi[a]);
}

void nudge(int by) {   // 1 = out, -1 = in
    if (g.step == STACKING) { g.copies = std::max(1, std::min(g.copies + by, MAX_COPIES)); return; }
    const int a = g.side / 2;
    const bool high = g.side & 1;
    int lo = *start(a), n = *length(a);
    if (!moving() && a != 1 && !g.columns.empty()) return;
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
    if (g.corners != 1) {
        select({x, z, y, 1, 1, 1}, {});
        g.corners = 1;
        return;
    }
    const int to[3] = {x, y, z};
    for (int a = 0; a < 3; a++) {
        const int from = *start(a);
        *start(a) = std::min(from, to[a]);
        *length(a) = abs(from - to[a]) + 1;
    }
    g.corners = 2;
    std::string why;
    if (!Region::fits(g.box, &why)) say(why);
}

// The box made air.
bool empty(Region::Result* r) {
    std::string why;
    Region::Clip air;
    if (!Region::fits(g.box, &why)) { say(why); return false; }   // before the clip: it may be far too big to make
    air.size(g.box.nx, g.box.nz, g.box.ny);
    air.columns = g.columns;
    if (!RegionUndo::edit(g.box.x, g.box.z, g.box.y, air, Region::EXACT, NULL, r, &why)) { say(why); return false; }
    return true;
}

void clear() {
    Region::Result r;
    if (empty(&r)) say(r.cells ? "Cleared " + blocks(r.cells) : "Nothing to clear there");
}

// Why the tools can't write this block, or NULL. TYPE_CLOUD with a creature in hand is the creature.
const char* unfillable(int t) {
    if (hud_picker_is_mod(t)) return NULL;
    if (hud_picker_is_tool(t)) return "Signs and command blocks are placed one at a time";
    if (t <= 0 || (t == TYPE_CLOUD && hud()->holding_creature)) return "Hold a block first";
    if ((t >= TYPE_DOOR1 && t <= TYPE_DOOR_TOP) || (t >= TYPE_PORTAL1 && t <= TYPE_PORTAL_TOP)) return "Doors and portals are placed one at a time";
    if (t == TYPE_GOLDEN_CUBE) return "Golden cubes are placed one at a time";
    return NULL;
}

// A mod block not in this world yet gets its id now. False: a dialog is asking, or said why not.
bool resolve(Block* b) {
    if (!hud_picker_is_mod(b->type)) return true;
    const int id = hud()->modBlockId(Hud::modCellName(b->type));
    if (id < 0) return false;
    b->type = id;
    return true;
}

// The tools' block, to write. A ramp comes as the first of its four. False: said why, or a dialog is asking.
bool handBlock(Block* out) {
    if (const char* why = unfillable(g.hand.type)) { say(why); return false; }
    if (!resolve(&g.hand)) return false;
    *out = g.hand;
    return true;
}
int facing(int type) { return isRampBase(type) ? type + yawQuadrant() : type; }   // as one built now would

// Fill, Repaint and Replace: the box read as it is, changed, and the cells that differ written back.
template <class Change> void rewrite(const char* did, const char* none, Change change) {
    std::string why;
    Region::Clip k;
    std::vector<uint8_t> mask;
    Region::Result r;
    if (!Region::fits(g.box, &why) || !readBox(&k, Region::EXACT, &why)) { say(why); return; }
    change(k, &mask);
    if (std::find(mask.begin(), mask.end(), 1) == mask.end()) { say(none); return; }
    if (!RegionUndo::edit(g.box.x, g.box.z, g.box.y, k, Region::EXACT, mask.data(), &r, &why)) { say(why); return; }
    say(did + (" " + blocks(r.cells)));
}

void repaint() {
    const int c = g.hand.paint;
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
    g.paste = {std::max(at[0], 0), std::max(at[2], 0), at[1], n[0], n[2], n[1]};
}

void startStep(int step) {
    g.step = step;
    g.locked = false;
    g_focus = 0;
}
void startPaste() {
    startStep(PASTING);
    BuildGhost::set(g_clip);
}
void endStep() {
    if (g.step == BOX) return;
    startStep(BOX);
    g_source = Region::Clip();
    BuildGhost::drop();
    std::vector<Point>().swap(g.points);
    std::vector<Point>().swap(g.undone);
}

// ---- Polygon --------------------------------------------------------------------------------------------------------

void startOutline() {
    startStep(OUTLINING);
    g_focus = focusStops() - 1;   // Close, not Cancel
}
// The outline becomes the box's shape, from its lowest point to its highest.
void closeOutline() {
    if (g.points.size() < 3) { say("Set at least 3 points first"); return; }
    std::vector<Region::Column> at;
    Region::Box b;
    int top = b.y = g.points[0].y;
    for (const Point& p : g.points) {
        at.push_back({p.x, p.z});
        b.y = std::min(b.y, p.y);
        top = std::max(top, p.y);
    }
    b.ny = top - b.y + 1;
    std::vector<uint8_t> columns;
    if (!Region::footprint(at, &b, &columns)) { say("That is too big. Undo a point, or start a smaller one"); return; }
    for (Region::Column& c : at) { c.x -= b.x; c.z -= b.z; }
    select(b, std::move(columns));
    if (!g.columns.empty()) g.outline = std::move(at);
    endStep();
    click();
    std::string why;
    if (!Region::fits(g.box, &why)) say(why);
}
// A point on that cell. The first one's column again closes it.
void addPoint(int x, int z, int y) {
    const auto on = [&](const Point& p) { return p.x == x && p.z == z; };
    if (g.points.size() > 1 && on(g.points[0])) { closeOutline(); return; }
    if (!g.points.empty() && on(g.points.back())) { say("There is a point there already"); return; }
    if ((int)g.points.size() == MAX_POINTS) { say(strf("%d points at most. Close it, or Undo one", MAX_POINTS)); return; }
    g.points.push_back({x, z, y});
    g.undone.clear();
    click();
}
void stepPoint(std::vector<Point>& from, std::vector<Point>& to) {
    if (from.empty()) return;
    to.push_back(from.back());
    from.pop_back();
    click();
}
// Would its box be small enough?
bool outlineFits() {
    if (g.points.empty()) return true;
    Point lo = g.points[0], hi = lo;
    for (const Point& p : g.points) {
        lo = {std::min(lo.x, p.x), std::min(lo.z, p.z), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.z, p.z), std::max(hi.y, p.y)};
    }
    return (long long)(hi.x - lo.x + 1) * (hi.z - lo.z + 1) * (hi.y - lo.y + 1) <= Region::maxCells();
}

// ---- Stack, Replace and Fill ----------------------------------------------------------------------------------------------

// All the copies and gaps, beside the box on the side the stack goes.
Region::Box stackSpan() {
    Region::Box b = g.box;
    int* at = g.axis == 0 ? &b.x : g.axis == 1 ? &b.y : &b.z;
    int* n = g.axis == 0 ? &b.nx : g.axis == 1 ? &b.ny : &b.nz;
    const int step = *n + g.gap;
    *at += g.up ? step : -g.copies * step;
    *n = g.copies * step - g.gap;
    return b;
}
void aimStack() {
    const View v = view();
    g.axis = v.axis;
    g.up = v.dir[v.axis] > 0;
}
bool readSource() {
    std::string why;
    if (!readBox(&g_source, 0, &why)) { say(why); return false; }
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
    Region::repeat(g_source, g.axis, g.copies, g.gap, &k, &mask);
    if (!RegionUndo::edit(to.x, to.z, to.y, k, g.air ? 0 : Region::SKIP_AIR, mask.data(), &r, &why)) { say(why); return; }
    std::string did = r.any() ? "Stacked " + std::string(g.copies == 1 ? "1 copy" : strf("%d copies", g.copies)) : "It is all there already";
    say(did + cantTake(r));
    endStep();
}

// A pick's block or colour: in Replace it goes to the lit button, else it is the tools'. False: said why.
bool take(bool colour, Block b) {
    const bool replacing = g.step == REPLACING;
    Block to = !replacing ? g.hand : g.pick == THIS ? g.from : g.to;
    if (colour) to.paint = b.paint;
    else to = b;
    if (replacing && g.pick == THIS) {   // This is what is there: a door too, and a mod block by the id it has here
        if (hud_picker_is_tool(to.type) && !hud_picker_is_mod(to.type)) { say(unfillable(to.type)); return false; }
        if (hud_picker_is_mod(to.type)) {
            const int id = BlockRegistry::idOf(Hud::modCellName(to.type));
            if (id < 0) { say("None of that block in the box"); return false; }
            to.type = id;
        }
        g.from = to;
        return true;
    }
    // A colour alone leaves whatever block there was: that was answered when it was taken.
    if (!colour) if (const char* why = unfillable(to.type)) { say(why); return false; }
    g.hand = to;
    if (replacing) g.to = to;
    return true;
}

// The block of a cell. False: said why.
bool cellBlock(int x, int z, int y, Block* out) {
    Terrain* t = World::getWorld->terrain;
    const int type = t->getLand(x, z, y);
    if (type == TYPE_CUSTOM) { say("Tap a whole block, not small ones"); return false; }
    *out = {type, t->getColor(x, z, y)};
    return true;
}
// For This, With and Fill's block.
bool pickBlock(int x, int z, int y) {
    Block b;
    return cellBlock(x, z, y, &b) && take(false, b);
}
void startReplace() {
    startStep(REPLACING);
    g.from = g.to = Block();
    if (!unfillable(g.hand.type)) g.to = g.hand;
    else say(unfillable(g.hand.type));
    g.pick = THIS;
    int cell[3], face;
    if (lookedAtBlock(view(), cell, &face) && World::getWorld->terrain->getLand(cell[0], cell[2], cell[1]) != TYPE_CUSTOM)
        pickBlock(cell[0], cell[2], cell[1]);
}
void startFill() {
    startStep(FILLING);
    if (const char* why = unfillable(g.hand.type)) say(why);
}
void replace() {
    if (!g.from.type || !g.to.type) { say(!g.from.type ? "Tap the block to replace" : "Choose With, then tap a block"); return; }
    if (!resolve(&g.to)) return;
    const Block from = g.from, to = g.to;
    const int with = facing(to.type);
    rewrite("Replaced", "None of that block in the box", [&](Region::Clip& k, std::vector<uint8_t>* mask) {
        Region::replace(k, from.type, from.paint, with, to.paint, mask);
    });
    endStep();
}

void fill() {
    Block b;
    if (!handBlock(&b)) return;
    const int with = facing(b.type);
    const bool empty = g.onlyEmpty && g.style != Region::GROUND;
    rewrite("Filled", empty ? "No empty space to fill there" : g.style == Region::GROUND ? "No ground there" : "It is all that already",
            [&](Region::Clip& k, std::vector<uint8_t>* mask) { Region::fill(k, g.style, empty, with, b.paint, mask); });
    endStep();
}

void rotateOrFlip(bool turn) {
    if (turn) Region::turn(g_clip);
    else Region::flip(g_clip, fabsf(view().dir[0]) < fabsf(view().dir[2]));   // left and right, as the player sees it
    g.paste.x += (g.paste.nx - g_clip.nx) / 2;   // round its middle
    g.paste.z += (g.paste.nz - g_clip.nz) / 2;
    g.paste.nx = g_clip.nx;
    g.paste.nz = g_clip.nz;
    BuildGhost::set(g_clip);
}

void copy(bool cut) {
    std::string why;
    Region::Clip k;
    if (!readBox(&k, 0, &why)) { say(why); return; }
    const int n = (int)(k.cells() - std::count(k.types.begin(), k.types.end(), TYPE_NONE));
    if (!n) { say(cut ? "Nothing to cut there" : "Nothing to copy there"); return; }
    if (cut && !empty(NULL)) return;
    std::string with = recordsText((int)k.signs.size(), (int)k.cmds.size());
    if (!with.empty()) with = (k.signs.empty() || k.cmds.empty() ? " and " : ", ") + with;
    if (!World::getWorld->fm->trailer()->parsed()) with = ". This world's signs can't be read";
    g_clip = std::move(k);
    startPaste();
    say((cut ? "Cut " : "Copied ") + blocks(n) + with);
}

void place() {
    std::string why;
    Region::Result r;
    if (!g_clip.hosts.empty() && !hud()->confirmSmallBlocks()) return;   // the only edit that can bring small blocks into a world
    if (!RegionUndo::edit(g.paste.x, g.paste.z, g.paste.y, g_clip, g.air ? 0 : Region::SKIP_AIR, NULL, &r, &why)) { say(why); return; }
    std::string did = r.any() ? "Placed" : "It is all there already";
    if (r.standIns) did += ". Replaced " + blocks(r.standIns) + " this world doesn't have";
    say(did + cantTake(r));
    if (g.again) g.locked = false;
    else endStep();
}

bool needsBox(int a) {
    return g.step == BOX && (a == OUT || a == IN || a == MOVE || a == COPY || a == CUT || a == CLEAR || a == STACK || a == FILL ||
                             a == REPLACE || a == REPAINT);
}
}  // namespace

bool ready(int a) {
    if (g.step == OUTLINING) {
        if (a == UNDO || a == REDO) return !(a == UNDO ? g.points : g.undone).empty();
        if (a == PLACE) return g.points.size() > 2;
    }
    if (a == UNDO || a == REDO) return RegionUndo::can(a == REDO);
    if (a == PASTE) return g_clip.cells() > 0;
    if (a == UNLOCK) return g.locked;
    if (a == GAP_LESS) return g.gap > 0;
    if (a == EMPTY) return g.style != Region::GROUND;
    return g.corners == 2 || !needsBox(a);
}

namespace {

bool haveBox() {
    if (g.corners == 2) return true;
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
    g.more = false;
    g_queued = g_touched = -1;
    g.held[0] = g.held[1] = 0;
}

// ---- the mode -------------------------------------------------------------------------------------------------------

bool enabled() { return g_on; }
bool available() { return g_on && !MpWorld::active(); }
bool active() { return hud() && hud()->mode == MODE_SELECT; }
int corners() { return g.corners; }
Region::Box box() { return g.box; }
void select(const Region::Box& b, std::vector<uint8_t>&& columns) {
    g.box = b;
    g.columns.swap(columns);
    g.outline.clear();
    dropShape();
    g.corners = 2;
    g.whole = false;
}
bool readBox(Region::Clip* k, int flags, std::string* why) { return Region::read(g.box, k, flags, why, &g.columns); }
int side() { return g.side; }
int numberOf(int a) {
    const Bar b = bar();
    for (int i = 0; i < b.n; i++) if (b.tool[i] == a) return i;
    return -1;
}
bool wholeBox() { return g.whole; }
bool pasting() { return g.step == PASTING; }
bool stacking() { return g.step == STACKING; }
bool replacing() { return g.step == REPLACING; }
bool filling() { return g.step == FILLING; }
bool outlining() { return g.step == OUTLINING; }
int points() { return (int)g.points.size(); }
Region::Box stackBox() { return stackSpan(); }
bool locked() { return g.locked; }
Region::Box pasteBox() { return g.paste; }
const Region::Clip& clipboard() { return g_clip; }
int focused() { return focusStop(g_focus); }
Block block() { return g.hand; }
bool picking() {
    const Hud* h = hud();
    return h && (h->mode == MODE_PICK_BLOCK || h->mode == MODE_PICK_COLOR) && h->pickerBack == MODE_SELECT;
}
bool inMode() { return active() || picking(); }
int touched() { return g_touched; }
void setTouched(int a) { g_touched = a; }

void setEnabled(bool on) {
    if (on == g_on) return;
    g_on = on;
    if (on) return;
    reset();
    g.copies = 1;
    g.gap = 0;
    g.style = Region::SOLID;
    g.onlyEmpty = false;
    RegionUndo::reset();
    g_clip = Region::Clip();
}

void reset() {
    if (inMode()) hud()->mode = g_back;
    ended();
    g.corners = 0;
    std::vector<uint8_t>().swap(g.columns);
    std::vector<Region::Column>().swap(g.outline);
    dropShape();
    g.whole = false;
    g_focus = 0;
}

void enter() {
    World* w = World::getWorld;
    Hud* h = hud();
    if (!g_on || inMode() || !h || w->game_mode != GAME_MODE_PLAY || !w->terrain->loaded || w->player->dead || h->hideui ||
        h->inmenu || h->mode == MODE_CAMERA || GLDialog::active()) return;
    if (MpWorld::active()) { say("Building tools are single-player only"); return; }
    h->closePicker();
    if (eden_ui_wants_cursor()) return;   // the Console, a mod's menu
    g_back = h->mode;
    // A mod block already placed is this world's id; a picked one is still its cell.
    g.hand = {h->blocktype, g_back == MODE_PAINT ? h->paintColor : h->block_paintcolor};
    h->mode = MODE_SELECT;
    g_roomy = barFits(barOf(kSelectBar));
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
    if (picking()) hud()->closePicker();
    if (live()) leave();
    else if (!active()) enter();
}

// ---- input ----------------------------------------------------------------------------------------------------------

void openPicker(bool colours) {
    if (!live() && !picking()) return;
    Hud* h = hud();
    if (h->mode == (colours ? MODE_PICK_COLOR : MODE_PICK_BLOCK)) { h->closePicker(); return; }
    g.held[0] = g.held[1] = 0;
    g_queued = g_touched = -1;
    h->openPicker(colours, MODE_SELECT);
    click();
}

void picked(bool colours, int cell) {
    if (!picking()) return;
    hud()->closePicker();
    take(colours, colours ? Block{0, cell + 1} : Block{cell, 0});
}

void pickFromView() {
    if (!live()) return;
    int cell[3], face;
    Block b;
    if (!lookedAtBlock(view(), cell, &face)) { say("No block there. Go closer"); return; }
    if (cellBlock(cell[0], cell[2], cell[1], &b) && take(false, b)) click();
}

void press(int a) {
    if (a == BLOCK) {
        if (picking()) hud()->closePicker();
        else openPicker(false);
        return;
    }
    if (!live()) return;
    if (g.step != BOX && g.step != OUTLINING && a == HERE) a = PLACE;   // one key and one button for the two
    if (!shown(a) || (needsBox(a) && !haveBox())) return;
    switch (a) {
    case HERE: {
        const Player* p = World::getWorld->player;
        const int y = (int)floorf(p->pos.y - p->boxheight / 2 + 0.05f);   // 0.05: feet rest a hair inside the floor
        (g.step == OUTLINING ? addPoint : corner)((int)floorf(p->pos.x), (int)floorf(p->pos.z), std::min(std::max(y, 0), T_HEIGHT - 1));
        return;
    }
    case UNDO: case REDO:
        if (g.step != OUTLINING) { g_queued = a; break; }
        if (a == UNDO) stepPoint(g.points, g.undone);
        else stepPoint(g.undone, g.points);
        return;
    case POLYGON: startOutline(); break;
    case DONE:
        if (g.step == BOX) { leave(); return; }
        endStep();
        break;
    case PASTE:
        if (!ready(PASTE)) { say("Copy something first"); return; }
        startPaste();
        break;
    case PLACE:
        if (g.step == OUTLINING) { closeOutline(); return; }
        if (g.step == REPLACING || g.step == FILLING || g.locked) g_queued = PLACE;
        else g.locked = true;
        break;
    case PREFABS: PrefabMenu::open(); break;
    case STACK: startStack(); break;
    case REPLACE: startReplace(); break;
    case FILL: startFill(); break;
    case STYLE: g.style = (Region::FillStyle)((g.style + 1) % Region::FILL_STYLES); break;
    case EMPTY:
        if (!ready(EMPTY)) { say("Ground takes the top block, not the empty space"); return; }
        g.onlyEmpty = !g.onlyEmpty;
        break;
    case MORE: g.more = !g.more; g_focus = 0; break;
    case GAP_LESS: g.gap = std::max(g.gap - 1, 0); break;
    case GAP_MORE: g.gap = std::min(g.gap + 1, MAX_GAP); break;
    case THIS: case WITH: g.pick = a; break;
    case UNLOCK: g.locked = false; break;
    case TURN: case FLIP: rotateOrFlip(a == TURN); break;
    case AIR: g.air = !g.air; break;
    case AGAIN: g.again = !g.again; break;
    case MOVE: g.whole = !g.whole; break;
    case OUT: case IN:
        if (g.step == PASTING) g.locked = true;   // moved by hand: it stops following
        nudge(a == OUT ? 1 : -1);
        break;
    default: g_queued = a; break;
    }
    click();
}

void hold(int a, bool down, Source by) {
    int& held = g.held[a == IN];
    if (!down) { held &= ~(1 << by); return; }
    if (held & (1 << by)) return;
    if (live() && shown(a) && (g.step != BOX || g.corners == 2)) {
        held |= 1 << by;
        g_repeat = REPEAT_AFTER;
    }
    press(a);
}

void paste(Region::Clip&& k, const std::string& what) {
    if (!active() || g.step != BOX) return;
    g_clip = std::move(k);
    startPaste();
    say(what);
}

bool offer(const Region::Clip& k, const std::string& what, std::string* why) {
    if (!available()) { *why = "building tools are off"; return false; }
    if (picking() || (active() && g.step != BOX)) { *why = "the player is using the building tools"; return false; }
    if (!active()) enter();
    if (!live()) { *why = "the building tools can't open now"; return false; }
    paste(Region::Clip(k), what);
    return true;
}

void letGo(Source by) { for (int& h : g.held) h &= ~(1 << by); }
void pressNumber(int n) { if (n >= 0 && n < bar().n) press(bar().tool[n]); }
void moveFocus(int by) { g_focus = (g_focus + by + focusStops()) % focusStops(); }
void pressFocus() { press(focused()); }

void tap(const itouch& t) {
    if (!live()) return;
    if (g.step == PASTING || g.step == STACKING) {
        if (g.locked) say(g.step == PASTING ? "Locked. Place it, or Unlock it to aim again" : "Locked. Stack it, or Unlock it to aim again");
        else press(PLACE);
        return;
    }
    const Point3D p = findWorldCoords(t.my, t.mx, FC_DESTROY, REACH);
    if (fwc_result != -1) { say("A creature is in the way"); return; }
    if (p.x == -1 || !Region::loaded({p.x, p.z, p.y, 1, 1, 1})) { say(g.step == OUTLINING ? "No block there. Go closer, or use Point here" : "No block there. Go closer, or use Corner here"); return; }
    if (g.step == REPLACING || g.step == FILLING) { if (pickBlock(p.x, p.z, p.y)) click(); }
    else (g.step == OUTLINING ? addPoint : corner)(p.x, p.z, p.y);
}

void update(float etime) {
    if (!g_on) return;
    if (picking()) {   // the step waits under the picker
        if (World::getWorld->player->dead || hud()->inmenu || !available()) hud()->closePicker();
        return;
    }
    if (!active()) { ended(); return; }   // another tool from the wheel, or a photo, ends it too
    g_roomy = barFits(barOf(kSelectBar));
    PrefabMenu::update();
    const int a = g_queued;
    g_queued = -1;
    if (a == CLEAR) clear();
    else if (a == REPAINT) repaint();
    else if (a == COPY || a == CUT) copy(a == CUT);
    else if (a == PLACE) {
        if (g.step == PASTING) place();
        else if (g.step == STACKING) stack();
        else if (g.step == REPLACING) replace();
        else if (g.step == FILLING) fill();
    } else if (a == UNDO || a == REDO) {
        RegionUndo::press(a == REDO);
        if (g.step == STACKING && !g_queued && readSource()) BuildGhost::set(g_source);   // the preview is of what is there
    }
    if (g.step == PASTING && !g.locked) follow();
    if (g.step == STACKING && !g.locked) aimStack();
    if (g.step == OUTLINING) {
        g.fits = outlineFits();
        g.labelOk = false;
        if (g.points.empty()) return;
        const Point& p = g.points[0];
        g.labelOk = WorldToScreen().at(p.x + 0.5, p.y + 1, p.z + 0.5, &g.labelX, &g.labelY);
        return;
    }
    if (g.step != PASTING && !g.corners) return;
    const int dir = (g.held[0] != 0) - (g.held[1] != 0);
    if (g.held[0] || g.held[1]) {   // the side stays the one it was while a button is held
        g_repeat -= etime;
        if (g_repeat <= 0) {
            g_repeat += REPEAT_EVERY;
            nudge(dir);
        }
    } else g.side = lookedAt();
    const Region::Box b = g.step == STACKING ? stackSpan() : current();
    g.fits = g.step != PASTING && g.step != STACKING ? !tooBig() : Region::fits(b, NULL);
    g.labelOk = WorldToScreen().at(b.x + b.nx * 0.5, b.y + b.ny, b.z + b.nz * 0.5, &g.labelX, &g.labelY);
}

}  // namespace BuildTools
