#include "MapScreen.h"
#include "BuildTools.h"
#include "GLDialog.h"
#include "GLWidgets.h"
#include "Graphics.h"
#include "Hud.h"
#include "Input.h"
#include "MapTiles.h"
#include "Menu.h"
#include "PlacesMenu.h"
#include "Player.h"
#include "Resources.h"
#include "StrUtil.h"
#include "World.h"
#include "port/src/seam/ActiveInput.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

extern "C" int eden_ui_wants_cursor(void);   // Input.cpp

namespace MapScreen {

using namespace GLW;

namespace {

const int usage_id = TOUCH_MAP;
const float LEAST = 1 / 16.0f, MOST = 8;   // points a block
const double EDGE = 1 << 17;         // blocks: the map's middle stays from 0 to here
const double BUILD_MS = 10;          // a frame
const float SLOW = 0.4f;             // seconds of building before it says so

struct Widgets {
    GLW::Button back, places, me, out, in, go, save;
    Label title, scale, busy;
    float labelsU = 0, titleW = 0, titleX = 0;
    std::string titleText;
    int scaleBlocks = 0;
    std::string goSays;              // empty = to be labelled
};
Widgets* W;   // made at the first open and kept: a static's end would come after the renderer's

bool g_open = false;
double g_x, g_z;                     // the block in the middle of the map
float g_scale = 1;                   // kept until the game closes
bool g_ready = false;
float g_slow = 0;
bool g_spot = false, g_land = false;
int g_spotX, g_spotZ;
int g_place = -1;                    // the spot is this saved place's
MenuFrame g_frame;
CGRect g_popup;

struct Finger { int touch; float x, y; };
Finger g_finger[2];                  // on the map
int g_fingers = 0;
bool g_moved = false;                // more than a tap
float g_downX, g_downY;
GLW::Button* g_held = NULL;
int g_heldTouch = -1;

World* world() { return World::getWorld; }
CGRect map() { return g_frame.body; }
float midX() { return map().origin.x + map().size.width / 2; }
float midY() { return map().origin.y + map().size.height / 2; }
bool inside(CGRect r, float x, float y) { return x >= r.origin.x && y >= r.origin.y && x < r.origin.x + r.size.width && y < r.origin.y + r.size.height; }
double blockX(float x) { return g_x + (x - midX()) / g_scale; }
double blockZ(float y) { return g_z - (y - midY()) / g_scale; }
void hold() { g_x = std::max(0.0, std::min(EDGE, g_x)); g_z = std::max(0.0, std::min(EDGE, g_z)); }
bool canSave() { return g_place < 0 && g_land && !Places::closed() && !Places::full(); }

const float PIN = 6;                 // OS points, half a pin's width
CGPoint placeAt(size_t i) { const Places::Place& p = Places::list()[i]; return pointOf(p.x, p.z); }
int pinUnder(float x, float y) {     // the nearest whose head is within a finger, or a few points of a mouse
    float best = std::max((float)osPt(PIN + 3), touchFloor() / 2);
    int found = -1;
    for (size_t i = 0; i < Places::list().size(); ++i) {
        const CGPoint c = pinOf(i);
        const float d = std::hypot(c.x - x, c.y - y);
        if (d <= best) { best = d; found = (int)i; }
    }
    return found;
}

void letGo() {   // before a screen over the map: the fingers on it end here
    g_fingers = 0;
    if (g_held) g_held->setPressed(false);
    g_held = NULL;
    Input::getInput()->clearAll();
}
void click() { Resources::getResources->playSound(S_MENU_BUTTON_RELEASE); }

// A pixel is one to two points wide, so a screen takes few tiles.
int level() { return std::max(0, std::min((int)MapTiles::MAX_LEVEL, (int)std::ceil(-std::log2(g_scale)))); }
MapTiles::Rect shown() {
    const CGRect m = map();
    return MapTiles::Rect{blockX(m.origin.x), blockZ(m.origin.y + m.size.height), blockX(m.origin.x + m.size.width), blockZ(m.origin.y)};
}

// The block at (x, y) stays where it is.
void zoom(float times, float x, float y) {
    const double bx = blockX(x), bz = blockZ(y);
    g_scale = std::max(LEAST, std::min(MOST, g_scale * times));
    g_x = bx - (x - midX()) / g_scale;
    g_z = bz + (y - midY()) / g_scale;
    hold();
}

void pick(float x, float y) {
    g_place = pinUnder(x, y);
    const Places::Place* p = g_place < 0 ? NULL : &Places::list()[(size_t)g_place];
    g_spotX = (int)std::floor(p ? p->x : blockX(x));
    g_spotZ = (int)std::floor(p ? p->z : blockZ(y));
    g_land = p || (g_spotX >= 0 && g_spotZ >= 0 && MapTiles::surfaceAt(g_spotX, g_spotZ).top > 0);
    g_spot = true;
    click();
}

// Onto the surface, or into the water, at the middle of the block.
void teleport() {
    const int x = g_spotX, z = g_spotZ;
    const horizon::Cell guess = MapTiles::surfaceAt(x, z);   // the generator's may be a few blocks out
    close();
    Resources::getResources->playSound(S_WARP_HOME_ACTIVATED);   // before the load, which drops sounds
    if (!world()->terrain->warpToPoint((float)x, (float)z, (float)guess.top)) return;   // the status line or the menu says why
    Player* p = world()->player;
    int top = 0;
    for (int y = T_HEIGHT - 1; y >= 0 && !top; --y) {
        const int t = getLandc(x, z, y);
        if (t > 0 && t != TYPE_CLOUD && t != TYPE_BTCLOUD) top = y + 1;
    }
    p->pos = MakeVector(x + 0.5f, top + p->boxheight / 2 + 0.05f, z + 0.5f);
    p->vel = MakeVector(0, 0, 0);
    p->unstick();
    p->lpos = p->pos;
}

void act(GLW::Button* b) {
    if (b == &W->back) close();
    else if (b == &W->me) toPlayer();
    else if (b == &W->out) zoom(1 / 1.5f, midX(), midY());
    else if (b == &W->in) zoom(1.5f, midX(), midY());
    else if (b == &W->places) places();
    else if (b == &W->go && g_place >= 0) go((size_t)g_place);
    else if (b == &W->go) teleport();
    else if (b == &W->save) {
        const Places::Place p = Places::onTop(g_spotX, g_spotZ, MapTiles::surfaceAt(g_spotX, g_spotZ).top);
        g_spot = false;
        letGo();
        PlacesMenu::save(p);
    }
}

GLW::Button* hitButton(float x, float y) {
    GLW::Button* const all[] = {&W->go, &W->save, &W->back, &W->places, &W->me, &W->out, &W->in};   // the spot's buttons lie over the map
    for (GLW::Button* b : all) if ((b != &W->go || g_spot) && (b != &W->save || (g_spot && canSave())) && b->hit(x, y)) return b;
    return NULL;
}

void layout() {
    Widgets& w = *W;
    if (w.labelsU != osPt(1)) {
        w.labelsU = osPt(1);
        const auto bar = [](GLW::Button& b, const char* text) { b.setLabel(text); b.sizeToFit(); };
        bar(w.back, "Back");
        bar(w.places, "Places");
        bar(w.me, "Me");
        bar(w.out, "-");
        bar(w.in, "+");
        w.busy.set("Drawing the map...", TXT_BTN, UITextAlignmentLeft);
        w.titleText.clear();
        w.scaleBlocks = 0;
        w.save.setLabel("Save this place", TXT_BTN);
        w.goSays.clear();
    }
    g_frame = menuFrame();
    const MenuFrame& f = g_frame;
    const CGRect t = f.titlebar;
    const float gap = tokGapBetween(f.barBtnH);
    float right = t.origin.x + t.size.width;
    GLW::Button* const side[] = {&w.in, &w.out, &w.me, &w.places};
    for (GLW::Button* b : side) {
        right -= b->fitWidth();
        b->setRect(f.barButton(right));
        right -= gap;
    }
    w.back.setRect(f.barButton(t.origin.x));
    GLW::Button* const bar[] = {&w.back, &w.places, &w.me, &w.out, &w.in};
    for (GLW::Button* b : bar) titlebarHit(*b);
    float titleW = t.size.width - 2 * (t.origin.x + t.size.width - right);
    w.titleX = t.origin.x + t.size.width / 2;
    if (titleW < osPt(120)) {   // a small phone: in the middle of what the buttons leave
        const float left = t.origin.x + w.back.fitWidth() + gap;
        titleW = std::max((float)osPt(40), right - left);
        w.titleX = (left + right) / 2;
    }
    const WorldNode* n = world()->menu->selected_world;
    const std::string name = n && !n->display_name.empty() ? n->display_name : "Map";
    if (name != w.titleText || titleW != w.titleW) {
        w.titleText = name;
        w.titleW = titleW;
        w.title.setClip(titleW);
        w.title.set(name.c_str(), TXT_TITLE, UITextAlignmentCenter);
    }
    if (g_spot) {
        const std::string says = g_place >= 0 ? "Go to " + Places::list()[(size_t)g_place].name : g_land ? "Teleport here" : "No land here";
        if (w.goSays != says) {
            w.goSays = says;
            w.go.setLabel(says.c_str(), TXT_BTN);
            w.go.setMinWidth(0);
            w.go.setMaxWidth(osPt(240));
            w.go.sizeToFit();
            w.go.setEnabled(g_land);
            w.save.sizeToFit();
        }
        const bool two = canSave();
        const float both = two ? std::max(w.go.fitWidth(), w.save.fitWidth()) : 0;
        w.go.setMinWidth(both);
        w.save.setMinWidth(both);
        const CGRect m = map();
        const CGPoint at = pointOf(g_spotX + 0.5, g_spotZ + 0.5);
        const float pad = osPt(6), step = std::max((float)tok(TOK_BTN) + tokGapBelow(tok(TOK_BTN)), touchFloor()), h = tok(TOK_BTN) + 2 * pad + (two ? step : 0), wide = w.go.fitWidth() + 2 * pad, off = osPt(14), edge = osPt(4);
        float x = at.x + off;
        if (x + wide > m.origin.x + m.size.width - edge) x = at.x - off - wide;
        const auto within = [](float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); };
        x = within(x, m.origin.x + edge, m.origin.x + m.size.width - edge - wide);
        const float y = within(at.y + osPt(8) - h / 2, m.origin.y + edge, m.origin.y + m.size.height - edge - h);
        g_popup = CGRectMake(x, y, wide, h);
        w.go.setRect(CGRectMake(x + pad, y + h - pad - tok(TOK_BTN), 0, tok(TOK_BTN)));
        w.save.setRect(CGRectMake(x + pad, y + pad, 0, tok(TOK_BTN)));
        w.save.setHitRect(hitFor(w.save.rect()));
        w.go.setHitRect(hitFor(w.go.rect()));
    }
}

// ---- drawing
void corners(const float* xy, Color c) {   // a strip of four points, the first three counterclockwise
    float p[12], none[8] = {0};
    for (int i = 0; i < 4; ++i) { p[3 * i] = xy[2 * i] * SCALE_WIDTH; p[3 * i + 1] = xy[2 * i + 1] * SCALE_HEIGHT; p[3 * i + 2] = 0; }
    Pen::textured(false);
    Pen::color(c.r, c.g, c.b, c.a);
    Pen::strip(p, none, 0, 4);
}
void arrow(CGPoint at, float dx, float dy, float s, Color c) {   // pointing (dx, dy)
    const float p[8] = {at.x - 0.6f * dx * s + 0.55f * dy * s, at.y - 0.6f * dy * s - 0.55f * dx * s, at.x + dx * s, at.y + dy * s,
                        at.x - 0.3f * dx * s, at.y - 0.3f * dy * s, at.x - 0.6f * dx * s - 0.55f * dy * s, at.y - 0.6f * dy * s + 0.55f * dx * s};
    corners(p, c);
}
void pin(CGPoint at, float s, float grow, Color c) {   // its tip on the spot
    const float y = at.y + 1.7f * s + grow, tip = at.y - 1.6f * grow;
    const float p[8] = {at.x + s + grow, y, at.x - s - grow, y, at.x, tip, at.x, tip};
    corners(p, c);
}
void drawTiles() {
    static std::vector<MapTiles::Tile> tiles;
    MapTiles::visible(level(), shown(), &tiles);
    Pen::color(1, 1, 1, 1);
    for (const MapTiles::Tile& t : tiles) {
        const CGPoint a = pointOf(t.at.x0, t.at.z1), b = pointOf(t.at.x1, t.at.z0);   // the bottom left, the top right
        const float x0 = a.x * SCALE_WIDTH, y0 = a.y * SCALE_HEIGHT, x1 = b.x * SCALE_WIDTH, y1 = b.y * SCALE_HEIGHT;
        const float p[12] = {x0, y0, 0, x1, y0, 0, x0, y1, 0, x1, y1, 0}, st[8] = {0, 1, 1, 1, 0, 0, 1, 0};
        Pen::textured(true);
        Pen::texture(t.tex);
        Pen::strip(p, st, 0, 4);
    }
}
void drawScale() {
    static const int kBlocks[] = {5, 10, 20, 50, 100, 200, 500, 1000, 2000};
    int blocks = kBlocks[0];
    for (int b : kBlocks) if (b * g_scale <= osPt(110)) blocks = b;
    if (blocks != W->scaleBlocks) {
        W->scaleBlocks = blocks;
        W->scale.set(strf("%d blocks", blocks).c_str(), TXT_BTN, UITextAlignmentLeft);
    }
    const float x = map().origin.x + osPt(10), y = map().origin.y + osPt(10), px = keyline(1), w = blocks * g_scale;
    fill(x - px, y - px, w + 2 * px, 4 * px, kBlack);
    fill(x, y, w, 2 * px, kWhite);
    W->scale.drawShadowed(x, y + osPt(5) + W->scale.height(), kWhite, kBlack);
}

}  // namespace

bool available() { return BuildTools::available(); }
bool isOpen() { return g_open; }

void toPlayer() {
    g_x = world()->player->pos.x;
    g_z = world()->player->pos.z;
    hold();
}

void open() {
    World* w = world();
    if (g_open || !available() || !w || w->game_mode != GAME_MODE_PLAY || !w->terrain->loaded || w->player->dead || GLDialog::active()) return;
    if (!W) W = new Widgets();
    g_open = true;
    g_place = -1;
    g_spot = g_ready = g_moved = false;
    g_slow = 0;
    g_fingers = 0;
    g_held = NULL;
    BuildTools::letGo(BuildTools::BY_KEY);
    BuildTools::letGo(BuildTools::BY_TOUCH);
    BuildTools::letGo(BuildTools::BY_PAD);
    Input::getInput()->clearAll();   // nothing held in play is still held after it
    toPlayer();
    MapTiles::open();
    layout();
}

void close() {
    if (!g_open) return;
    g_open = false;
    PlacesMenu::close();
    MapTiles::close();
    letGo();
}

void places() {
    if (!g_open) return;
    g_spot = false;
    letGo();
    PlacesMenu::open();
}

void go(size_t place) {
    if (place >= Places::list().size()) return;
    const Places::Place p = Places::list()[place];
    close();
    Places::go(p);   // if it could not, the status line or the menu says why
}

void toggle() {
    if (g_open) { close(); return; }
    Hud* h = world() ? world()->hud : NULL;
    if (!h || h->inmenu || eden_ui_wants_cursor()) return;
    if (BuildTools::enabled() && !available()) h->sb->setStatus("The map is single-player only", 3);
    else open();
}

void back() {
    if (g_spot) g_spot = false;
    else close();
}

void steer(float x, float y, float in, float seconds) {
    if (!g_open) return;
    const float reach = osPt(420) * seconds / g_scale;
    g_x += x * reach;
    g_z -= y * reach;
    hold();
    if (in != 0) zoom(std::pow(3.0f, in * seconds), midX(), midY());
    if (x != 0 || y != 0) g_spot = false;
}

void update(float etime) {
    layout();
    if (const float wheel = eden_ui_take_scroll()) {
        float x = midX(), y = midY();
        if (!eden_ui_pointer(&x, &y) || !inside(map(), x, y)) { x = midX(); y = midY(); }
        zoom(std::pow(1.2f, wheel), x, y);
    }
    itouch* touches = Input::getInput()->getTouches();
    for (int i = 0; i < MAX_TOUCHES; ++i) {
        itouch& t = touches[i];
        if (t.inuse == 0 && t.down == M_DOWN) {
            t.inuse = usage_id;   // every touch is this screen's
            const float x = t.mx, y = t.my;
            GLW::Button* b = hitButton(x, y);
            if (b && !g_held) {
                g_held = b;
                g_heldTouch = i;
                b->setPressed(true);
            } else if (!b && inside(map(), x, y) && !(g_spot && inside(g_popup, x, y)) && g_fingers < 2) {
                g_moved = g_fingers > 0;   // a second finger: no longer a tap
                g_finger[g_fingers++] = Finger{i, x, y};
                g_downX = x;
                g_downY = y;
            }
        }
        if (t.inuse == usage_id && t.down == M_RELEASE) {
            const float x = t.mx, y = t.my;
            t.inuse = 0;
            t.down = M_NONE;
            if (g_held && g_heldTouch == i) {
                GLW::Button* b = g_held;
                b->setPressed(false);
                g_held = NULL;
                if (!b->hit(x, y)) continue;
                click();
                act(b);
                if (!g_open) return;
                layout();
                continue;
            }
            for (int f = 0; f < g_fingers; ++f) {
                if (g_finger[f].touch != i) continue;
                if (!g_moved) pick(x, y);
                g_finger[f] = g_finger[--g_fingers];
                break;
            }
        }
    }
    // What the fingers did since the last frame: the map goes with their middle, and grows with the way between them.
    if (g_fingers) {
        float was[2] = {0, 0}, now[2] = {0, 0}, x[2], y[2];
        for (int f = 0; f < g_fingers; ++f) {
            x[f] = touches[g_finger[f].touch].mx;
            y[f] = touches[g_finger[f].touch].my;
            was[0] += g_finger[f].x / g_fingers; was[1] += g_finger[f].y / g_fingers;
            now[0] += x[f] / g_fingers; now[1] += y[f] / g_fingers;
        }
        g_moved = g_moved || std::hypot(x[0] - g_downX, y[0] - g_downY) > osPt(touchFloor() > 0 ? 10 : 5);
        if (g_moved) {
            if (g_fingers == 2) {
                const float before = std::hypot(g_finger[0].x - g_finger[1].x, g_finger[0].y - g_finger[1].y), after = std::hypot(x[0] - x[1], y[0] - y[1]);
                if (before > 1 && after > 1) zoom(after / before, was[0], was[1]);
            }
            g_x -= (now[0] - was[0]) / g_scale;
            g_z += (now[1] - was[1]) / g_scale;
            hold();
            for (int f = 0; f < g_fingers; ++f) { g_finger[f].x = x[f]; g_finger[f].y = y[f]; }
        }
    }
    g_ready = MapTiles::update(level(), shown(), BUILD_MS);
    g_slow = g_ready ? 0 : g_slow + etime;
}

void render() {
    if (!g_open) return;
    layout();
    Widgets& w = *W;
    const bool pad = eden_pad_in_use() != 0;
    begin2D();
    Focus::screen(g_spot ? (const void*)&w.go : (const void*)W, g_spot ? &w.go : NULL, true);
    fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), kScrim);
    bevel(g_frame.panel, BEVEL_WINDOW);
    titlebarFace(g_frame.panel);
    w.title.drawCentered(w.titleX, g_frame.titleY(w.title), kText);
    if (!pad) {   // a controller has buttons for all of these
        w.back.render();
        w.places.render();
        w.me.render();
        w.out.render();
        w.in.render();
    }
    fill(map(), rgb(0x3a3e44));
    clipTo(map());
    drawTiles();
    for (size_t i = 0; i < Places::list().size(); ++i) {
        pin(placeAt(i), osPt(PIN), osPt(2), kBlack);
        pin(placeAt(i), osPt(PIN), 0, rgb(0x6fd0ff));
    }
    const float yaw = world()->player->yaw * (float)M_PI / 180;
    const CGPoint me = pointOf(world()->player->pos.x, world()->player->pos.z);
    arrow(me, std::cos(yaw), -std::sin(yaw), osPt(13), kBlack);
    arrow(me, std::cos(yaw), -std::sin(yaw), osPt(10), kWhite);
    if (g_spot) {
        const CGPoint at = g_place >= 0 ? placeAt((size_t)g_place) : pointOf(g_spotX + 0.5, g_spotZ + 0.5);
        pin(at, osPt(PIN), osPt(2), kBlack);
        pin(at, osPt(PIN), 0, rgb(0xffe14a));
    }
    drawScale();
    if (g_slow > SLOW) w.busy.drawShadowed(map().origin.x + map().size.width - osPt(10) - w.busy.width(), map().origin.y + osPt(10) + w.busy.height(), kWhite, kBlack);
    clipOff();
    if (g_spot) {
        bevel(g_popup, BEVEL_WINDOW);
        w.go.render();
        if (canSave()) w.save.render();
    } else if (pad) {   // what A taps: the block in the middle
        const float s = osPt(9), px = keyline(1);
        fill(midX() - s, midY() - 1.5f * px, 2 * s, 3 * px, kBlack);
        fill(midX() - 1.5f * px, midY() - s, 3 * px, 2 * s, kBlack);
        fill(midX() - s + px, midY() - 0.5f * px, 2 * (s - px), px, kWhite);
        fill(midX() - 0.5f * px, midY() - s + px, px, 2 * (s - px), kWhite);
        Focus::button(&g_spotX, CGRectMake(midX() - s, midY() - s, 2 * s, 2 * s), false);
        Focus::hint(Focus::PAD_A, "Choose");
    }
    if (pad) {
        if (!g_spot) Focus::hint(Focus::PAD_X, "Me");
        else if (canSave()) Focus::hint(Focus::PAD_X, "Save", &w.save);
        Focus::hint(Focus::PAD_Y, "Places");
        Focus::hint(Focus::PAD_LT, "Out");
        Focus::hint(Focus::PAD_RT, "In");
    }
    Pen::color(1, 1, 1, 1);
    end2D();
}

View view() { return View{g_x, g_z, g_scale, level(), g_ready}; }
void lookAt(double x, double z, float scale) {
    g_x = x;
    g_z = z;
    g_scale = std::max(LEAST, std::min(MOST, scale));
    g_ready = false;
    hold();
}
bool spot(int* x, int* z) {
    if (g_spot && x && z) { *x = g_spotX; *z = g_spotZ; }
    return g_open && g_spot;
}
CGPoint pinOf(size_t place) { const CGPoint p = placeAt(place); return CGPointMake(p.x, p.y + osPt(PIN)); }
CGPoint pointOf(double x, double z) { return CGPointMake(midX() + (float)((x - g_x) * g_scale), midY() - (float)((z - g_z) * g_scale)); }
CGRect controlRect(const char* which) {
    if (!g_open) return CGRectMake(0, 0, 0, 0);
    layout();
    if (!std::strcmp(which, "back")) return W->back.rect();
    if (!std::strcmp(which, "places")) return W->places.rect();
    if (!std::strcmp(which, "me")) return W->me.rect();
    if (!std::strcmp(which, "out")) return W->out.rect();
    if (!std::strcmp(which, "in")) return W->in.rect();
    if (!std::strcmp(which, "map")) return map();
    if (!std::strcmp(which, "go") && g_spot) return W->go.rect();
    if (!std::strcmp(which, "save") && g_spot && canSave()) return W->save.rect();
    return CGRectMake(0, 0, 0, 0);
}

}  // namespace MapScreen
