//
//  GLDialog.cpp
//  Eden
//
//  See GLDialog.h. Drawn from World::render()'s tail and pumped from World::update()'s head so it
//  sits on top of whatever screen (menu or in-game HUD) is underneath and eats input while up.
//
//  The drawing is the kit's (Classes/GLWidgets.h); this file is layout plus the touch claim protocol.
//
#include "GLDialog.h"
#include <algorithm>
#include "Globals.h"
#include "Util.h"
#include "Input.h"
#include "World.h"
#include "eden_settings.h"

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;

GLDialog::GLDialog() {
    m_active = false;
    m_cb = NULL;
    m_promptCb = NULL;
    m_hasField = false;
    m_nButtons = 0;
    m_touchSlot = -1;
    m_titleTop = m_bodyTop = 0.0f;
    m_owner = 0;
    m_onEnd = NULL;
    m_hasLink = false;
    m_footerTop = 0.0f;
    m_layoutU = m_layoutY = 0.0f;
    m_panel = CGRectMake(0, 0, 0, 0);
    m_maxBytes = 0;
    m_counted = -1;
}

bool GLDialog::testNoClamp = false;

GLDialog* GLDialog::getDialog() {
    static GLDialog* d = new GLDialog();
    return d;
}

bool GLDialog::active() {
    return getDialog()->m_active;
}

void GLDialog::reset() {
    m_title.clear();
    m_body.clear();
    for (int j = 0; j < GLDIALOG_MAX_BUTTONS; j++) { m_btn[j].setPressed(false); m_btn[j].setTone(GLW::Button::TONE_DEFAULT); }
    m_field.blur();                // stops the platform's text input (the iOS keyboard goes away)
    if (m_field.secure()) { m_field.setSecure(false); m_field.setKind(EDEN_TEXT_KIND_PLAIN); }
    m_field.setText("");           // MP.6: a password does not outlive its prompt
    m_hasField = false;
    m_promptCb = NULL;
    m_active = false;
    m_cb = NULL;
    m_nButtons = 0;
    m_touchSlot = -1;
    m_owner = 0;
    m_onEnd = NULL;
    m_hasLink = false;
    m_link.setPressed(false);
    m_footer.clear();
    m_footerText.clear();
    m_linkText.clear();
    m_bodyShown.clear();
    m_pad.clear();
    m_counted = -1;
    m_counterText.clear();
    m_counter.clear();
}

void GLDialog::updateCounter() {
    const int n = (int)m_field.text().size();
    if (n == m_counted) return;
    m_counted = n;
    m_counterText = std::to_string(n) + "/" + std::to_string(m_maxBytes);
    m_counter.set(m_counterText.c_str(), GLW::TXT_BODY, UITextAlignmentLeft);
}

void GLDialog::setCounter() {
    GLDialog* d = getDialog();
    if (!d->m_active || !d->m_hasField) return;
    d->m_counted = -2;
    d->updateCounter();
}

const char* GLDialog::bodyText() { return getDialog()->m_bodyText.c_str(); }

const char* GLDialog::counterText() {
    GLDialog* d = getDialog();
    if (!d->m_active || d->m_counted < 0) return "";
    d->updateCounter();
    return d->m_counterText.c_str();
}

// K.7-1b: a dialog that ends without one of its buttons tells its owner (the owner's record, never script code).
void GLDialog::endOwned(int why) {
    const int tok = m_owner;
    void (*fn)(int, int) = m_onEnd;
    reset();
    if (tok && fn) fn(tok, why);
}

void GLDialog::setOwner(int token, const char* footer, const char* link, void (*onEnd)(int, int)) {
    GLDialog* d = getDialog();
    if (!d->m_active) return;
    d->m_owner = token;
    d->m_onEnd = onEnd;
    d->m_footerText = footer ? footer : "";
    d->m_linkText = link ? link : "";
    d->m_hasLink = !d->m_linkText.empty();
    if (d->m_hasLink) { d->m_link.setLabel(d->m_linkText.c_str()); d->m_link.sizeToFit(); }
    d->layout();
}

int GLDialog::ownerToken() { GLDialog* d = getDialog(); return d->m_active ? d->m_owner : 0; }

bool GLDialog::footerLinkRect(CGRect* r) {
    GLDialog* d = getDialog();
    if (!d->m_active || !d->m_hasLink) return false;
    d->layout();
    if (r) *r = d->m_link.rect();
    return true;
}

void GLDialog::show(const char* title, const char* body,
                    const char* const* buttons, int n, void (*cb)(int)) {
    if (n < 1) n = 1;
    if (n > GLDIALOG_MAX_BUTTONS) n = GLDIALOG_MAX_BUTTONS;

    GLDialog* d = getDialog();
    const int oldTok = d->m_active ? d->m_owner : 0;   // C-7: a show() over a mod's dialog resolves its waiter
    void (*oldEnd)(int, int) = d->m_onEnd;
    GLW::Focus::restart(d);        // one dialog straight after another: its own first highlight
    d->reset();
    if (oldTok && oldEnd) oldEnd(oldTok, END_REPLACED);
    d->m_active = true;
    d->m_cb = cb;
    d->m_nButtons = n;
    d->m_titleText = title ? title : "";
    d->m_bodyText  = body  ? body  : "";
    for (int j = 0; j < n; j++) d->m_btn[j].setLabel(buttons[j] ? buttons[j] : "", GLW::TXT_BTN_L);
    d->m_btn[n - 1].setTone(GLW::Button::TONE_CANCEL);   // the last button is Escape's: the grey face
    d->layout();
}

void GLDialog::setPadList(const std::vector<PadLine>& lines) {
    GLDialog* d = getDialog();
    if (!d->m_active) return;
    d->m_pad.clear();
    for (const PadLine& l : lines) {
        d->m_pad.emplace_back();
        PadRow& r = d->m_pad.back();
        r.code = l.code; r.code2 = l.code2; r.text = l.text;
    }
    d->layout();
}

void GLDialog::setDanger(int j) {
    GLDialog* d = getDialog();
    if (d->m_active && j >= 0 && j < d->m_nButtons) d->m_btn[j].setTone(GLW::Button::TONE_DANGER);
}

void GLDialog::dismiss() { GLDialog* d = getDialog(); if (d->m_active && d->m_owner) d->endOwned(END_REPLACED); else d->reset(); }

bool GLDialog::buttonRect(int j, CGRect* r) {
    GLDialog* d = getDialog();
    if (!d->m_active || j < 0 || j >= d->m_nButtons) return false;
    d->layout();
    if (r) *r = d->m_btn[j].rect();
    return true;
}

bool GLDialog::textEntryAvailable() { return eden_text_input_available() != 0; }

void GLDialog::setPromptSecure(bool on) {
    GLDialog* d = getDialog();
    if (!d->m_active || !d->m_hasField) return;
    const bool had = d->m_field.focused();
    if (had) d->m_field.blur();    // re-announce with the secure keyboard kind
    d->m_field.setSecure(on);
    if (!on) d->m_field.setKind(EDEN_TEXT_KIND_PLAIN);
    if (had) d->m_field.focus();
}

const GLW::TextField* GLDialog::promptField() {
    GLDialog* d = getDialog();
    return d->m_active && d->m_hasField ? &d->m_field : NULL;
}

void GLDialog::prompt(const char* title, const char* body, const char* initialText, int maxBytes,
                      const char* const* buttons, int n, void (*cb)(int, const char*), int lines) {
    show(title, body, buttons, n, NULL);
    GLDialog* d = getDialog();
    d->m_hasField = true;
    d->m_promptCb = cb;
    d->m_maxBytes = maxBytes > 0 ? maxBytes : 49;
    d->m_field.setMaxBytes(d->m_maxBytes);
    d->m_field.setLines(lines);
    // Display face, like .eden-field; a multi-line field a size down so a line holds more.
    d->m_field.setText(initialText);
    d->layout();                   // again, now with the field's row
    d->m_field.focus();
}

// Close BEFORE the callback — it may show() the next dialog. The prompt's text is copied out
// first because reset() is what tears the field down.
void GLDialog::choose(int j) {
    void (*cb)(int) = m_cb;
    void (*pcb)(int, const char*) = m_promptCb;
    const std::string text = m_field.text();
    reset();
    if (pcb) pcb(j, text.c_str());
    else if (cb) cb(j);
}

// The alert: everything in OS points, so it is the same size on every screen. Drawn order only -- a button's index,
// Return (0) and Escape (the last) don't depend on where it sits. One button fills the width; two sit side by side,
// the LAST on the left; three or more stack, the last set apart at the bottom, or make two columns (an odd last one
// spanning both) when a stack would not fit the screen.
void GLDialog::layout() {
    using namespace GLW;
    m_layoutU = osPt(1);
    const float pad   = osPt(9);
    const float gap   = osPt(6);
    const float rowH  = tok(TOK_BTN_L);
    const float linkH = tok(TOK_BAR_BTN);
    const float lastGap = osPt(16);                        // above a stack's last button

    float pw = osPt(!m_pad.empty() || (m_hasField && m_field.lines() > 1) ? 420 : 276);   // a script, or two columns
    const CGRect safe = GLW::menuRect();   // I.2: centred clear of the island and home bar
    m_layoutY = safe.origin.y;
    const float maxW = safe.size.width - osPt(6) * 2.0f;
    if (pw > maxW) pw = maxW;
    const float innerW = pw - pad * 2.0f;
    const float colW   = (innerW - gap) * 0.5f;

    m_title.set(m_titleText.c_str(), TXT_BTN_L, UITextAlignmentLeft, innerW);

    // K.7-1b (C-8): the footer row ("Mod: <pack>", and the mute link at its right), then the rest of the panel
    // without the body; the body gets what is left of the safe height and is cut to it with an ellipsis.
    float footerRowH = 0.0f;
    float linkW = 0.0f;
    if (!m_footerText.empty() || m_hasLink) {
        if (m_hasLink) { linkW = m_link.fitWidth(); m_link.setRect(CGRectMake(0, 0, linkW, linkH)); }
        m_footer.set(m_footerText.c_str(), TXT_BODY, UITextAlignmentLeft, std::max(osPt(40), innerW - linkW - (m_hasLink ? osPt(8) : 0.0f)));
        footerRowH = std::max(m_footer.height(), m_hasLink ? linkH : 0.0f);
    } else m_footer.clear();
    const float fieldH = m_hasField ? std::max(touchFloor() > 0.0f ? 0.0f : tok(TOK_FIELD), m_field.heightForLines(m_field.lines())) : 0.0f;
    // The field's hit box and the first button's both reach out to the floor: keep them apart.
    const float fieldGap = !m_hasField ? osPt(14) : std::max(osPt(14), touchFloor() > 0.0f ? touchFloor() - (fieldH + rowH) * 0.5f : 0.0f);
    // The footer link's and the last button's too.
    const float footGap = m_hasLink ? std::max(osPt(10), touchFloor() - (linkH + rowH) * 0.5f) : osPt(10);
    // PAD.12: the button list, a column per half.
    const int padRows = ((int)m_pad.size() + 1) / 2;
    m_padColW = colW;
    m_padGlyphW = GLW::padGlyphSize() * 2.0f + osPt(2);
    float lineH = GLW::padGlyphSize();
    for (PadRow& r : m_pad) {
        r.label.set(r.text.c_str(), TXT_BODY, UITextAlignmentLeft, std::max(osPt(40), colW - m_padGlyphW - osPt(6)));
        r.none.set(r.code < 0 ? "-" : GLW::padGlyphOf(r.code) < 0 ? eden_padbind_code_label(r.code) : "", TXT_BODY, UITextAlignmentLeft);
        lineH = std::max(lineH, r.label.height());
    }
    m_padRowH = lineH + osPt(3);
    const float padH = m_pad.empty() ? 0.0f : osPt(8) + padRows * m_padRowH;

    const float chromeH = pad + m_title.height() + padH
             + (m_hasField ? osPt(12) + fieldH : 0.0f)
             + fieldGap + pad
             + (footerRowH > 0.0f ? footGap + footerRowH : 0.0f);
    bool stack = m_nButtons >= 3;
    float buttonsH = 0.0f;
    if (stack) {
        buttonsH = m_nButtons * rowH + (m_nButtons - 2) * gap + lastGap;
        m_body.set(m_bodyText.c_str(), TXT_DIALOG, UITextAlignmentLeft, innerW);
        stack = chromeH + buttonsH + m_body.height() <= safe.size.height - osPt(12);
    }
    if (!stack) {
        const int rows = m_nButtons <= 2 ? 1 : (m_nButtons + 1) / 2;
        buttonsH = rows * (rowH + gap) - gap;
    }
    bool small = false;                                    // buttons in columns share one text size
    const int inCols = stack || m_nButtons < 2 ? 0 : m_nButtons == 2 ? 2 : m_nButtons & ~1;
    for (int j = 0; j < inCols; j++) small = small || m_btn[j].stepsDown(colW);
    for (int j = 0; j < m_nButtons; j++) m_btn[j].setSmallText(small && j < inCols);
    const float fixedH = chromeH + buttonsH;
    m_bodyShown = m_bodyText;
    m_body.set(m_bodyShown.c_str(), TXT_DIALOG, UITextAlignmentLeft, innerW);
    const float maxBodyH = safe.size.height - osPt(12) - fixedH;
    if (!testNoClamp && !m_body.empty() && m_body.height() > maxBodyH) {
        const float keep = std::max(maxBodyH, m_body.lineHeight());
        size_t lo = 0, hi = m_bodyText.size();   // the longest prefix (+ "...") that fits
        while (lo < hi) {
            size_t mid = (lo + hi + 1) / 2;
            while (mid > lo && ((unsigned char)m_bodyText[mid] & 0xC0) == 0x80) mid--;   // not inside a UTF-8 sequence
            if (mid <= lo) { hi = lo; break; }
            m_body.set((m_bodyText.substr(0, mid) + "...").c_str(), TXT_DIALOG, UITextAlignmentLeft, innerW);
            if (m_body.height() <= keep) lo = mid; else hi = mid - 1;
        }
        m_bodyShown = m_bodyText.substr(0, lo) + "...";
        m_body.set(m_bodyShown.c_str(), TXT_DIALOG, UITextAlignmentLeft, innerW);
    }
    float ph = fixedH + (m_body.empty() ? 0.0f : m_body.height());

    const float px = safe.origin.x + (safe.size.width  - pw) * 0.5f;
    const float py = safe.origin.y + (safe.size.height - ph) * 0.5f;
    m_panel = CGRectMake(px, py, pw, ph);

    m_titleTop = py + ph - pad;
    m_bodyTop  = m_titleTop - m_title.height();
    if (footerRowH > 0.0f) {
        m_footerTop = py + pad + footerRowH - (footerRowH - m_footer.height()) * 0.5f;
        if (m_hasLink) m_link.setRect(CGRectMake(px + pw - pad - linkW, py + pad, linkW, footerRowH));
    }

    m_padTop = m_titleTop - m_title.height() - osPt(8);
    float rowTop = (m_body.empty() ? m_titleTop - m_title.height() - padH
                                   : m_bodyTop - m_body.height()) - osPt(14);
    if (m_hasField) {
        rowTop += osPt(14) - osPt(12);
        m_field.setRect(CGRectMake(px + pad, rowTop - fieldH, innerW, fieldH));
        // The iOS keyboard lifts the view only as far as this rect's bottom: the field alone left
        // the buttons under the keyboard (T.B1). The whole panel keeps them, and the title, on screen.
        m_field.setKeepVisible(m_panel);
        rowTop -= fieldH + fieldGap;
    }
    for (int j = 0; j < m_nButtons; j++) {
        float x = px + pad, y = rowTop, w = innerW;
        if (m_nButtons == 2) {
            w = colW;
            if (j == 0) x += colW + gap;                   // the action on the right
        } else if (stack) {
            y -= j * (rowH + gap) + (j == m_nButtons - 1 ? lastGap - gap : 0.0f);
        } else if (m_nButtons > 2) {
            y -= (j / 2) * (rowH + gap);
            if (j % 2 == 1 || j != m_nButtons - 1) { w = colW; x += (j % 2) * (colW + gap); }
        }
        m_btn[j].setRect(CGRectMake(x, y - rowH, w, rowH));
    }
    std::vector<GLW::Button*> hb;
    for (int j = 0; j < m_nButtons; j++) hb.push_back(&m_btn[j]);
    if (m_hasLink) hb.push_back(&m_link);
    spreadHits(hb, m_hasField ? &m_field : NULL);
}

void GLDialog::update(float etime) {
    (void)etime;
    if (!m_active) return;

    Input* input = Input::getInput();
    itouch* touches = input->getTouches();
    static const int usage_id = TOUCH_DIALOG;

    if (m_hasField) {
        const GLW::TextField::Event ev = m_field.update();
        if (ev == GLW::TextField::EV_COMMIT) { choose(0); return; }
        if (ev == GLW::TextField::EV_CANCEL) { choose(m_nButtons - 1); return; }
    }

    for (int i = 0; i < MAX_TOUCHES; i++) {
        if (touches[i].inuse == 0 && touches[i].down == M_DOWN) {
            touches[i].inuse = usage_id;
            for (int j = 0; j < m_nButtons; j++)
                m_btn[j].setPressed(m_btn[j].hit(touches[i].mx, touches[i].my));
            if (m_hasLink) m_link.setPressed(m_link.hit(touches[i].mx, touches[i].my));
        }
        if (touches[i].inuse == usage_id && touches[i].down == M_RELEASE) {
            int chosen = -1;
            for (int j = 0; j < m_nButtons; j++) {
                m_btn[j].setPressed(false);
                if (m_btn[j].hit(touches[i].mx, touches[i].my)) chosen = j;
            }
            const bool onLink = m_hasLink && m_link.hit(touches[i].mx, touches[i].my);
            m_link.setPressed(false);
            const bool onField = m_hasField && m_field.hit(touches[i].mx, touches[i].my);
            touches[i].inuse = 0;
            touches[i].down = M_NONE;
            if (chosen >= 0) { choose(chosen); return; }
            if (onLink) { endOwned(END_LINK); return; }
            // Tapping the field re-raises the keyboard after the player dismissed it (iOS).
            if (onField) m_field.focus();
        }
    }
}

bool GLDialog::escape() {
    GLDialog* d = getDialog();
    if (!d->m_active) return false;
    if (!d->m_field.focused()) d->choose(d->m_nButtons - 1);
    return true;
}

void GLDialog::render() {
    if (!m_active) return;
    if (m_layoutU != GLW::osPt(1) || m_layoutY != GLW::menuRect().origin.y) layout();

    GLW::begin2D();
    // UX.7: the dialog draws last, so it takes the focus from the screen under it. Return is button 0
    // only where that was already the rule (a prompt) or there is nothing else to choose; a two-button
    // confirm (Delete / Cancel) wants its button focused first. A controller starts on the safe button of a confirm.
    bool confirm = m_nButtons == 2;
    for (int j = 0; j < m_nButtons; j++) confirm = confirm || m_btn[j].tone() == GLW::Button::TONE_DANGER;
    GLW::Focus::screen(this, (m_hasField || m_nButtons == 1) ? &m_btn[0] : NULL, true, confirm ? &m_btn[m_nButtons - 1] : NULL);

    GLW::fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), GLW::kScrim);
    GLW::debugDropRecorded();
    GLW::bevel(m_panel, GLW::BEVEL_WINDOW);

    const float tx = m_panel.origin.x + GLW::osPt(9);
    m_title.drawShadowed(tx, m_titleTop, GLW::kText, GLW::kWhite);
    if (!m_body.empty()) m_body.drawShadowed(tx, m_bodyTop, GLW::kText, GLW::kWhite);
    if (m_counted >= 0) {
        updateCounter();
        m_counter.draw(m_panel.origin.x + m_panel.size.width - GLW::osPt(9) - m_counter.width(), m_titleTop, GLW::kTextSecondary);
    }

    const int padRows = ((int)m_pad.size() + 1) / 2;
    for (int k = 0; k < (int)m_pad.size(); k++) {
        PadRow& r = m_pad[k];
        const float x = tx + (k / padRows) * (m_padColW + GLW::osPt(6));
        const float yMid = m_padTop - (k % padRows + 0.5f) * m_padRowH;
        const int codes[2] = { r.code, r.code2 };
        for (int n = 0; n < 2; n++) {
            const int g = codes[n] >= 0 ? GLW::padGlyphOf(codes[n]) : -1;
            if (g < 0) continue;
            Pen::textured(true);
            Pen::color(1, 1, 1, 1);
            GLW::drawPadGlyph(g, x + n * (GLW::padGlyphSize() + GLW::osPt(2)), yMid);
        }
        if (!r.none.empty()) r.none.draw(x, yMid + r.none.height() * 0.5f, GLW::kText);
        r.label.draw(x + m_padGlyphW + GLW::osPt(6), yMid + r.label.height() * 0.5f, GLW::kText);
    }
    if (m_footer.empty() == false) m_footer.draw(tx, m_footerTop, GLW::kTextSecondary);
    if (m_hasLink) m_link.render();
    if (m_hasField) m_field.render();
    for (int j = 0; j < m_nButtons; j++) m_btn[j].render();

    GLW::end2D();
}
