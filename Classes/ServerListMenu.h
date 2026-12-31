//
//  ServerListMenu.h
//  Eden
//
//  The Multiplayer screen, opened by the home screen's Multiplayer tile. A full screen over the menu
//  background: a bar of Back · Username · Join · + · refresh · three tabs, over a full-width list of
//  two-line rows (name; players, ping, message; a lock) with a -> button on each for its details.
//  Suggested = up to 10 listed servers with players, busiest first (none: the first 10 listed);
//  Show all = every listed server; Custom = the saved servers. With no matchmaker set there is only
//  Custom, and the title takes the tabs' place.
//
//  It also owns the join's UI: the password prompt (GLDialog::prompt, secure), the Connecting window
//  (stage line, bar, the welcome/MOTD lines, Cancel) and the one error dialog (Retry · Edit/Save
//  server · Back). A session's Exit lands back here (Menu::activate). Data: Classes/MpServers.h.
//
#ifndef Eden_ServerListMenu_h
#define Eden_ServerListMenu_h

#include "GLWidgets.h"
#include "MpServers.h"
#include <string>
#include <vector>

class ServerFormMenu;

#define SL_MAX_VISIBLE 80   // a 4K window at 1x shows about 70; row i is drawn by m_rowUi[i % SL_MAX_VISIBLE]

class ServerListMenu {
public:
    enum Tab { TAB_SUGGESTED, TAB_ALL, TAB_CUSTOM };

    ServerListMenu();
    ~ServerListMenu();

    void open();              // reads servers.txt, probes every row
    void close();
    bool isOpen() const       { return m_open; }
    bool back();              // Escape: the form / Connecting / the list, in that order; 1 = consumed
    void update(float etime);
    void render();

    // The form's close (ServerFormMenu::close).
    void formClosed(int outcome, int row, bool thenJoin);

    // --- harness surface (--ui-selftest / --shot): point space, y up ---------------------------
    // controlRect: "back", "add", "refresh", "join", "profile" (Username), "emptyadd", "list",
    // "tabs", "tab0".."tab2", "info" (the selected row's -> button), "cancel" (Connecting).
    // rowRect: a server's row (false when scrolled out of view).
    CGRect controlRect(const char* which);
    bool   rowRect(int index, CGRect* r);
    int    selected() const   { return m_sel; }
    int    tab() const        { return m_tab; }      // a Tab
    void   showTab(int t);
    bool   tabsShown() const  { return m_mmOn; }
    int    rowCount() const   { return count(); }    // rows on the shown tab
    void   select(int i);
    bool   connecting() const { return m_connecting; }
    int    probesPending() const { return m_pending; }
    ServerFormMenu* form()    { return m_form; }
    // --shot: fake the Connecting window at a stage (no socket), or show a canned error.
    void   debugConnecting(int stage, float progress, const char* const* lines, int n);
    void   debugError(int err, const char* text);
    void   debugPassword(bool again);
    void   join(int row);     // a tap on the selected row / Join

    // The join in flight (for the prompt, the error dialog and Retry).
    struct Pending {
        int row;              // -1 = a direct connect (Join now)
        std::string host, label, password;
        int port;
        bool remember;        // Join and remember / the form's toggle (direct: nothing to save to)
        int  locked = -1;     // what the list said (-1 unknown, 0 open, 1 password); the matchmaker's too
    };

private:
    ServerListMenu(const ServerListMenu&);
    ServerListMenu& operator=(const ServerListMenu&);

    void layout();
    void buildRow(int index);
    void openDetails(int index);   // the row's -> button: the server form
    int  suggestedCount() const;
    void startJoin(const Pending& p);
    void continueJoin();      // after the profile / the password prompt
    void promptPassword(const char* body);
    void showError(int err, const char* text);
    void pollJoin();
    void renderConnecting();
    std::string displayName(const EdenMpServerRow& r) const;
    int  count() const;       // rows on the shown tab

    static void passwordCb(int chosen, const char* text);
    static void errorCb(int chosen);

    bool m_open;
    ServerFormMenu* m_form;

    std::vector<EdenMpServerRow> m_rows;
    int  m_sel, m_pending;
    int  m_tab, m_mmPending, m_tabHeld;
    bool m_mmOn;
    std::string m_mmEmptyKey;
    bool m_built;
    float m_builtU;

    GLW::Label  m_title, m_empty, m_emptyMm;
    GLW::TabRail m_tabs;
    GLW::Button m_back, m_add, m_refresh, m_join, m_profile, m_emptyAdd;
    GLW::ScrollView m_scroll;
    CGRect m_panel, m_list;
    float  m_titleY, m_rowH, m_phase;
    int    m_hasName;          // what the Username button was labelled for: -1 nothing yet

    struct RowUi {
        GLW::Label title, sub;
        std::string key;      // what it was built from
        CGRect rect;
        CGRect info;          // the -> button's art
    };
    RowUi m_rowUi[SL_MAX_VISIBLE];

    int  m_listTouch, m_barTouch, m_downRow;
    bool m_downInfo;          // the touch went down on m_downRow's -> button
    char m_infoFocus;         // the selected row's -> as a keyboard focus stop (its address is the id)

    // The join.
    Pending m_join_;
    bool m_connecting, m_debugConn;
    EdenMpJoinState m_js;
    GLW::Label m_cTitle, m_cStage;
    std::string m_cTitleKey, m_cStageKey, m_cLineKey[8];
    int m_cN;
    GLW::Button m_cancel;
    CGRect m_cPanel;
    float  m_cInner=0;                     // the text width its labels were built for
    bool m_lockLearnt;
};

#endif
