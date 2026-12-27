//
//  WorldPropertiesMenu.h
//  Eden
//
//  The world list's Properties screen.
//  The New World screen's frame (GLW::railFrame): titlebar Back · "<name> Properties" · Save, and
//  two rail tiles --
//    World   (UIICON_INFO): the world's last in-game photo (camera mode's `<world file>.png`, H.16)
//            with its name, height, type and file size beside it; the name field; read-only rows
//            (seed, height, saved land, signs, golden cubes, created / last saved, converted from,
//            original kept).
//    Terrain (UIICON_MOUNTAIN): a Classic world's generator settings -- New World's Classic rows
//            over the same option tables (ClassicOptions.h); seed and height are not editable (a
//            new seed is a new world). Flat / Normal show their type only; an unconverted `.eden`
//            says to play it once first.
//  Opened from the world list only, so the world is closed and nothing re-streams. Save is enabled
//  once something differs; a name-only change saves at once, a terrain change asks first (GLDialog).
//  Saving is FileManager::applyWorldProperties(): one committed batch -- a newer WORLD_HEADER and a
//  newer GENERATOR -- with no format change (the newest committed singleton wins). Back discards.
//
#ifndef Eden_WorldPropertiesMenu_h
#define Eden_WorldPropertiesMenu_h

#include "GLWidgets.h"
#include "WorldProps.h"
#include "Util.h"        // WorldNode
#include <string>

#define WP_MAX_ROWS 26   // both tabs: up to 16 World rows + 8 Terrain rows
#define WP_MAX_OPTS 5

class Texture2D;
struct NWOption;

// The facts My Worlds' detail pane shares with this screen.
std::string wp_bytes(unsigned long long n);                    // "3.5 MB"
const char* wp_heightName(int height);
std::string wp_typeName(const WorldProps& p);
Texture2D*  wp_loadPhoto(const std::string& key, float* aspect);   // NULL = none; the caller deletes

class WorldPropertiesMenu {
public:
    WorldPropertiesMenu();
    ~WorldPropertiesMenu();

    // Reads the world (FileManager::readWorldProperties) and opens on the World tab. False: the file
    // could not be read, and nothing opens. `node` is the list entry, renamed in place on a save.
    bool open(WorldNode* node);
    void close();
    bool isOpen() const       { return m_open; }
    void back();              // Escape / Back: closes at once, or asks "Discard changes?" when saveEnabled() (UX.9)
    void update(float etime);
    void render();

    // What the Save button does: nothing while saveEnabled() is false; the confirm first when the
    // terrain changed. --ui-selftest drives it through a tap; this is the same call.
    void save();
    bool saveEnabled() const;
    bool nameChanged() const;
    bool terrainChanged() const;
    bool weatherLockChanged() const;   // AT.1c: Lock weather
    bool skyLockChanged() const;   // DN.6: Lock time of day
    bool lampLightChanged() const;   // LM.2: Lamp light
    int  editedLampMode() const;     // the LIGHT_MODE_* the Lamp light row shows
    void editedGenerator(ClassicGen* g) const;   // the Terrain tab's values over the world's record
    int  lastResult() const   { return m_lastResult; }   // the last applyWorldProperties() (-2 none)
    const WorldProps& props() const { return m_props; }

    // --- harness surface (--ui-selftest / --shot / --props-selftest): point space, y up ---------
    // controlRect: "back", "save", "name" (the field), "photo". tabRect: a rail tile (0 World,
    // 1 Terrain). "plain" (the Plain copy button) scrolls into view first. rowVisible: the key is in the current tab's list. value(): a read-only row's text.
    CGRect controlRect(const char* which);
    CGRect tabRect(int t);
    int    tab() const        { return m_tab; }
    void   showTab(int t);
    bool   rowVisible(const char* key) const;
    bool   rowEditable(const char* key) const;
    bool   choiceRect(const char* key, int option, CGRect* r);
    int    choice(const char* key) const;          // the selected option's VALUE, -1 if none
    bool   toggleRect(const char* key, CGRect* r);
    bool   toggle(const char* key) const;
    bool   sliderRect(const char* key, CGRect* r);
    const char* value(const char* key) const;
    const char* text(const char* key) const;
    bool   focused(const char* key) const;
    void   blurFields();
    bool   hasPhoto() const   { return m_photo != NULL; }

    enum { TAB_WORLD = 0, TAB_TERRAIN = 1, TABS = 2 };

private:
    WorldPropertiesMenu(const WorldPropertiesMenu&);
    WorldPropertiesMenu& operator=(const WorldPropertiesMenu&);

    struct Row {
        int kind;
        const char* key;
        std::string title, hint, value;
        const NWOption* opts; int nOpts;
        int tab;
    };
    void addRow(int tab, int kind, const char* key, const char* title, const char* hint,
                const char* value = "", const NWOption* opts = NULL, int nOpts = 0);
    void buildRows();
    void buildList();                           // m_rows + the world's values -> the RowList's rows
    void buildLabels();
    void layout();
    int  rowOf(const char* key) const;          // m_rows index, or -1
    int  choiceOf(int r) const;                 // a CHOICE row's selected option / a SLIDER row's detent
    const GLW::TextField* nameField() const;    // the name row's field, NULL when it is read-only
    bool reveal(int r);
    void selectTab(int t);
    void loadPhoto();
    void commit();                              // applyWorldProperties, then close or report
    void askPlainCopy();                        // the Plain copy row: confirm, then savePlain
    void savePlain();
    static void plainCb(int chosen);
    std::string trimmedName() const;
    static void confirmCb(int chosen);

    bool m_open;
    int  m_tab;
    WorldNode* m_node;
    std::string m_fileName;
    WorldProps m_props;
    int  m_lastResult;

    Row  m_rows[WP_MAX_ROWS];
    int  m_nAll;                                // rows built for this world (both tabs)
    bool m_labelsBuilt;
    float m_builtU;
    int  m_builtTab;

    GLW::Label      m_title;
    GLW::Button     m_back, m_save;
    GLW::IconRail   m_rail;
    GLW::RowList    m_rl;                       // UI.7: one row per m_rows entry (same index); the other tab's are hidden

    // The photo row (World tab, first): the picture or its placeholder, and four lines beside it.
    Texture2D* m_photo;
    float  m_photoAspect;
    CGRect m_photoRect;
    float  m_photoRowTop;
    GLW::Label m_photoName, m_photoLine[3], m_noPhoto;

    CGRect m_panel, m_content;
    float  m_titleY;
    int    m_railTouch;
};

#endif
