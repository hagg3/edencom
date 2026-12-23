//
//  ServerFormMenu.h
//  Eden
//
//  MP.6: the server form (Add / Edit / a listed server's details) and the Profile page, one class,
//  opened from the server list (ServerListMenu). The panel is GLW::railFrame()'s with no rail: a
//  GLW::RowList on the content surface and a bar of Back · title · Join now · Save. Edit ends in Move
//  up · Move down · Remove; Profile is the name and a radio row per character.
//
//  Add/Edit write servers.txt through the MpServers.h seam. Join now joins with the typed values and
//  saves nothing (list plan §6: direct connect). Profile stores mp_name / mp_character.
//
//  Keyboard avoidance (§3.2, the Console's rule): when the on-screen keyboard reaches into the
//  panel, the list shrinks to what is above it and scrolls to the focused field. Save stays in the
//  bar, so it is always reachable.
//
#ifndef Eden_ServerFormMenu_h
#define Eden_ServerFormMenu_h

#include "GLWidgets.h"
#include <string>

class ServerListMenu;

class ServerFormMenu {
public:
    enum Mode { MODE_ADD, MODE_EDIT, MODE_PUBLIC, MODE_PROFILE };
    // What closed the form, for the list (ServerListMenu::formClosed).
    enum Outcome { OUT_BACK, OUT_SAVED, OUT_DELETED, OUT_JOIN_NOW, OUT_PROFILE_SAVED };

    explicit ServerFormMenu(ServerListMenu* list);
    ~ServerFormMenu();

    void openAdd();
    void openEdit(int row);
    void openPublic(int listed);       // a matchmaker row, filled in: Save adds it to the saved servers
    void openProfile(bool thenJoin);   // thenJoin: the first Join opened it; Save continues the join
    void close(Outcome o);
    bool isOpen() const      { return m_open; }
    Mode mode() const        { return m_mode; }
    bool back();             // Escape / Back: 1 = consumed (closes; asks "Discard changes?" first when dirty(), UX.9)
    bool dirty() const;      // any field differs from what the form opened with
    void update(float etime);
    void render();

    // Join now's values (valid after OUT_JOIN_NOW).
    std::string joinHost, joinPassword, joinLabel;
    int joinPort, joinLocked;    // joinLocked: -1 unknown, 0 open, 1 password
    bool joinRemember;

    // --- harness surface: point space, y up -----------------------------------------------------
    // controlRect: "back", "save", "joinnow", "label", "address", "password", "remember", "up",
    // "down", "delete", "name", "character.0" .. "character.6". A row is scrolled into view first.
    CGRect controlRect(const char* which);
    bool   saveEnabled() const;
    const char* hint(const char* which) const;   // "address" / "name": the validation hint shown
    GLW::TextField* field(const char* which);
    void   blurFields();

private:
    ServerFormMenu(const ServerFormMenu&);
    ServerFormMenu& operator=(const ServerFormMenu&);

    void open(Mode m);
    void build();
    std::string text(int row) const;
    std::string snapshot() const;
    void layout();
    void validate();
    void save();
    void joinNow();
    void confirmRemove();
    void applyChange(int row, GLW::RowList::Event ev);

    ServerListMenu* m_list;
    bool  m_open, m_thenJoin;
    Mode  m_mode;
    int   m_row;                 // MODE_EDIT: the row being edited
    int   m_character;           // MODE_PROFILE: 0..6
    int   m_locked;              // MODE_PUBLIC: what the matchmaker said
    float m_builtU;
    std::string m_snap;          // snapshot() at open: dirty() compares against it
    // What the fields open with, and the line about the server above them ("" = none).
    std::string m_initLabel, m_initAddr, m_initPass, m_initName, m_labelHolder, m_about;
    bool  m_initRemember;

    // Row indexes, -1 = this mode has no such row.
    int   m_iLabel, m_iAddr, m_iPass, m_iRemember, m_iUp, m_iDown, m_iRemove, m_iName, m_iChar;

    GLW::Label   m_title;
    GLW::Button  m_back, m_save, m_join;
    GLW::RowList m_rl;
    std::string  m_addrHint, m_nameHint;
    bool         m_valid;
    CGRect m_panel, m_content;
    float  m_titleY, m_kbTop;
    int    m_kbRow;              // the focused row the list was last scrolled to
};

#endif
