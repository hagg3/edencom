// MapScreen: the map of the world, over a frozen world like Settings in play. North (-z) is up. Drag or pinch it, tap a spot,
// teleport there. Part of Settings > Experiments > Building tools; single-player only. The pictures are MapTiles'.
// Main thread. docs/ui.md "The map".
#ifndef Eden_MapScreen_h
#define Eden_MapScreen_h

#include "Texture2D.h"

namespace MapScreen {

bool available();          // the setting is on, and this is not a multiplayer session: the pause menu's button
bool isOpen();
void open();               // nothing unless the world is being played
void close();
void toggle();             // the key: not over another screen
void back();               // Escape: lets go of the spot, else closes
void update(float etime);  // World::update; nothing else of the world runs that frame
void render();

// A controller, once a frame: the way the stick is pushed (y up), and in or out, each -1 to 1.
void steer(float x, float y, float zoom, float seconds);
void toPlayer();
void places();             // the list of saved places, over the map
void go(size_t place);     // closes the map and goes there

// Harness.
struct View { double x, z; float scale; int level; bool ready; };   // the block in the middle, points a block; ready = all of it is drawn
View view();
void lookAt(double x, double z, float scale);
bool spot(int* x, int* z);                    // the one tapped (its block, may be NULL)
CGPoint pinOf(size_t place);                  // the middle of its pin
CGPoint pointOf(double x, double z);          // where a block is on the screen
CGRect controlRect(const char* which);        // "back", "places", "me", "out", "in", "map", "go", "save"

}  // namespace MapScreen

#endif
