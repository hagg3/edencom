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

// --- UI.4b: tokens ------------------------------------------------------------------------------
float osK() { const float k = eden_display_window_pt_per_point(); return k > 1.0f ? k : 1.0f; }
float osPt(float pt) { return pt / osK(); }

float tok(Tok t) {
    //                       BAR BAR_BTN BTN FIELD ROW ROW2 GUTTER MARGIN INSET
    static const float touch[] = { 32, 26, 30, 30, 44, 44, 8, 8, 8 };   // OS points
    static const float desk[]  = { 29, 29, 30, 30, 28, 48, 8, 12, 9 };  // ROW2 48: a 20u title over a 14u subtitle needs it (40 overlapped)  // design units
    // UI.13: a pointer's buttons, bars, fields and gutters are fixed points (osK() is 1 on a desktop), a notch taller than
    // the Air 2's (the 30 pt buttons read small with a mouse); rows, margins and insets stay design units.
    static const float ptr[] = { 36, 32, 36, 36, 44, 44, 8, 8, 8 };
    if (touchFloor() > 0.0f) return osPt(touch[t]);
    if (t <= TOK_FIELD || t == TOK_GUTTER) return osPt(ptr[t]);
    return du(desk[t]);
}

float txt(Txt t) {
    static const float touch[] = { 17, 17, 22, 18, 13, 16 };   // OS points (TXT_FIELD: the field draws Rubik at /1.28, so 16 = 12.5 body)
    return osPt(touch[t]);   // UI.13: the same on a pointer, so a label fits its 30 pt button
}

// The D3 floor: body (Rubik) 12 OS pt, display (Jersey 10) 15 (it reads ~1.28x smaller per em).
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
const Color kFaceBottom    = { 0.788f, 0.788f, 0.788f, 1.0f };         // #c9c9c9
const Color kFacePressed   = { 0.549f, 0.549f, 0.549f, 1.0f };         // #8c8c8c
const Color kKeyline       = { 0.392f, 0.392f, 0.392f, 1.0f };         // #646464
const Color kWindowKeyline = { 0.251f, 0.251f, 0.251f, 1.0f };         // #404040
const Color kText          = { 0.0f, 0.0f, 0.0f, 1.0f };
const Color kTextSecondary = { 0.392f, 0.392f, 0.392f, 1.0f };         // #646464
const Color kTextPressed   = { 0.788f, 0.788f, 0.788f, 1.0f };         // #c9c9c9
const Color kTextMuted     = { 0x97/255.0f, 0x97/255.0f, 0x97/255.0f, 1.0f };   // --eden-gray-300
// UX.4 (U5): hints, dates and headings: #6b6b6b on white is 5.3:1 (AA); kTextMuted stays for rows that are meant to look inert.
const Color kTextHint      = { 0x6b/255.0f, 0x6b/255.0f, 0x6b/255.0f, 1.0f };
const Color kWhite         = { 1.0f, 1.0f, 1.0f, 1.0f };
const Color kBlack         = { 0.0f, 0.0f, 0.0f, 1.0f };
const Color kTextError     = { 0xc0/255.0f, 0x39/255.0f, 0x2b/255.0f, 1.0f };   // --eden-red-500
const Color kTextWarn      = { 0xa8/255.0f, 0x62/255.0f, 0x00/255.0f, 1.0f };

// --- primitives ----------------------------------------------------------------------------
void begin2D() {
    const float s = IS_IPAD ? SCALE_WIDTH : 1.0f;
    Graphics::kitBegin(SCREEN_WIDTH * s, SCREEN_HEIGHT * s);
}
void end2D() { Graphics::kitEnd(); }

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
    fill(x, y, t, h, c);
}

// CSS `inset -a -a` — cast from the BOTTOM-RIGHT inward. The design system's fake top-left light
// source: the far corner is the one that darkens.
static void insetBottomRight(CGRect r, float t, Color c) {
    const float x = r.origin.x, y = r.origin.y, w = r.size.width, h = r.size.height;
    fill(x, y, w, t, c);
    fill(x + w - t, y, t, h, c);
}

// The 6% gradient: NOT a blend, a hard one-stop fake top-edge highlight. See design-system.md.
static void buttonFace(CGRect r) {
    const float band = r.size.height * 0.06f;
    fill(r.origin.x, r.origin.y, r.size.width, r.size.height - band, kFaceBottom);
    fill(r.origin.x, r.origin.y + r.size.height - band, r.size.width, band, kFaceTop);
}

void bevel(CGRect r, BevelStyle style) {
    const float U = u();
    switch (style) {
    case BEVEL_RAISED:
        fill(r.origin.x + 2*U, r.origin.y - 2*U, r.size.width, r.size.height, C(0x000000, 0.25f));
        buttonFace(r);
        insetBottomRight(r, 3*U, C(0x646464, 0.47f));
        border(r, 2*U, kKeyline);
        break;
    case BEVEL_PRESSED:
        fill(r, kFacePressed);
        insetTopLeft(r, 4*U, C(0x000000, 0.50f));
        border(r, 2*U, kKeyline);
        break;
    case BEVEL_SUNKEN:
        // Deliberately draws NO face — a sunken control is a hole in whatever is behind it, and
        // its fill (track colour, field colour) belongs to the caller.
        insetTopLeft(r, 3*U, C(0x2c2b2b, 0.47f));
        border(r, 1*U, kKeyline);
        break;
    case BEVEL_WINDOW:
        fill(r.origin.x + 4*U, r.origin.y - 4*U, r.size.width, r.size.height, C(0x000000, 0.50f));
        fill(r, kWindowFace);
        border(r, 3*U, kWindowKeyline);
        break;
    case BEVEL_CONTENT:
        fill(r, kContentFace);
        border(r, 1*U, kKeyline);
        break;
    }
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

void icon(int id, CGRect r, Color c) {
    if (r.size.width <= 0.0f || r.size.height <= 0.0f) return;
    int cols = UIICON_GRID, rows = UIICON_GRID, col, row;
    Texture2D* t;
    if (id >= UIICON_PACK_BASE && id - UIICON_PACK_BASE < packIconCount()) {
        const int i = id - UIICON_PACK_BASE;
        cols = UIICON_PACK_GRID_W; rows = 4; col = i % cols; row = i / cols;
        t = packAtlas();
    } else {
        if (id < 0 || id >= UIICON_COUNT) id = UIICON_FALLBACK;
        col = UIIconCol(id); row = UIIconRow(id);
        t = iconAtlas();
    }
    if (!t || !t->name) return;
    // t = 0 is the PNG's TOP row (Texture2D::drawInRect's convention), and y is up here, so the
    // quad's top edge takes the cell's t0.
    const float s0 = col / (float)cols, s1 = (col + 1) / (float)cols;
    const float t0 = row / (float)rows, t1 = (row + 1) / (float)rows;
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

// --- text ----------------------------------------------------------------------------------
// The raster seam (eden_rasterize_text_rgba / the web canvas twin) exposes no measuring call, so
// wrapping estimates a line's width as chars * kAvgGlyph * pt. 0.52 is a sans-serif average; it
// over-estimates all-caps and under-estimates "iiii", which for dialog body copy costs at worst
// one extra break. If a measure ever lands in the seam, use it here and delete this constant.
// The display face's own figure: Jersey 10 measures 0.34 em on mixed-case labels (stb_truetype,
// 2026-10-05; Arial measures 0.41 against the 0.52 above), so 0.42 keeps the same headroom.
static const float kAvgGlyph = 0.52f;
static const float kAvgGlyphDisplay = 0.42f;

static int potAtLeast(int v) { int p = 32; while (p < v && p < 2048) p <<= 1; return p; }

Label::Label() : m_keep(0), m_gen(0), m_density(1.0f), m_pt(15.0f), m_texW(512), m_texH(64),
                 m_align(UITextAlignmentCenter), m_boxW(0), m_face(FACE_DISPLAY), m_width(0), m_lead(1.28f) {}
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
bool debugRerasterOff() { return s_noReraster; }

// UI.2 (S2): a label is rasterised at the density of the drawable it was built for. Moving the window
// from a 1x to a 2x monitor keeps the point space (so no relayout re-sets it) but doubles the density:
// without this the old raster was magnified 2x through NEAREST (or a 2x one minified on the 1x).
// Re-set from the kept arguments; the text is copied first because set() clears m_text.
void Label::refresh() const {
    if (m_lines.empty() || s_noReraster || m_gen == eden_ui_raster_generation()) return;
    const std::string text = m_text;
    const_cast<Label*>(this)->set(text.c_str(), m_pt, m_align, m_boxW, m_face, m_keep);
    s_rerasters++;
}

float Label::lineHeight() const { return m_pt * m_lead; }
float Label::height() const     { return m_lines.size() * lineHeight(); }

// UI.3: `text` cut at a UTF-8 boundary and "..." appended until it measures <= maxW points.
std::string Label::ellipsize(const char* text, float pt, Face face, float maxW) {
    const float s = uiScale(), d = eden_ui_raster_density();
    eden_text_raster_set_face(face);
    auto wid = [&](const std::string& t) { return eden_text_raster_measure(t.c_str(), pt * s * d) / (s * d); };
    std::string t = text;
    if (wid(t) > maxW) {
        while (!t.empty()) {
            size_t n = t.size() - 1;
            while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n;
            t.resize(n);
            while (!t.empty() && t.back() == ' ') t.pop_back();
            if (wid(t + "...") <= maxW) break;
        }
        t += "...";
    }
    eden_text_raster_set_face(FACE_BODY);
    return t;
}

void Label::setClip(float maxW) {
    if (maxW == m_clip) return;
    m_clip = maxW;
    if (m_text.empty()) return;
    const std::string text = m_text;
    set(text.c_str(), m_pt, m_align, m_boxW, m_face, m_keep);
}

void Label::set(const char* text, float pt, UITextAlignment align, float maxWidth, Face face,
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

    const float glyph = (face == FACE_DISPLAY ? kAvgGlyphDisplay : kAvgGlyph) * pt;
    const int perLine = (maxWidth > 0.0f && glyph > 0.0f) ? (int)(maxWidth / glyph) : 1 << 20;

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
        while (keepLastLines > 0 && perLine > 1 && (int)word.size() > perLine) {
            int room = cur.empty() ? perLine : perLine - (int)cur.size() - 1;
            while (room > 0 && ((unsigned char)word[(size_t)room] & 0xC0) == 0x80) room--;   // not inside a UTF-8 character
            if (room <= 0) {
                if (cur.empty()) {   // a character wider than the line: take it whole, never loop
                    room = 1;
                    while ((size_t)room < word.size() && ((unsigned char)word[(size_t)room] & 0xC0) == 0x80) room++;
                }
                else { lines.push_back(cur); cur.clear(); continue; }
            }
            cur += (cur.empty() ? "" : " ") + word.substr(0, (size_t)room);
            lines.push_back(cur);
            cur.clear();
            word = word.substr((size_t)room);
        }
        if (cur.empty())                                       cur = word;
        else if ((int)(cur.size() + 1 + word.size()) <= perLine) cur += " " + word;
        else { lines.push_back(cur); cur = word; }
        p = (*e == ' ') ? e + 1 : e;
    }
    if (!cur.empty()) lines.push_back(cur);
    if (lines.empty()) return;
    if (keepLastLines > 0 && (int)lines.size() > keepLastLines)
        lines.erase(lines.begin(), lines.end() - keepLastLines);

    size_t widest = 0;
    for (size_t i = 0; i < lines.size(); i++) if (lines[i].size() > widest) widest = lines[i].size();

    const float s = uiScale();
    // POT on purpose: initFromString centres/aligns inside a POT buffer but drawText samples only
    // the rect asked for, so a non-POT width silently offsets centred text (the trap SettingsMenu
    // and GLDialog both carry a comment about). Sized in PIXELS, which is pt * scale.
    m_texW = potAtLeast((int)std::ceil(widest * glyph * s) + 16);
    m_texH = potAtLeast((int)std::ceil(pt * s * 1.6f));
    // N.4.8: rasterised at the drawable's real density (texels per ortho unit), so text is 1:1
    // on device pixels instead of magnified through NEAREST. Layout above stays in ortho units.
    const float density = eden_ui_raster_density();
    m_density = density;

    // The face is a sticky seam switch, so it is set for exactly these rasters and put back:
    // every non-kit caller of the raster (statusbar.cpp, SharedList.mm) expects the body face.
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
        if (w <= 0.0f) w = lines[i].size() * glyph;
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

void Label::drawChrome(float cx, float yTop, Color c, Color shadow) const {
    const float o = u();          // the system's 1u text shadow, down-right => +x / -y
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

static float g_toastLift = 0.0f;
void Toast::setLift(float pts) { g_toastLift = pts; }
float Toast::lift() { return g_toastLift; }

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
    const CGRect sr = safeRect();   // I.2: above the home bar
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
Button::Button() : m_pt(15.0f), m_tile(false), m_pressed(false), m_enabled(true), m_muted(false), m_tone(TONE_DEFAULT), m_icon(-1),
                   m_fitPad(-1.0f), m_maxW(0.0f) {
    m_rect = CGRectMake(0, 0, 0, 0);
    m_hit = CGRectMake(0, 0, 0, 0);
}
Button::~Button() {}

static const float kBtnIcon = 16.0f, kBtnIconGap = 5.0f, kBtnMinW = 64.0f;

// The label is only rasterised once the box is known — its wrap width is the box's. A caller
// therefore sets text and point size first and the rect last, and every setter is idempotent.
void Button::rebuildLabel() {
    // FT.9: the one fit rule. A label that would be wider than its room steps its point size down
    // (to 70%) until it fits on one line; only below that does a fixed-width button wrap again.
    // UI.4b: the step stops at the display floor (15 OS pt) too, whichever is higher (never above the
    // asked size): a shrink-wrapped button ends in "..." there, a fixed one wraps.
    // A shrink-wrapped button's room is its maxWidth (0 = unbounded), a fixed one's is the rect less
    // 16u. The step is a function of the text and the width alone, so it never flickers.
    const float minPt = std::min(m_pt, std::max(m_pt * 0.7f, osPt(15.0f)));
    const float padW = 2.0f * du(m_fitPad >= 0.0f ? m_fitPad : 9.0f);
    const float iconW = m_icon >= 0 ? du(kBtnIcon) + du(kBtnIconGap) : 0.0f;
    if (m_fitPad >= 0.0f) {
        if (m_text.empty()) { m_label.clear(); m_rect.size.width = fitWidth(); return; }
        const float room = m_maxW > 0.0f ? m_maxW - padW - iconW : 0.0f;
        float pt = m_pt;
        m_label.setClip(0.0f);
        m_label.set(m_text.c_str(), pt, UITextAlignmentCenter);
        while (room > 0.0f && m_label.width() > room && pt > minPt) {
            pt = std::max(pt * 0.92f, minPt);
            m_label.set(m_text.c_str(), pt, UITextAlignmentCenter);
        }
        if (room > 0.0f && m_label.width() > room) m_label.setClip(room);   // UI.3's "..." at the floor
        m_rect.size.width = fitWidth();
        if (m_maxW > 0.0f) m_rect.size.width = std::min((float)m_rect.size.width, m_maxW);
        return;
    }
    if (m_text.empty() || m_rect.size.width <= 0.0f) { m_label.clear(); return; }
    const float room = m_rect.size.width - du(16);
    float pt = m_pt;
    m_label.set(m_text.c_str(), pt, UITextAlignmentCenter);
    if (m_label.width() <= room) return;
    while (m_label.width() > room && pt > minPt) {
        pt = std::max(pt * 0.92f, minPt);
        m_label.set(m_text.c_str(), pt, UITextAlignmentCenter);
    }
    if (m_label.width() > room) m_label.set(m_text.c_str(), pt, UITextAlignmentCenter, room);
}

// eden-ui.css `.eden-btn--sm`: 9u side padding, min-width 64u, a 16u icon 5u before the label.

void Button::sizeToFit(float padX) {
    m_fitPad = padX < 0.0f ? 0.0f : padX;
    rebuildLabel();
}

float Button::fitWidth() const {
    float w = m_label.empty() ? 0.0f : m_label.width();
    if (m_icon >= 0) w += du(kBtnIcon) + (m_label.empty() ? 0.0f : du(kBtnIconGap));
    w += 2.0f * du(m_fitPad >= 0.0f ? m_fitPad : 9.0f);
    return std::max(w, du(kBtnMinW));
}

void Button::setLabel(const char* text, float pt) {
    m_pt = pt;
    m_text = text ? text : "";
    rebuildLabel();
}

void Button::setMaxWidth(float w) { if (w != m_maxW) { m_maxW = w; rebuildLabel(); } }
void Button::setPointSize(float pt) { m_pt = pt; rebuildLabel(); }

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

// eden-ui.css tones: positive is --eden-green-play under the 6% white band and --eden-green-500
// pressed; danger is --eden-red-100 / --eden-red-500 (whose pressed label goes white).
static const Color kPlayFace   = { 0xa9/255.0f, 0xe4/255.0f, 0xb0/255.0f, 1.0f };
static const Color kGreen500   = { 0x89/255.0f, 0xc3/255.0f, 0x1f/255.0f, 1.0f };
static const Color kRed100     = { 0xe8/255.0f, 0xa4/255.0f, 0x9b/255.0f, 1.0f };
static const Color kCyan100    = { 0xa6/255.0f, 0xe3/255.0f, 0xf0/255.0f, 1.0f };   // TONE_INFO (Get Worlds)
static const Color kCyan500    = { 0x2a/255.0f, 0xa8/255.0f, 0xc4/255.0f, 1.0f };
static const Color kRed500     = { 0xc0/255.0f, 0x39/255.0f, 0x2b/255.0f, 1.0f };

void Button::render() const {
    debugRecord(m_text.empty() ? "button" : m_text.c_str(), m_rect);
    debugRecordHit(m_tile ? "tile" : m_text.empty() ? "button" : m_text.c_str(), m_rect, m_hit);
    bevel(m_rect, m_pressed ? BEVEL_PRESSED : BEVEL_RAISED);
    if (m_tone != TONE_DEFAULT) {
        // Re-face inside the keyline (2u) — the bevel's shadow, keyline and far-corner inset stay.
        const float U = u();
        const CGRect in = CGRectMake(m_rect.origin.x + 2*U, m_rect.origin.y + 2*U,
                                     m_rect.size.width - 4*U, m_rect.size.height - 4*U);
        if (m_pressed) {
            fill(in, m_tone == TONE_POSITIVE ? kGreen500 : m_tone == TONE_INFO ? kCyan500 : kRed500);
            insetTopLeft(in, 2*U, C(0x000000, 0.50f));
        } else {
            const float band = m_rect.size.height * 0.06f;
            fill(in.origin.x, in.origin.y, in.size.width, in.size.height - band,
                 m_tone == TONE_POSITIVE ? kPlayFace : m_tone == TONE_INFO ? kCyan100 : kRed100);
            insetBottomRight(in, 1*U, C(0x646464, 0.47f));
        }
    }
    // UX.7: hover is a wash inside the keyline (lime on the grey face, white on a toned one).
    if (m_enabled && !m_pressed && hoverAt(m_rect, m_hit)) {
        const float U = u();
        fill(m_rect.origin.x + 2*U, m_rect.origin.y + 2*U, m_rect.size.width - 4*U, m_rect.size.height - 4*U,
             m_tone == TONE_DEFAULT ? C(0xc6f175, 0.40f) : C(0xffffff, 0.35f));
    }
    if (m_enabled) focusAdd(this, 0, s_focusGroup ? FI_TAB : FI_BUTTON, m_rect, m_pressed);
    focusRing(this, 0, m_rect);
    // The icon takes the label's colour, so a press inverts it the way `currentColor` did.
    const Color ink = !m_enabled ? kKeyline
                    : m_pressed ? (m_tone == TONE_DANGER ? kWhite : kTextPressed) : kText;
    float cx = m_rect.origin.x + m_rect.size.width * 0.5f;
    if (m_icon >= 0) {
        if (m_label.empty()) {                // an icon tile: the icon IS the content
            const float sz = std::min(m_rect.size.width, m_rect.size.height) * 0.6f;
            icon(m_icon, CGRectMake(cx - sz * 0.5f, m_rect.origin.y + (m_rect.size.height - sz) * 0.5f,
                                    sz, sz), ink);
            return;
        }
        // Icon + label centred as one group; the label centres on what is left after the icon.
        const float isz = du(kBtnIcon), gap = du(kBtnIconGap);
        const float group = isz + gap + m_label.width();
        const float gx = cx - group * 0.5f;
        icon(m_icon, CGRectMake(gx, m_rect.origin.y + (m_rect.size.height - isz) * 0.5f, isz, isz), ink);
        cx = gx + isz + gap + m_label.width() * 0.5f;
    }
    if (m_label.empty()) return;
    const float yTop = m_rect.origin.y + (m_rect.size.height + m_label.height()) * 0.5f;
    // "Pressed == selected" inverts BOTH the label and its shadow — that inversion is the cue.
    if (!m_enabled) m_label.drawCentered(cx, yTop, kKeyline);
    else if (m_pressed) m_label.drawChrome(cx, yTop, m_tone == TONE_DANGER ? kWhite : kTextPressed, kBlack);
    else           m_label.drawChrome(cx, yTop, m_muted ? kTextMuted : kText, kWhite);
}

// --- Toggle --------------------------------------------------------------------------------
// The stock art: media/menu_text/ipad~menu_on.png / ipad~menu_off.png (169x50 px, a split pill with
// its own keyline and bottom-right drop shadow, transparent outside it). The box keeps the PNG's
// aspect at the 34u design height. Muted (a dependent row whose parent is off) washes the pill, not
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

float Toggle::designW() { return du(34.0f * kTogglePxW / kTogglePxH); }
float Toggle::designH() { return du(34); }

bool Toggle::hit(float x, float y) const { return inBox(m_rect, m_hit, x, y); }

// Loaded once, on first use, never freed. Not sizeToFit: the PNG sits top-left in a POT texture, so
// the quad samples only the image's (169/w, 50/h) corner. LINEAR + mips: drawn at ~34u on every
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
Slider::Slider() : m_min(0), m_max(1), m_step(0), m_value(0), m_dragging(false) {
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
    if (v > m_max) v = m_max;
    if (m_step > 0.0f) {
        v = m_min + std::floor((v - m_min) / m_step + 0.5f) * m_step;
        if (v > m_max) v = m_max;
    }
    return v;
}

void Slider::setValue(float v) { m_value = snap(v); }

// The thumb's CENTRE travels the track inset by half a thumb at each end, so min and max put the
// thumb flush with the track's ends rather than half off them (what a native range input does).
// The CSS thumb is 16x24u on a 10u track. Those are CAPS here, not sizes: a compact row hands the
// slider a shorter box, and the thumb and track shrink with it in the same proportions.
static float thumbH(CGRect r) { return std::min(du(24), (float)r.size.height); }
static float thumbW(CGRect r) { return thumbH(r) * (16.0f / 24.0f); }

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
    const float th = thumbH(m_rect) * (10.0f / 24.0f);
    const CGRect track = CGRectMake(m_rect.origin.x, m_rect.origin.y + (m_rect.size.height - th) * 0.5f,
                                    m_rect.size.width, th);
    fill(track, kTrack);
    bevel(track, BEVEL_SUNKEN);
    // The thumb is the small raised bevel (--bevel-raised-sm: 2u keyline, 2u drop, 2u highlight)
    // on its own 8% face, NOT BEVEL_RAISED's 3u highlight — at 16u wide the full one eats the face.
    const CGRect t = thumbRect();
    const float U = u();
    fill(t.origin.x + 2*U, t.origin.y - 2*U, t.size.width, t.size.height, C(0x000000, 0.25f));
    const float band = 2*U;   // FT.12: a fixed thin strip, not a share of the thumb's height
    fill(t.origin.x, t.origin.y, t.size.width, t.size.height - band, kFaceBottom);
    fill(t.origin.x, t.origin.y + t.size.height - band, t.size.width, band, kFaceTop);
    insetBottomRight(t, 2*U, C(0x646464, 0.47f));
    border(t, 2*U, kKeyline);
    if (!m_dragging && hoverAt(m_rect, m_hit)) fill(t.origin.x + 2*U, t.origin.y + 2*U, t.size.width - 4*U, t.size.height - 4*U, C(0xc6f175, 0.55f));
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

// --- Stepper -------------------------------------------------------------------------------
Stepper::Stepper() : m_decGlyph("-"), m_incGlyph("+"), m_glyphPt(0.0f), m_muted(false) { m_rect = CGRectMake(0, 0, 0, 0); }

// The glyphs are sized from the buttons (setRect), so a compact stepper gets compact glyphs.
void Stepper::setGlyphs(const char* dec, const char* inc) {
    m_decGlyph = dec ? dec : "-";
    m_incGlyph = inc ? inc : "+";
    m_glyphPt = 0.0f;                     // re-rasterise at the next setRect()
}

void Stepper::setValueText(const char* text, float pt) {
    m_value.set(text, pt, UITextAlignmentCenter);
}

// Buttons are square at the rect's height; the well takes what is left between them, with a 4u
// gap each side so the buttons' drop shadows do not land on the well's keyline.
void Stepper::setRect(CGRect r) {
    m_rect = r;
    const float b = r.size.height;
    m_dec.setRect(CGRectMake(r.origin.x, r.origin.y, b, b));
    m_inc.setRect(CGRectMake(r.origin.x + r.size.width - b, r.origin.y, b, b));
    // Only on a size change: setRect() runs every frame, and a label is a texture upload.
    const float pt = std::min(du(22), b * 0.9f);
    if (pt != m_glyphPt) {
        m_glyphPt = pt;
        m_dec.setLabel(m_decGlyph.c_str(), pt);
        m_inc.setLabel(m_incGlyph.c_str(), pt);
    }
}

void Stepper::setHitRect(CGRect h) {
    if (h.size.width <= 0.0f || h.size.height <= 0.0f) {
        m_dec.setHitRect(CGRectMake(0, 0, 0, 0));
        m_inc.setHitRect(CGRectMake(0, 0, 0, 0));
        return;
    }
    // Each button keeps its own x-span, grown toward the well to the touch floor (UI.7): the buttons are
    // token-sized art, and the well between them is not a target.
    const CGRect d = m_dec.rect(), i = m_inc.rect();
    const float tf = touchFloor();
    const float dw = std::max((float)d.size.width, tf), iw = std::max((float)i.size.width, tf);
    m_dec.setHitRect(CGRectMake(d.origin.x, h.origin.y, dw, h.size.height));
    m_inc.setHitRect(CGRectMake(i.origin.x + i.size.width - iw, h.origin.y, iw, h.size.height));
}

void Stepper::render() const {
    debugRecord("stepper", m_rect);
    const float b = m_rect.size.height, g = du(4);
    const CGRect well = CGRectMake(m_rect.origin.x + b + g, m_rect.origin.y,
                                   m_rect.size.width - 2*b - 2*g, m_rect.size.height);
    fill(well, kContentFace);
    bevel(well, BEVEL_SUNKEN);
    if (!m_value.empty())
        m_value.drawCentered(well.origin.x + well.size.width * 0.5f,
                             well.origin.y + (well.size.height + m_value.height()) * 0.5f, m_muted ? kTextMuted : kText);
    s_focusSuppress++;
    m_dec.render();
    m_inc.render();
    s_focusSuppress--;
    const CGRect d = m_dec.rect(), i = m_inc.rect();
    focusAdd(this, 0, FI_STEPPER, m_rect, false, d.origin.x + d.size.width * 0.5f, i.origin.x + i.size.width * 0.5f);
    focusRing(this, 0, m_rect);
}

// --- ListRow -------------------------------------------------------------------------------
// color-mix(in srgb, --eden-green-100 45%, white): the CSS selection tint, resolved.
static const Color kSelectTint = { 0.45f*0xc6/255.0f + 0.55f, 0.45f*0xf1/255.0f + 0.55f,
                                   0.45f*0x75/255.0f + 0.55f, 1.0f };

ListRow::ListRow() : m_selected(false), m_last(false) { m_chipOn[0] = m_chipOn[1] = false; m_rect = CGRectMake(0, 0, 0, 0); }

void ListRow::setBadges(bool exp, bool mod, float pt) {
    const bool on[2] = { exp, mod };
    static const char* const kName[2] = { "EXP", "MOD" };
    for (int i = 0; i < 2; i++) {
        m_chipOn[i] = on[i];
        if (on[i]) m_chip[i].set(kName[i], pt, UITextAlignmentLeft, 0.0f, FACE_BODY);
        else m_chip[i].clear();
    }
}

void ListRow::setTitle(const char* utf8, float pt) { m_title.set(utf8, pt, UITextAlignmentLeft); }

void ListRow::setDetail(const char* utf8, float pt) {
    if (utf8 && *utf8) m_detail.set(utf8, pt, UITextAlignmentLeft, 0.0f, FACE_BODY);
    else m_detail.clear();
}

bool ListRow::hit(float x, float y) const { return inRect(m_rect, x, y); }

void ListRow::render() const {
    debugRecord("row", m_rect);
    debugRecordHit("row", m_rect, m_rect);
    const float U = u();
    const CGRect r = m_rect;
    if (m_selected) {
        fill(r, kSelectTint);
        fill(r.origin.x, r.origin.y, 4*U, r.size.height, kLime);
    } else if (hoverAt(r, r)) {
        fill(r, C(0xc6f175, 0.22f));           // UX.7: half the selection tint
    }
    focusAdd(this, 0, FI_ROW, r, m_selected);
    focusRing(this, 0, r, true);
    if (!m_last) fill(r.origin.x, r.origin.y, r.size.width, 1*U, C(0x000000, 0.28f));
    // UI.3: the title yields to the detail when both are present, and ends in "..." when cut.
    // MB.9: the chips, right-aligned, EXP then MOD; the detail and the title yield to them.
    float chipsW = 0.0f;
    for (int i = 0; i < 2; i++)
        if (m_chipOn[i]) {
            const float w = m_chip[i].width() + du(12);
            const float x = r.origin.x + r.size.width - du(10) - chipsW - w;
            const float h = m_chip[i].height() + du(6);
            const float y = r.origin.y + (r.size.height - h) * 0.5f;
            fill(x, y, w, h, i == 0 ? C(0xe8790c, 1.0f) : C(0x2f6fb5, 1.0f));
            m_chip[i].draw(x + du(6), y + (h + m_chip[i].height()) * 0.5f - du(0.5f), kWhite);
            chipsW += w + du(6);
        }
    const_cast<Label&>(m_title).setClip(std::max<float>(0.0f, r.size.width - du(20) - chipsW -
        (m_detail.empty() ? 0.0f : std::min<float>(m_detail.width() + du(14), r.size.width * 0.4f))));
    if (!m_title.empty())
        m_title.draw(r.origin.x + du(10), r.origin.y + (r.size.height + m_title.height()) * 0.5f, kText);
    if (!m_detail.empty() && m_title.width() + m_detail.width() + du(34) <= r.size.width + du(14))
        m_detail.draw(r.origin.x + r.size.width - du(10) - chipsW - m_detail.width(),
                      r.origin.y + (r.size.height + m_detail.height()) * 0.5f, kTextHint);
}

// --- ScrollView ----------------------------------------------------------------------------
ScrollView::ScrollView() : m_pitch(30.0f), m_total(0), m_visible(1), m_first(0), m_viewH(0), m_thumbDrag(false),
                           m_contentDrag(false), m_contentScrolling(false), m_dragY0(0), m_dragFirst0(0) {
    m_bar = CGRectMake(0, 0, 0, 0);
}

void ScrollView::setRows(int total, int visible) {
    m_heights.clear();
    m_total = total > 0 ? total : 0;
    m_visible = visible > 0 ? visible : 1;
    setFirst(m_first);
}

void ScrollView::setRowHeights(const float* heights, int n, float viewH) {
    m_total = (n > 0 && heights) ? n : 0;
    m_heights.assign(heights, heights + m_total);
    m_viewH = viewH;
    if (m_heights.empty()) m_visible = 1;
    setFirst(m_first);
}

// Whole rows from `first` whose summed height fits the view; at least one, so a row taller than
// the view still shows (and overflows) instead of the list going blank.
int ScrollView::visibleFrom(int first) const {
    int n = 0;
    float used = 0.0f;
    for (int i = first; i < m_total; i++) {
        if (n > 0 && used + m_heights[i] > m_viewH + 0.01f) break;
        used += m_heights[i];
        n++;
    }
    return n > 0 ? n : 1;
}

// Variable mode: the first row from which everything to the end fits — scrolling stops with the
// last row at the bottom, not with it alone at the top.
int ScrollView::maxFirst() const {
    if (m_heights.empty()) return m_total > m_visible ? m_total - m_visible : 0;
    float used = 0.0f;
    int f = m_total;
    while (f > 0 && (f == m_total || used + m_heights[f - 1] <= m_viewH + 0.01f)) {
        used += m_heights[f - 1];
        f--;
    }
    return f;
}

float ScrollView::rowOffset(int index) const {
    if (m_heights.empty()) return (index - m_first) * m_pitch;
    float y = 0.0f;
    for (int i = m_first; i < index && i < m_total; i++) y += m_heights[i];
    return y;
}

void ScrollView::setFirst(int f) {
    if (f > maxFirst()) f = maxFirst();
    if (f < 0) f = 0;
    m_first = f;
    if (!m_heights.empty()) m_visible = visibleFrom(m_first);
}

bool ScrollView::scrollBy(int rows) {
    const int before = m_first;
    setFirst(m_first + rows);
    return m_first != before;
}

void ScrollView::ensureVisible(int index) {
    if (index < 0) return;
    if (index < m_first) setFirst(index);
    else if (m_heights.empty()) { if (index >= m_first + m_visible) setFirst(index - m_visible + 1); }
    else {
        int f = m_first;                      // the least scroll: advance until index is in view
        while (f < index && index >= f + visibleFrom(f)) f++;
        setFirst(f);
    }
}

// The thumb's length is the visible fraction, floored at the CSS's 24u min-height; it travels the
// track in maxFirst() discrete stops. y is UP, so first()==0 puts the thumb at the TOP.
CGRect ScrollView::thumbRect() const {
    const float U = u();
    const CGRect t = CGRectMake(m_bar.origin.x + 2*U, m_bar.origin.y + 2*U,
                                m_bar.size.width - 4*U, m_bar.size.height - 4*U);
    if (m_total <= m_visible || t.size.height <= 0.0f) return t;
    float h = t.size.height * (float)m_visible / (float)m_total;
    if (h < du(24)) h = std::min(du(24), (float)t.size.height);
    const float travel = t.size.height - h;
    const float frac = (float)m_first / (float)maxFirst();
    return CGRectMake(t.origin.x, t.origin.y + travel * (1.0f - frac), t.size.width, h);
}

bool ScrollView::hitBar(float x, float y) const { return inRect(m_bar, x, y); }

bool ScrollView::barBegin(float y) {
    const CGRect th = thumbRect();
    if (y >= th.origin.y && y <= th.origin.y + th.size.height) {
        m_thumbDrag = true;
        m_dragY0 = y;
        m_dragFirst0 = m_first;
        return false;
    }
    // On the track: one page toward the pointer, as a native scrollbar's track click does.
    return scrollBy(y > th.origin.y ? -m_visible : m_visible);
}

bool ScrollView::barDragTo(float y) {
    if (!m_thumbDrag || maxFirst() <= 0) return false;
    const CGRect th = thumbRect();
    const float travel = (m_bar.size.height - 4*u()) - th.size.height;
    if (travel <= 0.0f) return false;
    const float rowsPerUnit = (float)maxFirst() / travel;
    const int before = m_first;
    setFirst(m_dragFirst0 + (int)lroundf((m_dragY0 - y) * rowsPerUnit));   // finger down = later rows
    return m_first != before;
}

void ScrollView::beginContentDrag(float y) {
    m_contentDrag = true;
    m_contentScrolling = false;
    m_dragY0 = y;
    m_dragFirst0 = m_first;
}

// A finger moving UP pulls later rows into view, as a touch list does. Below the slop it is still
// a tap; once past it, it is a scroll for the rest of the touch even if it comes back.
// The slop is a third of a row; with variable heights that is the row the drag started on.
float ScrollView::dragPitch() const {
    if (m_heights.empty()) return m_pitch;
    if (m_dragFirst0 >= 0 && m_dragFirst0 < m_total) return m_heights[m_dragFirst0];
    return m_pitch;
}

bool ScrollView::contentDragTo(float y) {
    if (!m_contentDrag) return false;
    const float dy = y - m_dragY0;
    if (!m_contentScrolling && std::fabs(dy) < std::max(du(8), dragPitch() * 0.35f)) return false;
    m_contentScrolling = true;
    if (m_heights.empty()) {
        if (m_pitch > 0.0f) setFirst(m_dragFirst0 + (int)lroundf(dy / m_pitch));
        return true;
    }
    // Variable mode: walk the real heights from the row the drag started on, moving one row each
    // time the finger has covered more than half of the next one (what lroundf does above).
    int f = m_dragFirst0;
    float left = std::fabs(dy);
    if (dy > 0.0f) {                          // finger up: later rows
        while (f < m_total && left > m_heights[f] * 0.5f) { left -= m_heights[f]; f++; }
    } else {
        while (f > 0 && left > m_heights[f - 1] * 0.5f) { left -= m_heights[f - 1]; f--; }
    }
    setFirst(f);
    return true;
}

void ScrollView::endDrag() { m_thumbDrag = m_contentDrag = m_contentScrolling = false; }

void ScrollView::render() const {
    if (m_bar.size.width <= 0.0f || m_bar.size.height <= 0.0f) return;
    debugRecord("scrollbar", m_bar);
    fill(m_bar, kTrack);
    bevel(m_bar, BEVEL_SUNKEN);
    // The thumb: --bevel-raised-sm, the slider thumb's recipe.
    const CGRect t = thumbRect();
    const float U = u();
    fill(t.origin.x + 2*U, t.origin.y - 2*U, t.size.width, t.size.height, C(0x000000, 0.25f));
    const float band = 2*U;   // FT.12: a fixed thin strip, not a share of the thumb's height
    fill(t.origin.x, t.origin.y, t.size.width, t.size.height - band, m_thumbDrag ? kFacePressed : kFaceBottom);
    fill(t.origin.x, t.origin.y + t.size.height - band, t.size.width, band, m_thumbDrag ? kFacePressed : kFaceTop);
    insetBottomRight(t, 2*U, C(0x646464, 0.47f));
    border(t, 2*U, kKeyline);
    if (!m_thumbDrag && maxFirst() > 0 && hoverAt(t, t)) fill(t.origin.x + 2*U, t.origin.y + 2*U, t.size.width - 4*U, t.size.height - 4*U, C(0xc6f175, 0.55f));
    focusScroll(this, m_bar, m_first > 0, m_first < maxFirst());
}

// --- TabRail -------------------------------------------------------------------------------
TabRail::TabRail() : m_n(0), m_sel(0), m_held(-1) { m_rect = CGRectMake(0, 0, 0, 0); }

void TabRail::setTabs(const char* const* labels, int n, float pt) {
    m_n = n < 0 ? 0 : (n > GLW_MAX_TABS ? GLW_MAX_TABS : n);
    for (int i = 0; i < m_n; i++) m_tabs[i].setLabel(labels[i], pt);
}

CGRect TabRail::tabRect(int i) const {
    if (i < 0 || i >= m_n) return CGRectMake(0, 0, 0, 0);
    const float g = du(6);
    const float w = (m_rect.size.width - g * (m_n - 1)) / (float)m_n;
    return CGRectMake(m_rect.origin.x + i * (w + g), m_rect.origin.y, w, m_rect.size.height);
}

void TabRail::setRect(CGRect r) {
    m_rect = r;
    CGRect hits[GLW_MAX_TABS];
    for (int i = 0; i < m_n; i++) { m_tabs[i].setRect(tabRect(i)); hits[i] = hitFor(tabRect(i)); }   // re-wraps only on a width change
    splitHits(hits, m_n);   // UI.4b: neighbouring tiles' 44 pt hits meet instead of overlapping
    for (int i = 0; i < m_n; i++) m_tabs[i].setHitRect(hits[i]);
}

int TabRail::hit(float x, float y) const {
    for (int i = 0; i < m_n; i++) if (m_tabs[i].hit(x, y)) return i;
    return -1;
}

void TabRail::render() const {
    s_focusGroup = this;                              // UX.7: the rail is one Tab stop
    for (int i = 0; i < m_n; i++) {
        Button& b = const_cast<Button&>(m_tabs[i]);   // pressed is presentation state only
        b.setPressed(i == m_sel || i == m_held);
        b.render();
    }
    s_focusGroup = NULL;
}

// --- RailFrame (U.5) -----------------------------------------------------------------------
// Lifted unchanged out of SettingsMenu::layout() (U.3), so New World shares it.
RailFrame railFrame() {
    RailFrame f;
    // THE PANEL IS FIXED (plan D3): on the constraining axis it is exactly the design frame, since
    // u() = min(W/783, H/587). UI.7: the margin, the titlebar and its buttons, and the inset are the density
    // tokens (a pointer keeps the design units: 12u, 29u, 29u, 9u), so a phone gets the same chrome as every
    // other screen and the rows get the room.
    // I.2: framed by the safe rect, which is the screen wherever there are no insets.
    const CGRect sr = safeRect();
    const float m = tok(TOK_MARGIN);
    const float W = std::min((float)sr.size.width - 2.0f * m, du(783));
    const float H = std::min((float)sr.size.height - 2.0f * m, du(587));
    f.panel = CGRectMake(sr.origin.x + (sr.size.width - W) * 0.5f, sr.origin.y + (sr.size.height - H) * 0.5f, W, H);
    const bool touch = touchFloor() > 0.0f;
    const float pad = tok(TOK_INSET), gap = du(6);
    const float left = f.panel.origin.x + pad, right = f.panel.origin.x + W - pad;
    const float barH = tok(TOK_BAR), barTop = f.panel.origin.y + H - (touch ? osPt(4) : du(7));
    f.barBtnH = tok(TOK_BAR_BTN);
    f.titlebar = CGRectMake(left, barTop - barH, right - left - du(6), barH);   // UX.2 (B7): the right-hand action keeps a margin like Back's
    const float bodyTop = barTop - barH - pad, bodyBot = f.panel.origin.y + pad;
    f.rail = CGRectMake(left, bodyBot, IconRail::designW(), bodyTop - bodyBot);
    const float barW = du(18);
    f.bar = CGRectMake(right - barW, bodyBot, barW, bodyTop - bodyBot);
    const float cx0 = left + IconRail::designW() + gap;
    f.content = CGRectMake(cx0, bodyBot, right - barW - gap - cx0, bodyTop - bodyBot);
    return f;
}

CGRect RailFrame::barButton(float x, float w) const {
    return CGRectMake(x, titlebar.origin.y + (titlebar.size.height - barBtnH) * 0.5f, w, barBtnH);
}

float RailFrame::titleY(const Label& title) const {
    return titlebar.origin.y + titlebar.size.height - (titlebar.size.height - title.height()) * 0.5f;
}

void titlebarHit(Button& b) { b.setHitRect(hitFor(b.rect())); }

// --- MenuFrame (UI.5) ---------------------------------------------------------------------
float tokGapBelow(float artH) {
    const float tf = touchFloor();
    return std::max(tok(TOK_GUTTER), tf > 0.0f ? (tf - artH) * 0.5f : 0.0f);
}

float tokGapBetween(float artH) {
    const float tf = touchFloor();
    return std::max(tok(TOK_GUTTER), tf > 0.0f ? tf - artH : 0.0f);
}

void spreadHits(const std::vector<Button*>& bs, TextField* field) {
    if (touchFloor() <= 0.0f) return;
    std::vector<CGRect> h;
    for (size_t i = 0; i < bs.size(); i++) h.push_back(hitFor(bs[i]->rect()));
    if (field) h.push_back(hitFor(field->rect()));
    if (!h.empty()) splitHits(&h[0], (int)h.size());
    for (size_t i = 0; i < bs.size(); i++) bs[i]->setHitRect(h[i]);
    if (field) field->setHitRect(h[bs.size()]);
}

MenuFrame menuFrame() {
    MenuFrame f;
    const CGRect sr = safeRect();
    const float m = tok(TOK_MARGIN);
    const float W = std::min((float)sr.size.width - 2.0f * m, du(900));
    const float H = (float)sr.size.height - 2.0f * m;
    f.panel = CGRectMake(sr.origin.x + (sr.size.width - W) * 0.5f, sr.origin.y + m, W, H);
    const bool touch = touchFloor() > 0.0f;
    const float padX = tok(TOK_INSET), padY = touch ? osPt(4) : du(9);
    const float barH = tok(TOK_BAR);
    f.barBtnH = tok(TOK_BAR_BTN);
    f.titlebar = CGRectMake(f.panel.origin.x + padX, f.panel.origin.y + H - padY - barH, W - 2.0f * padX, barH);
    const float bottom = f.panel.origin.y + padY;
    f.body = CGRectMake(f.titlebar.origin.x, bottom, f.titlebar.size.width, f.titlebar.origin.y - tok(TOK_GUTTER) - bottom);
    return f;
}

CGRect MenuFrame::barButton(float x, float w) const {
    return CGRectMake(x, titlebar.origin.y + (titlebar.size.height - barBtnH) * 0.5f, w, barBtnH);
}

float MenuFrame::titleY(const Label& title) const {
    return titlebar.origin.y + titlebar.size.height - (titlebar.size.height - title.height()) * 0.5f;
}

// --- IconRail (U.1) ------------------------------------------------------------------------
// eden-ui.css `.eden-tabrail` + `.eden-btn--tab`: 64u tiles, 6u gap, 4u padding, a 38u icon, the
// rgba(150,150,150,.55) rail surface under a 1u gray-500 keyline (--bevel-content's inset).
static const float kRailPad = 4.0f, kRailGap = 6.0f, kRailTile = 64.0f, kRailIcon = 38.0f;
static const Color kRailFace = { 150/255.0f, 150/255.0f, 150/255.0f, 0.55f };   // --eden-surface-rail

IconRail::IconRail() : m_sel(0), m_held(-1) { m_rect = CGRectMake(0, 0, 0, 0); }

float IconRail::designW() { return du(kRailTile + 2 * kRailPad); }

void IconRail::setTiles(const int* icons, int n) {
    m_icons.assign(icons, icons + (n > 0 && icons ? n : 0));
    m_enabled.assign(m_icons.size(), 1);
    m_scroll.setFirst(0);
    setRect(m_rect);
}

void IconRail::setEnabled(int i, bool e) { if (i >= 0 && i < count()) m_enabled[i] = e ? 1 : 0; }
bool IconRail::enabled(int i) const      { return i >= 0 && i < count() && m_enabled[i]; }

float IconRail::tileSize() const { return std::max(0.0f, (float)m_rect.size.width - 2 * du(kRailPad)); }

// The scroll model is the ScrollView's uniform mode with the tile pitch: a tile "row" is a tile
// plus its gap, and the last tile's missing gap is what the +gap in the visible count pays for.
void IconRail::setRect(CGRect r) {
    m_rect = r;
    const float pitch = tileSize() + du(kRailGap);
    const float inner = r.size.height - 2 * du(kRailPad) + du(kRailGap);
    m_scroll.setPitch(pitch);
    m_scroll.setRows(count(), pitch > 0.0f ? (int)std::floor(inner / pitch + 0.001f) : 1);
}

CGRect IconRail::tileRect(int i) const {
    const int k = i - m_scroll.first();
    if (i < 0 || i >= count() || k < 0 || k >= m_scroll.visible()) return CGRectMake(0, 0, 0, 0);
    const float t = tileSize(), p = du(kRailPad);
    const float yTop = m_rect.origin.y + m_rect.size.height - p - k * (t + du(kRailGap));
    return CGRectMake(m_rect.origin.x + p, yTop - t, t, t);
}

bool IconRail::hitRail(float x, float y) const { return inRect(m_rect, x, y); }

int IconRail::hit(float x, float y) const {
    for (int i = m_scroll.first(); i < count() && i < m_scroll.first() + m_scroll.visible(); i++)
        if (m_enabled[i] && inRect(tileRect(i), x, y)) return i;
    return -1;
}

// I.6: the rail scrolls by whole tiles with no bar, so on a short screen the last tabs are simply
// missing. A dark fade over the clipped end of the last/first visible tile plus a chevron says
// "more this way". The kit has no clipping, so the fade is stacked bands, not a half-cut tile.
static void railScrollCue(const CGRect& rail, const CGRect& tile, bool down, float inset) {
    const float U = u();
    const float fadeH = tile.size.height * 0.38f;
    const int bands = 6;
    const float bh = fadeH / bands;
    for (int i = 0; i < bands; i++) {   // i = 0 innermost; the rail's edge is darkest
        const float y = down ? tile.origin.y + (bands - 1 - i) * bh : tile.origin.y + tile.size.height - (bands - i) * bh;
        fill(tile.origin.x, y, tile.size.width, bh + 0.5f, C(0x000000, 0.10f + 0.09f * i));
    }
    // The chevron: stacked 2u bars narrowing toward the tip, centred on the rail.
    const float cx = rail.origin.x + rail.size.width * 0.5f;
    const float bar = std::max(1.0f, 2.0f * U), w0 = std::max(10.0f * U, inset * 4.0f);
    const float yEdge = down ? rail.origin.y + inset : rail.origin.y + rail.size.height - inset;
    for (int k = 0; k < 4; k++) {
        const float w = w0 - k * 2.0f * bar;
        if (w <= 0) break;
        const float y = down ? yEdge + (3 - k) * bar : yEdge - (3 - k) * bar - bar;
        fill(cx - w * 0.5f, y, w, bar, kText);
    }
}

void IconRail::render() const {
    debugRecord("rail", m_rect);
    fill(m_rect, kRailFace);
    border(m_rect, 1 * u(), kKeyline);
    const float isz = du(kRailIcon) * (tileSize() / du(kRailTile));   // the icon scales with the tile
    for (int i = m_scroll.first(); i < count() && i < m_scroll.first() + m_scroll.visible(); i++) {
        const CGRect t = tileRect(i);
        const bool down = m_enabled[i] && (i == m_sel || i == m_held);
        bevel(t, down ? BEVEL_PRESSED : BEVEL_RAISED);
        if (m_enabled[i]) {                           // UX.7
            if (!down && hoverAt(t, t)) fill(t.origin.x + 2*u(), t.origin.y + 2*u(), t.size.width - 4*u(), t.size.height - 4*u(), C(0xc6f175, 0.40f));
            s_focusGroup = this;
            focusAdd(this, i, FI_TAB, t, i == m_sel);
            s_focusGroup = NULL;
            focusRing(this, i, t);
        }
        // Disabled is design-system.md's "solid chrome, grey ink": the CSS's grayscale(1) of an
        // already grey tile is exactly a muted icon.
        const Color ink = !m_enabled[i] ? kTextMuted : down ? kTextPressed : kText;
        icon(m_icons[i], CGRectMake(t.origin.x + (t.size.width - isz) * 0.5f,
                                    t.origin.y + (t.size.height - isz) * 0.5f, isz, isz), ink);
    }
    const int last = m_scroll.first() + m_scroll.visible() - 1;
    if (count() > m_scroll.visible()) {   // I.6
        if (last < count() - 1) railScrollCue(m_rect, tileRect(last), true, du(kRailPad) * 0.5f);
        if (m_scroll.first() > 0) railScrollCue(m_rect, tileRect(m_scroll.first()), false, du(kRailPad) * 0.5f);
    }
}

void progressBar(CGRect r, float frac, float phase) {
    fill(r, kTrack);
    const float U = u();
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
        const std::string t = std::string("Emod ") + EMOD_VERSION_STRING;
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

