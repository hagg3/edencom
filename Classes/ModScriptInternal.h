//
//  ModScriptInternal.h
//  Emod -- what the mod-script files share, and nobody else includes. ModScript.h is the public side.
//
//    ModScript.cpp       the Lua states: memory, CPU budget, coroutines, sandbox, events, update(), the console
//    ModScriptApi.cpp    eden.*: world edits, creatures, weather, signs, player, commands, settings; the API docs
//    ModScriptClip.cpp   eden.copy, eden.prefab, eden.selection and the clip handle
//    ModScriptStore.cpp  eden.store and its record
//    ModScriptUi.cpp     eden.ask / eden.input, eden.menu, the pause menu's Mods page
//
//  Lua is compiled as C++ (port/src/shim/vendor/lua/lua_onefile.cpp), so a Lua error raised in a C function
//  of these files is a C++ exception: locals (std::string, shared_ptr) are destroyed on the way out. Two rules keep the
//  host from ever hitting Lua's panic (an abort):
//    * every Lua call that can allocate runs inside lua_resume or protect() (a lua_pcall'd trampoline);
//    * what the host reads back after a resume (an error, a yield value, a console result) is read without
//      allocating or running a metamethod (lua_type + lua_tostring on a real string only).
//
#ifndef Eden_ModScriptInternal_h
#define Eden_ModScriptInternal_h

#include "ModScript.h"
#include "ContentPack.h"
#include "ModMenuScreen.h"

#include "lua/lua.h"
#include "lua/lauxlib.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ModScript {

struct Co {
    lua_State* T = NULL;
    int ref = LUA_NOREF;
    double wait = 0;
    int preempts = 0;
    int ticket = 0;                       // K.7-1b: waiting for the player's answer to this dialog request (0 = not)
    int ev = -1;                          // the event that started it (-1: a chunk, the console, a command)
    int handler = LUA_NOREF;              // the handler's registry ref (tick: one live call per handler)
    bool started = false;
    bool top = false;                     // a file's top level (the pack's `load` waits for all of them)
    int nargs = 0;                        // pushed on T before the first resume
    CmdScript::Sink* sink = NULL;         // console / `mod` output; NULL = the console scrollback
    bool printResults = false;            // the console's `lua`: print what the chunk returns
    bool done = false;
    std::string what;                     // "tick handler", "scripts/main.lua", ...
};
struct Cmd { std::string name, help; int fn; };
// K.7-3a: one eden.menu{...}: the validated spec (plain C++; the screen holds a copy), the two callbacks and, while it
// is open or a callback of it is queued, a registry ref to its handle (so the handle outlives the script's last
// reference until then). The handle's __gc drops the record.
struct MenuRec {
    int serial = 0;
    ModMenu::Spec spec;
    int onAction = LUA_NOREF, onClose = LUA_NOREF, self = LUA_NOREF;
    bool open = false;
    int tab = 0;
};
struct Pack {
    std::string id;
    bool console = false;
    lua_State* L = NULL;
    size_t mem = 0, memPeak = 0;
    int memRefusals = 0;
    long instrFrame = 0, instrLastFrame = 0, instrResume = 0;
    long long instrTotal = 0;
    lua_State* running = NULL;            // the coroutine the scheduler resumed (only it may be preempted)
    bool preempted = false;
    bool closing = false;
    bool stopped = false;
    std::string why;
    int errors = 0, preempts = 0;
    int skipped = 0;                      // K.8-2: ticks skipped / events dropped at the coroutine cap
    float capQuiet = 0;                   // seconds until the next cap console line
    int booting = 0;                      // K.8-1: top-level chunks not finished yet
    bool loadDue = false;                 // the last of them finished: dispatch `load` at the next safe point
    std::string lastError;
    int printsFrame = 0;
    float toastQuiet = 0;
    bool muted = false;                   // K.7-1b: the player chose "Stop dialogs from this mod" (until the world closes)
    bool dlgSeen = false;
    double dlgLast = 0, dlgNext = 0;      // game time of this pack's last dialog; before dlgNext its next one is held (0.5 s)
    double toastNext = 0;                 // K.7-1a: g_clock before which eden.toast returns false
    double undoNext = 0, offerNext = 0;   // g_clock before which a clip can't be pasted with undo / offered
    bool settingsRead = false;            // K.7-2b: settingVals holds this pack's values (read on the first eden.setting)
    std::vector<ContentPack::SettingValue> settingVals;
    std::vector<std::unique_ptr<MenuRec>> menus;   // K.7-3a
    std::unique_ptr<HudPanel> hud;        // MX.3a: eden.hud's panel
    CmdScript::Sink* sink = NULL;         // the running coroutine's sink
    std::vector<int> handlers[EV_COUNT];
    std::vector<Co> cos;
    std::vector<Cmd> cmds;
};

// ---- ModScript.cpp
extern const char* const kEventNames[];   // by Event, NULL-terminated
extern std::vector<std::unique_ptr<Pack>> g_packs;
extern Stats g_stats;
extern bool g_started;     // the packs' scripts were started (this world)
extern bool g_session;
extern bool g_leaving;     // K.6-2: leaving() is running the `leave` handlers (nothing may pause)
extern double g_clock;     // game seconds since the scripts started

inline Pack* packOf(lua_State* L) { return *(Pack**)lua_getextraspace(L); }
bool worldOpen();
// A new coroutine: function `fnRef` (or the function `push` leaves first) with the arguments `push` pushes.
// Not resumed here. False: not started (too many waiting, or out of memory: reported).
bool spawn(Pack* p, int fnRef, const std::function<int(lua_State*)>& push, int ev, const std::string& what,
           CmdScript::Sink* sink, bool printResults);
// What a C function costs that the count hook can't see. chargeMem: bytes on the heap for a handle, `was` -> `now`, against the
// pack's and the total cap (false: no room, nothing changed). Work done in one go: first `if (mustPause(L))` yield, then spend()
// its worth in instructions, which raises where a pause is not possible and the hard limit is passed.
bool chargeMem(lua_State* L, size_t was, size_t now);
bool mustPause(lua_State* L);
void spend(lua_State* L, long instructions);
void runNew(Pack* p);   // resume what spawn() just made, if the budget allows
void dispatch(Pack* p, int ev, const std::function<int(lua_State*)>& push);   // spawn + run every handler of ev

// ---- ModScriptApi.cpp
inline constexpr const char* kCreatureMeta = "emod.creature";   // K.6-4a
void openApi(lua_State* L);                      // the handles' metatables and the global `eden` (setupState's last step)
void pushBlock(lua_State* L, int t);             // a block byte as its name
void pushCreature(lua_State* L, int slot, uint32_t gen);
int coordArg(lua_State* L, int i);
std::string wordArg(lua_State* L, int i);        // a block or creature: one word, or a number
std::string shortText(lua_State* L, int i, size_t most);   // nil = ""; longer raises
const ContentPack::ModPack* loadedPack(const std::string& id);   // NULL for the console
bool cmdNameOk(const char* s, size_t n);         // [a-z0-9_]{1,24}: a command name, a menu id

// ---- ModScriptClip.cpp
int apiCopy(lua_State* L);
int apiPrefab(lua_State* L);
int apiSelection(lua_State* L);
void openClipMeta(lua_State* L);                 // the clip handle's metatable

// ---- ModScriptStore.cpp
void pushStoreApi(lua_State* L);                 // the eden.store table
void storeClear();

// ---- ModScriptUi.cpp
int apiAsk(lua_State* L);
int apiInput(lua_State* L);
int apiMenu(lua_State* L);
void openMenuMeta(lua_State* L);                 // the eden.menu handle's metatable
int apiHud(lua_State* L);
void openHudMeta(lua_State* L);                  // the eden.hud handle's metatable
void tickHudTimers(float etime);                 // start of update(): timers count; a countdown that ends is queued
void dispatchHudTimers();                        // step 2 of update(): the `timer` events
bool hasResult(int ticket);                      // the player answered this dialog request (Co::ticket)
void pumpDialogs();
void dispatchMenus();
void closeUi();                                  // closeAll: every open dialog and menu, and what is queued for them
void forgetIconWarnings();

}  // namespace ModScript

#endif
