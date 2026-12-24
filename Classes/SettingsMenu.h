//
//  SettingsMenu.h
//  prototype
//
//  Created by Ari Ronen on 11/4/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
#ifndef Eden_SettingsMenu_h
#define Eden_SettingsMenu_h



#include "Texture2D.h"
#include "Input.h"
#include "GLWidgets.h"
#include <string>
#include <vector>

class KeybindsMenu;
// The settings screen: a list over the shared kSettings[] table (port/src/seam/Settings.cpp), reached through the
// eden_settings_* accessors. The panel is the same size on every tab; dependent rows are indented and muted while
// their parent toggle is off.
// UI.24: heading rows are category headers (their hint a line under them). An enum of up to 4 short
// options is a segmented group; a longer one is a -> row that opens a page of radio rows.

class SettingsMenu{
public:
    SettingsMenu();
    ~SettingsMenu();
    void update(float etime);
    void render();
    void load();
    std::string getNewWorldName();
    // Stage 5.3's programmatic entry point into the keybinds list; since U.4 it selects the Keys
    // tab. Exists so harnesses can reach it without hit-testing a rail tile.
    void showKeybinds();
    // Stage 5.5: open on the first tab of Settings proper — not on whatever child or tab a
    // previous visit left behind. The in-game pause menu calls this as it opens the screen.
    void resetView();
    // U.3: Escape. Cancels an armed key or button capture, else closes the whole screen (as Back does).
    void back();
    CGRect backRect() const { return m_back.rect(); }   // --ui-selftest: the titlebar's Back
    CGRect defaultsRect() const { return m_defaults.rect(); }   // the Keys tab's Defaults
    bool keyRect(int keybind, CGRect* r);              // Keys tab: that action's key button
    bool padRect(int padbind, CGRect* r);              // Controller page: that action's button
    // Harness entry points: --shot captures every tab, and --ui-selftest asks where a row's control
    // is (showRow switches to that row's tab, scrolls it into view and returns the control's
    // rect in point space) instead of hard-coding a layout. The Keys tab has no settings
    // rows (tabRowCount 0): its content is KeybindsMenu. tabName() is the shot suffix ("gameplay").
    int  tabCount() const;
    void showTab(int t);
    const char* tabName(int t) const;
    int  tabRowCount(int t);
    bool showRow(const char* key, CGRect* control);
    // SX.1: tabCount() counts the rail's tabs THEN the sub-pages (kPages[]); views >= railTabCount()
    // are pages, tabName() of a page is "<tab>-<page>". currentTab() is the shown view.
    int  railTabCount() const;
    int  currentTab() const { return m_tab; }
    // SX.6: the hint a shown row draws (the This world heading's is the multiplayer badge in a session);
    // NULL if the row is not on any view in the current scope (world rows on the title screen).
    const char* rowHint(const char* key);
    // UI.24: an enum row that has a radio page. openChoice() shows it (false: no such row, or the row is
    // segmented); choiceOpen() says whether one is shown; choiceRect() is option `opt`'s row on it.
    bool openChoice(const char* key);
    bool choiceOpen() const { return m_choice >= 0; }
    bool choiceRect(int opt, CGRect* r);

	CGRect rect_settings;


	int world_counter;

private:
    void build();                      // kSettings[] rows -> tabs, once
    void selectTab(int t);             // switch tab: reset scroll, rebuild that tab's labels
    void showAndHighlight(int k);
    bool upLevel();                    // SX.1: from a radio page or sub-page, up one level; false on a tab
    void showChoice(int si);           // UI.24: settings row si's radio page, over the current view
    int  listRow(int si) const;        // the list row showing settings row si, -1 none
    void buildRows();                  // the current tab's row labels + widget state
    void layout();                     // panel/rail/rows from SCREEN_* (per frame; labels only on change)
    void syncRows();                   // every row's value, readout, label and mute from the model (per frame)
    void applyChange(int k, GLW::RowList::Event ev);   // what the player did to row k, into the model
    void editText(int k);              // MP.8: the Matchmakers prompt
    static void textPromptCb(int chosen, const char* text);
    bool rowMuted(int k) const;        // its parent toggle is off
    bool capturing() const;            // waiting for a key (Keys) or a controller button (Controller page)
    void cancelCapture();

    bool m_built;
    int  m_builtWorld;                 // SX.6: world in play when build() ran (-1 never); a change rebuilds
    int  m_builtTouch;                 // FX-12: eden_effective_input_is_touch() when build() ran; a change rebuilds
    int  m_builtMp;                    // SX.6: MpWorld::active() then; a change rebuilds the labels (badge)
    bool m_seeded;                     // eden_settings_loaded() seen; rows live from then on
    int  m_tab;                        // selected view: a rail tab, or (SX.1) a sub-page after them
    int  m_builtTab;                   // the tab buildRows() last built, -1 = stale
    std::vector<std::vector<int> > m_tabRows;   // per view (tab or page), kSettings[] indices in table order

    GLW::Label      m_title;
    GLW::Button     m_back;
    GLW::Button     m_defaults;            // U.4: the Keys tab's titlebar action; SX.1: a page's reset too
    GLW::IconRail   m_rail;
    GLW::RowList m_rl;                 // UI.7: the current tab's rows (the Keys tab's are m_keys->list())
    int  m_choice;                     // UI.24: the settings row whose radio page is shown, -1 none
    int  m_choiceFirst;                // the list row of option 0 on it (a hint line may sit above)
    std::vector<int> m_si;             // list row k's kSettings[] index, -1 for a line of the screen's own
    std::vector<int> m_pad;            // list row k's controller action (eden_padbind_*), -1 for the rest
    GLW::Label m_padCapture;           // "Press a button"
    CGRect m_panel, m_content;
    float  m_titleY;
    float  m_builtU;                   // osPt(1) the labels were built at; a change rebuilds them
    int    m_railTouch;                // a touch that went down on the rail, -1 none
    KeybindsMenu* m_keys;              // U.4: the Keys tab's content
};


#endif
