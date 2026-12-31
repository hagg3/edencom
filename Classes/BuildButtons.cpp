// BuildButtons.cpp - the building tools' buttons: what each says, where it is, hitting and drawing it. See BuildTools.h.
#include "BuildToolsState.h"
#include "ActiveInput.h"
#include "BlockRegistry.h"
#include "GLWidgets.h"
#include "GLWidgetsInternal.h"
#include "Hotbar.h"
#include "Hud.h"
#include "PrefabMenu.h"
#include "RegionUndo.h"
#include "Renderer.h"
#include "ToolWheel.h"
#include "UIIcons.h"
#include "World.h"
#include "eden_settings.h"
#include <algorithm>
#include <cmath>

extern float SCREEN_WIDTH;
extern float eden_key_hints, eden_gamepad_hints;   // Settings.cpp
extern bool DEV_TOOLS_ALLOWED, FLY_ALLOWED, FLY_MODE, CROUCH_ENABLED;
extern CGRect padbounds;                     // Joystick.cpp

namespace BuildTools {

namespace {

using namespace GLW;

const State& g = state();

const Color kPlate = rgb(0x000000, 0.65f);   // behind words over the world

std::string nameOfBlock(const Block& b) {
    if (!b.type) return "?";
    if (hud_picker_is_mod(b.type)) return Hotbar::label(HotbarSlot::modBlock(Hud::modCellName(b.type), b.paint));
    const char* mod = b.type >= BlockRegistry::FIRST_LOCAL ? BlockRegistry::nameOf(b.type) : NULL;
    const int t = b.type >= TYPE_STONE_RAMP1 && b.type <= TYPE_ICE_SIDE4 ? b.type & ~3 : b.type;   // not which way it faces
    std::string n = Hotbar::label(mod ? HotbarSlot::modBlock(mod) : HotbarSlot::block(t));
    if (t != b.type || isRampBase(t)) if (n.size() > 2 && n.compare(n.size() - 2, 2, " 1") == 0) n.resize(n.size() - 2);
    if (b.paint) n += strf(" (colour %d)", b.paint);
    return n;
}

std::string nameOf(int a) {
    if (g.step == STACKING && (a == OUT || a == IN)) return a == OUT ? "Add" : "Remove";
    switch (a) {
    case UNDO: return "Undo";
    case REDO: return "Redo";
    case OUT:  return moving() ? "Away" : "Out";
    case IN:   return moving() ? "Closer" : "In";
    case MOVE: return "Move box";
    case HERE: return g.step == OUTLINING ? "Point here" : "Corner here";
    case POLYGON: return "Polygon";
    case PLACE: return g.step == OUTLINING ? "Close" : g.step == REPLACING ? "Replace" : g.step == FILLING ? "Fill" : !g.locked ? "Lock" : g.step == STACKING ? "Stack" : "Place";
    case STACK: return "Stack";
    case FILL: return "Fill";
    case REPLACE: return "Replace";
    case REPAINT: return "Repaint";
    case PREFABS: return "Prefabs";
    case MORE: return g.more ? "Back" : "More";
    case GAP_LESS: return "Gap -";
    case STYLE: {
        const char* const style[Region::FILL_STYLES] = {"Solid", "Hollow", "Walls", "Ground"};
        return std::string("Style: ") + style[g.style];
    }
    case EMPTY: return "Only empty";
    case GAP_MORE: return "Gap +";
    case THIS: return "This: " + nameOfBlock(g.from);
    case WITH: return "With: " + nameOfBlock(g.to);
    case COPY: return "Copy";
    case CUT: return "Cut";
    case PASTE: return "Paste";
    case CLEAR: return "Clear";
    case TURN: return "Rotate";
    case FLIP: return "Flip";
    case AIR: return "Skip air";
    case AGAIN: return "Place again";
    case BLOCK: return "Block";
    case UNLOCK: return "Unlock";
    default:   return g.step == OUTLINING ? "Cancel" : "Done";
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

WordSheet& words() { static WordSheet w; return w; }

bool byTouch() { return eden_touch_controls_shown() != 0; }
bool byPad() { return eden_pad_in_use() != 0; }
// The key or controller button that does it, by the live binding; 0 or less = none to show. `b` is the toolbar it is on.
int codeOf(int a, const Bar& b, bool underFocus) {
    if (byTouch()) return -1;
    if (byPad()) {
        if (eden_gamepad_hints == 0) return -1;
        const char* act = underFocus ? "toolMenu" : a == HERE || (a == PLACE && g.step != OUTLINING) ? "use" : a == OUT ? "chat" : a == IN ? "fireTool" :
                          a == MOVE || a == TURN ? "cameraView" : a == UNDO ? "pickBlock" : NULL;
        return act ? eden_padbind_get(eden_padbind_index(act)) : -1;
    }
    if (eden_key_hints == 0) return -1;
    std::string act = a == HERE ? "use" : a == OUT ? "toolsOut" : a == IN ? "toolsIn" : a == MOVE ? "toolsMove" :
                      a == UNDO ? "toolsUndo" : a == REDO ? "toolsRedo" :
                      a == PLACE ? "toolsPlace" : a == POLYGON ? "toolsPolygon" : a == TURN ? "toolsTurn" : a == FLIP ? "toolsFlip" : a == DONE && g.step == BOX ? "buildTools" : "";
    if (act.empty()) for (int i = 0; i < b.n; i++) if (b.tool[i] == a) act = "hotbar" + std::to_string(i + 1);
    const int code = eden_keybind_get(eden_keybind_index(act.c_str()));
    return code > 0 ? code : -1;
}
float hintRoom(int a, const Bar& b) {   // on a controller the highlight brings its button along: the room is there before it comes
    const int code = codeOf(a, b, false), focus = byPad() && eden_gamepad_hints != 0 && a != HERE && (a != PLACE || g.step == OUTLINING) ? eden_padbind_get(eden_padbind_index("toolMenu")) : -1;
    const float w = std::max(code >= 0 ? hintButtonWidth(code, byPad()) : 0, focus >= 0 ? hintButtonWidth(focus, true) : 0);
    return w > 0 ? w + osPt(4) : 0;
}
float wide(int a, const Bar& b) { return hintRoom(a, b) + words().width(nameOf(a)); }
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

}  // namespace

bool barFits(const Bar& b) {
    float lo, hi, all = -osPt(4);
    barSpan(&lo, &hi);
    for (int i = 0; i < b.n; i++) all += osPt(4) + toolWidth(b.tool[i], b);
    return all <= hi - lo;
}

namespace {

struct Caption { std::string pre, post; int code = -1; };   // "Corner 1: tap a block, or": a controller's has a picture in it
Caption caption() {
    Caption c;
    if (g.step == REPLACING) {
        const char* which = g.pick == THIS ? "This" : "With";
        if (byPad()) {
            c.code = eden_padbind_get(eden_padbind_index("mine"));
            c.pre = c.code >= 0 ? "Press" : "Aim at a block";
            c.post = std::string("on a block to set ") + which;
        } else c.pre = std::string(byTouch() ? "Tap" : "Click") + " a block to set " + which;
        return c;
    }
    if (g.step == FILLING) {
        if (byPad()) {
            c.code = eden_padbind_get(eden_padbind_index("mine"));
            c.pre = c.code >= 0 ? "Press" : "Aim at a block";
            c.post = "on a block to fill with it";
        } else c.pre = byTouch() ? "Tap a block to fill with it" : "Click a block to fill with it";
        return c;
    }
    if (g.step != BOX && g.step != OUTLINING) {
        if (g.locked) { c.pre = g.step == PASTING ? "Locked: nudge it, then Place" : "Locked: add or remove, then Stack"; return c; }
        if (byPad()) c.code = eden_padbind_get(eden_padbind_index("mine"));
        c.pre = byTouch() ? "Aim, then tap" : !byPad() ? "Aim, then click" : c.code >= 0 ? "Aim and press" : "Aim, then";
        c.post = g.step == STACKING ? "to lock the way" : "to lock it";
        return c;
    }
    if (points() == MAX_POINTS) { c.pre = strf("%d points, the most: Close it", MAX_POINTS); return c; }
    const std::string step = g.step == OUTLINING ? strf("Point %d: ", points() + 1) : g.corners == 0 ? "Corner 1: " : g.corners == 1 ? "Corner 2: " : "New box: ";
    if (byPad()) {
        c.code = eden_padbind_get(eden_padbind_index("mine"));
        c.pre = step + (c.code >= 0 ? "aim and press" : "aim at a block");
        c.post = "or";
    } else c.pre = step + (byTouch() ? "tap a block, or" : "click a block, or");
    return c;
}
float captionWidth(const Caption& c) {
    return words().width(c.pre) + (c.code >= 0 ? hintButtonWidth(c.code, true) + osPt(8) : 0) +
           (c.post.empty() ? 0 : words().width(c.post) + (c.code >= 0 ? 0 : osPt(4)));
}

struct Layout {
    CGRect b[ACTIONS];
    CGPoint side, caption;   // "This side": its centre and top. The bottom caption: its left and middle
    float bottom, top;       // the tops of the bottom group and the bottom of the toolbar: what is between is the box's label's
    float left, right;       // the toolbar's ends
};

// The toolbar right of the gear; Undo, Redo and the nudges down the right edge, two across where one column would reach
// Jump; Corner here and Polygon at the bottom; the block under the flag, where the size button is in play.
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
    L.b[BLOCK] = CGRectMake(h->rtools.origin.x, h->rtools.origin.y - 50, h->rtools.size.width, h->rtools.size.height);

    const bool icons = byTouch();
    const float bh = icons ? std::max(touchFloor(), osPt(38)) : osPt(26), capH = osPt(18);
    float bw = std::max(words().width("This side"), words().width("Whole box"));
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
    const float hereW = wide(HERE, tools) + osPt(20), hw = hereW + (g.step == BOX ? gap + wide(POLYGON, tools) + osPt(20) : 0), cw = captionWidth(c), textH = words().height(), by = s.origin.y + edge;
    if (g.step != BOX && g.step != OUTLINING) {   // no Corner here
        L.caption = CGPointMake(floorf(std::max(bl, std::min(SCREEN_WIDTH * 0.5f - cw * 0.5f, br - cw))), by + barH * 0.5f);
        L.bottom = by + barH;
        return L;
    }
    const bool beside = cw + 2 * gap + hw <= br - bl;
    const float group = beside ? cw + 2 * gap + hw : std::max(cw, hw);
    const float gx = floorf(std::max(bl, std::min(SCREEN_WIDTH * 0.5f - group * 0.5f, br - group)));
    L.b[HERE] = CGRectMake(beside ? gx + cw + 2 * gap : gx + (group - hw) * 0.5f, by, hereW, barH);
    L.b[POLYGON] = CGRectMake(L.b[HERE].origin.x + hereW + gap, by, hw - hereW - gap, barH);
    L.caption = CGPointMake(beside ? gx : gx + (group - cw) * 0.5f, beside ? by + barH * 0.5f : by + barH + gap + textH * 0.5f);
    L.bottom = beside ? by + barH : by + barH + gap + textH;
    return L;
}

// The rectangles go into `under`, the words into words(), a draw each for all of them; the pictures are drawn at once.
FillBatch under;

void plate(int a, const CGRect& r, const Bar& tools) {
    const bool on = ready(a), icons = byTouch() && a <= MOVE;
    const std::string text = nameOf(a);
    const float wide = words().width(text), cx = r.origin.x + r.size.width * 0.5f, cy = r.origin.y + r.size.height * 0.5f;
    const int code = icons ? -1 : codeOf(a, tools, a == focused());
    const float hint = code >= 0 ? hintButtonWidth(code, byPad()) + osPt(4) : 0;
    const float x = cx - (hint + wide) * 0.5f;
    const bool down = on && (touched() == a || (a <= IN && a >= OUT && g.held[a == IN]));
    const bool lit = (a == MOVE && g.whole && on) || (a == AIR && !g.air) || (a == AGAIN && g.again) || (a == MORE && g.more) || (a == EMPTY && g.onlyEmpty && on) ||
                     ((a == THIS || a == WITH) && g.pick == a), focus = byPad() && focused() == a;
    under.add(r.origin.x, r.origin.y, r.size.width, r.size.height, rgb(down ? 0x000000 : (a == DONE && g.step != OUTLINING) || a == PLACE ? 0x3f5a2a : 0x2c2b2b, 0.85f));
    under.border(r, keyline(focus ? 2.5f : 1.5f), rgb(focus ? 0xffffff : lit ? 0x89c31f : 0x646464));
    if (code >= 0) addHintFrame(under, code, byPad(), x, cy);
    debugRecord(text.c_str(), r);
}
void face(int a, const CGRect& r, const Bar& tools) {   // what is on it
    const bool icons = byTouch() && a <= MOVE;
    const Color ink = ready(a) ? kWhite : rgb(0x8a8a8a);
    const std::string text = nameOf(a);
    const float wide = words().width(text), high = words().height(), cx = r.origin.x + r.size.width * 0.5f, cy = r.origin.y + r.size.height * 0.5f;
    if (icons) {
        const float side = osPt(15), all = side + high, top = cy + all * 0.5f;
        icon(iconOf(a), CGRectMake(cx - side * 0.5f, top - side, side, side), ink, a == UNDO);
        words().draw(text, cx - wide * 0.5f, top - side, ink);
        return;
    }
    const int code = codeOf(a, tools, a == focused());
    const float hint = code >= 0 ? hintButtonWidth(code, byPad()) + osPt(4) : 0;
    const float x = cx - (hint + wide) * 0.5f;
    if (code >= 0 && byPad()) drawHintButton(code, true, x, cy, ink);
    else if (code >= 0) {
        const std::string key = eden_keybind_code_label(code);
        words().draw(key, x + (hint - osPt(4) - words().width(key)) * 0.5f, cy + high * 0.5f, kWhite);
    }
    words().draw(text, x + hint, cy + high * 0.5f, ink);
}

// The tools' block in its colour; with a keyboard, the block picker's key in its corner.
void blockButton(const CGRect& r) {
    const bool focus = byPad() && focused() == BLOCK;
    FillBatch plate;
    plate.add(r.origin.x, r.origin.y, r.size.width, r.size.height, rgb(touched() == BLOCK ? 0x000000 : 0x2c2b2b, 0.85f));
    plate.border(r, keyline(focus ? 2.5f : 1.5f), rgb(focus ? 0xffffff : picking() ? 0x89c31f : 0x646464));
    plate.flush();
    const Block b = block();
    const char* mod = hud_picker_is_mod(b.type) || b.type < BlockRegistry::FIRST_LOCAL ? NULL : BlockRegistry::nameOf(b.type);
    const HotbarSlot slot = hud_picker_is_mod(b.type) ? HotbarSlot::modBlock(Hud::modCellName(b.type), b.paint) :
                            mod ? HotbarSlot::modBlock(mod, b.paint) : b.type > 0 ? HotbarSlot::block(b.type, b.paint) : HotbarSlot();
    const float in = osPt(7);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    Hud::drawSlotIcon(slot, CGRectMake(r.origin.x + in, r.origin.y + in, r.size.width - 2 * in, r.size.height - 2 * in));
    const int key = byTouch() || byPad() || eden_key_hints == 0 || picking() ? 0 : eden_keybind_get(eden_keybind_index("blockPicker"));
    if (key > 0) {
        const Label& t = hintLabel(eden_keybind_code_label(key));
        t.drawShadowed(r.origin.x + r.size.width - t.width() - 2, r.origin.y + t.height() + 1, kWhite, rgb(0x000000));
    }
    Pen::textured(true);
    Pen::color(1, 1, 1, 1);
    debugRecord("Block", r);
}

void tag(const std::string& s, const Layout& L) {   // the box's size, on its top or as near as the buttons leave room
    const CGRect area = safeRect();
    const float high = words().height(), w = words().width(s) + osPt(10), h = high + osPt(4), gap = osPt(4);
    const float x0 = area.origin.x + gap, x1 = std::min(L.b[UNDO].origin.x, L.b[OUT].origin.x) - gap - w;
    const float y0 = L.bottom + gap, y1 = L.top - gap - h;
    const float x = std::max(x0, std::min(g.labelOk ? g.labelX - w * 0.5f : (x0 + x1) * 0.5f, x1));
    const float y = std::max(y0, std::min(g.labelOk ? g.labelY + gap : y1, y1));
    under.add(x, y, w, h, kPlate);
    words().draw(s, x + osPt(5), y + osPt(2) + high, g.fits ? kWhite : rgb(0xff8a75));
}

}  // namespace

CGRect buttonRect(int a) {
    if (!inMode() || hud()->inmenu || a < 0 || a >= ACTIONS || !shown(a) || (picking() && a != BLOCK)) return CGRectMake(0, 0, 0, 0);
    return layout().b[a];
}

int hit(float x, float y) {
    if (!inMode() || hud()->inmenu) return -1;
    const Layout L = layout();
    const float slop = osPt(2);   // half the gap
    for (int a = 0; a < ACTIONS; a++) {
        if (!shown(a) || (picking() && a != BLOCK)) continue;
        const CGRect& r = L.b[a];
        if (x >= r.origin.x - slop && x < r.origin.x + r.size.width + slop && y >= r.origin.y - slop && y < r.origin.y + r.size.height + slop) return a;
    }
    return -1;
}

void render() {
    if (!inMode() || hud()->inmenu || PrefabMenu::isOpen()) return;
    const Layout L = layout();
    if (picking()) { blockButton(L.b[BLOCK]); return; }   // the picker is over the rest
    const auto behind = [](float x, float yMid, float w, float h) {   // white words must read on sky and snow
        under.add(x - osPt(5), yMid - h * 0.5f, w + osPt(10), h, kPlate);
    };
    const Bar tools = bar();
    const auto each = [&](void (*part)(int, const CGRect&, const Bar&)) {
        for (int a = 0; a < ACTIONS; a++) if (a != BLOCK && shown(a) && ((a != HERE && a != POLYGON) || !ToolWheel::isOpen())) part(a, L.b[a], tools);
    };
    each(plate);
    if (g.step == BOX || g.step == STACKING) {
        const std::string side = g.step == STACKING ? "Copies" : g.whole ? "Whole box" : "This side";
        const float w = words().width(side), h = words().height();
        behind(L.side.x - w * 0.5f, L.side.y - h * 0.5f, w, h);
        words().draw(side, L.side.x - w * 0.5f, L.side.y, g.corners == 2 ? kWhite : rgb(0xb0b0b0));
    }
    const Caption c = caption();
    const bool captioned = !ToolWheel::isOpen();   // the wheel's own hints go there
    float cx = L.caption.x;
    if (captioned) {
        const float h = words().height();
        behind(cx, L.caption.y, captionWidth(c), std::max(h + osPt(4), c.code >= 0 ? padGlyphSize() + osPt(4) : 0));
        words().draw(c.pre, cx, L.caption.y + h * 0.5f, kWhite);
        cx += words().width(c.pre) + osPt(4);
        words().draw(c.post, cx + (c.code >= 0 ? hintButtonWidth(c.code, true) + osPt(4) : 0), L.caption.y + h * 0.5f, kWhite);
    }
    if (g.step == OUTLINING && points() && (!g.fits || points() > 2))
        tag(!g.fits ? "Too big" : byPad() ? "Point here to close" : byTouch() ? "Tap to close" : "Click to close", L);
    const Region::Box& b = g.step == PASTING ? g.paste : g.box;
    const bool aimed = g.step == PASTING || g.step == STACKING;
    const char* more = aimed ? (!g.fits ? ": doesn't fit here" : g.locked ? ": locked" : "") : g.fits ? "" : ": too big";
    if (g.step == STACKING) tag(strf("%d %s, gap %d%s", g.copies, g.copies == 1 ? "copy" : "copies", g.gap, more), L);
    else if (g.step == PASTING || (g.corners == 2 && g.step != OUTLINING)) tag(strf("%d x %d x %d%s", b.nx, b.nz, b.ny, more), L);
    under.flush();
    Pen::color(1, 1, 1, 1);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    Pen::textured(true);
    each(face);
    if (captioned && c.code >= 0) drawHintButton(c.code, true, cx, L.caption.y, kWhite);
    if (byPad() && eden_gamepad_hints != 0) {
        const float mid = L.top + L.b[DONE].size.height * 0.5f;
        const int prev = eden_padbind_get(eden_padbind_index("hotbarPrev")), next = eden_padbind_get(eden_padbind_index("hotbarNext"));
        if (prev >= 0) drawHintButton(prev, true, L.left - osPt(4) - hintButtonWidth(prev, true), mid, kWhite);
        if (next >= 0) drawHintButton(next, true, L.right + osPt(4), mid, kWhite);
    }
    words().flush();
    blockButton(L.b[BLOCK]);
    Toast::setLift(L.bottom - safeRect().origin.y);
    Pen::textured(true);
    Pen::color(1, 1, 1, 1);
}

}  // namespace BuildTools
