// BuildTools: Select mode (MODE_SELECT), the building tools' hand. Two corners make a box of blocks; its sides are nudged; a
// tool acts on it through RegionUndo. Copy and Cut go on to the paste step: a preview follows the view, is locked, placed. Stack
// Replace and Fill are steps of their own too, and so is Polygon, which taps out a shape instead of two corners; Repaint acts at once. Fill, Replace and Repaint write a block and colour of the tools' own, taken from the hand on entering. Behind Settings > Experiments > Building tools, single-player only.
// The tools are BuildTools.cpp, their buttons BuildButtons.cpp, the box in the world BuildBox.cpp.
// Every input ends in press(), hold(), moveFocus() or tap(). docs/player-input-camera.md "Select mode".
#ifndef Eden_BuildTools_h
#define Eden_BuildTools_h

#include "Region.h"
#include "Input.h"

namespace BuildTools {

enum Action {
    UNDO, REDO, OUT, IN,   // OUT and IN repeat while held
    MOVE,                  // OUT and IN shift the whole box, not one side
    HERE,                  // a corner in the cell the player stands in
    PLACE,                 // the paste step: lock the copy where it is, then place it
    COPY, CUT, PASTE, CLEAR,
    TURN, FLIP,            // the copy: a quarter turn; left and right swapped, as the player sees it
    AIR, AGAIN,            // switches: leave the copy's air out (lit = skipped); stay in the step after Place
    UNLOCK,                // it follows the view again
    DONE,                  // out of a step, or of the mode
    STACK, FILL, REPLACE, REPAINT,
    MORE,                  // on a narrow screen, the toolbar's other page
    GAP_LESS, GAP_MORE,    // Stack: the blocks between the copies
    PREFABS,               // the list of saved boxes (PrefabMenu)
    THIS, WITH,            // Replace: which of the two a tap on a block sets
    STYLE, EMPTY,          // Fill: the style, a press goes to the next; only the empty cells
    BLOCK,                 // the tools' block and colour, under the flag: the pickers, for them
    POLYGON,               // start tapping out a shape: then HERE adds a point, PLACE closes it, UNDO and REDO are of its points
    ACTIONS
};
enum Source { BY_TOUCH, BY_KEY, BY_PAD };
struct Block { int type = 0, paint = 0; };   // type 0: not chosen. A mod block not in this world yet is the picker's HUD_MOD_BASE cell

void setEnabled(bool on);       // the setting. Off drops the box, the copy and the undo history
bool enabled();                 // the setting is on
bool available();               // the setting is on, and this is not a multiplayer session: the button and the wheel's slot
bool active();                  // in Select mode
bool picking();                 // a picker is open for the tools' block and colour, to come back to Select mode
bool inMode();                  // either: the hand and the hotbar are left alone
void enter();                   // from play or a picker; says why not in a session. The box and the copy are still there from last time
void leave();                   // back to the tool that was in hand
void toggle();
void reset();                   // the world closes. The copy stays, for the next one

void press(int action);         // a button. What edits the world waits for update()
void hold(int action, bool down, Source by);   // OUT or IN: one step now, more while it is held
void letGo(Source by);
void pressNumber(int n);        // the toolbar's n'th button, from 0
int  numberOf(int action);      // its place there now, or -1
void moveFocus(int by);         // a controller's highlight, over the toolbar, Undo and Redo
void pressFocus();
void paste(Region::Clip&& k, const std::string& say);   // a prefab: the copy from now on, and into the paste step
// A mod script's clip: into Select mode if need be, and to the paste step as a prefab goes. False, *why and nothing changed: the
// setting is off, the player is in a step or a picker of the tools, or Select mode can't open now.
bool offer(const Region::Clip& k, const std::string& say, std::string* why);
void tap(const itouch& t);      // a corner on the block there; in the paste step, lock
void openPicker(bool colours);  // the block or colour picker for the tools' block; open already, it closes
void picked(bool colours, int cell);   // that picker's choice (the colour's index, or the block picker's cell type)
void pickFromView();            // the block looked at, with its colour (middle click)
Block block();                  // what Fill and Replace's With write, and Repaint's colour

void update(float etime);       // World::update, before the frame's mesh pass
void renderBox();               // World::renderFrame, in render-local coordinates
void render();                  // Hud::render

int  hit(float x, float y);     // the button there (point space, y up), or -1
CGRect buttonRect(int action);  // where it is drawn
int  touched();                 // the button under a finger, or -1: drawn pressed
void setTouched(int action);

int  corners();                 // set so far: 0 to 2
Region::Box box();              // one cell while there is one corner
// A box with a shape (Clip::columns; empty = none) instead of two corners; Polygon makes them. Every tool keeps to it. Out and In then move only its
// top and bottom, and a new corner ends it.
void select(const Region::Box& b, std::vector<uint8_t>&& columns);
bool readBox(Region::Clip* k, int flags, std::string* why);   // Region::read of the box in its shape: how every tool reads it
// A shape's surface for a box one block high, equal faces merged: each a rectangle from lo to hi (x, y, z; equal along one axis),
// by side (2 * axis + 1 for the high end).
struct ShapeFace { int side; int16_t lo[3], hi[3]; };
std::vector<ShapeFace> shapeFaces(const std::vector<uint8_t>& columns, int nx, int nz);
int  side();                    // the side Out and In move: 2 * axis (x, y, z) + 1 for its high end
bool wholeBox();                // MOVE is on
bool pasting();                 // in the paste step
bool locked();                  // the paste's place, or Stack's direction
bool stacking();
bool replacing();
bool filling();                 // in the Fill step
bool outlining();               // tapping out a polygon
int  points();                  // tapped so far
Region::Box pasteBox();
Region::Box stackBox();         // all the copies and the gaps between them
const Region::Clip& clipboard();   // empty until something is copied
std::string recordsText(int signs, int cmds);   // "1 sign and 2 commands", or nothing
int  focused();                 // the action under the highlight

}  // namespace BuildTools

#endif
