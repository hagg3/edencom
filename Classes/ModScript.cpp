//
//  ModScript.cpp
//  Emod -- the mod-script runtime: Lua states and their memory, the CPU budget, coroutines, the sandbox, events and
//  the console. See ModScript.h, docs/scripting.md; ModScriptInternal.h lists the files and the two rules for calling Lua.
//
#include "ModScriptInternal.h"
#include "Globals.h"
#include "World.h"
#include "Terrain.h"
#include "Hud.h"
#include "Console.h"
#include "MpWorld.h"
#include "Model.h"
#include "Weather.h"
#include "Util.h"

#include "lua/lualib.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ModScript {

bool testNoHook = false;
bool testNoSandbox = false;
bool testLoadEarly = false;
bool testCapError = false;
bool testUseFilter = false;
bool testStoreNotDirty = false;
bool testLeaveAfterSave = false;
bool testToastFlood = false;
bool testDialogNoQueue = false;
bool testNoGen = false;
bool testNonFinite = false;
bool testLookBuild = false;
bool testNoReport = false;
bool testClipMem = false;

const char* const kEventNames[] = {"load", "tick", "build", "mine", "paint", "burn", "weather", "use", "sign", "leave", "setting", "menu", "timer", "interact", "arrived", "gone", NULL};
std::vector<std::unique_ptr<Pack>> g_packs;
Stats g_stats;
bool g_started = false;
bool g_session = false;
bool g_leaving = false;
double g_clock = 0;

extern "C" int eden_device_class(void);   // port/src/seam/DisplayProfile.cpp: 2 = mobile_low (EDEN_DEVICE_MOBILE_LOW)
size_t defaultAllMemBytes() { return eden_device_class() == 2 ? (size_t)24 << 20 : (size_t)64 << 20; }

namespace {

struct QEvent { int ev, x, y, z, a, b; std::string text; };

Limits g_lim;
std::vector<Info> g_lastReport;   // K.8-6
std::vector<QEvent> g_queue;
bool g_pending = false;    // start the packs' scripts on the next update
bool g_resetPending = false;
int g_depth = 0;           // > 0 while Lua runs (reset/restart wait for it)
long g_instrFrame = 0;

}  // namespace

bool worldOpen() {
    World* w = World::getWorld;
    return w && w->terrain && w->terrain->loaded && w->fm;
}

namespace {

// ---- memory (S5) --------------------------------------------------------------------------------------
size_t g_allMem = 0;   // every state's bytes together (K.8-5: Limits::allMemBytes)

void* luaAlloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    Pack* p = (Pack*)ud;
    const size_t old = ptr ? osize : 0;   // ptr NULL: osize is the object's type, not a size
    if (nsize == 0) {
        if (ptr) { p->mem -= old; g_allMem -= old; std::free(ptr); }
        return NULL;
    }
    // A shrink never fails. A refusal is Lua's "not enough memory" in that pack only: the pack that asked is the one
    // that hits the total, the others keep what they hold.
    if (nsize > old && (p->mem - old + nsize > g_lim.memBytes || g_allMem - old + nsize > g_lim.allMemBytes)) { p->memRefusals++; return NULL; }
    void* n = std::realloc(ptr, nsize);
    if (!n) return NULL;
    g_allMem = g_allMem - old + nsize;
    p->mem = p->mem - old + nsize;
    if (p->mem > p->memPeak) p->memPeak = p->mem;
    return n;
}

// ---- CPU (S6) -----------------------------------------------------------------------------------------
bool overBudget(const Pack* p) { return p->instrFrame >= g_lim.packPerFrame || g_instrFrame >= g_lim.allPerFrame; }

void count(Pack* p, long n) {
    p->instrFrame += n;
    p->instrResume += n;
    p->instrTotal += n;
    g_instrFrame += n;
}
void checkHard(lua_State* L, const Pack* p) {
    if (p->instrResume > g_lim.hardPerResume || p->instrFrame > 2 * g_lim.hardPerResume)
        luaL_error(L, "used too much CPU without a pause (more than %d instructions)", (int)g_lim.hardPerResume);
}

void countHook(lua_State* L, lua_Debug*) {
    Pack* p = packOf(L);
    count(p, HOOK_EVERY);
    if (p->closing) luaL_error(L, "the world closed");   // (no script __gc exists to run at lua_close: safeSetmetatable)
    if (testNoHook) return;
    if (overBudget(p) && !g_leaving && L == p->running && lua_isyieldable(L)) {
        p->preempted = true;
        lua_yield(L, 0);   // a hook yields with no values; the scheduler resumes it next frame
        return;
    }
    // Code that can't pause (a callback inside C, a coroutine the script made): bounded instead. The hook never runs
    // inside the C loops themselves: the vendored Lua caps those (pattern steps, string.rep, table.move/insert/remove).
    checkHard(L, p);
}

void luaWarn(void* ud, const char* msg, int tocont) {
    (void)tocont;
    Pack* p = (Pack*)ud;
    if (msg[0] == '@') return;   // a control message ("@on"), not text
    if (p->printsFrame++ < MAX_PRINTS) Console::print(CmdScript::Sink::ERR, "[" + p->id + "] warning: " + msg);
}

}  // namespace

bool chargeMem(lua_State* L, size_t was, size_t now) {
    if (testClipMem) return true;
    Pack* p = packOf(L);
    const auto fits = [&] { return p->mem - was + now <= g_lim.memBytes && g_allMem - was + now <= g_lim.allMemBytes; };
    if (now > was && !fits()) {
        lua_gc(L, LUA_GCCOLLECT);   // Lua can't see these bytes, so clips nobody holds may still be there
        if (!fits()) { p->memRefusals++; return false; }
    }
    p->mem = p->mem - was + now;
    g_allMem = g_allMem - was + now;
    p->memPeak = std::max(p->memPeak, p->mem);
    return true;
}
bool mustPause(lua_State* L) {
    const Pack* p = packOf(L);
    return overBudget(p) && !g_leaving && L == p->running && lua_isyieldable(L);
}
void spend(lua_State* L, long instructions) {
    Pack* p = packOf(L);
    count(p, instructions);
    checkHard(L, p);
}

namespace {

// ---- reporting -----------------------------------------------------------------------------------------
void say(Pack* p, int kind, const std::string& text, CmdScript::Sink* sink) {
    if (sink) sink->line(kind, text);
    else Console::print(kind, "[" + p->id + "] " + text);
}

void stopPack(Pack* p, const std::string& why) {
    if (p->stopped) return;
    p->stopped = true;
    p->why = why;
    g_stats.stopped++;
    say(p, CmdScript::Sink::ERR, "scripts stopped: " + why, NULL);
    std::fprintf(stderr, "[lua %s] scripts stopped: %s\n", p->id.c_str(), why.c_str());
}

void scriptError(Pack* p, const std::string& msg, CmdScript::Sink* sink) {
    p->errors++;
    g_stats.errors++;
    p->lastError = msg;
    std::fprintf(stderr, "[lua %s] %s\n", p->id.c_str(), msg.c_str());
    say(p, CmdScript::Sink::ERR, msg, sink);
    if (!p->console && p->toastQuiet <= 0 && World::getWorld && World::getWorld->hud) {
        World::getWorld->hud->sb->setStatus("Mod " + p->id + ": script error (see the console)", 3);
        p->toastQuiet = 10;
    }
    if (!p->console && p->errors >= g_lim.maxErrors) stopPack(p, "too many errors (" + std::to_string(p->errors) + ")");
}

// The value at `idx` of T as text, never allocating (no conversion, no __tostring).
std::string plainText(lua_State* T, int idx) {
    char b[64];
    switch (lua_type(T, idx)) {
    case LUA_TSTRING: { size_t n; const char* s = lua_tolstring(T, idx, &n); return std::string(s, n); }
    case LUA_TNUMBER:
        if (lua_isinteger(T, idx)) std::snprintf(b, sizeof b, "%lld", (long long)lua_tointeger(T, idx));
        else std::snprintf(b, sizeof b, "%.14g", (double)lua_tonumber(T, idx));
        return b;
    case LUA_TBOOLEAN: return lua_toboolean(T, idx) ? "true" : "false";
    case LUA_TNIL: return "nil";
    default: return std::string("(a ") + lua_typename(T, lua_type(T, idx)) + ")";
    }
}

// Runs fn inside lua_pcall on the pack's main thread: an allocation failure or a Lua error there is an
// error string, never a panic.
struct Trampoline { const std::function<void(lua_State*)>* fn; };
int trampoline(lua_State* L) {
    const Trampoline* t = (const Trampoline*)lua_touserdata(L, 1);
    (*t->fn)(L);
    return 0;
}
bool protect(Pack* p, const std::function<void(lua_State*)>& fn, std::string* err) {
    lua_State* L = p->L;
    Trampoline t{&fn};
    p->instrResume = 0;
    lua_pushcfunction(L, trampoline);
    lua_pushlightuserdata(L, &t);
    g_depth++;
    const int st = lua_pcall(L, 1, 0, 0);
    g_depth--;
    if (st == LUA_OK) return true;
    if (err) *err = plainText(L, -1);
    lua_settop(L, 0);
    return false;
}

// ---- coroutines -----------------------------------------------------------------------------------------
int liveCos(const Pack* p) {
    int n = 0;
    for (const Co& c : p->cos) n += !c.done;
    return n;
}

void finishCo(Pack* p, Co& c) {
    c.done = true;
    if (c.top) { c.top = false; if (--p->booting == 0) p->loadDue = true; }
    if (p->L && c.ref != LUA_NOREF) luaL_unref(p->L, LUA_REGISTRYINDEX, c.ref);
    c.ref = LUA_NOREF;
    c.T = NULL;
}

// Resumes c. Afterwards it is either done, or waiting `wait` seconds (0 = next frame).
void resumeCo(Pack* p, size_t i) {
    Co* c = &p->cos[i];
    const int nargs = c->started ? 0 : c->nargs;
    c->started = true;
    p->running = c->T;
    p->preempted = false;
    p->instrResume = 0;
    p->sink = c->sink;
    int nres = 0;
    g_depth++;
    const int st = lua_resume(c->T, NULL, nargs, &nres);
    g_depth--;
    p->running = NULL;
    p->sink = NULL;
    c = &p->cos[i];   // (nothing adds a coroutine during a resume; re-taken anyway)
    if (st == LUA_YIELD) {
        double w = 0;
        if (nres >= 1 && lua_type(c->T, -nres) == LUA_TNUMBER) w = lua_tonumber(c->T, -nres);
        lua_pop(c->T, nres);   // only the yielded values: the rest is the paused C function's frame
        if (p->preempted) {
            g_stats.preempted++;
            p->preempts++;
            if (++c->preempts > g_lim.maxPreempts) {
                scriptError(p, c->what + ": ran " + std::to_string(c->preempts - 1) +
                                   " frames without eden.wait (stopped)", c->sink);
                finishCo(p, *c);
                return;
            }
            c->wait = 0;
            return;
        }
        c->preempts = 0;
        c->wait = w;
        return;
    }
    if (st == LUA_OK) {
        g_stats.finished++;
        if (c->printResults && nres > 0) {
            std::string line;
            for (int k = nres; k >= 1; --k) line += (line.empty() ? "" : "\t") + plainText(c->T, -k);
            say(p, CmdScript::Sink::OUT, line, c->sink);
        }
    } else {
        const std::string msg = lua_type(c->T, -1) == LUA_TSTRING ? plainText(c->T, -1)
                                : st == LUA_ERRMEM ? std::string("not enough memory")
                                                   : "an error (" + plainText(c->T, -1) + ")";
        scriptError(p, c->what + ": " + msg, c->sink);
    }
    finishCo(p, *c);
}

}  // namespace

bool spawn(Pack* p, int fnRef, const std::function<int(lua_State*)>& push, int ev, const std::string& what,
           CmdScript::Sink* sink, bool printResults) {
    if (p->stopped || !p->L) return false;
    if (liveCos(p) >= MAX_COROUTINES && ev != EV_LEAVE) {   // K.6-2: `leave` is bounded by MAX_HANDLERS instead
        const std::string msg = what + ": not started, " + std::to_string((int)MAX_COROUTINES) + " handlers are still waiting";
        if (testCapError) { scriptError(p, msg, sink); return false; }
        // K.8-2: the cap is a limit, not a fault: skipped / dropped, counted, never an error. A command or the console
        // answers its caller; an event says so on the console once per 10 s.
        p->skipped++;
        g_stats.skipped++;
        if (ev < 0) say(p, CmdScript::Sink::ERR, msg, sink);
        else if (p->capQuiet <= 0) {
            say(p, CmdScript::Sink::ERR, std::string(ev == EV_TICK ? "tick skipped" : "event dropped") + " (" + what + "): " +
                std::to_string((int)MAX_COROUTINES) + " handlers are still waiting (" + std::to_string(p->skipped) + " so far)", NULL);
            p->capQuiet = 10;
        }
        return false;
    }
    Co c;
    std::string err;
    const bool ok = protect(p, [&](lua_State* L) {
        lua_State* T = lua_newthread(L);
        c.ref = luaL_ref(L, LUA_REGISTRYINDEX);   // pops the thread
        c.T = T;
        const int base = lua_gettop(L);
        if (fnRef != LUA_NOREF) lua_rawgeti(L, LUA_REGISTRYINDEX, fnRef);
        if (push) push(L);
        const int moved = lua_gettop(L) - base;   // the function, then its arguments
        c.nargs = moved - 1;
        if (!lua_checkstack(T, moved + 1)) luaL_error(L, "not enough memory");
        lua_xmove(L, T, moved);
    }, &err);
    if (!ok) {
        if (c.ref != LUA_NOREF) luaL_unref(p->L, LUA_REGISTRYINDEX, c.ref);
        scriptError(p, what + ": not started (" + err + ")", sink);
        return false;
    }
    c.ev = ev;
    c.handler = fnRef;
    c.what = what;
    c.sink = sink;
    c.printResults = printResults;
    g_stats.started++;
    p->cos.push_back(c);
    return true;
}

// Resume what can run now: a new coroutine at once, if the budget allows.
void runNew(Pack* p) {
    const size_t i = p->cos.size() - 1;
    if (!overBudget(p)) resumeCo(p, i);
}

namespace {

// ---- the sandbox (S4) ------------------------------------------------------------------------------------
int luaPrint(lua_State* L) {
    Pack* p = packOf(L);
    const int n = lua_gettop(L);
    std::string line;
    for (int i = 1; i <= n; ++i) {
        size_t len;
        const char* s = luaL_tolstring(L, i, &len);
        if (i > 1) line += '\t';
        line.append(s, len);
        lua_pop(L, 1);
    }
    if (p->printsFrame < MAX_PRINTS) say(p, CmdScript::Sink::OUT, line, p->sink);
    else if (p->printsFrame == MAX_PRINTS) say(p, CmdScript::Sink::ERR, "(more output this frame dropped)", p->sink);
    p->printsFrame++;
    return 0;
}

// load(chunk [, name [, mode [, env]]]): a string chunk, text only (no bytecode).
int safeLoad(lua_State* L) {
    size_t n;
    if (lua_type(L, 1) != LUA_TSTRING) return luaL_error(L, "load: only a string chunk loads in a mod script");
    const char* s = lua_tolstring(L, 1, &n);
    const char* name = luaL_optstring(L, 2, "=(load)");
    const int st = luaL_loadbufferx(L, s, n, name, "t");
    if (st == LUA_OK) {
        if (!lua_isnone(L, 4)) {
            lua_pushvalue(L, 4);
            if (!lua_setupvalue(L, -2, 1)) lua_pop(L, 1);
        }
        return 1;
    }
    lua_pushnil(L);
    lua_insert(L, -2);
    return 2;
}

int safeGC(lua_State* L) {
    const char* opt = luaL_optstring(L, 1, "collect");
    if (!std::strcmp(opt, "count")) {
        lua_pushnumber(L, (lua_Number)lua_gc(L, LUA_GCCOUNT) + (lua_Number)lua_gc(L, LUA_GCCOUNTB) / 1024.0);
        return 1;
    }
    if (!std::strcmp(opt, "collect")) { lua_gc(L, LUA_GCCOLLECT); lua_pushinteger(L, 0); return 1; }
    if (!std::strcmp(opt, "step")) { lua_pushboolean(L, lua_gc(L, LUA_GCSTEP, 0)); return 1; }
    return luaL_error(L, "collectgarbage(\"%s\") is not available to a mod script", opt);
}

// string.find/match/gmatch/gsub: the subject's length is capped (C code can't be preempted).
int guardedPattern(lua_State* L) {
    size_t n;
    luaL_checklstring(L, 1, &n);
    if (n > PATTERN_MAX) return luaL_error(L, "string too long for pattern matching in a mod script (%d bytes at most)", (int)PATTERN_MAX);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
    return lua_gettop(L);
}

// setmetatable without __gc (QA.3): Lua runs a finalizer with the count hook off (lgc.c GCTM), at a collect and
// inside lua_close, so a looping __gc could hang the game. Lua only marks an object for finalization when
// setmetatable sees a __gc field (any value, even false), so refusing that here means no script finalizer ever runs;
// adding __gc to the metatable later does nothing. (debug.setmetatable isn't in the sandbox.)
int safeSetmetatable(lua_State* L) {
    if (lua_type(L, 2) == LUA_TTABLE) {
        lua_pushliteral(L, "__gc");
        if (lua_rawget(L, 2) != LUA_TNIL) return luaL_error(L, "setmetatable: __gc is not available to a mod script");
        lua_pop(L, 1);
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
    return lua_gettop(L);
}

}  // namespace

bool syntaxCheck(const std::string& source, const std::string& chunkName, std::string* err) {
    lua_State* L = luaL_newstate();
    if (!L) { if (err) *err = "out of memory"; return false; }
    const int st = luaL_loadbufferx(L, source.data(), source.size(), chunkName.c_str(), "t");
    if (st != LUA_OK && err) *err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "syntax error";
    lua_close(L);
    return st == LUA_OK;
}

namespace {

void openLib(lua_State* L, const char* name, lua_CFunction open) {
    luaL_requiref(L, name, open, 1);
    lua_pop(L, 1);
}

void setupState(lua_State* L) {
    openLib(L, LUA_GNAME, luaopen_base);
    openLib(L, LUA_COLIBNAME, luaopen_coroutine);
    openLib(L, LUA_STRLIBNAME, luaopen_string);
    openLib(L, LUA_TABLIBNAME, luaopen_table);
    openLib(L, LUA_MATHLIBNAME, luaopen_math);
    openLib(L, LUA_UTF8LIBNAME, luaopen_utf8);
    lua_pushcfunction(L, luaPrint);
    lua_setglobal(L, "print");
    if (!testNoSandbox) {
        for (const char* g : {"dofile", "loadfile"}) { lua_pushnil(L); lua_setglobal(L, g); }
        lua_pushcfunction(L, safeLoad);
        lua_setglobal(L, "load");
        lua_pushcfunction(L, safeGC);
        lua_setglobal(L, "collectgarbage");
        lua_getglobal(L, "setmetatable");
        lua_pushcclosure(L, safeSetmetatable, 1);
        lua_setglobal(L, "setmetatable");
        lua_getglobal(L, LUA_STRLIBNAME);
        lua_pushnil(L);
        lua_setfield(L, -2, "dump");
        for (const char* f : {"find", "match", "gmatch", "gsub"}) {
            lua_getfield(L, -1, f);
            lua_pushcclosure(L, guardedPattern, 1);
            lua_setfield(L, -2, f);
        }
        lua_pop(L, 1);
    }
    openApi(L);
}

int atPanic(lua_State* L) {
    std::fprintf(stderr, "[lua] PANIC (an unprotected Lua call in ModScript*.cpp): %s\n", lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "?");
    return 0;   // Lua aborts after this
}

Pack* newPack(const std::string& id, bool console) {
    std::unique_ptr<Pack> up(new Pack());
    Pack* p = up.get();
    p->id = id;
    p->console = console;
    g_packs.push_back(std::move(up));
    p->L = lua_newstate(luaAlloc, p);
    if (!p->L) { stopPack(p, "not enough memory for a Lua state"); return p; }
    *(Pack**)lua_getextraspace(p->L) = p;
    lua_atpanic(p->L, atPanic);
    lua_setwarnf(p->L, luaWarn, p);
    lua_sethook(p->L, countHook, LUA_MASKCOUNT, HOOK_EVERY);   // coroutines inherit it
    std::string err;
    if (!protect(p, setupState, &err)) stopPack(p, "could not set up the sandbox: " + err);
    return p;
}

void closePack(Pack* p) {
    if (!p->L) return;
    for (const std::unique_ptr<MenuRec>& m : p->menus)   // K.7-3a: its menu goes with its state, no on_close
        if (m->open && ModMenuScreen::serial() == m->serial) ModMenuScreen::close();
    p->closing = true;
    p->cos.clear();
    lua_close(p->L);
    p->L = NULL;
    p->menus.clear();
    p->hud.reset();
    CreatureForgetScript(p);   // MX.3b: its creature labels and Use verbs
}

void closeAll() {
    closeUi();
    // K.8-6: keep what the Mods screen shows after the world (and its states) are gone; a world with no script packs keeps the older report
    {
        std::vector<Info> now = info();
        now.erase(std::remove_if(now.begin(), now.end(), [](const Info& i) { return i.pack == "console"; }), now.end());
        if (!now.empty()) g_lastReport = now;
    }
    for (std::unique_ptr<Pack>& p : g_packs) closePack(p.get());
    g_packs.clear();
    g_queue.clear();
}

// Loads a chunk (text only) as a new coroutine.
bool spawnChunk(Pack* p, const std::string& src, const std::string& chunkName, const std::string& what,
                CmdScript::Sink* sink, bool printResults, std::string* syntax) {
    int st = LUA_OK;
    std::string msg;
    bool ok = spawn(p, LUA_NOREF, [&](lua_State* L) {
        st = luaL_loadbufferx(L, src.data(), src.size(), chunkName.c_str(), "t");
        if (st != LUA_OK) {
            msg = plainText(L, -1);
            lua_pop(L, 1);
            lua_pushnil(L);   // a placeholder function slot; the coroutine is dropped below
        }
        return 0;
    }, -1, what, sink, printResults);
    if (ok && st != LUA_OK) {
        finishCo(p, p->cos.back());
        if (syntax) *syntax = msg;
        return false;
    }
    return ok;
}

}  // namespace

void dispatch(Pack* p, int ev, const std::function<int(lua_State*)>& push) {
    for (size_t h = 0; h < p->handlers[ev].size() && !p->stopped; ++h) {
        const int ref = p->handlers[ev][h];
        if (ev == EV_TICK) {   // one live call per tick handler: a slow one skips frames, never piles up
            bool alive = false;
            for (const Co& c : p->cos) alive |= !c.done && c.ev == EV_TICK && c.handler == ref;
            if (alive) continue;
        }
        if (spawn(p, ref, push, ev, std::string(kEventNames[ev]) + " handler", NULL, false)) runNew(p);
    }
}

namespace {

// K.8-1: `load` once, when the pack's last top-level chunk has finished (it may be paused by the instruction budget
// for frames, or not yet started when earlier packs used the frame's share). Called where no coroutine is running.
void fireLoads() {
    for (size_t i = 0; i < g_packs.size(); ++i) {
        Pack* p = g_packs[i].get();
        if (!p->loadDue) continue;
        p->loadDue = false;
        if (!p->stopped) dispatch(p, EV_LOAD, nullptr);
    }
}

void startPacks() {
    g_started = true;
    g_clock = 0;
    const ContentPack::ModReport& r = ContentPack::modReport();
    for (const ContentPack::ModPack& mp : r.packs) {
        if (mp.state != ContentPack::PACK_LOADED || mp.refused || mp.scripts.empty()) continue;
        Pack* p = newPack(mp.id, false);
        p->booting = 1;   // held by this loop, so an early file that ends at once does not make `load` due
        for (const ContentPack::ModScriptSrc& s : mp.scripts) {
            if (p->stopped) break;
            std::string syntax;
            if (!spawnChunk(p, s.source, "@" + mp.id + "/" + s.path, s.path, NULL, false, &syntax)) {
                if (!syntax.empty()) { scriptError(p, syntax, NULL); stopPack(p, s.path + " does not compile"); }
                break;
            }
            p->cos.back().top = true;
            p->booting++;
            runNew(p);   // its top level runs now, in list order, up to its first eden.wait
        }
        if (--p->booting == 0) p->loadDue = true;
        if (testLoadEarly) { p->loadDue = false; p->booting = -1000000; if (!p->stopped) dispatch(p, EV_LOAD, nullptr); }   // mutation: the old dispatch at start
    }
    fireLoads();
}

void sweep() {
    for (size_t i = 0; i < g_packs.size();) {
        Pack* p = g_packs[i].get();
        if (p->stopped && p->L) closePack(p);
        size_t k = 0;
        for (size_t j = 0; j < p->cos.size(); ++j) if (!p->cos[j].done) p->cos[k++] = p->cos[j];
        p->cos.resize(k);
        ++i;
    }
}

Pack* consolePack(bool create) {
    for (std::unique_ptr<Pack>& p : g_packs) if (p->console) return p.get();
    return create ? newPack("console", true) : NULL;
}

}  // namespace

size_t totalMem() { return g_allMem; }
Limits& limits() { return g_lim; }
void restoreLimits() { g_lim = Limits(); }

void worldEntered(bool session) {
    reset();
    g_session = session;
    g_pending = !session;
}

void reset() {
    if (g_depth > 0) { g_resetPending = true; return; }
    closeAll();
    storeClear();   // K.6-5: the world closed (its exit save has been written) or the next one is loading
    forgetIconWarnings();
    g_pending = g_started = false;
    g_clock = 0;
}

void restart() {
    if (g_depth > 0) return;
    // K.8-7: read the script files again first (a refused pack keeps its old sources and says why); then start over.
    if (!g_session)
        for (const ContentPack::ModPack& mp : ContentPack::modReport().packs) {
            if (mp.state != ContentPack::PACK_LOADED || mp.refused || mp.scripts.empty()) continue;
            std::vector<std::string> why;
            if (!ContentPack::rereadScripts(mp.id, &why))
                for (const std::string& w : why)
                    Console::print(CmdScript::Sink::ERR, "[" + mp.id + "] scripts reload: " + w + " (keeping the sources read when the world opened)");
        }
    closeAll();
    g_started = false;
    g_pending = !g_session;
}

namespace {

bool anyHandles(int ev) {
    for (const std::unique_ptr<Pack>& p : g_packs) if (!p->stopped && !p->handlers[ev].empty()) return true;
    return false;
}
// A world event is worth queueing: the scripts run here and one handles it.
bool eventWanted(int ev) { return g_started && !g_session && worldOpen() && anyHandles(ev); }
void queueEvent(const QEvent& q) {
    if ((int)g_queue.size() >= MAX_EVENTS) { g_stats.eventsDropped++; return; }
    g_queue.push_back(q);
}

}  // namespace

void noteEdit(int ev, int x, int z, int y, int before, int colour) {
    if (ev < EV_BUILD || ev >= EV_COUNT || !eventWanted(ev)) return;
    Terrain* t = World::getWorld->terrain;
    const int after = t->getLand(x, z, y);
    QEvent q{ev, x, y, z, 0, 0, std::string()};
    switch (ev) {
    case EV_BUILD: if (after == before || after <= 0) return; q.a = after; break;
    case EV_MINE: if (after == before || before <= 0) return; q.a = before; break;
    case EV_PAINT: if (before <= 0) return; q.a = colour >= 0 ? colour : t->getColor(x, z, y); q.b = before; break;
    case EV_BURN: if (before <= 0 || !(blockinfo[before] & IS_FLAMMABLE)) return; q.a = before; break;
    case EV_USE: if (before <= 0 || (testUseFilter && !(blockinfo[before] & IS_FLAMMABLE))) return; q.a = before; break;   // K.6-1a: any non-air block
    }
    queueEvent(q);
}

void noteUse(int x, int z, int y, int type) {
    if (type > 0 && eventWanted(EV_USE)) queueEvent(QEvent{EV_USE, x, y, z, type, 1, std::string()});   // b = 1: how "tap"
}

void noteWeather(int kind, int previous) {
    if (eventWanted(EV_WEATHER)) queueEvent(QEvent{EV_WEATHER, 0, 0, 0, kind, previous, std::string()});
}

void noteSign(int x, int z, int y, int face, const char* text) {
    if (eventWanted(EV_SIGN)) queueEvent(QEvent{EV_SIGN, x, y, z, face, 0, text ? text : ""});
}

void noteInteract(int slot, uint32_t gen) {
    if (eventWanted(EV_INTERACT)) queueEvent(QEvent{EV_INTERACT, slot, 0, 0, (int)gen, 0, std::string()});
}
void noteArrived(int slot, uint32_t gen, bool ok) {
    if (eventWanted(EV_ARRIVED)) queueEvent(QEvent{EV_ARRIVED, slot, 0, 0, (int)gen, ok, std::string()});
}
void noteGone(int slot, uint32_t gen, int why) {
    if (eventWanted(EV_GONE)) queueEvent(QEvent{EV_GONE, slot, 0, 0, (int)gen, why, std::string()});
}

void update(float etime) {
    if (g_resetPending && g_depth == 0) { g_resetPending = false; reset(); return; }
    if (!worldOpen() || g_session || MpWorld::active()) return;
    g_clock += etime;
    tickHudTimers(etime);   // before any script runs: a timer set this frame starts counting next frame
    g_instrFrame = 0;
    for (std::unique_ptr<Pack>& p : g_packs) {
        p->instrLastFrame = p->instrFrame;
        p->instrFrame = 0;
        p->printsFrame = 0;
        if (p->toastQuiet > 0) p->toastQuiet -= etime;
        if (p->capQuiet > 0) p->capQuiet -= etime;
    }
    if (g_pending) { g_pending = false; startPacks(); }

    // 1. what waits (wait elapsed, preempted, an edit paused by the work budget), oldest first
    for (std::unique_ptr<Pack>& up : g_packs) {
        Pack* p = up.get();
        const size_t n = p->cos.size();
        for (size_t i = 0; i < n && !p->stopped; ++i) {
            if (p->cos[i].done) continue;
            const bool ui = p->cos[i].ticket != 0;   // K.7-1b: WAIT_UI, resumed only when its answer is recorded
            if (ui && !hasResult(p->cos[i].ticket)) continue;
            if (!ui) p->cos[i].wait -= etime;
            if ((!ui && p->cos[i].wait > 0) || overBudget(p)) continue;
            p->cos[i].ticket = 0;   // (uiStep finds the answer by its own continuation context)
            resumeCo(p, i);
        }
    }
    fireLoads();   // a top level that finished above (K.8-1)
    // 2. the player's edits since the last frame
    std::vector<QEvent> q;
    q.swap(g_queue);
    for (const QEvent& e : q) {
        g_stats.events++;
        for (std::unique_ptr<Pack>& p : g_packs) {
            if (p->stopped || p->handlers[e.ev].empty()) continue;
            dispatch(p.get(), e.ev, [&](lua_State* L) {
                if (e.ev == EV_WEATHER) {   // AT.1c: (kind, previous); snow is a where, not a kind
                    lua_pushstring(L, Weather::name(e.a));
                    lua_pushstring(L, Weather::name(e.b));
                    return 2;
                }
                if (e.ev >= EV_INTERACT) {   // MX.3b: (h [, ok | why])
                    static const char* const kWhy[] = {"died", "picked_up", "unloaded", "removed"};
                    pushCreature(L, e.x, (uint32_t)e.a);
                    if (e.ev == EV_INTERACT) return 1;
                    if (e.ev == EV_ARRIVED) lua_pushboolean(L, e.b);
                    else lua_pushstring(L, kWhy[e.b]);
                    return 2;
                }
                lua_pushinteger(L, e.x);
                lua_pushinteger(L, e.y);
                lua_pushinteger(L, e.z);
                if (e.ev == EV_PAINT) { lua_pushinteger(L, e.a); pushBlock(L, e.b); return 5; }
                if (e.ev == EV_SIGN) { lua_pushinteger(L, e.a); lua_pushlstring(L, e.text.data(), e.text.size()); return 5; }   // K.6-3: face, text
                pushBlock(L, e.a);
                if (e.ev == EV_USE) { lua_pushstring(L, e.b == 1 ? "tap" : "fire"); return 5; }   // K.6-1a/b: how
                return 4;
            });
        }
    }
    dispatchMenus();   // K.7-3a: the menu's on_action / on_close for what the player did this frame (V10)
    dispatchHudTimers();
    // 3. tick
    for (std::unique_ptr<Pack>& p : g_packs)
        if (!p->stopped && !p->handlers[EV_TICK].empty())
            dispatch(p.get(), EV_TICK, [&](lua_State* L) { lua_pushnumber(L, etime); return 1; });
    pumpDialogs();
    sweep();
}

void leaving() {
    if (!g_started || g_session || MpWorld::active() || !worldOpen() || g_depth > 0 || g_leaving || !anyHandles(EV_LEAVE)) return;
    g_leaving = true;
    g_stats.leaves++;
    CmdScript::freshWork();   // one fresh WORK_PER_FRAME for every handler together, as one frame would have
    g_instrFrame = 0;
    for (std::unique_ptr<Pack>& up : g_packs) {
        Pack* p = up.get();
        p->instrFrame = 0;
        const size_t n = p->handlers[EV_LEAVE].size();   // (a handler that calls eden.on("leave") adds none to this close)
        for (size_t h = 0; h < n && !p->stopped; ++h) {
            if (!spawn(p, p->handlers[EV_LEAVE][h], nullptr, EV_LEAVE, "leave handler", NULL, false)) continue;
            const size_t i = p->cos.size() - 1;
            resumeCo(p, i);   // whatever the frame budget says: the count hook does not preempt while leaving
            if (!p->cos[i].done) {   // it yielded (coroutine.yield at its top): there is no next frame to resume it
                scriptError(p, "leave handler: can't pause while the world closes", NULL);
                if (!p->cos[i].done) finishCo(p, p->cos[i]);
            }
        }
    }
    g_leaving = false;
    sweep();
}

bool runConsole(const std::string& code, CmdScript::Sink* sink) {
    if (!worldOpen()) { if (sink) sink->line(CmdScript::Sink::ERR, "No world is open"); return false; }
    if (g_session || MpWorld::active()) { if (sink) sink->line(CmdScript::Sink::ERR, "Not in a multiplayer world"); return false; }
    Pack* p = consolePack(true);
    if (p->stopped) { if (sink) sink->line(CmdScript::Sink::ERR, "The console's Lua state stopped: " + p->why); return false; }
    std::string syntax;
    // An expression first (its values are printed), then a statement.
    if (!spawnChunk(p, "return " + code, "=console", "lua", sink, true, &syntax)) {
        if (syntax.empty()) return false;
        syntax.clear();
        if (!spawnChunk(p, code, "=console", "lua", sink, true, &syntax)) {
            if (!syntax.empty() && sink) sink->line(CmdScript::Sink::ERR, syntax);
            return false;
        }
    }
    resumeCo(p, p->cos.size() - 1);   // the console runs now, whatever the frame budget says
    sweep();
    return true;
}

std::vector<Info> info() {
    std::vector<Info> v;
    for (const std::unique_ptr<Pack>& p : g_packs) {
        Info i;
        i.pack = p->id;
        i.mem = p->mem;
        i.memPeak = p->memPeak;
        i.instrLastFrame = p->instrLastFrame;
        i.instrTotal = p->instrTotal;
        i.handlers = (int)p->cmds.size();
        for (int e = 0; e < EV_COUNT; ++e) i.handlers += (int)p->handlers[e].size();
        i.coroutines = liveCos(p.get());
        i.errors = p->errors;
        i.preempts = p->preempts;
        i.skipped = p->skipped;
        i.memRefusals = p->memRefusals;
        i.stopped = p->stopped;
        i.why = p->stopped ? p->why : p->lastError;
        v.push_back(i);
    }
    return v;
}

std::vector<Info> lastReport() {
    std::vector<Info> v;
    if (testNoReport) return v;   // mutation
    if (!g_packs.empty()) {
        v = info();
        v.erase(std::remove_if(v.begin(), v.end(), [](const Info& i) { return i.pack == "console"; }), v.end());
        if (!v.empty()) return v;
    }
    return g_lastReport;
}

// The pack that owns a short command name: the first (load order) running pack that registered it.
static const Cmd* shortOwner(const std::string& name, Pack** owner) {
    for (std::unique_ptr<Pack>& up : g_packs) {
        if (up->stopped) continue;
        for (const Cmd& c : up->cmds)
            if (c.name == name) { *owner = up.get(); return &c; }
    }
    return NULL;
}

std::vector<std::string> commands() {
    std::vector<std::string> v;
    for (const std::unique_ptr<Pack>& p : g_packs)
        if (!p->stopped)
            for (const Cmd& c : p->cmds) {
                Pack* own = NULL;
                const bool shortOk = shortOwner(c.name, &own) && own == p.get();
                v.push_back((shortOk ? c.name : p->id + ":" + c.name) + (c.help.empty() ? "" : " - " + c.help) + " (" + p->id + ")");
            }
    return v;
}

std::vector<std::string> commandNames() {
    std::vector<std::string> v;
    for (const std::unique_ptr<Pack>& p : g_packs)
        if (!p->stopped)
            for (const Cmd& c : p->cmds) { v.push_back(c.name); v.push_back(p->id + ":" + c.name); }
    return v;
}

bool runCommand(const std::string& name, const std::vector<std::string>& args, CmdScript::Sink* sink) {
    Pack* p = NULL;
    const Cmd* cmd = NULL;
    const size_t colon = name.find(':');
    if (colon != std::string::npos) {   // `mod <pack>:<name>`: that pack's command, whoever else has the short name
        const std::string pid = name.substr(0, colon), cn = name.substr(colon + 1);
        for (std::unique_ptr<Pack>& up : g_packs) {
            if (up->stopped || up->id != pid) continue;
            for (const Cmd& c : up->cmds)
                if (c.name == cn) { p = up.get(); cmd = &c; }
        }
    } else {
        cmd = shortOwner(name, &p);
    }
    if (!cmd) return false;
    if (spawn(p, cmd->fn, [&](lua_State* L) {
            for (const std::string& a : args) lua_pushstring(L, a.c_str());
            return (int)args.size();
        }, -1, "mod " + name, sink, false))
        resumeCo(p, p->cos.size() - 1);
    sweep();
    return true;
}

Stats stats() { return g_stats; }

bool testRunAs(const std::string& packId, const std::string& code) {
    if (!worldOpen() || g_session) return false;
    Pack* p = newPack(packId, true);
    std::string syntax;
    if (!spawnChunk(p, code, "=" + packId, packId, NULL, false, &syntax)) return false;
    resumeCo(p, p->cos.size() - 1);
    const bool ok = p->errors == 0;
    sweep();
    return ok;
}

const char* describe() {
    static char buf[400];
    int packs = 0, cos = 0;
    for (const std::unique_ptr<Pack>& p : g_packs) { packs += !p->console; cos += liveCos(p.get()); }
    std::snprintf(buf, sizeof buf,
                  "{\"packs\":%d,\"coroutines\":%d,\"started\":%d,\"finished\":%d,\"errors\":%d,\"preempted\":%d,"
                  "\"stopped\":%d,\"events\":%d,\"eventsDropped\":%d,\"edits\":%d,\"skipped\":%d,\"leaves\":%d}",
                  packs, cos, g_stats.started, g_stats.finished, g_stats.errors, g_stats.preempted, g_stats.stopped,
                  g_stats.events, g_stats.eventsDropped, g_stats.edits, g_stats.skipped, g_stats.leaves);
    return buf;
}

}  // namespace ModScript
