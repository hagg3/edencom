// BuildGhost: the preview of a clip in the building tools' paste step. Its outside only, in flat colours, equal faces merged
// into rectangles; the shapes that are not cubes are drawn as cubes. And a picture of a clip, for a list. Main thread. docs/player-input-camera.md "Paste".
#ifndef Eden_BuildGhost_h
#define Eden_BuildGhost_h

#include <stdint.h>
#include <vector>
#include "Region.h"

namespace BuildGhost {

const int MAX_QUADS = 16384;   // what 16-bit indices reach, and under 1 MB with them
struct Vert { int16_t x, y, z, pad; uint8_t c[4]; };   // quarter blocks from the clip's corner

// Four vertices a rectangle. False, with nothing in *out, past MAX_QUADS.
bool mesh(const Region::Clip& k, std::vector<Vert>* out);

// The clip seen from a corner above it, side x side RGBA with the top row first; what is not the clip is clear.
std::vector<uint8_t> picture(const Region::Clip& k, int side);

void set(const Region::Clip& k);          // builds and keeps it
void drop();                              // frees the preview
void render(float x, float y, float z);   // the clip's corner, in render-local coordinates. Leaves its depth behind
int  quads();                             // drawn; 0 = none, or the clip has too many

}  // namespace BuildGhost

#endif
