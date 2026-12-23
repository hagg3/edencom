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

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "GLWidgetsInternal.h"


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
struct FScroll { ScrollView* sv; bool up, down; };
struct FList {
    const void* owner; const Button* def; bool keys;
    std::vector<FItem> items; std::vector<FScroll> svs; size_t svMark;
    FList() : owner(NULL), def(NULL), keys(false), svMark(0) {}
    void reset(const void* o, const Button* d, bool k) { owner = o; def = d; keys = k; items.clear(); svs.clear(); svMark = 0; }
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
bool  s_ptrOk = false;
float s_px = 0, s_py = 0;
int   s_dbgRings = 0, s_dbgHovers = 0;
const int kFocusTouch = -24;      // a synthetic identity (negative = not a real finger), unused elsewhere
const Color kFocusRing = { 0x5b/255.0f, 0x8d/255.0f, 0x02/255.0f, 1.0f };   // --eden-green-700

// Drawn under the owner that was on top last frame: the only controls that take input.
bool interactiveNow() { return s_col.owner && s_col.owner == s_cur.owner && touchFloor() <= 0.0f; }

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
    if (it.kind == FI_FIELD) { if ((const void*)s_focused != it.obj) tapItem(it); }   // the screen focuses it
    else if (it.kind == FI_ROW && selectRows) tapItem(it);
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
    if (cur && at >= 0 && cur->sv && cur->kind != FI_ROW && nx.sv != cur->sv && canScroll(cur->sv, dir > 0)) {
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
        const float score = d + (vert ? 3.0f : 6.0f) * std::max(0.0f, gap) + 0.01f * off;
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
    const FItem* best = pick(cur, k, vert ? cur->sv : NULL);
    if (!best && vert && cur->sv) {
        if (canScroll(cur->sv, k == Focus::K_DOWN)) { scrollList(cur->sv, k == Focus::K_DOWN); return; }
        best = pick(cur, k, NULL);          // the list's edge, nothing more to show: leave it
    }
    if (best) setFocus(*best, true);
    else if (!s_fObj) { s_fObj = cur->obj; s_fSub = cur->sub; s_ring = true; }   // at least show where focus is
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
    for (FList* l : { &s_col, &s_cur })
        for (FItem& f : l->items) if (f.sv == sv) f.sv = NULL;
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
    FScroll s = { sv, up, down };
    s_col.svs.push_back(s);
}

void focusRing(const void* obj, int sub, CGRect r, bool inset) {
    if (!s_ring || obj != s_fObj || sub != s_fSub || !s_cur.keys || !interactiveNow()) return;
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

void Focus::screen(const void* owner, const Button* defaultButton, bool keys) { s_col.reset(owner, defaultButton, keys); }

void Focus::row(const void* obj, int sub, CGRect r, bool selected) {
    if (!selected && hoverAt(r, r)) fill(r, C(0xc6f175, 0.22f));
    focusAdd(obj, sub, FI_ROW, r, selected);
    focusRing(obj, sub, r, true);
}

bool Focus::live() { return s_cur.owner && s_cur.keys && touchFloor() <= 0.0f; }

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

    static const void* lastOwner = NULL;
    if (s_cur.owner != lastOwner) {                        // another screen: focus starts over
        lastOwner = s_cur.owner;
        s_fObj = NULL; s_ring = false; s_pendSv = NULL; s_pendObj = NULL;
        s_keys.clear();
    }
    if (s_tapFrames > 0) {                                 // finish the tap first; keys wait their turn
        if (--s_tapFrames == 0) eden_input_pointer_event(2, kFocusTouch, s_tapX, SCREEN_HEIGHT - s_tapY);
        return;
    }
    if (!live()) { s_keys.clear(); s_pendSv = NULL; s_pendObj = NULL; return; }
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
    while (!s_keys.empty() && s_tapFrames == 0 && !s_pendSv && !s_pendObj) {
        const int k = s_keys.front();
        s_keys.erase(s_keys.begin());
        handleKey(k);
    }
}

bool Focus::focusedRect(CGRect* r) {
    const FItem* f = s_fObj ? findItem(s_fObj, s_fSub) : NULL;
    if (f && r) *r = f->r;
    return f != NULL;
}
bool Focus::ringShown() { return s_ring && s_fObj != NULL; }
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
