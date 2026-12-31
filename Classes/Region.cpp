#include "Region.h"
#include "TerrainInternal.h"
#include "World.h"
#include "FileManager.h"
#include "BlockRegistry.h"
#include "BlockTraits.h"
#include "MpWorld.h"
#include "Precip.h"
#include "Shadow.h"
#include "SignTool.h"
#include "EdenWorldStore.h"   // emod::SMALL_MAX_PER_CHUNK
#include "../Lighting.h"
#include "port/src/seam/DisplayProfile.h"
#include <algorithm>
#include <cstdlib>
#include <string.h>

namespace Region {

bool testWholeBox = false;

namespace {

enum { DOORS = 1, PORTALS = 2 };
int family(int t) {
    if (t >= TYPE_DOOR1 && t <= TYPE_DOOR_TOP) return DOORS;
    return t >= TYPE_PORTAL1 && t <= TYPE_PORTAL_TOP ? PORTALS : 0;
}
bool isTop(int t) { return t == TYPE_DOOR_TOP || t == TYPE_PORTAL_TOP; }
// Are `a` and `b` the two halves of one door or portal (whichever is on top)?
bool halves(int a, int b) { return family(a) && family(a) == family(b) && isTop(a) != isTop(b); }
int partnerStep(int t) { return isTop(t) ? -1 : 1; }

// The types a plain byte copy gets wrong. Everything else is copied by the run.
struct Special {
    uint8_t is[256] = {};
    Special() {
        for (int t : {TYPE_BEDROCK, TYPE_LIGHTBOX, TYPE_CUSTOM}) is[t] = 1;
        for (int t = 0; t < 128; ++t) if (family(t)) is[t] = 1;
    }
};
const Special kSpecial;

bool refuse(std::string* why, const std::string& m) { if (why) *why = m; return false; }

bool boxOk(const Box& b, bool capped, std::string* why) {
    World* w = World::getWorld;
    if (!w || !w->terrain || !w->terrain->loaded) return refuse(why, "No world is open");
    if (MpWorld::active()) return refuse(why, "Building tools are single-player only");
    if (b.nx <= 0 || b.nz <= 0 || b.ny <= 0) return refuse(why, "Nothing is selected");
    if (capped && ((long long)b.nx * b.nz > maxCells() || (long long)b.nx * b.nz * b.ny > maxCells()))
        return refuse(why, "Too big: at most " + std::to_string(maxCells()) + " blocks at once");
    if (b.y < 0 || b.y + b.ny > T_HEIGHT) return refuse(why, "Outside the world");
    if (!loaded(b)) return refuse(why, "That part of the world isn't loaded");
    return true;
}

// fn(chunk, CC index, x, z, y, clip index, length) for every run of cells in one chunk, chunk by chunk.
template <class F> void runs(const Box& b, F fn) {
    const int S = CHUNK_SIZE;
    for (int cx = b.x / S; cx <= (b.x + b.nx - 1) / S; ++cx)
        for (int cz = b.z / S; cz <= (b.z + b.nz - 1) / S; ++cz)
            for (int cy = b.y / S; cy <= (b.y + b.ny - 1) / S; ++cy) {
                TerrainChunk* ch = chunkTablec[threeToOne(cx, cy, cz)];
                const int x0 = std::max(b.x, cx * S), x1 = std::min(b.x + b.nx, cx * S + S);
                const int z0 = std::max(b.z, cz * S), z1 = std::min(b.z + b.nz, cz * S + S);
                const int y0 = std::max(b.y, cy * S), y1 = std::min(b.y + b.ny, cy * S + S);
                for (int x = x0; x < x1; ++x)
                    for (int z = z0; z < z1; ++z)
                        fn(ch, CC(x - cx * S, z - cz * S, y0 - cy * S), x, z, y0,
                           ((x - b.x) * b.nz + (z - b.z)) * b.ny + (y0 - b.y), y1 - y0);
            }
}

// The world's number, and paint, for each byte of the clip.
struct Remap {
    uint8_t type[256];
    int paint[256];       // -1 = the clip's
    bool standIn[256] = {};
    Remap() { for (int i = 0; i < 256; ++i) { type[i] = (uint8_t)i; paint[i] = -1; } }
    // A small cell holds fewer types than a voxel does, so a stand-in may need one of its own. True: some cell has one.
    bool host(SmallHost& h) const {
        const int c = h.count();
        bool any = false;
        for (int i = 0; i < c; ++i) {
            const int t = h.cells[i];
            any |= standIn[t];
            h.cells[i] = !t || trait_smallCellAllowed(type[t]) ? type[t] : (uint8_t)TYPE_STONE;
            if (paint[t] >= 0) h.cells[c + i] = (uint8_t)paint[t];
        }
        return any;
    }
};

Remap remapFor(const Clip& k) {
    Remap m;
    for (int id = BlockRegistry::FIRST_LOCAL; id < 256; ++id) { m.type[id] = TYPE_STONE; m.standIn[id] = true; }
    for (const LocalName& l : k.names) {
        int id = l.name.empty() ? -1 : BlockRegistry::idOf(l.name);
        if (id < 0 && !l.name.empty()) id = BlockRegistry::acquire(l.name, NULL);
        m.standIn[l.id] = id < 0;
        m.type[l.id] = id >= 0 ? (uint8_t)id : l.standType == TYPE_BEDROCK ? (uint8_t)TYPE_STONE : l.standType;
        m.paint[l.id] = id < 0 ? l.standPaint : -1;
    }
    return m;
}

// One write: what it changed, gathered while the bytes go in, and what has to follow.
struct Writer {
    Terrain* ter = World::getWorld->terrain;
    int x0 = INT_MAX, z0 = INT_MAX, y0 = INT_MAX, x1 = -1, z1 = -1, y1 = -1;
    int cells = 0;
    struct Cell { int x, z, y, type; };
    std::vector<Cell> lost, placed;   // door and portal halves that went, and that came

    // The changed cells of the chunk being written; chunks to mesh are marked round them when it is done.
    TerrainChunk* ch = NULL;
    int cx0, cz0, cy0, cx1, cz1, cy1;
    bool lamps = false;

    void touch(int x, int z, int ya, int yb) {
        if (cx1 < 0) { cx0 = cx1 = x; cz0 = cz1 = z; cy0 = ya; cy1 = yb; return; }
        cx0 = std::min(cx0, x); cx1 = std::max(cx1, x);
        cz0 = std::min(cz0, z); cz1 = std::max(cz1, z);
        cy0 = std::min(cy0, ya); cy1 = std::max(cy1, yb);
    }
    void enter(TerrainChunk* c) {
        if (c == ch) return;
        leave();
        ch = c; cx1 = -1; lamps = false;
    }
    void leave() {
        if (!ch || cx1 < 0) return;
        ch->modified = true;
        tc_refreshTypesEmpty(ch);
        // A face, its corner shades and a top's shadow are read from the cells beside and above it.
        const int S = CHUNK_SIZE, down = g_shadow_mode != SHADOW_OFF ? SHADOW_REACH_END : 1;
        for (int cx = std::max(0, cx0 - 1) / S; cx <= (cx1 + 1) / S; ++cx)
            for (int cz = std::max(0, cz0 - 1) / S; cz <= (cz1 + 1) / S; ++cz)
                for (int cy = std::max(0, cy0 - down) / S; cy <= (cy1 + 1) / S; ++cy) ter->addToUpdateList(cx, cy, cz);
        const int cx = ch->pbounds[0] / S, cz = ch->pbounds[2] / S;
        light_markLanded(cx, cz);
        Precip::onLanded(cx, cz);
        if (lamps) light_relightAround(cx, cz);
        x0 = std::min(x0, cx0); x1 = std::max(x1, cx1);
        z0 = std::min(z0, cz0); z1 = std::max(z1, cz1);
        y0 = std::min(y0, cy0); y1 = std::max(y1, cy1);
    }
    // One cell of the current chunk; i = its CC index. `h`: the host's cells when type is TYPE_CUSTOM.
    void cell(int i, int x, int z, int y, int type, int paint, const SmallHost* h) {
        const int was = ch->pblocks[i], wasPaint = ch->pcolors[i];
        if (was == type && wasPaint == paint && (type != TYPE_CUSTOM || sameHost(sh_find(ch->hosts, i), h))) return;
        if (was == TYPE_CUSTOM && type != TYPE_CUSTOM) sh_erase(ch->hosts, i);
        if (type == TYPE_CUSTOM) { SmallHost n = *h; n.idx = (uint16_t)i; sh_put(ch->hosts, n); }
        if (was == TYPE_LIGHTBOX || type == TYPE_LIGHTBOX) lamps = true;
        if (family(was) && was != type) lost.push_back({x, z, y, was});
        if (family(type)) placed.push_back({x, z, y, type});
        GBLOCK(x, z, y) = (block8)type;
        ch->putBlock(i, (block8)type);
        ch->putColor(i, (color8)paint);
        touch(x, z, y, y);
        ++cells;
    }
    void clearOne(int x, int z, int y) {
        const int S = CHUNK_SIZE;
        enter(chunkTablec[threeToOne(x / S, y / S, z / S)]);
        cell(CC(x % S, z % S, y % S), x, z, y, TYPE_NONE, 0, NULL);
    }
};

template <class T> void sortByCell(std::vector<T>& v) {   // stable: two signs on one block keep their order
    std::stable_sort(v.begin(), v.end(), [](const T& a, const T& b) { return a.at < b.at; });
}
template <class Rec> bool sameRecord(Rec a, const Rec& b) {   // wherever they are
    a.x = b.x; a.y = b.y; a.z = b.z;
    return !memcmp(&a, &b, sizeof a);
}
template <class Rec> bool carries(const std::vector<Hung<Rec>>& v, int at, const Rec& rec) {
    auto it = std::lower_bound(v.begin(), v.end(), at, [](const Hung<Rec>& h, int i) { return h.at < i; });
    for (; it != v.end() && it->at == at; ++it) if (sameRecord(it->rec, rec)) return true;
    return false;
}

int worldType(int x, int z, int y) { return y < 0 || y >= T_HEIGHT ? 0 : GBLOCK(x, z, y); }

}  // namespace

const SmallHost* Clip::hostAt(int a) const {
    auto it = std::lower_bound(hosts.begin(), hosts.end(), a, [](const Host& h, int i) { return h.at < i; });
    return it != hosts.end() && it->at == a ? &it->h : NULL;
}

void Clip::size(int x, int z, int y) {
    *this = Clip();
    nx = x; nz = z; ny = y;
    types.assign((size_t)x * z * y, 0);
    paints.assign(types.size(), 0);
}

bool sameHost(const SmallHost* a, const SmallHost* b) {
    return a && b && a->n == b->n && !memcmp(a->cells, b->cells, (size_t)2 * a->count());
}

bool loaded(const Box& b) {
    if (b.x < 0 || b.z < 0) return false;
    for (int cx = b.x / CHUNK_SIZE; cx <= (b.x + b.nx - 1) / CHUNK_SIZE; ++cx)
        for (int cz = b.z / CHUNK_SIZE; cz <= (b.z + b.nz - 1) / CHUNK_SIZE; ++cz) {
            if (!isColumnResident(cx * CHUNK_SIZE, cz * CHUNK_SIZE)) return false;
            for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy)
                if (!chunkTablec[threeToOne(cx, cy, cz)]) return false;
        }
    return true;
}

bool fits(const Box& b, std::string* why) { return boxOk(b, true, why); }

int maxCells() { return eden_device_class() == EDEN_DEVICE_MOBILE_LOW ? 64 * 64 * 64 : 128 * 128 * 128; }

namespace {

bool isRamp(int t) { return t >= TYPE_STONE_RAMP1 && t <= TYPE_ICE_SIDE4; }   // ramps, then corner pieces, four each
bool matches(int t, int type) {
    if (isRamp(type)) return isRamp(t) && (t & ~3) == (type & ~3);
    return family(type) ? family(t) == family(type) : t == type;
}
int becomes(int t, int with) {
    if (!isRamp(t) || !isRamp(with)) return with;
    const int row = TYPE_STONE_SIDE1 - TYPE_STONE_RAMP1;   // the shape and facing of t, the material of `with`
    return TYPE_STONE_RAMP1 + (t - TYPE_STONE_RAMP1) / row * row + ((with - TYPE_STONE_RAMP1) % row & ~3) + (t & 3);
}

// fn(type, paint) for every whole cell and every filled small cell; it changes them in place.
template <class F> void eachCell(Clip& k, std::vector<uint8_t>* mask, F fn) {
    mask->assign(k.cells(), 0);
    for (size_t i = 0; i < k.cells(); ++i) {
        if (!k.types[i] || k.types[i] == TYPE_CUSTOM) continue;
        const uint8_t t = k.types[i], p = k.paints[i];
        fn(k.types[i], k.paints[i], false);
        (*mask)[i] = k.types[i] != t || k.paints[i] != p;
    }
    for (Clip::Host& h : k.hosts) {
        const int c = h.h.count();
        for (int i = 0; i < c; ++i) {
            if (!h.h.cells[i]) continue;
            const uint8_t t = h.h.cells[i], p = h.h.cells[c + i];
            fn(h.h.cells[i], h.h.cells[c + i], true);
            if (h.h.cells[i] != t || h.h.cells[c + i] != p) (*mask)[h.at] = 1;
        }
    }
}

}  // namespace

void replace(Clip& k, int type, int paint, int with, int withPaint, std::vector<uint8_t>* mask) {
    eachCell(k, mask, [&](uint8_t& t, uint8_t& p, bool small) {
        if (p != paint || !matches(t, type)) return;
        const int to = becomes(t, with);
        if (small && !trait_smallCellAllowed(to)) return;
        t = (uint8_t)to;
        p = (uint8_t)withPaint;
    });
}

void repaint(Clip& k, int paint, std::vector<uint8_t>* mask) {
    eachCell(k, mask, [&](uint8_t&, uint8_t& p, bool) { p = (uint8_t)paint; });
}

void fill(Clip& k, FillStyle style, bool onlyEmpty, int type, int paint, std::vector<uint8_t>* mask) {
    mask->assign(k.cells(), 0);
    const auto inside = [&](int x, int z) {
        return x >= 0 && z >= 0 && x < k.nx && z < k.nz && k.has(x, z);
    };
    const auto set = [&](int i) {
        if (k.types[i] == type && k.paints[i] == paint) return;
        k.types[i] = (uint8_t)type;
        k.paints[i] = (uint8_t)paint;
        (*mask)[i] = 1;
    };
    for (int x = 0; x < k.nx; ++x)
        for (int z = 0; z < k.nz; ++z) {
            if (!inside(x, z)) continue;
            const int base = k.at(x, z, 0);
            const bool outer = !inside(x - 1, z) || !inside(x + 1, z) || !inside(x, z - 1) || !inside(x, z + 1);
            if (style == GROUND) {
                int y = k.ny - 1;
                while (y >= 0 && (k.types[base + y] == TYPE_NONE || k.types[base + y] == TYPE_FLOWER)) --y;
                if (y >= 0) set(base + y);
                continue;
            }
            for (int y = 0; y < k.ny; ++y) {
                const bool wanted = style == SOLID || outer || (style == HOLLOW && (y == 0 || y == k.ny - 1));
                if (wanted && !(onlyEmpty && k.types[base + y])) set(base + y);
            }
        }
}

void repeat(const Clip& k, int axis, int n, int gap, Clip* out, std::vector<uint8_t>* mask) {
    const int len[3] = {k.nx, k.ny, k.nz};
    int to[3] = {k.nx, k.ny, k.nz};
    to[axis] = n * len[axis] + (n - 1) * gap;
    out->size(to[0], to[2], to[1]);
    out->names = k.names;
    mask->assign(out->cells(), 0);
    if (!k.columns.empty()) out->columns.assign((size_t)out->nx * out->nz, 0);
    for (int copy = 0; copy < n; ++copy) {
        int off[3] = {0, 0, 0};
        off[axis] = copy * (len[axis] + gap);
        for (int x = 0; x < k.nx; ++x)
            for (int z = 0; z < k.nz; ++z) {
                const int from = k.at(x, z, 0), dst = out->at(x + off[0], z + off[2], off[1]);
                memcpy(&out->types[dst], &k.types[from], (size_t)k.ny);
                memcpy(&out->paints[dst], &k.paints[from], (size_t)k.ny);
                memset(&(*mask)[dst], 1, (size_t)k.ny);
                if (!k.columns.empty()) out->columns[(size_t)(x + off[0]) * out->nz + z + off[2]] = k.has(x, z);
            }
        const auto copyTo = [&](const auto& from, auto& to) {
            for (auto o : from) {
                const int col = o.at / k.ny;
                o.at = out->at(col / k.nz + off[0], col % k.nz + off[2], o.at % k.ny + off[1]);
                to.push_back(o);
            }
        };
        copyTo(k.hosts, out->hosts);
        copyTo(k.signs, out->signs);
        copyTo(k.cmds, out->cmds);
    }
    sortByCell(out->hosts);
    sortByCell(out->signs);
    sortByCell(out->cmds);
}

void tidy(Clip& k) {
    const int n = (int)k.cells();
    for (int i = 0; i < n; ++i) {
        const int t = k.types[i];
        if (!t) { k.paints[i] = 0; continue; }
        if (!kSpecial.is[t]) continue;
        bool drop = t == TYPE_CUSTOM && !k.hostAt(i);
        if (family(t)) {
            const int y = i % k.ny + partnerStep(t);
            drop = y < 0 || y >= k.ny || !halves(t, k.types[i + partnerStep(t)]);
        }
        if (drop) { k.types[i] = 0; k.paints[i] = 0; }
    }
    const auto loose = [&](const auto& h) { return !k.types[h.at]; };
    k.signs.erase(std::remove_if(k.signs.begin(), k.signs.end(), loose), k.signs.end());
    k.cmds.erase(std::remove_if(k.cmds.begin(), k.cmds.end(), loose), k.cmds.end());
}

namespace {
bool holds(const Box& b, const TrailerPos& p) {   // the file's (x, y, z) is (x, z, y) here
    return p.x >= b.x && p.x < b.x + b.nx && p.y >= b.z && p.y < b.z + b.nz && p.z >= b.y && p.z < b.y + b.ny;
}
}  // namespace

void hungIn(const Box& b, int* signs, int* cmds) {
    const WorldTrailer* t = World::getWorld->fm->trailer();
    *signs = *cmds = 0;
    for (size_t i = 0; i < t->signCount(); ++i) *signs += holds(b, t->sign(i).pos());
    for (size_t i = 0; i < t->cmdCount(); ++i) *cmds += holds(b, t->cmd(i).pos());
}

bool read(const Box& b, Clip* out, int flags, std::string* why, const std::vector<uint8_t>* shape) {
    if (!boxOk(b, !(flags & EXACT), why)) return false;
    Clip& k = *out;
    k.size(b.nx, b.nz, b.ny);
    if (shape) k.columns = *shape;
    runs(b, [&](TerrainChunk* ch, int i, int x, int z, int, int o, int n) {
        if (!k.has(x - b.x, z - b.z)) return;
        memcpy(&k.types[o], ch->pblocks + i, (size_t)n);
        memcpy(&k.paints[o], ch->pcolors + i, (size_t)n);
        if (ch->hosts.empty()) return;
        for (int j = 0; j < n; ++j)
            if (k.types[o + j] == TYPE_CUSTOM)
                if (const SmallHost* h = sh_find(ch->hosts, i + j)) k.hosts.push_back({o + j, *h});
    });
    sortByCell(k.hosts);
    if (flags & EXACT) return true;
    const WorldTrailer* t = World::getWorld->fm->trailer();
    const auto take = [&](auto rec, auto& to) {
        const TrailerPos p = rec.pos();
        if (!holds(b, p) || !k.has(p.x - b.x, p.y - b.z)) return;
        rec.x = rec.y = rec.z = 0;
        to.push_back({k.at(p.x - b.x, p.y - b.z, p.z - b.y), rec});
    };
    for (size_t i = 0; i < t->signCount(); ++i) take(t->sign(i), k.signs);
    for (size_t i = 0; i < t->cmdCount(); ++i) take(t->cmd(i), k.cmds);
    sortByCell(k.signs);
    sortByCell(k.cmds);
    tidy(k);
    bool used[256] = {};
    for (uint8_t v : k.types) used[v] = true;
    for (const Clip::Host& h : k.hosts)
        for (int i = 0; i < h.h.count(); ++i) used[h.h.cells[i]] = true;
    for (int id = BlockRegistry::FIRST_LOCAL; id < 256; ++id) {
        if (!used[id]) continue;
        LocalName l = {(uint8_t)id, TYPE_STONE, 0, ""};
        if (const char* name = BlockRegistry::nameOf(id)) {
            l.name = name;
            BlockRegistry::fallbackOf(id, &l.standType, &l.standPaint);
        }
        k.names.push_back(l);
    }
    return true;
}

bool write(int x, int z, int y, const Clip& k, int flags, const uint8_t* mask, Result* res, std::string* why) {
    Result scratch;
    Result& r = res ? *res : scratch;
    r = Result();
    const Box b = {x, z, y, k.nx, k.nz, k.ny};
    if (!boxOk(b, !(flags & EXACT), why)) return false;
    const bool skipAir = flags & SKIP_AIR, shaped = !k.columns.empty() && !testWholeBox;
    // Does the clip decide this cell? (Bedrock apart: that is the world's say too.)
    const auto asked = [&](int o) {
        if ((mask && !mask[o]) || (shaped && !k.columns[o / k.ny])) return false;
        const int t = k.types[o];
        return t != TYPE_BEDROCK && !(skipAir && !t);
    };
    const auto newType = [&](int o) { return k.types[o] == TYPE_CUSTOM && !k.hostAt(o) ? TYPE_NONE : (int)k.types[o]; };
    if (!k.hosts.empty()) {
        TerrainChunk* cur = NULL;
        size_t n = 0, most = 0;
        bool any = false;
        runs(b, [&](TerrainChunk* ch, int i, int, int, int, int o, int len) {
            if (ch != cur) { most = std::max(most, n); cur = ch; n = ch->hosts.size(); }
            for (int j = 0; j < len; ++j) {
                const int was = ch->pblocks[i + j];
                if (was == TYPE_BEDROCK || !asked(o + j)) continue;
                const bool is = newType(o + j) == TYPE_CUSTOM;
                any |= is;
                n += (size_t)is - (size_t)(was == TYPE_CUSTOM);
            }
        });
        if (std::max(most, n) > emod::SMALL_MAX_PER_CHUNK) return refuse(why, "Too many small blocks here: 256 per 16x16x16 area");
        if (any && !World::getWorld->fm->prepareSmallBlocks(why)) return false;
    }

    const bool exact = flags & EXACT;
    const Remap m = exact ? Remap() : remapFor(k);   // the last thing that can touch the world's file; from here on it is done
    Writer w;
    runs(b, [&](TerrainChunk* ch, int i, int cx, int cz, int cy, int o, int n) {
        if (shaped && !k.columns[o / k.ny]) return;
        w.enter(ch);
        const uint8_t *t = &k.types[o], *c = &k.paints[o];
        const block8* pt = ch->pblocks + i;
        const color8* pc = ch->pcolors + i;
        int lo = n, hi = -1, differ = 0;
        bool slow = mask || skipAir;
        for (int j = 0; j < n; ++j) {
            slow |= kSpecial.is[t[j]] | kSpecial.is[pt[j]] | (!exact && t[j] >= BlockRegistry::FIRST_LOCAL);
            if (t[j] == pt[j] && c[j] == pc[j]) continue;
            lo = std::min(lo, j); hi = j; ++differ;
        }
        if (!slow) {
            if (!differ) return;
            memcpy(ch->wblocks() + i, t, (size_t)n);
            memcpy(ch->wcolors() + i, c, (size_t)n);
            memcpy(&GBLOCK(cx, cz, cy), t, (size_t)n);
            w.touch(cx, cz, cy + lo, cy + hi);
            w.cells += differ;
            return;
        }
        for (int j = 0; j < n; ++j) {
            if (ch->pblocks[i + j] == TYPE_BEDROCK || !asked(o + j)) continue;
            const int is = newType(o + j);
            if (is == TYPE_CUSTOM) {
                SmallHost h = *k.hostAt(o + j);
                r.standIns += m.host(h);
                int whole = 0, paint = 0;   // two mod blocks with one stand-in can leave every cell the same
                if (sh_canonical(h, &whole, &paint)) w.cell(i + j, cx, cz, cy + j, whole, paint, NULL);
                else w.cell(i + j, cx, cz, cy + j, is, 0, &h);
                continue;
            }
            r.standIns += m.standIn[is];
            w.cell(i + j, cx, cz, cy + j, m.type[is], m.paint[is] >= 0 ? m.paint[is] : c[j], NULL);
        }
    });

    // No half door or portal: the other half of one that went, and one that came whose other half did not.
    std::vector<Writer::Cell> cleared;
    const auto clear = [&](int cx, int cz, int cy, int type) { w.clearOne(cx, cz, cy); cleared.push_back({cx, cz, cy, type}); };
    const size_t nLost = w.lost.size();
    for (size_t i = 0; i < nLost; ++i) {
        const Writer::Cell c = w.lost[i];
        const int qy = c.y + partnerStep(c.type), q = worldType(c.x, c.z, qy);
        if (halves(c.type, q) && !halves(worldType(c.x, c.z, c.y), q)) clear(c.x, c.z, qy, q);
    }
    for (size_t i = 0; i < w.placed.size(); ++i) {
        const Writer::Cell c = w.placed[i];
        const int step = partnerStep(c.type), ky = c.y - y + step;
        if (worldType(c.x, c.z, c.y) != c.type || halves(c.type, worldType(c.x, c.z, c.y + step))) continue;
        if (ky >= 0 && ky < k.ny && halves(c.type, k.types[k.at(c.x - x, c.z - z, ky)])) clear(c.x, c.z, c.y, c.type);
    }
    w.leave();
    for (const Writer::Cell& c : w.lost) {
        if (family(c.type) != PORTALS) continue;
        const int top = isTop(c.type) ? c.y : c.y + 1;
        if (!halves(worldType(c.x, c.z, top), worldType(c.x, c.z, top - 1))) w.ter->portals->removePortal(c.x, top, c.z);
    }

    const auto written = [&](int cx, int cz, int cy) {
        if (cx < x || cz < z || cy < y || cx >= x + k.nx || cz >= z + k.nz || cy >= y + k.ny) return false;
        return asked(k.at(cx - x, cz - z, cy - y)) && worldType(cx, cz, cy) != TYPE_BEDROCK;
    };
    w.ter->dropDynamicsAt(written);

    // What hangs on a block goes with it. An exact write leaves the rest, but for a command block that is no longer steel; a copy
    // brings its own.
    WorldTrailer* tr = World::getWorld->fm->trailer();
    const auto goes = [&](const auto& rec, const auto& ours, bool cmd) {
        const TrailerPos p = rec.pos();
        const auto same = [&](const Writer::Cell& c) { return c.x == p.x && c.z == p.y && c.y == p.z; };
        const bool in = written(p.x, p.y, p.z);
        if (!in && std::none_of(cleared.begin(), cleared.end(), same)) return false;
        const int now = worldType(p.x, p.y, p.z);
        if (now == TYPE_NONE) return true;
        return exact ? cmd && now != TYPE_STEEL : in && !carries(ours, k.at(p.x - x, p.y - z, p.z - y), rec);
    };
    std::vector<int> goneSigns, goneCmds;
    for (int i = 0; i < (int)tr->signCount(); ++i) {
        const TrailerSign& s = tr->sign((size_t)i);
        if (goes(s, k.signs, false)) { r.signs.push_back({i, s}); goneSigns.push_back(i); }
    }
    for (int i = 0; i < (int)tr->cmdCount(); ++i) {
        const TrailerCmd& c = tr->cmd((size_t)i);
        if (!goes(c, k.cmds, true)) continue;
        r.cmds.push_back({i, c});
        goneCmds.push_back(i);
        CmdTool::setRunning(c.pos(), false);
    }
    tr->removeAt(goneSigns, goneCmds);
    const auto place = [&](const auto& h, auto& came, int& left, auto have, auto add) {
        auto rec = h.rec;
        rec.x = x + h.at / k.ny / k.nz; rec.y = z + h.at / k.ny % k.nz; rec.z = y + h.at % k.ny;
        if (!written(rec.x, rec.y, rec.z) || worldType(rec.x, rec.y, rec.z) == TYPE_NONE || have(rec)) return;
        if (add(rec) == WorldTrailer::TR_OK) came.push_back(rec);
        else ++left;
    };
    if (!exact) {
        for (const Hung<TrailerSign>& h : k.signs)
            place(h, r.newSigns, r.leftSigns, [&](const TrailerSign& s) { return tr->findSign(s.pos(), s.a) >= 0; },
                  [&](const TrailerSign& s) { return tr->insertSign(tr->signCount(), s); });
        for (const Hung<TrailerCmd>& h : k.cmds)
            place(h, r.newCmds, r.leftCmds, [&](const TrailerCmd& c) { return tr->findCmd(c.pos()) >= 0; },
                  [&](const TrailerCmd& c) { return tr->cmdCount() < CmdTool::MAX_PER_WORLD ? tr->insertCmd(tr->cmdCount(), c) : WorldTrailer::TR_FULL; });
    }

    r.cells = w.cells;
    if (w.x1 >= 0) r.changed = {w.x0, w.z0, w.y0, w.x1 - w.x0 + 1, w.z1 - w.z0 + 1, w.y1 - w.y0 + 1};
    return true;
}

namespace {

// Offsets inside a family of four, as the engine numbers them. A ramp's high side is +z, -x, -z, +x; a corner piece's two
// solid sides are (+x +z), (-x +z), (-x -z), (+x -z); a door or portal faces -z, +x, +z, -x.
int base4(int t) {
    if (t >= TYPE_STONE_RAMP1 && t <= TYPE_ICE_SIDE4) return t & ~3;   // 24..55
    if (t >= TYPE_DOOR1 && t <= TYPE_DOOR4) return TYPE_DOOR1;
    if (t >= TYPE_PORTAL1 && t <= TYPE_PORTAL4) return TYPE_PORTAL1;
    return -1;
}

// The side of a block a sign hangs on (0 -x, 1 +x, 4 -z, 5 +z) and the way it reads (0 -x, 1 -z, 2 +x, 3 +z), after a turn and
// after a flip along x and along z. Top, bottom and what the game never writes stay.
struct Facing { int face[6], reads[4]; };
const Facing kTurned = {{5, 4, 2, 3, 0, 1}, {3, 0, 1, 2}}, kFlippedX = {{1, 0, 2, 3, 4, 5}, {2, 1, 0, 3}}, kFlippedZ = {{0, 1, 2, 3, 5, 4}, {0, 3, 2, 1}};

// Every cell to where `to` says, at each level of the clip (x, z) -> (x', z') and inside a host alike.
template <class To> void rearrange(Clip& k, int nx, int nz, const uint8_t* types, const Facing& facing, To to) {
    Clip n;
    n.size(nx, nz, k.ny);
    n.names = k.names;
    n.signs = std::move(k.signs);
    n.cmds = std::move(k.cmds);
    const auto move = [&](auto& v) {
        for (auto& h : v) {
            int a, c;
            to(h.at / k.ny / k.nz, h.at / k.ny % k.nz, k.nx, k.nz, &a, &c);
            h.at = n.at(a, c, h.at % k.ny);
        }
        sortByCell(v);
    };
    move(n.signs);
    move(n.cmds);
    for (Hung<TrailerSign>& s : n.signs) {
        if (s.rec.a >= 0 && s.rec.a < 6) s.rec.a = facing.face[s.rec.a];
        if (s.rec.c >= 0 && s.rec.c < 4) s.rec.c = facing.reads[s.rec.c];
    }
    n.columns.resize(k.columns.size());
    for (int x = 0; x < k.nx; ++x)
        for (int z = 0; z < k.nz; ++z) {
            int a, c;
            to(x, z, k.nx, k.nz, &a, &c);
            const int from = k.at(x, z, 0), dst = n.at(a, c, 0);
            for (int y = 0; y < k.ny; ++y) n.types[dst + y] = types[k.types[from + y]];
            memcpy(&n.paints[dst], &k.paints[from], (size_t)k.ny);
            if (!k.columns.empty()) n.columns[a * nz + c] = k.columns[x * k.nz + z];
        }
    for (const Clip::Host& h : k.hosts) {
        const int col = h.at / k.ny, m = h.h.n, c = h.h.count();
        int a, b;
        to(col / k.nz, col % k.nz, k.nx, k.nz, &a, &b);
        Clip::Host o = h;
        o.at = n.at(a, b, h.at % k.ny);
        for (int x = 0; x < m; ++x)
            for (int z = 0; z < m; ++z) {
                to(x, z, m, m, &a, &b);
                memcpy(&o.h.cells[sh_index(m, a, b, 0)], &h.h.cells[sh_index(m, x, z, 0)], (size_t)m);
                memcpy(&o.h.cells[c + sh_index(m, a, b, 0)], &h.h.cells[c + sh_index(m, x, z, 0)], (size_t)m);
            }
        n.hosts.push_back(o);
    }
    sortByCell(n.hosts);
    k = std::move(n);
}

}  // namespace

int turnType(int t) {
    const int b = base4(t);
    return b < 0 ? t : b + ((t - b + 3) & 3);
}
int flipType(int t, bool alongX) {
    const int b = base4(t);
    if (b < 0) return t;
    const int o = t - b;
    if (t >= TYPE_STONE_SIDE1 && t <= TYPE_ICE_SIDE4) return b + (o ^ (alongX ? 1 : 3));
    return b + ((o & 1) == (alongX ? 1 : 0) ? o ^ 2 : o);
}

bool footprint(const std::vector<Column>& points, Box* b, std::vector<uint8_t>* columns) {
    columns->clear();
    if (points.empty()) return false;
    Column lo = points[0], hi = lo;
    for (const Column& p : points) {
        lo = {std::min(lo.x, p.x), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.z, p.z)};
    }
    const long long wide = (long long)hi.x - lo.x + 1, deep = (long long)hi.z - lo.z + 1;
    if (wide > maxCells() || wide * deep > maxCells()) return false;
    const int nx = hi.x - lo.x + 1, nz = hi.z - lo.z + 1;
    b->x = lo.x; b->z = lo.z; b->nx = nx; b->nz = nz;
    enum { FLIP = 1, LINE = 2 };   // FLIP: from here on along x, inside becomes outside or the other way
    std::vector<uint8_t>& c = *columns;
    c.assign((size_t)nx * nz, 0);
    const auto cell = [&](int x, int z) -> uint8_t& { return c[(size_t)(x - lo.x) * nz + z - lo.z]; };
    for (size_t i = 0; i < points.size(); ++i) {
        const Column p = points[i], q = points[(i + 1) % points.size()];
        const Column &low = p.z < q.z ? p : q, &high = p.z < q.z ? q : p;
        for (int z = low.z; z < high.z; ++z) {   // without its last row: a corner between two sides counts once
            const long long rise = (long long)(high.x - low.x) * (z - low.z), run = high.z - low.z;
            const int x = low.x + (int)(rise / run - (rise % run < 0)) + 1;   // the first column past the line
            if (x <= hi.x) cell(x, z) ^= FLIP;
        }
        // Every column the line passes through; exactly over a corner, it goes from one to the other across it.
        const long long dx = std::abs(q.x - p.x), dz = std::abs(q.z - p.z);
        int x = p.x, z = p.z;
        cell(x, z) |= LINE;
        for (long long ix = 0, iz = 0; ix < dx || iz < dz;) {
            const long long side = (1 + 2 * ix) * dz - (1 + 2 * iz) * dx;
            if (side <= 0) { x += q.x > p.x ? 1 : -1; ++ix; }
            if (side >= 0) { z += q.z > p.z ? 1 : -1; ++iz; }
            cell(x, z) |= LINE;
        }
    }
    bool whole = true;
    for (int z = 0; z < nz; ++z) {
        int in = 0;
        for (int x = 0; x < nx; ++x) {
            uint8_t& v = c[(size_t)x * nz + z];
            in ^= v & FLIP;
            v = in || (v & LINE);
            whole &= v != 0;
        }
    }
    if (whole) c.clear();
    return true;
}

void turn(Clip& k) {
    uint8_t types[256];
    for (int i = 0; i < 256; ++i) types[i] = (uint8_t)turnType(i);
    rearrange(k, k.nz, k.nx, types, kTurned, [](int x, int z, int nx, int, int* a, int* b) { *a = z; *b = nx - 1 - x; });
}
void flip(Clip& k, bool alongX) {
    uint8_t types[256];
    for (int i = 0; i < 256; ++i) types[i] = (uint8_t)flipType(i, alongX);
    rearrange(k, k.nx, k.nz, types, alongX ? kFlippedX : kFlippedZ, [alongX](int x, int z, int nx, int nz, int* a, int* b) {
        *a = alongX ? nx - 1 - x : x;
        *b = alongX ? z : nz - 1 - z;
    });
}

}  // namespace Region
