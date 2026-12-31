//
//  ContentPack.cpp
//  Emod — K.2-3. See ContentPack.h and docs/content-packs.md.
//
//  The validator below is the only one (`--pack-selftest` reads the fixture set, `--check-pack` is the modder's CLI).
//
#include "ContentPack.h"
#include "BlockRegistry.h"
#include "BlockTraits.h"
#include "Constants.h"
#include "Globals.h"
#include "GLWidgets.h"
#include "Hud.h"
#include "Json.h"
#include "ModScript.h"
#include "Shadow.h"
#include "Resources.h"
#include "EdenWorldStore.h"
#include "eden_fs.h"
#include "eden_image.h"

#include <algorithm>
#include <functional>
#include <ctype.h>
#include <map>
#include <set>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <tuple>

namespace ContentPack {

enum { STOCK_IDS = STOCK_BLOCK_MAX + 1, BLOCKS_MAX = 512 };

struct Stock {
    BlockRow rows[STOCK_IDS];   // every per-type table's stock row (BLOCK_TABLES, Globals.h)
    std::string names[STOCK_IDS];
    std::vector<std::pair<std::string, int>> aliases;
    std::vector<int> pages[2];
    uint8_t twin[ATLAS_TILES], particleArt[ATLAS_TILES];
    std::vector<BlockSoundSet> sets;
    std::map<std::string, std::pair<int, int>> tileNames;   // K.2-4: eden: tiles for mod packs' faces
    Stock() {
        memset(rows, 0, sizeof rows); memset(twin, 0, sizeof twin); memset(particleArt, 0, sizeof particleArt);
    }
};

namespace {

// ---- The vocabulary (docs/content-packs.md).
struct NameBits { const char* name; int bits; };
// "solid" is the absence of IS_NOTSOLID, "paint_art" sets every blockPaintArt site.
const NameBits kTraits[] = {
    {"solid", 0}, {"hard", IS_HARD}, {"flammable", IS_FLAMMABLE}, {"transparent", IS_ATLAS2},
    {"climbable", IS_CLIMB}, {"bouncy", IS_BOUNCY}, {"slippery", IS_SLIPPERY}, {"blastproof", IS_BLASTPROOF},
    {"unbreakable", IS_UNBREAKABLE}, {"no_shadow", IS_NOSHADOW}, {"paint_art", 0}, {"usable", IS_USABLE},
};
// Bits that are kinds: the stock pack only (D7).
const NameBits kFlags[] = {
    {"ramp", IS_RAMP}, {"side", IS_SIDE}, {"ramp_or_side", IS_RAMPORSIDE}, {"liquid", IS_LIQUID},
    {"water", IS_WATER}, {"lava", IS_LAVA}, {"colored_special", IS_COLOREDSPECIAL}, {"grass", IS_GRASS},
    {"ice", IS_ICE}, {"object", IS_OBJECT}, {"door", IS_DOOR}, {"portal", IS_PORTAL}, {"block_tnt", IS_BLOCKTNT},
};
const char* const kKinds[] = {"cube", "air", "grass", "tnt", "liquid", "ramp", "side", "firework", "door", "object",
                              "lightbox", "portal", "custom", "block_tnt", "bt"};
const char* const kSites[] = {"chunk", "batch", "cursor", "icon", "picker", "particle"};   // ART_* bit order
const char* const kTntGroups[] = {"other", "dirt", "stone", "glass"};                      // TRAIT_TNT_*
// Resources.h SOUND_TYPES a sound set may name: the enum's name minus S_, lowercased.
const NameBits kSounds[] = {
    {"land_soft", S_LAND_SOFT}, {"land_hard", S_LAND_HARD}, {"build_wood", S_BUILD_WOOD},
    {"build_water", S_BUILD_WATER}, {"build_stone", S_BUILD_STONE}, {"build_leaves", S_BUILD_LEAVES},
    {"build_lava", S_BUILD_LAVA}, {"build_glass", S_BUILD_GLASS}, {"build_dirt", S_BUILD_DIRT},
    {"build_generic", S_BUILD_GENERIC}, {"break_wood", S_BREAK_WOOD}, {"break_water", S_BREAK_WATER},
    {"break_stone", S_BREAK_STONE}, {"break_leaves", S_BREAK_LEAVES}, {"break_lava", S_BREAK_LAVA},
    {"break_dirt", S_BREAK_DIRT}, {"footsteps_hard", S_FOOTSTEPS_HARD}, {"footsteps_soft", S_FOOTSTEPS_SOFT},
    {"break_glass", S_BREAK_GLASS}, {"break_generic", S_BREAK_GENERIC}, {"build_metal", S_BUILD_METAL},
    {"build_light", S_BUILD_LIGHT}, {"metal_destroy", S_METAL_DESTROY},
};
const char* const kTopKeys[] = {"format", "id", "name", "version", "tiles", "sound_sets", "blocks", "aliases", "picker_pages"};
const char* const kTileKeys[] = {"atlas", "index", "unpainted", "particle_art"};
const char* const kSetKeys[] = {"build", "break", "land", "step", "tnt"};
const char* const kBlockKeys[] = {"id", "stock_id", "kind", "traits", "flags", "faces", "color", "sounds",
                                  "paint_art_sites", "bt", "tnt_map"};
const char* const kReservedIds[] = {"eden", "emod"};   // no mod may take these
const char* const kFaceKeys[] = {"front", "back", "left", "right", "bottom", "top"};   // blockTypeFaces 0..5
const int kPageCells[2] = {NUM_DISPLAY_BLOCKS, NUM_PICKER_PAGE2_CELLS};

template <size_t N>
int indexOf(const char* const (&list)[N], const std::string& s) {
    for (size_t i = 0; i < N; ++i) if (s == list[i]) return (int)i;
    return -1;
}
template <size_t N>
const NameBits* findBits(const NameBits (&list)[N], const std::string& s) {
    for (size_t i = 0; i < N; ++i) if (s == list[i].name) return &list[i];
    return NULL;
}

bool nameOk(const std::string& s, size_t maxLen, bool slash) {
    if (s.empty() || s.size() > maxLen) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || (slash && c == '/'))) return false;
    return true;
}
bool localOk(const std::string& s) { return nameOk(s, 24, false); }    // pack ids, tiles, sound sets, aliases
bool blockIdOk(const std::string& s) { return nameOk(s, 48, true); }  // the path half of a K.1 D15 name

const char* textOr(const Json::Value& v) { return v.isString() ? v.str.c_str() : "?"; }

struct Errors {
    const char* label;
    std::vector<std::string>* out;
    void operator()(size_t off, const char* fmt, ...) __attribute__((format(printf, 3, 4))) {
        va_list ap, ap2;
        va_start(ap, fmt);
        va_copy(ap2, ap);
        const int n = vsnprintf(NULL, 0, fmt, ap);
        va_end(ap);
        std::string msg(n > 0 ? (size_t)n : 0, '\0');
        if (n > 0) vsnprintf(&msg[0], (size_t)n + 1, fmt, ap2);
        va_end(ap2);
        char head[64];
        snprintf(head, sizeof head, "%s@%zu: ", label, off);
        out->push_back(head + msg);
    }
    size_t count() const { return out->size(); }
};

int64_t intIn(const Json::Value* v, int64_t lo, int64_t hi, bool* ok) {
    int64_t x = 0;
    *ok = v && v->asInt(&x, lo, hi);
    return x;
}

struct Tile { int atlas, index; const Json::Value* v; };

// ---- What both packs share: the header, named entries and block fields with one rule (stock-only and mod-only
// fields stay with their compiler).

// "traits": kTraits names into info (which starts IS_NOTSOLID; "solid" clears it) and art ("paint_art"
// = every site); `seen` keeps the names for the checks after. "usable" is a mod-block trait.
void parseTraits(const Json::Value* tr, const char* ctx, Errors& err, bool stock, int* info, int* art,
                 std::set<std::string>* seen) {
    if (!tr) return;
    if (!tr->isArray()) { err(tr->offset, "%s\"traits\" must be an array of names", ctx); return; }
    for (const Json::Value& t : tr->arr) {
        const NameBits* nb = t.isString() ? findBits(kTraits, t.str) : NULL;
        if (!nb) err(t.offset, "%sunknown trait \"%s\"", ctx, textOr(t));
        else if (!seen->insert(t.str).second) err(t.offset, "%strait \"%s\" listed twice", ctx, t.str.c_str());
        else if (stock && t.str == "usable") err(t.offset, "%strait \"usable\" is for mod blocks only", ctx);
        else if (t.str == "solid") *info &= ~IS_NOTSOLID;
        else if (t.str == "paint_art") *art = ART_ALL;
        else *info |= nb->bits;
    }
}

struct FaceSlot { const char* key; int first, count; };   // faces[first..first+count) take key's tile
// "faces" is {"all"}, {"sides","top","bottom"} or the six kFaceKeys; anything else is a line and no slots.
std::vector<FaceSlot> faceSlots(const Json::Value& fv, const char* ctx, Errors& err) {
    std::vector<std::string> keys;
    if (fv.isObject()) for (const auto& k : fv.obj) keys.push_back(k.first);
    std::sort(keys.begin(), keys.end());
    std::vector<std::string> six(kFaceKeys, kFaceKeys + 6);
    std::sort(six.begin(), six.end());
    std::vector<FaceSlot> slots;
    if (fv.isObject() && keys == std::vector<std::string>{"all"}) slots = {{"all", 0, 6}};
    else if (fv.isObject() && keys == std::vector<std::string>{"bottom", "sides", "top"})
        slots = {{"sides", 0, 4}, {"bottom", 4, 1}, {"top", 5, 1}};
    else if (fv.isObject() && keys == six)
        for (int i = 0; i < 6; ++i) slots.push_back({kFaceKeys[i], i, 1});
    else
        err(fv.offset, "%s\"faces\" must be {\"all\"}, {\"sides\",\"top\",\"bottom\"} or the six "
                       "\"front\",\"back\",\"left\",\"right\",\"bottom\",\"top\"", ctx);
    return slots;
}

// "color" (required): [r, g, b], each 0..255. False, black and a line otherwise.
bool parseColor(const Json::Value& b, const char* ctx, Errors& err, uint8_t rgb[3]) {
    const Json::Value* cv = b.get("color");
    if (!cv) { err(b.offset, "%smissing \"color\"", ctx); return false; }
    bool good = cv->isArray() && cv->arr.size() == 3, ok = false;
    for (int i = 0; good && i < 3; ++i) { rgb[i] = (uint8_t)intIn(&cv->arr[i], 0, 255, &ok); good = ok; }
    if (!good) { err(cv->offset, "%s\"color\" must be [r, g, b] with each 0..255", ctx); rgb[0] = rgb[1] = rgb[2] = 0; }
    return good;
}

// "faces": each slot's tile through find(name, &face, &tileAtlas), which is false for an unknown tile. The
// tile must be in the atlas the block draws from. A face with an error keeps its value.
template <class Face, class Find>
void parseFaces(const Json::Value& fv, const char* ctx, int atlas, Errors& err, Face (&faces)[6], Find find) {
    for (const FaceSlot& w : faceSlots(fv, ctx, err)) {
        const Json::Value* v = fv.get(w.key);
        Face face;
        int tileAtlas = atlas;
        if (!v->isString() || !find(v->str, &face, &tileAtlas)) { err(v->offset, "%sunknown tile \"%s\"", ctx, textOr(*v)); continue; }
        if (tileAtlas != atlas) {
            err(v->offset, "%stile \"%s\" is in atlas %d but the block draws from atlas %d", ctx, v->str.c_str(), tileAtlas, atlas);
            continue;
        }
        for (int i = w.first; i < w.first + w.count; ++i) faces[i] = face;
    }
}

// The file's bytes, read until they are over `cap` (the caller refuses that by the size). False: missing or unreadable.
bool readCapped(const std::string& path, size_t cap, std::string* out) {
    out->clear();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[65536];
    size_t n;
    while (out->size() <= cap && (n = fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
    const bool ok = !ferror(f);
    fclose(f);
    return ok;
}

// Where an error about `owner`'s field points: the field, or the owner when it is missing.
size_t offsetOf(const Json::Value* field, const Json::Value& owner) { return field ? field->offset : owner.offset; }

bool parseRoot(const char* data, size_t len, Errors& err, Json::Value* root) {
    Json::Error je;
    if (!Json::parse(data, len, root, &je)) { err(je.offset, "JSON: %s", je.message.c_str()); return false; }
    if (!root->isObject()) { err(root->offset, "pack.json must be an object"); return false; }
    return true;
}

// True and a line when the member's key is not in `keys`: an error in the stock pack, a warning in a mod.
template <size_t N>
bool unknownKey(const Json::Member& m, const char* const (&keys)[N], const char* ctx, bool stock, Errors& err) {
    if (indexOf(keys, m.first) >= 0) return false;
    if (stock) err(m.second.offset, "%sunknown key \"%s\"", ctx, m.first.c_str());
    else err(m.second.offset, "warning: %sunknown key \"%s\" (ignored)", ctx, m.first.c_str());
    return true;
}

// "format", "id", "name", "version". `pk` takes a mod's; NULL checks the stock pack's rules.
void parseHeader(const Json::Value& root, Errors& err, ModPack* pk) {
    bool ok;
    const Json::Value* fmt = root.get("format");
    if (!fmt) err(root.offset, "missing \"format\"");
    else { intIn(fmt, 1, 1, &ok); if (!ok) err(fmt->offset, "\"format\" must be 1 (this build reads format 1)"); }
    const Json::Value* pid = root.get("id");
    if (!pid) err(root.offset, "missing \"id\"");
    else if (!pid->isString() || !localOk(pid->str)) err(pid->offset, "\"id\" must match [a-z0-9_]{1,24}");
    else if (!pk && pid->str != "eden") err(pid->offset, "the stock pack's \"id\" must be \"eden\"");
    else if (pk && indexOf(kReservedIds, pid->str) >= 0) err(pid->offset, "the id \"%s\" is reserved", pid->str.c_str());
    else if (pk) pk->id = pid->str;
    for (const char* k : {"name", "version"}) {
        const Json::Value* v = root.get(k);
        if (v && !v->isString()) err(v->offset, "\"%s\" must be a string", k);
        else if (v && pk) (k[0] == 'n' ? pk->name : pk->version) = v->str;
    }
}

// The key of a named entry (`what`: a tile, sound set, icon or alias).
bool entryNameOk(const char* what, const Json::Member& m, Errors& err) {
    if (localOk(m.first)) return true;
    err(m.second.offset, "%s \"%s\": the name must match [a-z0-9_]{1,24}", what, m.first.c_str());
    return false;
}
bool namedObjectOk(const char* what, const Json::Member& m, Errors& err) {
    if (!entryNameOk(what, m, err)) return false;
    if (m.second.isObject()) return true;
    err(m.second.offset, "%s \"%s\": must be an object", what, m.first.c_str());
    return false;
}

bool blockListOk(const Json::Value& bv, Errors& err) {
    if (!bv.isArray()) err(bv.offset, "\"blocks\" must be an array");
    else if (bv.arr.size() > BLOCKS_MAX) err(bv.offset, "\"blocks\" has %zu blocks (at most %d)", bv.arr.size(), (int)BLOCKS_MAX);
    else return true;
    return false;
}

// Entry n of "blocks": its valid "id", or NULL and a line.
const Json::Value* blockId(const Json::Value& b, size_t n, Errors& err) {
    if (!b.isObject()) { err(b.offset, "block #%zu: must be an object", n); return NULL; }
    const Json::Value* idv = b.get("id");
    if (idv && idv->isString() && blockIdOk(idv->str)) return idv;
    err(offsetOf(idv, b), "block #%zu: \"id\" must match [a-z0-9_/]{1,48}", n);
    return NULL;
}

// "kind" when it is there and known, else NULL (and a line for an unknown one).
const Json::Value* knownKind(const Json::Value& b, const char* ctx, Errors& err) {
    const Json::Value* kind = b.get("kind");
    if (!kind || (kind->isString() && indexOf(kKinds, kind->str) >= 0)) return kind;
    err(kind->offset, "%sunknown kind \"%s\"", ctx, textOr(*kind));
    return NULL;
}

// ---- The stock pack: one function per section, run in compileStock's order. Every error is reported.
struct StockCompiler {
    const Json::Value& root;
    Errors& err;
    Stock* st;
    std::map<std::string, Tile> tiles;
    std::map<std::string, int> sets;     // sound set -> st->sets index
    std::map<std::string, int> byName;   // "eden:<id>" -> stock id
    struct Link { int sid; std::string ctx; const char* key; const Json::Value* v; };
    std::vector<Link> links;             // "bt" and "tnt_map" name blocks that may come later in the file

    void readTiles() {
        const Json::Value* tv = root.get("tiles");
        if (!tv) { err(root.offset, "missing \"tiles\""); return; }
        if (!tv->isObject()) { err(tv->offset, "\"tiles\" must be an object"); return; }
        std::map<std::pair<int, int>, std::string> slots;
        for (const Json::Member& m : tv->obj) {
            if (!namedObjectOk("tile", m, err)) continue;
            const std::string& name = m.first;
            const Json::Value& t = m.second;
            const char* nm = name.c_str();
            const std::string ctx = "tile \"" + name + "\": ";
            bool bad = false, ok;
            for (const Json::Member& k : t.obj) bad |= unknownKey(k, kTileKeys, ctx.c_str(), true, err);
            const Json::Value* a = t.get("atlas");
            const Json::Value* ix = t.get("index");
            const int atlas = (int)intIn(a, 1, 2, &ok);
            if (!ok) { err(offsetOf(a, t), "tile \"%s\": \"atlas\" must be 1 or 2", nm); continue; }
            const int index = (int)intIn(ix, 0, ATLAS_TILES - 1, &ok);
            if (!ok) { err(offsetOf(ix, t), "tile \"%s\": \"index\" must be 0..127", nm); continue; }
            const std::pair<int, int> key(atlas, index);
            auto had = slots.find(key);
            if (had != slots.end()) {
                err(t.offset, "tile \"%s\": atlas %d index %d is already tile \"%s\"", nm, atlas, index, had->second.c_str());
                continue;
            }
            slots[key] = name;
            if (!bad) { tiles[name] = Tile{atlas, index, &t}; st->tileNames[name] = key; }
        }
        for (const Json::Member& m : tv->obj) {
            auto it = tiles.find(m.first);
            if (it != tiles.end()) tileArt(m.first.c_str(), it->second);
        }
    }

    // "particle_art" and "unpainted" (another tile, so after every tile is known).
    void tileArt(const char* nm, const Tile& tile) {
        const Json::Value* pa = tile.v->get("particle_art");
        if (pa && !pa->isBool()) err(pa->offset, "tile \"%s\": \"particle_art\" must be true or false", nm);
        else if (pa && pa->b) {
            if (tile.atlas != 1) err(pa->offset, "tile \"%s\": particle_art is for atlas 1 tiles only", nm);
            else st->particleArt[tile.index] = 1;
        }
        const Json::Value* u = tile.v->get("unpainted");
        if (!u) return;
        if (!u->isString()) { err(u->offset, "tile \"%s\": \"unpainted\" must be a tile name", nm); return; }
        auto tw = tiles.find(u->str);
        if (tw == tiles.end()) err(u->offset, "tile \"%s\": unknown unpainted tile \"%s\"", nm, u->str.c_str());
        else if (tile.atlas != 1 || tw->second.atlas != 1 || tw->second.index == 0)
            err(u->offset, "tile \"%s\": an unpainted twin pairs two atlas 1 tiles, and index 0 cannot be one", nm);
        else st->twin[tile.index] = (uint8_t)tw->second.index;
    }

    void readSoundSets() {
        const Json::Value* sv = root.get("sound_sets");
        if (!sv) err(root.offset, "missing \"sound_sets\"");
        else if (!sv->isObject()) err(sv->offset, "\"sound_sets\" must be an object");
        else if (sv->obj.empty()) err(sv->offset, "\"sound_sets\" is empty (the first set is every block's default)");
        else if (sv->obj.size() > SOUND_SETS_MAX)
            err(sv->offset, "\"sound_sets\" has %zu sets (at most %d)", sv->obj.size(), (int)SOUND_SETS_MAX);
        else for (const Json::Member& m : sv->obj)
            if (namedObjectOk("sound set", m, err)) readSoundSet(m.first, m.second);
    }

    void readSoundSet(const std::string& name, const Json::Value& s) {
        const char* nm = name.c_str();
        const std::string ctx = "sound set \"" + name + "\": ";
        const size_t before = err.count();
        for (const Json::Member& k : s.obj) unknownKey(k, kSetKeys, ctx.c_str(), true, err);
        int row[4] = {-1, -1, -1, -1};
        const char* const ev[4] = {"build", "break", "land", "step"};
        for (int e = 0; e < 4; ++e) {
            const bool required = e < 2;
            const Json::Value* v = s.get(ev[e]);
            if (!v) { if (required) err(s.offset, "sound set \"%s\": missing \"%s\"", nm, ev[e]); }
            else if (v->isNull()) { if (required) err(v->offset, "sound set \"%s\": \"%s\" must name a sound", nm, ev[e]); }
            else {
                const NameBits* snd = v->isString() ? findBits(kSounds, v->str) : NULL;
                if (!snd) err(v->offset, "sound set \"%s\": unknown sound \"%s\"", nm, textOr(*v));
                else row[e] = snd->bits;
            }
        }
        const Json::Value* g = s.get("tnt");
        int group = -1;
        if (!g) err(s.offset, "sound set \"%s\": missing \"tnt\"", nm);
        else if (!g->isString() || (group = indexOf(kTntGroups, g->str)) < 0)
            err(g->offset, "sound set \"%s\": \"tnt\" must be one of other, dirt, stone, glass", nm);
        if (err.count() != before) return;
        BlockSoundSet bs;
        memset(&bs, 0, sizeof bs);
        snprintf(bs.name, sizeof bs.name, "eden:%s", nm);
        bs.build = (int16_t)row[0]; bs.brk = (int16_t)row[1]; bs.land = (int16_t)row[2]; bs.step = (int16_t)row[3];
        bs.tnt = (uint8_t)group;
        sets[name] = (int)st->sets.size();
        st->sets.push_back(bs);
    }

    void readBlocks() {
        const Json::Value* bv = root.get("blocks");
        if (!bv) { err(root.offset, "missing \"blocks\""); return; }
        if (!blockListOk(*bv, err)) return;
        std::set<std::string> ids;
        for (size_t n = 0; n < bv->arr.size(); ++n)
            if (const Json::Value* idv = blockId(bv->arr[n], n, err)) readBlock(bv->arr[n], *idv, ids);
        resolveLinks();
        std::string missing;
        for (int i = 0; i < STOCK_IDS; ++i)
            if (st->names[i].empty()) missing += (missing.empty() ? "" : ", ") + std::to_string(i);
        if (!missing.empty()) err(bv->offset, "stock ids without a block: %s", missing.c_str());
    }

    void readBlock(const Json::Value& b, const Json::Value& idv, std::set<std::string>& ids) {
        const std::string ctxs = "block \"" + idv.str + "\": ";
        const char* ctx = ctxs.c_str();
        for (const Json::Member& k : b.obj) unknownKey(k, kBlockKeys, ctx, true, err);
        if (!ids.insert(idv.str).second) { err(idv.offset, "%sduplicate block id", ctx); return; }
        const Json::Value* sidv = b.get("stock_id");
        bool ok;
        const int sid = (int)intIn(sidv, 0, STOCK_IDS - 1, &ok);
        if (!ok) { err(offsetOf(sidv, b), "%s\"stock_id\" must be 0..127", ctx); return; }
        if (!st->names[sid].empty()) { err(sidv->offset, "%sstock_id %d is already \"%s\"", ctx, sid, st->names[sid].c_str()); return; }
        knownKind(b, ctx, err);
        int info = IS_NOTSOLID, art = 0;
        std::set<std::string> traits;
        parseTraits(b.get("traits"), ctx, err, true, &info, &art, &traits);
        parseFlags(b.get("flags"), ctx, &info);
        parseArtSites(b.get("paint_art_sites"), ctx, traits.count("paint_art") != 0, &art);
        int faces[6] = {0, 0, 0, 0, 0, 0};
        if (const Json::Value* fv = b.get("faces"))
            parseFaces(*fv, ctx, (info & IS_ATLAS2) ? 2 : 1, err, faces, [&](const std::string& s, int* face, int* atlas) {
                auto it = tiles.find(s.compare(0, 5, "eden:") == 0 ? s.substr(5) : s);
                if (it == tiles.end()) return false;
                *face = it->second.index;
                *atlas = it->second.atlas;
                return true;
            });
        BlockRow& row = st->rows[sid];
        parseColor(b, ctx, err, row.color);
        if (const Json::Value* sn = b.get("sounds")) {
            auto it = (sn->isString() && sn->str.compare(0, 5, "eden:") == 0) ? sets.find(sn->str.substr(5)) : sets.end();
            if (it == sets.end()) err(sn->offset, "%sunknown sound set \"%s\"", ctx, textOr(*sn));
            else row.soundSet = (uint8_t)it->second;
        }
        row.info = info;
        memcpy(row.faces, faces, sizeof faces);
        row.paintArt = (uint8_t)art;
        st->names[sid] = "eden:" + idv.str;
        byName[st->names[sid]] = sid;
        for (const char* key : {"bt", "tnt_map"})
            if (const Json::Value* v = b.get(key)) links.push_back(Link{sid, ctxs, key, v});
    }

    void parseFlags(const Json::Value* fl, const char* ctx, int* info) {
        if (!fl) return;
        if (!fl->isArray()) { err(fl->offset, "%s\"flags\" must be an array of names", ctx); return; }
        for (const Json::Value& f : fl->arr) {
            const NameBits* nb = f.isString() ? findBits(kFlags, f.str) : NULL;
            if (!nb) err(f.offset, "%sunknown flag \"%s\"", ctx, textOr(f));
            else if (*info & nb->bits) err(f.offset, "%sflag \"%s\" listed twice", ctx, f.str.c_str());
            else *info |= nb->bits;
        }
    }

    void parseArtSites(const Json::Value* sites, const char* ctx, bool hasTrait, int* art) {
        if (!sites) return;
        if (hasTrait) { err(sites->offset, "%s\"paint_art_sites\" and the \"paint_art\" trait together", ctx); return; }
        if (!sites->isArray()) { err(sites->offset, "%s\"paint_art_sites\" must be an array of site names", ctx); return; }
        for (const Json::Value& s : sites->arr) {
            const int bit = s.isString() ? indexOf(kSites, s.str) : -1;
            if (bit < 0) err(s.offset, "%sunknown paint art site \"%s\"", ctx, textOr(s));
            else if (*art & (1 << bit)) err(s.offset, "%spaint art site \"%s\" listed twice", ctx, s.str.c_str());
            else *art |= 1 << bit;
        }
    }

    void resolveLinks() {
        for (const Link& d : links) {
            const bool bt = !strcmp(d.key, "bt");
            int* to = bt ? &st->rows[d.sid].hudMap : &st->rows[d.sid].tntMap;
            auto it = d.v->isString() ? byName.find(d.v->str) : byName.end();
            if (bt && d.v->isNull()) *to = -1;
            else if (it == byName.end()) err(d.v->offset, "%s\"%s\": unknown block \"%s\"", d.ctx.c_str(), d.key, textOr(*d.v));
            else *to = it->second;
        }
    }

    void readAliases() {
        const Json::Value* av = root.get("aliases");
        if (!av) return;
        if (!av->isObject()) { err(av->offset, "\"aliases\" must be an object"); return; }
        for (const Json::Member& m : av->obj) {
            if (!entryNameOk("alias", m, err)) continue;
            auto it = m.second.isString() ? byName.find(m.second.str) : byName.end();
            if (it == byName.end()) err(m.second.offset, "alias \"%s\": unknown block \"%s\"", m.first.c_str(), textOr(m.second));
            else st->aliases.push_back(std::make_pair(m.first, it->second));
        }
    }

    void readPickerPages() {
        const Json::Value* pv = root.get("picker_pages");
        if (!pv) { err(root.offset, "missing \"picker_pages\""); return; }
        if (!pv->isArray() || pv->arr.size() != 2) { err(pv->offset, "\"picker_pages\" must be an array of the 2 stock pages"); return; }
        for (int page = 0; page < 2; ++page) {
            const Json::Value& cells = pv->arr[page];
            if (!cells.isArray() || (int)cells.arr.size() != kPageCells[page]) {
                err(cells.offset, "picker page %d must have %d cells (the stock grid)", page, kPageCells[page]);
                continue;
            }
            for (const Json::Value& c : cells.arr) {
                auto it = c.isString() ? byName.find(c.str) : byName.end();
                if (c.isString() && c.str == "tool:sign") st->pages[page].push_back(HUD_TOOL_SIGN);
                else if (c.isString() && c.str == "tool:cmd") st->pages[page].push_back(HUD_TOOL_CMD);
                else if (it != byName.end()) st->pages[page].push_back(it->second);
                else err(c.offset, "picker page %d: unknown block \"%s\"", page, textOr(c));
            }
        }
    }
};

}  // namespace

Stock* compileStock(const char* data, size_t len, const char* label, std::vector<std::string>* errors) {
    std::vector<std::string> local;
    std::vector<std::string>* out = errors ? errors : &local;
    out->clear();
    Errors err{label, out};
    Json::Value root;
    if (!parseRoot(data, len, err, &root)) return NULL;
    for (const Json::Member& m : root.obj) unknownKey(m, kTopKeys, "", true, err);
    parseHeader(root, err, NULL);
    Stock* st = new Stock();
    StockCompiler c{root, err, st, {}, {}, {}, {}};
    c.readTiles();
    c.readSoundSets();
    c.readBlocks();
    c.readAliases();
    c.readPickerPages();
    if (err.count()) { delete st; return NULL; }
    return st;
}

void freeStock(Stock* s) { delete s; }

namespace {
std::map<std::string, std::pair<int, int>> g_edenTiles;
void setEdenTiles(const std::map<std::string, std::pair<int, int>>& t) { g_edenTiles = t; }
}  // namespace

bool edenTile(const std::string& name, int* atlas, int* index) {
    auto it = g_edenTiles.find(name);
    if (it == g_edenTiles.end()) return false;
    *atlas = it->second.first;
    *index = it->second.second;
    return true;
}

void commitStock(const Stock& s) {
    for (int t = 0; t < STOCK_IDS; ++t) block_row_set(t, s.rows[t]);
    memcpy(tileTwin, s.twin, sizeof tileTwin);
    memcpy(tileParticleArt, s.particleArt, sizeof tileParticleArt);
    memset(blockSoundSets, 0, sizeof blockSoundSets);
    for (size_t i = 0; i < s.sets.size(); ++i) blockSoundSets[i] = s.sets[i];
    blockSoundSetCount = (int)s.sets.size();
    std::vector<std::string> names(s.names, s.names + STOCK_IDS);
    BlockRegistry::setStock(names, s.aliases);
    setEdenTiles(s.tileNames);
    Hud::setPickerPages(s.pages[0], s.pages[1]);
    shadow_buildCasterTable();
}

bool stockMatchesLive(const Stock& s, std::string* why) {
    char b[160];
    for (int t = 0; t < STOCK_IDS; ++t) {
        const bool same = block_row_equal(block_row(t), s.rows[t]) &&
                          s.names[t] == (BlockRegistry::stockName(t) ? BlockRegistry::stockName(t) : "");
        if (!same) { snprintf(b, sizeof b, "row %d differs", t); if (why) *why = b; return false; }
    }
    if (memcmp(tileTwin, s.twin, sizeof tileTwin) || memcmp(tileParticleArt, s.particleArt, sizeof tileParticleArt)) {
        if (why) *why = "tile twins differ";
        return false;
    }
    if (blockSoundSetCount != (int)s.sets.size() ||
        (!s.sets.empty() && memcmp(blockSoundSets, s.sets.data(), s.sets.size() * sizeof(BlockSoundSet)))) {
        if (why) *why = "sound sets differ";
        return false;
    }
    for (int page = 0; page < 2; ++page)
        for (int i = 0; i < Hud::pickerCellCount(page); ++i)
            if (Hud::pickerCell(page, i) != s.pages[page][i]) { if (why) *why = "picker pages differ"; return false; }
    if (BlockRegistry::aliasNames().size() != s.aliases.size()) { if (why) *why = "aliases differ"; return false; }
    return true;
}

namespace {
std::string g_stockPath;
}

const std::string& stockPath() { return g_stockPath; }

bool readPackFile(const std::string& path, std::string* out) { return readCapped(path, Json::kMaxBytes, out); }

bool loadStock(const std::string& bundleRoot, std::vector<std::string>* errors) {
    std::vector<std::string> local;
    std::vector<std::string>* out = errors ? errors : &local;
    out->clear();
    const std::string tries[2] = {bundleRoot + "/packs/eden/pack.json", bundleRoot + "/media/packs/eden/pack.json"};
    std::string text;
    bool read = false;
    for (const std::string& p : tries) {
        g_stockPath = p;
        if (readPackFile(p, &text)) { read = true; break; }
    }
    if (!read) {
        out->push_back("eden: the stock pack is missing (looked for " + tries[0] + ")");
        return false;
    }
    Stock* s = compileStock(text.data(), text.size(), "eden", out);
    if (!s) return false;
    commitStock(*s);
    delete s;
    return true;
}

// =============================================================================================
// K.2-4: mod packs. compileMod() checks a mod pack's rules in a fixed order (the `mod-*`
// fixtures in port/tools/fixtures/content/packs).

namespace {

// One script file, read whole under the loader's caps. False + `why` (the text after `script "x": `) for what
// compileMod refuses a pack for. Shared by compileMod and rereadScripts (K.8-7).
bool readScriptFile(const std::string& dir, const std::string& p, std::string* bytes, std::string* why) {
    if (!readCapped(dir + "/" + p, SCRIPT_MAX_BYTES, bytes)) { *why = "cannot read it"; return false; }
    if (bytes->size() > SCRIPT_MAX_BYTES) { *why = "larger than 256 KiB"; return false; }
    if (!bytes->empty() && (*bytes)[0] == 0x1b) { *why = "precompiled Lua (only source scripts load)"; return false; }
    return true;
}

// A bad or surplus prefab is skipped with a line.
void readPrefabFiles(const std::string& dir, std::vector<ModPrefabSrc>* out, const std::function<void(const std::string&)>& line) {
    out->clear();
    std::vector<std::string> files = eden_fs_list(dir + "/prefabs");
    std::sort(files.begin(), files.end());
    size_t total = 0;
    for (const std::string& f : files) {
        if (f[0] == '.' || f.size() < 7 || f.compare(f.size() - 6, 6, ".epfab") != 0) continue;
        const std::string name = f.substr(0, f.size() - 6), what = "prefab \"" + name + "\": ";
        std::string bytes;
        if (!localOk(name)) line(what + "the name must match [a-z0-9_]{1,24}");
        else if (out->size() >= PREFABS_MAX) line(what + "a pack has at most 32 prefabs (skipped)");
        else if (!readCapped(dir + "/prefabs/" + f, PREFAB_MAX_BYTES, &bytes)) line(what + "cannot read it");
        else if (bytes.size() > PREFAB_MAX_BYTES) line(what + "larger than 256 KiB");
        else if (total + bytes.size() > PREFABS_MAX_BYTES) line(what + "the prefabs add up to more than 1 MiB (skipped)");
        else {
            total += bytes.size();
            out->push_back(ModPrefabSrc{name, std::move(bytes)});
        }
    }
}

const char* const kModTopKeys[] = {"format", "id", "name", "version", "requires", "conflicts", "tiles", "blocks", "scripts", "settings", "icons"};
const char* const kModTileKeys[] = {"png", "unpainted"};
const char* const kModBlockKeys[] = {"id", "kind", "traits", "faces", "color", "sounds", "fallback", "fallback_paint", "picker"};
const char* const kStockOnlyBlockKeys[] = {"stock_id", "flags", "paint_art_sites", "bt", "tnt_map"};
const char* const kSettingTypes[] = {"heading", "toggle", "slider", "choice", "text"};
enum { PNG_MAX_BYTES = 1 << 20, DEPS_MAX = 32 };

// K.3 (mod-manager plan M3): a "requires" entry `<id>` or `<id>>=<version>` (version: digits and dots).
bool parseRequire(const std::string& s, ModRequire* out) {
    const size_t k = s.find(">=");
    out->id = k == std::string::npos ? s : s.substr(0, k);
    out->minVersion = k == std::string::npos ? "" : s.substr(k + 2);
    if (!localOk(out->id)) return false;
    if (k == std::string::npos) return true;
    const std::string& v = out->minVersion;
    if (v.empty() || v.size() > 24 || v.front() == '.' || v.back() == '.') return false;
    for (size_t i = 0; i < v.size(); ++i)
        if (!(isdigit((unsigned char)v[i]) || (v[i] == '.' && v[i - 1] != '.'))) return false;
    return true;
}

std::string hexOf(const uint8_t* p, size_t n) {
    static const char* hx = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) { s += hx[p[i] >> 4]; s += hx[p[i] & 15]; }
    return s;
}

// A pack-relative path: no root, drive, backslash, empty, `.` or `..` component.
bool relPathOk(const std::string& p) {
    if (p.empty() || p.size() > 200 || p[0] == '/') return false;
    size_t at = 0;
    while (at <= p.size()) {
        size_t e = p.find('/', at);
        if (e == std::string::npos) e = p.size();
        const std::string c = p.substr(at, e - at);
        if (c.empty() || c == "." || c == "..") return false;
        at = e + 1;
    }
    for (char c : p)
        if (c == '\\' || c == ':' || (unsigned char)c < 0x20) return false;
    return true;
}

// The PNG signature and IHDR (the first chunk): width and height. False: not a PNG.
bool pngSize(const std::string& b, int* w, int* h) {
    static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (b.size() < 33 || memcmp(b.data(), sig, 8) || memcmp(b.data() + 12, "IHDR", 4)) return false;
    const unsigned char* u = (const unsigned char*)b.data();
    auto be32 = [&](size_t o) { return (uint32_t)u[o] << 24 | (uint32_t)u[o + 1] << 16 | (uint32_t)u[o + 2] << 8 | u[o + 3]; };
    if (be32(8) != 13) return false;
    const uint32_t ww = be32(16), hh = be32(20);
    *w = ww > 100000 ? 100000 : (int)ww;
    *h = hh > 100000 ? 100000 : (int)hh;
    return true;
}

// A tile's or icon's PNG (`rel` is the pack-relative path value): read under PNG_MAX_BYTES, hashed
// (the path and its NUL, then the bytes) whatever it holds, then checked to be px x px and decoded into
// `rgba`. False and a "<what> "<nm>": ..." line on any failure.
bool loadPackPng(const std::string& dir, const Json::Value& rel, const char* what, const char* nm, int px,
                 const char* sizeRule, emod::Sha256& sha, Errors& err, std::vector<uint8_t>* rgba) {
    const char* pp = rel.str.c_str();
    std::string bytes;
    if (!readCapped(dir + "/" + rel.str, PNG_MAX_BYTES, &bytes)) { err(rel.offset, "%s \"%s\": cannot read \"%s\"", what, nm, pp); return false; }
    sha.update(rel.str.data(), rel.str.size() + 1);
    sha.update(bytes.data(), bytes.size());
    if (bytes.size() > PNG_MAX_BYTES) { err(rel.offset, "%s \"%s\": \"%s\" is larger than 1 MiB", what, nm, pp); return false; }
    int w = 0, h = 0;
    if (!pngSize(bytes, &w, &h)) { err(rel.offset, "%s \"%s\": \"%s\" is not a PNG", what, nm, pp); return false; }
    if (w != px || h != px) { err(rel.offset, "%s \"%s\": \"%s\" is %dx%d (%s)", what, nm, pp, w, h, sizeRule); return false; }
    EdenImage* img = eden_image_decode(bytes.data(), bytes.size());
    const bool good = img && img->width == px && img->height == px;
    if (good) rgba->assign(img->rgba, img->rgba + px * px * 4);
    else err(rel.offset, "%s \"%s\": \"%s\" does not decode", what, nm, pp);
    eden_image_free(img);
    return good;
}

// ---- A mod pack: the top-level rules (an error refuses the pack), then one function per section, run in
// compileMod's order (an error skips the entry).
struct ModCompiler {
    const Json::Value& root;
    const std::string& dir;
    Errors& err;
    emod::Sha256& sha;
    ModPack* pk;
    std::map<std::string, int> tiles;   // name -> pk->tiles index

    // "requires" and "conflicts". A bad list refuses the pack: loading it without its dependency would be the
    // failure the list exists to prevent.
    void readDeps(const char* k, bool req, std::vector<ModRequire>* out) {
        const Json::Value* v = root.get(k);
        if (!v) return;
        if (!v->isArray()) { err(v->offset, "\"%s\" must be an array of pack ids", k); return; }
        if (v->arr.size() > DEPS_MAX) { err(v->offset, "\"%s\" has %zu entries (at most %d)", k, v->arr.size(), (int)DEPS_MAX); return; }
        for (const Json::Value& e : v->arr) {
            ModRequire r;
            if (!e.isString() || !(req ? parseRequire(e.str, &r) : localOk(e.str))) {
                err(e.offset, req ? "\"requires\" entry \"%s\": must be <id> or <id>>=<version> (digits and dots)"
                                  : "\"conflicts\" entry \"%s\": must be a pack id", textOr(e));
                continue;
            }
            if (!req) r.id = e.str;
            if (!pk->id.empty() && r.id == pk->id) { err(e.offset, "\"%s\" names the pack itself", k); continue; }
            out->push_back(r);
        }
    }

    // Lua sources, read whole now. A bad entry refuses the pack (its other scripts would run without it).
    void readScripts() {
        const Json::Value* sv = root.get("scripts");
        if (!sv) return;
        if (!sv->isArray()) { err(sv->offset, "\"scripts\" must be an array of paths"); return; }
        if (sv->arr.size() > SCRIPTS_MAX) { err(sv->offset, "\"scripts\" has %zu entries (at most %d)", sv->arr.size(), (int)SCRIPTS_MAX); return; }
        size_t total = 0;
        for (const Json::Value& e : sv->arr) {
            const std::string& p = e.str;
            if (!e.isString() || !relPathOk(p) || p.size() < 5 || p.compare(p.size() - 4, 4, ".lua") != 0) {
                err(e.offset, "script \"%s\": must be a relative path inside the pack ending in .lua", textOr(e)); continue;
            }
            bool twice = false;
            for (const ModScriptSrc& o : pk->scripts) twice |= o.path == p;
            if (twice) { err(e.offset, "script \"%s\": listed twice", p.c_str()); continue; }
            std::string bytes, why;
            if (!readScriptFile(dir, p, &bytes, &why)) { err(e.offset, "script \"%s\": %s", p.c_str(), why.c_str()); continue; }
            total += bytes.size();
            pk->scripts.push_back(ModScriptSrc{p, bytes});
        }
        if (total > SCRIPTS_MAX_BYTES) err(sv->offset, "\"scripts\" add up to more than 1 MiB");
    }

    // The shapes of the sections read later. A pack with scripts may have no "blocks".
    void checkTilesShape() {
        const Json::Value* tv = root.get("tiles");
        if (tv && !tv->isObject()) err(tv->offset, "\"tiles\" must be an object");
    }
    void checkSettingsShape() {
        const Json::Value* stv = root.get("settings");
        if (stv && !stv->isArray()) err(stv->offset, "\"settings\" must be an array of objects");
        else if (stv && stv->arr.size() > SETTINGS_MAX) err(stv->offset, "\"settings\" has %zu entries (at most %d)", stv->arr.size(), (int)SETTINGS_MAX);
    }
    void checkBlocksShape() {
        const Json::Value* bv = root.get("blocks");
        if (bv) blockListOk(*bv, err);
        else if (!root.get("scripts")) err(root.offset, "missing \"blocks\"");
    }

    // A 32x32 PNG each, and an optional unpainted twin (another tile of this pack).
    void readTiles() {
        const Json::Value* tv = root.get("tiles");
        if (!tv) return;
        for (const Json::Member& m : tv->obj) {
            if (!namedObjectOk("tile", m, err)) continue;
            const char* nm = m.first.c_str();
            const std::string ctx = "tile \"" + m.first + "\": ";
            for (const Json::Member& k : m.second.obj) unknownKey(k, kModTileKeys, ctx.c_str(), false, err);
            const Json::Value* png = m.second.get("png");
            if (!png) { err(m.second.offset, "tile \"%s\": missing \"png\"", nm); continue; }
            if (!png->isString() || !relPathOk(png->str)) { err(png->offset, "tile \"%s\": \"png\" must be a relative path inside the pack", nm); continue; }
            ModTileSrc src;
            if (!loadPackPng(dir, *png, "tile", nm, TILE_PX, "a tile is 32x32", sha, err, &src.rgba)) continue;
            src.name = m.first;
            src.twin = -1;
            tiles[m.first] = (int)pk->tiles.size();
            pk->tiles.push_back(src);
        }
        std::set<std::string> badTwin;
        for (const Json::Member& m : tv->obj) {
            auto it = tiles.find(m.first);
            const Json::Value* u = it == tiles.end() ? NULL : m.second.get("unpainted");
            if (!u) continue;
            auto tw = u->isString() ? tiles.find(u->str) : tiles.end();
            if (tw == tiles.end()) { err(u->offset, "tile \"%s\": unknown unpainted tile \"%s\"", m.first.c_str(), textOr(*u)); badTwin.insert(m.first); }
            else pk->tiles[it->second].twin = tw->second;
        }
        for (const std::string& b : badTwin) tiles.erase(b);   // the tile is unusable: its blocks say "unknown tile"
    }

    // The pack's own icons, 64x64. A bad one is skipped with a line.
    void readIcons() {
        const Json::Value* iv = root.get("icons");
        if (!iv) return;
        if (!iv->isObject()) { err(iv->offset, "\"icons\" must be an object of name -> png path"); return; }
        for (const Json::Member& m : iv->obj) {
            if (!entryNameOk("icon", m, err)) continue;
            const Json::Value& e = m.second;
            const char* nm = m.first.c_str();
            if (!e.isString() || !relPathOk(e.str)) { err(e.offset, "icon \"%s\": must be a relative path inside the pack", nm); continue; }
            if (pk->icons.size() >= (size_t)ICONS_PER_PACK) { err(e.offset, "icon \"%s\": a pack has at most %d icons (skipped)", nm, (int)ICONS_PER_PACK); continue; }
            ModIconSrc src;
            if (!loadPackPng(dir, e, "icon", nm, ICON_PX, "an icon is 64x64", sha, err, &src.rgba)) continue;
            src.name = m.first;
            pk->icons.push_back(src);
        }
    }

    void readBlocks() {
        const Json::Value* bv = root.get("blocks");
        if (!bv) return;
        pk->blocksInFile = bv->arr.size();
        std::set<std::string> ids;
        for (size_t n = 0; n < bv->arr.size(); ++n)
            if (const Json::Value* idv = blockId(bv->arr[n], n, err)) readBlock(bv->arr[n], *idv, ids);
    }

    void readBlock(const Json::Value& b, const Json::Value& idv, std::set<std::string>& ids) {
        const std::string ctxs = "block \"" + idv.str + "\": ";
        const char* ctx = ctxs.c_str();
        const size_t before = err.count();
        size_t warnings = 0;
        for (const Json::Member& k : b.obj) {
            if (indexOf(kStockOnlyBlockKeys, k.first) >= 0) err(k.second.offset, "%s\"%s\" is for the stock pack only", ctx, k.first.c_str());
            else warnings += unknownKey(k, kModBlockKeys, ctx, false, err);
        }
        if (!ids.insert(idv.str).second) { err(idv.offset, "%sduplicate block id", ctx); return; }
        const Json::Value* kind = knownKind(b, ctx, err);
        if (kind && kind->str != "cube") err(kind->offset, "%skind \"%s\" is for the stock pack only (a mod block is \"cube\")", ctx, kind->str.c_str());
        ModBlockSrc mb;
        mb.id = idv.str;
        int art = 0;
        mb.info = IS_NOTSOLID;
        std::set<std::string> traits;
        parseTraits(b.get("traits"), ctx, err, false, &mb.info, &art, &traits);
        mb.paintArt = (uint8_t)art;
        readFaces(b, ctx, &mb);
        parseColor(b, ctx, err, mb.color);
        readSounds(b, ctx, &mb);
        readFallback(b, ctx, &mb);
        mb.picker = true;
        if (const Json::Value* pv = b.get("picker")) {
            if (!pv->isBool()) err(pv->offset, "%s\"picker\" must be true or false", ctx);
            else mb.picker = pv->b;
        }
        if (err.count() - before == warnings) pk->blocks.push_back(mb);   // else an error: the block is skipped
    }

    void readFaces(const Json::Value& b, const char* ctx, ModBlockSrc* mb) {
        for (ModFace& f : mb->faces) f = ModFace{0, -1};
        const Json::Value* fv = b.get("faces");
        if (!fv) { err(b.offset, "%smissing \"faces\"", ctx); return; }
        const std::string own = pk->id + ":";
        parseFaces(*fv, ctx, (mb->info & IS_ATLAS2) ? 2 : 1, err, mb->faces, [&](const std::string& s, ModFace* face, int* atlas) {
            *face = ModFace{0, -1};
            if (s.compare(0, 5, "eden:") == 0) return edenTile(s.substr(5), atlas, &face->eden);
            auto it = tiles.find(s.compare(0, own.size(), own) == 0 ? s.substr(own.size()) : s);
            if (it == tiles.end()) return false;
            face->local = it->second;   // a pack tile goes into whichever atlas its block draws from
            return true;
        });
    }

    void readSounds(const Json::Value& b, const char* ctx, ModBlockSrc* mb) {
        mb->soundSet = 0;
        const Json::Value* sn = b.get("sounds");
        if (!sn) return;
        for (int i = 0; sn->isString() && i < blockSoundSetCount; ++i)
            if (sn->str == blockSoundSets[i].name) { mb->soundSet = (uint8_t)i; return; }
        err(sn->offset, "%sunknown sound set \"%s\"", ctx, textOr(*sn));
    }

    void readFallback(const Json::Value& b, const char* ctx, ModBlockSrc* mb) {
        mb->fallbackType = mb->fallbackPaint = 0;
        const Json::Value* fb = b.get("fallback");
        if (!fb) err(b.offset, "%smissing \"fallback\"", ctx);
        else {
            const int t = fb->isString() && fb->str.compare(0, 5, "eden:") == 0 ? BlockRegistry::stockByName(fb->str) : -1;
            if (!(t >= 1 && t <= STOCK_BLOCK_MAX && !(t >= 66 && t <= 70) && !(t >= 75 && t <= 80)))
                err(fb->offset, "%s\"fallback\" must name a placeable stock block (\"eden:...\"; not air, a door or portal half, or custom)", ctx);
            else mb->fallbackType = (uint8_t)t;
        }
        if (const Json::Value* fp = b.get("fallback_paint")) {
            bool ok;
            mb->fallbackPaint = (uint8_t)intIn(fp, 0, 54, &ok);
            if (!ok) err(fp->offset, "%s\"fallback_paint\" must be 0..54", ctx);
        }
    }

    // An error skips that setting; an unknown type or key is a warning.
    void readSettings() {
        const Json::Value* stv = root.get("settings");
        if (!stv) return;
        std::set<std::string> ids;
        for (size_t n = 0; n < stv->arr.size(); ++n) {
            ModSetting s;
            if (readSetting(stv->arr[n], n, ids, &s)) pk->settings.push_back(s);
        }
    }

    bool readSetting(const Json::Value& e, size_t n, std::set<std::string>& ids, ModSetting* s) {
        std::string ctxs = "setting #" + std::to_string(n);
        const char* ctx = ctxs.c_str();
        if (!e.isObject()) { err(e.offset, "%s: must be an object", ctx); return false; }
        const Json::Value* tyv = e.get("type");
        if (!(tyv && tyv->isString())) { err(offsetOf(tyv, e), "%s: \"type\" must be a string", ctx); return false; }
        if (indexOf(kSettingTypes, tyv->str) < 0) { err(tyv->offset, "warning: %s: unknown type \"%s\" (ignored)", ctx, tyv->str.c_str()); return false; }
        s->type = tyv->str;
        const bool heading = s->type == "heading";
        const Json::Value* idv = e.get("id");
        if (!heading) {
            if (!(idv && idv->isString() && localOk(idv->str))) { err(offsetOf(idv, e), "%s: \"id\" must match [a-z0-9_]{1,24}", ctx); return false; }
            s->id = idv->str;
            ctxs = "setting \"" + s->id + "\"";
            ctx = ctxs.c_str();
        }
        for (const Json::Member& k : e.obj)
            if (!settingTakes(s->type, k.first)) err(k.second.offset, "warning: %s: unknown key \"%s\" (ignored)", ctx, k.first.c_str());
        if (!heading && !ids.insert(s->id).second) { err(idv->offset, "%s: duplicate id", ctx); return false; }
        const Json::Value* lv = e.get("label");
        if (!(lv && lv->isString() && lv->str.size() >= 1 && lv->str.size() <= 40)) { err(offsetOf(lv, e), "%s: \"label\" must be 1 to 40 bytes", ctx); return false; }
        s->label = lv->str;
        if (heading) return true;
        if (const Json::Value* hv = e.get("hint")) {
            if (!(hv->isString() && hv->str.size() <= 120)) { err(hv->offset, "%s: \"hint\" must be at most 120 bytes", ctx); return false; }
            s->hint = hv->str;
        }
        if (s->type == "toggle") return readToggle(e, ctx, s);
        if (s->type == "slider") return readSlider(e, ctx, s);
        if (s->type == "choice") return readChoice(e, ctx, s);
        return readText(e, ctx, s);
    }

    static bool settingTakes(const std::string& type, const std::string& key) {
        if (key == "type" || key == "label") return true;
        if (type == "heading") return false;
        if (key == "id" || key == "hint" || key == "default") return true;
        if (type == "slider") return key == "min" || key == "max" || key == "step";
        return (type == "choice" && key == "options") || (type == "text" && key == "max");
    }

    bool readToggle(const Json::Value& e, const char* ctx, ModSetting* s) {
        const Json::Value* dv = e.get("default");
        if (!(dv && dv->isBool())) { err(offsetOf(dv, e), "%s: \"default\" must be true or false", ctx); return false; }
        s->defBool = dv->b;
        return true;
    }

    bool readSlider(const Json::Value& e, const char* ctx, ModSetting* s) {
        const Json::Value* mn = e.get("min");
        const Json::Value* mx = e.get("max");
        const Json::Value* st = e.get("step");
        const Json::Value* dv = e.get("default");
        if (!(mn && mn->isNumber() && mx && mx->isNumber() && mn->num < mx->num)) { err(offsetOf(mn, e), "%s: \"min\" and \"max\" must be numbers with min below max", ctx); return false; }
        if (!(st && st->isNumber() && st->num > 0)) { err(offsetOf(st, e), "%s: \"step\" must be a number above 0", ctx); return false; }
        if ((mx->num - mn->num) / st->num > 1000) { err(st->offset, "%s: more than 1000 steps from min to max", ctx); return false; }
        s->min = mn->num; s->max = mx->num; s->step = st->num;
        const double q = dv && dv->isNumber() ? (dv->num - s->min) / s->step : -1;
        if (!(dv && dv->isNumber() && dv->num >= s->min && dv->num <= s->max && (dv->num == s->max || fabs(q - floor(q + 0.5)) <= 1e-6))) {
            err(offsetOf(dv, e), "%s: \"default\" must be a number from min to max on a step", ctx);
            return false;
        }
        s->defNum = dv->num;
        return true;
    }

    bool readChoice(const Json::Value& e, const char* ctx, ModSetting* s) {
        const Json::Value* ov = e.get("options");
        const Json::Value* dv = e.get("default");
        bool ok = ov && ov->isArray() && ov->arr.size() >= 2 && ov->arr.size() <= 8;
        std::set<std::string> seen;
        if (ok) for (const Json::Value& o : ov->arr) {
            ok = ok && o.isString() && o.str.size() >= 1 && o.str.size() <= 24 && seen.insert(o.str).second;
            s->options.push_back(o.str);
        }
        if (!ok) { err(offsetOf(ov, e), "%s: \"options\" must be 2 to 8 different strings of 1 to 24 bytes", ctx); return false; }
        if (!(dv && dv->isString() && seen.count(dv->str))) { err(offsetOf(dv, e), "%s: \"default\" must be one of the options", ctx); return false; }
        s->defText = dv->str;
        return true;
    }

    bool readText(const Json::Value& e, const char* ctx, ModSetting* s) {
        const Json::Value* mv = e.get("max");
        const Json::Value* dv = e.get("default");
        bool ok;
        s->maxLen = (int)intIn(mv, 1, 64, &ok);
        if (!ok) { err(offsetOf(mv, e), "%s: \"max\" must be a whole number from 1 to 64", ctx); return false; }
        bool printable = dv && dv->isString();
        if (printable) for (unsigned char c : dv->str) if (c < 0x20 || c == 0x7f) printable = false;
        if (!(printable && dv->str.size() <= (size_t)s->maxLen)) { err(offsetOf(dv, e), "%s: \"default\" must be printable text of at most max bytes", ctx); return false; }
        s->defText = dv->str;
        return true;
    }
};

}  // namespace

bool compileMod(const char* data, size_t len, const std::string& dir, const std::string& label, ModPack* pk) {
    pk->lines.clear();
    pk->tiles.clear();
    pk->blocks.clear();
    pk->needs.clear();
    pk->conflicts.clear();
    pk->scripts.clear();
    pk->settings.clear();
    pk->icons.clear();
    pk->prefabs.clear();
    pk->blocksInFile = 0;
    pk->refused = true;
    // The content hash: pack.json's bytes, then in file order each readable tile PNG, each script, each readable
    // icon PNG, then each prefab by name (path + NUL + bytes). A refused pack's covers what was read.
    emod::Sha256 sha;
    sha.update(data, len);
    struct HashOut {
        emod::Sha256& s; std::string& out;
        ~HashOut() { uint8_t d[32]; s.final(d); out = hexOf(d, 32); }
    } hashOut{sha, pk->hash};
    Errors err{label.c_str(), &pk->lines};
    Json::Value root;
    if (!parseRoot(data, len, err, &root)) return false;
    for (const Json::Member& m : root.obj) unknownKey(m, kModTopKeys, "", false, err);

    ModCompiler c{root, dir, err, sha, pk, {}};
    const size_t warnings = err.count();
    parseHeader(root, err, pk);
    c.readDeps("requires", true, &pk->needs);
    c.readDeps("conflicts", false, &pk->conflicts);
    c.checkTilesShape();
    c.readScripts();
    c.checkSettingsShape();
    c.checkBlocksShape();
    if (err.count() != warnings) return false;   // a top-level error

    c.readTiles();
    for (const ModScriptSrc& sc : pk->scripts) {
        sha.update(sc.path.data(), sc.path.size() + 1);
        sha.update(sc.source.data(), sc.source.size());
    }
    c.readIcons();
    if (!pk->scripts.empty()) readPrefabFiles(dir, &pk->prefabs, [&](const std::string& s) { err(root.offset, "%s", s.c_str()); });
    for (const ModPrefabSrc& p : pk->prefabs) {
        const std::string path = "prefabs/" + p.name + ".epfab";
        sha.update(path.data(), path.size() + 1);
        sha.update(p.bytes.data(), p.bytes.size());
    }
    c.readBlocks();
    c.readSettings();
    pk->refused = false;
    return true;
}

// ---- the loader ------------------------------------------------------------------------------
namespace {

std::vector<std::string> g_extraDirs;
ModReport g_report;
std::vector<std::string> g_registered;   // the defs the last loadMods registered (others are left alone)

void loaderLine(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void loaderLine(const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    g_report.lines.push_back(b);
}

std::string baseName(const std::string& p) {
    std::string s = p;
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    const size_t k = s.find_last_of('/');
    return k == std::string::npos ? s : s.substr(k + 1);
}

// The pack folders in scan order (D15): each extra dir (a pack, or a directory of packs) then
// Documents/Packs, folders by name, bytewise (scanPacks then orders the Packs/ ones by the enable list).
struct PackDir { std::string dir; bool extra; };
std::vector<PackDir> packDirs(const std::string& documents) {
    std::vector<PackDir> out;
    auto addRoot = [&](const std::string& root, bool extra) {
        if (extra && eden_fs_exists(root + "/pack.json")) { out.push_back(PackDir{root, true}); return; }
        if (!eden_fs_is_dir(root)) return;
        std::vector<std::string> names = eden_fs_list(root);
        std::sort(names.begin(), names.end());
        for (const std::string& n : names) {
            if (n.empty() || n[0] == '.') continue;
            const std::string d = root + "/" + n;
            if (eden_fs_is_dir(d)) out.push_back(PackDir{d, extra});
        }
    };
    for (const std::string& d : g_extraDirs) addRoot(d, true);
    if (!documents.empty()) addRoot(documents + "/Packs", false);
    return out;
}

std::string modListPath(const std::string& documents) { return documents + "/Packs/mods.json"; }

int findLoaded(const std::vector<ModPack>& v, const std::string& id) {
    for (size_t i = 0; i < v.size(); ++i) if (v[i].state == PACK_LOADED && v[i].id == id) return (int)i;
    return -1;
}

// M3: requirements to a fixpoint (a skipped pack can break the packs that need it).
void resolveRequires(std::vector<ModPack>& v, std::vector<std::string>* lines) {
    for (bool changed = true; changed;) {
        changed = false;
        for (ModPack& pk : v) {
            if (pk.state != PACK_LOADED) continue;
            for (const ModRequire& r : pk.needs) {
                const int q = findLoaded(v, r.id);
                std::string why;
                if (r.id == "emod") {   // K.6-6: the virtual pack, always loaded, whose version is the scripting API's
                    if (!r.minVersion.empty() && compareVersions(std::to_string((int)ModScript::API_VERSION), r.minVersion) < 0)
                        why = "needs Eden CE scripting " + r.minVersion + " or newer (this game has " + std::to_string((int)ModScript::API_VERSION) + ")";
                } else if (q < 0) {
                    bool there = false;
                    for (const ModPack& o : v) there |= o.id == r.id;
                    why = "needs \"" + r.id + "\" (" + (there ? "not loaded" : "not installed") + ")";
                } else if (!r.minVersion.empty() && compareVersions(v[q].version, r.minVersion) < 0) {
                    why = "needs \"" + r.id + "\" " + r.minVersion + " or newer (found \"" + v[q].version + "\")";
                }
                if (why.empty()) continue;
                pk.state = PACK_NEEDS;
                pk.refused = true;
                pk.why = why;
                lines->push_back(pk.folder + ": " + why + " (skipped)");
                changed = true;
                break;
            }
        }
    }
}

}  // namespace

int compareVersions(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        auto part = [](const std::string& s, size_t* at) {
            long long n = 0;
            size_t k = *at;
            while (k < s.size() && isdigit((unsigned char)s[k]) && n < 1000000000LL) n = n * 10 + (s[k++] - '0');
            while (k < s.size() && s[k] != '.') ++k;
            *at = k < s.size() ? k + 1 : k;
            return n;
        };
        const long long x = part(a, &i), y = part(b, &j);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

std::vector<ModListEntry> readModList(const std::string& documents, std::string* problem) {
    std::vector<ModListEntry> out;
    if (problem) problem->clear();
    const std::string path = modListPath(documents);
    if (documents.empty() || !eden_fs_exists(path)) return out;
    std::string text;
    Json::Value root;
    Json::Error je;
    auto bad = [&](const std::string& why) { if (problem) *problem = why; out.clear(); return out; };
    if (!readPackFile(path, &text)) return bad("cannot read it");
    if (!Json::parse(text.data(), text.size(), &root, &je)) return bad("JSON at byte " + std::to_string(je.offset) + ": " + je.message);
    const Json::Value* pv = root.isObject() ? root.get("packs") : NULL;
    if (!pv || !pv->isArray()) return bad("no \"packs\" array");
    std::set<std::string> seen;
    for (const Json::Value& e : pv->arr) {
        const Json::Value* id = e.isObject() ? e.get("id") : NULL;
        const Json::Value* en = e.isObject() ? e.get("enabled") : NULL;
        if (!id || !id->isString() || !localOk(id->str) || (en && !en->isBool())) continue;   // a bad entry is dropped
        if (!seen.insert(id->str).second) continue;
        out.push_back(ModListEntry{id->str, en ? en->b : true});
    }
    return out;
}

bool writeModList(const std::string& documents, const std::vector<ModListEntry>& list) {
    if (documents.empty() || !eden_fs_make_dirs(documents + "/Packs")) return false;
    std::string t = "{\"format\": 1, \"packs\": [";
    for (size_t i = 0; i < list.size(); ++i)
        t += std::string(i ? ",\n  " : "\n  ") + "{\"id\": \"" + list[i].id + "\", \"enabled\": " + (list[i].enabled ? "true" : "false") + "}";
    t += "\n]}\n";
    return eden_fs_write_atomic(modListPath(documents), t.data(), t.size());   // QA.17: + fsync, no copy fallback
}

// ---- K.7-2b: setting values (V15)
SettingValue settingDefault(const ModSetting& st) {
    SettingValue v;
    v.b = st.defBool;
    v.n = st.defNum;
    v.s = st.defText;
    return v;
}

bool testSettingsInPack = false;

std::string settingsFilePath(const std::string& documents, const std::string& packId) {
    if (testSettingsInPack) return documents + "/Packs/" + packId + "/settings.json";
    return documents + "/Packs/.settings/" + packId + ".json";
}

namespace {
// The stored value for `st` when it passes the schema (a slider is snapped to its step), else false.
bool settingFromJson(const ModSetting& st, const Json::Value& j, SettingValue* out) {
    if (st.type == "toggle") {
        if (!j.isBool()) return false;
        out->b = j.b;
    } else if (st.type == "slider") {
        if (!j.isNumber() || j.num < st.min || j.num > st.max) return false;
        const double v = snapToStep(j.num, st.min, st.max, st.step);
        if (fabs(v - j.num) > st.step * 1e-4) return false;
        out->n = v;
    } else if (st.type == "choice") {
        if (!j.isString() || std::find(st.options.begin(), st.options.end(), j.str) == st.options.end()) return false;
        out->s = j.str;
    } else if (st.type == "text") {
        if (!j.isString() || j.str.size() > (size_t)st.maxLen) return false;
        for (unsigned char c : j.str) if (c < 0x20 || c == 0x7f) return false;
        out->s = j.str;
    } else return false;
    return true;
}
// The file's "values" object (members kept in order); empty when the file is absent or unreadable.
Json::Value readValuesObject(const std::string& path) {
    Json::Value v;
    v.type = Json::Object;
    std::string text;
    Json::Value root;
    Json::Error je;
    if (!readPackFile(path, &text) || !Json::parse(text.data(), text.size(), &root, &je) || !root.isObject()) return v;
    const Json::Value* vals = root.get("values");
    if (vals && vals->isObject()) v = *vals;
    return v;
}
}  // namespace

std::vector<SettingValue> settingValues(const std::string& documents, const ModPack& pk) {
    std::vector<SettingValue> out;
    const Json::Value vals = pk.settings.empty() ? Json::Value() : readValuesObject(settingsFilePath(documents, pk.id));
    for (const ModSetting& st : pk.settings) {
        SettingValue v = settingDefault(st);
        const Json::Value* j = vals.isObject() ? vals.get(st.id.c_str()) : NULL;
        SettingValue got = v;
        if (j && !st.id.empty() && settingFromJson(st, *j, &got)) v = got;
        out.push_back(v);
    }
    return out;
}

bool saveSetting(const std::string& documents, const ModPack& pk, size_t index, const SettingValue& v) {
    if (documents.empty() || pk.id.empty() || index >= pk.settings.size() || pk.settings[index].type == "heading") return false;
    const ModSetting& st = pk.settings[index];
    Json::Value j;
    if (st.type == "toggle") { j.type = Json::Bool; j.b = v.b; }
    else if (st.type == "slider") {
        j.type = Json::Number;
        j.num = snapToStep(v.n, st.min, st.max, st.step);
    } else {
        j.type = Json::String;
        j.str = v.s.size() > (size_t)(st.type == "text" ? st.maxLen : 64) ? v.s.substr(0, (size_t)st.maxLen) : v.s;
    }
    SettingValue check;
    if (!settingFromJson(st, j, &check)) return false;   // a choice that is not an option, text with control bytes
    Json::Value vals = readValuesObject(settingsFilePath(documents, pk.id));
    bool found = false;
    for (Json::Member& m : vals.obj)
        if (m.first == st.id) { m.second = j; found = true; }
    if (!found) vals.obj.push_back(Json::Member(st.id, j));
    Json::Value root;
    root.type = Json::Object;
    Json::Value fmt;
    fmt.type = Json::Number;
    fmt.num = 1;
    root.obj.push_back(Json::Member("format", fmt));
    root.obj.push_back(Json::Member("values", vals));
    const std::string text = Json::write(root) + "\n";
    if (!eden_fs_make_dirs(testSettingsInPack ? documents + "/Packs/" + pk.id : documents + "/Packs/.settings")) return false;
    return eden_fs_write_atomic(settingsFilePath(documents, pk.id), text.data(), text.size());
}

std::vector<ModPack> scanPacks(const std::string& documents, std::vector<std::string>* lines) {
    std::vector<ModPack> v;
    std::string problem;
    const std::vector<ModListEntry> list = readModList(documents, &problem);
    if (!problem.empty()) lines->push_back("mods.json: " + problem + " (ignored: every pack is enabled)");
    for (const PackDir& pd : packDirs(documents)) {
        ModPack pk;
        pk.dir = pd.dir;
        pk.folder = baseName(pd.dir);
        pk.fromExtraDir = pd.extra;
        std::string text;
        if (!readPackFile(pd.dir + "/pack.json", &text)) {
            lines->push_back(pk.folder + ": no pack.json (skipped)");
            continue;
        }
        compileMod(text.data(), text.size(), pd.dir, pk.folder, &pk);
        pk.state = pk.refused ? PACK_REFUSED : PACK_LOADED;
        v.push_back(std::move(pk));
    }
    // The enable list orders the Packs/ folders (listed ones in list order, then the rest by name; stable)
    // and switches packs off. --packs= folders stay first.
    auto rank = [&](const ModPack& pk) -> size_t {
        if (pk.fromExtraDir) return 0;
        for (size_t i = 0; i < list.size(); ++i) if (!pk.id.empty() && list[i].id == pk.id) return i + 1;
        return list.size() + 1;
    };
    std::stable_sort(v.begin(), v.end(), [&](const ModPack& a, const ModPack& b) { return rank(a) < rank(b); });
    for (ModPack& pk : v) {
        const size_t r = rank(pk);
        if (pk.state == PACK_LOADED && r >= 1 && r <= list.size() && !list[r - 1].enabled) {
            pk.state = PACK_DISABLED;
            pk.refused = true;
        }
    }
    std::map<std::string, std::string> idFolder;   // pack id -> the folder that loaded it
    for (ModPack& pk : v) {
        if (pk.state != PACK_LOADED) continue;
        if (idFolder.count(pk.id)) {
            lines->push_back(pk.folder + ": the pack id \"" + pk.id + "\" is already loaded from " + idFolder[pk.id] + " (skipped)");
            pk.refused = true;
            pk.state = PACK_REFUSED;
        } else idFolder[pk.id] = pk.folder;
    }
    resolveRequires(v, lines);
    // Conflicts (either side may declare one): the pack earlier in load order wins.
    for (size_t i = 0; i < v.size(); ++i) {
        ModPack& pk = v[i];
        if (pk.state != PACK_LOADED) continue;
        for (size_t j = 0; j < i; ++j) {
            const ModPack& q = v[j];
            if (q.state != PACK_LOADED) continue;
            bool c = false;
            for (const ModRequire& r : pk.conflicts) c |= r.id == q.id;
            for (const ModRequire& r : q.conflicts) c |= r.id == pk.id;
            if (!c) continue;
            pk.state = PACK_CONFLICT;
            pk.refused = true;
            pk.why = "conflicts with \"" + q.id + "\"";
            lines->push_back(pk.folder + ": " + pk.why + " (skipped)");
            break;
        }
    }
    resolveRequires(v, lines);
    return v;
}

namespace {
// The stored list, then the installed (Packs/) packs it does not name yet, in scan order (enabled). A stored
// entry is never rebuilt from the scan: a pack that is off and broken, or not installed, stays as written.
std::vector<ModListEntry> currentList(const std::string& documents, const std::vector<ModPack>& v) {
    std::vector<ModListEntry> out = readModList(documents);
    std::set<std::string> have;
    for (const ModListEntry& e : out) have.insert(e.id);
    for (const ModPack& pk : v)
        if (!pk.fromExtraDir && !pk.id.empty() && have.insert(pk.id).second) out.push_back(ModListEntry{pk.id, true});
    return out;
}
std::set<std::string> installedIds(const std::vector<ModPack>& v) {
    std::set<std::string> ids;
    for (const ModPack& pk : v) if (!pk.fromExtraDir && !pk.id.empty()) ids.insert(pk.id);
    return ids;
}
}  // namespace

bool setPackEnabled(const std::string& documents, const std::string& id, bool enabled) {
    std::vector<std::string> lines;
    const std::vector<ModPack> v = scanPacks(documents, &lines);
    if (!installedIds(v).count(id)) return false;
    std::vector<ModListEntry> list = currentList(documents, v);
    for (ModListEntry& e : list) if (e.id == id) e.enabled = enabled;
    return writeModList(documents, list);
}

bool movePack(const std::string& documents, const std::string& id, int delta) {
    std::vector<std::string> lines;
    const std::vector<ModPack> v = scanPacks(documents, &lines);
    std::vector<ModListEntry> list = currentList(documents, v);
    const std::set<std::string> installed = installedIds(v);
    std::vector<size_t> slots;   // only installed packs move, among their own places in the list
    long at = -1;
    for (size_t i = 0; i < list.size(); ++i) {
        if (!installed.count(list[i].id)) continue;
        if (list[i].id == id) at = (long)slots.size();
        slots.push_back(i);
    }
    const long to = at + (delta < 0 ? -1 : 1);
    if (at < 0 || to < 0 || to >= (long)slots.size()) return false;
    std::swap(list[slots[(size_t)at]], list[slots[(size_t)to]]);
    return writeModList(documents, list);
}

bool removePackFolder(const std::string& documents, const std::string& folder) {
    if (documents.empty() || folder.empty() || folder[0] == '.' || folder.find('/') != std::string::npos ||
        folder.find('\\') != std::string::npos)
        return false;
    const std::string d = documents + "/Packs/" + folder;
    if (!eden_fs_is_dir(d) || !eden_fs_exists(d + "/pack.json")) return false;
    return eden_fs_remove_tree(d);
}

void setExtraPackDirs(const std::vector<std::string>& dirs) { g_extraDirs = dirs; }
const ModReport& modReport() { return g_report; }
int packIconByName(const std::string& name) {
    for (size_t i = 0; i < g_report.icons.size(); ++i)
        if (g_report.icons[i].name == name) return GLW::UIICON_PACK_BASE + (int)i;
    return -1;
}

// K.8-7: `scripts reload`. The loaded pack's listed script files, read again under compileMod's caps and refusals;
// pack.json, tiles and blocks are not touched (the hash stays the world-entry one).
bool rereadScripts(const std::string& id, std::vector<std::string>* lines) {
    for (ModPack& pk : g_report.packs) {
        if (pk.state != PACK_LOADED || pk.id != id) continue;
        std::vector<ModScriptSrc> fresh;
        size_t total = 0;
        bool ok = true;
        for (const ModScriptSrc& s : pk.scripts) {
            std::string bytes, why;
            if (!readScriptFile(pk.dir, s.path, &bytes, &why)) { lines->push_back("script \"" + s.path + "\": " + why); ok = false; continue; }
            total += bytes.size();
            fresh.push_back(ModScriptSrc{s.path, bytes});
        }
        if (ok && total > SCRIPTS_MAX_BYTES) { lines->push_back("\"scripts\" add up to more than 1 MiB"); ok = false; }
        if (ok) pk.scripts.swap(fresh);   // else: the sources read at world entry stay
        if (ok) readPrefabFiles(pk.dir, &pk.prefabs, [&](const std::string& s) { lines->push_back(s); });
        return ok;
    }
    return true;
}

std::string modsHash() {
    std::string text;
    for (const ModPack& pk : g_report.packs)
        if (pk.state == PACK_LOADED) text += pk.id + " " + pk.version + " " + pk.hash + "\n";
    if (text.empty()) return "";
    emod::Sha256 sha;
    sha.update(text.data(), text.size());
    uint8_t d[32];
    sha.final(d);
    return hexOf(d, 32);
}

std::vector<WorldMod> worldMods(const std::string& documents) {
    std::map<std::string, int> count;
    for (int id = STOCK_BLOCK_MAX + 1; id < BLOCK_IDS; ++id) {
        const char* n = BlockRegistry::nameOf(id);
        const char* c = n ? strchr(n, ':') : NULL;
        if (c) count[std::string(n, c - n)]++;
    }
    std::vector<WorldMod> out;
    std::vector<std::string> lines;
    std::vector<ModPack> installed;
    bool scanned = false;
    for (const auto& kv : count) {
        WorldMod m{kv.first, WMOD_MISSING, kv.second};
        for (const ModPack& pk : g_report.packs) if (pk.state == PACK_LOADED && pk.id == kv.first) m.state = WMOD_LOADED;
        if (m.state == WMOD_MISSING) {
            if (!scanned) { installed = scanPacks(documents, &lines); scanned = true; }
            for (const ModPack& pk : installed) if (pk.id == kv.first) m.state = WMOD_DISABLED;
        }
        out.push_back(m);
    }
    return out;
}

namespace {

// Atlas slots for pack tiles, first use first, block by block.
struct TilePlacer {
    struct Placed { int atlas, index, pack, tile; };
    std::vector<Placed> placed;
    std::map<std::tuple<int, int, int>, int> slot;   // (pack, local tile, atlas) -> index
    int next[3] = {0, ATLAS1_FREE_FIRST, ATLAS2_FREE_FIRST};

    static int width(int atlas) { return atlas == 2 ? (int)ATLAS2_FRAMES : 1; }   // an atlas2 tile is an 8-frame strip
    int at(int pack, int local, int atlas) const { return slot.at(std::make_tuple(pack, local, atlas)); }

    // Places the block's pack tiles, and in atlas 1 their twins, that have no slot yet. False, and nothing
    // placed, when they do not all fit.
    bool place(int pi, const ModPack& pk, const ModBlockSrc& mb, int atlas) {
        std::vector<int> need;
        auto want = [&](int local) {
            if (!slot.count(std::make_tuple(pi, local, atlas)) && std::find(need.begin(), need.end(), local) == need.end())
                need.push_back(local);
        };
        for (const ModFace& f : mb.faces) {
            if (f.local < 0) continue;
            want(f.local);
            if (atlas == 1 && pk.tiles[f.local].twin >= 0) want(pk.tiles[f.local].twin);
        }
        if (next[atlas] + (int)need.size() * width(atlas) > ATLAS_TILES) return false;
        for (int local : need) {
            const int index = next[atlas];
            next[atlas] += width(atlas);
            slot[std::make_tuple(pi, local, atlas)] = index;
            placed.push_back(Placed{atlas, index, pi, local});
            g_report.tiles.push_back(LoadedTile{atlas, index, pk.id + ":" + pk.tiles[local].name});
        }
        return true;
    }
};

// Undoes the previous load: its definitions, its report and the twins of the mod tiles.
void clearMods(bool session) {
    for (const std::string& n : g_registered) BlockRegistry::unregisterDef(n);
    g_registered.clear();
    g_report = ModReport();
    g_report.ran = true;
    g_report.session = session;
    for (int i = ATLAS1_FREE_FIRST; i < ATLAS_TILES; ++i) { tileTwin[i] = 0; tileParticleArt[i] = 0; }
}

// The loaded packs' icons, ICONS_PER_WORLD at most: the report's list and, cell by cell, their pixels.
std::vector<const uint8_t*> collectIcons() {
    std::vector<const uint8_t*> px;
    for (int pi = 0; pi < (int)g_report.packs.size(); ++pi) {
        const ModPack& pk = g_report.packs[pi];
        if (pk.state != PACK_LOADED) continue;
        for (const ModIconSrc& ic : pk.icons) {
            if (g_report.icons.size() >= (size_t)ICONS_PER_WORLD) {
                loaderLine("%s: icon \"%s\": a world has at most %d pack icons (skipped)", pk.folder.c_str(), ic.name.c_str(), (int)ICONS_PER_WORLD);
                continue;
            }
            g_report.icons.push_back(LoadedIcon{pk.id + ":" + ic.name, pi});
            px.push_back(ic.rgba.data());
        }
    }
    return px;
}

void registerBlock(int pi, const ModBlockSrc& mb, TilePlacer& placer) {
    const ModPack& pk = g_report.packs[pi];
    const int atlas = (mb.info & IS_ATLAS2) ? 2 : 1;
    BlockRegistry::BlockDef def;
    static_cast<BlockRow&>(def) = block_row_missing();   // no picker BT or TNT mapping; the rest below
    def.name = pk.id + ":" + mb.id;
    def.fallbackType = mb.fallbackType;
    def.fallbackPaint = mb.fallbackPaint;
    def.info = mb.info;
    memcpy(def.color, mb.color, 3);
    def.soundSet = mb.soundSet;
    def.paintArt = mb.paintArt;
    const bool fits = placer.place(pi, pk, mb, atlas);
    if (!fits) {   // over budget: the missing texture, drawn from atlas 1
        def.info &= ~IS_ATLAS2;
        for (int i = 0; i < 6; ++i) def.faces[i] = TEX_MISSING;
        loaderLine("%s: block \"%s\": no free atlas tile (%d opaque and %d transparent are taken): "
                   "drawn as the missing texture", pk.folder.c_str(), mb.id.c_str(),
                   ATLAS_TILES - ATLAS1_FREE_FIRST, (ATLAS_TILES - ATLAS2_FREE_FIRST) / ATLAS2_FRAMES);
    } else for (int i = 0; i < 6; ++i) {
        const ModFace& f = mb.faces[i];
        def.faces[i] = f.local < 0 ? f.eden : placer.at(pi, f.local, atlas);
        if (atlas == 1 && f.local >= 0 && pk.tiles[f.local].twin >= 0)
            tileTwin[def.faces[i]] = (uint8_t)placer.at(pi, pk.tiles[f.local].twin, 1);
    }
    if (BlockRegistry::registerDef(def)) {
        g_registered.push_back(def.name);
        g_report.blocks.push_back(LoadedBlock{def.name, pi, mb.picker, !fits});
    }
}

// Hands the tiles' and icons' pixels over (Resources and GLW copy them), then frees the report's.
void uploadArt(const std::vector<TilePlacer::Placed>& placed, const std::vector<const uint8_t*>& iconPx) {
    std::vector<Resources::AtlasTile> upload;
    for (const TilePlacer::Placed& p : placed)
        for (int f = 0; f < TilePlacer::width(p.atlas); ++f)
            upload.push_back(Resources::AtlasTile{p.atlas, p.index + f, g_report.packs[p.pack].tiles[p.tile].rgba.data()});
    if (Resources::getResources) Resources::getResources->setModTiles(upload);
    GLW::setPackIcons(iconPx);   // replaces (and frees) the last world's atlas
    for (ModPack& pk : g_report.packs) {
        for (ModTileSrc& t : pk.tiles) std::vector<uint8_t>().swap(t.rgba);
        for (ModIconSrc& ic : pk.icons) std::vector<uint8_t>().swap(ic.rgba);
    }
}

void printReport() {
    for (const ModPack& pk : g_report.packs)
        for (const std::string& l : pk.lines) fprintf(stderr, "[pack] %s\n", l.c_str());
    for (const std::string& l : g_report.lines) fprintf(stderr, "[pack] %s\n", l.c_str());
    if (!g_report.packs.empty())
        fprintf(stderr, "[pack] mod packs: %zu folder(s), %zu block(s), %zu tile(s)\n", g_report.packs.size(),
                g_report.blocks.size(), g_report.tiles.size());
}

}  // namespace

void loadMods(const std::string& documents, bool session) {
    clearMods(session);
    if (!session) g_report.packs = scanPacks(documents, &g_report.lines);
    const std::vector<const uint8_t*> iconPx = collectIcons();
    TilePlacer placer;
    for (int pi = 0; pi < (int)g_report.packs.size(); ++pi)
        if (g_report.packs[pi].state == PACK_LOADED)
            for (const ModBlockSrc& mb : g_report.packs[pi].blocks) registerBlock(pi, mb, placer);
    uploadArt(placer.placed, iconPx);
    printReport();
}

}  // namespace ContentPack
