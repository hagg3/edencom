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
// The title's box is its capitals and descenders (kTitleBox of its size), not the font's whole line, so a title
// and a one-line hint share a 30 pt row.
static const float kRowPadY = 4.0f, kRowPadX = 8.0f, kRowGap = 10.0f, kTitleBox = 0.7f;

TwoLineRow::TwoLineRow() : m_width(0), m_controlW(0), m_ctlH(0), m_indent(0),
                           m_height(0), m_x(0), m_yTop(0), m_muted(false), m_last(false),
                           m_hintColor(kText) {}

void TwoLineRow::build(const char* title, const char* hint, float width, float controlW, float ctlH,
                       float indent) {
    const std::string t = title ? title : "", h = hint ? hint : "";
    const bool same = t == m_titleText && h == m_hintText && width == m_width && controlW == m_controlW &&
                      indent == m_indent &&
                      (!m_title.empty() || t.empty());
    m_ctlH = ctlH;
    if (!same) {
        m_titleText = t; m_hintText = h;
        m_width = width; m_controlW = controlW; m_indent = indent;
        float textW = width - 2 * osPt(kRowPadX) - indent - (controlW > 0.0f ? controlW + osPt(kRowGap) : 0.0f);
        if (textW < osPt(40)) textW = osPt(40);
        m_title.set(t.c_str(), TXT_ROW, UITextAlignmentLeft, textW);
        m_hint.set(h.c_str(), TXT_BODY, UITextAlignmentLeft, textW);
    }
    // Height from the BUILT labels: a list row, or taller when the text wrapped or the control needs it. A
    // paragraph (no title, no control) is as tall as its text.
    const float text = textHeight();
    if (t.empty() && controlW <= 0.0f && text > 0.0f) { m_height = text + 2 * osPt(kRowPadY); return; }
    const float row = tok(TOK_ROW);
    m_height = std::max(row, std::max(text, m_ctlH) + (text <= row ? 0.0f : 2 * osPt(kRowPadY)));
}

float TwoLineRow::titleHeight() const {   // a title that wrapped keeps Label's own spacing
    return m_title.empty() ? 0.0f : m_title.height() <= m_title.lineHeight() * 1.01f ? m_title.lineHeight() * kTitleBox : m_title.height();
}
float TwoLineRow::textHeight() const { return titleHeight() + (m_hint.empty() ? 0.0f : m_hint.height()); }

void TwoLineRow::setFixed(float width, float height) {
    m_titleText.clear(); m_hintText.clear();
    m_title.clear(); m_hint.clear();
    m_width = width;
    m_height = height;
}

CGRect TwoLineRow::rect() const { return CGRectMake(m_x, m_yTop - m_height, m_width, m_height); }

CGRect TwoLineRow::controlRect(float w, float h, float right) const {
    return CGRectMake(m_x + m_width - osPt(right) - w, m_yTop - m_height * 0.5f - h * 0.5f, w, h);
}

bool TwoLineRow::hit(float x, float y) const { return inRect(rect(), x, y); }

void TwoLineRow::render() const {
    debugRecordRow(rect());
    if (!m_last) fill(m_x, m_yTop - m_height, m_width, keyline(1), kPanelLine);
    const float x = m_x + osPt(kRowPadX) + m_indent;
    float y = m_yTop - (m_height - textHeight()) * 0.5f;
    if (!m_title.empty()) {
        const bool one = m_title.height() <= m_title.lineHeight() * 1.01f;
        m_title.draw(x, y + (one ? (m_title.lineHeight() - titleHeight()) * 0.5f : 0.0f), m_muted ? kTextMuted : kText);
        y -= titleHeight();
    }
    if (!m_hint.empty()) m_hint.draw(x, y, m_muted ? kTextMuted : m_hintColor);
}

// --- RowList (K.7-2b, UI.7) ----------------------------------------------------------------
struct RowList::Item {
    Row row;
    Kind kind;                              // what is drawn: row.kind, but a CHOICE is a SEGMENT or an ITEM
    TwoLineRow line;
    Toggle tog;
    Slider sl;
    Button btn;                             // TEXT, BUTTON, a FIELD's trailing button
    TextField field;                        // FIELD
    Label readout, detail, value, head;     // SLIDER, ITEM, VALUE, SECTION
    std::vector<Button*> seg;               // SEGMENT: one per option
    std::string shownReadout, shownText, shownDetail, shownValue, shownHead;
    Item() {}
    ~Item() { for (size_t i = 0; i < seg.size(); ++i) delete seg[i]; }
private:
    Item(const Item&);
    Item& operator=(const Item&);
};

RowList::RowList() : m_builtU(0), m_builtW(-1), m_dragFrom(0), m_dragSlot(-1), m_dragTouch(-1), m_scrollTouch(-1),
                     m_heldRow(-1), m_heldOpt(-1), m_barDrag(false) {
    m_content = CGRectMake(0, 0, 0, 0);
    m_keep = CGRectMake(0, 0, 0, 0);
}
RowList::~RowList() { for (size_t i = 0; i < m_items.size(); ++i) delete m_items[i]; }

void RowList::setRows(const std::vector<Row>& rows) {
    for (Item* it : m_items) {
        focusGone(it, sizeof(Item));
        for (Button* b : it->seg) focusGone(b, sizeof(Button));
        delete it;
    }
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
        it->kind = it->row.kind;
        if (it->row.kind == SEGMENT)
            for (size_t j = 0; j < it->row.options.size(); ++j) { it->seg.push_back(new Button()); it->seg.back()->setDrop(1); }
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
    if (r.kind == SLIDER) { it->sl.setRange(r.min, r.max, r.step); it->sl.setNotches(r.notched); it->sl.setValue(r.value); r.value = it->sl.value(); }
    if (r.kind == TOGGLE) it->tog.setOn(r.on);
    if (r.kind == TEXT || r.kind == BUTTON || r.kind == FIELD) {
        it->btn.setEnabled(r.enabled);
        it->btn.setGlyph(r.glyph);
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
    if (k == CHOICE && m_builtU != 0) labelButtons(it);
    if (k == TEXT || k == BUTTON) setTextLabel(i, it->row.text);
}

unsigned& RowList::picture(int i) { return m_items[(size_t)i]->row.picture; }
int RowList::count() const { return (int)m_items.size(); }
const RowList::Row& RowList::row(int i) const { return m_items[(size_t)i]->row; }

void RowList::setSliderReadout(int i, const std::string& s) {
    Item* it = m_items[(size_t)i];
    it->row.readout = s;
    if (it->shownReadout != s || it->shownReadout.empty()) { it->shownReadout = s; it->readout.set(s.c_str(), TXT_BODY, UITextAlignmentLeft); }
}
void RowList::setTextLabel(int i, const std::string& s) {
    Item* it = m_items[(size_t)i];
    it->row.text = s;
    if (it->shownText != s || it->shownText.empty()) { it->shownText = s; it->btn.setLabel(it->row.glyph >= 0 ? "" : s.c_str()); }
}
void RowList::setGlyph(int i, int cell) {
    Item* it = m_items[(size_t)i];
    if (it->row.glyph == cell) return;
    it->row.glyph = cell;
    it->btn.setGlyph(cell);
    it->shownText.clear();
    setTextLabel(i, it->row.text);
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
void RowList::setChoice(int i, int c) {
    Item* it = m_items[(size_t)i];
    it->row.choice = c;
    if (it->row.kind == CHOICE && it->kind == ITEM && c >= 0 && c < (int)it->row.options.size()) it->row.detail = it->row.options[(size_t)c];
}

std::vector<RowList::Row> RowList::choicePage(const Row& choice) {
    std::vector<Row> rows;
    if (!choice.hint.empty()) { Row r; r.kind = PARAGRAPH; r.title = choice.hint; rows.push_back(r); }
    for (size_t j = 0; j < choice.options.size(); ++j) {
        Row r;
        r.kind = RADIO;
        r.title = choice.options[j];
        r.on = (int)j == choice.choice;
        r.enabled = choice.enabled;
        rows.push_back(r);
    }
    return rows;
}
void RowList::setMuted(int i, bool m) { m_items[(size_t)i]->row.muted = m; }
void RowList::setHint(int i, const std::string& s) { m_items[(size_t)i]->row.hint = s; }
void RowList::setHintColor(int i, Color c) { m_items[(size_t)i]->row.hintColor = c; }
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

bool RowList::shown(int i) const {
    const int k = ord(i);
    return k >= m_scroll.shownFrom() && k < m_scroll.shownTo() && k < (int)m_vis.size();
}

void RowList::showRow(int i) {
    const int k = ord(i);
    if (k >= 0) m_scroll.ensureVisible(k);
}

static const float kItemIcon = 20.0f, kItemIconGap = 6.0f, kItemDetailW = 200.0f, kSectionH = 18.0f,
                   kSegGap = 2.0f, kReadoutGap = 6.0f, kArrowGap = 8.0f, kRadio = 17.0f;

// How far a row's control sits from its right edge, in OS points. Text keeps the title's margin.
static float ctlRight(RowList::Kind kind, const RowList::Row& r) {
    switch (kind) {
    case RowList::TOGGLE: return 3.0f;   // its art carries a shadow
    case RowList::RADIO:  return 7.0f;
    case RowList::ITEM:   return r.arrow ? 4.0f : kRowPadX;
    case RowList::VALUE: case RowList::CUSTOM: return kRowPadX;
    default: return 5.0f;
    }
}

// A row's control column: how wide and tall the control it reserves is (the TwoLineRow keeps that much right).
static void rowControlSize(RowList::Kind kind, const RowList::Row& r, const Label& detail, const Label& value, const Button& btn,
                           const std::vector<Button*>& seg, float* w, float* h) {
    switch (kind) {
    case RowList::TOGGLE:  *w = Toggle::designW(); *h = Toggle::designH(); break;
    case RowList::TEXT:    *w = osPt(r.boxW > 0 ? r.boxW : 190); *h = tok(TOK_BTN); break;
    case RowList::BUTTON:  *w = osPt(r.boxW > 0 ? r.boxW : 160); *h = tok(TOK_BTN); break;
    case RowList::ITEM:
        *w = detail.empty() ? 0.0f : std::min(detail.width(), osPt(kItemDetailW));
        *h = detail.empty() ? 0.0f : detail.height();
        *h = std::max(*h, osPt(r.pictureH));
        if (r.arrow) { *w += tok(TOK_BTN) + (detail.empty() ? 0.0f : osPt(kArrowGap)); *h = std::max(*h, tok(TOK_BTN)); }
        break;
    case RowList::RADIO:   *w = *h = osPt(kRadio); break;
    case RowList::FIELD:   *w = r.detail.empty() ? osPt(320) : osPt(200) + osPt(5) + btn.fitWidth(); *h = tok(TOK_FIELD); break;
    case RowList::CHOICE:   // never drawn as itself
    case RowList::SEGMENT: {
        float cw = 0;
        for (size_t j = 0; j < seg.size(); ++j) cw += seg[j]->fitWidth() + (j ? osPt(kSegGap) : 0.0f);
        *w = cw; *h = tok(TOK_BTN);
        break;
    }
    case RowList::VALUE:   *w = value.empty() ? 0.0f : value.width() + osPt(4); *h = std::max(tok(TOK_BTN), value.empty() ? 0.0f : value.height()); break;
    case RowList::CUSTOM:  *w = osPt(r.boxW); *h = osPt(r.boxH); break;
    case RowList::HEADING: case RowList::PARAGRAPH: case RowList::SECTION: *w = 0; *h = 0; break;
    default:               *w = osPt(r.trackW) + osPt(r.readoutW); *h = tok(TOK_BTN); break;
    }
}

// The labels that depend on the scale or the row width (a texture upload each, so only when one changed).
void RowList::labelButtons(Item* it) {
    Row& r = it->row;
    if (r.kind == CHOICE) {   // up to four options that fit are segments; else a row that opens a page of them
        const int n = (int)r.options.size();
        float total = 0.0f;
        it->kind = n >= 1 && n <= 4 ? SEGMENT : ITEM;
        for (int j = 0; j < n && it->kind == SEGMENT; ++j) {
            if (j == (int)it->seg.size()) { it->seg.push_back(new Button()); it->seg.back()->setDrop(1); }
            Button* b = it->seg[(size_t)j];
            b->setLabel(r.options[(size_t)j].c_str());
            b->setMinWidth(0.0f); b->setMaxWidth(0.0f);
            b->sizeToFit();
            total += b->fitWidth() + (j ? osPt(kSegGap) : 0.0f);
            if (total > m_content.size.width * 0.6f - osPt(10)) it->kind = ITEM;
        }
        if (it->kind == ITEM) {
            for (Button* b : it->seg) delete b;
            it->seg.clear();
            r.arrow = true;
            r.detail = r.choice >= 0 && r.choice < n ? r.options[(size_t)r.choice] : std::string();
        }
    }
    if (it->kind == FIELD) {
        if (!r.detail.empty()) { it->btn.setLabel(r.detail.c_str()); it->btn.sizeToFit(); }
    }
    if (it->kind == SEGMENT) {
        const int n = (int)it->seg.size();
        // UX.2 (B1): the option group lives in the control column (at most 60 % of the row), so FT.9's fit rule
        // shrinks the labels instead of the group running past the row.
        const float colW = m_content.size.width * 0.6f - osPt(10) - osPt(kSegGap) * (n - 1);
        float widest = 0.0f, total = 0.0f;
        for (int j = 0; j < n; ++j) {
            Button* b = it->seg[(size_t)j];
            b->setLabel(r.options[(size_t)j].c_str());
            b->sizeToFit();
            b->setMinWidth(0.0f);
            b->setMaxWidth(0.0f);
            widest = std::max(widest, b->fitWidth());
            total += b->fitWidth();
        }
        // Equal segments where they fit the column; else each its own width, so a long label is not cut for the
        // sake of a short one; else every one is held to its share.
        if (widest * n <= colW) for (Button* b : it->seg) b->setMinWidth(widest);
        else if (total > colW) for (Button* b : it->seg) b->setMaxWidth(std::max(colW / n, osPt(44)));
    }
}

void RowList::layout(CGRect C, CGRect bar) {
    m_content = C;
    m_scroll.setBarRect(bar);
    const int n = (int)m_items.size();
    const bool relabel = m_builtU != osPt(1) || m_builtW != C.size.width;
    if (relabel) {
        m_builtU = osPt(1);
        m_builtW = C.size.width;
        for (int k = 0; k < n; ++k) {
            Item* it = m_items[(size_t)k];
            it->shownReadout.clear(); it->shownText.clear(); it->shownDetail.clear();
            it->shownValue.clear(); it->shownHead.clear();
            if (it->kind == SLIDER) setSliderReadout(k, it->row.readout);
            if (it->kind == TEXT || it->kind == BUTTON) setTextLabel(k, it->row.text);
            labelButtons(it);
        }
    }
    m_contentH = 0;
    m_vis.clear();
    m_ord.assign((size_t)n, -1);
    for (int k = 0; k < n; ++k)
        if (!m_items[(size_t)k]->row.hidden) { m_ord[(size_t)k] = (int)m_vis.size(); m_vis.push_back(k); }
    const int nv = (int)m_vis.size();
    std::vector<float> heights((size_t)nv > 0 ? (size_t)nv : 1);
    for (int v = 0; v < nv; ++v) {
        Item* it = m_items[(size_t)m_vis[(size_t)v]];
        Row& r = it->row;
        if (it->kind == ITEM && (it->shownDetail != r.detail || (it->detail.empty() && !r.detail.empty()))) {
            it->shownDetail = r.detail;
            if (r.detail.empty()) it->detail.clear();
            else it->detail.set(r.detail.c_str(), TXT_BODY, UITextAlignmentLeft, osPt(kItemDetailW));
        }
        if (r.kind == VALUE && (it->shownValue != r.value_text || (it->value.empty() && !r.value_text.empty()))) {
            it->shownValue = r.value_text;
            if (r.value_text.empty()) it->value.clear();
            else {
                it->value.set(r.value_text.c_str(), TXT_BODY, UITextAlignmentLeft);
                if (it->value.width() > C.size.width * 0.45f)   // UX.2 (B4): wrap inside a column share
                    it->value.set(r.value_text.c_str(), TXT_BODY, UITextAlignmentLeft, C.size.width * 0.45f);
            }
        }
        if (r.kind == SECTION && (it->shownHead != r.title || it->head.empty()))
            { it->shownHead = r.title; it->head.set(r.title.c_str(), TXT_BTN, UITextAlignmentLeft); }
        float cw, ch;
        rowControlSize(it->kind, r, it->detail, it->value, it->btn, it->seg, &cw, &ch);
        if (r.fixedH > 0 || r.kind == SECTION) {   // the owner draws it: exactly that tall, no text, no rule
            it->line.setFixed(C.size.width, osPt(r.kind == SECTION ? kSectionH : r.fixedH));
            it->line.setLast(true);
        } else {
            const bool para = r.kind == PARAGRAPH;
            const float indent = it->kind == ITEM && r.pictureH > 0 ? osPt(r.pictureH + kItemIconGap) : it->kind == ITEM && r.icon >= 0 ? osPt(kItemIcon + kItemIconGap) : r.child ? osPt(14) : 0.0f;
            it->line.build(para ? "" : r.title.c_str(), para ? r.title.c_str() : r.hint.c_str(), C.size.width, cw, ch, indent);
            it->line.setLast(v == nv - 1 || r.noRule);
        }
        it->line.setMuted(r.kind == HEADING || !r.enabled || r.muted);
        it->line.setHintColor(r.hintColor);
        heights[(size_t)v] = it->line.height();
        m_contentH += heights[(size_t)v];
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
        rowControlSize(it->kind, it->row, it->detail, it->value, it->btn, it->seg, &cw, &ch);
        const CGRect cr = it->line.controlRect(cw, ch, ctlRight(it->kind, it->row));
        switch (it->kind) {
        case TOGGLE:
            it->tog.setRect(cr);
            it->tog.setHitRect(touch ? rr : CGRectMake(0, 0, 0, 0));
            break;
        case TEXT: case BUTTON:
            it->btn.setRect(cr);
            it->btn.setHitRect(touch ? CGRectMake(cr.origin.x, rr.origin.y, cr.size.width, rr.size.height) : CGRectMake(0, 0, 0, 0));
            break;
        case SLIDER: {
            const CGRect sr = CGRectMake(cr.origin.x + osPt(it->row.readoutW), cr.origin.y, osPt(it->row.trackW), cr.size.height);
            it->sl.setRect(sr);
            it->sl.setHitRect(CGRectMake(sr.origin.x - osPt(8), rr.origin.y, sr.size.width + osPt(16), rr.size.height));
            break;
        }
        case FIELD: {
            std::vector<Button*> bs;
            if (it->row.detail.empty()) it->field.setRect(cr);
            else {
                const float bw = it->btn.fitWidth();
                it->field.setRect(CGRectMake(cr.origin.x, cr.origin.y, cr.size.width - bw - osPt(5), cr.size.height));
                it->btn.setRect(CGRectMake(cr.origin.x + cr.size.width - bw, cr.origin.y, 0, cr.size.height));
                bs.push_back(&it->btn);
            }
            it->field.setKeepVisible(m_keep);
            spreadHits(bs, &it->field, &rr);   // touch: the hit boxes fill the row and meet in the gap
            break;
        }
        case SEGMENT: {
            float x = cr.origin.x;
            for (size_t j = 0; j < it->seg.size(); ++j) {
                it->seg[j]->setRect(CGRectMake(x, cr.origin.y, 0, cr.size.height));
                x += it->seg[j]->fitWidth() + osPt(kSegGap);
            }
            spreadHits(it->seg, NULL, &rr);
            break;
        }
        default: break;
        }
    }
}

void RowList::render() {
    bevel(m_content, BEVEL_CONTENT);
    clipTo(m_content);
    for (int v = 0; v < (int)m_vis.size(); ++v) {
        const int k = m_vis[(size_t)v];
        if (!shown(k)) continue;
        Item* it = m_items[(size_t)k];
        const CGRect rr = it->line.rect();
        const bool dim = !it->row.enabled || it->row.muted;
        if ((it->kind == ITEM || it->kind == RADIO) && it->row.enabled && hoverAt(rr, rr)) fill(rr, C(0xc6f175, 0.22f));   // as Focus::row
        it->line.render();
        switch (it->kind) {
        case ITEM: {   // K.7-3a: the whole row is the control (a Tab stop of its own: a button, not a list row)
            const Color ink = it->row.enabled ? kText : kTextMuted;
            if (it->row.pictureH > 0) {
                const float s = osPt(it->row.pictureH);
                GLW::picture(it->row.picture, CGRectMake(rr.origin.x + osPt(kRowPadX), rr.origin.y + (rr.size.height - s) * 0.5f, s, s));
            } else if (it->row.icon >= 0) {
                const float s = osPt(kItemIcon);
                icon(it->row.icon, CGRectMake(rr.origin.x + osPt(kRowPadX), rr.origin.y + (rr.size.height - s) * 0.5f, s, s), ink);
            }
            if (!it->detail.empty()) {
                const float w = std::min(it->detail.width(), osPt(kItemDetailW));
                const CGRect dr = it->line.controlRect(w, it->detail.height(), it->row.arrow ? ctlRight(it->kind, it->row) + kArrowGap : kRowPadX);
                it->detail.draw(dr.origin.x - (it->row.arrow ? tok(TOK_BTN) : 0.0f), dr.origin.y + dr.size.height, it->row.enabled ? kTextSecondary : kTextMuted);
            }
            if (it->row.arrow) arrowTile(it->line.controlRect(tok(TOK_BTN), tok(TOK_BTN), ctlRight(it->kind, it->row)), k == m_heldRow, dim);
            if (it->row.enabled) { focusAdd(it, 0, FI_BUTTON, rr); focusRing(it, 0, rr, true); }
            break;
        }
        case RADIO:
            radio(it->line.controlRect(osPt(kRadio), osPt(kRadio), ctlRight(it->kind, it->row)), it->row.on, dim);
            if (it->row.enabled) { focusAdd(it, 0, FI_BUTTON, rr, it->row.on); focusRing(it, 0, rr, true); }
            break;
        case TOGGLE: it->tog.setMuted(dim); it->tog.render(); break;
        case TEXT: case BUTTON: it->btn.setMuted(it->row.muted); it->btn.render(); break;
        case SLIDER: {
            it->sl.render();
            const CGRect sr = it->sl.rect();
            const float cy = sr.origin.y + sr.size.height * 0.5f;
            it->readout.draw(sr.origin.x - osPt(kReadoutGap) - it->readout.width(), cy + it->readout.lineHeight() * 0.5f, dim ? kTextMuted : kText);
            break;
        }
        case SECTION: {
            categoryHeader(rr, it->head);
            break;
        }
        case VALUE:
            if (!it->value.empty()) {
                float cw, ch;
                rowControlSize(it->kind, it->row, it->detail, it->value, it->btn, it->seg, &cw, &ch);
                const CGRect cr = it->line.controlRect(cw, ch, ctlRight(it->kind, it->row));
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
                it->seg[j]->setMuted(it->row.muted);
                it->seg[j]->render();
            }
            break;
        default: break;
        }
    }
    clipOff();
    border(m_content, keyline(1), kPanelLine);   // over the ends of the strips
    m_scroll.render();
}

void RowList::update(float etime) {
    m_scroll.update(etime);
    for (size_t i = 0; i < m_items.size(); ++i) {
        Item* it = m_items[i];
        if (it->kind != FIELD || it->row.hidden) continue;
        // Return in a field is the form's default action; Escape only leaves the field.
        if (it->field.update() == TextField::EV_COMMIT) m_changes.push_back(std::make_pair((int)i, (int)EV_COMMIT));
    }
}

void RowList::cancelPress() {
    for (size_t i = 0; i < m_items.size(); ++i) m_items[i]->btn.setPressed(false);
}

bool RowList::touchDown(int touch, float x, float y) {
    if (m_scroll.hitBar(x, y) && m_scrollTouch < 0) {
        m_scrollTouch = touch; m_barDrag = true;
        m_scroll.barBegin(y);
        return true;
    }
    if (!inRect(m_content, x, y)) return false;
    bool grabbed = false;
    m_heldRow = m_heldOpt = -1;
    if (m_scroll.gliding()) {                  // the touch stops the list; it is not on a row
        if (m_scrollTouch < 0) { m_scrollTouch = touch; m_barDrag = false; m_scroll.beginContentDrag(y); }
        return true;
    }
    for (int v = 0; v < (int)m_vis.size() && !grabbed; ++v) {
        const int k = m_vis[(size_t)v];
        if (!shown(k)) continue;
        Item* it = m_items[(size_t)k];
        if (!it->row.enabled) continue;
        if (it->kind == SLIDER && m_dragSlot < 0 && it->sl.hit(x, y)) {
            m_dragSlot = k; m_dragTouch = touch; grabbed = true;
            m_dragFrom = it->row.value;
            if (it->sl.beginDrag(x)) { it->row.value = it->sl.value(); if (!it->row.notched) m_changes.push_back(std::make_pair(k, (int)EV_SLIDER)); }
        }
        else if (it->kind == TEXT || it->kind == BUTTON) it->btn.setPressed(it->btn.hit(x, y));
        else if (it->kind == FIELD && !it->row.detail.empty()) it->btn.setPressed(it->btn.hit(x, y));
        else if (it->kind == ITEM || it->kind == RADIO) { if (it->line.hit(x, y)) m_heldRow = k; }
        else if (it->kind == SEGMENT)
            for (size_t j = 0; j < it->seg.size(); ++j) if (it->seg[j]->hit(x, y)) { m_heldRow = k; m_heldOpt = (int)j; }
    }
    if (!grabbed && m_scrollTouch < 0) { m_scrollTouch = touch; m_barDrag = false; m_scroll.beginContentDrag(y); }
    return true;
}

void RowList::touchHeld(int touch, float x, float y) {
    if (touch == m_dragTouch && m_dragSlot >= 0) {
        Item* it = m_items[(size_t)m_dragSlot];
        if (it->sl.dragTo(x)) { it->row.value = it->sl.value(); if (!it->row.notched) m_changes.push_back(std::make_pair(m_dragSlot, (int)EV_SLIDER)); }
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
    m_scroll.stop();
}

void RowList::touchUp(int touch, float x, float y) {
    const int heldRow = m_heldRow, heldOpt = m_heldOpt;
    const bool in = inRect(m_content, x, y);   // a row cut off at the edge is only there where it shows
    if (touch == m_scrollTouch || touch == m_dragTouch) m_heldRow = m_heldOpt = -1;
    int dice = -1;   // a FIELD's trailing button, pressed on the down edge
    for (size_t i = 0; i < m_items.size(); ++i)
        if (m_items[i]->row.kind == FIELD && !m_items[i]->row.detail.empty() && m_items[i]->btn.pressed() && m_items[i]->btn.hit(x, y) && in && shown((int)i)) dice = (int)i;
    cancelPress();
    if (touch == m_dragTouch) {
        if (m_dragSlot >= 0) {
            Item* it = m_items[(size_t)m_dragSlot];
            const bool moved = it->sl.dragTo(x);
            if (moved) it->row.value = it->sl.value();
            if (it->row.notched ? it->row.value != m_dragFrom : moved) m_changes.push_back(std::make_pair(m_dragSlot, (int)EV_SLIDER));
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
        if (it->kind != FIELD || !it->row.enabled || !in || !shown((int)i)) continue;
        if (!it->row.detail.empty() && it->btn.hit(x, y)) continue;
        if (it->field.hit(x, y) || (touchUi && it->line.hit(x, y))) focus = (int)i;
    }
    if (focus < 0) blurFields();
    if (touch != m_scrollTouch) return;
    const bool scrolled = m_barDrag || m_scroll.scrolling();
    m_scroll.endDrag();
    m_scrollTouch = -1;
    m_barDrag = false;
    if (scrolled || !in) return;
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
        if (it->kind == TOGGLE) {
            if (it->tog.hit(x, y)) { it->row.on = !it->row.on; it->tog.setOn(it->row.on); m_changes.push_back(std::make_pair(k, (int)EV_TOGGLE)); return; }
        } else if (it->kind == TEXT) {
            if (it->btn.hit(x, y)) { m_changes.push_back(std::make_pair(k, (int)EV_TEXT)); return; }
        } else if (it->kind == BUTTON) {
            if (it->btn.hit(x, y)) { m_changes.push_back(std::make_pair(k, (int)EV_ACTIVATE)); return; }
        } else if (it->kind == RADIO) {
            if (!it->line.hit(x, y)) continue;
            if (it->row.on) return;
            for (int d = -1; d <= 1; d += 2)   // the group: the RADIO rows on either side
                for (int o = v + d; o >= 0 && o < (int)m_vis.size() && m_items[(size_t)m_vis[(size_t)o]]->row.kind == RADIO; o += d)
                    m_items[(size_t)m_vis[(size_t)o]]->row.on = false;
            it->row.on = true;
            m_changes.push_back(std::make_pair(k, (int)EV_CHOICE));
            return;
        } else if (it->kind == ITEM) {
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
    switch (it->kind) {
    case TOGGLE: *r = it->tog.rect(); break;
    case TEXT: case BUTTON: *r = it->btn.rect(); break;
    case SLIDER: *r = it->sl.rect(); break;
    case RADIO: *r = it->line.controlRect(osPt(kRadio), osPt(kRadio), ctlRight(it->kind, it->row)); break;
    case FIELD: *r = it->field.rect(); break;
    case SEGMENT:
        if (!it->seg.empty()) {
            const CGRect a = it->seg.front()->rect(), b = it->seg.back()->rect();
            *r = CGRectMake(a.origin.x, a.origin.y, b.origin.x + b.size.width - a.origin.x, a.size.height);
        }
        break;
    case VALUE: case CUSTOM: {
        float cw, ch;
        rowControlSize(it->kind, it->row, it->detail, it->value, it->btn, it->seg, &cw, &ch);
        if (it->row.fixedH <= 0) *r = it->line.controlRect(cw, ch, ctlRight(it->kind, it->row));
        break;
    }
    default: break;   // a heading, paragraph or ITEM: the row
    }
    return true;
}
bool RowList::optionRect(int i, int opt, CGRect* r) const {
    if (!rowRect(i, r)) return false;
    const Item* it = m_items[(size_t)i];
    if (it->kind != SEGMENT || opt < 0 || opt >= (int)it->seg.size()) return false;
    *r = it->seg[(size_t)opt]->rect();
    return true;
}
bool RowList::buttonRect(int i, CGRect* r) const {
    if (!rowRect(i, r)) return false;
    const Item* it = m_items[(size_t)i];
    if (it->kind != FIELD || it->row.detail.empty()) return false;
    *r = it->btn.rect();
    return true;
}

}  // namespace GLW
