//
//  ModsMenu.cpp
//  Emod — K.3-5/K.3-6. See ModsMenu.h. The shape is WorldBrowser's: wb-style layout() run every frame
//  (pure rect arithmetic from SCREEN_* plus one-time rasters), claim-at-down / act-at-release touches,
//  a row-snapped ScrollView, and a harness surface (controlRect / rowRect / entry*).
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
}

#define MM_MAX_ROWS 24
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
    int  sel[2], first[2];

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
    GLW::ScrollView scroll;
    CGRect panel, list, detail;
    float pitch, btnH, titleY;
    float footX, footRight, footY;    // UI.5: the status note's left edge, right edge and the footer row's y
    float builtU;                     // UI.2: u() the labels were set at (0 = never)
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
    GLW::Label pageTitleL;
    std::string pageTitleText, shownPageTitle;
    int pageTouch;
    CGRect pageContent;

    ModsImpl() : open(false), tab(0), catLoaded(false), catJob(0), dlJob(0), dlFrac(0), pickWait(0), nLines(0),
                 pitch(30), btnH(30), titleY(0), footX(0), footRight(0), footY(0), builtU(0), showTitle(true), tabsOn(false), shownTabsOn(false),
                 gen(0), clock(0), listTouch(-1), barTouch(-1), downRow(-1), tabTouch(-1), page(false), pageTouch(-1) {
        pageContent = CGRectMake(0, 0, 0, 0);
        sel[0] = sel[1] = -1;
        first[0] = first[1] = 0;
        panel = list = detail = CGRectMake(0, 0, 0, 0);
        for (int r = 0; r < MM_MAX_ROWS; r++) rowBuilt[r] = false;
        for (int i = 0; i < MM_MAX_LINES; i++) lineColor[i] = GLW::kText;
    }

    bool catalogueOn() const { const char* u = eden_mods_catalogue_url(); return u && *u; }
    int  count() const { return tab == ModsMenu::TAB_INSTALLED ? (int)packs.size() : (int)cat.size(); }
    int& cur() { return sel[tab]; }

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
    void openPage() {
        if (!canSettings()) return;
        pagePack = *pack();
        pageVals = ContentPack::settingValues(docs(), pagePack);
        std::vector<GLW::RowList::Row> rows;
        for (size_t i = 0; i < pagePack.settings.size(); i++) {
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
            rows.push_back(r);
        }
        rl.setRows(rows);
        for (int i = 0; i < (int)pagePack.settings.size(); i++) refreshRow(i);
        pageTitleText = packTitle(pagePack) + " settings";
        page = true;
        pageTouch = -1;
        status.clear();
    }
    void closePage() { page = false; pageTouch = -1; status.clear(); detailKey.clear(); }
    void saveRow(int i) {
        const ContentPack::ModSetting& st = pagePack.settings[(size_t)i];
        const GLW::RowList::Row& r = rl.row(i);
        ContentPack::SettingValue& v = pageVals[(size_t)i];
        if (st.type == "toggle") v.b = r.on;
        else if (st.type == "slider") v.n = r.value;
        else if (st.type == "choice") v.s = st.options[(size_t)r.choice];
        if (!ContentPack::saveSetting(docs(), pagePack, (size_t)i, v)) status = "Couldn't save " + st.label;
        else status.clear();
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
    if (!ContentPack::saveSetting(docs(), d->pagePack, (size_t)i, d->pageVals[(size_t)i])) d->status = "Couldn't save " + d->pagePack.settings[(size_t)i].label;
    else d->status.clear();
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
    d->scroll.setFirst(0);
    d->first[0] = d->first[1] = 0;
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
    if (d->page) { d->closePage(); return true; }   // K.7-2b: Escape on the page goes back to the list
    close();
    return true;
}

static const int usage_id = TOUCH_MODS;

static void mm_layout(ModsImpl* d) {
    using namespace GLW;
    // UI.2 (S3): re-set when u() moves (a resize across the snap, a UI-scale change), like the
    // other kit screens' m_builtU; a one-time `built` flag left these at the old size.
    // UI.5: the tokens also change with the input profile, so the bar token is part of the key.
    const float builtKey = u() * 1000.0f + tok(TOK_BAR);
    if (d->builtU != builtKey) {
        d->builtU = builtKey;
        d->title.set("Mods", txt(TXT_TITLE), UITextAlignmentCenter);
        d->back.setLabel("Back", txt(TXT_BTN)); d->back.sizeToFit();
        d->up.setLabel("", txt(TXT_BTN)); d->up.setIcon(UIICON_ARROW_UP);       // H2: chevron-style icon buttons
        d->down.setLabel("", txt(TXT_BTN)); d->down.setIcon(UIICON_ARROW_DOWN);
        d->remove.setLabel("Remove", txt(TXT_BTN));
        d->remove.setTone(GLW::Button::TONE_DANGER);
        d->file.setLabel("Install from file...", txt(TXT_BTN)); d->file.sizeToFit();
        d->refresh.setLabel("Refresh", txt(TXT_BTN)); d->refresh.sizeToFit();
        d->settings.setLabel("Settings", txt(TXT_BTN)); d->settings.sizeToFit();
        d->tabs.setTabs(kTabNames, 2, txt(TXT_TAB));
        d->shownToggle.clear(); d->shownInstall.clear(); d->shownEmpty.clear(); d->shownStatus.clear();
        d->shownPageTitle.clear(); d->detailKey.clear();
        for (int r = 0; r < MM_MAX_ROWS; r++) d->rowBuilt[r] = false;
    }
    d->tabsOn = d->catalogueOn();
    if (!d->tabsOn && d->tab != ModsMenu::TAB_INSTALLED) d->tab = ModsMenu::TAB_INSTALLED;
    d->pitch = tok(TOK_ROW);
    d->btnH = tok(TOK_BTN);
    const float gap = tok(TOK_GUTTER);
    // UI.5 (H1, H2): the shared frame. Back at the left, the tabs (or the title) centred, and at the right
    // the two things that used to sit in a footer row: Install from file... and Settings (Refresh on the
    // Get Mods tab). One footer row is left: the selection's actions and the status note.
    const MenuFrame f = menuFrame();
    d->panel = f.panel;
    const float left = f.body.origin.x, cw = f.body.size.width, right = left + cw;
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
            const float w = std::max(0.0f, std::min(du(300), room * 2.0f));
            d->tabs.setRect(CGRectMake(cx - w * 0.5f, f.titlebar.origin.y + (f.titlebar.size.height - f.barBtnH) * 0.5f, w, f.barBtnH));
        }
        if (d->showTitle && d->title.width() * 0.5f > room) d->showTitle = false;
    }
    d->tabs.setSelected(d->tab);

    // The one footer row: Installed: Turn off | Up | Down | Remove. Get Mods: Install.
    const float rowY = f.body.origin.y;
    const float iconW = d->btnH * 1.3f;
    if (inst) {
        const float rw = std::max(du(86), std::min(du(110), cw * 0.16f));
        const float tw = std::max(du(86), std::min(du(120), cw * 0.18f));
        d->toggle.setRect(CGRectMake(left, rowY, tw, d->btnH));
        d->up.setRect(CGRectMake(left + tw + gap, rowY, iconW, d->btnH));
        d->down.setRect(CGRectMake(left + tw + gap + iconW + gap, rowY, iconW, d->btnH));
        d->remove.setRect(CGRectMake(left + tw + gap + 2.0f * (iconW + gap), rowY, rw, d->btnH));
    } else {
        d->install.setRect(CGRectMake(left, rowY, du(120), d->btnH));
    }
    { std::vector<GLW::Button*> hb; if (inst) { hb.push_back(&d->toggle); hb.push_back(&d->up); hb.push_back(&d->down); hb.push_back(&d->remove); } else hb.push_back(&d->install); spreadHits(hb); }
    d->footX = (inst ? d->remove.rect().origin.x + d->remove.rect().size.width : d->install.rect().origin.x + d->install.rect().size.width) + gap * 1.5f;
    d->footRight = right;
    d->footY = rowY;
    d->settings.setEnabled(d->canSettings());

    // Toggle / Install labels flip on state (setLabel is a raster: only on change).
    const ContentPack::ModPack* sp = d->pack();
    const std::string tl = (sp && sp->state == ContentPack::PACK_DISABLED) ? "Turn on" : "Turn off";
    if (tl != d->shownToggle) { d->shownToggle = tl; d->toggle.setLabel(tl.c_str(), txt(TXT_BTN)); }
    d->toggle.setTone(tl == "Turn on" ? GLW::Button::TONE_POSITIVE : GLW::Button::TONE_DEFAULT);
    const bool busy = d->dlJob != 0;
    const std::string il = busy ? "Cancel" : "Install";
    if (il != d->shownInstall) {
        d->shownInstall = il;
        d->install.setLabel(il.c_str(), txt(TXT_BTN));
        d->install.setTone(busy ? GLW::Button::TONE_DANGER : GLW::Button::TONE_POSITIVE);
    }
    d->toggle.setEnabled(d->canToggle());
    d->up.setEnabled(d->canMove(-1));
    d->down.setEnabled(d->canMove(+1));
    d->remove.setEnabled(d->canRemove());
    d->file.setEnabled(canPick && d->pickWait == 0);
    d->refresh.setEnabled(!d->catJob && !busy);
    d->install.setEnabled(busy || d->entry() != NULL);

    if (d->page) {   // K.7-2b: the pack's settings page replaces the list and the detail pane
        const float barW = du(20);
        const float bodyTop2 = f.body.origin.y + f.body.size.height;
        const float bodyBottom2 = f.body.origin.y + d->btnH + gap;
        d->pageContent = CGRectMake(left, bodyBottom2, cw - barW - du(6), std::max(d->pitch, bodyTop2 - bodyBottom2));
        d->rl.layout(d->pageContent, CGRectMake(left + cw - barW, bodyBottom2, barW, d->pageContent.size.height));
        const std::string titleKey = d->pageTitleText + "|" + std::to_string((int)(textPt(22, FACE_DISPLAY) * 10.0f)) + "|" + std::to_string((int)cw);
        if (titleKey != d->shownPageTitle) {
            d->shownPageTitle = titleKey;
            d->pageTitleL.set(d->pageTitleText.c_str(), textPt(22, FACE_DISPLAY), UITextAlignmentCenter, std::max(du(60), (float)(cw - 2.0f * (d->back.rect().size.width + gap))), FACE_DISPLAY);
        }
        d->titleY = f.titleY(d->pageTitleL);
        return;
    }

    // Body: list + scrollbar, detail beside (wide) or below (narrow).
    const bool narrow = cw < du(540);
    const float bodyTop = f.body.origin.y + f.body.size.height;
    const float bodyBottom = rowY + d->btnH + tokGapBelow(d->btnH);
    const float bodyH = std::max(d->pitch, bodyTop - bodyBottom);
    const float barW = du(20);
    float listW, listAreaH;
    if (narrow) { listW = cw; listAreaH = std::floor(bodyH * 0.5f); }
    else        { listW = std::floor(cw * 0.60f); listAreaH = bodyH; }   // H3: the list gets ~60 %
    int vis = (int)std::floor((listAreaH + 0.5f) / d->pitch);
    if (vis < 1) vis = 1;
    if (vis > MM_MAX_ROWS) vis = MM_MAX_ROWS;
    const float listH = vis * d->pitch;
    d->list = CGRectMake(left, bodyTop - listH, listW - barW - du(6), listH);
    d->scroll.setBarRect(CGRectMake(left + listW - barW, bodyTop - listH, barW, listH));
    d->scroll.setPitch(d->pitch);
    d->scroll.setRows(d->count(), vis);
    d->scroll.setFirst(d->first[d->tab]);
    d->first[d->tab] = d->scroll.first();
    if (d->sel[d->tab] >= d->count()) d->sel[d->tab] = d->count() - 1;
    if (narrow) d->detail = CGRectMake(left, bodyBottom, cw, std::max(0.0f, bodyTop - listH - gap - bodyBottom));
    else        d->detail = CGRectMake(left + listW + gap, bodyBottom, cw - listW - gap, bodyTop - bodyBottom);

    for (int r = 0; r < MM_MAX_ROWS; r++) {
        d->rows[r].setRect(CGRectMake(d->list.origin.x, d->list.origin.y + listH - (r + 1) * d->pitch, d->list.size.width, d->pitch));
        d->rows[r].setLast(r == vis - 1);
    }
    for (int r = 0; r < vis; r++) {
        const int v = d->scroll.first() + r;
        std::string t, dt;
        if (v < d->count()) {
            if (inst) { t = packTitle(d->packs[(size_t)v]); dt = stateWord(d->packs[(size_t)v].state); if (!d->packs[(size_t)v].scripts.empty()) dt += ", Scripts"; }
            else {
                t = d->cat[(size_t)v].name.empty() ? d->cat[(size_t)v].id : d->cat[(size_t)v].name;
                const char* iv = d->installed(d->cat[(size_t)v].id);
                dt = *iv ? "Installed" : "";
                if (d->cat[(size_t)v].scripts) dt += dt.empty() ? "Scripts" : ", Scripts";
            }
        }
        const std::string key = (inst ? "i:" : "g:") + t + "\n" + dt;
        if (!d->rowBuilt[r] || key != d->rowText[r]) {
            d->rowBuilt[r] = true;
            d->rowText[r] = key;
            d->rows[r].setTitle(t.c_str(), txt(TXT_ROW));
            d->rows[r].setDetail(dt.c_str(), txt(TXT_ROW_DETAIL));
        }
        d->rows[r].setSelected(v == d->sel[d->tab] && v < d->count());
    }

    // The detail pane's lines: rebuilt when the selection, the data or the pane width/height changes.
    char key[160];
    std::snprintf(key, sizeof(key), "%d:%d:%d:%.0f:%.0f:%d", d->tab, d->sel[d->tab], d->gen, d->detail.size.width, d->detail.size.height, d->dlJob != 0);
    if (key != d->detailKey) {
        d->detailKey = key;
        const float dp = tok(TOK_INSET), wrap = std::max(du(40), (float)d->detail.size.width - 2.0f * dp);
        for (int i = 0; i < MM_MAX_LINES; i++) d->lines[i].clear();
        d->nLines = 0;
        d->detailPlain.clear();
        float used = dp;
        const float room = d->detail.size.height - dp;
        int more = 0;
        auto add = [&](const std::string& text, float pt, GLW::Color c, bool bold) {
            if (text.empty()) return;
            d->detailPlain += text + "\n";
            if (d->nLines >= MM_MAX_LINES - 1) { more++; return; }
            GLW::Label& L = d->lines[d->nLines];
            L.set(text.c_str(), pt, UITextAlignmentLeft, wrap, bold ? FACE_DISPLAY : FACE_BODY);
            if (used + L.height() > room) { L.clear(); more++; return; }
            used += L.height() + du(2);
            d->lineColor[d->nLines++] = c;
        };
        if (inst) {
            const ContentPack::ModPack* p = d->pack();
            if (p) {
                add(packTitle(*p), textPt(21, FACE_DISPLAY), kText, true);
                std::string idv = p->id.empty() ? "(no id)" : p->id;
                if (!p->version.empty()) idv += "  v" + p->version;
                add(idv, textPt(14, FACE_BODY), kTextSecondary, false);
                add(p->fromExtraDir ? "From a --packs= folder: always on, can't be moved or removed." : "Folder: Packs/" + p->folder, textPt(14, FACE_BODY), kTextSecondary, false);
                char b[64];
                std::snprintf(b, sizeof(b), "%d block%s", (int)p->blocksInFile, p->blocksInFile == 1 ? "" : "s");
                add(b, textPt(14, FACE_BODY), kText, false);   // H3: the row already says the state
                if (!p->why.empty()) add(p->why, textPt(14, FACE_BODY), kTextWarn, false);
                // K.8-6 (C-12, C-9): a "Scripts" tag, and what the scripts did the last time a world ran them
                if (!p->scripts.empty()) {
                    add("Runs scripts (" + std::to_string(p->scripts.size()) + " file" + (p->scripts.size() == 1 ? "" : "s") + ")", textPt(14, FACE_BODY), kText, false);
                    for (const ModScript::Info& si : ModScript::lastReport()) {
                        if (si.pack != p->id) continue;
                        if (si.stopped) add("Scripts stopped: " + si.why, textPt(14, FACE_BODY), kTextError, false);
                        else if (si.errors > 0) {
                            char eb[48];
                            std::snprintf(eb, sizeof(eb), "%d script error%s. Last:", si.errors, si.errors == 1 ? "" : "s");
                            add(eb, textPt(14, FACE_BODY), kTextWarn, false);
                            add(si.why, textPt(13, FACE_BODY), kTextError, false);
                        }
                        break;
                    }
                }
                if (!p->needs.empty()) add("Requires: " + joinNeeds(p->needs), textPt(14, FACE_BODY), kTextSecondary, false);
                if (!p->conflicts.empty()) add("Conflicts with: " + joinNeeds(p->conflicts), textPt(14, FACE_BODY), kTextSecondary, false);
                for (size_t i = 0; i < p->lines.size(); i++)
                    add(p->lines[i], textPt(13, FACE_BODY), p->lines[i].find("warning:") != std::string::npos ? kTextSecondary : kTextError, false);
            } else {
                add("No mods installed.", textPt(18, FACE_DISPLAY), kText, true);
                add("Put a pack folder in Packs/, or install a .zip.", textPt(14, FACE_BODY), kTextSecondary, false);
            }
        } else {
            const PackInstall::CatalogueEntry* e = d->entry();
            if (e) {
                add(e->name.empty() ? e->id : e->name, textPt(21, FACE_DISPLAY), kText, true);
                std::string v = e->id + "  v" + e->version;
                add(v, textPt(14, FACE_BODY), kTextSecondary, false);
                if (!e->author.empty()) add("By " + e->author, textPt(14, FACE_BODY), kTextSecondary, false);
                if (e->size >= 0) add(sizeText(e->size), textPt(14, FACE_BODY), kTextSecondary, false);
                const char* iv = d->installed(e->id);
                if (*iv) add(std::string("installed v") + iv, textPt(14, FACE_BODY), kText, false);
                if (!e->needs.empty()) { std::string r; for (size_t i = 0; i < e->needs.size(); i++) r += (i ? ", " : "") + e->needs[i]; add("Requires: " + r, textPt(14, FACE_BODY), kTextSecondary, false); }
                if (e->scripts) add("Runs scripts", textPt(14, FACE_BODY), kText, false);
                add(e->description, textPt(14, FACE_BODY), kText, false);
            }
        }
        for (size_t i = 0; i < d->installLines.size(); i++)
            add(d->installLines[i], textPt(13, FACE_BODY), d->installLines[i].find("warning:") != std::string::npos ? kTextSecondary : kTextError, false);
        if (more > 0 && d->nLines < MM_MAX_LINES) {
            char b[40];
            std::snprintf(b, sizeof(b), "(%d more line%s)", more, more == 1 ? "" : "s");
            d->lines[d->nLines].set(b, textPt(13, FACE_BODY), UITextAlignmentLeft, wrap, FACE_BODY);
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
        if (int wheel = eden_ui_take_wheel()) d->rl.scrollBy(-wheel);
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
                    if (d->back.hit(mx, my)) { d->closePage(); return; }
                    continue;
                }
                d->rl.touchUp(i, mx, my);
                int row;
                GLW::RowList::Event ev;
                while (d->rl.takeChange(&row, &ev)) {
                    if (ev == GLW::RowList::EV_TEXT) d->askText(row);
                    else d->saveRow(row);
                }
            }
        }
        // A slider drag saves per snapped step while it is held.
        int row;
        GLW::RowList::Event ev;
        while (d->rl.takeChange(&row, &ev)) {
            if (ev == GLW::RowList::EV_TEXT) d->askText(row);
            else d->saveRow(row);
        }
        return;
    }
    if (int wheel = eden_ui_take_wheel()) { d->scroll.scrollBy(-wheel); d->first[d->tab] = d->scroll.first(); }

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
            if (d->barTouch < 0 && d->scroll.hitBar(mx, my)) {
                d->barTouch = i;
                d->scroll.barBegin(my);
                d->first[d->tab] = d->scroll.first();
            } else if (d->listTouch < 0 && inList(mx, my)) {
                d->listTouch = i;
                d->scroll.beginContentDrag(my);
                d->downRow = -1;
                for (int r = 0; r < d->scroll.visible(); r++)
                    if (d->rows[r].hit(mx, my)) d->downRow = d->scroll.first() + r;
            }
        }
        if (touches[i].inuse == usage_id && touches[i].down == M_DOWN) {
            if (i == d->barTouch) { d->scroll.barDragTo(touches[i].my); d->first[d->tab] = d->scroll.first(); }
            if (i == d->listTouch && d->scroll.contentDragTo(touches[i].my)) { d->downRow = -1; d->first[d->tab] = d->scroll.first(); }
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
            if (i == d->barTouch) { d->scroll.endDrag(); d->barTouch = -1; continue; }
            if (i == d->listTouch) {
                const bool scrolled = d->scroll.scrolling();
                d->scroll.endDrag();
                d->listTouch = -1;
                const int row = d->downRow;
                d->downRow = -1;
                if (!scrolled && row >= 0 && row < d->count()) {
                    const int r = row - d->scroll.first();
                    if (r >= 0 && r < d->scroll.visible() && d->rows[r].hit(mx, my)) d->sel[d->tab] = row;
                }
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
    Focus::screen(this);   // UX.7

    fill(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, kScrim);
    bevel(d->panel, BEVEL_WINDOW);
    d->back.render();
    if (d->page) {   // K.7-2b
        d->pageTitleL.drawCentered(d->panel.origin.x + d->panel.size.width * 0.5f, d->titleY, kText);
        d->rl.render();
        const std::string pst = d->status.empty() ? std::string("Saved as you change them. Apply when a world opens.") : d->status;
        const float pw = d->footRight - d->panel.origin.x - tok(TOK_INSET);
        if (pst != d->shownStatus) { d->shownStatus = pst; d->statusL.set(pst.c_str(), textPt(14, FACE_BODY), UITextAlignmentLeft, std::max(du(40), pw), FACE_BODY); }
        d->statusL.draw(d->panel.origin.x + tok(TOK_INSET), d->footY + (d->btnH + d->statusL.height()) * 0.5f, d->status.empty() ? kTextSecondary : kText);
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
            d->empty.set(emptyText.c_str(), textPt(22, FACE_DISPLAY), UITextAlignmentCenter);
            const char* hint = inst ? "Put a pack folder in Packs/ or install a .zip." : (!d->catStatus.empty() ? d->catStatus.c_str() : "");
            d->emptyHint.set(hint, textPt(14, FACE_BODY), UITextAlignmentCenter, d->list.size.width - du(20), FACE_BODY);
        }
    }
    if (!d->empty.empty()) {
        const float cx = d->list.origin.x + d->list.size.width * 0.5f;
        const float h = d->empty.height() + du(6) + d->emptyHint.height();
        const float yTop = d->list.origin.y + (d->list.size.height + h) * 0.5f;
        d->empty.drawCentered(cx, yTop, kText);
        d->emptyHint.drawCentered(cx, yTop - d->empty.height() - du(6), kTextSecondary);
    } else {
        for (int r = 0; r < d->scroll.visible() && d->scroll.first() + r < d->count(); r++) d->rows[r].render();
    }
    d->scroll.render();

    // The detail pane.
    bevel(d->detail, BEVEL_CONTENT);
    const float dp = tok(TOK_INSET);
    float yTop = d->detail.origin.y + d->detail.size.height - dp;
    for (int i = 0; i < d->nLines; i++) {
        d->lines[i].draw(d->detail.origin.x + dp, yTop, d->lineColor[i]);
        yTop -= d->lines[i].height() + du(2);
    }
    if (d->dlJob) {
        progressBar(CGRectMake(d->detail.origin.x + dp, d->detail.origin.y + dp, d->detail.size.width - 2.0f * dp, du(18)),
                    d->dlFrac, d->clock * 0.8f);
    }

    // Action rows.
    if (inst) { d->toggle.render(); d->up.render(); d->down.render(); d->remove.render(); }
    else d->install.render();

    // Footer: the outcome of the last action, else the standing note.
    // UX.11 (U9): a refused mod's reason on the footer too (phones have no room for the detail pane).
    std::string st = d->status.empty() ? std::string(kFooter) : d->status;
    bool refusedWhy = false;
    if (d->status.empty() && d->tab == TAB_INSTALLED) {
        const int si = d->sel[d->tab];
        if (si >= 0 && si < (int)d->packs.size() && d->packs[(size_t)si].state == ContentPack::PACK_REFUSED && !d->packs[(size_t)si].why.empty()) {
            st = d->packs[(size_t)si].why; refusedWhy = true;
        }
    }
    const float fx = d->footX;
    const float fw = d->footRight - fx;
    if (st != d->shownStatus) {
        d->shownStatus = st;
        d->statusL.set(st.c_str(), textPt(14, FACE_BODY), UITextAlignmentLeft, std::max(du(40), fw), FACE_BODY);
    }
    d->statusL.draw(fx, d->footY + (d->btnH + d->statusL.height()) * 0.5f, refusedWhy ? kTextError : (d->status.empty() ? kTextSecondary : kText));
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
    if (!std::strcmp(which, "scrollbar")) return d->scroll.barRect();
    return CGRectMake(0, 0, 0, 0);
}
CGRect ModsMenu::tabRect(int t) { mm_layout(d); return d->tabsOn ? d->tabs.tabRect(t) : CGRectMake(0, 0, 0, 0); }
bool ModsMenu::rowRect(int index, CGRect* r) {
    mm_layout(d);
    const int k = index - d->scroll.first();
    if (index < 0 || k < 0 || k >= d->scroll.visible() || index >= d->scroll.total()) return false;
    if (r) *r = d->rows[k].rect();
    return true;
}
void ModsMenu::showRow(int index) { mm_layout(d); d->scroll.ensureVisible(index); d->first[d->tab] = d->scroll.first(); }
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
