#include "Prefab.h"
#include "BlockRegistry.h"
#include "BlockTraits.h"
#include "StrUtil.h"
#include "port/src/shim/foundation/eden_fs.h"
#include <algorithm>
#include <ctype.h>
#include <memory>
#include <string.h>
#include <zlib.h>

extern "C" const char* eden_platform_documents_root(void);

namespace Prefab {

bool testAxes = false;

namespace {

const size_t HEADER = 22;          // "EPFAB", version, then width, height, depth and the corner's height
const size_t HOST_MAX = 5 + 128;   // of SMLB
const size_t REST_MAX = 32u << 20, OTHER_MAX = 2u << 20;   // of the sections: small blocks, and all the others
const size_t RECS_MAX = WorldTrailer::MAX_BYTES;
const long long FILE_MAX_BYTES = 64ll << 20;
const int PAINTS = 54;

bool refuse(std::string* why, const std::string& m) { if (why) *why = m; return false; }
const char* const DAMAGED = "This file is damaged";

uint32_t get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
void put32(std::vector<uint8_t>& v, uint32_t n) { for (int i = 0; i < 32; i += 8) v.push_back((uint8_t)(n >> i)); }
void putTag(std::vector<uint8_t>& v, const char* tag, size_t len) { v.insert(v.end(), tag, tag + 4); put32(v, (uint32_t)len); }

// The file's bytes in order, unpacked as they are asked for.
class Source {
public:
    Source(const uint8_t* p, size_t n) : p_(p), left_(n) {
        if (n < 2 || p[0] != 0x1f || p[1] != 0x8b) return;
        zip_ = true;
        z_.next_in = const_cast<Bytef*>(p);
        z_.avail_in = (uInt)n;
        bad_ = inflateInit2(&z_, 16 + MAX_WBITS) != Z_OK;
        open_ = !bad_;
    }
    ~Source() { if (open_) inflateEnd(&z_); }
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    size_t read(uint8_t* to, size_t n) {   // fewer at the end, or where it is damaged
        if (!zip_) {
            n = std::min(n, left_);
            if (n) memcpy(to, p_, n);
            p_ += n;
            left_ -= n;
            return n;
        }
        if (bad_ || end_ || !n) return 0;
        z_.next_out = to;
        z_.avail_out = (uInt)n;
        while (z_.avail_out && !end_ && !bad_) {
            const int r = inflate(&z_, Z_NO_FLUSH);
            end_ = r == Z_STREAM_END;
            bad_ = !end_ && r != Z_OK;   // cut short is Z_BUF_ERROR
        }
        return n - z_.avail_out;
    }
    bool bad() const { return bad_; }
private:
    const uint8_t* p_;
    size_t left_;
    z_stream z_ = {};
    bool zip_ = false, open_ = false, end_ = false, bad_ = false;
};

bool header(Source& s, int size[3], int* version, std::string* why) {   // x, z, y
    uint8_t h[HEADER];
    if (s.read(h, HEADER) != HEADER || memcmp(h, "EPFAB", 5)) return refuse(why, "Not a prefab file");
    *version = h[5];
    if (*version != 1 && *version != 2) return refuse(why, "Made by a newer version");
    const long long most = Region::maxCells();
    long long cells = 1;
    for (int i = 0; i < 3; ++i) {
        size[i] = (int32_t)get32(h + 6 + 4 * i);
        if (size[i] <= 0) return refuse(why, DAMAGED);
        if (size[i] > T_SIZE_MAX) return refuse(why, strf("Too long: over %d blocks", T_SIZE_MAX));   // no loaded area could hold it
        if (size[i] > most || (cells *= size[i]) > most) return refuse(why, strf("Too big: over %d blocks", (int)most));
    }
    return true;
}

// The file runs along x, then z, then up.
int fileIndex(const Region::Clip& k, int at) {
    if (testAxes) return at;
    const int y = at % k.ny, z = at / k.ny % k.nz, x = at / k.ny / k.nz;
    return (y * k.nz + z) * k.nx + x;
}
int clipIndex(const Region::Clip& k, int i) { return testAxes ? i : k.at(i % k.nx, i / k.nx % k.nz, i / k.nx / k.nz); }

bool readHosts(const uint8_t* p, size_t n, Region::Clip* k) {
    if (n < 4) return false;
    const uint32_t count = get32(p);
    const uint8_t* const end = p + n;
    p += 4;
    long long last = -1;
    for (uint32_t i = 0; i < count; ++i) {
        if (end - p < 5) return false;
        const uint32_t at = get32(p);
        Region::Clip::Host h = {};
        h.h.n = p[4];
        p += 5;
        if (at >= k->cells() || (long long)at <= last || (h.h.n != 2 && h.h.n != 4) || end - p < 2 * h.h.count()) return false;
        last = at;
        memcpy(h.h.cells, p, (size_t)2 * h.h.count());
        p += 2 * h.h.count();
        h.at = clipIndex(*k, (int)at);
        k->hosts.push_back(h);
    }
    std::sort(k->hosts.begin(), k->hosts.end(), [](const Region::Clip::Host& a, const Region::Clip::Host& b) { return a.at < b.at; });
    return p == end;
}

// RECS: a bare CMB1 and SGN1 section, each `magic, u32 1, u32 count` and its records, their places counted from the box's
// corner. One that is empty is left out.
template <class Rec> void putRecords(std::vector<uint8_t>& v, const char* magic, const Region::Clip& k, const std::vector<Region::Hung<Rec>>& from) {
    if (from.empty()) return;
    std::vector<Rec> recs;
    for (const Region::Hung<Rec>& h : from) {
        recs.push_back(h.rec);
        Rec& r = recs.back();
        r.x = h.at / k.ny / k.nz; r.y = h.at / k.ny % k.nz; r.z = h.at % k.ny;
    }
    std::stable_sort(recs.begin(), recs.end(), [](const Rec& a, const Rec& b) {   // as VuencEdit has them
        return a.y != b.y ? a.y < b.y : a.x != b.x ? a.x < b.x : a.z < b.z;
    });
    v.insert(v.end(), magic, magic + 4);
    put32(v, 1);
    put32(v, (uint32_t)recs.size());
    const uint8_t* p = (const uint8_t*)recs.data();
    v.insert(v.end(), p, p + recs.size() * sizeof(Rec));
}
template <class Rec> bool getRecords(const uint8_t* p, size_t count, const Region::Clip& k, std::vector<Region::Hung<Rec>>* to) {
    for (size_t i = 0; i < count; ++i) {
        Rec r;
        memcpy(&r, p + i * sizeof r, sizeof r);
        if (r.x < 0 || r.y < 0 || r.z < 0 || r.x >= k.nx || r.y >= k.nz || r.z >= k.ny) return false;
        const int at = k.at(r.x, r.y, r.z);
        r.x = r.y = r.z = 0;
        ((char*)&r)[sizeof r - 1] = 0;   // the text or script comes last, and ends
        to->push_back({at, r});
    }
    std::stable_sort(to->begin(), to->end(), [](const Region::Hung<Rec>& a, const Region::Hung<Rec>& b) { return a.at < b.at; });
    return true;
}
bool readRecords(const uint8_t* p, size_t n, Region::Clip* k) {
    bool signs = false, cmds = false;
    if (n > RECS_MAX) return false;
    while (n) {
        if (n < 12) return false;
        const bool sign = !memcmp(p, "SGN1", 4), cmd = !memcmp(p, "CMB1", 4);
        const size_t count = get32(p + 8), size = sign ? sizeof(TrailerSign) : sizeof(TrailerCmd);
        if (!(sign || cmd) || (sign ? signs : cmds) || count > (n - 12) / size) return false;
        if (!(sign ? getRecords(p + 12, count, *k, &k->signs) : getRecords(p + 12, count, *k, &k->cmds))) return false;
        (sign ? signs : cmds) = true;
        p += 12 + count * size;
        n -= 12 + count * size;
    }
    return true;
}

bool hasEnding(const std::string& f) {
    static const char kEnd[] = ".epfab";
    if (f.size() <= 6 || f[0] == '.') return false;
    for (int i = 0; i < 6; ++i) if (tolower((unsigned char)f[f.size() - 6 + i]) != kEnd[i]) return false;
    return true;
}
std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}
std::string nameOf(const std::string& file) { return file.substr(0, file.size() - 6); }
std::string pathOf(const std::string& file) { return dir() + "/" + file; }
std::vector<std::string> files() {
    std::vector<std::string> v;
    for (const std::string& f : eden_fs_list(dir())) if (hasEnding(f) && !eden_fs_is_dir(pathOf(f))) v.push_back(f);
    return v;
}
bool readFile(const std::string& file, size_t most, std::vector<uint8_t>* out) {
    std::unique_ptr<EdenFile> f(EdenFile::openRead(pathOf(file)));
    if (!f) return false;
    *out = f->read(most);
    return true;
}

}  // namespace

int stock(Region::Clip* k) {
    uint8_t type[256], cell[256];
    int paint[256];                    // -1 = its own
    for (int t = 0; t < 256; ++t) { type[t] = (uint8_t)(t < BlockRegistry::FIRST_LOCAL ? t : TYPE_STONE); paint[t] = -1; }
    for (const Region::LocalName& l : k->names) {
        type[l.id] = l.standType < BlockRegistry::FIRST_LOCAL && l.standType != TYPE_BEDROCK ? l.standType : (uint8_t)TYPE_STONE;
        paint[l.id] = l.standPaint;
    }
    for (int t = 0; t < 256; ++t) cell[t] = !t || trait_smallCellAllowed(type[t]) ? type[t] : (uint8_t)TYPE_STONE;
    int changed = 0;
    const auto fix = [&](uint8_t& t, uint8_t& p, const uint8_t* to) {
        changed += to[t] != t;
        if (paint[t] >= 0) p = (uint8_t)paint[t];
        t = to[t];
        if (!t || p > PAINTS) p = 0;
    };
    for (size_t i = 0; i < k->cells(); ++i) fix(k->types[i], k->paints[i], type);
    std::vector<Region::Clip::Host> keep;
    for (Region::Clip::Host& h : k->hosts) {
        for (int c = h.h.count(), i = 0; i < c; ++i) fix(h.h.cells[i], h.h.cells[c + i], cell);
        int whole, colour;             // different blocks can have one stand-in
        if (!sh_canonical(h.h, &whole, &colour)) { keep.push_back(h); continue; }
        k->types[h.at] = (uint8_t)whole;
        k->paints[h.at] = (uint8_t)colour;
    }
    k->hosts.swap(keep);
    k->names.clear();
    return changed;
}

std::vector<uint8_t> encode(const Region::Clip& k, const Origin& at) {
    const size_t n = k.cells();
    std::vector<uint8_t> v;
    v.reserve(HEADER + 2 * n + k.columns.size() / 8 + 64 + k.hosts.size() * HOST_MAX);
    for (char c : {'E', 'P', 'F', 'A', 'B', k.columns.empty() ? '\1' : '\2'}) v.push_back((uint8_t)c);
    for (int s : {k.nx, k.nz, k.ny, at.y}) put32(v, (uint32_t)s);
    v.resize(HEADER + 2 * n);
    for (size_t i = 0; i < n; ++i) {
        if (k.types[i] == TYPE_CUSTOM) continue;   // air there: what doesn't know SMLB leaves a gap
        const size_t f = HEADER + (size_t)fileIndex(k, (int)i);
        v[f] = k.types[i];
        v[f + n] = k.paints[i];
    }
    if (!k.columns.empty()) {
        v.push_back(1);
        const size_t bits = v.size();
        v.resize(bits + (k.columns.size() + 7) / 8);
        for (int x = 0; x < k.nx; ++x)
            for (int z = 0; z < k.nz; ++z) if (k.has(x, z)) v[bits + (z * k.nx + x) / 8] |= 1 << (z * k.nx + x) % 8;
    }
    putTag(v, "ORGN", 21);
    for (int s : {at.x, at.z, at.y}) put32(v, (uint32_t)s);
    v.push_back(at.source);
    put32(v, (uint32_t)at.trip);
    put32(v, (uint32_t)(at.trip >> 32));
    if (!k.hosts.empty()) {
        std::vector<std::pair<int, const SmallHost*>> hosts;
        size_t len = 4;
        for (const Region::Clip::Host& h : k.hosts) { hosts.push_back({fileIndex(k, h.at), &h.h}); len += 5 + 2 * h.h.count(); }
        std::sort(hosts.begin(), hosts.end());
        putTag(v, "SMLB", len);
        put32(v, (uint32_t)hosts.size());
        for (const auto& h : hosts) {
            put32(v, (uint32_t)h.first);
            v.push_back(h.second->n);
            v.insert(v.end(), h.second->cells, h.second->cells + 2 * h.second->count());
        }
    }
    std::vector<uint8_t> recs;
    putRecords(recs, "CMB1", k, k.cmds);
    putRecords(recs, "SGN1", k, k.signs);
    if (recs.empty()) return v;
    putTag(v, "RECS", recs.size());
    v.insert(v.end(), recs.begin(), recs.end());
    return v;
}

std::vector<uint8_t> pack(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> out;
    z_stream z = {};
    if (deflateInit2(&z, 6, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) return raw;   // unpacked is a prefab too
    out.resize(deflateBound(&z, (uLong)raw.size()));
    z.next_in = const_cast<Bytef*>(raw.data());
    z.avail_in = (uInt)raw.size();
    z.next_out = out.data();
    z.avail_out = (uInt)out.size();
    const bool ok = deflate(&z, Z_FINISH) == Z_STREAM_END;
    out.resize(z.total_out);
    deflateEnd(&z);
    return ok ? out : raw;
}

bool measure(const uint8_t* data, size_t n, int* nx, int* nz, int* ny, std::string* why) {
    Source s(data, n);
    int size[3], version;
    if (!header(s, size, &version, why)) return false;
    *nx = size[0]; *nz = size[1]; *ny = size[2];
    return true;
}

bool decode(const uint8_t* data, size_t n, Loaded* out, std::string* why) {
    *out = Loaded();
    Source s(data, n);
    int size[3], version;
    if (!header(s, size, &version, why)) return false;
    Region::Clip& k = out->clip;
    k.size(size[0], size[1], size[2]);
    const size_t cells = k.cells();
    std::vector<uint8_t> body(2 * cells);
    if (s.read(body.data(), body.size()) != body.size()) return refuse(why, DAMAGED);
    for (size_t i = 0; i < cells; ++i) {
        const int at = clipIndex(k, (int)i);
        k.types[at] = body[i];
        k.paints[at] = body[cells + i];
    }
    std::vector<uint8_t>().swap(body);

    const size_t area = (size_t)k.nx * k.nz, bits = (area + 7) / 8;
    const size_t most = 1 + bits + OTHER_MAX + std::min(cells * HOST_MAX, REST_MAX);
    std::vector<uint8_t> rest;
    for (size_t got = 1; got && rest.size() < most;) {
        const size_t was = rest.size();
        rest.resize(std::min(was + 65536, most));
        got = s.read(&rest[was], rest.size() - was);
        rest.resize(was + got);
    }
    if (s.bad()) return refuse(why, DAMAGED);

    size_t p = 0;
    if (version == 2) {   // one that is no shape at all is a whole box, as VuencEdit has it
        if (rest.empty() || rest[0] > 1 || (rest[0] && rest.size() < 1 + bits)) rest.clear();
        else if (rest[0]) {
            k.columns.resize(area);
            for (int x = 0; x < k.nx; ++x)
                for (int z = 0; z < k.nz; ++z) k.columns[x * k.nz + z] = rest[1 + (z * k.nx + x) / 8] >> (z * k.nx + x) % 8 & 1;
            p = 1 + bits;
        } else p = 1;
    }
    bool small = false, records = false;
    while (rest.size() - p >= 8) {
        const uint8_t* tag = &rest[p];
        const size_t len = get32(tag + 4), room = rest.size() - p - 8;
        const bool cut = len > room;
        if (!memcmp(tag, "SMLB", 4) && !small) {
            if (cut || !readHosts(tag + 8, len, &k)) return refuse(why, "Its small blocks are damaged");
            small = true;
        }
        if (!memcmp(tag, "RECS", 4) && !records) {
            records = true;
            if (cut || !readRecords(tag + 8, len, &k)) {   // the blocks are good without them
                out->badRecords = true;
                k.signs.clear();
                k.cmds.clear();
            }
        }
        if (cut) break;   // the blocks are all there
        if (!memcmp(tag, "ORGN", 4) && len >= 21 && !out->hasOrigin) {
            const uint8_t* o = tag + 8;
            out->origin = {(int)get32(o), (int)get32(o + 4), (int)get32(o + 8), o[12], get32(o + 13) | (uint64_t)get32(o + 17) << 32};
            out->hasOrigin = true;
        }
        p += 8 + len;
    }
    for (const Region::Clip::Host& h : k.hosts) { k.types[h.at] = TYPE_CUSTOM; k.paints[h.at] = 0; }
    if (!k.columns.empty()) {   // outside the shape there is nothing, whatever the file says
        const auto outside = [&](int at) { return !k.columns[at / k.ny]; };
        for (int i = 0; i < (int)cells; ++i) if (outside(i)) k.types[i] = k.paints[i] = 0;
        k.hosts.erase(std::remove_if(k.hosts.begin(), k.hosts.end(), [&](const Region::Clip::Host& h) { return outside(h.at); }), k.hosts.end());
    }
    out->standIns = stock(&k);
    Region::tidy(k);
    return true;
}

std::string dir() { return std::string(eden_platform_documents_root()) + "/Prefabs"; }

std::vector<Entry> list() {
    eden_fs_make_dirs(dir());
    std::vector<Entry> v;
    for (const std::string& f : files()) {
        Entry e;
        e.file = f;
        e.name = nameOf(f);
        std::vector<uint8_t> head;
        if (!readFile(f, 4096, &head)) e.why = "It can't be opened";
        else measure(head.data(), head.size(), &e.nx, &e.nz, &e.ny, &e.why);
        v.push_back(e);
    }
    std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) {
        const std::string x = lower(a.name), y = lower(b.name);
        return x != y ? x < y : a.name < b.name;
    });
    return v;
}

std::string cleanName(const std::string& typed) {
    std::string s;
    for (unsigned char c : typed) if (c >= 32 && c != 127 && !strchr("/\\:*?\"<>|", c)) s += (char)c;
    const auto trim = [&] {
        while (!s.empty() && (s[0] == '.' || s[0] == ' ')) s.erase(0, 1);
        while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    };
    trim();
    if (s.size() > 60) {
        size_t n = 60;
        while (n && ((unsigned char)s[n] & 0xc0) == 0x80) --n;   // not half a letter
        s.resize(n);
        trim();
    }
    const std::string stem = lower(s.substr(0, s.find('.')));   // Windows keeps these for itself, with any ending
    const bool port = stem.size() == 4 && (!stem.compare(0, 3, "com") || !stem.compare(0, 3, "lpt")) && stem[3] >= '0' && stem[3] <= '9';
    if (port || stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") s = "_" + s;
    return s;
}

bool taken(const std::string& name, std::string* as) {
    for (const std::string& f : files()) {
        if (lower(nameOf(f)) != lower(name)) continue;
        if (as) *as = nameOf(f);
        return true;
    }
    return false;
}
std::string freeName() {
    for (int i = 1;; ++i) if (!taken(strf("Prefab %d", i))) return strf("Prefab %d", i);
}

bool save(const std::string& name, const Region::Clip& k, const Origin& at, std::string* why) {
    std::string file = name + ".epfab";
    for (const std::string& f : files()) if (lower(nameOf(f)) == lower(name)) file = f;
    const std::vector<uint8_t> v = pack(encode(k, at));
    if (!eden_fs_make_dirs(dir()) || !eden_fs_write_atomic(pathOf(file), v.data(), v.size())) return refuse(why, "The file can't be written. Is the disk full?");
    return true;
}

bool load(const std::string& file, Loaded* out, std::string* why) {
    const long long size = eden_fs_size(pathOf(file));
    if (size > FILE_MAX_BYTES) return refuse(why, "The file is too big");
    std::vector<uint8_t> v;
    if (size < 0 || !readFile(file, (size_t)size, &v)) return refuse(why, "It can't be opened");
    return decode(v.data(), v.size(), out, why);
}

bool rename(const std::string& file, const std::string& name, std::string* why) {
    const std::string to = name + ".epfab";
    if (to == file) return true;
    const bool same = lower(name) == lower(nameOf(file));   // only the case, or its ending's
    if (!same && taken(name)) return refuse(why, "There is already a prefab called " + name);
    const std::vector<std::string> all = files();
    if (same && std::find(all.begin(), all.end(), to) != all.end()) return refuse(why, "There is already a prefab called " + name);
    // Where the two names are one file, it goes by a third: nothing here may ever write over a prefab.
    const std::string from = pathOf(file), by = same ? pathOf("." + to + ".renaming") : from;
    if (same && !eden_fs_move_new(from, by)) return refuse(why, "The file can't be renamed");
    if (eden_fs_move_new(by, pathOf(to))) return true;
    if (same) eden_fs_move_new(by, from);
    return refuse(why, "The file can't be renamed");
}

bool remove(const std::string& file) { return hasEnding(file) && eden_fs_remove(pathOf(file)); }

}  // namespace Prefab
