//
//  GLWidgetsFocus.cpp
//  Keyboard/gamepad focus and mouse hover.
//
//  Split out of GLWidgets.cpp (CUT.13): a pure move. Shared file-scope state is declared in GLWidgetsInternal.h.
//

#include "GLWidgets.h"
#include "Graphics.h"
#include "Globals.h"
#include "Util.h"
#include "Input.h"
#include "Resources.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "GLWidgetsInternal.h"
#include "ActiveInput.h"
#include "eden_settings.h"
#include <map>


extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
extern "C" float eden_ui_raster_density(void);   // port/src/seam/DisplayProfile.cpp
extern "C" unsigned eden_ui_raster_generation(void);   // UI.2, same file
extern "C" void eden_input_pointer_event(int phase, int identity, float x, float y);   // port/src/seam/Input.cpp (y DOWN)

namespace GLW {

const void* s_focusGroup = NULL;
TextField* s_focused = NULL;
// --- Focus + hover (UX.7) -------------------------------------------------------------------
// See GLWidgets.h. Two lists: s_col is being collected by this frame's render() calls, s_cur is what
// the last frame drew and what the keys act on. frame() swaps them once a frame.
namespace {
struct FItem {
    const void* obj; int sub, kind; CGRect r; bool sel;
    float ax, bx;                 // slider: the x of a "less" and a "more" tap
    const void* group;            // members of one group share a Tab stop
    ScrollView* sv;               // the list it scrolls with, if any
    float cutTop, cutBottom;      // how much of it the list's edges hide (r is what shows)
    float cx() const { return r.origin.x + r.size.width * 0.5f; }
    float cy() const { return r.origin.y + r.size.height * 0.5f; }
};
struct FHint { int code; bool shown; std::string label; const void* press; };
struct FScroll { ScrollView* sv; bool up, down, rail; };   // rail: an IconRail's tiles, not a list
struct FList {
    const void* owner; const Button* def; const void* first; bool keys;
    bool silent;                  // the screen plays its own button sounds
    bool (*side)(int, const void*);
    std::vector<FItem> items; std::vector<FScroll> svs; std::vector<FHint> hints; size_t svMark;
    FList() : owner(NULL), def(NULL), first(NULL), keys(false), silent(false), side(NULL), svMark(0) {}
    void reset(const void* o, const Button* d, bool k, const void* f = NULL) { owner = o; def = d; first = f; keys = k; silent = false; side = NULL; items.clear(); svs.clear(); hints.clear(); svMark = 0; }
};
FList s_col, s_cur;
const void* s_fObj = NULL;        // the focused control (obj + sub), NULL = none
int   s_fSub = 0;
bool  s_ring = false;
std::vector<int> s_keys;          // queued by key(), acted on in frame()
int   s_tapFrames = 0;            // > 0: a synthetic tap is down; its release is that many frames away
float s_tapX = 0, s_tapY = 0;
ScrollView* s_pendSv = NULL;      // a scroll was asked for: next frame focus what it brought into view
int   s_pendDir = 0;
const void* s_pendObj = NULL;     // scrolled into view to be focused: next frame, where it is then
int   s_pendSub = 0;
bool  s_pendSelect = false;
int   s_pendTab = 0;              // a tab step that had to scroll its rail first: again next frame
const void* s_owner = NULL;       // the screen the focus belongs to
CGRect s_fRect;                   // where the focused control was last frame, and its list: if it goes away the
const ScrollView* s_fSv = NULL;   // highlight takes the nearest one there
bool   s_wantOn = false;          // a controller's highlight starts on the control in this rect
CGRect s_want;
struct FLeft { const void* owner; const void* obj; int sub; CGRect r; };
std::vector<FLeft> s_left;        // the screens under this one and what opened the next: highlighted on the way back
bool  s_hintsDue = false;         // a screen() call since the last drawHints()
bool  s_hintsUnder = false;       // hintsUnder(): the bar goes under s_hintPanel
CGRect s_hintPanel, s_hintBar;
bool  s_ptrOk = false;
float s_px = 0, s_py = 0;
int   s_dbgRings = 0, s_dbgHovers = 0;
const int kFocusTouch = -24;      // a synthetic identity (negative = not a real finger), unused elsewhere
const Color kFocusRing = { 0x5b/255.0f, 0x8d/255.0f, 0x02/255.0f, 1.0f };   // --eden-green-700

// Focus works on a pointer profile, and on any profile while a pad is in use.
bool focusInput() { return touchFloor() <= 0.0f || eden_pad_in_use(); }

// Drawn under the owner that was on top last frame: the only controls that take input.
bool interactiveNow() { return s_col.owner && s_col.owner == s_cur.owner && focusInput(); }

const FItem* findItem(const void* obj, int sub) {
    for (size_t i = 0; i < s_cur.items.size(); i++)
        if (s_cur.items[i].obj == obj && s_cur.items[i].sub == sub) return &s_cur.items[i];
    return NULL;
}
bool canScroll(const ScrollView* sv, bool down) {
    for (size_t i = 0; i < s_cur.svs.size(); i++)
        if (s_cur.svs[i].sv == sv) return down ? s_cur.svs[i].down : s_cur.svs[i].up;
    return false;
}
void tapAt(float x, float y) {
    s_tapX = x; s_tapY = y;
    s_tapFrames = 2;              // >= 1 engine tick between the edges, with a frame of slack
    eden_input_pointer_event(0, kFocusTouch, x, SCREEN_HEIGHT - y);
}
void tapItem(const FItem& it) { tapAt(it.cx(), it.cy()); }

// `selectRows`: an arrow landing on a list row also selects it (a tap); Tab only moves the ring.
// A control cut off by its list's edge is scrolled whole into view first, and tapped a frame later: a tap must not
// go down on a list that then moves.
void setFocus(const FItem& it, bool selectRows, bool reveal = true) {
    if (s_focused && (const void*)s_focused != it.obj) s_focused->blur();
    s_fObj = it.obj; s_fSub = it.sub; s_ring = true;
    if (reveal && it.sv && (it.cutTop > 0.5f) != (it.cutBottom > 0.5f)) {
        const float margin = it.kind == FI_ROW ? 0.0f : osPt(6);   // of the row the control sits in
        if (it.sv->scrollPoints(it.cutTop > 0.5f ? -it.cutTop - margin : it.cutBottom + margin)) {
            s_pendObj = it.obj; s_pendSub = it.sub; s_pendSelect = selectRows;
            return;
        }
    }
    if (it.kind == FI_FIELD) {   // the screen focuses it; with a pad only A does, or passing by would raise a phone's keyboard
        if ((const void*)s_focused != it.obj && !eden_pad_in_use()) tapItem(it);
    }
    else if (it.kind == FI_ROW && selectRows && !it.sel) tapItem(it);   // a tap on the selected row would open it
}

// The Tab order: lines top to bottom (two controls share a line when their centres are within half
// the smaller height), left to right inside a line; a group appears once, where its first member is,
// and is entered at its selected member.
void buildStops(std::vector<int>* stops) {
    const std::vector<FItem>& it = s_cur.items;
    std::vector<int> ord(it.size());
    for (size_t i = 0; i < ord.size(); i++) ord[i] = (int)i;
    std::stable_sort(ord.begin(), ord.end(), [&](int a, int b) { return it[a].cy() > it[b].cy(); });
    for (size_t a = 0; a < ord.size();) {
        size_t b = a + 1;
        while (b < ord.size() && it[ord[a]].cy() - it[ord[b]].cy() <=
               0.5f * std::min((float)it[ord[a]].r.size.height, (float)it[ord[b]].r.size.height)) b++;
        std::stable_sort(ord.begin() + a, ord.begin() + b, [&](int x, int y) { return it[x].r.origin.x < it[y].r.origin.x; });
        a = b;
    }
    stops->clear();
    for (size_t i = 0; i < ord.size(); i++) {
        const FItem& f = it[ord[i]];
        if (!f.group) { stops->push_back(ord[i]); continue; }
        bool seen = false;
        for (size_t j = 0; j < i && !seen; j++) seen = it[ord[j]].group == f.group;
        if (seen) continue;
        int rep = ord[i];
        for (size_t j = i; j < ord.size(); j++) if (it[ord[j]].group == f.group && it[ord[j]].sel) { rep = ord[j]; break; }
        stops->push_back(rep);
    }
}

void scrollList(ScrollView* sv, bool down) {
    sv->scrollBy(down ? 1.0f : -1.0f);
    s_pendSv = sv; s_pendDir = down ? 1 : -1;
}

void tabMove(const FItem* cur, int dir) {
    std::vector<int> stops;
    buildStops(&stops);
    const int n = (int)stops.size();
    if (n == 0) return;
    int at = -1;
    for (int i = 0; cur && i < n && at < 0; i++) {
        const FItem& s = s_cur.items[stops[i]];
        if ((cur->group && s.group == cur->group) || (s.obj == cur->obj && s.sub == cur->sub)) at = i;
    }
    const int next = at < 0 ? (dir > 0 ? 0 : n - 1) : (at + dir + n) % n;
    const FItem& nx = s_cur.items[stops[next]];
    // Leaving a scrolled page of controls (Settings) with more to show that way: show it instead.
    if (cur && at >= 0 && cur->sv && cur->kind != FI_ROW && cur->kind != FI_TAB && nx.sv != cur->sv && canScroll(cur->sv, dir > 0)) {
        scrollList(cur->sv, dir > 0);
        return;
    }
    setFocus(nx, false);
}

// The nearest control in direction k; `sv` non-NULL keeps the search inside that list.
const FItem* pick(const FItem* cur, int k, const ScrollView* sv) {
    const bool vert = (k == Focus::K_UP || k == Focus::K_DOWN);
    const FItem* best = NULL;
    float bestScore = 0.0f;
    for (size_t i = 0; i < s_cur.items.size(); i++) {
        const FItem& f = s_cur.items[i];
        if (f.obj == cur->obj && f.sub == cur->sub) continue;
        if (sv && f.sv != sv) continue;
        const float d = k == Focus::K_DOWN ? cur->cy() - f.cy() : k == Focus::K_UP ? f.cy() - cur->cy()
                      : k == Focus::K_LEFT ? cur->cx() - f.cx() : f.cx() - cur->cx();
        if (d <= 1.0f) continue;
        float gap, off;
        if (vert) {
            gap = std::max((float)cur->r.origin.x, (float)f.r.origin.x) -
                  std::min((float)(cur->r.origin.x + cur->r.size.width), (float)(f.r.origin.x + f.r.size.width));
            off = std::fabs(cur->cx() - f.cx());
        } else {
            gap = std::max((float)cur->r.origin.y, (float)f.r.origin.y) -
                  std::min((float)(cur->r.origin.y + cur->r.size.height), (float)(f.r.origin.y + f.r.size.height));
            off = std::fabs(cur->cy() - f.cy());
        }
        // In a list, Up and Down take the next line wherever its control sits, and Left and Right stay on the line.
        // Elsewhere a control on the same line comes before a nearer one off it.
        const bool list = cur->sv && f.sv == cur->sv;
        if (list && !vert && gap >= 0.0f) continue;
        const float score = d + (list && vert ? 0.01f : vert ? 3.0f : 6.0f) * std::max(0.0f, gap) + 0.01f * off + (vert || gap < 0.0f ? 0.0f : 1000.0f);
        if (!best || score < bestScore) { best = &f; bestScore = score; }
    }
    return best;
}

void arrowMove(const FItem* cur, int k) {
    const bool vert = (k == Focus::K_UP || k == Focus::K_DOWN);
    if (!cur) {
        // Nothing focused: Up/Down start from the list's selected row (so they move the selection at
        // once), or take its first row; with no list, the first stop.
        const FItem* sel = NULL; const FItem* top = NULL;
        for (size_t i = 0; vert && i < s_cur.items.size(); i++) {
            const FItem& f = s_cur.items[i];
            if (f.kind != FI_ROW) continue;
            if (f.sel && !sel) sel = &f;
            if (!top || f.cy() > top->cy()) top = &f;
        }
        if (sel) cur = sel;
        else if (top) { setFocus(*top, true); return; }
        else { tabMove(NULL, 1); return; }
    } else if (!vert && cur->kind == FI_SLIDER) {
        tapAt(k == Focus::K_LEFT ? cur->ax : cur->bx, cur->cy());
        return;
    }
    if (cur && !vert && s_cur.side && s_cur.side(k, cur->obj)) return;
    const FItem* best = pick(cur, k, vert ? cur->sv : NULL);
    if (!best && vert && cur->sv) {
        if (canScroll(cur->sv, k == Focus::K_DOWN)) { scrollList(cur->sv, k == Focus::K_DOWN); return; }
        best = pick(cur, k, NULL);          // the list's edge, nothing more to show: leave it
    }
    if (best && best->group && best->group != cur->group)      // a list or a tab strip is entered at its selected member
        for (size_t i = 0; i < s_cur.items.size(); i++)
            if (s_cur.items[i].group == best->group && s_cur.items[i].sel) { best = &s_cur.items[i]; break; }
    if (!best && vert)                      // nothing that way: scroll a page of plain text (About)
        for (size_t i = 0; i < s_cur.svs.size(); i++) {
            const FScroll& s = s_cur.svs[i];
            bool text = !s.rail && (k == Focus::K_DOWN ? s.down : s.up);
            for (size_t j = 0; j < s_cur.items.size() && text; j++) text = s_cur.items[j].sv != s.sv;
            if (text) { s.sv->scrollBy(k == Focus::K_DOWN ? 1.0f : -1.0f); return; }
        }
    if (best) setFocus(*best, true);
    else if (!s_fObj) { s_fObj = cur->obj; s_fSub = cur->sub; s_ring = true; }   // at least show where focus is
}

// LB / RB: the tab beside the selected one, in the screen's topmost tab strip. The highlight stays where it is,
// unless it is on the strip.
void tabStep(int dir) {
    const void* g = NULL;
    float top = 0.0f;
    for (size_t i = 0; i < s_cur.items.size(); i++) {
        const FItem& f = s_cur.items[i];
        if (f.kind == FI_TAB && f.group && (!g || (f.group != g && f.cy() > top + 1.0f))) { g = f.group; top = f.cy(); }
    }
    std::vector<const FItem*> tabs;         // drawn in order
    int sel = -1;
    for (size_t i = 0; i < s_cur.items.size(); i++) {
        const FItem& f = s_cur.items[i];
        if (f.kind != FI_TAB || !g || f.group != g) continue;
        if (f.sel) sel = (int)tabs.size();
        tabs.push_back(&f);
    }
    if (tabs.empty()) return;
    const int to = sel < 0 ? 0 : sel + dir;
    ScrollView* sv = tabs[0]->sv;
    if (to < 0 || to >= (int)tabs.size()) {
        if (sv && canScroll(sv, dir > 0) && sv->scrollBy((float)dir)) s_pendTab = dir;
        return;
    }
    const FItem& t = *tabs[(size_t)to];
    if (t.sv && (t.cutTop > 0.5f) != (t.cutBottom > 0.5f) && t.sv->scrollPoints(t.cutTop > 0.5f ? -t.cutTop : t.cutBottom)) {
        s_pendTab = dir;
        return;
    }
    const FItem* cur = s_fObj ? findItem(s_fObj, s_fSub) : NULL;
    if (cur && cur->group == g) { s_fObj = t.obj; s_fSub = t.sub; }
    tapItem(t);
}

const FItem* itemIn(CGRect r) {             // the control centred in r; of an option group, the chosen one
    const FItem* best = NULL;
    for (size_t i = 0; i < s_cur.items.size(); i++) {
        const FItem& f = s_cur.items[i];
        if (f.kind != FI_TAB && inRect(r, f.cx(), f.cy()) && (!best || (f.sel && !best->sel))) best = &f;
    }
    return best;
}

// With a pad the ring is there as soon as a screen opens, and it never goes away with its control. Only the
// ring moves: nothing is tapped or selected.
void padFocus() {
    const FItem* it = s_focused ? findItem(s_focused, 0) : NULL;      // the field with the caret
    if (!it && s_wantOn) it = itemIn(s_want);                         // what the screen asked for, or what opened the last one
    if (!it && s_fSv) {                                               // the control went away: the nearest left in its list
        float near = 0.0f;
        for (size_t i = 0; i < s_cur.items.size(); i++) {
            const FItem& f = s_cur.items[i];
            if (f.sv != s_fSv) continue;
            const float d = std::fabs(f.cx() - (s_fRect.origin.x + s_fRect.size.width * 0.5f)) +
                            4.0f * std::fabs(f.cy() - (s_fRect.origin.y + s_fRect.size.height * 0.5f));
            if (!it || d < near) { it = &f; near = d; }
        }
    }
    if (!it && s_cur.first) it = findItem(s_cur.first, 0);
    if (!it && s_cur.def) it = findItem(s_cur.def, 0);
    if (!it) {                                                        // the top of the list, else the first stop
        std::vector<int> stops;
        buildStops(&stops);
        for (size_t i = 0; i < stops.size() && !it; i++) {
            const FItem& f = s_cur.items[stops[i]];
            if (f.sv && f.kind != FI_TAB) it = &f;
        }
        if (!it && !stops.empty()) it = &s_cur.items[stops[0]];
    }
    if (it) { s_fObj = it->obj; s_fSub = it->sub; s_ring = true; }
}

void handleKey(int k) {
    const FItem* cur = s_fObj ? findItem(s_fObj, s_fSub) : NULL;
    const bool own = cur != NULL;                                   // a control with the ring
    if (!cur && s_focused) cur = findItem(s_focused, 0);            // else start from the field with the caret
    switch (k) {
    case Focus::K_TAB:     tabMove(cur, 1); break;
    case Focus::K_BACKTAB: tabMove(cur, -1); break;
    case Focus::K_UP: case Focus::K_DOWN: case Focus::K_LEFT: case Focus::K_RIGHT: arrowMove(cur, k); break;
    case Focus::K_RETURN: {
        const FItem* def = s_cur.def ? findItem(s_cur.def, 0) : NULL;
        if (own && (cur->kind == FI_BUTTON || cur->kind == FI_TAB)) tapItem(*cur);
        else if (def) tapItem(*def);
        else if (own && (cur->kind == FI_TOGGLE || cur->kind == FI_ROW)) tapItem(*cur);
        break;
    }
    case Focus::K_SPACE:
        if (!own || cur->kind == FI_SLIDER) break;
        tapItem(*cur);
        break;
    case Focus::K_PREVTAB: tabStep(-1); break;
    case Focus::K_NEXTTAB: tabStep(1); break;
    case Focus::K_SECOND:
        for (const FHint& h : s_cur.hints)
            if (const FItem* it = h.press ? findItem(h.press, 0) : NULL) {
                if (it->kind == FI_FIELD) { s_fObj = it->obj; s_fSub = it->sub; }   // the caret and the highlight stay together
                tapItem(*it);
                break;
            }
        break;
    default: break;
    }
}
}  // namespace

void focusAdd(const void* obj, int sub, int kind, CGRect r, bool sel, float ax, float bx) {
    if (!s_col.owner || r.size.width <= 0.0f || r.size.height <= 0.0f) return;
    const float y0 = r.origin.y, y1 = r.origin.y + r.size.height;
    if (!clipCut(&r)) return;
    FItem it = { obj, sub, kind, r, sel, ax, bx, s_focusGroup, NULL, y1 - (r.origin.y + r.size.height), r.origin.y - y0 };
    s_col.items.push_back(it);
}

// A ScrollView's render(): everything drawn since the last one, beside its bar and left of it, scrolls
// with it; its rows are one Tab stop.
void focusForget(ScrollView* sv) {
    if (s_pendSv == sv) s_pendSv = NULL;
    if (s_fSv == sv) s_fSv = NULL;
    for (FList* l : { &s_col, &s_cur })
        for (FItem& f : l->items) if (f.sv == sv) f.sv = NULL;
}
void focusGone(const void* p, size_t bytes) {
    const char* o = (const char*)s_fObj;
    if (o && o >= (const char*)p && o < (const char*)p + bytes) s_fObj = NULL;
}
void focusRail(const void* rail, ScrollView* sv, bool up, bool down) {
    if (!s_col.owner) return;
    for (FItem& f : s_col.items) if (f.obj == rail) f.sv = sv;
    s_col.svs.push_back(FScroll{ sv, up, down, true });
}
void focusScroll(ScrollView* sv, CGRect bar, bool up, bool down) {
    if (!s_col.owner) return;
    const float y0 = bar.origin.y, y1 = bar.origin.y + bar.size.height;
    for (size_t i = s_col.svMark; i < s_col.items.size(); i++) {
        FItem& f = s_col.items[i];
        if (f.kind == FI_TAB || f.cy() < y0 || f.cy() > y1 || f.r.origin.x >= bar.origin.x) continue;
        f.sv = sv;
        if (f.kind == FI_ROW && !f.group) f.group = sv;
    }
    s_col.svMark = s_col.items.size();
    FScroll s = { sv, up, down, false };
    s_col.svs.push_back(s);
}

void focusRing(const void* obj, int sub, CGRect r, bool inset) {
    if (!s_ring || obj != s_fObj || sub != s_fSub || !Focus::live() || !interactiveNow()) return;
    const float U = keyline(1);
    if (!inset) r = CGRectMake(r.origin.x - 4*U, r.origin.y - 4*U, r.size.width + 8*U, r.size.height + 8*U);
    border(r, 2*U, kFocusRing);
    s_dbgRings++;
}

bool hoverAt(CGRect drawn, CGRect hitBox) {
    CGRect tip = CGRectMake(s_px - 2.0f, s_py - 2.0f, 4.0f, 4.0f);
    if (!s_ptrOk || !interactiveNow() || !inBox(drawn, hitBox, s_px, s_py) || !clipCut(&tip)) return false;
    s_dbgHovers++;
    return true;
}

void Focus::screen(const void* owner, const Button* defaultButton, bool keys, const void* first) {
    s_col.reset(owner, defaultButton, keys, first);
    s_hintsDue = true;
    s_hintsUnder = false;
}

void Focus::ownSounds() { s_col.silent = true; }

// --- click sounds -------------------------------------------------------------------------
// Watches the touches, before the screen consumes them, against what the last frame drew. A button sounds
// going down and coming up; a toggle sounds its new state; what sits in a list sounds only on a release that
// did not travel, so scrolling is quiet. Controller and keyboard presses arrive as synthetic taps.
void Focus::clickSounds() {
    struct Press { int state; int kind; bool on, listed; CGRect r; float x, y; };   // state: 0 free, 1 down, 2 done
    static Press s_press[MAX_TOUCHES];
    Resources* res = Resources::getResources;
    itouch* touches = Input::getInput()->getTouches();
    for (int i = 0; i < MAX_TOUCHES; i++) {
        const itouch& t = touches[i];
        Press& p = s_press[i];
        if (t.down == M_NONE) { p.state = 0; continue; }
        const bool up = t.down == M_RELEASE;
        if (p.state == 0 || (p.state == 2 && !up)) {
            p.state = 1;
            p.kind = -1;
            const float x = up ? t.ffx : (float)t.mx, y = up ? t.ffy : (float)t.my;
            for (size_t k = s_cur.items.size(); !s_cur.silent && k-- > 0;) {
                const FItem& f = s_cur.items[k];
                if (f.kind == FI_SLIDER || f.kind == FI_FIELD || !inBox(f.r, hitFor(f.r), x, y)) continue;
                p = Press{ 1, f.kind, f.sel, f.sv != NULL, f.r, x, y };
                if (!up && !p.listed && p.kind != FI_TOGGLE) res->playSound(S_MENU_BUTTON_PRESS);
                break;
            }
        }
        if (!up || p.state != 1) continue;
        p.state = 2;
        if (p.kind < 0 || !inBox(p.r, hitFor(p.r), t.mx, t.my)) continue;
        if (p.listed && std::hypot(t.mx - p.x, t.my - p.y) > osPt(8)) continue;
        if (p.kind == FI_TOGGLE) res->playSound(p.on ? S_SWITCH_TOGGLE_OFF : S_SWITCH_TOGGLE_ON);
        else res->playSound(p.listed ? S_MENU_BUTTON_PRESS : S_MENU_BUTTON_RELEASE);
    }
}

// --- the hint bar ---------------------------------------------------------------------------
void Focus::hint(int code, const char* label, const void* press) { s_col.hints.push_back(FHint{ code, label != NULL, label ? label : "", press }); }
void Focus::hintsUnder(CGRect panel) { s_hintsUnder = true; s_hintPanel = panel; }
CGRect Focus::hintBar() { return s_hintBar; }
float hintBarHeight() { return padGlyphSize() + 2.0f * osPt(3); }

namespace {
struct Hint { int code, code2; const char* label; };   // code: EDEN_PAD_NONE = words alone; code2: a pair (LB RB), or EDEN_PAD_NONE

// What the pad does on the screen `l` holds, the most useful first.
void hintList(const FList& l, std::vector<Hint>* out) {
    const auto name = [&](int code, const char* usual) {
        for (const FHint& h : l.hints) if (h.code == code) return h.shown ? h.label.c_str() : (const char*)NULL;
        return usual;
    };
    const auto add = [&](int code, int code2, const char* label) { if (label) out->push_back(Hint{ code, code2, label }); };
    bool slider = false;
    int tabs = 0;
    const void* strip = NULL;
    for (const FItem& f : l.items) {
        if (f.obj == s_fObj && f.sub == s_fSub) slider = f.kind == FI_SLIDER;
        if (f.kind == FI_TAB && f.group && (!strip || f.group == strip)) { strip = f.group; tabs++; }
    }
    if (s_focused && !eden_screen_keyboard()) add(EDEN_PAD_NONE, EDEN_PAD_NONE, "Use a keyboard to type");
    else if (slider) add(Focus::PAD_LEFT, Focus::PAD_RIGHT, "Change");
    else if (!l.items.empty()) add(Focus::PAD_A, EDEN_PAD_NONE, name(Focus::PAD_A, "Select"));
    add(Focus::PAD_B, EDEN_PAD_NONE, name(Focus::PAD_B, "Back"));
    add(Focus::PAD_LB, Focus::PAD_RB, name(Focus::PAD_LB, tabs > 1 ? "Tabs" : NULL));
    for (const FHint& h : l.hints) {
        if (h.code == Focus::PAD_A || h.code == Focus::PAD_B || h.code == Focus::PAD_LB) continue;
        bool can = h.press == NULL;
        for (size_t i = 0; i < l.items.size() && !can; i++) can = l.items[i].obj == h.press;
        if (can && h.shown) add(h.code, EDEN_PAD_NONE, h.label.c_str());
    }
}
}  // namespace

void Focus::drawHints() {
    const bool due = s_hintsDue;
    s_hintsDue = false;
    s_hintBar = CGRectMake(0, 0, 0, 0);
    if (!due || !eden_pad_in_use()) return;
    std::vector<Hint> hints;
    hintList(s_col, &hints);
    if (hints.empty()) return;

    static std::map<std::string, Label> labels;
    static float builtAt = 0.0f;
    if (builtAt != osPt(1)) { builtAt = osPt(1); labels.clear(); }
    const float sz = padGlyphSize(), near = osPt(3), pairGap = osPt(1), apart = osPt(12), pad = osPt(6);
    const auto width = [&](const Hint& h) {
        Label& t = labels[h.label];
        if (t.empty()) t.set(h.label, TXT_BTN, UITextAlignmentLeft);
        return (h.code >= 0 ? sz + near : 0.0f) + (h.code2 >= 0 ? pairGap + sz : 0.0f) + t.width();
    };
    const CGRect sr = safeRect();
    float w = 2.0f * pad - apart;
    size_t n = 0;
    for (; n < hints.size(); n++) {      // what does not fit goes, from the end
        const float more = apart + width(hints[n]);
        if (n > 0 && w + more > sr.size.width) break;
        w += more;
    }
    const float h = hintBarHeight();
    float cx = sr.origin.x + sr.size.width * 0.5f, y = sr.origin.y + osPt(kHintBarBottom);
    if (s_hintsUnder) {                  // a phone's picker leaves no room under it: as low as the safe rect goes
        cx = s_hintPanel.origin.x + s_hintPanel.size.width * 0.5f;
        y = std::max((float)sr.origin.y, (float)s_hintPanel.origin.y - osPt(6) - h);
    }
    const float x0 = std::min(std::max(cx - w * 0.5f, (float)sr.origin.x), (float)(sr.origin.x + sr.size.width) - w);
    s_hintBar = CGRectMake(x0, y, w, h);

    begin2D();
    debugRecord("hint bar", s_hintBar);
    fill(s_hintBar, C(0x2c2b2b, 0.85f));
    float x = x0 + pad;
    for (size_t i = 0; i < n; i++) {
        const float wide = width(hints[i]);
        if (hints[i].code >= 0) drawPadGlyph(padGlyphOf(hints[i].code), x, y + h * 0.5f);
        if (hints[i].code2 >= 0) drawPadGlyph(padGlyphOf(hints[i].code2), x + sz + pairGap, y + h * 0.5f);
        const Label& t = labels[hints[i].label];
        t.draw(x + wide - t.width(), y + (h + t.height()) * 0.5f, kWhite);
        x += wide + apart;
    }
    end2D();
}

std::string Focus::debugHints() {
    std::vector<Hint> hints;
    hintList(s_cur, &hints);
    std::string s;
    for (const Hint& h : hints)
        s += (s.empty() ? "" : " ") + std::to_string(h.code) + (h.code2 >= 0 ? "+" + std::to_string(h.code2) : "") + ":" + h.label;
    return s;
}

void Focus::sideways(bool (*fn)(int, const void*)) { s_col.side = fn; }
const void* Focus::focused() { return s_fObj; }

void Focus::restart(const void* owner, const CGRect* at) {
    if (owner != s_owner) return;
    const FItem* cur = s_fObj ? findItem(s_fObj, s_fSub) : NULL;
    if (!at && cur && cur->kind == FI_TAB) return;
    s_fObj = NULL; s_fSv = NULL; s_pendSv = NULL; s_pendObj = NULL;
    s_keys.clear();
    s_wantOn = at != NULL;
    if (at) s_want = *at;
}

void Focus::button(const void* obj, CGRect r, bool inset) {
    focusAdd(obj, 0, FI_BUTTON, r);
    focusRing(obj, 0, r, inset);
}

void Focus::row(const void* obj, int sub, CGRect r, bool selected) {
    if (!selected && hoverAt(r, r)) fill(r, C(0xc6f175, 0.22f));
    focusAdd(obj, sub, FI_ROW, r, selected);
    focusRing(obj, sub, r, true);
}

bool Focus::live() { return s_cur.owner && focusInput() && (s_cur.keys || eden_pad_in_use()); }

bool Focus::scrolls() {
    for (const FScroll& s : s_cur.svs) if (!s.rail && (s.up || s.down)) return true;
    return false;
}

bool Focus::key(int k) {
    if (k == K_POINTER) { s_ring = false; s_fObj = NULL; return false; }
    if (!live()) return false;
    if (s_keys.size() < 8) s_keys.push_back(k);
    return true;
}

void Focus::frame() {
    float px = 0.0f, py = 0.0f;
    s_ptrOk = touchFloor() <= 0.0f && eden_ui_pointer(&px, &py) != 0;
    s_px = px; s_py = py;

    std::swap(s_cur, s_col);
    s_col.reset(NULL, NULL, false);
    for (size_t i = 0; i < s_cur.items.size(); i++)        // rows outside any ScrollView: one stop too
        if (s_cur.items[i].kind == FI_ROW && !s_cur.items[i].group) s_cur.items[i].group = s_cur.owner;

    if (s_cur.owner != s_owner) {                          // another screen: focus starts over
        s_wantOn = false;
        size_t under = 0;
        while (under < s_left.size() && s_left[under].owner != s_cur.owner) under++;
        if (!s_cur.owner) s_left.clear();
        else if (under < s_left.size()) {                  // back on one that is still under this one
            const FLeft l = s_left[under];
            s_left.resize(under);
            s_want = l.r; s_wantOn = true;
            if (const FItem* it = findItem(l.obj, l.sub)) s_want = it->r;
        } else if (s_owner && s_fObj) {
            if (s_left.size() >= 16) s_left.erase(s_left.begin());
            s_left.push_back(FLeft{ s_owner, s_fObj, s_fSub, s_fRect });
        }
        s_owner = s_cur.owner;
        s_fObj = NULL; s_ring = false; s_pendSv = NULL; s_pendObj = NULL; s_fSv = NULL; s_pendTab = 0;
        s_keys.clear();
    }
    if (s_tapFrames > 0) {                                 // finish the tap first; keys wait their turn
        if (--s_tapFrames == 0) eden_input_pointer_event(2, kFocusTouch, s_tapX, SCREEN_HEIGHT - s_tapY);
        return;
    }
    if (!live()) { s_keys.clear(); s_pendSv = NULL; s_pendObj = NULL; s_pendTab = 0; s_wantOn = false; return; }
    if (s_fObj && !findItem(s_fObj, s_fSub)) s_fObj = NULL;   // the control went away

    if (s_pendObj) {
        const FItem* it = findItem(s_pendObj, s_pendSub);
        s_pendObj = NULL;
        if (it) setFocus(*it, s_pendSelect, false);
    }
    if (s_pendSv) {                                        // the list scrolled last frame: take the next control
        const FItem* cur = s_fObj ? findItem(s_fObj, s_fSub) : NULL;
        const FItem* best = NULL;                          // nearest past the focused one; that gone, the list's edge
        for (size_t i = 0; i < s_cur.items.size(); i++) {
            const FItem& f = s_cur.items[i];
            if (f.sv != s_pendSv) continue;
            const float d = (cur ? cur->cy() - f.cy() : -f.cy()) * s_pendDir;
            if (cur && d <= 1.0f) continue;
            const float bd = best ? (cur ? cur->cy() - best->cy() : -best->cy()) * s_pendDir : 0.0f;
            if (!best || (cur ? d < bd : d > bd)) best = &f;
        }
        ScrollView* sv = s_pendSv;
        s_pendSv = NULL;
        if (best) setFocus(*best, true);
        else if (canScroll(sv, s_pendDir > 0)) scrollList(sv, s_pendDir > 0);   // only text came into view
    }
    if (s_pendTab) { const int d = s_pendTab; s_pendTab = 0; tabStep(d); }
    if (eden_pad_in_use() && !s_fObj && !s_pendSv && !s_pendObj) {
        padFocus();
        s_keys.clear();                                    // a press never acts on what was not highlighted when it was made
    }
    s_wantOn = false;
    while (!s_keys.empty() && s_tapFrames == 0 && !s_pendSv && !s_pendObj && !s_pendTab) {
        const int k = s_keys.front();
        s_keys.erase(s_keys.begin());
        handleKey(k);
    }
    if (const FItem* f = s_fObj ? findItem(s_fObj, s_fSub) : NULL) { s_fRect = f->r; s_fSv = f->kind == FI_TAB ? NULL : f->sv; }
}

bool Focus::focusedRect(CGRect* r) {
    const FItem* f = s_fObj ? findItem(s_fObj, s_fSub) : NULL;
    if (f && r) *r = f->r;
    return f != NULL;
}
bool Focus::ringShown() { return s_ring && s_fObj != NULL; }
bool Focus::debugFocused(DebugItem* out) {
    const FItem* f = s_fObj ? findItem(s_fObj, s_fSub) : NULL;
    if (f) *out = DebugItem{ f->obj, f->sub, f->kind == FI_SLIDER, f->r };
    return f != NULL;
}
void Focus::debugItems(std::vector<DebugItem>* out) {
    out->clear();
    for (const FItem& f : s_cur.items) out->push_back(DebugItem{ f.obj, f.sub, f.kind == FI_SLIDER, f.r });
}
int  Focus::stops() { std::vector<int> st; buildStops(&st); return (int)st.size(); }
void Focus::debugCounts(int* rings, int* hovers, bool reset) {
    if (rings) *rings = s_dbgRings;
    if (hovers) *hovers = s_dbgHovers;
    if (reset) s_dbgRings = s_dbgHovers = 0;
}

}  // namespace GLW

// UX.7: the host's entry points (port/src/seam/Input_native.cpp).
extern "C" int  eden_ui_focus_key(int key)  { return GLW::Focus::key(key) ? 1 : 0; }
extern "C" void eden_ui_focus_frame(void)   { GLW::Focus::frame(); }
extern "C" int  eden_ui_focus_scrolls(void) { return GLW::Focus::scrolls() ? 1 : 0; }
