//
//  CmdScript.h
//  Eden — Stage D / D.4c: the command-block interpreter (the language of
//  https://db.edengame.net/cmd.html).
//
//  A script is one line of statements separated by ';'. An optional trigger header comes first:
//  @touch (the default: the player uses the block), @step (a player stands on it),
//  @near N (a player comes within N blocks, 1..64, default 3; re-arms when they leave), @timer N (every N
//  seconds, at least 0.5, default 5, only while a player is within 48 blocks horizontally). '@' must be the
//  script's very first character. A line break separates statements like ';'. Coordinates are X HEIGHT Z, relative to the block that
//  owns the script -- so a script's (a, b, c) is the ENGINE's (x + a, y_up + b, z + c), i.e. Terrain
//  arguments (x + a, z + c, y + b). A leading '~' is accepted and means nothing.
//
//  Where cmd.html is silent, a script does what it does in Eden:
//    * `run` queues the target: it starts in the same frame, once the caller has yielded (its next `wait`,
//      or its end). A chain is at most 8 runs deep (a trigger or a tap starts at depth 0); a deeper one, or
//      a spot with no command block, does nothing (the console says why).
//    * a tap, a trigger or a `run` always starts a new instance, even of a block that is running.
//    * a tap (or `run`) runs a script whatever its header: a @step block's button still works.
//    * at most 32 instances are alive at once; a 33rd is refused with a toast.
//    * `wait S` (0..600 s) always yields at least one frame, so `wait .01` = "next frame".
//    * `if X Y Z TYPE`/`unless X Y Z TYPE` skip exactly the next statement when false, so in `if A; if B; X`
//      a false A skips `if B` and X runs. A next statement that opens a block goes with its whole block.
//    * `if`/`unless` with ONE argument, `repeat N` and `while` open a block that ends at its `end` (or the
//      script's); `if` and `unless` may have an `else`. The argument is an expression, `$` or not. Blocks nest
//      MAX_NEST deep; a deeper one is skipped. `repeat` and `while` make at most MAX_PASSES passes. An `else` or
//      `end` with nothing to match does nothing. `stop` ends this run only. parse() matches the blocks (Stmt::to).
//    * COLOR is the stored colour byte, 0 (unpainted) .. 54 -- not cmd.html's "0-53": the adder world
//      writes `lamp 54` and its saved lamps hold 54. A higher number is no colour: set/fill place the
//      block unpainted, paint does nothing.
//    * `say` puts one space between its words; `msg` and `title` are synonyms of it.
//    * set/fill skip bedrock, a door or portal half, a cell inside the player and any non-resident
//      cell; overwriting a command block with a solid block is refused (air removes it, like mining).
//      They never place a door, a portal or TYPE_CUSTOM.
//    * the script clock runs from dawn: time 0 dawn, 0.25 noon, 0.5 dusk, 0.75 midnight; day = 0.1, noon =
//      0.25, night = midnight = 0.75. Statements hold it converted to SkyCycle's clock (0 = midnight). With
//      the day/night cycle off the night half paints the region's sky night (palette 54) and the day half
//      gives its day sky back -- what painting the sky does.
//    * hurt does nothing with Health off; gold caps the purse at 999; sound N is Eden's numbering, 0..89:
//      0..52 are Emod's own ids, 86 is thunder, the others are silent here.
//    * a statement that does not parse becomes a no-op that shows its message (e.g. "Unknown command:
//      foo") when it runs; the rest of the script still runs (a `repeat` or `while` like that skips its
//      block).
//    * `clone` takes the box between its first two corners (at most MAX_FILL cells), read whole before it writes, and
//      puts its lowest corner on DX DY DZ: type and paint only. A cell it can't read or may not place is refused.
//      `press` is `run`.
//    * `weather` holds the sky until `weather auto`; nothing of it is saved. `lightning` is a flash and thunder (no
//      bolt is drawn). Both only say so while Gameplay > Weather is off.
//    * an argument that starts with `$`, a word of `say` included, is an expression (CmdExpr.h): worked out
//      when the statement runs, its number takes the argument's place. A bad one is 0 and shows its
//      message; the statement still runs. `let NAME EXPR` sets a variable of the world's one table.
//    * a block's run has budgets (enum Budget). Past a frame's statements it pauses to the next frame where it
//      stands; a statement whose cells would cross the frame's edits waits for a frame with room (one bigger
//      than a whole frame's goes first in its frame). Paused runs go first in the next frame, in turns.
//      Past a run's own total it ends with a message.
//    * console lines and eden.* calls have one budget instead: WORK_PER_FRAME statements + cells a frame, in
//      which the blocks' work counts too.
//  Runtime state is never saved: a world that closes (or warps) stops every script, and one that closes
//  forgets its variables.
//
//  C.1 (WORKING/dev-console-plan.md §2, docs/console.md): the same parser and interpreter run a typed
//  console line. parse() is the block path and is unchanged; parseLine() takes ParseOptions:
//    * triggers off: any '@' statement is "Triggers only work in a command block".
//    * absolute on: a coordinate written `=N` is the engine coordinate N (Stmt::abs); in a block
//      `=N` stays "Not a coordinate".
//    * luaApi: the eden.* wrappers. eden.time and eden.sound keep Emod's own clock (0 = midnight) and sound
//      ids, which published mods use, a colour past 54 is an error and `$` is plain text. eden.cmd is a
//      plain script line.
//    * strictExpr on: a bad expression is a bad statement, so the line does not run.
//    * ext: verbs the console registers (Console::, C.2) parse to OP_EXT with their words; a built-in
//      verb always wins, so a block's meaning can't change. The one exception is `stop` (consoleOwns): in the
//      console it is the registry's, which stops jobs.
//  runLine() runs a line as a console JOB anchored where the caller says (the console: the cell under
//  the player's feet): a line with any bad statement runs nothing; at most MAX_JOBS jobs wait at once,
//  outside the 32 block instances; output goes to a Sink. Jobs are depth 0, so `run` chains 8 deep as
//  from a block. kVerbs (verbs()) holds every built-in verb's usage: the parse errors read it.
//
#ifndef Eden_CmdScript_h
#define Eden_CmdScript_h

#include "CmdExpr.h"
#include "WorldTrailer.h"
#include <memory>
#include <string>
#include <vector>

class CmdScript {
public:
    enum { MAX_DEPTH = 8, MAX_RUNNING = 32, MAX_FILL = 4096, MAX_WAIT = 600, TIMER_RANGE = 48,
           TIMER_DEFAULT = 5, NEAR_DEFAULT = 3, NEAR_MAX = 64,
           MAX_GOLD = 999, WORK_PER_FRAME = 20000, MAX_JOBS = 4, MAX_LINE = 511,
           MAX_NEST = 8, MAX_PASSES = 10000 };
    // `weather`'s words, in Eden's numbering (the `weather` builtin), then `auto`.
    enum Sky { SKY_CLEAR = 0, SKY_CLOUDY, SKY_RAIN, SKY_STORM, SKY_SNOW, SKY_MIST, SKY_AUTO };
    // Command blocks only. FRAME_*: per frame, one run's statements, then every run's statements and edited cells
    // (set, fill, paint). RUN_*: one run's lifetime.
    enum Budget { FRAME_RUN = 400, FRAME_ALL = 2000, FRAME_EDITS = 2048,
                  RUN_STATEMENTS = 100000, RUN_EDITS = 20000, RUN_EXPLODES = 20, RUN_FIRES = 50, RUN_SPAWNS = 10 };
    enum Trigger { TRIG_TOUCH = 0, TRIG_STEP, TRIG_NEAR, TRIG_TIMER };
    // K.1-3: Stmt::type of a mod block whose definition is loaded but which has no id in this world yet;
    // Stmt::text holds its name and the statement allocates the id when it first places it.
    enum { TYPE_BY_NAME = 1000 };
    enum Op { OP_BAD = 0, OP_SAY, OP_TP, OP_SET, OP_FILL, OP_PAINT, OP_EXPLODE, OP_FIRE, OP_SPAWN,
              OP_TIME, OP_HEAL, OP_HURT, OP_GOLD, OP_SOUND, OP_FLASH, OP_WAIT, OP_RUN, OP_IF,
              OP_UNLESS, OP_EXT, OP_TIMEFREEZE, OP_LET,
              OP_IF_BLOCK, OP_UNLESS_BLOCK, OP_REPEAT, OP_WHILE, OP_ELSE, OP_END, OP_STOP,
              OP_CLONE, OP_WEATHER, OP_LIGHTNING };
    struct Dynamic;
    struct Stmt {
        int op = OP_BAD;
        int v[9] = {};     // coordinates in script order (X, height, Z [, X2, height2, Z2 [, clone's destination]])
        bool abs[9] = {};  // console only: v[i] was written `=N`, an engine coordinate
        int type = 0;      // set/fill/if/unless: a block id (or TYPE_BY_NAME); spawn: a creature; weather: a Sky
        int color = -1;    // set/fill/paint: the colour byte, -1 = none given
        bool hasPos = false;   // spawn, lightning: a spot was given
        float f = 0;       // wait/hurt/gold; time: SkyCycle's clock; sound: Emod's id, -1 = silent
        std::string text;  // say: the text; let: the variable; OP_BAD: the message shown when it runs
        int ext = -1;      // OP_EXT: the registry's index for the verb
        std::vector<std::string> args;   // OP_EXT: the words after the verb
        std::shared_ptr<const Dynamic> dyn;   // it has expressions: every other field but op waits for them
        bool opens = false;   // it opens a block (an OP_BAD `repeat`/`while` too: its block is skipped)
        int to = -1;          // opens, else: its `end` (the statement count if there is none); end: its opener; -1 = no match
        int alt = -1;         // opens: its `else`, -1 = none
    };

    // Where a console job's output goes. Must outlive the job (CmdScript::reset/stop end jobs).
    struct Sink {
        enum { OUT = 0, ERR, JOB };
        virtual void line(int kind, const std::string& text) = 0;
        virtual ~Sink() {}
    };
    // What an OP_EXT statement sees when it runs.
    struct ExtCall {
        int ax, ay, az;                        // the anchor, engine order
        const std::vector<std::string>& args;
        Sink* sink;                            // NULL: no output wanted
        int source;                            // SRC_*
        int job;                               // the console job, 0 = none
    };
    // The console's verbs (registered by Console::, C.2). find() takes a lower-case verb and returns
    // an index or -1; run() executes one.
    struct Ext {
        int (*find)(const char* verb);
        void (*run)(int index, const ExtCall& call);
    };
    struct ParseOptions {
        bool triggers = true;      // an '@' header is allowed (blocks)
        bool absolute = false;     // `=N` coordinates (the console)
        const Ext* ext = nullptr;  // extra verbs (the console)
        bool luaApi = false;       // an eden.* wrapper's statement: Emod's own clock and sound ids, no `$`
        bool strictExpr = false;   // a bad expression is OP_BAD (the console, Lua), not 0
    };
    static ParseOptions blockOptions() { return ParseOptions(); }
    static ParseOptions consoleOptions(const Ext* ext);

    struct Program {
        int trigger = TRIG_TOUCH;
        float triggerArg = 0;
        std::vector<Stmt> stmts;   // the header is not a statement
        int errors = 0;            // statements that are OP_BAD
        std::string firstError;
        const Ext* ext = nullptr;  // what OP_EXT statements call (the parse options' ext)
    };
    static void parse(const char* src, Program* out);   // == parseLine(src, out, blockOptions())
    static void parseLine(const char* src, Program* out, const ParseOptions& opts);
    // K.1-3: an alias (`stone`), a canonical `eden:` name, a mod `ns:path` with an id in this world, a
    // number 0..127, or a number 128..255 this world's palette assigns; -1 otherwise.
    static int blockByName(const char* name);
    static int creatureByName(const char* name);   // moof..stalker or 0..6; -1 if neither
    // C.2 (completion): the names the two lookups above accept, in table order.
    static std::vector<std::string> blockNames();
    static std::vector<std::string> creatureNames();
    static std::vector<std::string> weatherNames();   // `fog` is `mist`

    // The built-in verbs: one row each, in reference order. The row drives the parser (one argument per
    // kinds[] entry; the arguments from the usage's first '[' on are optional, given all or none), the
    // console's completion and help, docs/console-reference.md and, with luaArgs, the eden.* wrapper and
    // its --lua-api-dump line. The parser's "X needs ..." errors are name + " needs " + (needs ? needs :
    // usage) (a partly given optional group: always the usage), so help and errors can't drift.
    enum { ARG_COORD = 1, ARG_BLOCK, ARG_COLOR, ARG_CREATURE, ARG_NUMBER, ARG_TEXT, ARG_ONOFF,   // ARG_ONOFF: DN.2 timefreeze
           ARG_NAME, ARG_EXPR,   // let: a variable, then the rest of the statement
           ARG_WEATHER };
    struct Verb {
        const char* name;
        const char* usage;       // the arguments, e.g. "X Y Z TYPE [COLOR]"; "" = none
        const char* needs;       // the error's wording when it is not the usage; NULL = the usage
        const char* help;        // one line
        unsigned char kinds[10];  // ARG_* per argument, 0-terminated (optional ones included)
        int op;                  // the Op the parser makes of it (several verbs may share one: day/noon/time...)
        unsigned flags;          // QA.20: V_* -- exactly one per row; the multiplayer gate reads it (0 = refused)
        const char* luaArgs;     // the eden.<name> wrapper's parameters for its stub ("x, y, z, colour"); NULL = no wrapper
        const char* luaDoc;      // that wrapper's one-line doc
    };
    // A statement with expressions: its words, and which of them to work out. The numbers go in their words' places and
    // the words through the parser's own argument checks, so `$` can't reach a value a plain argument couldn't.
    struct Dynamic {
        struct Slot { size_t word; CmdExpr expr; };
        const Verb* verb;
        std::vector<std::string> words;   // the verb first
        std::vector<Slot> slots;
        ParseOptions opts;
        bool raw = false;                 // the statement uses the number itself (let, the blocks), not the words
    };
    // V_SAFE runs in a multiplayer session; V_TIME only with the Day/night cycle on (session-local clock);
    // V_EDITS_WORLD never (an edit nobody else sees, or a teleport that belongs to the server).
    enum { V_SAFE = 1, V_EDITS_WORLD = 2, V_TIME = 4 };
    static unsigned stmtFlags(const Stmt& s);
    static const Verb* verbs(size_t* count);
    static const Verb* findVerb(const char* name);   // case-insensitive; NULL if not a verb. if/unless: the X Y Z TYPE row
    static bool consoleOwns(const Verb& v);          // `stop`: a console verb of this name wins in the console
    static size_t requiredArgs(const Verb& v);       // the usage's words before its first '['
    static size_t argCount(const Verb& v);           // kinds[] entries, optional ones included

    // ---- runtime (main thread, in play)
    static void freshWork();             // K.6-2: ModScript::leaving() gets one WORK_PER_FRAME of its own
    static bool takeWork();              // a mod script's paste: all of this frame's WORK_PER_FRAME, or false when it is spent
    static void update(float etime);     // World::update, once a frame: resume waits, fire triggers
    // @touch on this block (file-order anchor): the Use action (UseAction.h), and the harness's entry point.
    static int press(const TrailerPos& block);
    enum { PRESS_NONE = 0, PRESS_STARTED, PRESS_REFUSED };
    static void reset(bool leaving);     // a world closed (`leaving`: its variables go too) or warped: every instance stops
    static int liveCount();              // block instances (the 32); console jobs are not counted
    static bool busy(const TrailerPos& block);   // has a live instance

    // ---- console lines (C.1)
    enum Source { SRC_BLOCK = 0, SRC_CONSOLE, SRC_HARNESS, SRC_LUA };   // SRC_LUA: K.4, runNow
    // Parse `src` with consoleOptions(ext) and, if every statement parses, run it at once as a job
    // anchored at (ax, ay, az) (engine order) up to its first wait. Errors go to `sink`, one line per
    // bad statement ("1: Unknown block: glas"), then "line not run". Returns the job id (> 0) if it
    // is still waiting, RUN_DONE if it finished, or a negative RUN_*.
    enum { RUN_DONE = 0, RUN_BAD = -1, RUN_FULL = -2, RUN_NO_WORLD = -3, RUN_EMPTY = -4, RUN_LONG = -5 };
    static int runLine(const char* src, int ax, int ay, int az, int source, Sink* sink, const Ext* ext);
    // The console's default anchor: the cell under the player's feet, engine order.
    static void playerAnchor(int* x, int* y, int* z);
    struct JobInfo { int id; float wait; size_t pc, count; std::string src; };
    static std::vector<JobInfo> jobs();  // console jobs still waiting, oldest first
    // K.4 (WORKING/mod-scripting-plan-2026-11-03.md S8, S9): a mod script's statements (Classes/ModScript),
    // parsed by parseLine(consoleOptions(NULL)) and run AT ONCE from *at, anchored at (ax, ay, az):
    // the block interpreter's own switch, so the same refusals, caps and toasts. Refusals go to `sink`
    // (NULL: toasts, like a block). Never a job, never counted in liveCount(). The caller refuses `wait`
    // (a script waits with a coroutine). Returns true when every statement ran; false when this frame's
    // WORK_PER_FRAME ran out first: *at is where to carry on next frame. *cells / *refused add up.
    struct Cursor {
        size_t pc = 0;
        std::vector<int> loops;   // by statement: a `repeat`'s passes left, a `while`'s passes made
    };
    static bool residentCell(int ex, int ey, int ez);   // K.4: set/fill's "resident" test (engine order)
    static bool runNow(const std::shared_ptr<const Program>& prog, Cursor* at, int ax, int ay, int az, Sink* sink,
                       int* cells, int* refused);
    // job > 0: that job; STOP_JOBS: every console job; STOP_ALL: every job and every block instance.
    // Returns how many stopped.
    enum { STOP_JOBS = 0, STOP_ALL = -1 };
    static int stop(int job);
    // OP_TIME calls this with SkyCycle's clock (0 = midnight). The default (DN.2) sets the day/night clock while Experiments > Day/night
    // cycle is on (SkyCycle::setTime) and is the region's sky repaint (setSky, see above) while it is
    // off. A test may replace it; blocks and the console change together.
    static void (*timeHook)(float t);

    struct Stats {
        int live, started, finished, statements, cells, unknown, refusedDepth, refusedFull,
            refusedCells, triggers, presses, suspended, maxDepth;
        int lines, jobs;   // C.1: console lines run, console jobs waiting (not in describe())
        int luaStatements; // K.4: statements runNow ran (also counted in `statements`)
    };
    static Stats stats();
    static const char* describe();       // one JSON line, for probes
    static bool trace;                   // print every statement as it runs (harness)
    // Mutation hook for --cmds-selftest: `run` stops checking the depth cap.
    static bool testNoDepthCap;
    // Mutation hook for --console-selftest: playerAnchor() answers the feet cell, not the one under.
    static bool testAnchorFeet;
    static bool testForceMp;      // QA.20 selftest: the multiplayer gate runs as if a session were open
    static bool testFlagMutant;   // QA.20 --console-mutate=noflag: fill loses its flags
    static bool testNoSlice;      // --console-mutate=slice: no FRAME_RUN / FRAME_ALL
};

#endif
