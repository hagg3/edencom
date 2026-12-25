//
//  Horizon.h
//  RD.7: low-detail land past the resident voxel window, as 4x4-block cells in a grid round the player.
//  The data (docs/world-and-terrain.md "The horizon grid") is Horizon.cpp's, the meshes and the draw
//  (docs/rendering.md "The horizon") HorizonDraw.cpp's. Settings > Experiments > Horizon turns it on (--horizon= overrides).
//  Main thread only.
//
#ifndef Eden_Horizon_h
#define Eden_Horizon_h

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "Renderer.h"
#include "TerrainGenerator.h"   // ClassicGen

namespace horizon {

constexpr int kCellBlocks = 4;            // a cell is 4x4 blocks
constexpr int kColumnCells = 4;           // a chunk column is 4x4 cells
constexpr int kMapCells = 2880 / 4;       // the default map's side in cells
constexpr int kMapOrigin = (4096 - 90) * 16 / kCellBlocks;   // its first cell, world coords / 4, both axes
constexpr int kReachNear = 512, kReachFar = 1024;            // blocks from the eye
constexpr int kPatchBlocks = 128;         // the grid is one patch wider than twice the reach
constexpr int kPatchColumns = kPatchBlocks / 16;
constexpr int kMoveBlocks = 16;           // the grid follows once the eye is this far from its middle, along x or z
constexpr int kStepHysteresis = 32;       // blocks past a step's edge before a patch coarsens
constexpr int kUploadsPerFrame = 2;       // patch meshes a frame at most

struct Cell {
    uint8_t top;     // y of the highest surface block + 1 (255 at most); 0 = no land
    uint8_t type;    // the stored byte: 128-255 are the world's block palette
    uint8_t paint;
    bool operator==(const Cell& o) const { return top == o.top && type == o.type && paint == o.paint; }
};
// One chunk column's cells, z * kColumnCells + x.
struct ColumnCells {
    Cell c[kColumnCells * kColumnCells];
    bool operator==(const ColumnCells& o) const;
};

// The cell rule, the same as emod.py's `horizon_cells`: a block column's surface is its highest block that is not
// air, a cloud or a small-block host. A cell's top is the second highest of its 16 surfaces, so a lone post does not
// raise it; its colour is the most common (type, paint) among the surfaces at that height or one lower, the first
// in z-then-x order on a tie. `column` is a saved column: `bands` x 4096 type bytes then 4096 paint bytes.
ColumnCells summarise(const uint8_t* column, int bands);

// One block column's surface by the same rule (top 0 = none); lx, lz: 0..15.
Cell surfaceOf(const uint8_t* column, int bands, int lx, int lz);

// The default map's cells, from `eden-4.png` (baked by `emod.py bake-horizon`: R top, G type, B paint).
class DefaultMap {
public:
    // False with *err set, and nothing held, when the file is missing, undecodable or not a sane bake.
    bool load(const std::string& path, std::string* err);
    // cx, cz: 0 .. kMapCells-1, i.e. world cell - kMapOrigin. Only after a successful load().
    const Cell& at(int cx, int cz) const { return cells_[(size_t)cz * kMapCells + cx]; }
    bool loaded() const { return !cells_.empty(); }
    size_t bytes() const { return cells_.capacity() * sizeof(Cell); }

private:
    std::vector<Cell> cells_;
};

// What a world's unsaved columns look like: TerrainGenerator::generateColumn's branches, as cells.
struct Generator {
    enum Kind { EMPTY, FLAT, CLASSIC, MAP } kind = EMPTY;
    ClassicGen classic{};             // CLASSIC
    int height = 0;                   // CLASSIC: the world's height
    const DefaultMap* map = nullptr;  // MAP
    Cell at(int x, int z) const;                // a world cell: block coords / kCellBlocks
    ColumnCells column(int cx, int cz) const;   // chunk-column coords
    // The open world's. The default map's cells are loaded into `m`, which must outlive this; without them the land is empty.
    void open(DefaultMap* m);
};

// Toroidal by chunk column: a column keeps its slot while the grid is centred near it.
class Grid {
public:
    enum State : uint8_t { UNKNOWN, OWED, FILLED };   // OWED: the world has saved it, and it is still to be read
    void allocate(int reachBlocks);
    void release();
    bool allocated() const { return side_ != 0; }
    int side() const { return side_; }                 // in chunk columns
    // Put chunk column (cx, cz) in the middle: columns that stay in range keep their cells, the rest are UNKNOWN.
    void centre(int cx, int cz);
    bool inRange(int cx, int cz) const {
        return cx >= x0_ && cx < x0_ + side_ && cz >= z0_ && cz < z0_ + side_;
    }
    State state(int cx, int cz) const { return inRange(cx, cz) ? state_[slot(cx, cz)] : UNKNOWN; }
    void owe(int cx, int cz) { state_[slot(cx, cz)] = OWED; }   // in range only
    void put(int cx, int cz, const ColumnCells& cells);         // ignored out of range
    const ColumnCells& column(int cx, int cz) const { return cells_[slot(cx, cz)]; }   // FILLED only
    size_t bytes() const { return cells_.capacity() * sizeof(ColumnCells) + state_.capacity(); }

private:
    size_t slot(int cx, int cz) const { return (size_t)wrap(cz) * side_ + wrap(cx); }
    int wrap(int c) const { const int m = c % side_; return m < 0 ? m + side_ : m; }
    int side_ = 0, x0_ = 0, z0_ = 0;
    std::vector<ColumnCells> cells_;
    std::vector<State> state_;
};

// ---- the meshes (HorizonDraw.cpp) -------------------------------------------------------------
enum Face { FACE_ZN, FACE_ZP, FACE_XN, FACE_XP, FACE_DOWN, FACE_UP };   // blockTypeFaces' and cubeColors' order
struct Vert { int16_t x, y, z, pad; uint8_t c[4]; };                     // blocks from the patch's corner

// The one colour a block face shows from afar: the mesher's vertex colour times its tile's average.
class Palette {
public:
    void build(int atlas);   // 0 or 1: reads that atlas, or the open world's when a mod pack placed tiles in it
    void colour(int type, int paint, Face face, uint8_t out[3]) const;

private:
    float avg_[2][ATLAS_TILES][3] = {};
};

// The cell of `step` x `step` blocks (4, 8, 16) holding block (bx, bz), as a patch drawn at that step shows it.
bool cellAt(const Grid& g, int step, int bx, int bz, Cell* out);
int stepAt(int reachBlocks, double distBlocks);
// A patch drawn at step `old` that is now this far: it coarsens kStepHysteresis past the edge and refines at it.
int stepFor(int reachBlocks, int old, double distBlocks);

struct PatchSteps {
    int own, side[4];   // side: the patches at -x, +x, -z, +z
    bool operator==(const PatchSteps& o) const;
};
struct Mesh {   // quads of 4 vertices, grouped by chunk column (z * kPatchColumns + x)
    std::vector<Vert> v;
    uint16_t first[kPatchColumns * kPatchColumns + 1];   // a column's first quad
};
// A flat top per cell (equal ones merged along x) and a wall down to each lower neighbour, as that neighbour is drawn.
void buildMesh(const Grid& g, const Palette& pal, int px, int pz, const PatchSteps& steps, Mesh* m);

struct Stats {   // of the last render(); vertexBytes: held now
    int patches = 0, draws = 0, holes = 0, apronQuads = 0;
    long quads = 0, vertexBytes = 0;
};

struct PatchInfo {   // --horizon-selftest's view of a patch
    int px, pz, step;          // step: what it should be drawn at; meshed: what it was last built with
    PatchSteps meshed;
    double dist;               // blocks from the grid's middle
    bool built, dirty;
    int quads;
};

// The open world's patches, round the grid's middle.
class Land {
public:
    void open(int reachBlocks, int cx, int cz);
    // One atlas a call, a PNG decode each; false once both are in. No update() before that.
    bool loadAtlas();
    void centre(int cx, int cz);                    // the grid moved: patches out of reach are freed, new ones wait
    void close();                                   // frees the buffers (not a destructor: GL may be gone by then)
    void changed(int cx, int cz);                   // a column's cells were replaced
    void recolour(bool atlases);                    // the block palette (or the atlases) changed: every patch again
    // Builds dirty patches whose columns are all in, nearest first: at least one if any is ready, at most
    // kUploadsPerFrame, and no second one past the deadline. Returns how many.
    int update(const Grid& g, double deadlineMs);
    bool built() const { return built_; }           // every patch has been built once since open()
    bool pending() const;                           // some patch is still to be rebuilt
    void render(const Grid& g);
    const Stats& stats() const { return stats_; }
    std::vector<PatchInfo> patches() const;
    size_t bytes() const;

private:
    struct Patch {
        int px = 0, pz = 0, top = 0, step = 4;
        double dist = 0;
        bool dirty = true, built = false;
        PatchSteps meshed{};
        R::Buf vb = 0;
        uint16_t first[kPatchColumns * kPatchColumns + 1] = {};
    };
    double distance(int px, int pz) const;
    const Patch* find(int px, int pz) const;
    PatchSteps stepsOf(const Patch& p) const;
    bool ready(const Grid& g, const Patch& p) const;
    void destroy(Patch& p);
    int reach_ = 0, x_ = 0, z_ = 0;
    bool built_ = false;
    Palette pal_;
    int atlases_ = 0;                    // how many of the two pal_ has read
    std::vector<Patch> patches_;         // nearest first
    Mesh mesh_;                          // scratch
    std::vector<Vert> apron_, apronTris_;   // per frame
    Stats stats_;
};

// The chunk columns the voxel passes draw while the horizon is on; it draws the rest, and any of these not meshed yet.
struct VoxelWindow {
    int x0, z0, side;
    bool contains(int cx, int cz) const { return cx >= x0 && cx < x0 + side && cz >= z0 && cz < z0 + side; }
};
VoxelWindow voxelWindow();

// The scene pass's split of the depth buffer: voxels [0, kVoxelDepth), the horizon up to kHorizonDepth, the sky behind.
constexpr float kVoxelDepth = 0.9f, kHorizonDepth = 0.997f;

// ---- the open world's horizon -----------------------------------------------------------------
enum Mode { MODE_OFF, MODE_NEAR, MODE_FAR };
extern Mode g_mode;          // read every frame; the Video row, --horizon= and the selftests set it
extern double g_budget_ms;   // main-thread ms a frame; < 0 = by device class (2 desktop, 1 mobile)
extern double (*g_clock)();  // the budget's clock in ms (--horizon-selftest swaps it)

// World::update, after the frame's streaming, saving and meshing. Opens the grid round the player when the mode is
// on (never in a multiplayer session: the client has no copy of the server's land), follows the player, and within
// the budget meshes the patches whose columns are in and then fills the grid: generator columns first, then the
// columns the world has saved, each nearest first. At least one unit of work a frame (a column, or a run of them
// that needs nothing). The first three frames after opening only decode a PNG each: the default map, then the two
// atlases. Off holds no memory.
void update();
void close();                // the world is being left
bool active();               // a grid is held
bool complete();             // every column in range is FILLED
bool settled();              // complete(), and no patch is waiting to be rebuilt
// Every patch has been built since the horizon opened: the scene is drawn with it (its fog, its depth split). Until
// then, and whenever it is off, a frame is exactly the one without it. Changes only in update() and close(); the
// grid moving does not reset it (patches not yet built again draw nothing).
bool drawn();
int reach();                 // blocks, while active
void render();               // Terrain::render, after the opaque voxels, under the blocks' x0.25; leaves its depth range set
const Stats& stats();
// FileManager::saveEmodWorld, once the batch is durable: a committed column's cells replace the old ones.
void columnSaved(int cx, int cz, const ColumnCells& cells);
const Grid& grid();
size_t bytes();              // everything the horizon holds
// --horizon-selftest: the grid's middle in chunk columns, the patches, and what the last update() did.
struct Frame { int columns = 0, patches = 0; };
std::pair<int, int> middle();
std::vector<PatchInfo> patches();
Frame lastFrame();

}  // namespace horizon

#endif
