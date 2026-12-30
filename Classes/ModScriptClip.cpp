//
//  ModScriptClip.cpp
//  Emod -- the building tools for mod scripts: a clip is a Region::Clip a script holds. docs/scripting.md "Clips".
//
#include "ModScriptInternal.h"
#include "BlockRegistry.h"
#include "BuildTools.h"
#include "CmdScript.h"
#include "Globals.h"
#include "MpWorld.h"
#include "Prefab.h"
#include "Region.h"
#include "RegionUndo.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <new>

namespace ModScript {
namespace {

const char* const kClipMeta = "emod.clip";
enum { CLIP_CELLS_MAX = 64 * 64 * 64, TITLE_MAX = 24, COLOUR_MAX = 54 };
const char* const kNoRoom = "not enough memory for the clip";
const char* const kToolsOff = "building tools are off";

struct ClipUD {
    Region::Clip k;
    size_t held = 0;       // bytes charged to the pack
    bool edited = false;   // by clip:set, which can leave half a door or paint on air
};

size_t bytesOf(const Region::Clip& k) {
    return 2 * k.cells() + k.columns.size() + k.hosts.size() * sizeof k.hosts[0] + k.names.size() * 128 + k.signs.size() * sizeof k.signs[0] +
           k.cmds.size() * sizeof k.cmds[0];
}
int no(lua_State* L, const std::string& why) {
    lua_pushboolean(L, 0);
    lua_pushlstring(L, why.data(), why.size());
    return 2;
}
// A paused call starts over: its arguments are still on the stack.
template <lua_CFunction F> int again(lua_State* L, int, lua_KContext) { return F(L); }

ClipUD* clipArg(lua_State* L) { return (ClipUD*)luaL_checkudata(L, 1, kClipMeta); }
ClipUD* newClip(lua_State* L) {
    ClipUD* u = new (lua_newuserdatauv(L, sizeof(ClipUD), 0)) ClipUD();
    luaL_setmetatable(L, kClipMeta);
    return u;
}
bool charge(lua_State* L, ClipUD* u, size_t bytes) {
    if (!chargeMem(L, u->held, bytes)) return false;
    u->held = bytes;
    return true;
}
void drop(lua_State* L, ClipUD* u) {
    u->k = Region::Clip();
    charge(L, u, 0);
}
// The clip just filled, on top of the stack, or why not.
int give(lua_State* L, ClipUD* u, bool ok, const std::string& why) {
    if (ok) { u->k.hosts.shrink_to_fit(); u->k.signs.shrink_to_fit(); u->k.cmds.shrink_to_fit(); }
    if (ok && charge(L, u, bytesOf(u->k))) return 1;
    drop(L, u);
    return no(L, ok ? kNoRoom : why);
}

void tidy(ClipUD* u) {
    if (u->edited) Region::tidy(u->k);
    u->edited = false;
}

int clipGc(lua_State* L) {
    ClipUD* u = clipArg(L);
    charge(L, u, 0);
    u->~ClipUD();
    return 0;
}
int clipToString(lua_State* L) {
    const Region::Clip& k = clipArg(L)->k;
    lua_pushfstring(L, "clip %dx%dx%d", k.nx, k.ny, k.nz);
    return 1;
}
int clipSize(lua_State* L) {
    const Region::Clip& k = clipArg(L)->k;
    lua_pushinteger(L, k.nx);
    lua_pushinteger(L, k.ny);
    lua_pushinteger(L, k.nz);
    return 3;
}
// The cell (x, y, z) of arguments 2 to 4, counted from 0 at the lowest corner. -1: not one of the clip's.
int cellArg(lua_State* L, const Region::Clip& k) {
    const int x = coordArg(L, 2), y = coordArg(L, 3), z = coordArg(L, 4);
    if (x < 0 || y < 0 || z < 0 || x >= k.nx || y >= k.ny || z >= k.nz || !k.has(x, z)) return -1;
    return k.at(x, z, y);
}
int clipGet(lua_State* L) {
    const Region::Clip& k = clipArg(L)->k;
    const int at = cellArg(L, k);
    if (at < 0) return 0;
    const int t = k.types[at];
    const Region::LocalName* name = NULL;   // the clip's number for a mod block, not the world's
    for (const Region::LocalName& l : k.names) if (l.id == t) name = &l;
    if (name && !name->name.empty()) lua_pushlstring(L, name->name.data(), name->name.size());
    else pushBlock(L, t);
    lua_pushinteger(L, k.paints[at]);
    return 2;
}

// The clip's own number for a mod block; the world gives it one when it is first pasted. -1: *why.
int localId(lua_State* L, ClipUD* u, const std::string& name, std::string* why) {
    Region::LocalName l = {0, TYPE_STONE, 0, name};
    bool used[256] = {};
    for (const Region::LocalName& o : u->k.names) {
        if (o.name == name) return o.id;
        used[o.id] = true;
    }
    int id = BlockRegistry::FIRST_LOCAL;
    while (id < 256 && used[id]) ++id;
    if (id == 256) { *why = "too many different mod blocks in the clip"; return -1; }
    if (const BlockRegistry::BlockDef* d = BlockRegistry::findDef(name)) { l.standType = d->fallbackType; l.standPaint = d->fallbackPaint; }
    else BlockRegistry::fallbackOf(BlockRegistry::idOf(name), &l.standType, &l.standPaint);
    l.id = (uint8_t)id;
    if (!charge(L, u, u->held + 128)) { *why = kNoRoom; return -1; }
    u->k.names.push_back(l);
    return id;
}

// clip:set(x, y, z, block [, colour]) -> true, or false, why
int clipSet(lua_State* L) {
    ClipUD* u = clipArg(L);
    Region::Clip& k = u->k;
    const int at = cellArg(L, k);
    std::string word = wordArg(L, 5), why;
    for (char& c : word) c = (char)std::tolower((unsigned char)c);
    const lua_Integer colour = luaL_optinteger(L, 6, 0);
    if (colour < 0 || colour > COLOUR_MAX) return luaL_argerror(L, 6, "a colour from 0 to 54");
    int t = CmdScript::blockByName(word.c_str());
    if (t < 0 && !BlockRegistry::findDef(word)) return luaL_error(L, "Unknown block: %s", word.c_str());
    if (at < 0) return no(L, "outside the clip");
    if (t < 0 || t >= BlockRegistry::FIRST_LOCAL) {
        t = localId(L, u, t < 0 ? word : BlockRegistry::nameOf(t), &why);
        if (t < 0) return no(L, why);
    } else if (t == TYPE_BEDROCK || t == TYPE_CUSTOM || (blockinfo[t] & (IS_DOOR | IS_PORTAL))) {
        return no(L, "that block can't be set in a clip");
    }
    if (k.types[at] == TYPE_CUSTOM) {
        const auto h = std::lower_bound(k.hosts.begin(), k.hosts.end(), at, [](const Region::Clip::Host& a, int i) { return a.at < i; });
        if (h != k.hosts.end() && h->at == at) k.hosts.erase(h);
    }
    if (t != TYPE_STEEL) std::erase_if(k.cmds, [at](const auto& c) { return c.at == at; });   // a command block is steel
    k.types[at] = (uint8_t)t;
    k.paints[at] = (uint8_t)colour;
    u->edited = true;
    lua_pushboolean(L, 1);
    return 1;
}

// A 64x64x64 copy or turn takes about as long as 50,000 instructions of Lua.
long worth(size_t cells) { return 500 + (long)(cells / 4); }

// clip:turn() / clip:flip("x" | "z") -> the clip
int clipTurn(lua_State* L) {
    Region::Clip& k = clipArg(L)->k;
    if (mustPause(L)) return lua_yieldk(L, 0, 0, again<clipTurn>);
    spend(L, worth(k.cells()));
    Region::turn(k);
    k.hosts.shrink_to_fit();
    lua_settop(L, 1);
    return 1;
}
int clipFlip(lua_State* L) {
    static const char* const kAxes[] = {"x", "z", NULL};
    Region::Clip& k = clipArg(L)->k;
    const int axis = luaL_checkoption(L, 2, NULL, kAxes);
    if (mustPause(L)) return lua_yieldk(L, 0, 0, again<clipFlip>);
    spend(L, worth(k.cells()));
    Region::flip(k, axis == 0);
    k.hosts.shrink_to_fit();
    lua_settop(L, 1);
    return 1;
}

void pasteOptions(lua_State* L, int i, bool* air, bool* undo) {
    if (lua_isnoneornil(L, i)) return;
    luaL_checktype(L, i, LUA_TTABLE);
    lua_pushnil(L);
    while (lua_next(L, i)) {
        const char* key = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "?";
        bool* to = !std::strcmp(key, "air") ? air : !std::strcmp(key, "undo") ? undo : NULL;
        if (!to) luaL_error(L, "clip:paste: %s: unknown key", key);
        if (!lua_isboolean(L, -1)) luaL_error(L, "clip:paste: %s must be true or false", key);
        *to = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }
}

// clip:paste(x, y, z [, {air = true, undo = false}]) -> cells, or false, why. One a frame over all packs, for all of the
// frame's world-edit budget: one of this size is many times that, so it is not counted by the cell.
int clipPaste(lua_State* L) {
    ClipUD* u = clipArg(L);
    const int x = coordArg(L, 2), y = coordArg(L, 3), z = coordArg(L, 4);
    bool air = true, undo = false;
    pasteOptions(L, 5, &air, &undo);
    if (!worldOpen()) return luaL_error(L, "no world is open");
    if (MpWorld::active()) return luaL_error(L, "not in a multiplayer world");
    Pack* p = packOf(L);
    if (undo) {
        if (!BuildTools::available()) return no(L, kToolsOff);
        if (g_clock < p->undoNext) {   // a loop would push the player's own edits out of the history
            if (g_leaving || !lua_isyieldable(L)) return no(L, "this pack pasted with undo less than 1 s ago");
            lua_pushnumber(L, p->undoNext - g_clock);
            return lua_yieldk(L, 1, 0, again<clipPaste>);
        }
    }
    if (!CmdScript::takeWork()) {
        if (g_leaving) return no(L, "the world is closing: its world-edit budget is spent");
        if (!lua_isyieldable(L)) return luaL_error(L, "this frame's world-edit budget is spent (an edit inside a callback that can't pause)");
        return lua_yieldk(L, 0, 0, again<clipPaste>);
    }
    tidy(u);
    const int flags = air ? 0 : Region::SKIP_AIR;
    Region::Result r;
    std::string why;
    if (undo) {
        p->undoNext = g_clock + 1;
        if (!RegionUndo::edit(x, z, y, u->k, flags, NULL, &r, &why)) return no(L, why);
    } else {
        if (!Region::write(x, z, y, u->k, flags, NULL, &r, &why)) return no(L, why);
        RegionUndo::liftPlayer();
    }
    g_stats.edits++;
    lua_pushinteger(L, r.cells);
    return 1;
}

// clip:offer(title) -> true, or false, why
int clipOffer(lua_State* L) {
    ClipUD* u = clipArg(L);
    const std::string title = shortText(L, 2, TITLE_MAX);
    if (title.empty()) return luaL_argerror(L, 2, "a title is needed");
    if (!worldOpen()) return luaL_error(L, "no world is open");
    if (g_leaving) return no(L, "the world is closing");
    Pack* p = packOf(L);
    if (g_clock < p->offerNext) return no(L, "this pack offered a clip less than 1 s ago");
    tidy(u);
    const std::vector<uint8_t>& t = u->k.types;
    if (std::all_of(t.begin(), t.end(), [](uint8_t v) { return v == TYPE_NONE; })) return no(L, "the clip is empty");
    std::string why;
    if (!BuildTools::offer(u->k, title, &why)) return no(L, why);
    p->offerNext = g_clock + 1;
    lua_pushboolean(L, 1);
    return 1;
}

const luaL_Reg kClipMethods[] = {{"size", clipSize}, {"get", clipGet}, {"set", clipSet}, {"turn", clipTurn}, {"flip", clipFlip},
                                 {"paste", clipPaste}, {"offer", clipOffer}, {NULL, NULL}};

bool tooBig(const Region::Box& b) {
    const long long area = (long long)b.nx * b.nz;
    return area > CLIP_CELLS_MAX || area * b.ny > CLIP_CELLS_MAX;
}
const char* const kTooBig = "Too big: at most 262144 blocks in a clip";

}  // namespace

// eden.copy(x1, y1, z1, x2, y2, z2) -> a clip, or false, why. Without arguments: the player's selection, in its shape.
int apiCopy(lua_State* L) {
    const bool selected = lua_isnone(L, 1);
    Region::Box b;
    if (!selected) {
        int c[6];
        for (int i = 0; i < 6; ++i) c[i] = coordArg(L, i + 1);
        b = {std::min(c[0], c[3]), std::min(c[2], c[5]), std::min(c[1], c[4]), std::abs(c[0] - c[3]) + 1, std::abs(c[2] - c[5]) + 1, std::abs(c[1] - c[4]) + 1};
    }
    if (!worldOpen()) return luaL_error(L, "no world is open");
    if (MpWorld::active()) return luaL_error(L, "not in a multiplayer world");
    if (selected) {
        if (!BuildTools::available()) return no(L, kToolsOff);
        if (BuildTools::corners() != 2) return no(L, "nothing is selected");
        b = BuildTools::box();
    }
    if (tooBig(b)) return no(L, kTooBig);
    if (mustPause(L)) return lua_yieldk(L, 0, 0, again<apiCopy>);
    const size_t cells = (size_t)b.nx * b.nz * b.ny;
    spend(L, worth(cells));
    ClipUD* u = newClip(L);
    if (!charge(L, u, 2 * cells)) return no(L, kNoRoom);
    std::string why;
    const bool ok = selected ? BuildTools::readBox(&u->k, 0, &why) : Region::read(b, &u->k, 0, &why);
    return give(L, u, ok, why);
}

// eden.prefab(name) -> a clip, or false, why
int apiPrefab(lua_State* L) {
    const std::string name = luaL_checkstring(L, 1);
    const ContentPack::ModPrefabSrc* src = NULL;
    if (const ContentPack::ModPack* mp = loadedPack(packOf(L)->id))
        for (const ContentPack::ModPrefabSrc& s : mp->prefabs) if (s.name == name) src = &s;
    if (!src) return no(L, "this pack has no prefabs/" + name + ".epfab");
    const uint8_t* data = (const uint8_t*)src->bytes.data();
    Region::Box b;
    std::string why;
    if (!Prefab::measure(data, src->bytes.size(), &b.nx, &b.nz, &b.ny, &why)) return no(L, why);
    if (tooBig(b)) return no(L, kTooBig);
    if (mustPause(L)) return lua_yieldk(L, 0, 0, again<apiPrefab>);
    const size_t cells = (size_t)b.nx * b.nz * b.ny;
    spend(L, 2 * worth(cells));   // it is unpacked too
    ClipUD* u = newClip(L);
    if (!charge(L, u, 2 * cells)) return no(L, kNoRoom);
    Prefab::Loaded l;
    const bool ok = Prefab::decode(data, src->bytes.size(), &l, &why);
    if (ok) u->k = std::move(l.clip);
    return give(L, u, ok, why);
}

// eden.selection() -> x1, y1, z1, x2, y2, z2 (the lowest corner first), nothing without two corners, or false, why
int apiSelection(lua_State* L) {
    if (!worldOpen()) return 0;
    if (!BuildTools::available()) return no(L, kToolsOff);
    if (BuildTools::corners() != 2) return 0;
    const Region::Box b = BuildTools::box();
    for (int v : {b.x, b.y, b.z, b.x + b.nx - 1, b.y + b.ny - 1, b.z + b.nz - 1}) lua_pushinteger(L, v);
    return 6;
}

void openClipMeta(lua_State* L) {
    luaL_newmetatable(L, kClipMeta);
    luaL_newlib(L, kClipMethods);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, clipGc);
    lua_setfield(L, -2, "__gc");
    lua_pushcfunction(L, clipToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushstring(L, kClipMeta);
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
}

}  // namespace ModScript
