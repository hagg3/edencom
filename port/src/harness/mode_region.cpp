// --region-selftest (docs/world-and-terrain.md "Boxes of blocks"). Headless; give it a fresh --docs.
//
//   1. clips alone: four turns and two flips are the original, where every quarter cell goes, VuencEdit's turned ids.
//   then in a 64z and in a 256z world:
//   2. read, write, read again: equal at every offset to a chunk, over the window's seam and up to the world's top.
//   3. turned ramps, corner pieces, doors and portals against the engine's own geometry.
//   4. the mesh is the one the same edit makes with Terrain::setCellState; the light is a fresh sweep's, exactly.
//   5. no half door or portal, by hand-made cases and by random masked writes; bedrock; fire; water; open doors.
//   6. signs and command blocks, those that go and those a copy brings; small blocks and the 256 a chunk; mod blocks and their stand-ins.
//   7. an EXACT clip and a mask put a box back. Every refusal changes nothing. Save and reopen.
//   8. RegionUndo: a chain of edits undone and redone, trailer and all; what changed since; the memory limit; an area that
//      is not loaded; a player in the way; the history ends with the world.
//   9. Select mode's box and Clear; copy, cut and paste, and the preview's mesh.
//  10. prefab files: VuencEdit's fixtures, damaged and hostile ones; the list, its dialogs and folder.
//  11. shapes: the columns of an outline; every tool on an L, with a sign, a door and small blocks in its notch.
//
// Mutation legs: --region-mutate=norelight (a write that moves lamps re-lights nothing) must fail 4, =clobber (an undo
// writes over what was changed since) 8, =prefabaxes (a prefab file runs as a clip does, both ways) 10, =wholebox (a write
// ignores the clip's shape) 11, =keepsigns (an undo leaves the signs and command blocks a paste brought) 8.
#include "harness.h"
#include <array>
#include "../../../Classes/Region.h"
#include "../../../Classes/RegionUndo.h"
#include "../../../Classes/BlockRegistry.h"
#include "../../../Classes/BlockTraits.h"
#include "../../../Classes/BuildGhost.h"
#include "../../../Classes/BuildTools.h"
#include "../../../Classes/BuildToolsState.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/F3Timing.h"
#include "../../../Classes/GLDialog.h"
#include "../../../Classes/GLWidgets.h"
#include "../../../Classes/Liquids.h"
#include "../../../Classes/ModMenuScreen.h"
#include "../../../Classes/Player.h"
#include "../../../Classes/Prefab.h"
#include "../../../Classes/PrefabMenu.h"
#include "../shim/foundation/eden_fs.h"
#include "../../../Classes/Portal.h"
#include "../../../Classes/SignTool.h"
#include "../../../Classes/StrUtil.h"
#include "../../../Classes/TerrainChunk.h"
#include "../../../Classes/TerrainInternal.h"
#include "../../../Lighting.h"

void terrain_requestWindowRemesh();         // TerrainStream.cpp
bool lightingSweepPending();                // TerrainOps.cpp
bool isFaceSolid(int x, int z, int y, int d);   // TerrainOps.cpp

extern "C" void eden_take_screenshot(void);   // Input.cpp

using namespace harness;

namespace harness {
namespace g_region {
namespace {

using Region::Box;
using Region::Clip;

constexpr int C = 65536;   // the map's centre, a chunk corner
int H = 0;                 // the open world's height
std::string why;

Terrain* T() { return World::getWorld->terrain; }
WorldTrailer* trailer() { return World::getWorld->fm->trailer(); }

struct Rng {
    uint32_t s;
    int operator()(int n) { s = s * 1664525u + 1013904223u; return (int)((s >> 10) % (uint32_t)n); }
};

bool same(const Clip& a, const Clip& b) {
    if (a.nx != b.nx || a.nz != b.nz || a.ny != b.ny || a.types != b.types || a.paints != b.paints || a.hosts.size() != b.hosts.size()) return false;
    for (size_t i = 0; i < a.hosts.size(); ++i) {
        const SmallHost &p = a.hosts[i].h, &q = b.hosts[i].h;
        if (a.hosts[i].at != b.hosts[i].at || p.n != q.n || std::memcmp(p.cells, q.cells, (size_t)2 * p.count())) return false;
    }
    const auto records = [](const auto& p, const auto& q) {
        return p.size() == q.size() && std::equal(p.begin(), p.end(), q.begin(), [](const auto& r, const auto& s) { return r.at == s.at && !std::memcmp(&r.rec, &s.rec, sizeof r.rec); });
    };
    return records(a.signs, b.signs) && records(a.cmds, b.cmds);
}
std::string diff(const Clip& a, const Clip& b) {
    int n = 0, first = -1;
    for (size_t i = 0; i < std::min(a.cells(), b.cells()); ++i)
        if (a.types[i] != b.types[i] || a.paints[i] != b.paints[i]) { ++n; if (first < 0) first = (int)i; }
    char d[200];
    std::snprintf(d, sizeof d, "%d cells differ (first %d: %d/%d, %d/%d), hosts %d and %d", n, first, first < 0 ? 0 : a.types[first], first < 0 ? 0 : a.paints[first],
                  first < 0 ? 0 : b.types[first], first < 0 ? 0 : b.paints[first], (int)a.hosts.size(), (int)b.hosts.size());
    return d + strf(", signs %d and %d, commands %d and %d", (int)a.signs.size(), (int)b.signs.size(), (int)a.cmds.size(), (int)b.cmds.size());
}

Clip grab(const Box& b, int flags = Region::EXACT) {
    Clip k;
    if (!Region::read(b, &k, flags, &why)) check(false, "a read of a loaded box works", why.c_str());
    return k;
}
bool put(const Box& b, const Clip& k, int flags = 0, const uint8_t* mask = nullptr, Region::Result* r = nullptr) {
    why.clear();
    return Region::write(b.x, b.z, b.y, k, flags, mask, r, &why);
}
Clip block(int type, int paint = 0) {
    Clip k;
    k.size(1, 1, 1);
    k.types[0] = (uint8_t)type; k.paints[0] = (uint8_t)paint;
    return k;
}
// A cell set the ordinary way, so a test's set-up does not lean on what it tests.
void cell(int x, int z, int y, int type, int paint = 0) { T()->setCellState(x, z, y, type, paint); }
int at(int x, int z, int y) { return getLandc(x, z, y); }

// Everything a refusal must leave alone: the voxels, hosts, trailer, dynamics, palette, dirty marks.
uint64_t world_sum() {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&](const void* p, size_t n) { for (size_t i = 0; i < n; ++i) { h ^= ((const uint8_t*)p)[i]; h *= 1099511628211ull; } };
    const int n = CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN;
    for (int i = 0; i < n; ++i) {
        const TerrainChunk* c = chunkTablec[i];
        const int k = (int)c->hosts.size();
        if (!c->typesEmpty) { mix(c->pblocks, CHUNK_SIZE3); mix(c->pcolors, CHUNK_SIZE3); }
        mix(&k, sizeof k);
        for (const SmallHost& s : c->hosts) { mix(&s.idx, 2); mix(&s.n, 1); mix(s.cells, (size_t)2 * s.count()); }
        mix(&c->modified, 1);
    }
    mix(chunksToUpdate, sizeof(bool) * (size_t)n);
    const std::vector<uint8_t> t = trailer()->encode();
    if (!t.empty()) mix(t.data(), t.size());
    const int more[] = {T()->nburn, T()->liquids->dropAt([](int, int, int) { return false; }), BlockRegistry::count(),
                        World::getWorld->fm->smallBlocksFlagged(), light_relightPending()};
    mix(more, sizeof more);
    return h;
}
// The two copies of every voxel agree, no chunk is called empty that is not, the shared air plane is still air.
std::string insane() {
    const int S = CHUNK_SIZE;
    for (int i = 0; i < CHUNKS_PER_SIDE * CHUNKS_PER_SIDE * CHUNKS_PER_COLUMN; ++i) {
        const TerrainChunk* c = chunkTablec[i];
        for (int x = 0; x < S; ++x)
            for (int z = 0; z < S; ++z)
                if (std::memcmp(&GBLOCK(c->pbounds[0] + x, c->pbounds[2] + z, c->pbounds[1]), c->pblocks + CC(x, z, 0), (size_t)S))
                    return "blockarray and the chunk differ";
        for (const SmallHost& h : c->hosts) if (c->pblocks[h.idx] != TYPE_CUSTOM) return "a host on another block";
    }
    const std::string s = eden_debug_chunk_state();
    return s.find("\"stale\":0,") == std::string::npos || s.find("\"air_dirty\":0}") == std::string::npos ? s : "";
}

struct Look { std::string light, mesh; int frames; };
int g_east;            // how far east of the centre settle() holds the player
int g_relightFrames;   // frames the last settle() still had columns to re-light in
int settle() {
    int frames = 0;
    g_relightFrames = 0;
    for (int quiet = 0, k = 0; quiet < 8 && k < 6000; ++k) {
        eden_console_teleport(C + 0.5f + g_east, (float)(H - 2), C + 0.5f);
        const long r0 = g_f3.mesh_ne_n + g_f3.mesh_e_n;
        tick(1);
        const bool lit = light_relightPending() != 0;
        g_relightFrames += lit;
        if (g_f3.mesh_ne_n + g_f3.mesh_e_n == r0 && !lit && !lightingSweepPending()) { ++quiet; continue; }
        quiet = 0;
        frames = k + 1;
    }
    return frames;
}
Look look() {
    Look l;
    l.frames = settle();
    const std::string a = eden_debug_light_state(), m = eden_debug_mesh_checksum();
    l.light = a.substr(0, a.find(",\"bytes"));
    l.mesh = m.substr(m.find("\"vertices"));
    return l;
}
// What the window looks like lit and meshed from nothing.
Look fresh() {
    settle();
    light_storeClear();
    calculateLighting();
    terrain_requestWindowRemesh();
    return look();
}
std::string vs(const Look& a, const Look& b) { return a.light + a.mesh + " / " + b.light + b.mesh; }

// Blocks of every solid kind, painted, with holes. No liquids, lamps, doors or bedrock.
Clip mix(int nx, int nz, int ny, uint32_t seed) {
    static const int kinds[] = {TYPE_STONE, TYPE_DIRT, TYPE_LEAVES, TYPE_TREE, TYPE_WOOD, TYPE_GRASS, TYPE_BRICK, TYPE_ICE, TYPE_LADDER, TYPE_CLOUD, TYPE_WEAVE,
                                TYPE_VINE, TYPE_GLASS, TYPE_SHINGLE, TYPE_GOLDEN_CUBE, TYPE_FLOWER, TYPE_STEEL, TYPE_BLOCK_TNT, TYPE_ORE_SAND, TYPE_DARK_TILE};
    Rng r = {seed};
    Clip k;
    k.size(nx, nz, ny);
    for (size_t i = 0; i < k.cells(); ++i) {
        const int w = r(10);
        if (w < 4) continue;
        k.types[i] = (uint8_t)(w < 7 ? kinds[r(20)] : w < 8 ? TYPE_STONE_RAMP1 + r(32) : TYPE_BRICK);
        k.paints[i] = (uint8_t)(r(3) ? 0 : 1 + r(54));
    }
    return k;
}
void set(Clip& k, int x, int z, int y, int type, int paint = 0) { k.types[k.at(x, z, y)] = (uint8_t)type; k.paints[k.at(x, z, y)] = (uint8_t)paint; }
void door(Clip& k, int x, int z, int y, int bottom, int paint = 0) {
    set(k, x, z, y, bottom, paint);
    set(k, x, z, y + 1, bottom < TYPE_PORTAL1 ? TYPE_DOOR_TOP : TYPE_PORTAL_TOP, paint);
}
void host(Clip& k, int x, int z, int y, int n, Rng& r, int t1 = TYPE_STONE, int t2 = TYPE_GLASS) {
    Clip::Host h = {};
    h.at = k.at(x, z, y);
    sh_fill(h.h, n, 0, 0);
    for (int i = 0; i < h.h.count(); ++i) {
        h.h.cells[i] = (uint8_t)(i == 0 ? t1 : i == 1 ? 0 : r(3) ? t2 : t1);   // the first two differ, so it never collapses
        h.h.cells[h.h.count() + i] = (uint8_t)(h.h.cells[i] ? r(55) : 0);
    }
    if (n == 4) h.h.cells[sh_index(4, 0, 0, 1)] = 0;
    set(k, x, z, y, TYPE_CUSTOM);
    k.hosts.push_back(h);
    std::sort(k.hosts.begin(), k.hosts.end(), [](const Clip::Host& a, const Clip::Host& b) { return a.at < b.at; });
}
void hosts(Clip& k, uint32_t seed) {
    Rng r = {seed};
    for (int i = 0; i < 6; ++i) {
        const int x = r(k.nx), z = r(k.nz), y = r(k.ny);
        if (!k.hostAt(k.at(x, z, y))) host(k, x, z, y, i & 1 ? 4 : 2, r);
    }
}

void hang(Clip& k, int x, int z, int y, int face, int reads, const char* text) {
    Region::Hung<TrailerSign> s = {k.at(x, z, y), {}};
    s.rec.a = face; s.rec.b = 9; s.rec.c = reads;
    std::strncpy(s.rec.text, text, sizeof s.rec.text - 1);
    k.signs.insert(std::upper_bound(k.signs.begin(), k.signs.end(), s, [](const auto& a, const auto& b) { return a.at < b.at; }), s);
}
void command(Clip& k, int x, int z, int y, const char* script) {
    Region::Hung<TrailerCmd> c = {k.at(x, z, y), {}};
    c.rec.flags = 7;
    std::strncpy(c.rec.script, script, sizeof c.rec.script - 1);
    k.cmds.insert(std::upper_bound(k.cmds.begin(), k.cmds.end(), c, [](const auto& a, const auto& b) { return a.at < b.at; }), c);
}

// The clear block of air every section works in, on a chunk corner's far side in all four directions.
Box arena() { return {C - 24, C - 24, H - 28, 48, 48, 26}; }
void clear_arena() {
    Clip k;
    const Box a = arena();
    k.size(a.nx, a.nz, a.ny);
    Region::Result r;
    if (!put(a, k, Region::EXACT, nullptr, &r)) check(false, "the arena clears", why.c_str());
}
int orphans(const Box& b) {   // half doors and portals
    int n = 0;
    for (int x = b.x; x < b.x + b.nx; ++x)
        for (int z = b.z; z < b.z + b.nz; ++z)
            for (int y = b.y - 1; y <= b.y + b.ny; ++y) {
                const int t = at(x, z, y), up = at(x, z, y + 1), down = at(x, z, y - 1);
                n += t >= TYPE_DOOR1 && t <= TYPE_DOOR4 && up != TYPE_DOOR_TOP;
                n += t >= TYPE_PORTAL1 && t <= TYPE_PORTAL4 && up != TYPE_PORTAL_TOP;
                n += t == TYPE_DOOR_TOP && !(down >= TYPE_DOOR1 && down <= TYPE_DOOR4);
                n += t == TYPE_PORTAL_TOP && !(down >= TYPE_PORTAL1 && down <= TYPE_PORTAL4);
            }
    return n;
}

// ---- 1 ----------------------------------------------------------------------------------------------------------
// The type and paint at quarter-block position (x, z, y) of the clip.
void quarter(const Clip& k, int x, int z, int y, int* type, int* paint) {
    const int i = k.at(x / 4, z / 4, y / 4);
    *type = k.types[i]; *paint = k.paints[i];
    if (const SmallHost* h = k.hostAt(i)) {
        const int d = 4 / h->n, c = sh_index(h->n, x % 4 / d, z % 4 / d, y % 4 / d);
        *type = h->type(c); *paint = h->paint(c);
    }
}
int misplaced(const Clip& a, const Clip& b, int (*type)(int), void (*to)(int x, int z, int nx, int nz, int* a, int* b)) {
    int n = 0;
    for (int x = 0; x < 4 * a.nx; ++x)
        for (int z = 0; z < 4 * a.nz; ++z)
            for (int y = 0; y < 4 * a.ny; ++y) {
                int t, p, t2, p2, u, v;
                quarter(a, x, z, y, &t, &p);
                to(x, z, 4 * a.nx, 4 * a.nz, &u, &v);
                quarter(b, u, v, y, &t2, &p2);
                n += type(t) != t2 || p != p2;
            }
    return n;
}
void section_clips() {
    char d[200];
    Clip k = mix(7, 5, 9, 11);
    for (int i = 0; i < 128 && i < (int)k.cells(); ++i) k.types[i] = (uint8_t)(i == TYPE_CUSTOM ? 0 : i);
    hosts(k, 12);
    for (int i = 0; i < 12; ++i) hang(k, i % 7, i % 5, i % 9, i % 6, i % 4, i & 1 ? "odd" : "even");
    hang(k, 3, 3, 3, 1, 2, "a second on that block");
    command(k, 2, 4, 6, "say hi");
    Clip a = k;
    Region::turn(a);
    const int bad = misplaced(k, a, Region::turnType, [](int x, int z, int nx, int, int* u, int* v) { *u = z; *v = nx - 1 - x; });
    std::snprintf(d, sizeof d, "%d of %d quarter cells misplaced, size %dx%dx%d", bad, (int)k.cells() * 64, a.nx, a.nz, a.ny);
    check(!bad && a.nx == 5 && a.nz == 7 && a.ny == 9 && a.hosts.size() == k.hosts.size(), "a turn sends (x, z) to (z, nx-1-x), small blocks too", d);
    Region::turn(a); Region::turn(a); Region::turn(a);
    check(same(a, k), "four turns are the original", diff(a, k).c_str());
    a = k; Region::flip(a, true);
    const int bx = misplaced(k, a, [](int t) { return Region::flipType(t, true); }, [](int x, int z, int nx, int, int* u, int* v) { *u = nx - 1 - x; *v = z; });
    Region::flip(a, true);
    Clip b = k; Region::flip(b, false);
    const int bz = misplaced(k, b, [](int t) { return Region::flipType(t, false); }, [](int x, int z, int, int nz, int* u, int* v) { *u = x; *v = nz - 1 - z; });
    Clip c = b;
    Region::flip(b, false);
    std::snprintf(d, sizeof d, "%d and %d misplaced", bx, bz);
    check(!bx && !bz && same(a, k) && same(b, k), "a flip mirrors one side, and two are the original", d);
    Region::flip(c, true);
    a = k; Region::turn(a); Region::turn(a);
    check(same(a, c), "both flips are two turns", diff(a, c).c_str());
    const int pins[4][2] = {{24, 27}, {40, 43}, {66, 69}, {75, 78}};
    bool pinned = true, split = true;
    for (const auto& p : pins) pinned &= Region::turnType(p[0]) == p[1];
    for (int t = 0; t < 256; ++t)
        if (Region::turnType(t) != t || Region::flipType(t, true) != t || Region::flipType(t, false) != t) split &= !trait_smallCellAllowed(t);
    // A sign keeps its place among the blocks: sand in front of it, clay the way it reads.
    std::string lost;
    const auto dir = [](int d, int* x, int* z) { *x = d == 0 ? -1 : d == 2; *z = d == 1 ? -1 : d == 3; };   // 0 -x, 1 -z, 2 +x, 3 +z
    static const int kSide[6] = {0, 2, -1, -1, 1, 3};   // a sign's face as such a direction
    for (int how = 0; how < 3; ++how)
        for (const int face : {0, 1, 3, 4, 5})
            for (int reads = 0; reads < 4; ++reads) {
                Clip s;
                s.size(4, 3, 3);
                int x, z;
                dir(reads, &x, &z);
                set(s, 2 + x, 1 + z, 0, TYPE_BRICK);
                if (kSide[face] >= 0) { dir(kSide[face], &x, &z); set(s, 2 + x, 1 + z, 1, TYPE_SAND); }
                set(s, 2, 1, 1, TYPE_STONE);
                hang(s, 2, 1, 1, face, reads, "x");
                how ? Region::flip(s, how == 1) : Region::turn(s);
                const Region::Hung<TrailerSign>& now = s.signs[0];
                const int nx = now.at / s.ny / s.nz, nz = now.at / s.ny % s.nz;
                bool ok = s.types[now.at] == TYPE_STONE && now.rec.b == 9;
                dir(now.rec.c, &x, &z);
                ok &= s.types[s.at(nx + x, nz + z, 0)] == TYPE_BRICK;
                if (face == 3) ok &= now.rec.a == 3;
                else {
                    ok = ok && now.rec.a >= 0 && now.rec.a < 6 && kSide[now.rec.a] >= 0;
                    if (ok) { dir(kSide[now.rec.a], &x, &z); ok = s.types[s.at(nx + x, nz + z, 1)] == TYPE_SAND; }
                }
                if (!ok) lost += strf(" %d: %d %d;", how, face, reads);
            }
    Clip odd = block(TYPE_STONE);
    hang(odd, 0, 0, 0, -5, 9, "never written by the game");
    const Clip was = odd;
    Region::turn(odd); Region::flip(odd, true); Region::flip(odd, false);
    check(lost.empty() && same(odd, was), "a sign turns and flips with its block and what is round it", lost.c_str());
    check(pinned && split, "a turn takes 24 to 27, 40 to 43, 66 to 69, 75 to 78, as VuencEdit's; no small cell has a direction", "");
}

// ---- 2 ----------------------------------------------------------------------------------------------------------
void section_read_write() {
    char d[300];
    const int seam = C - C % T_SIZE + T_SIZE;   // where x (or z) wraps in blockarray
    const Box boxes[] = {{C - 3, C - 5, H - 20, 7, 9, 11}, {C, C, H - 32, 16, 16, 16}, {C - 17, C - 1, H - 27, 34, 2, 25}, {C + 5, C + 6, H - 1, 1, 1, 1},
                         {C - 40, C - 40, 1, 33, 20, H - 1}, {seam - 4, C - 9, H - 18, 9, 9, 17}, {C - 9, seam - 4, H - 18, 9, 9, 17}};
    uint32_t seed = 100;
    int n = 0;
    std::string bad;
    for (const Box& b : boxes) {
        const Clip was = grab(b), whole = grab({b.x - 1, b.z - 1, 0, b.nx + 2, b.nz + 2, H});
        Clip k = mix(b.nx, b.nz, b.ny, ++seed);
        if (b.nx * b.nz * b.ny > 100) hosts(k, seed);
        Region::Result r;
        const bool ok = put(b, k, 0, nullptr, &r);
        const Clip now = grab(b);
        if (!ok || !same(now, k)) bad += " box " + std::to_string(n) + ": " + why + diff(now, k);
        const std::string sick = insane();
        if (!sick.empty()) bad += " " + sick;
        int differ = 0;
        for (size_t i = 0; i < k.cells(); ++i) differ += k.types[i] != was.types[i] || k.paints[i] != was.paints[i];
        if (r.cells != differ) bad += " counted " + std::to_string(r.cells) + " of " + std::to_string(differ);
        if (!put(b, was, Region::EXACT) || !same(grab({b.x - 1, b.z - 1, 0, b.nx + 2, b.nz + 2, H}), whole)) bad += " box " + std::to_string(n) + " not put back";
        ++n;
    }
    std::snprintf(d, sizeof d, "%d boxes:%s", n, bad.c_str());
    check(bad.empty(), "read, write, read: the same cells, nothing beside them, and back again", d);

    // A write that changes a corner cell only: `changed` is that cell, and nothing else is marked to mesh.
    settle();
    const Box b = {C + 1, C + 1, H - 24, 8, 8, 8};
    Clip k = grab(b);
    set(k, 7, 7, 7, k.types[k.at(7, 7, 7)] == TYPE_BRICK ? TYPE_STONE : TYPE_BRICK, 3);
    const Clip was = grab(b);
    Region::Result r;
    const bool ok = put(b, k, Region::EXACT, nullptr, &r);
    const Box& c = r.changed;
    std::snprintf(d, sizeof d, "%d cells, at %d %d %d, %dx%dx%d", r.cells, c.x - b.x, c.z - b.z, c.y - b.y, c.nx, c.nz, c.ny);
    check(ok && r.cells == 1 && c.x == b.x + 7 && c.z == b.z + 7 && c.y == b.y + 7 && c.nx == 1 && c.nz == 1 && c.ny == 1, "the changed box is the cells that differ", d);
    put(b, was, Region::EXACT);
}

// ---- 3 ----------------------------------------------------------------------------------------------------------
const int DX[4] = {1, 0, -1, 0}, DZ[4] = {0, 1, 0, -1};   // isFaceSolid's four sides
// Which of the block's four sides are solid (bits as DX/DZ), asked from the cells beside it as the ramp code does.
int solid_sides(int x, int z, int y) {
    int m = 0;
    for (int i = 0; i < 4; ++i) m |= isFaceSolid(x + DX[i], z + DZ[i], y, (i + 2) & 3) << i;
    return m;
}
int door_side(int x, int z, int y) {
    Terrain::DoorPanel p;
    if (!T()->doorBlocks(x, z, y, &p)) return -1;
    return p.x0 > x ? 1 : p.x1 < x + 1 ? 4 : p.z0 > z ? 2 : p.z1 < z + 1 ? 8 : -1;
}
// The side you come out of when you walk into the other portal of its colour.
int portal_side(int x, int z, int y) {
    const float yaw = World::getWorld->player->yaw;
    const Vector2 v = T()->portals->enterPortal(x + 12, y + 1, z, MakeVector(1, 0, 0));
    World::getWorld->player->yaw = yaw;
    return v.x2 > 0.5f ? 1 : v.x2 < -0.5f ? 4 : v.z2 > 0.5f ? 2 : v.z2 < -0.5f ? 8 : -1;
}
int mapped(int sides, int op) {   // op 0 turn, 1 flip x, 2 flip z, on directions
    int m = 0;
    for (int i = 0; i < 4; ++i) {
        if (!(sides >> i & 1)) continue;
        const int x = op == 0 ? DZ[i] : op == 1 ? -DX[i] : DX[i], z = op == 0 ? -DX[i] : op == 2 ? -DZ[i] : DZ[i];
        for (int j = 0; j < 4; ++j) if (DX[j] == x && DZ[j] == z) m |= 1 << j;
    }
    return m;
}
void section_geometry() {
    clear_arena();
    const Box b = {C - 6, C + 3, H - 20, 1, 1, 2};
    std::string bad;
    int tried = 0;
    const auto apply = [](Clip& k, int op) { if (op == 0) Region::turn(k); else Region::flip(k, op == 1); };
    const auto see = [&](int t, const Clip& k) {
        put(b, k);
        if (t < TYPE_DOOR1) return solid_sides(b.x, b.z, b.y);
        if (t < TYPE_PORTAL1) return door_side(b.x, b.z, b.y);
        settle();   // a portal registers when its chunk meshes
        return portal_side(b.x, b.z, b.y);
    };
    Clip mate;
    mate.size(1, 1, 2);
    door(mate, 0, 0, 0, TYPE_PORTAL1, 7);
    put({b.x + 12, b.z, b.y, 1, 1, 2}, mate);
    for (int t = TYPE_STONE_RAMP1; t <= TYPE_PORTAL4; ++t) {
        if (Region::turnType(t) == t) continue;
        Clip k;
        k.size(1, 1, 2);
        if (t < TYPE_DOOR1) set(k, 0, 0, 0, t); else door(k, 0, 0, 0, t, 7);
        const int was = see(t, k);
        const int wants = t < TYPE_STONE_SIDE1 || t >= TYPE_DOOR1 ? 1 : 2;   // solid sides: one, or a corner piece's two
        if (was <= 0 || __builtin_popcount((unsigned)was) != wants) bad += " " + std::to_string(t) + " has sides " + std::to_string(was);
        for (int op = 0; op < 3; ++op) {
            Clip q = k;
            apply(q, op);
            const int now = see(t, q);
            ++tried;
            if (now != mapped(was, op)) bad += " " + std::to_string(t) + " op " + std::to_string(op) + ": " + std::to_string(was) + " to " + std::to_string(now);
        }
    }
    const std::string d = std::to_string(tried) + " tried;" + bad;
    check(tried == 40 * 3 && bad.empty(), "turned and flipped ramps, corner pieces, doors and portals face where the engine has them", d.c_str());
}

// ---- 4 ----------------------------------------------------------------------------------------------------------
void section_mesh() {
    clear_arena();
    const Box b = {C - 13, C - 7, H - 25, 27, 22, 21};
    Clip k = mix(b.nx, b.nz, b.ny, 41);
    for (int i = 0; i < 4; ++i) { door(k, 3 * i, 2, 3 + i, TYPE_DOOR1 + i, i); door(k, 3 * i, 5, 2 + i, TYPE_PORTAL1 + i, 5); }
    Region::tidy(k);
    const Clip was = grab(b);
    const Look base = look();
    bool ok = put(b, k);
    const Look bulk = look();
    ok &= put(b, was, Region::EXACT);
    const Look undone = look();
    for (int x = 0; x < b.nx; ++x)
        for (int z = 0; z < b.nz; ++z)
            for (int y = 0; y < b.ny; ++y) {
                const int i = k.at(x, z, y);
                if (k.types[i]) cell(b.x + x, b.z + z, b.y + y, k.types[i], k.paints[i]);
            }
    const Look cells = look();
    const bool equal = same(grab(b), k);
    const Look full = fresh();
    check(ok && equal && bulk.mesh == cells.mesh && bulk.mesh != base.mesh, "the mesh is the one the same edit makes block by block", vs(bulk, cells).c_str());
    check(bulk.mesh == full.mesh, "every chunk an edit touches is meshed again", vs(bulk, full).c_str());
    check(undone.mesh == base.mesh && undone.light == base.light, "and writing the old blocks back gives the old mesh", vs(undone, base).c_str());
}
void section_light(int mode) {
    char d[400];
    clear_arena();
    light_forceProfile(mode);
    const int lamps = mode == LIGHT_MODE_NEWDAWN ? 400 : 40;   // New Dawn's are far too many for one frame
    const Box b = {C - 10, C - 6, H - 24, 24, 19, 18};
    // lamps beside the box that stay, so light overlaps
    for (int i = 0; i < 3; ++i) cell(b.x - 2 + 13 * i, b.z - 2, b.y + 4 * i, TYPE_LIGHTBOX, 3 + 9 * i);
    const Clip was = grab(b);
    const Look base = fresh();
    std::string bad;
    int slices = 0;
    Look last = base;
    for (int round = 0; round < 3; ++round) {
        Clip k = mix(b.nx, b.nz, b.ny, 70 + (uint32_t)round);
        Rng r = {90 + (uint32_t)round};
        for (int i = 0; i < lamps; ++i) set(k, r(b.nx), r(b.nz), r(b.ny), TYPE_LIGHTBOX, r(55));   // over the last round's: in, out and repainted
        if (!put(b, k)) bad += why;
        if (round == 2) g_east = 3 * CHUNK_SIZE;   // columns land and leave while lamps are still to be lit
        const Look now = look();
        slices = std::max(slices, g_relightFrames);
        const Look want = fresh();
        if (now.light != want.light) bad += " round " + std::to_string(round) + " light " + now.light + " not " + want.light;
        else if (now.mesh != want.mesh) bad += " round " + std::to_string(round) + " mesh " + now.mesh + " not " + want.mesh;
        if (now.light == last.light) bad += " no lamp moved";
        last = now;
    }
    put(b, was, Region::EXACT);
    g_east = 0;
    const Look back = look();
    if (back.light != base.light || back.mesh != base.mesh) bad += " put back: " + vs(back, base);
    if (mode == LIGHT_MODE_NEWDAWN && slices < 2) bad += " the re-light was not spread over frames";
    std::snprintf(d, sizeof d, "%s, %d frames left to re-light after the first:", mode == LIGHT_MODE_NEWDAWN ? "New Dawn" : "Legacy", slices);
    check(bad.empty(), "after a write that moves lamps, light and mesh are a fresh sweep's", (d + bad).c_str());
    light_forceProfile(LIGHT_MODE_LEGACY);
    clear_arena();
    fresh();
}

// ---- 5 ----------------------------------------------------------------------------------------------------------
void section_halves() {
    char d[300];
    clear_arena();
    const int X = C + 2, Z = C - 9, Y = H - 17;   // Y's top half is in the next chunk up (H - 16)
    for (int kind = 0; kind < 2; ++kind) {
        const int bottom = kind ? TYPE_PORTAL2 : TYPE_DOOR2, top = kind ? TYPE_PORTAL_TOP : TYPE_DOOR_TOP;
        const char* what = kind ? "portal" : "door";
        const auto stand = [&] { cell(X, Z, Y, bottom, 5); cell(X, Z, Y + 1, top, 5); settle(); };
        const auto air = [&] { return at(X, Z, Y) == 0 && at(X, Z, Y + 1) == 0 && getColorc(X, Z, Y) == 0 && getColorc(X, Z, Y + 1) == 0; };
        Region::Result r;
        stand();
        const bool had = !kind || T()->portals->hasPortalAt(X, Y + 1, Z);
        bool ok = had && put({X, Z, Y, 1, 1, 1}, block(TYPE_NONE), 0, nullptr, &r) && air() && r.changed.y == Y && r.changed.ny == 2 && r.cells == 2;
        std::snprintf(d, sizeof d, "%s, bottom: known %d, left %d %d, changed y %+d n %d", what, had, at(X, Z, Y), at(X, Z, Y + 1), r.changed.y - Y, r.changed.ny);
        ok &= !T()->portals->hasPortalAt(X, Y + 1, Z);
        check(ok, "a box that takes the bottom half takes the top one", d);
        stand();
        ok = put({X, Z, Y + 1, 1, 1, 1}, block(TYPE_BRICK), 0, nullptr, &r) && at(X, Z, Y) == 0 && at(X, Z, Y + 1) == TYPE_BRICK && r.changed.y == Y && r.changed.ny == 2 &&
             !T()->portals->hasPortalAt(X, Y + 1, Z);
        std::snprintf(d, sizeof d, "%s, top: left %d %d, changed y %+d n %d", what, at(X, Z, Y), at(X, Z, Y + 1), r.changed.y - Y, r.changed.ny);
        check(ok, "and the other way round", d);
        cell(X, Z, Y + 1, TYPE_NONE);
        stand();
        const Clip copy = grab({X, Z, Y + 1, 1, 1, 1}, 0), exact = grab({X, Z, Y + 1, 1, 1, 1});
        check(copy.types[0] == 0 && copy.paints[0] == 0 && exact.types[0] == top && exact.paints[0] == 5, "a copy leaves half a door out, an exact read does not", what);
        // turned where it stands: still whole, and only its bottom differs
        Clip k = grab({X, Z, Y, 1, 1, 2}, 0);
        Region::turn(k);
        ok = put({X, Z, Y, 1, 1, 2}, k, 0, nullptr, &r) && at(X, Z, Y) == Region::turnType(bottom) && at(X, Z, Y + 1) == top && r.cells == 1;
        settle();
        ok &= !kind || T()->portals->hasPortalAt(X, Y + 1, Z);
        check(ok, "a door or portal turned in place stays whole", what);
        cell(X, Z, Y, TYPE_NONE);
        // a mask that lets one half through
        cell(X, Z, Y + 1, TYPE_STONE);
        const uint8_t mask[2] = {1, 0};
        ok = put({X, Z, Y, 1, 1, 2}, k, 0, mask, &r) && at(X, Z, Y) == 0 && at(X, Z, Y + 1) == TYPE_STONE;
        check(ok, "half a door that the mask lets through is not left standing", what);
        cell(X, Z, Y + 1, TYPE_NONE);
    }
    // Many doors, many overlapping writes, random masks.
    Rng r = {555};
    int left = 0, worst = 0;
    for (int i = 0; i < 60; ++i) {
        const Box b = {C - 14 + r(10), C - 14 + r(10), H - 24 + r(8), 8, 8, 9};
        Clip k;
        k.size(b.nx, b.nz, b.ny);
        for (int j = 0; j < 260; ++j) {
            const int x = r(8), z = r(8), y = r(9);
            if (y < 8 && r(4)) door(k, x, z, y, (r(2) ? TYPE_DOOR1 : TYPE_PORTAL1) + r(4), r(5));
            else set(k, x, z, y, r(2) ? TYPE_STONE : TYPE_NONE);
        }
        Region::tidy(k);
        std::vector<uint8_t> mask(k.cells());
        for (uint8_t& m : mask) m = r(3) != 0;
        if (!put(b, k, r(2) ? Region::SKIP_AIR : 0, r(2) ? mask.data() : nullptr)) ++left;
        const int n = orphans(arena());
        left += n; worst = std::max(worst, n);
    }
    std::snprintf(d, sizeof d, "60 writes, %d halves left, %d at once", left, worst);
    check(!left, "no write leaves half a door or portal", d);
    settle();
    int missing = 0, ghosts = 0, buried = 0;
    const Box a = arena();
    for (int x = a.x; x < a.x + a.nx; ++x)
        for (int z = a.z; z < a.z + a.nz; ++z)
            for (int y = a.y; y < a.y + a.ny; ++y) {
                const bool is = at(x, z, y) == TYPE_PORTAL_TOP, known = T()->portals->hasPortalAt(x, y, z);
                ghosts += known && !is;
                if (!is || known) continue;
                // the mesher registers a portal by a visible face of its top: one walled in on all sides has none
                bool open = !at(x, z, y + 1);
                for (int i = 0; i < 4; ++i) open |= !at(x + DX[i], z + DZ[i], y);
                ++(open ? missing : buried);
            }
    std::snprintf(d, sizeof d, "%d portals unknown (and %d walled in), %d known where none is", missing, buried, ghosts);
    check(!missing && !ghosts, "the portal list is the portals in the world", d);
}
void section_cells() {
    char d[300];
    clear_arena();
    // bedrock: the world's stays, the clip's is not written, SKIP_AIR
    const int bx = C + 9, bz = C + 9;
    int floor0 = 0;
    for (int x = 0; x < 4; ++x) for (int z = 0; z < 4; ++z) floor0 += at(bx + x, bz + z, 0) == TYPE_BEDROCK;
    const Box low = {bx, bz, 0, 4, 4, 4};
    const Clip was = grab(low);
    Clip k;
    k.size(4, 4, 4);
    bool ok = put(low, k);
    int floor1 = 0, above = 0;
    for (int x = 0; x < 4; ++x) for (int z = 0; z < 4; ++z) { floor1 += at(bx + x, bz + z, 0) == TYPE_BEDROCK; above += at(bx + x, bz + z, 1) != 0; }
    put(low, was, Region::EXACT);
    ok &= same(grab(low), was);
    const Box hi = {bx, bz, H - 20, 4, 4, 4};
    for (int i = 0; i < 64; ++i) k.types[i] = TYPE_BEDROCK;
    cell(bx, bz, H - 20, TYPE_WOOD, 4);
    ok &= put(hi, k) && at(bx, bz, H - 20) == TYPE_WOOD && at(bx + 1, bz, H - 20) == 0;
    std::snprintf(d, sizeof d, "%d bedrock cells, %d after a clear, %d not cleared above", floor0, floor1, above);
    check(ok && floor0 == 16 && floor1 == 16 && !above, "bedrock is neither overwritten nor written", d);
    k.size(4, 4, 4);
    set(k, 1, 0, 0, TYPE_BRICK, 6);
    ok = put(hi, k, Region::SKIP_AIR) && at(bx, bz, H - 20) == TYPE_WOOD && getColorc(bx, bz, H - 20) == 4 && at(bx + 1, bz, H - 20) == TYPE_BRICK && getColorc(bx + 1, bz, H - 20) == 6;
    ok &= put(hi, k) && at(bx, bz, H - 20) == 0 && getColorc(bx, bz, H - 20) == 0;
    check(ok, "SKIP_AIR leaves what the clip's air would clear", "");

    // fire: out where the box writes, whether or not the block changes; still burning beside it
    clear_arena();
    const Box f = {C - 8, C - 8, H - 20, 6, 6, 3};
    Clip wood;
    wood.size(f.nx, f.nz, f.ny);
    std::fill(wood.types.begin(), wood.types.end(), (uint8_t)TYPE_WOOD);
    put(f, wood);
    const int fx = f.x + 20;
    cell(fx, f.z, f.y, TYPE_WOOD);
    const int nburn = T()->nburn;
    for (int i = 0; i < 4; ++i) T()->burnBlock(f.x + i, f.z + 1, f.y + 1, false);
    T()->burnBlock(fx, f.z, f.y, false);
    set(wood, 0, 1, 1, TYPE_NONE);
    const bool lit = T()->nburn == nburn + 5;
    ok = put(f, wood);
    int burning = 0;
    for (int i = 0; i < 4; ++i) burning += isOnFire(f.x + i, f.z + 1, f.y + 1);
    const bool beside = isOnFire(fx, f.z, f.y);
    tick(500);   // a wood fire is 6 s
    std::snprintf(d, sizeof d, "lit %d, %d still burning in the box, beside it %d; later: %s, beside it %d", lit, burning, beside, diff(grab(f), wood).c_str(), at(fx, f.z, f.y));
    check(ok && lit && !burning && beside && T()->nburn == nburn && same(grab(f), wood) && at(fx, f.z, f.y) == 0, "a write puts out the fires in its box, and their blocks stay", d);

    // water: what was running in the box is forgotten, what is written stays put
    clear_arena();
    const Box w = {C - 8, C - 8, H - 20, 6, 6, 6};
    const auto nodes = [&] {
        int n = 0;
        T()->liquids->dropAt([&](int x, int z, int y) { n += x >= w.x && x < w.x + 6 && z >= w.z && z < w.z + 6 && y >= w.y && y < w.y + 6; return false; });
        return n;
    };
    cell(w.x + 2, w.z + 2, w.y + 4, TYPE_WATER);
    cell(w.x + 3, w.z + 2, w.y + 4, TYPE_LAVA);
    cell(w.x + 3, w.z + 2, w.y + 4, TYPE_STONE);   // the node of a source taken away
    cell(w.x + 24, w.z, w.y, TYPE_WATER);
    const int before = nodes();
    Clip wet;
    wet.size(6, 6, 6);
    set(wet, 1, 1, 5, TYPE_WATER, 9); set(wet, 4, 4, 3, TYPE_LAVA); set(wet, 3, 1, 2, TYPE_WATER2);
    ok = put(w, wet);
    const int after = nodes();
    tick(120);
    const bool ran = blockinfo[at(w.x + 24, w.z, w.y - 1)] & IS_WATER;
    std::snprintf(d, sizeof d, "%d nodes, then %d; 2 s later: %s; the water beside it ran %d", before, after, diff(grab(w), wet).c_str(), ran);
    check(ok && before >= 3 && !after && ran && same(grab(w), wet), "liquids stay as written, and those that ran in the box stop", d);
    T()->liquids->clearLiquids();

    // an open door written over by one like it is shut
    clear_arena();
    const int X = C + 4, Z = C + 4, Y = H - 12;
    cell(X, Z, Y, TYPE_DOOR1); cell(X, Z, Y + 1, TYPE_DOOR_TOP);
    cell(X + 3, Z, Y, TYPE_DOOR1); cell(X + 3, Z, Y + 1, TYPE_DOOR_TOP);
    const bool opened = T()->toggleDoor(X, Z, Y) && T()->toggleDoor(X + 3, Z, Y);
    ok = put({X, Z, Y + 1, 1, 1, 1}, grab({X, Z, Y + 1, 1, 1, 1}), Region::EXACT);
    check(opened && ok && !T()->doorIsOpen(X, Z, Y) && T()->doorIsOpen(X + 3, Z, Y), "an open door in the box is shut, one beside it stays open", "");
}

// ---- 6 ----------------------------------------------------------------------------------------------------------
void section_trailer() {
    char d[300];
    clear_arena();
    const Box b = {C + 1, C + 1, H - 20, 4, 4, 4};
    WorldTrailer* t = trailer();
    const size_t s0 = t->signCount(), c0 = t->cmdCount();
    const auto pos = [&](int x, int z, int y) { return TrailerPos::fromTerrainArgs(b.x + x, b.z + z, b.y + y); };
    const auto dress = [&] {
        cell(b.x, b.z, b.y, TYPE_STONE); cell(b.x + 1, b.z, b.y, TYPE_STONE); cell(b.x + 9, b.z, b.y, TYPE_STONE);
        cell(b.x + 2, b.z, b.y, TYPE_STEEL); cell(b.x + 3, b.z, b.y, TYPE_STEEL);
        cell(b.x, b.z, b.y + 3, TYPE_DOOR1); cell(b.x, b.z, b.y + 4, TYPE_DOOR_TOP);   // its top is above the box
        t->addSign(pos(0, 0, 0), 3, 5, 0, "goes with its block");
        t->addSign(pos(0, 0, 0), 1, 5, 0, "so does this");
        t->addSign(pos(1, 0, 0), 3, 5, 0, "stays: the block is replaced");
        t->addSign(pos(9, 0, 0), 3, 5, 0, "beside the box");
        t->addSign(pos(0, 0, 4), 3, 5, 0, "on the door's top");
        t->addCmd(pos(2, 0, 0), "stays");
        t->addCmd(pos(3, 0, 0), "goes");
    };
    dress();
    Clip k = grab(b, 0);
    const bool counted = k.signs.size() == 3 && k.cmds.size() == 2 && !std::strcmp(k.signs[0].rec.text, "goes with its block") && !k.signs[0].rec.x && grab(b).signs.empty();
    k.size(4, 4, 4);
    set(k, 1, 0, 0, TYPE_BRICK); set(k, 2, 0, 0, TYPE_STEEL, 8); set(k, 3, 0, 0, TYPE_STONE);
    Region::Result r;
    const bool ok = put(b, k, Region::EXACT, nullptr, &r);
    const bool gone = t->signsOn(pos(0, 0, 0)).empty() && t->signsOn(pos(0, 0, 4)).empty() && t->findCmd(pos(3, 0, 0)) < 0;
    const bool kept = t->signsOn(pos(1, 0, 0)).size() == 1 && t->signsOn(pos(9, 0, 0)).size() == 1 && t->findCmd(pos(2, 0, 0)) >= 0;
    bool listed = r.signs.size() == 3 && r.cmds.size() == 1 && !std::strcmp(r.cmds[0].rec.script, "goes");
    for (const auto& s : r.signs) listed &= !std::strcmp(s.rec.text, "goes with its block") || !std::strcmp(s.rec.text, "so does this") || !std::strcmp(s.rec.text, "on the door's top");
    std::snprintf(d, sizeof d, "counted %d, gone %d, kept %d, returned %d signs and %d command blocks", counted, gone, kept, (int)r.signs.size(), (int)r.cmds.size());
    check(ok && counted && gone && kept && listed && t->dirty(), "signs and command blocks go with their block, and the write says which", d);
    clear_arena();
    check(t->signCount() == s0 && t->cmdCount() == c0, "and a clear takes the rest", "");
}
void section_small() {
    char d[300];
    clear_arena();
    // 256 in one chunk, refused or not
    const Box b = {C, C, H - 32, 16, 16, 16};
    Clip k;
    k.size(16, 16, 16);
    Rng r = {77};
    std::vector<Clip::Host> hs;
    for (int i = 0; i < 256; ++i) {
        Clip one;
        one.size(16, 16, 16);
        host(one, i >> 4, i & 15, 3, i & 1 ? 4 : 2, r);
        hs.push_back(one.hosts[0]);
        set(k, i >> 4, i & 15, 3, TYPE_CUSTOM);
    }
    std::sort(hs.begin(), hs.end(), [](const Clip::Host& a, const Clip::Host& c) { return a.at < c.at; });
    k.hosts = hs;
    const Clip was = grab(b);
    bool ok = put(b, k) && same(grab(b), k);
    check(ok, "256 small-block voxels in one chunk are written", why.c_str());
    Clip one;
    one.size(1, 1, 1);
    host(one, 0, 0, 0, 4, r);
    settle();
    const uint64_t sum = world_sum();
    const bool refused = !put({C + 4, C + 4, b.y + 9, 1, 1, 1}, one) && !why.empty();
    const std::string said = why;
    const bool untouched = world_sum() == sum;
    ok = put({C + 4, C + 4, b.y + 3, 1, 1, 1}, one) && same(grab({C + 4, C + 4, b.y + 3, 1, 1, 1}), one);
    std::snprintf(d, sizeof d, "refused %d (%s), untouched %d, replacing one %d", refused, said.c_str(), untouched, ok);
    check(refused && untouched && ok, "a 257th is refused; one in place of another is not", d);
    put(b, was, Region::EXACT);
    const TerrainChunk* ch = chunkTablec[threeToOne(C / CHUNK_SIZE, b.y / CHUNK_SIZE, C / CHUNK_SIZE)];
    check(ch->hosts.empty() && same(grab(b), was), "writing over small blocks frees their cells", "");
    // turned, over a chunk border
    Clip m = mix(9, 6, 7, 31);
    hosts(m, 32);
    Clip q = m;
    Region::turn(q);
    ok = put({C - 4, C - 5, H - 19, 6, 9, 7}, q) && same(grab({C - 4, C - 5, H - 19, 6, 9, 7}), q);
    Clip bare;
    bare.size(1, 1, 1);
    set(bare, 0, 0, 0, TYPE_CUSTOM);
    cell(C + 9, C + 9, H - 9, TYPE_WOOD);
    ok &= put({C + 9, C + 9, H - 9, 1, 1, 1}, bare) && at(C + 9, C + 9, H - 9) == 0;
    check(ok && insane().empty(), "turned small blocks land whole; an 80 without cells is air", (why + insane()).c_str());
}
const char *kModA = "emod:region_a", *kModB = "emod:region_b";
// Carried from the first world to the second: A and B, bare and in a small block.
Clip mod_clip() {
    Clip k;
    k.size(4, 1, 1);
    set(k, 0, 0, 0, BlockRegistry::acquire(kModA, &why), 3);
    set(k, 1, 0, 0, BlockRegistry::acquire(kModB, &why), 3);
    Rng r = {5};
    host(k, 2, 0, 0, 2, r, BlockRegistry::idOf(kModA), BlockRegistry::idOf(kModB));
    host(k, 3, 0, 0, 2, r, BlockRegistry::idOf(kModB), BlockRegistry::idOf(kModB));
    return k;
}
void section_mods(Clip* carried) {
    char d[400];
    clear_arena();
    const Box b = {C - 2, C - 2, H - 20, 4, 1, 1};
    if (carried->types.empty()) {   // the first world: B is 128, A 129
        BlockRegistry::acquire(kModB, &why);
        const Clip k = mod_clip();
        bool ok = put(b, k, Region::EXACT) && same(grab(b), k);
        *carried = grab(b, 0);
        ok &= carried->names.size() == 2 && carried->names[0].name == kModB && carried->names[1].name == kModA && carried->names[0].standType == TYPE_TNT;
        ok &= put({b.x, b.z, b.y + 3, 4, 1, 1}, *carried) && same(grab({b.x, b.z, b.y + 3, 4, 1, 1}), k);
        std::snprintf(d, sizeof d, "ids %d and %d, %d names %s", BlockRegistry::idOf(kModA), BlockRegistry::idOf(kModB), (int)carried->names.size(), why.c_str());
        check(ok && BlockRegistry::idOf(kModB) == 128 && BlockRegistry::idOf(kModA) == 129, "a copy of mod blocks carries their names, and pastes as itself", d);
        return;
    }
    // the second: A gets 128, B's pack is gone, and its stand-in (TNT) cannot be a small cell
    Region::Result r;
    const bool ok = put(b, *carried, 0, nullptr, &r);
    const int id = BlockRegistry::idOf(kModA);
    const Clip now = grab(b);
    const SmallHost *h = now.hostAt(2), *from = carried->hostAt(2);
    bool cells = h && from && h->n == 2;
    for (int i = 0; cells && i < 8; ++i) {
        const int was = from->type(i), want = was == 129 ? id : was == 128 ? TYPE_STONE : 0;
        cells = h->type(i) == want && h->paint(i) == (was == 128 ? 4 : from->paint(i));
    }
    std::snprintf(d, sizeof d, "A is %d; cells %d/%d %d/%d %d %d, %d stand-ins", id, now.types[0], now.paints[0], now.types[1], now.paints[1], now.types[2], now.types[3], r.standIns);
    check(ok && id == 128 && now.types[0] == 128 && now.paints[0] == 3 && now.types[1] == TYPE_TNT && now.paints[1] == 4 && cells && now.types[3] == TYPE_CUSTOM && r.standIns == 3,
          "in another world a mod block gets that world's number, or its stand-in", d);
}

// ---- 7 ----------------------------------------------------------------------------------------------------------
void section_undo() {
    char d[300];
    clear_arena();
    const Box b = {C - 7, C - 7, H - 24, 14, 13, 12}, a = arena();
    Clip first = mix(b.nx, b.nz, b.ny, 201);
    hosts(first, 202);
    door(first, 4, 4, 11 - 1, TYPE_DOOR3, 2);
    Region::tidy(first);
    put(b, first);
    cell(b.x + 6, b.z + 6, b.y + 11, TYPE_DOOR4); cell(b.x + 6, b.z + 6, b.y + 12, TYPE_DOOR_TOP);   // half in the box
    const Clip whole = grab(a);
    // the edit, and the box it says it changed
    Clip k = mix(b.nx, b.nz, b.ny, 203);
    hosts(k, 204);
    const Box wide = {b.x, b.z, b.y - 1, b.nx, b.nz, b.ny + 2};
    const Clip before = grab(wide);
    Region::Result r;
    bool ok = put(b, k, Region::SKIP_AIR, nullptr, &r);
    const Clip after = grab(wide);
    // since then, by hand
    const int hx = b.x + 3, hz = b.z + 3, hy = b.y + 5;
    cell(hx, hz, hy, at(hx, hz, hy) == TYPE_STEEL ? TYPE_BRICK : TYPE_STEEL, 12);
    const int handType = at(hx, hz, hy);
    const Clip now = grab(wide);
    std::vector<uint8_t> mask(before.cells());
    for (size_t i = 0; i < mask.size(); ++i) {
        const SmallHost *p = after.hostAt((int)i), *q = now.hostAt((int)i);
        mask[i] = after.types[i] == now.types[i] && after.paints[i] == now.paints[i] && (!p || (q && !std::memcmp(p->cells, q->cells, (size_t)2 * p->count())));
    }
    ok &= put(wide, before, Region::EXACT, mask.data());
    const bool hand = at(hx, hz, hy) == handType && getColorc(hx, hz, hy) == 12;
    const Clip old = grab({hx, hz, hy, 1, 1, 1});
    Clip back = before;
    const int o = back.at(hx - wide.x, hz - wide.z, hy - wide.y);
    back.hosts.erase(std::remove_if(back.hosts.begin(), back.hosts.end(), [&](const Clip::Host& h) { return h.at == o; }), back.hosts.end());
    back.types[o] = old.types[0]; back.paints[o] = old.paints[0];
    const Clip got = grab(wide);
    std::snprintf(d, sizeof d, "changed %dx%dx%d, the hand edit kept %d, %s", r.changed.nx, r.changed.nz, r.changed.ny, hand, diff(got, back).c_str());
    check(ok && hand && same(got, back), "an undo with a mask puts back every cell but the one changed since", d);
    ok = put(wide, before, Region::EXACT);
    check(ok && same(grab(a), whole) && insane().empty(), "and without one, all of them", diff(grab(a), whole).c_str());
}
// ---- 8 ----------------------------------------------------------------------------------------------------------
bool edit(const Box& b, const Clip& k, int flags = 0, const uint8_t* mask = nullptr) {
    why.clear();
    return RegionUndo::edit(b.x, b.z, b.y, k, flags, mask, nullptr, &why);
}
RegionUndo::Did back(bool redo = false, RegionUndo::Outcome* o = nullptr) { why.clear(); return RegionUndo::step(redo, o, &why); }
Clip air(const Box& b) { Clip k; k.size(b.nx, b.nz, b.ny); return k; }
struct State { Clip cells; std::vector<uint8_t> trailer; };
State state() { return {grab(arena()), trailer()->rebuild()}; }
bool same(const State& a, const State& b) { return same(a.cells, b.cells) && a.trailer == b.trailer; }

// What a copy brings: its signs and command blocks in place of those on the cells it writes.
void section_records() {
    char d[400];
    using namespace RegionUndo;
    clear_arena();
    reset();
    WorldTrailer* t = trailer();
    const Box b = {C - 3, C - 2, H - 20, 4, 3, 3};   // over a chunk corner
    const auto pos = [](const Box& q, int x, int z, int y) { return TrailerPos::fromTerrainArgs(q.x + x, q.z + z, q.y + y); };
    const auto text = [&](const Box& q, int x, int z, int y, int face) { const int i = t->findSign(pos(q, x, z, y), face); return std::string(i < 0 ? "-" : t->sign((size_t)i).text); };
    const auto script = [&](const Box& q, int x, int z, int y) { const int i = t->findCmd(pos(q, x, z, y)); return std::string(i < 0 ? "-" : t->cmd((size_t)i).script); };
    const auto show = [&](const Region::Result& r) {
        std::snprintf(d, sizeof d, "%d cells, gone %d and %d, new %d and %d, left %d and %d; %s", r.cells, (int)r.signs.size(), (int)r.cmds.size(), (int)r.newSigns.size(),
                      (int)r.newCmds.size(), r.leftSigns, r.leftCmds, why.c_str());
        return d;
    };
    Clip k;
    k.size(4, 3, 3);
    set(k, 0, 0, 0, TYPE_BRICK); set(k, 1, 0, 0, TYPE_STEEL); set(k, 2, 1, 1, TYPE_WOOD); set(k, 3, 2, 2, TYPE_STONE);
    hang(k, 0, 0, 0, 0, 0, "west"); hang(k, 0, 0, 0, 3, 1, "top"); hang(k, 2, 1, 1, 5, 3, "south");
    command(k, 1, 0, 0, "say copied");
    hang(k, 1, 1, 1, 3, 0, "on air: never placed");

    // where there was something
    for (int x = 0; x < 4; ++x) cell(b.x + x, b.z, b.y, x == 1 ? TYPE_STEEL : TYPE_GLASS);
    cell(b.x + 1, b.z + 1, b.y + 1, TYPE_GLASS);
    t->addSign(pos(b, 0, 0, 0), 3, 5, 0, "old top"); t->addSign(pos(b, 0, 0, 0), 1, 5, 0, "old east");
    t->addSign(pos(b, 1, 1, 1), 3, 5, 0, "under the copy's air");
    t->addSign(pos(b, 4, 0, 0), 3, 5, 0, "beside it");
    t->addCmd(pos(b, 1, 0, 0), "say old");
    CmdTool::setRunning(pos(b, 1, 0, 0), true);
    const State start = state();
    Region::Result r;
    bool ok = RegionUndo::edit(b.x, b.z, b.y, k, Region::SKIP_AIR, nullptr, &r, &why);
    ok &= text(b, 0, 0, 0, 0) == "west" && text(b, 0, 0, 0, 3) == "top" && text(b, 0, 0, 0, 1) == "-" && text(b, 2, 1, 1, 5) == "south" && script(b, 1, 0, 0) == "say copied" &&
          text(b, 1, 1, 1, 3) == "under the copy's air" && r.newSigns.size() == 3 && r.newCmds.size() == 1 && r.signs.size() == 2 && r.cmds.size() == 1 && !r.leftSigns && !r.leftCmds &&
          t->cmd((size_t)t->findCmd(pos(b, 1, 0, 0))).flags == 7 && !CmdTool::running(pos(b, 1, 0, 0));
    check(ok, "a paste brings its signs and command blocks in place of those on the blocks it writes; the rest stay", show(r));
    const State pasted = state();
    ok = back() == DONE && same(state(), start);
    ok &= back(true) == DONE && same(state(), pasted) && back() == DONE && same(state(), start);
    check(ok, "undone and redone, the signs and command blocks are byte for byte what they were", (diff(state().cells, start.cells) + why).c_str());
    ok = RegionUndo::edit(b.x, b.z, b.y, k, 0, nullptr, &r, &why) && text(b, 1, 1, 1, 3) == "-" && r.signs.size() == 3 && text({b.x + 4, b.z, b.y, 1, 1, 1}, 0, 0, 0, 3) == "beside it";
    check(ok, "with its air, the copy takes the sign there too", show(r));

    // over itself; and only a sign is different
    Clip copy = grab(b, 0);
    Clip bare = k;
    std::erase_if(bare.signs, [&](const auto& s) { return !bare.types[(size_t)s.at]; });   // the one on air
    reset();
    const State now = state();
    ok = same(copy, bare) && RegionUndo::edit(b.x, b.z, b.y, copy, 0, nullptr, &r, &why) && !r.any() && !can(false) && same(state(), now);
    check(ok, "a copy pasted over itself changes nothing and is no edit", (diff(copy, bare) + show(r)).c_str());
    std::strcpy(copy.signs[0].rec.text, "new words");
    ok = RegionUndo::edit(b.x, b.z, b.y, copy, 0, nullptr, &r, &why) && !r.cells && r.any() && can(false) && text(b, 0, 0, 0, 0) == "new words" && back() == DONE && same(state(), now);
    check(ok && back(true) == DONE && text(b, 0, 0, 0, 0) == "new words", "a paste that changes only a sign is an edit, undone and redone", show(r));

    // since then, by hand: new words stay with a block that stays, and go with one that goes
    for (const bool onBlock : {true, false}) {
        clear_arena();
        reset();
        if (onBlock) put(b, [&] { Clip f = k; f.signs.clear(); f.cmds.clear(); std::replace_if(f.types.begin(), f.types.end(), [](uint8_t v) { return v != 0; }, (uint8_t)TYPE_ICE); return f; }());
        RegionUndo::edit(b.x, b.z, b.y, k, 0, nullptr, &r, &why);
        t->setSignText((size_t)t->findSign(pos(b, 0, 0, 0), 3), "by hand");
        const State hand = state();
        ok = back() == DONE && text(b, 0, 0, 0, 3) == (onBlock ? "by hand" : "-") && text(b, 0, 0, 0, 0) == "-" && script(b, 1, 0, 0) == "-" && back(true) == DONE;
        ok &= text(b, 0, 0, 0, 3) == "by hand" && text(b, 0, 0, 0, 0) == "west" && script(b, 1, 0, 0) == "say copied" && (onBlock || same(state(), hand));
        check(ok, onBlock ? "a pasted sign rewritten since stays where a block stays" : "and goes with its block, and comes back with the redo", why.c_str());
    }

    // turned, in a row, and through a file
    clear_arena();
    reset();
    Clip turned = bare;
    Region::turn(turned);
    ok = put({b.x, b.z, b.y, 3, 4, 3}, turned) && same(grab({b.x, b.z, b.y, 3, 4, 3}, 0), turned) && text(b, 0, 3, 0, 5) == "west" && text(b, 1, 1, 1, 1) == "south";
    clear_arena();
    Clip row;
    std::vector<uint8_t> mask;
    Region::repeat(bare, 0, 3, 1, &row, &mask);
    ok &= put({b.x - 8, b.z, b.y, row.nx, row.nz, row.ny}, row, 0, mask.data());
    for (int i = 0; i < 3; ++i) ok &= same(grab({b.x - 8 + 5 * i, b.z, b.y, 4, 3, 3}, 0), bare);
    Prefab::Loaded l;
    const std::vector<uint8_t> file = Prefab::pack(Prefab::encode(bare, {}));
    ok &= Prefab::decode(file.data(), file.size(), &l, &why) && !l.badRecords && same(l.clip, bare);
    check(ok, "a turned copy, a row of three and a prefab all have them", (diff(l.clip, bare) + why).c_str());

    // a world that can take no more
    clear_arena();
    reset();
    const size_t c0 = t->cmdCount();
    Clip many;
    many.size(24, 24, 1);
    std::fill(many.types.begin(), many.types.end(), (uint8_t)TYPE_STEEL);
    for (int i = 0; i < 24 * 24; ++i) command(many, i / 24, i % 24, 0, "say many");
    const State empty = state();
    ok = RegionUndo::edit(b.x - 12, b.z - 12, b.y, many, 0, nullptr, &r, &why) && t->cmdCount() == CmdTool::MAX_PER_WORLD && r.leftCmds == 24 * 24 - (int)(CmdTool::MAX_PER_WORLD - c0);
    const std::string full = show(r);
    ok &= back() == DONE && same(state(), empty);
    t->setMaxBytes(1000);
    ok &= RegionUndo::edit(b.x, b.z, b.y, k, 0, nullptr, &r, &why) && r.leftSigns + r.leftCmds > 0 && at(b.x, b.z, b.y) == TYPE_BRICK && t->encode().size() <= 1000;
    t->setMaxBytes(WorldTrailer::MAX_BYTES);
    ok &= back() == DONE && same(state(), empty);
    check(ok, "past 512 command blocks, or without room, the blocks land and the rest is counted", (full + " / " + show(r)).c_str());
    clear_arena();
    reset();
}
void section_history() {
    char d[400];
    using namespace RegionUndo;
    clear_arena();
    reset();
    check(!can(false) && !can(true) && back() == NOTHING && back(true) == NOTHING && !bytes(), "no edits: nothing to undo or redo, nothing held", "");

    // a chain over one place: every kind of block, signs and command blocks in, on and beside the boxes
    const Box a = arena();
    Clip k = mix(20, 18, 16, 501);
    hosts(k, 502);
    put({C - 10, C - 9, H - 24, 20, 18, 16}, k);
    WorldTrailer* t = trailer();
    Rng r = {503};
    int hung = 0;
    for (int i = 0; i < 40; ++i) {
        const int x = C - 10 + r(20), z = C - 9 + r(18), y = H - 24 + r(16);
        const std::string text = "sign " + std::to_string(i);
        if (i % 3 == 0) { cell(x, z, y, TYPE_STEEL); hung += t->addCmd(TrailerPos::fromTerrainArgs(x, z, y), text.c_str()) == WorldTrailer::TR_OK; }
        else if (at(x, z, y)) hung += t->addSign(TrailerPos::fromTerrainArgs(x, z, y), r(6), 1 + r(54), r(4), text.c_str()) == WorldTrailer::TR_OK;
    }
    std::vector<State> s = {state()};
    std::string bad;
    for (int i = 0; i < 12; ++i) {
        const int nx = 1 + r(16), nz = 1 + r(16), ny = 2 + r(12);
        const Box b = {a.x + 6 + r(20), a.z + 6 + r(20), H - 26 + r(8), nx, nz, ny};
        Clip c = i % 4 == 3 ? air(b) : mix(nx, nz, ny, 510 + (uint32_t)i);
        if (i % 4 != 3) {
            hosts(c, 530 + (uint32_t)i);
            for (int j = 0; j < 4; ++j) {
                const int x = r(nx), z = r(nz), y = r(ny - 1);
                if (c.types[c.at(x, z, y)] == TYPE_CUSTOM || c.types[c.at(x, z, y + 1)] == TYPE_CUSTOM) continue;
                door(c, x, z, y, (j & 1 ? TYPE_PORTAL1 : TYPE_DOOR1) + r(4), r(55));
            }
            set(c, 0, 0, ny - 1, TYPE_LIGHTBOX, r(55));
            for (int j = 0; j < 6; ++j) hang(c, r(nx), r(nz), r(ny), r(6), r(4), strf("copy %d", i).c_str());
            const int sx = r(nx), sz = r(nz), sy = r(ny);
            set(c, sx, sz, sy, TYPE_STEEL);
            command(c, sx, sz, sy, "say copied");
            c.hosts.erase(std::remove_if(c.hosts.begin(), c.hosts.end(), [&](const Clip::Host& h) { return c.types[h.at] != TYPE_CUSTOM; }), c.hosts.end());
            Region::tidy(c);
        }
        std::vector<uint8_t> mask(c.cells());
        for (uint8_t& m : mask) m = r(3) != 0;
        if (!edit(b, c, i % 3 == 1 ? Region::SKIP_AIR : 0, i % 5 == 2 ? mask.data() : nullptr)) bad += " edit " + std::to_string(i) + ": " + why;
        State now = state();
        if (!same(now, s.back())) s.push_back(std::move(now));   // a clear of nothing but air is no edit
    }
    const int n = (int)s.size() - 1;
    const auto walk = [&](bool redo, const char* what) {
        for (int i = 0; i < n; ++i) {
            const State& want = s[(size_t)(redo ? i + 1 : n - 1 - i)];
            Outcome o;
            const Did did = back(redo, &o);
            const State got = state();
            if (did != DONE || o.kept || o.lost || !same(got, want))
                bad += std::string(" ") + what + " " + std::to_string(i) + ": " + why + "kept " + std::to_string(o.kept) + " lost " + std::to_string(o.lost) + " " + diff(got.cells, want.cells) + (got.trailer == want.trailer ? "" : ", trailer");
        }
        if (back(redo) != NOTHING) bad += " one too many";
    };
    walk(false, "undo"); walk(true, "redo"); walk(false, "undo again");
    bad += insane();
    std::snprintf(d, sizeof d, "%d signs and command blocks, %d edits in %d bytes:%s", hung, n, (int)bytes(), bad.substr(0, 240).c_str());
    check(bad.empty() && n >= 10 && hung > 20 && t->signCount() + t->cmdCount() >= (size_t)hung, "a chain of edits undone, redone and undone: blocks and trailer the same each time", d);

    // a new edit ends what could be redone; one that changes nothing does not
    const Box one = {C + 20, C + 20, H - 5, 1, 1, 1};
    bool ok = edit(one, block(TYPE_NONE)) && can(true) && edit(one, block(TYPE_BRICK)) && !can(true) && can(false);
    check(ok && back() == DONE && !can(false) && at(one.x, one.z, one.y) == 0, "a new edit ends the redo; one that changes nothing does not", why.c_str());
}

void section_since() {
    char d[400];
    using namespace RegionUndo;
    // by hand: a block replaced, painted, taken away and put in a gap; a sign hung on a pasted block
    clear_arena();
    reset();
    const Box b = {C - 7, C - 7, H - 22, 10, 10, 6};
    Clip old = air(b), k = air(b);
    std::fill(old.types.begin(), old.types.end(), (uint8_t)TYPE_WOOD);
    std::fill(k.types.begin(), k.types.end(), (uint8_t)TYPE_BRICK);
    set(k, 3, 0, 0, TYPE_NONE);
    put(b, old);
    WorldTrailer* t = trailer();
    const auto pos = [&](int x) { return TrailerPos::fromTerrainArgs(b.x + x, b.z, b.y); };
    t->addSign(pos(3), 3, 5, 0, "where a hand built since");
    bool ok = edit(b, k) && t->signsOn(pos(3)).empty();
    cell(b.x, b.z, b.y, TYPE_STONE, 3); T()->paintBlock(b.x + 1, b.z, b.y, 9); cell(b.x + 2, b.z, b.y, TYPE_NONE); cell(b.x + 3, b.z, b.y, TYPE_GLASS);
    t->addSign(pos(4), 3, 5, 0, "hung since");
    const Clip hand = grab(b);
    Outcome o;
    ok &= back(false, &o) == DONE;
    Clip want = old;
    for (int i = 0; i < 4; ++i) set(want, i, 0, 0, hand.types[hand.at(i, 0, 0)], hand.paints[hand.at(i, 0, 0)]);
    std::snprintf(d, sizeof d, "%s; kept %d, put back %d", diff(grab(b), want).c_str(), o.kept, o.cells);
    check(ok && same(grab(b), want) && o.kept == 4 && o.cells == (int)want.cells() - 4 && t->signsOn(pos(3)).empty(), "an undo keeps the four cells changed by hand since", d);
    // the sign hung on a block that is wood again: the block did not become air, so the sign is still there
    const bool there = t->signsOn(pos(4)).size() == 1;
    ok = back(true, &o) == DONE && same(grab(b), hand) && o.kept == 4;
    check(ok && there && t->signsOn(pos(4)).size() == 1, "and so does the redo", diff(grab(b), hand).c_str());

    // pasted into the open: the sign hung since goes with its block and comes back with the redo
    clear_arena();
    reset();
    ok = edit(b, k);
    t->addSign(pos(4), 3, 5, 0, "hung since");
    const State hungState = state();
    ok &= back() == DONE && t->signsOn(pos(4)).empty() && same(grab(b), air(b)) && back(true) == DONE && same(state(), hungState);
    check(ok, "a sign hung on a pasted block goes with the undo and comes back with the redo", why.c_str());

    // water that runs into the gap an edit left is not a change by hand
    clear_arena();
    reset();
    const Box w = {C - 8, C - 8, H - 20, 5, 5, 3};
    Clip wall = air(w);
    std::fill(wall.types.begin(), wall.types.end(), (uint8_t)TYPE_BRICK);
    put(w, wall);
    put({w.x - 1, w.z, w.y - 1, 7, 5, 1}, [&] { Clip f; f.size(7, 5, 1); std::fill(f.types.begin(), f.types.end(), (uint8_t)TYPE_STONE); return f; }());
    ok = edit(w, air(w));
    cell(w.x - 1, w.z + 2, w.y, TYPE_WATER);
    cell(w.x + 2, w.z + 2, w.y + 3, TYPE_WATER);   // falls through the gap as full blocks
    tick(200);
    int wet = 0;
    for (uint8_t v : grab(w).types) wet += (blockinfo[v] & IS_WATER) != 0;
    ok &= back(false, &o) == DONE;
    std::snprintf(d, sizeof d, "%d cells had water, kept %d, %s", wet, o.kept, diff(grab(w), wall).c_str());
    check(ok && wet > 5 && !o.kept && same(grab(w), wall), "water that ran into the gap does not stop an undo", d);
    T()->liquids->clearLiquids();

    // no room for the small blocks an undo brings back
    clear_arena();
    reset();
    const Box c = {C, C, H - 32, 16, 16, 1};
    Clip full = air(c), more;
    Rng r = {71};
    for (int i = 0; i < 256; ++i) host(full, i >> 4, i & 15, 0, 2, r);
    more.size(1, 1, 1);
    host(more, 0, 0, 0, 2, r);
    ok = put(c, full) && edit(c, air(c)) && put({C + 3, C + 3, H - 30, 1, 1, 1}, more);
    settle();
    const uint64_t sum = world_sum();
    const size_t held = bytes();
    const bool refused = back() == REFUSED && !why.empty() && world_sum() == sum && bytes() == held && can(false) && !can(true);
    ok &= put({C + 3, C + 3, H - 30, 1, 1, 1}, block(TYPE_NONE)) && back() == DONE && same(grab(c), full);
    check(ok && refused, "an undo that is refused changes nothing, and works once there is room", why.c_str());
}

void section_limit() {
    char d[300];
    using namespace RegionUndo;
    clear_arena();
    reset();
    const size_t real = limit();
    testLimit = 120000;
    std::vector<State> s = {state()};
    size_t most = 0;
    bool ok = true;
    const Box b = {C - 8, C - 8, H - 24, 14, 14, 14};
    for (int i = 0; i < 40; ++i) {
        ok &= edit(b, mix(b.nx, b.nz, b.ny, 600 + (uint32_t)i));
        most = std::max(most, bytes());
        s.push_back(state());
    }
    int undone = 0;
    while (back() == DONE) ok &= same(state(), s[(size_t)(40 - ++undone)]);
    std::snprintf(d, sizeof d, "%d of 40 undone, at most %d of %d bytes held (the real limit is %d)", undone, (int)most, (int)testLimit, (int)real);
    check(ok && undone > 3 && undone < 40 && most <= testLimit && most > testLimit / 2, "the oldest edits go at the limit, the rest undo", d);
    testLimit = 4000;
    settle();
    const uint64_t sum = world_sum();
    const size_t held = bytes();
    const bool refused = !edit(b, mix(b.nx, b.nz, b.ny, 700)) && !why.empty() && world_sum() == sum && bytes() == held && can(true);
    check(refused, "an edit too large to undo is refused, and nothing changes", why.c_str());
    testLimit = 0;
    reset();
    check(!bytes(), "a reset holds nothing", "");
}

void section_away() {
    char d[300];
    using namespace RegionUndo;
    clear_arena();
    reset();
    Player* p = World::getWorld->player;
    const auto stand = [&](int x) { const bool ok = T()->warpToPoint((float)x, (float)C, (float)(H - 3)); tick(3); return ok; };
    // a strip as wide as the window, then a block of brick taken out where the player will land
    const Box strip = {windowOriginChunk(p->pos.x) * CHUNK_SIZE, C + 2, H - 6, T_SIZE, 1, 1};
    const Box b = {C - 8, C - 8, H - 27, 16, 16, 12};
    Clip line = air(strip), solid = air(b);
    std::fill(line.types.begin(), line.types.end(), (uint8_t)TYPE_WOOD);
    std::fill(solid.types.begin(), solid.types.end(), (uint8_t)TYPE_BRICK);
    put({b.x, b.z, b.y - 1, 16, 16, 1}, [&] { Clip f; f.size(16, 16, 1); std::fill(f.types.begin(), f.types.end(), (uint8_t)TYPE_STONE); return f; }());
    put(b, solid);
    const State first = state();
    bool ok = edit(strip, line) && edit(b, air(b));
    const State last = state();
    ok &= stand(C + 1600);
    const uint64_t sum = world_sum();
    ok &= back() == AWAY && world_sum() == sum && can(false) && !can(true);
    press(false);
    const bool asked = GLDialog::active();
    GLDialog::escape();
    ok &= asked && !GLDialog::active() && world_sum() == sum && can(false);
    check(ok, "an area that is not loaded: nothing changes, and a dialog offers to go there", why.c_str());
    press(false);
    CGRect go;
    ok = GLDialog::buttonRect(0, &go);
    tick(2); ui_tap_rect(go); tick(3);
    const bool lifted = !p->boxBlocked(0, 0, false) && p->pos.y > b.y + b.ny && p->pos.y < H + 3;
    std::snprintf(d, sizeof d, "player at %.1f %.1f %.1f, %s", p->pos.x, p->pos.y, p->pos.z, diff(grab(b), solid).c_str());
    check(ok && !GLDialog::active() && same(grab(b), solid) && lifted && can(true), "going there undoes it, and lifts the player out of what comes back", d);
    ok = stand(C + 1600) && back() == AWAY && goThere(false) && back() == DONE;
    ok &= same(state(), first);
    check(ok, "a box as wide as the window is all there again", (why + diff(state().cells, first.cells)).c_str());
    ok = back(true) == DONE && back(true) == DONE && same(state(), last);
    check(ok, "and both are redone", why.c_str());
    reset();
    eden_console_teleport(C + 0.5f, (float)(H - 2), C + 0.5f);
    tick(200);
    settle();
}

void section_refusals() {
    settle();
    const int far = C + T_SIZE / 2;   // the first column past the window's middle that cannot be loaded
    struct { const char* what; int x, z, y, nx, nz, ny; bool session; } cases[] = {
        {"empty", C, C, H - 20, 0, 4, 4, false}, {"below the world", C, C, -1, 2, 2, 2, false}, {"above it", C, C, H - 1, 1, 1, 2, false},
        {"not loaded", C + 5 * T_SIZE, C, H - 20, 2, 2, 2, false}, {"half loaded", far - 2, C, H - 20, CHUNK_SIZE + 4, 2, 2, false},
        {"half loaded along z", C, far - 2, H - 20, 2, CHUNK_SIZE + 4, 2, false}, {"off the map", -4, C, H - 20, 8, 2, 2, false},
        {"too big", C - 64, C - 64, 0, 129, 128, 128, false}, {"in a session", C, C, H - 20, 2, 2, 2, true}};
    const uint64_t sum = world_sum();
    const size_t held = RegionUndo::bytes();
    std::string bad;
    for (const auto& c : cases) {
        Clip k, out;
        k.size(c.nx, c.nz, c.ny);
        std::fill(k.types.begin(), k.types.end(), (uint8_t)TYPE_LIGHTBOX);
        World::getWorld->fm->sessionWorld = c.session;
        std::string w1, w2, w3;
        const bool r = Region::read({c.x, c.z, c.y, c.nx, c.nz, c.ny}, &out, 0, &w1), w = Region::write(c.x, c.z, c.y, k, 0, nullptr, nullptr, &w2);
        const bool e = RegionUndo::edit(c.x, c.z, c.y, k, 0, nullptr, nullptr, &w3);
        World::getWorld->fm->sessionWorld = false;
        if (r || w || e || w1.empty() || w1 != w2 || w1 != w3 || RegionUndo::bytes() != held) bad += std::string(" ") + c.what + " (" + w1 + " / " + w2 + ")";
        if (world_sum() != sum) { bad += std::string(" changed: ") + c.what; break; }
    }
    check(bad.empty(), "every refusal says why and changes nothing", bad.c_str());
}
// The preview's mesh: what of the clip can be seen from outside, every quarter-block face of it once, facing out.
void section_ghost() {
    using BuildGhost::Vert;
    char d[300];
    std::vector<Vert> v;
    const auto quads = [&](const Clip& k) { return BuildGhost::mesh(k, &v) ? (int)v.size() / 4 : -1; };
    Clip k;
    k.size(5, 4, 3);
    std::fill(k.types.begin(), k.types.end(), (uint8_t)TYPE_STONE);
    const int solid = quads(k);
    set(k, 2, 2, 1, 0);
    const int hollow = quads(k);
    set(k, 0, 0, 0, TYPE_STONE, 9);
    const int corner = quads(k);   // its three faces, and two rectangles each round them where there was one
    std::snprintf(d, sizeof d, "solid %d, hollow %d, a painted corner %d", solid, hollow, corner);
    check(solid == 6 && hollow == 6 && corner == 12, "equal faces are one rectangle, and a hollow inside is not drawn", d);

    // Every face of a rough clip against the quads: by axis, side and quarter square.
    k = mix(9, 7, 8, 91);
    hosts(k, 92);
    const int n = quads(k);
    std::map<std::array<int, 5>, int> got;
    int inward = 0;
    for (int q = 0; q < n; ++q) {
        const Vert* p = &v[(size_t)q * 4];
        const int a[3] = {p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z}, b[3] = {p[2].x - p[0].x, p[2].y - p[0].y, p[2].z - p[0].z};
        const int m[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        const int ax = m[0] ? 0 : m[1] ? 1 : 2, u = (ax + 1) % 3, w = (ax + 2) % 3;
        const auto at = [&](int i, int c) { return c == 0 ? (int)p[i].x : c == 1 ? (int)p[i].y : (int)p[i].z; };
        inward += !m[ax];
        for (int i = std::min(at(0, u), at(3, u)); i < std::max(at(0, u), at(3, u)); ++i)
            for (int j = std::min(at(0, w), at(3, w)); j < std::max(at(0, w), at(3, w)); ++j) ++got[{ax, m[ax] > 0, at(0, ax), i, j}];
    }
    const int N[3] = {4 * k.nx, 4 * k.ny, 4 * k.nz};
    const auto type = [&](const int* c) { int t, p; quarter(k, c[0], c[2], c[1], &t, &p); return t; };
    // Outside air by whole blocks, a small-block voxel being see-through.
    const int X = k.nx + 2, Y = k.ny + 2, Z = k.nz + 2;
    std::vector<char> open((size_t)X * Y * Z, 0);
    open[0] = 1;
    for (bool more = true; more;) {
        more = false;
        for (int x = 0; x < X; ++x) for (int y = 0; y < Y; ++y) for (int z = 0; z < Z; ++z) {
            const int i = (x * Y + y) * Z + z;
            if (open[i]) continue;
            const bool in = x && y && z && x < X - 1 && y < Y - 1 && z < Z - 1;
            const int t = in ? k.types[k.at(x - 1, z - 1, y - 1)] : 0;
            if (t && t != TYPE_CUSTOM) continue;
            if ((x && open[i - Y * Z]) || (x < X - 1 && open[i + Y * Z]) || (y && open[i - Z]) || (y < Y - 1 && open[i + Z]) || (z && open[i - 1]) || (z < Z - 1 && open[i + 1]))
                open[i] = more = true;
        }
    }
    int missing = 0, faces = 0;
    int c[3];
    for (c[0] = 0; c[0] < N[0]; ++c[0]) for (c[1] = 0; c[1] < N[1]; ++c[1]) for (c[2] = 0; c[2] < N[2]; ++c[2]) {
        if (!type(c)) continue;
        const bool small = k.types[k.at(c[0] / 4, c[2] / 4, c[1] / 4)] == TYPE_CUSTOM;
        for (int f = 0; f < 6; ++f) {
            const int ax = f / 2;
            int o[3] = {c[0], c[1], c[2]};
            o[ax] += f & 1 ? 1 : -1;
            const bool same = o[ax] >= 0 && o[ax] / 4 == c[ax] / 4;   // the same voxel
            if (small ? same && type(o) != 0 : same) continue;
            if (!small) {
                const int b[3] = {(o[0] + 4) / 4, (o[1] + 4) / 4, (o[2] + 4) / 4};
                if (!open[(size_t)(b[0] * Y + b[1]) * Z + b[2]]) continue;
            }
            ++faces;
            missing += got[{ax, f & 1, c[ax] + (f & 1), c[(ax + 1) % 3], c[(ax + 2) % 3]}] != 1;
        }
    }
    std::snprintf(d, sizeof d, "%d quads, %d quarter faces, %d drawn, %d not once, %d flat", n, faces, (int)got.size(), missing, inward);
    check(n > 0 && !missing && !inward && (int)got.size() == faces, "every face seen from outside is drawn once, facing out, small blocks too", d);

    k.size(40, 40, 40);
    for (int x = 0; x < 40; ++x) for (int z = 0; z < 40; ++z) for (int y = 0; y < 40; ++y) if ((x + y + z) & 1) set(k, x, z, y, TYPE_STONE);
    const double t0 = eden_platform_now_ms();
    const bool fits = BuildGhost::mesh(k, &v);
    check(!fits && v.empty(), "a clip with too many faces has none", "");
    std::printf("[eden-region] time: a preview given up after %.2f ms\n", eden_platform_now_ms() - t0);
}
// Region::footprint against the same rule worked out another way, column by column. No world.
void section_footprint() {
    using P = std::vector<Region::Column>;
    Box b;
    std::vector<uint8_t> c;
    const auto map = [&] {   // rows of z, x to the right
        std::string s;
        for (int z = 0; z < b.nz; ++z) {
            for (int x = 0; x < b.nx; ++x) s += c.empty() || c[(size_t)x * b.nz + z] ? '#' : '.';
            s += '/';
        }
        return s;
    };
    const auto is = [&](const P& p, const char* want) { return Region::footprint(p, &b, &c) && map() == want; };
    bool ok = is({{C, 7}, {C + 4, 7}, {C + 4, 8}, {C + 1, 8}, {C + 1, 10}, {C, 10}}, "#####/#####/##.../##.../") && b.x == C && b.z == 7;
    ok &= is({{0, 0}, {0, 3}, {3, 3}}, "#.../##../###./####/");
    ok &= is({{0, 0}, {4, 1}}, "###../..###/") && is({{5, 5}}, "#/") && is({{2, 0}, {0, 0}, {2, 0}}, "###/");
    ok &= is({{0, 0}, {6, 6}, {6, 0}, {0, 6}}, "#.....#/##...##/###.###/#######/###.###/##...##/#.....#/");   // it crosses itself
    check(ok, "an outline takes what it encloses and every column it crosses", map().c_str());
    ok = is({{3, 9}, {8, 9}, {8, 4}, {3, 4}}, "######/######/######/######/######/######/") && c.empty();
    ok &= !Region::footprint({}, &b, &c) && !Region::footprint({{0, 0}, {131071, 131071}}, &b, &c) && c.empty() &&
          !Region::footprint({{INT_MIN, INT_MIN}, {INT_MAX, INT_MAX}}, &b, &c) && c.empty();
    check(ok, "a rectangle is a box without a shape; no points, or points too far apart, are nothing", map().c_str());
    Rng r = {77};
    std::string bad;
    for (int round = 0; round < 3000 && bad.empty(); ++round) {
        P p((size_t)(1 + r(32)));
        for (Region::Column& q : p) q = {C + r(24), C - r(24)};
        if (!Region::footprint(p, &b, &c)) { bad = "refused"; break; }
        for (int x = b.x; x < b.x + b.nx; ++x)
            for (int z = b.z; z < b.z + b.nz; ++z) {
                bool line = false, in = false;
                for (size_t i = 0; i < p.size(); ++i) {
                    const long long ax = 2 * (p[i].x - x), az = 2 * (p[i].z - z), bx = 2 * (p[(i + 1) % p.size()].x - x), bz = 2 * (p[(i + 1) % p.size()].z - z);
                    // The side through the square from -1 to 1: they overlap along x and z, and its corners are on both sides of the line.
                    int left = 0, right = 0;
                    for (int s = 0; s < 4; ++s) {
                        const long long px = s & 1 ? 1 : -1, pz = s & 2 ? 1 : -1, t = (bx - ax) * (pz - az) - (bz - az) * (px - ax);
                        left += t > 0; right += t < 0;
                    }
                    const bool dot = ax == bx && az == bz;
                    line |= dot ? !ax && !az : std::max(ax, bx) > -1 && std::min(ax, bx) < 1 && std::max(az, bz) > -1 && std::min(az, bz) < 1 && left && right;
                    if ((ax <= 0) != (bx <= 0) && az + (double)(bz - az) * -ax / (bx - ax) > 0) in = !in;   // along z; footprint() goes along x
                }
                const bool got = c.empty() || c[(size_t)(x - b.x) * b.nz + z - b.z];
                if (got != (line || in)) bad = "round " + std::to_string(round) + ": " + map();
            }
    }
    check(bad.empty(), "3000 outlines of up to 32 points agree with the rule column by column", bad.c_str());
}

// Prefab files against VuencEdit's own fixtures, and files nobody should trust. No world.
std::vector<uint8_t> hex(const char* s) {
    std::vector<uint8_t> v;
    for (; s[0] && s[1]; s += 2) { const char b[3] = {s[0], s[1], 0}; v.push_back((uint8_t)std::strtol(b, nullptr, 16)); }
    return v;
}
// BuildTools::shapeFaces: every column's top and bottom and every side with none beside it, each once and facing its way.
void section_shape_faces() {
    Rng r = {4242};
    std::string bad;
    int most = 0;
    for (int n = 0; n < 200 && bad.empty(); ++n) {
        const int nx = 1 + r(14), nz = 1 + r(14);
        std::vector<uint8_t> c((size_t)nx * nz);
        for (uint8_t& v : c) v = r(4) != 0;
        const auto in = [&](int x, int z) { return x >= 0 && z >= 0 && x < nx && z < nz && c[(size_t)x * nz + z]; };
        std::map<std::array<int, 3>, int> got;   // side, column
        const std::vector<BuildTools::ShapeFace> faces = BuildTools::shapeFaces(c, nx, nz);
        most = std::max(most, (int)faces.size());
        for (const BuildTools::ShapeFace& f : faces) {
            const int a = f.side / 2, up = f.side & 1;
            if (f.lo[a] != f.hi[a] || (a == 1 ? f.lo[1] != up : f.lo[1] != 0 || f.hi[1] != 1)) bad = "a face out of place";
            for (int x = f.lo[0]; x < (a == 0 ? f.lo[0] + 1 : f.hi[0]); ++x)
                for (int z = f.lo[2]; z < (a == 2 ? f.lo[2] + 1 : f.hi[2]); ++z) ++got[{f.side, a == 0 ? x - up : x, a == 2 ? z - up : z}];
        }
        size_t want = 0;
        for (int x = 0; x < nx; ++x) for (int z = 0; z < nz; ++z) for (int side = 0; side < 6; ++side) {
            const int d = side & 1 ? 1 : -1;
            if (!in(x, z) || (side / 2 == 0 && in(x + d, z)) || (side / 2 == 2 && in(x, z + d))) continue;
            ++want;
            if (got[{side, x, z}] != 1) bad = "a face missing or twice";
        }
        if (got.size() != want) bad = "a face too many";
    }
    const size_t square = BuildTools::shapeFaces(std::vector<uint8_t>(64 * 64, 1), 64, 64).size();
    if (square != 6) bad += " a square has " + std::to_string(square);
    check(bad.empty() && most > 20, "a shape is drawn by its outside, every face once, a square by six", bad.c_str());
}

void section_epfab() {
    // VuencEdit's GOLDEN_V1 and GOLDEN_V2: two blocks, the second air (outside the shape in V2), and where they came from.
    const std::vector<uint8_t> v1 = hex("455046414201020000000100000001000000280000004a0005004f52474e150000000a000100f9ffffff2800000002efcdab8967452301");
    const std::vector<uint8_t> v2 = hex("455046414202020000000100000001000000280000004a00050001014f52474e150000000a000100f9ffffff2800000002efcdab8967452301");
    // 3 x 2 x 2, no two sides alike: a shape without its column (1, 0), half blocks at (2, 0, 1), quarter blocks at (0, 1, 1).
    const std::vector<uint8_t> odd = hex("45504641420203000000020000000200000021000000020003180d0000050000004a010002003600000500000009013d4f52474e15000000faff00000400010021000000000000000000000000534d4c429e000000020000000800000002020000030000003a070000000000000909000000040300000000000000000000000000000000000000000000000000000200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000004000000000000000000000000000000000000000000000000000000000000000000000000");
    char d[300];
    Prefab::Loaded l;
    const auto open = [&](const std::vector<uint8_t>& v) { why.clear(); return Prefab::decode(v.data(), v.size(), &l, &why); };
    bool ok = open(v1) && l.clip.nx == 2 && l.clip.nz == 1 && l.clip.ny == 1 && l.clip.types == std::vector<uint8_t>{74, 0} && l.clip.paints == std::vector<uint8_t>{5, 0} &&
              l.hasOrigin && l.origin.x == 65546 && l.origin.z == -7 && l.origin.y == 40 && l.origin.source == 2 && l.origin.trip == 0x0123456789abcdefull && l.clip.columns.empty();
    ok &= Prefab::encode(l.clip, l.origin) == v1;
    ok &= open(Prefab::pack(v1)) && l.clip.types[0] == 74;
    check(ok, "VuencEdit's prefab reads, and writes back byte for byte", why.c_str());
    ok = open(v2) && l.clip.columns == std::vector<uint8_t>{1, 0} && l.clip.types[0] == 74 && l.origin.x == 65546;
    ok &= Prefab::encode(l.clip, l.origin) == v2;
    std::vector<uint8_t> later = v1;
    for (char c : std::string("XXXX\1\0\0\0z", 9)) later.push_back((uint8_t)c);
    later.insert(later.end(), v1.begin() + 22 + 4, v1.end());
    ok &= open(later) && l.clip.types[0] == 74 && l.hasOrigin && !l.badRecords;
    check(ok, "so do a shaped one, and one with a section from later", why.c_str());

    // VuencEdit's golden_recs(): "hi" on the +x side of the first block and "say hi" on it.
    std::vector<uint8_t> recs = v1;
    const size_t rec = v1.size() + 8;   // the section's own bytes: CMB1 (12 + 528), then SGN1 (12 + 120)
    for (char c : std::string("RECS\xa0\2\0\0CMB1\1\0\0\0\1\0\0\0", 20)) recs.push_back((uint8_t)c);
    recs.resize(rec + 12 + 16);
    for (char c : std::string("say hi")) recs.push_back((uint8_t)c);
    recs.resize(rec + 540);
    for (char c : std::string("SGN1\1\0\0\0\1\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1\0\0\0\x9\0\0\0\2\0\0\0hi", 38)) recs.push_back((uint8_t)c);
    recs.resize(rec + 672);
    ok = open(recs) && !l.badRecords && l.clip.signs.size() == 1 && l.clip.cmds.size() == 1 && !l.clip.signs[0].at && l.clip.signs[0].rec.a == 1 && l.clip.signs[0].rec.b == 9 &&
         l.clip.signs[0].rec.c == 2 && !std::strcmp(l.clip.signs[0].rec.text, "hi") && !std::strcmp(l.clip.cmds[0].rec.script, "say hi");
    ok &= Prefab::encode(l.clip, l.origin) == recs;
    check(ok, "and one with a sign and a command block, byte for byte too", why.c_str());
    std::string wrong;
    const auto without = [&](const char* what, std::vector<uint8_t> v) {
        if (!open(v) || !l.badRecords || !l.clip.signs.empty() || !l.clip.cmds.empty() || l.clip.types[0] != 74) wrong += std::string(what) + "; ";
    };
    const auto poke = [&](size_t at, int b) { std::vector<uint8_t> v = recs; v[at] = (uint8_t)b; return v; };
    for (size_t n = v1.size() + 8; n < recs.size(); n += 7) without("cut short", {recs.begin(), recs.begin() + (long)n});
    without("a count for gigabytes", poke(rec + 11, 255));
    without("one too many", poke(rec + 8, 2));
    without("not a section", poke(rec, 'X'));
    without("the same one twice", [&] { std::vector<uint8_t> v = recs; v.insert(v.end(), recs.begin() + (long)rec + 540, recs.end()); v[v1.size() + 4] = 0x24; v[v1.size() + 5] = 3; return v; }());
    without("past the box", poke(rec + 12, 2));
    without("below it", poke(rec + 12 + 11, 255));
    ok = open(poke(rec + 12, 1)) && !l.badRecords && l.clip.signs.size() == 1 && l.clip.cmds.empty();   // on the air beside the block
    std::vector<uint8_t> endless = recs;
    std::fill(endless.begin() + (long)rec + 540 + 36, endless.end(), (uint8_t)'x');
    ok &= open(endless) && l.clip.signs.size() == 1 && std::strlen(l.clip.signs[0].rec.text) == 95;
    check(ok && wrong.empty(), "damaged signs and command blocks are left out and the blocks kept; one on air is dropped, a text always ends", wrong.c_str());

    ok = open(odd);
    const Clip k = l.clip;
    const auto is = [&](int x, int z, int y, int t, int p) { return k.types[k.at(x, z, y)] == t && k.paints[k.at(x, z, y)] == p; };
    ok = ok && k.nx == 3 && k.nz == 2 && k.ny == 2 && k.hosts.size() == 2 && is(0, 0, 0, 2, 1) && is(2, 0, 0, 3, 2) && is(0, 1, 0, 24, 0) && is(1, 1, 0, 13, 54) &&
         is(2, 1, 1, 74, 9) && is(1, 0, 1, 0, 0) && is(2, 0, 1, TYPE_CUSTOM, 0) && is(0, 1, 1, TYPE_CUSTOM, 0) && k.columns == std::vector<uint8_t>{1, 1, 0, 1, 1, 1};
    if (ok) {
        const SmallHost *half = k.hostAt(k.at(2, 0, 1)), *quarter = k.hostAt(k.at(0, 1, 1));
        ok = half && half->n == 2 && half->type(3) == 3 && half->type(7) == 58 && half->paint(7) == 9 && quarter && quarter->n == 4 &&
             quarter->type(sh_index(4, 1, 2, 3)) == 2 && quarter->paint(sh_index(4, 1, 2, 3)) == 4;
    }
    check(ok, "every block, small block and column of a prefab is where VuencEdit puts it", why.c_str());
    std::vector<uint8_t> whole = odd;   // the same without its shape
    whole[5] = 1;
    whole.erase(whole.begin() + 22 + 24, whole.begin() + 22 + 26);
    ok = open(whole) && l.clip.columns.empty() && l.clip.types[l.clip.at(1, 0, 1)] == 5;
    ok = ok && Prefab::encode(l.clip, l.origin) == whole;
    std::vector<uint8_t> shaped = odd;   // the blocks outside its shape are not part of it
    for (const size_t at : {22u + 1, 22u + 7}) shaped[at] = shaped[at + 12] = 0;
    ok = ok && open(odd) && Prefab::encode(l.clip, l.origin) == shaped;
    check(ok, "and goes back there, with a shape and without", why.c_str());
    Clip t = k, f = k;
    for (int i = 0; i < 4; ++i) Region::turn(t);
    Region::turn(f);
    const bool moved = f.columns == std::vector<uint8_t>{1, 0, 1, 1, 1, 1};
    bool air = true;
    for (size_t i = 0; i < f.cells(); ++i) air &= f.columns[i / f.ny] || !f.types[i];
    check(moved && air && t.columns == k.columns && same(t, k), "a shape turns with its blocks", "");

    // Files from outside.
    std::string bad;
    const auto refused = [&](const char* what, const std::vector<uint8_t>& v) {
        for (const auto& b : {v, Prefab::pack(v)}) if (open(b) || why.empty()) bad += std::string(what) + "; ";
    };
    const auto with = [&](std::vector<uint8_t> v, size_t at, std::initializer_list<int> b) { for (int x : b) v[at++] = (uint8_t)x; return v; };
    refused("empty", {});
    refused("another file", hex("504b03040a0000000000000000000000000000000000000000000000"));
    refused("a later version", with(v1, 5, {3}));
    refused("no width", with(v1, 6, {0, 0, 0, 0}));
    refused("a width below nothing", with(v1, 6, {255, 255, 255, 255}));
    refused("sides whose product wraps", with(v1, 6, {0, 0, 0, 64, 0, 0, 0, 64, 0, 0, 0, 64}));
    refused("sides whose product wraps to 2", with(v1, 6, {2, 0, 0, 0, 1, 0, 0, 128, 1, 0, 0, 128}));
    std::vector<uint8_t> longer = with(v1, 6, {1, 2, 0, 0});   // 513 blocks in a row, all there
    longer.resize(22 + 2 * 513, 1);
    refused("longer than any loaded area", longer);
    refused("one too many blocks", with(v1, 6, {1, 0, 32, 0}));
    for (size_t n = 0; n < 26; ++n) refused("cut in the blocks", {v1.begin(), v1.begin() + (long)n});
    const size_t small = whole.size() - 158;   // the section's own bytes
    for (size_t n = small; n < whole.size(); ++n) refused("cut in the small blocks", {whole.begin(), whole.begin() + (long)n});
    refused("small blocks: too many", with(whole, small, {3}));
    refused("small blocks: too few", with(whole, small, {1}));
    refused("small blocks: a count for gigabytes", with(whole, small + 3, {255}));
    refused("small blocks: past the box", with(whole, small + 4 + 21, {12}));
    refused("small blocks: twice", with(whole, small + 4 + 21, {8}));
    refused("small blocks: thirds", with(whole, small + 8, {3}));
    const std::vector<uint8_t> zipped = Prefab::pack(whole);
    for (size_t n = 2; n < zipped.size(); ++n) if (open({zipped.begin(), zipped.begin() + (long)n})) bad += "a packed file cut short; ";
    check(bad.empty(), "damaged and lying files are refused, each with a reason", bad.c_str());

    std::vector<uint8_t> odds = whole;
    odds[22] = 200;                    // a mod block of some world
    odds[23] = TYPE_CUSTOM;            // an 80 without cells
    odds[22 + 12] = 99;                // a colour there is not
    odds[22 + 2] = TYPE_DOOR1;         // half a door
    for (int i = 0; i < 8; ++i) odds[small + 9 + (size_t)i] = 25;    // ramps in half blocks: stone all through
    for (int i = 0; i < 8; ++i) odds[small + 17 + (size_t)i] = 7;
    ok = open(odds) && l.standIns == 9 && l.clip.types[l.clip.at(0, 0, 0)] == TYPE_STONE && !l.clip.paints[l.clip.at(0, 0, 0)] && !l.clip.types[l.clip.at(1, 0, 0)] &&
         !l.clip.types[l.clip.at(2, 0, 0)] && l.clip.hosts.size() == 1 && l.clip.types[l.clip.at(2, 0, 1)] == TYPE_STONE && l.clip.paints[l.clip.at(2, 0, 1)] == 7;
    std::snprintf(d, sizeof d, "%d stand-ins, %d hosts, first %d/%d %s", l.standIns, (int)l.clip.hosts.size(), l.clip.types.empty() ? -1 : l.clip.types[0],
                  l.clip.paints.empty() ? -1 : l.clip.paints[0], why.c_str());
    check(ok, "blocks no world knows become stone; an 80 without cells and half a door, air", d);

    std::vector<uint8_t> bomb = v1;
    bomb.resize(96u << 20, 0);
    const std::vector<uint8_t> little = Prefab::pack(bomb);
    std::vector<uint8_t>().swap(bomb);
    const Uint64 t0 = SDL_GetTicks();
    ok = open(little);
    std::snprintf(d, sizeof d, "%d KB, %d ms", (int)(little.size() / 1024), (int)(SDL_GetTicks() - t0));
    check(ok && SDL_GetTicks() - t0 < 1000, "a small file that unpacks to 96 MB is not unpacked past its need", d);
    Rng r = {4711};
    int read = 0;
    for (int i = 0; i < 6000; ++i) {   // whatever is in a file, what comes out can be pasted
        std::vector<uint8_t> v = i & 1 ? zipped : odd;
        for (int n = 1 + r(4); n; --n) v[(size_t)r((int)v.size())] = (uint8_t)r(256);
        if (!open(v)) continue;
        ++read;
        const Clip& c = l.clip;
        bool fine = c.cells() == (size_t)c.nx * c.nz * c.ny && c.cells() <= (size_t)Region::maxCells() && c.paints.size() == c.cells() &&
                    (c.columns.empty() || c.columns.size() == (size_t)c.nx * c.nz);
        for (size_t j = 0; fine && j < c.cells(); ++j) fine = c.types[j] < 128 && c.paints[j] <= 54 && (c.types[j] != TYPE_CUSTOM || c.hostAt((int)j));
        for (const Clip::Host& h : c.hosts) fine = fine && c.types[h.at] == TYPE_CUSTOM;
        if (!fine) bad += "file " + std::to_string(i) + "; ";
    }
    std::snprintf(d, sizeof d, "%d of 6000 read. %s", read, bad.c_str());
    check(read > 100 && bad.empty(), "6000 files with bytes changed are refused or sound", d);

    ok = Prefab::cleanName(" ../a/b:c*. ") == "abc" && Prefab::cleanName("...") == "" && Prefab::cleanName("CON") == "_CON" && Prefab::cleanName("com1.x") == "_com1.x" &&
         Prefab::cleanName("Town hall 2") == "Town hall 2" && Prefab::cleanName(std::string(59, 'x') + "\xc3\xa9") == std::string(59, 'x');
    check(ok, "a prefab's name is one a file can have on any system", "");
}
// A toolbar button, turned to first: a narrow screen keeps some of them behind More.
void onBar(int a) {
    using namespace BuildTools;
    for (const int tool : {COPY, CUT, PASTE, STACK, FILL, REPLACE, REPAINT, CLEAR, PREFABS})
        if (a == tool && numberOf(a) < 0 && numberOf(MORE) >= 0) BuildTools::press(MORE);
    BuildTools::press(a);
}
// Copy, cut and the paste step, by BuildTools' own calls.
void section_paste() {
    using namespace BuildTools;
    const auto press = [](int a) { onBar(a); };
    char d[400];
    clear_arena();
    RegionUndo::reset();
    Player* p = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    fly_set_state(2);
    set_setting_by_key("build_tools", 1);
    enter();
    const auto stand = [&](float x, float y, float z, float yaw, float pitch) {   // the eye there
        for (int i = 0; i < 3; ++i) {
            p->pos = MakeVector(x, y - (i ? World::getWorld->cam->py - p->pos.y : 0), z);
            p->vel = MakeVector(0, 0, 0);
            p->yaw = yaw; p->pitch = pitch;
            tick(1);
        }
    };
    const auto here = [&](int x, int z, int y) { p->pos = MakeVector(x + 0.5f, y + p->boxheight / 2, z + 0.5f); press(HERE); };
    const auto select = [&](const Box& b) { here(b.x, b.z, b.y); here(b.x + b.nx - 1, b.z + b.nz - 1, b.y + b.ny - 1); };
    const auto act = [&](int a) { press(a); tick(1); };
    const auto is = [](const Box& a, const Box& b) { return a.x == b.x && a.z == b.z && a.y == b.y && a.nx == b.nx && a.nz == b.nz && a.ny == b.ny; };
    const auto says = [&](const char* s) { return hud->sb->current() && *hud->sb->current() == s; };
    const auto show = [&] {
        const Box b = pasteBox();
        std::snprintf(d, sizeof d, "pasting %d, locked %d, at %d,%d,%d %dx%dx%d, side %d, says \"%s\" %s", pasting(), locked(), b.x - C, b.z - C, b.y, b.nx, b.nz, b.ny, side(),
                      hud->sb->current() ? hud->sb->current()->c_str() : "", why.c_str());
        return d;
    };
    const Box a = arena(), b = {C - 20, C - 20, H - 20, 5, 7, 4};
    Clip k = mix(5, 7, 4, 501);
    hosts(k, 502);
    door(k, 1, 1, 0, TYPE_DOOR1 + 1);
    set(k, 0, 0, 1, TYPE_STEEL); set(k, 1, 0, 1, TYPE_BRICK); set(k, 0, 0, 0, 0); set(k, 4, 6, 3, 0);
    k.hosts.erase(std::remove_if(k.hosts.begin(), k.hosts.end(), [&](const Clip::Host& h) { return k.types[h.at] != TYPE_CUSTOM; }), k.hosts.end());
    put(b, k);
    WorldTrailer* t = trailer();
    t->addSign(TrailerPos::fromTerrainArgs(b.x + 1, b.z, b.y + 1), 3, 5, 0, "left behind");
    t->addCmd(TrailerPos::fromTerrainArgs(b.x, b.z, b.y + 1), "say hi");
    const Clip before = grab(a), piece = grab(b, 0);
    const int blocks = (int)(piece.cells() - std::count(piece.types.begin(), piece.types.end(), 0));

    act(COPY); act(PASTE);
    bool ok = !pasting() && !clipboard().cells();
    select({C + 8, C + 8, H - 20, 2, 2, 2});
    act(COPY);
    ok &= !pasting() && !clipboard().cells() && says("Nothing to copy there");
    check(ok, "nothing is copied without a box, or from air; nothing pasted without a copy", show());
    select(b);
    act(COPY);
    std::snprintf(d, sizeof d, "Copied %d blocks, 1 sign and 1 command", blocks);
    ok = says(d) && pasting() && !locked() && same(clipboard(), piece) && same(grab(a), before) && BuildGhost::quads() > 0 && !RegionUndo::can(false);
    check(ok && piece.signs.size() == 1 && piece.cmds.size() == 1, "Copy takes the box, its sign and command block too, and goes on to the paste step", show());

    // Where it rests: a floor and four walls round the point looked at, then nothing in reach.
    const int fx = C + 4, fz = C + 4, fy = H - 14;
    std::string bad;
    const struct { const char* what; int x, y, z; float ex, ey, ez, yaw, pitch; Box want; } rests[] = {
        // the block looked at; the eye, from it; the box's corner, from it
        {"a floor, looking east", 0, 0, 0, -1.4f, 5.5f, 0.5f, 0, -45, {0, -3, 1, 5, 7, 4}},
        {"a floor, looking west", 0, 0, 0, 2.4f, 5.5f, 0.5f, 180, -45, {-4, -3, 1, 5, 7, 4}},
        {"a floor, looking south", 0, 0, 0, 0.5f, 5.5f, -1.4f, 90, -45, {-2, 0, 1, 5, 7, 4}},
        {"a wall to the east", 0, 0, 0, -6, 0.5f, 0.5f, 0, 0, {-5, -3, 0, 5, 7, 4}},
        {"a wall to the west", 0, 0, 0, 7, 0.5f, 0.5f, 180, 0, {1, -3, 0, 5, 7, 4}},
        {"a wall to the north", 0, 0, 0, 0.5f, 0.5f, 7, -90, 0, {-2, 1, 0, 5, 7, 4}},
        {"a wall to the south", 0, 0, 0, 0.5f, 0.5f, -6, 90, 0, {-2, -7, 0, 5, 7, 4}},
        {"a ceiling", 0, 0, 0, 0.5f, -5, 0.5f, 1, 89, {0, -3, -4, 5, 7, 4}}};
    cell(fx, fz, fy, TYPE_STONE);
    for (const auto& r : rests) {
        stand(fx + r.ex, fy + r.ey, fz + r.ez, r.yaw, r.pitch);
        const Box w = {fx + r.want.x, fz + r.want.z, fy + r.want.y, 5, 7, 4}, g = pasteBox();
        if (!is(g, w)) {
            std::snprintf(d, sizeof d, "%s: %d,%d,%d not %d,%d,%d; ", r.what, g.x - fx, g.z - fz, g.y - fy, r.want.x, r.want.z, r.want.y);
            bad += d;
        }
    }
    cell(fx, fz, fy, 0);
    stand(fx, fy, fz, 0, 0);
    const Box air = pasteBox();
    if (air.x <= fx || air.x > fx + 12 || air.z > fz || air.z + 7 <= fz || air.y > fy || air.y + 4 <= fy) bad += show();
    check(bad.empty(), "the copy rests against the block looked at, reaching away from the player, or hangs in front", bad.c_str());

    press(OUT);                     // moved by hand: locked
    ok = locked() && is(pasteBox(), {air.x + 1, air.z, air.y, 5, 7, 4});
    act(UNLOCK); act(PLACE);
    ok &= locked() && is(pasteBox(), air);
    stand(fx, fy, fz, 90, 0);
    ok &= is(pasteBox(), air) && side() == 5;
    press(IN); press(IN);
    const Box at1 = {air.x, air.z - 2, air.y, 5, 7, 4};
    ok &= is(pasteBox(), at1) && same(grab(a), before);
    press(MOVE); press(CLEAR); press(COPY); tick(1);
    ok &= !wholeBox() && pasting() && same(grab(a), before) && is(box(), b);
    check(ok, "locked it stays where it is, and Away and Closer move it along the view", show());

    Clip kept = clipboard(), turned = kept;
    Region::turn(turned);
    press(TURN);
    ok = same(clipboard(), turned) && is(pasteBox(), {at1.x - 1, at1.z + 1, at1.y, 7, 5, 4});
    press(TURN); press(TURN); press(TURN);
    ok &= same(clipboard(), kept) && is(pasteBox(), at1);
    Clip mirrored = kept;
    Region::flip(mirrored, true);   // looking south, left and right are along x
    press(FLIP);
    ok &= same(clipboard(), mirrored);
    press(FLIP);
    stand(fx, fy, fz, 0, 0);
    mirrored = kept;
    Region::flip(mirrored, false);
    press(FLIP);
    ok &= same(clipboard(), mirrored) && is(pasteBox(), at1);
    press(FLIP);
    check(ok && same(clipboard(), kept), "Rotate turns it round its middle, four times to the same place; Flip swaps left and right", show());

    const Clip busy = mix(5, 7, 4, 503);
    put(at1, busy);
    const Clip full = grab(a);
    act(PLACE);
    ok = same(grab(at1, 0), piece) && !locked() && pasting() && says("Placed") && t->signCount() && RegionUndo::can(false);
    const std::string first = diff(grab(at1, 0), piece);
    act(UNDO);
    ok &= same(grab(a), full) && pasting();
    check(ok, "Place writes the copy, air too, and stays armed; Undo takes it back", (first + " " + show()).c_str());
    act(REDO); act(UNDO);
    Clip over = grab(at1);
    for (size_t i = 0; i < over.cells(); ++i) if (piece.types[i]) { over.types[i] = piece.types[i]; over.paints[i] = piece.paints[i]; }
    act(PLACE);
    press(AIR); press(AGAIN);
    while (pasteBox().x > at1.x) press(IN);
    while (pasteBox().x < at1.x) press(OUT);
    stand(fx, fy, fz, 90, 0);
    while (pasteBox().z > at1.z) press(IN);
    while (pasteBox().z < at1.z) press(OUT);
    stand(fx, fy, fz, 0, 89);
    while (pasteBox().y > at1.y) press(IN);
    while (pasteBox().y < at1.y) press(OUT);
    act(PLACE);
    const Clip got = grab(at1);
    ok = got.types == over.types && got.paints == over.paints && !pasting() && active() && !BuildGhost::quads() && is(box(), b);
    check(ok, "without its air the world's blocks stay between; without Place again it goes back to the box", (diff(got, over) + show()).c_str());
    act(UNDO);
    act(PASTE);
    ok = pasting() && !locked() && same(clipboard(), kept);
    press(AIR); press(AGAIN);
    act(PLACE);
    stand(fx, fy, fz, 0, 0);
    for (int i = 0; i < T_SIZE; ++i) press(OUT);
    const Clip was = grab(a);
    act(PLACE);
    ok &= locked() && pasting() && same(grab(a), was) && says("That part of the world isn't loaded");
    check(ok, "Paste brings the last copy back; where it cannot go it stays locked and nothing changes", show());
    press(DONE);
    ok = !pasting() && active() && corners() == 2;

    put(at1, Clip(grab({C + 8, C + 8, at1.y, 5, 7, 4})));   // air again
    const Clip start = grab(a);
    const std::vector<uint8_t> records = t->encode();
    act(CUT);
    std::snprintf(d, sizeof d, "Cut %d blocks, 1 sign and 1 command", blocks);
    ok &= says(d) && pasting() && same(clipboard(), piece);
    const Clip hole = grab(b);
    ok &= std::count(hole.types.begin(), hole.types.end(), 0) == (long)hole.cells() && t->encode() != records;
    act(PLACE);
    const Box to = pasteBox();
    act(PLACE);
    ok &= same(grab(to, 0), piece);
    act(UNDO); act(UNDO);
    check(ok && same(grab(a), start) && t->encode() == records, "Cut moves the box in two edits, and two undos put it back with its sign and command", show());
    leave();
    ok = !pasting() && !BuildGhost::quads() && clipboard().cells() > 0;
    set_setting_by_key("build_tools", 0);
    check(ok && !clipboard().cells(), "leaving ends the step and keeps the copy; the setting off lets go of it", show());
    clear_arena();
    RegionUndo::reset();
    fly_set_state(0);
}
// Stack, Fill, Replace and Repaint.
void section_edits() {
    using namespace BuildTools;
    const auto press = [](int a) { onBar(a); };
    char d[300];
    clear_arena();
    RegionUndo::reset();
    Player* p = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    fly_set_state(2);
    set_setting_by_key("build_tools", 1);
    const int mode = hud->mode, type = hud->blocktype, paint = hud->block_paintcolor, colour = hud->paintColor;
    hud->mode = MODE_BUILD;
    enter();
    const auto here = [&](int x, int z, int y) { p->pos = MakeVector(x + 0.5f, y + p->boxheight / 2, z + 0.5f); press(HERE); };
    const auto act = [&](int a) { press(a); tick(1); };
    const auto fillBox = [&] { act(FILL); act(PLACE); };   // the step, then its button
    const auto look = [&](float yaw, float pitch) { p->yaw = yaw; p->pitch = pitch; tick(2); };
    const auto show = [&] {
        std::snprintf(d, sizeof d, "stacking %d, locked %d, says \"%s\"", stacking(), locked(), hud->sb->current() ? hud->sb->current()->c_str() : "");
        return d;
    };
    const Box a = arena(), b = {C - 8, C - 4, H - 20, 3, 4, 2};
    // The tools take the hand's block and colour on the way in.
    const auto holding = [&](int t, int c) { leave(); hud->mode = MODE_BUILD; hud->blocktype = t; hud->block_paintcolor = c; enter(); };
    const auto at = [&](Clip& k, int x, int z, int y, int t, int c) { set(k, b.x - a.x + x, b.z - a.z + z, b.y - a.y + y, t, c); };
    here(b.x, b.z, b.y); here(b.x + 2, b.z + 3, b.y + 1);

    Clip k = mix(3, 4, 2, 601);
    hosts(k, 602);
    door(k, 1, 1, 0, TYPE_DOOR1);
    k.hosts.erase(std::remove_if(k.hosts.begin(), k.hosts.end(), [&](const Clip::Host& h) { return k.types[h.at] != TYPE_CUSTOM; }), k.hosts.end());
    Region::tidy(k);
    put(b, k);
    const Clip before = grab(a);
    holding(TYPE_BRICK, 7);
    fillBox();
    Clip want = before;
    for (int x = 0; x < 3; ++x) for (int z = 0; z < 4; ++z) for (int y = 0; y < 2; ++y) at(want, x, z, y, TYPE_BRICK, 7);
    want.hosts.clear();
    bool ok = same(grab(a), want);
    std::string first = diff(grab(a), want);
    act(UNDO);
    check(ok && same(grab(a), before), "Fill makes the box the block in hand, with its colour, and Undo brings it back", first.c_str());

    holding(TYPE_STONE_RAMP1, 0);
    look(0, 0);   // east
    fillBox();
    ok = grab(b, 0).types == std::vector<uint8_t>(24, (uint8_t)(TYPE_STONE_RAMP1 + 3));
    act(UNDO);
    holding(TYPE_DOOR_TOP, 0);
    fillBox();
    ok &= same(grab(a), before);
    holding(HUD_TOOL_SIGN, 0);
    fillBox();
    check(ok && same(grab(a), before), "a filled ramp faces the way a built one would; a door or a tool in hand fills nothing", show());

    {   // Fill's styles on a clip: a box, one 2 wide, and an L with its notch
        const auto filled = [](int nx, int nz, int ny, Region::FillStyle style, bool onlyEmpty, std::vector<uint8_t> shape = {}) {
            Clip c;
            c.size(nx, nz, ny);
            set(c, 0, 0, 0, TYPE_STONE);
            c.columns = std::move(shape);
            std::vector<uint8_t> mask;
            Region::fill(c, style, onlyEmpty, TYPE_GLASS, 0, &mask);
            return (int)std::count(mask.begin(), mask.end(), 1);
        };
        const std::vector<uint8_t> ell = {1, 1, 1, 1, 1, 1, 1, 0, 0};   // 3 x 3 without (2,1) and (2,2)
        const int n[] = {filled(5, 4, 3, Region::SOLID, false), filled(5, 4, 3, Region::HOLLOW, false), filled(5, 4, 3, Region::WALLS, false),
                         filled(2, 5, 3, Region::WALLS, false), filled(2, 5, 3, Region::HOLLOW, false), filled(3, 3, 2, Region::SOLID, false, ell),
                         filled(3, 3, 2, Region::WALLS, false, ell), filled(5, 4, 3, Region::SOLID, true), filled(5, 4, 3, Region::GROUND, true)};
        std::snprintf(d, sizeof d, "%d %d %d %d %d %d %d %d %d", n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8]);
        check(n[0] == 60 && n[1] == 54 && n[2] == 42 && n[3] == 30 && n[4] == 30 && n[5] == 14 && n[6] == 14 && n[7] == 59 && n[8] == 1,
              "Fill's styles take the cells they say, a narrow box is all wall, and a shape's notch is left", d);
    }
    {   // and through the step: the style button goes round, one Undo brings the bytes back
        const Box r = {C - 8, C + 4, H - 20, 5, 4, 3};
        holding(TYPE_BRICK, 7);   // a fresh entry: no step left over
        here(r.x, r.z, r.y); here(r.x + 4, r.z + 3, r.y + 2);
        Clip land;
        land.size(5, 4, 3);
        for (int x = 0; x < 5; ++x) for (int z = 0; z < 4; ++z) set(land, x, z, 0, TYPE_DIRT);
        set(land, 2, 2, 1, TYPE_STONE, 4);
        set(land, 1, 1, 1, TYPE_FLOWER);
        const Clip under = grab(r, 0);
        put(r, land);
        const Clip was = grab(r, 0);
        const auto bricks = [&] { const Clip g = grab(r, 0); return (int)std::count(g.types.begin(), g.types.end(), (uint8_t)TYPE_BRICK); };
        const auto run = [&](int want) {
            fillBox();
            bool fine = !filling() && bricks() == want;
            act(UNDO);
            fine &= same(grab(r, 0), was);
            act(FILL); press(STYLE); press(DONE);
            return fine;
        };
        ok = run(60);
        ok &= run(54);
        ok &= run(42);
        act(FILL);   // Ground
        ok &= filling();
        press(EMPTY);   // Ground refuses it
        press(DONE);
        fillBox();
        ok &= bricks() == 20 && grab(r, 0).types[was.at(2, 2, 1)] == TYPE_BRICK && grab(r, 0).types[was.at(2, 2, 0)] == TYPE_DIRT &&
              grab(r, 0).types[was.at(1, 1, 1)] == TYPE_FLOWER && grab(r, 0).types[was.at(1, 1, 0)] == TYPE_BRICK;
        act(UNDO);
        ok &= same(grab(r, 0), was);
        act(FILL); press(STYLE); press(EMPTY); press(DONE);   // back to Solid
        fillBox();
        ok &= bricks() == 60 - 22 && grab(r, 0).types[was.at(2, 2, 1)] == TYPE_STONE;
        act(UNDO);
        ok &= same(grab(r, 0), was);
        act(FILL); press(EMPTY); press(DONE);
        check(ok && !filling(), "each style and Only empty through the step, one Undo each", show());
        put(r, under);
        here(b.x, b.z, b.y); here(b.x + 2, b.z + 3, b.y + 1);
    }

    hud->mode = MODE_BUILD;
    leave();
    hud->mode = MODE_PAINT;
    hud->paintColor = 12;
    enter();
    act(REPAINT);
    const Clip painted = grab(b);
    Clip plain = grab(b);
    ok = true;
    for (size_t i = 0; i < painted.cells(); ++i) ok &= painted.paints[i] == (painted.types[i] && painted.types[i] != TYPE_CUSTOM ? 12 : 0);
    for (const Clip::Host& h : painted.hosts)
        for (int i = 0; i < h.h.count(); ++i) ok &= h.h.cells[h.h.count() + i] == (h.h.cells[i] ? 12 : 0);
    act(UNDO);
    ok &= same(grab(a), before) && plain.hosts.size() > 0;
    check(ok, "Repaint gives every block in the box the colour in hand, small ones too, and leaves the air", show());

    {   // Replace's matching, on a clip
        Clip c;
        c.size(8, 1, 2);
        for (int i = 0; i < 4; ++i) set(c, i, 0, 0, TYPE_STONE_RAMP1 + i, 3);
        set(c, 4, 0, 0, TYPE_STONE_SIDE1 + 2, 3); set(c, 5, 0, 0, TYPE_STONE_RAMP1, 4); set(c, 6, 0, 0, TYPE_STONE, 3);
        door(c, 7, 0, 0, TYPE_DOOR1 + 2);
        std::vector<uint8_t> mask;
        Clip r = c;
        Region::replace(r, TYPE_STONE_RAMP1 + 1, 3, TYPE_WOOD_RAMP1 + 2, 9, &mask);
        ok = true;
        for (int i = 0; i < 4; ++i) ok &= r.types[r.at(i, 0, 0)] == TYPE_WOOD_RAMP1 + i && r.paints[r.at(i, 0, 0)] == 9 && mask[r.at(i, 0, 0)];
        ok &= r.types[r.at(4, 0, 0)] == TYPE_STONE_SIDE1 + 2 && r.types[r.at(5, 0, 0)] == TYPE_STONE_RAMP1 && r.types[r.at(6, 0, 0)] == TYPE_STONE &&
              !mask[r.at(4, 0, 0)] && !mask[r.at(6, 0, 0)];
        r = c;
        Region::replace(r, TYPE_STONE_SIDE1, 3, TYPE_WOOD_RAMP1, 3, &mask);
        ok &= r.types[r.at(4, 0, 0)] == TYPE_WOOD_SIDE1 + 2 && r.types[r.at(0, 0, 0)] == TYPE_STONE_RAMP1;
        r = c;
        Region::replace(r, TYPE_DOOR_TOP, 0, TYPE_GLASS, 0, &mask);
        ok &= r.types[r.at(7, 0, 0)] == TYPE_GLASS && r.types[r.at(7, 0, 1)] == TYPE_GLASS;
        check(ok, "Replace takes one block and colour: ramps any way round, which they keep, and both halves of a door", "");
    }

    hud->mode = MODE_PAINT;
    leave();
    hud->mode = MODE_BUILD;
    enter();
    const Box gap = {b.x + 3, b.z, b.y, 1, 1, 1};
    Clip mark;
    mark.size(1, 1, 1);
    set(mark, 0, 0, 0, TYPE_GLASS);
    put(gap, mark);
    const Clip src = grab(b, 0), was = grab(a);
    look(0, 0);
    act(STACK);
    ok = stacking() && !locked() && BuildGhost::quads() > 0;
    act(GAP_MORE);
    act(OUT); act(OUT); act(IN); act(OUT);
    const Box span = stackBox();
    ok &= span.x == b.x + 4 && span.nx == 3 * 3 + 2 && span.z == b.z && span.ny == b.ny && same(grab(a), was);
    act(PLACE);
    ok &= locked() && same(grab(a), was);
    look(90, 0);
    ok &= stackBox().x == b.x + 4;   // locked: looking round leaves it
    act(PLACE);
    for (int i = 0; i < 3; ++i) ok &= same(grab({b.x + 4 * (i + 1), b.z, b.y, 3, 4, 2}, 0), src);
    ok &= !stacking() && same(grab(gap, 0), mark);
    act(UNDO);
    check(ok && same(grab(a), was), "Stack repeats the box the way you look, with the gap left alone, as one edit", show());

    look(180, 0);
    act(STACK);
    ok = stackBox().x + stackBox().nx == b.x - 1;   // the gap and the count stay
    look(0, 89);
    ok &= stackBox().y == b.y + b.ny + 1 && stackBox().x == b.x;
    for (int i = 0; i < H; ++i) press(OUT);
    act(PLACE); act(PLACE);
    ok &= stacking() == (H > 64) || same(grab(a), was);
    act(DONE);
    check(ok && !stacking() && active() && same(grab(a), was), "Stack goes any of six ways; too tall for the world, it places nothing", show());

    {   // The block and colour of the tools' own, chosen in the pickers: BuildTools' calls, the hand left alone.
        holding(TYPE_BRICK, 7);
        hud->paintColor = 3;
        const auto handKept = [&] { return hud->blocktype == TYPE_BRICK && hud->block_paintcolor == 7 && hud->paintColor == 3; };
        const auto is = [&](int t, int c) { return BuildTools::block().type == t && BuildTools::block().paint == c; };
        openPicker(false);
        ok = picking() && !active() && inMode() && hud->mode == MODE_PICK_BLOCK && hud->pickerBack == MODE_SELECT;
        openPicker(true);
        ok &= picking() && hud->mode == MODE_PICK_COLOR;
        openPicker(true);
        ok &= active() && !picking() && is(TYPE_BRICK, 7) && handKept();
        check(ok, "the pickers open for the tools, switch, and close back to Select mode with nothing changed", show());

        openPicker(false); picked(false, TYPE_GLASS);
        ok = active() && is(TYPE_GLASS, 0);
        openPicker(true); picked(true, 11);
        ok &= active() && is(TYPE_GLASS, 12) && handKept() && corners() == 2;
        fillBox();
        const Clip glass = grab(b, 0);
        ok &= std::count(glass.types.begin(), glass.types.end(), (uint8_t)TYPE_GLASS) == 24 && std::count(glass.paints.begin(), glass.paints.end(), (uint8_t)12) == 24;
        act(UNDO);
        for (const int no : {(int)TYPE_DOOR_TOP, (int)TYPE_PORTAL_TOP, (int)TYPE_GOLDEN_CUBE, HUD_TOOL_SIGN}) { openPicker(false); picked(false, no); ok &= active() && is(TYPE_GLASS, 12); }
        leave();
        ok &= hud->mode == MODE_BUILD && handKept();
        enter();
        ok &= is(TYPE_BRICK, 7);
        check(ok && same(grab(a), was), "a pick is the tools' block and colour only; what can't fill is refused; entering takes the hand's again", show());

        // In Replace a pick goes to the lit button.
        look(0, 89);
        act(REPLACE);
        ok = replacing();
        openPicker(false); picked(false, TYPE_WOOD);   // This is lit
        ok &= replacing() && is(TYPE_BRICK, 7);
        press(WITH);
        openPicker(false); picked(false, TYPE_GLASS);
        ok &= replacing() && is(TYPE_GLASS, 0);
        openPicker(true); picked(true, 4);
        ok &= replacing() && is(TYPE_GLASS, 5);
        press(DONE);
        check(ok && !replacing() && same(grab(a), was), "in Replace a pick sets This or With, whichever is lit, and the step goes on", show());

        // What ends it with a picker open.
        act(COPY);
        openPicker(false);
        tick(3);
        ok = picking() && pasting() && BuildGhost::quads() > 0;
        hud->closePicker();
        tick(1);
        ok &= active() && pasting() && corners() == 2;
        for (const char* how : {"death", "the pause menu"}) {
            openPicker(false);
            if (*how == 'd') p->dead = true; else hud->inmenu = true;
            tick(1);
            ok &= !picking() && hud->mode == MODE_SELECT;
            p->dead = false;
            hud->inmenu = false;
        }
        openPicker(false);
        hud->mode = MODE_MINE;
        tick(2);
        ok &= !inMode() && !pasting() && !BuildGhost::quads();
        enter();
        openPicker(true);
        BuildTools::reset();
        ok &= hud->mode == MODE_MINE && !inMode() && !corners() && handKept();
        check(ok, "a picker open: the step waits under it; death, the pause menu, another tool and a closing world end it", show());
    }

    set_setting_by_key("build_tools", 0);
    hud->mode = mode;
    hud->blocktype = type;
    hud->block_paintcolor = paint;
    hud->paintColor = colour;
    clear_arena();
    RegionUndo::reset();
    fly_set_state(0);
}
// Every tool on an L: the notch keeps its blocks, small blocks, door, sign and command block, and one Undo brings the rest back.
void section_shapes() {
    using namespace BuildTools;
    char d[400];
    clear_arena();
    RegionUndo::reset();
    eden_fs_remove_tree(Prefab::dir());
    Player* p = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    fly_set_state(2);
    set_setting_by_key("build_tools", 1);
    const int mode = hud->mode, type = hud->blocktype, paint = hud->block_paintcolor;
    hud->mode = MODE_BUILD; hud->blocktype = TYPE_GLASS; hud->block_paintcolor = 7;
    enter();
    const auto act = [&](int a) { onBar(a); tick(1); };
    const auto look = [&](float yaw, float pitch) { p->yaw = yaw; p->pitch = pitch; tick(2); };
    const auto show = [&] {
        const Box q = box();
        std::snprintf(d, sizeof d, "box %d,%d,%d %dx%dx%d, side %d, says \"%s\" %s", q.x - C, q.z - C, q.y, q.nx, q.nz, q.ny, side(),
                      hud->sb->current() ? hud->sb->current()->c_str() : "", why.c_str());
        return d;
    };
    const Box a = arena(), b = {C - 20, C - 20, H - 24, 6, 7, 5};
    std::vector<uint8_t> ell(42, 1);
    for (int x = 3; x < 6; ++x) for (int z = 4; z < 7; ++z) ell[(size_t)x * 7 + z] = 0;
    const auto inShape = [&](const Box& at, int x, int z) {   // of the arena
        x += a.x - at.x; z += a.z - at.z;
        return x >= 0 && z >= 0 && x < 6 && z < 7 && ell[(size_t)x * 7 + z];
    };
    // The arena apart from the L at `at` (or the L alone): what else must be as it was.
    const auto part = [&](Clip k, const Box& at, bool shape) {
        const auto drop = [&](int i) {
            const int y = i % k.ny + a.y - at.y;
            return (inShape(at, i / k.ny / k.nz, i / k.ny % k.nz) && y >= 0 && y < at.ny) != shape;
        };
        for (int i = 0; i < (int)k.cells(); ++i) if (drop(i)) k.types[i] = k.paints[i] = 0;
        k.hosts.erase(std::remove_if(k.hosts.begin(), k.hosts.end(), [&](const Clip::Host& h) { return drop(h.at); }), k.hosts.end());
        return k;
    };
    Clip k = mix(6, 7, 5, 801);
    Rng r = {802};
    for (const int z : {2, 5}) {   // one of each in the L, and in its notch
        for (int y = 0; y < 5; ++y) { set(k, 4, z, y, TYPE_BRICK); set(k, 5, z, y, TYPE_DIRT); }
        door(k, 4, z, 0, TYPE_DOOR1 + 1);
        set(k, 4, z, 2, TYPE_STEEL);
        host(k, 4, z, 3, 4, r);
        host(k, 5, z, 4, 2, r, TYPE_BRICK);
        k.hosts.back().h.cells[k.hosts.back().h.count()] = 0;   // a small brick without paint, for Replace
    }
    put(b, k);
    WorldTrailer* t = trailer();
    const auto steel = [&](int z) { return TrailerPos::fromTerrainArgs(b.x + 4, b.z + z, b.y + 2); };
    for (const int z : {2, 5}) {
        t->addSign(TrailerPos::fromTerrainArgs(b.x + 5, b.z + z, b.y + 1), 3, 5, 0, "L");
        t->addCmd(steel(z), "say hi");
    }
    const Clip before = grab(a), rest = part(before, b, false), inside = part(before, b, true), piece = grab(b, 0);
    const std::vector<uint8_t> records = t->encode();
    const auto notchRecords = [&] { return t->signCount() == 1 && t->sign(0).pos() == TrailerPos::fromTerrainArgs(b.x + 5, b.z + 5, b.y + 1) && t->cmdCount() == 1 && t->cmd(0).pos() == steel(5); };
    const auto restKept = [&] { return same(part(grab(a), b, false), rest); };
    const auto back = [&] { act(UNDO); return same(grab(a), before) && t->encode() == records && !RegionUndo::can(false); };
    BuildTools::select(b, std::vector<uint8_t>(ell));

    act(COPY);
    Clip want = piece;
    for (int i = 0; i < (int)want.cells(); ++i) if (!ell[(size_t)i / 5]) want.types[i] = want.paints[i] = 0;
    want.hosts.erase(std::remove_if(want.hosts.begin(), want.hosts.end(), [&](const Clip::Host& h) { return !ell[(size_t)h.at / 5]; }), want.hosts.end());
    const int blocks = (int)(want.cells() - std::count(want.types.begin(), want.types.end(), 0));
    std::erase_if(want.signs, [&](const auto& s) { return !ell[(size_t)s.at / 5]; });
    std::erase_if(want.cmds, [&](const auto& c) { return !ell[(size_t)c.at / 5]; });
    std::snprintf(d, sizeof d, "Copied %d blocks, 1 sign and 1 command", blocks);
    bool ok = hud->sb->current() && *hud->sb->current() == d && want.hosts.size() == 2 && piece.hosts.size() == 4;
    check(ok && clipboard().columns == ell && same(clipboard(), want) && same(grab(a), before), "Copy of an L takes and counts nothing of its notch", show());
    act(DONE);

    act(CUT);
    ok = same(clipboard(), want) && restKept() && notchRecords();
    const Clip hole = part(grab(a), b, true);
    ok &= std::count(hole.types.begin(), hole.types.end(), 0) == (long)hole.cells();
    act(DONE);
    ok &= back();
    check(ok, "Cut of an L leaves the notch as it was, sign and command block too, and Undo the rest", show());
    act(CLEAR);
    ok = restKept() && notchRecords() && same(part(grab(a), b, true), hole);
    check(back() && ok, "so does Clear", show());

    std::string bad;
    for (int style = 0; style < Region::FILL_STYLES; ++style) {
        act(FILL); act(PLACE);
        const Clip now = part(grab(a), b, true);
        const long n = std::count(now.types.begin(), now.types.end(), (uint8_t)TYPE_GLASS);
        const bool fine = style == Region::SOLID ? n == 33 * 5 : style == Region::GROUND ? n >= 30 : n >= 20 * 5 && n < 33 * 5;
        if (!fine || !restKept()) bad += "style " + std::to_string(style) + ": " + std::to_string(n) + "; ";
        if (!back()) bad += "undo; ";
        act(FILL); onBar(STYLE); act(DONE);
    }
    check(bad.empty(), "each Fill style keeps to an L", bad.c_str());

    act(REPAINT);
    ok = restKept() && !same(grab(a), before);
    ok &= back();
    act(REPLACE); onBar(THIS);
    openPicker(false); picked(false, TYPE_BRICK);   // This: brick without paint. With: glass painted 7
    act(PLACE);
    Clip now = grab(a);
    int left = 0;
    const Clip in = part(now, b, true);
    for (size_t i = 0; i < in.cells(); ++i) left += in.types[i] == TYPE_BRICK && !in.paints[i];
    for (const Clip::Host& h : in.hosts) for (int i = 0; i < h.h.count(); ++i) left += h.h.cells[i] == TYPE_BRICK && !h.h.cells[h.h.count() + i];
    ok &= !left && restKept() && !same(in, inside);
    check(back() && ok, "Repaint and Replace keep to an L, small blocks too", show());

    // Stack onto glass: two Ls to the east a gap apart, then one on top, whose notch and gap stay glass.
    Clip glass;
    glass.size(48, 48, 26);
    std::fill(glass.types.begin(), glass.types.end(), (uint8_t)TYPE_GLASS);
    Clip land = before;
    for (int i = 0; i < (int)land.cells(); ++i) {
        const int x = i / 26 / 48 + a.x - b.x, z = i / 26 % 48 + a.z - b.z, y = i % 26 + a.y - b.y;
        if (x < 0 || z < 0 || y < 0 || x >= 6 || z >= 7 || y >= 5) land.types[i] = TYPE_GLASS;
    }
    put(a, land, Region::EXACT);
    const Clip start = grab(a);
    bad.clear();
    for (const bool east : {true, false}) {
        look(0, east ? 0 : 89);
        act(STACK);
        if (east) { onBar(GAP_MORE); onBar(OUT); }
        act(PLACE); act(PLACE);
        Clip expect = start;
        expect.hosts.clear();
        for (const Clip::Host& h : start.hosts) expect.hosts.push_back(h);
        for (int copy = 1; copy <= (east ? 2 : 1); ++copy)
            for (int x = 0; x < 6; ++x)
                for (int z = 0; z < 7; ++z)
                    for (int y = 0; y < 5; ++y) {
                        if (!ell[(size_t)x * 7 + z]) continue;
                        const int s = want.at(x, z, y), o = expect.at(b.x - a.x + x + (east ? copy * 7 : 0), b.z - a.z + z, b.y - a.y + y + (east ? 0 : 5));
                        expect.types[o] = want.types[s]; expect.paints[o] = want.paints[s];
                        if (const SmallHost* h = want.hostAt(s)) expect.hosts.push_back({o, *h});
                    }
        std::sort(expect.hosts.begin(), expect.hosts.end(), [](const Clip::Host& i, const Clip::Host& j) { return i.at < j.at; });
        if (!same(grab(a), expect)) bad += (east ? "east: " : "up: ") + diff(grab(a), expect) + "; ";
        if (t->signCount() != (east ? 4 : 3) || t->cmdCount() != (east ? 4 : 3)) bad += strf("%d signs, %d commands; ", (int)t->signCount(), (int)t->cmdCount());
        act(UNDO);
        if (!same(grab(a), start) || t->encode() != records) bad += "undo; ";
        act(STACK);
        if (east) { onBar(GAP_LESS); onBar(IN); }
        act(DONE);
    }
    check(bad.empty(), "Stack repeats an L, not the box round it", (bad + show()).c_str());

    const auto button = [&](int i) { CGRect q; if (GLDialog::buttonRect(i, &q)) ui_tap_rect(q); tick(2); };
    act(PREFABS); tick(2);
    CGRect q;
    if (ModMenuScreen::rowControlRect(PrefabMenu::saveRow(), &q)) ui_tap_rect(q);
    tick(2);
    button(0);
    ModMenuScreen::back(); tick(2);
    Prefab::Loaded l;
    ok = Prefab::load("Prefab 1.epfab", &l, &why) && l.clip.columns == ell && same(l.clip, want) && l.origin.x == b.x && l.origin.z == b.z && l.origin.y == b.y;
    check(ok, "Save writes the L with its shape", (show() + diff(l.clip, want)).c_str());

    look(0, -30);
    onBar(OUT);
    Box now2 = box();
    ok = side() == 3 && now2.x == b.x && now2.nx == 6 && now2.nz == 7 && now2.y == b.y && now2.ny == 6;   // the player is above it
    onBar(IN);
    onBar(MOVE); tick(1);
    look(0, 0);
    onBar(OUT);
    now2 = box();
    ok &= now2.x == b.x + 1 && now2.nx == 6 && now2.ny == 5 && wholeBox();
    Clip moved;
    ok &= BuildTools::readBox(&moved, Region::EXACT, &why) && moved.columns == ell;
    onBar(MOVE);
    p->pos = MakeVector(C + 0.5f, H - 14.0f, C + 0.5f);
    onBar(HERE);
    ok &= corners() == 1 && BuildTools::readBox(&moved, Region::EXACT, &why) && moved.cells() == 1 && moved.columns.empty();
    check(ok, "Out and In move the top and bottom of a shape, Move box all of it, and a new corner ends it", show());

    set_setting_by_key("build_tools", 0);
    hud->mode = mode; hud->blocktype = type; hud->block_paintcolor = paint;
    eden_fs_remove_tree(Prefab::dir());
    clear_arena();
    RegionUndo::reset();
    fly_set_state(0);
}
// The list of prefabs, through its rows and dialogs, and from one box to another.
// Polygon: the points, Undo and Redo of them, closing, and what it leaves alone. Taps are mode_tools.cpp's.
void section_polygon() {
    using namespace BuildTools;
    char d[400];
    clear_arena();
    RegionUndo::reset();
    Player* p = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    fly_set_state(2);
    set_setting_by_key("build_tools", 1);
    const int mode = hud->mode;
    hud->mode = MODE_BUILD;
    enter();
    const int X = C - 16, Z = C - 16, Y = H - 22;
    const auto point = [&](int x, int z, int y) { p->pos = MakeVector(X + x + 0.5f, Y + y + p->boxheight / 2, Z + z + 0.5f); p->vel = MakeVector(0, 0, 0); press(HERE); };
    const auto points = [&](std::initializer_list<std::array<int, 3>> all) { for (const auto& a : all) point(a[0], a[1], a[2]); };
    const auto is = [&](const Box& b) { const Box a = box(); return a.x == X + b.x && a.z == Z + b.z && a.y == Y + b.y && a.nx == b.nx && a.nz == b.nz && a.ny == b.ny; };
    const auto says = [&](const char* what) { return hud->sb->current() && hud->sb->current()->find(what) != std::string::npos; };
    const auto show = [&] {
        const Box b = box();
        std::snprintf(d, sizeof d, "outlining %d, %d points, corners %d, box %d,%d,%d %dx%dx%d, says \"%s\"", outlining(), BuildTools::points(), corners(), b.x - X, b.z - Z, b.y - Y,
                      b.nx, b.nz, b.ny, hud->sb->current() ? hud->sb->current()->c_str() : "");
        return d;
    };
    put({X - 2, Z - 2, Y - 2, 16, 16, 12}, mix(16, 16, 12, 991));
    const Clip before = grab(arena());

    point(0, 0, 0); point(3, 3, 1);
    press(POLYGON);
    bool ok = outlining() && focused() == PLACE && !ready(PLACE) && !ready(UNDO) && shown(HERE) && !shown(OUT) && !shown(POLYGON);
    points({{1, 1, 0}, {9, 1, 2}});
    press(PLACE);
    ok &= outlining() && says("3 points");
    point(1, 1, 5);                              // the first point again: too early
    ok &= outlining() && BuildTools::points() == 2;
    point(9, 1, 4);                              // the last one again
    ok &= BuildTools::points() == 2;
    tick(2);
    press(DONE);
    check(ok && !outlining() && active() && corners() == 2 && is({0, 0, 0, 4, 4, 2}) && same(grab(arena()), before), "Cancel gives an outline up, and the box from before is still there", show());

    // An L over uneven land: 1 to 3 up. Undo and Redo are of the points, not of the world.
    press(CLEAR); tick(1);
    const Clip cleared = grab(arena());
    press(POLYGON);
    points({{1, 1, 1}, {9, 1, 3}, {9, 4, 2}, {5, 5, 2}});
    press(UNDO); press(UNDO); tick(1);
    ok = BuildTools::points() == 2 && ready(REDO);
    press(REDO); tick(1);
    ok &= BuildTools::points() == 3 && same(grab(arena()), cleared);
    points({{4, 4, 1}});
    ok &= !ready(REDO);
    points({{4, 9, 1}, {1, 9, 1}});
    tick(2);
    BuildTools::render(); BuildTools::renderBox();
    point(1, 1, 6);                              // the first column again closes it
    tick(1);
    ok &= !outlining() && !BuildTools::points() && corners() == 2 && is({1, 1, 1, 9, 9, 3});
    BuildTools::render(); BuildTools::renderBox();
    Region::Box fb;
    std::vector<uint8_t> want;
    ok &= Region::footprint({{1, 1}, {9, 1}, {9, 4}, {4, 4}, {4, 9}, {1, 9}}, &fb, &want);
    Clip k;
    ok &= BuildTools::readBox(&k, Region::EXACT, &why) && k.columns == want && !want.empty();
    check(ok, "points on uneven land make a shape from the lowest to the highest; Undo and Redo are of the points", show());
    press(UNDO); tick(1);
    check(same(grab(arena()), before), "closed, Undo is of the world again", show());

    // Raised, then cleared: only its columns change.
    p->yaw = 0; p->pitch = -80;
    p->pos = MakeVector(X + 3, Y + 16, Z + 3);
    tick(2);
    press(OUT); press(OUT);
    ok = is({1, 1, 1, 9, 9, 5});
    press(CLEAR); tick(1);
    Clip expect = before;
    const Box a = arena();
    for (int x = 0; x < 9; ++x) for (int z = 0; z < 9; ++z) for (int y = 0; y < 5; ++y)
        if (want[(size_t)x * 9 + z]) set(expect, X + 1 + x - a.x, Z + 1 + z - a.z, Y + 1 + y - a.y, 0);
    ok &= same(grab(a), expect);
    const std::string left = ok ? "" : diff(grab(a), expect);
    press(UNDO); tick(1);
    check(ok && same(grab(a), before), "raised, it is cleared in its shape and no further", (show() + left).c_str());

    // A figure of eight, a line, a square.
    press(POLYGON);
    points({{0, 0, 0}, {8, 8, 0}, {8, 0, 0}, {0, 8, 0}});
    press(PLACE);
    ok = is({0, 0, 0, 9, 9, 1}) && BuildTools::readBox(&k, Region::EXACT, &why) && k.has(8, 4) && k.has(4, 4) && k.has(0, 4) && !k.has(4, 0) && !k.has(4, 8);
    const std::string eight = show();
    press(POLYGON);
    points({{0, 0, 0}, {8, 0, 0}, {4, 0, 0}});
    press(PLACE);
    ok &= is({0, 0, 0, 9, 1, 1});
    press(POLYGON);
    points({{0, 0, 0}, {8, 0, 0}, {8, 8, 0}, {0, 8, 0}});
    press(PLACE);
    ok &= is({0, 0, 0, 9, 9, 1}) && BuildTools::readBox(&k, Region::EXACT, &why) && k.columns.empty();
    check(ok, "a crossing outline, a line and a square close too, the square as a plain box", (eight + "; " + show()).c_str());

    press(POLYGON);
    for (int i = 0; i < MAX_POINTS + 2; ++i) point(i & 1 ? 9 : 2, i / 2, 0);
    ok = BuildTools::points() == MAX_POINTS && says("at most");
    press(DONE);
    press(POLYGON);
    points({{0, 0, 0}, {4000, 0, 0}, {4000, 4000, 0}});
    press(PLACE);
    ok &= outlining() && says("too big") && is({0, 0, 0, 9, 9, 1});
    press(DONE);
    press(POLYGON);
    points({{0, 0, 0}, {300, 0, 0}, {300, 3, 0}});   // past the loaded area
    press(PLACE);
    ok &= !outlining() && corners() == 2;
    p->pos = MakeVector(X + 3, Y + 16, Z + 3);
    press(CLEAR); tick(1);
    check(ok && same(grab(a), before), "33 points, a shape too big and one past the loaded area are refused", show());

    // Left half way: by another tool, by leaving, by the setting.
    std::string bad;
    for (int way = 0; way < 3; ++way) {
        if (!active()) enter();
        press(POLYGON);
        points({{1, 1, 0}, {5, 1, 0}, {5, 5, 0}});
        if (way == 0) hud->mode = MODE_MINE;
        else if (way == 1) toggle();
        else set_setting_by_key("build_tools", 0);
        tick(2);
        if (active() || outlining() || BuildTools::points()) bad += "way " + std::to_string(way) + "; ";
    }
    check(bad.empty(), "another tool, leaving and the setting end it half way", bad.c_str());

    hud->mode = mode;
    clear_arena();
    RegionUndo::reset();
    fly_set_state(0);
}
void section_prefabs() {
    using namespace BuildTools;
    const auto press = [](int a) { onBar(a); };
    char d[400];
    clear_arena();
    RegionUndo::reset();
    eden_fs_remove_tree(Prefab::dir());
    Player* p = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    fly_set_state(2);
    set_setting_by_key("build_tools", 1);
    enter();
    const auto here = [&](int x, int z, int y) { p->pos = MakeVector(x + 0.5f, y + p->boxheight / 2, z + 0.5f); press(HERE); };
    const auto button = [&](int i) { CGRect r; if (GLDialog::buttonRect(i, &r)) ui_tap_rect(r); tick(2); };
    const auto row = [&](int i) {
        CGRect r;
        if (i < 0) return;
        ModMenuScreen::showRow(i);
        if (ModMenuScreen::rowControlRect(i, &r)) ui_tap_rect(r);
        tick(2);
    };
    const auto listed = [] { return ModMenuScreen::serial() == PrefabMenu::SERIAL; };
    const auto show = [&] {
        std::string names;
        for (const Prefab::Entry& e : Prefab::list()) names += e.file + ", ";
        std::snprintf(d, sizeof d, "listed %d, dialog %d, rows %d, files %spasting %d, says \"%s\" %s", listed(), GLDialog::active(), ModMenuScreen::rowCount(),
                      names.c_str(), pasting(), hud->sb->current() ? hud->sb->current()->c_str() : "", why.c_str());
        return d;
    };
    const Box a = arena(), b = {C - 20, C - 20, H - 20, 5, 7, 4};
    Clip k = mix(5, 7, 4, 701);
    hosts(k, 702);
    door(k, 1, 1, 0, TYPE_DOOR1 + 1);
    set(k, 2, 2, 1, TYPE_CLOUD); set(k, 3, 2, 1, TYPE_BRICK);
    k.hosts.erase(std::remove_if(k.hosts.begin(), k.hosts.end(), [&](const Clip::Host& h) { return k.types[h.at] != TYPE_CUSTOM; }), k.hosts.end());
    const int id = BlockRegistry::acquire(kModA, &why);   // stands for brick painted 2
    set(k, 2, 2, 1, id, 0);
    put(b, k, Region::EXACT);
    Clip want = grab(b, 0);
    const int blocks = (int)(want.cells() - std::count(want.types.begin(), want.types.end(), 0));
    const Clip before = grab(a);

    press(PREFABS); tick(3);
    bool ok = listed() && Prefab::list().empty();
    row(PrefabMenu::saveRow());
    ok &= !GLDialog::active();
    ModMenuScreen::back(); tick(2);
    check(ok && !listed() && active(), "the list opens without a box and saves nothing then", show());

    here(b.x, b.z, b.y); here(b.x + 4, b.z + 6, b.y + 3);
    press(PREFABS); tick(3);
    row(PrefabMenu::saveRow());
    ok = GLDialog::active();
    button(0);
    std::vector<Prefab::Entry> all = Prefab::list();
    ok &= listed() && all.size() == 1 && all[0].name == "Prefab 1" && all[0].nx == 5 && all[0].nz == 7 && all[0].ny == 4 && PrefabMenu::rowOf("Prefab 1") > 0;
    Prefab::Loaded l;
    ok &= Prefab::load("Prefab 1.epfab", &l, &why) && l.origin.x == b.x && l.origin.z == b.z && l.origin.y == b.y && !l.standIns;
    Prefab::stock(&want);
    check(ok && same(l.clip, want) && want.types[want.at(2, 2, 1)] == TYPE_BRICK && want.paints[want.at(2, 2, 1)] == 2 && same(grab(a), before),
          "Save writes the box to a file, small blocks too, its mod blocks as their stand-ins", (show() + diff(l.clip, want)).c_str());

    tick(3);
    eden_fs_copy(Prefab::dir() + "/Prefab 1.epfab", Prefab::dir() + "/House.EPFAB");
    eden_fs_write_atomic(Prefab::dir() + "/Broken.epfab", "EPFAB\1nothing", 13);
    eden_fs_write_atomic(Prefab::dir() + "/notes.txt", "x", 1);
    eden_fs_write_atomic(Prefab::dir() + "/._House.epfab", "x", 1);
    eden_fs_make_dirs(Prefab::dir() + "/Folder.epfab");
    ModMenuScreen::back(); tick(2);
    press(PREFABS); tick(6);
    all = Prefab::list();
    ok = all.size() == 3 && all[0].name == "Broken" && !all[0].why.empty() && all[1].name == "House" && all[1].why.empty() && all[2].name == "Prefab 1";
    check(ok && PrefabMenu::rowOf("House") > 0, "files put in the folder are listed; a broken one says so and hides none", show());

    row(PrefabMenu::rowOf("House"));
    button(1);                         // Rename
    g_tickInput = true;                // what is typed comes by the input tick
    push_text(" b");
    tick(2);
    g_tickInput = false;
    button(0);
    ok = PrefabMenu::rowOf("House b") > 0 && PrefabMenu::rowOf("House") < 0;
    ok &= !Prefab::rename("House b.epfab", "prefab 1", &why) && !why.empty() && Prefab::rename("House b.epfab", "HOUSE B", &why) && Prefab::list()[1].name == "HOUSE B";
    ok &= Prefab::taken("house b") && Prefab::freeName() == "Prefab 2";
    check(ok, "Rename moves the file, never over another, and may change only the case", show());
    row(PrefabMenu::rowOf("Broken"));
    button(0);
    button(0);
    all = Prefab::list();
    check(all.size() == 2 && listed() && PrefabMenu::rowOf("Broken") < 0, "Delete asks, then deletes", show());

    row(PrefabMenu::rowOf("Prefab 1"));
    button(0);                         // Place
    ok = !listed() && pasting() && same(clipboard(), want) && BuildGhost::quads() > 0;
    p->pos = MakeVector(C + 0.5f, H - 14.0f, C + 12.5f);
    p->yaw = 0; p->pitch = 0;
    tick(3);
    press(PLACE); press(PLACE); tick(1);
    const Region::Result none;
    (void)none;
    ok &= RegionUndo::can(false);
    press(UNDO); tick(1);
    check(ok && same(grab(a), before) && blocks > 60, "Place goes on to the paste step with it, and Undo takes it back", show());
    press(DONE);

    // A shaped one: its missing columns leave the world's blocks, air or not.
    Clip s = want;
    s.columns.assign(35, 1);
    s.columns[2 * 7 + 3] = 0;
    for (int y = 0; y < 4; ++y) set(s, 2, 3, y, 0);
    s.hosts.erase(std::remove_if(s.hosts.begin(), s.hosts.end(), [&](const Clip::Host& h) { return s.types[h.at] != TYPE_CUSTOM; }), s.hosts.end());
    Clip glass;
    glass.size(48, 48, 26);
    std::fill(glass.types.begin(), glass.types.end(), (uint8_t)TYPE_GLASS);
    put(a, glass, Region::EXACT);
    BuildTools::paste(Clip(s), "shaped");
    p->pos = MakeVector(C + 0.5f, H - 14.0f, C + 0.5f);
    tick(2);
    press(PLACE); tick(1);
    const Box to = pasteBox();
    press(PLACE); tick(1);
    int kept = 0;
    for (int y = 0; y < 4; ++y) kept += at(to.x + 2, to.z + 3, to.y + y) == TYPE_GLASS;
    const Clip got = grab(to);
    int wrong = 0;
    for (int i = 0; i < (int)s.cells(); ++i) wrong += s.columns[(size_t)i / 4] && got.types[i] != s.types[i];
    std::snprintf(d, sizeof d, "%d kept, %d wrong, says \"%s\"", kept, wrong, hud->sb->current() ? hud->sb->current()->c_str() : "");
    check(kept == 4 && !wrong, "a shaped prefab leaves the columns outside its shape alone", d);
    press(DONE);

    press(PREFABS); tick(2);
    set_setting_by_key("build_tools", 0);
    tick(2);
    check(!listed() && !active(), "the setting off closes the list", show());
    eden_fs_remove_tree(Prefab::dir());
    clear_arena();
    RegionUndo::reset();
    fly_set_state(0);
}
// Select mode's box and Clear, by BuildTools' own calls (the inputs are mode_tools.cpp's).
void section_tools() {
    using namespace BuildTools;
    const auto press = [](int a) { onBar(a); };
    char d[300];
    clear_arena();
    RegionUndo::reset();
    Player* p = World::getWorld->player;
    Hud* hud = World::getWorld->hud;
    fly_set_state(2);   // noclip: it stays where it is put
    const auto stand = [&](float x, float y, float z, float yaw, float pitch) {   // the eye there
        for (int i = 0; i < 3; ++i) {
            p->pos = MakeVector(x, y - (i ? World::getWorld->cam->py - p->pos.y : 0), z);
            p->vel = MakeVector(0, 0, 0);
            p->yaw = yaw; p->pitch = pitch;
            tick(1);
        }
    };
    const auto here = [&](int x, int z, int y) { p->pos = MakeVector(x + 0.5f, y + p->boxheight / 2, z + 0.5f); press(HERE); };
    const auto is = [&](const Box& b) { const Box a = box(); return a.x == b.x && a.z == b.z && a.y == b.y && a.nx == b.nx && a.nz == b.nz && a.ny == b.ny; };
    const auto show = [&] {
        const Box b = box();
        std::snprintf(d, sizeof d, "mode %d, corners %d, box %d,%d,%d %dx%dx%d, side %d", hud->mode, corners(), b.x - C, b.z - C, b.y, b.nx, b.nz, b.ny, side());
        return d;
    };
    const Box a = arena(), b = {C - 3, C - 4, H - 18, 5, 7, 4};
    put({C - 8, C - 8, H - 22, 16, 16, 12}, mix(16, 16, 12, 77));
    const Clip before = grab(a);

    hud->mode = MODE_PAINT;
    enter();
    bool ok = !active() && !available();
    set_setting_by_key("build_tools", 1);
    ok &= available() && !active();
    enter();
    press(CLEAR); press(OUT); tick(2);
    check(ok && active() && !corners() && same(grab(a), before), "Select mode opens only with its setting on; without a box nothing happens", show());

    here(b.x, b.z + 6, b.y);
    ok = corners() == 1 && is({b.x, b.z + 6, b.y, 1, 1, 1});
    here(b.x + 4, b.z, b.y + 3);
    check(ok && corners() == 2 && is(b), "two corners make the box, whichever way round", show());

    const float mx = b.x + 2.5f, my = b.y + 2.1f, mz = b.z + 3.5f;
    const struct { float x, y, z, yaw, pitch; int side; const char* from; } looks[] = {
        {mx - 9, my, mz, 0, 0, 0, "west"}, {mx + 9, my, mz, 180, 0, 1, "east"}, {mx, my, mz - 9, 90, 0, 4, "north"}, {mx, my, mz + 9, -90, 0, 5, "south"},
        {mx, my + 9, mz, 0, -89, 3, "above"}, {mx, my - 9, mz, 0, 89, 2, "below"},
        {mx, my, mz, 0, 0, 1, "inside, east"}, {mx, my, mz, -90, 0, 4, "inside, north"}, {mx, my, mz, 0, 89, 3, "inside, up"},
        {mx - 9, my, mz + 30, 0, 0, 0, "past it"}, {mx - 9, my, mz, 180, 0, 0, "away from it"}};
    std::string bad;
    for (const auto& l : looks) {
        stand(l.x, l.y, l.z, l.yaw, l.pitch);
        const int s = side(), axis = l.side / 2;
        Box out = b;
        (axis == 0 ? out.nx : axis == 1 ? out.ny : out.nz)++;
        if (!(l.side & 1)) (axis == 0 ? out.x : axis == 1 ? out.y : out.z)--;
        press(OUT);
        const bool grew = is(out);
        press(IN);
        if (s != l.side || !grew || !is(b)) bad += std::string(l.from) + ": side " + std::to_string(s) + "; ";
    }
    check(bad.empty(), "Out and In move the side looked at, from outside, inside and past the box", bad.c_str());

    stand(mx - 9, my, mz, 0, 0);
    for (int i = 0; i < 9; ++i) press(IN);
    ok = is({b.x + 4, b.z, b.y, 1, 7, 4});
    for (int i = 0; i < 4; ++i) press(OUT);
    press(MOVE); tick(1);
    press(OUT); press(OUT);
    ok &= wholeBox() && is({b.x + 2, b.z, b.y, 5, 7, 4});
    press(IN); press(IN);
    stand(mx, my - 30, mz, 0, 89);
    for (int i = 0; i < H; ++i) press(OUT);
    const bool top = is({b.x, b.z, H - 4, 5, 7, 4});
    for (int i = 0; i < 2 * H; ++i) press(IN);
    ok &= top && is({b.x, b.z, 0, 5, 7, 4});
    for (int i = 0; i < b.y; ++i) press(OUT);
    press(MOVE); tick(1);
    check(ok && !wholeBox() && is(b), "a side stops at one block, Move box keeps the size, and neither leaves the world", show());

    stand(mx - 9, my, mz, 0, 0);
    hold(OUT, true, BY_KEY); hold(OUT, true, BY_PAD);
    const bool once = box().nx == 7;   // a step for each press
    tick(60);                       // a second: after 0.4 s, ten a second
    const int grown = box().nx;
    hold(OUT, false, BY_KEY); tick(12);
    const bool other = box().nx > grown;
    letGo(BY_PAD);
    const int last = box().nx;
    tick(60);
    std::snprintf(d, sizeof d, "after a second %d, then %d, at rest %d", grown, last, box().nx);
    check(once && grown >= 12 && grown <= 14 && other && box().nx == last, "a held Out goes on until every input has let go", d);
    here(b.x, b.z, b.y);
    here(b.x + 4, b.z + 6, b.y + 3);

    Clip want = before;
    for (int x = 0; x < b.nx; ++x) for (int z = 0; z < b.nz; ++z) for (int y = 0; y < b.ny; ++y) set(want, b.x - a.x + x, b.z - a.z + z, b.y - a.y + y, 0);
    press(CLEAR);
    ok = same(grab(a), before);     // it waits for the frame
    tick(1);
    std::string first = diff(grab(a), want);
    ok &= same(grab(a), want);
    press(UNDO); tick(1);
    ok &= same(grab(a), before);
    press(REDO); tick(1);
    ok &= same(grab(a), want);
    press(UNDO); tick(1);
    check(ok && same(grab(a), before), "Clear empties the box and nothing else; Undo and Redo", first.empty() ? diff(grab(a), before).c_str() : first.c_str());

    here(C - 100, C - 100, 0);
    here(C + 100, C + 100, H - 1);
    const size_t held = RegionUndo::bytes();
    press(CLEAR); tick(1);
    ok = same(grab(a), before) && RegionUndo::bytes() == held && corners() == 2;
    leave();
    ok &= hud->mode == MODE_PAINT;
    enter();
    ok &= active() && corners() == 2 && RegionUndo::bytes() > 0;
    check(ok, "a box too big is left alone, and is still there the next time", show());

    // Ended by something other than Done: another tool from the wheel, a photo.
    here(b.x, b.z, b.y); here(b.x + 4, b.z + 6, b.y + 3);
    stand(mx - 9, my, mz, 0, 0);
    bad.clear();
    for (int photo = 0; photo < 2; ++photo) {
        enter();
        press(photo ? STACK : COPY); tick(1);
        if (!pasting() && !stacking()) bad += "no step; ";
        press(PLACE);
        hold(OUT, true, BY_KEY);
        if (photo) eden_take_screenshot(); else hud->mode = MODE_MINE;
        tick(3);
        if (active() || pasting() || stacking() || locked() || BuildGhost::quads()) bad += photo ? "a photo; " : "a tool; ";
        enter();
        const Box was = box();
        tick(60);
        if (!active() || corners() != 2 || !is(was)) bad += "the box; ";
    }
    press(PREFABS); tick(2);
    hud->mode = MODE_MINE;
    tick(2);
    if (PrefabMenu::isOpen()) bad += "the list; ";
    check(bad.empty(), "another tool or a photo ends the step, the list and a held button; the box stays", bad.c_str());

    enter();
    here(b.x, b.z, b.y); here(b.x + 4, b.z + 6, b.y + 3);
    p->dead = true;
    for (int act : {(int)CLEAR, (int)FILL, (int)UNDO, (int)HERE, (int)COPY}) { press(act); tick(1); }
    ok = same(grab(a), before) && is(b) && !pasting();
    p->dead = false;
    press(CLEAR); tick(1);
    ok &= !same(grab(a), before);
    press(UNDO); tick(1);
    check(ok && same(grab(a), before), "the dead build nothing", show());

    BuildTools::render();
    const int labels = GLW::hintLabelsHeld();
    const long textures = R::texLiveCount();
    for (int i = 0; i < 40; ++i) { press(OUT); BuildTools::render(); }
    std::snprintf(d, sizeof d, "%d labels, %ld textures, then %d, %ld", labels, textures, GLW::hintLabelsHeld(), R::texLiveCount());
    check(GLW::hintLabelsHeld() == labels && R::texLiveCount() == textures, "forty sizes on the box's label keep no texture each", d);

    hud->mode = MODE_PAINT;
    tick(1);
    set_setting_by_key("build_tools", 0);
    check(!active() && hud->mode == MODE_PAINT && !corners() && !RegionUndo::bytes(), "the setting off ends it all and holds nothing", show());

    set_setting_by_key("build_tools", 1);   // for section_reopen: a box when the world closes
    enter();
    here(b.x, b.z, b.y); here(b.x + 4, b.z + 6, b.y + 3);
    press(COPY); tick(1);
    leave();
    hud->mode = MODE_BUILD;
    fly_set_state(0);
}
bool section_reopen(const char* name) {
    char d[300];
    clear_arena();
    const Box b = {C - 12, C - 11, H - 26, 25, 23, 22}, a = arena();
    Clip k = mix(b.nx, b.nz, b.ny, 301);
    hosts(k, 302);
    for (int i = 0; i < 4; ++i) { door(k, 4 * i, 3, 4, TYPE_DOOR1 + i, i); door(k, 4 * i, 7, 4, TYPE_PORTAL1 + i, 1 + i); set(k, 5 * i, 12, 9, TYPE_LIGHTBOX, 7 * i); }
    set(k, 20, 20, 5, TYPE_WATER); set(k, 21, 20, 5, BlockRegistry::idOf(kModA), 2);
    k.hosts.erase(std::remove_if(k.hosts.begin(), k.hosts.end(), [&](const Clip::Host& h) { return k.types[h.at] != TYPE_CUSTOM; }), k.hosts.end());
    Region::tidy(k);
    const bool ok = RegionUndo::edit(b.x, b.z, b.y, k, Region::EXACT, nullptr, nullptr, &why) && back() == RegionUndo::DONE && back(true) == RegionUndo::DONE;
    const bool held = RegionUndo::can(false) && RegionUndo::bytes();
    Clip hung = block(TYPE_STEEL);
    hang(hung, 0, 0, 0, 3, 2, "saved with the copy");
    command(hung, 0, 0, 0, "say saved");
    put({b.x + 25, b.z, b.y, 1, 1, 1}, hung);
    const std::vector<uint8_t> records = trailer()->rebuild();
    const Look was = look();
    const Clip saved = grab(a);
    tick(2);
    save_world();
    const std::string err = World::getWorld->fm->lastSaveError();
    if (!quit_to_menu()) { check(false, "quit to the menu", ""); return false; }
    check(held && !RegionUndo::can(false) && !RegionUndo::bytes() && !BuildTools::corners() && BuildTools::clipboard().cells() == 5 * 7 * 4,
          "the history and the box end with the world, the copy does not", "");
    set_setting_by_key("build_tools", 0);
    tick(60);
    if (!open_world(name, H)) { check(false, "the world reopens", name); return false; }
    eden_console_teleport(C + 0.5f, (float)(H - 2), C + 0.5f);
    tick(200);
    settle();
    const Look now = fresh();
    const Clip got = grab(a);
    std::snprintf(d, sizeof d, "%s%s; light %s / %s", err.c_str(), diff(got, saved).c_str(), was.light.c_str(), now.light.c_str());
    check(ok && same(got, saved) && saved.hosts.size() == k.hosts.size() && was.light == now.light && at(b.x + 21, b.z + 20, b.y + 5) == BlockRegistry::idOf(kModA),
          "saved and reopened, the blocks, their cells and the light are the same", d);
    check(trailer()->encode() == records && same(grab({b.x + 25, b.z, b.y, 1, 1, 1}, 0), hung), "and so are a pasted sign and command block", trailer()->describe().c_str());
    return true;
}
void time_write() {   // no assertion: the number a cap on the size rests on
    const int edge = Region::maxCells() >= 128 * 128 * 128 ? 128 : 64;   // Air 2-class takes 64
    const std::string cube = strf("%d x %d x %d", edge, edge, edge);
    const Box b = {C - 59, C - 61, 30, edge, edge, edge};
    Clip k;
    k.size(b.nx, b.nz, b.ny);
    for (int x = 0; x < edge; ++x)
        for (int z = 0; z < edge; ++z)
            for (int y = 0; y < edge; ++y) {   // storeys, windowed walls, partitions
                const bool wall = x == 0 || z == 0 || x == edge - 1 || z == edge - 1, part = (x % 12 == 6 || z % 12 == 6) && (x + z) % 12 >= 2;
                if (y % 5 == 0 || y == edge - 1) set(k, x, z, y, wall ? TYPE_BRICK : TYPE_WOOD);
                else if (wall) set(k, x, z, y, (x + z) % 4 < 2 && y % 5 >= 2 ? TYPE_GLASS : TYPE_BRICK, 1 + y / 5);
                else if (part) set(k, x, z, y, TYPE_STONE, 20);
            }
    Clip was;
    std::vector<double> rd, wr;
    bool ok = true;
    for (int i = 0; i < 5; ++i) {
        double t = eden_platform_now_ms();
        was = grab(b);
        rd.push_back(eden_platform_now_ms() - t); t = eden_platform_now_ms();
        ok &= put(b, k);
        wr.push_back(eden_platform_now_ms() - t);
        if (i == 4) std::printf("[eden-region] time: settles in %d frames\n", settle());
        put(b, was, Region::EXACT);
    }
    std::sort(rd.begin(), rd.end()); std::sort(wr.begin(), wr.end());
    std::printf("[eden-region] time: %d^3 read %.2f ms, write %.2f ms (median of 5, worst %.2f)\n", edge, rd[2], wr[2], wr[4]);
    check(ok && same(grab(b), was), ("a box of " + cube + " is written").c_str(), why.c_str());
    for (int n = 64; n <= edge; n *= 2) {   // the largest box, with the row above and below it
        const Box q = {b.x, b.z, b.y, n, n, n};
        const Clip part = Region::read(q, &was, Region::EXACT, &why) ? was : Clip();
        Clip c;
        c.size(n, n, n);
        for (int x = 0; x < n; ++x) for (int z = 0; z < n; ++z) for (int y = 0; y < n; ++y) set(c, x, z, y, k.types[k.at(x, z, y)], k.paints[k.at(x, z, y)]);
        RegionUndo::reset();
        double t0 = eden_platform_now_ms();
        ok = edit(q, c);
        const double te = eden_platform_now_ms() - t0; t0 = eden_platform_now_ms();
        ok &= back() == RegionUndo::DONE;
        const double tu = eden_platform_now_ms() - t0;
        std::printf("[eden-region] time: %d^3 edit with its undo entry %.2f ms, undo %.2f ms, %d bytes held\n", n, te, tu, (int)RegionUndo::bytes());
        check(ok && same(grab(q), part), "the largest boxes are undone", why.c_str());
    }
    RegionUndo::reset();
    settle();
}

}  // namespace

int run_region_selftest() {
    g_selftestTag = "eden-region";
    if (!mutation_known("eden-region", "--region-mutate", g_opt.regionMutate, {"norelight", "clobber", "prefabaxes", "wholebox", "keepsigns"})) return 2;
    Prefab::testAxes = g_opt.regionMutate == "prefabaxes";
    Region::testWholeBox = g_opt.regionMutate == "wholebox";
    RegionUndo::testClobber = g_opt.regionMutate == "clobber";
    RegionUndo::testKeepNew = g_opt.regionMutate == "keepsigns";
    if (g_opt.regionMutate == "norelight") g_light_test_mutation = 6;
    section_clips();
    section_ghost();
    section_epfab();
    section_footprint();
    section_shape_faces();
    BlockRegistry::registerDef(BlockRegistry::defLike(kModA, TYPE_BRICK, 2));
    BlockRegistry::registerDef(BlockRegistry::defLike(kModB, TYPE_TNT, 4));
    g_app->setFixedEtime(1.0f / 60.0f);
    light_forceProfile(LIGHT_MODE_LEGACY);
    const bool creatures = CREATURES_ON;
    CREATURES_ON = false;
    Clip carried;
    for (const int height : {64, 256}) {
        const std::string name = "region " + std::to_string(height);
        if (!open_world(name.c_str(), height)) { check(false, "the test world opens", name.c_str()); break; }
        std::printf("[eden-region] ---- %d high\n", height);
        g_autosave_seconds = 0;
        H = g_world_height;
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) regionSkyColors[i][j] = 54;   // night: lamps show in the meshes
        paintSky(54);
        eden_console_teleport(C + 0.5f, (float)(H - 2), C + 0.5f);
        tick(200);
        settle();
        check(H == height && World::getWorld->fm->smallBlocksFlagged() == false, "a new world of that height", "");
        section_read_write();
        section_geometry();
        section_mesh();
        section_light(LIGHT_MODE_LEGACY);
        section_light(LIGHT_MODE_NEWDAWN);
        section_halves();
        section_cells();
        section_trailer();
        section_records();
        section_small();
        section_mods(&carried);
        section_undo();
        section_history();
        section_since();
        section_limit();
        section_away();
        section_refusals();
        section_paste();
        section_edits();
        section_shapes();
        section_polygon();
        section_prefabs();
        section_tools();
        if (height == 256) time_write();
        if (!section_reopen(name.c_str())) break;
        BlockRegistry::unregisterDef(kModB);
        if (!quit_to_menu()) { check(false, "quit to the menu", ""); break; }
        tick(60);
    }
    CREATURES_ON = creatures;
    g_app->setFixedEtime(0.0f);
    std::printf("[eden-region] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

}  // namespace g_region
}  // namespace harness
