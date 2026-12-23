// --horizon-selftest (RD.7b; docs/world-and-terrain.md "The horizon grid"). Headless, worlds in --docs.
//
//   1. the cell rule on made-up columns (post, tower, clouds, liquid, small-block host, palette byte, y 255, ties),
//      and against the shipped asset: every column of the bundled map through `summarise` is `eden-4.png`'s cells.
//   2. the generators: flat, Classic (the heightmap, the 2880 square), void, the default map and past its edge.
//   3. the grid: columns keep their cells across a re-centre while in range, and are forgotten once out.
//   4. the engine: Off holds nothing; a default-map world fills from the map; an edit shows only once saved, and a
//      save changes exactly the saved columns' cells; reopened, the file gives the same grid the save hook left.
//   5. the same edits saved with the horizon off and on write the same `.emod`, byte for byte.
//   6. flat, Classic and unknown-generator worlds pick their generator; a multiplayer session turns the horizon off.
//   7. RD.7c: patch meshes over random land close every step between neighbours, whatever the two patches' LOD;
//      in a world the draw's hole is the meshed columns, and one fog serves play and photo mode.
//   8. RD.7d: the step hysteresis; a 2 km walk and a teleport on a clock that ticks once a unit of work (the budget
//      holds, no cell is ever wrong, every patch lands within a bounded number of frames, the land by the eye first);
//      a block palette or atlas change rebuilds every patch.
// --horizon-shot (RD.7c): a window; see main.cpp.
#include "harness.h"
#include "../../../Classes/BlockRegistry.h"
#include "../../../Classes/EdenWorldStore.h"
#include "../../../Classes/FileManager.h"
#include "../../../Classes/Globals.h"
#include "../../../Classes/Graphics.h"
#include "../../../Classes/Horizon.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/MpWorld.h"
#include "../../../Classes/Player.h"
#include "../../../Classes/Resources.h"
#include "../../../Classes/TerrainChunk.h"

extern EntityData creatureData[MAX_CREATURES_SAVED_MAX];   // Classes/FileManager.cpp

using namespace harness;
using horizon::Cell;
using horizon::ColumnCells;
using horizon::Generator;
using horizon::Grid;

namespace harness {
namespace g_horizon {
namespace {

constexpr int kCells = horizon::kColumnCells * horizon::kColumnCells;

struct Column {   // a made-up saved column
    std::vector<uint8_t> b = std::vector<uint8_t>(16 * emod::BAND, 0);
    void set(int x, int z, int y, int type, int paint = 0) {
        const size_t i = (size_t)(y / 16) * emod::BAND + CC(x, z, y % 16);
        b[i] = (uint8_t)type;
        b[i + 4096] = (uint8_t)paint;
    }
    void floor(int y, int type, int paint = 0) {   // the first cell's 4x4
        for (int x = 0; x < 4; ++x) for (int z = 0; z < 4; ++z) set(x, z, y, type, paint);
    }
    Cell first() const { return horizon::summarise(b.data(), 16).c[0]; }
};
void cell_is(const Column& c, Cell want, const char* what) {
    const Cell got = c.first();
    char d[128];
    std::snprintf(d, sizeof d, "got %d/%d/%d, want %d/%d/%d", got.top, got.type, got.paint, want.top, want.type, want.paint);
    check(got == want, what, d);
}

void section_rule() {
    char d[256];
    { Column c; cell_is(c, {0, 0, 0}, "an empty cell has no land"); }
    { Column c; c.floor(20, TYPE_GRASS, 3); cell_is(c, {21, TYPE_GRASS, 3}, "a flat cell: its height + 1, type and paint");
      c.set(1, 2, 50, TYPE_BRICK); cell_is(c, {21, TYPE_GRASS, 3}, "a lone post does not raise the cell");
      c.set(2, 2, 50, TYPE_BRICK, 7); c.set(1, 2, 50, TYPE_BRICK, 7);
      cell_is(c, {51, TYPE_BRICK, 7}, "a tower two columns wide does"); }
    { Column c; c.floor(20, TYPE_STONE); c.floor(61, TYPE_CLOUD); c.floor(100, TYPE_BTCLOUD);
      cell_is(c, {21, TYPE_STONE, 0}, "clouds are looked through");
      c.floor(22, TYPE_CUSTOM); cell_is(c, {21, TYPE_STONE, 0}, "a small-block host is looked through"); }
    { Column c; c.floor(20, TYPE_STONE); c.floor(25, TYPE_WATER); cell_is(c, {26, TYPE_WATER, 0}, "a liquid is a surface"); }
    { Column c; c.floor(20, 200, 9); cell_is(c, {21, 200, 9}, "a palette byte (128-255) stays the stored byte"); }
    { Column c; c.floor(255, TYPE_STONE); cell_is(c, {255, TYPE_STONE, 0}, "y 255 is held to a top of 255"); }
    { Column c;   // tops 31 x2, 30 x7, 20 x7: the cell is 31 and takes its colour from the 31s and 30s
      for (int i = 0; i < 16; ++i) {
          if (i < 2) c.set(i % 4, i / 4, 30, TYPE_BRICK);
          else if (i < 9) c.set(i % 4, i / 4, 29, TYPE_DIRT, 2);
          else c.set(i % 4, i / 4, 19, TYPE_STONE);
      }
      cell_is(c, {31, TYPE_DIRT, 2}, "the colour is the most common one at the top or one below"); }
    { Column c;   // 8 against 8: z first, then x
      for (int x = 0; x < 4; ++x) for (int z = 0; z < 4; ++z) c.set(x, z, 20, z < 2 ? TYPE_SAND : TYPE_DIRT);
      cell_is(c, {21, TYPE_SAND, 0}, "a tie goes to the first in z-then-x order"); }
    { Column c;   // cell (x 3, z 1) of the column is entry 1 * 4 + 3
      for (int x = 12; x < 16; ++x) for (int z = 4; z < 8; ++z) c.set(x, z, 40, TYPE_STONE);
      const ColumnCells s = horizon::summarise(c.b.data(), 16);
      int land = 0;
      for (const Cell& k : s.c) land += k.top != 0;
      check(land == 1 && s.c[7].top == 41, "cells are ordered z, then x", ""); }

    // emod.py wrote the asset with its own copy of the rule; here is every column of the map through this one.
    horizon::DefaultMap map;
    std::string err;
    emod::EdenWorldStore st;
    if (!map.load(eden_bundle_path("eden-4.png"), &err) || !st.open(eden_bundle_path("Eden.emod").c_str(), false)) {
        check(false, "the asset and the bundled map open", (err + st.error()).c_str());
        return;
    }
    Generator g;
    g.kind = Generator::MAP;
    g.map = &map;
    std::vector<uint8_t> col((size_t)st.bands() * emod::BAND);
    int columns = 0, differ = 0;
    for (const auto& k : st.columnKeys()) {
        st.readColumn(k.first, k.second, col.data());
        ++columns;
        differ += !(horizon::summarise(col.data(), st.bands()) == g.column(k.first, k.second));
    }
    std::snprintf(d, sizeof d, "%d columns, %d differ", columns, differ);
    check(columns == 180 * 180 && differ == 0, "every column of the bundled map gives the baked asset's cells", d);
    int past = 0;
    const int lo = 4096 - 90, hi = 4096 + 90;
    for (const auto& k : {std::make_pair(lo - 1, 4096), std::make_pair(hi, 4096), std::make_pair(4096, lo - 1), std::make_pair(4096, hi)})
        past += g.column(k.first, k.second) == ColumnCells{};
    check(past == 4, "past the map's edge there is no land", "");
}

int classic_wrong(const ClassicGen& cg, int height, const ColumnCells& c, int cx, int cz) {
    int bad = 0;
    for (int i = 0; i < kCells; ++i)
        bad += c.c[i].top != std::min(255, classic_height(cg, cx * 16 + (i % 4) * 4 + 2, cz * 16 + (i / 4) * 4 + 2, height)) ||
               c.c[i].type != TYPE_GRASS || c.c[i].paint != 0;
    return bad;
}

void section_generators() {
    char d[256];
    Generator g;
    check(g.column(4096, 4096) == ColumnCells{}, "an unknown generator is void", "");
    g.kind = Generator::CLASSIC;
    int bad = 0, lo = 999, hi = 0;
    for (int h : {64, 256}) {
        classic_default_params(&g.classic, 4242);
        g.classic.hilliness = 4;
        g.classic.scale4 = h == 256 ? 8 : 4;
        g.height = h;
        for (int cx = 4090; cx < 4110; ++cx)
            for (int cz = 3990; cz < 4010; ++cz) {
                const ColumnCells c = g.column(cx, cz);
                bad += classic_wrong(g.classic, h, c, cx, cz);
                lo = std::min(lo, (int)c.c[0].top); hi = std::max(hi, (int)c.c[0].top);
            }
    }
    std::snprintf(d, sizeof d, "%d cells differ, tops %d..%d", bad, lo, hi);
    check(bad == 0 && hi > lo + 10, "Classic land is the heightmap at each cell's middle", d);
    g.classic.size = 1;
    check(g.column(4005, 4096) == ColumnCells{} && g.column(4096, 4186) == ColumnCells{} && g.column(4006, 4185).c[0].top != 0,
          "a Classic 2880-square world is void outside its square", "");
}

void section_grid() {
    char d[256];
    Grid g;
    g.allocate(horizon::kReachNear);
    const int side = g.side(), half = side / 2;
    auto mark = [](int cx, int cz) { ColumnCells c{}; c.c[5] = Cell{(uint8_t)(1 + (cx & 63)), (uint8_t)(1 + (cz & 127)), 7}; return c; };
    int bad = 0;
    // the second start straddles 0, where a plain % would go negative
    for (const auto& at : {std::make_pair(4096, 4000), std::make_pair(3, -2)}) {
        g.centre(at.first, at.second);
        g.centre(at.first + 1000, at.second);   // everything forgotten
        g.centre(at.first, at.second);
        for (int z = at.second - half; z < at.second + half; ++z)
            for (int x = at.first - half; x < at.first + half; ++x) {
                bad += g.state(x, z) != Grid::UNKNOWN;
                g.put(x, z, mark(x, z));
            }
        const int nx = at.first + 5, nz = at.second - 9;
        g.centre(nx, nz);
        g.put(at.first - half, at.second, mark(0, 0));   // out of range now: must not land on a live slot
        for (int z = nz - half; z < nz + half; ++z)
            for (int x = nx - half; x < nx + half; ++x) {
                const bool kept = x < at.first + half && z >= at.second - half;
                bad += kept ? !(g.state(x, z) == Grid::FILLED && g.column(x, z) == mark(x, z)) : g.state(x, z) != Grid::UNKNOWN;
            }
    }
    std::snprintf(d, sizeof d, "side %d, %d columns wrong", side, bad);
    check(side == 72 && bad == 0, "a re-centre keeps the columns still in range and forgets the rest", d);
    g.allocate(horizon::kReachFar);
    std::snprintf(d, sizeof d, "side %d, %zu bytes", g.side(), g.bytes());
    check(g.side() == 136 && g.bytes() < 1000000, "the Far grid is under 1 MB", d);
}

// ---- the meshes ------------------------------------------------------------------------------
struct Drawn {   // two patches side by side (along x or z), as their meshes cover the 4-block cells
    int nx, nz;
    std::vector<int> top;                               // the flat top over a cell, -1 none
    std::vector<std::vector<std::pair<int, int>>> wall[4];   // [Face][cell]: a wall's y range on that side of it
    int bad = 0;                                        // quads that are not flat, face the wrong way or overlap
    Drawn(int x, int z) : nx(x), nz(z), top((size_t)x * z, -1) { for (auto& w : wall) w.resize((size_t)x * z); }
    void add(const horizon::Mesh& m, int dx, int dz) {
        for (size_t q = 0; q < m.v.size(); q += 4) {
            const horizon::Vert *a = &m.v[q], *b = a + 1, *c = a + 2, *d = a + 3;
            const int e1[3] = {b->x - a->x, b->y - a->y, b->z - a->z}, e2[3] = {c->x - a->x, c->y - a->y, c->z - a->z};
            const int n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const int x0 = std::min(a->x, d->x), x1 = std::max(a->x, d->x), z0 = std::min(a->z, d->z), z1 = std::max(a->z, d->z);
            if (n[1] > 0 && !n[0] && !n[2]) {
                for (int z = z0; z < z1; z += 4) for (int x = x0; x < x1; x += 4) {
                    int& t = top[(size_t)((z + dz) / 4) * nx + (x + dx) / 4];
                    bad += t != -1;
                    t = a->y;
                }
            } else if (!n[1] && (n[0] != 0) != (n[2] != 0)) {
                const int face = n[0] < 0 ? horizon::FACE_XN : n[0] > 0 ? horizon::FACE_XP : n[2] < 0 ? horizon::FACE_ZN : horizon::FACE_ZP;
                // The cell the wall belongs to is behind it.
                for (int at = n[0] ? z0 : x0; at < (n[0] ? z1 : x1); at += 4) {
                    const int x = (n[0] > 0 ? x0 - 4 : n[0] < 0 ? x0 : at) + dx, z = (n[2] > 0 ? z0 - 4 : n[2] < 0 ? z0 : at) + dz;
                    wall[face][(size_t)(z / 4) * nx + x / 4].push_back(std::make_pair((int)std::min(a->y, d->y), (int)std::max(a->y, d->y)));
                }
            } else ++bad;
        }
    }
    // Neighbouring cells whose step the higher one's walls do not cover, top to bottom.
    int slits() const {
        int open = 0;
        auto pair = [&](size_t i, size_t j, int ij, int ji) {
            const bool up = top[i] > top[j];
            const int hi = std::max(top[i], top[j]);
            int lo = std::min(top[i], top[j]);
            if (lo < 0) { ++open; return; }
            for (const auto& w : up ? wall[ij][i] : wall[ji][j]) if (w.first <= lo) lo = std::max(lo, w.second);
            open += lo < hi;
        };
        for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) {
            const size_t i = (size_t)z * nx + x;
            if (x + 1 < nx) pair(i, i + 1, horizon::FACE_XP, horizon::FACE_XN);
            if (z + 1 < nz) pair(i, i + nx, horizon::FACE_ZP, horizon::FACE_ZN);
        }
        return open;
    }
};

void section_mesh() {
    char d[200];
    Grid g;
    g.allocate(horizon::kReachNear);
    g.centre(8, 8);
    unsigned r = 1;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return (int)((r >> 16) % (unsigned)n); };
    for (int cz = -8; cz < 32; ++cz)
        for (int cx = -8; cx < 32; ++cx) {
            ColumnCells c = {};
            for (Cell& e : c.c) e = Cell{(uint8_t)(1 + rnd(3) * rnd(80)), (uint8_t)(rnd(2) ? TYPE_GRASS : TYPE_STONE), 0};
            g.put(cx, cz, c);
        }
    const horizon::Palette pal;
    horizon::Mesh m;
    for (int along = 0; along < 2; ++along)
        for (const auto& s : {std::make_pair(4, 4), std::make_pair(4, 8), std::make_pair(8, 4), std::make_pair(8, 16), std::make_pair(16, 8), std::make_pair(4, 16)}) {
            Drawn two(along ? 32 : 64, along ? 64 : 32);
            horizon::PatchSteps a = {s.first, {s.first, s.first, s.first, s.first}}, b = {s.second, {s.second, s.second, s.second, s.second}};
            a.side[along ? 3 : 1] = s.second;
            b.side[along ? 2 : 0] = s.first;
            horizon::buildMesh(g, pal, 0, 0, a, &m);
            const size_t quads = m.v.size() / 4;
            two.add(m, 0, 0);
            horizon::buildMesh(g, pal, along ? 0 : 1, along ? 1 : 0, b, &m);
            two.add(m, along ? 0 : 128, along ? 128 : 0);
            const int open = two.slits();
            std::snprintf(d, sizeof d, "steps %d | %d along %c: %zu + %zu quads, %d slits, %d bad quads", s.first, s.second, along ? 'z' : 'x', quads, m.v.size() / 4, open, two.bad);
            check(open == 0 && two.bad == 0 && quads < 16384 && m.first[64] == m.v.size() / 4, "two patches' meshes leave no slit", d);
        }
    // Off the grid nothing is known: no wall is invented there, and land beside an empty cell gets one down to 0.
    ColumnCells post = {}, none = {};
    post.c[0] = Cell{40, TYPE_STONE, 0};
    for (int z = 0; z < 8; ++z) for (int x = 0; x < 8; ++x) g.put(x, z, x + z ? none : post);
    horizon::buildMesh(g, pal, 0, 0, {4, {4, 4, 4, 4}}, &m);
    int down = 0;
    for (const horizon::Vert& v : m.v) down += v.y == 0;
    std::snprintf(d, sizeof d, "%zu quads, %d corners at 0", m.v.size() / 4, down);
    check(down >= 4 && m.first[1] == m.v.size() / 4, "land beside a void stands on walls to y 0", d);
}

// ---- the engine -------------------------------------------------------------------------------
int player_col(float p) { return (int)std::floor(p / CHUNK_SIZE); }
int here_x() { return player_col(World::getWorld->player->pos.x); }
int here_z() { return player_col(World::getWorld->player->pos.z); }

ColumnCells resident(int cx, int cz) {   // the live window's column, unsaved edits included
    Terrain* t = World::getWorld->terrain;
    std::vector<uint8_t> col((size_t)CHUNKS_PER_COLUMN * emod::BAND);
    for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy) {
        const TerrainChunk* c = t->chunkTable[threeToOne(cx, cy, cz)];
        std::memcpy(&col[(size_t)cy * emod::BAND], c->pblocks, 4096);
        std::memcpy(&col[(size_t)cy * emod::BAND + 4096], c->pcolors, 4096);
    }
    return horizon::summarise(col.data(), CHUNKS_PER_COLUMN);
}

// A painted 4x4 roof over the first cell of chunk column (cx, cz).
void roof(int cx, int cz, int y, int paint) {
    Terrain* t = World::getWorld->terrain;
    for (int x = 0; x < 4; ++x)
        for (int z = 0; z < 4; ++z) {
            t->updateChunks(cx * 16 + x, cz * 16 + z, y, TYPE_BRICK);
            t->setColor(cx * 16 + x, cz * 16 + z, y, (color8)paint);
        }
}

// Every cell of the live grid, the UNKNOWN columns skipped.
std::map<std::pair<int, int>, ColumnCells> snapshot(int cx, int cz) {
    std::map<std::pair<int, int>, ColumnCells> out;
    const Grid& g = horizon::grid();
    const int half = g.side() / 2;
    for (int z = cz - half; z < cz + half; ++z)
        for (int x = cx - half; x < cx + half; ++x)
            if (g.state(x, z) == Grid::FILLED) out[std::make_pair(x, z)] = g.column(x, z);
    return out;
}

bool wait_full() { return tick_until([] { return horizon::settled(); }, 2000, "the horizon to fill"); }

bool write_file(const std::string& path, const std::vector<unsigned char>& b) {
    FILE* f = emod::io::fopen_utf8(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(b.data(), 1, b.size(), f) == b.size();
    return std::fclose(f) == 0 && ok;
}

// Where two `.emod`s part: "record type T, payload byte N" ("" when equal).
std::string emod_diff(const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) {
    if (a == b) return "";
    size_t at = 0;
    while (at < a.size() && at < b.size() && a[at] == b[at]) ++at;
    for (size_t off = emod::FILE_HEADER; off + emod::REC_HEADER <= a.size();) {
        uint32_t plen;
        std::memcpy(&plen, &a[off + 20], 4);
        const size_t end = off + emod::REC_HEADER + ((plen + 7) & ~7u);
        if (at < end) return "record type " + std::to_string(a[off + 4]) + ", payload byte " + std::to_string((long)at - (long)off - emod::REC_HEADER);
        off = end;
    }
    return "byte " + std::to_string(at);
}

const char* const kWorld = "horizon-selftest";

void section_engine() {
    char d[256];
    horizon::g_mode = horizon::MODE_OFF;
    if (!open_world(kWorld, 64)) { check(false, "the test world opens", kWorld); return; }
    tick(30);
    check(!horizon::active() && horizon::bytes() == 0 && !horizon::grid().allocated(), "Off holds nothing", "");

    horizon::g_mode = horizon::MODE_NEAR;
    if (!wait_full()) { check(false, "the Near grid fills", ""); return; }
    // The grid stays where it opened, so its middle is remembered before anything moves the player.
    const int mx = here_x(), mz = here_z();
    std::map<std::pair<int, int>, ColumnCells> s0 = snapshot(mx, mz);
    horizon::DefaultMap map;
    std::string err;
    map.load(eden_bundle_path("eden-4.png"), &err);
    Generator g;
    g.kind = Generator::MAP;
    g.map = &map;
    int offMap = 0, offWindow = 0;
    for (const auto& k : s0) offMap += !(k.second == g.column(k.first.first, k.first.second));
    for (int x = mx - 3; x <= mx + 3; ++x) for (int z = mz - 3; z <= mz + 3; ++z) offWindow += !(resident(x, z) == g.column(x, z));
    std::snprintf(d, sizeof d, "%zu columns, %d differ from the map; %d resident ones do; %zu bytes held", s0.size(), offMap, offWindow, horizon::bytes());
    check(s0.size() == 72 * 72 && offMap == 0 && offWindow == 0, "a new default-map world's horizon is the baked map, and the loaded land agrees", d);

    // An edit waits for its save; the save changes the edited columns and no other.
    const int ex = mx + 2, ez = mz - 3;
    roof(ex, ez, 63, 9);        // above any land: the spawn point is one of ten
    roof(ex - 5, ez + 1, 62, 4);
    tick(20);
    check(snapshot(mx, mz) == s0, "an unsaved edit changes no cell", "");
    std::set<std::pair<int, int> > modified;
    Terrain* t = World::getWorld->terrain;
    for (int x = mx - 7; x <= mx + 7; ++x)
        for (int z = mz - 7; z <= mz + 7; ++z)
            for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy)
                if (t->chunkTable[threeToOne(x, cy, z)]->modified) modified.insert(std::make_pair(x, z));
    FileManager* fm = World::getWorld->fm;
    const bool saved = fm->saveWorld();
    const std::map<std::pair<int, int>, ColumnCells> s1 = snapshot(mx, mz);
    int elsewhere = 0, changed = 0;
    for (const auto& k : s1)
        if (!(k.second == s0[k.first])) { ++changed; elsewhere += !modified.count(k.first); }
    const Cell a = horizon::grid().column(ex, ez).c[0], b = horizon::grid().column(ex - 5, ez + 1).c[0];
    std::snprintf(d, sizeof d, "saved %d, %d columns changed, %d of them not in the batch; roofs %d/%d/%d and %d/%d/%d", saved, changed,
                  elsewhere, a.top, a.type, a.paint, b.top, b.type, b.paint);
    check(saved && changed >= 2 && elsewhere == 0 && a == (Cell{64, TYPE_BRICK, 9}) && b == (Cell{63, TYPE_BRICK, 4}),
          "a save updates exactly the saved columns' cells", d);

    // Far, then the file's own copy after a reopen.
    horizon::g_mode = horizon::MODE_FAR;
    tick(1);
    const bool far = wait_full() && horizon::grid().side() == 136;
    std::snprintf(d, sizeof d, "side %d, %zu bytes held", horizon::grid().side(), horizon::bytes());
    check(far && horizon::bytes() < 3000000, "switching to Far refills a wider grid", d);
    {
        // The draw: everything round the voxels' own columns, and those columns only once all their chunks are meshed.
        tick(2);
        const horizon::VoxelWindow w = horizon::voxelWindow();
        const horizon::Stats s = horizon::stats();
        TerrainChunk* one = World::getWorld->terrain->chunkTable[threeToOne(here_x(), 0, here_z())];
        one->meshed = false;
        tick(1);
        const int missing = horizon::stats().holes;
        one->meshed = true;
        tick(1);
        std::snprintf(d, sizeof d, "a window of %d x %d: %d holes, %d with a chunk not meshed; %d patches, %d draws, %ld quads, %d apron quads, %ld KB of vertices",
                      w.side, w.side, s.holes, missing, s.patches, s.draws, s.quads, s.apronQuads, s.vertexBytes / 1024);
        check(horizon::drawn() && w.side == 2 * T_RADIUS - 2 && s.holes == w.side * w.side && missing == s.holes - 1 && s.patches > 0 && s.apronQuads > 0,
              "the horizon's hole is the meshed columns", d);

        float ps, pe, cs, ce;
        Graphics::setZFAR(0);
        Graphics::worldFogRange(&ps, &pe);
        Graphics::setCameraFog();
        Graphics::worldFogRange(&cs, &ce);
        Graphics::setZFAR(0);
        std::snprintf(d, sizeof d, "play %.0f..%.0f, photo %.0f..%.0f", ps, pe, cs, ce);
        check(pe == horizon::kReachFar && ce == pe && cs >= 1.3f * ps, "one fog out to the reach, photo mode's starting farther back", d);
    }
    const std::string file = eden_debug_world_file();
    if (!quit_to_menu()) { check(false, "quit to the menu", ""); return; }
    tick(30);
    check(!horizon::active() && !horizon::drawn() && horizon::bytes() == 0, "leaving the world frees the grid", "");

    horizon::g_mode = horizon::MODE_NEAR;
    if (!open_world(kWorld, 64) || !wait_full()) { check(false, "the test world reopens", ""); return; }
    int differ = 0, common = 0;
    for (const auto& k : snapshot(here_x(), here_z())) {
        auto it = s1.find(k.first);
        if (it == s1.end()) continue;
        ++common;
        differ += !(it->second == k.second);
    }
    std::snprintf(d, sizeof d, "%d columns in both, %d differ", common, differ);
    check(common > 4000 && differ == 0 && horizon::grid().column(ex, ez).c[0] == a && !(g.column(ex, ez).c[0] == a),
          "reopened, the saved columns beat the map and match what the save hook wrote", d);
    if (!quit_to_menu()) { check(false, "quit to the menu", ""); return; }
    tick(30);

    // 5. The same session from the same file: off, off again (the control: the session itself repeats exactly), on.
    // Creatures spawn and move at random and the player's fall follows the wall clock, so neither reaches the save.
    std::vector<unsigned char> start, out[3];
    const bool creatures = CREATURES_ON;
    CREATURES_ON = false;
    bool ran = read_file(file, &start) && !start.empty();
    bool on = false;
    for (int i = 0; i < 3 && ran; ++i) {
        ran = write_file(file, start);
        horizon::g_mode = i == 2 ? horizon::MODE_FAR : horizon::MODE_OFF;
        ran = ran && open_world(kWorld, 64);
        if (!ran) break;
        const Vector at = World::getWorld->player->pos;
        tick(60);
        if (i == 2) on = horizon::complete();
        roof(ex + 1, ez, 57, 12);
        tick(5);
        for (int k = 0; k < CreatureSlots(); ++k) RemoveCreature(k);
        std::memset(creatureData, 0, sizeof creatureData);   // the free slots' stale bytes are saved too
        World::getWorld->player->pos = at;
        ran = World::getWorld->fm->saveWorld() && read_file(file, &out[i]);
        ran = quit_to_menu() && ran;
        tick(30);
    }
    CREATURES_ON = creatures;
    const std::string control = emod_diff(out[0], out[1]), diff = emod_diff(out[0], out[2]);
    check(ran && out[0].size() > start.size() && control.empty(), "the same session saves the same bytes twice", control.c_str());
    std::snprintf(d, sizeof d, "ran %d, horizon filled %d, %zu bytes; %s", ran, on, out[2].size(), diff.empty() ? "equal" : diff.c_str());
    check(ran && on && diff.empty(), "a world saved with the horizon on is byte-identical to one saved with it off", d);
}

void section_sources() {
    using namespace g_world::classic_test;
    char d[256];
    std::string err;
    const std::string docs = eden_platform_documents_root();
    const int mid = 4096 * 16 + 8;
    horizon::g_mode = horizon::MODE_FAR;
    ClassicGen cg;
    classic_default_params(&cg, 31337);
    uint8_t rec[CLASSIC_RECORD_BYTES], future[CLASSIC_RECORD_BYTES];
    classic_encode_record(cg, rec);
    std::memcpy(future, rec, sizeof rec);
    future[2] = 2;   // a revision this build does not know
    struct Case { const char* name; int seed; const uint8_t* rec; };
    const Case cases[] = {{"horizon-flat", 0, nullptr}, {"horizon-classic", 31337, rec}, {"horizon-void", 31337, future}};
    for (int i = 0; i < 3; ++i) {
        const std::string loose = std::string(cases[i].name) + ".emod";
        if (!write_world(docs + "/" + loose, cases[i].name, cases[i].seed, mid, mid, nullptr, cases[i].rec, nullptr, err) ||
            !play_file(loose.c_str()) || !wait_full()) { check(false, "a source world plays and fills", cases[i].name); return; }
        const int cx = here_x(), cz = here_z();
        int bad = 0;
        const auto s = snapshot(cx, cz);
        for (const auto& k : s) {
            if (i == 0) bad += !(k.second == resident(cx, cz));   // every flat column is the one under the player
            if (i == 1) bad += classic_wrong(cg, 64, k.second, k.first.first, k.first.second);
            if (i == 2) bad += !(k.second == ColumnCells{});
        }
        std::snprintf(d, sizeof d, "%zu columns, %d wrong, top %d", s.size(), bad, horizon::grid().column(cx, cz).c[0].top);
        check(s.size() == 136 * 136 && bad == 0, i == 0 ? "a flat world's horizon is the engine's flat column"
              : i == 1 ? "a Classic world's horizon is its heightmap" : "an unknown generator's horizon is void", d);
        if (!quit_to_menu()) { check(false, "quit to the menu", ""); return; }
        tick(30);
    }

    MpWorld::beginSession("horizon", 0, "Horizon");
    MpWorld::setSpawn(65536.5f, 34, 65536.5f);
    const bool joined = MpWorld::openSession() && tick_until([] { return game_mode() == 1; }, 60000, "the session world to load");
    tick(30);
    check(joined && MpWorld::active() && !horizon::active() && horizon::bytes() == 0, "a multiplayer session forces it off", "");
    if (joined) quit_to_menu();
}

// ---- RD.7d: in motion ---------------------------------------------------------------------------
constexpr int kBudgetUnits = 32;   // the fake clock ticks once a unit of work, so the budget in ms is a count

double unit_clock() { static double t = 0; return t += 1; }

// FILLED columns that are not the map's (a new world, nothing saved).
int wrong_columns(const Generator& g, int* filled) {
    int bad = 0;
    *filled = 0;
    const auto m = horizon::middle();
    for (const auto& k : snapshot(m.first, m.second)) {
        ++*filled;
        bad += !(k.second == g.column(k.first.first, k.first.second));
    }
    return bad;
}

struct Work {   // the most one frame did
    int units = 0, patches = 0;
    void tick_one() {
        tick(1);
        const horizon::Frame f = horizon::lastFrame();
        units = std::max(units, f.columns + f.patches);
        patches = std::max(patches, f.patches);
    }
    bool within() const { return units <= kBudgetUnits && patches <= horizon::kUploadsPerFrame; }
};

// Settles within `frames`; how many it took, -1 if it did not.
int settle(Work& w, int frames) {
    for (int i = 0; i <= frames; ++i) {
        if (horizon::settled()) return i;
        w.tick_one();
    }
    return -1;
}

// Every patch in reach is there once, built and current, at a step the hysteresis allows, walled to its neighbours'.
int patches_wrong(int reach) {
    const auto all = horizon::patches();
    const auto m = horizon::middle();
    const double x = m.first * 16 + 8, z = m.second * 16 + 8;
    std::map<std::pair<int, int>, int> step;
    for (const auto& p : all) step[std::make_pair(p.px, p.pz)] = p.step;
    int want = 0, bad = 0;
    for (int pz = (int)(z - reach) / 128 - 2; pz <= (int)(z + reach) / 128 + 2; ++pz)
        for (int px = (int)(x - reach) / 128 - 2; px <= (int)(x + reach) / 128 + 2; ++px) {
            const double dx = std::max(0.0, std::max(px * 128 - x, x - px * 128 - 128));
            const double dz = std::max(0.0, std::max(pz * 128 - z, z - pz * 128 - 128));
            if (std::sqrt(dx * dx + dz * dz) >= reach) continue;
            ++want;
            bad += !step.count(std::make_pair(px, pz));
        }
    bad += std::abs((int)step.size() - want);
    const int dx[4] = {-1, 1, 0, 0}, dz[4] = {0, 0, -1, 1};
    for (const auto& p : all) {
        bool ok = p.built && !p.dirty && p.meshed.own == p.step &&
                  p.step >= horizon::stepAt(reach, p.dist - horizon::kStepHysteresis) && p.step <= horizon::stepAt(reach, p.dist);
        for (int k = 0; k < 4; ++k) {
            const auto it = step.find(std::make_pair(p.px + dx[k], p.pz + dz[k]));
            ok = ok && (it == step.end() || p.meshed.side[k] == it->second);
        }
        bad += !ok;
    }
    return bad;
}

// Patches whose quads differ from a mesh built now: a change that never marked them. Only those wholly on the grid
// (one past its edge keeps the land it was built with).
int patches_stale(int* looked) {
    const horizon::Palette pal;   // the quads do not depend on the colours
    horizon::Mesh mesh;
    const Grid& g = horizon::grid();
    int bad = 0;
    *looked = 0;
    for (const auto& p : horizon::patches()) {
        if (!g.inRange(p.px * 8 - 1, p.pz * 8 - 1) || !g.inRange(p.px * 8 + 8, p.pz * 8 + 8)) continue;
        horizon::buildMesh(g, pal, p.px, p.pz, p.meshed, &mesh);
        ++*looked;
        bad += mesh.first[64] != p.quads;
    }
    return bad;
}

void stand(float x, float z) {
    Player* pl = World::getWorld->player;
    pl->pos.x = x; pl->pos.y = 70; pl->pos.z = z;
    pl->vel.x = pl->vel.y = pl->vel.z = 0;
}

void section_hysteresis() {
    using horizon::stepFor;
    const int n = horizon::kReachNear, f = horizon::kReachFar;
    check(stepFor(n, 4, 383) == 4 && stepFor(n, 4, 415) == 4 && stepFor(n, 4, 416) == 8 && stepFor(n, 8, 384) == 8 && stepFor(n, 8, 383) == 4 &&
              stepFor(f, 4, 287) == 4 && stepFor(f, 4, 288) == 8 && stepFor(f, 16, 512) == 16 && stepFor(f, 16, 511) == 8 &&
              stepFor(f, 4, 900) == 16 && stepFor(f, 16, 100) == 4,
          "a step coarsens 32 blocks past an edge and refines at it", "");
}

void section_motion() {
    char d[300];
    horizon::DefaultMap map;
    std::string err;
    map.load(eden_bundle_path("eden-4.png"), &err);
    Generator g;
    g.kind = Generator::MAP;
    g.map = &map;
    horizon::g_budget_ms = 1e9;
    horizon::g_mode = horizon::MODE_NEAR;
    if (!open_world("horizon-motion", 64)) { check(false, "the motion world opens", ""); return; }
    const float mid = 4096 * 16;
    float x = mid - 1024, z = mid;
    stand(x, z);
    tick(1);
    if (!wait_full()) { check(false, "the walk's start fills", ""); return; }

    horizon::g_clock = unit_clock;
    horizon::g_budget_ms = kBudgetUnits;
    Work walk;
    int wrong = 0, undrawn = 0, lag = 0, worst = 0, held = 0, far = 0, looks = 0, filled = 0;
    for (int i = 1; i <= 2048; ++i) {
        stand(x += 1, z);
        walk.tick_one();
        undrawn += !horizon::drawn();
        const auto m = horizon::middle();
        far += std::fabs(x - (m.first * 16 + 8)) >= horizon::kMoveBlocks;
        lag = horizon::settled() ? 0 : lag + 1;
        worst = std::max(worst, lag);
        if (i % 128 == 0) {
            wrong += wrong_columns(g, &filled);
            ++looks;
            for (const auto& p : horizon::patches()) held += p.step != horizon::stepAt(horizon::kReachNear, p.dist);
        }
    }
    std::snprintf(d, sizeof d, "%d units and %d patches a frame at most, %d frames not drawn, %d off the middle, %d wrong columns in %d looks",
                  walk.units, walk.patches, undrawn, far, wrong, looks);
    check(walk.within() && !undrawn && !far && !wrong && filled > 4000, "a 2 km walk stays in budget and never shows wrong land", d);
    const int took = settle(walk, 60);
    int looked = 0;
    const int bad = patches_wrong(horizon::kReachNear), stale = patches_stale(&looked);
    std::snprintf(d, sizeof d, "never more than %d frames behind, %d to settle; %d patches wrong, %d of %d stale; %d held at a finer step", worst, took, bad, stale, looked, held);
    check(worst <= 40 && took >= 0 && !bad && !stale && looked > 20 && held > 0, "every patch in reach is built behind the walk, with hysteresis", d);

    // A teleport: 2 km back and across.
    x = mid - 900; z = mid + 900;
    stand(x, z);
    Work jump;
    jump.tick_one();
    int blank = 0;
    for (const auto& p : horizon::patches()) blank += !p.built;
    wrong = wrong_columns(g, &filled);
    const bool drawn = horizon::drawn();
    int first = -1;
    bool early = false;
    for (int i = 1; i <= 60 && first < 0; ++i) {
        jump.tick_one();
        wrong += wrong_columns(g, &filled);
        for (const auto& p : horizon::patches())
            if (p.dist == 0 && p.built) { first = i; early = !horizon::complete(); }
    }
    const int rest = settle(jump, 300);
    wrong += wrong_columns(g, &filled);
    std::snprintf(d, sizeof d, "%d patches blank, the eye's after %d frames (grid unfinished %d), all after %d more; %d wrong columns, %d units a frame at most",
                  blank, first, early, rest, wrong, jump.units);
    check(blank > 20 && drawn && !wrong && first > 0 && early && rest >= 0 && jump.within() && !patches_wrong(horizon::kReachNear),
          "a teleport refills from the eye out, within budget", d);

    horizon::g_clock = eden_platform_now_ms;
    horizon::g_budget_ms = 1e9;
    // A new block definition or new atlas tiles: every patch again.
    const int count = (int)horizon::patches().size();
    auto rebuilt = [&] {
        int n = 0;
        for (int i = 0; i < 200; ++i) {
            tick(1);
            n += horizon::lastFrame().patches;
            if (horizon::settled()) break;
        }
        return n;
    };
    const int idle = rebuilt();
    BlockRegistry::resolve();
    const int palette = rebuilt();
    static const std::vector<uint8_t> tile(32 * 32 * 4, 200);
    Resources::getResources->setModTiles({{1, 0, tile.data()}});
    const int tiles = rebuilt();
    Resources::getResources->setModTiles({});
    const int stock = rebuilt();
    std::snprintf(d, sizeof d, "%d patches: %d built while idle, %d, %d and %d after", count, idle, palette, tiles, stock);
    check(!idle && palette == count && tiles == count && stock == count, "a palette or atlas change rebuilds every patch once", d);
    if (!quit_to_menu()) check(false, "quit to the menu", "");
    tick(30);
}

}  // namespace

int run_horizon_selftest() {
    g_selftestTag = "eden-horizon";
    g_autosave_seconds = 0;     // only the saves this mode asks for
    section_rule();
    section_generators();
    section_grid();
    section_mesh();
    section_hysteresis();
    horizon::g_budget_ms = 0;   // one column a frame: the budget is met, and the fill goes on where it stopped
    horizon::g_mode = horizon::MODE_NEAR;
    if (open_world(kWorld, 64)) {
        tick(10);
        size_t n = snapshot(here_x(), here_z()).size();
        tick(10);
        const size_t m = snapshot(here_x(), here_z()).size();
        char d[96];
        std::snprintf(d, sizeof d, "%zu then %zu columns", n, m);
        check(m == n + 10 && horizon::grid().state(here_x(), here_z()) == Grid::FILLED && !horizon::complete() && !horizon::drawn(),
              "a spent budget stops the frame's fill, nearest columns first", d);
        quit_to_menu();
        tick(30);
    } else check(false, "the test world opens", kWorld);
    horizon::g_budget_ms = 1e9;   // the legs below are about what lands, not when
    section_engine();
    section_motion();
    section_sources();
    horizon::g_mode = horizon::MODE_OFF;
    std::printf("[eden-horizon] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

int run_horizon_shot() {
    SDL_GL_SetSwapInterval(0);
    tick(30);
    if (!open_world(g_opt.world.empty() ? "horizon-shot" : g_opt.world.c_str(), g_opt.height)) return 1;
    Player* pl = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    const float x = g_opt.at[0], z = g_opt.at[2], pitch = g_opt.haveLook ? g_opt.look[1] : -25.0f;
    float y = g_opt.at[1];
    auto hold = [&](int frames, float p) {
        for (int k = 0; k < frames; ++k) {
            eden_console_teleport(x, y, z);
            pl->yaw = g_opt.look[0];
            pl->pitch = p;
            tick(1);
        }
    };
    hold(g_opt.frames, pitch);
    float ground = 0;
    for (int h = T_HEIGHT - 1; h >= 0 && !ground; --h)
        if (World::getWorld->terrain->getLand((int)x, (int)z, h) > 0) ground = h + 3.0f;
    horizon::g_budget_ms = 1e9;
    static const char* const kModes[3] = {"off", "near", "far"};
    for (int m = 0; m < 3; ++m) {
        horizon::g_mode = (horizon::Mode)m;
        horizon::close();   // opened afresh where the player stands
        for (int low = 0; low < 2; ++low) {
            y = low ? ground : g_opt.at[1];
            const float p = low ? 0.0f : pitch;
            hold(5, p);
            for (int k = 0; k < 600 && m && !horizon::settled(); ++k) hold(1, p);
            if (m && !horizon::drawn()) { std::fprintf(stderr, "[eden-shot] the horizon is not ready\n"); return 1; }
            for (int photo = 0; photo < 2; ++photo) {
                hud->mode = photo ? MODE_CAMERA : MODE_BUILD;
                hold(5, p);
                const horizon::Stats& s = horizon::stats();
                std::printf("[eden-shot] %d patches, %d draws, %ld quads, %d holes, %d apron quads, %ld KB of vertices\n",
                            s.patches, s.draws, s.quads, s.holes, s.apronQuads, s.vertexBytes / 1024);
                char label[32];
                std::snprintf(label, sizeof label, "%s-%s-%s", kModes[m], low ? "low" : "high", photo ? "photo" : "play");
                if (!capture(label)) return 1;
            }
            hud->mode = MODE_BUILD;
        }
    }
    return 0;
}

}  // namespace g_horizon
}  // namespace harness
