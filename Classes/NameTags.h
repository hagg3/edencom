// NameTags.h - a name on a dark pill over a point in the world, drawn by the HUD: the multiplayer players
// (MpWorld::renderPeerTags) and a mod's creature labels (h:label). Tags show through terrain.
#ifndef Eden_NameTags_h
#define Eden_NameTags_h

#include "GLWidgets.h"
#include "Vector.h"

namespace NameTags {

enum { LABELS_SHOWN = 32 };   // creature labels, nearest first

const float RANGE = 64.0f;    // blocks ahead a tag shows (creature labels; players past it, by setting)

// `at` on screen in GLW's coordinates (point space, y up); false: behind, over `range` blocks ahead or off screen.
bool point(Vector at, float* sx, float* sy, float* depth, float range = RANGE);
float kitScale();             // GLW's point -> the ortho begin() binds
void begin();                 // the 2D bracket draw() needs
void draw(const GLW::Label& name, float sx, float sy, float depth);
void end();
void renderCreatures();       // Hud::render, when nothing is over play

}

#endif
