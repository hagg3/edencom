//
//  Horizon.cpp
//
#include "Horizon.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include "BlockRegistry.h"
#include "EdenWorldStore.h"   // emod::BAND, SMALL_HOST_TYPE
#include "FileManager.h"
#include "MpWorld.h"
#include "Player.h"
#include "Resources.h"
#include "TerrainGen2.h"      // DEFAULT_LEVEL_SEED
#include "World.h"
#include "eden_image.h"
#include "port/src/seam/DisplayProfile.h"
#include "port/src/shim/foundation/eden_fs.h"
#include "port/src/shim/foundation/platform_shims.h"   // eden_platform_now_ms

namespace horizon {

static const int kMaxTop = 64;   // the default map is 4 bands tall

bool ColumnCells::operator==(const ColumnCells& o) const { return std::equal(c, c + kColumnCells * kColumnCells, o.c); }

// ---- the cell rule ----------------------------------------------------------------------------
static bool isSurface(uint8_t type) {
    return type != TYPE_NONE && type != TYPE_CLOUD && type != TYPE_BTCLOUD && type != emod::SMALL_HOST_TYPE;
}

static Cell surfaceOf(const uint8_t* column, int bands, int lx, int lz) {
    const int base = CC(lx, lz, 0);
    for (int b = bands - 1; b >= 0; --b) {
        const uint8_t* types = column + (size_t)b * emod::BAND + base;
        for (int y = CHUNK_SIZE - 1; y >= 0; --y)
            if (isSurface(types[y]))
                return Cell{(uint8_t)std::min(b * CHUNK_SIZE + y + 1, 255), types[y], types[y + CHUNK_SIZE3]};
    }
    return Cell{0, 0, 0};
}

static Cell cellOf(const Cell (&s)[kCellBlocks * kCellBlocks]) {
    int first = 0, second = 0;
    for (const Cell& a : s) {
        if (a.top > first) { second = first; first = a.top; }
        else if (a.top > second) second = a.top;
    }
    Cell best{0, 0, 0};
    if (!second) return best;
    int most = 0;
    for (const Cell& a : s) {
        if (!a.top || a.top > second || a.top < second - 1) continue;
        int n = 0;
        for (const Cell& b : s)
            n += b.top && b.top <= second && b.top >= second - 1 && b.type == a.type && b.paint == a.paint;
        if (n > most) { most = n; best = Cell{(uint8_t)second, a.type, a.paint}; }
    }
    return best;
}

ColumnCells summarise(const uint8_t* column, int bands) {
    ColumnCells out;
    for (int cz = 0; cz < kColumnCells; ++cz)
        for (int cx = 0; cx < kColumnCells; ++cx) {
            Cell s[kCellBlocks * kCellBlocks];
            for (int dz = 0; dz < kCellBlocks; ++dz)
                for (int dx = 0; dx < kCellBlocks; ++dx)
                    s[dz * kCellBlocks + dx] = surfaceOf(column, bands, cx * kCellBlocks + dx, cz * kCellBlocks + dz);
            out.c[cz * kColumnCells + cx] = cellOf(s);
        }
    return out;
}

// ---- unsaved land -----------------------------------------------------------------------------
bool DefaultMap::load(const std::string& path, std::string* err) {
    cells_.clear();
    EdenImage* img = eden_image_load_file(path.c_str());
    if (!img) { *err = "missing or not an image: " + path; return false; }
    if (img->width != kMapCells || img->height != kMapCells) {
        *err = "wrong size " + std::to_string(img->width) + "x" + std::to_string(img->height);
        eden_image_free(img);
        return false;
    }
    cells_.resize((size_t)kMapCells * kMapCells);
    const unsigned char* p = img->rgba;
    for (Cell& c : cells_) {
        c = Cell{p[0], p[1], p[2]};
        // Land has a height and a type; empty cells have neither.
        if (c.top > kMaxTop || (c.top == 0) != (c.type == 0)) {
            *err = "bad cell (top " + std::to_string(c.top) + ", type " + std::to_string(c.type) + ")";
            cells_.clear();
            break;
        }
        p += 4;
    }
    eden_image_free(img);
    return !cells_.empty();
}

ColumnCells Generator::column(int cx, int cz) const {
    ColumnCells out{};
    const int x0 = cx * kColumnCells, z0 = cz * kColumnCells;   // world cells
    // The bundled map and a Classic "2880 square" world are void outside the same square.
    const int mx = x0 - kMapOrigin, mz = z0 - kMapOrigin;
    const bool inSquare = mx >= 0 && mx < kMapCells && mz >= 0 && mz < kMapCells;
    if (kind == EMPTY || (kind == MAP && !(inSquare && map->loaded())) || (kind == CLASSIC && classic.size == 1 && !inSquare))
        return out;
    for (int z = 0; z < kColumnCells; ++z)
        for (int x = 0; x < kColumnCells; ++x) {
            Cell& c = out.c[z * kColumnCells + x];
            if (kind == MAP) c = map->at(mx + x, mz + z);
            else if (kind == FLAT) c = Cell{T_HEIGHT_DEFAULT / 2 + 1, TYPE_GRASS, 0};
            else {   // the heightmap at the cell's middle; its skin is grass (trees and cave mouths are too small to show)
                const int h = classic_height(classic, (x0 + x) * kCellBlocks + kCellBlocks / 2,
                                             (z0 + z) * kCellBlocks + kCellBlocks / 2, height);
                c = Cell{(uint8_t)std::min(h, 255), TYPE_GRASS, 0};
            }
        }
    return out;
}

// ---- the grid ---------------------------------------------------------------------------------
void Grid::allocate(int reachBlocks) {
    side_ = (2 * reachBlocks + kPatchBlocks) / CHUNK_SIZE;
    x0_ = z0_ = 0;
    cells_.assign((size_t)side_ * side_, ColumnCells{});
    state_.assign((size_t)side_ * side_, UNKNOWN);
}

void Grid::release() {
    side_ = 0;
    std::vector<ColumnCells>().swap(cells_);
    std::vector<State>().swap(state_);
}

void Grid::centre(int cx, int cz) {
    const int ox = x0_, oz = z0_;
    x0_ = cx - side_ / 2;
    z0_ = cz - side_ / 2;
    for (int z = z0_; z < z0_ + side_; ++z)
        for (int x = x0_; x < x0_ + side_; ++x)
            if (x < ox || x >= ox + side_ || z < oz || z >= oz + side_) state_[slot(x, z)] = UNKNOWN;
}

void Grid::put(int cx, int cz, const ColumnCells& cells) {
    if (!inRange(cx, cz)) return;
    cells_[slot(cx, cz)] = cells;
    state_[slot(cx, cz)] = FILLED;
}

// ---- the open world's horizon -----------------------------------------------------------------
Mode g_mode = MODE_OFF;
double g_budget_ms = -1;
double (*g_clock)() = eden_platform_now_ms;

namespace {
struct Live {
    Mode mode;
    Grid grid;
    int cx, cz;                                    // the grid's middle, chunk columns
    int registry, atlases;                         // what the meshes' colours came from
    Frame frame;
    DefaultMap map;
    Generator gen;
    std::vector<std::pair<int8_t, int8_t> > order; // every column's offset from the middle, nearest first
    size_t next = 0;                               // two passes over `order`: generator columns, then saved ones
    Land land;
};
std::unique_ptr<Live> live;
const Grid noGrid;
const Stats noStats;

constexpr int kSkipsPerLook = 256;   // columns fill() passes over between looks at the clock

int atlasUploads() { return Resources::getResources->atlasUploads(1) + Resources::getResources->atlasUploads(2); }
}  // namespace

static void open(World* w) {
    live = std::make_unique<Live>();
    live->mode = g_mode;
    live->grid.allocate(reach());
    live->cx = (int)std::floor(w->player->pos.x / CHUNK_SIZE);
    live->cz = (int)std::floor(w->player->pos.z / CHUNK_SIZE);
    live->grid.centre(live->cx, live->cz);
    live->registry = BlockRegistry::resolveCount();
    live->atlases = atlasUploads();

    const TerrainGenerator* tg = w->terrain->tgen;
    Generator& g = live->gen;
    if (tg->LEVEL_SEED == DEFAULT_LEVEL_SEED) {
        g.kind = Generator::MAP;
        g.map = &live->map;
        std::string err;
        if (!live->map.load(eden_bundle_path("eden-4.png"), &err))
            std::fprintf(stderr, "horizon: no default map, unsaved land stays empty: %s\n", err.c_str());
    } else if (tg->LEVEL_SEED == 0) {
        g.kind = Generator::FLAT;
    } else if (tg->classicState != TerrainGenerator::CLASSIC_STATE_VOID) {
        g.kind = Generator::CLASSIC;
        g.height = T_HEIGHT;
        if (tg->classicState == TerrainGenerator::CLASSIC_STATE_SET) g.classic = tg->classic;
        else classic_legacy_params(&g.classic, tg->LEVEL_SEED);   // as generateColumn
    }

    const int side = live->grid.side(), half = side / 2;
    live->order.reserve((size_t)side * side);
    for (int z = -half; z < side - half; ++z)
        for (int x = -half; x < side - half; ++x) live->order.push_back(std::make_pair((int8_t)x, (int8_t)z));
    std::stable_sort(live->order.begin(), live->order.end(), [](const auto& a, const auto& b) {
        return a.first * a.first + a.second * a.second < b.first * b.first + b.second * b.second;
    });
    live->land.open(reach(), live->cx, live->cz);
}

// The eye moved off the middle column: new columns are UNKNOWN, and both passes start over from the eye out.
static void follow(const Vector& eye) {
    const double mx = (live->cx + 0.5) * CHUNK_SIZE, mz = (live->cz + 0.5) * CHUNK_SIZE;
    if (std::fabs(eye.x - mx) < kMoveBlocks && std::fabs(eye.z - mz) < kMoveBlocks) return;
    live->cx = (int)std::floor(eye.x / CHUNK_SIZE);
    live->cz = (int)std::floor(eye.z / CHUNK_SIZE);
    live->grid.centre(live->cx, live->cz);
    live->next = 0;
    live->land.centre(live->cx, live->cz);
}

// Until the deadline: at least one column that needs cells, or kSkipsPerLook that do not. Returns how many landed.
static int fill(FileManager* fm, double deadline) {
    Grid& grid = live->grid;
    const size_t n = live->order.size();
    int done = 0, skipped = 0;
    while (live->next < 2 * n) {
        const std::pair<int8_t, int8_t> o = live->order[live->next % n];
        const bool savedPass = live->next++ >= n;
        const int cx = live->cx + o.first, cz = live->cz + o.second;
        const Grid::State s = grid.state(cx, cz);
        bool landed = false;
        if (!savedPass && s == Grid::UNKNOWN) {
            if (fm->hasSavedColumn(cx, cz)) grid.owe(cx, cz);
            else {
                grid.put(cx, cz, live->gen.column(cx, cz));
                landed = true;
            }
        } else if (savedPass && s == Grid::OWED) {
            // A column that does not decode loads as air, so it has no land here either.
            grid.put(cx, cz, summarise(fm->readSavedColumn(cx, cz), CHUNKS_PER_COLUMN));
            landed = true;
        }
        if (!landed) {
            if (++skipped % kSkipsPerLook == 0 && g_clock() >= deadline) break;
            continue;
        }
        live->land.changed(cx, cz);
        ++done;
        if (g_clock() >= deadline) break;
    }
    return done;
}

void update() {
    if (g_mode == MODE_OFF || MpWorld::active()) { close(); return; }
    World* w = World::getWorld;
    if (live && live->mode != g_mode) close();
    const double budget = g_budget_ms >= 0 ? g_budget_ms : eden_device_class() == EDEN_DEVICE_DESKTOP ? 2.0 : 1.0;
    const double deadline = g_clock() + budget;
    // A PNG decode a frame: open() has the default map's, then the atlases'.
    if (!live) { open(w); return; }
    if (live->land.loadAtlas()) return;
    follow(w->player->pos);
    // A block registered since (rows 128..255), or a pack's tiles put in the atlases.
    const int registry = BlockRegistry::resolveCount(), atlases = atlasUploads();
    if (registry != live->registry || atlases != live->atlases) {
        live->land.recolour(atlases != live->atlases);
        live->registry = registry;
        live->atlases = atlases;
    }
    // Patches first, so the land by the eye lands while the grid is still filling.
    live->frame.patches = live->land.update(live->grid, deadline);
    live->frame.columns = !live->frame.patches || g_clock() < deadline ? fill(w->fm, deadline) : 0;
}

void close() {
    if (live) live->land.close();
    live.reset();
}
bool active() { return live != nullptr; }
bool complete() { return live && live->next == 2 * live->order.size(); }
bool settled() { return complete() && !live->land.pending(); }
std::pair<int, int> middle() { return live ? std::make_pair(live->cx, live->cz) : std::make_pair(0, 0); }
std::vector<PatchInfo> patches() { return live ? live->land.patches() : std::vector<PatchInfo>(); }
Frame lastFrame() { return live ? live->frame : Frame(); }

void columnSaved(int cx, int cz, const ColumnCells& cells) {
    if (!live || !live->grid.inRange(cx, cz)) return;
    const bool same = live->grid.state(cx, cz) == Grid::FILLED && live->grid.column(cx, cz) == cells;
    live->grid.put(cx, cz, cells);
    if (!same) live->land.changed(cx, cz);
}

bool drawn() { return live && live->land.built(); }
int reach() { return live && live->mode == MODE_FAR ? kReachFar : kReachNear; }
void render() { if (drawn()) live->land.render(live->grid); }
const Stats& stats() { return live ? live->land.stats() : noStats; }

const Grid& grid() { return live ? live->grid : noGrid; }

size_t bytes() {
    if (!live) return 0;
    return sizeof(Live) + live->land.bytes() + live->grid.bytes() + live->map.bytes() + live->order.capacity() * sizeof(live->order[0]);
}

}  // namespace horizon
