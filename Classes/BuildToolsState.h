// BuildToolsState: what BuildTools.cpp (the tools) shares with BuildButtons.cpp (the buttons) and BuildBox.cpp (the box in the
// world). Those two read it and do not write it. Only the three include this, and --region-selftest.
#ifndef Eden_BuildToolsState_h
#define Eden_BuildToolsState_h

#include "BuildTools.h"

class Hud;

namespace BuildTools {

enum Step { BOX, PASTING, STACKING, REPLACING, FILLING, OUTLINING };   // PASTING: the copy at `paste`. STACKING: the box in a row beside itself
struct Bar { const int* tool; int n; };            // a toolbar: its actions, left to right

struct Point { int x, z, y; };
const int MAX_POINTS = 32;

struct State {
    int step = BOX;
    int corners = 0;
    Region::Box box, paste;
    std::vector<uint8_t> columns;       // the box's shape, as Clip::columns: empty = all of it
    std::vector<Region::Column> outline;   // the points it was made from, by the box's corner: its straight lines
    std::vector<Point> points, undone;  // OUTLINING: tapped so far, and what Undo took back
    bool whole = false;
    int side = 0;
    bool locked = false;                // the paste's place or the stack's direction no longer follows the view
    bool air = true, again = true;      // paste the air too; stay in the step after Place
    int copies = 1, gap = 0;
    Block hand;                         // the tools' own block and colour
    int axis = 0;                       // the stack's way: an axis (x, y, z), and toward its high end or not
    bool up = true;
    Block from, to;                     // Replace: This and With
    int pick = THIS;                    // the one a tap sets
    Region::FillStyle style = Region::SOLID;
    bool onlyEmpty = false;
    bool more = false;                  // the narrow toolbar's second page
    int held[2] = {0, 0};               // OUT, IN: a bit per Source
    bool fits = true;
    bool labelOk = false;               // the top of the box (OUTLINING: the first point) is in front of the camera, at:
    float labelX = 0, labelY = 0;
};
const State& state();

Hud* hud();
Bar bar();                       // the toolbar of this step
bool shown(int action);          // is it a button of this step?
bool moving();                   // Out and In shift the box instead of one side
bool ready(int action);          // pressing it would do something
bool isRampBase(int type);
void dropShape();                // BuildBox.cpp: the drawn shape is another now, or none
bool barFits(const Bar& b);      // BuildButtons.cpp: all of it, beside the gear

}  // namespace BuildTools

#endif
