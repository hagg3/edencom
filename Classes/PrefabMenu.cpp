#include "PrefabMenu.h"
#include "BuildGhost.h"
#include "BuildTools.h"
#include "GLDialog.h"
#include "ModMenuScreen.h"
#include "Prefab.h"
#include "Renderer.h"
#include "StrUtil.h"
#include "port/src/shim/foundation/eden_fs.h"
#include "port/src/seam/DisplayProfile.h"
#include <map>

extern "C" int eden_reveal_folder(const char* path);   // WindowState_native.cpp

namespace PrefabMenu {

namespace {

const int PICTURE = 96;            // pixels
const float PICTURE_H = 40;        // OS points
const int LOOK_AGAIN = 60;         // frames between looks at the folder

bool g_open = false;
std::vector<Prefab::Entry> g_list;
std::map<std::string, R::Tex> g_pictures;   // by file; 0 = it has none
long long g_stamp = 0;             // the folder's, when g_list was read
int g_look = 0;
bool g_folderRow = false;
std::string g_file;                // the prefab a dialog is about
Region::Clip g_clip;               // the box, while its name is asked for
Prefab::Origin g_from;
std::string g_name;                // of the prefab it would replace

int first() { return g_folderRow ? 2 : 1; }
void dropPicture(const std::string& file) {
    const auto it = g_pictures.find(file);
    if (it == g_pictures.end()) return;
    if (it->second) R::texDestroy(it->second);
    g_pictures.erase(it);
}
void ignore(int) {}
void tell(const char* title, const std::string& why) {
    static const char* const kOk[] = {"OK"};
    GLDialog::show(title, why.c_str(), kOk, 1, ignore);
}
std::string sizeText(int nx, int nz, int ny) { return strf("%d x %d x %d", nx, nz, ny); }
const Prefab::Entry* chosen() {
    for (const Prefab::Entry& e : g_list) if (e.file == g_file) return &e;
    return NULL;
}

void pressed(int row);
void show(const std::string& at) {   // reads the folder, and brings the prefab called `at` into view
    g_list = Prefab::list();
    g_stamp = eden_fs_mtime(Prefab::dir());
    g_look = LOOK_AGAIN;
    ModMenu::Spec s;
    s.title = "Prefabs";
    s.pressed = pressed;
    s.tabs.resize(1);
    std::vector<ModMenu::Row>& rows = s.tabs[0].rows;
    ModMenu::Row save;
    save.type = ModMenu::R_BUTTON;
    save.label = "Save the box";
    save.action = "Save...";
    save.enabled = BuildTools::corners() == 2;
    const Region::Box b = BuildTools::box();
    save.hint = save.enabled ? "The " + sizeText(b.nx, b.nz, b.ny) + " blocks you selected, to use in any world." : "Set two corners first.";
    rows.push_back(save);
    g_folderRow = eden_device_class() == EDEN_DEVICE_DESKTOP;
    if (g_folderRow) {
        ModMenu::Row f;
        f.type = ModMenu::R_BUTTON;
        f.label = "Prefabs folder";
        f.action = "Open";
        f.hint = "Put .epfab files here, from VuencEdit too.";
        rows.push_back(f);
    }
    for (const Prefab::Entry& e : g_list) {
        ModMenu::Row r;
        r.type = ModMenu::R_ROW;
        r.label = e.name;
        r.hint = e.why.empty() ? sizeText(e.nx, e.nz, e.ny) : e.why;
        r.pictureH = PICTURE_H;
        rows.push_back(r);
    }
    if (g_list.empty()) {
        ModMenu::Row r;
        r.type = ModMenu::R_TEXT;
        r.label = g_folderRow ? "No prefabs yet." : "No prefabs yet. Files from elsewhere go in the Prefabs folder: the Files app, under Emod.";
        rows.push_back(r);
    }
    ModMenuScreen::open(SERIAL, s, 0);
    for (size_t i = 0; i < g_list.size(); ++i) {
        const auto p = g_pictures.find(g_list[i].file);
        if (p != g_pictures.end()) ModMenuScreen::setPicture(first() + (int)i, p->second);
        if (g_list[i].name == at) ModMenuScreen::showRow(first() + (int)i);
    }
}

// ---- save

void write() {
    std::string why;
    const bool ok = Prefab::save(g_name, g_clip, g_from, &why);
    g_clip = Region::Clip();
    if (!ok) { tell("Not saved", why); return; }
    for (const Prefab::Entry& e : Prefab::list()) if (e.name == g_name) dropPicture(e.file);
    show(g_name);
}
void askName(const std::string& name);
void replaceIt(int chosen) {
    if (chosen == 0) write();
    else askName(g_name);
}
void named(int chosen, const char* text) {
    if (chosen != 0) { g_clip = Region::Clip(); return; }
    g_name = Prefab::cleanName(text);
    if (g_name.empty()) g_name = Prefab::freeName();
    if (!Prefab::taken(g_name, &g_name)) { write(); return; }
    static const char* const kButtons[] = {"Replace", "Cancel"};
    GLDialog::show("Replace it?", ("There is already a prefab called " + g_name + ".").c_str(), kButtons, 2, replaceIt);
    GLDialog::setDanger(0);
}
std::string g_note;                // what the prefab leaves out
void askName(const std::string& name) {
    static const char* const kButtons[] = {"Save", "Cancel"};
    if (GLDialog::textEntryAvailable()) GLDialog::prompt("Save prefab", g_note.empty() ? NULL : g_note.c_str(), name.c_str(), 60, kButtons, 2, named);
    else named(0, name.c_str());
}
void saveBox() {
    const Region::Box b = BuildTools::box();
    std::string why;
    if (!Region::read(b, &g_clip, 0, &why)) { tell("Not saved", why); return; }
    bool any = false;
    for (uint8_t t : g_clip.types) any |= t != 0;
    if (!any) { tell("Not saved", "There is only air in the box."); return; }
    g_note.clear();
    if (g_clip.signs || g_clip.cmds) g_note = "Signs and commands stay behind.";
    if (Prefab::stock(&g_clip)) g_note += std::string(g_note.empty() ? "" : " ") + "Mod blocks become ordinary ones.";
    g_from = Prefab::Origin();
    g_from.x = b.x; g_from.z = b.z; g_from.y = b.y;
    askName(Prefab::freeName());
}

// ---- one prefab

void renamed(int button, const char* text) {
    const Prefab::Entry* e = chosen();
    const std::string name = Prefab::cleanName(text);
    if (button != 0 || !e || name.empty() || name == e->name) return;
    std::string why;
    if (!Prefab::rename(e->file, name, &why)) { tell("Not renamed", why); return; }
    dropPicture(g_file);
    show(name);
}
void deleted(int button) {
    if (button != 0) return;
    if (!Prefab::remove(g_file)) { tell("Not deleted", "The file can't be deleted."); return; }
    dropPicture(g_file);
    show("");
}
void askDelete(const Prefab::Entry& e) {
    static const char* const kButtons[] = {"Delete", "Cancel"};
    GLDialog::show("Delete it?", (e.name + " goes for good. What you built with it stays.").c_str(), kButtons, 2, deleted);
    GLDialog::setDanger(0);
}
void place(const Prefab::Entry& e) {
    Prefab::Loaded l;
    std::string why;
    if (!Prefab::load(e.file, &l, &why)) { tell("Not placed", why); return; }
    std::string say = e.name;
    if (l.records) say += ", without signs and commands";
    if (l.standIns) say += strf(". %d unknown blocks are stone", l.standIns);
    close();
    BuildTools::paste(std::move(l.clip), say);
}
void act(int button) {
    const Prefab::Entry* e = chosen();
    if (!e) return;
    static const char* const kButtons[] = {"Save", "Cancel"};
    int what = button;
    if (!GLDialog::textEntryAvailable() && what > 0) ++what;   // no Rename then
    if (what == 0) place(*e);
    else if (what == 1) GLDialog::prompt("Rename prefab", NULL, e->name.c_str(), 60, kButtons, 2, renamed);
    else if (what == 2) askDelete(*e);
}
void actBad(int button) { if (button == 0 && chosen()) askDelete(*chosen()); }

void pressed(int row) {
    if (row == 0) { saveBox(); return; }
    if (g_folderRow && row == 1) { eden_reveal_folder(Prefab::dir().c_str()); return; }
    if (row < first() || row - first() >= (int)g_list.size()) return;
    const Prefab::Entry& e = g_list[(size_t)(row - first())];
    g_file = e.file;
    static const char* const kAll[] = {"Place", "Rename", "Delete", "Cancel"};
    static const char* const kNoText[] = {"Place", "Delete", "Cancel"};
    static const char* const kBad[] = {"Delete", "Cancel"};
    if (!e.why.empty()) { GLDialog::show(e.name.c_str(), e.why.c_str(), kBad, 2, actBad); GLDialog::setDanger(0); return; }
    const bool text = GLDialog::textEntryAvailable();
    GLDialog::show(e.name.c_str(), (sizeText(e.nx, e.nz, e.ny) + " blocks").c_str(), text ? kAll : kNoText, text ? 4 : 3, act);
    GLDialog::setDanger(text ? 2 : 1);
}

}  // namespace

void open() {
    g_open = true;
    show("");
}

bool isOpen() { return g_open; }

void close() {
    if (!g_open) return;
    g_open = false;
    if (ModMenuScreen::serial() == SERIAL) ModMenuScreen::close();
    while (!g_pictures.empty()) dropPicture(std::string(g_pictures.begin()->first));
    std::vector<Prefab::Entry>().swap(g_list);
    g_clip = Region::Clip();
    BuildGhost::drop();   // the colours the pictures were made with
}

void update() {
    if (!g_open) return;
    if (ModMenuScreen::serial() != SERIAL) { close(); return; }   // Back
    if (GLDialog::active()) return;
    if (--g_look <= 0) {
        g_look = LOOK_AGAIN;
        if (eden_fs_mtime(Prefab::dir()) != g_stamp) { show(""); return; }
    }
    for (size_t i = 0; i < g_list.size(); ++i) {
        CGRect r;
        const Prefab::Entry& e = g_list[i];
        if (!e.why.empty() || g_pictures.count(e.file) || !ModMenuScreen::rowControlRect(first() + (int)i, &r)) continue;
        Prefab::Loaded l;
        R::Tex t = 0;
        if (Prefab::load(e.file, &l, NULL)) {
            const std::vector<uint8_t> px = BuildGhost::picture(l.clip, PICTURE);
            R::TexDesc d = {};
            d.w = d.h = PICTURE;
            d.format = R::TF_RGBA8;
            d.mipmaps = d.linear = d.clampS = d.clampT = true;
            d.label = "prefab";
            t = R::texCreate(d, px.data());
        }
        g_pictures[e.file] = t;
        ModMenuScreen::setPicture(first() + (int)i, t);
        return;   // one a frame
    }
}

int saveRow() { return 0; }
int rowOf(const char* name) {
    for (size_t i = 0; i < g_list.size(); ++i) if (g_list[i].name == name) return first() + (int)i;
    return -1;
}

}  // namespace PrefabMenu
