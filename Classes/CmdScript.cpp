//
//  CmdScript.cpp
//  Eden — Stage D / D.4c. See CmdScript.h.
//
#include "CmdScript.h"
#include "Globals.h"
#include "World.h"
#include "Terrain.h"
#include "../Lighting.h"   // LM.1: light_refreshRadius
#include "TerrainGen2.h"
#include "FileManager.h"
#include "Hud.h"
#include "Util.h"
#include "Resources.h"
#include "GLDialog.h"
#include "Player.h"
#include "Liquids.h"
#include "Model.h"
#include "SignTool.h"
#include "WorldTrailer.h"
#include "SkyCycle.h"
#include "MpWorld.h"   // MP.3a: no scripts or world edits in a session
#include "BlockRegistry.h"   // K.1-3: block names, the world palette

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include "BlockTraits.h"   // K.2-2: trait_unbreakable

void addlight(int xx, int zz, int yy, float brightness, Vector color);
extern Vector colorTable[256];
extern int fwc_result;

bool CmdScript::trace = false;
bool CmdScript::testNoDepthCap = false;
bool CmdScript::testAnchorFeet = false;
bool CmdScript::testForceMp = false;
bool CmdScript::testFlagMutant = false;

// ---- parsing ----------------------------------------------------------------------------------

namespace {

std::string lower(const std::string& s) {
    std::string r(s);
    for (char& c : r) c = (char)std::tolower((unsigned char)c);
    return r;
}
void trimInPlace(std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    s = s.substr(a, b - a);
}
std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> w;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
        size_t j = i;
        while (j < s.size() && !std::isspace((unsigned char)s[j])) ++j;
        if (j > i) w.push_back(s.substr(i, j - i));
        i = j;
    }
    return w;
}
bool number(const std::string& t, double* out) {
    if (t.empty()) return false;
    char* end = NULL;
    const double v = std::strtod(t.c_str(), &end);
    if (!end || *end || !std::isfinite(v)) return false;
    *out = v;
    return true;
}
// A coordinate: a number, optionally after '~' ("~" alone is 0). Rounded to a cell. With `absOK`
// (the console), `=N` is the engine coordinate N and sets *isAbs; a block never gets here with it,
// so `=N` stays "Not a coordinate" there.
bool coord(const std::string& t, int* out, bool* isAbs, bool absOK) {
    std::string s = t;
    *isAbs = false;
    if (absOK && !s.empty() && s[0] == '=') {
        double v;
        if (!number(s.substr(1), &v) || std::fabs(v) > 10000000) return false;
        *out = (int)std::lround(v);
        *isAbs = true;
        return true;
    }
    if (!s.empty() && s[0] == '~') {
        s = s.substr(1);
        if (s.empty()) { *out = 0; return true; }
    }
    double v;
    if (!number(s, &v) || std::fabs(v) > 100000) return false;
    *out = (int)std::lround(v);
    return true;
}

// The block names (stock canonical `eden:*`, the console aliases, mod `ns:path`) live in BlockRegistry
// since K.1-3; CmdScript::blockByName reads them.

// The built-in verbs (CmdScript::verbs). The wording of every "X needs ..." error comes from here; so do the
// eden.* wrappers of the rows with luaArgs (ModScript.cpp builds a line from the Lua arguments by kinds[]).
#define C_ CmdScript::ARG_COORD
#define CS_ CmdScript
const CmdScript::Verb kVerbs[] = {
    {"say", "TEXT", NULL, "Shows TEXT on screen as a status message.", {CS_::ARG_TEXT}, CS_::OP_SAY, CS_::V_SAFE,
     "text", "Shows a chat line."},
    {"tp", "X Y Z", NULL, "Teleports the player, feet landing at that cell.", {C_, C_, C_}, CS_::OP_TP, CS_::V_EDITS_WORLD,
     "x, y, z", "Teleports the player."},
    {"set", "X Y Z TYPE [COLOR]", NULL, "Places or replaces one block; air removes it. Optional paint colour.",
     {C_, C_, C_, CS_::ARG_BLOCK, CS_::ARG_COLOR}, CS_::OP_SET, CS_::V_EDITS_WORLD,
     "x, y, z, block, colour?", "Sets one cell; returns ok, why (false when refused)."},
    {"fill", "X Y Z X2 Y2 Z2 TYPE [COLOR]", NULL, "Fills the box between the two corners, up to 4096 blocks.",
     {C_, C_, C_, C_, C_, C_, CS_::ARG_BLOCK, CS_::ARG_COLOR}, CS_::OP_FILL, CS_::V_EDITS_WORLD,
     "x1, y1, z1, x2, y2, z2, block, colour?", "Fills a box (at most 4096 cells); returns cells, refused, why."},
    {"paint", "X Y Z COLOR", NULL, "Repaints an existing block (colour 0-54).", {C_, C_, C_, CS_::ARG_COLOR}, CS_::OP_PAINT,
     CS_::V_EDITS_WORLD, "x, y, z, colour", "Paints one cell."},
    {"explode", "X Y Z", NULL, "Drops a lit TNT block there: real fuse, real blast.", {C_, C_, C_}, CS_::OP_EXPLODE,
     CS_::V_EDITS_WORLD, "x, y, z", "Explodes at a cell."},
    {"fire", "X Y Z", NULL, "Ignites the block there, if it burns.", {C_, C_, C_}, CS_::OP_FIRE, CS_::V_EDITS_WORLD,
     "x, y, z", "Sets a cell on fire."},
    {"spawn", "CREATURE [X Y Z]", "a creature", "Spawns a creature, on the anchor unless you give a spot.",
     {CS_::ARG_CREATURE, C_, C_, C_}, CS_::OP_SPAWN, CS_::V_EDITS_WORLD,
     "creature, x?, y?, z?", "Spawns a creature; returns a handle, or false, why."},
    {"day", "", NULL, "Gives the region its day sky back (time 0.25).", {0}, CS_::OP_TIME, CS_::V_TIME},
    {"noon", "", NULL, "The day sky (time 0.5).", {0}, CS_::OP_TIME, CS_::V_TIME},
    {"night", "", NULL, "Paints the region's sky night (time 0.75).", {0}, CS_::OP_TIME, CS_::V_TIME},
    {"midnight", "", NULL, "The night sky (time 0).", {0}, CS_::OP_TIME, CS_::V_TIME},
    {"time", "T", "T from 0 to 1", "Sets the time, T from 0 to 1: 0.25..0.75 is day, the rest night.",
     {CS_::ARG_NUMBER}, CS_::OP_TIME, CS_::V_TIME, "t", "Sets the world time."},
    {"timefreeze", "on|off", "on or off", "Stops or restarts the day/night clock; saved with the world. time T still sets it.",
     {CS_::ARG_ONOFF}, CS_::OP_TIMEFREEZE, CS_::V_TIME, "on", "Freezes or releases the world time."},
    {"heal", "", NULL, "Full health.", {0}, CS_::OP_HEAL, CS_::V_SAFE, "", "Heals the player fully."},
    {"hurt", "N", "a number", "Deals N% damage. Only bites with Health on.", {CS_::ARG_NUMBER}, CS_::OP_HURT, CS_::V_SAFE,
     "n", "Hurts the player."},
    {"gold", "N", "a number", "Grants N golden cubes (the purse holds 999).", {CS_::ARG_NUMBER}, CS_::OP_GOLD,
     CS_::V_EDITS_WORLD, "n", "Gives or takes golden cubes."},
    {"sound", "N", "a number", "Plays sound effect number N.", {CS_::ARG_NUMBER}, CS_::OP_SOUND, CS_::V_SAFE,
     "n", "Plays a sound by number."},
    {"flash", "", NULL, "White screen flash.", {0}, CS_::OP_FLASH, CS_::V_SAFE, "", "Flashes the screen."},
    {"wait", "S", "a number", "Pauses this script S seconds (up to 600). Everything else keeps running.",
     {CS_::ARG_NUMBER}, CS_::OP_WAIT, CS_::V_SAFE},
    {"run", "X Y Z", NULL, "Pushes the command block at that spot. Chains up to 8 deep.", {C_, C_, C_}, CS_::OP_RUN,
     CS_::V_EDITS_WORLD, "x, y, z", "Runs the command block at a cell."},
    {"if", "X Y Z TYPE", NULL, "The next statement runs only if that cell holds that block.",
     {C_, C_, C_, CS_::ARG_BLOCK}, CS_::OP_IF, CS_::V_EDITS_WORLD},
    {"unless", "X Y Z TYPE", NULL, "The next statement runs only if it doesn't.", {C_, C_, C_, CS_::ARG_BLOCK}, CS_::OP_UNLESS,
     CS_::V_EDITS_WORLD},
};
#undef CS_
#undef C_

// "fill needs X Y Z X2 Y2 Z2 TYPE [COLOR]": the row's usage, or its `needs` wording when `own`.
std::string needs(const CmdScript::Verb& v, bool own) {
    return std::string(v.name) + " needs " + (own && v.needs ? v.needs : v.usage);
}

bool bad(CmdScript::Stmt* s, const std::string& msg) {
    s->op = CmdScript::OP_BAD;
    s->text = msg;
    return false;
}
bool block(const std::string& t, CmdScript::Stmt* s) {
    s->type = CmdScript::blockByName(t.c_str());
    if (s->type >= 0) return true;
    // K.1-3: a mod block whose definition is loaded but has no id in this world yet. It gets one when the
    // statement first places it (BlockRegistry::acquire), not here: parsing a script must never use up a
    // palette slot (D8: slots are never freed).
    const std::string n = lower(t);
    if (n.find(':') != std::string::npos && BlockRegistry::findDef(n)) {
        if (MpWorld::active()) return bad(s, "Mod blocks are not available in a multiplayer world: " + t);   // D7
        s->type = CmdScript::TYPE_BY_NAME;
        s->text = n;
        return true;
    }
    return bad(s, "Unknown block: " + t);
}
bool colour(const std::string& t, CmdScript::Stmt* s) {
    double v;
    if (!number(t, &v) || v != std::floor(v) || v < 0 || v > 54) return bad(s, "Colour must be 0-54: " + t);
    s->color = (int)v;
    return true;
}

// A built-in verb's arguments, by its row's kinds[], left to right: the first bad one is the error. Words past
// the last argument are ignored (on|off excepted). *num is an ARG_NUMBER's value, for the verb's own checks.
bool parseArgs(const CmdScript::Verb& v, const std::string& src, const std::vector<std::string>& w, CmdScript::Stmt* s,
               bool absOK, double* num) {
    using CS = CmdScript;
    if (v.kinds[0] == CS::ARG_TEXT) {   // the rest of the line, as written
        const size_t sp = src.find_first_of(" \t");
        s->text = src.substr(sp == std::string::npos ? src.size() : sp);
        trimInPlace(s->text);
        return true;
    }
    const size_t n = w.size() - 1, req = CS::requiredArgs(v), total = CS::argCount(v);
    if (n < req) return bad(s, needs(v, true));
    int nc = 0;
    for (size_t k = 0; k < total; ++k) {
        if (k == req) {   // the optional group: all of it or none
            if (n == req) break;
            if (n < total) return bad(s, needs(v, false));
        }
        const std::string& t = w[k + 1];
        switch (v.kinds[k]) {
        case CS::ARG_COORD:
            if (!coord(t, &s->v[nc], &s->abs[nc], absOK)) return bad(s, "Not a coordinate: " + t);
            ++nc;
            break;
        case CS::ARG_BLOCK:
            if (!block(t, s)) return false;
            break;
        case CS::ARG_COLOR:
            if (!colour(t, s)) return false;
            break;
        case CS::ARG_CREATURE:
            s->type = CS::creatureByName(t.c_str());
            if (s->type < 0) return bad(s, "Unknown creature: " + t);
            break;
        case CS::ARG_NUMBER:
            if (!number(t, num) || *num < 0) return bad(s, needs(v, true));
            break;
        case CS::ARG_ONOFF: {
            const std::string a = lower(t);
            if (n != k + 1 || (a != "on" && a != "off")) return bad(s, needs(v, true));
            s->f = a == "on" ? 1.0f : 0.0f;
            break;
        }
        }
    }
    s->hasPos = n > req;   // spawn: a spot was given
    return true;
}

// Words a newer Eden's script language added (blocks, variables, more verbs). A script that uses one
// degrades like any unknown statement (a no-op with a message, the rest runs), but the message says why.
bool newerEdenVerb(const std::string& c) {
    static const char* const kNewer[] = {"repeat", "while", "else", "end", "let", "clone", "title",
                                         "msg", "weather", "lightning", "press", "stop"};
    for (const char* n : kNewer) if (c == n) return true;
    return false;
}
std::string newerEden(const std::string& what) { return "Needs a newer Eden script feature: " + what; }

// One statement (not a header). Returns false when it is OP_BAD.
bool parseStmt(const std::string& src, CmdScript::Stmt* s, const CmdScript::ParseOptions& opts) {
    using CS = CmdScript;
    *s = CS::Stmt();
    const std::vector<std::string> w = words(src);
    const std::string c = lower(w[0]);
    if (const CS::Verb* v = CS::findVerb(c.c_str())) {
        // A `$` argument is a newer Eden's variable or expression (say's text is taken as written).
        if (v->kinds[0] != CS::ARG_TEXT)
            for (size_t k = 1; k < w.size(); ++k)
                if (w[k].find('$') != std::string::npos) return bad(s, newerEden(w[k]));
        double num = 0;
        if (!parseArgs(*v, src, w, s, opts.absolute, &num)) return false;
        // What a row can't say: the verbs' own ranges and clamps.
        switch (v->op) {
        case CS::OP_FILL: {
            const long cells = (long)(std::abs(s->v[3] - s->v[0]) + 1) * (std::abs(s->v[4] - s->v[1]) + 1) *
                               (std::abs(s->v[5] - s->v[2]) + 1);
            if (cells > CS::MAX_FILL) return bad(s, "fill is over 4096 blocks");
            break;
        }
        case CS::OP_TIME:
            if (!v->kinds[0]) s->f = c == "day" ? 0.25f : c == "noon" ? 0.5f : c == "night" ? 0.75f : 0.0f;
            else if (num > 1) return bad(s, needs(*v, true));
            else s->f = (float)num;
            break;
        case CS::OP_HURT: s->f = (float)std::min(num, 100.0); break;
        case CS::OP_GOLD: s->f = (float)std::min(std::floor(num), (double)CS::MAX_GOLD); break;
        case CS::OP_WAIT: s->f = (float)std::min(num, (double)CS::MAX_WAIT); break;
        case CS::OP_SOUND:
            if (num != std::floor(num) || num >= NUM_SOUNDS) return bad(s, "No such sound: " + w[1]);
            s->f = (float)num;
            break;
        }
        s->op = v->op;
        return true;
    }
    // The console's own verbs come after every built-in one, so they can never change a block's meaning.
    if (opts.ext && opts.ext->find) {
        const int i = opts.ext->find(c.c_str());
        if (i >= 0) {
            s->op = CS::OP_EXT;
            s->ext = i;
            s->args.assign(w.begin() + 1, w.end());
            return true;
        }
    }
    if (newerEdenVerb(c)) return bad(s, newerEden(w[0]));
    if (c[0] == '@')
        return bad(s, opts.triggers ? "A trigger must be the first statement: " + w[0]
                                    : std::string("Triggers only work in a command block"));
    return bad(s, "Unknown command: " + w[0]);
}

}  // namespace

int CmdScript::blockByName(const char* name) {
    const std::string t = lower(name ? name : "");
    if (t.empty()) return -1;
    double v;
    // K.1-3: 0..127 are the stock ids; 128..255 are world-local, so a number names one only when this
    // world's palette assigns it (names are portable, numbers are not).
    if (number(t, &v)) {
        if (v != std::floor(v) || v < 0 || v > 255) return -1;
        return (v <= STOCK_BLOCK_MAX || BlockRegistry::assigned((int)v)) ? (int)v : -1;
    }
    const int stock = BlockRegistry::stockByName(t);   // `eden:stone_ramp1` or an alias (`stone`)
    if (stock >= 0) return stock;
    // A mod name (D15: always written in full) with an id in this world. In a session the palette is empty.
    if (t.find(':') != std::string::npos) return BlockRegistry::idOf(t);
    return -1;
}

int CmdScript::creatureByName(const char* name) {
    const std::string t = lower(name ? name : "");
    double v;
    if (number(t, &v)) return (v == std::floor(v) && v >= 0 && v < NUM_CREATURES) ? (int)v : -1;
    for (int i = 0; i < NUM_CREATURES; ++i) if (t == kCreatureDefs[i].name) return i;
    return -1;
}

std::vector<std::string> CmdScript::blockNames() {
    return BlockRegistry::aliasNames();
}

std::vector<std::string> CmdScript::creatureNames() {
    std::vector<std::string> names;
    for (const CreatureDef& d : kCreatureDefs) names.push_back(d.name);
    return names;
}

CmdScript::ParseOptions CmdScript::consoleOptions(const Ext* ext) {
    ParseOptions o;
    o.triggers = false;
    o.absolute = true;
    o.ext = ext;
    return o;
}

const CmdScript::Verb* CmdScript::verbs(size_t* count) {
    if (count) *count = sizeof(kVerbs) / sizeof(kVerbs[0]);
    return kVerbs;
}

// QA.20: the MP-safety flags of a statement. Built-in verbs come from their kVerbs row; OP_EXT (console
// verbs) were always allowed here (they police themselves), so they stay V_SAFE.
unsigned CmdScript::stmtFlags(const Stmt& s) {
    if (s.op == OP_EXT) return V_SAFE;
    if (testFlagMutant && s.op == OP_FILL) return V_SAFE;   // the mutation leg: one edit verb mislabelled
    for (const Verb& v : kVerbs) if (v.op == s.op) return v.flags;
    return 0;   // an op with no row: default deny
}

size_t CmdScript::requiredArgs(const Verb& v) {
    const std::string u(v.usage, std::strcspn(v.usage, "["));
    return words(u).size();
}

size_t CmdScript::argCount(const Verb& v) {
    size_t n = 0;
    while (n < sizeof(v.kinds) && v.kinds[n]) ++n;
    return n;
}

const CmdScript::Verb* CmdScript::findVerb(const char* name) {
    const std::string t = lower(name ? name : "");
    for (const Verb& v : kVerbs) if (t == v.name) return &v;
    return NULL;
}

void CmdScript::parse(const char* src, Program* out) { parseLine(src, out, blockOptions()); }

void CmdScript::parseLine(const char* src, Program* out, const ParseOptions& opts) {
    *out = Program();
    out->ext = opts.ext;
    std::string all(src ? src : "");
    size_t at = 0;
    bool first = true;
    while (at <= all.size()) {
        size_t semi = all.find(';', at);
        if (semi == std::string::npos) semi = all.size();
        std::string piece = all.substr(at, semi - at);
        at = semi + 1;
        trimInPlace(piece);
        if (piece.empty()) continue;
        const std::vector<std::string> w = words(piece);
        const std::string c = lower(w[0]);
        if (first && c[0] == '@' && opts.triggers) {
            first = false;
            double v = 0;
            Stmt s;
            if (c == "@touch") { out->trigger = TRIG_TOUCH; continue; }
            if (c == "@step") { out->trigger = TRIG_STEP; continue; }
            if ((c == "@near" || c == "@timer") && w.size() >= 2 && number(w[1], &v) && v > 0) {
                out->trigger = c == "@near" ? TRIG_NEAR : TRIG_TIMER;
                // A timer faster than 20 Hz is a timer at 20 Hz (the engine's longest frame).
                out->triggerArg = c == "@near" ? (float)std::min(v, (double)TIMER_RANGE) : (float)std::max(v, 0.05);
                continue;
            }
            bad(&s, (c == "@near" || c == "@timer") ? c + " needs a number above 0" : "Unknown trigger: " + w[0]);
            out->stmts.push_back(s);
            out->errors++;
            if (out->firstError.empty()) out->firstError = s.text;
            continue;
        }
        first = false;
        Stmt s;
        if (!parseStmt(piece, &s, opts)) {
            out->errors++;
            if (out->firstError.empty()) out->firstError = s.text;
        }
        out->stmts.push_back(s);
    }
}

// ---- runtime ----------------------------------------------------------------------------------

namespace {

uint64_t key(const TrailerPos& p) {
    return ((uint64_t)(uint32_t)p.x << 40) ^ ((uint64_t)(uint32_t)p.y << 16) ^ (uint64_t)(uint32_t)p.z;
}

struct Cached { std::string src; std::shared_ptr<const CmdScript::Program> prog; };
struct Inst {
    TrailerPos block;     // SRC_BLOCK: the owner (the console's jobs have none)
    std::shared_ptr<const CmdScript::Program> prog;
    size_t pc;
    float wait;
    int depth;
    bool live;
    int source = CmdScript::SRC_BLOCK;
    int ax = 0, ay = 0, az = 0;           // the anchor, engine order (a block's own cell)
    CmdScript::Sink* sink = NULL;         // console/harness output; NULL = toasts (a block)
    int job = 0;                          // console job id, 0 for a block
    bool announced = false;               // the console was told "[job N] waiting"
    int cells = 0, refused = 0;           // console: cells set/refused since the last report
    std::string src;                      // console: the line, for jobs()
};
struct TrigState { bool armed; float acc; };

std::unordered_map<uint64_t, Cached> g_cache;
std::unordered_map<uint64_t, TrigState> g_trig;
struct Green { TrailerPos pos; double until; };
std::unordered_map<uint64_t, Green> g_greenUntil;     // the button stays green at least this long
std::unordered_map<uint64_t, TrailerPos> g_green;      // what CmdTool::setRunning was last told
std::unordered_map<uint64_t, int> g_liveOn;            // live instances per block
std::vector<Inst*> g_insts;
CmdScript::Stats g_stats;
double g_now = 0;
int g_work = 0;
int g_nextJob = 1;        // console job ids, reset with the world
float g_toastQuiet = 0;   // refusal toasts at most once a second
float g_daySky = -1;      // the region's sky before a script made it night

const float kGreenMin = 0.25f;

void toast(const std::string& msg, bool rateLimited) {
    if (rateLimited) {
        if (g_toastQuiet > 0) return;
        g_toastQuiet = 1.0f;
    }
    World::getWorld->hud->sb->setStatus(msg, 3);
}

// A refusal: a block toasts it (rate-limited), a console job prints it.
void refuse(CmdScript::Sink* sink, const std::string& msg) {
    if (sink) sink->line(CmdScript::Sink::ERR, msg);
    else toast(msg, true);
}

// A console job's "N cells set, M refused" since its last report.
void reportCells(Inst* in) {
    if (!in->sink || (!in->cells && !in->refused) || in->source == CmdScript::SRC_LUA) return;   // K.4: runNow returns them
    char b[96];
    std::snprintf(b, sizeof(b), "%d cell%s set, %d refused", in->cells, in->cells == 1 ? "" : "s", in->refused);
    in->sink->line(CmdScript::Sink::OUT, b);
    in->cells = in->refused = 0;
}

std::shared_ptr<const CmdScript::Program> programFor(const TrailerPos& p, int* index) {
    WorldTrailer* t = World::getWorld->fm->trailer();
    const int i = t->findCmd(p);
    if (index) *index = i;
    if (i < 0) return std::shared_ptr<const CmdScript::Program>();
    const TrailerCmd& rec = t->cmd((size_t)i);
    const size_t len = strnlen(rec.script, sizeof(rec.script));
    Cached& c = g_cache[key(p)];
    if (!c.prog || c.src.size() != len || std::memcmp(c.src.data(), rec.script, len) != 0) {
        c.src.assign(rec.script, len);
        std::shared_ptr<CmdScript::Program> pr = std::make_shared<CmdScript::Program>();
        CmdScript::parse(c.src.c_str(), pr.get());
        c.prog = pr;
    }
    return c.prog;
}

// The cell is in the resident window (its chunk's bounds say this very spot).
bool resident(int ex, int ey, int ez) {
    if (ey < 0 || ey >= T_HEIGHT) return false;
    Terrain* t = World::getWorld->terrain;
    const int cx = (int)std::floor((double)ex / CHUNK_SIZE), cy = ey / CHUNK_SIZE,
              cz = (int)std::floor((double)ez / CHUNK_SIZE);
    TerrainChunk* c = t->chunkTable[threeToOne(cx, cy, cz)];
    return c && c->pbounds[0] == cx * CHUNK_SIZE && c->pbounds[1] == cy * CHUNK_SIZE &&
           c->pbounds[2] == cz * CHUNK_SIZE;
}

bool inPlayer(int ex, int ey, int ez) {
    Player* p = World::getWorld->player;
    const float e = 0.01f;
    return p->pos.x + p->boxbase / 2 > ex + e && p->pos.x - p->boxbase / 2 < ex + 1 - e &&
           p->pos.z + p->boxbase / 2 > ez + e && p->pos.z - p->boxbase / 2 < ez + 1 - e &&
           p->pos.y + p->boxheight / 2 > ey + e && p->pos.y - p->boxheight / 2 < ey + 1 - e;
}

bool cmdAt(int ex, int ey, int ez) {
    WorldTrailer* t = World::getWorld->fm->trailer();
    return t->cmdCount() && t->findCmd(TrailerPos::fromEngine(ex, ey, ez)) >= 0;
}

// One cell of a set/fill: engine order (x, y_up, z). Returns whether it was written.
bool setCell(int ex, int ey, int ez, int type, int color) {
    Terrain* t = World::getWorld->terrain;
    g_work++;
    if (!resident(ex, ey, ez)) { g_stats.refusedCells++; return false; }
    const int cur = t->getLand(ex, ez, ey);
    if (cur < 0) { g_stats.refusedCells++; return false; }
    const int paint = color < 0 ? 0 : color;
    if (cur == type && (type == TYPE_NONE || t->getColor(ex, ez, ey) == paint)) return true;   // already so
    if (cur == TYPE_BEDROCK || (blockinfo[cur] & (IS_DOOR | IS_PORTAL))) { g_stats.refusedCells++; return false; }
    if (type != TYPE_NONE && (inPlayer(ex, ey, ez) || cmdAt(ex, ey, ez))) { g_stats.refusedCells++; return false; }
    t->setCellState(ex, ez, ey, type, type == TYPE_NONE ? -1 : paint);   // MP.3b: the shared write sequence
    g_stats.cells++;
    return true;
}

// Stock: below 127 (TYPE_ALGAE stays non-placeable), no door/portal half, not the custom block. K.1-3: a
// palette id this world assigns (a missing definition included: the byte keeps its meaning).
bool placeable(int type) {
    if (type < 0 || type >= BLOCK_IDS || (blockinfo[type] & (IS_DOOR | IS_PORTAL))) return false;
    if (type > STOCK_BLOCK_MAX) return BlockRegistry::assigned(type);
    return type < STOCK_BLOCK_MAX && type != TYPE_CUSTOM;
}

// K.1-3: the statement's block id; a mod name not yet in the palette gets its id now (the flag
// compaction first, on an unflagged world: BlockRegistry::acquire). -1 = refused (told to the sink).
int stmtType(const CmdScript::Stmt& s, Inst* in) {
    if (s.type != CmdScript::TYPE_BY_NAME) return s.type;
    std::string why;
    const int t = BlockRegistry::acquire(s.text, &why);
    if (t < 0) refuse(in->sink, why);
    return t;
}

void setSky(float t) {
    Terrain* ter = World::getWorld->terrain;
    const bool night = t < 0.25f || t >= 0.75f;
    const bool isNight = sky_paintedNight();   // setSky repaints: the painted bit (DN.5)
    if (night == isNight) return;
    if (night) {
        // Remember the day sky this region had, to give it back on `day`.
        for (int c = 0; c < 256; ++c)
            if (v_equals(ter->final_skycolor, colorTable[c])) { g_daySky = (float)c; break; }
        paintSky(54);
    } else {
        paintSky(g_daySky >= 0 && (int)g_daySky != 54 ? (int)g_daySky : COLOR_NORMAL_BLUE);
    }
}

void execute(Inst* in);

// Start the block's script at `depth`: run it to its first wait. Returns PRESS_*. `from` is the
// console job's sink when a job's `run` started it (refusals print there).
int start(const TrailerPos& block, int depth, CmdScript::Sink* from = NULL) {
    if (CmdScript::liveCount() >= CmdScript::MAX_RUNNING) {
        g_stats.refusedFull++;
        refuse(from, "Too many command blocks running (32)");
        return CmdScript::PRESS_REFUSED;
    }
    std::shared_ptr<const CmdScript::Program> prog = programFor(block, NULL);
    if (!prog) return CmdScript::PRESS_NONE;
    Inst* in = new Inst();
    in->block = block;
    in->prog = prog;
    in->pc = 0;
    in->wait = 0;
    in->depth = depth;
    in->live = true;
    block.toEngine(&in->ax, &in->ay, &in->az);
    g_insts.push_back(in);
    g_liveOn[key(block)]++;
    g_greenUntil[key(block)] = Green{block, g_now + kGreenMin};
    g_stats.started++;
    if (depth > g_stats.maxDepth) g_stats.maxDepth = depth;
    execute(in);
    return CmdScript::PRESS_STARTED;
}

void finish(Inst* in) {
    in->live = false;
    if (in->source == CmdScript::SRC_LUA) return;   // K.4: runNow's own instance, never a job or a block
    g_stats.finished++;
    if (in->source != CmdScript::SRC_BLOCK) {
        reportCells(in);
        if (in->announced && in->sink) in->sink->line(CmdScript::Sink::JOB, "[job " + std::to_string(in->job) + "] done");
        return;
    }
    auto it = g_liveOn.find(key(in->block));
    if (it != g_liveOn.end() && --it->second <= 0) g_liveOn.erase(it);
}

// The index after statement i, a gated statement included: skipping an `if` skips what it gates.
size_t skipFrom(const std::vector<CmdScript::Stmt>& s, size_t i) {
    while (i < s.size() && (s[i].op == CmdScript::OP_IF || s[i].op == CmdScript::OP_UNLESS)) ++i;
    return i < s.size() ? i + 1 : i;
}

void execute(Inst* in) {
    using CS = CmdScript;
    World* w = World::getWorld;
    Terrain* ter = w->terrain;
    Player* pl = w->player;
    const std::vector<CS::Stmt>& st = in->prog->stmts;
    const int bx = in->ax, by = in->ay, bz = in->az;   // the anchor (a block: its own cell), engine order
    while (in->live && in->pc < st.size()) {
        if (g_work >= CS::WORK_PER_FRAME) { in->wait = 0; g_stats.suspended++; reportCells(in); return; }
        const CS::Stmt& s = st[in->pc];
        g_work++;
        g_stats.statements++;
        // A console `=N` coordinate is absolute; everything else counts from the anchor.
        const int x = s.abs[0] ? s.v[0] : bx + s.v[0], y = s.abs[1] ? s.v[1] : by + s.v[1],
                  z = s.abs[2] ? s.v[2] : bz + s.v[2];
        const int cells0 = g_stats.cells, refused0 = g_stats.refusedCells;
        if (CS::trace) {
            if (in->source == CS::SRC_BLOCK)
                std::printf("[cmd] %d,%d,%d d%d #%zu op%d %d %d %d t%d c%d %s\n", in->block.x, in->block.y, in->block.z,
                            in->depth, in->pc, s.op, s.v[0], s.v[1], s.v[2], s.type, s.color, s.text.c_str());
            else
                std::printf("[cmd] job%d @%d,%d,%d #%zu op%d %d %d %d t%d c%d %s\n", in->job, bx, by, bz, in->pc, s.op,
                            x, y, z, s.type, s.color, s.text.c_str());
        }
        switch (s.op) {
        case CS::OP_IF:
        case CS::OP_UNLESS: {
            // K.1-3: a mod name with no id in this world matches no cell (and is not given one).
            const int want = s.type == CS::TYPE_BY_NAME ? BlockRegistry::idOf(s.text) : s.type;
            const bool holds = want >= 0 && resident(x, y, z) && ter->getLand(x, z, y) == want;
            in->pc = (holds == (s.op == CS::OP_IF)) ? in->pc + 1 : skipFrom(st, in->pc + 1);
            continue;
        }
        case CS::OP_WAIT:
            in->pc++;
            in->wait = s.f;
            reportCells(in);
            return;   // always yields, at least to the next frame
        case CS::OP_RUN:
            in->pc++;
            if (in->depth + 1 > CS::MAX_DEPTH && !CS::testNoDepthCap) {
                g_stats.refusedDepth++;
                refuse(in->sink, "Command blocks can chain 8 deep");
            } else if (start(TrailerPos::fromEngine(x, y, z), in->depth + 1, in->sink) == CS::PRESS_NONE && in->sink) {
                in->sink->line(CS::Sink::ERR, "No command block at " + std::to_string(x) + " " + std::to_string(y) + " " +
                                                  std::to_string(z));
            }
            continue;
        case CS::OP_BAD:
            g_stats.unknown++;
            if (in->sink) in->sink->line(CS::Sink::ERR, s.text);
            else toast(s.text, false);
            break;
        case CS::OP_SAY:
            w->hud->sb->setStatus(s.text, 3);
            if (in->sink) in->sink->line(CS::Sink::OUT, s.text);
            break;
        case CS::OP_TP:
            if (y >= 0 && y < T_HEIGHT + 32) {
                pl->pos = MakeVector(x + 0.5f, y + pl->boxheight / 2 + 0.001f, z + 0.5f);
                pl->vel = MakeVector(0, 0, 0);
            }
            break;
        case CS::OP_SET: {
            const int t = stmtType(s, in);
            if (placeable(t)) setCell(x, y, z, t, s.color);
            else g_stats.refusedCells++;
            break;
        }
        case CS::OP_FILL: {
            const int t = stmtType(s, in);
            if (!placeable(t)) { g_stats.refusedCells++; break; }
            const int x2 = s.abs[3] ? s.v[3] : bx + s.v[3], y2 = s.abs[4] ? s.v[4] : by + s.v[4],
                      z2 = s.abs[5] ? s.v[5] : bz + s.v[5];
            for (int a = std::min(x, x2); a <= std::max(x, x2); ++a)
                for (int b = std::min(y, y2); b <= std::max(y, y2); ++b)
                    for (int c = std::min(z, z2); c <= std::max(z, z2); ++c)
                        setCell(a, b, c, t, s.color);
            break;
        }
        case CS::OP_PAINT:
            if (resident(x, y, z) && ter->getLand(x, z, y) > 0) ter->paintBlock(x, z, y, s.color);
            break;
        case CS::OP_EXPLODE:
            if (resident(x, y, z)) {
                const int cur = ter->getLand(x, z, y);
                if (cur >= 0 && !trait_unbreakable(cur) && !(blockinfo[cur] & (IS_DOOR | IS_PORTAL))) {   // K.2-2
                    if (cur != TYPE_TNT) {
                        if (blockinfo[cur] & IS_LIQUID) ter->liquids->removeSource(x, z, y, cur);
                        if (cur == TYPE_LIGHTBOX) {
                            addlight(x, z, y, -1.0f, colorTable[ter->getColor(x, z, y) & 255]);
                            ter->refreshChunksInRadius(x, z, y, light_refreshRadius());
                        }
                        ter->updateChunks(x, z, y, TYPE_TNT);   // a command block keeps its record until the blast
                        ter->setColor(x, z, y, 0);
                    }
                    ter->burnBlock(x, z, y, false);            // lit: TNT's own 4 s fuse
                }
            }
            break;
        case CS::OP_FIRE:
            if (resident(x, y, z)) ter->burnBlock(x, z, y, false);   // only if it burns
            break;
        case CS::OP_SPAWN: {
            const int sx = s.hasPos ? x : bx, sy = s.hasPos ? y : by + 1, sz = s.hasPos ? z : bz;
            if (CREATURES_ON && resident(sx, std::max(0, std::min(sy, T_HEIGHT - 1)), sz))
                SpawnCreatureAt(s.type, MakeVector(sx + 0.5f, sy + 0.5f, sz + 0.5f));
            break;
        }
        case CS::OP_TIME:
            CS::timeHook(s.f);
            break;
        case CS::OP_TIMEFREEZE:
            SkyCycle::setLocked(s.f != 0);   // DN.2 (plan D7): the same flag as SKY_CLOCK's bit 0
            break;
        case CS::OP_HEAL:
            pl->life = 1;
            break;
        case CS::OP_HURT:
            if (pl->health_option && !pl->dead && s.f > 0) pl->takeDamage(s.f / 100.0f);
            break;
        case CS::OP_GOLD:
            w->hud->goldencubes = std::min((int)CS::MAX_GOLD, w->hud->goldencubes + (int)s.f);
            if (s.f > 0) Resources::getResources->playSound(S_TREASURE_PICKUP);
            break;
        case CS::OP_SOUND:
            Resources::getResources->playSound((int)s.f);
            break;
        case CS::OP_FLASH:
            w->hud->flash = 1.0f;
            w->hud->flashcolor = MakeVector(1.0f, 1.0f, 1.0f);
            break;
        case CS::OP_EXT:
            if (in->prog->ext && in->prog->ext->run) {
                const CS::ExtCall call{bx, by, bz, s.args, in->sink, in->source, in->job};
                in->prog->ext->run(s.ext, call);
            }
            break;
        }
        in->cells += g_stats.cells - cells0;
        in->refused += g_stats.refusedCells - refused0;
        in->pc++;
    }
    if (in->live && in->pc >= st.size()) finish(in);
}

void syncGreen() {
    WorldTrailer* t = World::getWorld->fm->trailer();
    std::unordered_map<uint64_t, TrailerPos> want;
    for (const Inst* in : g_insts)
        if (in->live && in->source == CmdScript::SRC_BLOCK) want[key(in->block)] = in->block;
    // A block still inside its minimum green time stays green with no live instance.
    for (auto it = g_greenUntil.begin(); it != g_greenUntil.end();) {
        if (it->second.until <= g_now) { it = g_greenUntil.erase(it); continue; }
        want[it->first] = it->second.pos;
        ++it;
    }
    for (const auto& kv : g_green)
        if (!want.count(kv.first)) CmdTool::setRunning(kv.second, false);
    for (const auto& kv : want)
        if (t->findCmd(kv.second) >= 0) CmdTool::setRunning(kv.second, true);
    g_green.swap(want);
}

// DN.2 (plan D8): the default time hook for blocks and the console. It decides on every call, so
// the Experiments toggle takes effect at once.
void skyTime(float t) {
    if (SkyCycle::enabled()) SkyCycle::setTime(t);
    else setSky(t);
}

}  // namespace

int CmdScript::liveCount() {
    int n = 0;
    for (const Inst* in : g_insts) if (in->live && in->source == SRC_BLOCK) ++n;
    return n;
}

void (*CmdScript::timeHook)(float t) = skyTime;

void CmdScript::playerAnchor(int* x, int* y, int* z) {
    const Player* p = World::getWorld->player;
    const float feet = p->pos.y - p->boxheight / 2;
    *x = (int)std::floor(p->pos.x);
    *y = (int)std::floor(feet + (testAnchorFeet ? 0.01f : -0.01f));
    *z = (int)std::floor(p->pos.z);
}

int CmdScript::runLine(const char* src, int ax, int ay, int az, int source, Sink* sink, const Ext* ext) {
    World* w = World::getWorld;
    const size_t len = src ? std::strlen(src) : 0;
    if (len > MAX_LINE) {
        if (sink) sink->line(Sink::ERR, "A line holds up to 511 characters (this one has " + std::to_string(len) + ")");
        return RUN_LONG;
    }
    std::shared_ptr<Program> prog = std::make_shared<Program>();
    parseLine(src, prog.get(), consoleOptions(ext));
    if (prog->stmts.empty()) return RUN_EMPTY;
    if (prog->errors) {
        // Typed input is all or nothing: a half-run line can't be undone (dev-console-plan.md §2.4).
        for (size_t i = 0; sink && i < prog->stmts.size(); ++i)
            if (prog->stmts[i].op == OP_BAD) sink->line(Sink::ERR, std::to_string(i + 1) + ": " + prog->stmts[i].text);
        if (sink) sink->line(Sink::ERR, "line not run");
        return RUN_BAD;
    }
    if (!w || !w->terrain || !w->terrain->loaded || !w->fm) {
        if (sink) sink->line(Sink::ERR, "No world is open");
        return RUN_NO_WORLD;
    }
    // MP.3a: a multiplayer session has no command blocks and no console world edits -- they would be
    // edits nobody else sees, or teleports that belong to the server (engine plan §11). The rest runs.
    if (MpWorld::active() || testForceMp) {
        for (const Stmt& s : prog->stmts) {
            const unsigned f = stmtFlags(s);   // QA.20: the verb's own row decides; a row with no flags is refused
            if (f & V_SAFE) continue;
            if (f & V_TIME) {
                if (SkyCycle::enabled()) continue;   // DN.6 (D9): with the cycle on these move the session-local clock only
                if (sink) sink->line(Sink::ERR, "Not in a multiplayer world unless the Day/night cycle is on (Settings > Gameplay): time would be a world edit");
                return RUN_BAD;
            }
            if (sink) sink->line(Sink::ERR, "Not in a multiplayer world: that changes the world (line not run)");
            return RUN_BAD;
        }
    }
    // The job pool caps lines that wait; a line with no `wait` always runs (a frame-budget pause
    // ends next frame).
    bool waits = false;
    for (const Stmt& s : prog->stmts) waits = waits || s.op == OP_WAIT;
    if (waits && (int)jobs().size() >= MAX_JOBS) {
        if (sink) sink->line(Sink::ERR, "4 console jobs are waiting: stop one first (jobs, stop N)");
        return RUN_FULL;
    }
    Inst* in = new Inst();
    in->prog = prog;
    in->pc = 0;
    in->wait = 0;
    in->depth = 0;   // so a `run` from the console chains 8 deep, as from a block
    in->live = true;
    in->source = source;
    in->ax = ax; in->ay = ay; in->az = az;
    in->sink = sink;
    in->job = g_nextJob++;
    in->src.assign(src, len);
    g_insts.push_back(in);
    g_stats.lines++;
    execute(in);
    if (!in->live) return RUN_DONE;
    in->announced = true;
    if (sink) {
        char b[64];
        std::snprintf(b, sizeof(b), "[job %d] waiting %.1f s", in->job, in->wait);
        sink->line(Sink::JOB, b);
    }
    return in->job;
}

bool CmdScript::residentCell(int ex, int ey, int ez) { return resident(ex, ey, ez); }

bool CmdScript::runNow(const std::shared_ptr<const Program>& prog, size_t* pc, int ax, int ay, int az, Sink* sink,
                       int* cells, int* refused) {
    World* w = World::getWorld;
    if (!prog || !w || !w->terrain || !w->terrain->loaded || !w->fm) return true;
    Inst in;   // on the stack: execute() never keeps it (finish() returns at once for SRC_LUA)
    in.prog = prog;
    in.pc = *pc;
    in.wait = 0;
    in.depth = 0;   // a `run` chains 8 deep, as from a block
    in.live = true;
    in.source = SRC_LUA;
    in.ax = ax; in.ay = ay; in.az = az;
    in.sink = sink;
    const int st0 = g_stats.statements;
    execute(&in);
    g_stats.luaStatements += g_stats.statements - st0;
    *pc = in.pc;
    if (cells) *cells += in.cells;
    if (refused) *refused += in.refused;
    return !in.live || in.pc >= prog->stmts.size();
}

std::vector<CmdScript::JobInfo> CmdScript::jobs() {
    std::vector<JobInfo> r;
    for (const Inst* in : g_insts)
        if (in->live && in->source != SRC_BLOCK)
            r.push_back(JobInfo{in->job, in->wait, in->pc, in->prog->stmts.size(), in->src});
    return r;
}

int CmdScript::stop(int job) {
    int n = 0;
    for (Inst* in : g_insts) {
        if (!in->live) continue;
        const bool console = in->source != SRC_BLOCK;
        if (!(job == STOP_ALL || (console && (job == STOP_JOBS || in->job == job)))) continue;
        in->announced = false;   // no "done" line: it was stopped
        finish(in);
        if (console && in->sink) in->sink->line(Sink::JOB, "[job " + std::to_string(in->job) + "] stopped");
        ++n;
    }
    return n;
}

bool CmdScript::busy(const TrailerPos& block) { return g_liveOn.count(key(block)) > 0; }

int CmdScript::press(const TrailerPos& block) {
    World* w = World::getWorld;
    if (!w || !w->fm || MpWorld::active() || w->fm->trailer()->findCmd(block) < 0) return PRESS_NONE;   // MP.3a
    g_stats.presses++;
    if (busy(block)) return PRESS_BUSY;
    Resources::getResources->playSound(S_DOOR_CLOSED);   // the button clunks in (the 2026 game's sound)
    const int r = start(block, 0);
    syncGreen();
    return r;
}

bool CmdScript::tap(int mx, int my) {
    World* w = World::getWorld;
    if (GLDialog::active()) return false;
    WorldTrailer* t = w->fm->trailer();
    if (!t->cmdCount()) return false;
    const Point3D hit = findWorldCoords(my, mx, FC_DESTROY);
    if (hit.x == -1 || fwc_result != -1) return false;   // nothing, or a creature in front
    if (w->terrain->getLand(hit.x, hit.z, hit.y) <= 0) return false;
    const TrailerPos pos = TrailerPos::fromTerrainArgs(hit.x, hit.z, hit.y);
    if (t->findCmd(pos) < 0) return false;
    press(pos);
    return true;   // a tap on a command block pushes its button and never builds
}

void CmdScript::freshWork() { g_work = 0; }

void CmdScript::update(float etime) {
    World* w = World::getWorld;
    if (!w || !w->terrain || !w->terrain->loaded || !w->fm) return;
    // MP.3a: no block triggers in a session; console lines are gated in runLine and still resume here.
    const bool session = MpWorld::active();
    WorldTrailer* t = w->fm->trailer();
    g_now += etime;
    g_work = 0;
    if (g_toastQuiet > 0) g_toastQuiet -= etime;

    // 1. Resume what was waiting (snapshot: anything started below waits for the next frame).
    const std::vector<Inst*> snap = g_insts;
    for (Inst* in : snap) {
        if (!in->live) continue;
        in->wait -= etime;
        if (in->wait <= 0) execute(in);
    }

    // 2. Triggers. Only scripts that start with '@' can have one; the rest are never parsed here.
    if (t->cmdCount() && !session) {
        Player* p = w->player;
        const float feet = p->pos.y - p->boxheight / 2;
        for (size_t i = 0; i < t->cmdCount(); ++i) {
            const TrailerCmd& rec = t->cmd(i);
            size_t k = 0;
            while (k < sizeof(rec.script) && rec.script[k] == ' ') ++k;
            if (k >= sizeof(rec.script) || rec.script[k] != '@') continue;
            const TrailerPos pos = rec.pos();
            std::shared_ptr<const Program> prog = programFor(pos, NULL);
            if (!prog || prog->trigger == TRIG_TOUCH) continue;
            int ex, ey, ez;
            pos.toEngine(&ex, &ey, &ez);
            if (!resident(ex, ey, ez) || w->terrain->getLand(ex, ez, ey) <= 0) continue;
            const float dx = ex + 0.5f - p->pos.x, dy = ey + 0.5f - p->pos.y, dz = ez + 0.5f - p->pos.z;
            const float d = sqrtf(dx * dx + dy * dy + dz * dz);
            TrigState& ts = g_trig.emplace(key(pos), TrigState{true, 0}).first->second;
            bool fire = false;
            if (prog->trigger == TRIG_TIMER) {
                if (d <= TIMER_RANGE) {
                    ts.acc += etime;
                    if (ts.acc >= prog->triggerArg) {
                        ts.acc -= prog->triggerArg;
                        if (ts.acc >= prog->triggerArg) ts.acc = 0;   // never a burst to catch up
                        fire = true;
                    }
                } else {
                    ts.acc = 0;
                }
            } else {
                const bool on = prog->trigger == TRIG_NEAR
                    ? d <= prog->triggerArg
                    : ((int)floorf(p->pos.x) == ex && (int)floorf(p->pos.z) == ez && fabsf(feet - (ey + 1)) < 0.25f);
                if (on && ts.armed) { fire = true; ts.armed = false; }
                else if (!on) ts.armed = true;
            }
            if (fire && !busy(pos)) {
                g_stats.triggers++;
                start(pos, 0);
            }
        }
    }

    // 3. Drop what finished; tell the skin which buttons are green.
    for (size_t i = 0; i < g_insts.size();) {
        if (!g_insts[i]->live) { delete g_insts[i]; g_insts.erase(g_insts.begin() + (long)i); }
        else ++i;
    }
    syncGreen();
    g_stats.live = (int)g_insts.size();
}

void CmdScript::reset() {
    for (Inst* in : g_insts) delete in;
    g_insts.clear();
    g_cache.clear();
    g_trig.clear();
    g_greenUntil.clear();
    g_green.clear();
    g_liveOn.clear();
    g_daySky = -1;
    g_nextJob = 1;
    CmdTool::clearRunning();
    g_stats.live = 0;
}

CmdScript::Stats CmdScript::stats() {
    g_stats.live = liveCount();
    g_stats.jobs = (int)jobs().size();
    return g_stats;
}

const char* CmdScript::describe() {
    static char buf[320];
    const Stats s = stats();
    std::snprintf(buf, sizeof(buf),
                  "{\"live\":%d,\"started\":%d,\"finished\":%d,\"statements\":%d,\"cells\":%d,\"unknown\":%d,"
                  "\"refusedDepth\":%d,\"refusedFull\":%d,\"refusedCells\":%d,\"triggers\":%d,\"presses\":%d,"
                  "\"suspended\":%d,\"maxDepth\":%d}",
                  s.live, s.started, s.finished, s.statements, s.cells, s.unknown, s.refusedDepth, s.refusedFull,
                  s.refusedCells, s.triggers, s.presses, s.suspended, s.maxDepth);
    return buf;
}
