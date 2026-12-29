//
//  ModScriptUi.cpp
//  Emod -- what a mod script shows the player: eden.ask / eden.input dialogs, eden.menu, eden.hud, the pause menu's
//  Mods page.
//
#include "ModScriptInternal.h"
#include "World.h"
#include "Console.h"
#include "MpWorld.h"
#include "GLDialog.h"
#include "UIIcons.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

namespace ModScript {
namespace {

// K.7-1b: dialog requests (V9-V11). A request is queued by eden.ask/eden.input, shown by pumpDialogs() at the end of
// update(), and answered by a GLDialog callback that only RECORDS the result (rule 7: no Lua there); step 1 of the next
// update() resumes the waiting coroutine.
struct DlgReq {
    int ticket = 0;
    Pack* p = NULL;
    bool input = false;
    std::string title, body, def, ok, cancel;
    std::vector<std::string> buttons;
    int danger = 0, max = 64, lines = 1;
};
struct DlgRes { int ticket; int index; std::string text, why; };
std::vector<DlgReq> g_dlgQueue;
std::vector<DlgRes> g_dlgResults;
int g_ticket = 0;
int g_dlgShownTicket = 0;
Pack* g_dlgShownPack = NULL;

// ---- K.7-1b: eden.ask / eden.input ------------------------------------------------------------------------
std::string cleanText(const char* s, size_t n) {
    std::string t(s, n);
    for (char& ch : t) if ((unsigned char)ch < 0x20) ch = ' ';
    return t;
}
// Reads the string at stack index idx (absolute) into out; false + err if it is not one, or too long.
bool readStr(lua_State* L, int idx, const std::string& what, size_t maxB, bool allowEmpty, std::string& out, std::string& err) {
    if (lua_type(L, idx) != LUA_TSTRING) { err = what + " must be a string"; return false; }
    size_t n;
    const char* s = lua_tolstring(L, idx, &n);
    if (n > maxB) { err = what + " is longer than " + std::to_string(maxB) + " bytes"; return false; }
    if (n == 0 && !allowEmpty) { err = what + " is empty"; return false; }
    out = cleanText(s, n);
    return true;
}
bool readButtons(lua_State* L, int idx, std::vector<std::string>& out, std::string& err) {
    if (lua_type(L, idx) != LUA_TTABLE) { err = "buttons must be a table of 1 to 4 strings"; return false; }
    const lua_Integer n = (lua_Integer)lua_rawlen(L, idx);
    if (n < 1 || n > 4) { err = "buttons must have 1 to 4 entries"; return false; }
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, idx, i);
        std::string b;
        const bool ok = readStr(L, lua_gettop(L), "buttons[" + std::to_string(i) + "]", 24, false, b, err);
        lua_pop(L, 1);
        if (!ok) return false;
        out.push_back(b);
    }
    return true;
}
bool readInt(lua_State* L, int idx, const char* what, lua_Integer lo, lua_Integer hi, int& out, std::string& err) {
    int isnum = 0;
    const lua_Integer v = lua_tointegerx(L, idx, &isnum);
    if (!isnum || v < lo || v > hi) { err = std::string(what) + " must be a whole number " + std::to_string(lo) + ".." + std::to_string(hi); return false; }
    out = (int)v;
    return true;
}
// eden.ask(title, body, buttons) / eden.ask{...} and eden.input(title, body [, default]) / eden.input{...}.
// Never raises (the caller's strings are alive): false + err.
bool parseDialog(lua_State* L, DlgReq& r, std::string& err) {
    const std::string fn = r.input ? "eden.input" : "eden.ask";
    r.ok = "OK"; r.cancel = "Cancel";
    if (lua_type(L, 1) == LUA_TTABLE) {
        lua_pushnil(L);
        while (lua_next(L, 1)) {
            const int v = lua_gettop(L);
            const std::string key = lua_type(L, v - 1) == LUA_TSTRING ? lua_tostring(L, v - 1) : "";
            bool ok = true;
            if (key == "title") ok = readStr(L, v, "title", 60, true, r.title, err);
            else if (key == "body") ok = readStr(L, v, "body", 400, true, r.body, err);
            else if (!r.input && key == "buttons") ok = readButtons(L, v, r.buttons, err);
            else if (!r.input && key == "danger") ok = readInt(L, v, "danger", 1, 4, r.danger, err);
            else if (r.input && key == "default") ok = readStr(L, v, "default", 256, true, r.def, err);
            else if (r.input && key == "max") ok = readInt(L, v, "max", 1, 256, r.max, err);
            else if (r.input && key == "lines") ok = readInt(L, v, "lines", 1, 4, r.lines, err);
            else if (r.input && key == "ok") ok = readStr(L, v, "ok", 24, false, r.ok, err);
            else if (r.input && key == "cancel") ok = readStr(L, v, "cancel", 24, false, r.cancel, err);
            else { err = "unknown key '" + key + "'"; ok = false; }
            if (!ok) { lua_settop(L, 1); err = fn + ": " + err; return false; }
            lua_pop(L, 1);
        }
    } else {
        bool ok = readStr(L, 1, "title", 60, true, r.title, err);
        if (ok && !lua_isnoneornil(L, 2)) ok = readStr(L, 2, "body", 400, true, r.body, err);
        if (ok && !r.input) ok = readButtons(L, 3, r.buttons, err);
        if (ok && r.input && !lua_isnoneornil(L, 3)) ok = readStr(L, 3, "default", 256, true, r.def, err);
        if (!ok) { err = fn + ": " + err; return false; }
    }
    if (!r.input && r.buttons.empty()) { err = fn + ": buttons is required"; return false; }
    if (!r.input && r.danger > (int)r.buttons.size()) { err = fn + ": danger is past the last button"; return false; }
    if (r.input && (int)r.def.size() > r.max) r.def.resize(r.max);
    return true;
}

void dlgClosed(int ticket, int index, const char* text, const char* why) {
    if (g_dlgShownPack) g_dlgShownPack->dlgNext = g_clock + 0.5;   // V11: the player gets frames to reach the pause menu
    g_dlgShownTicket = 0;
    g_dlgShownPack = NULL;
    g_dlgResults.push_back(DlgRes{ticket, index, text ? text : "", why ? why : ""});
}
void onAskChosen(int j) { dlgClosed(g_dlgShownTicket, j + 1, "", ""); }
void onInputChosen(int j, const char* text) {
    if (j == 0) dlgClosed(g_dlgShownTicket, 0, text, "");
    else dlgClosed(g_dlgShownTicket, 0, "", "dismissed");
}
void onDialogEnd(int token, int why) {   // GLDialog: replaced by an engine dialog, or the footer link was tapped
    if (why == GLDialog::END_LINK) {
        if (g_dlgShownPack) g_dlgShownPack->muted = true;
        dlgClosed(token, 0, "", "muted");
    } else dlgClosed(token, 0, "", "replaced");
}

void showDialog(const DlgReq& r) {
    Pack* p = r.p;
    const bool link = p->dlgSeen && g_clock - p->dlgLast < 60.0;   // V11: a second dialog within 60 s of game time
    p->dlgSeen = true;
    p->dlgLast = g_clock;
    const char* b[4];
    if (!r.input) {
        for (size_t i = 0; i < r.buttons.size(); ++i) b[i] = r.buttons[i].c_str();
        GLDialog::show(r.title.c_str(), r.body.c_str(), b, (int)r.buttons.size(), onAskChosen);
        if (r.danger) GLDialog::setDanger(r.danger - 1);
    } else {
        b[0] = r.ok.c_str(); b[1] = r.cancel.c_str();
        GLDialog::prompt(r.title.c_str(), r.body.c_str(), r.def.c_str(), r.max, b, 2, onInputChosen, r.lines);
    }
    const std::string footer = "Mod: " + p->id;
    GLDialog::setOwner(r.ticket, footer.c_str(), link ? "Stop dialogs from this mod" : NULL, onDialogEnd);
    g_dlgShownTicket = r.ticket;   // after show(): a show() over a mod dialog reports to the OLD owner first
    g_dlgShownPack = p;
}

Co* coOfTicket(int ticket) {
    for (std::unique_ptr<Pack>& p : g_packs)
        for (Co& c : p->cos) if (!c.done && c.ticket == ticket) return &c;
    return NULL;
}

}  // namespace

bool hasResult(int ticket) {
    for (const DlgRes& r : g_dlgResults) if (r.ticket == ticket) return true;
    return false;
}

// End of update(): one mod dialog at a time, the first queued request whose pack is past its 0.5 s gap.
void pumpDialogs() {
    for (size_t i = 0; i < g_dlgQueue.size();) {
        DlgReq& r = g_dlgQueue[i];
        if (r.p->stopped || !coOfTicket(r.ticket)) { g_dlgQueue.erase(g_dlgQueue.begin() + i); continue; }
        if (r.p->muted) { g_dlgResults.push_back(DlgRes{r.ticket, 0, "", "muted"}); g_dlgQueue.erase(g_dlgQueue.begin() + i); continue; }
        ++i;
    }
    if (GLDialog::active()) return;
    for (size_t i = 0; i < g_dlgQueue.size(); ++i) {
        if (g_clock < g_dlgQueue[i].p->dlgNext) continue;
        const DlgReq r = g_dlgQueue[i];
        g_dlgQueue.erase(g_dlgQueue.begin() + i);
        showDialog(r);
        return;
    }
}

namespace {

int uiStep(lua_State* L, int, lua_KContext ctx) {
    const int ticket = (int)ctx;
    for (size_t i = 0; i < g_dlgResults.size(); ++i) {
        const DlgRes& r = g_dlgResults[i];
        if (r.ticket != ticket) continue;
        int n;
        if (!r.why.empty()) { lua_pushnil(L); lua_pushstring(L, r.why.c_str()); n = 2; }
        else if (r.index > 0) { lua_pushinteger(L, r.index); n = 1; }
        else { lua_pushlstring(L, r.text.data(), r.text.size()); n = 1; }
        g_dlgResults.erase(g_dlgResults.begin() + i);
        return n;
    }
    lua_pushnil(L);
    lua_pushstring(L, "dismissed");
    return 2;
}

// The call pauses the handler like eden.wait until the player answers (WAIT_UI: `Co::ticket`; no timer, no work
// budget, one coroutine slot). Returns the button index (ask) or the text (input), or nil, why.
int apiDialog(lua_State* L, bool input) {
    static char msg[300];
    const char* nilWhy = NULL;
    int ticket = 0;
    msg[0] = 0;
    {   // (everything with a destructor ends here, before luaL_error and lua_yieldk throw)
        DlgReq r;
        std::string err;
        r.input = input;
        const std::string fn = input ? "eden.input" : "eden.ask";
        Pack* p = packOf(L);
        if (!parseDialog(L, r, err)) {}
        else if (g_leaving) err = fn + ": can't pause while the world closes";
        else if (!lua_isyieldable(L)) err = fn + " can't pause here (inside a callback that can't pause)";
        else if (!worldOpen()) err = "no world is open";
        else if (p->muted) nilWhy = "muted";
        else if (input && !GLDialog::textEntryAvailable()) nilWhy = "unavailable";
        else {
            int pending = 0;
            for (const DlgReq& q : g_dlgQueue) pending += q.p == p;
            Co* c = NULL;
            for (Co& k : p->cos) if (k.T == L && !k.done) c = &k;
            if (pending >= 1 || g_dlgQueue.size() >= 4) nilWhy = "busy";
            else if (!c) err = fn + " can't pause here";
            else {
                r.p = p;
                r.ticket = c->ticket = ++g_ticket;
                ticket = r.ticket;
                if (testDialogNoQueue) showDialog(r);   // mutation: no queue, a second dialog replaces the first
                else g_dlgQueue.push_back(r);
            }
        }
        if (!err.empty()) std::snprintf(msg, sizeof msg, "%s", err.c_str());
    }
    if (msg[0]) return luaL_error(L, "%s", msg);
    if (nilWhy) { lua_pushnil(L); lua_pushstring(L, nilWhy); return 2; }
    return lua_yieldk(L, 0, ticket, uiStep);
}

}  // namespace

int apiAsk(lua_State* L) { return apiDialog(L, false); }
int apiInput(lua_State* L) { return apiDialog(L, true); }

namespace {

// ---- K.7-3a: eden.menu{...} (V8, V12, V13) ---------------------------------------------------------------
// The spec is read once into ModMenu::Spec (plain C++: no Lua value is held but the two callbacks and the handle),
// with every cap of plan V8; a violation raises with its path ("tabs[2].rows[7].label: longer than 40 bytes"), an
// unknown row type or key raises too (silently dropping a row would hide the bug). ModMenuScreen draws it; what the
// player does comes back through menuInput / menuClosed and runs as an ordinary handler coroutine in step 2.
const char* const kMenuMeta = "emod.menu";
enum { MENU_TABS_MAX = 8, MENU_TAB_ROWS_MAX = 48, MENU_ROWS_MAX = 128, MENU_LABEL_MAX = 40, MENU_HINT_MAX = 120,
       MENU_TEXT_MAX = 400, MENU_ACTION_MAX = 16, MENU_OPTIONS_MAX = 8, MENU_OPTION_MAX = 24, MENU_STEPS_MAX = 1000 };
struct MenuUD { int serial; };
struct MenuEv { int serial; bool close; int tab, row; ModMenu::Row now; };
std::vector<MenuEv> g_menuEvents;
int g_menuSerial = 0;
std::set<std::string> g_iconWarned;   // unknown icon names already reported (once per name until the world closes)

bool menuIdOk(const std::string& s) { return cmdNameOk(s.data(), s.size()); }
bool readBool(lua_State* L, int idx, const std::string& what, bool& out, std::string& err) {
    if (lua_type(L, idx) != LUA_TBOOLEAN) { err = what + " must be true or false"; return false; }
    out = lua_toboolean(L, idx) != 0;
    return true;
}
bool readNum(lua_State* L, int idx, const std::string& what, double& out, std::string& err) {
    if (lua_type(L, idx) != LUA_TNUMBER || !std::isfinite((double)lua_tonumber(L, idx))) { err = what + " must be a number"; return false; }
    out = (double)lua_tonumber(L, idx);
    return true;
}
bool readIcon(lua_State* L, int idx, const std::string& what, Pack* p, int& out, std::string& err) {
    std::string name;
    if (!readStr(L, idx, what, 64, false, name, err)) return false;
    out = name.find(':') != std::string::npos ? ContentPack::packIconByName(name) : uiIconByName(name.c_str());   // K.7-3c: "<pack>:<icon>"
    if (out < 0) {   // V13: a pack written for a later atlas still opens; the fallback draws and the console says so once
        out = UIICON_FALLBACK;
        if (g_iconWarned.insert(name).second)
            Console::print(CmdScript::Sink::ERR, "[" + p->id + "] warning: " + what + ": no icon \"" + name + "\" in this build or world (drawn as \"settings\")");
    }
    return true;
}
const char* const kRowTypes[] = {"heading", "text", "row", "button", "toggle", "slider", "choice"};

// Reads one key of a row (or of m:set's fields, `set` = true: no id/type, a value checked against the row as it is).
bool menuRowKey(lua_State* L, int v, const std::string& key, const std::string& kp, Pack* p, ModMenu::Row& r,
                bool set, int* choiceValue, std::string& err) {
    const int t = r.type;
    if (key == "label") return readStr(L, v, kp, t == ModMenu::R_TEXT ? MENU_TEXT_MAX : MENU_LABEL_MAX, false, r.label, err);
    if (key == "hint" && t >= ModMenu::R_ROW) return readStr(L, v, kp, MENU_HINT_MAX, true, r.hint, err);
    if (key == "detail" && t == ModMenu::R_ROW) return readStr(L, v, kp, MENU_HINT_MAX, true, r.detail, err);
    if (key == "icon" && t == ModMenu::R_ROW) return readIcon(L, v, kp, p, r.icon, err);
    if (key == "action" && t == ModMenu::R_BUTTON) return readStr(L, v, kp, MENU_ACTION_MAX, false, r.action, err);
    if (key == "danger" && t == ModMenu::R_BUTTON) return readBool(L, v, kp, r.danger, err);
    if (key == "enabled" && t >= ModMenu::R_ROW) return readBool(L, v, kp, r.enabled, err);
    if (key == "value" && t == ModMenu::R_TOGGLE) return readBool(L, v, kp, r.on, err);
    if (key == "value" && t == ModMenu::R_SLIDER) {
        if (!readNum(L, v, kp, r.value, err)) return false;
        if (set && (r.value < r.min || r.value > r.max)) { err = kp + " is outside min..max"; return false; }
        return true;
    }
    if (key == "value" && t == ModMenu::R_CHOICE) {
        int n = 0;
        if (!readInt(L, v, kp.c_str(), 1, MENU_OPTIONS_MAX, n, err)) return false;
        if (set && n > (int)r.options.size()) { err = kp + " is past the last option"; return false; }
        *choiceValue = n;
        return true;
    }
    if (!set && t == ModMenu::R_SLIDER && (key == "min" || key == "max" || key == "step"))
        return readNum(L, v, kp, key == "min" ? r.min : key == "max" ? r.max : r.step, err);
    if (!set && key == "options" && t == ModMenu::R_CHOICE) {
        if (lua_type(L, v) != LUA_TTABLE) { err = kp + " must be a table of 2 to 8 strings"; return false; }
        const lua_Integer n = (lua_Integer)lua_rawlen(L, v);
        if (n < 2 || n > MENU_OPTIONS_MAX) { err = kp + " must have 2 to 8 entries"; return false; }
        r.options.clear();
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, v, i);
            std::string o;
            const bool ok = readStr(L, lua_gettop(L), kp + "[" + std::to_string((long long)i) + "]", MENU_OPTION_MAX, false, o, err);
            lua_pop(L, 1);
            if (!ok) return false;
            r.options.push_back(o);
        }
        return true;
    }
    err = kp + ": unknown key (type '" + std::string(kRowTypes[t]) + "')";
    return false;
}

bool parseMenuRow(lua_State* L, int idx, const std::string& path, Pack* p, ModMenu::Row& r, std::string& err) {
    const int top = lua_gettop(L);
    idx = lua_absindex(L, idx);
    if (lua_type(L, idx) != LUA_TTABLE) { err = path + " must be a table"; return false; }
    lua_pushliteral(L, "type");
    lua_rawget(L, idx);
    std::string type;
    bool ok = readStr(L, lua_gettop(L), path + ".type", 16, false, type, err);
    lua_settop(L, top);
    if (!ok) return false;
    r = ModMenu::Row();
    r.type = -1;
    for (int k = 0; k < (int)(sizeof kRowTypes / sizeof kRowTypes[0]); ++k) if (type == kRowTypes[k]) r.type = k;
    if (r.type < 0) { err = path + ".type: unknown row type '" + type + "'"; return false; }
    bool hasLabel = false, hasId = false, hasAction = false, hasMin = false, hasMax = false, hasValue = false, hasOptions = false;
    int choiceValue = 1;
    lua_pushnil(L);
    while (lua_next(L, idx)) {
        const int v = lua_gettop(L);
        if (lua_type(L, v - 1) != LUA_TSTRING) { lua_settop(L, top); err = path + ": a key must be a name"; return false; }
        const std::string key = lua_tostring(L, v - 1), kp = path + "." + key;
        if (key == "type") ok = true;
        else if (key == "id") {
            hasId = true;
            ok = readStr(L, v, kp, 24, false, r.id, err);
            if (ok && !menuIdOk(r.id)) { err = kp + ": an id matches [a-z0-9_]{1,24}"; ok = false; }
        } else {
            ok = menuRowKey(L, v, key, kp, p, r, false, &choiceValue, err);
            hasLabel |= key == "label"; hasAction |= key == "action"; hasMin |= key == "min"; hasMax |= key == "max";
            hasValue |= key == "value"; hasOptions |= key == "options";
        }
        if (!ok) { lua_settop(L, top); return false; }
        lua_pop(L, 1);
    }
    lua_settop(L, top);
    if (!hasLabel) { err = path + ".label is required"; return false; }
    if (r.type >= ModMenu::R_ROW && !hasId) { err = path + ".id is required (on_action names the row by it)"; return false; }
    if (r.type == ModMenu::R_BUTTON && !hasAction) { err = path + ".action is required (the button's text)"; return false; }
    if (r.type == ModMenu::R_SLIDER) {
        if (!hasMin || !hasMax) { err = path + ": a slider needs min and max"; return false; }
        if (!(r.min < r.max)) { err = path + ": min must be less than max"; return false; }
        if (!(r.step > 0)) { err = path + ".step must be more than 0"; return false; }
        if ((r.max - r.min) / r.step > MENU_STEPS_MAX + 1e-9) { err = path + ": (max - min) / step is more than 1000"; return false; }
        if (!hasValue) r.value = r.min;
        if (r.value < r.min || r.value > r.max) { err = path + ".value is outside min..max"; return false; }
        r.value = ContentPack::snapToStep(r.value, r.min, r.max, r.step);
    }
    if (r.type == ModMenu::R_CHOICE) {
        if (!hasOptions) { err = path + ".options is required"; return false; }
        if (choiceValue > (int)r.options.size()) { err = path + ".value is past the last option"; return false; }
        r.choice = choiceValue - 1;
    }
    return true;
}

// rows = the table at idx; appends to tab.rows, counting toward *total.
bool parseMenuRows(lua_State* L, int idx, const std::string& path, Pack* p, ModMenu::Tab& tab, int* total,
                   std::set<std::string>& ids, std::string& err) {
    if (lua_type(L, idx) != LUA_TTABLE) { err = path + " must be a table of rows"; return false; }
    const lua_Integer n = (lua_Integer)lua_rawlen(L, idx);
    if (n > MENU_TAB_ROWS_MAX) { err = path + ": more than 48 rows in a tab"; return false; }
    for (lua_Integer i = 1; i <= n; ++i) {
        const std::string rp = path + "[" + std::to_string((long long)i) + "]";
        if (++*total > MENU_ROWS_MAX) { err = rp + ": more than 128 rows in the menu"; return false; }
        lua_rawgeti(L, idx, i);
        ModMenu::Row r;
        const bool ok = parseMenuRow(L, lua_gettop(L), rp, p, r, err);
        lua_pop(L, 1);
        if (!ok) return false;
        if (!r.id.empty() && !ids.insert(r.id).second) { err = rp + ".id: '" + r.id + "' is used twice in this menu"; return false; }
        tab.rows.push_back(r);
    }
    return true;
}

bool parseMenu(lua_State* L, int idx, Pack* p, ModMenu::Spec& s, std::string& err) {
    const int top = lua_gettop(L);
    bool hasTitle = false, hasTabs = false, hasRows = false;
    int total = 0;
    std::set<std::string> ids, tabIds;
    lua_pushnil(L);
    while (lua_next(L, idx)) {
        const int v = lua_gettop(L);
        if (lua_type(L, v - 1) != LUA_TSTRING) { lua_settop(L, top); err = "a key must be a name"; return false; }
        const std::string key = lua_tostring(L, v - 1);
        bool ok = true;
        if (key == "id") {
            ok = readStr(L, v, "id", 24, false, s.id, err);
            if (ok && !menuIdOk(s.id)) { err = "id: an id matches [a-z0-9_]{1,24}"; ok = false; }
        } else if (key == "title") { hasTitle = true; ok = readStr(L, v, "title", MENU_LABEL_MAX, false, s.title, err); }
        else if (key == "on_action" || key == "on_close") {
            if (lua_type(L, v) != LUA_TFUNCTION && lua_type(L, v) != LUA_TNIL) { err = key + " must be a function"; ok = false; }
        } else if (key == "rows") {
            hasRows = true;
            s.tabs.push_back(ModMenu::Tab());
            ok = parseMenuRows(L, v, "rows", p, s.tabs.back(), &total, ids, err);
        } else if (key == "tabs") {
            hasTabs = true;
            if (lua_type(L, v) != LUA_TTABLE) { err = "tabs must be a table of 1 to 8 tabs"; ok = false; }
            const lua_Integer n = ok ? (lua_Integer)lua_rawlen(L, v) : 0;
            if (ok && (n < 1 || n > MENU_TABS_MAX)) { err = "tabs must have 1 to 8 entries"; ok = false; }
            for (lua_Integer i = 1; ok && i <= n; ++i) {
                const std::string tp = "tabs[" + std::to_string((long long)i) + "]";
                lua_rawgeti(L, v, i);
                const int ti = lua_gettop(L);
                ModMenu::Tab tab;
                bool tabRows = false;
                if (lua_type(L, ti) != LUA_TTABLE) { err = tp + " must be a table"; ok = false; }
                if (ok) {
                    lua_pushnil(L);
                    while (ok && lua_next(L, ti)) {
                        const int tv = lua_gettop(L);
                        const std::string tk = lua_type(L, tv - 1) == LUA_TSTRING ? lua_tostring(L, tv - 1) : "", kp = tp + "." + tk;
                        if (tk == "id") {
                            ok = readStr(L, tv, kp, 24, false, tab.id, err);
                            if (ok && !menuIdOk(tab.id)) { err = kp + ": an id matches [a-z0-9_]{1,24}"; ok = false; }
                            if (ok && !tabIds.insert(tab.id).second) { err = kp + ": '" + tab.id + "' is used twice in this menu"; ok = false; }
                        } else if (tk == "label") ok = readStr(L, tv, kp, MENU_LABEL_MAX, false, tab.label, err);
                        else if (tk == "icon") ok = readIcon(L, tv, kp, p, tab.icon, err);
                        else if (tk == "rows") { tabRows = true; ok = parseMenuRows(L, tv, kp, p, tab, &total, ids, err); }
                        else { err = tk.empty() ? tp + ": a key must be a name" : kp + ": unknown key for a tab"; ok = false; }
                        lua_settop(L, ok ? tv - 1 : ti);
                    }
                }
                if (ok && !tabRows) { err = tp + ".rows is required"; ok = false; }
                if (ok && n > 1 && tab.label.empty()) { err = tp + ".label is required (the menu has more than one tab)"; ok = false; }
                if (ok && n > 1 && tab.id.empty()) { err = tp + ".id is required (the menu has more than one tab)"; ok = false; }
                lua_settop(L, v);
                if (ok) s.tabs.push_back(tab);
            }
        } else { err = key + ": unknown key"; ok = false; }
        if (!ok) { lua_settop(L, top); return false; }
        lua_pop(L, 1);
    }
    lua_settop(L, top);
    if (!hasTitle) { err = "title is required"; return false; }
    if (hasTabs == hasRows) { err = hasTabs ? "give tabs or rows, not both" : "tabs (or rows) is required"; return false; }
    s.pack = p->id;
    return true;
}

MenuRec* menuRec(Pack* p, int serial) {
    for (std::unique_ptr<MenuRec>& m : p->menus) if (m->serial == serial) return m.get();
    return NULL;
}
bool menuFind(int serial, Pack** pp, MenuRec** mm) {
    for (std::unique_ptr<Pack>& p : g_packs)
        if (MenuRec* m = menuRec(p.get(), serial)) { *pp = p.get(); *mm = m; return true; }
    return false;
}
// The record closed (the player, m:close): on_close is queued; the handle stays referenced until it has run.
void menuClose(MenuRec* m) {
    m->open = false;
    g_menuEvents.push_back(MenuEv{m->serial, true, 0, 0, ModMenu::Row()});
}
bool menuShow(Pack* p, MenuRec* m, lua_State* L, int handleIdx) {
    if (ModMenuScreen::isOpen() || p->muted) return false;
    if (m->self == LUA_NOREF) { lua_pushvalue(L, handleIdx); m->self = luaL_ref(L, LUA_REGISTRYINDEX); }
    m->open = true;
    ModMenuScreen::open(m->serial, m->spec, m->tab);
    return true;
}

}  // namespace

// eden.menu{...} -> a handle, or nil, why ("busy": a mod menu is open; "muted": the player stopped this pack's dialogs).
int apiMenu(lua_State* L) {
    Pack* p = packOf(L);
    if (g_leaving) return luaL_error(L, "eden.menu: can't pause while the world closes");
    if (!worldOpen() || g_session) return luaL_error(L, "no world is open");
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 1);
    std::unique_ptr<MenuRec> m(new MenuRec());
    std::string err;
    if (!parseMenu(L, 1, p, m->spec, err)) return luaL_error(L, "eden.menu: %s", err.c_str());
    if (p->muted || ModMenuScreen::isOpen()) {
        lua_pushnil(L);
        lua_pushstring(L, p->muted ? "muted" : "busy");
        return 2;
    }
    MenuUD* u = (MenuUD*)lua_newuserdatauv(L, sizeof(MenuUD), 0);   // index 2
    u->serial = 0;
    luaL_setmetatable(L, kMenuMeta);
    for (const char* f : {"on_action", "on_close"}) {
        lua_pushstring(L, f);
        lua_rawget(L, 1);
        const int ref = lua_type(L, -1) == LUA_TFUNCTION ? luaL_ref(L, LUA_REGISTRYINDEX) : (lua_pop(L, 1), LUA_NOREF);
        (f[3] == 'a' ? m->onAction : m->onClose) = ref;
    }
    m->serial = u->serial = ++g_menuSerial;
    MenuRec* rec = m.get();
    p->menus.push_back(std::move(m));
    menuShow(p, rec, L, 2);
    lua_settop(L, 2);
    return 1;
}

namespace {

MenuRec* checkMenu(lua_State* L, Pack** pp) {
    MenuUD* u = (MenuUD*)luaL_checkudata(L, 1, kMenuMeta);
    Pack* p = packOf(L);
    MenuRec* m = menuRec(p, u->serial);
    if (!m) luaL_error(L, "this menu is gone");
    *pp = p;
    return m;
}
// m:set(row, {label=, detail=, hint=, value=, enabled=, action=, danger=, icon=}) -> true
int menuSet(lua_State* L) {
    Pack* p;
    MenuRec* m = checkMenu(L, &p);
    size_t n;
    const std::string id(luaL_checklstring(L, 2, &n), n);
    luaL_checktype(L, 3, LUA_TTABLE);
    lua_settop(L, 3);
    int ti = -1, ri = -1;
    for (size_t t = 0; t < m->spec.tabs.size() && ti < 0; ++t)
        for (size_t r = 0; r < m->spec.tabs[t].rows.size(); ++r)
            if (m->spec.tabs[t].rows[r].id == id) { ti = (int)t; ri = (int)r; break; }
    if (ti < 0) return luaL_argerror(L, 2, "this menu has no row with that id");
    ModMenu::Row r = m->spec.tabs[(size_t)ti].rows[(size_t)ri];
    std::string err;
    int choiceValue = r.choice + 1;
    lua_pushnil(L);
    while (lua_next(L, 3)) {
        if (lua_type(L, -2) != LUA_TSTRING) return luaL_error(L, "m:set: a key must be a name");
        const std::string key = lua_tostring(L, -2);
        if (!menuRowKey(L, lua_gettop(L), key, key, p, r, true, &choiceValue, err)) return luaL_error(L, "m:set: %s", err.c_str());
        lua_pop(L, 1);
    }
    if (r.type == ModMenu::R_SLIDER) r.value = ContentPack::snapToStep(r.value, r.min, r.max, r.step);
    if (r.type == ModMenu::R_CHOICE) r.choice = choiceValue - 1;
    m->spec.tabs[(size_t)ti].rows[(size_t)ri] = r;
    if (m->open && ModMenuScreen::serial() == m->serial) ModMenuScreen::setRow(ti, ri, r);
    lua_pushboolean(L, 1);
    return 1;
}
// m:tab(id) -> true, or false when the menu has no such tab.
int menuTab(lua_State* L) {
    Pack* p;
    MenuRec* m = checkMenu(L, &p);
    const char* id = luaL_checkstring(L, 2);
    for (size_t t = 0; t < m->spec.tabs.size(); ++t)
        if (m->spec.tabs[t].id == id) {
            m->tab = (int)t;
            if (m->open && ModMenuScreen::serial() == m->serial) ModMenuScreen::showTab((int)t);
            lua_pushboolean(L, 1);
            return 1;
        }
    lua_pushboolean(L, 0);
    return 1;
}
// m:close() -> true, or false when it was not open. on_close runs (step 2 of the next update).
int menuCloseApi(lua_State* L) {
    Pack* p;
    MenuRec* m = checkMenu(L, &p);
    if (!m->open) { lua_pushboolean(L, 0); return 1; }
    if (ModMenuScreen::serial() == m->serial) ModMenuScreen::close();
    menuClose(m);
    lua_pushboolean(L, 1);
    return 1;
}
// m:open() -> true (it is open), or false while another mod menu is open or the pack is muted.
int menuOpenApi(lua_State* L) {
    Pack* p;
    MenuRec* m = checkMenu(L, &p);
    if (g_leaving) return luaL_error(L, "m:open: can't pause while the world closes");
    if (m->open) { lua_pushboolean(L, 1); return 1; }
    lua_pushboolean(L, menuShow(p, m, L, 1));
    return 1;
}
int menuGc(lua_State* L) {
    MenuUD* u = (MenuUD*)lua_touserdata(L, 1);
    Pack* p = packOf(L);
    for (size_t i = 0; i < p->menus.size(); ++i) {
        MenuRec* m = p->menus[i].get();
        if (m->serial != u->serial) continue;
        if (!p->closing) {   // (inside lua_close the whole registry goes anyway)
            if (m->onAction != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, m->onAction);
            if (m->onClose != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, m->onClose);
        }
        p->menus.erase(p->menus.begin() + (long)i);
        break;
    }
    return 0;
}
const luaL_Reg kMenuMethods[] = {{"set", menuSet}, {"tab", menuTab}, {"close", menuCloseApi}, {"open", menuOpenApi}, {NULL, NULL}};

}  // namespace

void openMenuMeta(lua_State* L) {
    luaL_newmetatable(L, kMenuMeta);   // K.7-3a: the eden.menu handle
    luaL_newlib(L, kMenuMethods);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, menuGc);
    lua_setfield(L, -2, "__gc");
    lua_pushliteral(L, "emod.menu");
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
}

namespace {

// ---- MX.3a: eden.hud{...} ----------------------------------------------------------------------------------
// The spec is read into ModScript::HudPanel (no Lua value is held); Hud::renderModHud draws it. Same validation
// style as eden.menu: an unknown key or a broken cap raises with its path.
const char* const kHudMeta = "emod.hud";
enum { HUD_LABEL_MAX = 16, HUD_VALUE_MAX = 24, HUD_TIMER_MAX = 359999 };   // 99:59:59
const char* const kHudRowTypes[] = {"text", "bar", "timer"};
struct HudUD { int serial; };
struct TimerEv { Pack* p; std::string panel, row; };
std::vector<TimerEv> g_timerEvents;
int g_hudSerial = 0;

bool hudValue(lua_State* L, int v, const std::string& kp, HudRow& r, std::string& err) {
    if (r.type == HUD_TEXT) {
        if (lua_type(L, v) != LUA_TNUMBER) return readStr(L, v, kp, HUD_VALUE_MAX, true, r.text, err);
        char b[48];   // a score or a count, as print() writes it
        if (lua_isinteger(L, v)) std::snprintf(b, sizeof b, "%lld", (long long)lua_tointeger(L, v));
        else std::snprintf(b, sizeof b, "%.14g", (double)lua_tonumber(L, v));
        if (std::strlen(b) > HUD_VALUE_MAX) { err = kp + " is longer than " + std::to_string((int)HUD_VALUE_MAX) + " bytes"; return false; }
        r.text = b;
        return true;
    }
    double n = 0;
    if (!readNum(L, v, kp, n, err)) return false;
    if (n < 0 || n > (r.type == HUD_BAR ? 1.0 : (double)HUD_TIMER_MAX)) {
        err = kp + (r.type == HUD_BAR ? " must be 0..1" : " must be 0..359999 seconds");
        return false;
    }
    r.num = n;
    return true;
}
// One key of a row (or of hud:set's fields, which take no id or type).
bool hudRowKey(lua_State* L, int v, const std::string& key, const std::string& kp, Pack* p, HudRow& r, std::string& err) {
    if (key == "label") return readStr(L, v, kp, HUD_LABEL_MAX, true, r.label, err);
    if (key == "value") return hudValue(L, v, kp, r, err);
    if (key == "icon") return readIcon(L, v, kp, p, r.icon, err);
    if (key == "run" && r.type == HUD_TIMER) {
        int isnum = 0;
        const lua_Integer n = lua_tointegerx(L, v, &isnum);
        if (!isnum || n < -1 || n > 1) { err = kp + " must be 1 (up), -1 (down) or 0 (held)"; return false; }
        r.run = (int)n;
        return true;
    }
    err = kp + ": unknown key (type '" + std::string(kHudRowTypes[r.type]) + "')";
    return false;
}
bool parseHudRow(lua_State* L, int idx, const std::string& path, Pack* p, HudRow& r, std::string& err) {
    if (lua_type(L, idx) != LUA_TTABLE) { err = path + " must be a table"; return false; }
    const int top = lua_gettop(L);
    lua_pushliteral(L, "type");   // first: what `value` may be depends on it
    lua_rawget(L, idx);
    std::string type;
    bool ok = readStr(L, lua_gettop(L), path + ".type", 16, false, type, err);
    lua_settop(L, top);
    if (!ok) return false;
    r.type = -1;
    for (int k = 0; k < 3; ++k) if (type == kHudRowTypes[k]) r.type = k;
    if (r.type < 0) { err = path + ".type: unknown row type '" + type + "'"; return false; }
    bool hasId = false, hasLabel = false;
    lua_pushnil(L);
    while (lua_next(L, idx)) {
        const int v = lua_gettop(L);
        if (lua_type(L, v - 1) != LUA_TSTRING) { lua_settop(L, top); err = path + ": a key must be a name"; return false; }
        const std::string key = lua_tostring(L, v - 1), kp = path + "." + key;
        if (key == "type") ok = true;
        else if (key == "id") {
            hasId = true;
            ok = readStr(L, v, kp, 24, false, r.id, err);
            if (ok && !menuIdOk(r.id)) { err = kp + ": an id matches [a-z0-9_]{1,24}"; ok = false; }
        } else {
            ok = hudRowKey(L, v, key, kp, p, r, err);
            hasLabel |= key == "label";
        }
        if (!ok) { lua_settop(L, top); return false; }
        lua_pop(L, 1);
    }
    if (!hasId) { err = path + ".id is required"; return false; }
    if (!hasLabel) { err = path + ".label is required"; return false; }
    return true;
}
bool parseHud(lua_State* L, int idx, Pack* p, HudPanel& s, std::string& err) {
    const int top = lua_gettop(L);
    bool hasRows = false;
    lua_pushnil(L);
    while (lua_next(L, idx)) {
        const int v = lua_gettop(L);
        if (lua_type(L, v - 1) != LUA_TSTRING) { lua_settop(L, top); err = "a key must be a name"; return false; }
        const std::string key = lua_tostring(L, v - 1);
        bool ok = true;
        if (key == "id") {
            ok = readStr(L, v, "id", 24, false, s.id, err);
            if (ok && !menuIdOk(s.id)) { err = "id: an id matches [a-z0-9_]{1,24}"; ok = false; }
        } else if (key == "rows") {
            hasRows = true;
            const lua_Integer n = lua_type(L, v) == LUA_TTABLE ? (lua_Integer)lua_rawlen(L, v) : 0;
            if (n < 1 || n > HUD_ROWS_MAX) { err = "rows must be a table of 1 to 4 rows"; ok = false; }
            for (lua_Integer i = 1; ok && i <= n; ++i) {
                const std::string rp = "rows[" + std::to_string((long long)i) + "]";
                lua_rawgeti(L, v, i);
                HudRow r;
                ok = parseHudRow(L, lua_gettop(L), rp, p, r, err);
                lua_pop(L, 1);
                if (ok)
                    for (const HudRow& o : s.rows)
                        if (o.id == r.id) { err = rp + ".id: '" + r.id + "' is used twice in this panel"; ok = false; }
                if (ok) s.rows.push_back(r);
            }
        } else { err = key + ": unknown key"; ok = false; }
        if (!ok) { lua_settop(L, top); return false; }
        lua_pop(L, 1);
    }
    if (!hasRows) { err = "rows is required"; return false; }
    return true;
}
// The handle's panel, or NULL: closed, or replaced by a later eden.hud.
HudPanel* checkHud(lua_State* L) {
    const HudUD* u = (const HudUD*)luaL_checkudata(L, 1, kHudMeta);
    Pack* p = packOf(L);
    return p->hud && p->hud->serial == u->serial ? p->hud.get() : NULL;
}
// hud:set(row, {label=, value=, run=, icon=}) -> true, or false when the panel is gone. All or nothing.
int hudSet(lua_State* L) {
    HudPanel* s = checkHud(L);
    size_t n;
    const std::string id(luaL_checklstring(L, 2, &n), n);
    luaL_checktype(L, 3, LUA_TTABLE);
    lua_settop(L, 3);
    if (!s) { lua_pushboolean(L, 0); return 1; }
    HudRow* row = NULL;
    for (HudRow& r : s->rows) if (r.id == id) row = &r;
    if (!row) return luaL_argerror(L, 2, "this panel has no row with that id");
    HudRow r = *row;
    std::string err;
    lua_pushnil(L);
    while (lua_next(L, 3)) {
        if (lua_type(L, -2) != LUA_TSTRING) return luaL_error(L, "hud:set: a key must be a name");
        const std::string key = lua_tostring(L, -2);
        if (!hudRowKey(L, lua_gettop(L), key, key, packOf(L), r, err)) return luaL_error(L, "hud:set: %s", err.c_str());
        lua_pop(L, 1);
    }
    *row = r;
    lua_pushboolean(L, 1);
    return 1;
}
// hud:show([false]) -> true, or false when the panel is gone. A hidden panel's timers still count.
int hudShow(lua_State* L) {
    HudPanel* s = checkHud(L);
    if (s) s->shown = lua_isnone(L, 2) || lua_toboolean(L, 2);
    lua_pushboolean(L, s != NULL);
    return 1;
}
// hud:close() -> true, or false when it was already gone.
int hudClose(lua_State* L) {
    const bool had = checkHud(L) != NULL;
    if (had) packOf(L)->hud.reset();
    lua_pushboolean(L, had);
    return 1;
}
const luaL_Reg kHudMethods[] = {{"set", hudSet}, {"show", hudShow}, {"close", hudClose}, {NULL, NULL}};

}  // namespace

// eden.hud{...} -> a handle. One panel a pack: a second call replaces the first, whose handle goes dead.
int apiHud(lua_State* L) {
    Pack* p = packOf(L);
    if (!worldOpen() || g_session) return luaL_error(L, "no world is open");
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 1);
    std::unique_ptr<HudPanel> s(new HudPanel());
    std::string err;
    if (!parseHud(L, 1, p, *s, err)) return luaL_error(L, "eden.hud: %s", err.c_str());
    HudUD* u = (HudUD*)lua_newuserdatauv(L, sizeof(HudUD), 0);
    u->serial = s->serial = ++g_hudSerial;
    luaL_setmetatable(L, kHudMeta);
    p->hud = std::move(s);
    return 1;
}
void openHudMeta(lua_State* L) {
    luaL_newmetatable(L, kHudMeta);
    luaL_newlib(L, kHudMethods);
    lua_setfield(L, -2, "__index");
    lua_pushliteral(L, "emod.hud");
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
}
void tickHudTimers(float etime) {
    for (std::unique_ptr<Pack>& p : g_packs) {
        if (p->stopped || !p->hud) continue;
        for (HudRow& r : p->hud->rows) {
            if (r.type != HUD_TIMER || !r.run) continue;
            r.num = std::min(r.num + (double)r.run * etime, (double)HUD_TIMER_MAX);
            // A countdown stepped in frame times lands a hair above zero on the frame that should end it.
            if (r.run < 0 && r.num <= 1e-4) {
                r.num = 0;
                r.run = 0;
                g_timerEvents.push_back(TimerEv{p.get(), p->hud->id, r.id});
            }
        }
    }
}
void dispatchHudTimers() {
    std::vector<TimerEv> evs;
    evs.swap(g_timerEvents);
    for (const TimerEv& e : evs) {
        if (e.p->stopped || e.p->handlers[EV_TIMER].empty()) continue;
        g_stats.events++;
        dispatch(e.p, EV_TIMER, [&](lua_State* L) {
            lua_pushlstring(L, e.panel.data(), e.panel.size());
            lua_pushlstring(L, e.row.data(), e.row.size());
            return 2;
        });
    }
}
int hudPanels(HudPanel* out[HUD_PANELS_SHOWN]) {
    int n = 0;
    for (std::unique_ptr<Pack>& p : g_packs)
        if (!p->stopped && p->hud && p->hud->shown && n < HUD_PANELS_SHOWN) out[n++] = p->hud.get();
    return n;
}

namespace {

// ---- K.7-3b: the pause menu's Mods page (U2) ----------------------------------------------------------------
struct PageTab { std::string pack; bool menu; };
std::vector<PageTab> g_pageTabs;
// A `setting` / `menu` event for one pack (not broadcast: the value belongs to that pack).
struct PackEv { std::string pack; int ev; std::string id; ContentPack::SettingValue now, old; std::string type; };
std::vector<PackEv> g_packEvents;
Pack* livePack(const std::string& id) {
    for (std::unique_ptr<Pack>& p : g_packs) if (p->id == id && !p->console) return p.get();
    return NULL;
}
bool packHandlesMenu(const std::string& id) {
    Pack* p = livePack(id);
    return p && !p->stopped && !p->handlers[EV_MENU].empty();
}
bool hasRealSettings(const ContentPack::ModPack& mp) {
    for (const ContentPack::ModSetting& st : mp.settings) if (!st.id.empty() && st.type != "heading") return true;
    return false;
}
void queueSettingEvent(const std::string& pack, int ev, const std::string& id, const std::string& type,
                       const ContentPack::SettingValue& now, const ContentPack::SettingValue& old) {
    if ((int)g_packEvents.size() >= MAX_EVENTS) { g_stats.eventsDropped++; return; }
    g_packEvents.push_back(PackEv{pack, ev, id, now, old, type});
}
std::string g_textPack;
int g_textIdx = -1;
void pageTextCb(int chosen, const char* text) {
    const std::string pid = g_textPack;
    const int i = g_textIdx;
    g_textPack.clear();
    g_textIdx = -1;
    const ContentPack::ModPack* mp = loadedPack(pid);
    if (chosen != 0 || !mp || !World::getWorld || !World::getWorld->fm || i < 0 || i >= (int)mp->settings.size()) return;
    const std::string& docs = World::getWorld->fm->documents;
    std::vector<ContentPack::SettingValue> vals = ContentPack::settingValues(docs, *mp);
    ContentPack::SettingValue v = vals[(size_t)i], old = v;
    std::string t = text ? text : "";
    for (char& c : t) if ((unsigned char)c < 0x20 || c == 0x7f) c = ' ';
    const int mx = mp->settings[(size_t)i].maxLen;
    if ((int)t.size() > mx) {
        t.resize((size_t)mx);
        while (!t.empty() && ((unsigned char)t[t.size() - 1] & 0xC0) == 0x80) t.erase(t.size() - 1);
        if (!t.empty() && (unsigned char)t[t.size() - 1] >= 0xC0) t.erase(t.size() - 1);
    }
    v.s = t;
    if (v.s == old.s || !ContentPack::saveSetting(docs, *mp, (size_t)i, v)) return;
    if (Pack* lp = livePack(pid)) if (lp->settingsRead && i < (int)lp->settingVals.size()) lp->settingVals[(size_t)i] = v;
    queueSettingEvent(pid, EV_SETTING, mp->settings[(size_t)i].id, "text", v, old);
    if (ModMenuScreen::serial() == MODS_PAGE) {   // the button shows the new text
        for (size_t t2 = 0; t2 < g_pageTabs.size(); ++t2)
            if (g_pageTabs[t2].pack == pid) {
                ModMenu::Row r;
                r.type = ModMenu::R_BUTTON; r.id = mp->settings[(size_t)i].id; r.label = mp->settings[(size_t)i].label;
                r.hint = mp->settings[(size_t)i].hint; r.action = v.s.size() > 24 ? v.s.substr(0, 22) + ".." : v.s;
                if (r.action.empty()) r.action = "Edit";
                ModMenuScreen::setRow((int)t2, i + (g_pageTabs[t2].menu ? 1 : 0), r);
            }
    }
}

// K.7-3b: `setting` (id, value, old) and `menu` () go to the one pack the Mods page named.
void dispatchPackEvents() {
    std::vector<PackEv> evs;
    evs.swap(g_packEvents);
    for (const PackEv& e : evs) {
        Pack* p = livePack(e.pack);
        if (!p || p->stopped || !p->L || p->handlers[e.ev].empty()) continue;
        g_stats.events++;
        dispatch(p, e.ev, [&](lua_State* L) {
            if (e.ev == EV_MENU) return 0;
            auto push = [&](const ContentPack::SettingValue& v) {
                if (e.type == "toggle") lua_pushboolean(L, v.b);
                else if (e.type == "slider") lua_pushnumber(L, v.n);
                else lua_pushlstring(L, v.s.data(), v.s.size());
            };
            lua_pushlstring(L, e.id.data(), e.id.size());
            push(e.now);
            push(e.old);
            return 3;
        });
    }
}

}  // namespace

// Step 2 of update(): what the player did in the menu this frame, in order.
void dispatchMenus() {
    std::vector<MenuEv> evs;
    evs.swap(g_menuEvents);
    for (const MenuEv& e : evs) {
        Pack* p;
        MenuRec* m;
        if (!menuFind(e.serial, &p, &m) || !p->L || m->self == LUA_NOREF) continue;
        const int fn = e.close ? m->onClose : m->onAction;
        const int self = m->self;
        if (fn != LUA_NOREF && !p->stopped) {
            const ModMenu::Row now = e.now;
            const std::string rowId = e.close ? std::string() : m->spec.tabs[(size_t)e.tab].rows[(size_t)e.row].id;
            if (spawn(p, fn, [&](lua_State* L) {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, self);
                    if (e.close) return 1;
                    lua_pushlstring(L, rowId.data(), rowId.size());
                    switch (now.type) {
                    case ModMenu::R_TOGGLE: lua_pushboolean(L, now.on); break;
                    case ModMenu::R_SLIDER: lua_pushnumber(L, now.value); break;
                    case ModMenu::R_CHOICE: lua_pushinteger(L, now.choice + 1); break;
                    default: lua_pushnil(L); break;
                    }
                    return 3;
                }, -1, e.close ? "menu on_close" : "menu on_action", NULL, false))
                runNew(p);
        }
        if (e.close && !m->open && m->self != LUA_NOREF && menuFind(e.serial, &p, &m)) {   // (the handler may have reopened it)
            luaL_unref(p->L, LUA_REGISTRYINDEX, m->self);
            m->self = LUA_NOREF;
        }
    }
    dispatchPackEvents();
}

void closeUi() {
    if (GLDialog::ownerToken()) GLDialog::dismiss();   // a mod's dialog does not outlive its world
    if (ModMenuScreen::isOpen()) ModMenuScreen::close();   // nor its menu (no on_close: the states are closing)
    g_menuEvents.clear();
    g_packEvents.clear();
    g_timerEvents.clear();
    g_dlgQueue.clear();
    g_dlgResults.clear();
    g_dlgShownTicket = 0;
    g_dlgShownPack = NULL;
}

void forgetIconWarnings() { g_iconWarned.clear(); }

// ---- K.7-3a: the menu screen's reports (World::update's input slot; Lua runs in step 2 of update())
void menuInput(int serial, int tab, int row, const ModMenu::Row& now) {
    Pack* p;
    MenuRec* m;
    if (!menuFind(serial, &p, &m) || tab < 0 || tab >= (int)m->spec.tabs.size() || row < 0 ||
        row >= (int)m->spec.tabs[(size_t)tab].rows.size()) return;
    m->spec.tabs[(size_t)tab].rows[(size_t)row] = now;   // the value the player set is the menu's now (m:set, a reopen)
    if ((int)g_menuEvents.size() < MAX_EVENTS) g_menuEvents.push_back(MenuEv{serial, false, tab, row, now});
    else g_stats.eventsDropped++;
}
bool modsPageAvailable() {
    if (!worldOpen() || g_session || MpWorld::active() || !g_started) return false;
    for (const ContentPack::ModPack& q : ContentPack::modReport().packs) {
        if (q.state != ContentPack::PACK_LOADED || q.refused) continue;
        if (hasRealSettings(q) || packHandlesMenu(q.id)) return true;
    }
    return false;
}
bool openModsPage() {
    if (!modsPageAvailable() || ModMenuScreen::isOpen()) return false;
    const std::string& docs = World::getWorld->fm->documents;
    ModMenu::Spec spec;
    spec.id = "mods";
    spec.title = "Mods";
    g_pageTabs.clear();
    for (const ContentPack::ModPack& q : ContentPack::modReport().packs) {
        if (q.state != ContentPack::PACK_LOADED || q.refused || spec.tabs.size() >= 8) continue;
        const bool menu = packHandlesMenu(q.id);
        if (!hasRealSettings(q) && !menu) continue;
        ModMenu::Tab t;
        t.id = q.id;
        t.label = q.name.empty() ? q.id : q.name;
        if (t.label.size() > 24) t.label.resize(24);
        if (menu) {
            ModMenu::Row r;
            r.type = ModMenu::R_BUTTON; r.id = "open_menu"; r.label = "Menu"; r.action = "Open";
            t.rows.push_back(r);
        }
        const std::vector<ContentPack::SettingValue> vals = ContentPack::settingValues(docs, q);
        for (size_t i = 0; i < q.settings.size(); ++i) {
            const ContentPack::ModSetting& st = q.settings[i];
            ModMenu::Row r;
            r.id = st.id; r.label = st.label; r.hint = st.hint;
            if (st.type == "heading") r.type = ModMenu::R_HEADING;
            else if (st.type == "toggle") { r.type = ModMenu::R_TOGGLE; r.on = vals[i].b; }
            else if (st.type == "slider") { r.type = ModMenu::R_SLIDER; r.min = st.min; r.max = st.max; r.step = st.step; r.value = vals[i].n; }
            else if (st.type == "choice") {
                r.type = ModMenu::R_CHOICE; r.options = st.options;
                for (size_t k = 0; k < st.options.size(); ++k) if (st.options[k] == vals[i].s) r.choice = (int)k;
            } else {
                r.type = ModMenu::R_BUTTON;
                r.action = vals[i].s.size() > 24 ? vals[i].s.substr(0, 22) + ".." : vals[i].s;
                if (r.action.empty()) r.action = "Edit";
            }
            t.rows.push_back(r);
        }
        spec.tabs.push_back(t);
        g_pageTabs.push_back(PageTab{q.id, menu});
    }
    if (spec.tabs.empty()) return false;
    ModMenuScreen::open(MODS_PAGE, spec, 0);
    return true;
}
void modsPageInput(int tab, int row, const ModMenu::Row& now) {
    if (tab < 0 || tab >= (int)g_pageTabs.size() || !World::getWorld || !World::getWorld->fm) return;
    const PageTab& pt = g_pageTabs[(size_t)tab];
    const ContentPack::ModPack* mp = loadedPack(pt.pack);
    if (!mp) return;
    if (pt.menu && row == 0) {   // "Open": the page gives way so the pack's eden.menu can open (its handler runs in step 2)
        ModMenuScreen::close();
        queueSettingEvent(pt.pack, EV_MENU, "", "", ContentPack::SettingValue(), ContentPack::SettingValue());
        return;
    }
    const int i = row - (pt.menu ? 1 : 0);
    if (i < 0 || i >= (int)mp->settings.size()) return;
    const ContentPack::ModSetting& st = mp->settings[(size_t)i];
    const std::string& docs = World::getWorld->fm->documents;
    if (st.type == "text") {
        if (!GLDialog::textEntryAvailable()) return;
        const std::vector<ContentPack::SettingValue> vals = ContentPack::settingValues(docs, *mp);
        g_textPack = pt.pack;
        g_textIdx = i;
        static const char* const kBtn[] = { "Save", "Cancel" };
        GLDialog::prompt(st.label.c_str(), st.hint.empty() ? "Type the new text." : st.hint.c_str(), vals[(size_t)i].s.c_str(), st.maxLen, kBtn, 2, pageTextCb);
        return;
    }
    std::vector<ContentPack::SettingValue> vals = ContentPack::settingValues(docs, *mp);
    const ContentPack::SettingValue old = vals[(size_t)i];
    ContentPack::SettingValue v = old;
    if (st.type == "toggle") v.b = now.on;
    else if (st.type == "slider") v.n = now.value;
    else if (st.type == "choice" && now.choice >= 0 && now.choice < (int)st.options.size()) v.s = st.options[(size_t)now.choice];
    else return;
    if (!ContentPack::saveSetting(docs, *mp, (size_t)i, v)) return;
    v = ContentPack::settingValues(docs, *mp)[(size_t)i];   // what the file holds (a slider snapped to its step)
    if (v.b == old.b && v.n == old.n && v.s == old.s) return;   // a drag inside one step
    if (Pack* lp = livePack(pt.pack)) if (lp->settingsRead && i < (int)lp->settingVals.size()) lp->settingVals[(size_t)i] = v;
    queueSettingEvent(pt.pack, EV_SETTING, st.id, st.type, v, old);
}
void menuClosed(int serial) {
    Pack* p;
    MenuRec* m;
    if (!menuFind(serial, &p, &m) || !m->open) return;
    menuClose(m);
}

}  // namespace ModScript
