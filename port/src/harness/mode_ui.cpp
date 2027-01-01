// G.4: split out of the old eden_main_native.cpp (see harness.h). Mode group "ui".
extern bool DEV_TOOLS_ALLOWED;   // Hud.cpp
#include "harness.h"
#include "../../../Classes/Horizon.h"       // RD.7f
#include "../../../Classes/Weather.h"       // SX.6
#include "../../../Classes/DebugMenu.h"
#include "../../../Classes/GLDialog.h"
#include "../../../Classes/ContentPack.h"   // K.7-2b
#include "eden_fs.h"
#include "../shim/foundation/eden_prefs.h"

using namespace harness;

namespace harness {
namespace g_ui {


// ---------------------------------------------------------------------------------------------
// --keybind-selftest  (Phase N Stage 5.2/5.3)
// ---------------------------------------------------------------------------------------------
// Stage 5.2 moved the keybind map out of `public/eden-keybinds.js` and into the shared C model
// (port/src/seam/Settings.cpp). The thing that has to be true afterwards is not "the setter
// stored a number" — it is that the INPUT PATH reads the model, i.e. that rebinding moves the
// behaviour off the old key and onto the new one. So this asserts BOTH directions: the new key
// works AND the old one has stopped. A test that only checked the new key would pass against an
// Input_native.cpp that still had its hard-coded `switch (sc)` and merely also consulted the
// model, which is exactly the half-ported state this stage could have landed in.
//
// It also asserts the double-binding case, because "one key, two actions" is shipped
// configuration (Ctrl is flyDown and crouch) and the iterator that honours it
// (eden_keybind_action_after) is new code with exactly one caller.
extern "C" void eden_test_force_touch_input(void);   // Settings.cpp (X.19)
extern "C" void eden_text_input_clamp_keep(float, float, float*, float*);   // Input_native.cpp (FT.6)
extern "C" float eden_text_input_lift(float fieldTop, float areaBottom, float windowH, float cover);   // same file
extern "C" {
int  eden_keybind_count(void);
int  eden_keybind_index(const char* action);
int  eden_keybind_get(int i);
int  eden_keybind_default(int i);
void eden_keybind_set(int i, int code);
void eden_keybind_reset_all(void);
int  eden_keybind_action_after(int prev, int code);
int  eden_keybind_capture_active(void);
void eden_keybind_capture_begin(int i);
int  eden_keybind_capture_feed(int code);
const char* eden_keybind_code_name(int code);
}

// ---------------------------------------------------------------------------------------------
// --ui-selftest  (Stage 5.4 widgets + N.4.5 text entry and world rename)
// ---------------------------------------------------------------------------------------------
// Drives the REAL screens with the inputs a player would produce — pointer events at the rects
// the screen itself reports (SettingsMenu::showRow), SDL text/key events pushed through the pump
// — and asserts on the model and the disk, never on the widgets' own state. Headless: none of
// this needs a pixel, and --shot is the artefact for what it looks like.
extern "C" {
float eden_settings_get(int i);
int   eden_settings_kind(int i);
int   eden_settings_enum_count(int i);
void  eden_input_pointer_event(int phase, int identity, float x, float y);
}
extern "C" void eden_settings_set_text(int i, const char* text);   // K.3-6
extern "C" const char* eden_settings_text(int i);   // K.3-8
extern "C" int eden_settings_scope(int i);   // SX.6
int settings_index(const char* key) {
    for (int i = 0; i < eden_settings_count(); ++i)
        if (std::strcmp(eden_settings_key(i), key) == 0) return i;
    return -1;
}

// Engine touches are y-UP point space; eden_input_pointer_event takes y-DOWN (window order).
const int kUiPointer = 4242;
void ui_pointer(int phase, float x, float yUp) {
    eden_input_pointer_event(phase, kUiPointer, x, SCREEN_HEIGHT - yUp);
}
void ui_tap(float x, float yUp) {
    ui_pointer(0, x, yUp); tick(2);
    ui_pointer(2, x, yUp); tick(2);
}

void push_text(const char* utf8) {          // must be a literal: SDL keeps the pointer
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.text = utf8;
    SDL_PushEvent(&e);
}
void push_tap_key(SDL_Scancode sc) { push_key(sc, true); push_key(sc, false); }

int  g_promptChosen = -2;
std::string g_promptText;
void ui_prompt_cb(int chosen, const char* text) { g_promptChosen = chosen; g_promptText = text ? text : ""; }

bool read_file(const std::string& path, std::vector<unsigned char>* out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out->clear();
    unsigned char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out->insert(out->end(), buf, buf + n);
    std::fclose(f);
    return true;
}

void ui_tap_rect(CGRect r) { ui_tap(r.origin.x + r.size.width * 0.5f, r.origin.y + r.size.height * 0.5f); }

// I.7: put the main menu on the home screen or on the world list ("My Worlds") with the tap a
// player would make (the home's My Worlds tile, the list's Back). Boot lands on home; Quit to Menu
// and a Get Worlds download land on the list.
void ui_menu_to(bool home) {
    Menu* m = World::getWorld ? World::getWorld->menu : NULL;
    if (!m || (m->showhome != false) == home) return;
    ui_tap_rect(m->controlRect(home ? "back" : "home.myworlds"));
    tick(3);
}

// UX.1: a pointer build focuses the first field on open; touch deliberately does not (the keyboard would
// cover the screen unasked), so on touch the test makes the tap a player would make.
void ui_focus_field(CGRect r) {
    if (GLW::touchFloor() > 0.0f) { ui_tap_rect(r); tick(2); }
}

void push_wheel(float y) {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_MOUSE_WHEEL;
    e.wheel.y = y;
    e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    SDL_PushEvent(&e);
}

// ---------------------------------------------------------------------------------------------
// UX.7: the kit's focus model and hover (GLW::Focus), by the keys a player presses.
// ---------------------------------------------------------------------------------------------
extern "C" int eden_ui_focus_key(int key);
bool same_rect(CGRect a, CGRect b) {
    return std::fabs(a.origin.x - b.origin.x) < 0.5f && std::fabs(a.origin.y - b.origin.y) < 0.5f &&
           std::fabs(a.size.width - b.size.width) < 0.5f && std::fabs(a.size.height - b.size.height) < 0.5f;
}
bool focus_at(CGRect want) { CGRect r; return GLW::Focus::focusedRect(&r) && same_rect(r, want); }
// A key and the frames its effect needs: the key, the synthetic tap's two edges, a scroll's frame.
void focus_key(SDL_Scancode sc, bool shift = false) {
    for (int down = 1; down >= 0; --down) {
        SDL_Event e;
        SDL_zero(e);
        e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        e.key.scancode = sc;
        e.key.mod = shift ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE;
        SDL_PushEvent(&e);
    }
    tick(7);
}
void focus_pointer_clear() { eden_ui_focus_key(GLW::Focus::K_POINTER); tick(2); }
// Tab once per stop: every stop is visited once and the next Tab is back on the first.
bool focus_cycle(char* detail, size_t cap) {
    focus_pointer_clear();
    const int n = GLW::Focus::stops();
    std::vector<CGRect> seen;
    int distinct = 0;
    for (int i = 0; i < n; ++i) {
        focus_key(SDL_SCANCODE_TAB);
        CGRect r;
        if (!GLW::Focus::focusedRect(&r)) break;
        bool dup = false;
        for (size_t j = 0; j < seen.size(); ++j) dup |= same_rect(seen[j], r);
        if (!dup) distinct++;
        seen.push_back(r);
    }
    focus_key(SDL_SCANCODE_TAB);
    const bool wrapped = !seen.empty() && focus_at(seen[0]);
    std::snprintf(detail, cap, "%d stops, %d distinct, wrapped %d, ring %d", n, distinct, wrapped ? 1 : 0,
                  GLW::Focus::ringShown() ? 1 : 0);
    return n > 0 && distinct == n && wrapped && GLW::Focus::ringShown();
}

// On the world list, with more worlds than fit. Leaves the menu on the list, nothing loading.
int focus_ui_checks(Menu* m) {
    char detail[240];
    const bool touch = GLW::touchFloor() > 0.0f;
    int rings = 0, hovers = 0;
    eden_menu_select(m->firstVisibleRow() + 1);
    tick(3);
    const int sel0 = eden_menu_selected_index();
    const CGRect play = m->controlRect("play");
    eden_native_debug_set_pointer(play.origin.x + play.size.width * 0.5f, play.origin.y + play.size.height * 0.5f, 1);
    tick(3);
    GLW::Focus::debugCounts(NULL, NULL, true);
    tick(3);
    GLW::Focus::debugCounts(&rings, &hovers, true);

    if (touch) {
        // Touch never shows either, and the keys stay the game's: nothing is consumed or drawn.
        focus_key(SDL_SCANCODE_TAB);
        focus_key(SDL_SCANCODE_DOWN);
        focus_key(SDL_SCANCODE_RETURN);
        int r2 = 0, h2 = 0;
        GLW::Focus::debugCounts(&r2, &h2, true);
        std::snprintf(detail, sizeof(detail), "live %d ring %d rings %d hovers %d selected %d (was %d) loading %d",
                      GLW::Focus::live() ? 1 : 0, GLW::Focus::ringShown() ? 1 : 0, rings + r2, hovers + h2,
                      eden_menu_selected_index(), sel0, m->loading);
        check(!GLW::Focus::live() && !GLW::Focus::ringShown() && rings + r2 == 0 && hovers + h2 == 0 &&
              eden_menu_selected_index() == sel0 && m->loading == 0,
              "touch: no focus ring, no hover tint, keys not taken", detail);
        eden_native_debug_set_pointer(0, 0, -1);
        return 0;
    }

    std::snprintf(detail, sizeof(detail), "hovers %d rings %d", hovers, rings);
    check(hovers > 0 && rings == 0, "the pointer over Play tints it; no ring before a key", detail);
    eden_native_debug_set_pointer(0, 0, 0);
    tick(3);
    GLW::Focus::debugCounts(NULL, NULL, true);
    tick(3);
    GLW::Focus::debugCounts(&rings, &hovers, true);
    std::snprintf(detail, sizeof(detail), "hovers %d", hovers);
    check(hovers == 0, "no pointer, no tint", detail);

    // Tab order on My Worlds: Back, New, the list (one stop, at the selected row), the pane's Play, Properties, Share, Delete.
    {
        const int n = GLW::Focus::stops();
        std::vector<CGRect> seq;
        for (int i = 0; i < n; ++i) {
            focus_key(SDL_SCANCODE_TAB);
            CGRect r = CGRectMake(0, 0, 0, 0);
            GLW::Focus::focusedRect(&r);
            seq.push_back(r);
        }
        CGRect row;
        const bool haveRow = m->rowRect(sel0, &row);
        GLW::Focus::debugCounts(&rings, NULL, true);
        const bool order = n >= 5 && same_rect(seq[0], m->controlRect("back")) && same_rect(seq[1], m->controlRect("new")) &&
                           haveRow && same_rect(seq[2], row) && same_rect(seq[3], play) &&
                           same_rect(seq[n - 1], m->controlRect("delete"));
        std::snprintf(detail, sizeof(detail), "%d stops, rings drawn %d, selected %d (was %d)", n, rings,
                      eden_menu_selected_index(), sel0);
        check(order && rings > 0 && GLW::Focus::ringShown() && eden_menu_selected_index() == sel0 && m->loading == 0,
              "Tab order: Back, New, the selected row, Play ... Delete (Tab selects nothing)", detail);
        focus_key(SDL_SCANCODE_TAB);
        const bool wrap = focus_at(m->controlRect("back"));
        focus_key(SDL_SCANCODE_TAB, true);
        check(wrap && focus_at(m->controlRect("delete")), "Tab wraps to Back; Shift-Tab steps back to Delete", "");
    }

    // Arrows move selected_world: from nothing focused they start at the selected row.
    {
        focus_pointer_clear();
        const bool cleared = !GLW::Focus::ringShown();
        focus_key(SDL_SCANCODE_DOWN);
        const int s1 = eden_menu_selected_index();
        CGRect row;
        const bool on1 = m->rowRect(s1, &row) && focus_at(row);
        focus_key(SDL_SCANCODE_UP);
        const int s2 = eden_menu_selected_index();
        std::snprintf(detail, sizeof(detail), "cleared %d; Down %d -> %d (focused %d), Up -> %d, loading %d", cleared ? 1 : 0,
                      sel0, s1, on1 ? 1 : 0, s2, m->loading);
        check(cleared && s1 == sel0 + 1 && on1 && s2 == sel0 && m->loading == 0,
              "a click hides the ring; Down / Up move the selected world", detail);
        // From the top of the list, so the last world is a scroll away.
        const int total = eden_menu_world_count();
        push_wheel((float)total);
        tick(3);
        const int f0 = m->firstVisibleRow();
        if (m->rowRect(f0, &row)) ui_tap_rect(row);
        tick(2);
        focus_pointer_clear();
        for (int i = 0; i < total + 2 && eden_menu_selected_index() < total - 1; ++i) focus_key(SDL_SCANCODE_DOWN);
        const int s3 = eden_menu_selected_index();
        const bool on3 = m->rowRect(s3, &row) && focus_at(row);
        std::snprintf(detail, sizeof(detail), "selected %d of %d, first %d -> %d, focused %d, loading %d", s3, total, f0,
                      m->firstVisibleRow(), on3 ? 1 : 0, m->loading);
        check(s3 == total - 1 && m->firstVisibleRow() > f0 && on3 && m->loading == 0,
              "Down at the list's edge scrolls it, to the last world", detail);
        focus_key(SDL_SCANCODE_RIGHT);
        check(eden_menu_selected_index() == total - 1 && GLW::Focus::focusedRect(&row) &&
              row.origin.x > m->controlRect("list").origin.x + m->controlRect("list").size.width,
              "Right from the list moves to the selected world's pane", "");
    }

    // A two-button confirm has no Return default: Return alone must not delete.
    {
        const int total = eden_menu_world_count();
        ui_tap_rect(m->controlRect("delete"));
        tick(4);
        const bool up = GLDialog::active();
        focus_key(SDL_SCANCODE_RETURN);
        const bool still = GLDialog::active() && eden_menu_world_count() == total;
        CGRect b0, b1;
        GLDialog::buttonRect(0, &b0);
        GLDialog::buttonRect(1, &b1);
        const bool cancelLeft = b1.origin.x < b0.origin.x;   // drawn order only: button 1 is still Cancel
        focus_key(SDL_SCANCODE_TAB);
        const bool onCancel = focus_at(b1);
        focus_key(SDL_SCANCODE_TAB);
        const bool onDelete = focus_at(b0);
        focus_key(SDL_SCANCODE_TAB);   // wraps to Cancel
        focus_key(SDL_SCANCODE_RETURN);
        std::snprintf(detail, sizeof(detail), "up %d, after Return %d, Tab on Delete %d, Tab on Cancel %d, closed %d, count %d (was %d)",
                      up ? 1 : 0, still ? 1 : 0, onDelete ? 1 : 0, onCancel ? 1 : 0, GLDialog::active() ? 0 : 1,
                      eden_menu_world_count(), total);
        check(up && still && cancelLeft && onDelete && onCancel && !GLDialog::active() && eden_menu_world_count() == total,
              "a dialog takes the focus; Return needs a focused button (Cancel keeps the world)", detail);
        if (GLDialog::active()) { GLDialog::dismiss(); tick(2); }
    }

    // Every stop is reachable by Tab on the screens with no scrolling page of controls.
    check(focus_cycle(detail, sizeof(detail)), "Tab cycle: My Worlds", detail);
    ui_menu_to(true);
    check(focus_cycle(detail, sizeof(detail)), "Tab cycle: home", detail);
    focus_pointer_clear();
    focus_key(SDL_SCANCODE_RETURN);
    check(!m->showhome, "Return on home opens My Worlds (its default)", "");
    ui_menu_to(false);

    // New World: Tab leaves the name field (the key reaches Focus through the text seam) and comes back.
    {
        NewWorldMenu* nw = m->newworld;
        ui_tap_rect(m->controlRect("new"));
        tick(4);
        const bool inField = nw->focused("name");
        focus_key(SDL_SCANCODE_TAB);
        const bool left = !nw->focused("name") && GLW::Focus::ringShown() && eden_text_input_active() == 0;
        focus_key(SDL_SCANCODE_TAB, true);
        const bool back = nw->focused("name") && eden_text_input_active() == 1;
        std::snprintf(detail, sizeof(detail), "in field %d, Tab left it %d, Shift-Tab back in %d", inField ? 1 : 0,
                      left ? 1 : 0, back ? 1 : 0);
        check(inField && left && back, "New World: Tab leaves the name field, Shift-Tab returns to it", detail);
        const int n0 = eden_menu_world_count();
        ui_tap_rect(nw->controlRect("back"));
        tick(4);
        check(!m->shownewworld && eden_menu_world_count() == n0, "New World closes with nothing created", "");
    }

    // Settings: Space (a toggle, a segment) or Right (a slider) changes the focused row's value.
    {
        ui_menu_to(true);
        ui_tap_rect(m->controlRect("home.settings"));
        tick(4);
        const int ns = eden_settings_count();
        std::vector<float> v0(ns);
        for (int i = 0; i < ns; ++i) v0[i] = eden_settings_get(i);
        int changed = -1, presses = 0;
        focus_key(SDL_SCANCODE_TAB);                       // Back
        focus_key(SDL_SCANCODE_TAB);                       // the rail (one stop)
        for (; presses < 6 && changed < 0; ++presses) {
            focus_key(SDL_SCANCODE_TAB);                   // a row's control
            focus_key(SDL_SCANCODE_SPACE);
            focus_key(SDL_SCANCODE_RIGHT);
            for (int i = 0; i < ns && changed < 0; ++i) if (eden_settings_get(i) != v0[i]) changed = i;
        }
        std::snprintf(detail, sizeof(detail), "changed %s after %d control(s)", changed >= 0 ? eden_settings_key(changed) : "nothing", presses);
        check(m->showsettings && changed >= 0, "Settings: Space / Right change the focused control", detail);
        for (int i = 0; i < ns; ++i) if (eden_settings_get(i) != v0[i]) eden_settings_set(i, v0[i]);
        eden_settings_menu_close();
        tick(3);
        ui_menu_to(false);
    }
    focus_pointer_clear();
    eden_native_debug_set_pointer(0, 0, -1);
    return 0;
}

// MP.6: the Multiplayer screens (UI plan §9's tap paths), from the home screen and back to it.
// A real servers.txt in this run's --docs first (add, save, probe, join -> profile -> error, delete),
// then the --mp-mock fixture (one row per status, the secure prompt, the keyboard rule).
std::string mp_read_servers_txt() {
    const std::string p = std::string(eden_platform_documents_root()) + "/servers.txt";
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return std::string();
    std::string s;
    char b[1024];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
    std::fclose(f);
    return s;
}

int mp_ui_checks(Menu* m) {
    char detail[300];
    ServerListMenu* sl = m->servers;
    ServerFormMenu* fm = sl->form();
    std::remove((std::string(eden_platform_documents_root()) + "/servers.txt").c_str());
    eden_mp_profile_set("", 0);
    ui_tap_rect(m->controlRect("home.multiplayer"));
    tick(3);
    check(m->showservers && eden_mp_servers_count() == 0, "a fresh list is empty", "");
    check(sl->controlRect("emptyadd").size.width > 0, "the empty list offers + Add server", "");

    // Add: typed, validated live, saved.
    ui_tap_rect(sl->controlRect("add"));
    tick(3);
    check(fm->isOpen() && fm->mode() == ServerFormMenu::MODE_ADD, "Add opens the server form", "");
    if (GLW::touchFloor() > 0.0f) {
        check(!fm->field("address")->focused(), "Add leaves the Address field unfocused on touch", "");
        ui_focus_field(fm->controlRect("address"));
    } else {
        check(fm->field("address")->focused(), "Add focuses the Address field under a pointer", "");
    }
    check(fm->field("address")->focused(), "the Address field has focus before typing", "");
    push_text("bad host");
    tick(3);
    std::snprintf(detail, sizeof detail, "hint '%s' save %d", fm->hint("address"), fm->saveEnabled());
    check(!fm->saveEnabled() && !std::strcmp(fm->hint("address"), "No spaces in an address"),
          "an address with a space disables Save and says why", detail);
    fm->field("address")->setText("");
    push_text("127.0.0.1:1");
    tick(3);
    check(fm->saveEnabled(), "a valid host:port enables Save", fm->hint("address"));
    ui_tap_rect(fm->controlRect("save"));
    tick(3);
    const std::string txt = mp_read_servers_txt();
    check(!fm->isOpen() && eden_mp_servers_count() == 1 && txt.find("\t127.0.0.1\t1\t") != std::string::npos &&
          txt.compare(0, 15, "emod-servers 1\n") == 0, "Save writes servers.txt and lists the row", txt.c_str());
    tick_until([] { EdenMpServerRow r; return eden_mp_servers_get(0, &r) && r.status == EDEN_MP_ST_NOT_RUNNING; }, 400,
               "the probe of a closed port");
    EdenMpServerRow r0;
    eden_mp_servers_get(0, &r0);
    std::snprintf(detail, sizeof detail, "status %d", r0.status);
    check(r0.status == EDEN_MP_ST_NOT_RUNNING, "the new row is probed (a closed port reads Not running)", detail);

    // Join with no name: the Profile form first; Save continues the join, which fails into the dialog.
    CGRect rr;
    sl->rowRect(0, &rr);
    check(sl->tab() == ServerListMenu::TAB_CUSTOM && !sl->tabsShown(), "no matchmaker: only the saved servers, no tabs", "");
    ui_tap_rect(rr);   // the selected row: a tap joins
    tick(3);
    check(fm->isOpen() && fm->mode() == ServerFormMenu::MODE_PROFILE, "the first Join with no name opens Profile", "");
    ui_focus_field(fm->controlRect("name"));
    fm->field("name")->setText("");
    push_text("a:b");
    tick(3);
    check(!fm->saveEnabled() && !std::strcmp(fm->hint("name"), "No : [ or ]"), "Profile refuses a name with ':'", fm->hint("name"));
    fm->field("name")->setText("");
    push_text("Sam");
    tick(3);
    ui_tap_rect(fm->controlRect("character.1"));
    tick(2);
    ui_tap_rect(fm->controlRect("save"));
    tick(3);
    char nm[32];
    eden_mp_profile_name(nm, sizeof nm);
    check(!std::strcmp(nm, "Sam") && eden_mp_profile_character() == 1, "Profile saves the name and character", nm);
    check(sl->connecting() || GLDialog::active(), "Profile's Save continues the join", "");
    tick_until([] { return GLDialog::active(); }, 600, "the join's error dialog");
    CGRect b2;
    check(GLDialog::active() && GLDialog::buttonRect(2, &b2), "a refused join shows Retry / Edit server / Back", "");
    if (GLDialog::active()) { GLDialog::buttonRect(2, &b2); ui_tap_rect(b2); tick(3); }
    check(!GLDialog::active() && !sl->connecting() && m->showservers, "Back leaves the dialog on the list", "");

    // Connecting -> Cancel (a server that accepts and never answers).
    {
        eden_net::Sock ls;
        int port = 0;
        eden_net::tcpListen(0, ls, &port);
        char host[64];
        std::snprintf(host, sizeof host, "127.0.0.1");
        const int i = eden_mp_servers_add("Silent", host, port, "");
        eden_mp_servers_save();
        sl->select(i);
        tick(2);
        ui_tap_rect(sl->controlRect("join"));
        tick(5);
        std::snprintf(detail, sizeof detail, "sel %d sel-count %d dialog %d form %d tab %d", sl->selected(), eden_mp_servers_count(), GLDialog::active(), fm->isOpen(), sl->tab());
        check(sl->connecting(), "Join opens the Connecting window", detail);
        ui_tap_rect(sl->controlRect("cancel"));
        tick(3);
        EdenMpJoinState js;
        eden_mp_join_state(&js);
        check(!sl->connecting() && js.stage == EDEN_MP_JOIN_IDLE && !MpWorld::link(), "Cancel closes the join", "");
        // MPR.7: the list opens on the server last joined, so coming back from a session is one tap.
        sl->close();
        m->showservers = false;
        m->openServers();
        tick(2);
        std::snprintf(detail, sizeof detail, "selected %d, want %d", sl->selected(), i);
        check(sl->selected() == i, "MPR.7: the list opens on the server last joined", detail);
        eden_net::closeSock(ls);
        eden_mp_servers_remove(i);
        eden_mp_servers_save();
    }

    // Edit -> Delete -> Remove.
    sl->select(0);
    ui_tap_rect(sl->controlRect("info"));
    tick(3);
    check(fm->isOpen() && fm->mode() == ServerFormMenu::MODE_EDIT, "the row's -> button opens the form on the row", "");
    ui_tap_rect(fm->controlRect("delete"));
    tick(3);
    CGRect b0;
    if (GLDialog::buttonRect(0, &b0)) { ui_tap_rect(b0); tick(3); }
    check(!fm->isOpen() && eden_mp_servers_count() == 0 && mp_read_servers_txt() == "emod-servers 1\n",
          "Delete -> Remove empties the list and the file", "");
    push_tap_key(SDL_SCANCODE_ESCAPE);
    tick(3);
    check(!m->showservers && m->showhome, "Escape on the server list returns home", "");

    // The fixture: one row per status (list plan §4-§5), the secure prompt, the keyboard rule.
    eden_mp_servers_mock(1);
    ui_tap_rect(m->controlRect("home.multiplayer"));
    tick(3);
    tick_until([] { return eden_mp_servers_poll() == 0; }, 300, "the mock probes");
    tick(2);
    static const int kWant[7] = {EDEN_MP_ST_ONLINE, EDEN_MP_ST_ONLINE, EDEN_MP_ST_BASIC, EDEN_MP_ST_FULL,
                                 EDEN_MP_ST_NOT_RUNNING, EDEN_MP_ST_NO_ANSWER, EDEN_MP_ST_UNKNOWN_HOST};
    int okRows = 0;
    for (int i = 0; i < 7; ++i) { EdenMpServerRow r; okRows += eden_mp_servers_get(i, &r) && r.status == kWant[i]; }
    check(eden_mp_servers_count() == 7 && okRows == 7, "the mock list shows every status", "");
    EdenMpServerRow c0;
    eden_mp_servers_get(0, &c0);
    check(!std::strcmp(c0.motd, "Welcome! No griefing. /help for commands") && c0.players == 12 && c0.locked == 1,
          "an INFO reply fills the row", c0.motd);
    // MP.8 / UI.27: the matchmaker tabs (the fixture has two addresses and four canned listings).
    {
        char clean[200], err[200];
        check(eden_mp_matchmakers_validate("a.example, b.example:99 ,", clean, sizeof clean, err, sizeof err) &&
              !std::strcmp(clean, "a.example:27020, b.example:99"), "the Matchmakers setting is cleaned (default port 27020)", clean);
        check(!eden_mp_matchmakers_validate("good.example, bad host", clean, sizeof clean, err, sizeof err) &&
              std::strstr(err, "bad host"), "an invalid Matchmakers entry rejects the save and names it", err);
        check(!eden_mp_matchmakers_validate("1,2,3,4,5,6,7,8,9", clean, sizeof clean, err, sizeof err), "more than 8 matchmakers is refused", err);
        check(sl->tabsShown() && sl->tab() == ServerListMenu::TAB_CUSTOM, "saved servers: the list opens on Custom, with tabs", "");
        ui_tap_rect(sl->controlRect("tab0"));
        tick(3);
        std::snprintf(detail, sizeof detail, "tab %d rows %d of %d", sl->tab(), sl->rowCount(), eden_mp_matchmaker_rows());
        check(sl->tab() == ServerListMenu::TAB_SUGGESTED && sl->rowCount() == 3 && eden_mp_matchmaker_rows() == 4,
              "Suggested lists the servers with players", detail);
        ui_tap_rect(sl->controlRect("tab1"));
        tick(3);
        check(sl->tab() == ServerListMenu::TAB_ALL && sl->rowCount() == 4, "Show all lists every server", "");
        EdenMpServerRow mr;
        eden_mp_matchmaker_get(0, &mr);
        check(!std::strcmp(mr.label, "Sky Kingdom") && mr.players == 9, "listings sort by players, then name", mr.label);
        sl->select(1);
        tick(2);
        ui_tap_rect(sl->controlRect("info"));
        tick(3);
        check(fm->isOpen() && fm->mode() == ServerFormMenu::MODE_PUBLIC && fm->field("label")->text() == "Moonlit Builders",
              "a listed server's -> button opens it filled in", "");
        ui_tap_rect(fm->controlRect("save"));
        tick(3);
        EdenMpServerRow last;
        const int n = eden_mp_servers_count();
        eden_mp_servers_get(n - 1, &last);
        std::snprintf(detail, sizeof detail, "tab %d count %d last '%s' locked %d", sl->tab(), n, last.label, last.locked);
        check(sl->tab() == ServerListMenu::TAB_CUSTOM && n == 8 && !std::strcmp(last.label, "Moonlit Builders") &&
              last.locked == 1 && sl->selected() == n - 1, "Save adds the listing to Custom and selects it", detail);
        // MPR.7: a listed server you saved joins with your saved password, from any tab.
        eden_mp_servers_update(n - 1, last.label, last.host, last.port, "pw");
        sl->showTab(ServerListMenu::TAB_ALL);
        sl->select(1);
        tick(2);
        ui_tap_rect(sl->controlRect("join"));
        tick(2);
        std::snprintf(detail, sizeof detail, "connecting %d, asked %d", sl->connecting(), GLDialog::active());
        check(sl->connecting() && !GLDialog::active(), "MPR.7: a listed server that is saved uses the saved password", detail);
        sl->back();
        GLDialog::dismiss();
        sl->showTab(ServerListMenu::TAB_CUSTOM);
        eden_mp_servers_remove(n - 1);   // back to the fixture's seven for the checks below
        sl->select(0);
        tick(2);
    }
    sl->select(6);
    tick(2);
    ui_tap_rect(sl->controlRect("join"));
    tick(3);
    check(!sl->connecting() && !GLDialog::active(), "Join is off for an Unknown host row", "");
    sl->select(1);
    sl->debugPassword(false);
    tick(2);
    GLDialog::getDialog();
    push_text("secret");
    tick(3);
    const GLW::TextField* pf = GLDialog::promptField();
    std::snprintf(detail, sizeof detail, "text '%s' shown '%s'", pf ? pf->text().c_str() : "-", pf ? pf->shownText().c_str() : "-");
    check(pf && pf->secure() && pf->text() == "secret" && pf->shownText().find("secret") == std::string::npos,
          "the password prompt's raster never holds the password", detail);
    // MPR.7: nothing typed is not a wrong password.
    GLDialog::dismiss();
    sl->debugPassword(false);
    tick(2);
    CGRect jb;
    if (GLDialog::buttonRect(0, &jb)) ui_tap_rect(jb);
    tick(3);
    check(GLDialog::active() && !std::strcmp(GLDialog::bodyText(), "Type a password first."), "MPR.7: an empty password is asked for again, not called wrong", GLDialog::bodyText());
    GLDialog::dismiss();
    tick(2);
    // The keyboard never covers the focused field (the standing rule): the form with a faked keyboard.
    ui_tap_rect(sl->controlRect("add"));
    tick(3);
    const float kb = SCREEN_HEIGHT * 0.55f;
    eden_native_debug_set_keyboard_top(kb);
    fm->field("password")->focus();
    tick(3);
    const CGRect pr = fm->controlRect("password");
    std::snprintf(detail, sizeof detail, "field y %.0f..%.0f keyboard top %.0f", pr.origin.y, pr.origin.y + pr.size.height, kb);
    check(pr.size.height > 0 && pr.origin.y >= kb && fm->controlRect("save").origin.y > kb,
          "a keyboard over the form: the focused field and Save stay above it", detail);
    eden_native_debug_set_keyboard_top(-2.0f);
    fm->blurFields();
    {   // UX.9: the form is untouched since it opened (Add), so Back is instant; with an edit it asks.
        const bool clean = !fm->dirty();
        ui_tap_rect(fm->controlRect("back"));
        tick(3);
        check(clean && !fm->isOpen() && !GLDialog::active(), "UX.9: Back on a clean server form closes at once", "");
        ui_tap_rect(sl->controlRect("add"));
        tick(3);
        fm->field("address")->setText("example.org");
        tick(2);
        CGRect b;
        const int nBefore = eden_mp_servers_count();
        ui_tap_rect(fm->controlRect("back"));
        tick(3);
        check(fm->dirty() && fm->isOpen() && GLDialog::active(), "UX.9: Back on an edited server form asks 'Discard changes?'", "");
        push_tap_key(SDL_SCANCODE_ESCAPE);   // Escape in the dialog = Keep editing
        tick(3);
        check(fm->isOpen() && !GLDialog::active() && !std::strcmp(fm->field("address")->text().c_str(), "example.org"),
              "UX.9: Escape in the dialog keeps the form and its text", "");
        fm->blurFields();
        push_tap_key(SDL_SCANCODE_ESCAPE);   // the form's own Escape asks again
        tick(3);
        const bool ask = GLDialog::active() && GLDialog::buttonRect(0, &b);
        if (ask) ui_tap_rect(b);
        tick(3);
        std::snprintf(detail, sizeof detail, "ask %d open %d servers %d", ask, fm->isOpen(), eden_mp_servers_count());
        check(ask && !fm->isOpen() && eden_mp_servers_count() == nBefore, "UX.9: Discard closes the form and adds nothing", detail);
        ui_tap_rect(sl->controlRect("add"));
        tick(3);
    }
    ui_tap_rect(fm->controlRect("back"));
    tick(3);
    push_tap_key(SDL_SCANCODE_ESCAPE);
    tick(3);
    eden_mp_servers_mock(0);
    eden_mp_profile_set("", 0);
    check(!m->showservers && m->showhome, "back home after the multiplayer checks", "");
    return 0;
}


// K.3-5/6: the mod manager, driven by taps at the rects it reports, asserting on the model and on Packs/
// (mods.json, folders). Runs on whatever --docs the harness has: it writes its own packs under Packs/.
int mods_ui_checks(Menu* m) {
    char detail[240];
    const std::string docs = World::getWorld->fm->documents;
    const std::string packs = docs + "/Packs";
    eden_fs_make_dirs(packs);
    auto put = [](const std::string& path, const std::string& text) {
        FILE* f = std::fopen(path.c_str(), "wb");
        if (f) { std::fwrite(text.data(), 1, text.size(), f); std::fclose(f); }
    };
    for (const char* id : { "ma", "mb", "mc" }) {
        eden_fs_make_dirs(packs + "/" + id);
        put(packs + "/" + id + "/pack.json", std::string("{\"format\": 1, \"id\": \"") + id + "\", \"name\": \"Mod " + id +
            "\", \"version\": \"1.0\", \"blocks\": []}\n");
    }
    eden_fs_make_dirs(packs + "/ms");   // K.7-2b: a pack with a settings page
    eden_fs_remove(packs + "/.settings/ms.json");
    put(packs + "/ms/pack.json", "{\"format\": 1, \"id\": \"ms\", \"name\": \"Mod ms\", \"version\": \"1.0\", \"blocks\": [], \"settings\": ["
        "{\"type\": \"heading\", \"label\": \"Growth\"},"
        "{\"id\": \"speed\", \"type\": \"slider\", \"label\": \"Grow speed\", \"hint\": \"Higher is faster.\", \"min\": 0.5, \"max\": 4, \"step\": 0.5, \"default\": 1},"
        "{\"id\": \"glow\", \"type\": \"toggle\", \"label\": \"Glow at night\", \"default\": true},"
        "{\"id\": \"mode\", \"type\": \"choice\", \"label\": \"Mode\", \"options\": [\"Simple\", \"Full\"], \"default\": \"Simple\"},"
        "{\"id\": \"sign\", \"type\": \"text\", \"label\": \"Greeting\", \"max\": 32, \"default\": \"Hello\"},"
        "{\"id\": \"size\", \"type\": \"choice\", \"label\": \"Size\", \"options\": [\"Tiny\", \"Small\", \"Medium\", \"Large\", \"Huge\"], \"default\": \"Tiny\"},"
        "{\"id\": \"top\", \"type\": \"slider\", \"label\": \"Reach\", \"min\": 0, \"max\": 0.7, \"step\": 0.1, \"default\": 0}]}\n");
    eden_fs_make_dirs(packs + "/bad");
    put(packs + "/bad/pack.json", "{ not json");
    eden_fs_remove(packs + "/mods.json");

    ModsMenu* mm = m->mods;
    if (!m->showhome) { m->showHome(true); tick(3); }
    ui_tap_rect(m->controlRect("home.mods"));
    tick(3);
    { const CGRect mr = m->controlRect("home.mods"); std::snprintf(detail, sizeof detail, "rect %.0f,%.0f %.0fx%.0f home=%d loading=%d servers=%d settings=%d", mr.origin.x, mr.origin.y, mr.size.width, mr.size.height, m->showhome, m->loading, m->showservers, m->showsettings); }
    check(m->showmods && mm->isOpen(), "the home screen's Mods button opens the manager", detail);
    auto indexOf = [&](const char* key) {
        for (int i = 0; i < mm->entryCount(); i++) if (!std::strcmp(mm->entryId(i), key)) return i;
        return -1;
    };
    auto tapRow = [&](int i) {
        mm->showRow(i);
        tick(1);
        CGRect r;
        if (mm->rowRect(i, &r)) { ui_tap_rect(r); tick(2); return true; }
        return false;
    };
    const int ia = indexOf("ma"), ib = indexOf("mb"), ic = indexOf("mc"), ix = indexOf("bad");
    std::snprintf(detail, sizeof detail, "ma %d mb %d mc %d bad %d count %d", ia, ib, ic, ix, mm->entryCount());
    check(ia >= 0 && ib == ia + 1 && ic == ib + 1 && ix >= 0 && !std::strcmp(mm->entryState(ia), "On") &&
          !std::strcmp(mm->entryState(ix), "Refused"), "one row per pack folder, in load order; a broken pack is Refused", detail);

    // Select + toggle.
    tapRow(ib);
    check(mm->selectedIndex() == ib && mm->canToggle() && mm->canMove(-1) && mm->canMove(+1) && mm->canRemove(),
          "tapping a row selects it and enables its actions", "");
    tapRow(ix);
    check(!mm->canToggle() && !mm->canMove(-1) && mm->canRemove(), "a refused pack can only be removed", "");
    tapRow(ib);
    ui_tap_rect(mm->controlRect("toggle"));
    tick(2);
    check(!std::strcmp(mm->entryState(indexOf("mb")), "Off") && mm->selectedIndex() == indexOf("mb"), "Turn off switches the pack off and keeps it selected", mm->statusText());
    std::vector<unsigned char> list;
    check(read_file(packs + "/mods.json", &list) && std::string(list.begin(), list.end()).find("\"enabled\": false") != std::string::npos,
          "mods.json records it", "");
    ui_tap_rect(mm->controlRect("toggle"));
    tick(2);
    check(!std::strcmp(mm->entryState(indexOf("mb")), "On"), "Turn on switches it back", "");

    // Move.
    ui_tap_rect(mm->controlRect("up"));
    tick(2);
    std::snprintf(detail, sizeof detail, "ma %d mb %d", indexOf("ma"), indexOf("mb"));
    check(indexOf("mb") + 1 == indexOf("ma") && mm->selectedIndex() == indexOf("mb"), "Up moves the pack earlier and follows it", detail);
    ui_tap_rect(mm->controlRect("down"));
    tick(2);
    check(indexOf("ma") + 1 == indexOf("mb"), "Down moves it back", "");

    // K.7-2b: the settings page (V15). Row 0 heading, 1 slider, 2 toggle, 3 choice, 4 text, 5 a long choice.
    {
        const std::string sfile = packs + "/.settings/ms.json";
        auto fileText = [&]() { std::vector<unsigned char> b; return read_file(sfile, &b) ? std::string(b.begin(), b.end()) : std::string("(none)"); };
        auto rowTap = [&](int i, float fx) {   // tap at fraction fx across row i's control, mid-height
            mm->pageShowRow(i);
            tick(1);
            CGRect r;
            if (!mm->pageRowRect(i, &r)) return false;
            ui_tap_rect(CGRectMake(r.origin.x + r.size.width * fx, r.origin.y + r.size.height * 0.5f, 0, 0));
            tick(2);
            return true;
        };
        tapRow(indexOf("ma"));
        const bool noneForMa = !mm->canSettings();
        tapRow(indexOf("ms"));
        check(noneForMa && mm->canSettings() && mm->controlRect("settings").size.width > 0, "Settings is on only for a pack that declares settings", "");
        ui_tap_rect(mm->controlRect("settings"));
        tick(3);
        std::snprintf(detail, sizeof detail, "open %d rows %d title '%s'", mm->pageOpen(), mm->pageRowCount(), mm->pageTitle());
        check(mm->pageOpen() && mm->pageRowCount() == 7 && std::strstr(mm->pageTitle(), "Mod ms") != NULL, "Settings opens the pack's page: one row per declared setting", detail);
        check(fileText() == "(none)", "nothing is written until a value changes", fileText().c_str());
        rowTap(2, 0.5f);
        check(fileText().find("\"glow\":false") != std::string::npos, "flipping the toggle writes Packs/.settings/<id>.json", fileText().c_str());
        rowTap(1, 1.0f);
        check(fileText().find("\"speed\":4") != std::string::npos, "dragging the slider to its end writes the snapped value", fileText().c_str());
        rowTap(6, 1.0f);   // EFF.27: 0..0.7 by 0.1, whose seventh step is a hair above 0.7
        check(fileText().find("\"top\":0.69999999999999996}") != std::string::npos && !*mm->statusText(), "a slider's top value is saved, not refused", (fileText() + " / " + mm->statusText()).c_str());
        auto optTap = [&](int i, int opt) {
            mm->pageShowRow(i);
            tick(1);
            CGRect r;
            if (mm->pageOptionRect(i, opt, &r)) { ui_tap_rect(r); tick(2); }
        };
        optTap(3, 1);
        const bool full = fileText().find("\"mode\":\"Full\"") != std::string::npos;
        optTap(3, 0);
        check(full && fileText().find("\"mode\":\"Simple\"") != std::string::npos, "a short choice is segments: a tap picks Full, then Simple", fileText().c_str());
        rowTap(5, 0.5f);   // five options: an arrow row that opens a page of radio rows
        const int radios = mm->pageRowCount();
        std::snprintf(detail, sizeof detail, "rows %d title '%s'", radios, mm->pageTitle());
        check(radios == 5 && std::strstr(mm->pageTitle(), "> Size") != NULL, "a long choice opens its own page", detail);
        rowTap(3, 0.5f);
        const bool large = fileText().find("\"size\":\"Large\"") != std::string::npos;
        ui_tap_rect(mm->controlRect("back"));
        tick(3);
        check(large && mm->pageOpen() && mm->pageRowCount() == 7, "a radio row saves the option; Back returns to the settings rows", fileText().c_str());
        if (GLDialog::textEntryAvailable()) {
            rowTap(4, 0.5f);
            tick(2);
            const bool asked = GLDialog::active();
            push_text("!");
            tick(3);
            CGRect sb;
            if (GLDialog::buttonRect(0, &sb)) ui_tap_rect(sb);
            tick(3);
            check(asked && !GLDialog::active() && fileText().find("\"sign\":\"Hello!\"") != std::string::npos, "a text row edits through the prompt and saves", fileText().c_str());
        }
        ui_tap_rect(mm->controlRect("back"));
        tick(3);
        check(!mm->pageOpen() && m->showmods, "Back on the page returns to the list (the screen stays open)", "");
        {   // the file holds what was set; a hand-broken value reads as the default
            std::vector<std::string> sl;
            const std::vector<ContentPack::ModPack> sp = ContentPack::scanPacks(docs, &sl);
            const ContentPack::ModPack* ms = NULL;
            for (const ContentPack::ModPack& q : sp) if (q.id == "ms") ms = &q;
            std::vector<ContentPack::SettingValue> v = ms ? ContentPack::settingValues(docs, *ms) : std::vector<ContentPack::SettingValue>();
            std::snprintf(detail, sizeof detail, "n %zu speed %g glow %d mode '%s'", v.size(), v.size() > 1 ? v[1].n : -1.0, v.size() > 2 ? (int)v[2].b : -1, v.size() > 3 ? v[3].s.c_str() : "-");
            check(v.size() == 7 && v[1].n == 4.0 && !v[2].b && v[3].s == "Simple" && v[5].s == "Large", "the values read back", detail);
            put(sfile, "{\"format\": 1, \"values\": {\"speed\": 99, \"glow\": \"yes\", \"mode\": \"Gigantic\", \"sign\": 5, \"gone\": 1}}\n");
            v = ms ? ContentPack::settingValues(docs, *ms) : std::vector<ContentPack::SettingValue>();
            check(v.size() == 7 && v[1].n == 1.0 && v[2].b && v[3].s == "Simple" && v[4].s == "Hello", "a hand-broken value reads as the default", "");
            put(sfile, "{\"format\": 1, \"values\": {\"speed\": 3, \"glow\": false}}\n");
        }
        // Reinstalling the pack's zip keeps its values (they live outside the pack folder).
        const std::string zms = docs + "/ui-ms.zip";
        put(zms, g_mods::ui_pack_zip("ms", "2.0"));
        mm->installFile(zms.c_str());
        tick(3);
        eden_fs_remove(zms);
        check(!std::strcmp(mm->installedVersion("ms"), "2.0") && fileText().find("\"speed\": 3") != std::string::npos,
              "reinstalling the pack's zip keeps its settings file", fileText().c_str());
    }

    // Remove: Cancel keeps it, Remove deletes the folder.
    tapRow(indexOf("mc"));
    ui_tap_rect(mm->controlRect("remove"));
    tick(3);
    CGRect br;
    check(GLDialog::active(), "Remove asks first", "");
    if (GLDialog::buttonRect(1, &br)) ui_tap_rect(br);
    tick(3);
    check(!GLDialog::active() && indexOf("mc") >= 0, "Cancel keeps the pack", "");
    ui_tap_rect(mm->controlRect("remove"));
    tick(3);
    if (GLDialog::buttonRect(0, &br)) ui_tap_rect(br);
    tick(3);
    std::vector<unsigned char> gone;
    check(indexOf("mc") < 0 && !read_file(packs + "/mc/pack.json", &gone), "Remove deletes the folder and the row", mm->statusText());

    // Install from file (the dialog's outcome, fed in) -> a new row, selected.
    const std::string zp = docs + "/ui-mod.zip";
    {
        const std::string z = g_mods::ui_pack_zip("mz", "2.0");
        put(zp, z);
    }
    mm->installFile(zp.c_str());
    tick(2);
    check(indexOf("mz") >= 0 && mm->selectedIndex() == indexOf("mz") && std::strstr(mm->statusText(), "Installed"), "Install from file adds the pack", mm->statusText());
    mm->installFile((docs + "/no-such.zip").c_str());
    tick(2);
    check(mm->entryCount() > 0 && indexOf("mz") >= 0 && !std::strstr(mm->statusText(), "Installed"), "a bad zip is reported and installs nothing", mm->statusText());
    // K.8-3: an older zip than the installed pack is not installed until the player confirms.
    put(zp, g_mods::ui_pack_zip("mz", "1.0"));
    mm->installFile(zp.c_str());
    tick(3);
    const bool asked = GLDialog::active();
    check(asked && !std::strcmp(mm->installedVersion("mz"), "2.0"), "an older version asks before replacing the installed one (nothing changed yet)", mm->statusText());
    if (GLDialog::buttonRect(1, &br)) ui_tap_rect(br);
    tick(3);
    check(!GLDialog::active() && !std::strcmp(mm->installedVersion("mz"), "2.0"), "Keep the installed one: still 2.0", mm->statusText());
    mm->installFile(zp.c_str());
    tick(3);
    if (GLDialog::buttonRect(0, &br)) ui_tap_rect(br);
    tick(3);
    check(!GLDialog::active() && !std::strcmp(mm->installedVersion("mz"), "1.0") && std::strstr(mm->statusText(), "Updated"), "Install older version: now 1.0", mm->statusText());
    put(zp, g_mods::ui_pack_zip("mz", "2.0"));
    mm->installFile(zp.c_str());   // back to 2.0 for what follows
    tick(2);
    eden_fs_remove(zp);

    // Get Mods: hidden without the catalogue setting, the tab appears when it is set.
    const int si = settings_index("mods_catalogue_url");
    check(si >= 0 && !std::strcmp(eden_settings_text(si), "https://hagg3.github.io/emod-packs/index.json") && mm->tabsShown(),
          "the Get Mods catalogue defaults to the emod-packs site (K.3-8)", "");
    eden_settings_set_text(si, "");
    tick(3);
    check(!mm->tabsShown(), "no Get Mods tab while mods_catalogue_url is empty", "");
    eden_settings_set_text(si, "http://127.0.0.1:1/catalogue.json");
    tick(3);
    check(mm->tabsShown(), "the Get Mods tab appears when it is set", "");
    ui_tap_rect(mm->tabRect(ModsMenu::TAB_GET));
    tick(3);
    check(mm->tab() == ModsMenu::TAB_GET, "tapping the tab switches to it", "");
    // The unreachable catalogue fails; then feed bytes as the server would have sent them.
    tick_until([mm] { return !mm->busy(); }, 3000, "the catalogue request");
    const char* cat = "{\"format\": 1, \"packs\": [{\"id\": \"mz\", \"name\": \"Zip mz\", \"version\": \"3.0\", \"url\": \"http://127.0.0.1:1/mz.zip\", "
                      "\"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\", \"size\": 2048, \"author\": \"Sam\", \"description\": \"A mod.\"},"
                      "{\"id\": \"new\", \"name\": \"New one\", \"version\": \"1.0\", \"url\": \"http://127.0.0.1:1/n.zip\", "
                      "\"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\"}, {\"id\": \"nourl\"}]}";
    mm->feedCatalogue(cat, std::strlen(cat));
    tick(2);
    check(mm->entryCount() == 2 && !std::strcmp(mm->entryId(0), "mz") && !std::strcmp(mm->installedVersion("mz"), "2.0") &&
          *mm->installedVersion("new") == 0, "the catalogue lists its valid entries; installed ids are known", "");
    tapRow(1);
    ui_tap_rect(mm->controlRect("install"));
    tick(2);
    tick_until([mm] { return !mm->busy(); }, 4000, "the download");
    std::vector<unsigned char> part;
    check(!mm->busy() && !read_file(packs + "/.download.partial", &part) && !*mm->installedVersion("new") && mm->statusText()[0],
          "a failed download leaves no partial and installs nothing", mm->statusText());

    // Back to Installed, then Escape-equivalent Back.
    ui_tap_rect(mm->tabRect(ModsMenu::TAB_INSTALLED));
    tick(2);
    eden_settings_set_text(si, "");
    tick(2);
    check(!mm->tabsShown() && mm->tab() == ModsMenu::TAB_INSTALLED, "clearing the setting hides the tab again", "");
    ui_tap_rect(mm->controlRect("back"));
    tick(3);
    check(!m->showmods && m->showhome, "Back returns to the home screen", "");

    // Settings > Mods opens it too.
    ui_tap_rect(m->controlRect("home.settings"));
    tick(3);
    eden_settings_menu_close();
    tick(2);
    m->openMods();
    tick(2);
    check(m->showmods, "Menu::openMods (Settings > Mods) opens it", "");
    mm->back();
    m->showmods = false;
    tick(2);
    for (const char* id : { "ma", "mb", "mz", "bad" }) eden_fs_remove_tree(packs + "/" + id);
    eden_fs_remove(packs + "/mods.json");
    return 0;
}

// Stage 5.6: the kit main menu, driven only through taps at the rects the screen reports (and one
// wheel event), asserting on the menu's model — the list, the selection, `loading`, the disk.
// Works on whatever list this machine already has: it adds its own worlds and only deletes those.
int run_menu_selftest() {
    char detail[240];
    Menu* m = World::getWorld->menu;
    // No matchmaker but in the multiplayer checks' own canned ones: the list would otherwise ask the real one.
    const int iMm = settings_index("mp_matchmakers");
    if (iMm >= 0) eden_settings_set_text(iMm, "");
    tick(5);
    const int n0 = eden_menu_world_count();

    // I.7: the home screen. Boot lands on it; Multiplayer is drawn but disabled until MP.6; My Worlds
    // opens the list, its Back and Escape both return home; Escape on home stays there.
    {
        const bool booted = m->showhome != false;
        if (!booted) { m->showHome(true); tick(3); }
        check(booted, "boot lands on the home screen", "");
        // MP.6: the tile opens the server list now (its own block below); Back returns home.
        ui_tap_rect(m->controlRect("home.multiplayer"));
        tick(3);
        check(m->showservers && !m->showbrowser && !m->showsettings, "the Multiplayer tile opens the server list", "");
        ui_tap_rect(m->servers->controlRect("back"));
        tick(3);
        check(!m->showservers && m->showhome, "the server list's Back returns home", "");
        if (mp_ui_checks(m) != 0) return 1;
        if (mods_ui_checks(m) != 0) return 1;
        const CGRect gw = m->controlRect("getworlds"), hg = m->controlRect("home.getworlds");
        auto same = [](CGRect a, CGRect b) {
            return a.origin.x == b.origin.x && a.origin.y == b.origin.y && a.size.width == b.size.width &&
                   a.size.height == b.size.height && a.size.width > 0;
        };
        check(same(gw, hg) && same(m->controlRect("settings"), m->controlRect("home.settings")),
              "the old \"getworlds\"/\"settings\" keys resolve to the home's controls", "");
        ui_tap_rect(m->controlRect("home.settings"));
        tick(3);
        check(m->showsettings && m->showhome, "home -> Settings opens settings", "");
        eden_settings_menu_close();
        tick(3);
        check(!m->showsettings && m->showhome, "Settings closes back to the home screen", "");
        ui_tap_rect(m->controlRect("home.myworlds"));
        tick(3);
        check(!m->showhome, "the My Worlds tile opens the world list", "");
        ui_tap_rect(m->controlRect("back"));
        tick(3);
        check(m->showhome, "the list's Back returns home", "");
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(3);
        check(m->showhome && !m->showsettings, "Escape on the home screen does nothing", "");
        ui_menu_to(false);
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(3);
        check(m->showhome, "Escape on the list returns home", "");
        ui_menu_to(false);
        check(!m->showhome, "back on the list for the checks below", "");
    }

    // QA.22: Escape per screen. Each screen is opened the way its button does and Menu::back() must
    // close exactly it (no other flag changes, the list stays the list), then return 0 with none open.
    {
        eden_menu_select(0);
        tick(2);
        // World Properties needs a readable world: its own leg below (props Escape) covers it.
        struct Row { const char* name; bool Menu::*flag; void (*open)(Menu*); bool toHome; };
        std::vector<Row> rows = {
            {"New World", &Menu::shownewworld, [](Menu* x) { x->openNewWorld(); }, false},
            {"Multiplayer", &Menu::showservers, [](Menu* x) { x->openServers(); }, true},   // its list's Back is "home"
            {"Mods", &Menu::showmods, [](Menu* x) { x->openMods(); }, false},
            {"About", &Menu::showabout, [](Menu* x) { x->showabout = true; }, false},   // FX-10
        };
        if (m->browserOffered()) rows.push_back({"Get Worlds", &Menu::showbrowser, [](Menu* x) { x->openBrowser(); }, false});   // FX-10
        // every screen in Menu.cpp's kScreens table, the console (over a world) aside
        auto open_count = [m] {
            int n = 0;
            for (int i = 0; i < Menu::screenCount(); ++i) n += (m->*Menu::screenFlag(i)) && Menu::screenFlag(i) != &Menu::showconsole;
            return n;
        };
        for (const Row& r : rows) {
            r.open(m);
            tick(3);
            const bool opened = m->*r.flag;
            const bool others = open_count() == 1;
            const bool home0 = m->showhome;
            const int took = eden_menu_back();
            tick(2);
            const bool left = open_count() == 0;
            std::snprintf(detail, sizeof(detail), "%s: opened %d only-one %d consumed %d closed %d home %d->%d", r.name,
                          opened, others, took, left, home0, m->showhome);
            check(opened && others && took == 1 && left && !(m->*r.flag) && m->showhome == (r.toHome ? true : home0),
                  "QA.22: Escape closes exactly the open screen", detail);
            // A screen may have closed to home (servers) and the rest need the list: put it back.
            if (m->showhome) ui_menu_to(false);
        }
        m->showsettings = true;
        const int took = eden_menu_back();
        tick(2);
        check(took == 1 && !m->showsettings && !m->showhome, "QA.22: Escape closes Settings and stays on the list", "");
        check(eden_menu_back() == 1 && m->showhome, "QA.22: Escape on the list returns home", "");
        check(eden_menu_back() == 0 && m->showhome, "QA.22: Escape on home is not consumed", "");
        {   // Android's Back: a screen over home closes; only home itself leaves the app
            const int n0 = eden_native_debug_system_back(1);
            m->showsettings = true;
            tick(3);
            push_tap_key(SDL_SCANCODE_AC_BACK);
            tick(3);
            const int n1 = eden_native_debug_system_back(1);
            const bool closed = !m->showsettings;
            ui_menu_to(true);
            push_tap_key(SDL_SCANCODE_AC_BACK);
            tick(3);
            const int n2 = eden_native_debug_system_back(0);
            std::snprintf(detail, sizeof(detail), "closed %d, left the app %d then %d", closed, n1 - n0, n2 - n1);
            check(closed && n1 == n0 && n2 == n1 + 1 && m->showhome, "Back closes a screen, and leaves the app from home", detail);
        }
        ui_menu_to(false);
    }

    // U.5: New opens the New World screen and adds nothing; Back closes it, still nothing.
    ui_tap_rect(m->controlRect("new"));
    tick(3);
    NewWorldMenu* nw = m->newworld;
    std::snprintf(detail, sizeof(detail), "shown %d open %d count %d -> %d", m->shownewworld ? 1 : 0,
                  nw->isOpen() ? 1 : 0, n0, eden_menu_world_count());
    check(m->shownewworld && nw->isOpen() && eden_menu_world_count() == n0, "New opens the New World screen", detail);
    if (GLW::touchFloor() > 0.0f) {
        check(!nw->focused("name") && eden_text_input_active() == 0, "the name field is not focused on touch", "");
        ui_focus_field(nw->controlRect("name"));
    } else {
        check(nw->focused("name") && eden_text_input_active() == 1, "the name field has focus on a desktop", "");
    }
    check(nw->focused("name") && eden_text_input_active() == 1, "the name field has focus before typing", "");
    ui_tap_rect(nw->controlRect("back"));
    tick(3);
    std::snprintf(detail, sizeof(detail), "shown %d count %d (was %d) text input %d", m->shownewworld ? 1 : 0,
                  eden_menu_world_count(), n0, eden_text_input_active());
    check(!m->shownewworld && eden_menu_world_count() == n0 && eden_text_input_active() == 0,
          "Back closes it and creates nothing", detail);

    // A world created through the seam: one more, selected, scrolled into view.
    eden_menu_create_world();
    tick(3);
    int sel = eden_menu_selected_index();
    CGRect rr;
    std::snprintf(detail, sizeof(detail), "count %d -> %d, selected %d, first %d of %d visible",
                  n0, eden_menu_world_count(), sel, m->firstVisibleRow(), m->visibleRows());
    check(eden_menu_world_count() == n0 + 1 && sel == n0 && m->rowRect(sel, &rr),
          "a new world is selected and scrolled into view", detail);
    // Enough worlds that the list must scroll.
    for (int guard = 0; eden_menu_world_count() < m->visibleRows() + 3 && guard < 40; ++guard) {
        eden_menu_create_world();
        tick(3);
    }
    const int total = eden_menu_world_count();
    const int vis = m->visibleRows();
    check(total > vis, "the list is longer than the window (it has to scroll)", "");

    // A tap on a row that is not selected selects it — and does not play it.
    sel = eden_menu_selected_index();
    int pick = m->firstVisibleRow();
    if (pick == sel) pick++;
    if (m->rowRect(pick, &rr)) ui_tap_rect(rr);
    tick(3);
    std::snprintf(detail, sizeof(detail), "tapped %d: selected %d loading %d", pick, eden_menu_selected_index(), m->loading);
    check(eden_menu_selected_index() == pick && m->loading == 0, "tapping a row selects it without playing", detail);

    // UI.23: the list scrolls by points. Drag it down: the content follows the finger and nothing is selected.
    {
        const GLW::ScrollView& sv = m->listScroll();
        m->rowRect(m->firstVisibleRow(), &rr);
        const float pitch = rr.size.height;
        eden_menu_select(total - 1);                    // scrolls to the end, so there is room above
        tick(2);
        sel = total - 1;
        const float slop = GLW::osPt(8), o0 = sv.offset();
        const CGRect L = m->controlRect("list");
        // whole points: a pointer event carries no fraction
        const float x = std::floor(L.origin.x + L.size.width * 0.5f), y0 = std::floor(L.origin.y + L.size.height * 0.5f);
        const float d1 = std::round(0.7f * pitch), d2 = std::round(1.6f * pitch);
        g_app->setFixedEtime(1.0f / 60.0f);
        ui_pointer(0, x, y0); tick(2);
        ui_pointer(1, x, y0 - d1); tick(2);
        const float o1 = sv.offset();
        ui_pointer(1, x, y0 - d2); tick(12);  // held still: no glide after it
        ui_pointer(2, x, y0 - d2); tick(3);
        const float o2 = sv.offset();
        std::snprintf(detail, sizeof(detail), "offset %.1f -> %.1f -> %.1f (pitch %.0f, end %.1f), selected %d (was %d), loading %d",
                      o0, o1, o2, pitch, sv.maxOffset(), eden_menu_selected_index(), sel, m->loading);
        check(std::fabs(o0 - sv.maxOffset()) < 0.1f && std::fabs(o0 - o1 - (d1 - slop)) < 0.1f &&
              std::fabs(o1 - o2 - (d2 - d1)) < 0.1f && !sv.gliding() && eden_menu_selected_index() == sel && m->loading == 0,
              "dragging the list moves it with the finger, mid-row, and selects nothing", detail);

        // The wheel: one notch toward the user is one row later; a trackpad's fraction counts.
        push_wheel(-1.0f);
        tick(3);
        const float o3 = sv.offset();
        push_wheel(0.5f);
        tick(3);
        std::snprintf(detail, sizeof(detail), "offset %.1f -> %.1f -> %.1f", o2, o3, sv.offset());
        check(std::fabs(o3 - o2 - pitch) < 0.1f && std::fabs(o3 - sv.offset() - 0.5f * pitch) < 0.1f,
              "a wheel notch scrolls one row, half a notch half of one", detail);

        // The scrollbar (a mouse's): a tap on the track above the thumb pages up; the thumb drags to the end.
        const CGRect B = m->controlRect("scrollbar");
        if (B.size.width > 0) {
            const float o4 = sv.offset(), bx = B.origin.x + B.size.width * 0.5f;
            ui_tap(bx, B.origin.y + B.size.height - 3.0f);
            const float want = std::max(0.0f, o4 - (float)std::floor(L.size.height / pitch + 0.01f) * pitch), o5 = sv.offset();
            ui_pointer(0, bx, B.origin.y + B.size.height - GLW::osPt(12)); tick(2);
            ui_pointer(1, bx, B.origin.y); tick(2);
            ui_pointer(2, bx, B.origin.y); tick(2);
            std::snprintf(detail, sizeof(detail), "offset %.1f -> %.1f (want %.1f), thumb to %.1f of %.1f", o4, o5, want, sv.offset(), sv.maxOffset());
            check(std::fabs(o5 - want) < 0.1f && sv.atEnd(), "a tap on the scrollbar track pages; its thumb drags to the end", detail);
        }

        // A flick: `step` points a frame for ten frames, then the finger lifts.
        auto flick = [&](float step) {
            push_wheel((float)total);
            tick(2);
            const float yb = L.origin.y + pitch * 0.5f;
            ui_pointer(0, x, yb); tick(1);
            for (int i = 1; i <= 10; ++i) { ui_pointer(1, x, yb + i * step); tick(1); }
            ui_pointer(2, x, yb + 10 * step); tick(1);
        };
        sel = eden_menu_selected_index();
        flick(2.5f);
        const bool began = sv.gliding();
        const float g0 = sv.offset();
        float last = g0, step0 = 1e9f;
        bool slows = true;
        int frames = 0;
        while (sv.gliding() && frames < 300) {
            tick(1);
            const float dv = sv.offset() - last;
            if (sv.gliding() && (dv <= 0.0f || dv > step0 + 0.01f)) slows = false;
            step0 = dv; last = sv.offset();
            ++frames;
        }
        const float g1 = sv.offset();
        tick(5);
        std::snprintf(detail, sizeof(detail), "glided %d from %.1f to %.1f of %.1f in %d frames, slowing %d, selected %d (was %d)", began, g0, g1,
                      sv.maxOffset(), frames, slows, eden_menu_selected_index(), sel);
        check(began && slows && frames > 10 && frames < 300 && g1 > g0 + 10.0f && g1 < sv.maxOffset() && sv.offset() == g1 &&
              eden_menu_selected_index() == sel && m->loading == 0, "a flick glides on, slows and stops", detail);
        flick(12.0f);
        for (frames = 0; sv.gliding() && frames < 300; ++frames) tick(1);
        std::snprintf(detail, sizeof(detail), "offset %.1f of %.1f after %d frames", sv.offset(), sv.maxOffset(), frames);
        check(sv.offset() == sv.maxOffset() && frames < 60, "a hard flick stops dead at the end", detail);

        // A tap while it glides stops it and presses nothing, wherever it lands; the next tap is a tap again.
        flick(2.5f);
        tick(3);
        const bool moving = sv.gliding();
        ui_pointer(0, x, y0); tick(1);
        const float s0 = sv.offset();
        tick(2);
        ui_pointer(2, x, y0); tick(3);
        std::snprintf(detail, sizeof(detail), "gliding %d, stopped at %.1f, then %.1f; selected %d (was %d), loading %d", moving, s0, sv.offset(),
                      eden_menu_selected_index(), sel, m->loading);
        check(moving && !sv.gliding() && sv.offset() == s0 && eden_menu_selected_index() == sel && m->loading == 0,
              "a tap during a glide stops it and presses nothing", detail);

        // A row cut off by the list's top edge is there only where it shows.
        push_wheel((float)total); tick(2);
        push_wheel(-1.4f); tick(2);                     // row 1 shows its lower 60 %
        eden_menu_select(3);
        tick(2);
        const float top = L.origin.y + L.size.height;
        CGRect none;
        const bool cut = !m->rowRect(1, &none) && m->firstVisibleRow() == 2;
        ui_tap(x, top + 0.2f * pitch); tick(2);          // where its hidden part would be
        const int hid = eden_menu_selected_index();
        ui_tap(x, top - 0.3f * pitch); tick(2);
        std::snprintf(detail, sizeof(detail), "cut %d, a tap above the edge: %d, below it: %d", cut, hid, eden_menu_selected_index());
        check(cut && hid == 3 && eden_menu_selected_index() == 1 && m->loading == 0, "a cut-off row is tappable only where it shows", detail);
        g_app->setFixedEtime(0.0f);
    }

    // Delete: Cancel keeps the world, Delete removes it (the dialog was a no-op before 5.6).
    {
        eden_menu_select(total - 1);
        tick(2);
        const std::string victim = eden_menu_world_name(total - 1);
        ui_tap_rect(m->controlRect("delete"));
        tick(3);
        CGRect b;
        const bool up = GLDialog::active() && GLDialog::buttonRect(1, &b);
        check(up, "Delete asks first", "");
        if (up) ui_tap_rect(b);
        tick(3);
        std::snprintf(detail, sizeof(detail), "count %d (was %d), dialog %d", eden_menu_world_count(), total,
                      GLDialog::active() ? 1 : 0);
        check(eden_menu_world_count() == total && !GLDialog::active(), "Cancel keeps the world", detail);
        ui_tap_rect(m->controlRect("delete"));
        tick(3);
        if (GLDialog::buttonRect(0, &b)) ui_tap_rect(b);
        tick(3);
        bool listed = false;
        for (int i = 0; i < eden_menu_world_count(); ++i) listed |= (victim == eden_menu_world_name(i));
        std::snprintf(detail, sizeof(detail), "count %d (was %d), \"%s\" listed %d", eden_menu_world_count(), total,
                      victim.c_str(), listed ? 1 : 0);
        check(eden_menu_world_count() == total - 1 && !listed, "Delete -> Delete removes the world", detail);
    }

    if (focus_ui_checks(m) != 0) return 1;   // UX.7

    // Play: the button, then the stock world-type + height dialogs (Flat, then the height's first
    // button -- New Dawn 256, the default since S.5e), to a world.
    {
        const int idx = eden_menu_world_count() - 1;
        eden_menu_select(idx);
        tick(2);
        const std::string name = eden_menu_world_name(idx);
        // UX.7: under a pointer the keyboard plays it (Return = the screen's default action, nothing focused).
        if (GLW::touchFloor() > 0.0f) ui_tap_rect(m->controlRect("play"));
        else { push_tap_key(SDL_SCANCODE_RETURN); tick(4); check(m->loading != 0, "Return plays the selected world", ""); }
        CGRect b;
        const bool asked = tick_until([] { return GLDialog::active(); }, 600, "world-type dialog");
        if (asked && GLDialog::buttonRect(0, &b)) ui_tap_rect(b);            // Flat
        tick(3);
        if (GLDialog::active() && GLDialog::buttonRect(0, &b)) ui_tap_rect(b); // New Dawn 256 (S.5e)
        const bool played = tick_until([] { return game_mode() == 1; }, 60000, "game_mode == PLAY");
        check(asked && played, "Play -> Flat -> the default height loads the selected world", name.c_str());
        if (!played) return 1;
        std::snprintf(detail, sizeof(detail), "g_world_height %d", g_world_height);
        check(g_world_height == 256, "the height dialog's default (button 0) is New Dawn 256 (S.5e)", detail);
        tick(60);
        if (!quit_to_menu()) return 1;
        tick(30);

        // Now it has a file: Delete must remove that too.
        int at = -1;
        for (int i = 0; i < eden_menu_world_count(); ++i) if (name == eden_menu_world_name(i)) at = i;
        check(at >= 0, "the played world is listed after quitting", name.c_str());
        if (at < 0) return 1;
        const std::string file = std::string(eden_platform_documents_root()) + "/" + eden_menu_world_file(at);
        std::vector<unsigned char> bytes;
        const bool had = read_file(file, &bytes);
        eden_menu_select(at);
        tick(2);
        ui_tap_rect(m->controlRect("delete"));
        tick(3);
        if (GLDialog::buttonRect(0, &b)) ui_tap_rect(b);
        tick(3);
        const bool gone = !read_file(file, &bytes);
        std::snprintf(detail, sizeof(detail), "%s: before %d after %d", file.c_str(), had ? 1 : 0, gone ? 0 : 1);
        check(had && gone, "deleting a played world removes its file", detail);
    }

    // U.5 (and W.2 (d)): the New World screen end to end, through its real controls — a typed name
    // (a two-byte character included), the Flat tile, Classic 64, Play -> a flat 64z world, no
    // dialog, whose file header carries the typed name. Then Escape: it closes the screen.
    {
        NewWorldMenu* nw = m->newworld;
        const int before = eden_menu_world_count();
        ui_tap_rect(m->controlRect("new"));
        tick(3);
        // FT.3: world names keep only A-Z, a-z, 0-9, space and '; the typed "í" must be dropped.
        const char* typed = "Selftest V\xC3\xADlag";   // "Selftest Vílag"
        const char* kept = "Selftest Vlag";
        ui_focus_field(nw->controlRect("name"));
        push_text(typed);
        tick(2);
        int flatTile = -1;
        for (int t = 0; t < nw->typeCount(); ++t) if (nw->typeFlat(t)) flatTile = t;
        ui_tap_rect(nw->typeRect(flatTile));
        tick(2);
        CGRect b;
        if (nw->choiceRect("height", 1, &b)) ui_tap_rect(b);     // Original 64
        tick(2);
        std::snprintf(detail, sizeof(detail), "type %d (flat tile %d) height %d name \"%s\" focused %d",
                      nw->type(), flatTile, nw->choice("height"), nw->text("name"), nw->focused("name") ? 1 : 0);
        check(nw->type() == flatTile && nw->choice("height") == 64 && std::strcmp(nw->text("name"), kept) == 0 &&
              !nw->focused("name"), "the rail picks Flat, the pair picks Original 64, the name is typed and filtered (and a tap elsewhere blurs it)", detail);
        ui_tap_rect(nw->controlRect("play"));
        tick(2);
        bool dialog = false;
        const bool played = tick_until([&dialog] { dialog |= GLDialog::active(); return game_mode() == 1; }, 60000,
                                       "game_mode == PLAY");
        std::snprintf(detail, sizeof(detail), "played %d dialog %d count %d (was %d) height %d genflat %d",
                      played ? 1 : 0, dialog ? 1 : 0, eden_menu_world_count(), before, g_world_height,
                      World::getWorld->fm->genflat ? 1 : 0);
        check(played && !dialog && eden_menu_world_count() == before + 1 && g_world_height == 64 &&
              World::getWorld->fm->genflat, "Play makes and loads a flat Original 64 world without asking again", detail);
        if (!played) return 1;
        tick(60);
        if (!quit_to_menu()) return 1;
        tick(30);
        int at = -1;
        for (int i = 0; i < eden_menu_world_count(); ++i) if (std::strcmp(eden_menu_world_name(i), kept) == 0) at = i;
        std::string onDisk;
        if (at >= 0) {
            onDisk = World::getWorld->fm->getName(eden_menu_world_file(at));
        }
        std::snprintf(detail, sizeof(detail), "listed at %d, header name \"%s\"", at, onDisk.c_str());
        check(at >= 0 && onDisk == kept, "the world's file header carries the typed name", detail);

        // Escape over the screen is its Back. The field has focus (desktop), so the first Escape
        // only leaves the field; the second closes the screen.
        const int count = eden_menu_world_count();
        ui_tap_rect(m->controlRect("new"));
        tick(3);
        const bool touchUi = GLW::touchFloor() > 0.0f;   // no field focus on open: one Escape closes
        if (touchUi) ui_focus_field(nw->controlRect("name"));
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(3);
        const bool fieldLeft = !nw->focused("name") && m->shownewworld;
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(3);
        std::snprintf(detail, sizeof(detail), "after one: field left %d; after two: shown %d count %d (was %d)",
                      fieldLeft ? 1 : 0, m->shownewworld ? 1 : 0, eden_menu_world_count(), count);
        check(fieldLeft && !m->shownewworld && eden_menu_world_count() == count,
              "Escape leaves the name field, then closes the screen", detail);

        if (at >= 0) {
            eden_menu_select(at);
            tick(2);
            ui_tap_rect(m->controlRect("delete"));
            tick(3);
            if (GLDialog::buttonRect(0, &b)) ui_tap_rect(b);
            tick(3);
        }
    }

    // H.4: the Classic tab through its real controls. Scale is hidden at Original 64 and back at
    // New Dawn 256; a worded seed becomes seedFromText's number; the slider, a choice and a toggle
    // set their fields; Play loads a Classic world whose generator is exactly those settings, and
    // its first save writes the GENERATOR record.
    {
        NewWorldMenu* nw = m->newworld;
        ui_tap_rect(m->controlRect("new"));
        tick(3);
        ui_focus_field(nw->controlRect("name"));
        push_text("Selftest Classic");
        tick(2);
        int classicTile = -1;
        for (int t = 0; t < nw->typeCount(); ++t) if (!std::strcmp(nw->typeShot(t), "classic")) classicTile = t;
        ui_tap_rect(nw->typeRect(classicTile));
        tick(2);
        CGRect b;
        if (nw->choiceRect("height", 1, &b)) ui_tap_rect(b);     // Original 64
        tick(2);
        const bool hidden64 = nw->choice("height") == 64 && !nw->rowVisible("scale") && nw->rowVisible("seed");
        if (nw->choiceRect("height", 0, &b)) ui_tap_rect(b);     // New Dawn 256
        tick(2);
        const bool shown256 = nw->choice("height") == 256 && nw->rowVisible("scale");
        std::snprintf(detail, sizeof(detail), "type %d (classic tile %d) scale hidden at 64 %d, shown at 256 %d",
                      nw->type(), classicTile, hidden64 ? 1 : 0, shown256 ? 1 : 0);
        check(nw->type() == classicTile && hidden64 && shown256, "the Classic tab hides Scale at 64 and shows it at 256", detail);

        const int rolled = nw->seed();
        ui_tap_rect(nw->controlRect("seed"));
        tick(2);
        push_text("hello");
        tick(2);
        const int want = NewWorldMenu::seedFromText("hello");
        std::snprintf(detail, sizeof(detail), "rolled %d, typed \"%s\" -> %d (want %d); \"12345\" -> %d, \"333333\" -> %d",
                      rolled, nw->text("seed"), nw->seed(), want, NewWorldMenu::seedFromText("12345"),
                      NewWorldMenu::seedFromText("333333"));
        check(rolled >= 1 && rolled < (1 << 24) && rolled != 333333 && want >= 1 && want < (1 << 24) &&
              nw->seed() == want && NewWorldMenu::seedFromText("12345") == 12345 &&
              NewWorldMenu::seedFromText("333333") != 333333,
              "a blank seed is the rolled one; digits are the number, words are hashed into [1, 2^24)", detail);

        CGRect sr;
        if (nw->sliderRect("scale", &sr)) ui_tap_rect(CGRectMake(sr.origin.x + sr.size.width - 1, sr.origin.y, 1, sr.size.height));
        tick(2);
        if (nw->choiceRect("trees", 3, &b)) ui_tap_rect(b);      // Dense
        tick(2);
        if (nw->choiceRect("caves", 1, &b)) ui_tap_rect(b);      // 2011
        tick(2);
        if (nw->toggleRect("flowers", &b)) ui_tap_rect(b);       // off
        tick(2);
        ClassicGen want_g;
        nw->classicSettings(&want_g);
        std::snprintf(detail, sizeof(detail), "scale4 %d trees %d caves %d flowers %d clouds %d",
                      want_g.scale4, want_g.trees, want_g.caves, want_g.flowers, want_g.clouds);
        check(want_g.scale4 == 16 && want_g.trees == 3 && want_g.caves == CLASSIC_CAVES_2011 && !want_g.flowers &&
              want_g.clouds && !nw->toggle("flowers"), "the slider, a choice and a toggle set the Classic settings", detail);

        ui_tap_rect(nw->controlRect("play"));
        tick(2);
        bool dialog = false;
        const bool played = tick_until([&dialog] { dialog |= GLDialog::active(); return game_mode() == 1; }, 60000,
                                       "game_mode == PLAY");
        TerrainGenerator* tg = World::getWorld->terrain->tgen;
        const ClassicGen& g = tg->classic;
        std::snprintf(detail, sizeof(detail), "played %d dialog %d height %d genflat %d state %d seed %d/%d scale4 %d trees %d caves %d flowers %d",
                      played ? 1 : 0, dialog ? 1 : 0, g_world_height, World::getWorld->fm->genflat ? 1 : 0,
                      tg->classicState, tg->LEVEL_SEED, g.seed, g.scale4, g.trees, g.caves, g.flowers);
        check(played && !dialog && g_world_height == 256 && !World::getWorld->fm->genflat &&
              tg->classicState == TerrainGenerator::CLASSIC_STATE_SET && tg->LEVEL_SEED == want && g.seed == want &&
              g.profile == CLASSIC_PROFILE_NEW && g.scale4 == 16 && g.trees == 3 && g.caves == CLASSIC_CAVES_2011 &&
              !g.flowers && g.clouds, "Play loads a Classic world with exactly the tab's settings", detail);
        if (!played) return 1;
        tick(60);
        if (!quit_to_menu()) return 1;
        tick(30);
        int at = -1;
        for (int i = 0; i < eden_menu_world_count(); ++i) if (std::strcmp(eden_menu_world_name(i), "Selftest Classic") == 0) at = i;
        const std::string file = at >= 0 ? std::string(eden_platform_documents_root()) + "/" + eden_menu_world_file(at) : std::string();
        const int n9 = at >= 0 ? g_world::classic_test::count_records(file, emod::T_GENERATOR) : -1;
        std::snprintf(detail, sizeof(detail), "listed at %d, %d GENERATOR record(s)", at, n9);
        check(at >= 0 && n9 == 1, "the Classic world's save carries its GENERATOR record", detail);
        if (at >= 0) {
            eden_menu_select(at);
            tick(2);
            ui_tap_rect(m->controlRect("delete"));
            tick(3);
            if (GLDialog::buttonRect(0, &b)) ui_tap_rect(b);
            tick(3);
        }
    }
    return 0;
}

// --convert-prompt-selftest (Stage S / S.5e): the "Convert world" prompt, through its real buttons.
// --docs holds a 64z `.eden` whose display name is --world=NAME; --world-format=emod;
// --convert-answer=upgrade|keep|cancel picks the button. The toggle and the prompt are forced on
// (EDEN_UPGRADE_256Z=1, EDEN_CONVERT_PROMPT unset), so this is the player's path, not a harness's.
// One answer per process: a converted source is paired and never asks again.
int run_convert_prompt_selftest() {
    g_selftestTag = "eden-convert";
    char d[320];
    const std::string ans = g_opt.convertAnswer;
    const int btn = ans == "upgrade" ? 0 : ans == "keep" ? 1 : ans == "cancel" ? 2 : -1;
    if (btn < 0) { check(false, "--convert-answer=upgrade|keep|cancel is given", ans.c_str()); return 1; }
    tick(5);
    int idx = -1;
    for (int i = 0; i < eden_menu_world_count(); ++i) if (g_opt.world == eden_menu_world_name(i)) idx = i;
    std::snprintf(d, sizeof(d), "\"%s\"", g_opt.world.c_str());
    check(idx >= 0, "the source world is listed", d);
    if (idx < 0) return 1;
    const std::string docs = eden_platform_documents_root();
    const std::string src = eden_menu_world_file(idx);
    auto emodCount = [&docs]() {
        int n = 0;
        for (int i = 0; i < eden_menu_world_count(); ++i) {
            const std::string f = eden_menu_world_file(i);
            n += f.size() > 5 && f.compare(f.size() - 5, 5, ".emod") == 0;
        }
        (void)docs;
        return n;
    };
    const int emod0 = emodCount();
    auto play = [&]() {
        eden_menu_select(idx);
        tick(2);
        return eden_menu_play() == 1 && tick_until([] { return GLDialog::active(); }, 600, "the convert prompt");
    };
    // The prompt, not "World converted" (which a conversion that never asked would show next): no
    // `.emod` beside the source yet, and no original waiting on that question.
    auto converted = [&]() {
        const std::string stem = src.substr(0, src.find_last_of('.'));
        FILE* f = std::fopen((docs + "/" + stem + ".emod").c_str(), "rb");
        if (f) std::fclose(f);
        return f != nullptr || !World::getWorld->fm->pendingOriginal().empty();
    };
    const bool asked = play() && !converted();
    std::snprintf(d, sizeof(d), "%s, game_mode %d, converted %d", src.c_str(), game_mode(), converted() ? 1 : 0);
    check(asked && game_mode() != 1, "Play on a 64z source asks before converting", d);
    if (!asked) return 1;
    CGRect b;
    if (GLDialog::buttonRect(btn, &b)) ui_tap_rect(b);
    if (btn == 2) {
        const bool back = tick_until([] { return World::getWorld->menu->loading == 0; }, 600, "loading back to 0");
        tick(30);
        World::getWorld->menu->loadWorlds();
        tick(2);
        std::snprintf(d, sizeof(d), "loading %d, game_mode %d, .emod %d -> %d", World::getWorld->menu->loading, game_mode(),
                      emod0, emodCount());
        check(back && game_mode() != 1 && !GLDialog::active() && emodCount() == emod0, "Cancel backs out to the menu, nothing converted", d);
        idx = -1;
        for (int i = 0; i < eden_menu_world_count(); ++i) if (src == eden_menu_world_file(i)) idx = i;
        const bool again = idx >= 0 && play() && !converted();
        check(again, "the next Play asks again", "");
        if (again && GLDialog::buttonRect(2, &b)) ui_tap_rect(b);
        tick_until([] { return World::getWorld->menu->loading == 0; }, 600, "loading back to 0");
        return 0;
    }
    const bool played = tick_until([] { return game_mode() == 1; }, 60000, "game_mode == PLAY");
    const std::string file = eden_debug_world_file();
    emod::EdenWorldStore st;
    const bool opened = st.open(file.c_str(), false);
    const int want = btn == 0 ? 256 : 64;
    std::snprintf(d, sizeof(d), "%s: g_world_height %d, bands %d", file.c_str(), g_world_height, opened ? st.bands() : -1);
    check(played && opened && g_world_height == want && st.bands() == want / 16,
          btn == 0 ? "Upgrade to 256 converts to a 16-band .emod and plays 256z" : "Keep 64 converts to a 4-band .emod and plays 64z", d);
    st.close();
    if (GLDialog::active()) { GLDialog::dismiss(); tick(2); }   // "World converted": keep the original
    return 0;
}

// Stage 5.7: the pickers kept stock's hit path; prove a tap on a cell still picks, through the
// HUD's own rects, and that the current choice is what a build would use.
extern "C" int hudBlocksMap[BLOCK_IDS];   // Classes/Hud.cpp
int run_picker_selftest() {
    char detail[200];
    Hud* hud = World::getWorld->hud;
    tap_hud(1);
    tick(5);
    check(hud->mode == MODE_PICK_BLOCK, "E's HUD button opens the block picker", "");
    // Cells 2 and 3 are dark stone and stone in the stock table: plain blocks, no special pick.
    const CGRect c0 = hud->blockBounds[2];
    ui_tap_rect(c0);
    tick(5);
    std::snprintf(detail, sizeof(detail), "mode %d blocktype %d", hud->mode, hud->blocktype);
    check(hud->mode == MODE_BUILD, "tapping a block cell picks it and closes the picker", detail);
    const int picked = hud->blocktype;
    tap_hud(1);
    tick(5);
    ui_tap_rect(hud->blockBounds[3]);
    tick(5);
    std::snprintf(detail, sizeof(detail), "blocktype %d -> %d", picked, hud->blocktype);
    check(hud->mode == MODE_BUILD && hud->blocktype != picked, "a different cell picks a different block", detail);
    const int page1Pick = hud->blocktype;

    // --- D.2p: page 2 ------------------------------------------------------------------------
    tap_hud(1);
    tick(5);
    std::snprintf(detail, sizeof(detail), "page %d", hud->pickerPage);
    check(hud->pickerPage == 0, "the picker opens on page 1 when the current block is a page-1 one", detail);
    ui_tap_rect(hud->pickerNext);
    tick(5);
    std::snprintf(detail, sizeof(detail), "mode %d page %d", hud->mode, hud->pickerPage);
    check(hud->mode == MODE_PICK_BLOCK && hud->pickerPage == 1, "> turns to page 2 and keeps the picker open", detail);
    {
        int got[16], reopenedOn2 = 0;
        bool inOrder = true;
        for (int i = 0; i < 16; ++i) {
            ui_tap_rect(hud->blockBounds[i]);
            tick(5);
            got[i] = hud->mode == MODE_BUILD ? hud->blocktype : -1;
            inOrder &= got[i] == TYPE_ORE_SAND + i;
            tap_hud(1);                                    // reopen: lands on the current block's page
            tick(5);
            reopenedOn2 += hud->pickerPage == 1;
        }
        std::snprintf(detail, sizeof(detail), "first %d last %d, reopened on page 2: %d/16", got[0], got[15], reopenedOn2);
        check(inOrder, "page 2's cells pick 112..127 in id order", detail);
        check(reopenedOn2 == 16, "the picker reopens on page 2 while a page-2 block is current", detail);
    }
    {
        // D.3c / D.4b: SIGN and CMD are live where GL text entry exists (here).
        ui_tap_rect(hud->blockBounds[19]);                 // CMD
        tick(5);
        const bool cmdArmed = hud->mode == MODE_BUILD && hud->blocktype == HUD_TOOL_CMD;
        tap_hud(1);                                        // reopen: the tool's page
        tick(5);
        ui_tap_rect(hud->blockBounds[18]);                 // SIGN
        tick(5);
        const bool signArmed = hud->mode == MODE_BUILD && hud->blocktype == HUD_TOOL_SIGN;
        tap_hud(1);
        tick(5);
        std::snprintf(detail, sizeof(detail), "cells %d %d, CMD armed %d, SIGN armed %d, reopened on page %d",
                      Hud::pickerCell(1, 18), Hud::pickerCell(1, 19), cmdArmed, signArmed, hud->pickerPage);
        check(Hud::pickerCell(1, 16) == TYPE_GRASS3 && Hud::pickerCell(1, 17) == TYPE_GRASS2 && Hud::pickerCell(1, 18) == HUD_TOOL_SIGN && Hud::pickerCell(1, 19) == HUD_TOOL_CMD && cmdArmed &&
              signArmed && hud->mode == MODE_PICK_BLOCK && hud->pickerPage == 1,
              "the flower block, weeds, SIGN and CMD sit after 127 and each tool arms", detail);
    }
    ui_tap_rect(hud->pickerPrev);
    tick(5);
    const int afterPrev = hud->pickerPage;
    ui_tap_rect(hud->blockBounds[3]);
    tick(5);
    std::snprintf(detail, sizeof(detail), "page after < %d, blocktype %d (stock pick %d)", afterPrev, hud->blocktype, page1Pick);
    check(afterPrev == 0 && hud->mode == MODE_BUILD && hud->blocktype == page1Pick,
          "< returns to page 1 and its picks are unchanged", detail);

    // [ ] and the wheel, as real SDL events through the translator; < on page 1 wraps.
    tap_hud(1);
    tick(5);
    push_key(SDL_SCANCODE_RIGHTBRACKET, true); push_key(SDL_SCANCODE_RIGHTBRACKET, false);
    tick(3);
    const int afterKey = hud->pickerPage;
    push_key(SDL_SCANCODE_LEFTBRACKET, true); push_key(SDL_SCANCODE_LEFTBRACKET, false);
    tick(3);
    const int afterKey2 = hud->pickerPage;
    push_wheel(-1.0f);                                     // toward the user = next page
    tick(3);
    const int afterWheel = hud->pickerPage;
    push_wheel(1.0f);
    tick(3);
    const int afterWheel2 = hud->pickerPage;
    ui_tap_rect(hud->pickerPrev);
    tick(5);
    std::snprintf(detail, sizeof(detail), "] %d [ %d wheel %d/%d, < from page 1 %d",
                  afterKey, afterKey2, afterWheel, afterWheel2, hud->pickerPage);
    check(afterKey == 1 && afterKey2 == 0 && afterWheel == 1 && afterWheel2 == 0 && hud->pickerPage == 1,
          "] / [ and the wheel page the picker; < wraps", detail);
    tap_hud(1);                                            // close
    tick(5);

    // Block TNT's second pick: no page-2 cell has a BT variant, so all are veiled; SIGN/CMD too.
    {
        tap_hud(1);
        tick(5);
        if (hud->pickerPage != 0) { ui_tap_rect(hud->pickerNext); tick(5); }
        int tnt = -1;
        for (int i = 0; i < Hud::pickerCellCount(0); ++i) if (Hud::pickerCell(0, i) == TYPE_BLOCK_TNT) tnt = i;
        if (tnt >= 0) ui_tap_rect(hud->blockBounds[tnt]);
        tick(5);
        ui_tap_rect(hud->pickerNext);
        tick(5);
        int bt = 0;
        for (int i = 0; i < 16; ++i) bt += hudBlocksMap[Hud::pickerCell(1, i)] != -1;
        ui_tap_rect(hud->blockBounds[18]);                 // SIGN mid-pick: nothing
        tick(5);
        const int modeAfterSign = hud->mode;
        ui_tap_rect(hud->blockBounds[0]);                  // 112: the stock fallback, a plain block
        tick(5);
        std::snprintf(detail, sizeof(detail), "tnt cell %d, page-2 BT variants %d, mode after SIGN %d, then %d blocktype %d",
                      tnt, bt, modeAfterSign, hud->mode, hud->blocktype);
        check(tnt >= 0 && bt == 0 && modeAfterSign == MODE_PICK_BLOCK && hud->mode == MODE_BUILD &&
              hud->blocktype == TYPE_ORE_SAND,
              "Block TNT's second pick survives a page turn and veils every page-2 cell", detail);
    }

    tap_hud(2);
    tick(5);
    check(hud->mode == MODE_PICK_COLOR, "C's HUD button opens the colour picker", "");
    ui_tap_rect(hud->colorBounds[10]);
    tick(5);
    std::snprintf(detail, sizeof(detail), "mode %d paintColor %d", hud->mode, (int)hud->paintColor);
    check(hud->mode == MODE_PAINT && (int)hud->paintColor == 11, "tapping swatch 10 paints colour 11", detail);
    return 0;
}

// SX.6: Settings > World > This world, in a world (WORKING/settings-ux-audit-2026-11-06.md §7). Sets the time of
// day, the weather and both locks through the panel's real controls, saves by quitting, reopens the world and
// reads them back through the cvars. Then, with the world flagged a multiplayer session, the section is still
// there with the "temporary" badge (its rows write the same local cvars; nothing in that path talks to a server).
float sx6_cvar(const char* name) {
    const int ci = Console::cvarIndex(name);
    const Console::Cvar* c = ci >= 0 ? Console::cvarAt(ci) : nullptr;
    return (c && c->get) ? c->get(c->tag) : -1.0f;
}
// RD.8: leaving Settings in a world with a higher Render distance than the live window says to reopen it; a lower
// or equal one, a session, and the main menu say nothing. The env pin scripted modes set is lifted for the leg.
void rd8_leg() {
    char detail[160];
    const int iR = settings_index("render_radius");
    const float r0 = eden_settings_get(iR);
    const char* e = getenv("EDEN_WINDOW_RADIUS");
    const std::string pin = e ? e : "";
    eden_setenv("EDEN_WINDOW_RADIUS", "");
    FileManager* fm = World::getWorld->fm;
    auto leave = [&](int index, bool session) {
        eden_settings_menu_open_now();
        tick(3);
        eden_settings_set(iR, (float)index);
        fm->sessionWorld = session;   // no tick while the local world wears the session flag
        eden_settings_menu_back();
        fm->sessionWorld = false;
        const bool up = GLDialog::active();
        tick(3);
        return up;
    };
    const bool inWorld = game_mode() == 1;
    const bool higher = leave(7, false);   // 12 chunks over the live 9
    CGRect b;
    const bool oneButton = GLDialog::buttonRect(0, &b) && !GLDialog::buttonRect(1, &b);
    if (GLDialog::buttonRect(0, &b)) ui_tap_rect(b);
    tick(3);
    const bool closed = !GLDialog::active();
    const bool lower = leave(0, false), same = leave(5, false), mp = leave(7, true);
    std::snprintf(detail, sizeof(detail), "world %d radius %d higher %d one-button %d closed %d lower %d same %d session %d",
                  inWorld, T_RADIUS, higher, oneButton, closed, lower, same, mp);
    check(inWorld && higher && oneButton && closed && !lower && !same && !mp,
          "RD.8: raising Render distance in a world asks for a reopen; lower, same and a session do not", detail);
    eden_settings_set(iR, r0);
    eden_setenv("EDEN_WINDOW_RADIUS", pin.c_str());
}
int sx6_this_world_leg(const char* name) {
    char detail[240];
    Console::init();
    const int iCycle = settings_index("day_night_cycle"), iWeather = settings_index("weather");
    const float cycle0 = eden_settings_get(iCycle), weather0 = eden_settings_get(iWeather);
    eden_settings_set(iCycle, 1.0f);
    eden_settings_set(iWeather, 1.0f);
    tick(5);
    eden_settings_menu_open_now();
    tick(3);
    SettingsMenu* sm = World::getWorld->menu->settings;
    CGRect r;
    const bool hasNone = sm->rowHint("heading_world_none") != nullptr;
    const char* hintSp = sm->rowHint("heading_world_this");
    const std::string spHint = hintSp ? hintSp : "";
    // Time of day: tap 3/4 along the track (about 18:00; the thumb inset moves it a little).
    const bool tRow = sm->showRow("world_time", &r);
    if (tRow) { tick(2); ui_tap(r.origin.x + r.size.width * 0.75f, r.origin.y + r.size.height * 0.5f); tick(2); }
    const float tSet = sx6_cvar("world.time");
    // Weather now (5 options: a radio page): pick (kind + 3) % 5.
    const int w0 = (int)lroundf(sx6_cvar("weather.now"));
    const bool wRow = sm->openChoice("weather_now");
    if (wRow && sm->choiceRect((w0 + 3) % 5, &r)) { tick(2); ui_tap_rect(r); tick(2); }
    tick(2);
    const int wSet = (int)lroundf(sx6_cvar("weather.now")), wWant = (w0 + 3) % 5;
    // Both locks: tap their toggles (both start off in a fresh world).
    const float lt0 = sx6_cvar("world.locktime"), wl0 = sx6_cvar("weather.lock");
    const bool ltRow = sm->showRow("world_locktime", &r);
    if (ltRow) { tick(2); ui_tap_rect(r); tick(2); }
    const bool wlRow = sm->showRow("weather_lock", &r);
    if (wlRow) { tick(2); ui_tap_rect(r); tick(2); }
    const float ltSet = sx6_cvar("world.locktime"), wlSet = sx6_cvar("weather.lock");
    std::snprintf(detail, sizeof(detail), "rows %d%d%d%d none=%d time %.3f weather %d->%d (want %d) locks %.0f->%.0f %.0f->%.0f hint \"%s\"",
                  tRow, wRow, ltRow, wlRow, hasNone, tSet, w0, wSet, wWant, lt0, ltSet, wl0, wlSet, spHint.c_str());
    check(tRow && wRow && ltRow && wlRow && !hasNone && std::fabs(tSet - 0.75f) <= 0.03f && wSet == wWant &&
          lt0 == 0.0f && ltSet == 1.0f && wl0 == 0.0f && wlSet == 1.0f && spHint == "Saved with this world.",
          "SX.6: World > This world sets the time, the weather and both locks through their cvars", detail);
    eden_settings_menu_back();   // Escape on a tab closes
    tick(3);

    // Save (quit), reopen, read back.
    if (!quit_to_menu()) return 1;
    tick(30);
    if (!open_world(name, g_opt.height)) return 1;
    tick(30);
    const float tBack = sx6_cvar("world.time"), ltBack = sx6_cvar("world.locktime"), wlBack = sx6_cvar("weather.lock");
    const int wBack = (int)lroundf(sx6_cvar("weather.now"));
    std::snprintf(detail, sizeof(detail), "time %.3f (set %.3f) weather %d (set %d) locktime %.0f weatherlock %.0f",
                  tBack, tSet, wBack, wSet, ltBack, wlBack);
    check(std::fabs(tBack - tSet) <= 0.011f && wBack == wSet && ltBack == 1.0f && wlBack == 1.0f,
          "SX.6: the This world edits are saved with the world (time locked, weather locked, read back after a reload)", detail);

    // A multiplayer session: the section stays, badged. No tick runs while the
    // local world wears the session flag (an autosave or quit then would take the session path).
    FileManager* fm = World::getWorld->fm;
    fm->sessionWorld = true;
    eden_settings_menu_open_now();
    const char* hintMp = sm->rowHint("heading_world_this");
    const std::string mpHint = hintMp ? hintMp : "";
    const bool mpRow = sm->showRow("weather_lock", &r);
    fm->sessionWorld = false;
    const char* hintAfter = sm->rowHint("heading_world_this");
    std::snprintf(detail, sizeof(detail), "row %d hint \"%s\" after \"%s\"", mpRow, mpHint.c_str(), hintAfter ? hintAfter : "(null)");
    check(mpRow && mpHint.compare(0, 9, "Temporary") == 0 && hintAfter && std::string(hintAfter) == "Saved with this world.",
          "SX.6: in a multiplayer session This world stays, badged temporary (badge gone once the session ends)", detail);
    World::getWorld->menu->showsettings = false;

    // Leave the world as a fresh one would be: unlocked; the two global switches back as they were.
    Console::run("world.locktime off");
    if (Weather::active()) Weather::setLocked(false);
    eden_settings_set(iCycle, cycle0);
    eden_settings_set(iWeather, weather0);
    tick(3);
    return 0;
}

int run_ui_selftest() {
    g_selftestTag = "eden-ui";
    g_tickInput = true;            // headless pump_events() only drains SDL's queue with this set
    char detail[240];
    if (!mutation_known("eden-ui", "--ui-mutate", g_opt.uiMutate, {"menuback", "settingsinpack"})) return 2;
    ContentPack::testSettingsInPack = g_opt.uiMutate == "settingsinpack";
    Menu::testBackSkip = g_opt.uiMutate == "menuback" ? 2 : -1;   // 2 = New World's row in kScreens
    tick(120);
    check(eden_settings_loaded() != 0, "the settings model loaded", "");

    // --- the slider's arithmetic, on its own --------------------------------------------------
    {
        GLW::Slider sl;
        sl.setRect(CGRectMake(100, 100, 200, 40));
        sl.setRange(0.25f, 3.0f, 0.05f);
        sl.setValue(1.0f);
        const bool moved = sl.beginDrag(100.0f);
        const float lo = sl.value();
        const bool again = sl.dragTo(90.0f);           // already pinned at min: no change
        sl.dragTo(300.0f);
        const float hi = sl.value();
        sl.dragTo(173.0f);
        const float mid = sl.value();
        sl.endDrag();
        const float steps = (mid - 0.25f) / 0.05f;
        std::snprintf(detail, sizeof(detail), "lo %.3f hi %.3f mid %.4f (%.3f steps) moved=%d again=%d",
                      lo, hi, mid, steps, moved, again);
        check(moved && !again && std::fabs(lo - 0.25f) < 1e-4f && std::fabs(hi - 3.0f) < 1e-4f &&
              std::fabs(steps - std::floor(steps + 0.5f)) < 1e-3f,
              "Slider pins to its ends, snaps to min+k*step, reports only real changes", detail);
    }

    // --- the kit's arithmetic (ScrollView, IconRail, sizeToFit) --------------------------------
    {
        GLW::ScrollView sv;
        const float hs[] = { 50, 50, 120, 30, 30, 30 };   // 310 tall in a 100 view
        sv.setRowHeights(hs, 6, 100.0f);
        const int v0 = sv.visible();                       // 50+50 fit, the 120 does not
        sv.ensureVisible(2);                               // taller than the view: its top
        const float o2 = sv.offset();
        const int f2 = sv.first(), v2 = sv.visible();
        sv.setFirst(99);                                   // stops with the last row at the bottom
        const float oend = sv.offset();
        const int fend = sv.first(), vend = sv.visible(), from = sv.shownFrom(), to = sv.shownTo();
        const float off = (sv.setFirst(1), sv.rowOffset(3));   // 50 + 120
        const float taller[] = { 80, 100, 120, 30, 30, 30 };
        sv.setOffset(75);                                  // half way down row 1
        sv.setRowHeights(taller, 6, 100.0f);               // re-wrapped: still half way down it
        const float kept = sv.offset();
        sv.setRows(10, 20, 90);                            // uniform: 4 whole rows and a half
        const bool uni = (sv.setOffset(0), sv.visible() == 4 && sv.shownTo() == 5 && sv.maxOffset() == 110.0f);
        std::snprintf(detail, sizeof(detail), "v0 %d; tall row at %.0f: %d/%d; end %.0f: %d/%d of [%d,%d); off %.0f; kept %.0f; uniform %d",
                      v0, o2, f2, v2, oend, fend, vend, from, to, off, kept, uni);
        check(v0 == 2 && o2 == 100.0f && f2 == 2 && v2 == 1 && oend == 210.0f && fend == 3 && vend == 3 && from == 2 && to == 6 &&
              off == 170.0f && kept == 130.0f && uni, "ScrollView arithmetic: whole and cut rows, the end, a re-wrap", detail);

        // The glide covers the same ground at any frame rate.
        auto glide = [](float hz) {
            GLW::ScrollView g;
            g.setRows(1000, 30, 100);
            g.beginContentDrag(0);
            for (int i = 1; i <= (int)(hz * 0.2f + 0.5f); ++i) { g.contentDragTo(600.0f * i / hz); g.update(1.0f / hz); }
            g.endDrag();
            const float from = g.offset();
            for (int i = 0; g.gliding() && i < 2000; ++i) g.update(1.0f / hz);
            return g.offset() - from;
        };
        const float g30 = glide(30), g120 = glide(120);
        std::snprintf(detail, sizeof(detail), "%.1f points at 30 Hz, %.1f at 120", g30, g120);
        check(g30 > 100.0f && std::fabs(g30 - g120) < 0.05f * g30, "a glide goes as far at 30 frames a second as at 120", detail);

        GLW::IconRail rail;
        const int icons[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
        rail.setTiles(icons, 10);
        const float tw = GLW::IconRail::designW();
        rail.setRect(CGRectMake(0, 0, tw, GLW::osPt(3 * 2 + 44 * 3 + 2 * 2 + 20)));   // 3 tiles and a bit of the 4th
        rail.setEnabled(1, false);
        const CGRect t0 = rail.tileRect(0), t3 = rail.tileRect(3), t4 = rail.tileRect(4);
        const int h0 = rail.hit(t0.origin.x + 2, t0.origin.y + 2);
        const CGRect t1 = rail.tileRect(1);
        const int h1 = rail.hit(t1.origin.x + 2, t1.origin.y + 2);   // disabled: inert
        const int h3 = rail.hit(t3.origin.x + 2, t3.origin.y + t3.size.height - 2), h3b = rail.hit(t3.origin.x + 2, t3.origin.y + 2);
        const bool moved = rail.scrollBy(100);
        const int rf = rail.first();
        std::snprintf(detail, sizeof(detail), "visible %d tile0 %.0fx%.0f hidden4 %.0f hit0 %d hit1 %d cut tile %d/%d scrolled %d first %d",
                      rail.visibleTiles(), t0.size.width, t0.size.height, t4.size.width, h0, h1, h3, h3b, moved, rf);
        check(rail.visibleTiles() == 3 && t0.size.width > 0 && t4.size.width == 0 && h0 == 0 && h1 == -1 && h3 == 3 && h3b == -1 &&
              moved && rf == 7, "IconRail: a cut-off tile hits where it shows, disabled tiles inert, scrolls to the last tile", detail);

        GLW::Button a, b;
        a.setLabel("Ok");   a.sizeToFit();
        b.setLabel("A much longer action label"); b.sizeToFit();
        a.setRect(CGRectMake(10, 10, 500, 29));          // the width is ignored once fitted
        std::snprintf(detail, sizeof(detail), "short %.1f (min %.1f) long %.1f rect %.1f",
                      a.fitWidth(), GLW::osPt(44), b.fitWidth(), a.rect().size.width);
        check(std::fabs(a.fitWidth() - GLW::osPt(44)) < 0.01f && b.fitWidth() > GLW::osPt(44) &&
              a.rect().size.width == a.fitWidth(), "Button::sizeToFit shrink-wraps with a 64u floor", detail);
    }

    // --- RowList: radio rows are one choice per run, and the segments of a control are equally wide ---
    {
        GLW::RowList rl;
        std::vector<GLW::RowList::Row> rows(7);
        for (int i : { 0, 1, 2, 4, 5 }) { rows[(size_t)i].kind = GLW::RowList::RADIO; rows[(size_t)i].title = "Option"; }
        rows[1].on = rows[5].on = true;                    // two groups, a header between them
        rows[3].kind = GLW::RowList::SECTION;
        rows[6].kind = GLW::RowList::SEGMENT;
        rows[6].options = { "Off", "Classic", "Smooth" };
        rl.setRows(rows);
        rl.layout(CGRectMake(0, 0, GLW::osPt(400), GLW::osPt(300)), CGRectMake(GLW::osPt(400), 0, GLW::osPt(18), GLW::osPt(300)));
        auto tap = [&](int i) {
            CGRect r = CGRectMake(0, 0, 0, 0);
            rl.rowRect(i, &r);                             // the row's far end from the button: the whole row is the target
            const float x = r.origin.x + GLW::osPt(12), y = r.origin.y + r.size.height * 0.5f;
            rl.touchDown(0, x, y);
            rl.touchUp(0, x, y);
        };
        int row = -1;
        GLW::RowList::Event ev = GLW::RowList::EV_NONE;
        tap(2);
        const bool one = rl.takeChange(&row, &ev) && row == 2 && ev == GLW::RowList::EV_CHOICE && !rl.takeChange(&row, &ev);
        const bool moved = !rl.row(0).on && !rl.row(1).on && rl.row(2).on && !rl.row(4).on && rl.row(5).on;
        tap(2);
        const bool quiet = !rl.takeChange(&row, &ev) && rl.row(2).on;
        CGRect a, b, c;
        const bool segs = rl.optionRect(6, 0, &a) && rl.optionRect(6, 1, &b) && rl.optionRect(6, 2, &c);
        const float gapPt = segs ? (b.origin.x - a.origin.x - a.size.width) / GLW::osPt(1) : -1;
        std::snprintf(detail, sizeof(detail), "event %d moved %d repeat quiet %d; segments %.1f %.1f %.1f gap %.2f", one, moved, quiet,
                      segs ? a.size.width : 0, segs ? b.size.width : 0, segs ? c.size.width : 0, gapPt);
        check(one && moved && quiet, "a radio row's tap moves the choice inside its own group, once", detail);
        check(segs && std::fabs(a.size.width - b.size.width) < 0.01f && std::fabs(b.size.width - c.size.width) < 0.01f &&
              std::fabs(gapPt - 2.0f) < 0.01f, "a segmented row's options are equally wide, 2 pt apart", detail);
    }

    // --- N.5.11: the toast's lifetime, and the HUD-style statusbar routed through it ----------
    {
        GLW::Toast t;
        t.show("Can't place a sign under the block", 2.0f);
        const bool shown = t.visible() && t.rect().size.width > 0.0f;
        const float w1 = t.rect().size.width;
        t.update(1.5f);
        t.show("Can't place a sign under the block", 2.0f);   // same text: lifetime reset only
        t.update(1.5f);
        const bool refreshed = t.visible();
        t.show("World Saved", 2.0f);
        const float w2 = t.rect().size.width;                 // shrink-wrapped: shorter text, narrower
        t.update(2.5f);
        const bool expired = !t.visible() && t.text().empty();
        t.show("Loading", 1000.0f);
        t.update(5000.0f);
        const bool sticky = t.visible();
        t.clear();
        statusbar sb(CGRectMake(0, 0, 0, 0));
        sb.useToast();
        sb.setStatus("World Saved", 1.0f);
        const bool sbShown = sb.current() != nullptr;
        sb.update(2.0f);
        const bool sbGone = sb.current() == nullptr;
        sb.setStatus("World Saved", 1.0f);                  // same text after expiry re-shows
        const bool sbAgain = sb.current() != nullptr;
        std::snprintf(detail, sizeof(detail), "shown=%d w %.1f>%.1f refreshed=%d expired=%d sticky=%d "
                      "sb %d/%d/%d", shown, w1, w2, refreshed, expired, sticky, sbShown, sbGone, sbAgain);
        check(shown && w1 > w2 && w2 > 0.0f && refreshed && expired && sticky && sbShown && sbGone &&
              sbAgain, "Toast shows, refreshes on the same text, expires, honours >=1000 s, "
              "shrink-wraps; statusbar::useToast() routes through it", detail);
    }

    // --- the settings screen, through real pointer events -------------------------------------
    eden_settings_menu_open_now();
    tick(10);
    SettingsMenu* sm = (World::getWorld && World::getWorld->menu) ? World::getWorld->menu->settings : nullptr;
    if (!sm) { check(false, "the settings screen exists", ""); return 1; }
    {   // U.3: seven tabs, every settings row on exactly one of them
        int rows = 0, shown = 0;
        for (int t = 0; t < sm->tabCount(); ++t) rows += sm->tabRowCount(t);
        // SX.6: on the title screen the This world rows (scope 1) are out, their placeholder heading (2) in
        for (int i = 0; i < eden_settings_count(); ++i) if (!eden_settings_native_hidden(i) && eden_settings_scope(i) != 1) shown++;
        std::snprintf(detail, sizeof(detail), "%d tabs, %d rows on them, %d rows shown", sm->tabCount(), rows, shown);
        check(sm->tabCount() == 11 && sm->railTabCount() == 7 && rows == shown && sm->tabRowCount(3) == 0 &&
              sm->rowHint("world_time") == nullptr && sm->rowHint("heading_world_none") != nullptr,
              "settings has 7 rail tabs + 4 sub-pages, every native row in scope on one (no world: This world placeholder)", detail);
    }
    {   // SX.1: a sub-page's titlebar Back and Escape go up to the parent tab; on a tab they close the screen
        const int rail = sm->railTabCount();
        CGRect openR;
        bool ok = sm->showRow("online_sources_open", &openR);
        if (ok) ui_tap_rect(openR);
        tick(2);
        const int onPage = sm->currentTab();
        ui_tap_rect(sm->backRect());
        tick(2);
        const int afterBack = sm->currentTab();
        const bool openAfterBack = eden_settings_menu_open() != 0;
        if (ok) ui_tap_rect(openR);
        tick(2);
        const int onPage2 = sm->currentTab();
        eden_settings_menu_back();   // Escape
        tick(2);
        const int afterEsc = sm->currentTab();
        const bool openAfterEsc = eden_settings_menu_open() != 0;
        eden_settings_menu_back();   // Escape on a tab closes
        tick(2);
        const bool closed = eden_settings_menu_open() == 0;
        std::snprintf(detail, sizeof(detail), "page=%d back->%d open=%d page=%d esc->%d open=%d closed=%d",
                      onPage, afterBack, (int)openAfterBack, onPage2, afterEsc, (int)openAfterEsc, (int)closed);
        check(ok && onPage >= rail && afterBack == 5 && openAfterBack && onPage2 >= rail && afterEsc == 5 && openAfterEsc && closed,
              "Online sources page: titlebar Back and Escape go up to Experiments, Escape on a tab closes", detail);
        eden_settings_menu_open_now();
        tick(2);
    }
    {   // SX.7: Input mode flipped inside the panel (Touch <-> Keyboard+Mouse) never softlocks it: Back/Escape still leave
        const int iIn = settings_index("input_mode"), iSc = settings_index("ui_scale");
        const float in0 = eden_settings_get(iIn), sc0 = eden_settings_get(iSc);
        int okBack = 0, okEsc = 0;
        const float modes[3] = {1.0f, 2.0f, 0.0f};
        for (int k = 0; k < 3; ++k) {
            eden_settings_menu_open_now();
            tick(2);
            eden_settings_set(iIn, modes[k]);
            eden_settings_set(iSc, (float)(k + 1));
            tick(3);
            CGRect rr;
            const bool rowsOk = sm->showRow("input_mode", &rr) || true;
            (void)rowsOk;
            if (k == 0) { ui_tap_rect(sm->backRect()); tick(3); if (eden_settings_menu_open() == 0) ++okBack; }
            else { eden_settings_menu_back(); tick(3); if (eden_settings_menu_open() == 0) ++okEsc; }
        }
        eden_settings_set(iIn, in0);
        eden_settings_set(iSc, sc0);
        tick(2);
        std::snprintf(detail, sizeof(detail), "back-closed %d esc-closed %d", okBack, okEsc);
        check(okBack == 1 && okEsc == 2, "SX.7: flipping Input mode / UI scale in the panel never softlocks it (Back and Escape still close)", detail);
        eden_settings_menu_open_now();
        tick(2);
    }
    {   // U.4: the Keys tab. A key button arms a capture, any tap cancels it, Defaults resets.
        // Every binding is saved first and put back after: Defaults resets them ALL.
        std::vector<int> saved;
        for (int i = 0; i < eden_keybind_count(); ++i) saved.push_back(eden_keybind_get(i));
        const int mi = eden_keybind_index("blockPicker");
        CGRect kr;
        int armed = -1, cancelled = -1, rebound = 0, restored = 0;
        const bool found = mi >= 0 && sm->keyRect(mi, &kr);
        if (found) {
            tick(2);
            ui_tap_rect(kr);
            armed = eden_keybind_capture_active();
            ui_tap_rect(kr);
            cancelled = eden_keybind_capture_active();
            eden_keybind_set(mi, (int)SDL_SCANCODE_T);
            rebound = eden_keybind_get(mi);
            ui_tap_rect(sm->defaultsRect());
            restored = eden_keybind_get(mi);
        }
        std::snprintf(detail, sizeof(detail), "found=%d armed=%d cancelled=%d rebound=%d restored=%d (default %d)",
                      (int)found, armed, cancelled, rebound, restored, found ? eden_keybind_default(mi) : -1);
        check(found && armed == mi && cancelled < 0 && rebound == (int)SDL_SCANCODE_T &&
              restored == eden_keybind_default(mi),
              "Keys tab: a key button arms a capture, a tap cancels, Defaults resets", detail);
        for (int i = 0; i < (int)saved.size(); ++i) eden_keybind_set(i, saved[i]);
        sm->resetView();
        tick(2);
    }

    const int iHealth = settings_index("health");
    const int iVol    = settings_index("music_volume");
    // The first ENUM row this build shows with few enough options for segments.
    const char* modeKey = nullptr;
    for (int i = 0; i < eden_settings_count() && !modeKey; ++i)
        if (eden_settings_kind(i) == 2 && eden_settings_enum_count(i) <= 3 && sm->showRow(eden_settings_key(i), nullptr)) modeKey = eden_settings_key(i);
    const int iMode   = modeKey ? settings_index(modeKey) : -1;
    const float health0 = eden_settings_get(iHealth), vol0 = eden_settings_get(iVol);
    const float mode0 = iMode >= 0 ? eden_settings_get(iMode) : 0.0f;
    CGRect r;

    {   // B.8: presets drive render_radius, render_scale and atmosphere (iOS too since FT.16); a hand edit drops to
        // Custom. SIM.T3: view_distance is gone (merged into render_radius); Low is radius 5 (index 1).
        const int iP = settings_index("graphics_preset"), iD = settings_index("render_radius"),
                  iS = settings_index("render_scale"),                                          // B.5b-2, X.17
                  iH = settings_index("horizon");                                               // RD.7f
        const float h0 = iH >= 0 ? eden_settings_get(iH) : 0.0f;
        const float p0 = iP >= 0 ? eden_settings_get(iP) : 0.0f,
                    d0 = iD >= 0 ? eden_settings_get(iD) : 0.0f, s0 = iS >= 0 ? eden_settings_get(iS) : 0.0f;
#if defined(EDEN_PLATFORM_MOBILE)
        const float highD = 6.0f;                              // radius 10 (P.4 decision 6)
        const float lowS = 0.0f;                               // Low is 50% on a phone (FT.16)
        const float defD = 5.0f;                               // Default: radius 9
#else
        const float highD = 8.0f;                              // radius 16 (kRenderRadius[8])
        const float lowS = 1.0f;                               // 75%
        const float defD = 7.0f;                               // Default: radius 12 (RD.4)
#endif
        bool ok = iP >= 0 && iD >= 0 && iS >= 0 && iH >= 0 && settings_index("view_distance") < 0;
        // The horizon is an experiment: no preset touches it, and turning it on leaves the preset alone.
        auto horizonIs = [&](float v) { return eden_settings_get(iH) == v && (float)horizon::g_mode == v; };
        if (ok) {
            eden_settings_set(iP, 1.0f);                       // Low
            ok = eden_settings_get(iD) == 1.0f && eden_settings_get(iS) == lowS && eden_settings_get(iP) == 1.0f && horizonIs(h0);
            eden_settings_set(iP, 3.0f);                       // High: the larger window
            ok = ok && eden_settings_get(iD) == highD && eden_settings_get(iP) == 3.0f && horizonIs(h0);
            eden_settings_set(iP, 2.0f);                       // Default restores the default radius
            ok = ok && eden_settings_get(iD) == defD && eden_settings_get(iP) == 2.0f && horizonIs(h0);
            eden_settings_set(iH, 2.0f);
            ok = ok && eden_settings_get(iP) == 2.0f && horizonIs(2.0f);
            eden_settings_set(iD, 2.0f);                       // the radius by hand -> Custom
            ok = ok && eden_settings_get(iP) == 0.0f;
            eden_settings_set(iD, d0); eden_settings_set(iS, s0); eden_settings_set(iH, h0); eden_settings_set(iP, p0);
        }
        check(ok, "graphics presets set their knobs; a hand edit becomes Custom", "");
    }

    if (sm->showRow("health", &r)) {
        tick(2);
        ui_tap(r.origin.x + r.size.width * 0.5f, r.origin.y + r.size.height * 0.5f);
        const float after = eden_settings_get(iHealth);
        ui_tap(r.origin.x + r.size.width * 0.5f, r.origin.y + r.size.height * 0.5f);
        std::snprintf(detail, sizeof(detail), "%.0f -> %.0f -> %.0f", health0, after, eden_settings_get(iHealth));
        check(after != health0 && eden_settings_get(iHealth) == health0, "tapping a Toggle flips its setting, twice restores", detail);
    } else check(false, "the health row is shown", "");

    if (sm->showRow("music_volume", &r)) {
        tick(2);
        const float cy = r.origin.y + r.size.height * 0.5f;
        ui_pointer(0, r.origin.x + 1.0f, cy); tick(3);
        const float atLeft = eden_settings_get(iVol);
        ui_pointer(1, r.origin.x + r.size.width - 1.0f, cy + 60.0f); tick(3);   // off the track, vertically
        const float atRight = eden_settings_get(iVol);
        ui_pointer(1, r.origin.x + r.size.width * 0.5f, cy); tick(3);
        const float atMid = eden_settings_get(iVol);
        ui_pointer(2, r.origin.x + r.size.width * 0.5f, cy); tick(3);
        std::snprintf(detail, sizeof(detail), "left %.2f right %.2f mid %.2f (was %.2f)", atLeft, atRight, atMid, vol0);
        check(atLeft == 0.0f && atRight == 1.0f && std::fabs(atMid - 0.5f) <= 0.051f,
              "dragging a Slider writes the setting live, and keeps tracking off the track", detail);
    } else check(false, "the music volume row is shown", "");

    if (modeKey && sm->showRow(modeKey, &r)) {
        tick(2);
        const int n = eden_settings_enum_count(iMode);
        const int want = ((int)mode0 + 1) % (n > 0 ? n : 1);
        ui_tap(r.origin.x + r.size.width * (want + 0.5f) / n, r.origin.y + r.size.height * 0.5f);
        std::snprintf(detail, sizeof(detail), "%s: %.0f -> %.0f of %d", modeKey, mode0, eden_settings_get(iMode), n);
        check((int)eden_settings_get(iMode) == want && !sm->choiceOpen(), "a segment picks a short enum's option", detail);
    } else check(false, "an enum row is shown", "");

    {   // UI.24: a long enum's -> row opens its radio page; a radio sets it; Escape goes back up, not out
        const int iC = settings_index("camera_view");
        const float c0 = eden_settings_get(iC);
        const int want = c0 == 1.0f ? 2 : 1;
        bool ok = sm->showRow("camera_view", &r);
        const int tab = sm->currentTab();
        if (ok) { tick(2); ui_tap_rect(r); tick(2); }
        const bool opened = sm->choiceOpen();
        CGRect o;
        if (sm->choiceRect(want, &o)) { tick(2); ui_tap_rect(o); tick(2); }
        const float got = eden_settings_get(iC);
        const bool stayed = sm->choiceOpen();
        eden_settings_menu_back();
        tick(2);
        std::snprintf(detail, sizeof(detail), "open=%d %.0f -> %.0f (want %d) stayed=%d back open=%d tab %d->%d",
                      (int)opened, c0, got, want, (int)stayed, (int)sm->choiceOpen(), tab, sm->currentTab());
        check(ok && opened && (int)got == want && stayed && !sm->choiceOpen() && sm->currentTab() == tab &&
              eden_settings_menu_open() != 0, "a long enum opens a radio page, a radio sets it, Escape goes back up", detail);
        eden_settings_set(iC, c0);
    }

    {   // A list of sizes is a notched slider: dragging moves the thumb, letting go sets the choice.
        const int iR = settings_index("render_radius");
        const float r0 = eden_settings_get(iR);
        const int last = eden_settings_enum_count(iR) - 1;
        const bool ok = sm->showRow("render_radius", &r);
        float held = -1.0f, up = -1.0f;
        if (ok) {
            tick(2);
            const float cy = r.origin.y + r.size.height * 0.5f;
            ui_pointer(0, r.origin.x + 1.0f, cy); tick(3);
            ui_pointer(1, r.origin.x + r.size.width - 1.0f, cy); tick(3);
            held = eden_settings_get(iR);
            ui_pointer(2, r.origin.x + r.size.width - 1.0f, cy); tick(3);
            up = eden_settings_get(iR);
        }
        std::snprintf(detail, sizeof(detail), "was %.0f held %.0f released %.0f (last %d)", r0, held, up, last);
        check(ok && held == r0 && up == (float)last && !sm->choiceOpen(), "a notched slider sets its choice on release", detail);
        eden_settings_set(iR, r0);
    }

    eden_settings_set(iHealth, health0);
    eden_settings_set(iVol, vol0);
    if (iMode >= 0) eden_settings_set(iMode, mode0);
    eden_settings_menu_close();
    tick(10);
    {   // RD.8: no world open, no "reopen" popup
        const int iR = settings_index("render_radius");
        const float r0 = eden_settings_get(iR);
        const char* e = getenv("EDEN_WINDOW_RADIUS");
        const std::string pin = e ? e : "";
        eden_setenv("EDEN_WINDOW_RADIUS", "");
        eden_settings_menu_open_now();
        tick(3);
        eden_settings_set(iR, (float)(eden_settings_enum_count(iR) - 1));
        eden_settings_menu_close();
        check(!GLDialog::active(), "RD.8: raising Render distance on the main menu says nothing", "");
        eden_settings_set(iR, r0);
        eden_setenv("EDEN_WINDOW_RADIUS", pin.c_str());
        tick(3);
    }

    if (run_menu_selftest() != 0) return 1;

    // --- the text field: typing, UTF-8 backspace, the byte cap, Return, Escape -----------------
    {
        static const char* const kBtn[] = { "OK", "Cancel" };
        check(GLDialog::textEntryAvailable(), "native reports GL text entry", "");
        g_promptChosen = -2;
        GLDialog::prompt("Selftest", NULL, "abc", 8, kBtn, 2, ui_prompt_cb);
        tick(2);
        check(eden_text_input_active() == 1, "focusing the field starts platform text input", "");
        push_text("d\xC3\xA9");             // "dé": é is two bytes
        tick(2);
        push_tap_key(SDL_SCANCODE_BACKSPACE);
        tick(2);
        push_text("xyz12345");
        push_tap_key(SDL_SCANCODE_W);       // must reach the field's queue (nothing), not the game
        tick(2);
        push_tap_key(SDL_SCANCODE_RETURN);
        tick(3);
        std::snprintf(detail, sizeof(detail), "chosen %d text \"%s\" active %d dialog %d",
                      g_promptChosen, g_promptText.c_str(), eden_text_input_active(), GLDialog::active() ? 1 : 0);
        check(g_promptChosen == 0 && g_promptText == "abcdxyz1" && eden_text_input_active() == 0 && !GLDialog::active(),
              "type + backspace (a whole UTF-8 char) + 8-byte cap + Return commits", detail);

        push_text("late");
        tick(2);
        char sink[16];
        check(eden_text_input_take(sink, sizeof(sink)) == 0, "text typed with no field focused is dropped", "");

        g_promptChosen = -2;
        GLDialog::prompt("Selftest", NULL, "keep", 8, kBtn, 2, ui_prompt_cb);
        tick(2);
        push_text("zz");
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(3);
        std::snprintf(detail, sizeof(detail), "chosen %d text \"%s\" in_menu %d", g_promptChosen,
                      g_promptText.c_str(), eden_hud_in_menu());
        check(g_promptChosen == 1 && !GLDialog::active(), "Escape picks the LAST button (Cancel) and closes", detail);
    }

    // --- rename a world that exists on disk -------------------------------------------------
    // Play it once so there is a file (a created-but-never-played world has none), go back to the
    // menu, rename through the real button -> screen -> save path, then check the file: ONLY
    // WorldFileHeader::name may differ, and the world must still load under its new name.
    // H.15: the button is Properties (World Properties, Classes/WorldPropertiesMenu.h), whose World
    // tab holds the name; a name-only change saves with no dialog. (N.4.5 opened a prompt here.)
    const char* name = g_opt.world.empty() ? "ui-selftest" : g_opt.world.c_str();
    if (!open_world(name, g_opt.height)) return 1;
    tick(60);
    if (sx6_this_world_leg(name) != 0) return 1;
    rd8_leg();
    if (!quit_to_menu()) return 1;
    tick(30);
    check(!World::getWorld->menu->showhome, "Quit to Menu lands on My Worlds, not the home screen", "");   // I.7
    int idx = -1;
    for (int i = 0; i < eden_menu_world_count(); ++i)
        if (std::strcmp(eden_menu_world_name(i), name) == 0) idx = i;
    check(idx >= 0, "the played world is listed", name);
    if (idx < 0) return 1;
    eden_menu_select(idx);
    tick(5);
    const std::string file = std::string(eden_platform_documents_root()) + "/" + eden_menu_world_file(idx);
    std::vector<unsigned char> before, after;
    check(read_file(file, &before) && before.size() > sizeof(WorldFileHeader), "the world has a file", file.c_str());

    Menu* menu = World::getWorld->menu;
    const bool offered = menu->propertiesOffered();
    check(offered, "the menu offers Properties for the selected world (Rename's slot)", "");
    ui_tap_rect(menu->controlRect("properties"));
    tick(3);
    WorldPropertiesMenu* wp = menu->props;
    std::snprintf(detail, sizeof(detail), "showprops %d open %d dialog %d save %d", menu->showprops ? 1 : 0,
                  wp->isOpen() ? 1 : 0, GLDialog::active() ? 1 : 0, wp->saveEnabled() ? 1 : 0);
    check(menu->showprops && wp->isOpen() && !GLDialog::active() && !wp->saveEnabled(),
          "Properties opens World Properties (no prompt), Save disabled until something changes", detail);
    std::snprintf(detail, sizeof(detail), "name \"%s\" height \"%s\"", wp->text("name"), wp->value("height"));
    check(std::strcmp(wp->text("name"), name) == 0 && wp->rowVisible("photo") && !wp->rowVisible("seed"),
          "the World tab shows the photo row and the name, and no seed for a Normal world", detail);
    ui_tap_rect(wp->tabRect(WorldPropertiesMenu::TAB_TERRAIN));
    tick(2);
    std::snprintf(detail, sizeof(detail), "tab %d type \"%s\" hills %d", wp->tab(), wp->value("type"),
                  wp->rowVisible("hills") ? 1 : 0);
    check(wp->tab() == WorldPropertiesMenu::TAB_TERRAIN && wp->rowVisible("type") && !wp->rowEditable("type") &&
          !wp->rowVisible("hills"), "a Normal world's Terrain tab is its type only", detail);
    ui_tap_rect(wp->tabRect(WorldPropertiesMenu::TAB_WORLD));
    tick(2);
    ui_tap_rect(wp->controlRect("name"));
    tick(2);
    check(wp->focused("name") && eden_text_input_active() == 1, "tapping the name field focuses it", "");
    for (int i = 0; i < 64; ++i) push_tap_key(SDL_SCANCODE_BACKSPACE);
    tick(2);
    push_text("Renamed \xC3\x9C");          // "Renamed Ü"
    tick(2);
    check(wp->saveEnabled() && !wp->terrainChanged(), "a new name enables Save (a name-only change)", "");
    push_tap_key(SDL_SCANCODE_RETURN);       // Return in the field is Save
    tick(5);
    std::snprintf(detail, sizeof(detail), "open %d dialog %d result %d", wp->isOpen() ? 1 : 0,
                  GLDialog::active() ? 1 : 0, wp->lastResult());
    check(!wp->isOpen() && !menu->showprops && !GLDialog::active() && wp->lastResult() == WP_WROTE_NAME,
          "a name-only save raises no dialog and closes the screen", detail);
    const char* want = "Renamed";   // FT.3: the "Ü" is filtered and the trailing space trimmed
    const std::string listed = eden_menu_world_name(idx);   // copy: one static buffer per accessor family
    std::string onDisk = World::getWorld->fm->getName(eden_menu_world_file(idx));
    std::snprintf(detail, sizeof(detail), "listed \"%s\" on disk \"%s\"", listed.c_str(), onDisk.c_str());
    check(listed == want && onDisk == want, "the rename reaches the list and the file header", detail);

    read_file(file, &after);
    // S.8: the world is an `.emod` -- append-only, so a rename appends a new WORLD_HEADER record and no
    // byte already written moves (the `.eden` form rewrote the 50 name bytes in place).
    size_t diffPrefix = 0;
    for (size_t i = 0; i < before.size() && i < after.size(); ++i)
        if (before[i] != after[i]) diffPrefix++;
    std::snprintf(detail, sizeof(detail), "size %zu -> %zu, %zu earlier bytes changed",
                  before.size(), after.size(), diffPrefix);
    check(after.size() > before.size() && diffPrefix == 0,
          "the rename only appended to the file", detail);
    {
        // H.15: Escape over the screen is Back (discards).
        ui_tap_rect(menu->controlRect("properties"));
        tick(3);
        const bool opened = menu->showprops;
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(3);
        std::vector<unsigned char> again;
        read_file(file, &again);
        std::snprintf(detail, sizeof(detail), "opened %d showprops %d bytes %zu -> %zu", opened ? 1 : 0,
                      menu->showprops ? 1 : 0, after.size(), again.size());
        check(opened && !menu->showprops && again.size() == after.size(), "Escape closes Properties and writes nothing", detail);
    }
    {
        // UX.9: Back on a dirty form asks; a clean one does not.
        ui_tap_rect(menu->controlRect("properties"));
        tick(3);
        WorldPropertiesMenu* w = menu->props;
        ui_tap_rect(w->controlRect("back"));
        tick(3);
        check(!w->isOpen() && !GLDialog::active(), "UX.9: Back on a clean Properties closes at once", "");

        ui_tap_rect(menu->controlRect("properties"));
        tick(3);
        ui_tap_rect(w->controlRect("name"));
        tick(2);
        push_text("x");
        tick(2);
        CGRect b;
        const bool dirty = w->saveEnabled();
        ui_tap_rect(w->controlRect("back"));
        tick(3);
        check(dirty && w->isOpen() && GLDialog::active(), "UX.9: Back on a dirty Properties asks 'Discard changes?'", "");
        push_tap_key(SDL_SCANCODE_ESCAPE);   // Escape in the dialog = Keep editing
        tick(3);
        check(w->isOpen() && !GLDialog::active() && w->saveEnabled(), "UX.9: Escape in the dialog keeps editing (edits kept)", "");
        ui_tap_rect(w->controlRect("back"));
        tick(3);
        const bool askAgain = GLDialog::active() && GLDialog::buttonRect(1, &b);
        if (askAgain) ui_tap_rect(b);
        tick(3);
        check(askAgain && w->isOpen() && w->saveEnabled(), "UX.9: Keep editing stays on the form", "");
        ui_tap_rect(w->controlRect("back"));
        tick(3);
        const bool askThird = GLDialog::active() && GLDialog::buttonRect(0, &b);
        if (askThird) ui_tap_rect(b);
        tick(3);
        std::vector<unsigned char> fin;
        read_file(file, &fin);
        check(askThird && !w->isOpen() && !menu->showprops && fin.size() == after.size(),
              "UX.9: Discard closes Properties and writes nothing", "");
    }

    const bool reopened = open_world(want, g_opt.height);
    check(reopened, "the renamed world loads under its new name", "");

    // --- Stage 5.5: the kit pause menu --------------------------------------------------------
    // Real taps at the rects the Hud laid out: Settings opens the GL SettingsMenu as an in-game
    // modal, its own Back returns to the pause menu (not to gameplay, not to the title screen),
    // and Resume closes the menu.
    if (reopened) {
        Hud* hud = World::getWorld->hud;
        tick(30);
        if (!eden_hud_in_menu()) tap_hud(0);
        tick(10);
        check(eden_hud_in_menu() == 1, "Escape's HUD button opens the pause menu", "");
        const Button rs = hud->rsettings;
        ui_tap(rs.origin.x + rs.size.width * 0.5f, rs.origin.y + rs.size.height * 0.5f);
        tick(5);
        std::snprintf(detail, sizeof(detail), "showsettings=%d game_mode=%d", (int)menu->showsettings,
                      World::getWorld->game_mode);
        check(menu->showsettings && World::getWorld->game_mode == GAME_MODE_PLAY,
              "pause menu -> Settings opens the settings screen over the world", detail);
        const CGRect bk = menu->settings->backRect();
        ui_tap(bk.origin.x + bk.size.width * 0.5f, bk.origin.y + bk.size.height * 0.5f);
        tick(5);
        std::snprintf(detail, sizeof(detail), "showsettings=%d in_menu=%d", (int)menu->showsettings,
                      eden_hud_in_menu());
        check(!menu->showsettings && eden_hud_in_menu() == 1, "Settings' Back returns to the pause menu", detail);
        // U.3: Escape over in-game Settings is its Back (it used to be swallowed). U.4: on the Keys
        // tab with a capture armed, the first Escape only cancels the capture.
        ui_tap(rs.origin.x + rs.size.width * 0.5f, rs.origin.y + rs.size.height * 0.5f);
        tick(5);
        const int miPick = eden_keybind_index("blockPicker");
        const int pick0 = eden_keybind_get(miPick);
        CGRect kr;
        if (menu->settings->keyRect(miPick, &kr)) ui_tap_rect(kr);
        tick(2);
        const int armed = eden_keybind_capture_active();
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(5);
        const bool stillSettings = menu->showsettings && eden_keybind_capture_active() < 0 &&
                                   eden_keybind_get(miPick) == pick0;
        push_tap_key(SDL_SCANCODE_ESCAPE);
        tick(5);
        std::snprintf(detail, sizeof(detail), "armed=%d; after 1st Esc settings+uncaptured=%d; after 2nd "
                      "showsettings=%d in_menu=%d", armed, (int)stillSettings, (int)menu->showsettings,
                      eden_hud_in_menu());
        check(armed == miPick && stillSettings && !menu->showsettings && eden_hud_in_menu() == 1,
              "Escape steps back capture -> Settings -> the pause menu", detail);
        // --- the Debug menu (Classes/DebugMenu.h): Experiments > Debug menu adds the pause button -------
        {
            check(hud->rdebug.size.width <= 0, "the pause menu has no Debug button by default", "");
            ::DEV_TOOLS_ALLOWED = true;
            tick(2);   // the pause column re-lays itself out every frame
            const Button rd = hud->rdebug;
            check(rd.size.width > 0, "Experiments > Debug menu adds Debug to the pause menu", "");
            ui_tap(rd.origin.x + rd.size.width * 0.5f, rd.origin.y + rd.size.height * 0.5f);
            tick(3);
            check(GLDialog::active() && eden_hud_in_menu() == 0, "Debug opens its dialog in place of the pause menu", "");
            CGRect b;
            if (GLDialog::buttonRect(0, &b)) ui_tap_rect(b);   // Screenshot
            tick(3);
            if (GLDialog::buttonRect(0, &b)) ui_tap_rect(b);   // Shot now
            tick(12);
            int fw = 0, fh = 0;
            R::drawableSize(fw, fh);
            const std::string shot = DebugMenu::lastShot();
            std::snprintf(detail, sizeof(detail), "drawable %dx%d shot '%s' dialog=%d mode=%d", fw, fh, shot.c_str(),
                          (int)GLDialog::active(), hud->mode);
            check(!GLDialog::active() && hud->mode != MODE_CAMERA, "Shot now closes the dialog and returns to play", detail);
            if (fw > 0 && fh > 0)
                check(!shot.empty() && eden_fs_size(shot) > 0 && shot.find("/Screenshots/") != std::string::npos,
                      "Shot now writes a PNG to Documents/Screenshots", detail);
            ::DEV_TOOLS_ALLOWED = false;
            tap_hud(0);
            tick(10);
            check(eden_hud_in_menu() == 1 && hud->rdebug.size.width <= 0, "back in the pause menu, Debug gone with the toggle off", "");
        }
        // --- C.3: the Console over the running world --------------------------------------------
        {
            ConsoleMenu* cm = menu->console;
            const Button* pm[6] = { &hud->rresume, &hud->rsave, &hud->rhome, &hud->rcam, &hud->rsettings,
                                    &hud->rexit };
            bool allIn = true;
            for (const Button* b : pm)
                if (b->size.width <= 0 || b->origin.x < 0 || b->origin.y < 0 ||
                    b->origin.x + b->size.width > SCREEN_WIDTH || b->origin.y + b->size.height > SCREEN_HEIGHT) allIn = false;
            std::snprintf(detail, sizeof(detail), "screen %.0fx%.0f console button y=%.0f h=%.0f", SCREEN_WIDTH, SCREEN_HEIGHT,
                          hud->rcons.origin.y, hud->rcons.size.height);
            check(allIn, "the pause menu's six buttons all fit on the screen", detail);
            {   // the HUD console button: resume play, enable the developer-console setting, tap it
                const Button rr = hud->rresume;
                ui_tap(rr.origin.x + rr.size.width * 0.5f, rr.origin.y + rr.size.height * 0.5f);
                tick(3);
                ::DEV_TOOLS_ALLOWED = true;
            }
            const Button rc = hud->rcons;
            ui_tap(rc.origin.x + rc.size.width * 0.5f, rc.origin.y + rc.size.height * 0.5f);
            tick(5);
            std::snprintf(detail, sizeof(detail), "showconsole=%d open=%d in_menu=%d game_mode=%d", (int)menu->showconsole,
                          cm->isOpen() ? 1 : 0, eden_hud_in_menu(), World::getWorld->game_mode);
            check(menu->showconsole && cm->isOpen() && eden_hud_in_menu() == 0 && World::getWorld->game_mode == GAME_MODE_PLAY,
                  "HUD console button (Allow developer console on) opens the Console over the world", detail);
            check(cm->inputFocused() && eden_text_input_active() == 1, "the Console's input is focused on open", "");
            check(eden_ui_wants_cursor() == 1, "the Console releases the mouse", "");

            push_text("echo hello world");
            tick(2);
            push_tap_key(SDL_SCANCODE_RETURN);
            tick(3);
            bool echoed = false, printed = false;
            for (const Console::Line& l : Console::scrollback()) {
                if (l.kind == Console::ECHO && l.text == "> echo hello world") echoed = true;
                if (l.kind != Console::ECHO && l.text == "hello world") printed = true;
            }
            check(echoed && printed && cm->input().empty() && cm->inputFocused(),
                  "Return runs the line: echoed, answered, the field cleared and still focused", "");
            check(cm->visibleLines() >= 2 && cm->following(), "the scrollback shows both lines and follows the bottom", "");

            ui_tap_rect(cm->controlRect("up"));
            tick(3);
            check(cm->input() == "echo hello world", "Up recalls the last line", cm->input().c_str());
            ui_tap_rect(cm->controlRect("down"));
            tick(3);
            check(cm->input().empty(), "Down returns to the (empty) draft", cm->input().c_str());

            cm->setInput("vid");
            ui_tap_rect(cm->controlRect("tab"));
            tick(3);
            check(cm->input().compare(0, 6, "video.") == 0, "Tab completes a variable to its group", cm->input().c_str());
            cm->setInput("");

            ui_tap_rect(cm->tabRect(ConsoleMenu::TAB_VARIABLES));
            tick(5);
            std::snprintf(detail, sizeof(detail), "tab %d rows %d (cvars %zu)", cm->tab(), cm->varRows(), Console::cvarCount());
            check(cm->tab() == ConsoleMenu::TAB_VARIABLES && cm->varRows() == (int)Console::cvarCount() && cm->varRows() > 40,
                  "the Variables tab lists every variable", detail);
            // Every cvar's name pointer still names it (C.3 found them dangling once: a vector of records
            // with std::string members moved them, and the short names live inside the string object).
            int badName = 0;
            for (size_t i = 0; i < Console::cvarCount(); ++i)
                if (Console::cvarIndex(Console::cvarAt(i)->name) != (int)i) badName++;
            check(badName == 0, "every variable's name pointer is stable", "");
            ui_tap_rect(cm->tabRect(ConsoleMenu::TAB_HELP));
            tick(5);
            std::snprintf(detail, sizeof(detail), "tab %d rows %d", cm->tab(), cm->helpRows());
            check(cm->tab() == ConsoleMenu::TAB_HELP && cm->helpRows() >= 30, "the Help tab lists the verbs", detail);
            ui_tap_rect(cm->tabRect(ConsoleMenu::TAB_CONSOLE));
            tick(5);
            check(cm->tab() == ConsoleMenu::TAB_CONSOLE && cm->inputFocused(), "back on the Console tab the input is focused again", "");

            // The strip: collapse, run a line from it, expand.
            ui_tap_rect(cm->controlRect("collapse"));
            tick(5);
            check(cm->collapsed(), "Collapse docks the strip", "");
            const CGRect sp = cm->controlRect("panel");
            check(sp.origin.y + sp.size.height > SCREEN_HEIGHT * 0.6f, "the strip sits at the top so the world shows below", "");
            cm->setInput("echo from the strip");
            ui_tap_rect(cm->controlRect("run"));
            tick(3);
            bool strip = false;
            for (const Console::Line& l : Console::scrollback()) if (l.text == "from the strip") strip = true;
            check(strip && cm->visibleLines() >= 1, "Run works from the strip", "");
            ui_tap_rect(cm->controlRect("collapse"));
            tick(3);
            check(!cm->collapsed(), "Expand restores the full panel", "");

            // FT.6: a keep-visible panel taller than the room above a keyboard is clamped around the field, so
            // iOS's slide-up (area bottom to keyboard top) cannot lift the field off the screen.
            {
                const float H = SCREEN_HEIGHT, fh = 34.0f, fy = H * 0.7f;       // a field near the top
                float ky = H * 0.05f, kh = H * 0.9f;                            // a panel nearly the screen
                eden_text_input_clamp_keep(fy, fh, &ky, &kh);
                std::snprintf(detail, sizeof(detail), "field %.0f..%.0f keep %.0f..%.0f cap %.0f", fy, fy + fh, ky, ky + kh, H * 0.38f);
                check(kh <= H * 0.38f + 0.5f && ky <= fy + 0.5f && ky + kh >= fy + fh - 0.5f,
                      "FT.6: a tall keep-visible panel is clamped and still holds the field", detail);
                float ky2 = fy - 20.0f, kh2 = fh + 40.0f;
                eden_text_input_clamp_keep(fy, fh, &ky2, &kh2);
                check(ky2 == fy - 20.0f && kh2 == fh + 40.0f, "FT.6: a small keep-visible rect is left alone", "");
                // Android's lift, y down, a 1080-high window and a 600 px keyboard: enough for the area, nothing when
                // it is clear already, never past the field's top, nothing without a keyboard.
                const float a = eden_text_input_lift(500, 700, 1080, 600), b = eden_text_input_lift(100, 400, 1080, 600),
                            c = eden_text_input_lift(200, 900, 1080, 600), d = eden_text_input_lift(500, 700, 1080, 0);
                std::snprintf(detail, sizeof(detail), "%.0f %.0f %.0f %.0f", a, b, c, d);
                check(a == 220 && b == 0 && c == 200 && d == 0, "the lift above an on-screen keyboard", detail);
            }

            // FT.5: on touch the full layout's titlebar hit boxes (touch-floor tall) must not outlive it, or
            // the strip's Menu (and Back, same code) are dead while Run works. Touch forced for this leg only.
            {
                const int iIn = settings_index("input_mode");
                const float inPrev = iIn >= 0 ? eden_settings_get(iIn) : 0.0f;
                eden_test_force_touch_input();
                tick(3);                                            // the full layout, touch hit boxes set
                ui_tap_rect(cm->controlRect("collapse"));
                tick(3);
                check(cm->collapsed(), "touch: Collapse docks the strip", "");
                ui_tap_rect(cm->controlRect("collapse"));           // Menu, in the strip
                tick(3);
                check(!cm->collapsed(), "touch: the strip's Menu works after the full layout", "");

                // MPR.2: with a phone keyboard up the bar's Menu has to lower it, or the panel it opens has no
                // room and stays a bar. FT.5 above missed this: a desktop reports no keyboard unless faked.
                const float phoneKb = SCREEN_HEIGHT * 0.62f;
                auto fullPanel = [&]() { return !cm->collapsed() && !cm->autoStrip() && cm->railShown() && !cm->inputFocused(); };
                auto barUp = [&]() {                                // the collapsed bar over the keyboard
                    eden_native_debug_set_keyboard_top(0.0f);
                    cm->setCollapsed(true);
                    tick(3);
                    ui_tap_rect(cm->controlRect("input"));
                    eden_native_debug_set_keyboard_top(phoneKb);
                    tick(3);
                };
                auto state = [&]() {
                    std::snprintf(detail, sizeof(detail), "tab %d collapsed %d auto %d rail %d focus %d", cm->tab(),
                                  cm->collapsed(), cm->autoStrip(), cm->railShown(), cm->inputFocused());
                    return detail;
                };
                barUp();
                const bool bar = cm->collapsed() && cm->inputFocused();
                ui_tap_rect(cm->controlRect("collapse"));
                tick(3);
                check(bar && fullPanel(), "MPR.2: Menu on the bar over a keyboard opens the full panel", state());
                for (int t : { ConsoleMenu::TAB_VARIABLES, ConsoleMenu::TAB_HELP, ConsoleMenu::TAB_CONSOLE }) {
                    ui_tap_rect(cm->tabRect(t));
                    tick(3);
                    check(cm->tab() == t, "MPR.2: every tab is reachable from there", state());
                }
                // The Console tab raises the keyboard again: that bar needs a Menu too, the only way back to the tabs.
                const bool autoBar = cm->autoStrip() && cm->inputFocused();
                ui_tap_rect(cm->controlRect("collapse"));
                tick(3);
                check(autoBar && fullPanel(), "MPR.2: the bar the keyboard forces has a working Menu", state());

                barUp();
                ui_tap_rect(cm->controlRect("back"));
                tick(3);
                push_tap_key(SDL_SCANCODE_GRAVE);
                tick(3);
                ui_tap_rect(cm->controlRect("collapse"));
                tick(3);
                check(fullPanel(), "MPR.2: Menu works after close and reopen", state());

                // A second finger resting on the screen, lifted while Menu is pressed.
                ui_tap_rect(cm->tabRect(ConsoleMenu::TAB_CONSOLE));
                barUp();
                const CGRect mb = cm->controlRect("collapse");
                const float mbx = mb.origin.x + mb.size.width * 0.5f, mby = mb.origin.y + mb.size.height * 0.5f;
                eden_input_pointer_event(0, kUiPointer + 1, SCREEN_WIDTH * 0.5f, SCREEN_HEIGHT * 0.9f);
                tick(2);
                ui_pointer(0, mbx, mby);
                tick(2);
                eden_input_pointer_event(2, kUiPointer + 1, SCREEN_WIDTH * 0.5f, SCREEN_HEIGHT * 0.9f);
                tick(2);
                ui_pointer(2, mbx, mby);
                tick(3);
                check(fullPanel(), "MPR.2: Menu works with a second finger lifting mid-press", state());

                eden_native_debug_set_keyboard_top(-2.0f);
                cm->setCollapsed(false);
                tick(3);
                ui_tap_rect(cm->tabRect(ConsoleMenu::TAB_CONSOLE));
                tick(3);
                if (iIn >= 0) eden_settings_set(iIn, inPrev);
                tick(3);
            }

            // C.4: a hardware keyboard's Up / Down / Tab do what the buttons do.
            push_tap_key(SDL_SCANCODE_UP);
            tick(3);
            check(cm->input() == "echo from the strip", "the Up key recalls the last line", cm->input().c_str());
            push_tap_key(SDL_SCANCODE_DOWN);
            tick(3);
            check(cm->input().empty(), "the Down key returns to the draft", cm->input().c_str());
            cm->setInput("vid");
            push_tap_key(SDL_SCANCODE_TAB);
            tick(3);
            check(cm->input().compare(0, 6, "video.") == 0, "the Tab key completes", cm->input().c_str());
            cm->setInput("");

            // C.4: the on-screen keyboard (faked through the seam). A low keyboard: the full layout moves
            // above it without the rail; a tall one (iPhone landscape) or an unknown one: the auto strip;
            // gone: the full layout with the rail. The input is never below the keyboard's top.
            const float kbLow = SCREEN_HEIGHT * 0.3f, kbTall = SCREEN_HEIGHT * 0.62f;
            eden_native_debug_set_keyboard_top(kbLow);
            tick(3);
            CGRect in = cm->controlRect("input"), pn = cm->controlRect("panel");
            std::snprintf(detail, sizeof(detail), "kb %.0f input y %.0f panel y %.0f auto %d rail %d lines %d", kbLow,
                          in.origin.y, pn.origin.y, cm->autoStrip(), cm->railShown(), cm->visibleLines());
            check(!cm->autoStrip() && !cm->railShown() && in.origin.y >= kbLow && pn.origin.y >= kbLow && cm->visibleLines() >= 2,
                  "a keyboard: the full layout sits above it, without the rail", detail);
            eden_native_debug_set_keyboard_top(kbTall);
            tick(3);
            in = cm->controlRect("input"); pn = cm->controlRect("panel");
            std::snprintf(detail, sizeof(detail), "kb %.0f input y %.0f panel y %.0f auto %d lines %d", kbTall,
                          in.origin.y, pn.origin.y, cm->autoStrip(), cm->visibleLines());
            check(cm->autoStrip() && !cm->collapsed() && in.origin.y >= kbTall && pn.origin.y >= kbTall && cm->visibleLines() >= 1,
                  "a tall keyboard: the auto strip, above it", detail);
            push_text("echo over the keyboard");
            tick(2);
            push_tap_key(SDL_SCANCODE_RETURN);
            tick(3);
            bool overKb = false;
            for (const Console::Line& l : Console::scrollback()) if (l.text == "over the keyboard") overKb = true;
            check(overKb, "typing and Return work in the auto strip", "");
            eden_native_debug_set_keyboard_top(-1.0f);
            tick(3);
            check(cm->autoStrip(), "a keyboard of unknown height: the auto strip (top-docked)", "");
            eden_native_debug_set_keyboard_top(0.0f);
            tick(3);
            check(!cm->autoStrip() && cm->railShown() && cm->controlRect("panel").origin.y < kbLow,
                  "the keyboard gone: the full layout and the rail are back", "");
            eden_native_debug_set_keyboard_top(-2.0f);

            // Escape: the focused field takes the first (blur), the second closes. Blurred, the keys are
            // still the Console's: typing must never walk.
            push_tap_key(SDL_SCANCODE_ESCAPE);
            tick(3);
            check(cm->isOpen() && !cm->inputFocused() && eden_ui_captures_keys() == 1, "Escape once blurs the field and keeps the Console open", "");
            push_tap_key(SDL_SCANCODE_ESCAPE);
            tick(3);
            check(!menu->showconsole && !cm->isOpen() && eden_hud_in_menu() == 0, "Escape twice closes it, back to play", "");

            // The `console` key (Backquote): opens from play; typed into a focused field; closes once the
            // field is blurred.
            push_tap_key(SDL_SCANCODE_GRAVE);
            tick(3);
            check(menu->showconsole && cm->isOpen() && cm->inputFocused() && cm->input().empty(), "the console key opens it, input focused and empty", "");
            push_tap_key(SDL_SCANCODE_GRAVE);
            tick(3);
            check(cm->isOpen(), "a focused field owns the console key", "");
            push_tap_key(SDL_SCANCODE_ESCAPE);
            tick(3);
            push_tap_key(SDL_SCANCODE_GRAVE);
            tick(3);
            check(!cm->isOpen(), "the console key closes it while the field is blurred", "");
            ui_tap_rect(cm->controlRect("back"));   // closed: a no-op, must not crash
            tick(2);

            // Back closes it too.
            eden_console_menu_open();
            tick(3);
            ui_tap_rect(cm->controlRect("back"));
            tick(3);
            check(!cm->isOpen() && !menu->showconsole, "Back closes the Console", "");
            tap_hud(0);                      // the pause menu again, for Resume below
            tick(10);
        }
        const Button rr = hud->rresume;
        ui_tap(rr.origin.x + rr.size.width * 0.5f, rr.origin.y + rr.size.height * 0.5f);
        tick(5);
        check(eden_hud_in_menu() == 0, "Resume closes the pause menu", "");
        run_picker_selftest();
        quit_to_menu();
    }

    std::printf("[eden-ui] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

}  // namespace g_ui
}  // namespace harness
