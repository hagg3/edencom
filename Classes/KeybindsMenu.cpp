//
//  KeybindsMenu.cpp
//  Eden
//
//  See KeybindsMenu.h. Since U.4 this is the Keys tab's content inside SettingsMenu, not a screen
//  of its own: no scrim, panel, titlebar or touch claim here — SettingsMenu owns all four.
//
#include "KeybindsMenu.h"
#include "Globals.h"
#include "Util.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;

// The Stage 5.2 model, in the shared seam file port/src/seam/Settings.cpp.
#include "eden_settings.h"

KeybindsMenu::KeybindsMenu() {
    m_built = false;
    m_wasCapturing = false;
    m_content = m_bar = CGRectMake(0, 0, 0, 0);
}

KeybindsMenu::~KeybindsMenu() {}

void KeybindsMenu::build() {
    using namespace GLW;
    if (m_built) return;
    m_built = true;

    // Rows: a heading wherever the group changes, then its rows. Rows with no native
    // implementation (fullscreen, settings) are hidden, as eden_settings_native_hidden() does.
    std::vector<RowList::Row> rows;
    m_mi.clear();
    const char* curGroup = NULL;
    const int n = eden_keybind_count();
    for (int i = 0; i < n && (int)rows.size() < KB_MAX_ITEMS - 1; ++i) {
        if (eden_keybind_native_hidden(i)) continue;
        const char* g = eden_keybind_group(i);
        if (!curGroup || std::strcmp(g, curGroup) != 0) {
            RowList::Row h;
            h.kind = RowList::SECTION;
            h.title = g;
            if (!rows.empty()) rows.back().noRule = true;   // no hairline over a heading
            rows.push_back(h);
            m_mi.push_back(-1);
            curGroup = g;
        }
        RowList::Row r;
        r.kind = RowList::TEXT;
        r.title = eden_keybind_label(i);
        // THE SECONDARY IS NOT ON THE BUTTON (Stage 5.3): a binding the player cannot change does
        // not belong inside the control that changes bindings. It is the row's second line.
        const int sec = eden_keybind_secondary(i);
        if (sec != 0) r.hint = std::string("also ") + eden_keybind_code_label(sec);
        r.boxW = 96;       // compact, like a settings stepper
        r.labelPt = 20;
        rows.push_back(r);
        m_mi.push_back(i);
    }
    m_list.setRows(rows);
    m_capture.set("Press a key -- Esc to cancel", du(24), UITextAlignmentCenter);
    refresh();
}

void KeybindsMenu::refresh() {
    for (int k = 0; k < (int)m_mi.size(); ++k) {
        if (m_mi[k] < 0) continue;
        const char* primary = eden_keybind_code_label(eden_keybind_get(m_mi[k]));
        m_list.setTextLabel(k, primary && primary[0] ? primary : "--");
    }
}

void KeybindsMenu::layout(CGRect content, CGRect bar) {
    build();
    m_content = content;
    m_bar = bar;
    m_list.layout(content, bar);
}

// A tap on a key button arms the capture; the model takes the next key.
void KeybindsMenu::pump() {
    int k;
    GLW::RowList::Event ev;
    while (m_list.takeChange(&k, &ev))
        if (ev == GLW::RowList::EV_TEXT && k >= 0 && k < (int)m_mi.size() && m_mi[k] >= 0) eden_keybind_capture_begin(m_mi[k]);
}

bool KeybindsMenu::keyRect(int mi, CGRect* r) {
    for (int k = 0; k < (int)m_mi.size(); ++k) {
        if (m_mi[k] != mi) continue;
        build();
        m_list.layout(m_content, m_bar);
        m_list.showRow(k);
        layout(m_content, m_bar);
        CGRect rr;
        if (m_list.controlRect(k, &rr) && r) *r = rr;
        return true;
    }
    return false;
}

bool KeybindsMenu::capturing() const { return eden_keybind_capture_active() >= 0; }

void KeybindsMenu::cancelCapture() { eden_keybind_capture_cancel(); }

// A capture that resolved (the platform fed a key into the model) leaves stale button text.
// Polling one int per frame is cheaper than a callback and cannot get out of sync with a capture
// the model cancelled on its own.
void KeybindsMenu::poll() {
    const bool c = capturing();
    if (m_wasCapturing && !c) refresh();
    m_wasCapturing = c;
}

void KeybindsMenu::render() { m_list.render(); }

// The capture overlay is a second scrim over the whole screen rather than a badge on the row: a
// capture swallows the NEXT key press wherever it lands, so the modal state has to look modal or
// the player will keep typing at a screen that is no longer listening to them.
void KeybindsMenu::renderCapture(CGRect panel) {
    using namespace GLW;
    if (!capturing()) return;
    fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), kScrim);
    const float bh = du(56), bw = std::min<float>(panel.size.width - du(40), du(480));
    const CGRect box = CGRectMake(panel.origin.x + (panel.size.width - bw) * 0.5f, (SCREEN_HEIGHT - bh) * 0.5f, bw, bh);
    bevel(box, BEVEL_WINDOW);
    m_capture.drawCentered(box.origin.x + box.size.width * 0.5f,
                           box.origin.y + box.size.height * 0.5f + m_capture.height() * 0.5f, kText);
}
