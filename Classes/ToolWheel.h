// ToolWheel.h - the controller's tool wheel: paint, build and no tool in its top half and, with Small blocks on, the
// three block sizes in the bottom half. A picture over play that takes nothing: the pad's tick (Input_native.cpp) opens
// it, aims it with the right stick, takes and closes. Rules: docs/ui.md "Tool wheel".
#ifndef Eden_ToolWheel_h
#define Eden_ToolWheel_h

#include <string>

namespace ToolWheel {

enum Item { PAINT, BUILD, NO_TOOL, QUARTER, HALF, WHOLE, ITEMS };   // clockwise, a sixth of a turn each; BUILD is the top

bool canOpen();                 // in play with the HUD drawn
void open();
void close();                   // changes nothing
bool isOpen();
void aim(float x, float y);     // the stick, y down as SDL has it; 0,0 = nothing aimed at
int  aimed();                   // an Item, or -1
void choose();                  // take what is aimed at, if anything, and close

bool shown(int item);           // the sizes are not there with Small blocks off or in a multiplayer world
bool current(int item);         // the tool in hand, the size in use
std::string name(int item);     // what the middle says
void render();                  // from Hud::render

}

#endif
