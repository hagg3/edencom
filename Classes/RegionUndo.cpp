#include "RegionUndo.h"
#include "EdenWorldStore.h"   // emod::Codecs
#include "GLDialog.h"
#include "Hud.h"
#include "Liquids.h"
#include "Player.h"
#include "SignTool.h"
#include "StrUtil.h"
#include "TerrainInternal.h"
#include "World.h"
#include "FileManager.h"
#include "port/src/seam/DisplayProfile.h"
#include <algorithm>
#include <math.h>
#include <string.h>

extern bool NOCLIP_MODE;   // Player.cpp

namespace RegionUndo {

using Region::Box;
using Region::Clip;
using Region::Gone;

size_t testLimit = 0;
bool testClobber = false;
bool testKeepNew = false;

namespace {

struct Entry {
    Box box;
    std::vector<uint8_t> packed;   // both states of the box: types, paints, then hosts
    uint8_t codec = 0;
    size_t nHosts[2] = {0, 0};     // before, after
    // What the last write here took down: the edit's until it is undone, then the undo's.
    std::vector<Gone<TrailerSign>> signs;
    std::vector<Gone<TrailerCmd>> cmds;
    // And what it put there: a copy's own, or what an undo brought back.
    std::vector<TrailerSign> newSigns;
    std::vector<TrailerCmd> newCmds;
    size_t bytes() const {
        return sizeof *this + packed.capacity() + signs.capacity() * sizeof signs[0] + cmds.capacity() * sizeof cmds[0] +
               newSigns.capacity() * sizeof newSigns[0] + newCmds.capacity() * sizeof newCmds[0];
    }
};
std::vector<Entry> g_ring;   // oldest first
size_t g_done = 0;           // entries [0, g_done) can be undone, the rest redone

static_assert(sizeof(Clip::Host) == sizeof(int) + sizeof(SmallHost), "packed as raw bytes: no padding");

size_t rawSize(size_t cells, size_t hosts) { return 4 * cells + hosts * sizeof(Clip::Host); }

// A clip's cells of `to`, which lies inside `from`.
Clip cut(const Clip& k, const Box& from, const Box& to) {
    Clip n;
    n.size(to.nx, to.nz, to.ny);
    const int dx = to.x - from.x, dz = to.z - from.z, dy = to.y - from.y;
    for (int x = 0; x < to.nx; ++x)
        for (int z = 0; z < to.nz; ++z) {
            const int s = k.at(x + dx, z + dz, dy), d = n.at(x, z, 0);
            memcpy(&n.types[d], &k.types[s], (size_t)to.ny);
            memcpy(&n.paints[d], &k.paints[s], (size_t)to.ny);
        }
    for (const Clip::Host& h : k.hosts) {   // still sorted: a smaller box keeps the order
        const int y = h.at % k.ny - dy, z = h.at / k.ny % k.nz - dz, x = h.at / k.ny / k.nz - dx;
        if (x >= 0 && z >= 0 && y >= 0 && x < to.nx && z < to.nz && y < to.ny) n.hosts.push_back({n.at(x, z, y), h.h});
    }
    return n;
}

void pack(const Clip& before, const Clip& after, Entry* e) {
    std::vector<uint8_t> raw;
    raw.reserve(rawSize(before.cells(), before.hosts.size() + after.hosts.size()));
    for (const Clip* k : {&before, &after}) raw.insert(raw.end(), k->types.begin(), k->types.end());
    for (const Clip* k : {&before, &after}) raw.insert(raw.end(), k->paints.begin(), k->paints.end());
    for (const Clip* k : {&before, &after}) {
        const uint8_t* h = (const uint8_t*)k->hosts.data();
        raw.insert(raw.end(), h, h + k->hosts.size() * sizeof(Clip::Host));
    }
    e->nHosts[0] = before.hosts.size();
    e->nHosts[1] = after.hosts.size();
    emod::Codecs c;   // its buffers go with it
    if (!c.encode(emod::C_ZSTD, raw.data(), raw.size(), true, &e->codec, e->packed)) {
        e->codec = emod::C_NONE;
        e->packed = std::move(raw);
    }
    e->packed.shrink_to_fit();
}

bool unpack(const Entry& e, Clip* before, Clip* after) {
    const size_t n = (size_t)e.box.nx * e.box.nz * e.box.ny;
    std::vector<uint8_t> raw(rawSize(n, e.nHosts[0] + e.nHosts[1]));
    emod::Codecs c;
    if (!c.decode(e.codec, e.packed.data(), e.packed.size(), raw.size(), raw.data())) return false;
    const uint8_t* p = raw.data() + 4 * n;
    Clip* const side[2] = {before, after};
    for (int i = 0; i < 2; ++i) {
        side[i]->size(e.box.nx, e.box.nz, e.box.ny);
        memcpy(side[i]->types.data(), &raw[(size_t)i * n], n);
        memcpy(side[i]->paints.data(), &raw[(size_t)(2 + i) * n], n);
        side[i]->hosts.resize(e.nHosts[i]);
        const size_t bytes = e.nHosts[i] * sizeof(Clip::Host);
        if (bytes) memcpy((void*)side[i]->hosts.data(), p, bytes);
        p += bytes;
    }
    return true;
}

// The oldest go first, then what could be redone; the newest edit always stays.
void trim() {
    while (bytes() > limit() && g_ring.size() > 1) {
        if (g_done > 1) { g_ring.erase(g_ring.begin()); --g_done; }
        else g_ring.pop_back();
    }
}

// Will the edit fit in the history? Packed as it would be, the few cells that depend on the write apart (a door's other half,
// a mod block's number in this world).
bool remembers(const Clip& before, const Box& wide, const Box& b, const Clip& k, int flags, const uint8_t* mask) {
    int signs, cmds;
    Region::hungIn(wide, &signs, &cmds);
    const size_t records = (signs + k.signs.size()) * sizeof(Gone<TrailerSign>) + (cmds + k.cmds.size()) * sizeof(Gone<TrailerCmd>) + sizeof(Entry);
    const size_t raw = rawSize(before.cells(), 2 * before.hosts.size() + k.hosts.size());
    if (records + raw + raw / 128 + 1024 <= limit()) return true;   // even if it does not pack at all
    Clip after = before;
    after.hosts.clear();
    std::vector<uint8_t> ours(before.cells(), 0);
    for (int x = 0; x < k.nx; ++x)
        for (int z = 0; z < k.nz; ++z)
            for (int y = 0; k.has(x, z) && y < k.ny; ++y) {
                const int s = k.at(x, z, y), d = after.at(x + b.x - wide.x, z + b.z - wide.z, y + b.y - wide.y);
                const int t = k.types[s];
                if ((mask && !mask[s]) || t == TYPE_BEDROCK || before.types[d] == TYPE_BEDROCK || ((flags & Region::SKIP_AIR) && !t)) continue;
                after.types[d] = (uint8_t)t;
                after.paints[d] = k.paints[s];
                ours[d] = 1;
                if (const SmallHost* h = t == TYPE_CUSTOM ? k.hostAt(s) : NULL) after.hosts.push_back({d, *h});
            }
    for (const Clip::Host& h : before.hosts) if (!ours[h.at]) after.hosts.push_back(h);
    Entry e;
    pack(before, after, &e);
    return records + e.packed.size() <= limit();
}

// Was this liquid carried here rather than placed? Running down, it is a full block under its own kind.
bool ran(int type, int above) {
    return getLevel(type) && (getLevel(type) < 4 || (getLevel(above) && getBaseType(above) == getBaseType(type)));
}

Entry* next(bool redo) {
    if (redo) return g_done < g_ring.size() ? &g_ring[g_done] : NULL;
    return g_done ? &g_ring[g_done - 1] : NULL;
}

// The record's cell in the entry's box. -1: outside, which edit() leaves none.
template <class Rec> int cellOf(const Rec& r, const Entry& e) {
    const int x = r.x - e.box.x, z = r.y - e.box.z, y = r.z - e.box.y;
    return x < 0 || z < 0 || y < 0 || x >= e.box.nx || z >= e.box.nz || y >= e.box.ny ? -1 : (x * e.box.nz + z) * e.box.ny + y;
}

// Those of `mine` that are in the trailer as they were, with their places.
template <class Rec, class Find> std::vector<Gone<Rec>> present(const std::vector<Rec>& mine, Find find) {
    std::vector<Gone<Rec>> v;
    for (const Rec& r : mine) {
        const int i = find(r);
        if (i >= 0) v.push_back({i, r});
    }
    return v;
}

// Everything that hung on a block comes back to its place in the trailer, if the block did.
template <class Rec, class Settled, class Insert>
int restore(std::vector<Gone<Rec>>& gone, std::vector<Rec>* back, Settled settled, Insert insert) {
    std::sort(gone.begin(), gone.end(), [](const Gone<Rec>& a, const Gone<Rec>& b) { return a.at < b.at; });
    int lost = 0;
    back->clear();
    for (const Gone<Rec>& g : gone) {
        if (!settled(g.rec)) continue;
        const WorldTrailer::Result did = insert((size_t)g.at, g.rec);
        if (did == WorldTrailer::TR_OK) back->push_back(g.rec);
        else lost += did != WorldTrailer::TR_EXISTS;   // one is there again already: fine
    }
    return lost;
}

void grow(Box& b, int x, int z, int y) {
    const int x1 = std::max(b.x + b.nx, x + 1), z1 = std::max(b.z + b.nz, z + 1), y1 = std::max(b.y + b.ny, y + 1);
    if (!b.nx) { b = {x, z, y, 1, 1, 1}; return; }
    b.x = std::min(b.x, x); b.z = std::min(b.z, z); b.y = std::min(b.y, y);
    b.nx = x1 - b.x; b.nz = z1 - b.z; b.ny = y1 - b.y;
}

}  // namespace

void liftPlayer() { if (!NOCLIP_MODE) World::getWorld->player->unstick(); }

size_t limit() { return testLimit ? testLimit : eden_device_class() == EDEN_DEVICE_MOBILE_LOW ? 2u << 20 : 8u << 20; }
size_t bytes() {
    size_t n = 0;
    for (const Entry& e : g_ring) n += e.bytes();
    return n;
}
void reset() {
    std::vector<Entry>().swap(g_ring);
    g_done = 0;
}
bool can(bool redo) { return next(redo) != NULL; }

bool edit(int x, int z, int y, const Clip& k, int flags, const uint8_t* mask, Region::Result* res, std::string* why) {
    Region::Result scratch;
    Region::Result& r = res ? *res : scratch;
    r = Region::Result();
    const Box b = {x, z, y, k.nx, k.nz, k.ny};
    if (!Region::fits(b, why)) return false;
    Box wide = b;   // a door or portal at the edge loses its other half above or below
    wide.y = std::max(0, y - 1);
    wide.ny = std::min(T_HEIGHT, y + k.ny + 1) - wide.y;
    Clip before, after;
    if (!Region::read(wide, &before, Region::EXACT, why)) return false;
    if (!remembers(before, wide, b, k, flags, mask)) {
        if (why) *why = "Too much to undo: try a smaller area";
        return false;
    }
    if (!Region::write(x, z, y, k, flags, mask, &r, why)) return false;
    Entry e;
    e.box = r.changed;
    for (const auto& g : r.signs) grow(e.box, g.rec.x, g.rec.y, g.rec.z);   // one can hang on air
    for (const auto& g : r.cmds) grow(e.box, g.rec.x, g.rec.y, g.rec.z);
    for (const TrailerSign& s : r.newSigns) grow(e.box, s.x, s.y, s.z);
    for (const TrailerCmd& c : r.newCmds) grow(e.box, c.x, c.y, c.z);
    if (!e.box.nx) return true;   // nothing changed
    Region::read(e.box, &after, Region::EXACT, NULL);
    pack(cut(before, wide, e.box), after, &e);
    e.signs = r.signs;
    e.cmds = r.cmds;
    e.newSigns = r.newSigns;
    e.newCmds = r.newCmds;
    g_ring.resize(g_done);
    g_ring.push_back(std::move(e));
    ++g_done;
    trim();
    liftPlayer();
    return true;
}

Did step(bool redo, Outcome* out, std::string* why) {
    Outcome scratch;
    Outcome& o = out ? *out : scratch;
    o = Outcome();
    Entry* e = next(redo);
    if (!e) return NOTHING;
    if (!Region::loaded(e->box)) return AWAY;
    Clip before, after, now;
    if (!unpack(*e, &before, &after)) {
        if (why) *why = "That edit can't be read back";
        return REFUSED;
    }
    const Clip &from = redo ? before : after, &to = redo ? after : before;
    if (!Region::read(e->box, &now, Region::EXACT, why)) return REFUSED;
    const auto same = [](const Clip& a, const Clip& b, int i) {
        return a.types[i] == b.types[i] && a.paints[i] == b.paints[i] && (a.types[i] != TYPE_CUSTOM || Region::sameHost(a.hostAt(i), b.hostAt(i)));
    };
    // A liquid that ran into the gap an edit left, or out of it, is nobody's change.
    const auto above = [&](const Clip& k, int i) {
        if ((i + 1) % k.ny) return (int)k.types[i + 1];
        const int y = e->box.y + k.ny;
        return y < T_HEIGHT ? (int)GBLOCK(e->box.x + i / k.ny / k.nz, e->box.z + i / k.ny % k.nz, y) : 0;
    };
    const auto idle = [&](const Clip& k, int i) { return !k.types[i] || ran(k.types[i], above(k, i)); };
    std::vector<uint8_t> mask(now.cells(), 0);
    bool any = false;
    for (int i = 0; i < (int)mask.size(); ++i) {
        if (same(from, to, i) || same(now, to, i)) continue;
        mask[i] = same(now, from, i) || (idle(now, i) && idle(from, i)) || testClobber;
        any |= mask[i];
        o.kept += !mask[i];
    }
    WorldTrailer* t = World::getWorld->fm->trailer();
    const auto findSign = [t](const TrailerSign& s) {
        const int i = t->findSign(s.pos(), s.a);
        return i >= 0 && !memcmp(&t->sign((size_t)i), &s, sizeof s) ? i : -1;
    };
    const auto findCmd = [t](const TrailerCmd& c) {
        const int i = t->findCmd(c.pos());
        return i >= 0 && !memcmp(&t->cmd((size_t)i), &c, sizeof c) ? i : -1;
    };
    const auto signsHere = present(e->newSigns, findSign);   // before the write takes any: their places count them all
    const auto cmdsHere = present(e->newCmds, findCmd);
    Region::Result r;
    if (any && !Region::write(e->box.x, e->box.z, e->box.y, to, Region::EXACT, mask.data(), &r, why)) { o = Outcome(); return REFUSED; }
    o.cells = r.cells;
    if (any) Region::read(e->box, &now, Region::EXACT, NULL);
    const auto settled = [&](const auto& rec) {
        const int i = cellOf(rec, *e);
        return i >= 0 && now.types[i] == to.types[i] && now.paints[i] == to.paints[i];
    };
    // What the last write put there goes, if its block did: the write took what is on air by now.
    const auto takeBack = [&](const auto& here, auto& gone, auto find) {
        std::vector<int> at;
        for (const auto& g : here) {
            const int i = settled(g.rec) && !testKeepNew ? find(g.rec) : -1;
            if (i < 0) continue;
            at.push_back(i);
            gone.push_back(g);
        }
        std::sort(at.begin(), at.end());
        return at;
    };
    const std::vector<int> signsGo = takeBack(signsHere, r.signs, findSign), cmdsGo = takeBack(cmdsHere, r.cmds, findCmd);
    for (int i : cmdsGo) CmdTool::setRunning(t->cmd((size_t)i).pos(), false);
    t->removeAt(signsGo, cmdsGo);
    o.lost = restore(e->signs, &e->newSigns, settled, [&](size_t at, const TrailerSign& s) { return t->insertSign(at, s); });
    o.lost += restore(e->cmds, &e->newCmds, settled, [&](size_t at, const TrailerCmd& c) {
        return t->cmdCount() < CmdTool::MAX_PER_WORLD ? t->insertCmd(at, c) : WorldTrailer::TR_FULL;
    });
    e->signs = std::move(r.signs);
    e->cmds = std::move(r.cmds);
    redo ? ++g_done : --g_done;
    trim();
    liftPlayer();
    return DONE;
}

bool goThere(bool redo) {
    const Entry* e = next(redo);
    if (!e) return false;
    // The window is centred on a chunk corner: on the one nearest the middle, it holds any box it held before.
    const Box& b = e->box;
    const auto middle = [](int at, int n) { return (at / CHUNK_SIZE + (at + n - 1) / CHUNK_SIZE + 1) / 2 * CHUNK_SIZE; };
    return World::getWorld->terrain->warpToPoint(middle(b.x, b.nx), middle(b.z, b.nz), b.y + b.ny);
}

namespace {

bool g_offered;   // the dialog's side: redo?
void offered(int chosen) {
    if (chosen == 0 && goThere(g_offered)) press(g_offered);
}
std::string count(int n, const char* what) { return strf("%d %s%s", n, what, n == 1 ? "" : "s"); }

}  // namespace

void press(bool redo) {
    Outcome o;
    std::string say;
    switch (step(redo, &o, &say)) {
    case DONE:
        say = redo ? "Redone" : "Undone";
        if (o.kept) say += ". Kept " + count(o.kept, "block") + " changed since";
        if (o.lost) say += ". No room for " + count(o.lost, "sign or command block");
        break;
    case NOTHING:
        say = redo ? "Nothing to redo" : "Nothing to undo";
        break;
    case REFUSED:
        break;
    case AWAY: {
        const Box& b = next(redo)->box;
        const Vector p = World::getWorld->player->pos;
        const int far = (int)hypotf(b.x + b.nx / 2.f - p.x, b.z + b.nz / 2.f - p.z);
        const char* const buttons[] = {"Go there", "Cancel"};
        g_offered = redo;
        GLDialog::show(redo ? "Redo" : "Undo", strf("That edit is %d blocks away. Go there and %s it?", far, redo ? "redo" : "undo").c_str(), buttons, 2, offered);
        return;
    }
    }
    World::getWorld->hud->sb->setStatus(say, 3);
}

}  // namespace RegionUndo
