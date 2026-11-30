//
//  GLWidgetsTextField.cpp
//  TextField.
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
// --- TextField -----------------------------------------------------------------------------

TextField::TextField() : m_pt(16.0f), m_maxBytes(49), m_lines(1), m_showingPlaceholder(false), m_code(false),
                         m_secure(false), m_kind(EDEN_TEXT_KIND_PLAIN) {
    m_rect = CGRectMake(0, 0, 0, 0);
    m_keep = CGRectMake(0, 0, 0, 0);
    m_hit = CGRectMake(0, 0, 0, 0);
}

// Tells the platform where the field is, and what else the keyboard must leave visible.
void TextField::announce() const {
    eden_text_input_keep_visible(m_keep.origin.x, m_keep.origin.y, m_keep.size.width, m_keep.size.height);
    if (m_code) eden_text_input_start_code(m_rect.origin.x, m_rect.origin.y, m_rect.size.width, m_rect.size.height);
    else if (m_kind != EDEN_TEXT_KIND_PLAIN)
        eden_text_input_start_kind(m_kind, m_rect.origin.x, m_rect.origin.y, m_rect.size.width, m_rect.size.height);
    else        eden_text_input_start(m_rect.origin.x, m_rect.origin.y, m_rect.size.width, m_rect.size.height);
}

TextField::~TextField() { if (s_focused == this) blur(); }

void TextField::rebuild() {
    std::string shown;
    if (m_secure) {   // MP.6: one '*' per UTF-8 code point (the raster is ASCII-only, so no bullet
                      // glyph); the text itself is never rasterised
        for (size_t i = 0; i < m_text.size(); ++i)
            if (((unsigned char)m_text[i] & 0xC0) != 0x80) shown += '*';
    } else shown = m_text;
    m_showingPlaceholder = false;
    if (focused()) shown += "|";
    else if (shown.empty() && !m_placeholder.empty()) { shown = m_placeholder; m_showingPlaceholder = true; }
    m_shown = shown;
    if (shown.empty()) { m_label.clear(); return; }
    // FT.10: Rubik (the body face), sized to read like the old Jersey pt, with a tight line pitch.
    const float pt = m_pt / 1.28f;
    m_label.setLead(1.15f);
    if (m_lines > 1 && m_rect.size.width > du(12)) {
        m_label.set(shown.c_str(), pt, UITextAlignmentLeft, m_rect.size.width - du(12), FACE_BODY, m_lines);
        return;
    }
    m_label.set(shown.c_str(), pt, UITextAlignmentLeft, 0.0f, FACE_BODY);
    // One line never shrinks or overflows: past the field's width the head is dropped so the caret
    // end stays visible. (An over-long raster used to exceed the texture cap and get squashed
    // smaller with every character typed.)
    const float avail = m_rect.size.width - du(12);
    for (int i = 0; i < 4 && avail > 0 && m_label.width() > avail && shown.size() > 1; i++) {
        size_t cut = (size_t)((float)shown.size() * (1.0f - avail / m_label.width())) + 1;
        if (cut >= shown.size()) cut = shown.size() - 1;
        while (cut < shown.size() - 1 && ((unsigned char)shown[cut] & 0xC0) == 0x80) cut++;
        shown.erase(0, cut);
        m_label.set(shown.c_str(), pt, UITextAlignmentLeft, 0.0f, FACE_BODY);
    }
}

void TextField::setLines(int n) { m_lines = n < 1 ? 1 : n; rebuild(); }

float TextField::heightForLines(int n) const { return n * (m_pt / 1.28f) * 1.15f + du(10); }   // Label::lineHeight (FT.10)

// Re-announces the IME area only when the rect moved: screens lay out every frame, and
// SDL_StartTextInput per frame is a keyboard re-show request per frame on iOS.
void TextField::setRect(CGRect r) {
    const bool moved = r.origin.x != m_rect.origin.x || r.origin.y != m_rect.origin.y ||
                       r.size.width != m_rect.size.width || r.size.height != m_rect.size.height;
    const bool rewrap = r.size.width != m_rect.size.width;
    m_rect = r;
    if (moved && focused()) announce();
    if (rewrap) rebuild();
}

void TextField::setKeepVisible(CGRect r) {
    const bool moved = r.origin.x != m_keep.origin.x || r.origin.y != m_keep.origin.y ||
                       r.size.width != m_keep.size.width || r.size.height != m_keep.size.height;
    m_keep = r;
    if (moved && focused()) announce();
}

void TextField::setPointSize(float pt) { if (pt == m_pt) return; m_pt = pt; rebuild(); }

void TextField::setText(const char* utf8) {
    m_text = utf8 ? utf8 : "";
    if ((int)m_text.size() > m_maxBytes) {
        size_t n = (size_t)m_maxBytes;
        while (n > 0 && ((unsigned char)m_text[n] & 0xC0) == 0x80) n--;   // never split a char
        m_text.resize(n);
    }
    rebuild();
}

void TextField::setPlaceholder(const char* utf8) { m_placeholder = utf8 ? utf8 : ""; rebuild(); }

bool TextField::hit(float x, float y) const { return inBox(m_rect, m_hit, x, y); }

bool TextField::focused() const { return s_focused == this; }

void TextField::focus() {
    if (s_focused == this) return;
    if (s_focused) s_focused->blur();
    s_focused = this;
    char drain[256];
    while (eden_text_input_take(drain, sizeof(drain)) > 0) {}   // nothing typed before focus counts
    announce();
    rebuild();
}

void TextField::blur() {
    if (s_focused != this) return;
    s_focused = NULL;
    eden_text_input_stop();
    rebuild();
}

// Returns false once the field has committed or cancelled, so the caller stops feeding it.
bool TextField::applyInput(const char* bytes, int n, Event* ev) {
    std::string joined;
    if (!m_pend.empty()) {
        joined = m_pend;
        joined.append(bytes, (size_t)n);
        m_pend.clear();
        bytes = joined.data();
        n = (int)joined.size();
    }
    for (int i = 0; i < n; ++i) {
        const unsigned char c = (unsigned char)bytes[i];
        if (c == '\r' || c == '\n') { *ev = EV_COMMIT; return false; }
        if (c == 0x1b)              { *ev = EV_CANCEL; return false; }
        if (c == '\b') {
            if (m_text.empty()) continue;
            size_t k = m_text.size() - 1;
            while (k > 0 && ((unsigned char)m_text[k] & 0xC0) == 0x80) k--;   // a whole UTF-8 char
            m_text.resize(k);
            *ev = EV_CHANGED;
            continue;
        }
        if (c == EDEN_TEXT_KEY_TAB || c == EDEN_TEXT_KEY_UP || c == EDEN_TEXT_KEY_DOWN || c == EDEN_TEXT_KEY_BACKTAB) {
            if (m_code) m_keys += (char)(c == EDEN_TEXT_KEY_BACKTAB ? EDEN_TEXT_KEY_TAB : c);   // C.4: the screen's, via takeKey()
            // UX.7: any other field hands them to the focus model (Tab leaves the field, Up/Down move).
            else Focus::key(c == EDEN_TEXT_KEY_TAB ? Focus::K_TAB : c == EDEN_TEXT_KEY_BACKTAB ? Focus::K_BACKTAB
                            : c == EDEN_TEXT_KEY_UP ? Focus::K_UP : Focus::K_DOWN);
            continue;
        }
        if (c < 0x20 || c == 0x7f) continue;          // other control bytes: not text
        // A lead byte starts a character of 1-4 bytes; take it whole or not at all.
        int len = 1;
        if      ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        else if ((c & 0xC0) == 0x80) continue;        // a stray continuation byte
        if (i + len > n) { m_pend.assign(bytes + i, (size_t)(n - i)); break; }
        if (m_nameOnly && !(len == 1 && (isalnum(c) || c == ' ' || c == '\''))) { i += len - 1; continue; }
        if ((int)m_text.size() + len <= m_maxBytes) {
            m_text.append(bytes + i, (size_t)len);
            *ev = EV_CHANGED;
        }
        i += len - 1;
    }
    return true;
}

int TextField::takeKey() {
    if (m_keys.empty()) return 0;
    const int k = (unsigned char)m_keys[0];
    m_keys.erase(0, 1);
    return k;
}

TextField::Event TextField::update() {
    m_keys.clear();
    if (!focused()) return EV_NONE;
    Event ev = EV_NONE;
    char buf[256];
    int n;
    bool open = true;
    while (open && (n = eden_text_input_take(buf, sizeof(buf))) > 0) open = applyInput(buf, n, &ev);
    // The platform ended text input under us — on iOS, the user dismissing the keyboard. Not a
    // commit (they may only want to see the screen) and not a cancel (the typing is kept).
    if (open && !eden_text_input_active()) ev = EV_BLURRED;
    if (ev == EV_COMMIT || ev == EV_CANCEL || ev == EV_BLURRED) blur();
    else if (ev == EV_CHANGED) rebuild();
    return ev;
}

void TextField::render() const {
    debugRecord("field", m_rect);
    debugRecordHit(m_lines > 1 ? "field-ml" : "field", m_rect, m_hit);   // a multi-line field is as tall as its lines: no token cap
    fill(m_rect, kContentFace);
    if (!focused() && hoverAt(m_rect, m_rect)) fill(m_rect, C(0xc6f175, 0.22f));   // UX.7
    bevel(m_rect, BEVEL_SUNKEN);
    focusAdd(this, 0, FI_FIELD, m_rect);
    focusRing(this, 0, m_rect);
    if (m_label.empty()) return;
    const float yTop = m_lines > 1 ? m_rect.origin.y + m_rect.size.height - du(5)   // top-aligned
                                   : m_rect.origin.y + (m_rect.size.height + m_label.height()) * 0.5f;
    m_label.draw(m_rect.origin.x + du(6), yTop, m_showingPlaceholder ? kPlaceholder : kText);
}


}  // namespace GLW
