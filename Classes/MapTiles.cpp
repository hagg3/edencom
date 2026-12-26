#include "MapTiles.h"
#include "EdenWorldStore.h"
#include "FileManager.h"
#include "TerrainChunk.h"
#include "World.h"
#include "port/src/seam/DisplayProfile.h"
#include "port/src/shim/foundation/eden_fs.h"
#include "port/src/shim/foundation/platform_shims.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>

bool isColumnResident(int x, int z);   // TerrainOps.cpp
extern TerrainChunk** chunkTablec;

namespace MapTiles {

using horizon::Cell;

double (*g_clock)() = eden_platform_now_ms;
bool g_keep = false;

namespace {

const int COLUMNS = PIXELS / CHUNK_SIZE;            // chunk columns along a surface's side
const size_t PLANE = (size_t)PIXELS * PIXELS;

int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
uint64_t keyOf(int x, int z) { return (uint64_t)(uint32_t)x << 32 | (uint32_t)z; }

// ---- map.cache: the magic, then records, each a header and a zstd frame. A surface built anew is appended and the newest
// record of a place counts. Whatever does not read ends the file there, and is written over.
const char kMagic[8] = {'E', 'M', 'O', 'D', 'M', 'A', 'P', '1'};
struct RecordHead {
    char mark[4];
    int32_t x, z;
    uint32_t len;
    uint64_t tag;       // of the columns it was made from
    uint32_t crc;       // of the frame
    uint32_t zero;
};
static_assert(sizeof(RecordHead) == 32, "map.cache record header");

class Cache {
public:
    void open(const std::string& path) {
        if (path.empty()) return;
        file_.reset(EdenFile::openUpdate(path));
        if (file_ && scan()) return;
        file_.reset();
        if (!eden_fs_create_empty(path)) return;
        file_.reset(EdenFile::openUpdate(path));
        at_.clear();
        end_ = sizeof kMagic;
        if (file_ && !file_->write(kMagic, sizeof kMagic)) file_.reset();
    }
    bool read(int x, int z, uint64_t tag, std::vector<uint8_t>* raw) {
        const auto it = at_.find(keyOf(x, z));
        if (!file_ || it == at_.end() || it->second.tag != tag) return false;
        frame_.resize(it->second.len);
        return file_->seek(it->second.off) && file_->read(frame_.data(), frame_.size()) == frame_.size() &&
               emod::crc32_of(frame_.data(), frame_.size()) == it->second.crc &&
               codecs_.decode(emod::C_ZSTD, frame_.data(), frame_.size(), raw->size(), raw->data());
    }
    void write(int x, int z, uint64_t tag, const std::vector<uint8_t>& raw) {
        uint8_t codec = 0;
        if (!file_ || !codecs_.encode(emod::C_ZSTD, raw.data(), raw.size(), true, &codec, frame_) || codec != emod::C_ZSTD) return;
        RecordHead h = {{'T', 'I', 'L', 'E'}, x, z, (uint32_t)frame_.size(), tag, emod::crc32_of(frame_.data(), frame_.size()), 0};
        if (!file_->seek(end_) || !file_->write(&h, sizeof h) || !file_->write(frame_.data(), frame_.size())) {
            file_.reset();   // a full disk: the map does without
            return;
        }
        at_[keyOf(x, z)] = Place{end_ + (long long)sizeof h, h.len, h.crc, tag};
        end_ += (long long)(sizeof h + frame_.size());
    }

private:
    struct Place { long long off; uint32_t len, crc; uint64_t tag; };
    bool scan() {   // false = start over: not ours, or mostly records that no longer count
        const long long size = file_->seekEnd();
        char magic[sizeof kMagic];
        if (!file_->seek(0) || file_->read(magic, sizeof magic) != sizeof magic || std::memcmp(magic, kMagic, sizeof magic)) return false;
        end_ = sizeof kMagic;
        RecordHead h;
        while (file_->seek(end_) && file_->read(&h, sizeof h) == sizeof h && !std::memcmp(h.mark, "TILE", 4) && h.len &&
               h.len <= 4 * PLANE && end_ + (long long)sizeof h + h.len <= size) {
            at_[keyOf(h.x, h.z)] = Place{end_ + (long long)sizeof h, h.len, h.crc, h.tag};
            end_ += (long long)sizeof h + h.len;
        }
        long long used = 0;
        for (const auto& p : at_) used += p.second.len;
        return end_ <= 2 * used + (4 << 20);
    }
    std::unique_ptr<EdenFile> file_;
    std::unordered_map<uint64_t, Place> at_;
    long long end_ = 0;
    std::vector<uint8_t> frame_;
    emod::Codecs codecs_;
};

// ---- a surface: 256 x 256 blocks, as planes of tops, types and paints
struct Surface {
    std::vector<uint8_t> raw = std::vector<uint8_t>(3 * PLANE);
    Cell at(size_t i) const { return Cell{raw[i], raw[PLANE + i], raw[2 * PLANE + i]}; }
    void set(size_t i, Cell c) { raw[i] = c.top; raw[PLANE + i] = c.type; raw[2 * PLANE + i] = c.paint; }
};

enum Step { SUMS, READ, KEEP, FILL, COLOUR, READY };   // tag it; its saved columns; into the cache; the rest of it; its colours
struct Job {   // the surface being built, kept between frames
    bool on = false;
    int x = 0, z = 0;                    // in surfaces
    bool saved[COLUMNS * COLUMNS];
    Step step = SUMS;
    int next = 0;                        // the step's first column still to be done
    uint64_t tag = 0;
    void go(Step s) { step = s; next = 0; }
};

struct Held {
    R::Tex tex = 0;
    int level = 0, x = 0, z = 0;         // in tiles of its level
    int todo = 0;                        // surfaces not in yet
    std::vector<uint8_t> in;             // by surface, a row at a time
    std::vector<uint8_t> px;             // until it is complete
    bool dirty = false;
    uint64_t used = 0;
    double span() const { return (double)(PIXELS << level); }
    Rect rect() const { return Rect{x * span(), z * span(), (x + 1) * span(), (z + 1) * span()}; }
};

struct State {
    horizon::DefaultMap map;
    horizon::Generator gen;
    horizon::Palette palette;
    int atlases = 0;                     // how many of the two it has read
    std::vector<uint32_t> colours = std::vector<uint32_t>(1 << 16);   // by type and paint, 0 = not asked for yet
    std::string path;
    Cache cache;
    Job job;
    Surface work;
    bool coarse[COLUMNS * COLUMNS];      // its columns that came from the generator, in 4 x 4 cells
    std::vector<uint8_t> rgba = std::vector<uint8_t>(4 * PLANE);
    std::vector<uint8_t> column = std::vector<uint8_t>((size_t)CHUNKS_PER_COLUMN * emod::BAND);
    std::unordered_map<uint64_t, Held> held;
    uint64_t clock = 0;
    Stats stats;
};
std::unique_ptr<State> S;
const Stats kNone;

FileManager* fm() { return World::getWorld->fm; }
bool resident(int cx, int cz) { return cx >= 0 && cz >= 0 && isColumnResident(cx * CHUNK_SIZE, cz * CHUNK_SIZE); }
// A loaded column in the form of a saved one.
const uint8_t* residentColumn(int cx, int cz) {
    for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy) {
        const TerrainChunk* c = chunkTablec[threeToOne(cx, cy, cz)];
        uint8_t* to = &S->column[(size_t)cy * emod::BAND];
        if (!c) { std::memset(to, 0, emod::BAND); continue; }
        std::memcpy(to, c->pblocks, CHUNK_SIZE3);
        std::memcpy(to + CHUNK_SIZE3, c->pcolors, CHUNK_SIZE3);
    }
    return S->column.data();
}

// ---- colours
// `west`, `north`: the tops beside it, 0 = none; `step`: how many blocks away.
uint32_t colourOf(Cell c, int west, int north, int step) {
    uint8_t out[4] = {58, 62, 68, 255};   // no land
    if (c.top) {
        uint32_t& flat = S->colours[(size_t)c.type << 8 | c.paint];
        if (!flat) {
            uint8_t f[4] = {0, 0, 0, 255};
            S->palette.colour(c.type, c.paint, horizon::FACE_UP, f);
            std::memcpy(&flat, f, 4);
        }
        const float rise = (float)((west ? c.top - west : 0) + (north ? c.top - north : 0)) / step;
        const float slope = 1.0f + 0.07f * std::max(-6.0f, std::min(6.0f, rise));
        const float high = 0.88f + 0.24f * std::max(0.0f, std::min(1.0f, (c.top / (float)T_HEIGHT - 0.125f) / 0.625f));
        uint8_t f[4];
        std::memcpy(f, &flat, 4);
        for (int k = 0; k < 3; ++k) out[k] = (uint8_t)std::min(255.0f, f[k] * slope * high + 0.5f);
    }
    uint32_t v;
    std::memcpy(&v, out, 4);
    return v;
}

// ---- building
bool savedAny(int sx, int sz, bool (&saved)[COLUMNS * COLUMNS]) {
    bool any = false;
    for (int i = 0; i < COLUMNS * COLUMNS; ++i) any |= saved[i] = fm()->hasSavedColumn(sx * COLUMNS + i % COLUMNS, sz * COLUMNS + i / COLUMNS);
    return any;
}
bool residentAny(int sx, int sz) {
    const int x0 = fm()->chunkOffsetX, z0 = fm()->chunkOffsetZ;   // the window, a column wider for good measure
    return (sx + 1) * COLUMNS >= x0 && sx * COLUMNS <= x0 + CHUNKS_PER_SIDE && (sz + 1) * COLUMNS >= z0 && sz * COLUMNS <= z0 + CHUNKS_PER_SIDE;
}

void start(int sx, int sz, bool any) {
    Job& j = S->job;
    j.on = true;
    j.x = sx;
    j.z = sz;
    j.tag = 14695981039346656037ull;
    j.go(any ? SUMS : FILL);
    if (!any) std::fill(S->work.raw.begin(), S->work.raw.end(), 0);
}

void putColumn(int i, const uint8_t* column) {
    const int x0 = i % COLUMNS * CHUNK_SIZE, z0 = i / COLUMNS * CHUNK_SIZE;
    for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
            S->work.set((size_t)(z0 + z) * PIXELS + x0 + x, horizon::surfaceOf(column, CHUNKS_PER_COLUMN, x, z));
}

// What is not saved, and what is loaded over what is.
void fillColumn(int i) {
    const Job& j = S->job;
    const int cx = j.x * COLUMNS + i % COLUMNS, cz = j.z * COLUMNS + i / COLUMNS;
    const bool loaded = resident(cx, cz);
    S->coarse[i] = !loaded && !j.saved[i];
    if (loaded) { putColumn(i, residentColumn(cx, cz)); ++S->stats.loaded; }
    if (!S->coarse[i]) return;
    const horizon::ColumnCells c = S->gen.column(cx, cz);
    for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
            S->work.set((size_t)(i / COLUMNS * CHUNK_SIZE + z) * PIXELS + i % COLUMNS * CHUNK_SIZE + x,
                        c.c[z / horizon::kCellBlocks * horizon::kColumnCells + x / horizon::kCellBlocks]);
}

void colourRow(int row) {   // of columns
    const Surface& w = S->work;
    for (int z = row * CHUNK_SIZE; z < (row + 1) * CHUNK_SIZE; ++z)
        for (int x = 0; x < PIXELS; ++x) {
            const size_t i = (size_t)z * PIXELS + x;
            const int cell = S->coarse[z / CHUNK_SIZE * COLUMNS + x / CHUNK_SIZE] ? horizon::kCellBlocks : 1;   // a cell slopes as one
            const int in = x % cell, down = z % cell;
            const uint32_t v = colourOf(w.at(i), x > in ? w.raw[i - in - 1] : 0, z > down ? w.raw[i - (size_t)(down + 1) * PIXELS] : 0, cell);
            std::memcpy(&S->rgba[4 * i], &v, 4);
        }
}

// The least of the job that can be done at once: a column, a row of them, or the cache's record.
void advance() {
    const int all = COLUMNS * COLUMNS;
    Job& j = S->job;
    switch (j.step) {
    case SUMS:
        for (int end = j.next + COLUMNS; j.next < end; ++j.next) {
            const int i = j.next;
            const uint32_t v = j.saved[i] ? fm()->savedColumnCrc(j.x * COLUMNS + i % COLUMNS, j.z * COLUMNS + i / COLUMNS) : 0;
            j.tag = ((j.tag ^ v) * 1099511628211ull ^ (uint64_t)j.saved[i]) * 1099511628211ull;
        }
        if (j.next < all) return;
        if (S->cache.read(j.x, j.z, j.tag, &S->work.raw)) {
            ++S->stats.fromCache;
            j.go(FILL);
        } else {
            std::fill(S->work.raw.begin(), S->work.raw.end(), 0);
            j.go(READ);
        }
        return;
    case READ:
        while (j.next < all && !j.saved[j.next]) ++j.next;
        if (j.next == all) { j.go(KEEP); return; }
        putColumn(j.next, fm()->readSavedColumn(j.x * COLUMNS + j.next % COLUMNS, j.z * COLUMNS + j.next / COLUMNS));
        ++j.next;
        ++S->stats.columns;
        return;
    case KEEP:
        S->cache.write(j.x, j.z, j.tag, S->work.raw);
        ++S->stats.built;
        j.go(FILL);
        return;
    case FILL:
        fillColumn(j.next++);
        if (j.next == all) j.go(COLOUR);
        return;
    case COLOUR:
        colourRow(j.next++);
        if (j.next == COLUMNS) j.go(READY);
        return;
    case READY: return;
    }
}

// The coloured surface into its place in a tile, each pixel the average of its blocks.
void shrinkInto(Held& t, int sx, int sz) {
    const int n = 1 << t.level, side = PIXELS >> t.level;
    for (int z = 0; z < side; ++z)
        for (int x = 0; x < side; ++x) {
            uint32_t sum[3] = {0, 0, 0};
            for (int v = 0; v < n; ++v)
                for (int u = 0; u < n; ++u)
                    for (int k = 0; k < 3; ++k) sum[k] += S->rgba[4 * ((size_t)(z * n + v) * PIXELS + x * n + u) + k];
            uint8_t* to = &t.px[4 * ((size_t)(sz * side + z) * PIXELS + sx * side + x)];
            for (int k = 0; k < 3; ++k) to[k] = (uint8_t)(sum[k] / (n * n));
            to[3] = 255;
        }
}

// Land nobody has changed, straight from the generator's 4 x 4 cells.
void generateInto(Held& t, int sx, int sz) {
    const int side = PIXELS >> t.level, step = 1 << t.level;
    const int x0 = ((t.x << t.level) + sx) * PIXELS, z0 = ((t.z << t.level) + sz) * PIXELS;
    const int per = std::max(1, horizon::kCellBlocks / step), n = side / per, blocks = per * step;   // pixels a cell, cells
    std::vector<uint8_t> north((size_t)n, 0);
    for (int z = 0; z < n; ++z) {
        int west = 0;
        for (int x = 0; x < n; ++x) {
            const Cell c = S->gen.at(floorDiv(x0 + x * blocks, horizon::kCellBlocks), floorDiv(z0 + z * blocks, horizon::kCellBlocks));
            const uint32_t v = colourOf(c, west, north[(size_t)x], blocks);
            west = north[(size_t)x] = c.top;
            for (int q = 0; q < per; ++q)
                for (int p = 0; p < per; ++p)
                    std::memcpy(&t.px[4 * ((size_t)(sz * side + z * per + q) * PIXELS + sx * side + x * per + p)], &v, 4);
        }
    }
}

uint64_t tileKey(int level, int x, int z) { return (uint64_t)level << 58 | (uint64_t)(x & 0x1fffffff) << 29 | (uint64_t)(z & 0x1fffffff); }
bool meets(const Rect& a, const Rect& b) { return a.x0 < b.x1 && b.x0 < a.x1 && a.z0 < b.z1 && b.z0 < a.z1; }

void drop(std::unordered_map<uint64_t, Held>::iterator it) {
    if (it->second.tex) R::texDestroy(it->second.tex);
    S->held.erase(it);
}

// Makes room, but never of what the view shows.
void trim() {
    const size_t most = eden_device_class() == EDEN_DEVICE_MOBILE_LOW ? 24 : 64;
    while (S->held.size() > most) {
        auto oldest = S->held.end();
        for (auto it = S->held.begin(); it != S->held.end(); ++it)
            if (it->second.used != S->clock && (oldest == S->held.end() || it->second.used < oldest->second.used)) oldest = it;
        if (oldest == S->held.end()) return;
        drop(oldest);
    }
}

Held& tile(int level, int x, int z) {
    Held& t = S->held[tileKey(level, x, z)];
    if (t.in.empty()) {
        t.level = level;
        t.x = x;
        t.z = z;
        t.todo = 1 << 2 * level;
        t.in.assign((size_t)t.todo, 0);
    }
    t.used = S->clock;
    return t;
}

// The tile's missing surface nearest (x, z).
int nearestMissing(const Held& t, double x, double z) {
    const int n = 1 << t.level;
    int best = -1;
    double least = 0;
    for (int i = 0; i < n * n; ++i) {
        if (t.in[(size_t)i]) continue;
        const double dx = (t.x * n + i % n + 0.5) * PIXELS - x, dz = (t.z * n + i / n + 0.5) * PIXELS - z, d = dx * dx + dz * dz;
        if (best < 0 || d < least) { best = i; least = d; }
    }
    return best;
}

// One surface of the tile, or part of it: the clock is asked after every step of one.
void work(Held& t, double x, double z, double deadline) {
    const int n = 1 << t.level;
    Job& j = S->job;
    // A job that is not this tile's was left by a view since gone: it goes on as far as the cache, its columns are read already.
    int i = nearestMissing(t, x, z);
    if (!j.on) {
        const int sx = t.x * n + i % n, sz = t.z * n + i / n;
        const bool any = savedAny(sx, sz, j.saved);
        if (any || residentAny(sx, sz)) start(sx, sz, any);
        else if (t.px.empty()) t.px.assign(4 * PLANE, 0);
        if (!j.on) generateInto(t, i % n, i / n);
    }
    if (j.on) {
        const int in = (j.z - t.z * n) * n + j.x - t.x * n;
        const bool ours = floorDiv(j.x, n) == t.x && floorDiv(j.z, n) == t.z && !t.in[(size_t)in];
        while (j.step != READY) {
            if (!ours && j.step >= FILL) { j.on = false; return; }
            advance();
            if (j.step != READY && g_clock() >= deadline) return;
        }
        j.on = false;
        if (!ours) return;
        i = in;
        if (t.px.empty()) t.px.assign(4 * PLANE, 0);
        shrinkInto(t, i % n, i / n);
    }
    t.in[(size_t)i] = 1;
    --t.todo;
    t.dirty = true;
}

void upload(Held& t) {
    if (!t.tex) {
        R::TexDesc d = {};
        d.w = d.h = PIXELS;
        d.format = R::TF_RGBA8;
        d.linear = t.level > 0;
        d.clampS = d.clampT = true;
        d.label = "map";
        t.tex = R::texCreate(d, t.px.data());
    } else R::texUpdate(t.tex, 0, 0, PIXELS, PIXELS, R::TF_RGBA8, t.px.data());
    t.dirty = false;
    if (!t.todo && !g_keep) std::vector<uint8_t>().swap(t.px);
}

}  // namespace

void open() {
    close();
    S.reset(new State());
    S->gen.open(&S->map);
    const std::string dir = FileManager::worldDirOf(World::getWorld->terrain->world_name);
    if (!dir.empty()) S->path = fm()->documents + "/" + dir + "/map.cache";
    S->cache.open(S->path);
}

void close() {
    if (!S) return;
    while (!S->held.empty()) drop(S->held.begin());
    S.reset();
}

bool isOpen() { return S != nullptr; }

bool update(int level, const Rect& view, double ms) {
    if (!S) return true;
    const double deadline = g_clock() + ms;
    if (S->atlases < 2) { S->palette.build(S->atlases++); return false; }   // a picture to decode: a frame each
    ++S->clock;
    const double span = PIXELS << level, x = (view.x0 + view.x1) / 2, z = (view.z0 + view.z1) / 2;
    std::vector<Held*> todo;
    for (int tz = (int)std::floor(view.z0 / span); tz * span < view.z1; ++tz)
        for (int tx = (int)std::floor(view.x0 / span); tx * span < view.x1; ++tx) {
            Held& t = tile(level, tx, tz);
            if (t.todo) todo.push_back(&t);
        }
    const auto away = [&](const Held* t) {
        const Rect r = t->rect();
        const double dx = std::max(0.0, std::max(r.x0 - x, x - r.x1)), dz = std::max(0.0, std::max(r.z0 - z, z - r.z1));
        return dx * dx + dz * dz;
    };
    std::sort(todo.begin(), todo.end(), [&](const Held* a, const Held* b) { return away(a) < away(b); });
    size_t done = 0;
    while (done < todo.size()) {
        work(*todo[done], x, z, deadline);
        if (!todo[done]->todo) upload(*todo[done++]);
        if (g_clock() >= deadline) break;
    }
    if (done < todo.size() && todo[done]->dirty) upload(*todo[done]);
    trim();
    S->stats.held = (int)S->held.size();
    return done == todo.size();
}

void visible(int level, const Rect& view, std::vector<Tile>* out) {
    out->clear();
    if (!S) return;
    bool gaps = false;
    std::vector<Tile> own;
    for (auto& k : S->held) {
        const Held& t = k.second;
        if (!meets(t.rect(), view)) continue;
        if (t.level != level) { if (t.tex) out->push_back(Tile{t.tex, t.level, t.rect()}); continue; }
        gaps |= t.todo > 0;
        if (t.tex) own.push_back(Tile{t.tex, t.level, t.rect()});
    }
    if (!gaps) out->clear();
    std::sort(out->begin(), out->end(), [](const Tile& a, const Tile& b) { return a.level > b.level; });   // the finest on top
    out->insert(out->end(), own.begin(), own.end());
}

Cell surfaceAt(int x, int z) {
    const int cx = floorDiv(x, CHUNK_SIZE), cz = floorDiv(z, CHUNK_SIZE);
    if (!S) return Cell{0, 0, 0};
    const bool here = resident(cx, cz);
    if (!here && !fm()->hasSavedColumn(cx, cz)) return S->gen.at(floorDiv(x, horizon::kCellBlocks), floorDiv(z, horizon::kCellBlocks));
    return horizon::surfaceOf(here ? residentColumn(cx, cz) : fm()->readSavedColumn(cx, cz), CHUNKS_PER_COLUMN, x - cx * CHUNK_SIZE, z - cz * CHUNK_SIZE);
}

const Stats& stats() { return S ? S->stats : kNone; }
std::string cachePath() { return S ? S->path : std::string(); }

bool pixelAt(int level, int x, int z, uint8_t rgb[3]) {
    if (!S) return false;
    const int bx = floorDiv(x, 1 << level), bz = floorDiv(z, 1 << level), tx = floorDiv(bx, PIXELS), tz = floorDiv(bz, PIXELS);
    const auto it = S->held.find(tileKey(level, tx, tz));
    if (it == S->held.end() || it->second.px.empty()) return false;
    const uint8_t* p = &it->second.px[4 * ((size_t)(bz - tz * PIXELS) * PIXELS + bx - tx * PIXELS)];
    std::memcpy(rgb, p, 3);
    return p[3] == 255;
}

}  // namespace MapTiles
