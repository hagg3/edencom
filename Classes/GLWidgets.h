//
//  GLWidgets.h
//  Eden
//
//  The menus' widget kit: one UI language on every platform, drawn with the engine's own 2D calls. The tokens
//  (colours, text styles, sizes) and the drawing layer, then Label, Button, Toggle, Slider, TextField, TabRail,
//  IconRail, ScrollView, RowList, progressBar(), Toast and the shared window frames. Sizes and rules:
//  port/docs/design-system.md. There are three bevels (RAISED / SUNKEN / PRESSED) and two surfaces (WINDOW /
//  CONTENT), square corners and hard-edged shadows. A new control lands HERE, not in a screen; `--shot`'s `kit`
//  and `kit-parts` pages draw every one of them in every state.
//
//  COORDINATE SPACE. Everything below is in POINT space with y UP, the space Button/CGRect and
//  Input's touch coordinates already use. GLW::fill()/bevel() apply the SCALE_* multiply that
//  Graphics::fillRect needs internally, exactly as SettingsMenu's sm_fill and GLDialog's
//  gldialog_fill did (this file replaces both idioms). Callers never scale.
//
#ifndef Eden_GLWidgets_h
#define Eden_GLWidgets_h

#include "Texture2D.h"
#include "UIIcons.h"
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

namespace GLW {

// --- screen bracket (G.5b-1) ---------------------------------------------------------------
// What every full-screen kit screen opened with (six copies before): the point-space ortho over an
// identity modelview, no depth test, alpha blend. end2D restores depth and blend.
void begin2D();
void end2D();

// --- scale ---------------------------------------------------------------------------------
// Menus are sized in OS points through osPt() and keyline() (below): a control is the same physical size on
// every screen. u() / du() are the in-game HUD's unit, which scales with the window: min(W/783, H/587) of
// the point space, clamped.
float u();
inline float du(float designPx) { return designPx * u(); }

// --- palette ---------------------------------------------------------------------------------
struct Color { float r, g, b, a; };
Color rgb(unsigned int hex, float a = 1.0f);

extern const Color kScrim;         // --eden-scrim
extern const Color kWindowFace;    // --eden-surface-window
extern const Color kContentFace;   // --eden-surface-content
extern const Color kFaceTop;       // --eden-face-top      (the 9% fake top-edge highlight)
extern const Color kFaceBottom;    // --eden-face-bottom
extern const Color kFacePressed;   // --eden-face-pressed
extern const Color kKeyline;       // --eden-gray-500
extern const Color kPanelLine;     // #909090: a content panel's border, a row's divider
extern const Color kStripFace;     // #b9b9b9: the title bar, a category header
extern const Color kWindowKeyline; // --eden-gray-700
extern const Color kText;          // --eden-text
extern const Color kTextSecondary; // --eden-text-secondary
extern const Color kTextPressed;   // --eden-text-pressed
extern const Color kTextHint;      // UX.4: hints, list dates, headings (AA contrast)
extern const Color kTextMuted;     // --eden-text-muted (U.1: a muted row, a disabled rail tile)
extern const Color kWhite;
extern const Color kBlack;
extern const Color kTextError;     // MP.6: a validation hint that blocks (--eden-red-500)
extern const Color kBadgeAmber;    // BETA, EXP (black text)
extern const Color kBadgeBlue;     // MOD (white text)
extern const Color kTextWarn;      // MP.6: one that warns (an amber readable on white)

// --- primitives ----------------------------------------------------------------------------
void fill(CGRect r, Color c);
// UI.23: draw only inside `r` (point space) until clipOff(): a scrolled page's rows. Inside it, focus, hover and
// the layout recorder see only what shows of a control too. One level, inside one begin2D/end2D; flush a
// FillBatch before each of the two. A screen tests its own touches against the same rect.
void clipTo(CGRect r);
void clipOff();
// OPT.F3: rects queued in draw order and drawn as one R::draw2D (same pixels as the same fills one by one,
// as long as nothing else is drawn between add() and flush()).
struct FillBatch {
    void add(float x, float y, float w, float h, Color c);
    void add(CGRect r, Color c) { add(r.origin.x, r.origin.y, r.size.width, r.size.height, c); }
    void border(CGRect r, float t, Color c);   // like GLW::border
    void flush();
private:
    struct V { float x, y, z, r, g, b, a; };
    std::vector<V> v_;
};
void fill(float x, float y, float w, float h, Color c);

// The three mechanics plus the two surfaces. `r` is the control's box; the drop shadow is drawn
// OUTSIDE it (down-right in screen terms, i.e. -y here), as CSS box-shadow does.
enum BevelStyle { BEVEL_RAISED, BEVEL_SUNKEN, BEVEL_PRESSED, BEVEL_WINDOW, BEVEL_CONTENT };
void bevel(CGRect r, BevelStyle style);
void border(CGRect r, float t, Color c);       // `t` thick, drawn inside r
void hudBevel(CGRect r, BevelStyle style);   // the HUD's (block and colour pickers): lines in u(), its own grey

// --- small parts ---------------------------------------------------------------------------
void titlebarFace(CGRect panel);                       // the grey TOK_BAR strip along a WINDOW's top edge, inside its border
class Label;
void categoryHeader(CGRect r, const Label& title);     // a group's grey strip in a list (TXT_BTN)
void badge(float x, float yMid, const Label& text, Color face);   // 18 pt tall, kBadgeAmber or kBadgeBlue (TXT_BADGE)
float badgeWidth(const Label& text);
void radio(CGRect r, bool on, bool muted = false);     // a square radio button; its row is what is tapped
// The arrow at the end of a row that opens a page; likewise. `focus` (with `muted` false) makes it a keyboard
// focus stop of its own, for a row whose tap does something else.
void arrowTile(CGRect r, bool pressed, bool muted = false, const void* focus = 0);

// --- icons (U.1) ---------------------------------------------------------------------------
// One cell of media/ui/ui_icons.png (port/tools/ui-icons.py; ids in UIIcons.h), drawn into `r` and
// tinted `c`. The art is white on transparent, so the tint IS the icon's colour: dark on a raised
// tile, kTextPressed on a pressed one — the inversion `currentColor` gave the web's SVG icons. The
// atlas is loaded on first use; an out-of-range id draws UIICON_FALLBACK.
void icon(int id, CGRect r, Color c, bool mirrored = false);   // mirrored: left to right
void picture(unsigned tex, CGRect r);   // a whole texture (0 = nothing), its first row at the top
// Many icons in one draw for the built-in atlas and one for the packs': add() queues, flush() draws, with icon()'s pixels.
struct IconBatch {
    void add(int id, CGRect r, Color c);
    void flush();
private:
    struct V { float x, y, z, r, g, b, a, s, t; };
    std::vector<V> v_[2];   // [1]: the pack atlas
};
// K.7-3c: pack icons. Ids UIICON_PACK_BASE.. are cells of a per-world atlas (8 x 4 cells of 64 px, RGBA, white on
// transparent, tinted like the built-ins) that ContentPack::loadMods fills at world entry. setPackIcons replaces the
// list (empty = none), copies the pixels (64x64x4 each) and frees the old atlas; the texture is made on first draw.
// An id past the list draws UIICON_FALLBACK.
enum { UIICON_PACK_BASE = 64, UIICON_PACK_GRID_W = 8 };
void setPackIcons(const std::vector<const uint8_t*>& rgba64);
int  packIconCount();
const uint8_t* packIconPixels(int i);   // 64x64x4, or NULL

// --- controller button pictures -------------------------------------------------------------
// Cells of media/ui/pad_glyphs.png (port/tools/pad-glyphs.py; PadGlyphs.h), the set that matches the pad in hand. Ask
// by action, so a rebind changes the picture; ask by code only for a menu's fixed buttons. -1 = no picture (unbound, or a
// button without one): show eden_padbind_code_label() instead. Pixel art, drawn at a whole number of device pixels.
int   padGlyph(const char* action);
int   padGlyphOf(int code);              // an SDL_GamepadButton, or EDEN_PAD_LT / RT
float padGlyphSize();                    // its side, about 16 OS pt
void  drawPadGlyph(int cell, float x, float yMid);   // left edge, vertical middle

// --- text ----------------------------------------------------------------------------------
// Three faces: DISPLAY is Jersey 10, the pixel face, for screen titles, row titles and badges (and the HUD);
// STRONG is Rubik SemiBold, for buttons, tabs and headings; BODY is Rubik Regular, for everything else.
enum Face { FACE_BODY = 0, FACE_DISPLAY = 1, FACE_STRONG = 2 };

// A menu label's style: face, size and line pitch in one name, so no menu states a point size. The sizes
// are OS points (docs/ui.md "Density"). A label set by style follows the menu scale by itself.
enum Txt {
    TXT_BTN,          // STRONG 12: a button, a tab, a segment, a category header
    TXT_BTN_L,        // STRONG 18: a large button, a dialog's title
    TXT_TITLE,        // DISPLAY 1.5 pt a font pixel: a screen's title, a detail pane's name
    TXT_ROW,          // DISPLAY 1 pt a font pixel: a row's title
    TXT_BADGE,        // DISPLAY, as TXT_ROW: BETA, EXP, MOD
    TXT_BODY,         // BODY 12: hints, details, values, status lines, text fields
    TXT_DIALOG,       // BODY 16: a dialog's sentence
};

// Label::set's keepLastLines for text that isn't ours: words too long for a line are cut into lines, none dropped.
enum { BREAK_WORDS = 1000 };

// One label = one or more rasterised lines. Word-wrapped at construction (the raster seam is
// single-line), so building one is a texture upload per line: build on show()/resize, never in a
// frame loop. `pt` is in POINTS; the SCALE_* correction the raster needs is applied inside.
class Label {
public:
    Label();
    ~Label();

    // maxWidth == 0 disables wrapping. align is UITextAlignmentLeft/Center/Right.
    // keepLastLines > 0 is a multi-line TextField's mode (D.4b): a word longer than a line is
    // broken by characters instead of left long, and only the LAST n lines are kept -- the ones
    // with the caret -- so a long text scrolls up instead of overflowing the field.
    void set(const char* text, float pt, UITextAlignment align, float maxWidth = 0.0f,
             Face face = FACE_DISPLAY, int keepLastLines = 0);
    void set(const char* text, Txt style, UITextAlignment align, float maxWidth = 0.0f, int keepLastLines = 0);
    void clear();
    // UI.3: > 0 makes a one-line label (maxWidth 0) end in "..." when wider than this, in points;
    // 0 (default) never cuts. Sticky across set(); re-lays out the current text when it changes.
    void setClip(float maxW);

    bool  empty()  const { return m_lines.empty(); }
    float height() const;                     // total laid-out height, points
    // The widest line's advance, points, as the raster measures it (an estimate where no font loaded).
    // UI.2: width() and the draws re-raster first when the raster density moved since set().
    float width()  const { refresh(); return m_width; }
    float lineHeight() const;

    // Anchors, all point space: `x,yTop` is the top-left of the text block (lines run downward);
    // drawCentered centres the block horizontally on cx with its top at yTop.
    void draw(float x, float yTop, Color c) const;
    void drawCentered(float cx, float yTop, Color c) const;
    // Chrome text: the label in `c` with an offset shadow in `shadow` (1 pt; 1u for a HUD label). The
    // press cue is that BOTH invert: black on white raised, white on black pressed.
    void drawChrome(float cx, float yTop, Color c, Color shadow) const;
    void drawShadowed(float x, float yTop, Color c, Color shadow) const;   // the same, left-anchored like draw()

private:
    Label(const Label&);
    Label& operator=(const Label&);
    void blit(Texture2D* t, float x, float yTop) const;
    // UI.2: a raster built at an older eden_ui_raster_generation() (the window changed monitor, the
    // drawable's density moved) is rebuilt from the kept arguments, once, before it is used.
    void refresh() const;
    void build(const char* text, float pt, UITextAlignment align, float maxWidth, Face face, int keepLastLines);
    static std::string ellipsize(const char* text, float pt, Face face, float maxW);

    std::vector<Texture2D*> m_lines;
    float m_clip = 0.0f;                      // UI.3: setClip()
    std::string m_text;                       // UI.2: set()'s arguments, for refresh()
    int   m_keep;
    unsigned m_gen;                           // raster generation the lines were built at
    float m_density;                          // eden_ui_raster_density() they were built at
    float m_pt;
    int   m_texW, m_texH;                     // POT texture dims the lines were built at
    UITextAlignment m_align;
    float m_boxW;                             // width the alignment was resolved against
    Face  m_face;
    float m_width;
    float m_lead;                             // line pitch, in m_pt
    int   m_style;                            // the Txt it was set by; -1 = a stated size (the HUD)
};

// A hint over play: a word (TXT_BTN, kept by its text), and what to press by its code: a controller button's picture, or its
// name when it has none; a key's name in a cap. `x` is the left edge.
const Label& hintLabel(const char* text);   // kept for good, a texture each: for a fixed set of words
int hintLabelsHeld();
extern const Color kHintShade;           // the word's shadow
// Many words (TXT_BTN, one line each) in one draw: their rasters share a texture, draw() queues and flush() draws, with the
// pixels of a Label each. Words may change without end: when the texture is full it starts over.
class WordSheet {
public:
    float width(const std::string& s) { return word(s).width; }
    float height();
    void draw(const std::string& s, float x, float yTop, Color c);   // the left edge and the top, as Label::draw
    void flush();
private:
    struct Word { float width; int x, y, w, h, left, up; };   // its ink in the sheet, and that in its line: from the left, and the top's height over the bottom
    struct V { float x, y, z, r, g, b, a, s, t; };
    const Word& word(const std::string& s);
    unsigned m_tex = 0;
    int m_side = 0, m_x = 0, m_y = 0, m_row = 0;      // px; where the next word goes, and the height of its row
    unsigned m_gen = 0;                               // the raster generation and size it was made for
    float m_pt = 0;
    std::unordered_map<std::string, Word> m_words;
    std::vector<V> m_v;
};
float hintButtonWidth(int code, bool pad);
void  drawHintButton(int code, bool pad, float x, float yMid, Color c);   // c: the name's; a cap is always white
void  addHintFrame(FillBatch& to, int code, bool pad, float x, float yMid);   // a key's frame, for a batch of them

// --- Toast (N.5.11) ------------------------------------------------------------------------
// `.eden-toast`, the in-game one-line message: a dark 85% pill with the 2u grey keyline and white
// display-face text, shrink-wrapped to the text and centred near the bottom of the screen, fading
// in and out over 0.2 s. It sits over the world, so it takes the in-game chrome's inverted palette
// (design-system.md, "In-game chrome"). Hud's statusbar draws through one, so every
// `hud->sb->setStatus()` in the engine ("World Saved", "Loading World 47%") is a toast; that is
// also the call a new in-game message should make.
//
// show() with the text already showing only resets the lifetime (no re-raster, no fade restart);
// new text while visible re-rasters without fading back in. seconds >= 1000 never expires (the
// stock statusbar's convention), clear() hides at once. Rasterises in show(), never in render().
class Toast {
public:
    Toast();

    void show(const char* utf8, float seconds);
    void clear();
    void update(float etime);
    void render() const;
    bool visible() const     { return !m_text.empty() && m_life > 0.0f; }
    const std::string& text() const { return m_text; }
    CGRect rect() const;                      // the pill as it will draw, point space
    // UX.8-4: raise the pill by `pts` (point space) for as long as something sits on the bottom edge (the
    // desktop hotbar strip). 0 = as before. Hud sets it every frame it draws.
    static void setLift(float pts);

private:
    Toast(const Toast&);
    Toast& operator=(const Toast&);

    Label       m_label;
    std::string m_text;
    float       m_life, m_age, m_builtU;
};

// --- Button --------------------------------------------------------------------------------
// A RAISED box with a centred chrome label that flips to PRESSED while held. Owns no input
// policy: screens still run the `itouch touches[]` / usage_id claim protocol themselves and call
// hit()/setPressed(), because who may claim a touch is a screen-level decision.
class Button {
public:
    // The face colour; the bevel is the same. CANCEL is a dialog's safe button, INFO and WORLDS the home screen's
    // Get Worlds and My Worlds.
    enum Tone { TONE_DEFAULT, TONE_POSITIVE, TONE_DANGER, TONE_INFO, TONE_CANCEL, TONE_WORLDS };

    Button();
    ~Button();

    void setLabel(const char* text, Txt style = TXT_BTN);
    void setHudLabel(const char* text, float pt);   // Jersey at a stated size: the block picker's page arrows
    void setRect(CGRect r);                   // re-runs the label's wrap against the new width
    // U.1: `.eden-btn--sm` shrink-wrapping. From this call on the button's width is its content
    // (icon + label, measured by Label::width()) plus `padX` pt a side, never under 44 pt, and
    // setRect() keeps only the origin and height it is given. The label stops wrapping. fitWidth()
    // is that width, for a caller that right-aligns before it calls setRect().
    void sizeToFit(float padX = 9.0f);
    float fitWidth() const;
    // FT.9: cap a shrink-wrapped button's width; the label steps its size down (to 70%) to fit. 0 = none.
    void setMaxWidth(float w);
    // Large buttons side by side share one text size: when a label steps down in a button `w` wide, they all do.
    bool stepsDown(float w) const;
    void setSmallText(bool on);
    void setMinWidth(float w);                // a shrink-wrapped button's floor over 44 pt (equal segments); 0 = none
    void setDrop(int pt)     { m_drop = pt; } // the drop shadow: 2 pt, 1 for tiles 2 pt apart
    // U.1: an optional leading icon (UIIcons.h; -1 = none), 14 pt, gap 4 pt, tinted with the label.
    // With no label the icon is centred and sized to the button (a tile).
    void setIcon(int id)     { m_icon = id; }
    void setGlyph(int cell)  { m_glyph = cell; }   // a controller button's picture in the icon's place (padGlyph(); -1 = none)
    CGRect rect() const { return m_rect; }
    void setTone(Tone t)     { m_tone = t; }
    Tone tone() const        { return m_tone; }

    bool pressed() const     { return m_pressed; }
    void setPressed(bool p)  { m_pressed = p; }
    // A disabled button keeps its chrome solid (design-system.md, "Placeholders and disabled
    // controls": a translucent ghost reads as a rendering bug), greys its label, and never hits.
    void setEnabled(bool e)  { m_enabled = e; if (!e) m_pressed = false; }
    bool enabled() const     { return m_enabled; }
    // SX.2: display-only greying (label in kTextMuted, chrome unchanged); a muted button still hits.
    void setMuted(bool m)    { m_muted = m; }
    bool hit(float x, float y) const;
    // An optional larger box for hit(), so the art can stay compact while a touch target meets
    // touchFloor(). Zero-sized (the default) means "the drawn rect".
    void setHitRect(CGRect r) { m_hit = r; }
    CGRect hitRect() const    { return m_hit; }

    void render() const;

private:
    void rebuildLabel();
    void putLabel(float maxW = 0.0f);

    Button(const Button&);
    Button& operator=(const Button&);

    Label       m_label;
    std::string m_text;
    CGRect      m_rect, m_hit;
    Txt         m_asked, m_style;             // the style set, and the one that fits
    float       m_hudPt;                      // > 0: setHudLabel()'s size
    bool        m_pressed, m_enabled, m_muted, m_small;
    Tone        m_tone;
    int         m_icon, m_glyph;
    float       m_fitPad;                     // < 0: fixed width (the default); else sizeToFit's padX
    float       m_minW, m_maxW;               // sizeToFit's width limits (0 = none)
    int         m_drop;
};

// The design system's 44pt touch floor (`pointer: coarse` in the CSS). It raises the HIT BOX,
// not the art (design-system.md, "Touch floor"): touchFloor() is 44 OS points (iOS pt, macOS pt)
// in engine points while the input profile is touch (I.3: ~36 on an iPhone 16, ~24 on an iPad Air 2,
// 44 headless or at 1:1), and 0 otherwise, so a desktop screen can be as dense as its pointer
// allows. kTouchFloor is the 44 itself, for a caller that needs the number regardless of profile.
extern const float kTouchFloor;
float touchFloor();

// --- Size tokens (menus only; the HUD keeps its sizes) --------------------------------------------
// Every token is a fixed number of OS points on every device and window, times the UI scale setting on a
// pointer. Only the list row differs by input: 36 on touch, 30 with a mouse. Values: docs/ui.md "Density".
enum Tok { TOK_BAR, TOK_BAR_BTN, TOK_BTN, TOK_BTN_L, TOK_FIELD, TOK_ROW, TOK_GUTTER, TOK_MARGIN, TOK_INSET };
float osPt(float pt);                  // OS points -> engine points, times the menu scale
float keyline(float pt);               // osPt() rounded to whole device pixels, at least one: a border or shadow
float tok(Tok t);                      // a control's drawn size, engine points
float txt(Txt t);                      // a style's size (ascender to descender), engine points
float textPt(float designU, int face); // HUD text: du(designU), floored at 12 (body) / 15 (display) OS pt
CGRect hitFor(CGRect art);             // art grown, centred, to touchFloor() in both axes; art itself on a pointer
void splitHits(CGRect* hits, int n);   // hit rects that overlap meet at the middle of the overlap

// I.2: the rect UI may anchor to (point space, y up): the screen less the safe-area insets (the
// Dynamic Island, rounded corners, the home bar), the whole screen where there are none. The
// world still renders full-bleed; edge-anchored HUD chrome and full-screen panels use this.
CGRect safeRect();
// Where a menu's window goes: the safe rect, less the controller's hint bar while a pad is in use.
CGRect menuRect();

// I.3: --fit-selftest. While recording, every kit control's render() logs its drawn rect (the
// recorder clears on each call to debugRecordControls). debugControlsOutside() counts the logged
// rects not inside `sr` (a rect equal to one in `excused` is skipped), names up to six in `buf`, and
// reports how many were logged in `total`.
void debugRecordControls(bool on);
void debugDropRecorded();   // a modal scrim covers everything drawn so far: forget its controls and text
int  debugControlsOutside(CGRect sr, char* buf, int cap, int* total, const std::vector<CGRect>& excused);
// UX.2: the number of leaf-control pairs (button/toggle/slider/field) that overlap each other.
int  debugControlsOverlap(char* buf, int cap, const std::vector<CGRect>& excused);
// UI.4b: the density gates. While debugRecordControls is on, every Label::draw records face + asked
// size, and every tappable control its art and hit rect.
// Text lines asked below the floor (textFloorOs); `total` = lines recorded.
int  debugTextUnderFloor(char* buf, int cap, int* total);
// Tappables whose hit is under touchFloor() on an axis or outside `safe`, or overlapping another hit
// by more than 1 pt (one inside the other excused). Touch only (0 on a pointer).
int  debugHitsBad(CGRect safe, char* buf, int cap, int* total, const std::vector<CGRect>& excused);
// Buttons / tabs / fields drawn taller than tok(TOK_BTN / TOK_FIELD) + 1 pt. Touch only.
int  debugChromeOverToken(char* buf, int cap, int* total);
// UI.2: --fit-selftest's density leg. Labels re-rastered for a stale generation, and line blits drawn
// at a density other than the live one (must stay 0), since the last reset. debugNoReraster(true) is
// the gate's mutant: stale labels keep their old raster.
void debugRasterStats(int* rerasters, int* staleBlits, bool reset);
void debugNoReraster(bool on);

// --- Focus + hover (UX.7) -------------------------------------------------------------------
// KEYBOARD FOCUS. One focused control per screen, with no per-screen list to maintain: every kit
// control's render() registers itself (rect + kind), so the focus order is whatever the screen drew
// last frame, sorted top-to-bottom then left-to-right. A screen opts in with ONE call at the top of
// its render(): Focus::screen(this, &defaultButton). The LAST screen() call of a frame wins (painter's
// order: a dialog over a screen, Settings over the pause column), and controls drawn under another
// owner are neither focusable nor hovered.
//
//   Tab / Shift-Tab   next / previous stop. A list's rows, a TabRail and an IconRail are ONE stop each
//                     (entered at the selected member).
//   arrows            the nearest control that way. Inside a list, Up/Down also SELECT the row and
//                     scroll at the edge; Left/Right on a Slider changes its value.
//   Return            a focused button; otherwise the screen's default button (Play/Join/Save/OK).
//   Space             the focused control.
//   Escape            not Focus's: the back chain (Input_native.cpp) keeps it.
//
// A CONTROLLER feeds the same keys: D-pad or left stick = the arrows, A = Space, LB / RB = K_PREVTAB / K_NEXTTAB (the
// screen's topmost tab strip), X = K_SECOND (what the screen named with hint()). It never uses Return, so A can't press
// what is not highlighted.
//
// ACTIVATION IS A SYNTHETIC TAP on the control's rect (eden_input_pointer_event, like the HUD keys in
// Input_native.cpp), so a screen's own claim protocol runs unchanged and there is no second action
// path to keep in step. A list scrolls through its ScrollView; a control cut off by the list's edge is
// scrolled into view before it takes the focus.
//
// The 2u ring (--eden-green-700, 2u outside the control; inside a list row) shows only after a
// navigation key and goes at the next click or touch (`:focus-visible`). HOVER is a TINT wash drawn
// in each control's render() while the mouse pointer (eden_ui_pointer) is inside its hit box and no
// button is down. On the touch input profile (touchFloor() > 0) there is no ring, no tint, and the
// keys are not consumed. A controller in use (eden_pad_in_use()) has the ring on every profile, from the
// moment a screen opens.
class Button;
class ScrollView;
namespace Focus {
    enum Key { K_TAB = 1, K_BACKTAB, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_RETURN, K_SPACE, K_POINTER, K_PREVTAB, K_NEXTTAB, K_SECOND };
    // A menu's fixed controller buttons, for hint(): SDL_GamepadButton's numbers (Input_native.cpp asserts them) and EDEN_PAD_LT / RT.
    enum PadButton { PAD_A = 0, PAD_B, PAD_X, PAD_Y, PAD_LB = 9, PAD_RB, PAD_LEFT = 13, PAD_RIGHT, PAD_LT = 64, PAD_RT };

    // keys == false: hover only (the Console, whose code field owns Tab and the arrows); a controller still navigates.
    // `first`: where a controller's highlight starts, if not on the default button (a confirm's Cancel).
    void screen(const void* owner, const Button* defaultButton = 0, bool keys = true, const void* first = 0);
    // After screen(): Left / Right the screen may take itself (a picker's page edge). `obj` = the highlighted control;
    // true = handled, the highlight is not moved.
    void sideways(bool (*fn)(int key, const void* obj));
    const void* focused();   // the highlighted control's obj, NULL = none
    // THE HINT BAR, a line of button pictures while a pad is in use. A, B and LB / RB are worked out from what the
    // screen draws; after screen(), a screen adds its own or renames those (label NULL = not on this screen). With
    // `press`, X taps that control, and the hint shows only while the control can be pressed. PAD_LB names LB and RB together.
    void hint(int code, const char* label, const void* press = 0);
    void hintsUnder(CGRect panel);   // the bar goes under this panel, not at the bottom of the screen (over play)
    void drawHints();                // once, after everything else is drawn
    CGRect hintBar();                // where the last frame drew it, zero-sized = it did not
    // The same owner now shows something else (another tab, a page, the next dialog): a controller's highlight starts
    // over, on the control in `at` (the row that opened the page it came back from) or at the top. On a tab it stays.
    void restart(const void* owner, const CGRect* at = 0);
    // A control a screen draws itself that acts when pressed (row() is selected on arrival). Before its text.
    // inset false: the ring goes round r, for a control with room beside it (a picker's cell).
    void button(const void* obj, CGRect r, bool inset = true);
    // A row a screen draws itself (the server list): registers it like a ListRow and draws its hover
    // tint and focus ring. Call it after the row's own background, before its text.
    void row(const void* obj, int sub, CGRect r, bool selected);

    void ownSounds();        // after screen(): this screen plays its own button sounds (the HUD's)
    void clickSounds();      // once a tick, before any screen reads the touches: the menus' button and toggle sounds
    void frame();            // once a frame, after the event pump and before World::update
    bool key(int k);         // true = consumed. K_POINTER (a click or touch began) hides the ring.
    bool live();             // a keys screen drew last frame, on a pointer profile or with a pad in use
    bool scrolls();          // the screen has a list or text with more to show (the right stick's)

    // --ui-selftest.
    bool focusedRect(CGRect* r);   // the focused control's rect; false = nothing focused
    bool ringShown();
    int  stops();                  // Tab stops on the current screen
    struct DebugItem { const void* obj; int sub; bool slider; CGRect r; };
    bool debugFocused(DebugItem* out);
    std::string debugHints();      // the bar's hints: "0:Select 1:Back 9+10:Tabs"
    void debugItems(std::vector<DebugItem>* out);   // every control the keys can reach right now
    void debugCounts(int* rings, int* hovers, bool reset);   // ring / tint draws since the last reset
}

// --- Toggle (Stage 5.4, U.1) ---------------------------------------------------------------
// The stock on/off art (media/menu_text/ipad~menu_on.png, ipad~menu_off.png): a split pill, lime
// left half when on, grey right half when off. Same input contract as Button: the screen claims the
// touch and calls hit(); the toggle never reads Input itself. designW()/designH() are its size in
// points (85x25), for a screen that lays one out. MUTED is for a dependent row
// whose parent is off: the pill is washed toward white, still opaque (a translucent ghost reads as
// a rendering bug). Muting is display-only: a muted toggle still holds and reports its value, and
// whether it still hits is the screen's call.
class Toggle {
public:
    Toggle();

    static float designW();
    static float designH();

    void setRect(CGRect r)   { m_rect = r; }
    CGRect rect() const      { return m_rect; }
    bool on() const          { return m_on; }
    void setOn(bool v)       { m_on = v; }
    void setMuted(bool m)    { m_muted = m; }
    bool muted() const       { return m_muted; }
    bool hit(float x, float y) const;
    void setHitRect(CGRect r) { m_hit = r; }  // as Button::setHitRect

    void render() const;

private:
    CGRect m_rect, m_hit;
    bool   m_on, m_muted;
};

// --- Slider (Stage 5.4) --------------------------------------------------------------------
// A SUNKEN 10 pt track, amber up to a RAISED 14x20 pt thumb with three grip lines. The rect
// is the whole hit box — the track is centred in it vertically, so the box can sit at the touch
// floor while the art stays the CSS size. The value snaps to `step` from `min`.
//
// Drag protocol, for a screen that owns the touch: beginDrag(x) on the down edge (it jumps the
// thumb to the finger, as a native range input does), dragTo(x) every frame the touch is held,
// endDrag() on release. Both return true only when the SNAPPED value changed, so a screen that
// commits on true writes once per step, not once per frame.
class Slider {
public:
    Slider();

    void setRange(float minV, float maxV, float step);
    void setValue(float v);                   // clamps + snaps
    float value() const      { return m_value; }

    void setRect(CGRect r)   { m_rect = r; }
    CGRect rect() const      { return m_rect; }
    bool hit(float x, float y) const;
    void setHitRect(CGRect r) { m_hit = r; }  // as Button::setHitRect; drags still map on rect()
    void setNotches(bool n)  { m_notches = n; }   // a mark on the track at each step

    bool beginDrag(float x);
    bool dragTo(float x);
    void endDrag()           { m_dragging = false; }
    bool dragging() const    { return m_dragging; }

    void render() const;

private:
    float snap(float v) const;
    float valueAt(float x) const;
    CGRect thumbRect() const;

    CGRect m_rect, m_hit;
    float  m_min, m_max, m_step, m_value;
    bool   m_dragging, m_notches;
};

// --- ListRow (Stage 5.6) -------------------------------------------------------------------
// `.eden-listrow--selectable`: one entry in a list that is itself the control (a world in the
// main menu). Drawn on a CONTENT surface: no face of its own, a 1 pt divider under it unless it
// is the last row, and when selected the design system's TINT, a light lime wash
// (design-system.md, "Selection is a tint, not a fill"). The title is the
// display face, left-aligned and vertically centred. Same input contract as Button.
class ListRow {
public:
    ListRow();

    void setTitle(const char* utf8);   // a texture upload: call on change, not per frame
    // I.5: a right-aligned body-face detail (a publish date), drawn only when it fits beside the
    // title. A texture upload like setTitle. Empty clears it.
    void setDetail(const char* utf8);
    // MB.9: badges at the row's right edge, drawn before the detail: "EXP" (orange) and/or "MOD" (blue).
    // A texture upload like setTitle: call on change.
    void setBadges(bool exp, bool mod);
    void setRect(CGRect r)   { m_rect = r; }
    CGRect rect() const      { return m_rect; }
    void setSelected(bool s) { m_selected = s; }
    bool selected() const    { return m_selected; }
    void setLast(bool l)     { m_last = l; }      // the last row draws no separator
    bool hit(float x, float y) const;

    void render() const;

private:
    ListRow(const ListRow&);
    ListRow& operator=(const ListRow&);

    Label  m_title, m_detail, m_chip[2];
    bool   m_chipOn[2];
    CGRect m_rect;
    bool   m_selected, m_last;
};

// --- ScrollView (Stage 5.6, UI.23) ---------------------------------------------------------
// A vertical list's scroll model, in points: offset() is how far the content has moved up, from 0 to
// maxOffset(), where it stops dead. The screen draws rows shownFrom() up to shownTo(), each with its top
// rowOffset(i) under the view's top edge, inside clipTo(the view): the first and the last may be cut off.
// first() and visible() count only the rows that show whole.
//
// Ways to scroll, each a pure function of the pointer positions and times the screen hands it:
//   - drag the CONTENT: beginContentDrag(y) on the down edge, contentDragTo(y) while held; it reports true
//     once the finger has travelled far enough to be a scroll rather than a tap, and from then on the
//     content follows it and the screen selects nothing on release. endDrag() lets it glide on: the speed of
//     the last tenth of a second, dying away in update(). A touch that lands on a glide stops it and is a
//     scroll from the start, so it presses nothing: test gliding() before beginContentDrag() where a press
//     shows on the down edge;
//   - drag the THUMB, or tap the TRACK to page (barBegin / barDragTo): with a mouse. On touch the bar's
//     rect has no width (barColumn()) and render() draws a thin marker while the list moves instead;
//   - scrollBy(n): n rows, whole or not (the mouse wheel); setFirst / ensureVisible.
// Call update(etime) once a frame. The bar is SUNKEN track + small RAISED thumb, the slider's parts stood on
// end; when everything fits, the track stays and the thumb fills it.
//
// Rows are all one height (setRows) or each its own (setRowHeights, from built labels, never estimates).
// When the heights change under a scrolled list (a resize) the row at the top stays there.
class ScrollView {
public:
    ScrollView();
    ~ScrollView();

    void setRows(int total, float pitch, float viewH);
    void setRowHeights(const float* heights, int n, float viewH);
    int   total() const      { return m_total; }
    float offset() const     { return m_off; }
    float maxOffset() const;
    bool  atEnd() const      { return m_off >= maxOffset() - 0.5f; }
    int   shownFrom() const;                 // rows [shownFrom, shownTo) show, whole or in part
    int   shownTo() const;
    float rowOffset(int index) const;        // points from the view's top edge down to index's (< 0: above it)
    int   first() const;                     // the top row that shows whole (the top row, when none does)
    int   visible() const;                   // whole rows from there, at least 1
    bool  wholeRow(int index) const;

    bool setOffset(float points);            // these four clamp, end a glide, and say whether anything moved
    bool scrollPoints(float points)          { return setOffset(m_off + points); }
    bool scrollBy(float rows);
    bool setFirst(int index);                // index at the top
    void ensureVisible(int index);           // the least distance that shows all of `index`

    void setBarRect(CGRect r)  { m_bar = r; }
    CGRect barRect() const     { return m_bar; }

    bool hitBar(float x, float y) const;
    bool barBegin(float y);                  // on the thumb: grab it; on the track: page toward y
    bool barDragTo(float y);                 // while the thumb is held
    void beginContentDrag(float y);
    bool contentDragTo(float y);             // true while the touch is a scroll (see above)
    bool scrolling() const   { return m_contentScrolling; }
    void endDrag();                          // the touch went up: glide
    void stop();                             // no drag, no glide (the screen closed, its touches were cancelled)

    void update(float etime);
    bool gliding() const     { return m_vel != 0.0f; }

    void render() const;

private:
    ScrollView(const ScrollView&);
    ScrollView& operator=(const ScrollView&);
    CGRect thumbIn(CGRect track, float minLen) const;
    float  rowTop(int i) const { return m_tops.empty() ? i * m_pitch : m_tops[(size_t)i]; }
    float  contentH() const    { return m_total > 0 ? rowTop(m_total) : 0.0f; }
    bool   move(float to);                   // clamped; keeps the glide

    struct Sample { float t, off; };
    CGRect m_bar;
    float  m_pitch, m_viewH, m_off, m_vel;   // m_vel: points a second, 0 = at rest
    int    m_total;
    std::vector<float> m_tops;               // total + 1 row tops; empty = every row is m_pitch tall
    bool   m_thumbDrag, m_contentDrag, m_contentScrolling;
    float  m_dragY0, m_dragOff0;             // the pointer and the offset the drag counts from
    float  m_clock;                          // seconds since the drag began
    std::vector<Sample> m_samples;           // the drag's last tenth of a second
    float  m_marker;                         // seconds the touch marker still shows
};

// --- TabRail (Stage 5.9) -------------------------------------------------------------------
// A horizontal row of tab tiles: RAISED buttons, the selected one PRESSED (design-system.md:
// "pressed == selected" is the whole segmented-control mechanic). The web's `.eden-tabrail` is the
// settings screen's VERTICAL icon rail; this is its sibling for a screen whose tabs are a few words
// (the world browser's sources): a segmented control. Equal-width tiles 2 pt apart in a 1 pt frame, which is as wide
// as the rect and stands 3 pt above and below it (the rect's height is the tiles'). Same input contract as
// Button: the screen claims the touch, calls hit() on the down edge and setHeld() while it is down.
#define GLW_MAX_TABS 8   // K.7-3a: a script menu has up to 8 tabs
class TabRail {
public:
    TabRail();

    void setTabs(const char* const* labels, int n);   // texture uploads: call once
    void setRect(CGRect r);
    CGRect rect() const          { return m_rect; }
    int  count() const           { return m_n; }
    void setSelected(int i)      { m_sel = i; }       // -1 = none (e.g. a search is showing)
    int  selected() const        { return m_sel; }
    void setHeld(int i)          { m_held = i; }      // the tile under a held touch, -1 none
    void setBarHits();                                // titlebarHit()
    int  hit(float x, float y) const;                 // tile index, or -1
    CGRect tabRect(int i) const;

    void render() const;

private:
    TabRail(const TabRail&);
    TabRail& operator=(const TabRail&);

    Button m_tabs[GLW_MAX_TABS];
    int    m_n, m_sel, m_held;
    CGRect m_rect;
};

// --- IconRail (U.1) ------------------------------------------------------------------------
// `.eden-tabrail`: the settings screen's VERTICAL rail of square icon tiles in a 1 pt
// frame — RAISED tiles, the selected one PRESSED, 2 pt apart inside 3 pt padding. Tiles are as wide
// as the rect less its padding (44 pt in a 50 pt rail). No count cap: a rail with more tiles than fit
// scrolls (wheel over it, a touch drag — no visible bar, as in the CSS), and the tile cut off at its edge
// says there are more. A DISABLED
// tile draws a muted icon on its raised face and never hits (New World's not-yet-offered entries).
// Same input contract as Button: the screen claims the touch, hit() on the down edge, setHeld()
// while it is down; it starts a drag with beginDrag() and stops treating the touch as a tap once
// dragTo() reports a scroll.
class IconRail {
public:
    IconRail();

    void setTiles(const int* icons, int n);           // UIIcons.h ids; resets enabled + scroll
    int  count() const           { return (int)m_icons.size(); }
    void setEnabled(int i, bool e);
    bool enabled(int i) const;
    void setRect(CGRect r);
    CGRect rect() const          { return m_rect; }
    static float designW();                           // one tile + the padding

    void setSelected(int i)      { m_sel = i; }       // -1 = none
    int  selected() const        { return m_sel; }
    void setHeld(int i)          { m_held = i; }
    int  hit(float x, float y) const;                 // an enabled tile where it shows, or -1
    bool hitRail(float x, float y) const;
    CGRect tileRect(int i) const;                     // whole, even when cut off; zero-size when none of i shows

    int  first() const           { return m_scroll.first(); }
    int  visibleTiles() const    { return m_scroll.visible(); }
    bool scrollBy(float tiles)   { return m_scroll.scrollBy(tiles); }
    void update(float etime)     { m_scroll.update(etime); }   // the glide, once a frame
    void ensureVisible(int i)    { m_scroll.ensureVisible(i); }
    void beginDrag(float y)      { m_scroll.beginContentDrag(y); }
    bool dragTo(float y)         { return m_scroll.contentDragTo(y); }
    bool scrolling() const       { return m_scroll.scrolling(); }
    void endDrag()               { m_scroll.endDrag(); }
    void stop()                  { m_scroll.stop(); }

    void render() const;

private:
    IconRail(const IconRail&);
    IconRail& operator=(const IconRail&);
    float tileSize() const;

    std::vector<int>  m_icons;
    std::vector<char> m_enabled;
    int        m_sel, m_held;
    CGRect     m_rect;
    ScrollView m_scroll;
};

// --- RailFrame (U.5) -----------------------------------------------------------------------
// The panel every rail screen shares (Settings, New World, World Properties, the server form): the safe rect
// less TOK_MARGIN, at most 900 pt wide and then centred; a TOK_BAR titlebar; then rail | content | scrollbar.
// Pure arithmetic from SCREEN_*: call it from a per-frame layout.
struct RailFrame {
    CGRect panel;
    CGRect titlebar;     // the bar: Back at its left, actions at its right
    CGRect rail, content, bar;
    float  barBtnH;                            // a titlebar button's art height
    CGRect barButton(float x, float w = 0.0f) const;   // a titlebar button's art rect at x (w 0 = fit its label), centred on the bar
    float  titleY(const Label& title) const;   // the yTop that centres `title` on the titlebar
};
RailFrame railFrame();
// A list's scrollbar column: `pt` wide with a mouse, nothing on touch (the thin marker lies over the list). Its
// gap to the list goes through here too.
float barColumn(float pt);
// A titlebar button's touch target: on touch the hit box grows to the 44pt floor around the art
// (design-system.md, "Touch floor"), on a pointer it is the art.
void titlebarHit(Button& b);
void titlebarHit(TabRail& t);

// --- MenuFrame (UI.5) ----------------------------------------------------------------------
// The panel every list screen shares (Mods, Get Worlds, Multiplayer): the safe rect less TOK_MARGIN, at any
// size; a TOK_BAR titlebar at the top (Back at its left, tabs or title centred, actions at its right: bar
// buttons are TOK_BAR_BTN tall, centred on the bar); the body below it to the panel's inset. Pure arithmetic:
// call it from a per-frame layout.
struct MenuFrame {
    CGRect panel, titlebar, body;
    float  barBtnH;
    CGRect barButton(float x, float w = 0.0f) const;   // a bar button's art rect at x (w 0 = fit its label)
    float  titleY(const Label& title) const;
};
MenuFrame menuFrame();
// The space to leave under a control of art height `artH` before the next one: TOK_GUTTER, or on touch
// what keeps its 44 pt hit box off the next control's (the pitch rule).
float tokGapBelow(float artH);
// The same between two stacked controls that both grow a hit box: TOK_GUTTER, or on touch `touchFloor() - artH`
// (their centres a full floor apart, so neither hit box shrinks).
float tokGapBetween(float artH);
// UI.5: one row of tappables (and optionally a text field beside them): each hit box grown to the touch
// floor, neighbours' overlaps split at the middle (splitHits), then set. No-op on a pointer.
class TextField;
// `row`: the list row they sit in; the hits are then exactly as tall as it.
void spreadHits(const std::vector<Button*>& bs, TextField* field = 0, const CGRect* row = 0);

// --- TwoLineRow (U.1) ----------------------------------------------------------------------
// The reference's settings row on the one white CONTENT surface: a display-face title over a
// body-face hint that wraps to as many lines as it needs, a hairline under it unless it is the
// last row, an optional left indent (a dependent row), and a muted palette (its parent is off).
// The CONTROL is the caller's: the row reserves a right-hand column `controlW` wide, never draws
// into it, and hands back where a control of a given size sits (controlRect) — right-aligned and
// vertically centred. height() comes from the BUILT labels, which is what a variable-height
// ScrollView must be given.
//
// build() is a texture upload per line, so it rebuilds only when an argument changed: calling it
// from a per-frame layout is cheap, but call it on tab switch / resize anyway.
class TwoLineRow {
public:
    TwoLineRow();

    // Points throughout. `width` is the row's full width (the content rect's); `ctlH` floors
    // the height so the control fits inside the row's padding. A row is at least TOK_ROW tall; a one-line
    // hint fits in that, a wrapped one makes the row taller.
    void build(const char* title, const char* hint, float width, float controlW, float ctlH,
               float indent = 0.0f);
    void setFixed(float width, float height);   // an empty row exactly this tall: its owner draws it
    float height() const     { return m_height; }

    void setOrigin(float x, float yTop) { m_x = x; m_yTop = yTop; }   // the row's top-left
    CGRect rect() const;
    CGRect controlRect(float w, float h, float right = 8.0f) const;   // `right`: OS points to the row's right edge
    bool hit(float x, float y) const;

    void setMuted(bool m)    { m_muted = m; }
    bool muted() const       { return m_muted; }
    void setLast(bool l)     { m_last = l; }
    // MP.6: a form's validation hint (red: the reason Save is off; amber: a warning). kText by default.
    void setHintColor(Color c) { m_hintColor = c; }

    void render() const;

private:
    TwoLineRow(const TwoLineRow&);
    TwoLineRow& operator=(const TwoLineRow&);
    float titleHeight() const;
    float textHeight() const;

    Label       m_title, m_hint;
    std::string m_titleText, m_hintText;
    float       m_width, m_controlW, m_ctlH, m_indent;
    float       m_height, m_x, m_yTop;
    bool        m_muted, m_last;
    Color       m_hintColor;
};

// --- RowList (K.7-2b, UI.7) ----------------------------------------------------------------
// A data-driven page of rows: a scrolling list of TwoLineRows, each with the kit control its Kind needs,
// inside a content rect with a ScrollView bar. The rows are the owner's data (setRows); the list owns
// widgets, layout, scrolling and touches, and reports what the player changed through takeChange() (the
// Row already holds the new value). Settings (and its sub-pages), the Keys tab, New World, World Properties
// and a script's menus all stand on it, so a token (row padding, hit rect, text floor) lands once.
//
// Touch protocol, from the screen's own touch loop (it owns usage ids): touchDown on the down edge (true =
// the list took the touch), touchHeld every frame it is down, touchUp on release (a tap acts there, a drag
// that scrolled or moved a slider does not). Tap = the row's control: toggle flips,
// a segment picks its option, the text button reports EV_TEXT (the owner opens its prompt), a
// tap on a field row focuses it (on touch anywhere on the row) and any other release blurs the fields.
//
// Kinds. HEADING: the title muted. SECTION: a category header (a grey strip). PARAGRAPH: the hint
// alone. TOGGLE, SLIDER (its readout at the track's left), CHOICE (up to four options that fit are segments and report
// EV_CHOICE; else an arrow row showing the choice, EV_ACTIVATE: the owner shows choicePage()), SEGMENT (one button per option, the
// chosen one pressed), TEXT (a button labelled `text`, EV_TEXT), BUTTON (EV_ACTIVATE; TONE_DANGER when
// `danger`), ITEM (the whole row is the control: an optional leading icon, a right-aligned `detail`;
// `arrow` ends it in an arrow tile: the row opens a page; EV_ACTIVATE), RADIO (the whole row picks it: `on` moves
// here from the other RADIO rows it touches in the list, then EV_CHOICE on this row; nothing when already on), VALUE (read-only `value`, right-aligned, wrapped inside 45 % of the width), FIELD (a
// TextField holding `text`; `detail` non-empty adds a button beside it, EV_ACTIVATE; Return is EV_COMMIT),
// CUSTOM (a reserved box `boxW` x `boxH` u that the owner draws over, through controlRect, after render()).
// `fixedH` > 0 makes the row exactly that tall (u), with no title, hint or hairline: the owner draws it.
// `enabled` = false greys the control and it never hits; `muted` only draws it muted (it still works);
// `child` indents; `hidden` takes the row out of the layout without losing its widget state.
class RowList {
public:
    enum Kind { HEADING, TOGGLE, SLIDER, CHOICE, TEXT, PARAGRAPH, ITEM, BUTTON, SECTION, VALUE, FIELD, SEGMENT, CUSTOM, RADIO };
    struct Row {
        Kind kind;
        std::string title, hint;
        Color hintColor;                        // the hint's ink: a form's error or warning
        bool on;                                // TOGGLE, RADIO
        float min, max, step, value;            // SLIDER (value snapped to step)
        std::string readout;                    // SLIDER: the text at the track's left
        std::vector<std::string> options;       // CHOICE, SEGMENT
        int choice;
        std::string text;                       // TEXT, BUTTON: the button's label; FIELD: the contents
        std::string detail;                     // ITEM: the right-hand text; FIELD: a trailing button's label
        std::string value_text;                 // VALUE
        std::string placeholder;                // FIELD
        int icon;                               // ITEM: a UIIcons.h id, -1 = none
        float pictureH = 0;                     // ITEM: room for a square picture this big in its place, OS points
        unsigned picture = 0;                   // ITEM: the owner's texture (setPicture)
        int glyph;                              // TEXT: a padGlyph() cell drawn instead of `text`, -1 = none
        bool arrow;                             // ITEM
        bool danger;                            // BUTTON
        bool enabled, muted, child, hidden, noRule;
        bool worldName;                         // FIELD: the world-name character rule
        int maxBytes;                           // FIELD
        float trackW, readoutW;                 // SLIDER: OS points (176, 48)
        bool notched;                           // SLIDER over a list of choices: marks at the steps, one EV_SLIDER on release
        float boxW, boxH, fixedH;               // TEXT/BUTTON/CUSTOM width, CUSTOM height, fixedH: u (0 = the default)
        Row() : kind(HEADING), hintColor(kText), on(false), min(0), max(1), step(1), value(0), choice(0), icon(-1), glyph(-1), arrow(false), danger(false),
                enabled(true), muted(false), child(false), hidden(false), noRule(false), worldName(false),
                maxBytes(0), trackW(176), readoutW(48), notched(false), boxW(0), boxH(0), fixedH(0) {}
    };
    enum Event { EV_NONE, EV_TOGGLE, EV_SLIDER, EV_CHOICE, EV_TEXT, EV_ACTIVATE, EV_COMMIT };

    RowList();
    ~RowList();

    // The page a CHOICE row opens: its hint, if any, over one RADIO row per option (option j is row j + rows.size()
    // - options.size()).
    static std::vector<Row> choicePage(const Row& choice);

    void setRows(const std::vector<Row>& rows);    // replaces the list; scrolls to the top
    int  count() const;
    const Row& row(int i) const;
    void setSliderReadout(int i, const std::string& s);   // a texture upload only when it changed
    void setTextLabel(int i, const std::string& s);       // likewise
    void setGlyph(int i, int cell);                       // Row::glyph
    // K.7-3a: replaces row i in place (same kind): its texts, value and enabled; the scroll position stays.
    // A slider's readout is the caller's (setSliderReadout after).
    void setRow(int i, const Row& r);
    // Cheap per-frame syncs from the owner's model (each does nothing when the value is the same, and a slider
    // being dragged keeps its thumb).
    void setPicture(int i, unsigned tex) { if (i >= 0 && i < count()) picture(i) = tex; }
    void setOn(int i, bool on);
    void setValue(int i, float v);
    void setChoice(int i, int c);
    bool dragging(int i) const { return i >= 0 && i == m_dragSlot; }   // a slider under a held touch
    void setMuted(int i, bool m);
    void setHint(int i, const std::string& s);
    void setHintColor(int i, Color c);
    void setHidden(int i, bool h);
    void setText(int i, const std::string& s);            // a FIELD's contents
    void setKeepVisible(CGRect r) { m_keep = r; }         // FIELD: what an on-screen keyboard must not cover
    TextField* field(int i);                              // FIELD rows, else NULL
    const TextField* field(int i) const;
    int  indexOf(const TextField* f) const;
    void blurFields();

    // Per frame, cheap when nothing changed. `content` is the white surface (its rows fill it), `bar` the
    // scrollbar's rect; draws nothing.
    void layout(CGRect content, CGRect bar);
    void render();
    void update(float etime);                             // every frame: the glide; FIELD rows type and report Return as EV_COMMIT

    bool touchDown(int touch, float x, float y);
    void touchHeld(int touch, float x, float y);
    void touchUp(int touch, float x, float y);
    bool owns(int touch) const { return touch == m_scrollTouch || touch == m_dragTouch; }   // a touch this list took
    void cancelTouches();                                  // forget every touch and press (a screen reset)
    bool scrollBy(float rows) { return m_scroll.scrollBy(rows); }
    void setFirst(int k)      { m_scroll.setFirst(k); }
    // The next change the player made since the last call (false = none).
    bool takeChange(int* row, Event* ev);

    // Where row i's control (or its row, for a heading) is, whole even when the list's edge cuts it off; false =
    // none of it shows. What an owner draws there itself goes inside clipTo(contentRect()).
    CGRect contentRect() const { return m_content; }
    bool controlRect(int i, CGRect* r) const;
    bool optionRect(int i, int opt, CGRect* r) const;     // SEGMENT: option opt's button
    bool buttonRect(int i, CGRect* r) const;              // FIELD: the trailing button
    bool rowRect(int i, CGRect* r) const;
    void showRow(int i);                                  // scrolls row i into view (a hidden row does nothing)
    int  visibleRows() const { return m_scroll.visible(); }
    float contentHeight() const { return m_contentH; }    // all the rows, as the last layout() measured them

private:
    RowList(const RowList&);
    RowList& operator=(const RowList&);
    struct Item;
    unsigned& picture(int i);
    bool shown(int i) const;                              // some of item i shows this frame
    int  ord(int i) const { return i >= 0 && i < (int)m_ord.size() ? m_ord[(size_t)i] : -1; }
    void cancelPress();
    void applyState(Item* it);
    void labelButtons(Item* it);

    std::vector<Item*> m_items;
    std::vector<int>   m_vis, m_ord;                      // visible item indexes in order; item -> ordinal or -1
    ScrollView m_scroll;
    CGRect     m_content, m_keep;
    float      m_builtU, m_builtW;
    float      m_contentH = 0;
    float      m_dragFrom;                                // a notched slider's value at the down edge
    int        m_dragSlot, m_dragTouch, m_scrollTouch, m_heldRow, m_heldOpt;
    bool       m_barDrag;
    std::vector<std::pair<int, int> > m_changes;
};

// `.eden-progress` (Stage 5.9): a SUNKEN track with the lime 12% fill growing from the left.
// `frac` is clamped to 0..1; a negative value draws an indeterminate bar (a third-width block that
// moves with `phase`, any increasing number — the caller's clock).
void progressBar(CGRect r, float frac, float phase = 0.0f);

// --- TextField (N.4.5) ---------------------------------------------------------------------
// `.eden-field`: a SUNKEN white well with left-aligned text. The engine's first text entry since
// the stock game's iOS-only keyboard.
//
// INPUT comes from the platform text-input seam (eden_text_input_* below), not from Input's
// touches: focus() starts the platform's text input (SDL_StartTextInput on native, which is what
// raises the system keyboard on iOS), blur() stops it, and update() drains what was typed. One
// field holds focus at a time; focusing another blurs the first.
//
// THE CARET IS A GLYPH, rasterised as part of the label ("name|"), so it sits right after the last
// glyph by construction. Editing is therefore at the end only — type and backspace — which is
// the whole of what renaming a world needs.
class TextField {
public:
    enum Event { EV_NONE, EV_CHANGED, EV_COMMIT, EV_CANCEL, EV_BLURRED };

    TextField();
    ~TextField();

    void setRect(CGRect r);
    CGRect rect() const      { return m_rect; }
    // UI.4b: as Button::setHitRect: the art stays token-sized, the hit reaches touchFloor().
    void setHitRect(CGRect r) { m_hit = r; }
    // What an on-screen keyboard must not cover while this field is focused, the field included —
    // a dialog passes its whole panel so its buttons stay reachable (T.B1, 2026-10-08). Zero-size
    // (the default) means just the field.
    void setKeepVisible(CGRect r);
    // D.4b: n > 1 makes the field multi-line -- the text wraps to the field's width, top-aligned,
    // and scrolls to keep the caret's line visible. Return still commits (a command-block script
    // separates statements with ';', not newlines). heightForLines() is the rect height n needs.
    void setLines(int n);
    int lines() const        { return m_lines; }
    float heightForLines(int n) const;
    void setText(const char* utf8);
    const std::string& text() const { return m_text; }
    void setPlaceholder(const char* utf8);
    // Bytes, not characters: the limit that matters is the storage it lands in
    // (WorldFileHeader::name is char[50]). A multi-byte character is never split.
    void setMaxBytes(int n)  { m_maxBytes = n; }
    // FT.3: stock's world-name rule -- typed/pasted input keeps only A-Z a-z 0-9 space '. setText() is
    // not filtered, so an existing name with other characters still shows and can be kept.
    void setWorldNameOnly(bool b) { m_nameOnly = b; }
    // C.4: a code field (the Console) starts text input through eden_text_input_start_code() --
    // no autocorrect, no autocapitalisation -- and keeps the Tab / Up / Down key bytes for the
    // screen (takeKey()). Other fields keep the defaults and drop those bytes.
    void setCodeMode(bool on) { m_code = on; }
    // MP.6 (UI plan U12): the keyboard kind for a non-code field -- EDEN_TEXT_KIND_USERNAME (an
    // address, a player name: no autocorrect) or EDEN_TEXT_KIND_PASSWORD. Code mode wins.
    void setKind(int kind)   { m_kind = kind; }
    // MP.6: a secure field draws one '*' per character (never rasterising the text); text()
    // still answers the real string. Sets the password kind.
    void setSecure(bool on)  { m_secure = on; if (on) m_kind = 3 /* EDEN_TEXT_KIND_PASSWORD */; rebuild(); }
    bool secure() const      { return m_secure; }
    // What the label was last built from: the bullets for a secure field (the harness's check
    // that the raster never holds the password).
    const std::string& shownText() const { return m_shown; }
    // The next Tab / Up / Down byte (EDEN_TEXT_KEY_*) seen by this frame's update(), 0 when none.
    // Keys not taken are dropped at the next update().
    int  takeKey();

    bool hit(float x, float y) const;
    void focus();
    void blur();
    bool focused() const;

    // Call once per frame while the field is on screen. Return / the keyboard's Done is
    // EV_COMMIT, Escape is EV_CANCEL. EV_BLURRED is the platform ending text input on its own —
    // the iOS keyboard dismissed — which keeps the text and leaves the decision to the screen
    // (a dialog stays up; tapping the field again re-raises the keyboard). All three blur.
    Event update();
    void render() const;

private:
    TextField(const TextField&);
    TextField& operator=(const TextField&);
    void rebuild();
    void announce() const;
    bool applyInput(const char* bytes, int n, Event* ev);

    CGRect      m_rect, m_keep, m_hit;
    float       m_pt;
    int         m_maxBytes;
    bool        m_nameOnly = false;
    int         m_lines;
    std::string m_text, m_placeholder;
    Label       m_label;
    bool        m_showingPlaceholder;
    bool        m_code;
    bool        m_secure;
    int         m_kind;
    std::string m_shown;
    std::string m_pend;          // the head of a UTF-8 character cut by the take buffer; completed by the next take
    std::string m_keys;          // code mode: this frame's Tab / Up / Down bytes, oldest first
};

// The "Eden CE 0.1" tag in the top-left corner of the main menu and the in-game HUD (beta-Minecraft
// style). The string is EMOD_VERSION_STRING from the repo-root VERSION.txt file (native/CMakeLists.txt).
// Rasterises lazily on the first call and again when the UI scale changes; call it inside a
// Graphics::prepareMenu()/beginHud() pass.
void drawVersionTag(float xOffset = 0.0f);   // UX.3: xOffset (points) moves it right of the HUD's corner buttons

}  // namespace GLW

// The platform text-input seam (N.4.5). Native: port/src/seam/Input_native.cpp (SDL text input,
// the system keyboard on iOS). A screen checks available() before offering an editable field. The rect is POINT space, y up, and only positions the IME / keyboard.
// take() drains typed UTF-8; editing keys arrive inline as '\b' (backspace), '\r' (return/done)
// and 0x1b (escape). C.4 adds three more for a hardware keyboard: Tab, Up and Down (below); a
// field that is not in code mode drops them like any other control byte.
#define EDEN_TEXT_KEY_TAB   0x09
#define EDEN_TEXT_KEY_UP    0x11
#define EDEN_TEXT_KEY_DOWN  0x12
#define EDEN_TEXT_KEY_BACKTAB 0x13   // UX.7: Shift-Tab (a code field reads it as Tab)
// MP.6: eden_text_input_start_kind()'s kinds.
#define EDEN_TEXT_KIND_PLAIN    0
#define EDEN_TEXT_KIND_CODE     1
#define EDEN_TEXT_KIND_USERNAME 2
#define EDEN_TEXT_KIND_PASSWORD 3
extern "C" {
// The raster seam's face switch (2026-10-05): 0 = body, 1 = display (Jersey 10). Sticky; Label
// sets it around its own rasters and puts it back to 0. Native: TextRaster_native.cpp (bundled
// Jersey10-Regular.ttf via stb_truetype, falling back to the body face).
void eden_text_raster_set_face(int face);
// N.5.11: the advance width of `utf8` in pixels at `fontPx`, in the face set above; 0 = can't
// measure (no font). In TextRaster_native.cpp.
float eden_text_raster_measure(const char* utf8, float fontPx);
int  eden_text_input_available(void);
void eden_text_input_start(float x, float y, float w, float h);
void eden_text_input_stop(void);
int  eden_text_input_active(void);
int  eden_text_input_take(char* buf, int cap);
// T.B1: the region to keep clear of an on-screen keyboard (point space, y up), set before
// eden_text_input_start(); zero-size = only the field. A phone folds it into the area that is
// lifted above the keyboard by; desktops ignore it so the IME still anchors on the field.
void eden_text_input_keep_visible(float x, float y, float w, float h);
void eden_text_input_clamp_keep(float fy, float fh, float* ky, float* kh);   // FT.6
// C.4: eden_text_input_start() for code -- the system keyboard comes up with autocorrect and
// autocapitalisation off (SDL_StartTextInputWithProperties). Desktops: the same as start().
void eden_text_input_start_code(float x, float y, float w, float h);
// MP.6 (UI plan U12): start() with a keyboard kind (EDEN_TEXT_KIND_*): username = no autocorrect or
// capitalisation, password = the hidden secure keyboard (SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN).
// start_code() is kind 1. Desktops: the same as start().
void eden_text_input_start_kind(int kind, float x, float y, float w, float h);
// C.4: the top edge of the on-screen keyboard in point space (y up), so a screen can lay itself
// out above it. 0 = no on-screen keyboard over the window (always, on desktops); -1 = text input
// started and a keyboard is expected but its frame is not known yet (lay out somewhere no keyboard
// can cover). iOS: a UIKeyboardWillChangeFrameNotification observer (IOSKeyboard_native.mm); Android: EmodActivity.
float eden_text_input_keyboard_top(void);
// Stage 5.6: mouse-wheel notches the platform saw while NOT in mouse-look, positive = away from
// the user (scroll up), drained by the call. In Input_native.cpp.
int  eden_ui_take_wheel(void);
// UI.23: the same, a trackpad's fraction of a notch included: what a ScrollView's scrollBy() takes.
float eden_ui_take_scroll(void);
// UX.7: the mouse pointer for hover, point space y up. 1 = a mouse is over the window with the cursor
// free and no button down; 0 = no pointer (mouse-look, a finger was the last input, the cursor left).
int  eden_ui_pointer(float* x, float* y);
// UX.7: Input_native.cpp's entry points to GLW::Focus (key() and frame()).
int  eden_ui_focus_key(int key);
void eden_ui_focus_frame(void);
}

#endif
