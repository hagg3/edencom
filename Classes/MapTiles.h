// MapTiles: the pictures the map (MapScreen) is made of. A tile is 256 x 256 pixels; at level L a pixel is 2^L blocks. The surface
// comes from the loaded area as it is now, else from the world's saved columns, else from its generator's cells
// (Horizon.h). All of it is built on the main thread while the map is open, a little a frame, and freed on close.
// Saved surfaces are kept in the world folder's map.cache, which is safe to delete. docs/ui.md "The map".
#ifndef Eden_MapTiles_h
#define Eden_MapTiles_h

#include "Horizon.h"
#include <string>

namespace MapTiles {

enum { PIXELS = 256, MAX_LEVEL = 4 };

struct Rect { double x0, z0, x1, z1; };   // blocks

void open();
void close();
bool isOpen();

// Builds what is missing of `view` at `level`, nearest its middle first, for about `ms`. True once nothing is.
bool update(int level, const Rect& view, double ms);

struct Tile { R::Tex tex; int level; Rect at; };
// What there is to show of `view`, to be drawn in this order: other levels' tiles stand in for what is missing at `level`.
void visible(int level, const Rect& view, std::vector<Tile>* out);

// The highest block at (x, z); top 0 = there is no land.
horizon::Cell surfaceAt(int x, int z);

struct Stats {
    int built = 0, fromCache = 0;   // surfaces of 256 x 256 blocks read from the world's columns, and from map.cache
    int columns = 0;                // saved columns read
    int loaded = 0;                 // loaded columns read
    int held = 0;                   // tiles
};
const Stats& stats();
std::string cachePath();            // the open world's map.cache; "" = it has no folder
extern double (*g_clock)();         // ms (the self-test's own)
// Harness: with g_keep on, tiles keep their pixels: the one block (x, z) is in at `level`. False = not drawn yet.
extern bool g_keep;
bool pixelAt(int level, int x, int z, uint8_t rgb[3]);

}  // namespace MapTiles

#endif
