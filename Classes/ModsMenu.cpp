//
//  ModsMenu.cpp
//  Emod — K.3-5/K.3-6. See ModsMenu.h. The shape is WorldBrowser's: wb-style layout() run every frame
//  (pure rect arithmetic from SCREEN_* plus one-time rasters), claim-at-down / act-at-release touches,
//  a ScrollView, and a harness surface (controlRect / rowRect / entry*).
//
#include "ModsMenu.h"
#include "ContentPack.h"
#include "ModScript.h"
#include "PackInstall.h"
#include "WorldBrowser.h"   // eden_net_*
#include "GLDialog.h"
#include "Graphics.h"
#include "Globals.h"
#include "Util.h"
#include "World.h"
#include "Menu.h"
#include "FileManager.h"
#include "eden_fs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern float SCREEN_WIDTH;
extern float SCREEN_HEIGHT;
extern "C" {
const char* eden_mods_catalogue_url(void);   // port/src/seam/Settings.cpp
int  eden_pick_zip_available(void);          // port/src/seam/Input_native.cpp
void eden_pick_zip_begin(void);
const char* eden_pick_zip_take(void);
int  eden_pick_zip_busy(void);
int  eden_pick_world_available(void);   // AND.8: a phone whose files only the picker reaches
}

#define MM_MAX_ROWS 80   // a 4K window at 1x shows about 70; entry v is drawn by rows[v % MM_MAX_ROWS]
#define MM_MAX_LINES 24

namespace {
const char* const kTabNames[2] = { "Installed", "Get Mods" };
const char* const kFooter = "Changes apply when a world opens";

std::string docs() { return World::getWorld->fm->documents; }
std::string partialPath() { return docs() + "/Packs/.download.partial"; }

const char* stateWord(ContentPack::PackState s) {
    switch (s) {
    case ContentPack::PACK_LOADED:   return "On";
    case ContentPack::PACK_DISABLED: return "Off";
    case ContentPack::PACK_REFUSED:  return "Refused";
    default:                         return "Skipped";   // PACK_NEEDS / PACK_CONFLICT
    }
}

std::string sizeText(long long n) {
    if (n < 0) return std::string();
    char b[32];
    if (n >= (1 << 20)) std::snprintf(b, sizeof(b), "%.1f MB", n / 1048576.0);
    else std::snprintf(b, sizeof(b), "%lld KB", (n + 1023) / 1024);
    return b;
}

std::string joinNeeds(const std::vector<ContentPack::ModRequire>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) {
        if (i) s += ", ";
        s += v[i].id;
        if (!v[i].minVersion.empty()) s += ">=" + v[i].minVersion;
    }
    return s;
}

// The name shown for a row: the pack's name, else its id, else its folder.
std::string packTitle(const ContentPack::ModPack& p) {
    if (!p.name.empty()) return p.name;
    if (!p.id.empty()) return p.id;
    return p.folder;
}
}  // namespace

struct ModsImpl;
static ModsImpl* s_removeOwner = NULL;
static std::string s_removeFolder, s_removeName;
// K.8-3: an install that would replace a pack with an older version waits here for the player's answer.
static ModsImpl* s_downOwner = NULL;
static std::string s_downPath, s_downSha, s_downId, s_downLabel;
static bool s_downTemp = false;
static ModsImpl* s_textOwner = NULL;       // K.7-2b: a text setting's prompt
static int s_textRow = -1;   // s_downPath is a copy the menu owns (the download); removed when answered

struct ModsImpl {
    bool open;
    int  tab;
    std::vector<ContentPack::ModPack> packs;
    int  sel[2];

    // Get Mods
    std::vector<PackInstall::CatalogueEntry> cat;
    bool catLoaded;
    int  catJob;
    std::string catStatus;
    int  dlJob;
    PackInstall::CatalogueEntry dlEntry;
    float dlFrac;
    std::string status;                       // the outcome line (footer)
    std::vector<std::string> installLines;    // the last failed install's validator lines
    int  pickWait;                            // a file dialog is open

    GLW::Label  title, statusL, empty, emptyHint;
    GLW::Label  lines[MM_MAX_LINES];
    GLW::Color  lineColor[MM_MAX_LINES];
    int         nLines;
    GLW::Button back, toggle, up, down, remove, file, install, refresh, settings;
    GLW::TabRail tabs;
    GLW::ListRow rows[MM_MAX_ROWS];
    std::string rowText[MM_MAX_ROWS];
    bool rowBuilt[MM_MAX_ROWS];
    GLW::ScrollView scroll[2];   // per tab
    CGRect panel, list, detail;
    float pitch, titleY;
    float footTop;                    // the top of the pane's buttons (the status note sits on it)
    CGRect progBox;
    float builtU;                     // UI.2: osPt(1) the labels were set at (0 = never)
    bool showTitle, tabsOn, shownTabsOn;
    std::string shownStatus, shownToggle, shownInstall, detailKey, shownEmpty, detailPlain;   // detailPlain: every detail line as text (harness)
    int gen;                                  // bumps on every rescan / catalogue change (the detail's cache key)
    float clock;
    int listTouch, barTouch, downRow, tabTouch;
    // K.7-2b: the settings page
    bool page;
    ContentPack::ModPack pagePack;            // a copy: the list may rescan under the page
    std::vector<ContentPack::SettingValue> pageVals;
    GLW::RowList rl;
    GLW::Label pageTitleL, pageNote;
    std::string shownNote;
    int pageRow = -1;                         // >= 0: the next layout scrolls to this row and highlights it
    int choiceRow;                            // >= 0: the page shows that choice setting's radio rows
    float noteY;
    std::string pageTitleText, shownPageTitle;
    int pageTouch;
    CGRect pageContent;

    ModsImpl() : open(false), tab(0), catLoaded(false), catJob(0), dlJob(0), dlFrac(0), pickWait(0), nLines(0),
                 pitch(30), titleY(0), footTop(0), builtU(0), showTitle(true), tabsOn(false), shownTabsOn(false),
                 gen(0), clock(0), listTouch(-1), barTouch(-1), downRow(-1), tabTouch(-1), page(false), choiceRow(-1), noteY(0), pageTouch(-1) {
        pageContent = CGRectMake(0, 0, 0, 0);
        sel[0] = sel[1] = -1;
        panel = list = detail = CGRectMake(0, 0, 0, 0);
        for (int r = 0; r < MM_MAX_ROWS; r++) rowBuilt[r] = false;
        for (int i = 0; i < MM_MAX_LINES; i++) lineColor[i] = GLW::kText;
    }

    bool catalogueOn() const { const char* u = eden_mods_catalogue_url(); return u && *u; }
    int  count() const { return tab == ModsMenu::TAB_INSTALLED ? (int)packs.size() : (int)cat.size(); }
    int& cur() { return sel[tab]; }
    GLW::ScrollView& sv() { return scroll[tab]; }

    void rescan() {
        std::vector<std::string> loaderLines;
        packs = ContentPack::scanPacks(docs(), &loaderLines);
        gen++;
        if (sel[0] >= (int)packs.size()) sel[0] = (int)packs.size() - 1;
        if (sel[0] < 0 && !packs.empty()) sel[0] = 0;
        for (int r = 0; r < MM_MAX_ROWS; r++) rowBuilt[r] = false;
    }
    // Re-selects the pack that was selected (by folder) after a move or a toggle.
    void rescanKeeping(const std::string& folder) {
        rescan();
        for (size_t i = 0; i < packs.size(); i++)
            if (packs[i].folder == folder) { sel[0] = (int)i; break; }
    }
    const ContentPack::ModPack* pack() const {
        const int s = sel[0];
        return (s >= 0 && s < (int)packs.size()) ? &packs[(size_t)s] : NULL;
    }
    const PackInstall::CatalogueEntry* entry() const {
        const int s = sel[1];
        return (s >= 0 && s < (int)cat.size()) ? &cat[(size_t)s] : NULL;
    }
    // Position among the Packs/ packs (the movable ones), -1 for a fixed row.
    int movablePos(int* total) const {
        int pos = -1, n = 0;
        for (size_t i = 0; i < packs.size(); i++) {
            if (packs[i].fromExtraDir) continue;
            if ((int)i == sel[0]) pos = n;
            n++;
        }
        if (total) *total = n;
        return pos;
    }
    bool canToggle() const {
        const ContentPack::ModPack* p = pack();
        return tab == 0 && p && !p->fromExtraDir && !p->id.empty() && p->state != ContentPack::PACK_REFUSED;
    }
    bool canMove(int delta) const {
        const ContentPack::ModPack* p = pack();
        if (tab != 0 || !p || p->fromExtraDir || p->id.empty()) return false;
        int total = 0;
        const int pos = movablePos(&total);
        return pos >= 0 && pos + delta >= 0 && pos + delta < total;
    }
    bool canRemove() const {
        const ContentPack::ModPack* p = pack();
        return tab == 0 && p && !p->fromExtraDir && !p->folder.empty();
    }
    const char* installed(const std::string& id) const {
        for (size_t i = 0; i < packs.size(); i++)
            if (!packs[i].fromExtraDir && packs[i].id == id) return packs[i].version.c_str();
        return "";
    }

    // --- Get Mods ---------------------------------------------------------------------------
    void startCatalogue() {
        if (catJob) { eden_net_release(catJob); catJob = 0; }
        const char* url = eden_mods_catalogue_url();
        if (!url || !*url) return;
        catStatus.clear();
        catJob = eden_net_fetch(url, NULL, 0);
        if (!catJob) { catStatus = "Couldn't start the request"; catLoaded = true; }
    }
    void setCatalogue(const char* data, size_t len) {
        std::vector<PackInstall::CatalogueEntry> out;
        int dropped = 0;
        std::string err;
        cat.clear();
        sel[1] = -1;
        if (PackInstall::parseCatalogue(data, len, &out, &dropped, &err)) {
            cat = out;
            catStatus.clear();
            if (!cat.empty()) sel[1] = 0;
        } else {
            catStatus = "Couldn't read the catalogue: " + err;
        }
        catLoaded = true;
        gen++;
        for (int r = 0; r < MM_MAX_ROWS; r++) rowBuilt[r] = false;
    }
    void pollCatalogue() {
        if (!catJob) return;
        long long got = 0, total = -1;
        const int st = eden_net_poll(catJob, &got, &total);
        if (st == 0) return;
        if (st > 0) {
            int n = 0;
            const unsigned char* b = eden_net_body(catJob, &n);
            std::string copy(b ? (const char*)b : "", b ? (size_t)n : 0);
            eden_net_release(catJob);
            catJob = 0;
            setCatalogue(copy.data(), copy.size());
        } else {
            const char* e = eden_net_error(catJob);
            catStatus = std::string("Couldn't load the catalogue") + (e && *e ? std::string(": ") + e : std::string());
            eden_net_release(catJob);
            catJob = 0;
            catLoaded = true;
            gen++;
        }
    }
    void startInstall() {
        const PackInstall::CatalogueEntry* e = entry();
        if (!e || dlJob) return;
        installLines.clear();
        if (!eden_fs_make_dirs(docs() + "/Packs")) { status = "Cannot make the Packs folder"; return; }
        eden_fs_remove(partialPath());
        dlEntry = *e;
        dlFrac = -1.0f;
        dlJob = eden_net_fetch(e->url.c_str(), partialPath().c_str(), 32ll << 20);
        status = dlJob ? "Downloading..." : "Couldn't start the download";
        gen++;
    }
    void cancelDownload(const char* why) {
        if (dlJob) eden_net_release(dlJob);
        dlJob = 0;
        eden_fs_remove(partialPath());
        if (why) status = why;
        gen++;
    }
    void pollDownload() {
        if (!dlJob) return;
        long long got = 0, total = -1;
        const int st = eden_net_poll(dlJob, &got, &total);
        if (st == 0) {
            dlFrac = total > 0 ? (float)((double)got / (double)total) : -1.0f;
            return;
        }
        if (st < 0) {
            const char* e = eden_net_error(dlJob);
            status = "Download failed" + (e && *e ? std::string(": ") + e : std::string());
            cancelDownload(NULL);
            return;
        }
        eden_net_release(dlJob);
        dlJob = 0;
        finishInstall(partialPath(), dlEntry.sha256, dlEntry.name.empty() ? dlEntry.id : dlEntry.name, dlEntry.id);
        eden_fs_remove(partialPath());
    }
    void finishInstall(const std::string& path, const std::string& sha, const std::string& label, const std::string& expectId = "",
                       bool allowDowngrade = false) {
        PackInstall::Result r = PackInstall::installZip(path, docs(), sha, expectId, allowDowngrade);
        installLines = r.lines;
        if (r.ok) {
            std::string nm = r.name.empty() ? r.id : r.name;
            status = (r.replaced ? "Updated " : "Installed ") + nm + " " + r.version;
            installLines.clear();
            rescan();
            for (size_t i = 0; i < packs.size(); i++) if (packs[i].folder == r.folder) sel[0] = (int)i;
        } else if (r.downgrade) {
            askDowngrade(path, sha, label, expectId, r);
        } else {
            status = (label.empty() ? std::string() : label + ": ") + r.error;
        }
        gen++;
    }
    // The zip is older than the installed pack: nothing changed yet. Keep the file (a download is moved out of
    // the partial slot, which pollDownload clears) and ask; Install anyway runs installZip again with allowDowngrade.
    void askDowngrade(const std::string& path, const std::string& sha, const std::string& label, const std::string& expectId,
                      const PackInstall::Result& r) {
        clearDowngrade();
        s_downTemp = path == partialPath();
        s_downPath = s_downTemp ? docs() + "/Packs/.download.downgrade" : path;
        if (s_downTemp) {
            eden_fs_remove(s_downPath);
            if (!eden_fs_move_new(path, s_downPath)) { status = (label.empty() ? std::string() : label + ": ") + "Cannot keep the download to ask"; return; }
        }
        s_downOwner = this;
        s_downSha = sha;
        s_downId = expectId;
        s_downLabel = label;
        const std::string nm = r.name.empty() ? r.id : r.name;
        const std::string body = "Packs/ holds " + nm + " " + r.installedVersion + "; this file is the older " + r.version +
                                 ". Installing it replaces the newer one.";
        static const char* const kBtn[] = { "Install older version", "Keep the installed one" };
        GLDialog::show(("Install older " + nm + "?").c_str(), body.c_str(), kBtn, 2, downgradeCb);
        status = "Not installed: " + nm + " " + r.version + " is older than " + r.installedVersion;
    }
    static void clearDowngrade() {
        if (s_downTemp && !s_downPath.empty()) eden_fs_remove(s_downPath);
        s_downOwner = NULL;
        s_downPath.clear();
        s_downTemp = false;
    }
    static void downgradeCb(int chosen) {
        ModsImpl* d = s_downOwner;
        const std::string path = s_downPath, sha = s_downSha, id = s_downId, label = s_downLabel;
        if (!d) { clearDowngrade(); return; }
        if (chosen == 0) d->finishInstall(path, sha, label, id, true);
        else d->status = "Kept the installed version";
        clearDowngrade();
    }

    // --- K.7-2b: the settings page ---------------------------------------------------------
    bool canSettings() const {
        const ContentPack::ModPack* p = pack();
        return tab == 0 && p && !p->id.empty() && p->state != ContentPack::PACK_REFUSED && !p->settings.empty();
    }
    static int stepDecimals(double step) {
        int dec = 0;
        double m = 1;
        while (dec < 3 && fabs(step * m - floor(step * m + 0.5)) > 1e-6) { ++dec; m *= 10; }
        return dec;
    }
    std::string sliderText(const ContentPack::ModSetting& st, double v) const {
        char b[48];
        std::snprintf(b, sizeof b, "%.*f", stepDecimals(st.step), v);
        return b;
    }
    // A text value on a button: cut at a character boundary, never empty.
    static std::string buttonText(const std::string& s) {
        if (s.empty()) return "(empty)";
        if (s.size() <= 16) return s;
        size_t n = 15;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
        return s.substr(0, n) + "...";
    }
    void refreshRow(int i) {
        const ContentPack::ModSetting& st = pagePack.settings[(size_t)i];
        if (st.type == "slider") rl.setSliderReadout(i, sliderText(st, pageVals[(size_t)i].n));
        else if (st.type == "text") rl.setTextLabel(i, buttonText(pageVals[(size_t)i].s));
    }
    GLW::RowList::Row kitRow(size_t i) const {
        const ContentPack::ModSetting& st = pagePack.settings[i];
        const ContentPack::SettingValue& v = pageVals[i];
        GLW::RowList::Row r;
        r.title = st.label;
        r.hint = st.hint;
        if (st.type == "toggle") { r.kind = GLW::RowList::TOGGLE; r.on = v.b; }
        else if (st.type == "slider") { r.kind = GLW::RowList::SLIDER; r.min = (float)st.min; r.max = (float)st.max; r.step = (float)st.step; r.value = (float)v.n; }
        else if (st.type == "choice") {
            r.kind = GLW::RowList::CHOICE;
            r.options = st.options;
            for (size_t o = 0; o < st.options.size(); o++) if (st.options[o] == v.s) r.choice = (int)o;
        } else if (st.type == "text") r.kind = GLW::RowList::TEXT;
        else if (st.hint.empty()) r.kind = GLW::RowList::SECTION;
        return r;
    }
    void buildPage() {
        std::vector<GLW::RowList::Row> rows;
        pageTitleText = packTitle(pagePack) + " settings";
        if (choiceRow >= 0) {
            rows = GLW::RowList::choicePage(kitRow((size_t)choiceRow));
            pageTitleText += " > " + pagePack.settings[(size_t)choiceRow].label;
            rl.setRows(rows);
            return;
        }
        for (size_t i = 0; i < pagePack.settings.size(); i++) {
            rows.push_back(kitRow(i));
            if (rows.back().kind == GLW::RowList::SECTION && i > 0) rows[i - 1].noRule = true;   // no hairline over a header
        }
        rl.setRows(rows);
        for (int i = 0; i < (int)pagePack.settings.size(); i++) refreshRow(i);
    }
    void openPage() {
        if (!canSettings()) return;
        pagePack = *pack();
        pageVals = ContentPack::settingValues(docs(), pagePack);
        choiceRow = -1;
        buildPage();
        page = true;
        pageTouch = -1;
        status.clear();
    }
    // Back / Escape on the page: up from a choice page to the row that opened it, else to the list.
    void pageBack() {
        if (choiceRow < 0) { closePage(); return; }
        const int row = choiceRow;
        choiceRow = -1;
        buildPage();
        pageRow = row;
    }
    // What the player changed on the page since the last call.
    void drainPage() {
        int row;
        GLW::RowList::Event ev;
        while (rl.takeChange(&row, &ev)) {
            if (choiceRow >= 0) {
                const size_t i = (size_t)choiceRow;
                const int n = (int)pagePack.settings[i].options.size();
                pageVals[i].s = pagePack.settings[i].options[(size_t)(row - (rl.count() - n))];
                store(i);
            }
            else if (ev == GLW::RowList::EV_TEXT) askText(row);
            else if (ev == GLW::RowList::EV_ACTIVATE) {   // a long choice: open its page
                choiceRow = row;
                buildPage();
                const int n = (int)pagePack.settings[(size_t)row].options.size();
                for (int k = rl.count() - n; k < rl.count(); k++) if (rl.row(k).on) pageRow = k;
                return;
            }
            else saveRow(row);
        }
    }
    void store(size_t i) {
        if (!ContentPack::saveSetting(docs(), pagePack, i, pageVals[i])) status = "Couldn't save " + pagePack.settings[i].label;
        else status.clear();
    }
    void closePage() { page = false; pageTouch = -1; status.clear(); detailKey.clear(); }
    void saveRow(int i) {
        const ContentPack::ModSetting& st = pagePack.settings[(size_t)i];
        const GLW::RowList::Row& r = rl.row(i);
        ContentPack::SettingValue& v = pageVals[(size_t)i];
        if (st.type == "toggle") v.b = r.on;
        else if (st.type == "slider") v.n = r.value;
        else if (st.type == "choice") { v.s = st.options[(size_t)r.choice]; }
        store((size_t)i);
        refreshRow(i);
    }
    static void textCb(int chosen, const char* text);
    void askText(int i) {
        if (!GLDialog::textEntryAvailable()) { status = "Typing isn't available here"; return; }
        const ContentPack::ModSetting& st = pagePack.settings[(size_t)i];
        s_textOwner = this;
        s_textRow = i;
        static const char* const kBtn[] = { "Save", "Cancel" };
        GLDialog::prompt(st.label.c_str(), st.hint.empty() ? "Type the new text." : st.hint.c_str(), pageVals[(size_t)i].s.c_str(), st.maxLen, kBtn, 2, textCb);
    }

    // --- actions ----------------------------------------------------------------------------
    void doToggle() {
        const ContentPack::ModPack* p = pack();
        if (!canToggle()) return;
        const bool wasOff = p->state == ContentPack::PACK_DISABLED;
        const std::string folder = p->folder, id = p->id, nm = packTitle(*p);
        if (!ContentPack::setPackEnabled(docs(), id, wasOff)) { status = "Couldn't save the mod list"; return; }
        rescanKeeping(folder);
        status = nm + (wasOff ? " turned on" : " turned off");
    }
    void doMove(int delta) {
        const ContentPack::ModPack* p = pack();
        if (!canMove(delta)) return;
        const std::string folder = p->folder, id = p->id;
        if (!ContentPack::movePack(docs(), id, delta)) { status = "Couldn't save the mod list"; return; }
        rescanKeeping(folder);
        status = delta < 0 ? "Moved up (loads earlier)" : "Moved down (loads later)";
    }
    void askRemove() {
        const ContentPack::ModPack* p = pack();
        if (!canRemove()) return;
        s_removeOwner = this;
        s_removeFolder = p->folder;
        s_removeName = packTitle(*p);
        static const char* const kBtn[] = { "Remove", "Cancel" };
        const std::string body = "Delete the folder Packs/" + p->folder + "? Worlds that use this mod will show its blocks as missing.";
        GLDialog::show(("Remove " + s_removeName).c_str(), body.c_str(), kBtn, 2, removeCb);
    }
    static void removeCb(int chosen) {
        ModsImpl* d = s_removeOwner;
        s_removeOwner = NULL;
        if (!d || chosen != 0) return;
        if (!ContentPack::removePackFolder(docs(), s_removeFolder)) { d->status = "Couldn't remove " + s_removeFolder; return; }
        d->rescan();
        d->status = "Removed " + s_removeName;
    }
};

void ModsImpl::textCb(int chosen, const char* text) {
    ModsImpl* d = s_textOwner;
    const int i = s_textRow;
    s_textOwner = NULL;
    s_textRow = -1;
    if (!d || !d->page || chosen != 0 || i < 0 || i >= (int)d->pagePack.settings.size()) return;
    std::string t = text ? text : "";
    for (char& c : t) if ((unsigned char)c < 0x20 || c == 0x7f) c = ' ';
    const int mx = d->pagePack.settings[(size_t)i].maxLen;
    if ((int)t.size() > mx) {
        t.resize((size_t)mx);
        while (!t.empty() && ((unsigned char)t[t.size() - 1] & 0xC0) == 0x80) t.erase(t.size() - 1);   // a multi-byte tail cut mid-character
        if (!t.empty() && (unsigned char)t[t.size() - 1] >= 0xC0) t.erase(t.size() - 1);
    }
    d->pageVals[(size_t)i].s = t;
    d->store((size_t)i);
    d->refreshRow(i);
}

// ---------------------------------------------------------------------------------------------
ModsMenu::ModsMenu() : d(new ModsImpl()) {}
ModsMenu::~ModsMenu() {
    if (d->catJob) eden_net_release(d->catJob);
    d->cancelDownload(NULL);
    if (s_removeOwner == d) s_removeOwner = NULL;
    if (s_textOwner == d) s_textOwner = NULL;
    if (s_downOwner == d) { if (GLDialog::active()) GLDialog::dismiss(); ModsImpl::clearDowngrade(); }
    delete d;
}

bool ModsMenu::isOpen() const { return d->open; }

void ModsMenu::open() {
    d->open = true;
    d->page = false;
    d->tab = TAB_INSTALLED;
    d->status.clear();
    d->installLines.clear();
    d->rescan();
    for (GLW::ScrollView& v : d->scroll) { v.stop(); v.setOffset(0); }
    d->detailKey.clear();
    if (d->catalogueOn() && !d->catLoaded && !d->catJob) d->startCatalogue();
}

void ModsMenu::close() {
    if (d->dlJob) d->cancelDownload(NULL);
    if (GLDialog::active() && (s_removeOwner == d || s_downOwner == d || s_textOwner == d)) GLDialog::dismiss();
    s_textOwner = NULL;
    d->page = false;
    if (s_downOwner == d) ModsImpl::clearDowngrade();
    s_removeOwner = NULL;
    d->open = false;
}

bool ModsMenu::back() {
    if (!d->open) return false;
    if (d->page) { d->pageBack(); return true; }   // K.7-2b: Escape on the page goes up a level
    close();
    return true;
}

static const int usage_id = TOUCH_MODS;

static void mm_layout(ModsImpl* d) {
    using namespace GLW;
    // UI.2 (S3): re-set when the menu scale moves (a resize across the snap, a UI-scale change), like the
    // other kit screens' m_builtU; a one-time `built` flag left these at the old size.
    // UI.5: the tokens also change with the input profile, so the bar token is part of the key.
    const float builtKey = osPt(1) * 1000.0f + tok(TOK_BAR);
    if (d->builtU != builtKey) {
        d->builtU = builtKey;
        d->title.set("Mods", TXT_TITLE, UITextAlignmentCenter);
        d->back.setLabel("Back"); d->back.sizeToFit();
        d->up.setLabel(""); d->up.setIcon(UIICON_ARROW_UP);       // H2: chevron-style icon buttons
        d->down.setLabel(""); d->down.setIcon(UIICON_ARROW_DOWN);
        d->remove.setLabel("Remove");
        d->remove.setTone(GLW::Button::TONE_DANGER);
        d->shownNote.clear();
        d->file.setLabel("Install from file..."); d->file.sizeToFit();
        d->refresh.setLabel("Refresh"); d->refresh.sizeToFit();
        d->settings.setLabel("Settings"); d->settings.sizeToFit();
        d->tabs.setTabs(kTabNames, 2);
        d->shownToggle.clear(); d->shownInstall.clear(); d->shownEmpty.clear(); d->shownStatus.clear();
        d->shownPageTitle.clear(); d->detailKey.clear();
        for (int r = 0; r < MM_MAX_ROWS; r++) d->rowBuilt[r] = false;
    }
    d->tabsOn = d->catalogueOn();
    if (!d->tabsOn && d->tab != ModsMenu::TAB_INSTALLED) d->tab = ModsMenu::TAB_INSTALLED;
    d->pitch = tok(TOK_ROW);
    const float gap = tok(TOK_GUTTER);
    // UI.5 (H1, H2): the shared frame. Back at the left, the tabs (or the title) centred, and at the right
    // Install from file... and Settings (Refresh on the Get Mods tab). The selection's actions and the status
    // note are at the foot of its pane.
    const MenuFrame f = menuFrame();
    d->panel = f.panel;
    const float left = f.body.origin.x, cw = f.body.size.width;
    const bool inst = d->tab == ModsMenu::TAB_INSTALLED;
    const bool canPick = eden_pick_zip_available() != 0;
    d->back.setRect(f.barButton(f.titlebar.origin.x));
    titlebarHit(d->back);
    const float barRight = f.titlebar.origin.x + f.titlebar.size.width;
    float rx = barRight;
    auto placeRight = [&](GLW::Button& b, bool on) {
        if (!on) { b.setRect(CGRectMake(rx, f.titlebar.origin.y, 0, f.barBtnH)); return; }
        rx -= b.fitWidth();
        b.setRect(f.barButton(rx));
        titlebarHit(b);
        rx -= gap;
    };
    placeRight(d->settings, inst);
    placeRight(d->file, inst && canPick);
    placeRight(d->refresh, !inst);
    d->showTitle = !d->tabsOn;
    {
        const float x0 = d->back.rect().origin.x + d->back.rect().size.width + gap;
        const float cx = f.titlebar.origin.x + f.titlebar.size.width * 0.5f;
        const float room = std::min(cx - x0, rx - cx);
        d->titleY = f.titleY(d->title);
        if (d->tabsOn) {
            const float w = std::max(0.0f, std::min(osPt(300), room * 2.0f));
            d->tabs.setRect(CGRectMake(cx - w * 0.5f, f.titlebar.origin.y + (f.titlebar.size.height - f.barBtnH) * 0.5f, w, f.barBtnH));
            titlebarHit(d->tabs);
        }
        if (d->showTitle && d->title.width() * 0.5f > room) d->showTitle = false;
    }
    d->tabs.setSelected(d->tab);

    d->settings.setEnabled(d->canSettings());

    // Toggle / Install labels flip on state (setLabel is a raster: only on change).
    const ContentPack::ModPack* sp = d->pack();
    const std::string tl = (sp && sp->state == ContentPack::PACK_DISABLED) ? "Turn on" : "Turn off";
    if (tl != d->shownToggle) { d->shownToggle = tl; d->toggle.setLabel(tl.c_str(), TXT_BTN_L); }
    d->toggle.setTone(tl == "Turn on" ? GLW::Button::TONE_POSITIVE : GLW::Button::TONE_DEFAULT);
    const bool busy = d->dlJob != 0;
    const std::string il = busy ? "Cancel" : "Install";
    if (il != d->shownInstall) {
        d->shownInstall = il;
        d->install.setLabel(il.c_str(), TXT_BTN_L);
        d->install.setTone(busy ? GLW::Button::TONE_DANGER : GLW::Button::TONE_POSITIVE);
    }
    d->toggle.setEnabled(d->canToggle());
    d->up.setEnabled(d->canMove(-1));
    d->down.setEnabled(d->canMove(+1));
    d->remove.setEnabled(d->canRemove());
    d->file.setEnabled(canPick && d->pickWait == 0);
    d->refresh.setEnabled(!d->catJob && !busy);
    d->install.setEnabled(busy || d->entry() != NULL);

    if (d->page) {   // K.7-2b: the pack's settings page replaces the list and the pane: a form screen (at most 900 pt)
        const RailFrame rf = railFrame();
        d->panel = rf.panel;
        d->back.setRect(rf.barButton(rf.titlebar.origin.x));
        titlebarHit(d->back);
        const std::string note = d->status.empty() ? std::string("Saved as you change them. Apply when a world opens.") : d->status;
        const float x = rf.rail.origin.x, w = rf.bar.origin.x + rf.bar.size.width - x, pad = osPt(3);
        if (note != d->shownNote) { d->shownNote = note; d->pageNote.set(note.c_str(), TXT_BODY, UITextAlignmentLeft, w - 2.0f * pad); }
        d->noteY = rf.rail.origin.y + d->pageNote.height();
        const float top = rf.content.origin.y + rf.content.size.height, bottom = d->noteY + pad;
        d->pageContent = CGRectMake(x, bottom, w - barColumn(18) - barColumn(4), std::max(d->pitch, top - bottom));
        const CGRect pageBar = CGRectMake(rf.bar.origin.x, bottom, rf.bar.size.width, d->pageContent.size.height);
        d->rl.layout(d->pageContent, pageBar);
        if (d->pageRow >= 0) {
            CGRect r;
            d->rl.showRow(d->pageRow);
            d->rl.layout(d->pageContent, pageBar);
            if (d->rl.rowRect(d->pageRow, &r)) Focus::restart(&d->rl, &r);
            d->pageRow = -1;
        }
        const float tw = std::max(osPt(60), (float)(rf.titlebar.size.width - 2.0f * (d->back.rect().size.width + gap)));
        const std::string titleKey = d->pageTitleText + "|" + std::to_string((int)(txt(TXT_TITLE) * 10.0f)) + "|" + std::to_string((int)tw);
        if (titleKey != d->shownPageTitle) {
            d->shownPageTitle = titleKey;
            d->pageTitleL.set(d->pageTitleText.c_str(), TXT_TITLE, UITextAlignmentCenter, tw);
        }
        d->titleY = rf.titleY(d->pageTitleL);
        return;
    }

    // The body: list | pane, as Get Worlds.
    const float bottom = f.body.origin.y, top = bottom + f.body.size.height, colGap = osPt(4), pad = osPt(3);
    const float paneW = std::max(osPt(186), std::min(std::floor(cw * 0.34f), osPt(300)));
    const float listW = cw - paneW - colGap;
    const float barW = barColumn(16);
    const float listH = std::min(top - bottom, (MM_MAX_ROWS - 2) * d->pitch);
    d->list = CGRectMake(left, top - listH, listW - barW, listH);
    d->sv().setBarRect(CGRectMake(left + listW - barW, top - listH, barW, listH));
    d->sv().setRows(d->count(), d->pitch, listH);
    if (d->sel[d->tab] >= d->count()) d->sel[d->tab] = d->count() - 1;
    d->detail = CGRectMake(left + listW + colGap, bottom, paneW, top - bottom);

    // The pane's foot. Installed: Up | Down | Remove under Turn on/off. Get Mods: Install, or while it downloads the
    // progress bar and Cancel in the same place.
    const float inX = d->detail.origin.x + pad, inW = paneW - 2.0f * pad, footY = bottom + pad;
    const float bigH = tok(TOK_BTN_L);
    if (inst) {
        const float h = tok(TOK_BTN), iconW = osPt(38), upper = footY + h + tokGapBetween(h);
        d->up.setRect(CGRectMake(inX, footY, iconW, h));
        d->down.setRect(CGRectMake(inX + iconW + gap, footY, iconW, h));
        d->remove.setRect(CGRectMake(inX + 2.0f * (iconW + gap), footY, inW - 2.0f * (iconW + gap), h));
        d->toggle.setRect(CGRectMake(inX, upper, inW, bigH));
        std::vector<GLW::Button*> hb = { &d->up, &d->down, &d->remove, &d->toggle };
        spreadHits(hb);
        d->footTop = upper + bigH;
    } else {
        const float bw = busy ? osPt(80) : inW;
        d->install.setRect(CGRectMake(inX + inW - bw, footY, bw, bigH));
        d->install.setHitRect(hitFor(d->install.rect()));
        d->progBox = CGRectMake(inX, footY + (bigH - osPt(18)) * 0.5f, inW - bw - gap, osPt(18));
        d->footTop = footY + bigH;
    }
    // The status note over the buttons: the last action's outcome, else the standing note.
    const std::string st = d->status.empty() ? std::string(kFooter) : d->status;
    if (st != d->shownStatus) {
        d->shownStatus = st;
        d->statusL.set(st.c_str(), TXT_BODY, UITextAlignmentLeft, inW - 2.0f * pad);
        d->detailKey.clear();   // the lines above get what is left
    }

    for (int v = d->sv().shownFrom(); v < d->sv().shownTo(); v++) {
        const int r = v % MM_MAX_ROWS;
        d->rows[r].setRect(CGRectMake(d->list.origin.x, top - d->sv().rowOffset(v) - d->pitch, d->list.size.width, d->pitch));
        d->rows[r].setLast(d->rows[r].rect().origin.y < d->list.origin.y + 0.5f);
        std::string t, dt;
        if (inst) { t = packTitle(d->packs[(size_t)v]); dt = stateWord(d->packs[(size_t)v].state); if (!d->packs[(size_t)v].scripts.empty()) dt += ", Scripts"; }
        else {
            t = d->cat[(size_t)v].name.empty() ? d->cat[(size_t)v].id : d->cat[(size_t)v].name;
            const char* iv = d->installed(d->cat[(size_t)v].id);
            dt = *iv ? "Installed" : "";
            if (d->cat[(size_t)v].scripts) dt += dt.empty() ? "Scripts" : ", Scripts";
        }
        const std::string key = (inst ? "i:" : "g:") + t + "\n" + dt;
        if (!d->rowBuilt[r] || key != d->rowText[r]) {
            d->rowBuilt[r] = true;
            d->rowText[r] = key;
            d->rows[r].setTitle(t.c_str());
            d->rows[r].setDetail(dt.c_str());
        }
        d->rows[r].setSelected(v == d->sel[d->tab]);
    }

    // The detail pane's lines: rebuilt when the selection, the data or the pane width/height changes.
    char key[160];
    std::snprintf(key, sizeof(key), "%d:%d:%d:%.0f:%.0f:%d", d->tab, d->sel[d->tab], d->gen, d->detail.size.width, d->detail.size.height, d->dlJob != 0);
    if (key != d->detailKey) {
        d->detailKey = key;
        const float dp = osPt(4), wrap = std::max(osPt(40), (float)d->detail.size.width - 2.0f * dp);
        for (int i = 0; i < MM_MAX_LINES; i++) d->lines[i].clear();
        d->nLines = 0;
        d->detailPlain.clear();
        float used = dp;
        const float room = d->detail.origin.y + d->detail.size.height - d->footTop - d->statusL.height() - osPt(12);
        int more = 0;
        auto add = [&](const std::string& text, Txt style, GLW::Color c) {
            if (text.empty()) return;
            d->detailPlain += text + "\n";
            if (d->nLines >= MM_MAX_LINES - 1) { more++; return; }
            GLW::Label& L = d->lines[d->nLines];
            L.set(text.c_str(), style, UITextAlignmentLeft, wrap);
            if (used + L.height() > room) { L.clear(); more++; return; }
            used += L.height() + osPt(2);
            d->lineColor[d->nLines++] = c;
        };
        if (inst) {
            const ContentPack::ModPack* p = d->pack();
            if (p) {
                add(packTitle(*p), TXT_ROW, kText);
                if (!p->why.empty()) add(p->why, TXT_BODY, kTextWarn);   // UX.11: ahead of what a short pane cuts
                std::string idv = p->id.empty() ? "(no id)" : p->id;
                if (!p->version.empty()) idv += "  v" + p->version;
                add(idv, TXT_BODY, kTextSecondary);
                add(p->fromExtraDir ? "From a --packs= folder: always on, can't be moved or removed." : "Folder: Packs/" + p->folder, TXT_BODY, kTextSecondary);
                char b[64];
                std::snprintf(b, sizeof(b), "%d block%s", (int)p->blocksInFile, p->blocksInFile == 1 ? "" : "s");
                add(b, TXT_BODY, kText);   // H3: the row already says the state
                // K.8-6 (C-12, C-9): a "Scripts" tag, and what the scripts did the last time a world ran them
                if (!p->scripts.empty()) {
                    add("Runs scripts (" + std::to_string(p->scripts.size()) + " file" + (p->scripts.size() == 1 ? "" : "s") + ")", TXT_BODY, kText);
                    for (const ModScript::Info& si : ModScript::lastReport()) {
                        if (si.pack != p->id) continue;
                        if (si.stopped) add("Scripts stopped: " + si.why, TXT_BODY, kTextError);
                        else if (si.errors > 0) {
                            char eb[48];
                            std::snprintf(eb, sizeof(eb), "%d script error%s. Last:", si.errors, si.errors == 1 ? "" : "s");
                            add(eb, TXT_BODY, kTextWarn);
                            add(si.why, TXT_BODY, kTextError);
                        }
                        break;
                    }
                }
                if (!p->needs.empty()) add("Requires: " + joinNeeds(p->needs), TXT_BODY, kTextSecondary);
                if (!p->conflicts.empty()) add("Conflicts with: " + joinNeeds(p->conflicts), TXT_BODY, kTextSecondary);
                for (size_t i = 0; i < p->lines.size(); i++)
                    add(p->lines[i], TXT_BODY, p->lines[i].find("warning:") != std::string::npos ? kTextSecondary : kTextError);
            } else {
                add("No mods installed.", TXT_ROW, kText);
                add(eden_pick_world_available() ? "Install a mod from a .zip file." : "Put a pack folder in Packs/, or install a .zip.", TXT_BODY, kTextSecondary);
            }
        } else {
            const PackInstall::CatalogueEntry* e = d->entry();
            if (e) {
                add(e->name.empty() ? e->id : e->name, TXT_ROW, kText);
                std::string v = e->id + "  v" + e->version;
                add(v, TXT_BODY, kTextSecondary);
                if (!e->author.empty()) add("By " + e->author, TXT_BODY, kTextSecondary);
                if (e->size >= 0) add(sizeText(e->size), TXT_BODY, kTextSecondary);
                const char* iv = d->installed(e->id);
                if (*iv) add(std::string("installed v") + iv, TXT_BODY, kText);
                if (!e->needs.empty()) { std::string r; for (size_t i = 0; i < e->needs.size(); i++) r += (i ? ", " : "") + e->needs[i]; add("Requires: " + r, TXT_BODY, kTextSecondary); }
                if (e->scripts) add("Runs scripts", TXT_BODY, kText);
                add(e->description, TXT_BODY, kText);
            }
        }
        for (size_t i = 0; i < d->installLines.size(); i++)
            add(d->installLines[i], TXT_BODY, d->installLines[i].find("warning:") != std::string::npos ? kTextSecondary : kTextError);
        if (more > 0 && d->nLines < MM_MAX_LINES) {
            char b[40];
            std::snprintf(b, sizeof(b), "(%d more line%s)", more, more == 1 ? "" : "s");
            d->lines[d->nLines].set(b, TXT_BODY, UITextAlignmentLeft, wrap);
            d->lineColor[d->nLines++] = kTextSecondary;
        }
    }
}

void ModsMenu::update(float etime) {
    using namespace GLW;
    if (!d->open) return;
    d->clock += etime;
    d->pollCatalogue();
    d->pollDownload();
    if (d->pickWait && !eden_pick_zip_busy()) {
        d->pickWait = 0;
        const char* p = eden_pick_zip_take();
        if (p && *p) installFile(p);
    }
    mm_layout(d);

    if (GLDialog::active()) return;   // the Remove confirmation is modal
    if (d->page) {   // K.7-2b: the settings page has its own touches: Back, then the RowList
        d->rl.update(etime);
        if (float wheel = eden_ui_take_scroll()) d->rl.scrollBy(-wheel);
        Input* pin = Input::getInput();
        itouch* pt = pin->getTouches();
        for (int i = 0; i < MAX_TOUCHES; i++) {
            if (pt[i].inuse == 0 && pt[i].down == M_DOWN) {
                pt[i].inuse = usage_id;
                if (d->back.hit(pt[i].mx, pt[i].my)) { d->back.setPressed(true); d->pageTouch = i; }
                else d->rl.touchDown(i, pt[i].mx, pt[i].my);
            }
            if (pt[i].inuse == usage_id && pt[i].down == M_DOWN && i != d->pageTouch) d->rl.touchHeld(i, pt[i].mx, pt[i].my);
            if (pt[i].inuse == usage_id && pt[i].down == M_RELEASE) {
                const float mx = pt[i].mx, my = pt[i].my;
                pt[i].inuse = 0;
                pt[i].down = M_NONE;
                if (i == d->pageTouch) {
                    d->pageTouch = -1;
                    d->back.setPressed(false);
                    if (d->back.hit(mx, my)) { d->pageBack(); return; }
                    continue;
                }
                d->rl.touchUp(i, mx, my);
                d->drainPage();
            }
        }
        d->drainPage();   // a slider drag saves per snapped step while it is held
        return;
    }
    d->sv().update(etime);
    if (float wheel = eden_ui_take_scroll()) d->sv().scrollBy(-wheel);

    Input* input = Input::getInput();
    itouch* touches = input->getTouches();
    GLW::Button* const btns[] = { &d->back, &d->toggle, &d->up, &d->down, &d->remove, &d->file, &d->install, &d->refresh, &d->settings };
    const int nb = (int)(sizeof(btns) / sizeof(btns[0]));
    const bool inst = d->tab == TAB_INSTALLED;
    auto live = [&](GLW::Button* b) {
        if (b == &d->back) return true;
        if (inst) return b == &d->toggle || b == &d->up || b == &d->down || b == &d->remove || b == &d->file || b == &d->settings;
        return b == &d->install || b == &d->refresh;
    };
    auto inList = [&](float x, float y) {
        return x >= d->list.origin.x && x <= d->list.origin.x + d->list.size.width &&
               y >= d->list.origin.y && y <= d->list.origin.y + d->list.size.height;
    };
    for (int i = 0; i < MAX_TOUCHES; i++) {
        if (touches[i].inuse == 0 && touches[i].down == M_DOWN) {
            touches[i].inuse = usage_id;
            const float mx = touches[i].mx, my = touches[i].my;
            for (int b = 0; b < nb; b++) btns[b]->setPressed(live(btns[b]) && btns[b]->enabled() && btns[b]->hit(mx, my));
            if (d->tabsOn) { const int t = d->tabs.hit(mx, my); if (t >= 0) { d->tabTouch = i; d->tabs.setHeld(t); } }
            if (d->barTouch < 0 && d->sv().hitBar(mx, my)) {
                d->barTouch = i;
                d->sv().barBegin(my);
            } else if (d->listTouch < 0 && inList(mx, my)) {
                d->listTouch = i;
                d->sv().beginContentDrag(my);
                d->downRow = -1;
                for (int v = d->sv().shownFrom(); v < d->sv().shownTo(); v++)
                    if (d->rows[v % MM_MAX_ROWS].hit(mx, my)) d->downRow = v;
            }
        }
        if (touches[i].inuse == usage_id && touches[i].down == M_DOWN) {
            if (i == d->barTouch) d->sv().barDragTo(touches[i].my);
            if (i == d->listTouch && d->sv().contentDragTo(touches[i].my)) d->downRow = -1;
        }
        if (touches[i].inuse == usage_id && touches[i].down == M_RELEASE) {
            const float mx = touches[i].mx, my = touches[i].my;
            touches[i].inuse = 0;
            touches[i].down = M_NONE;
            GLW::Button* hit = NULL;
            for (int b = 0; b < nb; b++) {
                if (btns[b]->pressed() && btns[b]->hit(mx, my)) hit = btns[b];
                btns[b]->setPressed(false);
            }
            if (i == d->tabTouch) {
                d->tabTouch = -1;
                d->tabs.setHeld(-1);
                const int t = d->tabs.hit(mx, my);
                if (t >= 0 && t != d->tab) {
                    d->tab = t;
                    d->status.clear();
                    if (t == TAB_GET && !d->catLoaded && !d->catJob) d->startCatalogue();
                }
                return;
            }
            if (i == d->barTouch) { d->sv().endDrag(); d->barTouch = -1; continue; }
            if (i == d->listTouch) {
                const bool scrolled = d->sv().scrolling();
                d->sv().endDrag();
                d->listTouch = -1;
                const int row = d->downRow;
                d->downRow = -1;
                if (!scrolled && row >= 0 && row < d->count() && inList(mx, my) && d->rows[row % MM_MAX_ROWS].hit(mx, my)) d->sel[d->tab] = row;
                continue;
            }
            if (hit == &d->back) { close(); return; }
            if (hit == &d->toggle) d->doToggle();
            else if (hit == &d->up) d->doMove(-1);
            else if (hit == &d->down) d->doMove(+1);
            else if (hit == &d->remove) d->askRemove();
            else if (hit == &d->settings) d->openPage();
            else if (hit == &d->file) { d->pickWait = 1; eden_pick_zip_begin(); if (!eden_pick_zip_busy()) d->pickWait = 0; }
            else if (hit == &d->refresh) { d->catLoaded = false; d->startCatalogue(); }
            else if (hit == &d->install) { if (d->dlJob) d->cancelDownload("Download cancelled"); else d->startInstall(); }
        }
    }
}

void ModsMenu::render() {
    using namespace GLW;
    if (!d->open) return;
    mm_layout(d);
    Graphics::kitState();
    Focus::screen(d->page ? (const void*)&d->rl : this);   // UX.7: the settings page is a screen of its own
    if (!d->page && d->tab == TAB_INSTALLED) Focus::hint(Focus::PAD_X, d->shownToggle.c_str(), &d->toggle);
    else if (!d->page) Focus::hint(Focus::PAD_X, d->shownInstall.c_str(), &d->install);

    fill(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, kScrim);
    bevel(d->panel, BEVEL_WINDOW);
    d->back.render();
    if (d->page) {   // K.7-2b
        d->pageTitleL.drawCentered(d->panel.origin.x + d->panel.size.width * 0.5f, d->titleY, kText);
        d->rl.render();
        d->pageNote.draw(d->pageContent.origin.x + osPt(3), d->noteY, d->status.empty() ? kTextSecondary : kText);
        Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }
    if (d->showTitle) d->title.drawCentered(d->panel.origin.x + d->panel.size.width * 0.5f, d->titleY, kText);
    if (d->tabsOn) d->tabs.render();
    if (d->tab == TAB_INSTALLED) { if (eden_pick_zip_available()) d->file.render(); d->settings.render(); }   // a shrink-wrapped rect is never zero-width: test canPick
    else d->refresh.render();

    // The list, or what it is empty for.
    bevel(d->list, BEVEL_CONTENT);
    const bool inst = d->tab == TAB_INSTALLED;
    std::string emptyText;
    if (d->count() == 0) {
        if (inst) emptyText = "No mods installed";
        else if (d->catJob) emptyText = "Loading mods...";
        else if (!d->catStatus.empty()) emptyText = "Couldn't load the list";
        else if (d->catLoaded) emptyText = "No mods listed";
    }
    if (emptyText != d->shownEmpty) {
        d->shownEmpty = emptyText;
        if (emptyText.empty()) { d->empty.clear(); d->emptyHint.clear(); }
        else {
            d->empty.set(emptyText.c_str(), TXT_TITLE, UITextAlignmentCenter);
            const char* hint = inst ? (eden_pick_world_available() ? "Install a mod from a .zip file." : "Put a pack folder in Packs/ or install a .zip.") : (!d->catStatus.empty() ? d->catStatus.c_str() : "");
            d->emptyHint.set(hint, TXT_BODY, UITextAlignmentCenter, d->list.size.width - osPt(20));
        }
    }
    if (!d->empty.empty()) {
        const float cx = d->list.origin.x + d->list.size.width * 0.5f;
        const float h = d->empty.height() + osPt(6) + d->emptyHint.height();
        const float yTop = d->list.origin.y + (d->list.size.height + h) * 0.5f;
        d->empty.drawCentered(cx, yTop, kText);
        d->emptyHint.drawCentered(cx, yTop - d->empty.height() - osPt(6), kTextSecondary);
    } else {
        clipTo(d->list);
        for (int v = d->sv().shownFrom(); v < d->sv().shownTo(); v++) d->rows[v % MM_MAX_ROWS].render();
        clipOff();
        border(d->list, keyline(1), kPanelLine);   // over the cut rows' ends
    }
    d->sv().render();

    // The detail pane.
    bevel(d->detail, BEVEL_CONTENT);
    const float dp = osPt(4);
    float yTop = d->detail.origin.y + d->detail.size.height - dp;
    for (int i = 0; i < d->nLines; i++) {
        d->lines[i].draw(d->detail.origin.x + dp, yTop, d->lineColor[i]);
        yTop -= d->lines[i].height() + osPt(2);
    }
    d->statusL.draw(d->detail.origin.x + dp, d->footTop + osPt(6) + d->statusL.height(), d->status.empty() ? kTextSecondary : kText);
    if (d->dlJob) progressBar(d->progBox, d->dlFrac, d->clock * 0.8f);

    // The pane's buttons.
    if (inst) { d->toggle.render(); d->up.render(); d->down.render(); d->remove.render(); }
    else d->install.render();
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
}

// --- harness surface -------------------------------------------------------------------------
CGRect ModsMenu::controlRect(const char* which) {
    mm_layout(d);
    if (!std::strcmp(which, "back"))      return d->back.rect();
    if (!std::strcmp(which, "toggle"))    return d->toggle.rect();
    if (!std::strcmp(which, "up"))        return d->up.rect();
    if (!std::strcmp(which, "down"))      return d->down.rect();
    if (!std::strcmp(which, "remove"))    return d->remove.rect();
    if (!std::strcmp(which, "file"))      return d->file.rect();
    if (!std::strcmp(which, "install"))   return d->install.rect();
    if (!std::strcmp(which, "refresh"))   return d->refresh.rect();
    if (!std::strcmp(which, "settings"))  return d->settings.rect();
    if (!std::strcmp(which, "list"))      return d->list;
    if (!std::strcmp(which, "scrollbar")) return d->sv().barRect();
    return CGRectMake(0, 0, 0, 0);
}
CGRect ModsMenu::tabRect(int t) { mm_layout(d); return d->tabsOn ? d->tabs.tabRect(t) : CGRectMake(0, 0, 0, 0); }
bool ModsMenu::rowRect(int index, CGRect* r) {
    mm_layout(d);
    if (!d->sv().wholeRow(index)) return false;
    if (r) *r = d->rows[index % MM_MAX_ROWS].rect();
    return true;
}
void ModsMenu::showRow(int index) { mm_layout(d); d->sv().ensureVisible(index); }
int  ModsMenu::tab() const { return d->tab; }
void ModsMenu::showTab(int t) {
    if (t < 0 || t > 1) return;
    mm_layout(d);
    if (t == TAB_GET && !d->tabsOn) return;
    d->tab = t;
    if (t == TAB_GET && !d->catLoaded && !d->catJob) d->startCatalogue();
}
bool ModsMenu::tabsShown() const { return d->catalogueOn(); }
int  ModsMenu::entryCount() const { return d->count(); }
const char* ModsMenu::entryId(int i) const {
    if (i < 0 || i >= d->count()) return "";
    if (d->tab == TAB_GET) return d->cat[(size_t)i].id.c_str();
    const ContentPack::ModPack& p = d->packs[(size_t)i];
    return p.id.empty() ? p.folder.c_str() : p.id.c_str();
}
const char* ModsMenu::entryFolder(int i) const {
    return (d->tab == TAB_INSTALLED && i >= 0 && i < (int)d->packs.size()) ? d->packs[(size_t)i].folder.c_str() : "";
}
const char* ModsMenu::entryState(int i) const {
    return (d->tab == TAB_INSTALLED && i >= 0 && i < (int)d->packs.size()) ? stateWord(d->packs[(size_t)i].state) : "";
}
int  ModsMenu::selectedIndex() const { return d->sel[d->tab]; }
void ModsMenu::select(int i) { if (i >= 0 && i < d->count()) d->sel[d->tab] = i; }
bool ModsMenu::canToggle() const { return d->canToggle(); }
bool ModsMenu::canMove(int delta) const { return d->canMove(delta); }
const char* ModsMenu::detailText() const { return d->detailPlain.c_str(); }
bool ModsMenu::canSettings() const { return d->canSettings(); }
bool ModsMenu::pageOpen() const { return d->open && d->page; }
int  ModsMenu::pageRowCount() const { return d->page ? d->rl.count() : 0; }
bool ModsMenu::pageRowRect(int i, CGRect* r) { mm_layout(d); return d->page && d->rl.controlRect(i, r); }
bool ModsMenu::pageOptionRect(int i, int opt, CGRect* r) { mm_layout(d); return d->page && d->rl.optionRect(i, opt, r); }
void ModsMenu::pageShowRow(int i) { mm_layout(d); if (d->page) { d->rl.showRow(i); mm_layout(d); } }
const char* ModsMenu::pageTitle() const { return d->pageTitleText.c_str(); }
bool ModsMenu::canRemove() const { return d->canRemove(); }
bool ModsMenu::busy() const { return d->catJob != 0 || d->dlJob != 0; }
const char* ModsMenu::statusText() const { return d->status.c_str(); }
void ModsMenu::feedCatalogue(const char* data, size_t len) { d->setCatalogue(data, len); }
void ModsMenu::installFile(const char* path) {
    if (!path || !*path) return;
    d->finishInstall(path, "", "");
}
const char* ModsMenu::installedVersion(const char* id) const { return d->installed(id ? id : ""); }
