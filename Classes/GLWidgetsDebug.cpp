//
//  GLWidgetsDebug.cpp
//  Layout recorder for the fit/density selftests (debugRecord*, debugControls*).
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

// I.3: --fit-selftest's recorder. While on, every control's render() appends its drawn rect, so a
// harness can ask "did anything this frame draw outside the safe rect" without knowing the screen.
bool g_dbgRec = false;
static std::vector<std::pair<std::string, CGRect> > g_dbgRects;
void debugRecord(const char* what, CGRect r) {
    if (g_dbgRec && r.size.width > 0.0f && r.size.height > 0.0f && clipCut(&r)) g_dbgRects.push_back(std::make_pair(std::string(what), r));
}
// UI.4b: tappables (art + hit) and drawn text lines (face, asked size), for the density gates.
struct DbgHit  { std::string what; CGRect art, hit; float maxH; bool cut; };   // cut: a list's edge hides part of it
struct DbgText { std::string text; int face; float pt; };
static std::vector<DbgHit>  g_dbgHits;
static std::vector<DbgText> g_dbgText;
void debugRecordHit(const char* what, CGRect art, CGRect hit, float maxH) {
    if (!g_dbgRec || art.size.width <= 0.0f || art.size.height <= 0.0f) return;
    const bool own = hit.size.width > 0.0f && hit.size.height > 0.0f;
    if (!own) hit = art;
    const float full = hit.size.height;
    if (!clipCut(&art) || !clipCut(&hit)) return;
    DbgHit h = { what, art, hit, maxH, hit.size.height < full - 0.01f };
    g_dbgHits.push_back(h);
}
// A list row's rect: a control that spans its row may be as short as the row (36 pt), not the 44 pt floor.
static std::vector<CGRect> g_dbgRows;
void debugRecordRow(CGRect r) { if (g_dbgRec) g_dbgRows.push_back(r); }
void debugRecordText(const char* text, int face, float pt) {
    if (!g_dbgRec) return;
    for (size_t i = 0; i < g_dbgText.size(); i++)
        if (g_dbgText[i].face == face && g_dbgText[i].pt == pt && g_dbgText[i].text == text) return;
    DbgText t = { text, face, pt };
    g_dbgText.push_back(t);
}
void debugDropRecorded() { g_dbgRects.clear(); g_dbgHits.clear(); g_dbgText.clear(); g_dbgRows.clear(); }
void debugRecordControls(bool on) { g_dbgRec = on; debugDropRecorded(); }
int debugTextUnderFloor(char* buf, int cap, int* total) {
    if (buf && cap > 0) buf[0] = 0;
    int bad = 0, n = 0;
    for (size_t i = 0; i < g_dbgText.size(); i++) {
        const DbgText& t = g_dbgText[i];
        const float os = t.pt * osK();
        if (os >= textFloorOs(t.face) - 0.05f) continue;
        if (bad++ < 4 && buf && n < cap)
            n += snprintf(buf + n, cap - n, "%s'%.24s' %s %.1f", bad > 1 ? "; " : "", t.text.c_str(),
                          t.face == FACE_DISPLAY ? "display" : "body", os);
    }
    if (total) *total = (int)g_dbgText.size();
    return bad;
}
int debugHitsBad(CGRect safe, char* buf, int cap, int* total, const std::vector<CGRect>& excused) {
    if (buf && cap > 0) buf[0] = 0;
    const float tf = touchFloor(), e = 0.5f;
    if (total) *total = 0;
    if (tf <= 0.0f) return 0;
    auto skip = [&](const CGRect& r) {
        for (size_t j = 0; j < excused.size(); j++)
            if (std::fabs(excused[j].origin.x - r.origin.x) < e && std::fabs(excused[j].origin.y - r.origin.y) < e &&
                std::fabs(excused[j].size.width - r.size.width) < e && std::fabs(excused[j].size.height - r.size.height) < e) return true;
        return false;
    };
    std::vector<const DbgHit*> hs;
    for (size_t i = 0; i < g_dbgHits.size(); i++) if (!skip(g_dbgHits[i].art)) hs.push_back(&g_dbgHits[i]);
    if (total) *total = (int)hs.size();
    int bad = 0, n = 0;
    auto note = [&](const char* fmt, const DbgHit& a, const DbgHit* b) {
        if (bad++ >= 4 || !buf || n >= cap) return;
        n += snprintf(buf + n, cap - n, fmt, bad > 1 ? " " : "", a.what.c_str(), a.hit.origin.x, a.hit.origin.y, a.hit.size.width,
                      a.hit.size.height, b ? b->what.c_str() : "");
    };
    auto spansRow = [&](const CGRect& h) {
        if (h.size.height < tok(TOK_ROW) - e) return false;
        for (const CGRect& r : g_dbgRows)
            if (std::fabs(r.origin.y - h.origin.y) < e && std::fabs(r.size.height - h.size.height) < e) return true;
        return false;
    };
    for (size_t i = 0; i < hs.size(); i++) {
        const CGRect& h = hs[i]->hit;
        if (h.size.width < tf - e || (h.size.height < tf - e && !hs[i]->cut && !spansRow(h))) { note("%s%s hit small[%.0f,%.0f %.0fx%.0f]%s", *hs[i], NULL); continue; }
        if (h.origin.x < safe.origin.x - e || h.origin.y < safe.origin.y - e ||
            h.origin.x + h.size.width > safe.origin.x + safe.size.width + e ||
            h.origin.y + h.size.height > safe.origin.y + safe.size.height + e) { note("%s%s hit outside[%.0f,%.0f %.0fx%.0f]%s", *hs[i], NULL); continue; }
        for (size_t j = i + 1; j < hs.size(); j++) {
            const CGRect &a = hs[i]->hit, &b = hs[j]->hit;
            const float ox = std::min(a.origin.x + a.size.width, b.origin.x + b.size.width) - std::max(a.origin.x, b.origin.x);
            const float oy = std::min(a.origin.y + a.size.height, b.origin.y + b.size.height) - std::max(a.origin.y, b.origin.y);
            if (ox <= 1.0f || oy <= 1.0f) continue;
            if (ox >= std::min((float)a.size.width, (float)b.size.width) - 0.5f &&
                oy >= std::min((float)a.size.height, (float)b.size.height) - 0.5f) continue;   // containment
            note("%s%s hit overlaps[%.0f,%.0f %.0fx%.0f] %s", *hs[i], hs[j]);
        }
    }
    return bad;
}
int debugChromeOverToken(char* buf, int cap, int* total) {
    if (buf && cap > 0) buf[0] = 0;
    if (total) *total = 0;
    if (touchFloor() <= 0.0f) return 0;
    int bad = 0, n = 0, seen = 0;
    for (size_t i = 0; i < g_dbgHits.size(); i++) {
        const DbgHit& h = g_dbgHits[i];
        if (h.what == "toggle" || h.what == "slider" || h.what == "row" || h.what == "field-ml" || h.what == "hud") continue;
        seen++;
        const float cap1 = (h.maxH > 0.0f ? h.maxH : h.what == "field" ? tok(TOK_FIELD) : tok(TOK_BTN)) + 1.0f;
        if (h.art.size.height <= cap1) continue;
        if (bad++ < 4 && buf && n < cap)
            n += snprintf(buf + n, cap - n, "%s%.20s %.0f>%.0f", bad > 1 ? "; " : "", h.what.c_str(), (double)h.art.size.height, cap1 - 1.0f);
    }
    if (total) *total = seen;
    return bad;
}
int debugControlsOutside(CGRect sr, char* buf, int cap, int* total, const std::vector<CGRect>& excused) {
    if (buf && cap > 0) buf[0] = 0;
    int bad = 0, n = 0;
    const float e = 0.5f;
    for (size_t i = 0; i < g_dbgRects.size(); i++) {
        const CGRect& r = g_dbgRects[i].second;
        bool skip = false;
        for (size_t j = 0; j < excused.size() && !skip; j++)
            skip = std::fabs(excused[j].origin.x - r.origin.x) < e && std::fabs(excused[j].origin.y - r.origin.y) < e &&
                   std::fabs(excused[j].size.width - r.size.width) < e && std::fabs(excused[j].size.height - r.size.height) < e;
        if (skip) continue;
        if (r.origin.x >= sr.origin.x - e && r.origin.y >= sr.origin.y - e &&
            r.origin.x + r.size.width <= sr.origin.x + sr.size.width + e &&
            r.origin.y + r.size.height <= sr.origin.y + sr.size.height + e) continue;
        if (bad++ < 6 && buf && n < cap)
            n += snprintf(buf + n, cap - n, "%s%s[%.0f,%.0f %.0fx%.0f]", bad > 1 ? " " : "",
                          g_dbgRects[i].first.c_str(), r.origin.x, r.origin.y, r.size.width, r.size.height);
    }
    if (total) *total = (int)g_dbgRects.size();
    return bad;
}

// UX.2: two leaf controls (button, toggle, slider, field) drawn over each other by more than
// 1 point on both axes. `excused` rects (the pause column under a screen opened from it) are skipped.
int debugControlsOverlap(char* buf, int cap, const std::vector<CGRect>& excused) {
    if (buf && cap > 0) buf[0] = 0;
    auto leaf = [](const std::string& w) { return w != "row" && w != "scrollbar" && w != "rail"; };
    auto skip = [&](const CGRect& r) {
        const float e = 0.5f;
        for (size_t j = 0; j < excused.size(); j++)
            if (std::fabs(excused[j].origin.x - r.origin.x) < e && std::fabs(excused[j].origin.y - r.origin.y) < e &&
                std::fabs(excused[j].size.width - r.size.width) < e && std::fabs(excused[j].size.height - r.size.height) < e) return true;
        return false;
    };
    int bad = 0, n = 0;
    for (size_t i = 0; i < g_dbgRects.size(); i++) {
        if (!leaf(g_dbgRects[i].first) || skip(g_dbgRects[i].second)) continue;
        for (size_t j = i + 1; j < g_dbgRects.size(); j++) {
            if (!leaf(g_dbgRects[j].first) || skip(g_dbgRects[j].second)) continue;
            const CGRect &a = g_dbgRects[i].second, &b = g_dbgRects[j].second;
            const float ox = std::min(a.origin.x + a.size.width, b.origin.x + b.size.width) - std::max(a.origin.x, b.origin.x);
            const float oy = std::min(a.origin.y + a.size.height, b.origin.y + b.size.height) - std::max(a.origin.y, b.origin.y);
            if (ox <= 1.0f || oy <= 1.0f) continue;
            if (ox >= std::min((float)a.size.width, (float)b.size.width) - 0.5f &&
                oy >= std::min((float)a.size.height, (float)b.size.height) - 0.5f) continue;   // one inside the other
            if (bad++ < 4 && buf && n < cap)
                n += snprintf(buf + n, cap - n, "%s%s[%.0f,%.0f %.0fx%.0f]x%s[%.0f,%.0f %.0fx%.0f]", bad > 1 ? " " : "",
                              g_dbgRects[i].first.c_str(), a.origin.x, a.origin.y, a.size.width, a.size.height,
                              g_dbgRects[j].first.c_str(), b.origin.x, b.origin.y, b.size.width, b.size.height);
        }
    }
    return bad;
}

}  // namespace GLW
