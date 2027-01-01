//
//  Hud.h
//  prototype
//
//  Created by Ari Ronen on 10/16/10.
//  Copyright 2010 __MyCompanyName__. All rights reserved.
//
#ifndef Eden_Hud_h
#define Eden_Hud_h


#include "Input.h"
#include "Util.h"
#include "glu.h"
#include "Terrain.h"
#include "Graphics.h"
#include "World.h"
#include "Joystick.h"
#include "statusbar.h"
#include "Globals.h"
#include <vector>
#include <string>
#define MODE_CAMERA 0
#define MODE_PICK_BLOCK 1
#define MODE_BUILD 2
#define MODE_MINE 3
#define MODE_BURN 4
#define MODE_PAINT 5
#define MODE_PICK_COLOR 6
#define MODE_SELECT 7   // the building tools' (BuildTools.h)
#define MODE_NONE -1


#define NUM_DISPLAY_BLOCKS 35
#define NUM_COLORS (6*9)

// D.2p: the block picker's second page (the 2026 game's layout, in id order): 112..127, then the
// SIGN and CMD tools. The tools are SENTINELS, not block ids: they can never be a block8 or index
// a [BLOCK_IDS] table, so every table read on a picker cell goes through hud_picker_is_tool().
#define NUM_PICKER_PAGES 2
#define NUM_PICKER_PAGE2_CELLS 20
#define HUD_TOOL_SIGN 1000
#define HUD_TOOL_CMD 1001
static inline bool hud_picker_is_tool(int type){ return type>=HUD_TOOL_SIGN; }
// K.2-5 (D13): a Mods-page cell / the pending selection of a mod block is HUD_MOD_BASE + an index into
// ContentPack::modReport().blocks. Like a tool it is never a table index (hud_picker_is_tool is true
// for it); unlike a tool it becomes a real palette id at the first placement (Hud::resolveModBlock),
// and the selection is kept by NAME (Hud::modSelection) so another world never places a different block.
#define HUD_MOD_BASE 2000
static inline bool hud_picker_is_mod(int type){ return type>=HUD_MOD_BASE; }

struct HbLayout;
class Hud {
public:
	int fps;
	int fpsc;
	int mode;
    bool hideui;
    bool take_screenshot;
    bool underLiquid;
    bool inmenu;
    bool heartbeat;
    bool m_jump;
    bool m_crouch;  // web port touch crouch button (Player::preupdate OR's this with keyboard CROUCH_HELD)
    bool m_flyup,m_flydown;  // FM.3: while flying, the jump/crouch slots are fly up/down (frame-derived; Player ORs with FLY_UP/DOWN)
    int justLoaded;
	int blocktype;
    int block_paintcolor;
    int holding_creature;
    int creature_color;
    int goldencubes;
    // MB.4: the Build size, as the grid divisor: 1 = whole blocks, 2 = 1/2, 4 = 1/4. Not saved: a new world starts at 1.
    // smallDiv() is the divisor the pick, the preview and the edit use right now (1 when small blocks do not apply).
    int buildDiv;
    int smallDiv();
    void buildButtonTap();  // a tap on the Build button: the picker, or back to building
    void fireButtonTap();   // a tap on the Fire button: burning, or an empty hand
    static const char* buildDivName(int div);   // "Whole blocks", "Half blocks", "Quarter blocks"
    void cycleBuildDiv();   // the size button and the buildSize key: 1 -> 1/2 -> 1/4 -> 1; refuses with a status line
    void setBuildDiv(int div);   // that size, with its status line; refuses as cycleBuildDiv does
	float flash;
    float fade_out;
    
    Vector flashcolor;
   
	 int blocktype_pressed;
    Button rmine,rburn,rbuild,rjumphit,rjumprender,rpaint;
    Button rcrouchhit,rcrouchrender;
    Button rflyhit,rflyrender;   // FM.3: the fly-mode cycle button, left of the crouch slot (only when Allow fly is on)
    
    Button rcam,rexit,rsave,rhome,rmenu;
    Button rcons;   // singleplayer developer-console button (same spot as rchat)
    Button rservermenu;   // MPR.10a: right of it, while the server offers a menu
    Button rchat;   // MP.7: the touch chat button, right of the pause gear (a session only)
    Button rtools;  // the building tools: under the gear, while BuildTools::available()
    Button rsize;   // the small-block size: under rtools, or in its place while there are no building tools
    bool sizeButtonShown();
    void placeSizeButton();
    Button ruse;    // the round Use button on what a touch player could use; zero-size while there is nothing
    
	int leftymode;
	Joystick* joystick;
	statusbar* sb;
    CGRect rpaintframe;
    CGRect rmenuframe;
    // Stage 5.5: the in-game menu is a GL-kit panel. Two actions stock never had (Resume, and
    // Settings on targets where the GL settings screen is live); the kit state lives behind a
    // pointer so this header stays includable without GLWidgets.h.
    Button rresume,rsettings;
    Button rmods;   // K.7-3b: the Mods page (only when a loaded pack has settings or a menu)
    Button rmap;     // the map (MapScreen), while it is available()
    Button rdebug;   // the Debug menu (Classes/DebugMenu.h): only with Settings > Experiments > Debug menu on
    struct HudPauseKit* pauseKit;
    
    float var1,var2,var3;
	CGRect blockBounds[NUM_DISPLAY_BLOCKS];
    // D.2p: which picker page is showing, and its ◀ ▶ strip under the grid (layoutForScreen()).
    // blockBounds[] is the same grid on both pages; page 2 fills its first 19 cells.
    int pickerPage;
    CGRect pickerPrev,pickerNext;
    CGRect colorBounds[NUM_COLORS];
    color8 paintColor;
    Vector liquidColor;
	float ttime;
	int use_joystick;
    
    Hud();
    // Recomputes every screen-space rect from the CURRENT SCREEN_WIDTH/SCREEN_HEIGHT/IS_WIDESCREEN.
    // Split out of the constructor (which used to inline all of it) so the point space can change
    // after the Hud exists — the web port derives it from the real window aspect and a UI-scale
    // setting, and re-runs this on resize. Idempotent: every margin it consumes is reset at the
    // top, so calling it twice gives the same answer as calling it once.
    void layoutForScreen();
    bool handlePickBlock(int x,int y);
    // D.2p: step the block picker's page by `delta` (wraps). FALSE (and nothing happens) unless
    // the block picker is open — the ◀ ▶ taps, [ ] and the wheel all come through here.
    bool closePicker();      // PAD.1: false = no picker was open. Back to the tool it was opened with
    int pickerBack;          // that tool: the mode closing a picker without a pick returns to
    void openPicker(bool colours,int back);   // `back`: see pickerBack
    void openToolMenu();     // the colours with paint in hand, else the blocks; closing gives the hand back as it was
    bool switchPicker();     // from the block to the colour picker or back; false = no picker is open
    // PAD.6: the pickers under a controller's highlight (GLW::Focus). Left / Right off a row's end turns the block
    // picker's page; X puts the highlighted cell in the slot being chosen for, else the selected one.
    bool pickerSideways(int key,const void* obj);
    bool pickerAssignFocused();
    bool pickerPageStep(int delta);
    // K.2-5: pages = 2 stock + one per 35 picker-visible mod blocks (none in a session / without packs).
    static int pickerPageCount();
    // K.2-5: the selected mod block's full name ("" = none); survives world changes.
    static const std::string& modSelection();
    // K.2-5: the full name behind a HUD_MOD_BASE+index cell ("" if out of range).
    static std::string modCellName(int type);
    // K.2-5: turn a pending mod selection into a real palette id before a build. TRUE when blocktype is
    // now a placeable type; FALSE when nothing may be placed this tap (confirm dialog up, refusal toasted).
    bool resolveModBlock();
    int modBlockId(const std::string& name);   // its id here, taking one if it has none; -1 = a dialog is asking, or said why not
    bool confirmSmallBlocks();   // MB.8: false = the first-small-block dialog is up (or was just answered Cancel)
    // UX.8-3 (docs/ui.md "Hotbar"): the one way a hotbar slot reaches the hand. BLOCK sets blocktype +
    // block_paintcolor and MODE_BUILD, COLOUR sets paintColor and MODE_PAINT, and an open picker closes.
    // keepMode (world entry) leaves `mode` alone and shows no toast. false = refused, hand unchanged.
    bool applyHand(const struct HotbarSlot& s,bool keepMode=false);
    bool handAvailable(const struct HotbarSlot& s);   // could applyHand hold it in this world
    struct HotbarSlot handSlot();                     // the hand as a slot (EMPTY when it is not an item)
    struct HotbarSlot blockSlot();                    // the block building places, whatever the tool in hand
    void noteHand();                                  // the hand changed outside the bar: Hotbar::noteHand(handSlot())
    // UX.8-5 (docs/ui.md "Hotbar"): number key / tap on slot i. A picker open: retarget it to slot i. The
    // selected (while in use) or an empty slot: open the picker for it (colour slot: the colour picker).
    // Else select. true = something happened.
    bool hotbarActivate(int i);
    void hotbarTarget(int i);                         // the next picker commit lands in slot i (+ a status line)
    bool hotbarAssignAt(int slot,int x,int y);        // 1-9 over a picker cell: that cell -> slot; false = no cell
    int hotbarCellAt(float x,float y);                // the slot under a point (point space, y up), -1 none
    Button hotbarButton(int idx);                     // hit rect: 0-8 slot cells, 9/10 chevrons; zero-size when absent
    static void drawSlotIcon(const struct HotbarSlot& s,CGRect in);   // a slot's picture filling `in` (point space)
    void placeUseButton();                            // UseAction::update, once a frame
    // MX.3a: what eden.hud's panels drew last frame (--lua-selftest, --fit-selftest); panels 0 = none.
    struct ModHudDrawn { int panels=0, rows=0; long draws=0; CGRect rect[2]; };
    ModHudDrawn modHud;
    const std::string& useHint() const { return m_useHint; }   // "E Use"; empty while none is drawn
    CGRect playRect();                                // the safe rect less the hotbar and its hints
    // D.2p: the type in picker cell `i` of `page` (-1 = no cell there).
    static int pickerCell(int page,int i);
    // K.2-3: the stock pack's two pages (ContentPack::commitStock).
    static void setPickerPages(const std::vector<int>& page0,const std::vector<int>& page1);
    static int pickerCellCount(int page);
    // D.2p: a tool cell is selectable only once its row lands (SIGN: D.3c, CMD: D.4b).
    static bool pickerToolEnabled(int type);
    bool handlePickColor(int x,int y);
    bool handlePickMenu(int x,int y);
    void worldLoaded();
    bool update(float etime);
    // Hud::update's parts, one per touch owner (Input.h TouchOwner); update() orders them.
    void updateTimers(float& etime);
    void touchUseButton(itouch* touches,int i);                 // TOUCH_HUD_USE
    void touchTools(itouch* touches,int i);                     // TOUCH_HUD_TOOLS
    void touchHotbar(itouch* touches,int i,float etime);        // TOUCH_HOTBAR
    void touchMenuRelease(itouch* touches,int i);               // TOUCH_HUD2, on release
    int touchClaim(itouch* touches,int i,Input* input);         // a fresh touch: 0 carry on, 1 continue, 2 break
    void touchPickDrag(itouch* touches);                        // TOUCH_HUD, moved
    void touchJumpCrouch(itouch* touches);                      // jump / crouch / fly slots
    void touchPickRelease(itouch* touches);                     // TOUCH_HUD, on release
    void render();
    void asetHome();
    void awarpHome();
    
    static void genColorTable();
    
    bool pauseArtRect(int j,CGRect* out) const;   // where button j is drawn (--fit-selftest); false = not offered
    const std::string& padHints() const { return m_padHints; }   // "prev next Mine Build Pick ", "prev next Cancel "

private:
    void renderColorPickScreen();
    void renderBlockAndBorder(CGRect recto);
    void renderMenuScreen();
    void layoutPauseMenu();       // Stage 5.5: the six action rects + the panel, from SCREEN_*
    void renderBlockScreen();
    void renderPadHints();                   // PAD.8
    void renderModHud();                     // MX.3a: eden.hud's panels
    bool useHintShown();                     // the hint under the crosshair
    void renderUse();                        // that hint, or the touch button
    std::string m_useHint;
    std::string m_padHints;                  // what it drew this frame, for padHints()
    bool hotbarLayout(struct HbLayout* L);   // UX.8-5: shared by the draw and the hit test
    void renderHotbar();          // UX.8-4: the strip (docs/ui.md "Hotbar"); the toast lift is set here every frame

    bool pickSecondBlock;
};





// PAD.12: the controller's controls card, a dialog drawing the live bindings (docs/ui.md "Controls card").
void eden_pad_card_show();

#endif
