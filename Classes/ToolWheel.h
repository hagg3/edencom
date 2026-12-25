// ToolWheel.h - the controller's tool wheel: paint, build and no tool in its top half; in the bottom half the three block
// sizes with Small blocks on, and the building tools with theirs. A picture over play that takes nothing: the pad's tick (Input_native.cpp) opens
// it, aims it with the right stick, takes and closes. Rules: docs/ui.md "Tool wheel".
#ifndef Eden_ToolWheel_h
#define Eden_ToolWheel_h

#include <string>

namespace ToolWheel {

enum Item { PAINT, BUILD, NO_TOOL, QUARTER, HALF, WHOLE, TOOLS, ITEMS };   // clockwise; BUILD is the top

bool canOpen();                 // in play with the HUD drawn
void open();
void close();                   // changes nothing
bool isOpen();
void aim(float x, float y);     // the stick, y down as SDL has it; 0,0 = nothing aimed at
int  aimed();                   // an Item, or -1
void choose();                  // take what is aimed at, if anything, and close

float angleOf(int item);        // clockwise from the top; the bottom half shares its room among what is shown
bool shown(int item);           // the sizes and TOOLS are not there with their switch off or in a multiplayer world
bool current(int item);         // the tool in hand, the size in use
std::string name(int item);     // what the middle says
void render();                  // from Hud::render

}

#endif
