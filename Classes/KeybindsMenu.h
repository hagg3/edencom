//
//  KeybindsMenu.h
//  Eden
//
//  The GL keybinds list (Phase N Stage 5.3, WORKING/phase-n-stage3plus-plan-2026-09-05.md): every
//  rebindable action with its current key, drawn with the widget kit (Classes/GLWidgets.h) and
//  reading the Stage 5.2 keybind model (the KEYBINDS section of port/src/seam/Settings.cpp, a
//  SHARED seam file — so this list and the web build's Keys tab are two front-ends over one table).
//
//  U.4 (WORKING/ui-rework-plan-2026-10-11.md): it is no longer a screen. It is the CONTENT of
//  SettingsMenu's Keys tab — SettingsMenu owns the panel, the titlebar (Back, title, Defaults), the
//  rail, the touch claim and the scroll gestures, and hands this the content rect, the scrollbar
//  rect and the touches that land on a row. What lives here is only what is keybind-shaped: the
//  rows (group headings + RowList rows of action, "also X", key button), the capture modal, and
//  refreshing button text when a capture resolves. Web --wrap's SettingsMenu::update/render to
//  no-ops on the retired web build, so it never drew there.
//
//  CAPTURE. Tapping a row's key button arms the model's one capture slot
//  (eden_keybind_capture_begin); the next key the platform input layer sees is fed to
//  eden_keybind_capture_feed instead of being played. Escape cancels (the model consumes it, so it
//  never reaches the menu key). See that function for why arming lives in the model.
//
#ifndef Eden_KeybindsMenu_h
#define Eden_KeybindsMenu_h

#include "GLWidgets.h"
#include <string>
#include <vector>

// Array capacity for rows (rows + group headings). The model has 26 rows in 4 groups today.
#define KB_MAX_ITEMS 40

class KeybindsMenu {
public:
    KeybindsMenu();
    ~KeybindsMenu();

    // The rows, once (the first time the tab is entered): a SECTION per group, then a TEXT row per action
    // whose button is its key. UI.7: they are a GLW::RowList, so the screen's row tokens land here too.
    void build();
    void refresh();                    // every key button's text from the model (Defaults, capture)
    void layout(CGRect content, CGRect bar);
    GLW::RowList& list()               { return m_list; }

    // Input, under SettingsMenu's touch claim: the screen feeds the list's touches, then pump() arms a
    // capture for a key button that was tapped.
    void pump();
    void poll();                       // a capture that resolved since last frame -> refresh()

    bool capturing() const;
    // --ui-selftest: scroll model row `mi` into view and return its key button's rect.
    bool keyRect(int mi, CGRect* r);
    void cancelCapture();

    void render();                     // rows + scrollbar; the caller has set up the GL state
    void renderCapture(CGRect panel);  // the "Press a key" modal, over the whole screen

private:
    KeybindsMenu(const KeybindsMenu&);
    KeybindsMenu& operator=(const KeybindsMenu&);

    std::vector<int> m_mi;             // per list row: the model index, -1 for a group heading
    bool  m_built;
    bool  m_wasCapturing;
    CGRect m_content, m_bar;
    GLW::RowList m_list;
    GLW::Label   m_capture;
};

#endif
