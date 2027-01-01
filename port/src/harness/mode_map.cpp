// --map-selftest (docs/ui.md "The map"). Headless; give it a fresh --docs. --map-mutate=forgetplaces (a saved place is never
// owed to the file) must fail "the places are in the world's file". And the map by controller, for --gamepad-selftest.
#include "harness.h"
#include "../../../Classes/FileManager.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/MapScreen.h"
#include "../../../Classes/MapTiles.h"
#include "../../../Classes/GLDialog.h"
#include "../../../Classes/ModMenuScreen.h"
#include "../../../Classes/ModScript.h"
#include "../../../Classes/PlacesMenu.h"
#include "../../../Classes/Player.h"
#include "../shim/foundation/eden_fs.h"
#include <cmath>

extern bool FLY_ALLOWED;


using namespace harness;

namespace harness {
namespace g_map {
namespace {

using MapScreen::view;

const char* const kWorld = "map-selftest";
char d[320];

Terrain* ter() { return World::getWorld->terrain; }
Player* pl() { return World::getWorld->player; }
CGPoint middle(const char* which) {
    const CGRect r = MapScreen::controlRect(which);
    return CGPointMake(r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2);
}
void press(const char* which) { const CGPoint p = middle(which); ui_tap(p.x, p.y); }
void key(SDL_Scancode sc) { push_key(sc, true); tick(2); push_key(sc, false); tick(2); }
bool drawn() { return tick_until([] { return view().ready; }, 4000, "the map to be drawn"); }
bool opened() { MapScreen::open(); tick(1); return MapScreen::isOpen() && drawn(); }

// The pixels of a w x w square of blocks. (The slope at a pad's edge is the unsaved land's beside it, so squares start inside.)
std::vector<uint8_t> picture(int x, int z, int w) {
    std::vector<uint8_t> out;
    for (int j = 0; j < w; ++j)
        for (int i = 0; i < w; ++i) {
            uint8_t p[3] = {0, 0, 0};
            if (!MapTiles::pixelAt(0, x + i, z + j, p)) return std::vector<uint8_t>();
            out.insert(out.end(), p, p + 3);
        }
    return out;
}

// A floor of stone over the land with a red and a blue half; its first block is (x, z).
const int PAD = 24;
int g_top, g_red, g_blue;
int hue(int k) {   // the paint with the most of one of red, green and blue over the other two
    int best = 1;
    float most = -9;
    for (int i = 1; i <= NUM_COLORS; ++i) {
        const float c[3] = {colorTable[i].x, colorTable[i].y, colorTable[i].z}, over = 2 * c[k] - c[0] - c[1] - c[2] + c[k];
        if (over > most) { most = over; best = i; }
    }
    return best;
}
void pave(int x, int z) {
    g_top = T_HEIGHT - 8;
    for (int i = 0; i < PAD; ++i)
        for (int j = 0; j < PAD; ++j) {
            ter()->updateChunks(x + i, z + j, g_top, TYPE_STONE);
            ter()->paintBlock(x + i, z + j, g_top, i < PAD / 2 ? g_red : g_blue);
        }
    tick(5);
}

void section_switch() {
    set_setting_by_key("build_tools", 0);
    key(SDL_SCANCODE_M);
    const bool off = !MapScreen::isOpen();
    tap_hud(0);
    tick(3);
    const bool noButton = World::getWorld->hud->rmap.size.width <= 0;
    set_setting_by_key("build_tools", 1);
    tick(3);
    const Button b = World::getWorld->hud->rmap;
    const bool button = eden_hud_in_menu() && b.size.width > 0;
    ui_tap(b.origin.x + b.size.width / 2, b.origin.y + b.size.height / 2);
    tick(3);
    const bool in = MapScreen::isOpen() && !eden_hud_in_menu();
    key(SDL_SCANCODE_M);
    const bool closed = !MapScreen::isOpen();
    key(SDL_SCANCODE_M);
    const bool again = MapScreen::isOpen();
    key(SDL_SCANCODE_ESCAPE);
    std::snprintf(d, sizeof d, "off %d, no button %d, button %d, in %d, closed %d, again %d, open %d, paused %d", off, noButton, button, in, closed, again,
                  MapScreen::isOpen(), eden_hud_in_menu());
    check(off && noButton && button && in && closed && again && !MapScreen::isOpen() && !eden_hud_in_menu(),
          "M and the pause menu's button open the map, only with the setting on; M and Escape close it", d);
}

void section_frozen() {
    const Vector home = pl()->pos;
    pl()->pos.y += 12;
    pl()->lpos = pl()->pos;
    MapScreen::open();
    const float y = pl()->pos.y;
    push_key(SDL_SCANCODE_W, true);
    tick(20);
    push_key(SDL_SCANCODE_W, false);
    const bool held = pl()->pos.y == y && pl()->pos.x == home.x && pl()->pos.z == home.z;
    MapScreen::close();
    tick(10);
    std::snprintf(d, sizeof d, "y %.2f, then %.2f", y, pl()->pos.y);
    check(held && pl()->pos.y < y, "the world stands still under the map, a falling player too", d);
    tick(90);
}

// The pad from memory, from its saved columns, and from map.cache; what an edit makes it build again.
void section_sources(int X, int Z) {
    pave(X, Z);
    MapScreen::lookAt(0, 0, 1);
    if (!opened()) { check(false, "the map opens", ""); return; }
    MapScreen::lookAt(X, Z, 1);
    drawn();
    const horizon::Cell c = MapTiles::surfaceAt(X + 2, Z + 2);
    const std::vector<uint8_t> memory = picture(X + 1, Z + 1, PAD - 1);
    uint8_t red[3] = {0, 0, 0}, blue[3] = {0, 0, 0};
    MapTiles::pixelAt(0, X + 4, Z + 4, red);
    MapTiles::pixelAt(0, X + PAD - 4, Z + 4, blue);
    std::snprintf(d, sizeof d, "top %d type %d paint %d, red %d,%d,%d blue %d,%d,%d", c.top, c.type, c.paint, red[0], red[1], red[2], blue[0], blue[1], blue[2]);
    check(c.top == g_top + 1 && c.type == TYPE_STONE && c.paint == g_red && red[0] > red[2] + 40 && blue[2] > blue[0] + 40,
          "the map shows what stands there now, in its paint, saved or not", d);
    const int fresh = MapTiles::stats().fromCache + MapTiles::stats().built;
    check(fresh == 0, "an unsaved world reads no columns", d);

    MapScreen::lookAt(X, Z, 1 / 8.0f);
    drawn();
    uint8_t far[3] = {0, 0, 0};
    const bool small = view().level == 3 && MapTiles::pixelAt(3, (X + 7) & ~7, (Z + 7) & ~7, far);
    std::snprintf(d, sizeof d, "level %d, %d,%d,%d", view().level, far[0], far[1], far[2]);
    check(small && std::abs(far[0] - red[0]) < 12 && std::abs(far[2] - red[2]) < 12, "zoomed out, a pixel is the average of its blocks", d);
    MapScreen::close();

    // Far away the pad is not in the loaded area: it comes from the file.
    const Vector home = pl()->pos;
    const int away = 700;
    ter()->warpToPoint(X + away, Z, T_HEIGHT - 2);
    tick(5);
    opened();
    MapScreen::lookAt(X, Z, 1);
    drawn();
    const MapTiles::Stats first = MapTiles::stats();
    const std::vector<uint8_t> saved = picture(X + 1, Z + 1, PAD - 1);
    const std::string path = MapTiles::cachePath();
    MapScreen::close();
    std::snprintf(d, sizeof d, "built %d, from the cache %d, %d columns", first.built, first.fromCache, first.columns);
    check(!saved.empty() && saved == memory && first.built > 0, "the saved columns give the same picture", d);

    opened();
    MapScreen::lookAt(X, Z, 1);
    drawn();
    const MapTiles::Stats second = MapTiles::stats();
    const std::vector<uint8_t> cached = picture(X + 1, Z + 1, PAD - 1);
    MapScreen::close();
    std::snprintf(d, sizeof d, "built %d, from the cache %d, %d columns, %s", second.built, second.fromCache, second.columns, path.c_str());
    check(cached == memory && second.built == 0 && second.columns == 0 && second.fromCache >= first.built && eden_fs_size(path) > 8,
          "the next time it is map.cache's, and no column is read", d);

    // An edit there and back: only its own surface is built again.
    ter()->warpToPoint(X, Z, g_top + 1);
    tick(5);
    ter()->paintBlock(X + 4, Z + 4, g_top, g_blue);
    ter()->warpToPoint(X + away, Z, T_HEIGHT - 2);
    tick(5);
    opened();
    MapScreen::lookAt(X, Z, 1);
    drawn();
    const MapTiles::Stats third = MapTiles::stats();
    MapTiles::pixelAt(0, X + 4, Z + 4, red);
    MapScreen::close();
    std::snprintf(d, sizeof d, "built %d, from the cache %d, now %d,%d,%d", third.built, third.fromCache, red[0], red[1], red[2]);
    check(third.built == 1 && third.fromCache >= 1 && red[2] > red[0] + 40, "a saved edit shows, and what it did not touch stays cached", d);

    // Damage: a byte inside the frames, a tail cut off, another file altogether.
    std::vector<unsigned char> good;
    read_file(path, &good);
    const std::vector<uint8_t> want = [&] { opened(); MapScreen::lookAt(X, Z, 1); drawn(); std::vector<uint8_t> p = picture(X + 1, Z + 1, PAD - 1); MapScreen::close(); return p; }();
    bool same = !want.empty();
    std::string how;
    for (int leg = 0; leg < 4; ++leg) {
        std::vector<unsigned char> bad = good;
        if (leg == 0) for (size_t i = 60; i < bad.size(); i += 97) bad[i] ^= 0x55;
        if (leg == 1) bad.resize(bad.size() - bad.size() / 3);
        if (leg == 2) bad.assign(5000, 0xff);
        if (leg == 3) bad.clear();
        eden_fs_write_atomic(path, bad.data(), bad.size());
        for (int twice = 0; twice < 2; ++twice) {
            opened();
            MapScreen::lookAt(X, Z, 1);
            drawn();
            const bool ok = picture(X + 1, Z + 1, PAD - 1) == want && (!twice || MapTiles::stats().built == 0);
            if (!ok) how += std::to_string(leg) + (twice ? "b " : "a ");
            same = same && ok;
            MapScreen::close();
        }
    }
    eden_fs_remove(path);
    opened();
    MapScreen::lookAt(X, Z, 1);
    drawn();
    same = same && picture(X + 1, Z + 1, PAD - 1) == want;
    MapScreen::close();
    check(same, "a damaged, cut, foreign, empty or missing map.cache changes nothing, and is whole again the next time", how.c_str());
    ter()->warpToPoint((int)home.x, (int)home.z, home.y);
    tick(5);
}

double g_ticks;
void section_budget() {   // a clock that moves on by one each time it is asked
    const Vector at = pl()->pos;
    MapTiles::open();
    const std::string path = MapTiles::cachePath();
    MapTiles::close();
    eden_fs_remove(path);
    MapScreen::open();
    MapScreen::lookAt(at.x, at.z, 1);
    MapTiles::g_clock = [] { return g_ticks += 1; };
    int most = 0, mostLoaded = 0, frames = 0;
    const MapTiles::Stats start = MapTiles::stats();
    for (MapTiles::Stats before = start; !view().ready && frames < 20000; ++frames) {
        tick(1);
        const MapTiles::Stats now = MapTiles::stats();
        most = std::max(most, now.columns - before.columns);
        mostLoaded = std::max(mostLoaded, now.loaded - before.loaded);
        before = now;
    }
    MapTiles::g_clock = eden_platform_now_ms;
    std::snprintf(d, sizeof d, "at most %d of %d saved columns a frame and %d of %d loaded ones, %d frames", most, MapTiles::stats().columns - start.columns,
                  mostLoaded, MapTiles::stats().loaded - start.loaded, frames);
    check(view().ready && most > 0 && most <= 10 && mostLoaded > 0 && mostLoaded <= 10, "a frame stops at its budget, within a surface too", d);
    MapScreen::close();
}

void section_hands() {
    opened();
    const CGPoint c = middle("map");
    MapScreen::lookAt(pl()->pos.x, pl()->pos.z, 1);
    const MapScreen::View a = view();
    ui_pointer(0, c.x, c.y); tick(2);
    for (int i = 1; i <= 5; ++i) { ui_pointer(1, c.x + 10 * i, c.y + 6 * i); tick(1); }
    ui_pointer(2, c.x + 50, c.y + 30); tick(2);
    int x, z;
    const MapScreen::View b = view();
    std::snprintf(d, sizeof d, "moved %.1f, %.1f", b.x - a.x, b.z - a.z);
    check(std::fabs(b.x - a.x + 50) < 1.5 && std::fabs(b.z - a.z - 30) < 1.5 && !MapScreen::spot(&x, &z), "a drag takes the map along, and picks nothing", d);

    // Two fingers, twice as far apart: twice the scale, and the block between them stays there.
    const float y = SCREEN_HEIGHT - c.y;
    const double under = b.x + 40 / b.scale;
    eden_input_pointer_event(0, 71, c.x + 20, y);
    eden_input_pointer_event(0, 72, c.x + 60, y);
    tick(2);
    for (int i = 1; i <= 4; ++i) {
        eden_input_pointer_event(1, 71, c.x + 20 - 5 * i, y);
        eden_input_pointer_event(1, 72, c.x + 60 + 5 * i, y);
        tick(1);
    }
    const MapScreen::View p = view();
    eden_input_pointer_event(2, 72, c.x + 80, y);
    tick(1);
    eden_input_pointer_event(2, 71, c.x, y);
    tick(2);
    std::snprintf(d, sizeof d, "scale %.2f, then %.2f; the block between %.1f, then %.1f", b.scale, p.scale, under, p.x + 40 / p.scale);
    check(std::fabs(p.scale - 2 * b.scale) < 0.1f && std::fabs(p.x + 40 / p.scale - under) < 1.5 && !MapScreen::spot(&x, &z) && view().scale == p.scale,
          "a pinch zooms round the fingers, and lifting them picks nothing", d);

    press("out");
    const bool out = view().scale < p.scale;
    press("in");
    const bool in = std::fabs(view().scale - p.scale) < 0.01f;
    press("me");
    const bool me = view().x == pl()->pos.x && view().z == pl()->pos.z;
    for (int i = 0; i < 30; ++i) press("out");
    const float least = view().scale;
    drawn();
    const bool far = view().ready;
    for (int i = 0; i < 40; ++i) press("in");
    std::snprintf(d, sizeof d, "out %d, in %d, me %d, scale %.3f to %.1f, far %d", out, in, me, least, view().scale, far);
    check(out && in && me && least == 1 / 16.0f && view().scale == 8 && far, "the bar's buttons zoom, within limits, and find the player", d);

    ui_tap(c.x + 30, c.y);
    const bool spot = MapScreen::spot(&x, &z);
    key(SDL_SCANCODE_ESCAPE);
    int u, v;
    const bool let = MapScreen::isOpen() && !MapScreen::spot(&u, &v);
    key(SDL_SCANCODE_ESCAPE);
    check(spot && let && !MapScreen::isOpen(), "Escape lets go of the spot, then closes the map", "");
}

// Taps the block and Teleport here. False if it could not.
bool go(int x, int z) {
    if (!opened()) return false;
    MapScreen::lookAt(x + 0.5, z + 0.5, 8);
    const CGPoint p = MapScreen::pointOf(x + 0.5, z + 0.5);
    ui_tap(p.x, p.y);
    int sx = 0, sz = 0;
    if (!MapScreen::spot(&sx, &sz) || sx != x || sz != z) return false;
    press("go");
    return !MapScreen::isOpen();
}
void section_teleport(int X, int Z) {
    const auto feet = [] { return pl()->pos.y - pl()->boxheight / 2; };
    g_app->setFixedEtime(1.0f / 60.0f);   // how deep a resting player dips grows with the frame's length
    const bool near = go(X + 6, Z + 6);
    const float at = feet();
    tick(30);
    std::snprintf(d, sizeof d, "at %.1f, %.1f, feet %.2f then %.2f on %d", pl()->pos.x - X, pl()->pos.z - Z, at, feet(), g_top + 1);
    check(near && (int)pl()->pos.x == X + 6 && (int)pl()->pos.z == Z + 6 && std::fabs(feet() - (g_top + 1)) < 0.2f, "a tap and Teleport here put the player on top of what is there", d);
    g_app->setFixedEtime(0.0f);

    // Far off, on land never saved: what the generator promised need not be exact, standing on the ground must be.
    int bad = 0, went = 0;
    std::string where;
    for (int i = 0; i < 6; ++i) {
        const int x = 65536 - 1200 + 431 * i, z = 65536 + 1100 - 397 * i;
        MapTiles::open();
        const bool land = MapTiles::surfaceAt(x, z).top > 0;
        MapTiles::close();
        if (!land) continue;
        ++went;
        const bool ok = go(x, z);
        int top = 0;
        for (int y = T_HEIGHT - 1; y >= 0 && !top; --y) {
            const int t = getLandc(x, z, y);
            if (t > 0 && t != TYPE_CLOUD && t != TYPE_BTCLOUD) top = y + 1;
        }
        if (ok && (int)pl()->pos.x == x && (int)pl()->pos.z == z && feet() >= top - 0.01f && feet() < top + 3) continue;
        ++bad;
        where += strf("(%d, %d: ok %d, feet %.1f, top %d) ", x, z, ok, feet(), top);
    }
    std::snprintf(d, sizeof d, "%d of %d wrong %s", bad, went, where.c_str());
    check(went >= 3 && !bad, "so it does anywhere on the default map", d);

    const Vector was = pl()->pos;
    opened();
    MapScreen::lookAt(65536 + 1600.5, 65536.5, 8);   // past the edge of the default map
    const CGPoint p = MapScreen::pointOf(65536 + 1600.5, 65536.5);
    ui_tap(p.x, p.y);
    press("go");
    const bool stays = MapScreen::isOpen() && pl()->pos.x == was.x && pl()->pos.z == was.z;
    MapScreen::close();
    check(stays, "where there is no land there is no teleport", "");
}

void section_water(int X, int Z) {
    for (int i = 0; i < 9; ++i)
        for (int j = 0; j < 9; ++j)
            for (int y = g_top - 4; y <= g_top; ++y) {
                const bool rim = i == 0 || j == 0 || i == 8 || j == 8 || y == g_top - 4;
                ter()->updateChunks(X + i, Z + j, y, rim ? TYPE_STONE : TYPE_WATER);
            }
    tick(5);
    const bool ok = go(X + 4, Z + 4);
    const float y = pl()->pos.y - pl()->boxheight / 2;
    std::snprintf(d, sizeof d, "feet %.2f, the water's top %d", y, g_top + 1);
    check(ok && y > g_top - 0.5f, "on water the player is at its top, not on its bed", d);
}

bool listed() { return ModMenuScreen::serial() == PlacesMenu::SERIAL; }
void button(int i) { CGRect r; if (GLDialog::buttonRect(i, &r)) ui_tap_rect(r); tick(2); }
void row(int i) {
    CGRect r;
    ModMenuScreen::showRow(i);
    if (ModMenuScreen::rowControlRect(i, &r)) ui_tap_rect(r);
    tick(2);
}
const char* placesText() {
    std::string s;
    for (const Places::Place& p : Places::list()) s += strf("%s (%.2f, %.2f, %.2f; %.0f, %.0f) ", p.name.c_str(), p.x, p.z, p.y, p.yaw, p.pitch);
    std::snprintf(d, sizeof d, "map %d, list %d, dialog %d, at %.2f, %.2f, feet %.2f, view %.0f, %.0f; %s", MapScreen::isOpen(), listed(), GLDialog::active(),
                  pl()->pos.x, pl()->pos.z, pl()->pos.y - pl()->boxheight / 2, pl()->yaw, pl()->pitch, s.c_str());
    return d;
}
bool stands(const Places::Place& p) {   // the player is there, looking the same way
    return std::fabs(pl()->pos.x - p.x) < 0.05f && std::fabs(pl()->pos.z - p.z) < 0.05f && std::fabs(pl()->pos.y - pl()->boxheight / 2 - p.y) < 0.1f &&
           std::fabs(pl()->yaw - p.yaw) < 0.01f && std::fabs(pl()->pitch - p.pitch) < 0.01f;
}
std::vector<uint8_t> record() {   // PLACES in the file, not in the game
    std::vector<uint8_t> r;
    emod::EdenWorldStore st;
    if (st.open((std::string(eden_platform_documents_root()) + "/" + ter()->world_name).c_str(), false) && st.hasRecord(emod::T_PLACES)) st.readRecord(emod::T_PLACES, r);
    return r;
}

// Leaves two places behind, "Tower b" and "Place 1", for section_reopened().
Places::Place g_tower;
void section_places(int X, int Z) {
    World::getWorld->fm->saveWorld();
    check(Places::list().empty() && record().empty(), "a world without places has no record of them", placesText());
    ter()->warpToPoint(X + 12, Z + 12, g_top + 1);   // dry: section_water flooded the corner
    tick(30);
    pl()->pos.x = X + 12.25f; pl()->pos.z = Z + 12.75f; pl()->yaw = 200; pl()->pitch = 31;
    pl()->lpos = pl()->pos;
    tick(2);
    g_tower = Places::here();

    // The list: saved with the name typed.
    opened();
    press("places");
    bool ok = listed() && MapScreen::isOpen();
    row(0);
    ok &= GLDialog::active();
    button(1);
    ok &= Places::list().empty() && listed();
    row(0);
    push_text(" b");
    tick(2);
    button(0);
    ok &= Places::list().size() == 1 && Places::list()[0].name == "Place 1 b" && listed() && ModMenuScreen::rowTitle(PlacesMenu::rowOf(0)) == "Place 1 b";
    check(ok && stands(Places::list()[0]), "Places lists them over the map; Save where you are asks for a name, and Cancel saves nothing", placesText());
    if (Places::list().empty()) { MapScreen::close(); return; }
    Places::rename(0, "  Tower\n b ");
    Places::rename(0, " \t ");
    check(Places::list()[0].name == "Tower b", "a name keeps no line breaks and no spaces round it, and is never empty", placesText());
    key(SDL_SCANCODE_ESCAPE);
    ok = !listed() && MapScreen::isOpen();
    press("places");
    key(SDL_SCANCODE_M);
    check(ok && !listed() && !MapScreen::isOpen(), "Escape closes the list and M all of it", placesText());

    // The map: a spot tapped, then its pin.
    opened();
    MapScreen::lookAt(X + 14.5, Z + 14.5, 8);
    CGPoint p = MapScreen::pointOf(X + 18.5, Z + 18.5);
    ui_tap(p.x, p.y);
    ok = MapScreen::spot(NULL, NULL);
    press("save");
    ok &= GLDialog::active();
    button(0);
    ok &= Places::list().size() == 2 && !listed() && MapScreen::isOpen() && !MapScreen::spot(NULL, NULL);
    ok = ok && Places::list()[1].name == "Place 1" && Places::list()[1].x == X + 18.5f && Places::list()[1].z == Z + 18.5f && Places::list()[1].y == g_top + 1;
    check(ok, "Save this place keeps the spot tapped, on top of what is there", placesText());
    if (Places::list().size() < 2) { MapScreen::close(); return; }
    p = MapScreen::pinOf(1);
    ui_tap(p.x, p.y);
    int sx = 0, sz = 0;
    ok = MapScreen::spot(&sx, &sz) && sx == X + 18 && sz == Z + 18 && MapScreen::controlRect("save").size.width == 0;
    const Places::Place there = Places::list()[1];
    press("go");   // the warp loads the list again
    ok &= !MapScreen::isOpen() && stands(there);
    check(ok, "a tap on its pin offers to go there, not to save it again", placesText());

    std::vector<emod::PlaceEntry> inFile;
    std::vector<uint8_t> r = record();
    ok = emod::places_parse(r.data(), r.size(), &inFile, NULL) && inFile.size() == 2 && inFile[0].name == "Tower b" && !Places::needsSave();
    check(ok, "the places are in the world's file", placesText());
    if (!ok || Places::list().size() != 2) return;

    // From far away: the same spot and view, still there after the land has settled.
    ter()->warpToPoint(X + 700, Z, T_HEIGHT - 2);
    tick(5);
    opened();
    press("places");
    row(PlacesMenu::rowOf(0));
    button(0);
    ok = !MapScreen::isOpen() && !listed() && stands(g_tower) && Places::list().size() == 2;
    tick(60);
    check(ok && stands(g_tower) && !fly_get_state(), "Go there puts the player on the exact spot, with the same view", placesText());

    // Something was built there; and one in the air.
    for (int y = 1; y <= 2; ++y) ter()->updateChunks(X + 12, Z + 12, g_top + y, TYPE_STONE);
    tick(3);
    Places::go(g_tower);
    ok = !pl()->boxBlocked() && pl()->pos.y - pl()->boxheight / 2 >= g_top + 2.9f;
    for (int y = 1; y <= 2; ++y) ter()->updateChunks(X + 12, Z + 12, g_top + y, TYPE_NONE);
    check(ok, "where something was built since, the player is lifted out of it", placesText());
    Places::Place high = Places::onTop(X + 40, Z + 40, T_HEIGHT - 2);
    const bool allowed = FLY_ALLOWED;
    FLY_ALLOWED = true;
    Places::go(high);
    tick(30);
    ok = fly_get_state() == 1 && std::fabs(pl()->pos.y - pl()->boxheight / 2 - high.y) < 0.2f;
    FLY_ALLOWED = false;
    Places::go(high);
    ok &= fly_get_state() == 0;
    FLY_ALLOWED = allowed;
    check(ok, "in the air the player flies, if flying is allowed", placesText());

    // Autosave: a place alone is worth one.
    const long long before = g_autosaves;
    Places::add(high, "Sky");
    g_seconds_since_save = 0;
    g_autosave_seconds = 0.2f;
    tick_until([] { return !Places::needsSave(); }, 2000, "the autosave");
    g_autosave_seconds = 0;
    r = record();
    ok = g_autosaves > before && emod::places_parse(r.data(), r.size(), &inFile, NULL) && inFile.size() == 3;
    opened();
    press("places");
    row(PlacesMenu::rowOf(2));
    button(2);
    button(1);
    ok &= Places::list().size() == 3;
    row(PlacesMenu::rowOf(2));
    button(2);
    button(0);
    check(ok && Places::list().size() == 2 && listed(), "an autosave writes a new place; Delete asks, then deletes", placesText());
    while (!Places::full()) Places::add(high, "");
    MapScreen::close();
    opened();
    p = MapScreen::pointOf(MapScreen::view().x + 12, MapScreen::view().z - 12);
    ui_tap(p.x, p.y);
    ok = Places::list().size() == 64 && Places::list().back().name != Places::list()[2].name && MapScreen::controlRect("save").size.width == 0;
    Places::add(high, "one more");
    ok &= Places::list().size() == 64;
    while (Places::list().size() > 2) Places::remove(2);
    MapScreen::close();
    check(ok, "64 is the most", placesText());

    // Out of the record's limits: it would fail the whole save.
    Places::Place far = high;
    far.x = -3; far.z = NAN; far.y = 1e9f; far.yaw = INFINITY; far.pitch = -400;
    Places::add(far, "Far off");
    ok = World::getWorld->fm->saveWorld() && !Places::needsSave();
    r = record();
    ok &= emod::places_parse(r.data(), r.size(), &inFile, NULL) && inFile.size() == 3 && inFile[2].x == 0 && inFile[2].pitch == -90;
    Places::remove(2);
    check(ok && Places::list().size() == 2, "a place outside the world is brought inside, and the save goes through", placesText());

    // A newer build's record is left alone.
    const std::vector<uint8_t> good = Places::encode();
    std::vector<uint8_t> newer = good;
    newer[0] = 2;
    Places::load(newer.data(), newer.size());
    Places::add(high, "lost");
    ok = Places::closed() && Places::list().empty() && !Places::needsSave();
    newer[0] = 0;
    Places::load(newer.data(), newer.size());
    ok &= !Places::closed() && Places::list().empty();
    Places::load(good.data(), good.size());
    check(ok && Places::list().size() == 2, "places a newer build saved are not changed; a damaged record is no places", placesText());
    Places::rename(1, "Place 1!");   // owed to the file again
}
void section_reopened(const char* name, int height) {
    if (!open_world(name, height)) { check(false, "the world reopens", name); return; }
    tick(5);
    const std::vector<Places::Place>& l = Places::list();
    bool ok = l.size() == 2 && l[0].name == "Tower b" && l[0].x == g_tower.x && l[0].y == g_tower.y && l[0].z == g_tower.z && l[0].yaw == g_tower.yaw &&
              l[0].pitch == g_tower.pitch && l[1].name == "Place 1!";
    check(ok, "they are there when the world opens again", placesText());
    while (!Places::list().empty()) Places::remove(0);
    World::getWorld->fm->saveWorld();
    check(record().size() == 8, "with the last one gone the file says so", placesText());
}

void run(int height) {
    std::printf("[eden-map] a %d-high world\n", height);
    const std::string name = std::string(kWorld) + (height == 64 ? "" : "-256");
    if (!open_world(name.c_str(), height)) { check(false, "the test world opens", name.c_str()); return; }
    tick(60);
    const long textures = R::texLiveCount();
    // Over the edge of a surface, so an edit on one side leaves the other alone.
    const int X = 65536 - PAD / 2, Z = (int)pl()->pos.z + 20;
    if (height == 64) { section_switch(); section_frozen(); }
    ter()->warpToPoint(X, Z, T_HEIGHT - 2);
    tick(5);
    section_sources(X, Z);
    section_budget();
    if (height == 64) section_hands();
    ter()->warpToPoint(X, Z, g_top + 1);
    tick(5);
    section_water(X, Z);
    section_teleport(X, Z);
    section_places(X, Z);
    opened();
    const long open = R::texLiveCount();
    MapScreen::close();
    MapScreen::open();
    std::snprintf(d, sizeof d, "%ld textures more while open", open - textures);
    check(World::getWorld->requestExit() && !MapScreen::isOpen() && !MapTiles::isOpen() && open > textures, "leaving the world closes the map and frees it", d);
    tick_until([] { return game_mode() == 0; }, 2000, "the menu");
    tick(10);
    section_reopened(name.c_str(), height);
    World::getWorld->requestExit();
    tick_until([] { return game_mode() == 0; }, 2000, "the menu");
    tick(10);
}

}  // namespace

int run_map_selftest() {
    g_selftestTag = "eden-map";
    if (!mutation_known("eden-map", "--map-mutate", g_opt.mapMutate, {"forgetplaces"})) return 2;
    Places::testForget = g_opt.mapMutate == "forgetplaces";
    g_autosave_seconds = 0;
    MapTiles::g_keep = true;
    g_tickInput = true;   // keys, headless
    g_red = hue(0);
    g_blue = hue(2);
    run(64);
    run(256);
    MapTiles::g_keep = false;
    set_setting_by_key("build_tools", 0);
    check(R::texStaleDestroys() == 0 && R::texStaleUses() == 0, "no texture is used or freed after its end", "");
    std::printf("[eden-map] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

void pad_checks(SDL_Joystick* vj) {
    const auto button = [&](int b) {
        SDL_SetJoystickVirtualButton(vj, b, true); tick(3);
        SDL_SetJoystickVirtualButton(vj, b, false); tick(4);
    };
    set_setting_by_key("build_tools", 1);
    tick(3);
    MapScreen::toggle();
    button(SDL_GAMEPAD_BUTTON_LEFT_STICK);   // the pad is what is in use
    MapScreen::lookAt(pl()->pos.x, pl()->pos.z, 1);
    const Vector home = pl()->pos;
    const MapScreen::View a = view();
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 32767);
    tick(20);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 0);
    tick(3);
    const MapScreen::View b = view();
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    tick(20);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    tick(3);
    const MapScreen::View c = view();
    std::snprintf(d, sizeof d, "x %+.1f, z %+.1f, scale %.2f then %.2f, hints %s", b.x - a.x, b.z - a.z, b.scale, c.scale, GLW::Focus::debugHints().c_str());
    check(MapScreen::isOpen() && b.x > a.x + 2 && std::fabs(b.z - a.z) < 1 && c.scale > b.scale && pl()->pos.x == home.x, "the left stick moves the map, RT zooms in", d);
    button(SDL_GAMEPAD_BUTTON_SOUTH);
    int x = 0, z = 0;
    const bool spot = MapScreen::spot(&x, &z);
    std::snprintf(d, sizeof d, "spot %d at %d, %d, the middle %.1f, %.1f", spot, x, z, c.x, c.z);
    check(spot && std::abs(x - (int)c.x) <= 1 && std::abs(z - (int)c.z) <= 1, "A chooses the block in the middle", d);
    button(SDL_GAMEPAD_BUTTON_EAST);
    const bool let = MapScreen::isOpen() && !MapScreen::spot(&x, &z);
    button(SDL_GAMEPAD_BUTTON_WEST);
    const bool me = view().x == home.x && view().z == home.z;
    button(SDL_GAMEPAD_BUTTON_EAST);
    check(let && me && !MapScreen::isOpen() && !eden_hud_in_menu(), "B lets go of it, X finds the player, B closes", d);
    MapScreen::toggle();
    tick(3);
    button(SDL_GAMEPAD_BUTTON_NORTH);
    const bool list = listed();
    button(SDL_GAMEPAD_BUTTON_EAST);
    const bool back = !listed() && MapScreen::isOpen();
    MapScreen::lookAt(home.x + 9, home.z, 8);
    button(SDL_GAMEPAD_BUTTON_SOUTH);
    const std::string hints = GLW::Focus::debugHints();
    button(SDL_GAMEPAD_BUTTON_WEST);
    const bool asks = GLDialog::active();
    button(SDL_GAMEPAD_BUTTON_EAST);
    std::snprintf(d, sizeof d, "list %d, back %d, asks %d, hints %s", list, back, asks, hints.c_str());
    check(list && back && asks && !GLDialog::active() && Places::list().empty(), "Y lists the places, X saves the spot", d);
    MapScreen::close();
    MapScreen::toggle();
    MapScreen::toPlayer();
    tick(3);
    button(SDL_GAMEPAD_BUTTON_SOUTH);
    button(SDL_GAMEPAD_BUTTON_SOUTH);
    check(!MapScreen::isOpen() && std::fabs(pl()->pos.x - home.x) < 2 && std::fabs(pl()->pos.z - home.z) < 2, "A twice teleports", "");
    tick(30);
}

}  // namespace g_map
}  // namespace harness
