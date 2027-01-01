//
//  MpWorld.cpp
//  Emod — Stage MP / MP.3a: the session world's overlay, landing hook and commit to RAM; MP.3b: the live
//  world (queue, step 5c apply, REGION pacer, reconcile); MP.4: edits out at the intent sites, peers' edits in. See MpWorld.h and
//  WORKING/multiplayer-engine-plan-2026-10-17.md §2-§7.
//
#include "MpWorld.h"
#include "Globals.h"
#include "World.h"
#include "Terrain.h"
#include "TerrainChunk.h"
#include "FileManager.h"
#include "Menu.h"
#include "Hud.h"
#include "Player.h"
#include "Util.h"
#include "ServerMenu.h"
#include "ChatFeed.h"   // MP.7
#include "WorldTrailer.h"
#include "SkyCycle.h"   // DN.2: the session-local clock
#include "Weather.h"    // AT.1b: session-local weather, never saved
#include "ModScript.h"  // K.4: the player's edits are mod-script events

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <vector>

extern block8* blockarray;
extern int g_offcx, g_offcz;   // GBLOCK reads them (Globals.cpp)
extern BurnNode* burnList;      // TerrainStream.cpp: the fires (MP.4 marks the player's own)
extern bool NOCLIP_MODE;        // Player.cpp

namespace MpWorld {

bool testNoEvictCommit = false;
bool testAllow80 = false;
bool testNoLandHook = false;
bool testNoPark = false;
size_t overlayCapBytes = size_t(48) << 20;

namespace {

// A column's delta: entries `idx16 << 16 | type8 << 8 | colour8`, sorted (so by idx), where
// idx = x*4096 + z*256 + y inside the column -- CC order at 256z, exactly 16 bits. An entry equal to
// flat (the recipe's type, colour 0) is never stored.
typedef std::vector<uint32_t> ColumnDelta;
const int kColH = 256;       // a session is always 256z
const size_t kSignBytes = size_t(8) << 20;   // ~52,000 signs; a server may hold 20,000, a world file 6,553
const int kMaxCoord = 1 << 19;   // twoToOne packs 15 bits of chunk: cells at x or z >= 524,288 can't be addressed

std::unordered_map<uint32_t, ColumnDelta> g_overlay;
bool g_inBurst = false;
int g_dropped = 0;
int g_editsSinceCap = 0;   // applyAction
WorldFileHeader g_header;
std::string g_name;   // "mp:<host>:<port>"; "" outside a session
bool g_creaturesWanted = true, g_creaturesKnown = false;

inline uint32_t colKey(int cx, int cz) { return ((uint32_t)cx << 15) | (uint32_t)cz; }
inline uint32_t pack(int idx, int t, int c) { return ((uint32_t)idx << 16) | ((uint32_t)(t & 0xff) << 8) | (uint32_t)(c & 0xff); }
inline int entIdx(uint32_t e) { return (int)(e >> 16); }
inline int entType(uint32_t e) { return (int)(signed char)((e >> 8) & 0xff); }
inline int entColor(uint32_t e) { return (int)(e & 0xff); }
inline uint64_t cellKey(int x, int y, int z) {
    return ((uint64_t)colKey(x >> 4, z >> 4) << 16) | (uint64_t)((x & 15) * 4096 + (z & 15) * 256 + y);
}
inline int keyX(uint64_t k) { return (int)((k >> 31) & 0x7fff) * 16 + (int)((k >> 12) & 15); }
inline int keyZ(uint64_t k) { return (int)((k >> 16) & 0x7fff) * 16 + (int)((k >> 8) & 15); }
inline int keyY(uint64_t k) { return (int)(k & 255); }

// A set of cellKeys as one bitmap a chunk. A reply can name hundreds of thousands of cells, chunk by chunk: a hash node
// each took 40 bytes and a quarter of the time spent applying it.
class CellSet {
public:
    CellSet() { forget(); }
    CellSet(CellSet&&) = default;   // the nodes `last_` points to move with the map; copying would leave it behind
    CellSet& operator=(CellSet&&) = default;
    bool insert(uint64_t key) {   // TRUE = it wasn't in
        const uint64_t ck = chunkOf(key);
        Last& l = last_[ck & 15];
        if (l.key != ck || !l.bits) l = {ck, &chunks_[ck]};
        uint64_t& w = l.bits->w[bitOf(key) >> 6];
        const uint64_t m = uint64_t(1) << (bitOf(key) & 63);
        if (w & m) return false;
        w |= m;
        return true;
    }
    bool has(uint64_t key) const {
        const uint64_t ck = chunkOf(key);
        Last& l = last_[ck & 15];
        if (l.key != ck) {
            auto it = chunks_.find(ck);
            l = {ck, it == chunks_.end() ? nullptr : const_cast<Bits*>(&it->second)};
        }
        return l.bits && (l.bits->w[bitOf(key) >> 6] >> (bitOf(key) & 63) & 1);
    }
    void add(const CellSet& o) {
        for (const auto& kv : o.chunks_) {
            Bits& b = chunks_[kv.first];
            for (int i = 0; i < 64; ++i) b.w[i] |= kv.second.w[i];
        }
        forget();   // has() may have cached one of these as absent
    }
    void clear() { std::unordered_map<uint64_t, Bits>().swap(chunks_); forget(); }
    size_t bytes() const { return chunks_.size() * (sizeof(Bits) + 40); }
private:
    struct Bits { uint64_t w[64] = {}; };
    struct Last { uint64_t key; Bits* bits; };
    static uint64_t chunkOf(uint64_t key) { return (key >> 16) << 4 | (key >> 4 & 15); }   // column, then the chunk's height
    static unsigned bitOf(uint64_t key) { return (unsigned)((key >> 8 & 255) << 4 | (key & 15)); }
    void forget() { for (Last& l : last_) l = {~uint64_t(0), nullptr}; }
    std::unordered_map<uint64_t, Bits> chunks_;
    mutable Last last_[16];   // the last chunk used at each height
};
CellSet g_burstTouched;   // the cells named by the current REGION reply

bool cellInRange(int x, int y, int z) { return x >= 0 && z >= 0 && x < kMaxCoord && z < kMaxCoord && y >= 0 && y < kColH; }

// The overlay's (type, colour) for a cell, else flat.
void cellState(int x, int y, int z, int* t, int* c) {
    *t = flatType(y); *c = 0;
    auto it = g_overlay.find(colKey(x >> 4, z >> 4));
    if (it == g_overlay.end()) return;
    const int idx = (x & 15) * 4096 + (z & 15) * 256 + y;
    const ColumnDelta& d = it->second;
    auto e = std::lower_bound(d.begin(), d.end(), (uint32_t)idx << 16);
    if (e != d.end() && entIdx(*e) == idx) { *t = entType(*e); *c = entColor(*e); }
}

void setCell(int x, int y, int z, int t, int c) {
    const uint32_t k = colKey(x >> 4, z >> 4);
    const int idx = (x & 15) * 4096 + (z & 15) * 256 + y;
    ColumnDelta& d = g_overlay[k];
    auto e = std::lower_bound(d.begin(), d.end(), (uint32_t)idx << 16);
    const bool have = e != d.end() && entIdx(*e) == idx;
    const bool flat = t == flatType(y) && c == 0;
    if (flat) { if (have) d.erase(e); }
    else if (have) *e = pack(idx, t, c);
    else d.insert(e, pack(idx, t, c));
    if (d.empty()) g_overlay.erase(k);
}

bool columnResident(int cx, int cz) {
    Terrain* ter = World::getWorld->terrain;
    if (!ter || !ter->chunkTable || !ter->loaded) return false;
    TerrainChunk* c = ter->chunkTable[threeToOne(cx, 0, cz)];
    return c && c->pbounds[0] == cx * CHUNK_SIZE && c->pbounds[2] == cz * CHUNK_SIZE;
}

// §3.1's cap: past it, the non-resident columns farthest from the player go whole (the next REGION
// that covers them refills them).
void enforceCap() {
    if (overlayBytes() <= overlayCapBytes) return;
    const Vector p = World::getWorld->terrain && World::getWorld->terrain->loaded ? World::getWorld->player->pos : g_header.pos;
    const int pcx = (int)p.x / CHUNK_SIZE, pcz = (int)p.z / CHUNK_SIZE;
    std::vector<std::pair<long long, uint32_t> > far;
    for (const auto& kv : g_overlay) {
        const int cx = (int)(kv.first >> 15), cz = (int)(kv.first & 0x7fff);
        if (columnResident(cx, cz)) continue;
        const long long dx = cx - pcx, dz = cz - pcz;
        far.push_back(std::make_pair(dx * dx + dz * dz, kv.first));
    }
    std::sort(far.begin(), far.end());
    const size_t target = overlayCapBytes - overlayCapBytes / 10;
    size_t bytes = overlayBytes();   // Q.1 F22: running count, not a full rescan per erase
    for (size_t i = far.size(); i-- > 0 && bytes > target;) {
        auto it = g_overlay.find(far[i].second);
        if (it == g_overlay.end()) continue;
        bytes -= it->second.capacity() * sizeof(uint32_t) + 64;
        g_overlay.erase(it);
    }
}

// MPR.1: the signs of a block that went air here (cell -> signs). A snapshot can take a block away and bring it
// back, a fire can burn one the server still has, and the server sends its signs once, at the join. So they wait
// here and return with the block when the server puts it back; a new block built there by a player drops them.
std::unordered_map<uint64_t, std::vector<TrailerSign> > g_parked;
size_t g_parkedSigns = 0;

void dropParked(int x, int y, int z, int face = -1) {   // -1 = every face
    if (g_parked.empty()) return;
    auto it = g_parked.find(cellKey(x, y, z));
    if (it == g_parked.end()) return;
    std::vector<TrailerSign>& v = it->second;
    g_parkedSigns -= v.size();
    v.erase(std::remove_if(v.begin(), v.end(), [face](const TrailerSign& s) { return face < 0 || s.a == face; }), v.end());
    g_parkedSigns += v.size();
    if (v.empty()) g_parked.erase(it);
}

void unparkSigns(int x, int y, int z) {
    if (g_parked.empty()) return;
    auto it = g_parked.find(cellKey(x, y, z));
    if (it == g_parked.end()) return;
    WorldTrailer* tr = World::getWorld->fm->trailer();
    for (const TrailerSign& s : it->second) {
        char text[96];
        std::memcpy(text, s.text, 95);
        text[95] = 0;
        if (tr->findSign(s.pos(), s.a) < 0) tr->addSign(s.pos(), s.a, s.b, s.c, text, true);
    }
    g_parkedSigns -= it->second.size();
    g_parked.erase(it);
}

// An ACTION builds on (x, y, z): the server putting a block back, or a player's new one.
void signsOnBuild(bool server, int x, int y, int z, int type) {
    if (server && type != TYPE_NONE) unparkSigns(x, y, z);
    else dropParked(x, y, z);
}

void resetLive();   // MP.3b's queue, pacer and reconcile (below)

void resetHeader() {
    std::memset(&g_header, 0, sizeof(g_header));
    g_header.level_seed = 0;
    g_header.pos = g_header.home = MakeVector(65536.5f, 34.0f, 65536.5f);
    g_header.version = FILE_VERSION_256Z;
}

}  // namespace

int flatType(int y) {
    if (y == 0) return TYPE_BEDROCK;
    if (y < 0) return TYPE_NONE;
    if (y < T_HEIGHT_DEFAULT / 4) return TYPE_STONE;
    if (y < T_HEIGHT_DEFAULT / 2) return TYPE_DIRT;
    if (y == T_HEIGHT_DEFAULT / 2) return TYPE_GRASS;
    return TYPE_NONE;
}

bool active() {
    World* w = World::getWorld;
    return w && w->fm && w->fm->sessionWorld;   // fm is NULL until World::World() creates it (Hud::Hud() asks first)
}

bool gateCreatures(bool wanted) {
    g_creaturesWanted = wanted;
    g_creaturesKnown = true;
    return wanted && !active();
}

void beginSession(const char* host, int port, const char* displayName) {
    World* w = World::getWorld;
    ChatFeed::reset();   // MP.7: a new session starts with an empty chat
    ServerMenu::reset();
    g_overlay.clear();
    g_burstTouched.clear();
    g_inBurst = false;
    g_dropped = 0;
    resetLive();
    resetHeader();
    if (displayName) std::snprintf(g_header.name, sizeof(g_header.name), "%s", displayName);
    g_name = strf("mp:%s:%d", host ? host : "", port);
    w->fm->sessionWorld = true;
    w->fm->trailer()->clear();
    w->fm->trailer()->setMaxBytes(kSignBytes);
    SkyCycle::reset();   // DN.2 (plan D9): a session-local clock from 0.30, kept across its warps, never saved
    Weather::reset();    // AT.1b (A13): session-local weather, kept across its warps, never saved
    // E11: no creatures (Model.cpp paints blocks nobody else would see).
    if (!g_creaturesKnown) { g_creaturesWanted = CREATURES_ON; g_creaturesKnown = true; }
    CREATURES_ON = false;
}

void setSpawn(float x, float y, float z) {
    g_header.pos = g_header.home = MakeVector(x, y, z);
}

bool openSession() {
    World* w = World::getWorld;
    if (!active() || !w->menu || w->menu->loading != 0) return false;
    w->menu->session_world_name = g_name;
    w->menu->loading = 1;
    w->menu->sbar->setStatus("Joining ", 9999);
    return true;
}

void endSession() {
    World* w = World::getWorld;
    if (!w || !w->fm || !w->fm->sessionWorld) return;
    w->fm->sessionWorld = false;
    std::unordered_map<uint32_t, ColumnDelta>().swap(g_overlay);
    g_burstTouched.clear();
    g_inBurst = false;
    resetLive();
    peersClear();   // MP.5
    dropLink();   // MP.3b: the host closes its socket
    w->fm->trailer()->clear();
    w->fm->trailer()->setMaxBytes(WorldTrailer::MAX_BYTES);
    resetHeader();
    if (w->menu) w->menu->session_world_name.clear();
    g_name.clear();
    CREATURES_ON = g_creaturesWanted;
}

const std::string& worldName() { return g_name; }
void* header() { return &g_header; }

// ---- merging -----------------------------------------------------------------------------------

namespace {
bool recValid(const MpRec& r) {
    bool ok = cellInRange(r.x, r.y, r.z);
    // FX-1: never the custom block (80): the mesher counts none of its faces.
    if (ok && r.flag == 0) ok = r.type >= 1 && r.type <= STOCK_BLOCK_MAX && (r.type != TYPE_CUSTOM || testAllow80);
    else if (ok && r.flag == 3) ok = r.type >= 0 && r.type <= 54;
    else if (ok) ok = r.flag == 1;
    return ok;
}

// The overlay half of a SNAPZ frame, inside the current burst (g_burstTouched); ending the burst is
// the caller's.
void mergeRecs(const MpRec* recs, size_t n) {
    g_inBurst = true;
    // Bucket the frame by column, keep arrival order inside a cell, then one sorted merge a column.
    struct Op { uint16_t idx; uint8_t flag; int16_t val; uint32_t seq; };
    std::unordered_map<uint32_t, std::vector<Op> > buckets;
    for (size_t i = 0; i < n; ++i) {
        const MpRec& r = recs[i];
        if (!recValid(r)) { g_dropped++; continue; }
        Op op = {(uint16_t)((r.x & 15) * 4096 + (r.z & 15) * 256 + r.y), (uint8_t)r.flag, (int16_t)r.type, (uint32_t)i};
        buckets[colKey(r.x >> 4, r.z >> 4)].push_back(op);
    }
    for (auto& kv : buckets) {
        std::vector<Op>& ops = kv.second;
        std::sort(ops.begin(), ops.end(), [](const Op& a, const Op& b) { return a.idx != b.idx ? a.idx < b.idx : a.seq < b.seq; });
        ColumnDelta& d = g_overlay[kv.first];
        ColumnDelta out;
        out.reserve(d.size() + ops.size());
        size_t i = 0;
        for (size_t j = 0; j < ops.size();) {
            const int idx = ops[j].idx, y = idx & 255;
            while (i < d.size() && entIdx(d[i]) < idx) out.push_back(d[i++]);
            const bool have = i < d.size() && entIdx(d[i]) == idx;
            int t = flatType(y), c = 0;
            // The first record of a cell in this reply replaces it; later ones (its flag 0/3 partner,
            // possibly in a later frame) refine it.
            const bool first = g_burstTouched.insert(((uint64_t)kv.first << 16) | (uint64_t)idx);
            if (have && !first) { t = entType(d[i]); c = entColor(d[i]); }
            if (have) i++;
            for (; j < ops.size() && ops[j].idx == idx; ++j) {
                if (ops[j].flag == 0) t = ops[j].val;
                else if (ops[j].flag == 1) { t = TYPE_NONE; c = 0; }
                else c = ops[j].val;
            }
            if (t != flatType(y) || c != 0) out.push_back(pack(idx, t, c));
            if (t != TYPE_NONE && !g_parked.empty()) {
                const uint64_t key = ((uint64_t)kv.first << 16) | (uint64_t)idx;
                unparkSigns(keyX(key), y, keyZ(key));
            }
        }
        while (i < d.size()) out.push_back(d[i++]);
        if (out.empty()) g_overlay.erase(kv.first);
        else d.swap(out);
    }
}

// Engine plan §8.2's rules at the state level, on (t, c) = the cell's current state. Returns 1 =
// write (t, c), 0 = nothing to do, -1 = a bad value (dropped).
int actionRule(bool server, int mode, int extra, int* t, int* c) {
    switch (mode) {
        case 0:
            if (extra < 0 || extra > STOCK_BLOCK_MAX || (extra == TYPE_CUSTOM && !testAllow80)) return -1;   // FX-1
            // A peer's bare build does not overwrite (protocol "legacy snapshot"); a restore does.
            if (!server && *t != TYPE_NONE && !(*t > 0 && (blockinfo[*t] & IS_LIQUID))) return 0;
            *t = extra; *c = 0;
            return 1;
        case 1:
            if (!server && *t == TYPE_NONE) return 0;
            *t = TYPE_NONE; *c = 0;
            return 1;
        case 3:
            if (extra < 0 || extra > 54) return -1;
            if (!server && *t == TYPE_NONE) return 0;
            *c = extra;
            return 1;
        default:   // 2 burn: the server applies it, the next REGION brings the result (§8.2; MP.4 runs it locally)
            return 0;
    }
}
}  // namespace

void mergeSnapz(const MpRec* recs, size_t n) {
    mergeRecs(recs, n);
    if (n < 3000) { g_inBurst = false; g_burstTouched.clear(); }
    enforceCap();
}

void applyAction(const char* who, int x, int y, int z, int mode, int extra) {
    if (!cellInRange(x, y, z)) { g_dropped++; return; }
    const bool server = who && !std::strcmp(who, "server");
    if (mode == 0) signsOnBuild(server, x, y, z, extra);
    int t, c;
    cellState(x, y, z, &t, &c);
    const int r = actionRule(server, mode, extra, &t, &c);
    if (r < 0) g_dropped++;
    if (r > 0) setCell(x, y, z, t, c);
    // Edits far away open columns too, and no snapshot need ever come to enforce the cap. Now and then: it counts them all.
    if (r > 0 && ++g_editsSinceCap >= 4096) { g_editsSinceCap = 0; enforceCap(); }
}

void applySign(int x, int y, int z, int a, int b, int c, const char* text) {
    if (!cellInRange(x, y, z)) { g_dropped++; return; }
    WorldTrailer* tr = World::getWorld->fm->trailer();
    // SGN1 holds 95 printable ASCII; the server keeps 256 bytes of anything but control characters
    // (§10), so a UTF-8 sequence becomes one '?' (the raster is ASCII-only) and the rest is cut at 95.
    // a/b/c go in as sent (servers carry b = 0 from old sidecars), as a loaded file's would.
    char t[96];
    size_t n = 0;
    for (const unsigned char* s = (const unsigned char*)(text ? text : ""); *s && n < sizeof(t) - 1; ++s) {
        if (*s >= 0x20 && *s <= 0x7e) t[n++] = (char)*s;
        else if (*s >= 0xc0) t[n++] = '?';   // a UTF-8 lead byte; its continuation bytes (0x80-0xbf) are skipped
    }
    t[n] = 0;
    const TrailerPos p = TrailerPos::fromEngine(x, y, z);
    dropParked(x, y, z, a);   // what the server says now replaces what waited
    const int i = tr->findSign(p, a);
    if (i >= 0) tr->removeSign((size_t)i);
    if (n == 0) return;   // empty text removes the sign on that face (a newer server relays removals so)
    if (tr->addSign(p, a, b, c, t, true) != WorldTrailer::TR_OK) g_dropped++;
}

void parkSigns(int x, int y, int z) {
    if (!active() || testNoPark || !cellInRange(x, y, z)) return;
    WorldTrailer* tr = World::getWorld->fm->trailer();
    for (int i : tr->signsOn(TrailerPos::fromEngine(x, y, z))) {
        const TrailerSign& s = tr->sign((size_t)i);
        dropParked(x, y, z, s.a);
        g_parked[cellKey(x, y, z)].push_back(s);
        g_parkedSigns++;
    }
}

// ---- landing and commit --------------------------------------------------------------------------

void applyDelta(TerrainChunk** column, int cx, int cz) {
    if (testNoLandHook) return;
    auto it = g_overlay.find(colKey(cx, cz));
    if (it == g_overlay.end()) return;
    for (uint32_t e : it->second) {
        const int idx = entIdx(e), lx = idx >> 12, lz = (idx >> 8) & 15, y = idx & 255;
        if (y >= T_HEIGHT) continue;
        TerrainChunk* ch = column[y / CHUNK_SIZE];
        const int i = lx * (CHUNK_SIZE * CHUNK_SIZE) + lz * CHUNK_SIZE + (y % CHUNK_SIZE);
        ch->putBlock(i, (block8)entType(e));   // OPT.F4: a mined cell in an air band stays lazy
        ch->putColor(i, (color8)entColor(e));
    }
}

namespace {
// One resident column (cx, cz) to RAM if any of its chunks is modified (§3.2). TRUE = committed.
bool commitColumn(int cx, int cz) {
    Terrain* ter = World::getWorld->terrain;
    TerrainChunk* col[CHUNKS_PER_COLUMN_MAX];
    bool dirty = false;
    for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy) {
        col[cy] = ter->chunkTable[threeToOne(cx, cy, cz)];
        dirty = dirty || col[cy]->modified;
    }
    if (!dirty) return false;
    // x, z, y order is idx order, so the diff comes out sorted.
    ColumnDelta d;
    for (int lx = 0; lx < CHUNK_SIZE; ++lx)
        for (int lz = 0; lz < CHUNK_SIZE; ++lz)
            for (int y = 0; y < kColH; ++y) {
                const TerrainChunk* ch = col[y / CHUNK_SIZE];
                const int i = lx * (CHUNK_SIZE * CHUNK_SIZE) + lz * CHUNK_SIZE + (y % CHUNK_SIZE);
                const int t = ch->pblocks[i], c = ch->pcolors[i];
                if (t != flatType(y) || c != 0) d.push_back(pack(lx * 4096 + lz * 256 + y, t, c));
            }
    if (d.empty()) g_overlay.erase(colKey(cx, cz));
    else g_overlay[colKey(cx, cz)].swap(d);
    for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy) col[cy]->modified = false;
    return true;
}
}  // namespace

int commitModified() {
    Terrain* ter = World::getWorld->terrain;
    if (!ter || !ter->chunkTable || T_HEIGHT != kColH) return 0;
    int n = 0;
    for (int sx = 0; sx < CHUNKS_PER_SIDE; ++sx) {
        for (int sz = 0; sz < CHUNKS_PER_SIDE; ++sz) {
            TerrainChunk* base = ter->chunkTable[threeToOne(sx, 0, sz)];
            if (!base || base->pbounds[1] != 0) continue;
            if (commitColumn(base->pbounds[0] / CHUNK_SIZE, base->pbounds[2] / CHUNK_SIZE)) n++;
        }
    }
    return n;
}

// ---- introspection ---------------------------------------------------------------------------------

size_t overlayCells() {
    size_t n = 0;
    for (const auto& kv : g_overlay) n += kv.second.size();
    return n;
}
size_t overlayColumns() { return g_overlay.size(); }
size_t overlayBytes() {
    size_t n = 0;
    for (const auto& kv : g_overlay) n += kv.second.capacity() * sizeof(uint32_t) + 64;
    return n;
}
int droppedRecords() { return g_dropped; }

bool overlayCell(int x, int y, int z, int* type, int* color) {
    if (!cellInRange(x, y, z)) return false;
    int t, c;
    cellState(x, y, z, &t, &c);
    if (type) *type = t;
    if (color) *color = c;
    return t != flatType(y) || c != 0;
}

WindowState windowState() {
    WindowState s = {1469598103934665603ULL, 0, 0, 0, CHUNKS_PER_SIDE, 0, 0};
    World* w = World::getWorld;
    Terrain* ter = w->terrain;
    s.ox = windowOriginChunk(w->player->pos.x);
    s.oz = windowOriginChunk(w->player->pos.z);
    auto feed = [&s](const void* p, size_t n) {
        const unsigned char* b = (const unsigned char*)p;
        for (size_t i = 0; i < n; ++i) { s.hash ^= b[i]; s.hash *= 1099511628211ULL; }
    };
    for (int cx = s.ox; cx < s.ox + s.side; ++cx) {
        for (int cz = s.oz; cz < s.oz + s.side; ++cz) {
            if (!columnResident(cx, cz)) { s.missing++; continue; }
            TerrainChunk* col[CHUNKS_PER_COLUMN_MAX];
            for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy) col[cy] = ter->chunkTable[threeToOne(cx, cy, cz)];
            for (int lx = 0; lx < CHUNK_SIZE; ++lx)
                for (int lz = 0; lz < CHUNK_SIZE; ++lz)
                    for (int y = 0; y < T_HEIGHT; ++y) {
                        const TerrainChunk* ch = col[y / CHUNK_SIZE];
                        const int i = lx * (CHUNK_SIZE * CHUNK_SIZE) + lz * CHUNK_SIZE + (y % CHUNK_SIZE);
                        const int t = ch->pblocks[i], c = ch->pcolors[i];
                        const int32_t x = cx * CHUNK_SIZE + lx, z = cz * CHUNK_SIZE + lz;
                        if (GBLOCK(x, z, y) != ch->pblocks[i]) s.gblockMismatch++;
                        if (t == flatType(y) && c == 0) continue;
                        const int32_t yy = y;
                        const uint8_t tc[2] = {(uint8_t)t, (uint8_t)c};
                        feed(&x, 4); feed(&yy, 4); feed(&z, 4); feed(tc, 2);
                        s.cells++;
                    }
        }
    }
    return s;
}

// ==== MP.3b: the live world ========================================================================

bool testNoReconcile = false;
bool testQuietEnds = false;
bool testStaleEdit = false;
bool testAnyAnswer = false;
bool reconcileOn = true;
bool testEcho = false;

namespace {

int64_t steadyMs() {
    return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}
double realMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const int kLattice = 128;          // §6.1: REGION points sit on a 128-block lattice
const int kSwitch = 64 + 8;        // ... switched with 8 blocks of hysteresis
const int kReconcileHalf = 208;    // §6.3: the server's R = 224 less one chunk
const int kFullFrame = 3000;
const int64_t kGapMs = 750, kUnansweredMs = 3000;
const int kMaxAsks = 3;
// MPR.1, telling our answer from other bursts (see answerOf):
const int kReach = 224, kMaxReach = 4096;      // a reply covers its point +- the server's R, whole chunks
const int kHeldRange = 128, kHeldZone = 64;
const int64_t kPushDelayMaxMs = 10000;         // the longest --region-push-delay-ms
const int64_t kAskMemoryMs = 60000;            // an ask not answered by then never will be
const int kMaxLooks = 3;                       // second looks a point may cost
const double kPlayMs = 2.0, kJoinMs = 8.0;
const int kPlayChunks = 24;

struct Ev {
    enum Kind { Snapz, Action, Sign, EndBurst } kind = Snapz;
    int64_t t = 0;                       // enqueue time (clockMs): the "Syncing..." age
    int x = 0, y = 0, z = 0, mode = 0, extra = 0, a = 0, b = 0, c = 0;
    bool answers = false, sure = false;  // EndBurst: may be / is certainly the whole answer to a REGION sent at sentAt,
    int64_t sentAt = 0;                  // about the blocks x0..x1, z0..z1. Snapz: the oldest REGION it may answer
    int x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    std::string who, text;
    std::vector<MpRec> recs;
    bool started = false;                // Snapz: the non-resident half is merged, `res` is what's left
    size_t cur = 0;
    std::vector<uint32_t> res;
    size_t bytes = 0;                    // Q.6: its share of g_qBytes
};
std::deque<Ev> g_q;
size_t g_qBytes = 0;   // Q.6 (F21): what g_q holds, reported to the session's cap (heldBytes)
const size_t kSetEntryBytes = 40;   // ~ one hash map node on a 64-bit libc++/libstdc++
const size_t kLocalEditsPrune = 65536;   // Q.6: past this many, g_localEdits drops entries older than kLocalEditMaxAgeMs
const int64_t kLocalEditMaxAgeMs = 60000;
size_t g_localEditsPruneAt = kLocalEditsPrune;

void pushEv(Ev&& e) {
    e.bytes = sizeof(Ev) + e.recs.size() * (sizeof(MpRec) + sizeof(uint32_t)) + e.who.size() + e.text.size();   // + `res`
    g_qBytes += e.bytes;
    g_q.push_back(std::move(e));
}
CellSet g_burstRelayed;   // cells an ACTION changed inside the open burst (§6.3)
std::unordered_map<uint64_t, int64_t> g_localEdits;   // noteLocalEdit: cell -> when
Link* g_link = nullptr;
bool g_inPump = false, g_dropPending = false;
Stats g_stats;

struct Ask { int x, z; int64_t at; };

// The SNAPZ frames since the last short one.
struct Burst {
    bool open = false, stalled = false;    // stalled: nothing for kUnansweredMs after a full frame; its tail may still come
    int64_t last = 0;                      // when its last frame came
    size_t recs = 0;
    int x0 = 0, z0 = 0, x1 = 0, z1 = 0;    // the blocks it names
    uint64_t cols = 0;                     // a digest of the columns it names
    int ccx = -1, ccz = -1;
    bool nearHeld = false;                 // names a block near the last sure answer's point
    MpRec tail = {0, 0, 0, 0, 0};
};

struct Pacer {
    bool on = false, legacy = false;
    bool havePoint = false; int px = 0, pz = 0;   // the current lattice point
    bool want = false; int asks = 0; bool gaveUp = false;
    bool inFlight = false; int64_t sentAt = 0;    // waiting for open.back()'s answer
    std::vector<Ask> open;                        // every ask whose answer may still come, oldest first
    int64_t gapUntil = 0, startedAt = 0;
    Burst burst;
    int reach = kReach;
    bool answered = false;                        // a burst has ended: from now on one may be a strip
    bool held = false; int hx = 0, hz = 0;        // the last sure answer's point, while the player stays near it
    bool havePos = false; Vector lastPos; bool jumped = false; int64_t jumpAt = 0;
    bool look = false, lookWant = false; uint64_t lookCols = 0; int64_t lookAt = 0; int looks = 0;   // an unsure answer
    bool firstReplyApplied = false, legacyBurstApplied = false;
} g_pacer;

// MPR.4: a SPAWN in mid-session put the player here, and the land may still be on its way. They stay put until the
// REGION for it is settled: let go at once they fell to the flat ground, and the land then buried them.
struct Landing { bool on = false; Vector pos; int64_t since = 0; } g_land;
const int64_t kLandMaxMs = 10000;

struct Recon {
    bool on = false;
    bool sure = false, differs = false;   // not sure: change nothing, only find out whether it differs
    int64_t sentAt = 0;
    CellSet named;
    std::vector<uint32_t> cols; size_t ci = 0;
    bool colReady = false;
    std::vector<uint64_t> todo; size_t ti = 0;
} g_recon;

struct Budget {
    double t0, ms; int cap;
    std::unordered_set<uint64_t> chunks;
    bool worked = false, wrote = true;
    int unread = 0;
    Budget(double m, int c) : t0(realMs()), ms(m), cap(c) {}
    bool over() const { return (cap && (int)chunks.size() >= cap) || realMs() - t0 >= ms; }
    // Between cells: one that changes nothing takes less time than reading the clock, so that waits for a write or 64 cells.
    bool overCell() {
        if (!wrote && ++unread < 64) return false;
        wrote = false;
        unread = 0;
        return over();
    }
    // The chunks updateChunks queues for a rebuild: the cell's, and its 6 neighbours'.
    void dirty(int x, int y, int z) {
        worked = wrote = true;
        const int d[7][3] = {{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const auto& o : d) {
            const int yy = y + o[1];
            if (yy < 0 || yy >= T_HEIGHT) continue;
            chunks.insert(((uint64_t)(unsigned)((x + o[0]) >> 4) << 32) | ((uint64_t)(unsigned)((z + o[2]) >> 4) << 8) |
                          (uint64_t)(yy >> 4));
        }
    }
    void finish() {
        if (!worked) return;
        g_stats.applyFrames++;
        g_stats.worstFrameChunks = std::max(g_stats.worstFrameChunks, (int)chunks.size());
        g_stats.worstFrameMs = std::max(g_stats.worstFrameMs, realMs() - t0);
    }
};

int latticeOf(float p) { return kLattice * (int)std::floor(p / (float)kLattice + 0.5f); }

void resetLive() {
    g_q.clear();
    g_qBytes = 0;
    g_burstRelayed.clear();
    std::unordered_map<uint64_t, int64_t>().swap(g_localEdits);
    g_localEditsPruneAt = kLocalEditsPrune;
    std::unordered_map<uint64_t, std::vector<TrailerSign> >().swap(g_parked);
    g_parkedSigns = 0;
    g_pacer = Pacer();
    g_recon = Recon();
    g_land = Landing();
}

// Did the player change this cell after that REGION went out? Then a snapshot it brings may not know, and ours stands:
// if the server refused the edit it says so itself, and the next reply has the last word.
bool editedSince(uint64_t key, int64_t sentAt) {
    auto it = g_localEdits.find(key);
    return it != g_localEdits.end() && it->second >= sentAt;
}

// A resident cell to (t, c), through the engine's write sequence. The chunk goes `modified`, so the
// next commit folds it into the overlay.
void writeResident(int x, int y, int z, int t, int c, Budget& b) {
    Terrain* ter = World::getWorld->terrain;
    if (ter->getLand(x, z, y) == t && ter->getColor(x, z, y) == c) return;
    ter->setCellState(x, z, y, t, t == TYPE_NONE && c == 0 ? -1 : c);
    g_stats.residentWrites++;
    b.dirty(x, y, z);
}

void sendLine(const char* l) { if (g_link) g_link->sendLine(l); }

// MPR.1. Which REGION, if any, this burst answers. The wire doesn't say: a reply has no id and no end mark but a
// short frame (one of exactly 3000 * n records has none), and between our asks the server also pushes strips, the
// columns it thinks have slid into the retail client's 28 x 28-chunk window. Taking one of those, or half a reply,
// for the answer erases everything it doesn't name. What is certain:
//   * replies come in the order we asked, and one names no block outside its box: every ask whose box holds the
//     whole burst may be the one, so only what ALL their boxes cover is judged;
//   * no strip is sent before the first reply, and none is ever empty;
//   * a strip holds only columns the server thinks we don't have. The columns around the last answered point have
//     been in that window ever since, if the player stayed near: a burst naming one of them is no strip.
// Anything else is unsure. It only merges, and if the world here has more than it names we ask again: two equal
// answers in a row are no strips either (a strip is sent once).
void answerOf(Ev& e) {
    Pacer& p = g_pacer;
    const Burst& b = p.burst;
    const int64_t now = e.t;
    p.open.erase(std::remove_if(p.open.begin(), p.open.end(), [now](const Ask& a) { return now - a.at > kAskMemoryMs; }), p.open.end());
    if (p.open.empty()) return;
    const Ask last = p.open.back();
    if (!p.answered && b.recs)   // a server may run a larger R; the first reply shows it
        p.reach = std::min(kMaxReach, std::max({p.reach, last.x - b.x0, last.z - b.z0, b.x1 - 15 - last.x, b.z1 - 15 - last.z}));
    int first = -1;
    bool newest = false, onePoint = true;
    for (size_t i = 0; i < p.open.size(); ++i) {
        const Ask& a = p.open[i];
        if (b.recs && !testAnyAnswer && (b.x0 < a.x - p.reach || b.z0 < a.z - p.reach || b.x1 > a.x + p.reach + 15 || b.z1 > a.z + p.reach + 15)) continue;
        if (first < 0) {
            first = (int)i;
            e.sentAt = a.at;
            e.x0 = a.x - kReconcileHalf; e.x1 = a.x + kReconcileHalf;
            e.z0 = a.z - kReconcileHalf; e.z1 = a.z + kReconcileHalf;
        } else {
            onePoint = onePoint && a.x == p.open[first].x && a.z == p.open[first].z;
            e.x0 = std::max(e.x0, a.x - kReconcileHalf); e.x1 = std::min(e.x1, a.x + kReconcileHalf);
            e.z0 = std::max(e.z0, a.z - kReconcileHalf); e.z1 = std::min(e.z1, a.z + kReconcileHalf);
        }
        newest = i + 1 == p.open.size();
    }
    if (first < 0) return;
    e.answers = true;
    e.sure = b.recs == 0 || !p.answered || (p.held && b.nearHeld) || testAnyAnswer || testQuietEnds;
    if (!e.sure && newest) {
        if (p.look && p.lookCols == b.cols && p.lookAt < last.at) {
            e.sure = true;
            e.sentAt = std::min(e.sentAt, p.lookAt);
        } else {
            p.look = true;
            p.lookCols = b.cols;
            p.lookAt = last.at;
        }
    }
    if (newest && p.inFlight) {
        p.inFlight = false;
        p.asks = 0;
        p.gapUntil = now + kGapMs;
        g_stats.repliesComplete++;
    }
    if (!e.sure) return;
    if (newest) p.look = p.lookWant = false;
    // After a jump the server's idea of what we hold is in doubt until its push delay has passed.
    if (onePoint && (!p.jumped || now - p.jumpAt > kPushDelayMaxMs)) { p.held = true; p.hx = p.open[first].x; p.hz = p.open[first].z; }
    p.open.erase(p.open.begin(), p.open.begin() + first + 1);
}

// whole = it ended with a short frame.
void endBurst(int64_t now, bool whole) {
    Ev e;
    e.kind = Ev::EndBurst;
    e.t = now;
    if (whole) answerOf(e);
    g_pacer.answered = true;
    g_pacer.burst = Burst();
    pushEv(std::move(e));
}

void noteFrame(const MpRec* recs, size_t n) {
    Pacer& p = g_pacer;
    Burst& b = p.burst;
    for (size_t i = 0; i < n; ++i) {
        const MpRec& r = recs[i];
        if (!cellInRange(r.x, r.y, r.z)) continue;
        if (!b.recs++) { b.x0 = b.x1 = r.x; b.z0 = b.z1 = r.z; }
        b.x0 = std::min(b.x0, r.x); b.x1 = std::max(b.x1, r.x);
        b.z0 = std::min(b.z0, r.z); b.z1 = std::max(b.z1, r.z);
        b.tail = r;
        if (r.x >> 4 == b.ccx && r.z >> 4 == b.ccz) continue;
        b.ccx = r.x >> 4; b.ccz = r.z >> 4;
        b.cols = (b.cols ^ colKey(b.ccx, b.ccz)) * 1099511628211ULL + 1;
        b.nearHeld = b.nearHeld || (p.held && std::abs(b.ccx * 16 + 8 - p.hx) <= kHeldZone && std::abs(b.ccz * 16 + 8 - p.hz) <= kHeldZone);
    }
}

// The order the server lists a reply in: chunk by chunk (x, z, y), then x, z, y inside one.
bool listedAfter(const MpRec& a, const MpRec& b) {
    const int ka[6] = {a.x >> 4, a.z >> 4, a.y >> 4, a.x, a.z, a.y}, kb[6] = {b.x >> 4, b.z >> 4, b.y >> 4, b.x, b.z, b.y};
    return !std::lexicographical_compare(ka, ka + 6, kb, kb + 6);
}

void setPoint(float x, float z) {
    Pacer& p = g_pacer;
    p.havePoint = true;
    p.px = latticeOf(x);
    p.pz = latticeOf(z);
    p.want = true;   // re-asked every time it becomes current, never deduplicated
    p.asks = 0;
    p.look = p.lookWant = false;
    p.looks = 0;
}

// Where the player is decides whether the last sure answer still says what a strip can't hold.
void trackHeld(const Vector& pos, int64_t now) {
    Pacer& p = g_pacer;
    if (p.havePos && (std::fabs(pos.x - p.lastPos.x) > 48.0f || std::fabs(pos.z - p.lastPos.z) > 48.0f)) {
        p.jumped = true;
        p.jumpAt = now;
    }
    p.havePos = true;
    p.lastPos = pos;
    if (std::fabs(pos.x - (float)p.hx) > kHeldRange || std::fabs(pos.z - (float)p.hz) > kHeldRange) p.held = false;
}

// The mode first: until it is PLAY the load thread may be writing `loaded`.
bool inPlay() {
    const World* w = World::getWorld;
    return w->game_mode == GAME_MODE_PLAY && w->terrain && w->terrain->loaded;
}

void pacerTick() {
    Pacer& p = g_pacer;
    if (!p.on) return;
    const int64_t now = clockMs();
    if (testQuietEnds && p.burst.open && now - p.burst.last >= 300) endBurst(now, true);
    // A pause is not the end: the rest of a reply can't be lost, only late. The burst stays open for it.
    if (p.burst.open && now - p.burst.last >= kUnansweredMs) p.burst.stalled = true;
    const bool begun = p.burst.open && p.burst.last >= p.sentAt;   // frames since we asked
    if (p.inFlight && now - (begun ? p.burst.last : p.sentAt) >= kUnansweredMs) {
        p.inFlight = false;
        p.gapUntil = now + kGapMs;
        if (!begun) {
            // Silence is "unanswered", not "empty": the server may have refused it for backpressure.
            g_stats.unanswered++;
            if (++p.asks < kMaxAsks) p.want = true;
            else p.gaveUp = true;   // wait for the next point change
        }
    }
    if (p.legacy) return;
    const Vector pos = inPlay() ? World::getWorld->player->pos : g_header.pos;
    trackHeld(pos, now);
    if (!p.havePoint || std::fabs(pos.x - (float)p.px) > kSwitch || std::fabs(pos.z - (float)p.pz) > kSwitch) setPoint(pos.x, pos.z);
    if ((p.want || p.lookWant) && !p.inFlight && now >= p.gapUntil) {
        p.want = p.lookWant = false;
        if (p.px < 0 || p.pz < 0 || p.px > 0xFFFFFF || p.pz > 0xFFFFFF) return;   // never sent
        char l[48];
        std::snprintf(l, sizeof l, "REGION:%d:%d", p.px, p.pz);
        sendLine(l);
        p.inFlight = true;
        p.sentAt = now;
        p.open.push_back({p.px, p.pz, now});
        g_stats.regionsSent++;
        g_stats.lastRegionX = p.px;
        g_stats.lastRegionZ = p.pz;
    }
}

void holdLanding() {
    Player* pl = World::getWorld->player;
    if (!g_land.on || !inPlay() || pl->dead) return;
    pl->pos = pl->lpos = g_land.pos;
    pl->vel = MakeVector(0, 0, 0);
}

// After a drain: settled = its REGION was answered (or nothing came for 3 s) and everything that came is in the world.
void settleLanding() {
    if (!g_land.on) return;
    const Pacer& p = g_pacer;
    const bool settled = !p.on || p.legacy || (p.sentAt >= g_land.since && !p.inFlight && g_q.empty());
    if (!settled && clockMs() - g_land.since < kLandMaxMs) return;
    holdLanding();
    g_land.on = false;
    if (inPlay() && !NOCLIP_MODE) World::getWorld->player->unstick();   // somebody built there
}

// ---- applying one event ------------------------------------------------------------------------

// A SNAPZ frame: the columns not resident when it starts merge into the overlay at once (cheap); the
// resident ones go cell by cell under the budget. TRUE = done.
bool applySnapz(Ev& e, Budget& b) {
    if (!e.started) {
        e.started = true;
        std::vector<MpRec> rest;
        rest.reserve(e.recs.size());
        std::unordered_map<uint32_t, bool> res;
        for (size_t i = 0; i < e.recs.size(); ++i) {
            const MpRec& r = e.recs[i];
            bool resident = false;
            if (recValid(r)) {
                const uint32_t k = colKey(r.x >> 4, r.z >> 4);
                auto it = res.find(k);
                if (it == res.end()) it = res.insert(std::make_pair(k, columnResident(r.x >> 4, r.z >> 4))).first;
                resident = it->second;
                if (!resident && editedSince(cellKey(r.x, r.y, r.z), e.sentAt)) { g_burstTouched.insert(cellKey(r.x, r.y, r.z)); continue; }
            }
            if (resident) e.res.push_back((uint32_t)i);
            else rest.push_back(r);
        }
        mergeRecs(rest.data(), rest.size());
        g_inBurst = true;
        enforceCap();
    }
    while (e.cur < e.res.size()) {
        if (b.overCell()) return false;
        // One cell's run (its flag 0 and flag 3 records are adjacent in the server's order).
        const MpRec& r0 = e.recs[e.res[e.cur]];
        size_t j = e.cur;
        while (j < e.res.size()) {
            const MpRec& r = e.recs[e.res[j]];
            if (r.x != r0.x || r.y != r0.y || r.z != r0.z) break;
            j++;
        }
        if (!testStaleEdit && editedSince(cellKey(r0.x, r0.y, r0.z), e.sentAt)) {
            g_burstTouched.insert(cellKey(r0.x, r0.y, r0.z));   // named, so no reconcile either
        } else if (!columnResident(r0.x >> 4, r0.z >> 4)) {   // evicted (committed) since the frame started
            std::vector<MpRec> run;
            for (size_t k = e.cur; k < j; ++k) run.push_back(e.recs[e.res[k]]);
            mergeRecs(run.data(), run.size());
        } else {
            Terrain* ter = World::getWorld->terrain;
            int t = flatType(r0.y), c = 0;
            if (!g_burstTouched.insert(cellKey(r0.x, r0.y, r0.z))) {
                t = ter->getLand(r0.x, r0.z, r0.y);
                c = ter->getColor(r0.x, r0.z, r0.y);
            }
            for (size_t k = e.cur; k < j; ++k) {
                const MpRec& r = e.recs[e.res[k]];
                if (r.flag == 0) t = r.type;
                else if (r.flag == 1) { t = TYPE_NONE; c = 0; }
                else c = r.type;
            }
            if (t != TYPE_NONE) unparkSigns(r0.x, r0.y, r0.z);
            writeResident(r0.x, r0.y, r0.z, t, c, b);
        }
        e.cur = j;
    }
    return true;
}

void applyActionLive(const Ev& e, Budget& b) {
    if (!cellInRange(e.x, e.y, e.z)) { g_dropped++; return; }
    if (g_inBurst) g_burstRelayed.insert(cellKey(e.x, e.y, e.z));
    const bool server = e.who == "server";
    if (testEcho && !server) {   // --mp-mutate=echo: what the no-echo gate must catch
        char l[64];
        std::snprintf(l, sizeof l, e.mode == 0 || e.mode == 3 ? "ACTION:%d:%d:%d:%d:%d" : "ACTION:%d:%d:%d:%d", e.x, e.y, e.z,
                      e.mode, e.extra);
        sendLine(l);
    }
    // Not resident: the overlay's rules (a peer's burn is ignored; the server applied it and the
    // next REGION brings the result).
    if (!columnResident(e.x >> 4, e.z >> 4)) { applyAction(e.who.c_str(), e.x, e.y, e.z, e.mode, e.extra); return; }
    if (e.mode == 0) signsOnBuild(server, e.x, e.y, e.z, e.extra);
    Terrain* ter = World::getWorld->terrain;
    int t = ter->getLand(e.x, e.z, e.y), c = ter->getColor(e.x, e.z, e.y);
    if (server || e.mode == 0) {   // restores raw; a peer's build only into air or liquid, unpainted
        const int r = actionRule(server, e.mode, e.extra, &t, &c);
        if (r < 0) g_dropped++;
        if (r > 0) writeResident(e.x, e.y, e.z, t, c, b);
        return;
    }
    // §8.2 (MP.4): a peer's mine, burn or paint through the engine's own primitives -- break particles,
    // door and portal pairs, light, liquid sources, the fire simulation -- never the intent* wrappers,
    // so nothing here sends. What they leave is committed like any local result.
    switch (e.mode) {
        case 1:
            if (t == TYPE_NONE) return;
            ter->destroyBlock(e.x, e.z, e.y);
            break;
        case 2:
            if (t <= 0 || !(blockinfo[t] & IS_FLAMMABLE)) return;
            ter->burnBlock(e.x, e.z, e.y, false);
            break;
        case 3:
            if (e.extra < 0 || e.extra > 54) { g_dropped++; return; }
            if (t == TYPE_NONE) return;
            ter->paintBlock(e.x, e.z, e.y, e.extra);
            break;
        default: return;
    }
    g_stats.peerApplied++;
    g_stats.residentWrites++;
    b.dirty(e.x, e.y, e.z);
}

bool exempt(uint64_t key) { return editedSince(key, g_recon.sentAt); }

// §6.3: every cell of the box the reply didn't name goes back to flat. Column by column; a resident
// column is committed first, so local uncommitted results are part of what is reconciled. TRUE = done.
// For an unsure answer it changes nothing: it stops at the first such cell and asks again.
bool stepReconcile(Budget& b) {
    Recon& R = g_recon;
    while (R.ci < R.cols.size()) {
        if (b.over()) return false;
        const uint32_t k = R.cols[R.ci];
        const int cx = (int)(k >> 15), cz = (int)(k & 0x7fff);
        const bool resident = columnResident(cx, cz);
        if (!R.colReady) {
            if (resident) commitColumn(cx, cz);
            R.todo.clear();
            R.ti = 0;
            auto it = g_overlay.find(k);
            if (it != g_overlay.end()) {
                ColumnDelta& d = it->second;
                ColumnDelta keep;
                for (uint32_t ent : d) {
                    const uint64_t key = ((uint64_t)k << 16) | (uint64_t)entIdx(ent);
                    if (R.named.has(key) || exempt(key)) keep.push_back(ent);
                    else R.todo.push_back(key);
                }
                if (!R.sure && !R.todo.empty()) { R.differs = true; break; }
                if (!resident) {   // overlay only: drop them in one pass (a resident one goes cell by cell below)
                    g_stats.reconciledCells += (int)R.todo.size();
                    if (keep.empty()) g_overlay.erase(it);
                    else d.swap(keep);
                    R.ci++;
                    continue;
                }
            }
            R.colReady = true;
        }
        while (R.ti < R.todo.size()) {
            if (b.overCell()) return false;
            const uint64_t key = R.todo[R.ti++];
            if (exempt(key)) continue;   // the player may have edited it since the column was listed
            const int x = keyX(key), y = keyY(key), z = keyZ(key);
            if (columnResident(cx, cz)) writeResident(x, y, z, flatType(y), 0, b);
            setCell(x, y, z, flatType(y), 0);
            g_stats.reconciledCells++;
        }
        R.colReady = false;
        R.ci++;
    }
    if (R.sure) {
        for (auto it = g_localEdits.begin(); it != g_localEdits.end();) {   // now part of the server's answer
            if (it->second < R.sentAt) it = g_localEdits.erase(it);
            else ++it;
        }
    }
    R.on = false;
    R.named.clear();
    std::vector<uint64_t>().swap(R.todo);
    if (!R.differs) g_stats.reconciles++;
    else if (g_pacer.look && g_pacer.looks < kMaxLooks) { g_pacer.looks++; g_pacer.lookWant = true; }
    return true;
}

bool applyEndBurst(Ev& e, Budget& b) {
    if (!e.started) {
        e.started = true;
        g_inBurst = false;
        if (e.answers && reconcileOn && !testNoReconcile) {   // resident columns are 256z by construction
            Recon& R = g_recon;
            R = Recon();
            R.on = true;
            R.sure = e.sure; R.sentAt = e.sentAt;
            R.named = std::move(g_burstTouched);
            R.named.add(g_burstRelayed);
            const int c0x = e.x0 >> 4, c1x = e.x1 >> 4, c0z = e.z0 >> 4, c1z = e.z1 >> 4;
            for (int cx = std::max(c0x, 0); cx <= c1x && cx < kMaxCoord / 16; ++cx)
                for (int cz = std::max(c0z, 0); cz <= c1z && cz < kMaxCoord / 16; ++cz) R.cols.push_back(colKey(cx, cz));
        }
        g_burstTouched.clear();
        g_burstRelayed.clear();
    }
    if (g_recon.on && !stepReconcile(b)) return false;
    if (e.answers) g_pacer.firstReplyApplied = true;
    else g_pacer.legacyBurstApplied = true;
    return true;
}

void drain(Budget& b) {
    while (!g_q.empty()) {
        if (b.over()) break;
        Ev& e = g_q.front();
        bool done = true;
        switch (e.kind) {
            case Ev::Snapz: done = applySnapz(e, b); break;
            case Ev::Action: applyActionLive(e, b); break;
            case Ev::Sign: applySign(e.x, e.y, e.z, e.a, e.b, e.c, e.text.c_str()); break;
            case Ev::EndBurst: done = applyEndBurst(e, b); break;
        }
        if (!done) break;   // FIFO: a deferred event holds back everything behind it
        g_qBytes -= e.bytes;
        g_q.pop_front();
    }
    b.finish();
}

void releaseLink() {
    Link* l = g_link;
    g_link = nullptr;
    g_dropPending = false;
    if (l) l->release();
}

}  // namespace

int64_t (*clockMs)() = steadyMs;

void setLink(Link* l) {
    if (g_link && g_link != l) releaseLink();
    g_link = l;
}
Link* link() { return g_link; }
void dropLink() {
    if (g_inPump) g_dropPending = true;
    else releaseLink();
}

void enqueueSnapz(const MpRec* recs, size_t n) {
    const int64_t now = clockMs();
    Burst& b = g_pacer.burst;
    // After a stall, a frame that doesn't carry on where the last one stopped starts another reply: the stalled one
    // had 3000 * n records, or was cut off. Either way nobody can say it was whole.
    if (b.stalled && n && !listedAfter(recs[0], b.tail)) endBurst(now, false);
    b.open = true;
    b.stalled = false;
    b.last = now;
    noteFrame(recs, n);
    Ev e;
    e.kind = Ev::Snapz;
    e.t = now;
    e.sentAt = std::max(g_pacer.open.empty() ? now - kUnansweredMs : g_pacer.open.front().at, now - kAskMemoryMs);
    e.recs.assign(recs, recs + n);
    pushEv(std::move(e));
    if (n < (size_t)kFullFrame) endBurst(now, true);
}

void enqueueAction(const char* who, int x, int y, int z, int mode, int extra) {
    Ev e;
    e.kind = Ev::Action;
    e.t = clockMs();
    e.who = who ? who : "";
    e.x = x; e.y = y; e.z = z; e.mode = mode; e.extra = extra;
    pushEv(std::move(e));
}

void enqueueSign(int x, int y, int z, int a, int b, int c, const char* text) {
    Ev e;
    e.kind = Ev::Sign;
    e.t = clockMs();
    e.x = x; e.y = y; e.z = z; e.a = a; e.b = b; e.c = c;
    e.text = text ? text : "";
    pushEv(std::move(e));
}

size_t queuedEvents() { return g_q.size(); }

size_t heldBytes() {
    return g_qBytes + g_burstTouched.bytes() + g_burstRelayed.bytes() + g_recon.named.bytes() +
           g_recon.todo.capacity() * sizeof(uint64_t) + g_parkedSigns * (sizeof(TrailerSign) + kSetEntryBytes);
}

void tick() {
    if (g_link) {
        g_inPump = true;
        g_link->pump();
        g_inPump = false;
        if (g_dropPending) releaseLink();
    }
    if (!active()) return;
    pacerTick();
    World* w = World::getWorld;
    // §7 step 2 (Syncing): before the window loads, everything goes into the overlay. Not while the
    // load pthread reads it (doneLoading), and not once the world is up (update() takes over).
    if (w->doneLoading == 0 && !(w->terrain && w->terrain->loaded)) {
        Budget b(kJoinMs, 0);
        drain(b);
        settleLanding();
    }
}


void update(float etime) {
    World* w = World::getWorld;
    if (!active() || w->doneLoading != 0 || !w->terrain || !w->terrain->loaded || w->game_mode != GAME_MODE_PLAY) return;
    ChatFeed::update(etime);   // MP.7: the HUD feed's ages
    holdLanding();
    peersUpdate(etime);   // MP.5: before the drain; the world events never touch a peer
    Budget b(kPlayMs, kPlayChunks);
    drain(b);
    settleLanding();
    if (!g_q.empty() && clockMs() - g_q.front().t > 2000 && w->hud && w->hud->sb)
        w->hud->sb->setStatus("Syncing...", 0.5f);
}

void startRegions(bool caps) {
    g_pacer = Pacer();
    g_pacer.on = true;
    g_pacer.legacy = !caps;
    g_pacer.startedAt = clockMs();
    pacerTick();
}

bool joinReady() {
    const Pacer& p = g_pacer;
    if (!active() || !p.on || g_land.on) return false;   // g_land: a late SPAWN moved us; wait for the land there
    // A stalled first reply doesn't hold the join: the rest lands in play.
    if (p.legacy) return p.legacyBurstApplied || (g_q.empty() && (!p.burst.open || p.burst.stalled) && clockMs() - p.startedAt > kUnansweredMs);
    return p.firstReplyApplied || ((p.gaveUp || p.burst.stalled) && g_q.empty());
}

void serverSpawn(float x, float y, float z) {
    World* w = World::getWorld;
    // QA.2: finite is parseNum's job; this is the range (the console's own =N ceiling), or a hostile SPAWN overflows the window origin.
    if (!(std::fabs(x) <= 1e7f && std::fabs(y) <= 1e7f && std::fabs(z) <= 1e7f)) return;
    setSpawn(x, y, z);
    // warpToPoint takes a block and grounds the player; a SPAWN is where they stand.
    if (inPlay() && !w->terrain->warpToPoint(std::floor(x), std::floor(z), y)) return;
    setPoint(x, z);
    g_pacer.gaveUp = false;
    g_land.on = true;
    g_land.pos = MakeVector(x, y, z);
    g_land.since = clockMs();
    holdLanding();
}

void reaskRegion() {
    g_pacer.want = true;
    g_pacer.asks = 0;
    g_pacer.gaveUp = false;
}

void noteLocalEdit(int x, int y, int z) {
    if (!cellInRange(x, y, z)) return;
    const int64_t now = clockMs();
    // Q.6 (F21): pruned only when a reconcile completes, so a session that never finishes one would
    // grow it forever. An edit older than a minute predates any REGION still answerable.
    // The next sweep waits for twice what survived, so a big fill stays linear.
    if (g_localEdits.size() >= g_localEditsPruneAt) {
        for (auto it = g_localEdits.begin(); it != g_localEdits.end();) {
            if (now - it->second > kLocalEditMaxAgeMs) it = g_localEdits.erase(it);
            else ++it;
        }
        g_localEditsPruneAt = std::max(kLocalEditsPrune, g_localEdits.size() * 2);
    }
    g_localEdits[cellKey(x, y, z)] = now;
}

// ==== MP.4: edits out (engine plan §8.1, E9, E10; signs §10) ======================================

namespace {

// The cells one intent may change, as they were before the engine call: the target and y +- 1.
struct Watch { int x, y, z, t, c; };
struct Intent {
    Watch w[3];
    int n = 0;
    Intent(int x, int z, int y) {
        Terrain* ter = World::getWorld->terrain;
        for (int yy = y - 1; yy <= y + 1; ++yy) {
            if (yy < 0 || yy >= T_HEIGHT) continue;
            const int t = ter->getLand(x, z, yy);
            if (t < 0) continue;   // not resident
            w[n++] = {x, yy, z, t, ter->getColor(x, z, yy)};
        }
    }
    // One line per cell that changed: went air -> mine; another type -> build (+ its paint);
    // the same type, another colour -> paint. Paint left on air (destroyBlock keeps it for TNT
    // colour) is not an edit.
    void send() {
        Terrain* ter = World::getWorld->terrain;
        for (int i = 0; i < n; ++i) {
            const Watch& o = w[i];
            const int t = ter->getLand(o.x, o.z, o.y), c = ter->getColor(o.x, o.z, o.y);
            if (t < 0 || (t == o.t && c == o.c) || (t == TYPE_NONE && o.t == TYPE_NONE)) continue;
            if (o.t == TYPE_NONE) dropParked(o.x, o.y, o.z);   // a new block: not the one a sign hung on
            // K.1-3 (D7): a type byte >= 128 is world-local and never goes on the wire (the server's
            // build ids are 0..127; 254/255 are its cell sentinels). Nothing in a session can make one
            // (no palette, intentBuild refuses), so this only guards a future bug.
            if (t > STOCK_BLOCK_MAX) { std::fprintf(stderr, "mp: not sending local block id %d\n", t); continue; }
            // MB.2: nor a small-block host (80): its cells are local data no server can store, and the wire refuses
            // 80 inbound (recValid). Nothing in a session makes one (the size is pinned to 1); a future-bug guard.
            if (t == TYPE_CUSTOM) { std::fprintf(stderr, "mp: not sending a small-block host\n"); continue; }
            char l[64];
            if (t == TYPE_NONE) {
                std::snprintf(l, sizeof l, "ACTION:%d:%d:%d:1", o.x, o.y, o.z);
                sendLine(l);
                g_stats.actionsSent++;
            } else {
                if (t != o.t) {
                    std::snprintf(l, sizeof l, "ACTION:%d:%d:%d:0:%d", o.x, o.y, o.z, t);
                    sendLine(l);
                    g_stats.actionsSent++;
                }
                if (t != o.t ? c != 0 : c != o.c) {
                    std::snprintf(l, sizeof l, "ACTION:%d:%d:%d:3:%d", o.x, o.y, o.z, c);
                    sendLine(l);
                    g_stats.actionsSent++;
                }
            }
            noteLocalEdit(o.x, o.y, o.z);
        }
    }
};

}  // namespace

void intentBuild(int x, int z, int y) {
    if (!active()) {
        const int before = World::getWorld->terrain->getLand(x, z, y);
        World::getWorld->terrain->buildBlock(x, z, y);
        ModScript::noteEdit(ModScript::EV_BUILD, x, z, y, before);   // K.4: mod scripts' "build" event
        return;
    }
    if (World::getWorld->hud->blocktype > STOCK_BLOCK_MAX) return;   // K.1-3 (D7): refused before the edit
    Intent in(x, z, y);
    World::getWorld->terrain->buildBlock(x, z, y);
    in.send();
}

bool intentCell(int kind, int x, int z, int y, int m, int cx, int cz, int cy, int type, int paint, std::string* why) {
    Terrain* t = World::getWorld->terrain;
    const int before = t->getLand(x, z, y);
    if (!(kind == 2 ? t->paintCell(x, z, y, m, cx, cz, cy, paint, why) : t->setCell(x, z, y, m, cx, cz, cy, type, paint, why)))
        return false;
    ModScript::noteEdit(kind == 0 ? ModScript::EV_BUILD : (kind == 1 ? ModScript::EV_MINE : ModScript::EV_PAINT), x, z, y, before, kind == 2 ? paint : -1);
    return true;
}

void intentMine(int x, int z, int y) {
    if (!active()) {
        const int before = World::getWorld->terrain->getLand(x, z, y);
        World::getWorld->terrain->destroyBlock(x, z, y);
        ModScript::noteEdit(ModScript::EV_MINE, x, z, y, before);   // K.4
        return;
    }
    Intent in(x, z, y);
    World::getWorld->terrain->destroyBlock(x, z, y);
    in.send();
}

void intentPaint(int x, int z, int y, int color) {
    if (!active()) {
        Terrain* t = World::getWorld->terrain;
        const int was = t->getColor(x, z, y);
        const bool host = t->getLand(x, z, y) == TYPE_CUSTOM;
        bool changed;
        if (host) changed = t->paintHost(x, z, y, color);   // the voxel's own paint stays 0
        else {
            t->paintBlock(x, z, y, color);
            changed = t->getColor(x, z, y) != was;
        }
        if (changed)   // a repaint in the same colour is no event
            ModScript::noteEdit(ModScript::EV_PAINT, x, z, y, t->getLand(x, z, y), host ? color : -1);   // K.4
        return;
    }
    Intent in(x, z, y);
    World::getWorld->terrain->paintBlock(x, z, y, color);
    in.send();
}

void intentUse(int x, int z, int y) {
    if (active()) return;   // no scripts in a session
    ModScript::noteUse(x, z, y, World::getWorld->terrain->getLand(x, z, y));
}

void intentBurn(int x, int z, int y) {
    Terrain* ter = World::getWorld->terrain;
    const int type = ter->getLand(x, z, y);
    ter->burnBlock(x, z, y, false);
    if (!active()) {
        ModScript::noteEdit(ModScript::EV_USE, x, z, y, type);    // K.6-1a: any fire tap on a non-air block, first
        ModScript::noteEdit(ModScript::EV_BURN, x, z, y, type);   // K.4
    }
    // E10: the server deletes whatever it is told to burn; the game burns only flammables.
    if (!active() || type <= 0 || !(blockinfo[type] & IS_FLAMMABLE)) return;
    bool lit = false;
    for (BurnNode* n = burnList; n; n = n->next)
        if (n->x == x && n->y == y && n->z == z) { n->mpLit = 1; lit = true; break; }
    if (!lit) return;   // past the window edge (burnBlock refused it)
    char l[64];
    std::snprintf(l, sizeof l, "ACTION:%d:%d:%d:2", x, y, z);
    sendLine(l);
    g_stats.actionsSent++;
    noteLocalEdit(x, y, z);
}

void burnFuseOut(int x, int y, int z) {
    if (!active()) return;
    char l[64];
    std::snprintf(l, sizeof l, "ACTION:%d:%d:%d:1", x, y, z);
    sendLine(l);
    g_stats.actionsSent++;
    noteLocalEdit(x, y, z);
}

void intentSign(int fx, int fy, int fz, int a, int b, int c, const char* text) {
    if (!active()) return;
    // The wire's x:y:z has y = height; the trailer's file order has z = height (§10).
    std::string l = "SIGNP:" + std::to_string(fx) + ":" + std::to_string(fz) + ":" + std::to_string(fy) + ":" +
                    std::to_string(a) + ":" + std::to_string(b) + ":" + std::to_string(c) + ":" + (text ? text : "");
    sendLine(l.c_str());
    g_stats.signsSent++;
}

Stats stats() { return g_stats; }
void resetStats() { g_stats = Stats(); }

}  // namespace MpWorld
