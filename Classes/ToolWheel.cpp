// ToolWheel.cpp - see ToolWheel.h.
#include "ToolWheel.h"
#include "BuildTools.h"
#include "GLWidgets.h"
#include "Graphics.h"
#include "Hotbar.h"
#include "Hud.h"
#include "MpWorld.h"
#include "Resources.h"
#include "UIIcons.h"
#include "World.h"
#include <cmath>

extern bool SMALL_BLOCKS_ENABLED;
extern "C" int eden_build_tool_mode(void);   // Input.cpp

namespace ToolWheel {

static bool s_open = false;
static int  s_aimed = -1;

static Hud* hud() { return World::getWorld ? World::getWorld->hud : NULL; }

bool canOpen() {
    const Hud* h = hud();
    return h && !h->hideui && !h->inmenu && h->mode != MODE_CAMERA;
}
void open()   { s_open = true; s_aimed = -1; }
void close()  { s_open = false; s_aimed = -1; }
bool isOpen() { return s_open; }
int  aimed()  { return s_aimed; }

static bool  isSize(int item) { return item >= QUARTER && item <= WHOLE; }
float angleOf(int item) {
    const bool four = shown(QUARTER) && shown(TOOLS);
    if (item == TOOLS && !four) return (float)M_PI;
    if (four && item >= QUARTER) return (float)M_PI / 180 * (110 + 140.0f / 3 * (item - QUARTER));
    return (float)M_PI / 3 * (item - BUILD);
}
static int   sizeOf(int item)  { return item == WHOLE ? 1 : item == HALF ? 2 : 4; }

bool shown(int item) {
    if (item < 0 || item >= ITEMS) return false;
    if (item == TOOLS) return BuildTools::available();
    return !isSize(item) || (SMALL_BLOCKS_ENABLED && !MpWorld::active());
}

void aim(float x, float y) {
    s_aimed = -1;
    if (x == 0 && y == 0) return;
    float near = (float)M_PI / 6;   // no further off than a twelfth of a turn
    for (int i = 0; i < ITEMS; i++) {
        const float off = shown(i) ? fabsf(remainderf(atan2f(x, -y) - angleOf(i), 2 * (float)M_PI)) : near;
        if (off < near) { near = off; s_aimed = i; }
    }
}

bool current(int item) {
    const Hud* h = hud();
    if (!h || !shown(item)) return false;
    if (isSize(item)) return h->buildDiv == sizeOf(item);
    if (item == TOOLS || BuildTools::active()) return item == TOOLS && BuildTools::active();
    if (h->mode == MODE_NONE) return item == NO_TOOL;
    const int tool = eden_build_tool_mode();   // not `mode`: mining keeps the tool in hand
    return (item == PAINT && tool == MODE_PAINT) || (item == BUILD && tool == MODE_BUILD);
}

std::string name(int item) {
    Hud* h = hud();
    if (!h || !shown(item)) return std::string();
    if (isSize(item)) return Hud::buildDivName(sizeOf(item));
    if (item == TOOLS) return "Building tools";
    if (item == NO_TOOL) return "No tool";
    if (item == PAINT) return h->paintColor ? "Paint: colour " + std::to_string((int)h->paintColor) : "Paint";
    const std::string block = Hotbar::label(h->blockSlot());
    return block.empty() ? "Build" : "Build: " + block;
}

// Paint or build. A slot that holds the colour or block is that slot; else the bar is left alone.
static void arm(Hud* h, const HotbarSlot& item, int mode) {
    Hotbar& hb = Hotbar::get();
    if (item.kind != HOTBAR_EMPTY)
        for (int i = 0; i < Hotbar::SLOTS; i++)
            if (hb.slot(i) == item && hb.select(i)) return;   // (makes its own sound)
    h->mode = mode;
    Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
}

void choose() {
    const int item = s_aimed;
    close();
    Hud* h = hud();
    if (!h || !shown(item)) return;
    if (item == PAINT) { arm(h, HotbarSlot::paint(h->paintColor), MODE_PAINT); return; }
    if (item == TOOLS) { BuildTools::enter(); return; }
    if (isSize(item)) h->setBuildDiv(sizeOf(item));
    if (item == BUILD || (isSize(item) && (h->mode == MODE_NONE || h->mode == MODE_SELECT))) { arm(h, h->blockSlot(), MODE_BUILD); return; }
    if (item == NO_TOOL) h->mode = MODE_NONE;
    Resources::getResources->playSound(S_MENU_BUTTON_PRESS);
}

// Square cells on a circle round the middle of the screen, moved off it only as far as the hotbar needs. The name of the
// one aimed at goes across the middle, where no cell reaches.
void render() {
    using namespace GLW;
    Hud* h = hud();
    if (!s_open || !h) return;
    const CGRect area = h->playRect();
    const float R = fminf(du(96), area.size.height * 0.4f);
    const float cell = floorf(fminf(du(48), R * 0.5f));
    const float reach = R + cell * 0.5f;
    const float cx = area.origin.x + area.size.width * 0.5f;
    const float cy = fmaxf(area.origin.y + reach, fminf(SCREEN_HEIGHT * 0.5f, area.origin.y + area.size.height - reach));

    const auto plate = [&](int i) {
        const bool on = i == s_aimed, cur = current(i);
        const float side = cell + (on ? du(8) : 0.0f);
        const CGRect r = CGRectMake(floorf(cx + R * sinf(angleOf(i)) - side * 0.5f), floorf(cy + R * cosf(angleOf(i)) - side * 0.5f), side, side);
        fill(r.origin.x + 2 * u(), r.origin.y - 2 * u(), side, side, rgb(0x000000, 0.35f));
        fill(r, rgb(on ? 0x2c2b2b : 0x000000, on ? 0.9f : 0.6f));
        const float pad = fmaxf(2.0f, floorf(side * 0.12f));
        const CGRect in = CGRectMake(r.origin.x + pad, r.origin.y + pad, side - pad * 2, side - pad * 2);
        if (i == BUILD) {
            Hud::drawSlotIcon(h->blockSlot(), in);
        } else if (i == PAINT) {
            Pen::textured(true);
            Pen::color(1, 1, 1, 1);
            Resources::getResources->getPaintTex(h->paintColor)->drawInRect(in);
        } else if (i == NO_TOOL || i == TOOLS) {
            Pen::textured(true);
            icon(i == TOOLS ? UIICON_BOX : UIICON_X, in, kWhite);
        } else {
            static Label lbl[3];
            static float pt = 0;
            if (pt != du(20)) {
                pt = du(20);
                static const char* const kText3[3] = {"1/4", "1/2", "1"};
                for (int k = 0; k < 3; k++) lbl[k].set(kText3[k], pt, UITextAlignmentCenter);
            }
            const Label& l = lbl[i - QUARTER];
            l.drawCentered(r.origin.x + side * 0.5f, r.origin.y + side * 0.5f + l.height() * 0.5f, kWhite);
        }
        Pen::textured(false);
        Pen::color(1, 1, 1, 1);
        Pen::blend(true);
        Pen::blendFunc(R::B_ALPHA);
        border(r, (on || cur ? 3 : 2) * u(), rgb(cur ? 0x89c31f : on ? 0xffffff : 0x646464));   // lime: in use, as in the hotbar
    };
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
    for (int i = 0; i < ITEMS; i++) if (shown(i)) plate(i);
    if (s_aimed >= 0) {
        static Label lbl;
        static std::string text;
        static float pt = 0, room = 0;
        const std::string now = name(s_aimed);
        const float w = 2 * reach;
        if (now != text || pt != du(20) || room != w) {
            text = now; pt = du(20); room = w;
            lbl.setClip(w);
            lbl.set(text.c_str(), pt, UITextAlignmentCenter);
        }
        const float bw = lbl.width() + du(12), bh = lbl.height() + du(6);
        fill(cx - bw * 0.5f, cy - bh * 0.5f, bw, bh, rgb(0x000000, 0.6f));
        lbl.drawChrome(cx, cy + lbl.height() * 0.5f, kWhite, rgb(0x000000, 0.8f));
    }
    Pen::textured(true);
    Pen::color(1, 1, 1, 1);
}

}
