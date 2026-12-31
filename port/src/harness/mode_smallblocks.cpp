// --smallblocks-selftest (MB.2; docs/world-and-terrain.md "Small blocks", docs/emod-file-format.md "SMALL_BLOCKS").
//
//   1. host functions (Classes/SmallHost.h): fill, 1/2 -> 1/4 upgrade, canonical collapse and 1/4 -> 1/2, and the
//      cell-type rule (trait_smallCellAllowed agrees with the format's emod::small_cell_type_ok on rows 0..127).
//   2. the `.eden` drop (plan §2): W = the MB.1 fixture f256-small.emod (sign trailer, block palette, hosts at y 0,
//      63, 64 and 255, a column whose only content is hosts); R = W plus one batch clearing every host to (0, 0) with
//      an empty record per key. For every target and option and both upload bodies, export(W) is byte-identical to
//      export(R) and no output type byte is 80; the report counts W's hosts and says so; W is only read; Convert to
//      64z refuses W and leaves it untouched. `emod.py selftest` checks the reference tool's export the same way.
//   3. the engine (plan §3.3-3.4, §6): the host API on a fresh 256z world (create, upgrade, downgrade, split a
//      block, collapse, refusals, the 256-per-chunk cap, the setLand choke), the first host's flag compaction, a save
//      in one batch, reload with every host's cells equal, a removed last host recorded as count 0, and an 80 with
//      no entry loading as air without marking its chunk modified.
//
//   4. the mesher (MB.3, plan §4.2): exact vertex counts for isolated 1/2 and 1/4 hosts (opaque and see-through),
//      culling against a full block, a host of the other size, six cubes round it and a host across a chunk border;
//      every cell vertex on a full block's tile corner has that corner's uv (cropped, world-aligned); count == fill.
//
//   5. editing (MB.4, plan §6): the pure pick (ray against box and against a host's cells, the cell a face names), then
//      findWorldCoords from a real camera at slab walls: threading a host's air, the cell mined or placed at 1/2 and 1/4,
//      Player::smallEdit place / upgrade / mine / paint, a size-1 paint and mine of a host, the middle-click pick, where
//      the size applies (smallDiv) and the cycle.
//
//   8. losses (MB.16): 1/2 paint over 1/4 blocks keeps types and air, a no-change edit marks nothing, and a block with a
//      sign or a command block is not split.
//
// Mutation legs: --emod-mutate=dropsmall (saveEmodWorld leaves SMALL_BLOCKS out), --export-mutate=keep80 (the
// exporter copies 80 verbatim) and --mesh-mutate=hostcount (the count pass misses a face per host) must each fail.
//
// --smallblocks-selftest=budget (plan §5) writes the vertex-budget fixture instead: A, a street of 2,000 1/2 hosts
// (slabs and stairs) and 500 1/4 trims over 12 chunks; A', the same world with every host its own type as a full
// block; B, one chunk of 256 1/4 checkerboard hosts. It prints their counts and B's rebuild ms (pass: <= 8 ms).
#include "harness.h"
#include "../../../Classes/EdenWorldStore.h"
#include "../../../Classes/EdenWorldExport.h"
#include "../../../Classes/SmallHost.h"
#include "../../../Classes/BlockTraits.h"
#include "../../../Classes/FileManager.h"
#include "../../../Classes/MpWorld.h"
#include "../../../Classes/TerrainChunk.h"
#include "../../../Classes/SmallPick.h"
#include "../../../Classes/Util.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/Player.h"
#include "../../../Classes/SignTool.h"
#include "../../../Classes/Liquids.h"

extern bool SMALL_BLOCKS_ENABLED;   // Classes/Hud.cpp

extern bool g_test_hostcount;
extern "C" int eden_pick_block_at_crosshair(void);   // port/src/seam/Input.cpp
extern "C" void eden_set_move_input(float forward, float strafe, float speedMul);   // port/src/seam/Input.cpp

extern int g_mesh_fill_mismatch;
extern float player_eye_offset;   // Classes/Player.cpp (MB.13)

using namespace harness;

namespace harness {
namespace g_small {
namespace {

bool read_all(const std::string& p, std::vector<uint8_t>& out) {
    out.clear();
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    uint8_t b[65536];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0) out.insert(out.end(), b, b + n);
    std::fclose(f);
    return true;
}
bool copy_file(const std::string& a, const std::string& b) {
    std::vector<uint8_t> v;
    if (!read_all(a, v)) return false;
    FILE* f = std::fopen(b.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(v.data(), 1, v.size(), f) == v.size();
    return std::fclose(f) == 0 && ok;
}
bool same_file(const std::string& a, const std::string& b) {
    std::vector<uint8_t> x, y;
    return read_all(a, x) && read_all(b, y) && x == y;
}

// Type bytes 80 in a raw `.eden`'s columns (bands from the report; the columns start at the 192-byte header).
uint64_t eden_count80(const std::string& p, int bands, uint32_t columns) {
    std::vector<uint8_t> v;
    if (!read_all(p, v)) return ~0ull;
    uint64_t n = 0;
    const size_t col = (size_t)bands * emod::BAND;
    for (uint32_t c = 0; c < columns; c++)
        for (int b = 0; b < bands; b++) {
            const size_t o = 192 + c * col + (size_t)b * emod::BAND;
            if (o + 4096 > v.size()) return ~0ull;
            for (size_t j = 0; j < 4096; j++) n += v[o + j] == emod::SMALL_HOST_TYPE;
        }
    return n;
}

// ---- 1 ----------------------------------------------------------------------------------------------------------
void section_pure() {
    char d[256];
    SmallHost h;
    sh_fill(h, 2, 0, 0);
    sh_set(h, 2, 0, 0, 0, TYPE_STONE, 5);
    int t = -1, p = -1;
    bool col = sh_canonical(h, &t, &p);
    check(!col && h.n == 2 && h.type(0) == TYPE_STONE && h.paint(0) == 5 && h.type(1) == 0, "a 1/2 cell in an air host", "");
    sh_set(h, 4, 3, 3, 3, TYPE_WOOD, 0);
    bool covered = true;
    for (int x = 0; x < 2; x++)
        for (int z = 0; z < 2; z++)
            for (int y = 0; y < 2; y++) covered &= h.type(sh_index(4, x, z, y)) == TYPE_STONE && h.paint(sh_index(4, x, z, y)) == 5;
    check(h.n == 4 && covered && h.type(sh_index(4, 3, 3, 3)) == TYPE_WOOD, "a 1/4 cell upgrades the host; each 1/2 cell becomes its 8", "");
    sh_set(h, 4, 3, 3, 3, 0, 9);
    col = sh_canonical(h, &t, &p);
    std::snprintf(d, sizeof d, "n %d, cell 0 type %d paint %d, cell 7 paint %d", h.n, h.type(0), h.paint(0), h.paint(7));
    check(!col && h.n == 2 && h.type(0) == TYPE_STONE && h.paint(0) == 5 && h.paint(7) == 0,
          "D7: a 1/4 host that fits 1/2 is stored as 1/2 (air keeps paint 0)", d);
    sh_set(h, 2, 0, 0, 0, 0, 0);
    col = sh_canonical(h, &t, &p);
    check(col && t == 0 && p == 0, "D7: the last cell removed collapses the host to air", "");
    sh_fill(h, 4, TYPE_BRICK, 3);
    col = sh_canonical(h, &t, &p);
    check(col && t == TYPE_BRICK && p == 3, "D7: a uniform host collapses to its block and paint", "");
    int disagree = -1;
    for (int i = 0; i < 128 && disagree < 0; i++) if (trait_smallCellAllowed(i) != emod::small_cell_type_ok(i)) disagree = i;
    const bool refuses = !trait_smallCellAllowed(TYPE_TNT) && !trait_smallCellAllowed(TYPE_VINE) && !trait_smallCellAllowed(TYPE_CUSTOM) &&
                         !trait_smallCellAllowed(127) && !trait_smallCellAllowed(66);
    std::snprintf(d, sizeof d, "first disagreement at %d", disagree);
    check(disagree < 0 && refuses && trait_smallCellAllowed(TYPE_STONE) && trait_smallCellAllowed(TYPE_GLASS) &&
          trait_smallCellAllowed(128) && trait_smallCellAllowed(255), "D9: the cell rule is the format's, plus every palette id", d);
}

// ---- 2 ----------------------------------------------------------------------------------------------------------
void section_export(const std::string& docs) {
    char d[512];
    const std::string dir = docs + "/sbtest";
    mkdirs(dir);
    const std::string W = dir + "/W.emod", R = dir + "/R.emod", fx = g_opt.emodFixtures + "/f256-small.emod";
    if (!copy_file(fx, W) || !copy_file(fx, R)) { check(false, "the fixture f256-small.emod is readable", fx.c_str()); return; }
    int64_t hosts = 0;
    {
        emod::EdenWorldStore st;
        if (!st.open(R.c_str(), true)) { check(false, "R opens", st.error().c_str()); return; }
        hosts = st.smallHostCount();
        std::vector<uint8_t> c((size_t)st.bands() * emod::BAND);
        st.beginBatch();
        bool ok = true;
        for (const auto& k : st.smallBlockKeys()) {
            if (st.hasColumn(k.first, k.second) && st.readColumn(k.first, k.second, c.data()) == emod::EdenWorldStore::READ_OK) {
                for (int b = 0; b < st.bands(); b++)
                    for (size_t j = 0; j < 4096; j++) {
                        uint8_t* q = &c[(size_t)b * emod::BAND + j];
                        if (*q == emod::SMALL_HOST_TYPE) { *q = 0; q[4096] = 0; }
                    }
                ok &= st.putColumn(k.first, k.second, c.data());
            }
            ok &= st.putSmallBlocks(k.first, k.second, std::vector<emod::SmallBlockEntry>());
        }
        ok &= st.commitBatch();
        check(ok && hosts == 9, "R = W with its hosts cleared in one appended batch", st.error().c_str());
    }
    std::vector<uint8_t> w0;
    read_all(W, w0);
    struct Case { const char* name; int target, signs; bool fallbacks; };
    const Case cases[] = {{"own", emod::X_OWN, emod::SIGNS_KEEP, false}, {"own prune", emod::X_OWN, emod::SIGNS_PRUNE, false},
                          {"own fallbacks", emod::X_OWN, emod::SIGNS_KEEP, true}, {"Legacy64z", emod::X_LEGACY64Z, emod::SIGNS_KEEP, false},
                          {"NewDawn256z", emod::X_NEWDAWN256Z, emod::SIGNS_KEEP, false},
                          {"NewFormat256z", emod::X_NEWFORMAT256Z, emod::SIGNS_KEEP, false},
                          {"NewFormat256z prune", emod::X_NEWFORMAT256Z, emod::SIGNS_PRUNE, false}};
    int differ = 0, with80 = 0, failed = 0;
    std::string bad;
    emod::ExportReport rw;
    for (const Case& c : cases) {
        emod::ExportOptions o;
        o.target = c.target; o.signs = c.signs; o.paletteFallbacks = c.fallbacks;
        emod::ExportReport a, b;
        std::string e1, e2;
        const std::string ow = dir + "/w.eden", orr = dir + "/r.eden";
        if (!emod::export_world_file(W, ow, o, false, &a, &e1) || !emod::export_world_file(R, orr, o, false, &b, &e2)) {
            failed++; bad += std::string(" ") + c.name + " (" + e1 + e2 + ")";
            continue;
        }
        if (!same_file(ow, orr)) { differ++; bad += std::string(" ") + c.name + " differs"; }
        if (eden_count80(ow, a.bandsOut, a.columns)) { with80++; bad += std::string(" ") + c.name + " has 80"; }
        if (c.target == emod::X_OWN && c.signs == emod::SIGNS_KEEP && !c.fallbacks) rw = a;
    }
    std::snprintf(d, sizeof d, "%d differ, %d with a type byte 80, %d failed:%s", differ, with80, failed, bad.c_str());
    check(!failed && !with80, "no type byte in any output column is 80", d);
    check(!failed && !differ, "export(W) is byte-identical to export(R) for every target and option", d);
    // the upload bodies (a fixed PNG), Current and Legacy
    const std::string png = dir + "/p.png";
    { FILE* f = std::fopen(png.c_str(), "wb"); const char b[] = "\x89PNG\r\n\x1a\nMB2-fixed"; if (f) { std::fwrite(b, 1, sizeof b - 1, f); std::fclose(f); } }
    int udiff = 0;
    for (int server : {emod::UPLOAD_CURRENT, emod::UPLOAD_LEGACY}) {
        std::string e1, e2;
        const std::string bw = dir + "/w.body", br = dir + "/r.body";
        if (!emod::build_upload_body(server, W, png, emod::ExportOptions(), bw, nullptr, &e1) ||
            !emod::build_upload_body(server, R, png, emod::ExportOptions(), br, nullptr, &e2) || !same_file(bw, br)) udiff++;
    }
    check(!udiff, "the Current and Legacy upload bodies of W and R are byte-identical", "");
    const std::string sum = rw.summary(), js = rw.json();
    std::snprintf(d, sizeof d, "smallBlocks %llu of %lld; summary \"%s\"", (unsigned long long)rw.smallBlocks, (long long)hosts, sum.c_str());
    check((int64_t)rw.smallBlocks == hosts && sum.find("9 small blocks won't be included: Eden can't show them.") != std::string::npos &&
          js.find("\"smallBlocks\":9") != std::string::npos && rw.lossy(), "the report counts the hosts, and its summary says so", d);
    check(emod::world_small_blocks(W) == hosts && emod::world_small_blocks(dir + "/r.eden") == 0, "world_small_blocks (the World copy warning)", "");
    std::vector<uint8_t> w1;
    read_all(W, w1);
    emod::EdenWorldStore v;
    check(w1 == w0 && v.open(W.c_str(), false) && !v.damaged(), "every export only read W (bytes unchanged, opens clean)", "");
    v.close();
    const ConvertTo64Report cr = World::getWorld->fm->convertWorldTo64("sbtest/W.emod");
    read_all(W, w1);
    std::snprintf(d, sizeof d, "ok %d, \"%s\"", (int)cr.ok, cr.error);
    check(!cr.ok && std::strstr(cr.error, "Remove the small blocks first") && w1 == w0, "Convert to 64z refuses W and leaves it untouched", d);
}

// ---- 3 ----------------------------------------------------------------------------------------------------------
struct Snap { int x, z, y; SmallHost h; };

bool same_host(const SmallHost* a, const SmallHost& b) {
    return a && a->n == b.n && std::memcmp(a->cells, b.cells, (size_t)2 * b.count()) == 0;
}

void section_engine() {
    char d[512];
    const char* name = g_opt.world.empty() ? "smallblocks-selftest" : g_opt.world.c_str();
    if (!open_world(name, 256)) { check(false, "the test world opens", name); return; }
    g_autosave_seconds = 0;
    const float X0 = 65536.5f, Y0 = 200.0f, Z0 = 65536.5f;
    eden_console_teleport(X0, Y0, Z0);
    tick(g_opt.frames);
    Terrain* t = World::getWorld->terrain;
    FileManager* fm = World::getWorld->fm;
    const int H = g_world_height;
    const int bx = ((int)X0 / CHUNK_SIZE) * CHUNK_SIZE, bz = ((int)Z0 / CHUNK_SIZE) * CHUNK_SIZE, y1 = H - 24;
    std::string why;
    auto chunkAt = [&](int x, int z, int y) { return t->chunkTable[threeToOne(x / CHUNK_SIZE, y / CHUNK_SIZE, z / CHUNK_SIZE)]; };
    int air = 0;
    for (int x = bx; x < bx + 8; x++) air += t->getLand(x, bz, y1) == 0;
    check(H == 256 && air == 8, "a 256z world with air at the test row", "");
    const bool flagged0 = fm->smallBlocksFlagged();

    // a: the first host (the flag compaction), then the 1/4 upgrade and the 1/2 downgrade
    bool ok = t->setCell(bx, bz, y1, 2, 0, 0, 0, TYPE_STONE, 5, &why);
    const SmallHost* h = t->hostAt(bx, bz, y1);
    std::snprintf(d, sizeof d, "ok %d, why \"%s\", flagged %d -> %d", (int)ok, why.c_str(), (int)flagged0, (int)fm->smallBlocksFlagged());
    check(ok && !flagged0 && fm->smallBlocksFlagged() && h && h->n == 2 && t->getLand(bx, bz, y1) == TYPE_CUSTOM &&
          t->getColor(bx, bz, y1) == 0 && chunkAt(bx, bz, y1)->modified, "the first host: flag compaction, a type-80 voxel, paint 0, modified", d);
    ok = t->setCell(bx, bz, y1, 4, 3, 3, 3, TYPE_GLASS, 0, &why);
    h = t->hostAt(bx, bz, y1);
    check(ok && h && h->n == 4, "a 1/4 cell upgrades the host to 1/4", why.c_str());
    ok = t->setCell(bx, bz, y1, 4, 3, 3, 3, 0, 0, &why);
    h = t->hostAt(bx, bz, y1);
    check(ok && h && h->n == 2, "removing it stores the host as 1/2 again", why.c_str());
    t->setCell(bx, bz, y1, 4, 3, 3, 3, TYPE_GLASS, 0, &why);   // keep a 1/4 host for the reload

    // b: split a painted block; c: collapse to air; d: collapse to a plain block
    t->updateChunks(bx + 1, bz, y1, TYPE_BRICK);
    t->setColor(bx + 1, bz, y1, 9);
    ok = t->setCell(bx + 1, bz, y1, 2, 1, 1, 1, 0, 0, &why);
    h = t->hostAt(bx + 1, bz, y1);
    check(ok && h && h->n == 2 && h->type(0) == TYPE_BRICK && h->paint(0) == 9 && h->type(7) == 0, "a cell taken out of a painted block", why.c_str());
    t->setCell(bx + 2, bz, y1, 2, 0, 0, 0, TYPE_STONE, 0, &why);
    ok = t->setCell(bx + 2, bz, y1, 2, 0, 0, 0, 0, 0, &why);
    check(ok && !t->hostAt(bx + 2, bz, y1) && t->getLand(bx + 2, bz, y1) == 0, "the last cell removed: the voxel is air again", why.c_str());
    for (int i = 0; i < 8; i++) t->setCell(bx + 3, bz, y1, 2, i >> 2, (i >> 1) & 1, i & 1, TYPE_WOOD, 4, &why);
    check(!t->hostAt(bx + 3, bz, y1) && t->getLand(bx + 3, bz, y1) == TYPE_WOOD && t->getColor(bx + 3, bz, y1) == 4,
          "eight equal 1/2 cells collapse to the plain block", "");

    // e: refusals
    const bool r1 = !t->setCell(bx + 4, bz, y1, 2, 0, 0, 0, TYPE_TNT, 0, &why);
    t->updateChunks(bx + 5, bz, y1, TYPE_VINE);
    const bool r2 = !t->setCell(bx + 5, bz, y1, 2, 0, 0, 0, TYPE_STONE, 0, &why);
    const bool r3 = !t->setCell(bx + 4, bz, y1, 3, 0, 0, 0, TYPE_STONE, 0, &why);
    check(r1 && r2 && r3 && !t->hostAt(bx + 4, bz, y1) && t->getLand(bx + 5, bz, y1) == TYPE_VINE,
          "refused: TNT cells, splitting a vine, a 1/3 size (nothing written)", "");

    // f: the choke: a plain write over a host frees its cells
    t->setCell(bx + 6, bz, y1, 2, 0, 0, 0, TYPE_STONE, 0, &why);
    const size_t n0 = chunkAt(bx + 6, bz, y1)->hosts.size();
    t->updateChunks(bx + 6, bz, y1, TYPE_DIRT);
    check(!t->hostAt(bx + 6, bz, y1) && chunkAt(bx + 6, bz, y1)->hosts.size() == n0 - 1 && t->getLand(bx + 6, bz, y1) == TYPE_DIRT,
          "setLand's choke: a plain block written over a host frees its cells", "");

    // g: the 256-per-chunk cap, in the next chunk column (+x)
    const int cx0 = bx + CHUNK_SIZE, cy0 = (y1 / CHUNK_SIZE) * CHUNK_SIZE;
    int placed = 0;
    for (int x = 0; x < CHUNK_SIZE; x++)
        for (int z = 0; z < CHUNK_SIZE; z++) placed += t->setCell(cx0 + x, bz + z, cy0 + 3, 4, x & 3, z & 3, 0, TYPE_GLASS, 0, &why);
    const bool capped = !t->setCell(cx0, bz, cy0 + 4, 2, 0, 0, 0, TYPE_STONE, 0, &why);
    std::snprintf(d, sizeof d, "placed %d, 257th refused %d (\"%s\")", placed, (int)capped, why.c_str());
    check(placed == 256 && capped && t->getLand(cx0, bz, cy0 + 4) == 0, "256 hosts fit in a chunk; the 257th is refused", d);

    // h: a column whose only host is removed after a save (count 0 recorded), two columns over
    const int zx = bx + 2 * CHUNK_SIZE;
    t->setCell(zx, bz, y1, 2, 0, 0, 0, TYPE_STONE, 0, &why);
    const bool s1 = fm->saveWorld();
    t->clearHost(zx, bz, y1);
    std::vector<Snap> snap;
    for (int x = bx; x < bx + 3 * CHUNK_SIZE; x++)
        for (int z = bz; z < bz + CHUNK_SIZE; z++)
            for (int y = cy0; y < cy0 + CHUNK_SIZE; y++)
                if (const SmallHost* q = t->hostAt(x, z, y)) snap.push_back({x, z, y, *q});
    const bool s2 = fm->saveWorld();
    const std::string file = eden_debug_world_file();
    check(s1 && s2 && snap.size() == 256 + 2, "two saves commit", fm->lastSaveError().c_str());

    if (!quit_to_menu()) { check(false, "quit to the menu", ""); return; }
    tick(60);
    if (!open_world(name, 256)) { check(false, "the test world reopens", name); return; }
    eden_console_teleport(X0, Y0, Z0);
    tick(g_opt.frames);
    t = World::getWorld->terrain;
    int same = 0;
    for (const Snap& s : snap) same += same_host(t->hostAt(s.x, s.z, s.y), s.h);
    std::snprintf(d, sizeof d, "%d/%d hosts equal after the reload, %d orphan(s)", same, (int)snap.size(), g_orphan80);
    check(same == (int)snap.size() && g_orphan80 == 0, "save -> reload keeps every host's cells", d);
    {
        emod::EdenWorldStore st;
        const bool open = st.open(file.c_str(), false);
        std::vector<emod::SmallBlockEntry> e;
        const bool z0 = open && st.smallFlag() && !st.hasSmallHosts(zx / CHUNK_SIZE, bz / CHUNK_SIZE) &&
                        st.readSmallBlocks(zx / CHUNK_SIZE, bz / CHUNK_SIZE, e) == emod::EdenWorldStore::READ_OK && e.empty();
        check(z0 && !t->hostAt(zx, bz, y1), "a removed last host is recorded as a count-0 SMALL_BLOCKS", "");
    }

    // i: an 80 with no entry (written behind the engine's back) loads as air, its chunk not modified
    if (!quit_to_menu()) { check(false, "quit to the menu", ""); return; }
    tick(60);
    // the engine's own save, before the orphan goes in: `emod.py verify` must find it clean (S1-S5)
    copy_file(file, std::string(eden_platform_documents_root()) + "/sbtest/engine-save.emod");
    {
        emod::EdenWorldStore st;
        bool wrote = st.open(file.c_str(), true);
        std::vector<uint8_t> c((size_t)st.bands() * emod::BAND);
        const int ccx = bx / CHUNK_SIZE, ccz = bz / CHUNK_SIZE, lx = 7, lz = 0;
        wrote = wrote && st.readColumn(ccx, ccz, c.data()) == emod::EdenWorldStore::READ_OK;
        const size_t i = (size_t)(y1 / CHUNK_SIZE) * emod::BAND + (size_t)(lx * 256 + lz * 16 + y1 % CHUNK_SIZE);
        c[i] = emod::SMALL_HOST_TYPE; c[i + 4096] = 0;
        st.beginBatch();
        wrote = wrote && st.putColumn(ccx, ccz, c.data()) && st.commitBatch();
        check(wrote, "an orphan 80 written into the file", st.error().c_str());
    }
    if (!open_world(name, 256)) { check(false, "the test world reopens", name); return; }
    eden_console_teleport(X0, Y0, Z0);
    tick(g_opt.frames);
    t = World::getWorld->terrain;
    std::snprintf(d, sizeof d, "type %d, orphans %d, modified %d", t->getLand(bx + 7, bz, y1), g_orphan80,
                  (int)t->chunkTable[threeToOne(bx / CHUNK_SIZE, y1 / CHUNK_SIZE, bz / CHUNK_SIZE)]->modified);
    check(t->getLand(bx + 7, bz, y1) == 0 && g_orphan80 == 1 &&
          !t->chunkTable[threeToOne(bx / CHUNK_SIZE, y1 / CHUNK_SIZE, bz / CHUNK_SIZE)]->modified && same_host(t->hostAt(bx, bz, y1), snap[0].h),
          "an 80 without cells loads as air, not modified; its neighbours keep theirs", d);
}


// ---- 4 ----------------------------------------------------------------------------------------------------------
TerrainChunk* chunk_at(Terrain* t, int x, int z, int y) {
    return t->chunkTable[threeToOne(x / CHUNK_SIZE, y / CHUNK_SIZE, z / CHUNK_SIZE)];
}
// rebuild2 now, inspect the arrays before the upload frees them, upload. False when the chunk can't mesh.
template <class F> bool remesh(TerrainChunk* c, F inspect) {
    if (!c) return false;
    if (c->needsVBO) c->prepareVBO();
    if (c->rebuild2() < 0) return false;
    inspect(c);
    c->prepareVBO();
    return true;
}
int verts(TerrainChunk* c, int* n2 = nullptr) {
    int a = -1, b = -1;
    remesh(c, [&](TerrainChunk* k) { a = k->n_vertices; b = k->n_vertices2; });
    if (n2) *n2 = b;
    return a;
}
bool put(Terrain* t, int x, int z, int y, int m, int cx, int cz, int cy, int type) {
    std::string why;
    return t->setCell(x, z, y, m, cx, cz, cy, type, 0, &why);
}
void slab(Terrain* t, int x, int z, int y, int type) {
    for (int i = 0; i < 4; i++) put(t, x, z, y, 2, i >> 1, i & 1, 0, type);
}
void stair(Terrain* t, int x, int z, int y, int type) {
    slab(t, x, z, y, type);
    put(t, x, z, y, 2, 0, 0, 1, type);
    put(t, x, z, y, 2, 0, 1, 1, type);
}
void checker(Terrain* t, int x, int z, int y, int n, int type) {
    for (int cx = 0; cx < n; cx++)
        for (int cz = 0; cz < n; cz++)
            for (int cy = 0; cy < n; cy++)
                if (!((cx + cy + cz) & 1)) put(t, x, z, y, n, cx, cz, cy, type);
}

// The voxel (chunk-local) of a FACE_VERTS-vertex face in bucket f, and its vertices' positions inside that voxel.
void face_voxel(const vertexStructSmall* v, int f, int vox[3]) {
    static const int ax[6] = {2, 2, 0, 0, 1, 1};
    for (int k = 0; k < 3; k++) {
        int m = v[0].position[k];
        for (int i = 1; i < FACE_VERTS; i++) m = std::min(m, (int)v[i].position[k]);
        vox[k] = (k == ax[f] && (f & 1)) ? (m - 1) / 4 : m / 4;
    }
}

void section_mesh() {
    char d[512];
    if (!World::getWorld || !World::getWorld->terrain) { check(false, "a world is open for the mesher checks", ""); return; }
    Terrain* t = World::getWorld->terrain;
    const int bx = (65536 / CHUNK_SIZE) * CHUNK_SIZE, bz = bx + 2 * CHUNK_SIZE, y = g_world_height - 24;
    const int ly = y % CHUNK_SIZE, cyb = y - ly;
    const int mis0 = g_mesh_fill_mismatch;
    auto at = [&](int kx) { return bx + kx * CHUNK_SIZE + 8; };   // the middle of chunk column kx on row bz
    const int Z = bz + 8;
    int air = 0;
    for (int kx = -4; kx <= 4; kx++)
        for (int dy = -8; dy < 8; dy++) air += t->getLand(at(kx), Z, cyb + 8 + dy) == 0 && chunk_at(t, at(kx), Z, y) != nullptr;
    check(air == 9 * 16, "the mesher's test chunks are resident and empty", "");

    // a: a 1/2 stone slab, and a full stone block in the same chunk to read the full face's uv from
    slab(t, at(-4), Z, y, TYPE_STONE);
    t->updateChunks(at(-4) - 4, Z - 4, y, TYPE_STONE);
    int fullUv[6][2][2][2];   // [f][corner on tangent 1][corner on tangent 2][u, v]
    int matched = 0, wrong = 0, outside = 0, total = -1;
    bool facesSeen[6] = {};
    remesh(chunk_at(t, at(-4), Z, y), [&](TerrainChunk* c) {
        total = c->n_vertices;
        static const int ax[6] = {2, 2, 0, 0, 1, 1};
        for (int pass = 0; pass < 2; pass++)
            for (int f = 0; f < 6; f++) {
                const int t1 = ax[f] == 0 ? 1 : 0, t2 = ax[f] == 2 ? 1 : 2;
                for (int i = c->face_idx[f]; i + FACE_VERTS <= c->face_idx[f] + c->num_vertices[f]; i += FACE_VERTS) {
                    const vertexStructSmall* v = c->verticesbg + i;
                    int vox[3];
                    face_voxel(v, f, vox);
                    const bool full = vox[0] == 4 && vox[2] == 4, small = vox[0] == 8 && vox[2] == 8;
                    for (int k = 0; k < FACE_VERTS; k++) {
                        const int l1 = v[k].position[t1] - 4 * vox[t1], l2 = v[k].position[t2] - 4 * vox[t2];
                        if (pass == 0 && full) {
                            fullUv[f][l1 / 4][l2 / 4][0] = v[k].texs[0];
                            fullUv[f][l1 / 4][l2 / 4][1] = v[k].texs[1];
                        } else if (pass == 1 && small) {
                            facesSeen[f] = true;
                            if (v[k].texs[0] < 0 || v[k].texs[0] > 4) outside++;
                            if ((l1 == 0 || l1 == 4) && (l2 == 0 || l2 == 4)) {
                                const int* w = fullUv[f][l1 / 4][l2 / 4];
                                (v[k].texs[0] == w[0] && v[k].texs[1] == w[1]) ? matched++ : wrong++;
                            }
                        }
                    }
                }
            }
    });
    int seen = 0;
    for (bool b : facesSeen) seen += b;
    std::snprintf(d, sizeof d, "%d vertices (want (16 + 6) x 4), %d face directions, corners %d match, %d differ, %d u outside the tile",
                  total, seen, matched, wrong, outside);
    check(total == (16 + 6) * FACE_VERTS && seen == 6 && matched > 0 && wrong == 0 && outside == 0,
          "a 1/2 slab: 16 faces, each corner on the full face has the full block's uv (cropped, world-aligned)", d);

    // b: see-through cells draw in the second pass
    slab(t, at(-3), Z, y, TYPE_GLASS);
    int n2 = 0;
    int n1 = verts(chunk_at(t, at(-3), Z, y), &n2);
    std::snprintf(d, sizeof d, "%d opaque, %d see-through", n1, n2);
    check(n1 == 0 && n2 == 16 * FACE_VERTS, "a 1/2 glass slab: 16 see-through faces", d);

    // c: checkerboards, the worst case of each size (24 and 192 faces)
    checker(t, at(-2), Z, y, 2, TYPE_STONE);
    checker(t, at(-2), Z, y - 6, 4, TYPE_STONE);
    n1 = verts(chunk_at(t, at(-2), Z, y));
    std::snprintf(d, sizeof d, "%d (want (24 + 192) x 4)", n1);
    check(n1 == (24 + 192) * FACE_VERTS, "1/2 and 1/4 checkerboards: every cell face drawn", d);

    // d: a full block beside a slab: the slab's two cell faces toward it go, the block keeps its face toward the host
    slab(t, at(-1), Z, y, TYPE_STONE);
    t->updateChunks(at(-1) + 1, Z, y, TYPE_STONE);
    n1 = verts(chunk_at(t, at(-1), Z, y));
    std::snprintf(d, sizeof d, "%d (want (16 - 2 + 6) x 4)", n1);
    check(n1 == (16 - 2 + 6) * FACE_VERTS, "a full block beside a host: the host's faces culled, the block's face kept", d);

    // e: a 1/2 slab against a 1/4 host whose touching layer covers the slab's side exactly (both sides culled)
    slab(t, at(0), Z, y, TYPE_STONE);
    for (int cy = 0; cy < 2; cy++)
        for (int cz = 0; cz < 4; cz++) put(t, at(0) + 1, Z, y, 4, 0, cz, cy, TYPE_STONE);
    const SmallHost* q = t->hostAt(at(0) + 1, Z, y);
    n1 = verts(chunk_at(t, at(0), Z, y));
    std::snprintf(d, sizeof d, "%d (want (16 + 28 - 10) x 4), host n %d", n1, q ? q->n : 0);
    check(n1 == (16 + 28 - 10) * FACE_VERTS && q && q->n == 4, "a 1/2 face against a 1/4 host: culled per touching cell", d);

    // f: six cubes round a slab: nothing of the host is drawn
    slab(t, at(1), Z, y, TYPE_STONE);
    for (int f = 0; f < 6; f++) {
        static const int dx[6] = {0, 0, -1, 1, 0, 0}, dz[6] = {-1, 1, 0, 0, 0, 0}, dy[6] = {0, 0, 0, 0, -1, 1};
        t->updateChunks(at(1) + dx[f], Z + dz[f], y + dy[f], TYPE_STONE);
    }
    n1 = verts(chunk_at(t, at(1), Z, y));
    std::snprintf(d, sizeof d, "%d (want 6 x 6 x 4)", n1);
    check(n1 == 6 * 6 * FACE_VERTS, "an enclosed host draws nothing; the cubes keep their faces toward it", d);

    // g: two slabs across a chunk border (the neighbour host is read from the other chunk)
    const int ex = bx + 3 * CHUNK_SIZE + CHUNK_SIZE - 1;
    slab(t, ex, Z, y, TYPE_STONE);
    slab(t, ex + 1, Z, y, TYPE_STONE);
    const int na = verts(chunk_at(t, ex, Z, y)), nb = verts(chunk_at(t, ex + 1, Z, y));
    std::snprintf(d, sizeof d, "%d + %d (want 14 x 4 each)", na, nb);
    check(na == 14 * FACE_VERTS && nb == 14 * FACE_VERTS, "two slabs across a chunk border cull their shared faces", d);

    std::snprintf(d, sizeof d, "%d mesh(es) dropped", g_mesh_fill_mismatch - mis0);
    check(g_mesh_fill_mismatch == mis0, "count and fill agree on every host mesh", d);
}

// ---- 5 ----------------------------------------------------------------------------------------------------------
// MB.4 (plan §6): the exact pick, the cell edits, the Build size. The pure functions first, then findWorldCoords from a
// real camera at slabs on both sides of the player, and Player::smallEdit on what it picks.
void section_edit() {
    char d[512];
    {   // the pure pick
        const float o[3] = {0.5f, 0.25f, 0.5f}, dx[3] = {1, 0, 0};
        const float lo[3] = {3, 0, 0}, hi[3] = {4, 1, 1};
        float tt = -1;
        int f = -1;
        check(sp_rayBox(o, dx, lo, hi, &tt, &f) && std::fabs(tt - 2.5f) < 1e-5f && f == 0, "sp_rayBox: +x ray enters through the -x face at t 2.5", "");
        const float o2[3] = {0.5f, 1.5f, 0.5f}, o3[3] = {3.5f, 0.5f, 0.5f}, back[3] = {-1, 0, 0};
        check(!sp_rayBox(o2, dx, lo, hi, &tt, &f) && !sp_rayBox(o3, dx, lo, hi, &tt, &f) && !sp_rayBox(o, back, lo, hi, &tt, &f),
              "sp_rayBox: a miss, an origin inside the box and a ray pointing away all answer no hit", "");
        const float flip[3] = {7.5f, 0.25f, 0.5f};
        check(sp_rayBox(flip, back, lo, hi, &tt, &f) && f == 1 && std::fabs(tt - 3.5f) < 1e-5f, "sp_rayBox: a -x ray enters through the +x face", "");
        SmallHost h;
        sh_fill(h, 2, 0, 0);
        sh_set(h, 2, 0, 0, 0, TYPE_STONE, 0);
        const float lowZ0[3] = {0.5f, 0.25f, 0.25f}, highY[3] = {0.5f, 0.75f, 0.25f}, otherZ[3] = {0.5f, 0.25f, 0.75f};
        const bool hit = sp_rayHost(lowZ0, dx, 3, 0, 0, h, &tt, &f), up = sp_rayHost(highY, dx, 3, 0, 0, h, &tt, &f),
                   side = sp_rayHost(otherZ, dx, 3, 0, 0, h, &tt, &f);
        check(hit && !up && !side, "sp_rayHost: only the one filled cell is hit; a ray over or beside it threads the host's air", "");
        sh_set(h, 2, 1, 0, 0, TYPE_WOOD, 0);
        check(sp_rayHost(lowZ0, dx, 3, 0, 0, h, &tt, &f) && std::fabs(tt - 2.5f) < 1e-5f && f == 0, "sp_rayHost: the nearer of two cells in line wins", "");
        const float p[3] = {3.0f, 0.25f, 0.75f};
        int vox[3], cell[3];
        sp_target(p, 0, 2, true, vox, cell);
        const bool a = vox[0] == 2 && vox[1] == 0 && vox[2] == 0 && cell[0] == 1 && cell[1] == 0 && cell[2] == 1;
        sp_target(p, 0, 2, false, vox, cell);
        const bool b = vox[0] == 3 && cell[0] == 0 && cell[1] == 0 && cell[2] == 1;
        const float q[3] = {3.0f, 0.6f, 0.9f};
        sp_target(q, 1, 4, true, vox, cell);
        std::snprintf(d, sizeof d, "cell %d %d %d", cell[0], cell[1], cell[2]);
        check(a && b && vox[0] == 3 && cell[0] == 0 && cell[1] == 2 && cell[2] == 3, "sp_target: the cell outside a face (the neighbour voxel) and the cell inside it", d);
        SmallHost q4;
        sh_fill(q4, 4, 0, 0);
        sh_set(q4, 4, 2, 0, 2, TYPE_STONE, 3);
        check(sp_cellType(q4, 2, 1, 0, 1) == TYPE_STONE && sp_cellPaint(q4, 2, 1, 0, 1) == 3 && sp_cellType(q4, 4, 2, 0, 2) == TYPE_STONE &&
              sp_cellType(q4, 4, 0, 0, 0) == 0, "sp_cellType: a 1/2 cell names the first 1/4 cell it covers", "");
        SmallHost lone;   // MB.11: only a non-corner 1/4 cell is filled: the 1/2 cell around it still names it
        sh_fill(lone, 4, 0, 0);
        sh_set(lone, 4, 3, 3, 3, TYPE_STONE, 5);
        check(sp_cellType(lone, 2, 1, 1, 1) == TYPE_STONE && sp_cellPaint(lone, 2, 1, 1, 1) == 5 && sp_cellType(lone, 2, 0, 0, 0) == 0,
              "sp_cellType: a 1/2 cell on a 1/4 host names a covered cell that is not air", "");
        SmallHost h2;
        sh_fill(h2, 2, 0, 0);
        sh_set(h2, 2, 1, 0, 1, TYPE_WOOD, 0);
        check(sp_cellType(h2, 4, 3, 0, 3) == TYPE_WOOD && sp_cellType(h2, 4, 0, 0, 0) == 0, "sp_cellType: a 1/4 cell names the 1/2 cell around it", "");
        check(sp_nextDiv(1) == 2 && sp_nextDiv(2) == 4 && sp_nextDiv(4) == 1, "the size cycle is 1 -> 1/2 -> 1/4 -> 1", "");
    }

    if (!World::getWorld || !World::getWorld->terrain) { check(false, "a world is open for the edit checks", ""); return; }
    Terrain* t = World::getWorld->terrain;
    Hud* hud = World::getWorld->hud;
    Player* pl = World::getWorld->player;
    const int H = g_world_height, y = H - 24;
    const int bx = (65536 / CHUNK_SIZE) * CHUNK_SIZE, Z = bx + 4 * CHUNK_SIZE + 8;
    const int WX = bx + 14, WB = bx + 2;   // slab walls 5.5 blocks ahead (+x) and behind (-x) of the player
    for (int x = bx; x <= bx + 20; x++)
        for (int dy = -2; dy <= 2; dy++)
            if (t->getLand(x, Z, y + dy) != 0) t->updateChunks(x, Z, y + dy, TYPE_NONE);
    slab(t, WX, Z, y, TYPE_STONE);
    slab(t, WB, Z, y, TYPE_STONE);
    hud->buildDiv = 1;
    hud->mode = MODE_MINE;
    hud->blocktype = TYPE_STONE;
    fly_set_state(2);
    pl->pos = MakeVector(bx + 8.5f, y + 0.5f, Z + 0.5f);
    pl->vel = MakeVector(0, 0, 0);
    pl->yaw = 0;
    pl->pitch = 0;
    tick(2);
    const float off = World::getWorld->cam->py - pl->pos.y;   // the eye above pos.y
    // Stand with the eye at (bx + 8.5, y + ey, Z + ez) facing +x (yaw 0) or -x (yaw 180).
    auto look = [&](float yaw, float ey, float ez) {
        pl->pos = MakeVector(bx + 8.5f, y + ey - off, Z + ez);
        pl->vel = MakeVector(0, 0, 0);
        pl->yaw = yaw;
        pl->pitch = 0;
        tick(1);
    };
    auto pick = [&](int mode) { return findWorldCoords((int)(SCREEN_HEIGHT / 2), (int)(SCREEN_WIDTH / 2), mode); };

    look(0, 0.3f, 0.6f);
    std::snprintf(d, sizeof d, "eye y %.3f (want %.3f)", World::getWorld->cam->py, y + 0.3f);
    check(std::fabs(World::getWorld->cam->py - (y + 0.3f)) < 0.02f, "the test eye sits where asked", d);
    Point3D p = pick(FC_DESTROY);
    std::snprintf(d, sizeof d, "(%d,%d,%d) cell m %d", p.x, p.z, p.y, fwc_cell.m);
    check(p.x == WX && p.z == Z && p.y == y && fwc_cell.m == 0 && t->getLand(p.x, p.z, p.y) == TYPE_CUSTOM,
          "size 1, eye over the slab's lower half: the pick is the host voxel, no cell", d);
    look(0, 0.8f, 0.6f);
    p = pick(FC_DESTROY);
    std::snprintf(d, sizeof d, "(%d,%d,%d)", p.x, p.z, p.y);
    check(p.x == -1, "size 1, eye over the slab's top: the ray threads the host's air cells (stock would hit the voxel)", d);

    hud->buildDiv = 2;
    look(0, 0.3f, 0.6f);
    p = pick(FC_DESTROY);
    std::snprintf(d, sizeof d, "(%d,%d,%d) cell %d/%d,%d,%d", p.x, p.z, p.y, fwc_cell.m, fwc_cell.cx, fwc_cell.cz, fwc_cell.cy);
    check(p.x == WX && fwc_cell.m == 2 && fwc_cell.cx == 0 && fwc_cell.cz == 1 && fwc_cell.cy == 0, "size 1/2, mine: the cell hit (the -x face, z cell 1, bottom layer)", d);
    p = pick(FC_PLACE);
    std::snprintf(d, sizeof d, "(%d,%d,%d) cell %d/%d,%d,%d", p.x, p.z, p.y, fwc_cell.m, fwc_cell.cx, fwc_cell.cz, fwc_cell.cy);
    check(p.x == WX - 1 && p.z == Z && p.y == y && fwc_cell.m == 2 && fwc_cell.cx == 1 && fwc_cell.cz == 1 && fwc_cell.cy == 0 &&
          t->smallCellFree(p.x, p.z, p.y, 2, fwc_cell.cx, fwc_cell.cz, fwc_cell.cy), "size 1/2, build: the free cell across the face, in the neighbour voxel", d);
    look(180, 0.3f, 0.6f);
    p = pick(FC_PLACE);
    std::snprintf(d, sizeof d, "(%d,%d,%d) cell %d/%d,%d,%d", p.x, p.z, p.y, fwc_cell.m, fwc_cell.cx, fwc_cell.cz, fwc_cell.cy);
    check(p.x == WB + 1 && fwc_cell.cx == 0 && fwc_cell.m == 2, "facing -x: the cell across the +x face is the neighbour's first column", d);

    // a: place a 1/2 cell next to the wall, then a 1/4 cell beside it (upgrade), then take both out again
    look(0, 0.3f, 0.6f);
    p = pick(FC_PLACE);
    FwcCell fc = fwc_cell;
    pl->smallEdit(MODE_BUILD, p, fc);
    const SmallHost* h = t->hostAt(WX - 1, Z, y);
    check(h && h->n == 2 && h->type(sh_index(2, 1, 1, 0)) == TYPE_STONE, "Player::smallEdit places the 1/2 cell", "");
    hud->buildDiv = 4;
    look(0, 0.3f, 0.6f);
    p = pick(FC_PLACE);
    fc = fwc_cell;
    pl->smallEdit(MODE_BUILD, p, fc);
    h = t->hostAt(p.x, p.z, p.y);
    std::snprintf(d, sizeof d, "pick (%d,%d,%d) cell %d/%d,%d,%d host n %d", p.x, p.z, p.y, fc.m, fc.cx, fc.cz, fc.cy, h ? h->n : -1);
    check(fc.m == 4 && h && h->n == 4, "a 1/4 pick against that cell upgrades the host to 1/4", d);
    hud->mode = MODE_MINE;
    p = pick(FC_DESTROY);
    fc = fwc_cell;
    pl->smallEdit(MODE_MINE, p, fc);
    h = t->hostAt(p.x, p.z, p.y);
    check(fc.m == 4 && (!h || sp_cellType(*h, 4, fc.cx, fc.cz, fc.cy) == 0), "Player::smallEdit mines the 1/4 cell it picked", "");
    hud->buildDiv = 2;
    hud->mode = MODE_PAINT;
    hud->paintColor = 7;
    look(0, 0.3f, 0.6f);
    p = pick(FC_DESTROY);
    fc = fwc_cell;
    pl->smallEdit(MODE_PAINT, p, fc);
    h = t->hostAt(p.x, p.z, p.y);
    check(h && sp_cellPaint(*h, fc.m, fc.cx, fc.cz, fc.cy) == 7 && t->getColor(p.x, p.z, p.y) == 0, "Player::smallEdit paints the cell; the voxel's own paint byte stays 0", "");

    // MB.10: the middle-click pick carries the picked cell's paint, not the host voxel's
    hud->mode = MODE_MINE;
    hud->block_paintcolor = 0;
    look(0, 0.3f, 0.6f);
    check(eden_pick_block_at_crosshair() == TYPE_STONE && hud->block_paintcolor == 7, "the pick of a painted 1/2 cell carries its paint", "");
    hud->buildDiv = 4;
    hud->mode = MODE_PAINT;
    hud->paintColor = 11;
    look(0, 0.3f, 0.6f);
    p = pick(FC_DESTROY);
    fc = fwc_cell;
    pl->smallEdit(MODE_PAINT, p, fc);
    hud->mode = MODE_MINE;
    hud->block_paintcolor = 0;
    look(0, 0.3f, 0.6f);
    std::snprintf(d, sizeof d, "paint %d cell m %d", hud->block_paintcolor, fwc_cell.m);
    check(eden_pick_block_at_crosshair() == TYPE_STONE && fwc_cell.m == 4 && hud->block_paintcolor == 11, "the pick of a painted 1/4 cell carries its paint", d);
    hud->buildDiv = 2;

    // b: whole-block edits on a host
    hud->buildDiv = 1;
    hud->mode = MODE_MINE;
    look(0, 0.3f, 0.6f);
    const int picked = eden_pick_block_at_crosshair();
    check(picked == TYPE_STONE, "the middle-click pick on a host is a cell's block, never 80", "");
    MpWorld::intentPaint(WX, Z, y, 9);
    h = t->hostAt(WX, Z, y);
    bool all9 = h != nullptr;
    for (int i = 0; h && i < h->count(); i++) if (h->type(i) && h->paint(i) != 9) all9 = false;
    check(all9 && t->getColor(WX, Z, y) == 0 && t->getLand(WX, Z, y) == TYPE_CUSTOM, "a size-1 paint takes every cell of the host; the voxel byte stays 0", "");
    MpWorld::intentMine(WX, Z, y);
    check(t->getLand(WX, Z, y) == 0 && !t->hostAt(WX, Z, y), "a size-1 mine takes the whole host", "");
    {   // MB.11: mining at 1/2 on a 1/4 host breaks the whole octant, even when only a non-corner 1/4 cell is there
        std::string why;
        t->setCell(WX, Z, y, 4, 3, 3, 3, TYPE_STONE, 0, &why);
        t->setCell(WX, Z, y, 4, 0, 0, 0, TYPE_WOOD, 0, &why);
        Point3D hp = {WX, y, Z};
        const FwcCell half = {2, 1, 1, 1};
        pl->smallEdit(MODE_MINE, hp, half);
        const SmallHost* q = t->hostAt(WX, Z, y);
        check(q && q->type(sh_index(4, 3, 3, 3)) == 0 && q->type(sh_index(4, 2, 2, 2)) == 0 && q->type(sh_index(4, 0, 0, 0)) == TYPE_WOOD,
              "Player::smallEdit mines a 1/2 cell on a 1/4 host: all 8 1/4 cells in it, wherever the block sits", "");
        MpWorld::intentMine(WX, Z, y);
    }
    hud->mode = MODE_BUILD;
    look(0, 0.3f, 0.6f);
    p = pick(FC_PLACE);
    check(p.x == -1 || t->getLand(p.x, p.z, p.y) == 0, "size 1, build: a whole block's target is an air voxel", "");

    // c: where the size applies, and the cycle
    hud->buildDiv = 2;
    hud->mode = MODE_BUILD;
    hud->blocktype = TYPE_STONE;
    const bool applies = hud->smallDiv() == 2;
    hud->blocktype = TYPE_DOOR_TOP;
    const bool door = hud->smallDiv() == 1;
    hud->blocktype = HUD_TOOL_SIGN;
    const bool tool = hud->smallDiv() == 1;
    hud->blocktype = TYPE_STONE;
    hud->mode = MODE_BURN;
    const bool burn = hud->smallDiv() == 1;
    hud->mode = MODE_PAINT;
    const bool paint = hud->smallDiv() == 2;
    hud->mode = MODE_PICK_BLOCK;
    const bool picker = hud->smallDiv() == 1;
    hud->mode = MODE_BUILD;
    hud->holding_creature = 1;
    const bool creature = hud->smallDiv() == 1;
    hud->holding_creature = 0;
    std::snprintf(d, sizeof d, "applies %d door %d tool %d burn %d paint %d picker %d creature %d", applies, door, tool, burn, paint, picker, creature);
    check(applies && door && tool && burn && paint && picker && creature,
          "smallDiv: the size applies to build, mine and paint of a block that can be small; whole everywhere else", d);
    hud->buildDiv = 1;
    int seq[3];
    for (int i = 0; i < 3; i++) { hud->cycleBuildDiv(); seq[i] = hud->buildDiv; }
    std::snprintf(d, sizeof d, "%d %d %d", seq[0], seq[1], seq[2]);
    check(seq[0] == 2 && seq[1] == 4 && seq[2] == 1, "cycleBuildDiv: 1/2, 1/4, whole", d);
    ::SMALL_BLOCKS_ENABLED = false;
    hud->buildDiv = 2;
    hud->mode = MODE_BUILD;
    hud->blocktype = TYPE_STONE;
    const bool offDiv = hud->smallDiv() == 1;
    hud->cycleBuildDiv();
    check(offDiv && hud->buildDiv == 1, "Small blocks off: smallDiv is 1 and the size cycle refuses", "");
    ::SMALL_BLOCKS_ENABLED = true;
    hud->buildDiv = 1;
    fly_set_state(0);
}

// MB.18: a whole block built against small blocks goes across the face of the cell the ray hits, not across the face
// where the ray entered the host's voxel. A lower slab, an upper slab and a stair, each alone in air, from 1-5 blocks.
void section_aim() {
    char d[512];
    Terrain* t = World::getWorld->terrain;
    Hud* hud = World::getWorld->hud;
    Player* pl = World::getWorld->player;
    const int y = g_world_height - 24;
    const int bx = (65536 / CHUNK_SIZE) * CHUNK_SIZE, X = bx + 8, Z = bx + 8 * CHUNK_SIZE + 8;
    for (int x = X - 6; x <= X + 6; x++)
        for (int z = Z - 6; z <= Z + 6; z++)
            for (int yy = y - 6; yy <= y + 6; yy++)
                if (t->getLand(x, z, yy) != 0) t->updateChunks(x, z, yy, TYPE_NONE);
    hud->buildDiv = 1;
    hud->mode = MODE_BUILD;
    hud->blocktype = TYPE_STONE;
    fly_set_state(2);
    pl->pos = MakeVector(X + 0.5f, y + 3.0f, Z + 0.5f);
    pl->vel = MakeVector(0, 0, 0);
    tick(2);
    const float off = World::getWorld->cam->py - pl->pos.y;
    // Aim at point a of the host's voxel from `dist` blocks out along v (all x, y up, z).
    auto aims = [&](const char* what, Vector a, Vector v, int dx, int dy, int dz) {
        NormalizeVector(&v);
        std::string got;
        for (int dist = 1; dist <= 5; dist++) {
            pl->pos = MakeVector(X + a.x + v.x * dist, y + a.y + v.y * dist - off, Z + a.z + v.z * dist);
            pl->vel = MakeVector(0, 0, 0);
            pl->yaw = std::atan2(-v.z, -v.x) * 180.0f / (float)M_PI;
            const float k = -v.y / std::sqrt(v.x * v.x + v.z * v.z);   // Camera::render2 looks along rise/run = s/(1-|s|)
            pl->pitch = std::asin(k / (1.0f + std::fabs(k))) * 180.0f / (float)M_PI;
            tick(1);
            const Point3D p = findWorldCoords((int)(SCREEN_HEIGHT / 2), (int)(SCREEN_WIDTH / 2), FC_PLACE);
            if (p.x != X + dx || p.y != y + dy || p.z != Z + dz || fwc_cell.m != 0) {
                std::snprintf(d, sizeof d, " at %d: (%d,%d,%d)", dist, p.x - X, p.y - y, p.z - Z);
                got += d;
            }
        }
        check(got.empty(), what, got.c_str());
    };
    std::string why;
    // a 1/2 host: bit cx of `low` fills that column of the bottom layer, of `high` the top one
    auto host = [&](int low, int high) {
        t->updateChunks(X, Z, y, TYPE_NONE);
        for (int cx = 0; cx < 2; cx++)
            for (int cz = 0; cz < 2; cz++) {
                if (low >> cx & 1) t->setCell(X, Z, y, 2, cx, cz, 0, TYPE_STONE, 0, &why);
                if (high >> cx & 1) t->setCell(X, Z, y, 2, cx, cz, 1, TYPE_STONE, 0, &why);
            }
    };
    host(3, 0);
    aims("aim: a slab's top, seen at a shallow angle, builds above", MakeVector(0.7f, 0.5f, 0.5f), MakeVector(-1, 0.3f, 0), 0, 1, 0);
    aims("aim: a slab's top, seen from above, builds above", MakeVector(0.5f, 0.5f, 0.5f), MakeVector(-0.3f, 1, 0), 0, 1, 0);
    aims("aim: a slab's -x side builds beside", MakeVector(0, 0.25f, 0.5f), MakeVector(-1, 0.3f, 0), -1, 0, 0);
    aims("aim: a slab's +x side builds beside", MakeVector(1, 0.25f, 0.5f), MakeVector(1, 0.3f, 0), 1, 0, 0);
    aims("aim: a slab's -z side builds beside", MakeVector(0.5f, 0.25f, 0), MakeVector(0, 0.3f, -1), 0, 0, -1);
    aims("aim: a slab's +z side builds beside", MakeVector(0.5f, 0.25f, 1), MakeVector(0, 0.3f, 1), 0, 0, 1);
    aims("aim: a slab's underside builds below", MakeVector(0.5f, 0, 0.5f), MakeVector(-0.3f, -1, 0), 0, -1, 0);
    host(0, 3);
    aims("aim: an upper slab's underside, seen at a shallow angle, builds below", MakeVector(0.7f, 0.5f, 0.5f), MakeVector(-1, -0.3f, 0), 0, -1, 0);
    host(3, 2);   // a stair rising toward +x
    aims("aim: a stair's lower tread builds above", MakeVector(0.25f, 0.5f, 0.5f), MakeVector(-0.5f, 1, 0), 0, 1, 0);
    aims("aim: a stair's upper tread builds above", MakeVector(0.75f, 1, 0.5f), MakeVector(-0.5f, 1, 0), 0, 1, 0);
    aims("aim: a stair's riser builds in front of it", MakeVector(0.5f, 0.75f, 0.5f), MakeVector(-1, 0.4f, 0), -1, 0, 0);
    aims("aim: a stair's riser, seen from above the voxel, builds in front of it", MakeVector(0.5f, 0.6f, 0.5f), MakeVector(-1, 1.5f, 0), -1, 0, 0);
    aims("aim: a stair's underside builds below", MakeVector(0.5f, 0, 0.5f), MakeVector(-0.3f, -1, 0), 0, -1, 0);
    t->updateChunks(X, Z, y, TYPE_NONE);
    pl->pitch = 0;
    pl->yaw = 0;
    fly_set_state(0);
}

// ---- 6 ----------------------------------------------------------------------------------------------------------
// MB.5 (plan §6): per-cell collision and the step-up. A walker is driven into a 1/2 slab (stepped onto), a 1/4 step
// (stepped onto), a 3/4 wall (blocked), and a flier into the slab (never stepped).
void section_collide() {
    char d[512];
    Terrain* t = World::getWorld->terrain;
    Player* pl = World::getWorld->player;
    const int H = g_world_height, y = H - 24;
    const int bx = (65536 / CHUNK_SIZE) * CHUNK_SIZE, Z = bx + 6 * CHUNK_SIZE + 8;
    std::string why;
    for (int x = bx; x <= bx + 16; x++)
        for (int dz = -2; dz <= 2; dz++) {
            for (int dy = -1; dy <= 3; dy++)
                if (t->getLand(x, Z + dz, y + dy) != 0) t->updateChunks(x, Z + dz, y + dy, TYPE_NONE);
            t->updateChunks(x, Z + dz, y - 1, TYPE_STONE);
        }
    // a lower-half slab at +4, a 1/4 step at +8 (z row -1), a 3/4 wall at +12 (z row +1)
    for (int cx = 0; cx < 2; cx++)
        for (int cz = 0; cz < 2; cz++) t->setCell(bx + 4, Z, y, 2, cx, cz, 0, TYPE_STONE, 0, &why);
    for (int cx = 0; cx < 4; cx++)
        for (int cz = 0; cz < 4; cz++) t->setCell(bx + 8, Z - 1, y, 4, cx, cz, 0, TYPE_STONE, 0, &why);
    for (int cx = 0; cx < 4; cx++)
        for (int cz = 0; cz < 4; cz++)
            for (int cy = 0; cy < 3; cy++) t->setCell(bx + 12, Z + 1, y, 4, cx, cz, cy, TYPE_STONE, 0, &why);
    float minEye = 0;    // MB.13: the lowest eye offset during the last walk
    float maxEye = 0;    // ...and the highest
    float maxFeet = 0;   // the highest the walker's feet got during the last walk
    auto walk = [&](float x0, float z0, int state, float stopX) {
        fly_set_state(state);
        pl->pos = MakeVector(x0, y + (state ? 1.2f : 0.1f) + pl->boxheight / 2, z0);
        pl->vel = MakeVector(0, 0, 0);
        tick(30);
        float feet0 = pl->pos.y - pl->boxheight / 2;
        maxFeet = 0;
        minEye = maxEye = 0;
        pl->yaw = 0;
        int settle = 0;   // a tick's engine time follows the wall clock, so walk to stopX, then stand 100 ticks
        for (int i = 0; i < 4000 && settle < 100; i++) {   // the ground ramp is slow: hold 5 b/s
            bool arrived = pl->pos.x >= stopX;
            if (arrived) settle++;
            if (state) eden_set_move_input(arrived ? 0.0f : 1.0f, 0.0f, 1.0f);
            else pl->vel.x = arrived ? 0.0f : 5.0f;
            tick(1);
            maxFeet = std::fmax(maxFeet, pl->pos.y - pl->boxheight / 2);
            minEye = std::fmin(minEye, player_eye_offset);
            maxEye = std::fmax(maxEye, player_eye_offset);
        }
        eden_set_move_input(0.0f, 0.0f, 1.0f);
        tick(2);
        return feet0;
    };
    float f0 = walk(bx + 1.5f, Z + 0.5f, 0, bx + 4.6f);
    float feet = pl->pos.y - pl->boxheight / 2;
    std::snprintf(d, sizeof d, "feet %.3f -> %.3f, x %.2f (slab at %d)", f0, feet, pl->pos.x - bx, 4);
    check(pl->pos.x > bx + 4.2f && feet >= y + 0.5f - 0.02f && feet < y + 0.6f, "walking into a 1/2 slab steps onto it (no autojump needed)", d);
    // MB.13: the eye lagged the step (collision above is unchanged) and has caught up since
    std::snprintf(d, sizeof d, "offset %.4f", player_eye_offset);
    check(player_eye_offset == 0 && std::fabs(World::getWorld->cam->py - (pl->pos.y + 3 * pl->boxheight / 10)) < 0.003f, "step smoothing: the eye offset has decayed to 0 once standing on the slab", d);
    std::snprintf(d, sizeof d, "lowest offset %.3f", minEye);
    check(minEye < -0.2f && minEye >= -0.55f, "step smoothing: stepping onto the 1/2 slab put the eye below the body, then it caught up", d);
    f0 = walk(bx + 6.5f, Z - 0.5f, 0, bx + 9.3f);
    feet = pl->pos.y - pl->boxheight / 2;
    std::snprintf(d, sizeof d, "highest feet %.3f, x %.2f", maxFeet, pl->pos.x - bx);
    check(pl->pos.x > bx + 9 && maxFeet >= y + 0.25f - 0.02f && maxFeet < y + 0.35f, "walking into a 1/4 step steps onto it", d);
    f0 = walk(bx + 10.5f, Z + 1.5f, 0, bx + 11.2f);
    feet = pl->pos.y - pl->boxheight / 2;
    std::snprintf(d, sizeof d, "feet %.3f, x %.2f", feet, pl->pos.x - bx);
    check(pl->pos.x < bx + 12 && feet < y + 0.1f, "a 3/4 wall blocks the walker", d);
    // a full-block ramp up, two blocks of flat, a ramp down: a slope is not a step, so the eye stays with the body
    t->updateChunks(bx + 4, Z - 2, y, TYPE_STONE_RAMP4);
    t->updateChunks(bx + 5, Z - 2, y, TYPE_STONE);
    t->updateChunks(bx + 6, Z - 2, y, TYPE_STONE);
    t->updateChunks(bx + 7, Z - 2, y, TYPE_STONE_RAMP2);
    g_app->setFixedEtime(1.0f / 60.0f);   // real-frame height changes; the wall clock's tiny ticks climb too little to notice
    walk(bx + 1.5f, Z - 1.5f, 0, bx + 9.5f);
    g_app->setFixedEtime(0.0f);
    feet = pl->pos.y - pl->boxheight / 2;
    std::snprintf(d, sizeof d, "highest feet %.3f, end feet %.3f, x %.2f, eye offset %.3f..%.3f", maxFeet, feet, pl->pos.x - bx, minEye, maxEye);
    check(pl->pos.x > bx + 9 && maxFeet > y + 0.98f && feet < y + 0.1f && minEye == 0 && maxEye == 0, "walking over a ramp keeps the eye fixed to the body", d);
    walk(bx + 1.5f, Z + 0.5f, 1, bx + 3.5f);
    feet = pl->pos.y - pl->boxheight / 2;
    std::snprintf(d, sizeof d, "feet %.3f, x %.2f", feet, pl->pos.x - bx);
    check(pl->pos.x > bx + 3 && feet < y + 1.4f && feet > y + 1.0f, "a flier's height is untouched by cells below it", d);
    fly_set_state(0);
    pl->pos = MakeVector(bx + 2.5f, y + 0.5f + pl->boxheight / 2, Z + 0.5f);
    pl->vel = MakeVector(0, 0, 0);
    tick(10);
    check(!pl->boxBlocked(), "the box beside a slab is not blocked", "");
    pl->pos = MakeVector(bx + 4.5f, y + 0.2f + pl->boxheight / 2, Z + 0.5f);
    check(pl->boxBlocked(), "the box inside a slab's cell is blocked", "");
    pl->pos = MakeVector(bx + 4.5f, y + 0.5f + pl->boxheight / 2, Z + 0.5f);
    check(!pl->boxBlocked(), "the box standing on the slab's top is not blocked", "");
}

// MB.15: walking on small blocks as a player does, forward held and the view turned toward a wall: stairs leaning on it, a
// 1/2 climb as quick as a 1/4 one, a slab as the step up to a full block, and what a full block does otherwise.
void section_walk() {
    char d[256];
    Terrain* t = World::getWorld->terrain;
    Player* pl = World::getWorld->player;
    const int y = g_world_height - 24;
    const int bx = (65536 / CHUNK_SIZE) * CHUNK_SIZE, Z = bx + 6 * CHUNK_SIZE + 8;
    const bool autojump = pl->autojump_option;
    std::string why;
    auto put = [&](int x, int z, int yy, int type) { if (t->getLand(x, z, yy) != type) t->updateChunks(x, z, yy, type); };
    auto clear = [&]() {
        for (int x = bx; x <= bx + 14; x++)
            for (int z = Z - 3; z <= Z + 1; z++) {
                put(x, z, y - 1, TYPE_STONE);
                for (int yy = y; yy <= y + 7; yy++) put(x, z, yy, TYPE_NONE);
            }
    };
    // `n` cells of 1/n: a stair one voxel deep whose steps rise along +x (n 2 or 4), or its lowest step only (a slab)
    auto small = [&](int x, int z, int yy, int n, bool slab) {
        for (int cx = 0; cx < n; cx++)
            for (int cz = 0; cz < n; cz++)
                for (int cy = 0; cy <= (slab ? 0 : cx); cy++) t->setCell(x, z, yy, n, cx, cz, cy, TYPE_STONE, 0, &why);
    };
    auto wall = [&]() {
        for (int x = bx; x <= bx + 14; x++)
            for (int yy = y; yy <= y + 6; yy++) put(x, Z + 1, yy, TYPE_BRICK);
    };
    auto stairs = [&](int n) {
        clear();
        for (int i = 0; i < 3; i++)
            for (int z = Z - 2; z <= Z; z++) {
                for (int k = 0; k < i; k++) put(bx + 5 + i, z, y + k, TYPE_STONE);
                small(bx + 5 + i, z, y + i, n, false);
            }
    };
    float maxFeet = 0;
    // From x 1 to stopX; the frames it took, or -1 for never within 5 s.
    auto walk = [&](float yaw, float stopX, int hz = 60) {
        g_app->setFixedEtime(1.0f / hz);
        fly_set_state(0);
        pl->autojump_option = false;
        pl->pos = MakeVector(bx + 1.0f, y + 0.02f + pl->boxheight / 2, Z + 0.5f);
        pl->vel = MakeVector(0, 0, 0);
        pl->yaw = yaw;
        pl->pitch = 0;
        tick(10);
        eden_set_move_input(1.0f, 0.0f, 1.0f);
        maxFeet = 0;
        int i = 0;
        for (; i < 5 * hz && pl->pos.x < bx + stopX; i++) {
            tick(1);
            maxFeet = std::fmax(maxFeet, pl->pos.y - pl->boxheight / 2 - y);
        }
        eden_set_move_input(0.0f, 0.0f, 1.0f);
        tick(2);
        g_app->setFixedEtime(0.0f);
        return i < 5 * hz ? i : -1;
    };

    int climb[2] = {};
    for (int k = 0; k < 2; k++) {
        const int n = k ? 4 : 2;
        stairs(n);
        climb[k] = walk(0, 7.8f);
        wall();
        int took[4], bad = 0;
        const float yaws[4] = {5, 15, 30, 30};
        const int hz[4] = {60, 60, 60, 20};
        for (int i = 0; i < 4; i++) {
            took[i] = walk(yaws[i], 7.8f, hz[i]);
            bad += took[i] < 0 || maxFeet < 2.9f || pl->pos.z < Z + 0.6f;   // up, and against the wall all along
        }
        std::snprintf(d, sizeof d, "frames %d %d %d, at 20 Hz %d; z %.3f", took[0], took[1], took[2], took[3], pl->pos.z - Z);
        check(!bad, k ? "1/4 stairs are climbed leaning on a wall" : "1/2 stairs are climbed leaning on a wall", d);
    }
    std::snprintf(d, sizeof d, "1/2 %d frames, 1/4 %d", climb[0], climb[1]);
    check(climb[0] > 0 && climb[1] > 0 && std::abs(climb[0] - climb[1]) <= 3, "1/2 stairs are climbed as fast as 1/4 stairs", d);

    clear();
    small(bx + 5, Z, y, 2, true);
    for (int x = 6; x <= 8; x++) put(bx + x, Z, y, TYPE_STONE);
    int took = walk(0, 7.5f);
    std::snprintf(d, sizeof d, "%d frames, highest feet %.3f", took, maxFeet);
    check(took > 0 && maxFeet > 0.98f && maxFeet < 1.1f, "a 1/2 slab leads up onto a full block without Auto-jump", d);
    put(bx + 6, Z, y + 1, TYPE_STONE);
    took = walk(0, 7.5f);
    std::snprintf(d, sizeof d, "%d frames, highest feet %.3f", took, maxFeet);
    check(took < 0 && maxFeet < 0.6f, "two full blocks behind the slab still stop the walker", d);

    clear();
    small(bx + 5, Z, y, 4, true);
    for (int x = 6; x <= 8; x++) put(bx + x, Z, y, TYPE_STONE);
    took = walk(0, 7.5f);
    std::snprintf(d, sizeof d, "%d frames, highest feet %.3f", took, maxFeet);
    check(took < 0 && maxFeet < 0.35f, "a 1/4 slab does not: a full block is 3/4 above it", d);

    // Not from a small block: walking from the floor, and a jump that meets the block's side half way up
    clear();
    for (int x = 6; x <= 8; x++) put(bx + x, Z, y, TYPE_STONE);
    took = walk(0, 7.5f);
    std::snprintf(d, sizeof d, "%d frames, highest feet %.3f", took, maxFeet);
    check(took < 0 && maxFeet < 0.05f, "a full block on the floor stops the walker", d);
    // Feet 0.6 up beside the block, falling: a step would put them on its top.
    pl->pos = MakeVector(bx + 6 - pl->boxbase / 2 - 0.02f, y + 0.6f + pl->boxheight / 2, Z + 0.5f);
    pl->vel = MakeVector(0, 0, 0);
    pl->jumping = true;
    g_app->setFixedEtime(1.0f / 60);
    float top = 0;
    for (int i = 0; i < 40; i++) {
        pl->vel.x = 3.0f;
        tick(1);
        top = std::fmax(top, pl->pos.y - pl->boxheight / 2 - y);
    }
    g_app->setFixedEtime(0.0f);
    std::snprintf(d, sizeof d, "highest feet %.3f, x %.2f", top, pl->pos.x - bx);
    check(top < 0.65f && pl->pos.x < bx + 6, "a jump that meets a full block's side slides down it", d);

    clear();
    pl->autojump_option = autojump;
    pl->yaw = 0;
}

// ---- 7 ----------------------------------------------------------------------------------------------------------
// MB.6 (plan §1): a host is solid to liquids, never burns, is taken whole by a mine and a blast, and takes no sign.
void section_rules() {
    char d[512];
    Terrain* t = World::getWorld->terrain;
    const int H = g_world_height, y = H - 24;
    const int bx = (65536 / CHUNK_SIZE) * CHUNK_SIZE, Z = bx + 6 * CHUNK_SIZE + 8;
    std::string why;
    const int X = bx + 4;
    for (int x = X - 3; x <= X + 3; x++)
        for (int dz = -3; dz <= 3; dz++) {
            for (int dy = -1; dy <= 3; dy++)
                if (t->getLand(x, Z + dz, y + dy) != 0) t->updateChunks(x, Z + dz, y + dy, TYPE_NONE);
            t->updateChunks(x, Z + dz, y - 1, TYPE_STONE);
        }
    auto make = [&](int x, int z) {
        for (int cx = 0; cx < 2; cx++)
            for (int cz = 0; cz < 2; cz++) t->setCell(x, z, y, 2, cx, cz, 0, TYPE_WOOD, 0, &why);
        return t->getLand(x, z, y) == TYPE_CUSTOM && t->hostAt(x, z, y) != NULL;
    };
    const bool made = make(X, Z);
    // liquids: a source beside the host never flows into it
    t->updateChunks(X + 1, Z, y, TYPE_WATER);
    t->liquids->addSource(X + 1, Z, y);
    for (int i = 0; i < 400; i++) t->liquids->update(0.05f);
    const bool wet = t->getLand(X + 1, Z, y) != 0 && t->getLand(X + 2, Z, y) != 0;
    std::snprintf(d, sizeof d, "made %d type %d host %d water-spread %d", made, t->getLand(X, Z, y), t->hostAt(X, Z, y) != NULL, wet);
    check(made && t->getLand(X, Z, y) == TYPE_CUSTOM && t->hostAt(X, Z, y) != NULL && wet, "rules: water spreads around a host and never into it", d);
    // fire: a host does not burn
    t->burnBlock(X, Z, y, false);
    for (int i = 0; i < 100; i++) t->update(0.05f);
    check(t->getLand(X, Z, y) == TYPE_CUSTOM && t->hostAt(X, Z, y) != NULL, "rules: a host does not burn", "");
    // signs: refused on a host (the Lua/console path), the prompt path answers a refusal
    std::string sw;
    const bool sign = SignTool::set(X, Z, y, 3, "hi", 0, 0.0f, &sw);
    check(!sign && sw.find("small blocks") != std::string::npos, "rules: eden.setsign refuses a sign on a host", sw.c_str());
    check(SignTool::use(X, Z, y, 0, 1, 0, 0.0f) == SignTool::USE_REFUSED_AIR, "rules: the sign tool refuses a host", "");
    // a mine and a blast take the whole host
    const bool mined = (t->destroyBlock(X, Z, y, false), t->getLand(X, Z, y) == 0 && t->hostAt(X, Z, y) == NULL);
    const bool again = make(X, Z);
    t->destroyBlock(X, Z, y, true);
    const bool blown = t->getLand(X, Z, y) == 0 && t->hostAt(X, Z, y) == NULL;
    std::snprintf(d, sizeof d, "mine %d again %d blast %d", mined, again, blown);
    check(mined && again && blown, "rules: a mine and a blast each remove the whole host", d);
}

// ---- budget (plan §5) -------------------------------------------------------------------------------------------
int run_budget() {
    char d[512];
    const std::string out = "../TESTERS/mb/budget";
    mkdirs(out);
    const char* name = "mb-budget";
    for (int i = 0, n = eden_menu_world_count(); i < n; ++i)
        if (!std::strcmp(name, eden_menu_world_name(i))) { eden_menu_delete_at(i); break; }
    if (!open_world(name, 256)) { check(false, "the budget world opens", name); return 1; }
    g_autosave_seconds = 0;
    const float X0 = 65536.5f, Z0 = 65536.5f;
    eden_console_teleport(X0, 200, Z0);
    tick(g_opt.frames);
    Terrain* t = World::getWorld->terrain;
    FileManager* fm = World::getWorld->fm;
    const int bx = ((int)X0 / CHUNK_SIZE) * CHUNK_SIZE, bz = ((int)Z0 / CHUNK_SIZE) * CHUNK_SIZE, y = 216;
    struct P { int x, z, type; };
    std::vector<P> hosts;
    // A: the street, 4 x 3 chunks: 2,000 1/2 slabs and stairs, then 500 1/4 trims
    for (int i = 0; i < 2500; i++) {
        const int x = bx + i % 64, z = bz + i / 64;
        if (i < 2000) {
            (i & 1) ? stair(t, x, z, y, TYPE_STONE) : slab(t, x, z, y, TYPE_STONE);
            hosts.push_back({x, z, TYPE_STONE});
        } else {
            for (int cx = 0; cx < 4; cx++) put(t, x, z, y, 4, cx, 0, 0, TYPE_WOOD);
            hosts.push_back({x, z, TYPE_WOOD});
        }
    }
    // B: the worst chunk, 8 chunks off in -x
    const int wx = bx - 8 * CHUNK_SIZE;
    for (int x = 0; x < CHUNK_SIZE; x++)
        for (int z = 0; z < CHUNK_SIZE; z++) checker(t, wx + x, bz + z, y, 4, TYPE_STONE);
    int nh = 0;
    for (const P& p : hosts) nh += t->hostAt(p.x, p.z, y) != nullptr;
    for (int x = 0; x < CHUNK_SIZE; x++)
        for (int z = 0; z < CHUNK_SIZE; z++) nh += t->hostAt(wx + x, bz + z, y) != nullptr;
    std::snprintf(d, sizeof d, "%d hosts (want 2500 + 256)", nh);
    check(nh == 2756, "the budget hosts are placed", d);

    auto street = [&](int* see) {
        int a = 0, b = 0;
        for (int kx = 0; kx < 4; kx++)
            for (int kz = 0; kz < 3; kz++) {
                int v2 = 0;
                a += verts(chunk_at(t, bx + kx * CHUNK_SIZE, bz + kz * CHUNK_SIZE, y), &v2);
                b += v2;
            }
        *see = b;
        return a;
    };
    int sa2 = 0;
    const int sa = street(&sa2);
    TerrainChunk* wc = chunk_at(t, wx, bz, y);
    const int vb = verts(wc);
    double best = 1e9, sum = 0;
    const int runs = 10;
    for (int r = 0; r < runs; r++) {
        if (wc->needsVBO) wc->prepareVBO();
        const Uint64 t0 = SDL_GetPerformanceCounter();
        wc->rebuild2();
        const double ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
        wc->prepareVBO();
        best = std::min(best, ms);
        sum += ms;
    }
    const bool s1 = fm->saveWorld();
    const std::string file = eden_debug_world_file();
    const bool c1 = s1 && copy_file(file, out + "/A.emod");

    // A': every host its own type as a full block
    for (const P& p : hosts) t->updateChunks(p.x, p.z, y, p.type);
    for (int x = 0; x < CHUNK_SIZE; x++)
        for (int z = 0; z < CHUNK_SIZE; z++) t->updateChunks(wx + x, bz + z, y, TYPE_STONE);
    int sp2 = 0;
    const int sp = street(&sp2);
    const bool s2 = fm->saveWorld();
    const bool c2 = s2 && copy_file(file, out + "/A-prime.emod");
    std::printf("[eden-small] budget: A street %d + %d see-through vertices, A' %d + %d (A/A' %.2f)\n", sa, sa2, sp, sp2,
                sp ? (double)sa / sp : 0.0);
    std::printf("[eden-small] budget: B worst chunk %d vertices (%.1f MB), rebuild2 best %.2f ms, mean %.2f ms over %d\n", vb,
                vb * 16.0 / (1024 * 1024), best, sum / runs, runs);
    std::printf("[eden-small] budget: files %s/A.emod, %s/A-prime.emod; street at --at=%d,%d,%d\n", out.c_str(), out.c_str(),
                bx + 32, y + 2, bz + 20);
    check(c1 && c2, "A and A' saved and copied", fm->lastSaveError().c_str());
    std::snprintf(d, sizeof d, "%d (want 256 x 768)", vb);
    check(vb == 196608, "B: 256 1/4 checkerboard hosts in one chunk", d);
    std::snprintf(d, sizeof d, "best %.2f ms", best);
    check(best <= 8.0, "B's chunk rebuilds in <= 8 ms (plan §5 Mac pass)", d);
    return 0;
}

}  // namespace

// ---- 8 ----------------------------------------------------------------------------------------------------------
// MB.16: an edit loses nothing and leaves nothing behind. Paint changes only paint, a block with a sign or a command
// block is not split, and an edit that changes nothing does not mark its chunk.
void section_losses() {
    char d[512];
    Terrain* t = World::getWorld->terrain;
    Hud* hud = World::getWorld->hud;
    Player* pl = World::getWorld->player;
    const int H = g_world_height, y = H - 24;
    const int bx = (65536 / CHUNK_SIZE) * CHUNK_SIZE, Z = bx + 7 * CHUNK_SIZE + 8, X = bx + 4;
    std::string why;
    for (int x = X - 1; x <= X + 6; x++)
        if (t->getLand(x, Z, y) != 0) t->updateChunks(x, Z, y, TYPE_NONE);
    auto chunk = [&]() { return t->chunkTable[threeToOne(X / CHUNK_SIZE, y / CHUNK_SIZE, Z / CHUNK_SIZE)]; };

    // 1/2 paint over 1/4 blocks: the first covered cell already has the colour, the second does not
    t->setCell(X, Z, y, 4, 0, 0, 0, TYPE_STONE, 7, &why);
    t->setCell(X, Z, y, 4, 1, 1, 1, TYPE_WOOD, 0, &why);
    t->setCell(X, Z, y, 4, 3, 3, 3, TYPE_BRICK, 0, &why);
    const Point3D at = {X, y, Z};
    const FwcCell half = {2, 0, 0, 0};
    hud->paintColor = 7;
    pl->smallEdit(MODE_PAINT, at, half);
    const SmallHost* h = t->hostAt(X, Z, y);
    int filled = 0;
    for (int i = 0; h && i < h->count(); i++) filled += h->type(i) != 0;
    const int a = sh_index(4, 0, 0, 0), b = sh_index(4, 1, 1, 1), c = sh_index(4, 3, 3, 3);
    std::snprintf(d, sizeof d, "host %d filled %d", h != NULL, filled);
    check(h && h->n == 4 && filled == 3 && h->type(a) == TYPE_STONE && h->type(b) == TYPE_WOOD && h->type(c) == TYPE_BRICK &&
          h->paint(a) == 7 && h->paint(b) == 7 && h->paint(c) == 0, "a 1/2 paint on 1/4 blocks changes only their paint: types and air stay", d);

    // nothing to change: the chunk is not marked
    chunk()->modified = false;
    const bool samePaint = !t->paintCell(X, Z, y, 2, 0, 0, 0, 7, &why);
    const bool sameCell = t->setCell(X, Z, y, 4, 1, 1, 1, TYPE_WOOD, 7, &why);
    t->paintHost(X, Z, y, 9);
    chunk()->modified = false;
    const bool sameHost = !t->paintHost(X, Z, y, 9);
    std::snprintf(d, sizeof d, "paint %d cell %d host %d modified %d", samePaint, sameCell, sameHost, (int)chunk()->modified);
    check(samePaint && sameCell && sameHost && !chunk()->modified, "a same-colour repaint and an identical cell mark nothing", d);

    // a sign, then a command block: neither block can be split
    auto whole = [&](int x, int type) {
        why.clear();
        const bool mine = t->setCell(x, Z, y, 2, 0, 0, 0, 0, 0, &why);
        const bool paint = t->paintCell(x, Z, y, 4, 0, 0, 0, 12, &why);
        std::snprintf(d, sizeof d, "mine %d paint %d type %d: %s", mine, paint, t->getLand(x, Z, y), why.c_str());
        return !mine && !paint && t->getLand(x, Z, y) == type && !t->hostAt(x, Z, y) &&
               why.find("sign or command block") != std::string::npos;
    };
    WorldTrailer* tr = World::getWorld->fm->trailer();
    t->updateChunks(X + 2, Z, y, TYPE_STONE);
    const bool hung = SignTool::set(X + 2, Z, y, 3, "hi", 0, 0.0f, &why);
    const bool signKept = whole(X + 2, TYPE_STONE);
    check(hung && signKept && tr->hasAnchored(TrailerPos::fromTerrainArgs(X + 2, Z, y)), "a block with a sign is not split, and keeps it", d);
    t->updateChunks(X + 4, Z, y, TYPE_STEEL);
    const bool cmd = tr->addCmd(TrailerPos::fromTerrainArgs(X + 4, Z, y), "say hi") == WorldTrailer::TR_OK;
    check(cmd && whole(X + 4, TYPE_STEEL), "a command block is not split", d);
    t->updateChunks(X + 2, Z, y, TYPE_NONE);   // the sign goes with its block
    t->updateChunks(X + 4, Z, y, TYPE_NONE);
    t->updateChunks(X + 2, Z, y, TYPE_STONE);
    check(t->setCell(X + 2, Z, y, 2, 0, 0, 0, 0, 0, &why) && t->hostAt(X + 2, Z, y) != NULL, "the same block without them is split", why.c_str());
}

int run_smallblocks_selftest() {
    ::SMALL_BLOCKS_ENABLED = true;   // the toggle defaults off; the legs below drive the feature
    g_selftestTag = "eden-small";
    if (!mutation_known("eden-small", "--emod-mutate", g_opt.emodMutate, {"dropsmall"})) return 2;
    if (!mutation_known("eden-small", "--export-mutate", g_opt.exportMutate, {"keep80"})) return 2;
    if (!mutation_known("eden-small", "--mesh-mutate", g_opt.meshMutate, {"hostcount"})) return 2;
    FileManager::testDropSmall = g_opt.emodMutate == "dropsmall";
    emod::test_keep80 = g_opt.exportMutate == "keep80";
    ::g_test_hostcount = g_opt.meshMutate == "hostcount";
    if (g_opt.smallSub == "budget") {
        run_budget();
    } else if (!g_opt.smallSub.empty()) {
        std::printf("[eden-small] unknown --smallblocks-selftest=%s (budget)\n", g_opt.smallSub.c_str());
        return 2;
    } else {
        if (g_opt.emodFixtures.empty()) g_opt.emodFixtures = "../port/tools/fixtures/emod";
        section_pure();
        section_export(eden_platform_documents_root());
        section_engine();
        section_mesh();
        section_edit();
        section_aim();
        section_collide();
        section_walk();
        section_rules();
        section_losses();
    }
    std::printf("[eden-small] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    std::fflush(stdout);
    return g_selftestFailures ? 1 : 0;
}

}  // namespace g_small
}  // namespace harness
