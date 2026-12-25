//
//  ModScriptStore.cpp
//  Emod -- eden.store, the world's per-pack saved data (`.emod` record 13 MOD_DATA; docs/scripting.md "Saved data").
//
#include "ModScriptInternal.h"
#include "World.h"
#include "Console.h"
#include "EdenWorldStore.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

namespace ModScript {
namespace {

// ---- K.6-5: eden.store, the world's per-pack saved data (record 13 MOD_DATA; docs/scripting.md "Saved data") ----------
// Host-side, so it outlives a pack's Lua state (`scripts reload`) and a warp; loaded by FileManager::finishLoadOnMain,
// written into the next save's batch when dirty, dropped when the world closes (reset()). Each pack's entry is kept as
// the record's bytes until the pack first touches it, so a pack that is not loaded, or only reads, is written back
// verbatim. A blob (the runtime's encoding, below) is: u8 version 1, then per key in ascending byte order u8 klen
// (1..64), the key, a value. Value: tag 0 false | 1 true | 2 i64 | 3 f64 (finite) | 4 u32 len + bytes (<= 4 KiB)
// | 5 u16 n (<= 256) + n x (key value, value), a key value being tag 2 or tag 4 (1..64 bytes); integer keys
// ascending, then string keys in byte order. Tables nest <= 4 deep. Every number is exact: an integer stays one.
enum { STORE_KEY_MAX = 64, STORE_STRING_MAX = 4096, STORE_TABLE_MAX = 256, STORE_DEPTH_MAX = 4, STORE_BLOB_VERSION = 1 };
enum { SV_FALSE = 0, SV_TRUE, SV_INT, SV_FLOAT, SV_STRING, SV_TABLE };
struct StoreEntry {
    std::vector<uint8_t> raw;                       // the record's bytes for this pack (as loaded, or as last saved)
    bool decoded = false;                           // kv holds raw's keys (or raw did not decode: bad)
    bool bad = false;
    bool touched = false;                           // a set since the load / last save: raw is rebuilt from kv
    std::map<std::string, std::string> kv;          // key -> encoded value
    size_t size = 1;                                // the blob kv encodes to
};
std::map<std::string, StoreEntry> g_store;          // by pack id: ascending, the record's order
bool g_storeDirty = false;

void storePut(std::string& o, const void* p, size_t n) { o.append((const char*)p, n); }
void storePutU(std::string& o, uint64_t v, int bytes) { for (int i = 0; i < bytes; ++i) o.push_back((char)(uint8_t)(v >> (8 * i))); }

// A Lua value -> its encoding, or false with the why (never raises on a value: eden.store.set returns it).
bool storeEncodeKey(lua_State* L, int idx, std::string& out, std::string* why) {
    if (lua_type(L, idx) == LUA_TNUMBER && lua_isinteger(L, idx)) {
        out.push_back((char)SV_INT);
        storePutU(out, (uint64_t)lua_tointeger(L, idx), 8);
        return true;
    }
    if (lua_type(L, idx) == LUA_TSTRING) {
        size_t n;
        const char* k = lua_tolstring(L, idx, &n);
        if (n >= 1 && n <= STORE_KEY_MAX) {
            out.push_back((char)SV_STRING);
            storePutU(out, n, 4);
            storePut(out, k, n);
            return true;
        }
    }
    *why = "a table key must be a string of 1 to 64 bytes or an integer";
    return false;
}
bool storeEncodeValue(lua_State* L, int idx, int depth, std::string& out, std::string* why) {
    idx = lua_absindex(L, idx);
    switch (lua_type(L, idx)) {
    case LUA_TBOOLEAN: out.push_back((char)(lua_toboolean(L, idx) ? SV_TRUE : SV_FALSE)); return true;
    case LUA_TNUMBER:
        if (lua_isinteger(L, idx)) { out.push_back((char)SV_INT); storePutU(out, (uint64_t)lua_tointeger(L, idx), 8); return true; }
        else {
            const double d = lua_tonumber(L, idx);
            if (!std::isfinite(d)) { *why = "can't store a number that is not finite"; return false; }
            uint64_t b;
            std::memcpy(&b, &d, 8);
            out.push_back((char)SV_FLOAT);
            storePutU(out, b, 8);
            return true;
        }
    case LUA_TSTRING: {
        size_t n;
        const char* v = lua_tolstring(L, idx, &n);
        if (n > STORE_STRING_MAX) { *why = "can't store a string over 4096 bytes"; return false; }
        out.push_back((char)SV_STRING);
        storePutU(out, n, 4);
        storePut(out, v, n);
        return true;
    }
    case LUA_TTABLE: {
        if (depth >= STORE_DEPTH_MAX) { *why = "can't store tables nested more than 4 deep"; return false; }
        luaL_checkstack(L, 4, "eden.store");
        std::vector<std::pair<std::string, std::string> > ints, strs;   // (encoded key, encoded value)
        lua_pushnil(L);
        while (lua_next(L, idx)) {   // raw: metatables are not consulted
            if (ints.size() + strs.size() >= STORE_TABLE_MAX) { lua_pop(L, 2); *why = "can't store a table over 256 entries"; return false; }
            std::string k, v;
            if (!storeEncodeKey(L, -2, k, why) || !storeEncodeValue(L, -1, depth + 1, v, why)) { lua_pop(L, 2); return false; }
            (k[0] == SV_INT ? ints : strs).push_back(std::make_pair(k, v));
            lua_pop(L, 1);
        }
        auto ikey = [](const std::string& k) { int64_t v = 0; for (int i = 7; i >= 0; --i) v = (int64_t)(((uint64_t)v << 8) | (uint8_t)k[1 + i]); return v; };
        std::sort(ints.begin(), ints.end(), [&](const std::pair<std::string, std::string>& a, const std::pair<std::string, std::string>& b) { return ikey(a.first) < ikey(b.first); });
        // a string key is tag + u32 len + bytes: byte order of the bytes after the length
        std::sort(strs.begin(), strs.end(), [](const std::pair<std::string, std::string>& a, const std::pair<std::string, std::string>& b) { return a.first.compare(5, std::string::npos, b.first, 5, std::string::npos) < 0; });
        out.push_back((char)SV_TABLE);
        storePutU(out, ints.size() + strs.size(), 2);
        for (const auto& kv : ints) { out += kv.first; out += kv.second; }
        for (const auto& kv : strs) { out += kv.first; out += kv.second; }
        return true;
    }
    case LUA_TNIL: *why = "nil deletes a key: it is not stored"; return false;
    default:
        *why = luaL_testudata(L, idx, kCreatureMeta) ? std::string("can't store a creature handle") : std::string("can't store a ") + luaL_typename(L, idx);
        return false;
    }
}

// Checks one encoded value (bounds, tags, depth); `push` (with L) also builds it on L's stack.
bool storeDecodeValue(const uint8_t* p, size_t n, size_t* o, int depth, lua_State* L) {
    if (*o >= n) return false;
    const uint8_t tag = p[(*o)++];
    auto rdU = [&](int bytes, uint64_t* v) {
        if (n - *o < (size_t)bytes) return false;
        *v = 0;
        for (int i = bytes - 1; i >= 0; --i) *v = (*v << 8) | p[*o + i];
        *o += bytes;
        return true;
    };
    uint64_t v;
    switch (tag) {
    case SV_FALSE: case SV_TRUE: if (L) lua_pushboolean(L, tag == SV_TRUE); return true;
    case SV_INT: if (!rdU(8, &v)) return false; if (L) lua_pushinteger(L, (lua_Integer)(int64_t)v); return true;
    case SV_FLOAT: {
        if (!rdU(8, &v)) return false;
        double d;
        std::memcpy(&d, &v, 8);
        if (!std::isfinite(d)) return false;
        if (L) lua_pushnumber(L, d);
        return true;
    }
    case SV_STRING:
        if (!rdU(4, &v) || v > STORE_STRING_MAX || n - *o < v) return false;
        if (L) lua_pushlstring(L, (const char*)p + *o, (size_t)v);
        *o += (size_t)v;
        return true;
    case SV_TABLE: {
        if (depth >= STORE_DEPTH_MAX || !rdU(2, &v) || v > STORE_TABLE_MAX) return false;
        if (L) { luaL_checkstack(L, 4, "eden.store"); lua_createtable(L, 0, (int)v); }
        for (uint64_t i = 0; i < v; ++i) {
            const size_t k0 = *o;
            if (*o >= n || (p[*o] != SV_INT && p[*o] != SV_STRING)) return false;
            if (!storeDecodeValue(p, n, o, STORE_DEPTH_MAX, L)) return false;   // a key: no table, so any depth
            if (p[k0] == SV_STRING && (*o - k0 - 5 < 1 || *o - k0 - 5 > STORE_KEY_MAX)) return false;
            if (!storeDecodeValue(p, n, o, depth + 1, L)) return false;
            if (L) lua_rawset(L, -3);
        }
        return true;
    }
    }
    return false;
}

// raw -> kv (the keys' value bytes, unchecked by Lua). False: the blob breaks a rule (the entry starts empty).
bool storeDecodeBlob(const std::vector<uint8_t>& raw, std::map<std::string, std::string>& kv) {
    kv.clear();
    const uint8_t* p = raw.data();
    const size_t n = raw.size();
    if (n == 0) return true;   // no bytes: an empty store (this writer never writes one; another may)
    if (p[0] != STORE_BLOB_VERSION) return false;
    size_t o = 1;
    std::string last;
    while (o < n) {
        const size_t kl = p[o++];
        if (kl < 1 || kl > STORE_KEY_MAX || n - o < kl) return false;
        std::string k((const char*)p + o, kl);
        o += kl;
        if (!kv.empty() && !(last < k)) return false;
        const size_t v0 = o;
        if (!storeDecodeValue(p, n, &o, 0, NULL)) return false;
        kv[k] = std::string((const char*)p + v0, o - v0);
        last = k;
    }
    return true;
}
size_t storeBlobSize(const std::map<std::string, std::string>& kv) {
    size_t n = 1;
    for (const auto& e : kv) n += 1 + e.first.size() + e.second.size();
    return n;
}
// The bytes this entry goes out as at the next save (raw, or kv rebuilt).
size_t storeEntryBytes(const StoreEntry& e) { return e.touched ? (e.kv.empty() ? 0 : e.size) : e.raw.size(); }
bool storeEntryPresent(const StoreEntry& e) { return e.touched ? !e.kv.empty() : true; }
std::vector<uint8_t> storeBlob(const StoreEntry& e) {
    if (!e.touched) return e.raw;
    std::vector<uint8_t> b(1, (uint8_t)STORE_BLOB_VERSION);
    for (const auto& kv : e.kv) {
        b.push_back((uint8_t)kv.first.size());
        b.insert(b.end(), kv.first.begin(), kv.first.end());
        b.insert(b.end(), kv.second.begin(), kv.second.end());
    }
    return b;
}

StoreEntry* storeOf(Pack* p, bool create) {
    std::map<std::string, StoreEntry>::iterator it = g_store.find(p->id);
    if (it == g_store.end()) {
        if (!create) return NULL;
        it = g_store.insert(std::make_pair(p->id, StoreEntry())).first;
        it->second.decoded = true;
        it->second.touched = true;   // empty and touched: written only once it holds a key (a refused first set leaves nothing)
    }
    StoreEntry& e = it->second;
    if (!e.decoded) {
        e.decoded = true;
        if (!storeDecodeBlob(e.raw, e.kv)) {
            e.bad = true;
            e.kv.clear();
            Console::print(CmdScript::Sink::ERR, "[" + p->id + "] eden.store: this world's saved data for the pack does not decode (" +
                           std::to_string(e.raw.size()) + " B); it starts empty, and the old bytes are kept until the pack stores something");
        }
        e.size = storeBlobSize(e.kv);
    }
    return &e;
}

Pack* storePack(lua_State* L) {
    Pack* p = packOf(L);
    if (p->console) luaL_error(L, "eden.store belongs to a pack's scripts (the console has none)");
    if (!worldOpen() || g_session) luaL_error(L, "no world is open");
    return p;
}
const char* storeKeyArg(lua_State* L, size_t* n) {
    if (lua_type(L, 1) != LUA_TSTRING) luaL_typeerror(L, 1, "string");
    const char* k = lua_tolstring(L, 1, n);
    if (*n < 1 || *n > STORE_KEY_MAX) luaL_argerror(L, 1, "a store key is a string of 1 to 64 bytes");
    return k;
}
int apiStoreGet(lua_State* L) {
    Pack* p = storePack(L);
    size_t n;
    const std::string k(storeKeyArg(L, &n), n);
    StoreEntry* e = storeOf(p, false);
    std::map<std::string, std::string>::const_iterator it;
    size_t o = 0;
    if (!e || (it = e->kv.find(k)) == e->kv.end() ||
        !storeDecodeValue((const uint8_t*)it->second.data(), it->second.size(), &o, 0, L))   // checked at load
        lua_pushnil(L);
    return 1;
}
int apiStoreSet(lua_State* L) {
    Pack* p = storePack(L);
    size_t n;
    const std::string k(storeKeyArg(L, &n), n);
    luaL_checkany(L, 2);
    auto refuse = [&](const std::string& why) { lua_pushboolean(L, 0); lua_pushstring(L, why.c_str()); return 2; };
    std::string v, why;
    const bool del = lua_isnil(L, 2);
    if (!del && !storeEncodeValue(L, 2, 0, v, &why)) return refuse(why);
    StoreEntry* e = storeOf(p, !del);
    if (!e) { lua_pushboolean(L, 1); return 1; }     // deleting from a store that has nothing
    std::map<std::string, std::string>::iterator it = e->kv.find(k);
    const size_t old = it == e->kv.end() ? 0 : 1 + k.size() + it->second.size();
    if (del ? it == e->kv.end() : (it != e->kv.end() && it->second == v && !e->bad)) { lua_pushboolean(L, 1); return 1; }   // no change
    const size_t next = e->size - old + (del ? 0 : 1 + k.size() + v.size());
    if (!del) {
        if (next > emod::MOD_DATA_ENTRY_MAX) return refuse("this pack's store is full (64 KiB)");
        // the whole record: every pack's entry as it would go out, with this one at `next`
        size_t total = emod::MOD_DATA_HEAD, packs = 0;
        for (const auto& se : g_store) {
            const bool self = &se.second == e;
            if (!self && !storeEntryPresent(se.second)) continue;
            packs++;
            total += emod::MOD_DATA_ENTRY_HEAD + (self ? next : storeEntryBytes(se.second));
        }
        if (packs > emod::MOD_DATA_MAX_PACKS) return refuse("too many packs store data in this world (64)");
        if (total > emod::MOD_DATA_MAX) return refuse("this world's mod data is full (1 MiB)");
    }
    if (del) e->kv.erase(it);
    else e->kv[k] = v;
    e->size = next;
    e->touched = true;
    e->bad = false;
    if (!testStoreNotDirty) g_storeDirty = true;
    lua_pushboolean(L, 1);
    return 1;
}
int apiStoreKeys(lua_State* L) {
    Pack* p = storePack(L);
    StoreEntry* e = storeOf(p, false);
    lua_createtable(L, e ? (int)e->kv.size() : 0, 0);
    int i = 0;
    if (e)
        for (const auto& kv : e->kv) {
            lua_pushlstring(L, kv.first.data(), kv.first.size());
            lua_rawseti(L, -2, ++i);
        }
    return 1;
}

const luaL_Reg kStoreApi[] = {{"get", apiStoreGet}, {"set", apiStoreSet}, {"keys", apiStoreKeys}, {NULL, NULL}};

}  // namespace

void pushStoreApi(lua_State* L) {
    luaL_newlib(L, kStoreApi);
}

void storeClear() {
    g_store.clear();
    g_storeDirty = false;
}

// ---- K.6-5: the store's host side (FileManager)
void storeLoad(const uint8_t* rec, size_t n) {
    storeClear();
    if (!rec || g_session) return;   // a session world loads none (and writes none: storeNeedsSave)
    std::vector<emod::ModDataEntry> es;
    std::string why;
    if (!emod::mod_data_parse(rec, n, &es, &why)) {
        // The whole record is ignored and stays in the file until a pack stores something (then a valid one supersedes it).
        Console::print(CmdScript::Sink::ERR, "eden.store: this world's mod data record is ignored: " + why);
        std::fprintf(stderr, "emod: MOD_DATA ignored: %s\n", why.c_str());
        return;
    }
    for (emod::ModDataEntry& m : es) g_store[m.id].raw.swap(m.data);
}
bool storeNeedsSave() { return g_storeDirty && !g_session; }
void storeEncode(std::vector<uint8_t>& out) {
    std::vector<emod::ModDataEntry> es;
    for (const auto& se : g_store) {
        const StoreEntry& e = se.second;
        if (!storeEntryPresent(e)) continue;
        emod::ModDataEntry m;
        m.id = se.first;
        m.data = storeBlob(e);
        es.push_back(std::move(m));
    }
    emod::mod_data_build(es, out);
}
void storeSaved() {
    // the bytes just committed become each touched entry's raw (so the next save copies them, and an emptied one goes)
    for (std::map<std::string, StoreEntry>::iterator it = g_store.begin(); it != g_store.end();) {
        StoreEntry& e = it->second;
        if (e.touched) {
            if (e.kv.empty()) { it = g_store.erase(it); continue; }
            e.raw = storeBlob(e);
            e.touched = false;
        }
        ++it;
    }
    g_storeDirty = false;
}
size_t storeEntries() { return g_store.size(); }

}  // namespace ModScript
