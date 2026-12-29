// mode_tools.cpp - Select mode (Classes/BuildTools) by keyboard and mouse, touch and controller: the same steps on each, run
// by --input-selftest, --touch-selftest and --gamepad-selftest. What the steps do to the box is --region-selftest's.
#include "harness.h"
#include "../../../Classes/BuildTools.h"
#include "../../../Classes/ModMenuScreen.h"
#include "../../../Classes/Prefab.h"
#include "../../../Classes/PrefabMenu.h"
#include "../../../Classes/Hotbar.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/Player.h"
#include "../../../Classes/RegionUndo.h"
#include "../../../Classes/ToolWheel.h"
#include "../seam/ActiveInput.h"
#include <algorithm>
#include <cmath>

extern "C" void eden_hotbar_scroll(int dir);   // Input.cpp
extern CGRect padbounds;   // Joystick.cpp

using namespace harness;

namespace harness {
namespace g_tools {
namespace {

using namespace BuildTools;

// Four blocks in cleared air, high up, with the player flying in front of them. Everything is put back at the end.
struct Stage {
    Terrain* ter = World::getWorld->terrain;
    Player* pl = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    const Vector home = pl->pos;
    const float yaw = pl->yaw, pitch = pl->pitch;
    const int mode = hud->mode, flew = eden_get_fly_mode(), slot = Hotbar::get().selected();
    const int X = (int)home.x, Y = T_HEIGHT - 9, Z = (int)home.z;
    char d[260];

    Stage() {
        eden_set_fly_mode(1);
        for (int x = X - 6; x <= X + 6; ++x)
            for (int z = Z - 3; z <= Z + 8; ++z)
                for (int y = Y - 5; y <= Y + 6; ++y) if (ter->getLand(x, z, y) > 0) put(x, y, z, TYPE_NONE);
        put(X - 2, Y, Z, TYPE_STONE);       // corner 1
        put(X + 2, Y + 2, Z, TYPE_BRICK);   // corner 2
        put(X, Y + 1, Z, TYPE_WOOD);        // between them
        put(X, Y - 2, Z, TYPE_STONE);       // beside the box
        hud->mode = MODE_BUILD;
        set_setting_by_key("build_tools", 1);
        tick(3);
    }
    ~Stage() {
        set_setting_by_key("build_tools", 0);
        for (int y = Y - 2; y <= Y + 2; ++y) for (int x = X - 2; x <= X + 2; ++x) put(x, y, Z, TYPE_NONE);
        eden_set_fly_mode(flew);
        hud->mode = mode;
        if (slot >= 0) Hotbar::get().select(slot);
        pl->pos = home;
        pl->vel = MakeVector(0, 0, 0);
        pl->yaw = yaw;
        pl->pitch = pitch;
        hud->sb->clear();
        tick(5);
    }
    void put(int x, int y, int z, int t) { ter->updateChunks(x, z, y, t); }
    void aim(int x, int y) { face_from(x + 0.5f, y + 0.5f, Z + 1.0f, 4.5f); }
    int blocks() {   // of the three in the box; 10 more for the one beside it
        return (ter->getLand(X - 2, Z, Y) > 0) + (ter->getLand(X + 2, Z, Y + 2) > 0) + (ter->getLand(X, Z, Y + 1) > 0) +
               10 * (ter->getLand(X, Z, Y - 2) > 0);
    }
    bool whole() { const Region::Box b = box(); return corners() == 2 && b.x == X - 2 && b.z == Z && b.y == Y && b.nx == 5 && b.nz == 1 && b.ny == 3; }
    const char* state() {
        const Region::Box b = box();
        std::snprintf(d, sizeof d, "mode %d, corners %d, box %d,%d,%d %dx%dx%d, side %d, blocks %d, says \"%s\"", hud->mode, corners(), b.x - X, b.z - Z, b.y - Y,
                      b.nx, b.nz, b.ny, side(), blocks(), hud->sb->current() ? hud->sb->current()->c_str() : "");
        return d;
    }
    // The list of prefabs, brought to a row: where to press it.
    CGPoint listed(int row) {
        CGRect r = CGRectMake(0, 0, 0, 0);
        ModMenuScreen::showRow(row);
        tick(2);
        ModMenuScreen::rowControlRect(row, &r);
        return CGPointMake(r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2);
    }
    static CGPoint answer(int button) {
        CGRect r = CGRectMake(0, 0, 0, 0);
        GLDialog::buttonRect(button, &r);
        return CGPointMake(r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2);
    }
    // Where the open picker shows a block.
    CGPoint pickerCell(int type) {
        for (int i = 0; i < Hud::pickerCellCount(hud->pickerPage); ++i)
            if (Hud::pickerCell(hud->pickerPage, i) == type) {
                const CGRect& r = hud->blockBounds[i];
                return CGPointMake(r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2);
            }
        return CGPointMake(-1, -1);
    }
    CGPoint pickerColour(int i) const {
        const CGRect& r = hud->colorBounds[i];
        return CGPointMake(r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2);
    }
    bool toolsBlock(int type, int paint) const { return BuildTools::block().type == type && BuildTools::block().paint == paint; }
    static bool listOpen() { return ModMenuScreen::serial() == PrefabMenu::SERIAL; }
    // Out or In is down: it steps at once, and again while it is held.
    bool grows(int to) {
        for (const Uint64 t0 = SDL_GetTicks(); box().nz != to && SDL_GetTicks() - t0 < 3000;) tick(1);
        return box().nz == to;
    }
    bool rests() {
        const int n = box().nz;
        for (const Uint64 t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < 600;) tick(1);
        return box().nz == n;
    }
};

}  // namespace

void keys_checks() {
    Stage s;
    const auto key = [](SDL_Scancode sc) { push_key(sc, true); tick(2); push_key(sc, false); tick(2); };
    const auto click = [](Uint8 b, int frames) { push_mouse_button(b, true); tick(frames); push_mouse_button(b, false); tick(4); };

    const auto tool = [&](int action) {   // by its number on the toolbar, over More where it is narrow
        if (numberOf(action) < 0) key((SDL_Scancode)(SDL_SCANCODE_1 + numberOf(MORE)));
        key((SDL_Scancode)(SDL_SCANCODE_1 + numberOf(action)));
    };

    set_setting_by_key("build_tools", 0);
    key(SDL_SCANCODE_G);
    const bool off = !active();
    set_setting_by_key("build_tools", 1);
    key(SDL_SCANCODE_G);
    check(off && active() && s.hud->hotbarButton(0).size.width == 0, "G opens Select mode, only with the setting on; the hotbar goes", s.state());

    s.aim(s.X - 2, s.Y);
    click(SDL_BUTTON_LEFT, 4);
    const bool one = corners() == 1;
    s.aim(s.X + 2, s.Y + 2);
    push_mouse_button(SDL_BUTTON_RIGHT, true);
    for (const Uint64 t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < 700;) tick(1);   // longer than Hold to mine waits
    push_mouse_button(SDL_BUTTON_RIGHT, false);
    tick(4);
    check(one && s.whole() && s.blocks() == 13, "either mouse button sets a corner, a held one sets one, and nothing is mined or built", s.state());

    s.aim(s.X, s.Y + 1);
    push_key(SDL_SCANCODE_RIGHTBRACKET, true);
    const bool out = s.grows(4);
    push_key(SDL_SCANCODE_RIGHTBRACKET, false);
    tick(2);
    const bool rests = s.rests() && box().z == s.Z;
    push_key(SDL_SCANCODE_LEFTBRACKET, true);
    const bool in = s.grows(1);
    push_key(SDL_SCANCODE_LEFTBRACKET, false);
    tick(2);
    check(out && rests && in && s.whole(), "] and [ move the side looked at, for as long as they are held", s.state());
    key(SDL_SCANCODE_N);
    const bool all = wholeBox();
    key(SDL_SCANCODE_N);
    check(all && !wholeBox(), "N turns Move box on and off", s.state());

    tool(CLEAR);
    const int cleared = s.blocks();
    key(SDL_SCANCODE_Z);
    const int undone = s.blocks();
    key(SDL_SCANCODE_Y);
    const int redone = s.blocks();
    key(SDL_SCANCODE_Z);
    std::snprintf(s.d, sizeof s.d, "blocks 13, cleared %d, undone %d, redone %d, undone %d", cleared, undone, redone, s.blocks());
    check(cleared == 10 && undone == 13 && redone == 10 && s.blocks() == 13, "its number clears the box and nothing beside it, Z undoes it, Y redoes it", s.d);

    tool(COPY);
    const bool copied = pasting() && !locked();
    s.aim(s.X, s.Y + 1);
    click(SDL_BUTTON_LEFT, 4);
    const bool lock = locked() && s.blocks() == 13;
    const int wide = pasteBox().nx;
    key(SDL_SCANCODE_R);
    const bool turned = pasteBox().nz == wide && wide == 5;
    key(SDL_SCANCODE_R);
    const Region::Clip was = clipboard();
    key(SDL_SCANCODE_H);
    const bool flipped = clipboard().types != was.types;
    key(SDL_SCANCODE_H);
    const int z = pasteBox().z;
    key(SDL_SCANCODE_LEFTBRACKET);
    const bool closer = pasteBox().z == z + 1;   // looking north
    check(copied && lock && turned && flipped && closer, "1 copies, a click locks the copy, R turns it, H flips it, [ brings it closer", s.state());
    const Region::Box to = pasteBox();
    key(SDL_SCANCODE_RETURN);
    const auto there = [&] { return s.ter->getLand(to.x, to.z, to.y) > 0 || s.ter->getLand(to.x + 4, to.z, to.y) > 0; };
    const bool placed = there() && !locked() && pasting();
    key(SDL_SCANCODE_Z);
    const bool gone = !there();
    key(SDL_SCANCODE_RETURN);
    const bool again = locked();
    key(SDL_SCANCODE_5);
    const bool unlocked = !locked();
    key(SDL_SCANCODE_E);
    const bool byUse = locked();
    key(SDL_SCANCODE_6);
    check(placed && gone && again && unlocked && byUse && !pasting() && active() && s.blocks() == 13,
          "Enter and E lock and place, Z undoes, 5 unlocks, 6 goes back to the box", s.state());

    key(SDL_SCANCODE_G);
    s.hud->blocktype = TYPE_GLASS;
    s.hud->block_paintcolor = 0;
    key(SDL_SCANCODE_G);
    s.aim(s.X - 2, s.Y);
    tool(REPLACE);
    const bool asked = replacing();
    key(SDL_SCANCODE_RETURN);
    const bool swapped = s.ter->getLand(s.X - 2, s.Z, s.Y) == TYPE_GLASS && s.ter->getLand(s.X + 2, s.Z, s.Y + 2) == TYPE_BRICK && !replacing();
    key(SDL_SCANCODE_Z);
    check(asked && swapped && s.ter->getLand(s.X - 2, s.Z, s.Y) == TYPE_STONE,
          "Replace takes the block looked at and the one in hand, Enter swaps them", s.state());
    tool(REPLACE);
    key((SDL_Scancode)(SDL_SCANCODE_1 + numberOf(WITH)));
    s.aim(s.X + 2, s.Y + 2);
    click(SDL_BUTTON_LEFT, 4);
    key(SDL_SCANCODE_RETURN);
    const bool picked = s.ter->getLand(s.X - 2, s.Z, s.Y) == TYPE_BRICK;
    key(SDL_SCANCODE_Z);
    check(picked && s.whole() && s.blocks() == 13, "With, then a click on a block, takes that block", s.state());

    tool(PREFABS);
    const bool list = Stage::listOpen();
    key(SDL_SCANCODE_1);               // Copy, in the game
    key(SDL_SCANCODE_G);
    const bool held = Stage::listOpen() && active() && !pasting();
    CGPoint at = s.listed(PrefabMenu::saveRow());
    ui_tap(at.x, at.y); tick(3);
    for (int i = 0; i < 12; ++i) key(SDL_SCANCODE_BACKSPACE);
    push_text("Keys gate"); tick(2);
    key(SDL_SCANCODE_RETURN);
    const int row = PrefabMenu::rowOf("Keys gate");
    at = s.listed(row);
    ui_tap(at.x, at.y); tick(3);
    const bool asks = GLDialog::active();
    key(SDL_SCANCODE_ESCAPE);
    const bool first = !GLDialog::active() && Stage::listOpen();
    key(SDL_SCANCODE_ESCAPE);
    tick(4);
    Prefab::remove("Keys gate.epfab");
    std::snprintf(s.d, sizeof s.d, "list %d, held %d, row %d, asks %d, first %d, open %d, menu %d", list, held, row, asks, first, Stage::listOpen(), eden_hud_in_menu());
    check(list && held && row > 0 && asks && first && !Stage::listOpen() && active() && !eden_hud_in_menu() && s.whole() && s.blocks() == 13,
          "Prefabs opens the list, the tools' keys wait, a name is typed, Escape goes back a step at a time", s.d);

    const int slot = Hotbar::get().selected(), hand = s.hud->blocktype, paint = s.hud->block_paintcolor, colour = s.hud->paintColor;
    s.aim(s.X - 2, s.Y);
    click(SDL_BUTTON_MIDDLE, 2);
    const bool stone = s.toolsBlock(TYPE_STONE, 0);
    s.aim(s.X + 2, s.Y + 2);
    click(SDL_BUTTON_MIDDLE, 2);
    check(stone && s.toolsBlock(TYPE_BRICK, 0) && s.whole() && s.hud->blocktype == hand && active(),
          "a middle click makes the block looked at the tools' own, and nothing else", s.state());

    key(SDL_SCANCODE_Q); tick(6);
    const bool blocks = picking() && s.hud->mode == MODE_PICK_BLOCK;
    key(SDL_SCANCODE_7);   // no hotbar there
    CGPoint cell = s.pickerCell(TYPE_WOOD);
    ui_tap(cell.x, cell.y); tick(6);
    const bool took = active() && s.toolsBlock(TYPE_WOOD, 0);
    key(SDL_SCANCODE_C); tick(6);
    const bool colours = picking() && s.hud->mode == MODE_PICK_COLOR;
    key(SDL_SCANCODE_Q); tick(6);
    const bool switched = s.hud->mode == MODE_PICK_BLOCK;
    key(SDL_SCANCODE_Q); tick(6);
    const bool closed = active() && s.toolsBlock(TYPE_WOOD, 0);
    key(SDL_SCANCODE_C); tick(6);
    cell = s.pickerColour(11);
    ui_tap(cell.x, cell.y); tick(6);
    std::snprintf(s.d, sizeof s.d, "blocks %d, took %d, colours %d, switched %d, closed %d, block %d/%d, mode %d", blocks, took, colours, switched, closed,
                  BuildTools::block().type, BuildTools::block().paint, s.hud->mode);
    check(blocks && took && colours && switched && closed && active() && s.toolsBlock(TYPE_WOOD, 12) && s.whole(),
          "Q and C open the pickers for the tools; a click or the same key comes back to the box", s.d);
    key(SDL_SCANCODE_Q); tick(6);
    key(SDL_SCANCODE_ESCAPE); tick(20);
    const bool over = eden_hud_in_menu() && s.hud->mode == MODE_SELECT;
    key(SDL_SCANCODE_ESCAPE); tick(20);
    check(over && !eden_hud_in_menu() && active() && s.whole(), "Escape over the picker pauses, with Select mode under it", s.state());

    for (SDL_Scancode sc : {SDL_SCANCODE_F, SDL_SCANCODE_7}) { key(sc); tick(6); }
    eden_hotbar_scroll(1);
    check(s.hud->blocktype == hand && s.hud->block_paintcolor == paint && s.hud->paintColor == colour, "the hand is as it was", s.state());
    check(active() && Hotbar::get().selected() == slot && s.whole(), "the keys of the tools and the hotbar do nothing in it", s.state());

    key(SDL_SCANCODE_ESCAPE);
    tick(20);
    const bool paused = eden_hud_in_menu() != 0;
    key(SDL_SCANCODE_8);
    key(SDL_SCANCODE_G);
    const bool still = active() && s.blocks() == 13;
    key(SDL_SCANCODE_ESCAPE);
    tick(20);
    check(paused && still && active() && !eden_hud_in_menu(), "Escape pauses, and the tools' keys wait", s.state());

    key(SDL_SCANCODE_E);
    const Region::Box b = box();
    check(corners() == 1 && b.x == (int)s.pl->pos.x && b.z == (int)s.pl->pos.z && std::fabs(b.y - (s.pl->pos.y - s.pl->boxheight / 2)) < 1.05f,
          "E starts a new box in the cell the player stands in", s.state());
    key(SDL_SCANCODE_P);
    const bool polygon = outlining();
    s.aim(s.X - 2, s.Y);
    click(SDL_BUTTON_LEFT, 4);
    s.aim(s.X + 2, s.Y + 2);
    click(SDL_BUTTON_LEFT, 4);
    key(SDL_SCANCODE_E);
    const bool three = points() == 3;
    key(SDL_SCANCODE_Z);
    const bool two = points() == 2;
    key(SDL_SCANCODE_Y);
    key(SDL_SCANCODE_RETURN);
    const Region::Box shape = box();
    check(polygon && three && two && !outlining() && corners() == 2 && shape.nx == 5 && shape.nz > 1 && s.blocks() == 13,
          "P, two clicks and E make points, Z and Y take one back and return it, Enter closes the polygon", s.state());
    key(SDL_SCANCODE_P);
    key(SDL_SCANCODE_1);
    check(!outlining() && active() && corners() == 2, "1 cancels it", s.state());
    key(SDL_SCANCODE_G);
    const bool back = s.hud->mode == MODE_BUILD;
    key(SDL_SCANCODE_1);
    check(back && s.blocks() == 13 && s.hud->mode != MODE_SELECT, "G goes back to the tool in hand, and the number keys to the hotbar", s.state());
}

void touch_checks(const std::function<void(Uint32 type, float x, float yUp)>& finger) {
    Stage s;
    const auto middle = [](const CGRect& r) { return CGPointMake(r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2); };
    const auto tapAt = [&](CGPoint p) {
        finger(SDL_EVENT_FINGER_DOWN, p.x, p.y); tick(4);
        finger(SDL_EVENT_FINGER_UP, p.x, p.y); tick(4);
    };
    const auto tap = [&](int action) { tapAt(middle(buttonRect(action))); };
    const CGPoint centre = CGPointMake(SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2);
    const CGRect way = RectFromButton(s.hud->rtools);
    char d[200];

    set_setting_by_key("small_blocks", 1);
    s.hud->placeSizeButton();
    const CGPoint size = middle(RectFromButton(s.hud->rsize));
    int seen[3];
    for (int& n : seen) { tapAt(size); n = s.hud->buildDiv; }
    std::snprintf(d, sizeof d, "%d %d %d, 50 under the flag: %d", seen[0], seen[1], seen[2], s.hud->rsize.origin.y == s.hud->rtools.origin.y - 50);
    check(seen[0] == 2 && seen[1] == 4 && seen[2] == 1 && s.hud->rsize.origin.y == s.hud->rtools.origin.y - 50,
          "the size button under the flag goes 1/2, 1/4, whole", d);
    const int before = s.hud->mode;
    set_setting_by_key("small_blocks", 0);
    tapAt(size);
    check(s.hud->buildDiv == 1 && !s.hud->sizeButtonShown() && s.hud->mode == before, "with Small blocks off it is not there", s.state());

    tapAt(middle(way));
    check(active(), "the flag under the gear opens Select mode", s.state());
    s.aim(s.X - 2, s.Y);
    tapAt(centre);
    const bool one = corners() == 1;
    finger(SDL_EVENT_FINGER_DOWN, centre.x, centre.y); tick(3);
    for (int i = 1; i <= 8; ++i) { finger(SDL_EVENT_FINGER_MOTION, centre.x + i * 12, centre.y); tick(2); }
    finger(SDL_EVENT_FINGER_UP, centre.x + 96, centre.y); tick(4);
    const bool looked = corners() == 1;
    s.aim(s.X + 2, s.Y + 2);
    tapAt(centre);
    check(one && looked && s.whole() && s.blocks() == 13, "a tap sets a corner, a drag looks round", s.state());

    const auto places = [&](const char* step) {   // where the buttons are
        std::string bad;
        const CGRect safe = GLW::safeRect();
        std::vector<std::pair<std::string, CGRect>> r;
        for (int a = 0; a < ACTIONS; ++a) if (buttonRect(a).size.width > 0) r.push_back({"button " + std::to_string(a), buttonRect(a)});
        const size_t mine = r.size();
        for (const auto& o : {std::make_pair("gear", s.hud->rmenu), std::make_pair("way in", s.hud->rtools), std::make_pair("jump", s.hud->rjumphit),
                              std::make_pair("crouch", s.hud->rcrouchhit)}) r.push_back({o.first, RectFromButton(o.second)});
        r.push_back({"stick", padbounds});
        for (size_t i = 0; i < mine; ++i) {
            const CGRect& a = r[i].second;
            const float floor = GLW::touchFloor() - 0.01f;
            if (a.size.width < floor || a.size.height < floor) bad += r[i].first + " is small; ";
            if (a.origin.x < safe.origin.x || a.origin.y < safe.origin.y || a.origin.x + a.size.width > safe.origin.x + safe.size.width + 0.01f ||
                a.origin.y + a.size.height > safe.origin.y + safe.size.height + 0.01f) bad += r[i].first + " is outside; ";
            for (size_t j = i + 1; j < r.size(); ++j) {
                const CGRect& b = r[j].second;
                if (a.origin.x < b.origin.x + b.size.width && b.origin.x < a.origin.x + a.size.width && a.origin.y < b.origin.y + b.size.height &&
                    b.origin.y < a.origin.y + a.size.height) bad += r[i].first + " is on " + r[j].first + "; ";
            }
        }
        check(bad.empty(), (std::string(step) + ": its buttons are a finger wide, on the screen and clear of each other, the stick and Jump").c_str(), bad.c_str());
    };
    places("the box");

    s.aim(s.X, s.Y + 1);
    tap(OUT);
    const bool step = box().nz == 2;
    const CGPoint o = middle(buttonRect(OUT));
    finger(SDL_EVENT_FINGER_DOWN, o.x, o.y);
    const bool more = s.grows(5);
    finger(SDL_EVENT_FINGER_UP, o.x, o.y); tick(4);
    const bool rests = s.rests();
    for (int i = 0; i < 4; ++i) tap(IN);
    check(step && more && rests && s.whole(), "Out and In step once a tap, and on while held", s.state());

    const CGPoint c = middle(buttonRect(CLEAR));
    finger(SDL_EVENT_FINGER_DOWN, c.x, c.y); tick(3);
    finger(SDL_EVENT_FINGER_MOTION, centre.x, centre.y); tick(3);
    finger(SDL_EVENT_FINGER_UP, centre.x, centre.y); tick(4);
    const bool kept = s.blocks() == 13 && s.whole();
    tap(CLEAR);
    const int cleared = s.blocks();
    tap(UNDO);
    std::snprintf(s.d, sizeof s.d, "slid off %d, cleared %d, undone %d", kept, cleared, s.blocks());
    check(kept && cleared == 10 && s.blocks() == 13, "Clear and Undo act when the finger lets go on them, not off them", s.d);

    tap(COPY);
    const bool copied = pasting() && !locked();
    s.aim(s.X, s.Y + 1);
    tapAt(centre);
    const bool lock = locked();
    places("the copy");
    const Region::Box at = pasteBox();
    tapAt(centre);                    // locked: a stray tap does nothing
    const bool stray = locked() && s.blocks() == 13;
    tap(IN);
    const Region::Box to = pasteBox();
    tap(PLACE);
    const bool placed = s.ter->getLand(to.x, to.z, to.y) == TYPE_STONE && !locked() && pasting();
    tap(UNDO);
    const bool gone = s.ter->getLand(to.x, to.z, to.y) <= 0;
    tap(DONE);
    check(copied && lock && stray && to.z == at.z + 1 && placed && gone && !pasting() && active() && s.blocks() == 13,
          "Copy, a tap to lock, Closer, Place, Undo and Done", s.state());

    const auto tool = [&](int action) {
        if (buttonRect(action).size.width == 0) tap(MORE);
        tap(action);
    };
    s.aim(s.X, s.Y + 1);
    const int hand = s.hud->blocktype, paint = s.hud->block_paintcolor, colour = s.hud->paintColor;
    tap(BLOCK);
    const bool opens = picking() && s.hud->mode == MODE_PICK_BLOCK;
    tapAt(s.pickerCell(TYPE_WOOD));
    const bool took = active() && s.toolsBlock(TYPE_WOOD, 0) && s.whole();
    tap(BLOCK);
    tapAt(middle(RectFromButton(s.hud->rpaint)));
    const bool colours = picking() && s.hud->mode == MODE_PICK_COLOR;
    tapAt(s.pickerColour(11));
    const bool coloured = active() && s.toolsBlock(TYPE_WOOD, 12);
    tap(BLOCK);
    tap(BLOCK);
    const bool shuts = active();
    tap(BLOCK);
    tapAt(middle(RectFromButton(s.hud->rbuild)));
    const bool build = active();
    bool stayed = true;
    tap(BLOCK);
    for (const ::Button* b : {&s.hud->rburn, &s.hud->rmine}) { tapAt(middle(RectFromButton(*b))); stayed = stayed && picking(); }
    tapAt(middle(RectFromButton(s.hud->rmenu))); tick(20);
    const bool pause = eden_hud_in_menu() && s.hud->mode == MODE_SELECT;
    tapAt(middle(RectFromButton(s.hud->rmenu))); tick(20);
    tap(BLOCK);
    s.pl->dead = true; tick(1);
    const bool dead = !picking();
    s.pl->dead = false; tick(3);
    std::snprintf(s.d, sizeof s.d, "opens %d, took %d, colours %d %d, shuts %d %d, stayed %d, pause %d, dead %d", opens, took, colours, coloured, shuts, build, stayed, pause, dead);
    check(opens && took && colours && coloured && shuts && build && stayed && pause && dead && active() && s.whole() && s.blocks() == 13,
          "the block under the flag: pick a block and a colour, close it again; pause and death shut it", s.d);
    tool(STACK);
    places("the stack");
    const bool stacked = stacking() && !locked();
    tap(DONE);
    s.aim(s.X - 2, s.Y);
    tool(REPLACE);
    places("Replace");
    const bool replace = replacing();
    tap(DONE);
    check(s.hud->blocktype == hand && s.hud->block_paintcolor == paint && s.hud->paintColor == colour, "the hand is as it was", s.state());
    tap(BLOCK);
    tapAt(s.pickerCell(TYPE_GLASS));
    tool(FILL);
    places("the Fill step");
    tap(PLACE);
    const bool filled = s.ter->getLand(s.X + 1, s.Z, s.Y) == TYPE_GLASS;
    tap(UNDO);
    check(stacked && replace && filled && s.whole() && s.blocks() == 13 && active(), "Stack and Replace open and close, Fill and Undo", s.state());
    tool(PREFABS);
    const bool list = Stage::listOpen();
    tapAt(s.listed(PrefabMenu::saveRow()));
    tapAt(Stage::answer(0));
    const std::string name = Prefab::list().empty() ? "" : Prefab::list().back().name;
    tapAt(s.listed(PrefabMenu::rowOf(name.c_str())));
    const bool asks = GLDialog::active();
    tapAt(Stage::answer(0));
    const bool placing = pasting() && !Stage::listOpen();
    tap(DONE);
    tool(PREFABS);
    tapAt(middle(ModMenuScreen::controlRect("back")));
    Prefab::remove(name + ".epfab");
    std::snprintf(s.d, sizeof s.d, "list %d, saved \"%s\", asks %d, placing %d, open %d", list, name.c_str(), asks, placing, Stage::listOpen());
    check(list && asks && placing && !Stage::listOpen() && active() && s.whole() && s.blocks() == 13, "Prefabs: save the box, tap it, Place, and Back", s.d);
    if (numberOf(MORE) >= 0) {
        if (numberOf(CUT) < 0) tap(MORE);
        places("More");
        tap(MORE);
    }

    tap(POLYGON);
    const bool polygon = outlining();
    places("the polygon");
    s.aim(s.X - 2, s.Y);
    tapAt(centre);
    s.aim(s.X + 2, s.Y + 2);
    tapAt(centre);
    tap(HERE);
    const int three = points();
    tap(UNDO);
    const int two = points();
    tap(REDO);
    places("three points");
    s.aim(s.X - 2, s.Y);
    tapAt(centre);
    const Region::Box shape = box();
    std::snprintf(s.d, sizeof s.d, "opens %d, %d points, %d, %d after closing, box %dx%dx%d", polygon, three, two, points(), shape.nx, shape.nz, shape.ny);
    check(polygon && three == 3 && two == 2 && !outlining() && corners() == 2 && shape.nx == 5 && shape.nz > 1 && s.blocks() == 13,
          "Polygon: taps and Point here, Undo and Redo, a tap on the first point closes it", s.d);
    tap(POLYGON);
    tap(DONE);
    const bool cancelled = !outlining() && active();
    s.aim(s.X - 2, s.Y);
    tapAt(centre);
    s.aim(s.X + 2, s.Y + 2);
    tapAt(centre);
    check(cancelled && s.whole(), "Cancel goes back, and two taps are a box again", s.state());

    bool stays = true;
    for (const ::Button* b : {&s.hud->rburn, &s.hud->rmine, &s.hud->rbuild, &s.hud->rpaint}) { tapAt(middle(RectFromButton(*b))); stays = stays && active(); }
    check(stays && s.blocks() / 10 == 1, "the hidden tool buttons take no taps", s.state());
    tap(DONE);
    const bool done = s.hud->mode == MODE_BUILD;
    tapAt(middle(way));
    const bool again = active();
    tapAt(middle(way));
    check(done && again && s.hud->mode == MODE_BUILD, "Done and the cube go back to the tool in hand", s.state());
}

void pad_checks(SDL_Joystick* vj) {
    Stage s;
    const auto button = [&](SDL_GamepadButton b, bool down) { SDL_SetJoystickVirtualButton(vj, b, down); tick(3); };
    const auto press = [&](SDL_GamepadButton b) { button(b, true); button(b, false); };
    const auto pull = [&](SDL_GamepadAxis a) {
        SDL_SetJoystickVirtualAxis(vj, a, SDL_JOYSTICK_AXIS_MAX); tick(6);
        SDL_SetJoystickVirtualAxis(vj, a, SDL_JOYSTICK_AXIS_MIN); tick(6);
    };
    const auto point = [&](int item) {
        const float a = ToolWheel::angleOf(item);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, (Sint16)(32767 * std::sin(a)));
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, (Sint16)(-32767 * std::cos(a)));
        tick(2);
    };
    const auto centre = [&] {
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
        SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, 0);
        tick(3);
    };
    const auto take = [&](int item) { press(SDL_GAMEPAD_BUTTON_DPAD_DOWN); point(item); press(SDL_GAMEPAD_BUTTON_SOUTH); centre(); };
    const auto reach = [&] {
        std::string r;
        press(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        for (int i = 0; i < ToolWheel::ITEMS; ++i) if (ToolWheel::shown(i)) { point(i); r += std::to_string(ToolWheel::aimed()) + " "; }
        centre();
        press(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        return r;
    };
    const std::string without = reach();
    set_setting_by_key("small_blocks", 1);
    const std::string with = reach();
    set_setting_by_key("small_blocks", 0);
    std::snprintf(s.d, sizeof s.d, "%s/ %s", without.c_str(), with.c_str());
    check(without == "0 1 2 6 " && with == "0 1 2 3 4 5 6 ", "the wheel has a place for the building tools, with the sizes and without", s.d);
    take(ToolWheel::TOOLS);
    check(active() && ToolWheel::current(ToolWheel::TOOLS) && !ToolWheel::current(ToolWheel::BUILD), "taking it opens Select mode", s.state());

    s.aim(s.X - 2, s.Y);
    pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const bool one = corners() == 1;
    s.aim(s.X + 2, s.Y + 2);
    pull(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    check(one && s.whole() && s.blocks() == 13, "either trigger sets a corner", s.state());

    s.aim(s.X, s.Y + 1);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true);
    const bool out = s.grows(4);
    button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false);
    const bool rests = s.rests();
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    const bool in = s.grows(1);
    button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
    check(out && rests && in && s.whole() && active(), "D-pad Right and Left are Out and In, while they are held", s.state());
    const int view = CAMERA_VIEW;
    press(SDL_GAMEPAD_BUTTON_DPAD_UP);
    const bool all = wholeBox() && CAMERA_VIEW == view;
    press(SDL_GAMEPAD_BUTTON_DPAD_UP);
    check(all && !wholeBox(), "D-pad Up is Move box, not the camera", s.state());

    const auto walk = [&](int action) {   // the highlight to it, turning to the toolbar's other page if it is there
        if (action != UNDO && action != REDO && action != BLOCK && action != POLYGON && numberOf(action) < 0) {
            for (int i = 0; i < 16 && focused() != MORE; ++i) press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
            press(SDL_GAMEPAD_BUTTON_NORTH);
        }
        for (int i = 0; i < 16 && focused() != action; ++i) press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    };
    std::vector<int> bar;
    for (int a = 0; a < ACTIONS; ++a) if (numberOf(a) >= 0) bar.push_back(a);
    std::sort(bar.begin(), bar.end(), [](int a, int b) { return numberOf(a) < numberOf(b); });
    bar.push_back(UNDO); bar.push_back(REDO); bar.push_back(BLOCK); bar.push_back(POLYGON);
    std::string stops;
    for (size_t i = 0; i < bar.size(); ++i) { stops += std::to_string(focused()) + " "; press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER); }
    const bool round = focused() == COPY;
    press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    const bool left = focused() == POLYGON;
    press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    std::string want;
    for (int a : bar) want += std::to_string(a) + " ";
    check(stops == want && round && left, "LB and RB go round the toolbar, Undo, Redo, the block and Polygon", stops.c_str());
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const bool copied = pasting() && !locked() && focused() == TURN;
    s.aim(s.X, s.Y + 1);
    pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const bool lock = locked();
    press(SDL_GAMEPAD_BUTTON_DPAD_UP);
    const bool turned = pasteBox().nz == 5 && CAMERA_VIEW == view;
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const bool twice = pasteBox().nx == 5;
    press(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    const Region::Box to = pasteBox();
    press(SDL_GAMEPAD_BUTTON_WEST);
    const auto there = [&] { return s.ter->getLand(to.x, to.z, to.y) > 0 || s.ter->getLand(to.x + 4, to.z, to.y) > 0; };
    const bool placed = there() && !locked();
    press(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    const bool gone = !there();
    walk(DONE);
    press(SDL_GAMEPAD_BUTTON_NORTH);
    check(copied && lock && turned && twice && placed && gone && !pasting() && active() && s.blocks() == 13,
          "Y on Copy, a trigger locks, D-pad Up and Y on Rotate turn, X places, R3 undoes, Y on Done", s.state());
    walk(CLEAR);
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const int cleared = s.blocks();
    press(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    const int undone = s.blocks();
    walk(CLEAR);
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const int redone = s.blocks();
    press(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    std::snprintf(s.d, sizeof s.d, "cleared %d, undone %d, redone %d, undone %d", cleared, undone, redone, s.blocks());
    check(cleared == 10 && undone == 13 && redone == 10 && s.blocks() == 13, "Y presses the one highlighted, R3 undoes", s.d);

    walk(PREFABS);
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const bool list = Stage::listOpen();
    CGRect lit = CGRectMake(0, 0, 0, 0), save = lit;       // it starts on Save the box
    const bool first = GLW::Focus::focusedRect(&lit) && ModMenuScreen::rowControlRect(PrefabMenu::saveRow(), &save) && std::fabs(lit.origin.y - save.origin.y) < 1;
    if (first) press(SDL_GAMEPAD_BUTTON_SOUTH);
    const bool asks = GLDialog::active();
    press(SDL_GAMEPAD_BUTTON_EAST);
    const bool step = !GLDialog::active() && Stage::listOpen();
    press(SDL_GAMEPAD_BUTTON_EAST);
    std::snprintf(s.d, sizeof s.d, "list %d, first %d, asks %d, step %d, open %d", list, first, asks, step, Stage::listOpen());
    check(list && asks && step && !Stage::listOpen() && active() && s.whole() && s.blocks() == 13, "Y on Prefabs opens the list; A presses in it, B goes back a step at a time", s.d);

    const int hand = s.hud->blocktype;
    walk(BLOCK);
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const bool opens = picking() && s.hud->mode == MODE_PICK_BLOCK;
    press(SDL_GAMEPAD_BUTTON_EAST);
    const bool shuts = active() && s.whole();
    press(SDL_GAMEPAD_BUTTON_NORTH);
    press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    const bool colours = picking() && s.hud->mode == MODE_PICK_COLOR;
    press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    press(SDL_GAMEPAD_BUTTON_WEST);   // no "Put in slot" for the tools
    const Block was = BuildTools::block();
    press(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    press(SDL_GAMEPAD_BUTTON_SOUTH);
    const Block now = BuildTools::block();
    std::snprintf(s.d, sizeof s.d, "opens %d, shuts %d, colours %d, block %d then %d, hand %d then %d, mode %d", opens, shuts, colours, was.type, now.type, hand,
                  s.hud->blocktype, s.hud->mode);
    check(opens && shuts && colours && active() && now.type != was.type && s.hud->blocktype == hand && s.whole(),
          "Y on the block opens its picker; B closes it, RB turns to colours, A picks", s.d);
    press(SDL_GAMEPAD_BUTTON_WEST);
    check(corners() == 1 && box().x == (int)s.pl->pos.x && box().z == (int)s.pl->pos.z, "X is Corner here", s.state());
    walk(POLYGON);
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const bool polygon = outlining() && focused() == PLACE;
    s.aim(s.X - 2, s.Y);
    pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    s.aim(s.X + 2, s.Y + 2);
    pull(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    press(SDL_GAMEPAD_BUTTON_WEST);
    press(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    const int two = points();
    press(SDL_GAMEPAD_BUTTON_WEST);
    const int three = points();
    press(SDL_GAMEPAD_BUTTON_NORTH);
    const Region::Box shape = box();
    std::snprintf(s.d, sizeof s.d, "opens %d, %d then %d points, box %dx%dx%d", polygon, two, three, shape.nx, shape.nz, shape.ny);
    check(polygon && two == 2 && three == 3 && !outlining() && corners() == 2 && shape.nx == 5 && shape.nz > 1,
          "Y on Polygon, a trigger or X for a point, R3 takes one back, Y closes it", s.d);
    walk(DONE);
    const bool onDone = focused() == DONE;
    press(SDL_GAMEPAD_BUTTON_NORTH);
    check(onDone && s.hud->mode == MODE_BUILD, "Y on Done goes back to the tool in hand, and opens no picker", s.state());
    take(ToolWheel::TOOLS);
    const bool again = active();
    take(ToolWheel::PAINT);
    check(again && s.hud->mode == MODE_PAINT, "another tool from the wheel ends it", s.state());
}

}  // namespace g_tools
}  // namespace harness
