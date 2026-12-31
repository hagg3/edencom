//
//  ModScriptApi.cpp
//  Emod -- eden.*, the functions a mod script calls (docs/scripting.md), and their docs/eden-api.lua lines.
//
#include "ModScriptInternal.h"
#include "Globals.h"
#include "World.h"
#include "Terrain.h"
#include "Hud.h"
#include "Player.h"
#include "Console.h"
#include "BlockRegistry.h"
#include "MpWorld.h"
#include "Weather.h"
#include "SignTool.h"
#include "Model.h"
#include "ActiveInput.h"
#include "Util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace ModScript {
namespace {

const char* const kEditMeta = "emod.edit";

// ---- the API (S8): world edits are command-block statements -----------------------------------------------
enum { K_SET = 0, K_COUNT, K_NONE, K_SPAWN };
struct CreatureUD { int slot; uint32_t gen; };   // K.6-4a
enum { CREATURES_RADIUS_MAX = 64, CREATURES_RESULTS_MAX = 64, LABEL_MAX = 24, VERB_MAX = 12, PAINT_MAX = 54 };
struct EditJob {
    std::shared_ptr<const CmdScript::Program> prog;
    CmdScript::Cursor at;
    int cells = 0, refused = 0, kind = K_NONE, ax = 0, ay = 0, az = 0;
    int spawnSlot = -1;        // K_SPAWN: the slot SpawnCreatureAt filled, and its generation then
    uint32_t spawnGen = 0;
    std::string firstRefusal;
};
struct CaptureSink : CmdScript::Sink {
    std::string* first;
    explicit CaptureSink(std::string* f) : first(f) {}
    void line(int kind, const std::string& t) override { if (kind == ERR && first->empty()) *first = t; }
};

int editGc(lua_State* L) {
    EditJob* j = (EditJob*)luaL_checkudata(L, 1, kEditMeta);
    j->~EditJob();
    return 0;
}

int editStep(lua_State* L, int status, lua_KContext ctx) {
    (void)status;
    EditJob* j = (EditJob*)lua_touserdata(L, (int)ctx);
    if (!worldOpen()) return luaL_error(L, "no world is open");
    CaptureSink sink(&j->firstRefusal);
    int lastSlot = -1;
    const uint32_t spawnsBefore = CreatureSpawns(&lastSlot);
    const bool done = CmdScript::runNow(j->prog, &j->at, j->ax, j->ay, j->az, &sink, &j->cells, &j->refused);
    if (j->kind == K_SPAWN && CreatureSpawns(&lastSlot) != spawnsBefore) {   // (one statement: nothing else spawns in this call)
        j->spawnSlot = lastSlot;
        j->spawnGen = CreatureGen(lastSlot);
    }
    if (!done && g_leaving) {   // K.6-2: there is no next frame; what is left is refused
        if (j->firstRefusal.empty()) j->firstRefusal = "the world is closing: its world-edit budget is spent";
    } else if (!done) {   // this frame's WORK_PER_FRAME is spent: carry on next frame (a block pauses the same way)
        if (!lua_isyieldable(L)) return luaL_error(L, "this frame's world-edit budget is spent (an edit inside a callback that can't pause)");
        return lua_yieldk(L, 0, ctx, editStep);
    }
    g_stats.edits++;
    const char* why = j->firstRefusal.empty() ? NULL : j->firstRefusal.c_str();
    switch (j->kind) {
    case K_SET:
        lua_pushboolean(L, j->refused == 0 && !why);
        if (why) lua_pushstring(L, why); else lua_pushnil(L);
        return 2;
    case K_SPAWN:   // K.6-4a: a handle, or false, why (a spawn that did nothing used to return true)
        if (!why && j->spawnSlot >= 0) {
            pushCreature(L, j->spawnSlot, j->spawnGen);
            return 1;
        }
        lua_pushboolean(L, 0);
        lua_pushstring(L, why ? why : !CREATURES_ON ? "creatures are off" : !CreatureSlotFree() ? "every creature slot is in use" : "that spot isn't loaded");
        return 2;
    case K_COUNT:
        lua_pushinteger(L, j->cells);
        lua_pushinteger(L, j->refused);
        if (why) lua_pushstring(L, why); else lua_pushnil(L);
        return 3;
    default:
        lua_pushboolean(L, !why);
        return 1;
    }
}

// Parses `line` the console's way (no console verbs) and runs it at once, anchored at (ax, ay, az). `single`: a
// wrapper's one statement, in the API's own terms (ParseOptions::luaApi).
int edit(lua_State* L, const std::string& line, int ax, int ay, int az, bool single, int kind) {
    if (!worldOpen()) return luaL_error(L, "no world is open");
    if (MpWorld::active()) return luaL_error(L, "not in a multiplayer world");
    if (line.size() > CmdScript::MAX_LINE) return luaL_error(L, "a line holds up to 511 characters");
    std::shared_ptr<CmdScript::Program> prog = std::make_shared<CmdScript::Program>();
    CmdScript::ParseOptions opts = CmdScript::consoleOptions(NULL);
    opts.luaApi = single;
    CmdScript::parseLine(line.c_str(), prog.get(), opts);
    if (prog->stmts.empty()) return luaL_error(L, "nothing to run");
    if (prog->errors) return luaL_error(L, "%s", prog->firstError.c_str());
    if (single && prog->stmts.size() != 1) return luaL_error(L, "one statement only: an argument holds ';'");
    for (const CmdScript::Stmt& s : prog->stmts)
        if (s.op == CmdScript::OP_WAIT) return luaL_error(L, "use eden.wait(seconds) in a script, not `wait`");
    void* mem = lua_newuserdatauv(L, sizeof(EditJob), 0);
    EditJob* j = new (mem) EditJob();
    luaL_setmetatable(L, kEditMeta);
    j->prog = prog;
    j->kind = kind;
    j->ax = ax; j->ay = ay; j->az = az;
    return editStep(L, LUA_OK, lua_gettop(L));
}

}  // namespace
int coordArg(lua_State* L, int i) {
    const lua_Integer v = luaL_checkinteger(L, i);
    if (v < -1000000000 || v > 1000000000) luaL_argerror(L, i, "coordinate out of range");
    return (int)v;
}
// A block or creature: a name (one word) or a number.
std::string wordArg(lua_State* L, int i) {
    if (lua_type(L, i) == LUA_TNUMBER) return std::to_string((long long)luaL_checkinteger(L, i));
    size_t n;
    const char* s = luaL_checklstring(L, i, &n);
    if (n == 0 || n > 64) luaL_argerror(L, i, "a name of 1-64 characters");
    for (size_t k = 0; k < n; ++k)
        if (std::isspace((unsigned char)s[k]) || s[k] == ';' || (unsigned char)s[k] < 0x20) luaL_argerror(L, i, "a name has no spaces or ';'");
    return std::string(s, n);
}
namespace {
std::string numArg(lua_State* L, int i) {
    char b[48];
    std::snprintf(b, sizeof b, "%.9g", (double)luaL_checknumber(L, i));
    return b;
}
std::string colourArg(lua_State* L, int i) {
    if (lua_isnoneornil(L, i)) return "";
    return " " + std::to_string((long long)luaL_checkinteger(L, i));
}

int apiCmd(lua_State* L) {
    const std::string line = luaL_checkstring(L, 1);
    int ax, ay, az;
    if (lua_isnoneornil(L, 2)) CmdScript::playerAnchor(&ax, &ay, &az);
    else { ax = coordArg(L, 2); ay = coordArg(L, 3); az = coordArg(L, 4); }
    return edit(L, line, ax, ay, az, false, K_COUNT);
}
// The verbs' eden.* wrappers (MO-3): one closure per CmdScript row with luaArgs (upvalue 1 = the row's index). The Lua
// arguments become the statement's words by the row's kinds[], in order: a coordinate is `=N` (absolute), a block or
// creature a name or number, the optional group (the usage's `[...]`) stops at the first nil.
int apiVerb(lua_State* L) {
    const CmdScript::Verb& v = CmdScript::verbs(NULL)[lua_tointeger(L, lua_upvalueindex(1))];
    std::string line = v.name;
    const size_t req = CmdScript::requiredArgs(v), total = CmdScript::argCount(v);
    for (size_t k = 0; k < total; ++k) {
        const int i = (int)k + 1;
        if (k >= req && lua_isnoneornil(L, i)) break;
        switch (v.kinds[k]) {
        case CmdScript::ARG_COORD: line += " =" + std::to_string(coordArg(L, i)); break;
        case CmdScript::ARG_BLOCK:
        case CmdScript::ARG_CREATURE: line += " " + wordArg(L, i); break;
        case CmdScript::ARG_COLOR: line += colourArg(L, i); break;
        case CmdScript::ARG_NUMBER: line += " " + numArg(L, i); break;
        case CmdScript::ARG_ONOFF:
            luaL_checkany(L, i);
            line += lua_toboolean(L, i) ? " on" : " off";
            break;
        case CmdScript::ARG_TEXT: {
            std::string t = luaL_checkstring(L, i);
            for (char& ch : t) if ((unsigned char)ch < 0x20) ch = ' ';
            if (t.find(';') != std::string::npos) return luaL_argerror(L, i, "the text can't hold ';'");
            line += " " + t;
            break;
        }
        }
    }
    const int kind = v.op == CmdScript::OP_SET ? K_SET : v.op == CmdScript::OP_FILL || v.op == CmdScript::OP_CLONE ? K_COUNT
                   : v.op == CmdScript::OP_SPAWN ? K_SPAWN : K_NONE;
    return edit(L, line, 0, 0, 0, true, kind);
}

// ---- K.6-4a: creature handles (V5) ---------------------------------------------------------------------------
// A handle is (slot, generation): Model.cpp moves a slot's generation whenever it stops holding the same live
// creature (death, pick-up, removal, reuse, its cell leaving the loaded area), so a stale handle reads as gone instead
// of reading whatever took the slot. One userdata per (slot, generation) per state, kept in a weak registry table, so
// the same creature is the same value (== and table keys work), also for `gone` after the slot was taken again. No __gc:
// nothing to free.
const char kCreatureCache = 0;   // its address keys the registry table
}  // namespace
void pushCreature(lua_State* L, int slot, uint32_t gen) {
    luaL_checkstack(L, 4, "creature handle");
    if (lua_rawgetp(L, LUA_REGISTRYINDEX, &kCreatureCache) != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_createtable(L, 0, 1);
        lua_pushliteral(L, "v");
        lua_setfield(L, -2, "__mode");
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -1);
        lua_rawsetp(L, LUA_REGISTRYINDEX, &kCreatureCache);
    }
    const lua_Integer key = (lua_Integer)gen << 16 | slot;
    if (lua_rawgeti(L, -1, key) != LUA_TUSERDATA) {
        lua_pop(L, 1);
        CreatureUD* u = (CreatureUD*)lua_newuserdatauv(L, sizeof(CreatureUD), 0);
        u->slot = slot;
        u->gen = gen;
        luaL_setmetatable(L, kCreatureMeta);
        lua_pushvalue(L, -1);
        lua_rawseti(L, -3, key);
    }
    lua_remove(L, -2);
}
namespace {
// The slot, or -1 when the handle is gone (or no world is open).
int creatureSlot(lua_State* L) {
    const CreatureUD* u = (const CreatureUD*)luaL_checkudata(L, 1, kCreatureMeta);
    if (!worldOpen() || g_session) return -1;
    return CreatureHandleLive(u->slot, testNoGen ? CreatureGen(u->slot) : u->gen) ? u->slot : -1;
}
std::string creatureKind(int type) {
    const std::vector<std::string> names = CmdScript::creatureNames();
    return type >= 0 && type < (int)names.size() ? names[type] : std::to_string(type);
}
// h:valid() -> boolean
int creatureValid(lua_State* L) {
    lua_pushboolean(L, creatureSlot(L) >= 0);
    return 1;
}
// h:pos() -> x, y, z (numbers: the point eden.spawn put at the cell's centre), or nil when gone
int creaturePos(lua_State* L) {
    Vector v;
    const int s = creatureSlot(L);
    if (s < 0 || !CreatureRead(s, NULL, &v)) return 0;
    lua_pushnumber(L, v.x);
    lua_pushnumber(L, v.y);
    lua_pushnumber(L, v.z);
    return 3;
}
// h:kind() -> the creature's name (eden.spawn's first argument), or nil when gone
int creatureKindApi(lua_State* L) {
    int type;
    const int s = creatureSlot(L);
    if (s < 0 || !CreatureRead(s, &type, NULL)) return 0;
    lua_pushstring(L, creatureKind(type).c_str());
    return 1;
}
// h:remove() -> true (the creature is gone, silently: no sound, no puff), or nil when it already was
int creatureRemove(lua_State* L) {
    const int s = creatureSlot(L);
    if (s < 0 || !RemoveCreature(s)) return 0;
    lua_pushboolean(L, 1);
    return 1;
}
// ---- K.6-4b: moving a creature against its AI ---------------------------------------------------------------
// Three numbers from stack index i on; a non-finite or huge one raises (it would reach the (int) casts in Move and
// CheckCollision, and the save's EntityData). --lua-mutate=nonfinite lets h:setvel take them.
Vector vec3Arg(lua_State* L, int i, bool check) {
    double c[3];
    for (int k = 0; k < 3; ++k) {
        c[k] = luaL_checknumber(L, i + k);
        if (check && (!std::isfinite(c[k]) || std::fabs(c[k]) > 1000000000.0)) luaL_argerror(L, i + k, "a finite number is needed");
    }
    return MakeVector((float)c[0], (float)c[1], (float)c[2]);
}
// h:vel() -> vx, vy, vz in blocks a second (the AI's own walking included), or nil when gone
int creatureVel(lua_State* L) {
    Vector v;
    const int s = creatureSlot(L);
    if (s < 0 || !CreatureVel(s, &v)) return 0;
    lua_pushnumber(L, v.x);
    lua_pushnumber(L, v.y);
    lua_pushnumber(L, v.z);
    return 3;
}
// h:setpos(x, y, z) -> true, or false, why (the cell holding the point is not loaded, or is solid: anything a creature
// collides with, so air, flowers and water are open); nil when gone. The creature lands there still, then falls.
int creatureSetPos(lua_State* L) {
    const Vector p = vec3Arg(L, 2, true);
    const int s = creatureSlot(L);
    if (s < 0) return 0;
    const int x = (int)std::floor(p.x), y = (int)std::floor(p.y), z = (int)std::floor(p.z);
    const char* why = NULL;
    if (!CmdScript::residentCell(x, y, z)) why = "that spot isn't loaded";
    else {
        const int t = World::getWorld->terrain->getLand(x, z, y);
        if (t < 0) why = "that spot isn't loaded";
        else if (t > 0 && t != TYPE_FLOWER && !(blockinfo[t] & IS_WATER)) why = "that spot is solid";
    }
    if (!why) {
        const int r = CreatureSetPos(s, p);
        if (r == 1) return 0;
        if (r == 2) why = "that spot isn't loaded";
    }
    lua_pushboolean(L, !why);
    if (!why) return 1;
    lua_pushstring(L, why);
    return 2;
}
// h:setvel(vx, vy, vz) -> true, or nil when gone. A launch, not a held state: the velocity is set once (its length
// clamped to 16 blocks/s), then gravity, friction, water and collisions act on it while the AI holds off walking and
// deciding; when the creature is down and nearly still (or after 3 s) the AI takes over again. h:vel() + h:setvel()
// adds to the current velocity.
int creatureSetVel(lua_State* L) {
    const Vector v = vec3Arg(L, 2, !testNonFinite);
    const int s = creatureSlot(L);
    if (s < 0 || !CreatureSetVel(s, v)) return 0;
    lua_pushboolean(L, 1);
    return 1;
}
// ---- MX.3b: creatures as characters -------------------------------------------------------------------------
// An optional short line for h:label / h:usable: nil or nothing = "" (remove); control characters become spaces.
}  // namespace
std::string shortText(lua_State* L, int i, size_t most) {
    if (lua_isnoneornil(L, i)) return std::string();
    size_t n;
    const char* s = luaL_checklstring(L, i, &n);
    if (n > most) luaL_argerror(L, i, lua_pushfstring(L, "the text is longer than %d bytes", (int)most));
    std::string t(s, n);
    for (char& ch : t) if ((unsigned char)ch < 0x20) ch = ' ';
    return t;
}
namespace {
// h:label(text) / h:usable(verb) -> true, or nil when gone
int creatureLabel(lua_State* L) {
    const std::string text = shortText(L, 2, LABEL_MAX);
    const int s = creatureSlot(L);
    if (s < 0) return 0;
    CreatureSetLabel(s, text, packOf(L));
    lua_pushboolean(L, 1);
    return 1;
}
int creatureUsable(lua_State* L) {
    const std::string verb = shortText(L, 2, VERB_MAX);
    const int s = creatureSlot(L);
    if (s < 0) return 0;
    CreatureSetUsable(s, verb, packOf(L));
    lua_pushboolean(L, 1);
    return 1;
}
// h:walkto(x, y, z) -> true, or false, why; nil when gone. h:stop() -> true, or nil when gone.
int creatureWalkTo(lua_State* L) {
    const Vector p = vec3Arg(L, 2, true);
    const int s = creatureSlot(L);
    if (s < 0) return 0;
    if (!CREATURES_ON) {
        lua_pushboolean(L, 0);
        lua_pushliteral(L, "creatures are off");
        return 2;
    }
    if (!CreatureWalkTo(s, p)) return 0;
    lua_pushboolean(L, 1);
    return 1;
}
int creatureStop(lua_State* L) {
    const int s = creatureSlot(L);
    if (s < 0 || !CreatureStop(s)) return 0;
    lua_pushboolean(L, 1);
    return 1;
}
// h:colour() -> its paint colour (0 = none); h:colour(n) paints it as the paint tool does -> true. nil when gone.
int creatureColour(lua_State* L) {
    lua_Integer c = 0;
    const bool set = !lua_isnoneornil(L, 2);
    if (set) {
        c = luaL_checkinteger(L, 2);
        if (c < 0 || c > PAINT_MAX) return luaL_argerror(L, 2, "a colour from 0 to 54");
    }
    const int s = creatureSlot(L);
    if (s < 0) return 0;
    if (set) {
        ColorModel(s, (int)c);
        lua_pushboolean(L, 1);
    } else {
        lua_pushinteger(L, CreatureColour(s));
    }
    return 1;
}
int creatureToString(lua_State* L) {
    int type;
    const int s = creatureSlot(L);
    if (s >= 0 && CreatureRead(s, &type, NULL)) lua_pushfstring(L, "creature %s #%d", creatureKind(type).c_str(), s);
    else lua_pushliteral(L, "creature (gone)");
    return 1;
}
const luaL_Reg kCreatureMethods[] = {{"valid", creatureValid}, {"pos", creaturePos}, {"kind", creatureKindApi}, {"remove", creatureRemove},
                                     {"vel", creatureVel}, {"setpos", creatureSetPos}, {"setvel", creatureSetVel},
                                     {"label", creatureLabel}, {"usable", creatureUsable}, {"walkto", creatureWalkTo}, {"stop", creatureStop},
                                     {"colour", creatureColour}, {NULL, NULL}};

// eden.creatures(x, y, z, r) -> an array of handles, nearest first: the live creatures within r (0 < r <= 64) of the
// point, at most 64. Empty when no world is open.
int apiCreatures(lua_State* L) {
    double c[3];
    for (int i = 0; i < 3; ++i) {
        c[i] = luaL_checknumber(L, i + 1);
        if (!std::isfinite(c[i]) || std::fabs(c[i]) > 1000000000.0) luaL_argerror(L, i + 1, "coordinate out of range");
    }
    const double r = luaL_checknumber(L, 4);
    if (!(r > 0 && r <= CREATURES_RADIUS_MAX)) luaL_argerror(L, 4, "a radius over 0 and up to 64");
    std::vector<std::pair<double, int> > found;
    if (worldOpen() && !g_session) {
        for (int s = 0, n = CreatureSlots(); s < n; ++s) {
            Vector v;
            if (!CreatureRead(s, NULL, &v)) continue;
            const double dx = v.x - c[0], dy = v.y - c[1], dz = v.z - c[2], d2 = dx * dx + dy * dy + dz * dz;
            if (d2 <= r * r) found.push_back(std::make_pair(d2, s));
        }
    }
    std::sort(found.begin(), found.end());
    if (found.size() > CREATURES_RESULTS_MAX) found.resize(CREATURES_RESULTS_MAX);
    lua_createtable(L, (int)found.size(), 0);
    for (size_t i = 0; i < found.size(); ++i) {
        pushCreature(L, found[i].second, CreatureGen(found[i].second));
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

// AT.1c: eden.weather([kind [, secs]]) -> kind, intensity, locked, precip; eden.weatherlock(on).
int apiWeather(lua_State* L) {
    if (!worldOpen()) return luaL_error(L, "no world is open");
    if (!lua_isnoneornil(L, 1)) {
        bool snow;
        const char* kn = luaL_checkstring(L, 1);
        const int k = Weather::kindByName(kn, &snow);
        if (k < 0) return luaL_argerror(L, 1, lua_pushfstring(L, "invalid option '%s'", kn));   // luaL_checkoption's wording
        const double secs = luaL_optnumber(L, 2, 0);
        if (!Weather::active()) return luaL_error(L, "weather is off (Settings > Gameplay > Weather)");
        if (secs < 0 || secs > 1e7) return luaL_argerror(L, 2, "seconds from 0 to 10000000");
        Weather::set((Weather::Kind)k, (float)secs, snow);
    }
    lua_pushstring(L, Weather::forceSnow() ? "snow" : Weather::name(Weather::kind()));
    lua_pushnumber(L, Weather::intensity());
    lua_pushboolean(L, Weather::locked());
    const Player* p = World::getWorld->player;
    static const char* const kPrecip[] = {"none", "rain", "snow", "dry"};
    lua_pushstring(L, kPrecip[Weather::precipAt(p->pos.x, p->pos.z, p->pos.y)]);
    return 4;
}
int apiWeatherlock(lua_State* L) {
    luaL_checkany(L, 1);
    if (!worldOpen()) return luaL_error(L, "no world is open");
    if (!Weather::active()) return luaL_error(L, "weather is off (Settings > Gameplay > Weather)");
    Weather::setLocked(lua_toboolean(L, 1) != 0);
    return 0;
}

const char* blockName(int t) {
    if (t <= STOCK_BLOCK_MAX) return BlockRegistry::stockName(t);
    return BlockRegistry::nameOf(t);
}

}  // namespace

void pushBlock(lua_State* L, int t) {
    const char* n = t >= 0 ? blockName(t) : NULL;
    if (n) lua_pushstring(L, n);
    else lua_pushfstring(L, "%d", t);   // a palette byte with no name (the missing block)
}

namespace {

// eden.get(x, y, z) -> name, colour; nil when the cell is not in the resident window.
int apiGet(lua_State* L) {
    const int x = coordArg(L, 1), y = coordArg(L, 2), z = coordArg(L, 3);
    if (!worldOpen() || !CmdScript::residentCell(x, y, z)) return 0;
    Terrain* t = World::getWorld->terrain;
    const int type = t->getLand(x, z, y);
    if (type < 0) return 0;
    pushBlock(L, type);
    lua_pushinteger(L, t->getColor(x, z, y));
    return 2;
}
// K.6-3: eden.sign(x, y, z [, face]) -> text, colour, face (nothing if no sign there; face omitted = the first one on
// the block); eden.setsign(x, y, z, face, text [, colour]) -> true, or false, why. Both go through SignTool.
// Lua's (x, y up, z) is the trailer's (x, z, y) of the Terrain argument order; faces are the record's: 0 -x, 1 +x,
// 3 top, 4 -z, 5 +z.
int apiSign(lua_State* L) {
    const int x = coordArg(L, 1), y = coordArg(L, 2), z = coordArg(L, 3);
    const int face = lua_isnoneornil(L, 4) ? -1 : coordArg(L, 4);
    if (!worldOpen() || MpWorld::active()) return 0;
    std::string text;
    int colour, f;
    if (!SignTool::get(x, z, y, face, &text, &colour, &f)) return 0;
    lua_pushlstring(L, text.data(), text.size());
    lua_pushinteger(L, colour);
    lua_pushinteger(L, f);
    return 3;
}
int apiSetSign(lua_State* L) {
    const int x = coordArg(L, 1), y = coordArg(L, 2), z = coordArg(L, 3), face = coordArg(L, 4);
    size_t n;
    const char* text = luaL_checklstring(L, 5, &n);
    const int colour = lua_isnoneornil(L, 6) ? 0 : coordArg(L, 6);
    if (!worldOpen()) return luaL_error(L, "no world is open");
    if (MpWorld::active()) return luaL_error(L, "not in a multiplayer world");
    std::string why;
    bool ok;
    if (std::strlen(text) != n) { why = "a sign holds printable ASCII only (32 to 126)"; ok = false; }   // an embedded NUL
    else if (!CmdScript::residentCell(x, y, z)) { why = "that cell is not loaded"; ok = false; }
    else ok = SignTool::set(x, z, y, face, text, colour, World::getWorld->player->yaw, &why);
    lua_pushboolean(L, ok);
    if (ok) return 1;
    lua_pushstring(L, why.c_str());
    return 2;
}
// K.7-1a: eden.toast(text [, seconds]) -> true, or false when this pack toasted less than 1 s ago (game time). text is
// at most 120 bytes (longer raises), seconds is clamped to 1..6 (default 3). It is the HUD status line, so an engine
// status replaces it and a later toast replaces an engine status.
int apiToast(lua_State* L) {
    size_t n;
    const char* text = luaL_checklstring(L, 1, &n);
    const double secs = lua_isnoneornil(L, 2) ? 3.0 : luaL_checknumber(L, 2);
    if (n > 120) return luaL_argerror(L, 1, "the text is longer than 120 bytes");
    if (!worldOpen() || !World::getWorld->hud) return luaL_error(L, "no world is open");
    Pack* p = packOf(L);
    if (!testToastFlood && g_clock < p->toastNext) { lua_pushboolean(L, 0); return 1; }
    p->toastNext = g_clock + 1.0;
    std::string t(text, n);
    for (char& ch : t) if ((unsigned char)ch < 0x20) ch = ' ';
    World::getWorld->hud->sb->setStatus(t, (float)(secs < 1.0 ? 1.0 : secs > 6.0 ? 6.0 : secs));
    lua_pushboolean(L, 1);
    return 1;
}
int apiBlockId(lua_State* L) {
    const int id = CmdScript::blockByName(luaL_checkstring(L, 1));
    if (id < 0) return 0;
    lua_pushinteger(L, id);
    return 1;
}
int apiPlayer(lua_State* L) {
    if (!worldOpen()) return 0;
    World* w = World::getWorld;
    const Player* p = w->player;
    lua_createtable(L, 0, 13);
    static const char* const kInput[] = {"keyboard", "touch", "controller"};   // ActiveInput.h's order
    lua_pushstring(L, kInput[eden_active_input()]); lua_setfield(L, -2, "input");
    lua_pushnumber(L, p->pos.x); lua_setfield(L, -2, "x");
    lua_pushnumber(L, p->pos.y - p->boxheight / 2); lua_setfield(L, -2, "y");   // the feet
    lua_pushnumber(L, p->pos.z); lua_setfield(L, -2, "z");
    lua_pushnumber(L, p->yaw); lua_setfield(L, -2, "yaw");
    lua_pushnumber(L, p->pitch); lua_setfield(L, -2, "pitch");
    lua_pushnumber(L, p->life); lua_setfield(L, -2, "health");
    lua_pushboolean(L, p->dead); lua_setfield(L, -2, "dead");
    lua_pushinteger(L, w->hud->goldencubes); lua_setfield(L, -2, "gold");
    int ax, ay, az;
    CmdScript::playerAnchor(&ax, &ay, &az);
    lua_pushinteger(L, ay); lua_setfield(L, -2, "cell_y");   // the cell under the feet (eden.cmd's anchor)
    // K.6-7: what the hand holds. block = the picked block's name (absent for a tool or a mod block not yet placed),
    // colour = the paint colour, mode = the tool in use.
    static const char* const kModes[] = {"camera", "pick_block", "build", "mine", "burn", "paint", "pick_color"};
    const int m = w->hud->mode;
    if (m >= 0 && m <= MODE_PICK_COLOR) { lua_pushstring(L, kModes[m]); lua_setfield(L, -2, "mode"); }
    const int bt = w->hud->blocktype;
    if (bt > 0 && !hud_picker_is_tool(bt) && !hud_picker_is_mod(bt)) { pushBlock(L, bt); lua_setfield(L, -2, "block"); }
    lua_pushinteger(L, w->hud->block_paintcolor); lua_setfield(L, -2, "colour");
    return 1;
}
// K.6-7: eden.look() -> x, y, z, face, block for the cell under the crosshair (the hit cell, not the build point);
// nothing for the sky, a creature, or a menu. face is the record's (0 -x, 1 +x, 2 under, 3 top, 4 -z, 5 +z) = the side hit.
int apiLook(lua_State* L) {
    if (!worldOpen()) return 0;
    int x, y, z;
    if (!Console::lookCell(&x, &y, &z)) return 0;
    World* w = World::getWorld;
    const Point3D place = findWorldCoords((int)(SCREEN_HEIGHT / 2), (int)(SCREEN_WIDTH / 2), FC_PLACE);
    int face = 3;
    if (place.x != -1) {
        const int dx = place.x - x, dy = place.y - y, dz = place.z - z;
        if (dx == -1) face = 0; else if (dx == 1) face = 1;
        else if (dy == -1) face = 2; else if (dy == 1) face = 3;
        else if (dz == -1) face = 4; else if (dz == 1) face = 5;
    }
    if (testLookBuild && place.x != -1) { x = place.x; y = place.y; z = place.z; }   // mutation: the empty cell in front
    lua_pushinteger(L, x); lua_pushinteger(L, y); lua_pushinteger(L, z); lua_pushinteger(L, face);
    pushBlock(L, w->terrain->getLand(x, z, y));
    return 5;
}
int apiClock(lua_State* L) { lua_pushnumber(L, g_clock); return 1; }
int apiWait(lua_State* L) {
    double s = luaL_optnumber(L, 1, 0);
    if (!(s >= 0)) s = 0;
    if (s > CmdScript::MAX_WAIT) s = CmdScript::MAX_WAIT;
    if (g_leaving) return luaL_error(L, "eden.wait: can't pause while the world closes");
    if (!lua_isyieldable(L)) return luaL_error(L, "eden.wait can't pause here (inside a callback that can't pause)");
    lua_settop(L, 0);
    lua_pushnumber(L, s);
    return lua_yield(L, 1);
}
int apiOn(lua_State* L) {
    Pack* p = packOf(L);
    const int ev = luaL_checkoption(L, 1, NULL, kEventNames);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if ((int)p->handlers[ev].size() >= MAX_HANDLERS) return luaL_error(L, "at most %d handlers for \"%s\"", (int)MAX_HANDLERS, kEventNames[ev]);
    lua_pushvalue(L, 2);
    p->handlers[ev].push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

}  // namespace

const ContentPack::ModPack* loadedPack(const std::string& id) {
    for (const ContentPack::ModPack& q : ContentPack::modReport().packs)
        if (q.state == ContentPack::PACK_LOADED && !q.refused && q.id == id) return &q;
    return NULL;
}

bool cmdNameOk(const char* s, size_t n) {
    if (n == 0 || n > 24) return false;
    for (size_t i = 0; i < n; ++i)
        if (!(std::islower((unsigned char)s[i]) || std::isdigit((unsigned char)s[i]) || s[i] == '_')) return false;
    return true;
}

namespace {

int apiCommand(lua_State* L) {
    Pack* p = packOf(L);
    size_t n;
    const char* name = luaL_checklstring(L, 1, &n);
    const char* help = luaL_optstring(L, 2, "");
    luaL_checktype(L, 3, LUA_TFUNCTION);
    if (!cmdNameOk(name, n)) return luaL_argerror(L, 1, "a command name matches [a-z0-9_]{1,24}");
    for (const Cmd& c : p->cmds)
        if (c.name == name) return luaL_error(L, "the mod command \"%s\" is registered twice in pack %s", name, p->id.c_str());
    // K.8-4: another pack holding the short name is a warning, not an error: this file runs to the end, `mod <pack>:<name>`
    // always reaches this pack's command and the short name stays with the first pack that registered it.
    for (const std::unique_ptr<Pack>& o : g_packs) {
        if (o.get() == p) continue;
        bool taken = false;
        for (const Cmd& c : o->cmds) taken |= c.name == name;
        if (taken) {
            Console::print(CmdScript::Sink::ERR, "[" + p->id + "] warning: the mod command \"" + name + "\" is also pack " + o->id +
                           "'s: `mod " + name + "` runs " + o->id + "'s, `mod " + p->id + ":" + name + "` runs this one");
            break;
        }
    }
    if (p->cmds.size() >= MAX_HANDLERS) return luaL_error(L, "at most %d commands a pack", (int)MAX_HANDLERS);
    lua_pushvalue(L, 3);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    p->cmds.push_back(Cmd{name, help, ref});
    return 0;
}
// K.7-2b (V15): eden.setting(id) -> the player's value for one of this pack's pack.json "settings": a boolean (toggle),
// number (slider), or string (choice: the option; text). Read from Packs/.settings/<pack id>.json on the first call and
// kept until the world closes (the page is on the Mods screen, which never opens in a world); a value that fails the
// pack's schema reads as the default. An id the pack does not declare raises.
int apiSetting(lua_State* L) {
    Pack* p = packOf(L);
    size_t n;
    const std::string id(luaL_checklstring(L, 1, &n), n);
    const ContentPack::ModPack* mp = loadedPack(p->id);
    if (!mp) return luaL_argerror(L, 1, "this pack declares no settings");
    if (!p->settingsRead) {
        p->settingVals = ContentPack::settingValues(World::getWorld->fm->documents, *mp);
        p->settingsRead = true;
    }
    for (size_t i = 0; i < mp->settings.size() && i < p->settingVals.size(); ++i) {
        const ContentPack::ModSetting& st = mp->settings[i];
        if (st.id.empty() || st.id != id) continue;
        const ContentPack::SettingValue& v = p->settingVals[i];
        if (st.type == "toggle") lua_pushboolean(L, v.b);
        else if (st.type == "slider") lua_pushnumber(L, v.n);
        else lua_pushlstring(L, v.s.data(), v.s.size());
        return 1;
    }
    return luaL_argerror(L, 1, "this pack declares no such setting");
}

// The eden.* functions that are not a verb's wrapper (those come from CmdScript's rows with luaArgs: apiVerb).
const luaL_Reg kApi[] = {
    {"cmd", apiCmd}, {"copy", apiCopy}, {"prefab", apiPrefab}, {"selection", apiSelection}, {"creatures", apiCreatures}, {"get", apiGet}, {"sign", apiSign}, {"setsign", apiSetSign}, {"toast", apiToast}, {"setting", apiSetting}, {"menu", apiMenu}, {"hud", apiHud}, {"ask", apiAsk}, {"input", apiInput}, {"blockid", apiBlockId}, {"player", apiPlayer}, {"look", apiLook},
    {"weather", apiWeather}, {"weatherlock", apiWeatherlock}, {"clock", apiClock}, {"wait", apiWait}, {"on", apiOn}, {"command", apiCommand}, {NULL, NULL}};

// K.8-8: one line of help per eden.* function: what `--lua-api-dump` writes as docs/eden-api.lua (LuaLS stubs). Every kApi
// name needs a row here (apiDocsMissing(), checked in CI); the verbs' wrappers take theirs from CmdScript's luaArgs/luaDoc.
// args are the Lua parameter names, `?` suffix = optional.
struct ApiDoc { const char* name; const char* args; const char* doc; };
const ApiDoc kApiDocs[] = {
    {"cmd", "line, ax?, ay?, az?", "Runs any block-command line; returns cells, refused, why."},
    {"copy", "x1?, y1?, z1?, x2?, y2?, z2?", "Copies a box (no arguments: the player's selection) of at most 262144 cells; returns a clip, or false, why."},
    {"prefab", "name", "Returns this pack's prefabs/<name>.epfab as a clip, or false, why."},
    {"selection", "", "Returns the two corners of the player's selection (x1, y1, z1, x2, y2, z2), or nothing; false, why with building tools off."},
    {"creatures", "x, y, z, r", "Returns an array of creature handles within r (up to 64), nearest first."},
    {"get", "x, y, z", "Returns the block name and colour at a cell, or nothing if it is not loaded."},
    {"sign", "x, y, z, face?", "Returns text, colour, face of a sign, or nothing."},
    {"setsign", "x, y, z, face, text, colour?", "Writes (or with empty text deletes) a sign; returns true, or false, why."},
    {"toast", "text, seconds?", "Shows a line in the HUD status bar; false if this pack toasted less than 1 s ago."},
    {"setting", "id", "Returns the player's value of one of this pack's settings."},
    {"menu", "spec", "Opens a full-screen menu over the world; returns a menu handle, or nil, why."},
    {"hud", "spec", "Shows a panel of rows (text, bar, timer) over play; returns a handle with set, show and close."},
    {"ask", "title, body, buttons", "Raises a dialog and waits; returns the button index 1..n, or nil, why."},
    {"input", "title, body, default?", "Raises a text dialog and waits; returns the text, or nil, why."},
    {"blockid", "name", "Returns the byte this world uses for a block name, or nothing."},
    {"player", "", "Returns {x, y, z, yaw, pitch, health, dead, gold, cell_y, block?, colour, mode, input}."},
    {"look", "", "Returns x, y, z, face, block of the cell under the crosshair, or nothing."},
    {"weather", "kind?, secs?", "Starts a weather spell; returns kind, intensity, locked, precip."},
    {"weatherlock", "on", "Locks the current weather spell so it never ends."},
    {"clock", "", "Returns seconds of game time since the scripts started."},
    {"wait", "seconds", "Pauses this handler for game seconds (0 = next frame)."},
    {"on", "event, fn", "Registers a handler for an event (load, tick, build, mine, paint, burn, weather, use, sign, leave, setting, menu, timer, interact, arrived, gone)."},
    {"command", "name, help, fn", "Registers a console command run as `mod NAME ARGS...`."},
};

}  // namespace

std::string apiStubs() {
    std::string o = "---@meta\n-- Generated by `eden_native --lua-api-dump` from Classes/ModScriptApi.cpp (kApiDocs). Do not edit.\n"
                    "---Eden CE mod-script API (beta). docs/scripting.md has the full description of every call.\n---@class eden\n"
                    "eden = {}\n---The id of the pack this script belongs to.\n---@type string\neden.pack = \"\"\n"
                    "---The scripting API version.\n---@type integer\neden.version = 3\n"
                    "eden.store = {}\n---Returns the value saved under key (a copy), or nil.\nfunction eden.store.get(key) end\n"
                    "---Saves a value (nil deletes); returns true, or false, why.\nfunction eden.store.set(key, value) end\n"
                    "---Returns an array of this pack's keys.\nfunction eden.store.keys() end\n";
    auto stub = [&o](const char* name, const char* args, const char* doc) {
        o += std::string("---") + doc + "\n";
        std::string plain;
        for (const char* c = args; *c; ++c) if (*c != '?') plain += *c;
        o += std::string("function eden.") + name + "(" + plain + ") end\n";
    };
    size_t nv = 0;   // the verbs' wrappers first (CmdScript row order), then the rest
    const CmdScript::Verb* vs = CmdScript::verbs(&nv);
    for (size_t i = 0; i < nv; ++i) if (vs[i].luaArgs) stub(vs[i].name, vs[i].luaArgs, vs[i].luaDoc ? vs[i].luaDoc : "");
    for (const ApiDoc& d : kApiDocs) stub(d.name, d.args, d.doc);
    return o;
}

std::string apiDocsMissing() {
    std::string miss;
    for (const luaL_Reg* r = kApi; r->name; ++r) {
        bool found = false;
        for (const ApiDoc& d : kApiDocs) found |= !std::strcmp(d.name, r->name);
        if (!found) miss += std::string(miss.empty() ? "" : ", ") + r->name;
    }
    for (const ApiDoc& d : kApiDocs) {
        bool found = false;
        for (const luaL_Reg* r = kApi; r->name; ++r) found |= !std::strcmp(d.name, r->name);
        if (!found) miss += std::string(miss.empty() ? "" : ", ") + d.name + " (documented, not in the API)";
    }
    size_t nv = 0;
    const CmdScript::Verb* vs = CmdScript::verbs(&nv);
    for (size_t i = 0; i < nv; ++i) {
        if (!vs[i].luaArgs) continue;
        if (!vs[i].luaDoc) miss += std::string(miss.empty() ? "" : ", ") + vs[i].name + " (a verb wrapper with no luaDoc)";
        for (const luaL_Reg* r = kApi; r->name; ++r)
            if (!std::strcmp(vs[i].name, r->name)) miss += std::string(miss.empty() ? "" : ", ") + r->name + " (both a verb wrapper and in kApi)";
    }
    return miss;
}

void openApi(lua_State* L) {
    Pack* p = packOf(L);
    luaL_newmetatable(L, kEditMeta);
    lua_pushcfunction(L, editGc);
    lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);
    openMenuMeta(L);
    openHudMeta(L);
    openClipMeta(L);
    luaL_newmetatable(L, kCreatureMeta);   // K.6-4a: the creature handle
    luaL_newlib(L, kCreatureMethods);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, creatureToString);
    lua_setfield(L, -2, "__tostring");
    lua_pushliteral(L, "emod.creature");
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
    luaL_newlib(L, kApi);
    size_t nv = 0;
    const CmdScript::Verb* vs = CmdScript::verbs(&nv);
    for (size_t i = 0; i < nv; ++i) {   // MO-3: the verbs' wrappers (apiVerb)
        if (!vs[i].luaArgs) continue;
        lua_pushinteger(L, (lua_Integer)i);
        lua_pushcclosure(L, apiVerb, 1);
        lua_setfield(L, -2, vs[i].name);
    }
    pushStoreApi(L);
    lua_setfield(L, -2, "store");
    lua_pushstring(L, p->id.c_str());
    lua_setfield(L, -2, "pack");
    lua_pushinteger(L, API_VERSION);
    lua_setfield(L, -2, "version");
    lua_setglobal(L, "eden");
}

}  // namespace ModScript
