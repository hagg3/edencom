//
//  GLWidgetsRowList.cpp
//  TwoLineRow and RowList.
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
// --- TwoLineRow (U.1) ----------------------------------------------------------------------
// eden-ui.css `.eden-listrow`: padding 4u 5u, a 10u gap before the control; the title is
// display-md (32u) at line-height 1, the hint body-md (15u). Label lays lines out at 1.28 em, so
// a one-line title is lifted (1.28 - 1) / 2 em — Label::blit centres the glyphs on the line — and
// given a box of titleHeight().
static const float kRowPadY = 4.0f, kRowPadX = 5.0f, kRowGap = 10.0f, kRowHintGap = 1.0f;

TwoLineRow::TwoLineRow() : m_width(0), m_controlW(0), m_ctlH(0), m_indent(0), m_titlePt(0),
                           m_hintPt(0), m_height(0), m_x(0), m_yTop(0), m_muted(false), m_last(false),
                           m_hintColor(kText) {}

void TwoLineRow::build(const char* title, const char* hint, float width, float controlW, float ctlH,
                       float indent, float titlePt, float hintPt) {
    const std::string t = title ? title : "", h = hint ? hint : "";
    if (titlePt <= 0.0f) titlePt = du(32);
    if (hintPt <= 0.0f) hintPt = du(15);
    const bool same = t == m_titleText && h == m_hintText && width == m_width && controlW == m_controlW &&
                      indent == m_indent && titlePt == m_titlePt && hintPt == m_hintPt &&
                      (!m_title.empty() || t.empty());
    // UI.7: a row with a control is a list row (TOK_ROW): at least the touch floor tall, so its hit box is.
    m_ctlH = controlW > 0.0f && touchFloor() > 0.0f ? std::max(ctlH, touchFloor() - 2.0f * du(kRowPadY)) : ctlH;
    if (!same) {
        m_titleText = t; m_hintText = h;
        m_width = width; m_controlW = controlW; m_indent = indent;
        m_titlePt = titlePt; m_hintPt = hintPt;
        float textW = width - 2 * du(kRowPadX) - indent - (controlW > 0.0f ? controlW + du(kRowGap) : 0.0f);
        if (textW < du(40)) textW = du(40);
        m_title.set(t.c_str(), titlePt, UITextAlignmentLeft, textW, FACE_DISPLAY);
        m_hint.set(h.c_str(), hintPt, UITextAlignmentLeft, textW, FACE_BODY);
    }
    // Height from the BUILT labels. A one-line title is a 0.85 em box; a title that had to wrap keeps
    // Label's own 1.28 em spacing (tighter would overlap the lines) — render() mirrors this.
    float text = m_title.empty() ? 0.0f : titleHeight();
    if (!m_hint.empty()) text += du(kRowHintGap) + m_hint.height();
    m_height = std::max(text, m_ctlH) + 2 * du(kRowPadY);
}

// 0.85 em, not the CSS's 1: Jersey's raster leaves its descender room under the baseline and the
// hint's own line adds leading above its caps, so a full em read as a loose gap in the U.1 kit shot.
float TwoLineRow::titleHeight() const {
    return m_title.height() <= m_title.lineHeight() * 1.01f ? m_titlePt * 0.85f : m_title.height();
}

CGRect TwoLineRow::rect() const { return CGRectMake(m_x, m_yTop - m_height, m_width, m_height); }

CGRect TwoLineRow::controlRect(float w, float h) const {
    return CGRectMake(m_x + m_width - du(kRowPadX) - w, m_yTop - m_height * 0.5f - h * 0.5f, w, h);
}

bool TwoLineRow::hit(float x, float y) const { return inRect(rect(), x, y); }

void TwoLineRow::render() const {
    const float U = u();
    if (!m_last) fill(m_x, m_yTop - m_height, m_width, 1*U, C(0x000000, 0.28f));
    const float x = m_x + du(kRowPadX) + m_indent;
    float y = m_yTop - du(kRowPadY);
    if (!m_title.empty()) {
        const bool one = m_title.height() <= m_title.lineHeight() * 1.01f;
        const float lift = one ? (m_title.lineHeight() - m_titlePt) * 0.5f : 0.0f;
        m_title.draw(x, y + lift, m_muted ? kTextMuted : kText);
        y -= titleHeight();
    }
    if (!m_hint.empty()) m_hint.draw(x, y - du(kRowHintGap), m_muted ? kTextMuted : m_hintColor);
}

// --- RowList (K.7-2b, UI.7) ----------------------------------------------------------------
struct RowList::Item {
    Row row;
    TwoLineRow line;
    Toggle tog;
    Slider sl;
    Stepper st;
    Button btn;                             // TEXT, BUTTON, a FIELD's trailing button
    TextField field;                        // FIELD
    Label readout, detail, value, head;     // SLIDER, ITEM, VALUE, SECTION
    std::vector<Button*> seg;               // SEGMENT: one per option
    std::string shownReadout, shownChoice, shownText, shownDetail, shownValue, shownHead;
    Item() {}
    ~Item() { for (size_t i = 0; i < seg.size(); ++i) delete seg[i]; }
private:
    Item(const Item&);
    Item& operator=(const Item&);
};

RowList::RowList() : m_builtU(0), m_builtW(-1), m_dragSlot(-1), m_dragTouch(-1), m_scrollTouch(-1),
                     m_heldRow(-1), m_heldOpt(-1), m_barDrag(false) {
    m_content = CGRectMake(0, 0, 0, 0);
    m_keep = CGRectMake(0, 0, 0, 0);
}
RowList::~RowList() { for (size_t i = 0; i < m_items.size(); ++i) delete m_items[i]; }

void RowList::setRows(const std::vector<Row>& rows) {
    for (size_t i = 0; i < m_items.size(); ++i) delete m_items[i];
    m_items.clear();
    m_vis.clear();
    m_ord.clear();
    m_changes.clear();
    m_dragSlot = m_dragTouch = m_scrollTouch = m_heldRow = m_heldOpt = -1;
    m_barDrag = false;
    m_builtU = 0;
    m_builtW = -1;
    for (size_t i = 0; i < rows.size(); ++i) {
        Item* it = new Item();
        it->row = rows[i];
        if (it->row.kind == CHOICE) it->st.setGlyphs("<", ">");
        if (it->row.kind == SEGMENT)
            for (size_t j = 0; j < it->row.options.size(); ++j) it->seg.push_back(new Button());
        if (it->row.kind == FIELD) {
            it->field.setMaxBytes(it->row.maxBytes);
            it->field.setWorldNameOnly(it->row.worldName);
            it->field.setText(it->row.text.c_str());
            it->field.setPlaceholder(it->row.placeholder.c_str());
        }
        applyState(it);
        m_items.push_back(it);
    }
    m_scroll.setFirst(0);
}

// The widgets' state from it->row (setRows, setRow).
void RowList::applyState(Item* it) {
    Row& r = it->row;
    if (r.kind == SLIDER) { it->sl.setRange(r.min, r.max, r.step); it->sl.setValue(r.value); r.value = it->sl.value(); }
    if (r.kind == TOGGLE) it->tog.setOn(r.on);
    if (r.kind == TEXT || r.kind == BUTTON || r.kind == FIELD) {
        it->btn.setEnabled(r.enabled);
        it->btn.setTone(r.kind == BUTTON && r.danger ? Button::TONE_DANGER : Button::TONE_DEFAULT);
    }
}

void RowList::setRow(int i, const Row& r) {
    if (i < 0 || i >= (int)m_items.size()) return;
    Item* it = m_items[(size_t)i];
    const Kind k = it->row.kind;
    const std::string readout = it->row.readout;
    it->row = r;
    it->row.kind = k;
    it->row.readout = readout;
    applyState(it);
    if (k == TEXT || k == BUTTON) setTextLabel(i, it->row.text);
}

int RowList::count() const { return (int)m_items.size(); }
const RowList::Row& RowList::row(int i) const { return m_items[(size_t)i]->row; }

void RowList::setSliderReadout(int i, const std::string& s) {
    Item* it = m_items[(size_t)i];
    it->row.readout = s;
    if (it->shownReadout != s || it->shownReadout.empty()) { it->shownReadout = s; it->readout.set(s.c_str(), textPt(20, FACE_DISPLAY), UITextAlignmentLeft); }
}
void RowList::setTextLabel(int i, const std::string& s) {
    Item* it = m_items[(size_t)i];
    it->row.text = s;
    if (it->shownText != s || it->shownText.empty()) { it->shownText = s; it->btn.setLabel(s.c_str(), textPt(it->row.labelPt, FACE_DISPLAY)); }
}
void RowList::setOn(int i, bool on) {
    Item* it = m_items[(size_t)i];
    it->row.on = on;
    it->tog.setOn(on);
}
void RowList::setValue(int i, float v) {
    Item* it = m_items[(size_t)i];
    if (it->sl.dragging()) return;
    it->sl.setValue(v);
    it->row.value = it->sl.value();
}
void RowList::setChoice(int i, int c) { m_items[(size_t)i]->row.choice = c; }
void RowList::setMuted(int i, bool m) { m_items[(size_t)i]->row.muted = m; }
void RowList::setHint(int i, const std::string& s) { m_items[(size_t)i]->row.hint = s; }
void RowList::setHidden(int i, bool h) { m_items[(size_t)i]->row.hidden = h; }
void RowList::setText(int i, const std::string& s) {
    Item* it = m_items[(size_t)i];
    it->row.text = s;
    if (it->row.kind == FIELD && it->field.text() != s) it->field.setText(s.c_str());
}
TextField* RowList::field(int i) {
    return i >= 0 && i < (int)m_items.size() && m_items[(size_t)i]->row.kind == FIELD ? &m_items[(size_t)i]->field : NULL;
}
const TextField* RowList::field(int i) const {
    return i >= 0 && i < (int)m_items.size() && m_items[(size_t)i]->row.kind == FIELD ? &m_items[(size_t)i]->field : NULL;
}
int RowList::indexOf(const TextField* f) const {
    for (size_t i = 0; i < m_items.size(); ++i) if (&m_items[i]->field == f) return (int)i;
    return -1;
}
void RowList::blurFields() {
    for (size_t i = 0; i < m_items.size(); ++i) if (m_items[i]->row.kind == FIELD) m_items[i]->field.blur();
}
bool RowList::fieldFocused() const {
    for (size_t i = 0; i < m_items.size(); ++i) if (m_items[i]->row.kind == FIELD && m_items[i]->field.focused()) return true;
    return false;
}

bool RowList::shown(int i) const {
    const int k = ord(i);
    return k >= 0 && k >= m_scroll.first() && k < m_scroll.first() + m_scroll.visible() && k < (int)m_vis.size();
}

void RowList::showRow(int i) {
    const int k = ord(i);
    if (k >= 0) m_scroll.ensureVisible(k);
}

static const float kItemIcon = 22.0f, kItemIconGap = 8.0f, kItemDetailW = 200.0f, kSectionH = 30.0f;

// UI.7: a button-class control (stepper, text button, segment) and a field are drawn at their token on touch,
// at the design size on a pointer (29u / 34u: the pointer's pixels are the tokens' own).
static float ctlBtnH() { return touchFloor() > 0.0f ? tok(TOK_BTN) : du(29); }
static float ctlFieldH() { return touchFloor() > 0.0f ? tok(TOK_FIELD) : du(34); }

// A row's control column: how wide and tall the control it reserves is (the TwoLineRow keeps that much right).
static void rowControlSize(const RowList::Row& r, const Label& detail, const Label& value, const Button& btn,
                           const std::vector<Button*>& seg, float* w, float* h) {
    switch (r.kind) {
    case RowList::TOGGLE:  *w = Toggle::designW(); *h = Toggle::designH(); break;
    case RowList::CHOICE:  *w = ctlBtnH() * 2.0f + du(110); *h = ctlBtnH(); break;
    case RowList::TEXT:    *w = du(r.boxW > 0 ? r.boxW : 190); *h = ctlBtnH(); break;
    case RowList::BUTTON:  *w = du(r.boxW > 0 ? r.boxW : 160); *h = ctlBtnH(); break;
    case RowList::ITEM:    *w = detail.empty() ? 0.0f : std::min(detail.width(), du(kItemDetailW)); *h = detail.empty() ? 0.0f : detail.height(); break;
    case RowList::FIELD:   *w = r.detail.empty() ? du(320) : du(200) + du(5) + btn.fitWidth(); *h = ctlFieldH(); break;
    case RowList::SEGMENT: {
        float cw = 0;
        for (size_t j = 0; j < seg.size(); ++j) cw += seg[j]->fitWidth() + (j ? du(5) : 0.0f);
        *w = cw; *h = ctlBtnH();
        break;
    }
    case RowList::VALUE:   *w = value.empty() ? 0.0f : value.width() + du(4); *h = std::max(du(29), value.empty() ? 0.0f : value.height()); break;
    case RowList::CUSTOM:  *w = du(r.boxW); *h = du(r.boxH); break;
    case RowList::HEADING: case RowList::PARAGRAPH: case RowList::SECTION: *w = 0; *h = 0; break;
    default:               *w = du(r.trackW) + du(r.readoutW); *h = du(29); break;
    }
}

// The labels that depend on the scale or the row width (a texture upload each, so only when one changed).
void RowList::labelButtons(Item* it) {
    const Row& r = it->row;
    if (r.kind == FIELD) {
        it->field.setPointSize(du(20));
        if (!r.detail.empty()) { it->btn.setLabel(r.detail.c_str(), textPt(20, FACE_DISPLAY)); it->btn.sizeToFit(); }
    }
    if (r.kind == SEGMENT) {
        const int n = (int)it->seg.size();
        // UX.2 (B1): the option group lives in the control column (at most 60 % of the row), so FT.9's fit rule
        // shrinks the labels instead of the group running past the row.
        const float colW = m_content.size.width * 0.6f - du(10) - du(5) * (n - 1);
        for (int j = 0; j < n; ++j) {
            it->seg[(size_t)j]->setLabel(r.options[(size_t)j].c_str(), textPt(20, FACE_DISPLAY));
            it->seg[(size_t)j]->sizeToFit();
            it->seg[(size_t)j]->setMaxWidth(std::max(colW / n, du(64)));
        }
    }
}

void RowList::layout(CGRect C, CGRect bar) {
    m_content = C;
    m_scroll.setBarRect(bar);
    const int n = (int)m_items.size();
    const bool relabel = m_builtU != u() || m_builtW != C.size.width;
    if (relabel) {
        m_builtU = u();
        m_builtW = C.size.width;
        for (int k = 0; k < n; ++k) {
            Item* it = m_items[(size_t)k];
            it->shownReadout.clear(); it->shownChoice.clear(); it->shownText.clear(); it->shownDetail.clear();
            it->shownValue.clear(); it->shownHead.clear();
            if (it->row.kind == SLIDER) setSliderReadout(k, it->row.readout);
            if (it->row.kind == TEXT || it->row.kind == BUTTON) setTextLabel(k, it->row.text);
            labelButtons(it);
        }
    }
    m_vis.clear();
    m_ord.assign((size_t)n, -1);
    for (int k = 0; k < n; ++k)
        if (!m_items[(size_t)k]->row.hidden) { m_ord[(size_t)k] = (int)m_vis.size(); m_vis.push_back(k); }
    const int nv = (int)m_vis.size();
    std::vector<float> heights((size_t)nv > 0 ? (size_t)nv : 1);
    for (int v = 0; v < nv; ++v) {
        Item* it = m_items[(size_t)m_vis[(size_t)v]];
        Row& r = it->row;
        if (r.kind == ITEM && (it->shownDetail != r.detail || (it->detail.empty() && !r.detail.empty()))) {
            it->shownDetail = r.detail;
            if (r.detail.empty()) it->detail.clear();
            else it->detail.set(r.detail.c_str(), du(15), UITextAlignmentRight, du(kItemDetailW), FACE_BODY);
        }
        if (r.kind == VALUE && (it->shownValue != r.value_text || (it->value.empty() && !r.value_text.empty()))) {
            it->shownValue = r.value_text;
            if (r.value_text.empty()) it->value.clear();
            else {
                it->value.set(r.value_text.c_str(), textPt(20, FACE_DISPLAY), UITextAlignmentLeft);
                if (it->value.width() > C.size.width * 0.45f)   // UX.2 (B4): wrap inside a column share
                    it->value.set(r.value_text.c_str(), textPt(20, FACE_DISPLAY), UITextAlignmentLeft, C.size.width * 0.45f);
            }
        }
        if (r.kind == SECTION && (it->shownHead != r.title || it->head.empty()))
            { it->shownHead = r.title; it->head.set(r.title.c_str(), textPt(20, FACE_DISPLAY), UITextAlignmentLeft); }
        float cw, ch;
        rowControlSize(r, it->detail, it->value, it->btn, it->seg, &cw, &ch);
        if (r.fixedH > 0 || r.kind == SECTION) {   // the owner draws it: exactly that tall, no text, no rule
            it->line.build("", "", C.size.width, 0.0f, du(r.kind == SECTION ? kSectionH : r.fixedH) - 2.0f * du(4));
            it->line.setLast(true);
        } else {
            const bool para = r.kind == PARAGRAPH;
            const float indent = r.kind == ITEM && r.icon >= 0 ? du(kItemIcon + kItemIconGap) : r.child ? du(14) : 0.0f;
            it->line.build(para ? "" : r.title.c_str(), para ? r.title.c_str() : r.hint.c_str(), C.size.width, cw, ch,
                           indent, 0.0f, textPt(15, FACE_BODY));
            it->line.setLast(v == nv - 1 || r.noRule);
        }
        it->line.setMuted(r.kind == HEADING || !r.enabled || r.muted);
        heights[(size_t)v] = it->line.height();
    }
    m_scroll.setRowHeights(nv ? &heights[0] : NULL, nv, C.size.height);
    const bool touch = touchFloor() > 0.0f;
    for (int v = 0; v < nv; ++v) {
        const int k = m_vis[(size_t)v];
        if (!shown(k)) continue;
        Item* it = m_items[(size_t)k];
        it->line.setOrigin(C.origin.x, C.origin.y + C.size.height - m_scroll.rowOffset(v));
        const CGRect rr = it->line.rect();
        float cw, ch;
        rowControlSize(it->row, it->detail, it->value, it->btn, it->seg, &cw, &ch);
        const CGRect cr = it->line.controlRect(cw, ch);
        switch (it->row.kind) {
        case TOGGLE:
            it->tog.setRect(cr);
            it->tog.setHitRect(touch ? rr : CGRectMake(0, 0, 0, 0));
            break;
        case CHOICE: {
            it->st.setRect(cr);
            it->st.setHitRect(CGRectMake(cr.origin.x, rr.origin.y, cr.size.width, rr.size.height));
            const std::string opt = it->row.choice >= 0 && it->row.choice < (int)it->row.options.size() ? it->row.options[(size_t)it->row.choice] : std::string();
            if (opt != it->shownChoice) { it->shownChoice = opt; it->st.setValueText(opt.c_str(), textPt(20, FACE_DISPLAY)); }
            break;
        }
        case TEXT: case BUTTON:
            it->btn.setRect(cr);
            it->btn.setHitRect(touch ? CGRectMake(cr.origin.x, rr.origin.y, cr.size.width, rr.size.height) : CGRectMake(0, 0, 0, 0));
            break;
        case SLIDER: {
            const CGRect sr = CGRectMake(cr.origin.x, cr.origin.y, du(it->row.trackW), cr.size.height);
            it->sl.setRect(sr);
            it->sl.setHitRect(CGRectMake(sr.origin.x - du(8), rr.origin.y, sr.size.width + du(16), rr.size.height));
            break;
        }
        case FIELD: {
            std::vector<Button*> bs;
            if (it->row.detail.empty()) it->field.setRect(cr);
            else {
                const float bw = it->btn.fitWidth();
                it->field.setRect(CGRectMake(cr.origin.x, cr.origin.y, cr.size.width - bw - du(5), cr.size.height));
                it->btn.setRect(CGRectMake(cr.origin.x + cr.size.width - bw, cr.origin.y, 0, cr.size.height));
                bs.push_back(&it->btn);
            }
            it->field.setKeepVisible(m_keep);
            spreadHits(bs, &it->field);   // touch: the hit boxes reach the floor and meet in the gap
            break;
        }
        case SEGMENT: {
            float x = cr.origin.x;
            for (size_t j = 0; j < it->seg.size(); ++j) {
                it->seg[j]->setRect(CGRectMake(x, cr.origin.y, 0, cr.size.height));
                x += it->seg[j]->fitWidth() + du(5);
            }
            spreadHits(it->seg);
            break;
        }
        default: break;
        }
    }
}

void RowList::render() {
    bevel(m_content, BEVEL_CONTENT);
    for (int v = 0; v < (int)m_vis.size(); ++v) {
        const int k = m_vis[(size_t)v];
        if (!shown(k)) continue;
        Item* it = m_items[(size_t)k];
        const CGRect rr = it->line.rect();
        const bool dim = !it->row.enabled || it->row.muted;
        if (it->row.kind == ITEM && it->row.enabled && hoverAt(rr, rr)) fill(rr, C(0xc6f175, 0.22f));   // as Focus::row
        it->line.render();
        switch (it->row.kind) {
        case ITEM: {   // K.7-3a: the whole row is the control (a Tab stop of its own: a button, not a list row)
            const Color ink = it->row.enabled ? kText : kTextMuted;
            if (it->row.icon >= 0) {
                const float s = du(kItemIcon);
                icon(it->row.icon, CGRectMake(rr.origin.x + du(5), rr.origin.y + (rr.size.height - s) * 0.5f, s, s), ink);
            }
            if (!it->detail.empty()) {
                const float w = std::min(it->detail.width(), du(kItemDetailW));
                const CGRect dr = it->line.controlRect(w, it->detail.height());
                it->detail.draw(dr.origin.x + dr.size.width - du(kItemDetailW), dr.origin.y + dr.size.height, it->row.enabled ? kTextSecondary : kTextMuted);
            }
            if (it->row.enabled) { focusAdd(it, 0, FI_BUTTON, rr); focusRing(it, 0, rr, true); }
            break;
        }
        case TOGGLE: it->tog.setMuted(dim); it->tog.render(); break;
        case CHOICE: it->st.setMuted(dim); it->st.render(); break;
        case TEXT: case BUTTON: it->btn.setMuted(it->row.muted); it->btn.render(); break;
        case SLIDER: {
            it->sl.render();
            const CGRect sr = it->sl.rect();
            const float cy = sr.origin.y + sr.size.height * 0.5f;
            it->readout.draw(sr.origin.x + sr.size.width + du(8), cy + it->readout.lineHeight() * 0.5f, dim ? kTextMuted : kText);
            break;
        }
        case SECTION: {   // a heading sits on the bottom of its slot, next to the rows it names
            const float top = m_content.origin.y + m_content.size.height - m_scroll.rowOffset(v);
            it->head.draw(m_content.origin.x + du(5), top - du(kSectionH) + du(4) + it->head.lineHeight(), kTextSecondary);
            break;
        }
        case VALUE:
            if (!it->value.empty()) {
                float cw, ch;
                rowControlSize(it->row, it->detail, it->value, it->btn, it->seg, &cw, &ch);
                const CGRect cr = it->line.controlRect(cw, ch);
                it->value.draw(cr.origin.x, cr.origin.y + (cr.size.height + it->value.height()) * 0.5f, kText);
            }
            break;
        case FIELD:
            it->field.render();
            if (!it->row.detail.empty()) it->btn.render();
            break;
        case SEGMENT:   // a choice is a segmented group: pressed == selected (design-system.md), and the held one
            for (size_t j = 0; j < it->seg.size(); ++j) {
                it->seg[j]->setPressed((int)j == it->row.choice || (k == m_heldRow && (int)j == m_heldOpt));
                it->seg[j]->render();
            }
            break;
        default: break;
        }
    }
    m_scroll.render();
}

void RowList::update() {
    for (size_t i = 0; i < m_items.size(); ++i) {
        Item* it = m_items[i];
        if (it->row.kind != FIELD || it->row.hidden) continue;
        // Return in a field is the form's default action; Escape only leaves the field.
        if (it->field.update() == TextField::EV_COMMIT) m_changes.push_back(std::make_pair((int)i, (int)EV_COMMIT));
    }
}

void RowList::cancelPress() {
    for (size_t i = 0; i < m_items.size(); ++i) { m_items[i]->st.setPressed(false, false); m_items[i]->btn.setPressed(false); }
}

bool RowList::touchDown(int touch, float x, float y) {
    if (m_scroll.hitBar(x, y) && m_scrollTouch < 0) {
        m_scrollTouch = touch; m_barDrag = true;
        m_scroll.barBegin(y);
        return true;
    }
    const bool inContent = x >= m_content.origin.x && x <= m_content.origin.x + m_content.size.width &&
                           y >= m_content.origin.y && y <= m_content.origin.y + m_content.size.height;
    if (!inContent) return false;
    bool grabbed = false;
    m_heldRow = m_heldOpt = -1;
    for (int v = 0; v < (int)m_vis.size() && !grabbed; ++v) {
        const int k = m_vis[(size_t)v];
        if (!shown(k)) continue;
        Item* it = m_items[(size_t)k];
        if (!it->row.enabled) continue;
        if (it->row.kind == SLIDER && m_dragSlot < 0 && it->sl.hit(x, y)) {
            m_dragSlot = k; m_dragTouch = touch; grabbed = true;
            if (it->sl.beginDrag(x)) { it->row.value = it->sl.value(); m_changes.push_back(std::make_pair(k, (int)EV_SLIDER)); }
        } else if (it->row.kind == CHOICE) it->st.setPressed(it->st.hitDec(x, y), it->st.hitInc(x, y));
        else if (it->row.kind == TEXT || it->row.kind == BUTTON) it->btn.setPressed(it->btn.hit(x, y));
        else if (it->row.kind == FIELD && !it->row.detail.empty()) it->btn.setPressed(it->btn.hit(x, y));
        else if (it->row.kind == SEGMENT)
            for (size_t j = 0; j < it->seg.size(); ++j) if (it->seg[j]->hit(x, y)) { m_heldRow = k; m_heldOpt = (int)j; }
    }
    if (!grabbed && m_scrollTouch < 0) { m_scrollTouch = touch; m_barDrag = false; m_scroll.beginContentDrag(y); }
    return true;
}

void RowList::touchHeld(int touch, float x, float y) {
    if (touch == m_dragTouch && m_dragSlot >= 0) {
        Item* it = m_items[(size_t)m_dragSlot];
        if (it->sl.dragTo(x)) { it->row.value = it->sl.value(); m_changes.push_back(std::make_pair(m_dragSlot, (int)EV_SLIDER)); }
    }
    if (touch == m_scrollTouch) {
        if (m_barDrag) m_scroll.barDragTo(y);
        else if (m_scroll.contentDragTo(y)) { cancelPress(); m_heldRow = m_heldOpt = -1; }
    }
}

void RowList::cancelTouches() {
    cancelPress();
    if (m_dragSlot >= 0 && m_dragSlot < (int)m_items.size()) m_items[(size_t)m_dragSlot]->sl.endDrag();
    m_dragSlot = m_dragTouch = m_scrollTouch = m_heldRow = m_heldOpt = -1;
    m_barDrag = false;
    m_scroll.endDrag();
}

void RowList::step(int k, int dir) {
    Item* it = m_items[(size_t)k];
    const int n = (int)it->row.options.size();
    if (n < 1) return;
    it->row.choice = (it->row.choice + dir + n) % n;
    m_changes.push_back(std::make_pair(k, (int)EV_CHOICE));
}

void RowList::touchUp(int touch, float x, float y) {
    const int heldRow = m_heldRow, heldOpt = m_heldOpt;
    if (touch == m_scrollTouch || touch == m_dragTouch) m_heldRow = m_heldOpt = -1;
    int dice = -1;   // a FIELD's trailing button, pressed on the down edge
    for (size_t i = 0; i < m_items.size(); ++i)
        if (m_items[i]->row.kind == FIELD && !m_items[i]->row.detail.empty() && m_items[i]->btn.pressed() && m_items[i]->btn.hit(x, y) && shown((int)i)) dice = (int)i;
    cancelPress();
    if (touch == m_dragTouch) {
        if (m_dragSlot >= 0) {
            Item* it = m_items[(size_t)m_dragSlot];
            if (it->sl.dragTo(x)) { it->row.value = it->sl.value(); m_changes.push_back(std::make_pair(m_dragSlot, (int)EV_SLIDER)); }
            it->sl.endDrag();
        }
        m_dragSlot = m_dragTouch = -1;
        return;   // a drag that ends over a button does not press it
    }
    // A tap on a field row focuses its field (on touch anywhere on the row: the floor raises the hit box, not
    // the art); any other release leaves the fields, as a desktop form does.
    const bool touchUi = touchFloor() > 0.0f;
    int focus = -1;
    for (size_t i = 0; i < m_items.size(); ++i) {
        Item* it = m_items[i];
        if (it->row.kind != FIELD || !it->row.enabled || !shown((int)i)) continue;
        if (!it->row.detail.empty() && it->btn.hit(x, y)) continue;
        if (it->field.hit(x, y) || (touchUi && it->line.hit(x, y))) focus = (int)i;
    }
    if (focus < 0) blurFields();
    if (touch != m_scrollTouch) return;
    const bool scrolled = m_barDrag || m_scroll.scrolling();
    m_scroll.endDrag();
    m_scrollTouch = -1;
    m_barDrag = false;
    if (scrolled) return;
    if (dice >= 0) { m_changes.push_back(std::make_pair(dice, (int)EV_ACTIVATE)); return; }
    if (heldRow >= 0 && heldRow < (int)m_items.size() && heldOpt >= 0 && heldOpt < (int)m_items[(size_t)heldRow]->seg.size() &&
        m_items[(size_t)heldRow]->seg[(size_t)heldOpt]->hit(x, y)) {
        m_items[(size_t)heldRow]->row.choice = heldOpt;
        m_changes.push_back(std::make_pair(heldRow, (int)EV_CHOICE));
        return;
    }
    for (int v = 0; v < (int)m_vis.size(); ++v) {
        const int k = m_vis[(size_t)v];
        if (!shown(k)) continue;
        Item* it = m_items[(size_t)k];
        if (!it->row.enabled) continue;
        if (it->row.kind == TOGGLE) {
            if (it->tog.hit(x, y)) { it->row.on = !it->row.on; it->tog.setOn(it->row.on); m_changes.push_back(std::make_pair(k, (int)EV_TOGGLE)); return; }
        } else if (it->row.kind == CHOICE) {
            if (it->st.hitDec(x, y)) { step(k, -1); return; }
            if (it->st.hitInc(x, y)) { step(k, +1); return; }
        } else if (it->row.kind == TEXT) {
            if (it->btn.hit(x, y)) { m_changes.push_back(std::make_pair(k, (int)EV_TEXT)); return; }
        } else if (it->row.kind == BUTTON) {
            if (it->btn.hit(x, y)) { m_changes.push_back(std::make_pair(k, (int)EV_ACTIVATE)); return; }
        } else if (it->row.kind == ITEM) {
            if (it->line.hit(x, y)) { m_changes.push_back(std::make_pair(k, (int)EV_ACTIVATE)); return; }
        }
    }
    if (focus >= 0) m_items[(size_t)focus]->field.focus();
}

bool RowList::takeChange(int* row, Event* ev) {
    if (m_changes.empty()) return false;
    *row = m_changes.front().first;
    *ev = (Event)m_changes.front().second;
    m_changes.erase(m_changes.begin());
    return true;
}

bool RowList::rowRect(int i, CGRect* r) const {
    if (i < 0 || i >= (int)m_items.size() || !shown(i)) return false;
    *r = m_items[(size_t)i]->line.rect();
    return true;
}
bool RowList::controlRect(int i, CGRect* r) const {
    if (!rowRect(i, r)) return false;
    const Item* it = m_items[(size_t)i];
    switch (it->row.kind) {
    case TOGGLE: *r = it->tog.rect(); break;
    case CHOICE: *r = it->st.rect(); break;
    case TEXT: case BUTTON: *r = it->btn.rect(); break;
    case SLIDER: *r = it->sl.rect(); break;
    case FIELD: *r = it->field.rect(); break;
    case SEGMENT:
        if (!it->seg.empty()) {
            const CGRect a = it->seg.front()->rect(), b = it->seg.back()->rect();
            *r = CGRectMake(a.origin.x, a.origin.y, b.origin.x + b.size.width - a.origin.x, a.size.height);
        }
        break;
    case VALUE: case CUSTOM: {
        float cw, ch;
        rowControlSize(it->row, it->detail, it->value, it->btn, it->seg, &cw, &ch);
        if (it->row.fixedH <= 0) *r = it->line.controlRect(cw, ch);
        break;
    }
    default: break;   // a heading, paragraph or ITEM: the row
    }
    return true;
}
bool RowList::optionRect(int i, int opt, CGRect* r) const {
    if (!rowRect(i, r)) return false;
    const Item* it = m_items[(size_t)i];
    if (it->row.kind != SEGMENT || opt < 0 || opt >= (int)it->seg.size()) return false;
    *r = it->seg[(size_t)opt]->rect();
    return true;
}
bool RowList::buttonRect(int i, CGRect* r) const {
    if (!rowRect(i, r)) return false;
    const Item* it = m_items[(size_t)i];
    if (it->row.kind != FIELD || it->row.detail.empty()) return false;
    *r = it->btn.rect();
    return true;
}

}  // namespace GLW
