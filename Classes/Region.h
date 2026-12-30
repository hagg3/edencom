// Region: boxes of the world as data. Read one, turn or flip it, write it back anywhere in the loaded area. No UI; the
// only bulk writer of voxels (one block at a time goes through Terrain::setCellState). A tool writes through RegionUndo::edit,
// so that it can be undone. Main thread, and a write runs before the frame's mesh pass, where CmdScript::update does. docs/world-and-terrain.md "Boxes of blocks".
//
// Coordinates are the terrain's (x, z, y), y up. Single-player only.
#ifndef Eden_Region_h
#define Eden_Region_h

#include <stdint.h>
#include <string>
#include <vector>
#include "SmallHost.h"
#include "WorldTrailer.h"

namespace Region {

struct Box { int x = 0, z = 0, y = 0, nx = 0, nz = 0, ny = 0; };

// A mod block's byte is only this world's number for it, so a clip that leaves the world carries the name, and a stock
// block to use where that name has no definition.
struct LocalName { uint8_t id, standType, standPaint; std::string name; };

// A sign or command block a clip carries, and the cell it is on. The record's own position is always 0.
template <class Rec> struct Hung { int at; Rec rec; };

struct Clip {
    int nx = 0, nz = 0, ny = 0;
    std::vector<uint8_t> types, paints;   // index at(): y fastest, as in a chunk
    // The cells of each TYPE_CUSTOM voxel, sorted by `at` (SmallHost::idx is not used here).
    struct Host { int at; SmallHost h; };
    std::vector<Host> hosts;
    std::vector<LocalName> names;         // one per mod block in the clip; empty in an exact clip
    // Its shape, one byte a column (x * nz + z): 0 = not part of it, and air here. Empty = all of the box.
    std::vector<uint8_t> columns;
    std::vector<Hung<TrailerSign>> signs;   // sorted by `at`; none in an exact clip
    std::vector<Hung<TrailerCmd>> cmds;
    int at(int x, int z, int y) const { return (x * nz + z) * ny + y; }
    bool has(int x, int z) const { return columns.empty() || columns[(size_t)x * nz + z]; }
    size_t cells() const { return types.size(); }
    const SmallHost* hostAt(int at) const;
    void size(int nx, int nz, int ny);    // all air
};

enum {
    // Read: the bytes as they are (undo), not a copy to place elsewhere: half doors, paint on air and world-local ids
    // stay, and signs and command blocks are not read. Write: the clip was read that way from this world, and what hangs on
    // a block that stays one is left alone. No cap on the size: a box that passed fits() may have grown by the other half
    // of a door.
    EXACT = 1,
    SKIP_AIR = 2,   // write: air in the clip leaves the world's block
};

// A record that went with its block, and its place in the trailer before the write.
template <class Rec> struct Gone { int at; Rec rec; };

// What a write did beyond the cells asked for.
struct Result {
    Box changed;                       // the cells that differ now (nx 0: none). One row taller than the box when a
                                       // door or portal lost its other half above or below it
    int cells = 0;
    int standIns = 0;                  // mod blocks written as their stock stand-in
    std::vector<Gone<TrailerSign>> signs;   // removed with the block they hung on, or for the clip's own
    std::vector<Gone<TrailerCmd>> cmds;
    std::vector<TrailerSign> newSigns;      // the clip's, now in the world
    std::vector<TrailerCmd> newCmds;
    int leftSigns = 0, leftCmds = 0;        // the clip's that this world can't take: no room, or its signs can't be read
    bool any() const { return cells || !signs.empty() || !cmds.empty() || !newSigns.empty() || !newCmds.empty(); }
};

int maxCells();   // 262,144 (64^3) on Air 2-class devices, 2,097,152 (128^3) elsewhere

// Would read() and write() take this box? The whole of the check but the small blocks'.
bool fits(const Box& b, std::string* why);
bool loaded(const Box& b);   // are all its columns in the window?

// Both refuse, with *why and nothing changed: a multiplayer session, a box that is empty, too big, above or below the
// world, or not wholly loaded. A write also refuses when a chunk would hold more than 256 small-block hosts or the world
// file cannot take small blocks.
// `shape` becomes Clip::columns: nx * nz bytes, or empty (as NULL) for all of the box. What is outside it is not read or counted.
bool read(const Box& b, Clip* out, int flags, std::string* why, const std::vector<uint8_t>* shape = NULL);
// The clip at (x, z, y), whole, in this call. Only the lamps' light and the meshes follow over the next frames. Columns outside
// the clip's shape are the world's, whatever `flags` and `mask` say. A cell written (not EXACT) gets the clip's signs and command
// block in place of its own; one that is there already stays.
// `mask` (NULL = all): one byte per cell, 0 = leave the world's. Bedrock is never written or overwritten. No half door or
// portal is left behind, in the box or beside it. Liquids stay as written (nothing starts to flow), fires in the box go
// out, doors in it are shut.
bool write(int x, int z, int y, const Clip& k, int flags, const uint8_t* mask, Result* res, std::string* why);

// A quarter turn: (x, z) -> (z, nx-1-x), the direction VuencEdit's rotate uses. Ramps, corner pieces, doors, portals and
// small-block cells turn with it.
void turn(Clip& k);
void flip(Clip& k, bool alongX);   // x -> nx-1-x, or z -> nz-1-z

// The shape of a closed outline through the middles of these columns: those inside by the even-odd rule, and every one the outline
// crosses. Sets x, z, nx and nz of *b; *columns comes out empty when that is the whole box. False: no points, or more columns
// than maxCells() (nothing is allocated).
struct Column { int x, z; };
bool footprint(const std::vector<Column>& points, Box* b, std::vector<uint8_t>* columns);

// The tools' changes to a clip read with EXACT. `mask` comes out 1 where the cell differs, for write().
// Replace: the blocks of `type` painted `paint` become `with` painted `withPaint`. A ramp or corner piece matches all four
// ways it can face and keeps its own when `with` is one too; a door or portal matches either half. Small cells count.
void replace(Clip& k, int type, int paint, int with, int withPaint, std::vector<uint8_t>* mask);
void repaint(Clip& k, int paint, std::vector<uint8_t>* mask);   // everything but air; 0 = unpainted
// Fill: the cells of a style become `type` painted `paint`. SOLID every cell, HOLLOW the outer layer on all six sides, WALLS the
// outer columns, GROUND the highest cell of each column that is neither air nor a flower. A column is outer when one beside it
// is outside the box or its shape (Clip::columns). `onlyEmpty` keeps to air, and does nothing to GROUND.
enum FillStyle { SOLID, HOLLOW, WALLS, GROUND, FILL_STYLES };
void fill(Clip& k, FillStyle style, bool onlyEmpty, int type, int paint, std::vector<uint8_t>* mask);
// Stack: `n` copies of k, its shape too, in a row along `axis` (0 x, 1 y, 2 z), `gap` cells apart; `mask` is 0 in the gaps.
void repeat(const Clip& k, int axis, int n, int gap, Clip* out, std::vector<uint8_t>* mask);

// What read() does to a copy, for a clip from a file: half doors and portals and an 80 without cells become air, air is
// unpainted and nothing hangs on it.
void tidy(Clip& k);

bool sameHost(const SmallHost* a, const SmallHost* b);   // false when either is NULL

// How many signs and command blocks the world has in a box.
void hungIn(const Box& b, int* signs, int* cmds);

int turnType(int type);
int flipType(int type, bool alongX);

extern bool testWholeBox;   // --region-mutate=wholebox: write() ignores the clip's shape

}  // namespace Region

#endif
