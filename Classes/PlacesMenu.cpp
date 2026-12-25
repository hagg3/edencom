#include "PlacesMenu.h"
#include "GLDialog.h"
#include "MapScreen.h"
#include "ModMenuScreen.h"
#include "Player.h"
#include "StrUtil.h"
#include "World.h"
#include <cmath>

namespace PlacesMenu {

namespace {

const char* const kSave[] = {"Save", "Cancel"};
Places::Place g_new;               // while its name is asked for
size_t g_chosen;                   // the place a dialog is about

const int NAME_BYTES = emod::PLACES_NAME - 1;

void pressed(int row);
void show(int at) {   // and brings row `at` into view
    const std::vector<Places::Place>& all = Places::list();
    ModMenu::Spec s;
    s.title = "Places";
    s.pressed = pressed;
    s.tabs.resize(1);
    std::vector<ModMenu::Row>& rows = s.tabs[0].rows;
    ModMenu::Row save;
    save.type = ModMenu::R_BUTTON;
    save.label = "Save where you are";
    save.action = "Save...";
    save.enabled = !Places::closed() && !Places::full();
    save.hint = Places::closed() ? Places::closed() : Places::full() ? strf("A world holds %d places.", (int)emod::PLACES_MAX) : "This exact spot and view.";
    rows.push_back(save);
    const Vector me = World::getWorld->player->pos;
    for (const Places::Place& p : all) {
        ModMenu::Row r;
        r.type = ModMenu::R_ROW;
        r.label = p.name;
        const double away = std::hypot((double)p.x - me.x, (double)p.z - me.z);
        r.hint = away < 1 ? "You are here" : strf("%d block%s away", (int)away, away < 2 ? "" : "s");
        rows.push_back(r);
    }
    if (all.empty() && !Places::closed()) {
        ModMenu::Row r;
        r.type = ModMenu::R_TEXT;
        r.label = "No places yet. You can also tap a spot on the map to save it.";
        rows.push_back(r);
    }
    ModMenuScreen::open(SERIAL, s, 0);
    if (at) ModMenuScreen::showRow(at);
}
void refresh(int at) { if (ModMenuScreen::serial() == SERIAL) show(at); }

void named(int button, const char* text) {
    if (button != 0) return;
    Places::add(g_new, text);
    refresh(rowOf(Places::list().size() - 1));
}
void renamed(int button, const char* text) {
    if (button != 0) return;
    Places::rename(g_chosen, text);
    refresh(rowOf(g_chosen));
}
void deleted(int button) {
    if (button != 0) return;
    Places::remove(g_chosen);
    refresh(0);
}
void act(int button) {
    if (g_chosen >= Places::list().size()) return;
    const Places::Place& p = Places::list()[g_chosen];
    if (!GLDialog::textEntryAvailable() && button > 0) ++button;   // no Rename then
    if (button == 0) MapScreen::go(g_chosen);
    else if (button == 1) GLDialog::prompt("Rename place", NULL, p.name.c_str(), NAME_BYTES, kSave, 2, renamed);
    else if (button == 2) {
        static const char* const kButtons[] = {"Delete", "Cancel"};
        GLDialog::show("Delete it?", (p.name + " leaves the list. What is built there stays.").c_str(), kButtons, 2, deleted);
        GLDialog::setDanger(0);
    }
}
void pressed(int row) {
    if (row == 0) { save(Places::here()); return; }
    if (row < 0 || (size_t)row > Places::list().size()) return;
    g_chosen = (size_t)row - 1;
    const Places::Place& p = Places::list()[g_chosen];
    static const char* const kAll[] = {"Go there", "Rename", "Delete", "Cancel"};
    static const char* const kNoText[] = {"Go there", "Delete", "Cancel"};
    const bool text = GLDialog::textEntryAvailable();
    GLDialog::show(p.name.c_str(), strf("At %d, %d, height %d.", (int)p.x, (int)p.z, (int)std::floor(p.y)).c_str(), text ? kAll : kNoText, text ? 4 : 3, act);
    GLDialog::setDanger(text ? 2 : 1);
}

}  // namespace

void open() { show(0); }
void close() { if (ModMenuScreen::serial() == SERIAL) ModMenuScreen::close(); }

void save(const Places::Place& p) {
    if (Places::closed() || Places::full()) return;
    g_new = p;
    const std::string name = Places::freeName();
    if (GLDialog::textEntryAvailable()) GLDialog::prompt("Save this place", NULL, name.c_str(), NAME_BYTES, kSave, 2, named);
    else named(0, name.c_str());
}

int rowOf(size_t place) { return 1 + (int)place; }

}  // namespace PlacesMenu
