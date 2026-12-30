//
//  GLWidgets.cpp
//  Eden
//
//  See GLWidgets.h. This is web-port-final:web/docs/design-system.md expressed in Graphics::fillRect fills —
//  which is the whole reason the kit was affordable: every bevel in the system is a stack of
//  hard-edged rectangles (zero blur, square corners), so it needs NO new atlas art (the icons
//  aside — U.1's media/ui/ui_icons.png) and no new shader. A "shadow" is a rectangle drawn offset behind the face; an "inset highlight" is two
//  strips along the far edges; a keyline is a four-strip border.
//
//  THE ONE THING TO GET RIGHT WHEN EDITING: y is UP here and DOWN in CSS. Every token from the
//  stylesheet that says "down-right" (`--eden-drop-*`) is drawn at -y, and every `inset a a`
//  (from the top-left) is a strip along the TOP and LEFT edges, which in this space is +y and -x.
//
#include "GLWidgets.h"
#include "Graphics.h"
#include "Globals.h"
#include "Util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "GLWidgetsInternal.h"
#include "ActiveInput.h"
#include "PadGlyphs.h"
#include "eden_settings.h"


extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
extern "C" float eden_ui_raster_density(void);   // port/src/seam/DisplayProfile.cpp
extern "C" unsigned eden_ui_raster_generation(void);   // UI.2, same file
extern "C" void eden_input_pointer_event(int phase, int identity, float x, float y);   // port/src/seam/Input.cpp (y DOWN)

namespace GLW {

// This port always runs the "2x UI scale" flags (IS_IPAD/IS_RETINA true, SCALE_* == 2 — see
// DisplayProfile.cpp and the always-true IS_IPAD/IS_RETINA). Graphics::fillRect draws in the RAW ortho
// and Texture2D::drawText scales only a rect's ORIGIN, so both need this factor; callers of the
// kit never see it.
static float uiScale() { return IS_IPAD ? SCALE_WIDTH : 1.0f; }

extern "C" int eden_effective_input_is_touch(void);   // port/src/seam/Settings.cpp (both targets)

// --- scale ---------------------------------------------------------------------------------
// min(w/783, h/587) is the CSS rule verbatim. The clamp is not: the web clamps to 1..2.4 because
// its denominator is raw CSS pixels, and this one is point space, which the display profile has
// already normalised to ~640 points tall. So the useful range is much narrower, and the floor is
// there for the 320x240 minimum profile rather than for phones.
float u() {
    float uw = SCREEN_WIDTH  / 783.0f;
    float uh = SCREEN_HEIGHT / 587.0f;
    float v = (uw < uh) ? uw : uh;
    // I.3 tried 0.55 on touch (a phone's 320-point space gives 0.545) and kept 0.70: at 0.55 the
    // body/hint text drops to ~10 iOS pt, railFrame's du(783) panel leaves the phone's width unused,
    // and labels built at the old scale clip. The density finding was the touch floor (touchFloor()).
    if (v < 0.70f) v = 0.70f;
    if (v > 2.40f) v = 2.40f;
    return v;
}

const float kTouchFloor = 44.0f;

extern "C" float eden_display_window_pt_per_point(void);   // DisplayProfile.cpp (I.3)
// I.3: 44 OS points, not 44 engine points. An engine point is 1.23 iOS pt on an iPhone 16 and 1.80
// on an iPad Air 2, so the old constant floor was 54 and 79 pt there: the "huge padding" finding.
// Never above 44 (a window smaller than its point space would otherwise inflate it).
float touchFloor() {
    if (!eden_effective_input_is_touch()) return 0.0f;
    const float k = eden_display_window_pt_per_point();
    return k > 1.0f ? std::round(kTouchFloor / k) : kTouchFloor;
}

extern "C" void eden_safe_rect(float* x, float* y, float* w, float* h);   // DisplayProfile.cpp (I.2)

// --- size tokens --------------------------------------------------------------------------------
extern "C" float eden_display_menu_scale(void);   // DisplayProfile.cpp: UI scale, 1 on touch
float osK() { const float k = eden_display_window_pt_per_point(); return (k > 1.0f ? k : 1.0f) / eden_display_menu_scale(); }
float osPt(float pt) { return pt / osK(); }

float keyline(float pt) {
    const float px = eden_ui_raster_density() * uiScale();   // device pixels per engine point
    return std::max(1.0f, std::round(osPt(pt) * px)) / px;
}

float tok(Tok t) {
    //                       BAR BAR_BTN BTN BTN_L FIELD ROW GUTTER MARGIN INSET
    static const float pt[] = { 35, 24,    24, 40,   24,   30, 6,     6,     6 };   // OS points
    if (t == TOK_ROW && touchFloor() > 0.0f) return osPt(36.0f);
    return osPt(pt[t]);
}

// A style's face, size and line pitch. Sizes are written the way the designs give them (Rubik in em, Jersey in
// points per font pixel) and turned into what Label and the raster count in: ascender to descender, which is
// 1.185 em in Rubik and 20 font pixels in Jersey 10.
struct TextStyle { Face face; float pt, lead; };
static TextStyle textStyle(Txt t) {
    const float rubik = 1.185f, jersey = 20.0f;
    switch (t) {
    case TXT_BTN:    return { FACE_STRONG,  12.0f * rubik, 1.0f };
    case TXT_BTN_L:  return { FACE_STRONG,  18.0f * rubik, 1.0f };
    case TXT_TITLE:  return { FACE_DISPLAY, 1.5f * jersey, 1.0f };
    case TXT_ROW:
    case TXT_BADGE:  return { FACE_DISPLAY, 1.0f * jersey, 1.0f };
    case TXT_DIALOG: return { FACE_BODY,    16.0f * rubik, 1.0f };
    case TXT_BODY:   break;
    }
    return { FACE_BODY, 12.0f * rubik, 1.0f };
}
float txt(Txt t) { return osPt(textStyle(t).pt); }

// The smallest text a menu may ask for, in OS points: 12 em of Rubik is 14.2, but the HUD's body text (chat,
// 12) is recorded too; Jersey's is the HUD's 15.
float textFloorOs(int face) { return face == FACE_DISPLAY ? 15.0f : 12.0f; }
float textPt(float designU, int face) { return std::max(du(designU), osPt(textFloorOs(face))); }

CGRect hitFor(CGRect art) {
    const float tf = touchFloor();
    if (tf <= 0.0f) return art;
    const float w = std::max((float)art.size.width, tf), h = std::max((float)art.size.height, tf);
    return CGRectMake(art.origin.x + (art.size.width - w) * 0.5f, art.origin.y + (art.size.height - h) * 0.5f, w, h);
}

void splitHits(CGRect* hits, int n) {
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            CGRect &a = hits[i], &b = hits[j];
            const float ox = std::min(a.origin.x + a.size.width, b.origin.x + b.size.width) - std::max(a.origin.x, b.origin.x);
            const float oy = std::min(a.origin.y + a.size.height, b.origin.y + b.size.height) - std::max(a.origin.y, b.origin.y);
            if (ox <= 0.0f || oy <= 0.0f) continue;
            if (ox <= oy) {                       // side by side: meet at the middle of the overlap
                CGRect &lo = a.origin.x <= b.origin.x ? a : b, &hi = a.origin.x <= b.origin.x ? b : a;
                const float mid = std::max((float)hi.origin.x, (float)lo.origin.x) + ox * 0.5f;
                lo.size.width = mid - lo.origin.x;
                hi.size.width = hi.origin.x + hi.size.width - mid;
                hi.origin.x = mid;
            } else {
                CGRect &lo = a.origin.y <= b.origin.y ? a : b, &hi = a.origin.y <= b.origin.y ? b : a;
                const float mid = std::max((float)hi.origin.y, (float)lo.origin.y) + oy * 0.5f;
                lo.size.height = mid - lo.origin.y;
                hi.size.height = hi.origin.y + hi.size.height - mid;
                hi.origin.y = mid;
            }
        }
}

CGRect safeRect() {
    float x = 0, y = 0, w = SCREEN_WIDTH, h = SCREEN_HEIGHT;
    eden_safe_rect(&x, &y, &w, &h);
    return CGRectMake(x, y, w, h);
}
CGRect menuRect() {
    CGRect r = safeRect();
    if (!eden_pad_in_use()) return r;
    const float h = hintBarHeight() + osPt(kHintBarBottom);
    r.origin.y += h;
    r.size.height -= h;
    return r;
}
// --- palette -------------------------------------------------------------------------------
Color rgb(unsigned int hex, float a) {
    Color c;
    c.r = ((hex >> 16) & 0xFF) / 255.0f;
    c.g = ((hex >>  8) & 0xFF) / 255.0f;
    c.b = ( hex        & 0xFF) / 255.0f;
    c.a = a;
    return c;
}
Color C(unsigned int hex, float a) { return rgb(hex, a); }

const Color kScrim         = { 12/255.0f, 7/255.0f, 4/255.0f, 0.55f };  // --eden-scrim
const Color kWindowFace    = { 0.788f, 0.788f, 0.788f, 0.90f };         // #c9c9c9 @ 90%
const Color kContentFace   = { 1.0f, 1.0f, 1.0f, 1.0f };
const Color kFaceTop       = { 1.0f, 1.0f, 1.0f, 1.0f };               // --eden-face-top
const Color kFaceBottom    = { 0.8f, 0.8f, 0.8f, 1.0f };               // #cccccc
const Color kFacePressed   = { 0.549f, 0.549f, 0.549f, 1.0f };         // #8c8c8c
const Color kKeyline       = { 0.392f, 0.392f, 0.392f, 1.0f };         // #646464
const Color kPanelLine     = { 0x90/255.0f, 0x90/255.0f, 0x90/255.0f, 1.0f };   // #909090: panels, dividers
const Color kStripFace     = { 0xb9/255.0f, 0xb9/255.0f, 0xb9/255.0f, 1.0f };   // #b9b9b9: the title bar, a category header
const Color kWindowKeyline = { 0.251f, 0.251f, 0.251f, 1.0f };         // #404040
const Color kText          = { 0.0f, 0.0f, 0.0f, 1.0f };
const Color kTextSecondary = { 0.392f, 0.392f, 0.392f, 1.0f };         // #646464
const Color kTextPressed   = { 1.0f, 1.0f, 1.0f, 1.0f };               // white on #8c8c8c
const Color kTextMuted     = { 0x97/255.0f, 0x97/255.0f, 0x97/255.0f, 1.0f };   // --eden-gray-300
// UX.4 (U5): hints, dates and headings: #6b6b6b on white is 5.3:1 (AA); kTextMuted stays for rows that are meant to look inert.
const Color kTextHint      = { 0x6b/255.0f, 0x6b/255.0f, 0x6b/255.0f, 1.0f };
const Color kWhite         = { 1.0f, 1.0f, 1.0f, 1.0f };
const Color kBlack         = { 0.0f, 0.0f, 0.0f, 1.0f };
const Color kTextError     = { 0xc0/255.0f, 0x39/255.0f, 0x2b/255.0f, 1.0f };   // --eden-red-500
const Color kBadgeAmber    = { 0xed/255.0f, 0x9f/255.0f, 0x31/255.0f, 1.0f };   // BETA, EXP: black text
const Color kBadgeBlue     = { 0x2f/255.0f, 0x64/255.0f, 0xa9/255.0f, 1.0f };   // MOD: white text
const Color kTextWarn      = { 0xa8/255.0f, 0x62/255.0f, 0x00/255.0f, 1.0f };

// --- primitives ----------------------------------------------------------------------------
void begin2D() {
    const float s = IS_IPAD ? SCALE_WIDTH : 1.0f;
    Graphics::kitBegin(SCREEN_WIDTH * s, SCREEN_HEIGHT * s);
}
void end2D() { Graphics::kitEnd(); }

static bool s_clipOn = false;
static CGRect s_clip;
void clipTo(CGRect r) {
    const float s = uiScale();
    s_clipOn = true;
    s_clip = r;
    R::setClip(r.origin.x * s, r.origin.y * s, r.size.width * s, r.size.height * s);
}
void clipOff() {
    s_clipOn = false;
    R::clearClip();
}
bool clipCut(CGRect* r) {
    if (!s_clipOn) return true;
    const float x0 = std::max((float)r->origin.x, (float)s_clip.origin.x), y0 = std::max((float)r->origin.y, (float)s_clip.origin.y);
    const float x1 = std::min((float)(r->origin.x + r->size.width), (float)(s_clip.origin.x + s_clip.size.width));
    const float y1 = std::min((float)(r->origin.y + r->size.height), (float)(s_clip.origin.y + s_clip.size.height));
    if (x1 - x0 < 1.0f || y1 - y0 < 1.0f) return false;
    *r = CGRectMake(x0, y0, x1 - x0, y1 - y0);
    return true;
}

void fill(float x, float y, float w, float h, Color c) {
    if (w <= 0.0f || h <= 0.0f) return;
    const float s = uiScale();
    Graphics::fillRect(x * s, y * s, (x + w) * s, (y + h) * s, c.r, c.g, c.b, c.a);
}

void fill(CGRect r, Color c) { fill(r.origin.x, r.origin.y, r.size.width, r.size.height, c); }

void FillBatch::add(float x, float y, float w, float h, Color c) {
    if (w <= 0.0f || h <= 0.0f) return;
    const float s = uiScale();
    const float x1 = x * s, y1 = y * s, x2 = (x + w) * s, y2 = (y + h) * s;
    const V a = {x1, y1, -.5f, c.r, c.g, c.b, c.a}, b = {x2, y1, -.5f, c.r, c.g, c.b, c.a},
            d = {x1, y2, -.5f, c.r, c.g, c.b, c.a}, e = {x2, y2, -.5f, c.r, c.g, c.b, c.a};
    v_.push_back(a); v_.push_back(b); v_.push_back(d);
    v_.push_back(b); v_.push_back(e); v_.push_back(d);
}
void FillBatch::border(CGRect r, float t, Color c) {
    const float x = r.origin.x, y = r.origin.y, w = r.size.width, h = r.size.height;
    add(x, y, w, t, c); add(x, y + h - t, w, t, c); add(x, y, t, h, c); add(x + w - t, y, t, h, c);
}
void FillBatch::flush() {
    if (v_.empty()) return;
    Graphics::fillRects(&v_[0].x, (int)v_.size());
    v_.clear();
}

// A `t`-thick border drawn INSIDE r, like CSS `box-shadow: inset 0 0 0 t`.
void border(CGRect r, float t, Color c) {
    const float x = r.origin.x, y = r.origin.y, w = r.size.width, h = r.size.height;
    fill(x, y, w, t, c);                 // bottom
    fill(x, y + h - t, w, t, c);         // top
    fill(x, y, t, h, c);                 // left
    fill(x + w - t, y, t, h, c);         // right
}

// CSS `inset a a` — a shadow cast from the TOP-LEFT corner inward (+y / -x here).
static void insetTopLeft(CGRect r, float t, Color c) {
    const float x = r.origin.x, y = r.origin.y, w = r.size.width, h = r.size.height;
    fill(x, y + h - t, w, t, c);
    fill(x, y, t, h - t, c);   // the corner once: these are translucent
}

// CSS `inset -a -a` — cast from the BOTTOM-RIGHT inward. The design system's fake top-left light
// source: the far corner is the one that darkens.
static void insetBottomRight(CGRect r, float t, Color c) {
    const float x = r.origin.x, y = r.origin.y, w = r.size.width, h = r.size.height;
    fill(x, y, w, t, c);
    fill(x + w - t, y + t, t, h - t, c);
}

// Not a gradient: a hard one-stop highlight along the top 9 %.
static void buttonFace(CGRect r, Color face, float share) {
    const float band = r.size.height * share;
    fill(r.origin.x, r.origin.y, r.size.width, r.size.height - band, face);
    fill(r.origin.x, r.origin.y + r.size.height - band, r.size.width, band, kFaceTop);
}

// `line(n)` is n points of keyline or shadow in the caller's unit; `face` and `band` are a raised or pressed
// face's, `drop` a raised one's shadow. A menu's pressed shadow falls over the border too, the HUD's inside it.
template <class Line> static void drawBevel(CGRect r, BevelStyle style, Color face, float band, int drop, bool hud, Line line) {
    switch (style) {
    case BEVEL_RAISED:
        fill(r.origin.x + line(drop), r.origin.y - line(drop), r.size.width, r.size.height, C(0x000000, 0.25f));
        buttonFace(r, face, band);
        insetBottomRight(r, line(3), C(0x646464, 0.47f));
        border(r, line(2), kKeyline);
        break;
    case BEVEL_PRESSED:
        fill(r, face);
        if (!hud) border(r, line(2), kKeyline);
        insetTopLeft(r, line(4), C(0x000000, 0.50f));
        if (hud) border(r, line(2), kKeyline);
        break;
    case BEVEL_SUNKEN:
        // Deliberately draws NO face: a sunken control is a hole in whatever is behind it, and
        // its fill (track colour, field colour) belongs to the caller.
        insetTopLeft(r, line(3), C(0x2c2b2b, 0.47f));
        border(r, line(1), kKeyline);
        break;
    case BEVEL_WINDOW:
        fill(r.origin.x + line(4), r.origin.y - line(4), r.size.width, r.size.height, C(0x000000, 0.50f));
        fill(r, kWindowFace);
        border(r, line(3), kWindowKeyline);
        break;
    case BEVEL_CONTENT:
        fill(r, kContentFace);
        border(r, line(1), kPanelLine);
        break;
    }
}
// A button's box: RAISED on `face` with a `drop` pt shadow, or PRESSED on it.
static void buttonBevel(CGRect r, bool pressed, Color face, int drop) {
    drawBevel(r, pressed ? BEVEL_PRESSED : BEVEL_RAISED, face, 0.09f, drop, false, [](int n) { return keyline((float)n); });
}
void bevel(CGRect r, BevelStyle style) {
    drawBevel(r, style, style == BEVEL_PRESSED ? kFacePressed : kFaceBottom, 0.09f, 2, false, [](int n) { return keyline((float)n); });
}
void hudBevel(CGRect r, BevelStyle style) {
    drawBevel(r, style, style == BEVEL_PRESSED ? kFacePressed : C(0xc9c9c9, 1.0f), 0.06f, 2, true, [](int n) { return n * u(); });
}

void titlebarFace(CGRect panel) {
    const float l = keyline(3), h = tok(TOK_BAR);
    const CGRect r = CGRectMake(panel.origin.x + l, panel.origin.y + panel.size.height - l - h, panel.size.width - 2.0f * l, h);
    fill(r, kStripFace);
    fill(r.origin.x, r.origin.y, r.size.width, keyline(1), kPanelLine);
}

void categoryHeader(CGRect r, const Label& title) {
    fill(r, kStripFace);
    fill(r.origin.x, r.origin.y, r.size.width, keyline(1), kPanelLine);
    title.draw(r.origin.x + osPt(4), r.origin.y + (r.size.height + title.height()) * 0.5f, kText);
}

float badgeWidth(const Label& text) { return text.width() + osPt(12); }
void badge(float x, float yMid, const Label& text, Color face) {
    const bool dark = face.b > face.r;   // the blue one: white text
    const CGRect r = CGRectMake(x, yMid - osPt(9), badgeWidth(text), osPt(18));
    fill(r, face);
    border(r, keyline(1), C(0x000000, 0.25f));
    text.drawShadowed(x + osPt(6), yMid + text.height() * 0.5f, dark ? kWhite : kText, dark ? kBlack : kWhite);
}

void radio(CGRect r, bool on, bool muted) {
    debugRecord("radio", r);
    const float U = keyline(1);
    fill(r, C(0xefefef, 1.0f));
    insetTopLeft(r, 3*U, C(0x646464, 0.47f));
    border(r, 2*U, muted ? kTextMuted : kKeyline);
    if (on) {
        const float sz = r.size.width * (8.0f / 17.0f), o = (r.size.width - sz) * 0.5f;
        fill(r.origin.x + o, r.origin.y + o, sz, sz, muted ? kTextMuted : kKeyline);
    }
}

void arrowTile(CGRect r, bool pressed, bool muted, const void* focus) {
    debugRecord("arrow", r);
    buttonBevel(r, pressed, pressed ? kFacePressed : kFaceBottom, 2);
    const float sz = r.size.height * 0.75f;
    icon(UIICON_ARROW_RIGHT, CGRectMake(r.origin.x + (r.size.width - sz) * 0.5f, r.origin.y + (r.size.height - sz) * 0.5f, sz, sz),
         muted ? kTextMuted : pressed ? kTextPressed : kText);
    if (focus) { focusAdd(focus, 0, FI_BUTTON, r); focusRing(focus, 0, r); }
}

// --- icons (U.1) ---------------------------------------------------------------------------
// Loaded once, on first use, and never freed (it is 256 KB of texture for the life of the app).
// LINEAR, unlike the engine's NEAREST art: a cell is 64 px of antialiased stroke drawn at anything
// from ~16u to ~40u, so it is minified on some screens and magnified on others, and NEAREST
// staircases a 2.4-wide stroke either way. CLAMP_TO_EDGE so the outer cells' edges do not sample
// the opposite side of the atlas.
static Texture2D* s_icons = NULL;

static Texture2D* iconAtlas() {
    if (!s_icons) {
        // genMips TRUE: the LINEAR_MIPMAP_LINEAR below needs the chain. Since P.15 a non-mip load
        // builds none, and the atlas sampled as an incomplete texture — every icon a black square
        // (found by U.5's shots, 2026-10-14).
        s_icons = new Texture2D("ui_icons.png", false, true);
        Pen::texture(s_icons->name);
        R::TexDesc d = {};   // LINEAR_MIPMAP_LINEAR / LINEAR, CLAMP_TO_EDGE both ways
        d.mipmaps = true; d.linear = true; d.clampS = true; d.clampT = true;
        R::texSampling(s_icons->name, d);
    }
    return s_icons;
}

// K.7-3c: the world's pack-icon atlas: 512 x 256 (8 x 4 cells), RGBA, built from `s_packPx` on first draw.
static std::vector<uint8_t> s_packPx;      // 64*64*4 per icon, cell order
static Texture2D*           s_packAtlas = NULL;
static const int            kPackAtlasW = UIICON_PACK_GRID_W * UIICON_CELL_PX, kPackAtlasH = 4 * UIICON_CELL_PX;

void setPackIcons(const std::vector<const uint8_t*>& rgba64) {
    delete s_packAtlas;   // ~Texture2D destroys the GL texture through R::
    s_packAtlas = NULL;
    s_packPx.clear();
    const size_t cell = (size_t)UIICON_CELL_PX * UIICON_CELL_PX * 4;
    const size_t n = std::min(rgba64.size(), (size_t)(UIICON_PACK_GRID_W * 4));
    for (size_t i = 0; i < n; ++i) s_packPx.insert(s_packPx.end(), rgba64[i], rgba64[i] + cell);
}
const uint8_t* packIconPixels(int i) {
    return i >= 0 && i < packIconCount() ? &s_packPx[(size_t)i * UIICON_CELL_PX * UIICON_CELL_PX * 4] : NULL;
}
int packIconCount() { return (int)(s_packPx.size() / ((size_t)UIICON_CELL_PX * UIICON_CELL_PX * 4)); }

static Texture2D* packAtlas() {
    if (!s_packAtlas && !s_packPx.empty()) {
        std::vector<uint8_t> img((size_t)kPackAtlasW * kPackAtlasH * 4, 0);
        const int n = packIconCount();
        for (int i = 0; i < n; ++i) {
            const int cx = (i % UIICON_PACK_GRID_W) * UIICON_CELL_PX, cy = (i / UIICON_PACK_GRID_W) * UIICON_CELL_PX;
            for (int y = 0; y < UIICON_CELL_PX; ++y)
                memcpy(&img[((size_t)(cy + y) * kPackAtlasW + cx) * 4], &s_packPx[((size_t)i * UIICON_CELL_PX + y) * UIICON_CELL_PX * 4],
                       (size_t)UIICON_CELL_PX * 4);
        }
        s_packAtlas = new Texture2D(img.data(), kTexture2DPixelFormat_RGBA8888, kPackAtlasW, kPackAtlasH,
                                    CGSizeMake(kPackAtlasW, kPackAtlasH), true);
        Pen::texture(s_packAtlas->name);
        R::TexDesc d = {};   // as the built-in atlas: LINEAR_MIPMAP_LINEAR / LINEAR, CLAMP_TO_EDGE
        d.mipmaps = true; d.linear = true; d.clampS = true; d.clampT = true;
        R::texSampling(s_packAtlas->name, d);
    }
    return s_packAtlas;
}

void picture(unsigned tex, CGRect r) {
    if (!tex) return;
    const float k = uiScale();
    const float x0 = r.origin.x * k, y0 = r.origin.y * k, x1 = (r.origin.x + r.size.width) * k, y1 = (r.origin.y + r.size.height) * k;
    const float v[] = { x0, y0, 0,  x1, y0, 0,  x0, y1, 0,  x1, y1, 0 };
    const float uv[] = { 0, 1,  1, 1,  0, 0,  1, 0 };
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
    Pen::texture(tex);
    Pen::strip(v, uv, 0, 4);
}

// The atlas an id is a cell of (NULL: not loaded) and the cell's texture rect; true: the packs' atlas.
static bool iconCell(int id, Texture2D** tex, float* s0, float* t0, float* s1, float* t1) {
    int cols = UIICON_GRID, rows = UIICON_GRID, col, row;
    Texture2D* t;
    bool pack = false;
    if (id >= UIICON_PACK_BASE && id - UIICON_PACK_BASE < packIconCount()) {
        const int i = id - UIICON_PACK_BASE;
        cols = UIICON_PACK_GRID_W; rows = 4; col = i % cols; row = i / cols;
        t = packAtlas();
        pack = true;
    } else {
        if (id < 0 || id >= UIICON_COUNT) id = UIICON_FALLBACK;
        col = UIIconCol(id); row = UIIconRow(id);
        t = iconAtlas();
    }
    *tex = t;
    // t = 0 is the PNG's TOP row (Texture2D::drawInRect's convention), and y is up here, so the
    // quad's top edge takes the cell's t0.
    *s0 = col / (float)cols; *s1 = (col + 1) / (float)cols;
    *t0 = row / (float)rows; *t1 = (row + 1) / (float)rows;
    return pack;
}

void icon(int id, CGRect r, Color c, bool mirrored) {
    if (r.size.width <= 0.0f || r.size.height <= 0.0f) return;
    Texture2D* t;
    float s0, t0, s1, t1;
    iconCell(id, &t, &s0, &t0, &s1, &t1);
    if (!t || !t->name) return;
    if (mirrored) std::swap(s0, s1);
    const float k = uiScale();
    const float x0 = r.origin.x * k, y0 = r.origin.y * k;
    const float x1 = (r.origin.x + r.size.width) * k, y1 = (r.origin.y + r.size.height) * k;
    const float v[] = { x0, y0, 0,  x1, y0, 0,  x0, y1, 0,  x1, y1, 0 };
    const float uv[] = { s0, t1,  s1, t1,  s0, t0,  s1, t0 };
    Pen::color(c.r, c.g, c.b, c.a);
    Pen::texture(t->name);
    Pen::strip(v, uv, 0, 4);
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
}

void IconBatch::add(int id, CGRect r, Color c) {
    if (r.size.width <= 0.0f || r.size.height <= 0.0f) return;
    Texture2D* t;
    float s0, t0, s1, t1;
    std::vector<V>& out = v_[iconCell(id, &t, &s0, &t0, &s1, &t1) ? 1 : 0];
    const float k = uiScale();
    const float x0 = r.origin.x * k, y0 = r.origin.y * k;
    const float x1 = (r.origin.x + r.size.width) * k, y1 = (r.origin.y + r.size.height) * k;
    const V a = {x0, y0, 0, c.r, c.g, c.b, c.a, s0, t1}, b = {x1, y0, 0, c.r, c.g, c.b, c.a, s1, t1},
            e = {x0, y1, 0, c.r, c.g, c.b, c.a, s0, t0}, f = {x1, y1, 0, c.r, c.g, c.b, c.a, s1, t0};
    out.insert(out.end(), {a, b, e, b, f, e});
}

void IconBatch::flush() {
    static const R::VertexFormat fmt = {sizeof(V), {R::A_F32, 3, 0}, {R::A_F32, 4, 12}, {R::A_F32, 2, 28}, {}, {}, {}, {}};
    for (int i = 0; i < 2; ++i) {
        if (v_[i].empty()) continue;
        Texture2D* t = i ? packAtlas() : iconAtlas();
        if (t && t->name) {
            R::setState(R::State{R::B_ALPHA, false, false, false, 0.0f, 0.0f});
            R::Geometry g = {};
            g.fmt = &fmt; g.vmem = v_[i].data(); g.itype = R::I_NONE; g.first = 0; g.count = (int)v_[i].size(); g.prim = R::TRIANGLES;
            R::draw2D(g, t->name, R::Rgba{1, 1, 1, 1});
        }
        v_[i].clear();
    }
}

// --- controller button pictures -------------------------------------------------------------
int padGlyphOf(int code) {
    for (const PadGlyph* g = kPadGlyphs[eden_pad_kind(code)]; g->code >= 0; ++g) if (g->code == code) return g->cell;
    return -1;
}
int padGlyph(const char* action) { return padGlyphOf(eden_padbind_get(eden_padbind_index(action))); }

static float devicePx() { return eden_ui_raster_density() * uiScale(); }   // per engine point
float padGlyphSize() {
    const float px = devicePx();
    return PAD_GLYPH_PX * std::max(1.0f, std::round(osPt(16.0f) * px / PAD_GLYPH_PX)) / px;
}

void drawPadGlyph(int cell, float x, float yMid) {
    static Texture2D* sheet = NULL;      // nearest, as the engine's own art
    if (cell < 0) return;
    if (!sheet) {
        sheet = new Texture2D("pad_glyphs.png", false, false);
        Pen::texture(sheet->name);
        R::TexDesc d = {};
        d.clampS = true; d.clampT = true;
        R::texSampling(sheet->name, d);
    }
    if (!sheet->name) return;
    const float px = devicePx(), k = uiScale(), sz = padGlyphSize();
    const float x0 = std::round(x * px) / px * k, y0 = std::round((yMid - sz * 0.5f) * px) / px * k;
    const float x1 = x0 + sz * k, y1 = y0 + sz * k, c = 1.0f / PAD_GLYPH_GRID;
    const float s0 = (cell % PAD_GLYPH_GRID) * c, t0 = (cell / PAD_GLYPH_GRID) * c;
    const float v[] = { x0, y0, 0,  x1, y0, 0,  x0, y1, 0,  x1, y1, 0 };
    const float uv[] = { s0, t0 + c,  s0 + c, t0 + c,  s0, t0,  s0 + c, t0 };
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
    Pen::texture(sheet->name);
    Pen::strip(v, uv, 0, 4);
}

// --- text ----------------------------------------------------------------------------------
// Where no font loaded the seam measures 0, and a character counts as this much of the size.
static const float kAvgGlyph = 0.52f;

// `text`'s width in points at `pt`, measured at the pixel size the raster draws it at.
static float textWidth(const std::string& text, float pt, Face face) {
    const float k = uiScale() * eden_ui_raster_density();
    eden_text_raster_set_face(face);
    const float w = eden_text_raster_measure(text.c_str(), pt * k) / k;
    eden_text_raster_set_face(FACE_BODY);
    return w > 0.0f ? w : text.size() * kAvgGlyph * pt;
}

static int potAtLeast(int v) { int p = 32; while (p < v) p <<= 1; return p; }

Label::Label() : m_keep(0), m_gen(0), m_density(1.0f), m_pt(15.0f), m_texW(512), m_texH(64),
                 m_align(UITextAlignmentCenter), m_boxW(0), m_face(FACE_DISPLAY), m_width(0), m_lead(1.28f), m_style(-1) {}
Label::~Label() { clear(); }

void Label::clear() {
    for (size_t i = 0; i < m_lines.size(); i++) if (m_lines[i]) delete m_lines[i];
    m_lines.clear();
    m_text.clear();
    m_width = 0;
}

static int  s_rerasters = 0, s_staleBlits = 0;
static bool s_noReraster = false;
void debugRasterStats(int* rerasters, int* staleBlits, bool reset) {
    if (rerasters) *rerasters = s_rerasters;
    if (staleBlits) *staleBlits = s_staleBlits;
    if (reset) s_rerasters = s_staleBlits = 0;
}
void debugNoReraster(bool on) { s_noReraster = on; }

// UI.2 (S2): a label is rasterised at the density of the drawable it was built for. Moving the window
// from a 1x to a 2x monitor keeps the point space (so no relayout re-sets it) but doubles the density:
// without this the old raster was magnified 2x through NEAREST (or a 2x one minified on the 1x).
// Re-set from the kept arguments; the text is copied first because set() clears m_text.
void Label::refresh() const {
    if (m_lines.empty() || s_noReraster) return;
    const bool rescaled = m_style >= 0 && txt((Txt)m_style) != m_pt;   // a style's label follows the menu scale
    if (m_gen == eden_ui_raster_generation() && !rescaled) return;
    const std::string text = m_text;
    const_cast<Label*>(this)->build(text.c_str(), rescaled ? txt((Txt)m_style) : m_pt, m_align, m_boxW, m_face, m_keep);
    s_rerasters++;
}

float Label::lineHeight() const { return m_pt * m_lead; }
float Label::height() const     { return m_lines.size() * lineHeight(); }

// UI.3: `text` cut at a UTF-8 boundary and "..." appended until it measures <= maxW points.
std::string Label::ellipsize(const char* text, float pt, Face face, float maxW) {
    std::string t = text;
    if (textWidth(t, pt, face) > maxW) {
        while (!t.empty()) {
            size_t n = t.size() - 1;
            while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n;
            t.resize(n);
            while (!t.empty() && t.back() == ' ') t.pop_back();
            if (textWidth(t + "...", pt, face) <= maxW) break;
        }
        t += "...";
    }
    return t;
}

void Label::setClip(float maxW) {
    if (maxW == m_clip) return;
    m_clip = maxW;
    if (m_text.empty()) return;
    const std::string text = m_text;
    build(text.c_str(), m_pt, m_align, m_boxW, m_face, m_keep);
}

void Label::set(const char* text, float pt, UITextAlignment align, float maxWidth, Face face, int keepLastLines) {
    m_style = -1;
    m_lead = 1.28f;
    build(text, pt, align, maxWidth, face, keepLastLines);
}

void Label::set(const char* text, Txt style, UITextAlignment align, float maxWidth, int keepLastLines) {
    const TextStyle st = textStyle(style);
    m_style = style;
    m_lead = st.lead;
    build(text, osPt(st.pt), align, maxWidth, st.face, keepLastLines);
}

void Label::build(const char* text, float pt, UITextAlignment align, float maxWidth, Face face,
                  int keepLastLines) {
    clear();
    m_pt = pt;
    m_align = align;
    m_boxW = maxWidth;
    m_face = face;
    m_keep = keepLastLines;
    m_gen = eden_ui_raster_generation();
    if (!text || !*text) return;
    m_text = text;
    // UI.3: a one-line label with a clip width ends in "..." instead of being cut by the box.
    std::string clipped;
    if (m_clip > 0.0f && maxWidth <= 0.0f) {
        clipped = ellipsize(text, pt, face, m_clip);
        text = clipped.c_str();
    }

    auto fits = [&](const std::string& t) { return maxWidth <= 0.0f || textWidth(t, pt, face) <= maxWidth; };

    // Greedy word wrap. A single word longer than the line is left long rather than hyphenated —
    // it is a world name or a button label, and clipping one is better than inventing a break.
    std::vector<std::string> lines;
    std::string cur;
    const char* p = text;
    while (*p) {
        const char* e = p;
        while (*e && *e != ' ') e++;
        std::string word(p, e - p);
        // The field's mode: a word too long for any line is cut into line-sized pieces.
        while (keepLastLines > 0 && !fits(word)) {
            const std::string head = cur.empty() ? "" : cur + " ";
            size_t room = 0;
            for (;;) {   // whole UTF-8 characters, as many as fit
                size_t next = room + 1;
                while (next < word.size() && ((unsigned char)word[next] & 0xC0) == 0x80) next++;
                if (next > word.size() || !fits(head + word.substr(0, next))) {
                    if (room == 0 && cur.empty()) room = std::min(next, word.size());   // one wider than the line: never loop
                    break;
                }
                room = next;
            }
            if (room > 0) cur = head + word.substr(0, room);
            lines.push_back(cur);
            cur.clear();
            word = word.substr(room);
        }
        if (cur.empty())                  cur = word;
        else if (fits(cur + " " + word)) cur += " " + word;
        else { lines.push_back(cur); cur = word; }
        p = (*e == ' ') ? e + 1 : e;
    }
    if (!cur.empty()) lines.push_back(cur);
    if (lines.empty()) return;
    if (keepLastLines > 0 && (int)lines.size() > keepLastLines)
        lines.erase(lines.begin(), lines.end() - keepLastLines);

    const float s = uiScale();
    // The raster box, in ortho units (pt * scale): as wide as the text, in steps of 32. A power of two would be up
    // to twice that, and past the raster's cap a box loses density, which blurs the line.
    float widest = 0.0f;
    for (const std::string& l : lines) widest = std::max(widest, textWidth(l, pt, face));
    m_texW = ((int)std::ceil(widest * s) + 16 + 31) / 32 * 32;
    m_texH = potAtLeast((int)std::ceil(pt * s * 1.6f));
    // N.4.8: rasterised at the drawable's real density (texels per ortho unit), so text is 1:1
    // on device pixels instead of magnified through NEAREST. Layout above stays in ortho units.
    const float density = eden_ui_raster_density();
    m_density = density;

    // The face is a sticky seam switch, so it is set for exactly these rasters and put back:
    // every non-kit caller of the raster (statusbar.cpp) expects the body face.
    eden_text_raster_set_face(face);
    for (size_t i = 0; i < lines.size(); i++) {
        m_lines.push_back(new Texture2D(lines[i],
                                        CGSizeMake(m_texW, m_texH), align,
                                        (float)(pt * s), density));
        // N.5.11: measured at the same pixel size the raster used, back to points. UI.1: that size is
        // pt * s * density (the texture's own, after its size cap), not pt * s: Jersey's grid snap made
        // the two differ, so on the Air 2 (density 1.8) text drew wider than it was measured (X.36).
        const float d = m_lines.back()->density();
        float w = eden_text_raster_measure(lines[i].c_str(), pt * s * d) / (s * d);
        if (w <= 0.0f) w = lines[i].size() * kAvgGlyph * pt;
        if (w > m_width) m_width = w;
    }
    eden_text_raster_set_face(FACE_BODY);
}

// drawText scales the rect ORIGIN by SCALE_* but draws the texture at its raw pixel extent, so
// the origin that lands a m_texH-pixel texture centred on a point-space row is derived here.
void Label::blit(Texture2D* t, float x, float yTop) const {
    if (!t) return;
    if (m_density != eden_ui_raster_density()) s_staleBlits++;   // UI.2: refresh() missed one
    const float s = uiScale();
    t->drawText(CGRectMake(x, yTop - lineHeight() * 0.5f - m_texH / (2.0f * s), m_texW, m_texH));
}

void Label::draw(float x, float yTop, Color c) const {
    refresh();
    if (g_dbgRec && !m_lines.empty()) debugRecordText(m_text.c_str(), m_face, m_pt);
    Pen::color(c.r, c.g, c.b, c.a);
    for (size_t i = 0; i < m_lines.size(); i++) blit(m_lines[i], x, yTop - i * lineHeight());
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
}

void Label::drawCentered(float cx, float yTop, Color c) const {
    refresh();   // before m_texW is read: a re-raster can change it
    draw(cx - m_texW / (2.0f * uiScale()), yTop, c);
}

void Label::drawShadowed(float x, float yTop, Color c, Color shadow) const {
    refresh();
    const float o = keyline(1);
    draw(x + o, yTop - o, shadow);
    draw(x, yTop, c);
}

void Label::drawChrome(float cx, float yTop, Color c, Color shadow) const {
    const float o = m_style >= 0 ? keyline(1) : u();   // down-right => +x / -y
    drawCentered(cx + o, yTop - o, shadow);
    drawCentered(cx, yTop, c);
}

// --- Toast (N.5.11) ------------------------------------------------------------------------
// eden-ui.css `.eden-toast`: padding 4u 12u, rgba(44,43,43,.85), a 2u gray-500 keyline,
// display-sm (22u) white text, a 200 ms opacity transition. The web one sits at top: 12%; this
// one sits near the bottom edge, where the stock status line was (the user's call, 2026-10-10).
static const float kToastFade  = 0.2f;
static const float kToastNever = 1000.0f;   // statusbar.cpp's `thresh`: never expires

static float toastMaxTextWidth() { return safeRect().size.width - du(160); }

// --- hints over play -------------------------------------------------------------------------
const Color kHintShade = rgb(0x000000, 0.8f);
static std::map<std::string, Label>& hintLabels() { static std::map<std::string, Label> labels; return labels; }
int hintLabelsHeld() { return (int)hintLabels().size(); }
const Label& hintLabel(const char* text) {
    Label& l = hintLabels()[text];
    if (l.empty()) l.set(text, TXT_BTN, UITextAlignmentLeft);
    return l;
}
float hintButtonWidth(int code, bool pad) {
    if (!pad) return std::max(padGlyphSize(), hintLabel(eden_keybind_code_label(code)).width() + du(8));
    return padGlyphOf(code) >= 0 ? padGlyphSize() : hintLabel(eden_padbind_code_label(code)).width();
}
void addHintFrame(FillBatch& to, int code, bool pad, float x, float yMid) {
    const float size = padGlyphSize();
    if (!pad) to.border(CGRectMake(x, yMid - size * 0.5f, hintButtonWidth(code, false), size), u(), rgb(0xffffff, 0.9f));
}
void drawHintButton(int code, bool pad, float x, float yMid, Color c) {
    if (!pad) {
        const Label& key = hintLabel(eden_keybind_code_label(code));
        const float w = hintButtonWidth(code, false);
        FillBatch frame;
        addHintFrame(frame, code, pad, x, yMid);
        frame.flush();
        key.draw(x + (w - key.width()) * 0.5f, yMid + key.height() * 0.5f, kWhite);
        return;
    }
    const int g = padGlyphOf(code);
    if (g >= 0) { Pen::textured(true); drawPadGlyph(g, x, yMid); return; }
    const Label& l = hintLabel(eden_padbind_code_label(code));
    l.drawShadowed(x, yMid + l.height() * 0.5f, c, kHintShade);
}

// --- WordSheet ---------------------------------------------------------------------------------
extern "C" void eden_rasterize_text_rgba(const char* text, int width, int height, float fontPx, int align, unsigned char* out);
static int wordBoxH(float pt) { return potAtLeast((int)std::ceil(pt * uiScale() * 1.6f)); }   // Label::build's m_texH
static float rasterDensity() { const float d = eden_ui_raster_density(); return d > 0.0f ? d : 1.0f; }

float WordSheet::height() { return osPt(textStyle(TXT_BTN).pt) * textStyle(TXT_BTN).lead; }

const WordSheet::Word& WordSheet::word(const std::string& text) {
    const TextStyle st = textStyle(TXT_BTN);
    const float pt = osPt(st.pt), k = uiScale() * rasterDensity(), px = pt * k;   // texels a point, and the letters' size in them
    if (m_gen != eden_ui_raster_generation() || m_pt != pt) {
        flush();
        if (m_tex) R::texDestroy(m_tex);
        m_tex = 0;
        m_words.clear();
        m_gen = eden_ui_raster_generation();
        m_pt = pt;
    }
    const auto it = m_words.find(text);
    if (it != m_words.end()) return it->second;
    if (!m_tex) {
        m_side = 512;
        while (m_side < 20 * px) m_side *= 2;
        R::TexDesc d = {};
        d.w = d.h = m_side;
        d.format = R::TF_LA88;
        d.clampS = d.clampT = true;
        d.label = "words";
        m_tex = R::texCreate(d, std::vector<uint8_t>((size_t)m_side * m_side * 2, 0).data());
        m_x = m_y = m_row = 0;
    }
    // The raster a Label makes of it, less the empty texels round its ink.
    const float wide = textWidth(text, pt, st.face);
    const int W = std::min(m_side, (int)std::ceil(wide * k) + 16), H = (int)lroundf(wordBoxH(pt) * rasterDensity());
    std::vector<uint8_t> rgba((size_t)W * H * 4, 0);
    eden_text_raster_set_face(st.face);
    eden_rasterize_text_rgba(text.c_str(), W, H, px, UITextAlignmentLeft, rgba.data());
    eden_text_raster_set_face(FACE_BODY);
    int x0 = W, x1 = 0, y0 = H, y1 = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (rgba[4 * ((size_t)y * W + x) + 3]) { x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1); }
    Word w = {wide, 0, 0, std::max(0, x1 - x0), std::max(0, y1 - y0), x0, H - y0};
    if (w.w && w.h) {
        if (m_x + w.w > m_side) { m_x = 0; m_y += m_row; m_row = 0; }
        if (m_y + w.h > m_side) {   // full: over again, with what is asked for from now on
            flush();
            m_words.clear();
            m_x = m_y = m_row = 0;
        }
        w.x = m_x;
        w.y = m_y;
        m_x += w.w + 1;
        m_row = std::max(m_row, w.h + 1);
        std::vector<uint8_t> ink((size_t)w.w * w.h * 2);
        for (int y = 0; y < w.h; ++y)
            for (int x = 0; x < w.w; ++x) {
                ink[2 * ((size_t)y * w.w + x)] = 255;
                ink[2 * ((size_t)y * w.w + x) + 1] = rgba[4 * ((size_t)(y0 + y) * W + x0 + x) + 3];
            }
        R::texUpdate(m_tex, w.x, w.y, w.w, w.h, R::TF_LA88, ink.data());
    }
    return m_words.emplace(text, w).first->second;
}

void WordSheet::draw(const std::string& s, float x, float yTop, Color c) {
    const Word w = word(s);
    if (g_dbgRec) debugRecordText(s.c_str(), textStyle(TXT_BTN).face, m_pt);
    if (!w.w || !w.h) return;
    // Where Label::blit and Texture2D::drawText put it: its box's corner on a device pixel.
    const float k = uiScale(), d = rasterDensity(), side = (float)m_side;
    const float left = roundf(x * k * d), bottom = roundf(((yTop - height() * 0.5f) * k - wordBoxH(m_pt) * 0.5f) * d);
    const float x0 = (left + w.left) / d, x1 = (left + w.left + w.w) / d, y1 = (bottom + w.up) / d, y0 = (bottom + w.up - w.h) / d;
    const float s0 = w.x / side, s1 = (w.x + w.w) / side, t0 = w.y / side, t1 = (w.y + w.h) / side;
    const V a = {x0, y0, 0, c.r, c.g, c.b, c.a, s0, t1}, b = {x1, y0, 0, c.r, c.g, c.b, c.a, s1, t1},
            e = {x0, y1, 0, c.r, c.g, c.b, c.a, s0, t0}, f = {x1, y1, 0, c.r, c.g, c.b, c.a, s1, t0};
    m_v.insert(m_v.end(), {a, b, e, b, f, e});
}

void WordSheet::flush() {
    if (m_v.empty()) return;
    static const R::VertexFormat fmt = {sizeof(V), {R::A_F32, 3, 0}, {R::A_F32, 4, 12}, {R::A_F32, 2, 28}, {}, {}, {}, {}};
    R::setState(R::State{R::B_ALPHA, false, false, false, 0.0f, 0.0f});
    R::Geometry g = {};
    g.fmt = &fmt; g.vmem = m_v.data(); g.itype = R::I_NONE; g.first = 0; g.count = (int)m_v.size(); g.prim = R::TRIANGLES;
    R::draw2D(g, m_tex, R::Rgba{1, 1, 1, 1});
    m_v.clear();
    if (m_y > m_side * 3 / 4) {   // nearly full: over again between two frames, not in the middle of one
        m_words.clear();
        m_x = m_y = m_row = 0;
    }
}

static float g_toastLift = 0.0f;
void Toast::setLift(float pts) { g_toastLift = pts; }

Toast::Toast() : m_life(0), m_age(0), m_builtU(0) {}

void Toast::show(const char* utf8, float seconds) {
    const std::string t = utf8 ? utf8 : "";
    if (t.empty()) { clear(); return; }
    const bool wasVisible = visible();
    m_life = seconds;
    if (wasVisible && t == m_text) return;
    if (!wasVisible) m_age = 0;
    m_text = t;
    m_builtU = u();
    m_label.set(m_text.c_str(), du(22), UITextAlignmentCenter, toastMaxTextWidth(), FACE_DISPLAY);
}

void Toast::clear() {
    m_text.clear();
    m_label.clear();
    m_life = 0;
}

void Toast::update(float etime) {
    if (m_text.empty()) return;
    m_age += etime;
    if (m_life < kToastNever) m_life -= etime;
    if (m_life <= 0) { clear(); return; }
    // The window was resized under a showing toast: re-wrap at the new scale.
    if (u() != m_builtU) {
        m_builtU = u();
        m_label.set(m_text.c_str(), du(22), UITextAlignmentCenter, toastMaxTextWidth(), FACE_DISPLAY);
    }
}

CGRect Toast::rect() const {
    float tw = m_label.width();
    if (tw > toastMaxTextWidth()) tw = toastMaxTextWidth();
    const float w = tw + 2 * du(12);
    const float h = m_label.height() + 2 * du(4);
    // Above the home bar, and above the controller's hint bar when that is at the bottom of the screen.
    const CGRect bar = Focus::hintBar(), sr = bar.size.width > 0.0f && bar.origin.y < menuRect().origin.y ? menuRect() : safeRect();
    return CGRectMake(sr.origin.x + (sr.size.width - w) * 0.5f, sr.origin.y + du(16) + g_toastLift, w, h);
}

void Toast::render() const {
    if (!visible() || m_label.empty()) return;
    float a = m_age / kToastFade;
    if (m_life < kToastNever && m_life / kToastFade < a) a = m_life / kToastFade;
    if (a > 1.0f) a = 1.0f;
    if (a <= 0.0f) return;
    const CGRect r = rect();
    fill(r, C(0x2c2b2b, 0.85f * a));
    border(r, 2 * u(), C(0x646464, a));
    Color c = kWhite;
    c.a = a;
    m_label.drawCentered(r.origin.x + r.size.width * 0.5f, r.origin.y + r.size.height - du(4), c);
}

// --- Button --------------------------------------------------------------------------------
Button::Button() : m_asked(TXT_BTN), m_style(TXT_BTN), m_hudPt(0.0f), m_pressed(false), m_enabled(true), m_muted(false), m_small(false), m_tone(TONE_DEFAULT), m_icon(-1), m_glyph(-1),
                   m_fitPad(-1.0f), m_minW(0.0f), m_maxW(0.0f), m_drop(2) {
    m_rect = CGRectMake(0, 0, 0, 0);
    m_hit = CGRectMake(0, 0, 0, 0);
}
Button::~Button() {}

static const float kBtnIcon = 14.0f, kBtnIconGap = 4.0f, kBtnMinW = 44.0f;

// The label is only rasterised once the box is known: its wrap width is the box's. A caller
// therefore sets the text first and the rect last, and every setter is idempotent.
void Button::putLabel(float maxW) {
    if (m_hudPt > 0.0f) m_label.set(m_text.c_str(), m_hudPt, UITextAlignmentCenter, maxW);
    else m_label.set(m_text.c_str(), m_style, UITextAlignmentCenter, maxW);
}

// The one fit rule: a label wider than its room steps down from the large size to the small one, then a
// shrink-wrapped button ends in "..." and a fixed one wraps. A shrink-wrapped button's room is its maxWidth
// (0 = unbounded), a fixed one's is the rect less 6 pt a side. Text and width alone decide, so it never flickers.
void Button::rebuildLabel() {
    const float padW = 2.0f * osPt(m_fitPad >= 0.0f ? m_fitPad : 6.0f);
    const float iconW = m_icon >= 0 ? osPt(kBtnIcon) + osPt(kBtnIconGap) : 0.0f;
    const bool fit = m_fitPad >= 0.0f;
    if (m_text.empty() || (!fit && m_rect.size.width <= 0.0f)) m_label.clear();
    else {
        const float room = fit ? (m_maxW > 0.0f ? m_maxW - padW - iconW : 0.0f) : m_rect.size.width - padW;
        m_label.setClip(0.0f);
        m_style = m_asked;
        putLabel();
        if (m_style == TXT_BTN_L && (m_small || ((room > 0.0f || !fit) && m_label.width() > room))) { m_style = TXT_BTN; putLabel(); }
        if (fit && room > 0.0f && m_label.width() > room) m_label.setClip(room);
        if (!fit && m_label.width() > room) putLabel(room);
    }
    if (!fit) return;
    m_rect.size.width = fitWidth();
    if (m_maxW > 0.0f) m_rect.size.width = std::min((float)m_rect.size.width, m_maxW);
}

bool Button::stepsDown(float w) const {
    return m_asked == TXT_BTN_L && textWidth(m_text, txt(TXT_BTN_L), FACE_STRONG) > w - 2.0f * osPt(6);
}
void Button::setSmallText(bool on) { if (on != m_small) { m_small = on; rebuildLabel(); } }

void Button::sizeToFit(float padX) {
    m_fitPad = padX < 0.0f ? 0.0f : padX;
    rebuildLabel();
}

float Button::fitWidth() const {
    float w = m_label.empty() ? 0.0f : m_label.width();
    if (m_icon >= 0) w += osPt(kBtnIcon) + (m_label.empty() ? 0.0f : osPt(kBtnIconGap));
    w += 2.0f * osPt(m_fitPad >= 0.0f ? m_fitPad : 9.0f);
    return std::max(w, std::max(osPt(kBtnMinW), m_minW));
}

void Button::setLabel(const char* text, Txt style) {
    m_asked = style;
    m_hudPt = 0.0f;
    m_text = text ? text : "";
    rebuildLabel();
}
void Button::setHudLabel(const char* text, float pt) {
    m_hudPt = pt;
    m_text = text ? text : "";
    rebuildLabel();
}

void Button::setMinWidth(float w) { if (w != m_minW) { m_minW = w; rebuildLabel(); } }
void Button::setMaxWidth(float w) { if (w != m_maxW) { m_maxW = w; rebuildLabel(); } }

// Only a WIDTH change re-wraps. Screens call setRect() from a per-frame layout(), and until 5.4
// this rebuilt the label every time — a texture upload (and, since N.4.9, a glFlush) per button
// per frame on every converted screen. Position changes need nothing: the label draws at render().
void Button::setRect(CGRect r) {
    if (m_fitPad >= 0.0f) {                   // shrink-wrapped: the width is the content's
        const bool rebuild = m_label.empty() && !m_text.empty();
        m_rect = r;
        m_rect.size.width = m_maxW > 0.0f ? std::min(fitWidth(), m_maxW) : fitWidth();
        if (rebuild) rebuildLabel();
        return;
    }
    const bool rewrap = (r.size.width != m_rect.size.width) || m_label.empty();
    m_rect = r;
    if (rewrap) rebuildLabel();
}

bool Button::hit(float x, float y) const { return m_enabled && inBox(m_rect, m_hit, x, y); }

// A tone's face, and its face while pressed (Button::Tone order).
static const Color kToneFace[][2] = {
    { rgb(0xcccccc), rgb(0x8c8c8c) },   // DEFAULT
    { rgb(0xb4dda8), rgb(0x89c31f) },   // POSITIVE
    { rgb(0xd2aaaa), rgb(0xc0392b) },   // DANGER
    { rgb(0xa3dded), rgb(0x2aa8c4) },   // INFO
    { rgb(0xa7a7a7), rgb(0x8c8c8c) },   // CANCEL
    { rgb(0xa8deaa), rgb(0x89c31f) },   // WORLDS
};
static const Color kRedInk = { 0x7a/255.0f, 0x02/255.0f, 0x05/255.0f, 1.0f };   // a destructive label

void Button::render() const {
    debugRecord(m_text.empty() ? "button" : m_text.c_str(), m_rect);
    debugRecordHit(m_hudPt > 0.0f ? "hud" : m_text.empty() ? "button" : m_text.c_str(), m_rect, m_hit, m_asked == TXT_BTN_L ? tok(TOK_BTN_L) : 0.0f);
    if (m_hudPt > 0.0f) hudBevel(m_rect, m_pressed ? BEVEL_PRESSED : BEVEL_RAISED);
    else buttonBevel(m_rect, m_pressed, kToneFace[m_tone][m_pressed ? 1 : 0], m_drop);
    const float k2 = keyline(2);
    const CGRect in = CGRectMake(m_rect.origin.x + k2, m_rect.origin.y + k2, m_rect.size.width - 2*k2, m_rect.size.height - 2*k2);
    // UX.7: hover is a wash inside the keyline (lime on a grey face, white on a coloured one).
    if (m_enabled && !m_pressed && hoverAt(m_rect, m_hit))
        fill(in, m_tone == TONE_DEFAULT || m_tone == TONE_CANCEL ? C(0xc6f175, 0.40f) : C(0xffffff, 0.35f));
    if (m_enabled) focusAdd(this, 0, s_focusGroup ? FI_TAB : FI_BUTTON, m_rect, m_pressed);
    focusRing(this, 0, m_rect);
    // The icon takes the label's colour, so a press inverts it the way `currentColor` did.
    const Color ink = !m_enabled ? kKeyline
                    : m_pressed ? kTextPressed : m_tone == TONE_DANGER ? kRedInk : kText;
    float cx = m_rect.origin.x + m_rect.size.width * 0.5f;
    if (m_icon >= 0) {
        if (m_label.empty()) {                // an icon tile: the icon IS the content
            const float sz = std::min(m_rect.size.width, m_rect.size.height) * 0.6f;
            icon(m_icon, CGRectMake(cx - sz * 0.5f, m_rect.origin.y + (m_rect.size.height - sz) * 0.5f,
                                    sz, sz), ink);
            return;
        }
        // Icon + label centred as one group; the label centres on what is left after the icon.
        const float isz = osPt(kBtnIcon), gap = osPt(kBtnIconGap);
        const float group = isz + gap + m_label.width();
        const float gx = cx - group * 0.5f;
        icon(m_icon, CGRectMake(gx, m_rect.origin.y + (m_rect.size.height - isz) * 0.5f, isz, isz), ink);
        cx = gx + isz + gap + m_label.width() * 0.5f;
    }
    if (m_glyph >= 0) {                       // likewise, or alone
        const float gsz = padGlyphSize(), gap = m_label.empty() ? 0.0f : osPt(kBtnIconGap);
        const float gx = cx - (gsz + gap + m_label.width()) * 0.5f;
        drawPadGlyph(m_glyph, gx, m_rect.origin.y + m_rect.size.height * 0.5f);
        cx = gx + gsz + gap + m_label.width() * 0.5f;
    }
    if (m_label.empty()) return;
    const float yTop = m_rect.origin.y + (m_rect.size.height + m_label.height()) * 0.5f;
    // "Pressed == selected" inverts BOTH the label and its shadow — that inversion is the cue.
    if (!m_enabled) m_label.drawCentered(cx, yTop, kKeyline);
    else if (m_pressed) m_label.drawChrome(cx, yTop, kTextPressed, kBlack);
    else           m_label.drawChrome(cx, yTop, m_muted ? kTextMuted : ink, kWhite);
}

// --- Toggle --------------------------------------------------------------------------------
// The stock art: media/menu_text/ipad~menu_on.png / ipad~menu_off.png (169x50 px, a split pill with
// its own keyline and bottom-right drop shadow, transparent outside it). The box keeps the PNG's
// aspect, 25 pt tall. Muted (a dependent row whose parent is off) washes the pill, not
// the shadow corners, 55% toward the white content face: lighter but still opaque.
static const Color kLimeTop    = { 0xc6/255.0f, 0xf1/255.0f, 0x75/255.0f, 1.0f };   // --eden-green-100
static const Color kLime       = { 0x89/255.0f, 0xc3/255.0f, 0x1f/255.0f, 1.0f };   // --eden-green-500
static const Color kTrack      = { 0x45/255.0f, 0x45/255.0f, 0x45/255.0f, 1.0f };   // --eden-surface-track
static const float kTogglePxW = 169.0f, kTogglePxH = 50.0f;
static const float kToggleBodyW = 164.0f / kTogglePxW, kToggleBodyH = 45.0f / kTogglePxH;   // pill without its shadow

bool inRect(CGRect r, float x, float y) {
    return x >= r.origin.x && x <= r.origin.x + r.size.width &&
           y >= r.origin.y && y <= r.origin.y + r.size.height;
}

Toggle::Toggle() : m_on(false), m_muted(false) { m_rect = m_hit = CGRectMake(0, 0, 0, 0); }

float Toggle::designW() { return osPt(25.0f * kTogglePxW / kTogglePxH); }
float Toggle::designH() { return osPt(25); }

bool Toggle::hit(float x, float y) const { return inBox(m_rect, m_hit, x, y); }

// Loaded once, on first use, never freed. Not sizeToFit: the PNG sits top-left in a POT texture, so
// the quad samples only the image's (169/w, 50/h) corner. LINEAR + mips: drawn at 25 pt on every
// screen, minified on some and magnified on others.
static Texture2D* toggleArt(bool on) {
    static Texture2D* s_art[2] = { NULL, NULL };
    Texture2D*& t = s_art[on ? 1 : 0];
    if (!t) {
        t = new Texture2D(on ? "ipad~menu_on.png" : "ipad~menu_off.png", false, true);
        Pen::texture(t->name);
        R::TexDesc d = {};
        d.mipmaps = true; d.linear = true; d.clampS = true; d.clampT = true;
        R::texSampling(t->name, d);
    }
    return t;
}

void Toggle::render() const {
    debugRecord("toggle", m_rect);
    debugRecordHit("toggle", m_rect, m_hit);
    const CGRect r = m_rect;
    const CGRect body = CGRectMake(r.origin.x, r.origin.y + r.size.height * (1.0f - kToggleBodyH),
                                   r.size.width * kToggleBodyW, r.size.height * kToggleBodyH);
    Texture2D* t = toggleArt(m_on);
    if (t && t->name && t->pixelsWide() && t->pixelsHigh()) {
        // t = 0 is the PNG's TOP row and y is up here, so the quad's top edge takes t = 0.
        const float s1 = kTogglePxW / (float)t->pixelsWide(), t1 = kTogglePxH / (float)t->pixelsHigh();
        const float k = uiScale();
        const float x0 = r.origin.x * k, y0 = r.origin.y * k;
        const float x1 = (r.origin.x + r.size.width) * k, y1 = (r.origin.y + r.size.height) * k;
        const float v[] = { x0, y0, 0,  x1, y0, 0,  x0, y1, 0,  x1, y1, 0 };
        const float uv[] = { 0, t1,  s1, t1,  0, 0,  s1, 0 };
        Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
        Pen::texture(t->name);
        Pen::strip(v, uv, 0, 4);
    }
    if (m_muted) fill(body, C(0xffffff, 0.55f));
    if (hoverAt(m_rect, m_hit)) fill(body, C(0xc6f175, 0.30f));
    focusAdd(this, 0, FI_TOGGLE, m_rect, m_on);
    focusRing(this, 0, m_rect);
}

// --- Slider --------------------------------------------------------------------------------
Slider::Slider() : m_min(0), m_max(1), m_step(0), m_value(0), m_dragging(false), m_notches(false) {
    m_rect = m_hit = CGRectMake(0, 0, 0, 0);
}

void Slider::setRange(float minV, float maxV, float step) {
    m_min = minV;
    m_max = (maxV > minV) ? maxV : minV;
    m_step = step > 0.0f ? step : 0.0f;
    setValue(m_value);
}

// Snapped from MIN, not from zero: a 0.25..3 range in 0.05 steps has to land on 0.25, 0.30 ...
// and rounding v/step would put it on 0.25 only by floating-point luck.
float Slider::snap(float v) const {
    if (v < m_min) v = m_min;
    if (v >= m_max) return m_max;   // the end of the track is max, also off the step grid
    if (m_step > 0.0f) {
        v = m_min + std::floor((v - m_min) / m_step + 0.5f) * m_step;
        if (v > m_max) v = m_max;
    }
    return v;
}

void Slider::setValue(float v) { m_value = snap(v); }

// The thumb's CENTRE travels the track inset by half a thumb at each end, so min and max put the
// thumb flush with the track's ends rather than half off them (what a native range input does).
// The thumb is 14x20 pt on a 10 pt track. Those are CAPS here, not sizes: a compact row hands the
// slider a shorter box, and the thumb and track shrink with it in the same proportions.
static float thumbH(CGRect r) { return std::min(osPt(20), (float)r.size.height); }
static float thumbW(CGRect r) { return thumbH(r) * (14.0f / 20.0f); }

float Slider::valueAt(float x) const {
    const float tw = thumbW(m_rect);
    const float x0 = m_rect.origin.x + tw * 0.5f;
    const float span = m_rect.size.width - tw;
    if (span <= 0.0f || m_max <= m_min) return m_min;
    float t = (x - x0) / span;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return m_min + t * (m_max - m_min);
}

CGRect Slider::thumbRect() const {
    const float tw = thumbW(m_rect), th = thumbH(m_rect);
    const float span = m_rect.size.width - tw;
    const float t = (m_max > m_min) ? (m_value - m_min) / (m_max - m_min) : 0.0f;
    return CGRectMake(m_rect.origin.x + span * t,
                      m_rect.origin.y + (m_rect.size.height - th) * 0.5f, tw, th);
}

bool Slider::hit(float x, float y) const { return inBox(m_rect, m_hit, x, y); }

bool Slider::beginDrag(float x) {
    m_dragging = true;
    return dragTo(x);
}

bool Slider::dragTo(float x) {
    if (!m_dragging) return false;
    const float v = snap(valueAt(x));
    if (v == m_value) return false;
    m_value = v;
    return true;
}

void Slider::render() const {
    debugRecord("slider", m_rect);
    debugRecordHit("slider", m_rect, m_hit);
    const float th = thumbH(m_rect) * (10.0f / 20.0f);
    const float U = keyline(1);
    const CGRect t = thumbRect();
    const CGRect track = CGRectMake(m_rect.origin.x, m_rect.origin.y + (m_rect.size.height - th) * 0.5f - U,
                                    m_rect.size.width, th);   // a point below the thumb's centre
    fill(track, kTrack);
    bevel(track, BEVEL_SUNKEN);
    // The part behind the thumb: amber under a pale lip.
    const CGRect amber = CGRectMake(track.origin.x + U, track.origin.y + 2*U, t.origin.x - track.origin.x, th - 4*U);
    fill(amber, C(0xb99d0e, 1.0f));
    insetTopLeft(amber, 3*U, C(0xf6edc0, 1.0f));
    insetTopLeft(amber, U, C(0x97917a, 1.0f));
    if (m_notches && m_step > 0.0f && m_max > m_min) {
        const float tw = t.size.width, span = m_rect.size.width - tw;
        const int n = (int)std::lround((m_max - m_min) / m_step);
        for (int i = 0; i <= n; i++)
            fill(m_rect.origin.x + tw * 0.5f + span * i / n - U, track.origin.y + 3*U, 2*U, th - 6*U, C(0xffffff, 0.55f));
    }
    // The thumb: a 1 pt border, a 2 pt highlight inside it, the far corner dark, three grip lines.
    fill(t.origin.x + 2*U, t.origin.y - 2*U, t.size.width, t.size.height, C(0x000000, 0.25f));
    fill(t, m_dragging ? kFacePressed : kFaceBottom);
    if (!m_dragging) fill(t.origin.x, t.origin.y + t.size.height - 3*U, t.size.width, 3*U, kFaceTop);
    insetBottomRight(t, 3*U, C(0x646464, 0.47f));
    border(t, U, kKeyline);
    for (int i = 0; i < 3; i++) {
        const float gx = t.origin.x + 4*U, gw = t.size.width - 8*U, gy = t.origin.y + t.size.height - (8 + 2*i) * U;
        fill(gx, gy, gw, U, kWhite);
        fill(gx, gy - U, gw, U, C(0x000000, 0.50f));
    }
    if (!m_dragging && hoverAt(m_rect, m_hit)) fill(t.origin.x + U, t.origin.y + U, t.size.width - 2*U, t.size.height - 2*U, C(0xc6f175, 0.55f));
    // UX.7: Left / Right are taps one step either side of the thumb (a tap jumps the thumb: beginDrag).
    {
        const float tw = thumbW(m_rect), span = m_rect.size.width - tw, range = m_max - m_min;
        const float st = m_step > 0.0f ? m_step : range / 20.0f;
        const float x0 = m_rect.origin.x + tw * 0.5f;
        const float lo = range > 0.0f ? x0 + span * (std::max(m_min, m_value - st) - m_min) / range : x0;
        const float hi = range > 0.0f ? x0 + span * (std::min(m_max, m_value + st) - m_min) / range : x0;
        focusAdd(this, 0, FI_SLIDER, m_rect, false, lo, hi);
    }
    focusRing(this, 0, m_rect);
}

// --- ListRow -------------------------------------------------------------------------------
static const Color kSelectTint = { 0xe4/255.0f, 0xf7/255.0f, 0xbd/255.0f, 1.0f };

ListRow::ListRow() : m_selected(false), m_last(false) { m_chipOn[0] = m_chipOn[1] = false; m_rect = CGRectMake(0, 0, 0, 0); }

void ListRow::setBadges(bool exp, bool mod) {
    const bool on[2] = { exp, mod };
    static const char* const kName[2] = { "EXP", "MOD" };
    for (int i = 0; i < 2; i++) {
        m_chipOn[i] = on[i];
        if (on[i]) m_chip[i].set(kName[i], TXT_BADGE, UITextAlignmentLeft);
        else m_chip[i].clear();
    }
}

void ListRow::setTitle(const char* utf8) { m_title.set(utf8, TXT_ROW, UITextAlignmentLeft); }

void ListRow::setDetail(const char* utf8) {
    if (utf8 && *utf8) m_detail.set(utf8, TXT_BODY, UITextAlignmentLeft);
    else m_detail.clear();
}

bool ListRow::hit(float x, float y) const { return inRect(m_rect, x, y); }

void ListRow::render() const {
    debugRecord("row", m_rect);
    debugRecordHit("row", m_rect, m_rect);
    debugRecordRow(m_rect);
    const CGRect r = m_rect;
    if (m_selected) {
        fill(r, kSelectTint);
    } else if (hoverAt(r, r)) {
        fill(r, C(0xc6f175, 0.22f));           // UX.7: half the selection tint
    }
    focusAdd(this, 0, FI_ROW, r, m_selected);
    focusRing(this, 0, r, true);
    if (!m_last) fill(r.origin.x, r.origin.y, r.size.width, keyline(1), kPanelLine);
    // UI.3: the title yields to the detail when both are present, and ends in "..." when cut.
    // MB.9: the chips, right-aligned, EXP then MOD; the detail and the title yield to them.
    float chipsW = 0.0f;
    for (int i = 0; i < 2; i++)
        if (m_chipOn[i]) {
            const float w = badgeWidth(m_chip[i]);
            badge(r.origin.x + r.size.width - osPt(8) - chipsW - w, r.origin.y + r.size.height * 0.5f, m_chip[i], i == 0 ? kBadgeAmber : kBadgeBlue);
            chipsW += w + osPt(6);
        }
    const_cast<Label&>(m_title).setClip(std::max<float>(0.0f, r.size.width - osPt(16) - chipsW -
        (m_detail.empty() ? 0.0f : std::min<float>(m_detail.width() + osPt(14), r.size.width * 0.4f))));
    if (!m_title.empty())
        m_title.drawShadowed(r.origin.x + osPt(8), r.origin.y + (r.size.height + m_title.height()) * 0.5f, kText, kWhite);
    if (!m_detail.empty() && m_title.width() + m_detail.width() + osPt(34) <= r.size.width + osPt(14))
        m_detail.draw(r.origin.x + r.size.width - osPt(8) - chipsW - m_detail.width(),
                      r.origin.y + (r.size.height + m_detail.height()) * 0.5f, kTextHint);
}

// --- ScrollView ----------------------------------------------------------------------------
static const float kRowSliver = 0.05f;                    // points of a row that do not count as showing
static const float kWholeSlop = 0.6f;                     // points a whole row may lack: under a pixel or so, and nothing of its text
static const float kGlideTau = 0.325f;                    // seconds for a glide to lose 63 % of its speed
static const float kGlideMin = 20.0f, kGlideMax = 5000.0f;   // OS points a second: a glide's end, a flick's cap
static const float kFlickTime = 0.1f;                     // a release's speed is over this long
static const float kMarkerHold = 0.8f, kMarkerFade = 0.3f;

ScrollView::ScrollView() : m_pitch(30.0f), m_viewH(0), m_off(0), m_vel(0), m_total(0), m_thumbDrag(false), m_contentDrag(false),
                           m_contentScrolling(false), m_dragY0(0), m_dragOff0(0), m_clock(0), m_marker(0) {
    m_bar = CGRectMake(0, 0, 0, 0);
}
ScrollView::~ScrollView() { focusForget(this); }

void ScrollView::setRows(int total, float pitch, float viewH) {
    const float was = m_off;
    if (m_tops.empty() && m_pitch > 0.0f && pitch != m_pitch) m_off *= pitch / m_pitch;
    m_tops.clear();
    m_total = total > 0 ? total : 0;
    m_pitch = pitch;
    m_viewH = viewH;
    move(m_off);
    m_dragOff0 += m_off - was;
}

void ScrollView::setRowHeights(const float* heights, int n, float viewH) {
    if (!heights || n < 0) n = 0;
    const float was = m_off;
    std::vector<float> tops((size_t)n + 1, 0.0f);
    for (int i = 0; i < n; i++) tops[(size_t)i + 1] = tops[(size_t)i] + heights[i];
    const int at = shownFrom();
    if (n == m_total && at < n && !m_tops.empty()) {      // the same rows at other heights
        const float h = m_tops[(size_t)at + 1] - m_tops[(size_t)at];
        m_off = tops[(size_t)at] + (h > 0.0f ? (m_off - m_tops[(size_t)at]) / h : 0.0f) * heights[at];
    }
    m_tops.swap(tops);
    m_total = n;
    m_viewH = viewH;
    move(m_off);
    m_dragOff0 += m_off - was;
}

float ScrollView::maxOffset() const { return std::max(0.0f, contentH() - m_viewH); }

int ScrollView::shownFrom() const {
    int lo = 0, hi = m_total;                 // the last row whose top is at or above the view's
    while (hi - lo > 1) { const int mid = (lo + hi) / 2; if (rowTop(mid) <= m_off + kRowSliver) lo = mid; else hi = mid; }
    return lo;
}
int ScrollView::shownTo() const {
    int i = shownFrom();
    while (i < m_total && rowTop(i) < m_off + m_viewH - kRowSliver) i++;
    return i;
}

// The drawn offset is whole device pixels, or the text blurs while the list moves.
float ScrollView::rowOffset(int index) const {
    const float px = eden_ui_raster_density() * uiScale();
    return rowTop(std::max(0, std::min(index, m_total))) - std::round(m_off * px) / px;
}

bool ScrollView::wholeRow(int i) const {
    return i >= 0 && i < m_total && rowTop(i) >= m_off - kWholeSlop && rowTop(i + 1) <= m_off + m_viewH + kWholeSlop;
}
int ScrollView::first() const {
    const int from = shownFrom();
    return !wholeRow(from) && wholeRow(from + 1) ? from + 1 : from;
}
int ScrollView::visible() const {
    int n = 0;
    for (int i = first(); wholeRow(i); i++) n++;
    return std::max(n, 1);
}

bool ScrollView::move(float to) {
    const float before = m_off;
    m_off = std::max(0.0f, std::min(to, maxOffset()));
    return m_off != before;
}
bool ScrollView::setOffset(float points) {
    m_vel = 0.0f;
    const bool moved = move(points);
    if (moved) m_marker = kMarkerHold;
    return moved;
}
bool ScrollView::scrollBy(float rows) { return scrollPoints(rows * (m_tops.empty() ? m_pitch : tok(TOK_ROW))); }
bool ScrollView::setFirst(int index) { return setOffset(m_total > 0 ? rowTop(std::max(0, std::min(index, m_total))) : 0.0f); }

void ScrollView::ensureVisible(int index) {
    if (index < 0 || index >= m_total || wholeRow(index)) return;
    const float top = rowTop(index), bottom = rowTop(index + 1);
    setOffset(top < m_off || bottom - top > m_viewH ? top : bottom - m_viewH);
}

// The thumb in a track: as long as the share of the content in view, at least `minLen`. y is UP, so offset 0
// puts it at the TOP.
CGRect ScrollView::thumbIn(CGRect t, float minLen) const {
    const float range = maxOffset();
    if (range <= 0.0f || t.size.height <= 0.0f) return t;
    const float h = std::min(std::max((float)t.size.height * m_viewH / contentH(), minLen), (float)t.size.height);
    return CGRectMake(t.origin.x, t.origin.y + (t.size.height - h) * (1.0f - m_off / range), t.size.width, h);
}
static CGRect barTrack(CGRect bar) {
    const float in = keyline(2);
    return CGRectMake(bar.origin.x + in, bar.origin.y + in, bar.size.width - 2 * in, bar.size.height - 2 * in);
}
static const float kThumbMin = 24.0f;

bool ScrollView::hitBar(float x, float y) const { return m_bar.size.width > 0.0f && inRect(m_bar, x, y); }

bool ScrollView::barBegin(float y) {
    const CGRect th = thumbIn(barTrack(m_bar), osPt(kThumbMin));
    if (y >= th.origin.y && y <= th.origin.y + th.size.height) {
        m_vel = 0.0f;
        m_thumbDrag = true;
        m_dragY0 = y;
        m_dragOff0 = m_off;
        return false;
    }
    // On the track: one page of whole rows toward the pointer, as a native scrollbar's track click does.
    const float row = m_tops.empty() ? m_pitch : tok(TOK_ROW);
    const float page = row > 0.0f ? std::max(row, std::floor(m_viewH / row + 0.01f) * row) : m_viewH;
    return scrollPoints(y > th.origin.y ? -page : page);
}

bool ScrollView::barDragTo(float y) {
    const CGRect track = barTrack(m_bar);
    const float travel = track.size.height - thumbIn(track, osPt(kThumbMin)).size.height;
    if (!m_thumbDrag || travel <= 0.0f) return false;
    return setOffset(m_dragOff0 + (m_dragY0 - y) * maxOffset() / travel);   // pointer down = later rows
}

void ScrollView::beginContentDrag(float y) {
    m_contentDrag = true;
    m_contentScrolling = gliding();           // caught: this touch only stops the list, or drags it on
    m_vel = 0.0f;
    m_dragY0 = y;
    m_dragOff0 = m_off;
    m_clock = 0.0f;
    m_samples.assign(1, Sample{ 0.0f, m_off });
}

// A finger moving UP pulls later rows into view, as a touch list does. Below the slop it is still a tap; past it
// it is a scroll for the rest of the touch even if it comes back. The slop itself is not scrolled, or the
// content would jump by it.
bool ScrollView::contentDragTo(float y) {
    if (!m_contentDrag) return false;
    if (!m_contentScrolling) {
        const float slop = osPt(8), dy = y - m_dragY0;
        if (std::fabs(dy) < slop) return false;
        m_contentScrolling = true;
        m_dragY0 += dy > 0.0f ? slop : -slop;
    }
    if (move(m_dragOff0 + y - m_dragY0)) m_marker = kMarkerHold;
    return true;
}

void ScrollView::endDrag() {
    if (m_contentScrolling && !m_samples.empty()) {
        const float t = m_clock - m_samples[0].t;
        float v = t > 0.0f ? (m_off - m_samples[0].off) / t : 0.0f;
        v = std::max(-osPt(kGlideMax), std::min(v, osPt(kGlideMax)));
        if (std::fabs(v) > 2.0f * osPt(kGlideMin)) m_vel = v;
    }
    m_thumbDrag = m_contentDrag = m_contentScrolling = false;
    m_samples.clear();
}

void ScrollView::stop() {
    m_thumbDrag = m_contentDrag = m_contentScrolling = false;
    m_samples.clear();
    m_vel = 0.0f;
}

void ScrollView::update(float etime) {
    if (etime <= 0.0f) return;
    m_marker = std::max(0.0f, m_marker - etime);
    if (m_contentDrag) {
        m_clock += etime;
        m_samples.push_back(Sample{ m_clock, m_off });
        while (m_samples.size() > 2 && m_samples[1].t <= m_clock - kFlickTime) m_samples.erase(m_samples.begin());
        if (m_contentScrolling) m_marker = kMarkerHold;
    }
    if (m_vel == 0.0f) return;
    const float left = std::exp(-etime / kGlideTau);
    const float want = m_off + m_vel * kGlideTau * (1.0f - left);   // the decay integrated: the same path at any frame rate
    m_vel *= left;
    m_marker = kMarkerHold;
    move(want);
    if (m_off != want || std::fabs(m_vel) < osPt(kGlideMin)) m_vel = 0.0f;   // an end, or as good as still
}

void ScrollView::render() const {
    if (m_bar.size.height <= 0.0f) return;
    if (m_bar.size.width > 0.0f) {
        debugRecord("scrollbar", m_bar);
        fill(m_bar, kTrack);
        bevel(m_bar, BEVEL_SUNKEN);
        // The thumb: --bevel-raised-sm, the slider thumb's recipe.
        const CGRect t = thumbIn(barTrack(m_bar), osPt(kThumbMin));
        const float U = keyline(1);
        fill(t.origin.x + 2*U, t.origin.y - 2*U, t.size.width, t.size.height, C(0x000000, 0.25f));
        const float band = 2*U;   // FT.12: a fixed thin strip, not a share of the thumb's height
        fill(t.origin.x, t.origin.y, t.size.width, t.size.height - band, m_thumbDrag ? kFacePressed : kFaceBottom);
        fill(t.origin.x, t.origin.y + t.size.height - band, t.size.width, band, m_thumbDrag ? kFacePressed : kFaceTop);
        insetBottomRight(t, 2*U, C(0x646464, 0.47f));
        border(t, 2*U, kKeyline);
        if (!m_thumbDrag && maxOffset() > 0.0f && hoverAt(t, t)) fill(t.origin.x + 2*U, t.origin.y + 2*U, t.size.width - 4*U, t.size.height - 4*U, C(0xc6f175, 0.55f));
    } else if (m_marker > 0.0f && maxOffset() > 0.0f) {
        const float w = osPt(3), in = osPt(3);
        const CGRect track = CGRectMake(m_bar.origin.x - in - w, m_bar.origin.y + in, w, m_bar.size.height - 2 * in);
        fill(thumbIn(track, osPt(kThumbMin)), C(0x000000, 0.45f * std::min(1.0f, m_marker / kMarkerFade)));
    }
    focusScroll(const_cast<ScrollView*>(this), m_bar, m_off > 0.5f, !atEnd());
}

// --- TabRail -------------------------------------------------------------------------------
TabRail::TabRail() : m_n(0), m_sel(0), m_held(-1) { m_rect = CGRectMake(0, 0, 0, 0); }

void TabRail::setTabs(const char* const* labels, int n) {
    m_n = n < 0 ? 0 : (n > GLW_MAX_TABS ? GLW_MAX_TABS : n);
    for (int i = 0; i < m_n; i++) { m_tabs[i].setLabel(labels[i]); m_tabs[i].setDrop(1); }
}

CGRect TabRail::tabRect(int i) const {
    if (i < 0 || i >= m_n) return CGRectMake(0, 0, 0, 0);
    const float in = keyline(1) + osPt(2), g = osPt(2);   // the frame and its padding, then the gap
    const float w = (m_rect.size.width - 2.0f * in - g * (m_n - 1)) / (float)m_n;
    return CGRectMake(m_rect.origin.x + in + i * (w + g), m_rect.origin.y, w, m_rect.size.height);
}

void TabRail::setRect(CGRect r) {
    m_rect = r;
    CGRect hits[GLW_MAX_TABS];
    for (int i = 0; i < m_n; i++) { m_tabs[i].setRect(tabRect(i)); hits[i] = hitFor(tabRect(i)); }   // re-wraps only on a width change
    splitHits(hits, m_n);   // UI.4b: neighbouring tiles' 44 pt hits meet instead of overlapping
    for (int i = 0; i < m_n; i++) m_tabs[i].setHitRect(hits[i]);
}

static CGRect barHit(CGRect art);
void TabRail::setBarHits() {
    for (int i = 0; i < m_n; i++) {
        CGRect h = barHit(tabRect(i));
        const CGRect had = m_tabs[i].hitRect();   // keep the split between neighbours
        h.origin.x = had.origin.x;
        h.size.width = had.size.width;
        m_tabs[i].setHitRect(h);
    }
}

int TabRail::hit(float x, float y) const {
    for (int i = 0; i < m_n; i++) if (m_tabs[i].hit(x, y)) return i;
    return -1;
}

void TabRail::render() const {
    const float in = keyline(1) + osPt(2);
    border(CGRectMake(m_rect.origin.x, m_rect.origin.y - in, m_rect.size.width, m_rect.size.height + 2.0f * in), keyline(1), kPanelLine);
    s_focusGroup = this;                              // UX.7: the rail is one Tab stop
    for (int i = 0; i < m_n; i++) {
        Button& b = const_cast<Button&>(m_tabs[i]);   // pressed is presentation state only
        b.setPressed(i == m_sel || i == m_held);
        b.render();
    }
    s_focusGroup = NULL;
}

// --- RailFrame (U.5) -----------------------------------------------------------------------
// A frame's bar and what is under it, shared by both frames: the window's 3 pt border, the bar, a gutter.
static CGRect windowRect(float maxW) {
    const CGRect sr = menuRect();
    const float m = tok(TOK_MARGIN), W = std::min((float)sr.size.width - 2.0f * m, maxW);
    return CGRectMake(sr.origin.x + (sr.size.width - W) * 0.5f, sr.origin.y + m, W, (float)sr.size.height - 2.0f * m);
}
static CGRect windowBar(CGRect panel) {
    const float line = osPt(3), pad = line + osPt(6), barH = tok(TOK_BAR);   // the end buttons sit 6 pt inside the border
    return CGRectMake(panel.origin.x + pad, panel.origin.y + panel.size.height - line - barH, panel.size.width - 2.0f * pad, barH);
}

RailFrame railFrame() {
    RailFrame f;
    f.panel = windowRect(osPt(900));
    f.titlebar = windowBar(f.panel);
    f.barBtnH = tok(TOK_BAR_BTN);
    const float pad = tok(TOK_INSET), gap = osPt(4), barW = barColumn(18);
    const float left = f.panel.origin.x + pad, right = f.panel.origin.x + f.panel.size.width - pad;
    const float bodyBot = f.panel.origin.y + pad, bodyH = f.titlebar.origin.y - osPt(3) - bodyBot;
    f.rail = CGRectMake(left, bodyBot, IconRail::designW(), bodyH);
    f.bar = CGRectMake(right - barW, bodyBot, barW, bodyH);
    const float cx0 = left + IconRail::designW() + gap;
    f.content = CGRectMake(cx0, bodyBot, right - barW - barColumn(4) - cx0, bodyH);
    return f;
}
float barColumn(float pt) { return touchFloor() > 0.0f ? 0.0f : osPt(pt); }

CGRect RailFrame::barButton(float x, float w) const {
    return CGRectMake(x, titlebar.origin.y + (titlebar.size.height - barBtnH) * 0.5f, w, barBtnH);
}

float RailFrame::titleY(const Label& title) const {
    return titlebar.origin.y + titlebar.size.height - (titlebar.size.height - title.height()) * 0.5f;
}

// The bar is 35 pt and what is under it starts 3 pt below, so a 44 pt box centred on a button would reach into
// that: it is moved up, into the window's border, instead.
static CGRect barHit(CGRect art) {
    CGRect h = hitFor(art);
    const float floorY = art.origin.y - (tok(TOK_BAR) - tok(TOK_BAR_BTN)) * 0.5f - osPt(3);
    if (h.origin.y < floorY) h.origin.y = floorY;
    return h;
}
void titlebarHit(Button& b) { b.setHitRect(barHit(b.rect())); }
void titlebarHit(TabRail& t) { t.setBarHits(); }

// --- MenuFrame (UI.5) ---------------------------------------------------------------------
float tokGapBelow(float artH) {
    const float tf = touchFloor();
    return std::max(tok(TOK_GUTTER), tf > 0.0f ? (tf - artH) * 0.5f : 0.0f);
}

float tokGapBetween(float artH) {
    const float tf = touchFloor();
    return std::max(tok(TOK_GUTTER), tf > 0.0f ? tf - artH : 0.0f);
}

void spreadHits(const std::vector<Button*>& bs, TextField* field, const CGRect* row) {
    if (touchFloor() <= 0.0f) return;
    std::vector<CGRect> h;
    for (size_t i = 0; i < bs.size(); i++) h.push_back(hitFor(bs[i]->rect()));
    if (field) h.push_back(hitFor(field->rect()));
    if (row) for (CGRect& r : h) { r.origin.y = row->origin.y; r.size.height = row->size.height; }
    if (!h.empty()) splitHits(&h[0], (int)h.size());
    for (size_t i = 0; i < bs.size(); i++) bs[i]->setHitRect(h[i]);
    if (field) field->setHitRect(h[bs.size()]);
}

MenuFrame menuFrame() {
    MenuFrame f;
    f.panel = windowRect(SCREEN_WIDTH);
    f.titlebar = windowBar(f.panel);
    f.barBtnH = tok(TOK_BAR_BTN);
    const float pad = tok(TOK_INSET), bottom = f.panel.origin.y + pad;
    f.body = CGRectMake(f.panel.origin.x + pad, bottom, f.panel.size.width - 2.0f * pad, f.titlebar.origin.y - osPt(3) - bottom);
    return f;
}

CGRect MenuFrame::barButton(float x, float w) const {
    return CGRectMake(x, titlebar.origin.y + (titlebar.size.height - barBtnH) * 0.5f, w, barBtnH);
}

float MenuFrame::titleY(const Label& title) const {
    return titlebar.origin.y + titlebar.size.height - (titlebar.size.height - title.height()) * 0.5f;
}

// --- IconRail (U.1) ------------------------------------------------------------------------
// 44 pt tiles, 2 pt gap, 3 pt padding, a 30 pt icon cell (its art is 5/6 of that), a 1 pt panel line round them
// on the window's own face.
static const float kRailPad = 3.0f, kRailGap = 2.0f, kRailTile = 44.0f, kRailIcon = 30.0f;

IconRail::IconRail() : m_sel(0), m_held(-1) { m_rect = CGRectMake(0, 0, 0, 0); }

float IconRail::designW() { return osPt(kRailTile + 2 * kRailPad); }

void IconRail::setTiles(const int* icons, int n) {
    m_icons.assign(icons, icons + (n > 0 && icons ? n : 0));
    m_enabled.assign(m_icons.size(), 1);
    m_scroll.setFirst(0);
    setRect(m_rect);
}

void IconRail::setEnabled(int i, bool e) { if (i >= 0 && i < count()) m_enabled[i] = e ? 1 : 0; }
bool IconRail::enabled(int i) const      { return i >= 0 && i < count() && m_enabled[i]; }

float IconRail::tileSize() const { return std::max(0.0f, (float)m_rect.size.width - 2 * osPt(kRailPad)); }

// A tile "row" is a tile plus its gap; the last tile's missing gap is what the +gap in the view height pays for.
void IconRail::setRect(CGRect r) {
    m_rect = r;
    m_scroll.setRows(count(), tileSize() + osPt(kRailGap), r.size.height - 2 * osPt(kRailPad) + osPt(kRailGap));
}

CGRect IconRail::tileRect(int i) const {
    if (i < m_scroll.shownFrom() || i >= m_scroll.shownTo()) return CGRectMake(0, 0, 0, 0);
    const float t = tileSize(), p = osPt(kRailPad);
    return CGRectMake(m_rect.origin.x + p, m_rect.origin.y + m_rect.size.height - p - m_scroll.rowOffset(i) - t, t, t);
}

bool IconRail::hitRail(float x, float y) const { return inRect(m_rect, x, y); }

int IconRail::hit(float x, float y) const {
    if (!hitRail(x, y)) return -1;
    for (int i = m_scroll.shownFrom(); i < m_scroll.shownTo(); i++)
        if (m_enabled[i] && inRect(tileRect(i), x, y)) return i;
    return -1;
}

void IconRail::render() const {
    debugRecord("rail", m_rect);
    border(m_rect, keyline(1), kPanelLine);
    const float isz = osPt(kRailIcon) * (tileSize() / osPt(kRailTile));   // the icon scales with the tile
    // Clipped at the frame's top and bottom only: a focus ring stands out at the sides.
    const float line = keyline(1), side = osPt(4);
    clipTo(CGRectMake(m_rect.origin.x - side, m_rect.origin.y + line, m_rect.size.width + 2 * side, m_rect.size.height - 2 * line));
    for (int i = m_scroll.shownFrom(); i < m_scroll.shownTo(); i++) {
        const CGRect t = tileRect(i);
        const bool down = m_enabled[i] && (i == m_sel || i == m_held);
        buttonBevel(t, down, down ? kFacePressed : kFaceBottom, 1);
        if (m_enabled[i]) {                           // UX.7
            if (!down && hoverAt(t, t)) fill(t.origin.x + keyline(2), t.origin.y + keyline(2), t.size.width - keyline(4), t.size.height - keyline(4), C(0xc6f175, 0.40f));
            s_focusGroup = this;
            focusAdd(this, i, FI_TAB, t, i == m_sel);
            s_focusGroup = NULL;
            focusRing(this, i, t);
        }
        // Disabled is design-system.md's "solid chrome, grey ink": the CSS's grayscale(1) of an
        // already grey tile is exactly a muted icon.
        const Color ink = !m_enabled[i] ? kTextMuted : down ? kTextPressed : kKeyline;
        icon(m_icons[i], CGRectMake(t.origin.x + (t.size.width - isz) * 0.5f,
                                    t.origin.y + (t.size.height - isz) * 0.5f, isz, isz), ink);
    }
    clipOff();
    // Less than half a tile is the frame's padding, not another tile: an arrow leaves the rail there.
    focusRail(this, const_cast<ScrollView*>(&m_scroll), m_scroll.offset() > tileSize() * 0.5f, !m_scroll.atEnd());
}

void progressBar(CGRect r, float frac, float phase) {
    fill(r, kTrack);
    const float U = keyline(1);
    const CGRect in = CGRectMake(r.origin.x + 2*U, r.origin.y + 2*U, r.size.width - 4*U, r.size.height - 4*U);
    float x = in.origin.x, w;
    if (frac < 0.0f) {                       // indeterminate: a third-width block ping-pongs
        w = in.size.width / 3.0f;
        float t = std::fmod(phase, 2.0f);
        if (t > 1.0f) t = 2.0f - t;
        x += (in.size.width - w) * t;
    } else {
        w = in.size.width * std::min(1.0f, frac);
    }
    if (w > 0.0f) {
        const float band = in.size.height * 0.12f;
        fill(x, in.origin.y, w, in.size.height - band, kLime);
        fill(x, in.origin.y + in.size.height - band, w, band, kLimeTop);
    }
    bevel(r, BEVEL_SUNKEN);
}

// --- Version tag -----------------------------------------------------------------------------
#ifndef EMOD_VERSION_STRING
#define EMOD_VERSION_STRING "dev"
#endif

void drawVersionTag(float xOffset) {
    static Label tag;
    static float builtU = 0.0f;
    if (tag.empty() || builtU != u()) {
        const std::string t = std::string("Eden CE ") + EMOD_VERSION_STRING;
        tag.set(t.c_str(), textPt(14.0f, FACE_DISPLAY), UITextAlignmentLeft);   // UI.6: 15 OS pt floor (was a fixed 14)
        builtU = u();
    }
    const CGRect sr = safeRect();   // I.2: clear of the island's corner
    const float x = sr.origin.x + du(6) + xOffset, yTop = sr.origin.y + sr.size.height - du(6), o = u();
    Graphics::kitState();
    Pen::textured(true);
    tag.draw(x + o, yTop - o, kBlack);
    tag.draw(x, yTop, kWhite);
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
}

}  // namespace GLW


// UX.7: the host's entry points (port/src/seam/Input_native.cpp).
// X.32: the icon atlas's texture name and size (loading it on first call), for --rejoin-selftest's ledger check.
extern "C" unsigned eden_ui_icon_atlas_name(int* w, int* h) {
    Texture2D* t = GLW::iconAtlas();
    if (w) *w = t ? (int)t->pixelsWide() : 0;
    if (h) *h = t ? (int)t->pixelsHigh() : 0;
    return t ? t->name : 0;
}
// K.7-3c: the pack-icon atlas's texture name and size (0 = not built: no icons, or not drawn yet), for --rejoin-selftest's ledger check.
extern "C" unsigned eden_ui_pack_icon_atlas_name(int* w, int* h) {
    Texture2D* t = GLW::packAtlas();
    if (w) *w = t ? (int)t->pixelsWide() : 0;
    if (h) *h = t ? (int)t->pixelsHigh() : 0;
    return t ? t->name : 0;
}
// K.7-3c: cell `i` of the world's pack icons as 64x64 RGBA (NULL past the list), for --packs-selftest's pixel check.
extern "C" const unsigned char* eden_ui_pack_icon_pixels(int i) {
    return GLW::packIconPixels(i);
}

