// G.4: split out of the old eden_main_native.cpp (see harness.h). Mode group "shots".
#include "../../../Classes/BuildTools.h"
#include "../../../Classes/PrefabMenu.h"
#include "../../../Classes/MapScreen.h"
#include "../../../Classes/Places.h"
#include "../../../Classes/Prefab.h"
#include "harness.h"
#include "../../../Classes/Globals.h"
#include "../../../Classes/Player.h"
#include "../../../Classes/Camera.h"
#include "../../../Classes/Model.h"
#include "../../../Classes/FileManager.h"
#include "../../../Classes/WorldTrailer.h"
#include <cmath>
#include "eden_fs.h"
#include "eden_text_raster.h"
#include "../render/render_internal.h"
#include "../seam/DisplayProfile.h"
#include "../../../Classes/BlockIcon.h"
#include "../../../Classes/BlockRegistry.h"
#include "../../../Classes/Graphics.h"
#include "../../../Classes/DebugMenu.h"
#include "../../../Classes/ServerMenu.h"
#include "../../../Classes/ModMenuScreen.h"
#include "../../../Classes/ModScript.h"
#include "../../../Classes/UIIcons.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/Hotbar.h"
#include "../../../Classes/ToolWheel.h"
#include "../../../Classes/statusbar.h"
extern "C" float eden_ui_raster_density(void);   // seam/DisplayProfile.cpp
extern "C" { int eden_settings_count(void); const char* eden_settings_key(int i); void eden_settings_set_text(int, const char*); }   // K.3-6

using namespace harness;

namespace harness {
namespace g_shots {

bool write_bmp(const char* path, int w, int h, const std::vector<unsigned char>& rgba) {
    FILE* f = std::fopen(path, "wb");
    if (!f) { std::fprintf(stderr, "[eden-shot] cannot open %s\n", path); return false; }
    const int rowBytes = ((w * 3) + 3) & ~3;          // BMP rows are 4-byte aligned
    const int imageBytes = rowBytes * h;
    unsigned char hdr[54] = {0};
    auto put32 = [&](int off, unsigned v) {
        hdr[off] = v & 0xff; hdr[off+1] = (v >> 8) & 0xff;
        hdr[off+2] = (v >> 16) & 0xff; hdr[off+3] = (v >> 24) & 0xff;
    };
    hdr[0] = 'B'; hdr[1] = 'M';
    put32(2, 54 + imageBytes); put32(10, 54);
    put32(14, 40); put32(18, (unsigned)w); put32(22, (unsigned)h);
    hdr[26] = 1; hdr[28] = 24;                         // 1 plane, 24 bpp, BI_RGB
    put32(34, (unsigned)imageBytes);
    std::fwrite(hdr, 1, sizeof(hdr), f);
    std::vector<unsigned char> row((size_t)rowBytes, 0);
    for (int y = 0; y < h; ++y) {                      // glReadPixels is already bottom-up
        const unsigned char* src = rgba.data() + (size_t)y * w * 4;
        for (int x = 0; x < w; ++x) {
            row[(size_t)x * 3 + 0] = src[(size_t)x * 4 + 2];   // B
            row[(size_t)x * 3 + 1] = src[(size_t)x * 4 + 1];   // G
            row[(size_t)x * 3 + 2] = src[(size_t)x * 4 + 0];   // R
        }
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    return true;
}

// Draws one more frame WITHOUT presenting it and reads the whole back buffer, the same trick
// run_smoke()'s centre readback uses — a presented frame's back buffer is undefined after
// SDL_GL_SwapWindow, so reading it after the fact is a race with the driver.
// `overlay`, when given, draws over that frame before the readback (the `kit` page's way in).
static bool g_shotPinned = false;   // G.5b-1: run_shot()'s determinism pin is on
bool g_fitGate = false;   // I.3: --fit-selftest runs run_shot()'s tour and checks instead of shooting
void fit_check(const char* label);   // defined after check()
void mod_hud_check();                // likewise

bool capture(const char* label, void (*overlay)()) {
    if (g_fitGate) {
        GLW::debugRecordControls(true);
        eden_native_gl_set_present(0);
        tick(1);
        eden_native_gl_set_present(1);
        if (!overlay) fit_check(label);   // the kit page is a demo sheet, not a screen
        GLW::debugRecordControls(false);
        return true;
    }
    int w = 0, h = 0;
    eden_gl_context_get_drawable_size(&w, &h);
    if (w <= 0 || h <= 0) { std::fprintf(stderr, "[eden-shot] no drawable\n"); return false; }
    if (g_shotPinned && World::getWorld && World::getWorld->menu && World::getWorld->menu->menu_back) {
        World::getWorld->menu->menu_back->reset();   // the clouds/pinwheel do not depend on how long a page waited
        eden_rng_seed(1);
    }
    eden_native_gl_set_present(0);
    tick(1);
    if (overlay) overlay();
    std::vector<unsigned char> px((size_t)w * h * 4);
    R::readPixels(0, 0, w, h, px.data());
    eden_native_gl_set_present(1);
    if (g_opt.safeL > 0 || g_opt.safeT > 0 || g_opt.safeR > 0 || g_opt.safeB > 0) {
        // I.0: tint the unsafe bands (island / home bar) red so a shot shows what the hand covers.
        // Rows are bottom-up, so the "top" inset is the last rows. Window points -> drawable pixels.
        int sw = 0, sh = 0;
        if (eden_native_gl_window()) SDL_GetWindowSize(eden_native_gl_window(), &sw, &sh);
        if (sw > 0 && sh > 0) {
            const float kx = (float)w / sw, ky = (float)h / sh;
            const int L = (int)(g_opt.safeL * kx), R = (int)(g_opt.safeR * kx);
            const int T = (int)(g_opt.safeT * ky), B = (int)(g_opt.safeB * ky);
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                if (x < L || x >= w - R || y < B || y >= h - T) {
                    unsigned char* q = px.data() + ((size_t)y * w + x) * 4;
                    q[0] = (unsigned char)((q[0] + 255 * 2) / 3); q[1] = (unsigned char)(q[1] * 2 / 3); q[2] = (unsigned char)(q[2] * 2 / 3);
                }
            }
        }
    }
    char path[1024];
    std::snprintf(path, sizeof(path), "%s-%s.bmp",
                  g_opt.shot.empty() ? "eden-shot" : g_opt.shot.c_str(), label);
    if (!write_bmp(path, w, h, px)) return false;
    int ww = 0, wh = 0, wp = 0, hp = 0;
    if (eden_native_gl_window()) {
        SDL_GetWindowSize(eden_native_gl_window(), &ww, &wh);
        SDL_GetWindowSizeInPixels(eden_native_gl_window(), &wp, &hp);
    }
    std::printf("[eden-shot] %s -> %s (drawable %dx%d, window %dx%d pt / %dx%d px, "
                "point space %.0fx%.0f)\n",
                label, path, w, h, ww, wh, wp, hp, SCREEN_WIDTH, SCREEN_HEIGHT);
    std::printf("[eden-shot]   player %s\n", eden_debug_player_state());
    std::printf("[eden-shot]   geom   %s\n", eden_debug_terrain_geometry());
    std::fflush(stdout);
    return true;
}


// --shot's `kit` pages, drawn by the harness over the main-menu frame: the controls are the subject, not a screen.
// `kit` is a settings-shaped window with one row of each kind, laid out as the design's example window (so at
// 568x320 the two can be laid side by side); `kit-parts` is every loose part in every state. Built once (labels
// are texture uploads).
static void kit_window(const char* title, GLW::Label& label, GLW::Button& back, const GLW::RailFrame& f) {
    using namespace GLW;
    if (label.empty()) {
        label.set(title, TXT_TITLE, UITextAlignmentCenter);
        back.setLabel("Back");
        back.sizeToFit();
    }
    fill(CGRectMake(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT), kScrim);
    bevel(f.panel, BEVEL_WINDOW);
    titlebarFace(f.panel);
    back.setRect(f.barButton(f.titlebar.origin.x));
    back.render();
    label.drawChrome(f.panel.origin.x + f.panel.size.width * 0.5f, f.titleY(label), kText, kWhite);
}

void render_kit_page() {
    using namespace GLW;
    struct Kit { IconRail rail; GLW::Button back; Label title; RowList rows; };
    static Kit* k = nullptr;
    if (!k) {
        k = new Kit;
        const int icons[] = { UIICON_WRENCH, UIICON_VOLUME_2, UIICON_GAMEPAD_2, UIICON_KEYBOARD,
                              UIICON_MONITOR, UIICON_FLASK_CONICAL, UIICON_HARD_DRIVE, UIICON_SETTINGS,
                              UIICON_SQUARE, UIICON_MOUNTAIN, UIICON_PLAY, UIICON_INFO };
        k->rail.setTiles(icons, 12);              // 12 > what fits: the rail scrolls
        k->rail.setEnabled(3, false);
        k->rail.setSelected(0);
        std::vector<RowList::Row> rows;
        auto add = [&](RowList::Kind kind, const char* t, const char* h) -> RowList::Row& {
            rows.push_back(RowList::Row());
            rows.back().kind = kind; rows.back().title = t; rows.back().hint = h;
            return rows.back();
        };
        add(RowList::SECTION, "Category Title", "");
        add(RowList::TOGGLE, "Label toggle", "").on = true;
        { RowList::Row& r = add(RowList::ITEM, "Label link to separate page", ""); r.arrow = true; r.detail = "Contextual label"; }
        add(RowList::SECTION, "List of mutually exclusive options with radio buttons", "");
        add(RowList::RADIO, "Item 1", "");
        add(RowList::RADIO, "Item 2", "Some items have short additional copy like this.").on = true;
        add(RowList::SECTION, "Other controls", "");
        add(RowList::SEGMENT, "Segmented control", "").options = { "Off", "Classic", "Smooth" };
        { RowList::Row& r = add(RowList::SLIDER, "Slider example", ""); r.step = 0.01f; r.value = 0.26f; r.readout = "35%"; }
        add(RowList::SECTION, "The rest", "");
        { RowList::Row& r = add(RowList::CHOICE, "Graphics preset", "Low, Default or High."); r.options = { "Default" }; }
        { RowList::Row& r = add(RowList::TOGGLE, "Hostile creatures", "Muted: its parent is off."); r.on = true; r.muted = true; r.child = true; }
        { RowList::Row& r = add(RowList::ITEM, "Disabled link", ""); r.arrow = true; r.enabled = false; }
        { RowList::Row& r = add(RowList::RADIO, "Disabled radio", ""); r.on = true; r.enabled = false; }
        { RowList::Row& r = add(RowList::FIELD, "World name", ""); r.text = "Skylands"; r.maxBytes = 49; r.detail = "Random"; }
        { RowList::Row& r = add(RowList::BUTTON, "Remove", "A hint that is long enough to need a second line on a phone, so the row "
                                                          "grows past the fixed height and its button stays centred."); r.text = "Remove"; r.danger = true; }
        { RowList::Row& r = add(RowList::VALUE, "World type", ""); r.value_text = "Classic"; }
        k->rows.setRows(rows);
    }
    const RailFrame f = railFrame();
    k->rail.setRect(f.rail);
    k->rows.layout(f.content, f.bar);
    begin2D();
    kit_window("Page Title", k->title, k->back, f);
    k->rail.render();
    k->rows.render();
    end2D();
}

void render_kit_parts_page() {
    using namespace GLW;
    static const char* const kTone[] = { "Primary", "Action", "Delete", "Info", "Default", "Worlds" };
    static const int kTabsN[3] = { 2, 3, 3 };
    static const char* const kTabs[3][3] = { { "Label", "Label", "" }, { "Label", "Label", "Label" }, { "Suggested", "Show all", "Custom" } };
    struct Parts {
        GLW::Button back, small[6], large[6], down, downGreen, off, muted, iconText, tile;
        Label title, head, beta, exp, mod;
        TabRail tabs[3];
        ListRow rows[3];
        Slider sl[3];
        Toggle tog[3];
    };
    static Parts* k = nullptr;
    if (!k) {
        k = new Parts;
        for (int i = 0; i < 6; ++i) {
            k->small[i].setLabel(kTone[i]);             k->small[i].setTone((GLW::Button::Tone)i); k->small[i].sizeToFit();
            k->large[i].setLabel(kTone[i], TXT_BTN_L);  k->large[i].setTone((GLW::Button::Tone)i);
        }
        k->down.setLabel("Held");      k->down.setPressed(true);      k->down.sizeToFit();
        k->downGreen.setLabel("Held"); k->downGreen.setPressed(true); k->downGreen.setTone(GLW::Button::TONE_POSITIVE); k->downGreen.sizeToFit();
        k->off.setLabel("Disabled");   k->off.setEnabled(false);      k->off.sizeToFit();
        k->muted.setLabel("Muted");    k->muted.setMuted(true);       k->muted.sizeToFit();
        k->iconText.setLabel("Play");  k->iconText.setIcon(UIICON_PLAY); k->iconText.sizeToFit();
        k->tile.setIcon(UIICON_PLUS);
        k->head.set("Category Title", TXT_BTN, UITextAlignmentLeft);
        k->beta.set("BETA", TXT_BADGE, UITextAlignmentLeft);
        k->exp.set("EXP", TXT_BADGE, UITextAlignmentLeft);
        k->mod.set("MOD", TXT_BADGE, UITextAlignmentLeft);
        for (int i = 0; i < 3; ++i) { k->tabs[i].setTabs(kTabs[i], kTabsN[i]); k->tabs[i].setSelected(0); }
        const char* const names[3] = { "Selected world", "World with badges", "A world whose name is far too long for the row it is in, so it is cut" };
        for (int i = 0; i < 3; ++i) { k->rows[i].setTitle(names[i]); k->rows[i].setSelected(i == 0); k->rows[i].setLast(i == 2); }
        k->rows[0].setDetail("2026-12-22");
        k->rows[1].setBadges(true, true);
        k->rows[2].setBadges(true, false);
        for (int i = 0; i < 3; ++i) { k->sl[i].setRange(0, 1, 0); k->sl[i].setValue(i * 0.5f); }
        k->tog[0].setOn(true);
        k->tog[2].setOn(true); k->tog[2].setMuted(true);
    }
    const RailFrame f = railFrame();
    begin2D();
    kit_window("Parts", k->title, k->back, f);
    const CGRect C = CGRectMake(f.rail.origin.x, f.content.origin.y, f.bar.origin.x + f.bar.size.width - f.rail.origin.x, f.content.size.height);
    bevel(C, BEVEL_CONTENT);
    const float left = C.origin.x + osPt(8), gap = osPt(6);
    float x = left, y = C.origin.y + C.size.height - osPt(6);
    auto put = [&](GLW::Button& b, float w, float h) { b.setRect(CGRectMake(x, y - h, w, h)); b.render(); x += b.rect().size.width + gap; };
    auto line = [&](float h) { y -= h + osPt(7); x = left; };
    const float sh = tok(TOK_BTN), lh = tok(TOK_BTN_L);
    for (GLW::Button& b : k->small) put(b, 0, sh);
    put(k->tile, sh, sh);
    line(sh);
    for (GLW::Button* b : { &k->down, &k->downGreen, &k->off, &k->muted, &k->iconText }) put(*b, 0, sh);
    x += gap;
    for (const Label* l : { &k->beta, &k->exp, &k->mod }) { badge(x, y - sh * 0.5f, *l, l == &k->mod ? kBadgeBlue : kBadgeAmber); x += badgeWidth(*l) + gap; }
    line(sh);
    const float lw = (C.size.width - osPt(16) - 5 * gap) / 6.0f;
    for (GLW::Button& b : k->large) put(b, lw, lh);
    line(lh);
    y -= osPt(3);   // the frames
    for (int i = 0; i < 3; ++i) {
        const float w = i == 2 ? C.origin.x + C.size.width - osPt(8) - x : osPt(141);
        k->tabs[i].setRect(CGRectMake(x, y - sh, w, sh));
        k->tabs[i].render();
        x += w + gap;
    }
    line(sh + osPt(3));
    for (Slider& s : k->sl) { s.setRect(CGRectMake(x, y - sh, osPt(120), sh)); s.render(); x += osPt(120) + gap; }
    x += gap;
    for (int i = 0; i < 2; ++i) { radio(CGRectMake(x, y - osPt(20.5f), osPt(17), osPt(17)), i == 1); x += osPt(23); }
    for (int i = 0; i < 2; ++i) { arrowTile(CGRectMake(x, y - sh, sh, sh), i == 1); x += sh + gap; }
    line(sh);
    for (Toggle& t : k->tog) { t.setRect(CGRectMake(x, y - Toggle::designH(), Toggle::designW(), Toggle::designH())); t.render(); x += Toggle::designW() + gap; }
    progressBar(CGRectMake(x, y - osPt(18), osPt(141), osPt(12)), 0.4f);
    line(Toggle::designH());
    categoryHeader(CGRectMake(C.origin.x + keyline(1), y - osPt(18), C.size.width - keyline(2), osPt(18)), k->head);
    y -= osPt(18);
    for (ListRow& r : k->rows) {
        if (y - tok(TOK_ROW) < C.origin.y) break;
        r.setRect(CGRectMake(C.origin.x, y - tok(TOK_ROW), C.size.width, tok(TOK_ROW)));
        r.render();
        y -= tok(TOK_ROW);
    }
    end2D();
}

// UX.8-2: the `icons` pages: every stock block as BlockIcon draws it, plus a painted few, a mod block
// (a registered definition, never placed), the missing block, a colour swatch and an empty slot. Drawn full-screen over the
// in-world frame (the flat icons load with a world). Row-major in block id from 1 (id = row*cols + col + 1; 15 columns at 1136 wide with 64 px cells); the log carries the legend.
struct IconItem { int kind; int type; int colour; };   // kind 0 stock, 1 mod, 2 swatch, 3 empty
static std::vector<IconItem> g_iconItems;
static float g_iconCell = 64;
static size_t g_iconFirst = 0, g_iconCount = 0;
static int g_iconCols = 1;

void render_icons_page() {
    using namespace GLW;
    const float sc = IS_IPAD ? SCALE_WIDTH : 1.0f;
    Pen::depthTest(false);
    Pen::blend(true);
    Pen::blendFunc(::R::B_ALPHA);
    Pen::textured(true);
    ::R::begin2D(SCREEN_WIDTH * sc, SCREEN_HEIGHT * sc, 1.0f);
    ::Graphics::fillRect(0, 0, SCREEN_WIDTH * sc, SCREEN_HEIGHT * sc, 0.16f, 0.16f, 0.16f, 1.0f);   // the in-game chrome's dark ground
    const float gap = 8, cell = g_iconCell;
    for (size_t i = 0; i < g_iconCount; ++i) {
        const IconItem& it = g_iconItems[g_iconFirst + i];
        const int col = (int)i % g_iconCols, row = (int)i / g_iconCols;
        const float x = gap + col * (cell + gap), y = SCREEN_HEIGHT - gap - (row + 1) * (cell + gap) + gap;
        const CGRect r = CGRectMake(x * sc, y * sc, cell * sc, cell * sc);
        ::Graphics::fillRect(r.origin.x, r.origin.y, r.origin.x + r.size.width, r.origin.y + r.size.height, 0, 0, 0, 0.55f);
        const CGRect in = CGRectMake(r.origin.x + 4 * sc, r.origin.y + 4 * sc, r.size.width - 8 * sc, r.size.height - 8 * sc);
        Pen::textured(true);
        Pen::color(1, 1, 1, 1);
        if (it.kind == 0) {
            BlockIcon::draw(it.type, it.colour, in);
            if (it.colour) BlockIcon::chip(it.colour, in);
        } else if (it.kind == 1) {
            BlockIcon::drawMod("icons:marble", it.colour, in);
        } else if (it.kind == 2) {
            BlockIcon::drawSwatch(it.colour, in);
        } else {
            BlockIcon::drawEmpty(in);
        }
    }
    ::R::end2D();
}

static void shoot_icon_pages() {
    BlockRegistry::BlockDef d = BlockRegistry::defLike("icons:marble", TYPE_STONE);
    d.faces[5] = d.faces[0];
    const bool haveDef = BlockRegistry::registerDef(d);
    g_iconItems.clear();
    for (int t = 1; t <= STOCK_BLOCK_MAX; ++t) g_iconItems.push_back({0, t, 0});
    g_iconItems.push_back({0, TYPE_STONE, 12});
    g_iconItems.push_back({0, TYPE_GRASS, 30});
    g_iconItems.push_back({0, TYPE_WOOD_RAMP1, 20});
    g_iconItems.push_back({0, TYPE_WOOD_SIDE3, 20});
    g_iconItems.push_back({0, TYPE_TNT, 12});
    g_iconItems.push_back({0, TYPE_FLOWER, 40});
    if (haveDef) { g_iconItems.push_back({1, 0, 0}); g_iconItems.push_back({1, 0, 12}); }
    g_iconItems.push_back({0, 200, 0});            // a palette byte with no definition: the missing block
    g_iconItems.push_back({2, 0, 12});
    g_iconItems.push_back({2, 0, 40});
    g_iconItems.push_back({3, 0, 0});
    std::printf("[eden-shot] icons legend: row-major, block id 1..%d, then painted stone/grass/wood_ramp1/wood_side3/tnt/flower, "
                "mod block x2, missing(200), swatch x2, empty\n", STOCK_BLOCK_MAX);
    const float sizes[2] = {64, 32};
    for (int si = 0; si < 2; ++si) {
        g_iconCell = sizes[si];
        const float cell = g_iconCell + 8;
        g_iconCols = std::max(1, (int)((SCREEN_WIDTH - 8) / cell));
        const int rows = std::max(1, (int)((SCREEN_HEIGHT - 8) / cell));
        const size_t per = (size_t)g_iconCols * rows;
        int page = 1;
        for (size_t first = 0; first < g_iconItems.size(); first += per, ++page) {
            g_iconFirst = first;
            g_iconCount = std::min(per, g_iconItems.size() - first);
            char label[32];
            std::snprintf(label, sizeof(label), "icons%s%s%s", si ? "32" : "", page > 1 ? "-" : "", page > 1 ? std::to_string(page).c_str() : "");
            capture(label, render_icons_page);
        }
    }
    if (haveDef) BlockRegistry::unregisterDef("icons:marble");
}

// MPR.7: what a player sees inside a session, with no server: chat as a bar, full and over a keyboard, the Players
// tile with names of full length, the HUD feed and the Disconnected dialog. From the main menu and back to it.
struct MenuLink : MpWorld::Link {   // a server that agreed on `menu` and answers what the page wants
    void pump() override {}
    void sendLine(const char*) override {}
    void release() override {}
    bool offersMenu() const override { return true; }
};

// MPR.10a: the server menu, as ewb-server writes one for a moderator, then one at every cap.
static void server_menu_pages() {
    auto show = [](const std::vector<std::string>& lines) {
        eden_net::MpMenuReader r;
        eden_net::MpMenu m;
        for (const std::string& l : lines) if (r.line("EMOD:menu:" + l, m)) ServerMenu::setMenu(m);
        tick(5);
    };
    auto begin = [](const char* login) { return std::string("begin\ttitle=Castle Build\tlevel=1\tfrozen=0\tlogin=") + login; };
    auto tap = [](CGRect r) { ui_tap_rect(r); tick(3); };
    ServerMenu::open();
    tick(5);
    capture("session-menu-asking");
    std::vector<std::string> menu = {begin("needed"), "tab\ttitle=You", "item\tlabel=Log in\trun=/login {PIN:pin}",
        "item\tlabel=Send a private message\trun=/msg {Player:player} {Message:text}", "item\tlabel=Reply to the last whisper\trun=/r {Message:text}",
        "item\tlabel=Report a player\thint=tell staff about a player\trun=/report {Player:player} {What happened:text}",
        "tab\ttitle=Travel", "item\tlabel=Return to spawn\trun=/spawn\tflags=moves", "item\tlabel=Back to last session\thint=return to where you were last session\trun=/last\tflags=moves",
        "tab\ttitle=Build", "item\tlabel=First corner here\thint=first corner (default: your feet)\trun=//pos1", "item\tlabel=Fill\thint=fill the selection\trun=//set {Block:block} {Color:color?}",
        "item\tlabel=Replace around you\trun=//replacenear {Radius:number} {Old block:block} {New block:block} {New color:color?} {Only this old color:color?}",
        "item\tlabel=Who changed a block\thint=who changed a block (default: the last one inspected, or //pos1)\trun=/blame",
        "tab\ttitle=Staff", "item\tlabel=Who is online\trun=/who", "item\tlabel=Freeze a player\thint=stop a player editing (default: until lifted)\trun=/freeze {Player:player} {Minutes:number?} {Reason:text?}",
        "item\tlabel=Kick a player\thint=disconnect a player\trun=/kick {Player:player} {Minutes:number?} {Reason:text?}\tflags=confirm", "end"};
    show(menu);
    if (GLW::TextField* f = ServerMenu::field(0)) f->setText("123456");
    capture("session-menu-login");
    menu[0] = begin("done");
    menu.erase(menu.begin() + 2);
    show(menu);
    ServerMenu::reply("Logged in as Sam. Your level is 1.");
    ServerMenu::reply("2 open reports: /reports lists them.");
    capture("session-menu");
    tap(ServerMenu::tabRect(2));
    capture("session-menu-build");
    tap(ServerMenu::tabRect(3));
    CGRect r;
    if (ServerMenu::rowRect(ServerMenu::rowOf("Freeze a player"), &r)) tap(r);
    capture("session-menu-form");
    auto tapRow = [&](const char* title) { CGRect at; if (ServerMenu::rowRect(ServerMenu::rowOf(title), &at)) tap(at); };
    tapRow("Player");
    capture("session-menu-pick-player");
    tapRow("Leave empty");   // none: a required field
    if (GLW::TextField* f = ServerMenu::field(0)) f->setText("Kim");
    tap(ServerMenu::controlRect("use"));
    if (GLW::TextField* f = ServerMenu::field(1)) { f->setText("ten"); f->focus(); }
    eden_native_debug_set_keyboard_top(SCREEN_HEIGHT * 0.55f);
    tick(5);
    capture("session-menu-keyboard");
    eden_native_debug_set_keyboard_top(-2.0f);
    ServerMenu::back();
    tap(ServerMenu::tabRect(2));
    tapRow("Fill");
    tapRow("Block");
    capture("session-menu-pick-block");
    ServerMenu::back();
    tapRow("Color");
    ServerMenu::back();
    tapRow("Block");
    tapRow("Air");
    tapRow("Color");
    capture("session-menu-pick-color");
    ServerMenu::back();
    ServerMenu::back();
    tap(ServerMenu::tabRect(3));
    tapRow("Kick a player");
    tapRow("Player");
    if (GLW::TextField* f = ServerMenu::field(0)) f->setText("Kim");
    tap(ServerMenu::controlRect("use"));
    tap(ServerMenu::controlRect("send"));
    capture("session-menu-confirm");
    GLDialog::dismiss();
    ServerMenu::back();
    std::vector<std::string> big = {std::string("begin\tlogin=done\ttitle=") + std::string(40, 'W')};
    for (int t = 0; t < 8; ++t) {
        big.push_back("tab\ttitle=" + std::string(40, 'W'));
        for (int i = 0; i < 6; ++i) big.push_back("item\tlabel=" + std::string(40, 'W') + "\thint=" + std::string(200, 'W') + "\trun=/x {" + std::string(200, 'W') + ":text}");
    }
    big.push_back("end");
    show(big);
    for (int i = 0; i < 80; ++i) ServerMenu::reply(std::string(300, 'W'));
    capture("session-menu-hostile");
    if (ServerMenu::rowRect(2, &r)) tap(r);
    capture("session-menu-hostile-form");
    ServerMenu::close();
    tick(2);
}

static void session_pages() {
    static MenuLink menuLink;
    MpWorld::beginSession("castle.example", 27015, "Castle Build");
    MpWorld::setSpawn(65536.5f, 34.0f, 65536.5f);
    if (!MpWorld::openSession() || !tick_until([] { return game_mode() == 1; }, 60000, "the session world")) return;
    tick(60);
    const double at[2][6] = {{65540.5, 34, 65526.5, 0, 0, 0}, {65532.5, 34, 65524.5, 0, 0, 0}};
    MpWorld::peerSeen("Kim", 2, 0, at[0]);
    MpWorld::peerSeen("WWWWWWWWWWWWWWWWWWWW", 1, 0, at[1]);
    ChatFeed::addWire(true, "", "Welcome, Sam! (Character Type: 1)");
    ChatFeed::addWire(true, "", "Welcome to Castle Build. No griefing. /help lists the commands.");
    ChatFeed::addWire(false, "Kim", "anyone near spawn? I found a cave with a lot of gold in it");
    ChatFeed::addWire(false, "WWWWWWWWWWWWWWWWWWWW", "on my way");
    ChatFeed::addWire(false, "", "[Kim whispers] don't tell the others", ChatFeed::K_WHISPER);
    ChatFeed::addWire(false, "Robo", "Ask me about /home.", ChatFeed::K_BOT);
    ChatFeed::addWire(true, "", "Returned to spawn.", ChatFeed::K_REPLY);
    ChatFeed::addWire(false, "", "[Alert] Kim is breaking blocks fast", ChatFeed::K_STAFF);
    MpWorld::setLink(&menuLink);
    tick(5);
    capture("session-hud");
    server_menu_pages();
    ConsoleMenu* cm = World::getWorld->menu->console;
    eden_chat_open(0);
    tick(5);
    capture("session-chat-bar");
    cm->setCollapsed(false);
    tick(5);
    capture("session-chat");
    eden_native_debug_set_keyboard_top(SCREEN_HEIGHT * 0.55f);
    tick(5);
    capture("session-chat-keyboard");
    eden_native_debug_set_keyboard_top(-2.0f);
    cm->showTab(ConsoleMenu::TAB_PLAYERS);
    tick(5);
    capture("session-players");
    cm->close();
    eden_tap_hud_button_begin(0); tick(6); eden_tap_hud_button_end(0); tick(10);
    capture("session-pause");
    eden_tap_hud_button_begin(0); tick(6); eden_tap_hud_button_end(0); tick(10);
    static const char* const kLost[] = {"Reconnect", "Exit"};
    GLDialog::show("Disconnected", "The server closed the connection. It said: \"You were kicked by the operator.\"", kLost, 2, nullptr);
    tick(5);
    capture("session-lost");
    GLDialog::dismiss();
    tick(2);
    quit_to_menu();
    tick(5);
}

int run_shot() {
    const char* name = g_opt.world.empty() ? "shot" : g_opt.world.c_str();
    // No vsync: a capture needs drawn frames, not paced ones, and a vsync-blocked swap never
    // returns while the display is asleep or locked (2026-10-06: --shot sat at tick 0 for minutes
    // on an unattended Mac).
    SDL_GL_SetSwapInterval(0);
    // G.5b-1: the tour is the 2D kit's A/B, so it gets --scene-shot's determinism: engine time in fixed
    // 1/60 s steps, the engine RNG pinned, user input and focus events dropped.
    struct Pin {
        bool on;
        explicit Pin(bool o) : on(o) {
            if (!on) return;
            g_ignoreUserInput = true;
            g_app->setFixedEtime(1.0f / 60.0f);
            eden_rng_seed(1);
            g_shotPinned = true;
        }
        ~Pin() {
            if (!on) return;
            g_app->setFixedEtime(0.0f);
            eden_rng_unpin();
            g_ignoreUserInput = false;
            g_shotPinned = false;
        }
    } pin(!g_fitGate);
    tick(180);
    // I.7: -home is the first screen; -menu stays the world list ("My Worlds").
    if (World::getWorld && World::getWorld->menu) World::getWorld->menu->showHome(true);
    tick(4);
    capture("home");
    if (World::getWorld && World::getWorld->menu) World::getWorld->menu->showabout = true;
    tick(4);
    capture("about");
    if (World::getWorld && World::getWorld->menu) World::getWorld->menu->showabout = false;
    if (World::getWorld && World::getWorld->menu) World::getWorld->menu->showHome(false);
    tick(4);
    capture("menu");
    // UX.7: the focus ring (Tab twice: Back, New) and the hover tint (the pointer on Back).
    // The tour never runs the input tick, so the focus model is stepped by hand here and nowhere else:
    // every other page draws with no ring and no tint, as before.
    if (World::getWorld && World::getWorld->menu && GLW::touchFloor() <= 0.0f) {
        const CGRect pr = World::getWorld->menu->controlRect("back");
        eden_native_debug_set_pointer(pr.origin.x + pr.size.width * 0.5f, pr.origin.y + pr.size.height * 0.5f, 1);
        eden_ui_focus_frame();
        for (int i = 0; i < 2; ++i) eden_ui_focus_key(GLW::Focus::K_TAB);
        tick(1);
        eden_ui_focus_frame();
        capture("menu-focus");
        eden_native_debug_set_pointer(0, 0, -1);
        eden_ui_focus_key(GLW::Focus::K_POINTER);
        eden_ui_focus_frame();
        eden_ui_focus_frame();                 // two swaps with no render between: no owner, nothing live
    }
    capture("kit", render_kit_page);
    capture("kit-parts", render_kit_parts_page);

    // Stage 5.9: Get Worlds, on the archive tab and on the current server's, each with its first
    // world selected and (when the host has one) its preview. Live network unless --net-fixtures
    // was given; a capture of the "couldn't reach" state is still the screen working.
    if (World::getWorld && World::getWorld->menu && World::getWorld->menu->browserOffered()) {
        Menu* m = World::getWorld->menu;
        WorldBrowser* b = m->browser;
        m->openBrowser();
        for (int src = 0; src < 2; ++src) {
            CGRect r = b->tabRect(src);
            ui_tap(r.origin.x + r.size.width * 0.5f, r.origin.y + r.size.height * 0.5f);
            tick_until([b] { return !b->listLoading(); }, 6000, "the browser's list");
            if (b->rowRect(0, &r)) ui_tap(r.origin.x + r.size.width * 0.5f, r.origin.y + r.size.height * 0.5f);
            tick_until([b] { return b->previewShown(); }, 1500, "a preview");
            tick(4);
            capture(src == 0 ? "browser" : "browser-current");
        }
        b->close();
        m->showbrowser = false;
        tick(4);
    }

    // K.3-5/6: the mod manager, over packs written into this run's Documents/Packs (a good one, one a
    // requirement keeps off, a broken one) and a catalogue fed in as bytes (no network).
    if (World::getWorld && World::getWorld->menu && World::getWorld->fm) {
        Menu* m = World::getWorld->menu;
        const std::string packs = World::getWorld->fm->documents + "/Packs";
        eden_fs_make_dirs(packs);
        auto put = [](const std::string& path, const std::string& text) {
            FILE* f = std::fopen(path.c_str(), "wb");
            if (f) { std::fwrite(text.data(), 1, text.size(), f); std::fclose(f); }
        };
        // --shot may run on the player's real Documents: remember which fixture folders were already there
        // (never overwrite one) and the enable list, and put both back after the captures (WB, 2026-11-07:
        // an earlier run left stairs/trims/broken in a real Packs folder).
        std::vector<std::string> made;
        bool clash = false;
        for (const char* id : { "stairs", "trims", "broken" }) {
            if (eden_fs_exists(packs + "/" + id)) clash = true;
            else made.push_back(id);
        }
        const std::string listPath = packs + "/mods.json";
        std::string listText;
        const bool hadList = eden_fs_exists(listPath);
        if (hadList) {
            if (FILE* f = std::fopen(listPath.c_str(), "rb")) {
                char buf[4096];
                size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) listText.append(buf, n);
                std::fclose(f);
            }
        }
        if (clash) std::fprintf(stderr, "[shot] mods: a fixture pack folder is already in %s, skipping the mods shots\n", packs.c_str());
        else {
        for (const char* id : { "stairs", "trims", "broken" }) eden_fs_make_dirs(packs + "/" + id);
        put(packs + "/stairs/pack.json", "{\"format\": 1, \"id\": \"stairs\", \"name\": \"Stairs and Trims\", \"version\": \"1.2.0\", \"blocks\": [], \"settings\": ["
            "{\"type\": \"heading\", \"label\": \"Growth\"},"
            "{\"id\": \"speed\", \"type\": \"slider\", \"label\": \"Grow speed\", \"hint\": \"Higher is faster.\", \"min\": 0.5, \"max\": 4, \"step\": 0.5, \"default\": 1},"
            "{\"id\": \"glow\", \"type\": \"toggle\", \"label\": \"Glow at night\", \"hint\": \"Trims light up after dark.\", \"default\": true},"
            "{\"id\": \"mode\", \"type\": \"choice\", \"label\": \"Mode\", \"options\": [\"Simple\", \"Full\"], \"default\": \"Simple\"},"
            "{\"id\": \"sign\", \"type\": \"text\", \"label\": \"Greeting\", \"max\": 32, \"default\": \"Hello\"}]}\n");
        put(packs + "/trims/pack.json", "{\"format\": 1, \"id\": \"trims\", \"name\": \"Extra Trims\", \"version\": \"0.9\", \"requires\": [\"stairs>=2.0\"], \"blocks\": []}\n");
        put(packs + "/broken/pack.json", "{ \"format\": 1, oops");
        m->showHome(true);
        tick(3);
        m->openMods();
        tick(4);
        ModsMenu* mm = m->mods;
        mm->select(1);
        tick(2);
        capture("mods");
        mm->select(2);
        tick(2);
        capture("mods-skipped");
        mm->select(1);   // K.7-2b: Stairs and Trims declares settings
        tick(2);
        ui_tap_rect(mm->controlRect("settings"));
        tick(3);
        capture("mods-settings");
        mm->back();
        tick(2);
        mm->select(0);
        tick(2);
        capture("mods-refused");
        int si = -1;
        for (int i = 0; i < eden_settings_count(); ++i) if (!std::strcmp(eden_settings_key(i), "mods_catalogue_url")) si = i;
        if (si >= 0) {
            eden_settings_set_text(si, "http://127.0.0.1:1/x.json");
            tick(2);
            mm->showTab(ModsMenu::TAB_GET);
            const char* cat = "{\"format\": 1, \"packs\": [{\"id\": \"stairs\", \"name\": \"Stairs and Trims\", \"version\": \"2.0.0\", "
                              "\"author\": \"Sam\", \"size\": 184320, \"description\": \"Half blocks, stairs and trim pieces for every stock material.\", "
                              "\"requires\": [\"base>=1.0\"], \"url\": \"http://127.0.0.1:1/s.zip\", \"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\"},"
                              "{\"id\": \"lanterns\", \"name\": \"Lanterns\", \"version\": \"1.0\", \"url\": \"http://127.0.0.1:1/l.zip\", "
                              "\"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\"}]}";
            tick_until([mm] { return !mm->busy(); }, 3000, "the catalogue request");
            mm->feedCatalogue(cat, std::strlen(cat));
            tick(3);
            capture("mods-get");
            eden_settings_set_text(si, "");
            tick(2);
        }
        mm->back();
        m->showmods = false;
        m->showHome(false);
        tick(3);
        }
        for (const std::string& id : made) eden_fs_remove_tree(packs + "/" + id);
        if (hadList) put(listPath, listText);
        else eden_fs_remove(listPath);
    }

    // MP.6: the Multiplayer screens over the --mp-mock fixture (UI plan §9): the list, its empty
    // state, the forms (one with a faked keyboard), the password prompt, Connecting, two errors.
    if (World::getWorld && World::getWorld->menu) {
        Menu* m = World::getWorld->menu;
        ServerListMenu* sl = m->servers;
        ServerFormMenu* fm = sl->form();
        char keptName[32];   // the developer's own profile survives a --shot on real prefs
        eden_mp_profile_name(keptName, sizeof keptName);
        const int keptChar = eden_mp_profile_character();
        eden_mp_servers_mock(1);
        eden_mp_profile_set("Sam", 1);
        m->openServers();
        tick_until([] { return eden_mp_servers_poll() == 0; }, 300, "the mock probes");
        tick(4);
        capture("mp-list");
        sl->showTab(ServerListMenu::TAB_ALL);   // MP.8: the fixture's two matchmakers and four listings
        tick(4);
        capture("mp-list-matchmakers");
        fm->openPublic(1);
        fm->blurFields();
        tick(4);
        capture("mp-form-public");
        fm->close(ServerFormMenu::OUT_BACK);
        sl->showTab(ServerListMenu::TAB_CUSTOM);
        tick(2);
        fm->openAdd();
        fm->blurFields();
        tick(4);
        capture("mp-form-add");
        fm->close(ServerFormMenu::OUT_BACK);
        fm->openEdit(0);
        fm->blurFields();
        tick(4);
        capture("mp-form-edit");
        eden_native_debug_set_keyboard_top(SCREEN_HEIGHT * 0.55f);
        fm->field("password")->focus();
        tick(4);
        capture("mp-form-keyboard");
        eden_native_debug_set_keyboard_top(-2.0f);
        fm->close(ServerFormMenu::OUT_BACK);
        fm->openProfile(false);
        fm->blurFields();
        tick(4);
        capture("mp-profile");
        fm->close(ServerFormMenu::OUT_BACK);
        sl->select(0);
        sl->debugPassword(false);
        tick(4);
        capture("mp-password");
        GLDialog::dismiss();
        static const char* const kLines[] = {"[Server] Welcome, Sam! (Character Type: 1)",
                                             "Welcome! No griefing. /help for commands"};
        sl->debugConnecting(EDEN_MP_JOIN_RECEIVING, 0.62f, kLines, 2);
        tick(4);
        capture("mp-connecting");
        sl->back();
        sl->debugError(EDEN_MP_ERR_REFUSED, "Nothing is running at castle.example:27015.");
        tick(4);
        capture("mp-error-refused");
        GLDialog::dismiss();
        sl->debugError(EDEN_MP_ERR_INVALID_NAME, "The server refused the name Sam: name taken.");
        tick(4);
        capture("mp-error-name");
        GLDialog::dismiss();
        sl->close();
        m->showservers = false;
        eden_mp_servers_mock(2);   // the empty fixture (never the real servers.txt: --shot may run on real docs)
        m->openServers();
        tick(4);
        capture("mp-list-empty");
        sl->close();
        m->showservers = false;
        eden_mp_servers_mock(0);
        eden_mp_profile_set(keptName, keptChar);
        tick(4);
    }

    // U.5: the New World screen, one shot per world type (-newworld is the first visit's type,
    // Normal; -newworld-<type> for the others). The field is blurred so the shot shows the
    // placeholder rather than a caret.
    if (World::getWorld && World::getWorld->menu) {
        Menu* m = World::getWorld->menu;
        NewWorldMenu* nw = m->newworld;
        m->openNewWorld();
        nw->blurFields();
        tick(4);
        const int first = nw->type();
        capture("newworld");
        for (int t = 0; t < nw->typeCount(); ++t) {
            if (t == first) continue;
            nw->showType(t);
            tick(4);
            char label[48];
            std::snprintf(label, sizeof(label), "newworld-%s", nw->typeShot(t));
            capture(label);
            // H.4: the Classic tab at Original 64 (Scale hidden), then back to the default height.
            CGRect hb;
            if (!std::strcmp(nw->typeShot(t), "classic") && nw->choice("height") == 256 && nw->choiceRect("height", 1, &hb)) {
                ui_tap_rect(hb);
                tick(4);
                capture("newworld-classic-64");
                if (nw->choiceRect("height", 0, &hb)) ui_tap_rect(hb);
                tick(4);
            }
        }
        nw->showType(first);
        nw->back();
        m->shownewworld = false;
        tick(4);
    }

    // The rewritten generic GL settings screen (Phase N Stage 2.5). Meaningful only from the main
    // menu (in game the panel is a host overlay); shot here before any world loads.
    eden_settings_menu_open_now();
    tick(30);
    capture("settings");
    // U.3: every tab, so a row whose control does not fit is visible without a human clicking
    // through the rail. -settings.bmp stays the first tab (Gameplay; its name predates tabs), then
    // -settings-<tab> for the rest, Keys included (since U.4 that is the keybinds list).
    if (World::getWorld && World::getWorld->menu && World::getWorld->menu->settings) {
        SettingsMenu* sm = World::getWorld->menu->settings;
        for (int t = 1; t < sm->tabCount(); ++t) {
            sm->showTab(t);
            tick(4);
            char label[48];
            std::snprintf(label, sizeof(label), "settings-%s", sm->tabName(t));
            capture(label);
        }
        {   // the Controller page's button list, then "Press a button" over it
            CGRect r;
            sm->padRect(eden_padbind_index("blockPicker"), &r);
            tick(4);
            capture("settings-controls-controller-buttons");
            eden_padbind_capture_begin(eden_padbind_index("blockPicker"));
            tick(2);
            capture("settings-controls-controller-press");
            eden_padbind_capture_cancel();
        }
        // UI.24: a radio page (the longest list).
        if (sm->openChoice("camera_view")) { tick(4); capture("settings-video-choice"); }
        sm->resetView();
    }

    // Stage 5.3's -keybinds shot is gone with U.4: the list is the Keys tab, -settings-keys above.

    eden_settings_menu_close();
    tick(15);

    if (!open_world(name, g_opt.height)) return 1;
    eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    tick(g_opt.frames);
    capture("hud");
    {   // MB.4: the size badge on Build, Mine and Paint, at 1/2 and at 1/4
        Hud* hud = World::getWorld->hud;
        hud->buildDiv = 2;
        tick(3);
        capture("hud-small2");
        hud->buildDiv = 4;
        tick(3);
        capture("hud-small4");
        hud->buildDiv = 1;
        tick(2);
    }
    shoot_icon_pages();   // UX.8-2: in a world, where the HUD's flat icons (flower, door, portal, golden cube) are loaded

    // The HUD's status line (statusbar.cpp, the full-width box). It printed two and a bit copies
    // side by side until Stage 5.6 (Texture2D.cpp's text-texture cap); this is the artefact.
    // N.5.11: it is the GL kit's toast now, which fades in over 0.2 s of etime — and etime is
    // wall clock here, so a fixed tick count catches it part-way. Wait out the fade in real time.
    World::getWorld->hud->sb->setStatus("World Saved", 30);
    {
        const Uint64 t0 = SDL_GetTicks();
        do tick(1); while (SDL_GetTicks() - t0 < 400);
    }
    capture("hud-status");
    World::getWorld->hud->sb->clear();
    {   // MX.3a: two mods' eden.hud panels, at the six-row limit and with words that have to be cut
        ModScript::testRunAs("race", "eden.hud{rows={{type='text',id='lap',label='Lap',value='1/3',icon='flag'},"
                                     "{type='bar',id='boost',label='Boost',value=0.6,icon='zap'},"
                                     "{type='timer',id='time',label='Time',value=83},"
                                     "{type='timer',id='left',label='Time left',value=3599,icon='clock'}}}");
        ModScript::testRunAs("quest", "eden.hud{rows={{type='text',id='a',label='Gold bars found',value='A rather long value!!'},"
                                      "{type='text',id='b',label='Score',value=12500}}}");
        tick(3);
        capture("hud-mod");
        if (g_fitGate) mod_hud_check();
        ModScript::restart();   // no pack in this tour runs scripts: this only drops the two states
        tick(2);
    }
    if (CREATURES_ON) {   // MX.3b: a creature's name tag, and its Use hint or button with a long verb
        Vector eye, at;
        World::getWorld->cam->viewPoints(&eye, &at);
        const float dx = at.x - eye.x, dz = at.z - eye.z, l = std::max(std::sqrt(dx * dx + dz * dz), 0.01f);
        const Vector spot = MakeVector(eye.x + dx / l * 2.2f, eye.y - 1.0f, eye.z + dz / l * 2.2f);
        const float pitch = World::getWorld->player->pitch;
        if (SpawnCreatureAt(M_GREEN, spot)) {
            int s = -1;
            CreatureSpawns(&s);
            CreatureSetLabel(s, "Quartermaster Bea", NULL);
            CreatureSetUsable(s, "Trade goods", NULL);
            World::getWorld->player->pitch = 15;
            tick(2);
            capture("creature-tag");
            RemoveCreature(s);
        }
        World::getWorld->player->pitch = pitch;
        tick(2);
    }
    if (g_opt.padInUse) {   // the tool wheel, on the block in hand; then on a size; then the hint an empty hand leaves
        Hud* hud = World::getWorld->hud;
        ToolWheel::open();
        ToolWheel::aim(0, -1);
        tick(3);
        capture("tool-wheel");
        set_setting_by_key("small_blocks", 1);
        ToolWheel::aim(0, 1);
        tick(3);
        capture("tool-wheel-small");
        ToolWheel::close();
        set_setting_by_key("small_blocks", 0);
        const int mode = hud->mode;
        hud->mode = MODE_NONE;
        tick(3);
        capture("no-tool");
        hud->mode = mode;
        tick(3);
    }
    {   // the map: as it opens, a spot chosen, and far out
        set_setting_by_key("build_tools", 1);
        tick(2);
        tap_hud(0);
        tick(10);
        capture("pausemenu-map");
        tap_hud(0);
        tick(5);
        MapScreen::open();
        const auto shot = [](const char* name) {
            tick_until([] { return MapScreen::view().ready; }, 4000, "the map to be drawn");
            tick(2);
            capture(name);
        };
        shot("map");
        const CGRect m = MapScreen::controlRect("map");
        ui_tap(m.origin.x + m.size.width * 0.62f, m.origin.y + m.size.height * 0.4f);
        shot("map-spot");
        MapScreen::back();
        MapScreen::lookAt(MapScreen::view().x, MapScreen::view().z, 0.2f);
        shot("map-far");
        MapScreen::lookAt(MapScreen::view().x, MapScreen::view().z, 1);
        const Player* me = World::getWorld->player;   // saved places: their pins, one chosen, the list
        Places::add(Places::here(), "Home");
        Places::add(Places::onTop((int)me->pos.x + 60, (int)me->pos.z + 30, 40), "Harbour");
        Places::add(Places::onTop((int)me->pos.x - 70, (int)me->pos.z - 20, 40), "The old lighthouse on the north cliff");
        const CGPoint pin = MapScreen::pinOf(2);
        ui_tap(pin.x, pin.y);
        shot("map-place");
        MapScreen::places();
        shot("map-places");
        ModMenuScreen::close();
        while (!Places::list().empty()) Places::remove(0);
        MapScreen::close();
        set_setting_by_key("build_tools", 0);
        tick(3);
    }
    {   // the building tools: the way in, Select mode without corners, a box in front of the player, and moving all of it
        using namespace BuildTools;
        Hud* hud = World::getWorld->hud;
        Player* pl = World::getWorld->player;
        const Vector home = pl->pos;
        const float yaw = pl->yaw, pitch = pl->pitch;
        const int flew = eden_get_fly_mode();
        eden_set_fly_mode(1);
        set_setting_by_key("build_tools", 1);
        tick(3);
        capture("tools-way-in");
        if (g_opt.padInUse) {
            set_setting_by_key("small_blocks", 1);
            ToolWheel::open();
            ToolWheel::aim(std::sin(ToolWheel::angleOf(ToolWheel::TOOLS)), -std::cos(ToolWheel::angleOf(ToolWheel::TOOLS)));
            tick(3);
            capture("tools-wheel");
            ToolWheel::close();
            set_setting_by_key("small_blocks", 0);
        }
        BuildTools::enter();
        tick(3);
        capture("select");
        const auto cornerAt = [&](float x, float y, float z) {
            pl->pos = MakeVector(home.x + x, home.y + y, home.z + z);
            BuildTools::press(HERE);
        };
        cornerAt(-4, 6, -16);
        cornerAt(3, 9, -9);
        pl->vel = MakeVector(0, 0, 0);
        face_from(home.x, home.y + 9, home.z - 10, 9);
        tick(3);
        capture("select-box");
        BuildTools::press(MOVE);
        tick(3);
        capture("select-move");
        BuildTools::press(MOVE);
        {   // a polygon: six points, then closed and raised
            BuildTools::press(POLYGON);
            const int at[][2] = {{-5, -9}, {4, -9}, {5, -14}, {0, -13}, {-1, -18}, {-6, -16}};
            for (const auto& c : at) cornerAt((float)c[0], 6, (float)c[1]);
            pl->vel = MakeVector(0, 0, 0);
            pl->pos = MakeVector(home.x, home.y + 14, home.z - 3);
            pl->yaw = -90; pl->pitch = -40;
            tick(3);
            capture("polygon");
            BuildTools::press(PLACE);
            tick(2);
            for (int i = 0; i < 3; ++i) BuildTools::press(OUT);
            tick(3);
            capture("polygon-closed");
            cornerAt(-4, 6, -16);
            cornerAt(3, 9, -9);
            face_from(home.x, home.y + 9, home.z - 10, 9);
            pl->vel = MakeVector(0, 0, 0);
            tick(3);
        }
        if (BuildTools::numberOf(MORE) >= 0) {
            BuildTools::press(MORE);
            tick(3);
            capture("select-more");
        }
        if (BuildTools::numberOf(REPLACE) >= 0) {
            BuildTools::press(REPLACE);
            tick(3);
            capture("replace");
            BuildTools::press(DONE);
        }
        if (BuildTools::numberOf(MORE) >= 0) BuildTools::press(MORE);
        BuildTools::press(FILL);
        tick(3);
        capture("fill");
        BuildTools::press(DONE);
        {   // a small house, copied: the preview following the view, then locked and turned
            Terrain* ter = World::getWorld->terrain;
            const int X = (int)(home.x - 4), Y = (int)floorf(home.y + 6 - pl->boxheight / 2 + 0.05f), Z = (int)(home.z - 16);
            for (int x = 0; x < 7; ++x) for (int z = 0; z < 7; ++z) for (int y = 0; y < 4; ++y) {
                const bool wall = x == 0 || z == 0 || x == 6 || z == 6, window = y == 2 && (x + z) % 3 == 1;
                if (y == 3 || wall) ter->updateChunks(X + x, Z + z, Y + y, y == 3 ? TYPE_SHINGLE : window ? TYPE_GLASS : TYPE_BRICK);
            }
            BuildTools::press(COPY);
            tick(3);
            pl->pos = MakeVector(home.x + 2, home.y + 7, home.z - 2);
            pl->vel = MakeVector(0, 0, 0);
            pl->yaw = -20; pl->pitch = -25;
            tick(3);
            hud->sb->clear();
            tick(2);
            capture("paste");
            BuildTools::press(PLACE);
            BuildTools::press(TURN);
            tick(3);
            capture("paste-locked");
            BuildTools::press(DONE);
            pl->pos = MakeVector(X + 0.5f, Y + pl->boxheight / 2, Z + 0.5f);   // a box round the house, by two far corners
            BuildTools::press(HERE);
            pl->pos = MakeVector(X + 6.5f, Y + 3 + pl->boxheight / 2, Z + 6.5f);
            BuildTools::press(HERE);
            pl->vel = MakeVector(0, 0, 0);
            face_from(X + 14.0f, Y + 2.0f, Z + 3.0f, 26);
            pl->yaw -= 25;
            tick(3);
            BuildTools::press(STACK);
            BuildTools::press(OUT);
            BuildTools::press(GAP_MORE);
            tick(3);
            hud->sb->clear();
            tick(2);
            capture("stack");
            BuildTools::press(DONE);
            {   // the list of prefabs: the house, a tree and a broken one
                Region::Clip k;
                Prefab::Origin at;
                eden_fs_remove_tree(Prefab::dir());
                eden_fs_make_dirs(Prefab::dir());
                Region::read(BuildTools::box(), &k, 0, NULL);
                Prefab::save("Brick house", k, at, NULL);
                k = Region::Clip();
                k.size(7, 7, 9);
                for (int x = 0; x < 7; ++x) for (int z = 0; z < 7; ++z) for (int y = 0; y < 9; ++y) {
                    const int far = std::abs(x - 3) + std::abs(z - 3) + std::abs(y - 6);
                    if (x == 3 && z == 3 && y < 6) k.types[k.at(x, z, y)] = TYPE_TREE;
                    else if (far <= 4 && y > 3) k.types[k.at(x, z, y)] = TYPE_LEAVES;
                }
                Prefab::save("Oak tree", k, at, NULL);
                eden_fs_write_atomic(Prefab::dir() + "/From somewhere.epfab", "EPFAB\1", 6);
                if (BuildTools::numberOf(PREFABS) < 0) BuildTools::press(MORE);
                BuildTools::press(PREFABS);
                tick(8);
                capture("prefabs");
                CGRect r;
                if (ModMenuScreen::rowControlRect(PrefabMenu::rowOf("Brick house"), &r)) ui_tap_rect(r);
                tick(3);
                capture("prefabs-one");
                PrefabMenu::close();
                GLDialog::dismiss();
                eden_fs_remove_tree(Prefab::dir());
                tick(3);
            }
            for (int x = 0; x < 7; ++x) for (int z = 0; z < 7; ++z) for (int y = 0; y < 4; ++y) ter->updateChunks(X + x, Z + z, Y + y, TYPE_NONE);
        }
        BuildTools::leave();
        set_setting_by_key("build_tools", 0);
        eden_set_fly_mode(flew);
        pl->pos = home;
        pl->yaw = yaw;
        pl->pitch = pitch;
        hud->sb->clear();
        tick(5);
    }
    {   // Use on a command block: the hint under the crosshair, or on touch the button on the block
        Player* pl = World::getWorld->player;
        Hud* hud = World::getWorld->hud;
        Terrain* ter = World::getWorld->terrain;
        const Vector home = pl->pos;
        const float yaw = pl->yaw, pitch = pl->pitch;
        const int mode = hud->mode, flew = eden_get_fly_mode(), x = (int)home.x, y = (int)home.y + 12, z = (int)home.z;
        ter->updateChunks(x, z, y, TYPE_STEEL);
        World::getWorld->fm->trailer()->addCmd(TrailerPos::fromEngine(x, y, z), "");
        eden_set_fly_mode(1);
        hud->mode = MODE_BUILD;
        face_from(x + 0.5f, y + 0.5f, z + 1.0f, 2.5f);
        tick(3);
        capture("use");
        pl->yaw += 40;                    // off to the side: touch moves the button in from the edge, a crosshair has nothing
        tick(2);
        capture("use-aside");
        ter->updateChunks(x, z, y, TYPE_NONE);   // the command goes with its block
        ter->updateChunks(x, z, y + 1, TYPE_DOOR_TOP);
        ter->updateChunks(x, z, y, TYPE_DOOR1 + 2);
        face_from(x + 0.5f, y + 1.0f, z + 1.0f, 2.5f);
        tick(30);
        capture("use-door");
        ter->toggleDoor(x, z, y);
        tick(60);
        capture("use-door-open");
        ter->updateChunks(x, z, y + 1, TYPE_NONE);
        ter->updateChunks(x, z, y, TYPE_NONE);
        eden_set_fly_mode(flew);
        hud->mode = mode;
        pl->pos = home;
        pl->yaw = yaw;
        pl->pitch = pitch;
        tick(5);
    }
    eden_pad_card_show();   // PAD.12
    tick(20);
    capture("pad-card");
    GLDialog::dismiss();
    tick(2);
    if (g_opt.padInUse) {   // PAD.3: the pause menu a lost controller opens, with its message
        World::getWorld->hud->sb->setStatus("Controller disconnected", 30);
        tap_hud(0);
        const Uint64 t0 = SDL_GetTicks();
        do tick(1); while (SDL_GetTicks() - t0 < 600);
        capture("pad-lost");
        tap_hud(0);
        tick(30);
        World::getWorld->hud->sb->clear();
    }

    // Stage 5.7: the block and colour pickers, opened the way E and C open them (a tap on the
    // HUD's rbuild / rpaint), and closed by the same tap.
    const auto padRing = [] {   // PAD.6: a --shot runs no input tick; this puts the controller's highlight up
        if (!g_opt.padInUse) return;
        eden_ui_focus_frame();
        tick(1);
    };
    tap_hud(1);
    tick(20);
    padRing();
    capture("picker-blocks");
    // D.2p: page 2, turned the way [ ] and the wheel turn it.
    World::getWorld->hud->pickerPageStep(1);
    tick(10);
    padRing();
    capture("picker-blocks-p2");
    // ...and a page-2 block picked (117, cheese): the HUD's current-block icon and the held block.
    {
        const CGRect c = World::getWorld->hud->blockBounds[5];
        ui_tap(c.origin.x + c.size.width * 0.5f, c.origin.y + c.size.height * 0.5f);
    }
    tick(20);
    capture("hud-newblock");
    {   // UI.17: each flat type armed (the button's art only; no copy of it in the 3D view), one painted,
        // and one out of build mode (the button without its active frame)
        Hud* hud = World::getWorld->hud;
        static const int kFlat[] = {TYPE_GOLDEN_CUBE, TYPE_DOOR_TOP, TYPE_PORTAL_TOP, TYPE_FLOWER};
        static const char* const kName[] = {"hud-arm-gold", "hud-arm-door", "hud-arm-portal", "hud-arm-flower"};
        const int keepType = hud->blocktype, keepPaint = hud->block_paintcolor, keepMode = hud->mode;
        for (int i = 0; i < 4; ++i) {
            hud->blocktype = kFlat[i];
            tick(10);
            capture(kName[i]);
        }
        hud->blocktype = TYPE_DOOR_TOP;
        hud->block_paintcolor = 14;
        tick(10);
        capture("hud-arm-door-painted");
        hud->mode = MODE_MINE;
        tick(10);
        capture("hud-arm-door-mine");
        hud->blocktype = keepType;
        hud->block_paintcolor = keepPaint;
        hud->mode = keepMode;
        tick(2);
    }
    // D.3c: SIGN armed (the HUD's current-block button shows its caption), then its prompt.
    if (Hud::pickerToolEnabled(HUD_TOOL_SIGN)) {
        tap_hud(1);
        tick(10);
        const CGRect c = World::getWorld->hud->blockBounds[18];   // H.14: 16 is the flower block, FT.1: 17 weeds
        ui_tap(c.origin.x + c.size.width * 0.5f, c.origin.y + c.size.height * 0.5f);
        tick(20);
        capture("hud-sign");
        tap_hud(1);                    // D.4b: the picker again, SIGN now the selected cell
        tick(20);
        capture("picker-blocks-p2-sign");
        static const char* const kBtn[] = {"OK", "Cancel"};
        GLDialog::prompt("New sign", NULL, "Welcome to my world, traveller. Mind the lava pit past the second door!",
                         95, kBtn, 2, nullptr, 3);
        tick(20);
        capture("sign-prompt");
        GLDialog::dismiss();
        tick(2);
        // D.4b: CMD armed, then the command-block script prompt (multi-line, scrolled to the caret).
        {
            const CGRect c = World::getWorld->hud->blockBounds[19];
            ui_tap(c.origin.x + c.size.width * 0.5f, c.origin.y + c.size.height * 0.5f);
        }
        tick(20);
        capture("hud-cmd");
        GLDialog::prompt("Command block", "Statements separated by ;  Empty clears the script.",
                         "@touch; say Adding...; set ~0 ~2 ~0 gold; wait 1; fill ~-2 ~0 ~-2 ~2 ~3 ~2 glass; "
                         "wait 2; fill ~-2 ~0 ~-2 ~2 ~3 ~2 air; sound door; flash; say Done!",
                         511, kBtn, 2, nullptr, 6);
        tick(20);
        capture("cmd-prompt");
        GLDialog::dismiss();
        tick(2);
        World::getWorld->hud->blocktype = TYPE_STONE;
    }
    tap_hud(2);
    tick(20);
    padRing();
    capture("picker-colors");
    tap_hud(2);
    tick(10);

    // The in-game (ESC) panel, through the same synthetic HUD tap Escape uses. This is the shot
    // that would have caught the suppressed-panel bug (eden_ui_force_legacy) at Stage 2's start
    // instead of at the first play pass.
    eden_tap_hud_button_begin(0);
    tick(6);
    eden_tap_hud_button_end(0);
    tick(30);
    std::printf("[eden-shot] in_menu=%d\n", eden_hud_in_menu());
    capture("pausemenu");

    // Stage 5.5: Settings opened from the pause menu — the GL SettingsMenu as an in-game modal.
    // Set directly, as the pause menu's Settings button does; Back is the screen's own path.
    World::getWorld->menu->settings->resetView();
    World::getWorld->menu->showsettings = true;
    tick(10);
    capture("pausemenu-settings");
    World::getWorld->menu->showsettings = false;
    tick(2);
    {   // RD.8: the popup on leaving Settings with a higher Render distance (the scripted radius pin lifted)
        int iR = -1;
        for (int i = 0; i < eden_settings_count(); ++i) if (!std::strcmp(eden_settings_key(i), "render_radius")) iR = i;
        const float r0 = eden_settings_get(iR);
        const char* e = getenv("EDEN_WINDOW_RADIUS");
        const std::string pin = e ? e : "";
        eden_setenv("EDEN_WINDOW_RADIUS", "");
        World::getWorld->menu->showsettings = true;
        tick(3);
        eden_settings_set(iR, (float)(eden_settings_enum_count(iR) - 1));
        eden_settings_menu_close();
        tick(10);
        capture("dialog-reopen");
        GLDialog::dismiss();
        eden_settings_set(iR, r0);
        eden_setenv("EDEN_WINDOW_RADIUS", pin.c_str());
        tick(2);
    }

    // The Debug menu (Classes/DebugMenu.h): its pause button, the main page, the Screenshot page, then a
    // real "Shot now" (a windowed run is the only one with pixels: the PNG lands in <docs>/Screenshots).
    {
        Hud* hud = World::getWorld->hud;
        ::DEV_TOOLS_ALLOWED = true;
        tick(5);
        capture("pausemenu-debug");
        const Button rd = hud->rdebug;
        ui_tap(rd.origin.x + rd.size.width * 0.5f, rd.origin.y + rd.size.height * 0.5f);
        tick(10);
        capture("debug");
        CGRect b;
        if (GLDialog::buttonRect(0, &b)) ui_tap(b.origin.x + b.size.width * 0.5f, b.origin.y + b.size.height * 0.5f);
        tick(10);
        capture("debug-shot");
        if (GLDialog::buttonRect(0, &b)) ui_tap(b.origin.x + b.size.width * 0.5f, b.origin.y + b.size.height * 0.5f);
        tick(15);
        const std::string& shot = DebugMenu::lastShot();
        std::printf("[eden-shot] debug screenshot %s (%lld bytes)\n", shot.empty() ? "(none)" : shot.c_str(),
                    shot.empty() ? -1LL : eden_fs_size(shot));
        ::DEV_TOOLS_ALLOWED = false;
        eden_tap_hud_button_begin(0); tick(6); eden_tap_hud_button_end(0); tick(10);   // the pause menu, as before
    }

    // C.3: the Console over the running world -- full (a few lines through the real path), Variables,
    // Help, then the collapsed strip. Opened from play (the pause menu is toggled off and back on).
    eden_tap_hud_button_begin(0); tick(6); eden_tap_hud_button_end(0); tick(10);
    {
        ConsoleMenu* cm = World::getWorld->menu->console;
        eden_console_menu_open();
        tick(5);
        static const char* const kLines[] = { "help set", "where", "set 0 3 0 lamp", "video.fov", "fill 0 0 0 9 2 9 glas", "echo done" };
        for (const char* l : kLines) { cm->setInput(l); cm->submit(); tick(2); }
        tick(10);
        capture("console");
        cm->setInput("fi");
        cm->complete();
        tick(5);
        capture("console-complete");
        cm->showTab(ConsoleMenu::TAB_VARIABLES);
        tick(10);
        capture("console-variables");
        cm->showTab(ConsoleMenu::TAB_HELP);
        tick(10);
        capture("console-help");
        cm->showTab(ConsoleMenu::TAB_CONSOLE);
        cm->setCollapsed(true);
        tick(10);
        capture("console-strip");
        cm->setCollapsed(false);
        // C.4: a pretend on-screen keyboard over the bottom 30% (iPad-like), then 62% (iPhone
        // landscape: the auto strip). The keyboard itself is not drawn; the console's bottom is its top.
        eden_native_debug_set_keyboard_top(SCREEN_HEIGHT * 0.3f);
        tick(10);
        capture("console-keyboard");
        eden_native_debug_set_keyboard_top(SCREEN_HEIGHT * 0.62f);
        tick(10);
        capture("console-keyboard-tall");
        eden_native_debug_set_keyboard_top(-2.0f);
        cm->close();
        tick(5);
    }
    // K.7-3a: a mod's eden.menu screen (opened directly with the spec a script's table becomes; serial -1 belongs
    // to no script, so taps report nowhere): every row type on one page, then the icon rail, then a tab strip.
    {
        using namespace ModMenu;
        auto row = [](int type, const char* id, const char* label) { Row r; r.type = type; r.id = id; r.label = label; return r; };
        std::vector<Row> rows;
        rows.push_back(row(R_HEADING, "", "Power"));
        rows.push_back(row(R_TEXT, "", "Wires carry power from a source to anything next to them. Tap a row to place it where you stand."));
        Row r = row(R_ROW, "cable", "Place a cable");
        r.detail = "12 left"; r.icon = UIICON_CABLE; r.hint = "One block of wire";
        rows.push_back(r);
        r = row(R_ROW, "lever", "Place a lever");
        r.detail = "none left"; r.icon = UIICON_ZAP; r.enabled = false;
        rows.push_back(r);
        r = row(R_TOGGLE, "glow", "Glow when powered"); r.on = true; r.hint = "Lit wires show the circuit at night.";
        rows.push_back(r);
        r = row(R_SLIDER, "delay", "Delay"); r.min = 0; r.max = 5; r.step = 0.5; r.value = 1.5;
        rows.push_back(r);
        r = row(R_CHOICE, "mode", "Mode"); r.options = {"Pulse", "Steady", "Toggle"}; r.choice = 1;
        rows.push_back(r);
        r = row(R_BUTTON, "wipe", "Remove every wire"); r.action = "Remove"; r.danger = true;
        rows.push_back(r);
        Spec one;
        one.title = "Circuits"; one.pack = "circuits";
        one.tabs.resize(1);
        one.tabs[0].rows = rows;
        ModMenuScreen::open(-1, one, 0);
        tick(5);
        capture("mod-menu");
        Spec rail = one;
        rail.tabs.resize(3);
        rail.tabs[0].id = "wires"; rail.tabs[0].label = "Wires"; rail.tabs[0].icon = UIICON_CABLE;
        rail.tabs[1].id = "tools"; rail.tabs[1].label = "Tools"; rail.tabs[1].icon = UIICON_HAMMER;
        rail.tabs[1].rows = {row(R_HEADING, "", "Tools"), row(R_ROW, "probe", "Probe a block")};
        rail.tabs[2].id = "map"; rail.tabs[2].label = "Map"; rail.tabs[2].icon = UIICON_MAP;
        rail.tabs[2].rows = {row(R_TEXT, "", "Every circuit in this world.")};
        ModMenuScreen::open(-1, rail, 0);
        tick(5);
        capture("mod-menu-rail");
        Spec tabs = rail;
        for (Tab& t : tabs.tabs) t.icon = -1;
        ModMenuScreen::open(-1, tabs, 1);
        tick(5);
        capture("mod-menu-tabs");
        Spec longOne = one;
        r = row(R_CHOICE, "size", "Size"); r.options = {"Tiny", "Small", "Medium", "Large", "Huge"}; r.choice = 2; r.hint = "How big a wire segment is.";
        longOne.tabs[0].rows = {r};
        ModMenuScreen::open(-1, longOne, 0);
        tick(5);
        CGRect cr;
        if (ModMenuScreen::rowControlRect(0, &cr)) ui_tap_rect(cr);
        tick(5);
        capture("mod-menu-choice");
        ModMenuScreen::close();
        tick(3);
        // A mod's own dialogs (eden.ask / eden.input), with the footer naming the mod.
        static const char* const kAsk[] = {"Tear it down", "Move it", "Keep it"};
        GLDialog::show("Old bridge", "This bridge is older than the town. What should happen to it?", kAsk, 3, nullptr);
        GLDialog::setDanger(0);
        GLDialog::setOwner(1, "Mod: circuits", "Stop dialogs from this mod", nullptr);
        tick(5);
        capture("mod-ask");
        GLDialog::dismiss();
        static const char* const kInput[] = {"Save", "Cancel"};
        GLDialog::prompt("Name this circuit", "Shown on its map marker.", "Front gate", 40, kInput, 2, nullptr);
        GLDialog::setOwner(1, "Mod: circuits", NULL, nullptr);
        tick(5);
        capture("mod-input");
        GLDialog::dismiss();
        tick(2);
    }
    eden_tap_hud_button_begin(0); tick(6); eden_tap_hud_button_end(0); tick(10);

    // The GL modal (Phase N Stage 2.5) — the ESC menu's Home button raises this. Shown directly
    // here rather than hunting the icon's rect; the point is the artefact.
    ::showAlertWarpHome();
    tick(20);
    capture("dialog");

    // N.4.5: the main menu with a world selected (its Properties button, Rename's slot since H.15)
    // and the rename prompt (no longer reached from the list, kept as an artefact of the dialog).
    // H.15: World Properties -- the World tab without a photo, then with camera mode's photo
    // (taken here, in game, by the H.16 path), and the Terrain tab.
    GLDialog::dismiss();
    tick(2);
    {
        const std::string png = std::string(eden_platform_documents_root()) + "/" +
                                World::getWorld->terrain->world_name + ".png";
        std::remove(png.c_str());
    }
    if (quit_to_menu()) {
        tick(60);
        capture("menu-world");
        Menu* m = World::getWorld ? World::getWorld->menu : NULL;
        if (m && m->renameOffered()) {
            m->beginRename();
            tick(10);
            capture("rename");
            GLDialog::dismiss();
            tick(2);
        }
        if (m && m->propertiesOffered()) {
            m->openProperties();
            tick(10);
            capture("props-world-nophoto");
            m->props->back();
            m->showprops = false;
            tick(2);
        }
        // Back in for the photo: H.16's takeScreenshot() writes <world file>.png from the frame.
        const int sel = m ? eden_menu_selected_index() : -1;
        if (sel >= 0 && eden_menu_play() == 1 && tick_until([] { return game_mode() == 1; }, 60000, "game_mode == PLAY")) {
            tick(60);
            // H.16b: the real path: camera mode + take_screenshot reads inside Hud::render, over the
            // frame just drawn (a bare call here would read a presented, undefined back buffer).
            // Through the mouse-click path (eden_click_begin/end), not the F2 flag: a click in camera mode
            // once left camera mode before its release and took no photo.
            World::getWorld->hud->mode = MODE_CAMERA;
            eden_click_begin(1);
            tick(2);
            eden_click_end(1);
            tick(3);
            if (quit_to_menu()) {
                tick(30);
                if (m->propertiesOffered()) {
                    m->openProperties();
                    tick(10);
                    capture("props-world");
                    m->props->showTab(WorldPropertiesMenu::TAB_TERRAIN);
                    tick(5);
                    capture("props-terrain");
                    m->props->back();
                    m->showprops = false;
                    tick(2);
                }
            }
        }
    }
    if (game_mode() == 0) session_pages();
    return 0;
}

// ---------------------------------------------------------------------------------------------
// --render-scale / --scale-probe  (ROADMAP N.4.11, the native render-resolution setting)
// ---------------------------------------------------------------------------------------------
// The setting is an ENUM row in Settings.cpp (index into 50/75/100/125%), so a percentage is
// mapped to its option index here rather than written raw. Returns false for a percentage the row
// does not offer, which the caller reports instead of silently rendering at 100%.
extern "C" int eden_settings_count(void);
extern "C" const char* eden_settings_key(int i);
extern "C" void eden_settings_set(int i, float v);
extern "C" int eden_get_render_scale_pct(void);
extern "C" int eden_settings_native_hidden(int i);
bool set_render_scale_pct(int pct) {
    static const int kPct[] = {50, 75, 100, 125};
    int opt = -1;
    for (int j = 0; j < 4; ++j) if (kPct[j] == pct) opt = j;
    if (opt < 0) { std::fprintf(stderr, "[eden-scale] %d%% is not an option (50/75/100/125)\n", pct); return false; }
    for (int i = 0; i < eden_settings_count(); ++i) {
        if (std::strcmp(eden_settings_key(i), "render_scale") == 0) {
            eden_settings_set(i, (float)opt);
            return eden_get_render_scale_pct() == pct;
        }
    }
    return false;
}

// Opens a world, then for each scale: settles, takes a --shot-style capture, and times frames.
// THE TIMING IS CPU+GPU PER FRAME, NOT PRESENT-PACED: swap interval is set to 0 for the probe and
// every frame ends in a 1-pixel glReadPixels, which cannot return until the GPU has finished the
// frame. That is what makes the scales comparable on a device whose present would otherwise
// quantise everything to 16.7 ms steps. The number to read is the median ("p50"); "fps" is
// 1000/p50, i.e. what the frame would allow, not what vsync would show. The capture is the
// on-screen check that the HUD stays sharp while the world softens.
int run_scale_probe() {
    const char* name = g_opt.world.empty() ? "scale-probe" : g_opt.world.c_str();
    if (!open_world(name, g_opt.height)) return 1;
    if (g_opt.haveAt) eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    tick(g_opt.frames);                       // let the window fill before timing anything
    SDL_GL_SetSwapInterval(0);
#if defined(EDEN_PLATFORM_MOBILE)
    const int kScales[] = {100, 75, 50, 100};   // no 125% on a phone (Settings.cpp, N.4.11b)
#else
    const int kScales[] = {100, 75, 50, 125, 100};
#endif
    const int kTimed = 240;
    for (int pct : kScales) {
        if (!set_render_scale_pct(pct)) return 1;
        tick(30);
        char label[32];
        std::snprintf(label, sizeof(label), "scale%d", pct);
        capture(label);
        std::vector<double> ms;
        ms.reserve(kTimed);
        unsigned char px[4];
        for (int i = 0; i < kTimed; ++i) {
            const Uint64 t0 = SDL_GetTicksNS();
            tick(1);
            R::readPixels(0, 0, 1, 1, px);
            ms.push_back((double)(SDL_GetTicksNS() - t0) / 1e6);
        }
        std::sort(ms.begin(), ms.end());
        const double p50 = ms[ms.size() / 2], p90 = ms[ms.size() * 9 / 10];
        int dw = 0, dh = 0;
        eden_gl_context_get_drawable_size(&dw, &dh);
        std::printf("[eden-scale] %3d%%  scene %4dx%-4d  p50 %6.2f ms  p90 %6.2f ms  (%5.1f fps)  mem %s\n",
                    pct, dw * pct / 100, dh * pct / 100, p50, p90, 1000.0 / p50, eden_debug_heap());
    }
    SDL_GL_SetSwapInterval(1);
    return 0;
}

// --preset-probe (B.8-measure): the same timing as --scale-probe, but over the graphics presets and
// the view-distance steps B.5a offers. Each step is p50/p90 of CPU+GPU frame time at the spot you
// give with --at; the last step restores Default. Put --shot=PREFIX before it for the captures.
int set_setting_by_key(const char* key, float v) {
    for (int i = 0; i < eden_settings_count(); ++i)
        if (std::strcmp(eden_settings_key(i), key) == 0) { eden_settings_set(i, v); return 1; }
    return 0;
}
int run_preset_probe() {
    const char* name = g_opt.world.empty() ? "preset-probe" : g_opt.world.c_str();
    if (!open_world(name, g_opt.height)) return 1;
    if (g_opt.haveAt) eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    tick(g_opt.frames);
    SDL_GL_SetSwapInterval(0);
    struct Step { const char* label; const char* key; float v; };
    const Step steps[] = {
        {"preset Default", "graphics_preset", 2}, {"preset Low", "graphics_preset", 1},
        {"preset High", "graphics_preset", 3},    {"radius 9", "render_radius", 5},
        {"radius 4", "render_radius", 0}, {"radius 5", "render_radius", 1}, {"radius 6", "render_radius", 2},
        {"radius 7", "render_radius", 3}, {"preset Default", "graphics_preset", 2},   // SIM.T3: a lower radius culls live
    };
    const int kTimed = 240;
    for (const Step& st : steps) {
        if (!set_setting_by_key(st.key, st.v)) { std::fprintf(stderr, "[eden-preset] no setting %s\n", st.key); return 1; }
        tick(30);
        std::vector<double> ms;
        ms.reserve(kTimed);
        unsigned char px[4];
        for (int i = 0; i < kTimed; ++i) {
            const Uint64 t0 = SDL_GetTicksNS();
            tick(1);
            R::readPixels(0, 0, 1, 1, px);
            ms.push_back((double)(SDL_GetTicksNS() - t0) / 1e6);
        }
        std::sort(ms.begin(), ms.end());
        char label[48];
        std::snprintf(label, sizeof(label), "preset-%s-%s", st.key, st.label);
        for (char* c = label; *c; ++c) if (*c == ' ') *c = '-';
        capture(label);
        std::printf("[eden-preset] %-16s p50 %6.2f ms  p90 %6.2f ms  (%5.1f fps)  mem %s\n",
                    st.label, ms[ms.size() / 2], ms[ms.size() * 9 / 10], 1000.0 / ms[ms.size() / 2], eden_debug_heap());
    }
    SDL_GL_SetSwapInterval(1);
    return 0;
}

// --pass-probe[=N] (P.1b): where a frame goes, at the Stage P benchmark poses. Opens a world, and
// per pose teleports, settles (--frames, default 600), then times N frames (default 600) with the
// per-pass timers on (Classes/PassTimers.h) and prints one `[eden-pass] <pose>.passes {...}` line
// (PassAgg::print). Vsync is OFF unless --pass-vsync, so the `present` pass is time blocked in the
// swap -- the GPU proxy: near zero means the GPU kept up with the CPU. --pass-finish adds a
// glFinish at every pass boundary (each pass then includes its own GPU work; an upper bound, and
// the frame total is no longer a real frame). --at/--look replace the pose list with one pose.
int run_pass_probe() {
    const char* name = g_opt.world.empty() ? "pass-probe" : g_opt.world.c_str();
    struct Pose { const char* label; float x, y, z, yaw, pitch; };
    // The bundled map. `home` is the stock harness origin (--stage1's, 43 blocks above a lake), kept
    // so these numbers sit beside every other run's; `forest` and `water` are, of the 16x16 tiles in
    // the window loaded there, the one with the most leaf/trunk blocks (390) and a tile of the
    // 256-column lake, each ~8 blocks above its surface (picked once by a scan, 2026-10-12). All
    // three are inside that first window, so moving between them streams little.
    std::vector<Pose> poses = {
        {"home",   65536.5f, 60.0f, 65536.5f,  45.0f, -10.0f},
        {"forest", 65656.5f, 30.0f, 65448.5f, 135.0f, -15.0f},
        {"water",  65528.5f, 25.0f, 65592.5f,  45.0f, -10.0f},
    };
    if (g_opt.haveAt)
        poses = {{"at", g_opt.at[0], g_opt.at[1], g_opt.at[2], g_opt.haveLook ? g_opt.look[0] : 45.0f,
                  g_opt.haveLook ? g_opt.look[1] : -10.0f}};
    if (!open_world(name, g_opt.height)) return 1;
    {
        const char* ext = R::driverString(R::DS_EXTENSIONS);   // ES / compatibility only; core says NULL
        std::printf("[eden-pass] gl {\"renderer\":\"%s\",\"version\":\"%s\",\"ext_disjoint_timer_query\":%d}\n",
                    R::driverString(R::DS_RENDERER), R::driverString(R::DS_VERSION),
                    ext ? (std::strstr(ext, "GL_EXT_disjoint_timer_query") != nullptr) : -1);
        while (R::takeError() != 0) {}   // a core context answers GL_EXTENSIONS with INVALID_ENUM
    }
    if (!g_opt.passVsync) SDL_GL_SetSwapInterval(0);
    Player* pl = World::getWorld->player;
    int rc = 0;
    for (const Pose& ps : poses) {
        for (int k = 0; k < g_opt.frames; ++k) {
            eden_console_teleport(ps.x, ps.y, ps.z);
            pl->yaw = ps.yaw; pl->pitch = ps.pitch;
            tick(1);
        }
        int batt = -1;
        SDL_GetPowerInfo(nullptr, &batt);
        const int thermal0 = eden_native_thermal_state();
        PassAgg agg;
        g_pass.on = true; g_pass.finish = g_opt.passFinish;
        for (int k = 0; k < g_opt.passFrames; ++k) {
            eden_console_teleport(ps.x, ps.y, ps.z);
            pl->yaw = ps.yaw; pl->pitch = ps.pitch;
            pass_frame_reset();
            const Uint64 t0 = SDL_GetPerformanceCounter();
            tick(1);
            agg.add((double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency());
        }
        agg.print("eden-pass", ps.label, g_opt.passVsync ? 1 : 0, thermal0, batt);
        g_pass.on = g_pass.finish = false;
        if (!g_opt.headless && PassAgg::q(agg.draws[P_R_CHUNKS], 0.5) == 0) rc = 1;   // a window that drew no terrain
    }
    SDL_GL_SetSwapInterval(1);
    return rc;
}
// UI.4b: the density gates (text at the floor, touch hit boxes, chrome at token size) hold on every screen.
static void density_check(const char* label, const char* what, int bad, const char* detail) {
    char w[160];
    std::snprintf(w, sizeof(w), "%s: %s", label, what);
    check(bad == 0, w, detail);
}

// MX.3a: eden.hud's panels are no kit control, so --fit-selftest asks the HUD where it drew them: inside the safe
// rect, clear of the corner buttons, the tool column, the hotbar and the crosshair, in at most 3 draws.
void mod_hud_check() {
    Hud* h = World::getWorld->hud;
    float sx = 0, sy = 0, sw = 0, sh = 0;
    eden_safe_rect(&sx, &sy, &sw, &sh);
    std::string bad;
    auto over = [](CGRect a, CGRect b) {
        return b.size.width > 0 && a.origin.x < b.origin.x + b.size.width && b.origin.x < a.origin.x + a.size.width &&
               a.origin.y < b.origin.y + b.size.height && b.origin.y < a.origin.y + a.size.height;
    };
    for (int i = 0; i < h->modHud.panels; ++i) {
        const CGRect r = h->modHud.rect[i];
        const std::string n = " panel" + std::to_string(i);
        if (r.origin.x < sx || r.origin.y < sy || r.origin.x + r.size.width > sx + sw || r.origin.y + r.size.height > sy + sh) bad += n + " outside";
        const std::pair<const char*, ::Button> buttons[] = {{"menu", h->rmenu}, {"console", h->rcons}, {"tools", h->rtools}, {"size", h->rsize},
            {"mine", h->rmine}, {"burn", h->rburn}, {"build", h->rbuild}, {"paint", h->rpaint}};
        for (const auto& b : buttons) if (over(r, RectFromButton(b.second))) bad += n + " on " + b.first;
        for (int k = 0; k < 11; ++k) if (over(r, RectFromButton(h->hotbarButton(k)))) { bad += n + " on the hotbar"; break; }
        if (over(r, CGRectMake(SCREEN_WIDTH / 2 - 8, SCREEN_HEIGHT / 2 - 8, 16, 16))) bad += n + " on the crosshair";
    }
    char d[300];
    std::snprintf(d, sizeof(d), "%d panels %d rows %ld draws;%s", h->modHud.panels, h->modHud.rows, h->modHud.draws, bad.c_str());
    check(h->modHud.panels == 2 && h->modHud.rows == 6 && h->modHud.draws <= 3 && bad.empty(),
          "hud-mod: two mod panels, clear of the buttons and the crosshair, in at most 3 draws", d);
}

void fit_check(const char* label) {
    float sx = 0, sy = 0, sw = 0, sh = 0;
    eden_safe_rect(&sx, &sy, &sw, &sh);
    char who[400], detail[600], what[96];
    int total = 0;
    // UI.25: Get Worlds shows at least five rows under its search strip on every touch device, 568x320 included.
    if (!std::strcmp(label, "browser") && GLW::touchFloor() > 0.0f && World::getWorld && World::getWorld->menu &&
        World::getWorld->menu->browser && World::getWorld->menu->browser->entryCount() >= 5) {
        WorldBrowser* wb = World::getWorld->menu->browser;
        int n = 0;
        CGRect rr;
        while (wb->rowRect(n, &rr)) n++;
        char w[96], dd[48];
        std::snprintf(w, sizeof(w), "%s: at least 5 list rows", label);
        std::snprintf(dd, sizeof(dd), "%d rows", n);
        check(n >= 5, w, dd);
    }
    // The pause column is drawn under the Settings/dialog screens opened from it, so its buttons (the
    // art rects) are excused on every screen but its own.
    std::vector<CGRect> pause;
    bool overflow = false;
    if (World::getWorld && World::getWorld->hud && eden_hud_in_menu() == 1) {
        const Hud* h = World::getWorld->hud;
        for (int j = 0; j < 9; ++j) {
            CGRect art;
            if (!h->pauseArtRect(j, &art)) continue;
            pause.push_back(art);
            if (art.origin.y < sy || art.origin.y + art.size.height > sy + sh) overflow = true;
        }
    }
    const bool own = !std::strcmp(label, "pausemenu");
    const std::vector<CGRect> none;
    const int bad = GLW::debugControlsOutside(CGRectMake(sx, sy, sw, sh), who, sizeof(who), &total,
                                              !own ? pause : none);
    std::snprintf(detail, sizeof(detail), "%d of %d outside %.0f,%.0f %.0fx%.0f%s%s", bad, total,
                  sx, sy, sw, sh, bad ? ": " : "", who);
    if (own) {
        std::snprintf(what, sizeof(what), "pausemenu: %s", overflow ? "OVERFLOWS" : "every control inside");
        check(total > 0 && !overflow && bad == 0, what, detail);
        return;
    }
    std::snprintf(what, sizeof(what), "%s: every control inside", label);
    check(total > 0 ? bad == 0 : true, what, detail);
    // UX.2: and no two controls drawn over each other (B1: the New World Height pair).
    char ov[600];
    // A modal dialog (rename, sign-prompt) is drawn over the screen it was opened from; that layering is not an overlap.
    const int over = (std::strcmp(label, "rename") && std::strcmp(label, "sign-prompt")) ? GLW::debugControlsOverlap(ov, sizeof(ov), pause) : 0;
    std::snprintf(what, sizeof(what), "%s: no controls overlap", label);
    check(over == 0, what, ov);
    // UI.1: every display-face (Jersey) raster built since the last screen draws its glyphs at the
    // size asked, as near as whole pixels allow (eden_text_raster_ink_tolerance). A cell under 1 px
    // (< 20 px a line) is drawn at 1 px by design: not checked.
    std::string worst;
    int n = 0, off = 0, small = 0;
    for (const EdenRasterRecord& r : eden_text_raster_take_records()) {
        if (r.fontPx < 20.0f) { small++; continue; }
        n++;
        if (std::fabs(r.inkRows - r.idealRows) <= eden_text_raster_ink_tolerance(r.fontPx, r.idealRows)) continue;
        if (++off <= 4) {
            char one[128];
            std::snprintf(one, sizeof(one), "%s'%s' %.1fpx ink %.0f want %.1f", off > 1 ? "; " : "",
                          r.text.c_str(), r.fontPx, r.inkRows, r.idealRows);
            worst += one;
        }
    }
    std::snprintf(what, sizeof(what), "%s: display text drawn at its size", label);
    std::snprintf(ov, sizeof(ov), "%d of %d off (%d under 1 px a cell)%s%s", off, n, small, off ? ": " : "", worst.c_str());
    check(off == 0, what, ov);
    // UI.4b: the density gates (ratchet above). 1: no text asked under the floor.
    char dn[400];
    int total2 = 0;
    int low = GLW::debugTextUnderFloor(dn, sizeof(dn), &total2);
    density_check(label, "text at or above the floor", low, dn);
    // 2 and 3 are touch-only (both return 0 on a pointer).
    if (GLW::touchFloor() > 0.0f) {
        const int hb = GLW::debugHitsBad(CGRectMake(sx, sy, sw, sh), dn, sizeof(dn), &total2, pause);
        density_check(label, "touch hit boxes 44 pt and apart", hb, dn);
        const int oc = GLW::debugChromeOverToken(dn, sizeof(dn), &total2);
        density_check(label, "chrome at token size", oc, dn);
    }
}

// UI.2: the window changes monitor. The point space stays (as on a 1080p <-> 4K move at 1136x640), only
// the drawable's density moves, so nothing re-lays-out: every label drawn after the move must have
// re-rastered at the new density (no blit of a stale raster). Faked by scaling the drawable 2x (or 0.5x from 2x and up) with no
// display-mode pass, which is what a move looks like to the engine until the next resize.
static void fit_density_leg() {
    Menu* m = World::getWorld ? World::getWorld->menu : NULL;
    if (!m) { check(false, "density: a menu to draw", "no menu"); return; }
    m->showHome(true);
    tick(3);
    m->openMods();
    tick(4);
    int w = 0, h = 0;
    eden_gl_context_get_drawable_size(&w, &h);
    if (w <= 0 || h <= 0) {   // a headless run (Linux's dummy video driver) has no drawable: start at 1x
        w = (int)(SCREEN_WIDTH * SCALE_WIDTH + 0.5f);
        h = (int)(SCREEN_HEIGHT * SCALE_HEIGHT + 0.5f);
        eden_gl_context_set_drawable_size(w, h);
    }
    const float k0 = eden_ui_raster_density();
    GLW::debugRasterStats(NULL, NULL, true);
    const bool up = k0 < 2.0f;
    eden_gl_context_set_drawable_size(up ? w * 2 : w / 2, up ? h * 2 : h / 2);
    const float k1 = eden_ui_raster_density();
    eden_native_gl_set_present(0);
    tick(2);
    eden_native_gl_set_present(1);
    int rer = 0, stale = 0;
    GLW::debugRasterStats(&rer, &stale, true);
    eden_gl_context_set_drawable_size(w, h);
    eden_native_apply_display_mode();
    char what[200];
    std::snprintf(what, sizeof(what), "density %.2f -> %.2f, %d label(s) re-rastered, %d stale blit(s)",
                  (double)k0, (double)k1, rer, stale);
    check(k1 != k0, "density: the faked monitor move changes the raster density", what);
    check(rer > 0 && stale == 0, "density: every label drawn after a monitor move is rastered at the new density", what);
    m->mods->back();
    m->showmods = false;
    m->showHome(false);
    tick(3);
}

int run_fit_selftest() {
    g_selftestTag = "eden-fit";
    g_fitGate = true;
    {   // UI.1: Jersey's raster tracks its size at every px a 1-4 px/pt desktop asks for, whatever this
        // window's snap is (CI's dummy video driver has none).
        char worst[96];
        const int bad = eden_text_raster_ink_sweep(20.0f, 80.0f, 0.2f, worst, sizeof(worst));
        char detail[160];
        std::snprintf(detail, sizeof(detail), "%d size(s) off%s%s", bad, bad > 0 ? ", worst " : "", bad > 0 ? worst : "");
        check(bad == 0, "display face: ink height tracks the size, 20-80 px", bad < 0 ? "no font" : detail);
    }
    if (!mutation_known("eden-fit", "--fit-mutate", g_opt.fitMutate, {"noreraster"})) return 2;
    GLW::debugNoReraster(g_opt.fitMutate == "noreraster");
    if (g_opt.winW > 0 && g_opt.winH > 0 && !eden_native_gl_window()) {
        // no window (CI's dummy video driver) would fit the 568-point floor, not the --device/--window the
        // gate was asked for: give the profile that box at 1x, safe insets included
        eden_display_set_viewport_px(g_opt.winW, g_opt.winH, g_opt.winW, g_opt.winH);
        eden_gl_context_set_drawable_size(g_opt.winW, g_opt.winH);
        eden_display_set_safe_insets(g_opt.safeL, g_opt.safeT, g_opt.safeR, g_opt.safeB);
    }
    eden_text_raster_record(1);
    const int rc = run_shot();
    eden_text_raster_record(0);
    if (rc == 0) fit_density_leg();
    {   // UI.23: a clip outside a 2D bracket is refused, so the list it was for draws past its edge
        const rcore::Invariants& v = rcore::inv();
        char detail[160];
        std::snprintf(detail, sizeof(detail), "clip %ld 2d %ld outside %ld; first: %s", v.clipMisuse, v.unbalanced2D, v.drawsOutsideFrame,
                      v.firstFailure.empty() ? "none" : v.firstFailure.c_str());
        check(v.clipMisuse == 0 && v.unbalanced2D == 0, "every screen draws and clips inside a 2D bracket", detail);
    }
    std::printf("[eden-fit] %s (%d failure(s)) at %.0fx%.0f points, touch floor %.0f\n",
                (rc || g_selftestFailures) ? "FAILURES" : "ALL PASS", g_selftestFailures,
                SCREEN_WIDTH, SCREEN_HEIGHT, GLW::touchFloor());
    return (rc || g_selftestFailures) ? 1 : 0;
}

}  // namespace g_shots
}  // namespace harness
