// G.4: split out of the old eden_main_native.cpp (see harness.h). Mode group "mp".
#include "harness.h"
#include "../../../Classes/Renderer.h"   // FT.11: leg 7 projects through R::mv/proj
extern bool g_test_no_cell_pair;   // Classes/TerrainOps.cpp (FIX.1 --mp-mutate=nopair)
extern bool g_test_count80;        // Classes/TerrainChunk.cpp (FIX.1 --mp-mutate=count80)
extern bool g_test_lone_portal;    // Classes/TerrainChunk.cpp (FIX.1 --mp-mutate=loneportal)
extern int g_mesh_fill_mismatch;   // Classes/TerrainChunk.cpp: meshes the post-fill invariant dropped
// FT.11: project.c's GLU (C linkage; the GL types are double/int), building onto R::'s stacks.
extern "C" void gluLookAt(double, double, double, double, double, double, double, double, double);
extern "C" void gluPerspective(double, double, double, double);
extern "C" int gluProject(double, double, double, const double*, const double*, const int*, double*, double*, double*);
extern float eden_fov_degrees;

#include "../../../Classes/SignRenderer.h"
#include "../../../Classes/ServerMenu.h"
#include "../../../Classes/MpServers.h"   // leg 11: the join's stage
#include "../net/NetFramer.h"   // leg 11's scripted server
#include "../net/MpExtras.h"
#include "../net/WireText.h"
#include "../shim/foundation/eden_prefs.h"
#include "../net/NetSock.h"
extern "C" int eden_mp_join(const char* host, int port, const char* name, int characterType, const char* password);

using namespace harness;

namespace harness {
namespace g_mp {


// ---------------------------------------------------------------------------------------------
// --mp-replay=FILE  (MP.3a: the session world offline; engine plan §15 legs 1, 2, 5)
// ---------------------------------------------------------------------------------------------
// FILE is a server's line stream as one client received it (port/tools/mp-replay.py record, against a
// local edenserver); FILE's `.expect` holds what mp-replay.py computes from the same lines with its own
// decoder (base64 + raw inflate + the burst merge) over flat. The lines go through MpSession's own
// parser (feedLine, no socket), the world events into the overlay before the window loads (§7 step 2),
// then the session world is opened through the menu as a join would.
namespace {
struct MpReplayData {
    bool haveSpawn = false;
    float spawn[3] = {65536.5f, 34.0f, 65536.5f};
    std::vector<eden_net::MpWorldEvent> world;
    int lines = 0;
};
static_assert(sizeof(MpRec) == sizeof(eden_net::SnapzRec), "MpRec is SnapzRec's layout");

bool mp_replay_load(const std::string& path, MpReplayData& r) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::fprintf(stderr, "[eden-mp-replay] cannot open %s\n", path.c_str()); return false; }
    eden_net::MpSession s;
    std::string line;
    for (int ch; (ch = std::fgetc(f)) != EOF;) {
        if (ch == '\n') {
            if (!line.empty() && line.back() == '\r') line.pop_back();   // a CRLF checkout (Windows)
            s.feedLine(line);
            r.lines++;
            line.clear();
        } else {
            line += (char)ch;
        }
    }
    std::fclose(f);
    std::vector<eden_net::MpSideEvent> side;
    s.drainSide(side);
    for (const auto& e : side) {
        if (e.kind == eden_net::MpSideEvent::Error) {
            std::fprintf(stderr, "[eden-mp-replay] the replay does not parse: %s\n", e.text.c_str());
            return false;
        }
        if (e.kind == eden_net::MpSideEvent::Spawn) {
            r.haveSpawn = true;
            for (int i = 0; i < 3; ++i) r.spawn[i] = (float)e.v[i];
        }
    }
    s.drainWorld(r.world);
    return true;
}

// beginSession, the replay's world events into the overlay, then the menu's load, as a join's
// Syncing -> Loading steps (§7) would do it.
bool mp_replay_open(const MpReplayData& r, const float at[3]) {
    MpWorld::beginSession("replay", 0, "Replay");
    for (const auto& e : r.world) {
        if (e.kind == eden_net::MpWorldEvent::Snapz)
            MpWorld::mergeSnapz(reinterpret_cast<const MpRec*>(e.recs.data()), e.recs.size());
        else if (e.kind == eden_net::MpWorldEvent::SignP)
            MpWorld::applySign(e.x, e.y, e.z, e.sa, e.sb, e.sc, e.text.c_str());
        else
            MpWorld::applyAction(e.who.c_str(), e.x, e.y, e.z, e.mode, e.extra);
    }
    MpWorld::setSpawn(at[0], at[1], at[2]);
    if (!MpWorld::openSession()) { std::fprintf(stderr, "[eden-mp-replay] openSession refused\n"); return false; }
    return tick_until([] { return game_mode() == 1; }, 60000, "the session world to load");
}

// MP.3b: a socket-free MpWorld::Link. The pacer's clock is simulated (17 ms a frame, advanced in pump),
// so every wait is a frame count and the run is deterministic. A REGION it was told the answer to is
// answered on the next frame (one frame of "latency"), anything else is never answered.
int64_t g_mpFakeMs = 0;
int64_t mp_fake_clock() { return g_mpFakeMs; }
long long mp_chat_clock() { return (long long)g_mpFakeMs; }
inline int mp_lattice(float p) { return 128 * (int)std::floor(p / 128.0f + 0.5f); }

struct ReplayLink : MpWorld::Link {
    std::map<std::pair<int, int>, std::vector<std::vector<eden_net::SnapzRec> > > answers;
    std::vector<std::pair<int, int> > pending;
    std::vector<std::string> sent;
    std::function<void(int, int)> onAsk;   // the leg's hook, right after a REGION line goes out
    bool joinFlow = false;                 // open the session once joinReady(), as MpLink_native's does
    bool released = false;
    size_t heldPeak = 0;
    void pump() override {
        g_mpFakeMs += 17;
        for (const auto& p : pending) {
            auto it = answers.find(p);
            if (it == answers.end()) continue;
            for (const auto& f : it->second) MpWorld::enqueueSnapz(reinterpret_cast<const MpRec*>(f.data()), f.size());
        }
        pending.clear();
        heldPeak = std::max(heldPeak, MpWorld::heldBytes());   // as the session's cap sees it, before this frame's drain
        if (joinFlow && MpWorld::joinReady() && MpWorld::openSession()) joinFlow = false;
    }
    void sendLine(const char* l) override {
        sent.push_back(l);
        int x = 0, z = 0;
        if (std::sscanf(l, "REGION:%d:%d", &x, &z) == 2) {
            pending.push_back(std::make_pair(x, z));
            if (onAsk) onAsk(x, z);
        }
    }
    void release() override { released = true; }   // the leg owns it
    int count(const std::string& l) const { return (int)std::count(sent.begin(), sent.end(), l); }
};

// The replay's SNAPZ frames split into REGION replies (a reply ends at a frame of < 3000 records).
std::vector<std::vector<std::vector<eden_net::SnapzRec> > > mp_bursts(const MpReplayData& r) {
    std::vector<std::vector<std::vector<eden_net::SnapzRec> > > out(1);
    for (const auto& e : r.world) {
        if (e.kind != eden_net::MpWorldEvent::Snapz) continue;
        out.back().push_back(e.recs);
        if (e.recs.size() < 3000) out.emplace_back();
    }
    if (out.back().empty()) out.pop_back();
    return out;
}

std::set<std::string> mp_docs_listing() {
    std::set<std::string> names;
    if (DIR* d = opendir(eden_platform_documents_root())) {
        while (dirent* e = readdir(d)) names.insert(e->d_name);
        closedir(d);
    }
    return names;
}
// ---- leg 10 (MPR.4): the session against its own timing ---------------------------------------------
// A session whose server is the leg, as leg 9's: an edit made while a reply is on its way, a teleport into land
// that isn't here yet, a peer known only by a VEL line, more signs than a world file holds.
bool mp_leg10(const MpReplayData& rep) {
    const auto bursts = mp_bursts(rep);
    if (bursts.empty() || bursts[0].size() < 2 || !mp_replay_open(rep, rep.spawn)) return false;
    char d[320];
    auto settle = [] { for (int i = 0; i < 1200 && MpWorld::windowState().missing; ++i) tick(1); };
    settle();
    Terrain* t = World::getWorld->terrain;
    Player* pl = World::getWorld->player;
    const auto& R0 = bursts[0];
    const int px = mp_lattice(rep.spawn[0]), pz = mp_lattice(rep.spawn[2]);
    int64_t (*clock0)() = MpWorld::clockMs;
    MpWorld::clockMs = mp_fake_clock;
    g_mpFakeMs = 5000000;
    ReplayLink* L = new ReplayLink;
    MpWorld::setLink(L);
    MpWorld::startRegions(true);
    auto give = [](const std::vector<std::vector<eden_net::SnapzRec> >& b) {
        for (const auto& f : b) MpWorld::enqueueSnapz(reinterpret_cast<const MpRec*>(f.data()), f.size());
    };
    auto line = [](int x, int z) { char l[48]; std::snprintf(l, sizeof l, "REGION:%d:%d", x, z); return std::string(l); };
    auto asked = [&](int x, int z, int n) {
        for (int i = 0; i < 400 && L->count(line(x, z)) < n; ++i) tick(1);
        return L->count(line(x, z)) >= n;
    };
    asked(px, pz, 1);
    give(R0);
    tick(60);

    // 10a: mined and painted after the REGION went out, before its reply came. The reply names both as they were.
    {
        std::vector<eden_net::SnapzRec> pick;   // two plain blocks near the player, columns apart
        for (const auto& f : R0)
            for (const auto& r : f)
                if (pick.size() < 2 && r.flag == 0 && !(blockinfo[r.type] & (IS_DOOR | IS_PORTAL | IS_LIQUID)) &&
                    std::abs(r.x - (int)rep.spawn[0]) < 100 && std::abs(r.z - (int)rep.spawn[2]) < 100 &&
                    t->getLand(r.x, r.z, r.y) == r.type && (pick.empty() || std::abs(pick[0].x - r.x) > 2)) pick.push_back(r);
        check(pick.size() == 2, "leg 10a: the reply names two blocks to edit", "");
        if (pick.size() == 2) {
            const auto& m = pick[0];
            const auto& p = pick[1];
            const int n = L->count(line(px, pz));
            MpWorld::reaskRegion();
            asked(px, pz, n + 1);
            MpWorld::intentMine(m.x, m.z, m.y);
            MpWorld::intentPaint(p.x, p.z, p.y, 33);
            give(R0);
            tick(60);
            std::snprintf(d, sizeof d, "mined cell %d (want 0), painted cell colour %d (want 33)", t->getLand(m.x, m.z, m.y), t->getColor(p.x, p.z, p.y));
            check(t->getLand(m.x, m.z, m.y) == TYPE_NONE && t->getColor(p.x, p.z, p.y) == 33,
                  "leg 10a: a reply on its way doesn't undo an edit made since it was asked for", d);
            MpWorld::reaskRegion();
            asked(px, pz, n + 2);
            give(R0);
            tick(60);
            std::snprintf(d, sizeof d, "mined cell %d (want %d), painted cell colour %d", t->getLand(m.x, m.z, m.y), m.type, t->getColor(p.x, p.z, p.y));
            check(t->getLand(m.x, m.z, m.y) == m.type && t->getColor(p.x, p.z, p.y) != 33,
                  "leg 10a: ... and the next reply says what the server made of it", d);
        }
    }

    // 10b: SPAWN in play (/tp, /home): onto a platform at y 79 over a hill, land this client has never been sent.
    {
        const int tx = px + 2048 + 37, tz = pz + 21, qx = mp_lattice((float)tx), qz = mp_lattice((float)tz);
        const float bh = pl->boxheight, wantY = 80.0f + bh / 2;
        std::vector<std::vector<eden_net::SnapzRec> > land(1);
        for (int cy = 2; cy < 5; ++cy)
            for (int x = tx - 6; x <= tx + 6; ++x)
                for (int z = tz - 6; z <= tz + 6; ++z)
                    for (int y = cy * 16; y < cy * 16 + 16; ++y)
                        if ((y > 32 && y <= 45) || y == 79) land[0].push_back({x, y, z, 0, TYPE_STONE});
        std::stable_sort(land[0].begin(), land[0].end(), [](const eden_net::SnapzRec& a, const eden_net::SnapzRec& b) {
            return a.x >> 4 != b.x >> 4 ? a.x >> 4 < b.x >> 4 : a.z >> 4 < b.z >> 4; });
        MpWorld::serverSpawn((float)tx + 0.5f, wantY, (float)tz + 0.5f);
        asked(qx, qz, 1);
        float low = 1e9f;
        for (int i = 0; i < 60; ++i) { tick(1); low = std::min(low, pl->pos.y); }
        give(land);
        tick(60);
        std::snprintf(d, sizeof d, "sent to (%.2f, %.2f, %.2f); at (%.2f, %.2f, %.2f), lowest %.2f before the land came; in solid %d",
                      tx + 0.5f, wantY, tz + 0.5f, pl->pos.x, pl->pos.y, pl->pos.z, low, (int)pl->boxBlocked(-0.05f, -0.05f, false));
        check(std::fabs(pl->pos.x - (tx + 0.5f)) < 0.05f && std::fabs(pl->pos.z - (tz + 0.5f)) < 0.05f && std::fabs(pl->pos.y - wantY) < 0.2f,
              "leg 10b: a teleport lands where the server said, on land that arrives after it", d);
        MpWorld::serverSpawn((float)tx + 600.5f, 60.0f, (float)tz + 0.5f);   // nobody answers this one
        tick(60);
        const float held = pl->pos.y;
        tick(900);
        std::snprintf(d, sizeof d, "y %.2f after 1 s, %.2f after 16 s", held, pl->pos.y);
        check(std::fabs(held - 60.0f) < 0.2f && pl->pos.y < 40.0f, "leg 10b: ... and an unanswered one lets go", d);
    }

    // 10c: VEL alone says nothing about where a player is.
    {
        const double v[6] = {0, 0, 0, 2.0, 0, 0};
        const int n = MpWorld::peerCount();
        MpWorld::peerSeen("Vel", 1, 1, v);
        std::snprintf(d, sizeof d, "%d peers before, %d after", n, MpWorld::peerCount());
        check(MpWorld::peerCount() == n, "leg 10c: a peer appears with its first position, not its first velocity", d);
    }

    // 10d: a server keeps up to 20,000 signs.
    {
        for (int i = 0; i < 20000; ++i) MpWorld::applySign(px + i % 200, 50 + i / 40000, pz + i / 200, i % 6, 1, 0, "A sign");
        const size_t n = World::getWorld->fm->trailer()->signCount();
        std::snprintf(d, sizeof d, "%zu signs kept", n);
        check(n >= 20000, "leg 10d: every sign a server may hold fits a session", d);
    }
    const bool left = quit_to_menu();
    delete L;
    MpWorld::clockMs = clock0;
    return left;
}

// ---- leg 11 (MPR.4): the join flow (MpLink_native.cpp) against a scripted server on loopback -------------
struct JoinMock {
    eden_net::Sock ls;
    int port = 0;
    std::thread th;
    std::atomic<bool> stop{false}, cue{false}, hang{false};   // hang: drop this client, take the next
    bool mute = false;   // answers no REGION
    int accepts = 1;
    std::atomic<int> joins{0}, regions{0}, infos{0};
    std::string infoReply;   // "" = says nothing to INFO, as the official server
    std::mutex saidMu;
    std::string said;        // everything every client sent, INFO connections too
    std::function<void(JoinMock&, eden_net::Sock&)> hello;        // after JOIN
    std::function<void(JoinMock&, eden_net::Sock&, const std::string&)> onLine;
    static void put(eden_net::Sock& c, const std::string& l) { const std::string s = l + "\n"; eden_net::sendAll(c, s.data(), s.size(), 3000); }
    bool start() {
        if (!eden_net::tcpListen(0, ls, &port)) return false;
        th = std::thread([this] { while (accepts > 0 && !stop) if (serve()) --accepts; });
        return true;
    }
    void heard(const std::string& l) { std::lock_guard<std::mutex> g(saidMu); said += l + "\n"; }
    std::string sofar() { std::lock_guard<std::mutex> g(saidMu); return said; }
    void info(eden_net::Sock& c) {
        infos++;
        if (!infoReply.empty()) put(c, infoReply);
    }
    void probe() {   // the second connection, beside the session
        eden_net::Sock c;
        if (!eden_net::tcpAccept(ls, 0, c)) return;
        eden_net::LineFramer fr;
        char buf[256];
        std::string l;
        for (int i = 0; i < 100 && !stop; ++i) {
            if (!eden_net::waitReadable(c, 10)) continue;
            const int r = eden_net::recvSome(c, buf, sizeof buf);
            if (r == 0 || r == eden_net::IO_ERROR) break;
            if (r > 0) fr.feed(buf, (size_t)r);
            if (!fr.next(l)) continue;
            heard(l);
            if (l == "INFO") info(c);
            break;
        }
        eden_net::closeSock(c);
    }
    bool serve() {   // FALSE: that was only an INFO, left over from the session before
        eden_net::Sock c;
        for (int i = 0; !eden_net::tcpAccept(ls, 50, c); ++i) if (stop || i > 400) return true;
        bool game = false;
        eden_net::LineFramer fr;
        char buf[4096];
        std::string l;
        while (!stop && !hang.exchange(false)) {
            if (cue.exchange(false) && onLine) onLine(*this, c, "(cue)");
            if (game) probe();
            if (!eden_net::waitReadable(c, 5)) continue;
            const int r = eden_net::recvSome(c, buf, sizeof buf);
            if (r == 0 || r == eden_net::IO_ERROR) break;
            if (r > 0) fr.feed(buf, (size_t)r);
            while (fr.next(l)) {
                heard(l);
                if (l == "INFO") info(c);
                if (l.compare(0, 5, "JOIN:") == 0) { game = true; joins++; hello(*this, c); }
                if (l.compare(0, 7, "REGION:") == 0 && !mute) { put(c, eden_net::encodeSnapzLine(nullptr, 0)); regions++; }
                if (l == "PING") put(c, "PONG");
                if (onLine) onLine(*this, c, l);
            }
        }
        eden_net::closeSock(c);
        return game;
    }
    ~JoinMock() { stop = true; if (th.joinable()) th.join(); eden_net::closeSock(ls); }
};

bool mp_leg11() {
    char d[256];
    const std::string welcome = "[Server] Welcome, Sam! (Character Type: 3)", spawn = "SPAWN:65536.50:34.00:65536.50";
    auto joined = [] { return game_mode() == 1 && MpWorld::active() && World::getWorld->doneLoading == 0; };
    auto wait = [](int ms, const std::function<bool()>& ok) {
        const Uint64 t0 = SDL_GetTicks();
        while (!ok() && SDL_GetTicks() - t0 < (Uint64)ms) tick(1);
        return ok();
    };

    // 11a: our name was taken, so the server calls us Sam-2 -- and the Sam who has it is somebody else.
    {
        JoinMock m;
        m.hello = [&](JoinMock&, eden_net::Sock& c) {
            JoinMock::put(c, "[Server] Welcome, Sam-2! (Character Type: 3)");
            JoinMock::put(c, "[Server] The name Sam is already in use; you are Sam-2.");
            JoinMock::put(c, "CAPS:region");
            JoinMock::put(c, spawn);
        };
        int cues = 0;
        m.onLine = [&cues](JoinMock&, eden_net::Sock& c, const std::string& l) {
            if (l == "(cue)") {
                if (cues++ == 0) { JoinMock::put(c, "[Server] Welcome to the world."); JoinMock::put(c, "[Sam-2 (T3)] mine"); }
                else { JoinMock::put(c, "[Sam (T3)] one"); JoinMock::put(c, "[Sam (T3)] two"); }
            }
            if (l.compare(0, 7, "POSVEL:") != 0) return;
            JoinMock::put(c, "POSVEL:Sam:3:65540.50:34.00:65540.50:0.00:0.00:0.00");
            JoinMock::put(c, "POSVEL:Sam-2:3:65536.50:34.00:65536.50:0.00:0.00:0.00");   // an echo, should a server send one
        };
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, joined);
        wait(3000, [] { return MpWorld::peerCount() > 0; });
        tick(60);
        MpWorld::PeerView v;
        const bool have = MpWorld::peerView(0, &v);
        std::snprintf(d, sizeof d, "joined %d, %d peers, first %s", (int)ok, MpWorld::peerCount(), have ? v.name : "-");
        check(ok && MpWorld::peerCount() == 1 && have && std::string(v.name) == "Sam", "leg 11a: renamed to Sam-2, we still see the player called Sam", d);
        ConsoleMenu* con = World::getWorld->menu->console;   // MPR.7
        eden_chat_open(0);
        con->setCollapsed(false);
        con->showTab(ConsoleMenu::TAB_PLAYERS);
        tick(1);
        check(con->playerRow(0) == "Sam-2 (you)", "leg 11a (MPR.7): Players calls us what the server does", con->playerRow(0).c_str());
        con->close();
        // MPR.3: the blip. Not for the welcome, the MOTD or other `[Server]` lines, nor our own; one a second.
        ChatFeed::reset();
        ChatFeed::clockMs = mp_chat_clock;
        const size_t before = ChatFeed::lines().size();
        m.cue = true;
        wait(3000, [before] { return ChatFeed::lines().size() >= before + 2; });
        const int quiet = ChatFeed::chirps();
        m.cue = true;
        wait(3000, [before] { return ChatFeed::lines().size() >= before + 4; });
        std::snprintf(d, sizeof d, "%d after server and own lines, %d after two from Sam", quiet, ChatFeed::chirps());
        check(quiet == 0 && ChatFeed::chirps() == 1, "leg 11a (MPR.3): the chat blip is for others' lines, at most one a second", d);
        ChatFeed::clockMs = nullptr;
        if (!quit_to_menu()) return false;
    }
    // 11e (MPR.7): the server goes away while the player types in the chat: the dialog has the screen, the keyboard goes,
    // and Exit leaves no chat behind.
    {
        JoinMock m;
        m.hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, spawn); };
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, joined);
        const bool typing = eden_chat_open(0) == 1 && World::getWorld->menu->console->inputFocused();
        m.stop = true;
        const bool said = wait(5000, [] { return GLDialog::active(); });
        tick(2);
        const bool keys = World::getWorld->menu->console->inputFocused();
        CGRect r;
        if (GLDialog::buttonRect(1, &r)) ui_tap_rect(r);
        const bool out = wait(5000, [] { return game_mode() == 0; });
        tick(5);
        std::snprintf(d, sizeof d, "joined %d, typing %d, dialog %d, field focused under it %d, left %d, chat open after %d", (int)ok, (int)typing, (int)said,
                      (int)keys, (int)out, (int)World::getWorld->menu->showconsole);
        check(ok && typing && said && !keys && out && !World::getWorld->menu->showconsole, "leg 11e: lost while typing, the dialog takes over from the chat", d);
        if (!out) return false;
    }
    // 11f (MPR.8): the EMOD handshake. A server whose INFO lacks the flag, or that answers nothing, never hears the word and
    // is asked once; one that has it gets one hello, after the welcome. Either way the game goes on.
    struct { const char* info; int hellos; } const servers[] = {
        {"", 0}, {"INFO:rev=1:name=x:players=1:max=64:locked=0:flags=tfzp:motd=flags=x", 0},
        {"INFO:rev=1:name=a:players=1:max=64:locked=0:flags=zx:motd=hi", 1}};
    for (const auto& sv : servers) {
        JoinMock m;
        m.infoReply = sv.info;
        m.hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, spawn); };
        m.onLine = [](JoinMock&, eden_net::Sock& c, const std::string& l) {
            if (l.compare(0, 11, "EMOD:hello:") == 0) { JoinMock::put(c, "EMOD:hello:rev=1:use=nostrips"); JoinMock::put(c, "[Eve (T1)] heard you"); }
        };
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, joined);
        const auto count = [&m](const char* what) {
            const std::string s = m.sofar();
            int n = 0;
            for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + 1)) ++n;
            return n;
        };
        wait(4000, [&] { return m.infos > 0 && (!sv.hellos || count("EMOD") > 0); });
        wait(2500, [] { return false; });   // a silent server is given up on after 1.5 s; then nothing more may follow
        const std::string s = m.sofar();
        const size_t join = s.find("JOIN:"), info = s.find("INFO\n"), at = s.find("EMOD:hello:rev=1:app=");
        const int emods = count("EMOD"), infos = m.infos;
        const bool still = joined() && !GLDialog::active();
        std::snprintf(d, sizeof d, "INFO \"%.60s\": joined %d, asked %d time(s), %d EMOD line(s), still in play %d", sv.info, (int)ok, infos, emods, (int)still);
        check(ok && still && infos == 1 && join < info && emods == sv.hellos && (!emods || (at != std::string::npos && at > info)),
              "leg 11f: only a server that says it understands EMOD hears it", d);
        if (!quit_to_menu()) return false;
    }
    // 11g (MPR.10a): the server menu. Without the word `menu` there is no button, no key and no `/emod`; with it, one question,
    // and everything on the screen goes out as the chat command it says it is.
    for (const bool offers : {false, true}) {
        JoinMock m;
        std::atomic<bool> loggedIn{false}, deaf{false};
        m.infoReply = "INFO:rev=1:name=a:players=1:max=64:locked=0:flags=zx:motd=hi";
        m.hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, spawn); };
        m.onLine = [&](JoinMock&, eden_net::Sock& c, const std::string& l) {
            if (l.compare(0, 11, "EMOD:hello:") == 0) JoinMock::put(c, offers ? "EMOD:hello:rev=1:use=nostrips,kinds,menu" : "EMOD:hello:rev=1:use=nostrips,kinds");
            if (l.compare(0, 5, "MSG:/") != 0 || deaf) return;
            if (l == "MSG:/emod") {
                JoinMock::put(c, std::string("EMOD:menu:begin\ttitle=Castle\tlevel=1\tfrozen=0\tlogin=") + (loggedIn ? "done" : "needed"));
                JoinMock::put(c, "EMOD:menu:tab\ttitle=You");
                if (!loggedIn) JoinMock::put(c, "EMOD:menu:item\tlabel=Log in\trun=/login {PIN:pin}");
                JoinMock::put(c, "EMOD:menu:item\tlabel=Who\trun=/who");
                JoinMock::put(c, "EMOD:menu:tab\ttitle=Staff");
                JoinMock::put(c, "EMOD:menu:item\tlabel=Freeze\trun=/freeze {Player:player} {Minutes:number?} {Reason:text?}");
                JoinMock::put(c, "EMOD:menu:item\tlabel=Undo all\trun=/undoall\tflags=confirm");
                JoinMock::put(c, "EMOD:menu:item\tlabel=Ban\trun=/ban {Player:player} {Reason:text?}\tflags=confirm");
                JoinMock::put(c, "EMOD:menu:item\tlabel=Fill\trun=//set {Block:block} {Color:color?}");
                JoinMock::put(c, "EMOD:menu:item\tlabel=Turn\trun=//rotate {Degrees:90|180|270}");
                JoinMock::put(c, "EMOD:menu:item\tlabel=Home\trun=/spawn\tflags=moves");
                JoinMock::put(c, "EMOD:menu:end");
                return;
            }
            if (l == "MSG:/login 123456") loggedIn = true;
            JoinMock::put(c, "EMOD:say:reply:[Server] did " + l.substr(4, 6));
        };
        const auto count = [&m](const std::string& what) {
            const std::string s = m.sofar();
            int n = 0;
            for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + 1)) ++n;
            return n;
        };
        const auto key = [] {
            SDL_Event e{};
            e.type = SDL_EVENT_KEY_DOWN; e.key.scancode = SDL_SCANCODE_O;
            eden_native_input_handle_event(e);
            e.type = SDL_EVENT_KEY_UP;
            eden_native_input_handle_event(e);
            tick(2);
        };
        Hud* hud = World::getWorld->hud;
        const auto button = [hud] { ui_tap_rect(RectFromButton(hud->rservermenu)); tick(2); };
        const auto tapRow = [](const char* title) {
            CGRect r;
            if (!ServerMenu::rowRect(ServerMenu::rowOf(title), &r)) return false;
            ui_tap_rect(r);
            tick(2);
            return true;
        };
        const auto type = [](int i, const char* t) { if (GLW::TextField* f = ServerMenu::field(i)) f->setText(t); tick(1); };
        bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, joined);
        ok = wait(4000, [&] { return count("EMOD:hello:") == 1; }) && ok;
        wait(offers ? 4000 : 800, [] { return ServerMenu::offered(); });
        button();
        if (!offers) {
            const bool byButton = ServerMenu::isOpen();
            key();
            wait(500, [] { return false; });
            std::snprintf(d, sizeof d, "joined %d, open by button %d, by key %d, %d /emod", (int)ok, (int)byButton, (int)ServerMenu::isOpen(), count("/emod"));
            check(ok && !byButton && !ServerMenu::isOpen() && count("/emod") == 0, "leg 11g: a server that offers no menu is never asked for one", d);
            ServerMenu::close();
            if (!quit_to_menu()) return false;
            continue;
        }
        const size_t chat0 = ChatFeed::lines().size();
        const bool shown = ServerMenu::isOpen() && wait(3000, [] { return ServerMenu::rowOf("Who") >= 0; });
        std::snprintf(d, sizeof d, "joined %d, shown %d, %d /emod, %d chat lines, rows: %s", (int)ok, (int)shown, count("/emod"), (int)(ChatFeed::lines().size() - chat0),
                      ServerMenu::rowTitle(0).c_str());
        check(ok && shown && count("MSG:/emod\n") == 1 && ChatFeed::lines().size() == chat0 && ServerMenu::field(0) && ServerMenu::rowOf("Log in") < 0 &&
                  ServerMenu::rowTitle(0).find("Playing as Sam. Not logged in") == 0, "leg 11g: the button asks once, unechoed, and shows the login state and a PIN field", d);
        const Vector p0 = World::getWorld->player->pos;
        eden_native_input_handle_event([] { SDL_Event e{}; e.type = SDL_EVENT_KEY_DOWN; e.key.scancode = SDL_SCANCODE_W; return e; }());
        tick(20);
        eden_native_input_handle_event([] { SDL_Event e{}; e.type = SDL_EVENT_KEY_UP; e.key.scancode = SDL_SCANCODE_W; return e; }());
        const Vector p1 = World::getWorld->player->pos;
        check(std::fabs(p1.x - p0.x) + std::fabs(p1.z - p0.z) < 0.01f && eden_chat_open(0) == 0, "leg 11g: its keys walk nobody, and the chat doesn't open over it", "");
        // A plain button; the answer lands in the screen and in the chat.
        tapRow("Who");
        const bool said = wait(3000, [] { return ServerMenu::replies() == "did /who\n"; });
        check(said && count("MSG:/who\n") == 1 && ServerMenu::isOpen() && ChatFeed::lines().back().text == "-> did /who", "leg 11g: a button sends its command and shows the answer", ServerMenu::replies().c_str());
        // The PIN: masked, sent, gone, and the menu asked for again.
        type(0, "123456");
        const std::string stars = ServerMenu::field(0) ? ServerMenu::field(0)->shownText() : "";
        ui_tap_rect(ServerMenu::controlRect("pin"));
        const bool in = wait(3000, [] { return ServerMenu::rowTitle(0).find("Logged in as Sam. You are a moderator.") == 0; });
        bool leaked = false;
        for (const Console::Line& l : ChatFeed::lines()) leaked = leaked || l.text.find("123456") != std::string::npos;
        for (size_t i = 0; i < ChatFeed::historyCount(); ++i) leaked = leaked || ChatFeed::historyGet(i).find("123456") != std::string::npos;
        std::snprintf(d, sizeof d, "field shows %s, in %d, %d /emod, leaked %d", stars.c_str(), (int)in, count("MSG:/emod\n"), (int)leaked);
        check(stars == "******" && in && !ServerMenu::field(0) && count("MSG:/login 123456\n") == 1 && count("MSG:/emod\n") == 2 && !leaked,
              "leg 11g: logging in masks the PIN, keeps it nowhere and asks for the menu again", d);
        // A form.
        ui_tap_rect(ServerMenu::tabRect(1));
        tick(2);
        tapRow("Freeze");
        const bool empty = ServerMenu::onForm() && !ServerMenu::sendEnabled();
        // A player who is not in sight is typed on the picker's page.
        tapRow("Player");
        const bool page = ServerMenu::picking();
        type(0, "Bob");
        ui_tap_rect(ServerMenu::controlRect("use"));
        tick(2);
        check(page && ServerMenu::onForm(), "leg 11g: the player field opens a page, and a typed name comes back to the form", "");
        type(2, "being rude");
        const std::string says = ServerMenu::shownCommand();
        ui_tap_rect(ServerMenu::controlRect("send"));
        const bool froze = wait(3000, [&] { return count("MSG:/freeze Bob being rude\n") == 1; });
        std::snprintf(d, sizeof d, "empty %d, says '%s', sent %d", (int)empty, says.c_str(), (int)froze);
        check(empty && says == "/freeze Bob being rude" && froze && ServerMenu::onForm(), "leg 11g: a form sends the command it shows, and only once it is filled in", d);
        eden_menu_back();
        const bool list = ServerMenu::isOpen() && !ServerMenu::onForm() && ServerMenu::tab() == 1;
        tapRow("Undo all");
        const bool asks = GLDialog::active() && count("/undoall") == 0;
        eden_menu_back();   // Cancel
        tick(2);
        const bool kept0 = !GLDialog::active() && ServerMenu::isOpen() && count("/undoall") == 0;
        tapRow("Undo all");
        CGRect yes;
        if (GLDialog::buttonRect(0, &yes)) ui_tap_rect(yes);
        const bool once = wait(3000, [&] { return count("MSG:/undoall\n") == 1; });
        check(list && asks && kept0 && once, "leg 11g: Back returns to the tab; what the server wants confirmed is asked about first", "");
        // The other pickers: a player in sight, the block and colour in hand or not, a choice.
        const double at[6] = {0, 0, 0, 0, 0, 0};
        MpWorld::peerSeen("Kim", 0, 0, at);
        tapRow("Ban");
        tapRow("Player");
        tapRow("Kim");
        const std::string ban = ServerMenu::shownCommand();
        ui_tap_rect(ServerMenu::controlRect("send"));
        tick(2);
        const std::string body = GLDialog::active() && GLDialog::bodyText() ? GLDialog::bodyText() : "";
        const bool held = count("/ban") == 0;
        if (GLDialog::buttonRect(0, &yes)) ui_tap_rect(yes);
        const bool banned = wait(3000, [&] { return count("MSG:/ban Kim\n") == 1; });
        std::snprintf(d, sizeof d, "says '%s', asked '%s', sent %d", ban.c_str(), body.c_str(), (int)banned);
        check(ban == "/ban Kim" && body == "Player: Kim. Sends: /ban Kim" && held && banned, "leg 11g: a seen player is picked, and the ban names them before it goes", d);
        eden_menu_back();
        tapRow("Fill");
        tapRow("Block");
        tapRow("Air");
        tapRow("Color");
        tapRow("White");
        const std::string fill = ServerMenu::shownCommand();
        tapRow("Color");
        tapRow("Leave empty");
        const std::string bare = ServerMenu::shownCommand();
        eden_menu_back();
        tapRow("Turn");
        tapRow("Degrees");
        tapRow("180");
        const std::string turn = ServerMenu::shownCommand();
        eden_menu_back();
        std::snprintf(d, sizeof d, "'%s' '%s' '%s'", fill.c_str(), bare.c_str(), turn.c_str());
        check(fill == "//set 0 9" && bare == "//set 0" && turn == "//rotate 180", "leg 11g: block, colour and choice pages send ids and words", d);
        // A menu that is late, then one that moves the player closes.
        key();
        const bool shut = !ServerMenu::isOpen();
        deaf = true;
        ServerMenu::answerMs = 300;
        key();
        wait(2000, [] { return !ServerMenu::notice().empty(); });
        const bool kept = ServerMenu::rowOf("Home") >= 0 && ServerMenu::notice().find("may be old") != std::string::npos;
        ServerMenu::answerMs = 3000;
        deaf = false;
        tapRow("Home");
        const bool went = wait(2000, [&] { return count("MSG:/spawn\n") == 1; });
        check(shut && kept && went && !ServerMenu::isOpen(), "leg 11g: the key opens and closes it; unanswered it keeps the last menu; a move closes it", "");
        // Typed in the chat; and the end of the session takes it down.
        const int asked = count("MSG:/emod\n");
        eden_chat_open(0);
        World::getWorld->menu->console->setInput("/emod ");
        World::getWorld->menu->console->submit();
        const bool typed = ServerMenu::isOpen() && !World::getWorld->menu->showconsole && wait(2000, [&] { return count("MSG:/emod\n") == asked + 1; });
        tapRow("Undo all");   // a question left up when the server goes
        m.stop = true;
        const bool lost = wait(5000, [] { return GLDialog::active() && !ServerMenu::isOpen(); });
        tick(5);
        check(typed && lost && GLDialog::active() && !ServerMenu::isOpen(), "leg 11g: /emod typed in the chat opens it; losing the server closes it", "");
        CGRect r;
        if (GLDialog::buttonRect(1, &r)) ui_tap_rect(r);
        if (!wait(5000, [] { return game_mode() == 0; })) return false;
        tick(5);
    }
    // 11b: CAPS:region a second and a half after the welcome (one lost packet).
    {
        JoinMock m;
        m.hello = [&](JoinMock&, eden_net::Sock& c) {
            JoinMock::put(c, welcome);
            SDL_Delay(1500);
            JoinMock::put(c, "CAPS:region");
            JoinMock::put(c, spawn);
        };
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(15000, joined);
        wait(3000, [&] { return m.regions > 0; });
        std::snprintf(d, sizeof d, "joined %d, %d REGIONs", (int)ok, m.regions.load());
        check(ok && m.regions > 0, "leg 11b: a late CAPS:region still gets the world asked for", d);
        if (!quit_to_menu()) return false;
    }
    // 11c: a SPAWN that arrives while the world loads.
    {
        JoinMock m;
        m.hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, spawn); };
        m.onLine = [](JoinMock&, eden_net::Sock& c, const std::string& l) {
            if (l == "(cue)") JoinMock::put(c, "SPAWN:66036.50:34.00:65536.50");
        };
        bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "");
        const bool loading = wait(10000, [] { return World::getWorld->doneLoading == 1; });
        m.cue = true;
        SDL_Delay(100);   // the line is in our queue before the next frame looks
        ok = ok && wait(10000, joined);
        tick(30);
        const Vector p = World::getWorld->player->pos;
        std::snprintf(d, sizeof d, "caught the load %d, joined %d, at (%.2f, %.2f, %.2f)", (int)loading, (int)ok, p.x, p.y, p.z);
        check(loading && ok && std::fabs(p.x - 66036.5f) < 0.1f, "leg 11c: a SPAWN during the load is obeyed after it", d);
        if (!quit_to_menu()) return false;
    }
    // 11d: the server goes away while the first reply is awaited, while the world loads, and in play; Reconnect, Exit
    // and Cancel each leave nothing behind.
    auto press = [](int j) {
        CGRect r;
        if (!GLDialog::active() || !GLDialog::buttonRect(j, &r)) return false;
        ui_tap_rect(r);
        tick(3);
        return !GLDialog::active();
    };
    auto nothingLeft = [&] {
        tick(5);
        return !MpWorld::active() && !MpWorld::link() && !GLDialog::active() && game_mode() == 0 && MpWorld::heldBytes() == 0 &&
               MpWorld::overlayCells() == 0 && MpWorld::peerCount() == 0;
    };
    const auto hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, spawn); };
    EdenMpJoinState js;
    auto stage = [&] { return eden_mp_join_state(&js); };
    {
        JoinMock m;
        m.hello = hello;
        m.mute = true;   // no REGION is answered
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, [&] { return MpWorld::active(); });
        m.stop = true;
        const bool said = wait(5000, [] { return GLDialog::active(); });   // the server list's: Retry, Back
        stage();
        std::snprintf(d, sizeof d, "syncing %d, dialog %d: %s", (int)ok, (int)said, js.text);
        check(ok && said && js.err == EDEN_MP_ERR_LOST && press(1) && nothingLeft(), "leg 11d: a server lost while syncing ends the join cleanly", d);
    }
    {
        JoinMock m;
        m.hello = hello;
        m.mute = true;
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, [&] { return MpWorld::active(); });
        eden_mp_join_cancel();
        check(ok && stage() == EDEN_MP_JOIN_IDLE && nothingLeft(), "leg 11d: Cancel while syncing leaves nothing behind", "");
    }
    {
        bool ok, dialog, rejoined;
        {
            JoinMock m;
            m.hello = hello;
            ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, [] { return World::getWorld->doneLoading == 1; });
            m.stop = true;
            SDL_Delay(150);   // lost in the middle of the load
            dialog = wait(10000, [] { return GLDialog::active(); }) && game_mode() == 1;
        }
        check(ok && dialog && press(1) && wait(5000, nothingLeft), "leg 11d: lost during the load, it says so once in, and Exit leaves", "");
        JoinMock m;
        m.accepts = 2;
        m.hello = hello;
        ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, joined);
        MpWorld::enqueueAction("server", 65540, 50, 65540, 0, TYPE_BRICK);
        MpWorld::enqueueAction("server", 65544, 50, 65540, 0, TYPE_BRICK);
        tick(5);
        m.hang = true;
        dialog = wait(5000, [] { return GLDialog::active(); });
        const bool pressed = press(0);
        rejoined = wait(10000, [&] { return m.joins == 2 && joined(); });
        const int left = World::getWorld->terrain->getLand(65540, 65540, 50);
        std::snprintf(d, sizeof d, "joined %d, dialog %d, Reconnect %d, back in play %d; a block only the first session had: %d", (int)ok, (int)dialog,
                      (int)pressed, (int)rejoined, left);
        check(ok && dialog && pressed && rejoined && left == TYPE_NONE, "leg 11d: lost in play, Reconnect starts a fresh session", d);   // the first one's world is gone
        if (!quit_to_menu()) return false;
        check(nothingLeft(), "leg 11d: ... and leaving that one leaves nothing behind", "");
    }
    return true;
}
// ---- leg 12 (MPR.5): a server that means harm, through the real join ------------------------------------
// One line of the protocol with hostile fields. Mostly well-formed: junk is dropped by the parser and tests little.
std::string mp_hostile_line(uint32_t& seed) {
    auto rnd = [&seed](int n) { seed = seed * 1664525u + 1013904223u; return (int)((seed >> 8) % (uint32_t)n); };
    auto pick = [&](std::initializer_list<const char*> v) { return std::string(*(v.begin() + rnd((int)v.size()))); };
    auto xz = [&] { return rnd(40) ? std::to_string(65536 - 40 + rnd(80)) : pick({"-1", "16777215", "2147483647", "-2147483647", "524287", "524288"}); };
    auto y = [&] { return rnd(40) ? std::to_string(20 + rnd(40)) : pick({"-1", "0", "255", "256", "2147483647"}); };
    auto num = [&] { return rnd(8) ? std::to_string(65500 + rnd(80)) : pick({"1e300", "-3e38", "nan", "1e7", "-1e7", "0", "x", ""}); };
    const std::string who = pick({"server", "Eve", "Sam", "Bob (T3)", "", "a\x1b[2J", "\xff\xfe"});
    std::string l;
    switch (rnd(9)) {
        case 0: case 1: case 2:
            l = "ACTION:" + who + ":" + std::to_string(rnd(300) - 20) + ":" + xz() + ":" + y() + ":" + xz() + ":" + std::to_string(rnd(5));
            return rnd(12) ? l + ":" + std::to_string(rnd(135) - 3) : l;
        case 3:
            l = "SIGNP:server:" + xz() + ":" + y() + ":" + xz();
            for (int k = 0; k < 3; ++k) l += ":" + (rnd(6) ? std::to_string(rnd(7)) : pick({"-2147483647", "2147483647", "99"}));
            return l + ":" + (rnd(5) ? std::string((size_t)rnd(300), (char)(33 + rnd(200))) : "");
        case 4: {
            std::vector<eden_net::SnapzRec> r((size_t)rnd(60));
            for (auto& c : r) c = {std::atoi(xz().c_str()), std::atoi(y().c_str()), std::atoi(xz().c_str()), rnd(5) - 1, rnd(140) - 5};
            return eden_net::encodeSnapzLine(r.data(), r.size());
        }
        case 5:
            l = pick({"POS", "VEL", "POSVEL"});
            l += ":" + who + std::to_string(rnd(90)) + ":" + std::to_string(rnd(400) - 100);
            for (int k = l.compare(0, 6, "POSVEL") ? 3 : 6; k-- > 0;) l += ":" + num();
            return l;
        case 6: return "[" + who + " (T" + std::to_string(rnd(400)) + ")] " + std::string((size_t)rnd(rnd(20) ? 80 : 8000), (char)(1 + rnd(254)));
        case 7: return "[Server] " + pick({"Eve has left.", " has left.", "The name Sam is already in use; you are .", "\x1b]0;x\x07", "Welcome, x! (Character Type: "});
        default:
            if (rnd(60)) return pick({"PONG", "CAPS:region", "CAPS:", ":", "ACTION:::::::::", "SIGNP:", "POS:", "PVPMODE:1", "[", "[Server]", "INFO:x", "EMOD:hello:rev=1:use=x", "EMOD:", "EMOD:menu:x"});
            return "SPAWN:" + num() + ":" + num() + ":" + num();
    }
}

bool mp_leg12() {
    char d[256];
    auto joined = [] { return game_mode() == 1 && MpWorld::active() && World::getWorld->doneLoading == 0; };
    auto wait = [](int ms, const std::function<bool()>& ok) {
        const Uint64 t0 = SDL_GetTicks();
        while (!ok() && SDL_GetTicks() - t0 < (Uint64)ms) tick(1);
        return ok();
    };
    auto sane = [](const Vector& p) { return std::fabs(p.x) < 3e7f && std::fabs(p.y) < 3e7f && std::fabs(p.z) < 3e7f; };   // false for NaN
    const std::string welcome = "[Server] Welcome, Sam! (Character Type: 3)";

    // 12a: a spawn nowhere, then peers nowhere.
    {
        JoinMock m;
        m.hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, "SPAWN:1e300:-1e300:1e39"); };
        m.onLine = [](JoinMock&, eden_net::Sock& c, const std::string& l) {
            if (l != "(cue)") return;
            JoinMock::put(c, "SPAWN:3e38:34:65536");
            for (const char* v : {"1e300", "-1e39", "3e38"}) JoinMock::put(c, std::string("POSVEL:E") + v + ":1:" + v + ":40:65536:" + v + ":0:0");
            JoinMock::put(c, "POSVEL:Eve:1:65540:34:65540:0:0:0");
            JoinMock::put(c, "VEL:Eve:1:1e300:1e300:-1e300");
        };
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, joined);
        const Vector p0 = World::getWorld->player->pos;
        m.cue = true;
        wait(3000, [] { return MpWorld::peerCount() > 0; });
        tick(60);
        bool peers = MpWorld::peerCount() > 0;
        MpWorld::PeerView v;
        for (int i = 0; MpWorld::peerView(i, &v); ++i) peers = peers && sane(MakeVector(v.x, v.y, v.z)) && sane(MakeVector(v.tx, v.ty, v.tz));
        const Vector p1 = World::getWorld->player->pos;
        std::snprintf(d, sizeof d, "joined %d at (%g, %g, %g), now (%g, %g, %g), %d peers sane %d", (int)ok, p0.x, p0.y, p0.z, p1.x, p1.y, p1.z,
                      MpWorld::peerCount(), (int)peers);
        check(ok && sane(p0) && sane(p1) && std::fabs(p1.x - 65536.5f) < 64.0f && peers, "leg 12a: a place out of any world moves nobody there", d);
        if (!quit_to_menu()) return false;
    }
    // 12b: lines made to break the screen: the feed stays in its box, the scrollback holds clean text.
    {
        JoinMock m;
        m.hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, "SPAWN:65536.50:34.00:65536.50"); };
        m.onLine = [](JoinMock&, eden_net::Sock& c, const std::string& l) {
            if (l != "(cue)") return;
            JoinMock::put(c, "[Eve (T1)] " + std::string(7000, 'W'));
            std::string words;
            while (words.size() < 7000) words += "word ";
            JoinMock::put(c, "[Server] " + words);
            JoinMock::put(c, "[Eve (T1)] \x1b[31mred\r\xff\xc3");
        };
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(10000, joined);
        ChatFeed::reset();
        m.cue = true;
        wait(3000, [] { return ChatFeed::lines().size() >= 3; });
        tick(3);
        bool clean = ChatFeed::lines().size() == 3;
        size_t longest = 0;
        for (const auto& l : ChatFeed::lines()) {
            longest = std::max(longest, l.text.size());
            for (unsigned char c : l.text) clean = clean && c >= 0x20 && c < 0x7f;
        }
        const CGRect r = ChatFeed::feedRect();
        std::snprintf(d, sizeof d, "joined %d, longest line %zu, clean %d, feed %.0f x %.0f from y %.0f on a %.0f x %.0f screen", (int)ok, longest, (int)clean,
                      r.size.width, r.size.height, r.origin.y, SCREEN_WIDTH, SCREEN_HEIGHT);
        check(ok && clean && longest < 2200 && r.size.height > 0 && r.origin.y >= SCREEN_HEIGHT * 0.25f, "leg 12b: hostile chat stays readable and in the feed's corner", d);
        if (!quit_to_menu()) return false;
    }
    // 12c: edits far away, each in a column of its own: the overlay's cap holds without a snapshot to enforce it.
    {
        const size_t cap0 = MpWorld::overlayCapBytes;
        MpWorld::overlayCapBytes = size_t(1) << 20;
        MpWorld::beginSession("hostile", 1, "hostile");
        for (int i = 0; i < 60000; ++i) MpWorld::applyAction("server", 100000 + (i % 300) * 16, 40, 100000 + (i / 300) * 16, 0, TYPE_BRICK);
        const size_t b = MpWorld::overlayBytes();
        std::snprintf(d, sizeof d, "%zu bytes, cap %zu", b, MpWorld::overlayCapBytes);
        check(b < (size_t(2) << 20), "leg 12c: far edits can't outgrow the overlay's cap", d);
        MpWorld::endSession();
        MpWorld::overlayCapBytes = cap0;
    }
    // 12d: everything at once, seeded, for the sanitizers (gates.sh runs this leg under ASan, UBSan and TSan).
    {
        const int kLines = 12000;
        JoinMock m;
        m.hello = [&](JoinMock&, eden_net::Sock& c) { JoinMock::put(c, welcome); JoinMock::put(c, "CAPS:region"); JoinMock::put(c, "SPAWN:65536.50:34.00:65536.50"); };
        m.onLine = [&](JoinMock& me, eden_net::Sock& c, const std::string& l) {
            if (l != "(cue)") return;
            uint32_t seed = 20271227;
            for (int i = 0; i < kLines && !me.stop; ++i) {
                JoinMock::put(c, mp_hostile_line(seed));
                if (i % 40 == 39) SDL_Delay(5);
            }
            JoinMock::put(c, "[Eve (T1)] the end");
        };
        const bool ok = m.start() && eden_mp_join("127.0.0.1", m.port, "Sam", 3, "") && wait(20000, joined);
        m.cue = true;
        const bool end = wait(120000, [] { return !ChatFeed::lines().empty() && ChatFeed::lines().back().text == "Eve: the end"; });
        tick(240);   // fires and fuses burn out
        EdenMpJoinState js;
        eden_mp_join_state(&js);
        const bool still = joined() && js.stage == EDEN_MP_JOIN_PLAYING;   // a lost link leaves the world up behind a dialog
        const Vector p = World::getWorld->player->pos;
        const MpWorld::WindowState w = MpWorld::windowState();
        std::snprintf(d, sizeof d, "joined %d, reached the end %d, still in play %d at (%g, %g, %g), %d peers, %d dropped, gblock mismatch %d", (int)ok, (int)end,
                      (int)still, p.x, p.y, p.z, MpWorld::peerCount(), MpWorld::droppedRecords(), w.gblockMismatch);
        check(ok && end && still && sane(p) && w.gblockMismatch == 0 && MpWorld::peerCount() <= MpWorld::MAX_PEERS, "leg 12d: 12,000 hostile lines leave a session standing", d);
        if (!quit_to_menu()) return false;
    }
    return true;
}
// ---- --mp-legs=bench (MPR.6): what a session costs, timed, nothing asserted ------------------------------
struct BenchTimes {
    std::vector<double> ms;
    void add(double v) { ms.push_back(v); }
    std::string str() {
        std::sort(ms.begin(), ms.end());
        double sum = 0;
        for (double v : ms) sum += v;
        const size_t n = ms.size();
        char b[128];
        std::snprintf(b, sizeof b, "mean=%.3f p95=%.3f max=%.3f ms n=%zu", n ? sum / n : 0.0, n ? ms[n * 95 / 100] : 0.0, n ? ms[n - 1] : 0.0, n);
        return b;
    }
};
double bench_ms() { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }
template <class F> double bench_time(F f) { const double t = bench_ms(); f(); return bench_ms() - t; }
double bench_heap() { double v = 0; const char* p = std::strstr(eden_debug_heap(), "\"heapSize\":"); if (p) v = std::atof(p + 11); return v / 1048576.0; }

int mp_bench(const MpReplayData& rep) {
    if (!mp_replay_open(rep, rep.spawn)) return 1;
    tick(120);
    auto say = [](const char* what, const std::string& v) { std::printf("[eden-mp-replay] mp.bench %-34s %s\n", what, v.c_str()); std::fflush(stdout); };
    auto frames = [](int n) { BenchTimes b; for (int i = 0; i < n; ++i) b.add(bench_time([] { tick(1); })); return b.str(); };
    int64_t (*clock0)() = MpWorld::clockMs;
    MpWorld::clockMs = mp_fake_clock;
    g_mpFakeMs = 9000000;
    ReplayLink* L = new ReplayLink;
    MpWorld::setLink(L);
    MpWorld::startRegions(true);
    tick(1200);   // three unanswered asks, then quiet
    Player* pl = World::getWorld->player;
    WorldTrailer* tr = World::getWorld->fm->trailer();
    say("frame idle", frames(600));

    // Peers walking in circles in front of the camera, 4 reports a second each.
    for (int n : {16, 64}) {
        Vector eye, at;
        World::getWorld->cam->viewPoints(&eye, &at);
        const float yaw = std::atan2(at.z - eye.z, at.x - eye.x);
        BenchTimes upd, tags;
        for (int f = 0; f < 600; ++f) {
            for (int i = f % 15; i < n; i += 15) {
                const float dist = 20.0f + 4.0f * i, a = yaw + ((i * 7) % 11 - 5) * 0.06f, ph = f / 60.0f + i;
                const double v[6] = {pl->pos.x + dist * std::cos(a) + 5 * std::cos(ph), pl->pos.y, pl->pos.z + dist * std::sin(a) + 5 * std::sin(ph),
                                     -5 * std::sin(ph), 0, 5 * std::cos(ph)};
                MpWorld::peerSeen(("Player" + std::to_string(i)).c_str(), i % 11, 2, v);
            }
            g_mpFakeMs += 17;
            upd.add(bench_time([] { MpWorld::peersUpdate(1.0f / 60.0f); }));
            tags.add(bench_time([] { MpWorld::renderPeerTags(); }));
        }
        say((std::to_string(n) + " peers: update").c_str(), upd.str());
        say((std::to_string(n) + " peers: tags").c_str(), tags.str());
        MpWorld::peersClear();
    }

    // Signs: a town of them round the player, the rest far away, as a big server's.
    for (int n : {1000, 20000}) {
        const int bx = (int)pl->pos.x + 2000, bz = (int)pl->pos.z;
        const double add = bench_time([&] {
            for (int i = 0; i < n; ++i) MpWorld::applySign(bx + i % 200, 33 + i / 40000, bz + i / 200, i % 6, 1, 0, "A sign");
        });
        BenchTimes r, same, gone;
        for (int f = 0; f < 300; ++f) r.add(bench_time([] { SignRenderer::render(); }));
        for (int i = 0; i < 50; ++i) same.add(bench_time([&] { MpWorld::applySign(bx + i, 33, bz, i % 6, 1, 0, "Another"); }));
        for (int i = 0; i < 50; ++i) gone.add(bench_time([&] { MpWorld::applySign(bx + i, 33, bz, i % 6, 1, 0, ""); }));
        char b[96];
        std::snprintf(b, sizeof b, "%.1f ms for %zu", add, tr->signCount());
        say((std::to_string(n) + " signs: arrive").c_str(), b);
        say((std::to_string(n) + " signs: render").c_str(), r.str());
        say((std::to_string(n) + " signs: one edited").c_str(), same.str());
        say((std::to_string(n) + " signs: one removed").c_str(), gone.str());
        tr->clear();
    }

    // The same, all in sight: standing signs on the grass, each with a text of its own (the cache holds 256).
    for (int n : {200, 1000}) {
        const int side = (int)std::sqrt((double)n), bx = (int)pl->pos.x - side / 2, bz = (int)pl->pos.z - side / 2;
        for (int i = 0; i < n; ++i) MpWorld::applySign(bx + i % side, 32, bz + i / side, 3, 1, 0, ("Sign number " + std::to_string(i)).c_str());
        BenchTimes build, r;
        for (int f = 0; f < 80; ++f) build.add(bench_time([] { SignRenderer::render(); }));
        for (int f = 0; f < 200; ++f) r.add(bench_time([] { SignRenderer::render(); }));
        const SignRenderer::Stats st = SignRenderer::stats();
        char b[96];
        std::snprintf(b, sizeof b, " drawn=%d with text=%d", st.drawn, st.withText);
        say((std::to_string(n) + " signs in sight: first 80 frames").c_str(), build.str());
        say((std::to_string(n) + " signs in sight: then").c_str(), r.str() + b);
        tr->clear();
        SignRenderer::releaseTextures();
    }

    // Chat: a full scrollback, a line a frame in the feed, then the open panel.
    {
        BenchTimes feed, panel, panelBusy;
        for (int i = 0; i < 200; ++i) ChatFeed::addWire(false, "Player" + std::to_string(i % 9), "a line of chat that is long enough to wrap once on a phone, number " + std::to_string(i));
        for (int i = 0; i < 60; ++i) {
            ChatFeed::addWire(false, "Eve", "busy line " + std::to_string(i));
            feed.add(bench_time([] { ChatFeed::renderHud(false); }));
        }
        say("chat: feed, a new line a frame", feed.str());
        eden_chat_open(0);
        tick(30);
        for (int i = 0; i < 120; ++i) panel.add(bench_time([] { tick(1); }));
        for (int i = 0; i < 120; ++i) { if (i % 6 == 0) ChatFeed::addWire(false, "Eve", "panel line " + std::to_string(i)); panelBusy.add(bench_time([] { tick(1); })); }
        say("chat: frame, panel open", panel.str());
        say("chat: frame, panel, 10 lines/s", panelBusy.str());
        World::getWorld->menu->console->close();
        tick(10);
    }
    MpWorld::dropLink();
    delete L;
    if (!quit_to_menu()) return 1;

    // A dense place: 614,400 records, asked for at the join and again when the player comes back to the point.
    {
        const int P = 65536, H = 80;
        std::vector<std::vector<eden_net::SnapzRec> > reply(1);
        for (int cx = (P - H) >> 4; cx < (P + H) >> 4; ++cx)
            for (int cz = (P - H) >> 4; cz < (P + H) >> 4; ++cz)
                for (int x = cx * 16; x < cx * 16 + 16; ++x)
                    for (int z = cz * 16; z < cz * 16 + 16; ++z)
                        for (int y = 33; y < 45; ++y)
                            for (int k = 0; k < 2; ++k) {
                                if (reply.back().size() == 3000) reply.emplace_back();
                                reply.back().push_back(k ? eden_net::SnapzRec{x, y, z, 3, (x * 7 + z * 3 + y) % 54 + 1}
                                                         : eden_net::SnapzRec{x, y, z, 0, (x + z + y) % 3 ? TYPE_BRICK : TYPE_STONE});
                            }
        L = new ReplayLink;
        L->answers[std::make_pair(P, P)] = reply;
        L->joinFlow = true;
        const double h0 = bench_heap();
        double peak = h0;
        MpWorld::beginSession("replay", 0, "Bench");
        MpWorld::setSpawn(P + 0.5f, 60.0f, P + 0.5f);
        MpWorld::setLink(L);
        MpWorld::startRegions(true);
        BenchTimes join, again;
        for (int i = 0; i < 20000 && L->joinFlow; ++i) { join.add(bench_time([] { tick(1); })); peak = std::max(peak, bench_heap()); }
        char b[128];
        std::snprintf(b, sizeof b, " heap +%.1f MB at the peak", peak - h0);
        say("dense: join sync frames", join.str() + b);
        tick_until([] { return game_mode() == 1; }, 60000, "the dense world");
        tick(300);
        for (int round = 0; round < 3; ++round) {
            const double h1 = bench_heap();
            again = BenchTimes();
            peak = h1;
            MpWorld::resetStats();
            MpWorld::reaskRegion();
            for (int i = 0; i < 20000 && !MpWorld::stats().reconciles; ++i) { again.add(bench_time([] { tick(1); })); peak = std::max(peak, bench_heap()); }
            const MpWorld::Stats s = MpWorld::stats();
            std::snprintf(b, sizeof b, " heap +%.1f MB, %d cells written, worst apply %.2f ms", peak - h1, s.residentWrites, s.worstFrameMs);
            say("dense: the same reply again", again.str() + b);
            tick(120);
        }
        if (!quit_to_menu()) return 1;
        delete L;
    }
    MpWorld::clockMs = clock0;
    return 0;
}
}  // namespace

int run_mp_replay() {
    g_selftestTag = "eden-mp-replay";
    if (!mutation_known("eden-mp-replay", "--mp-mutate", g_opt.mpMutate, {"noevictcommit", "nolandhook", "noreconcile", "echo", "allow80", "nopair", "count80", "loneportal",
                         "quietend", "stripanswer", "signslost", "staleedit", "rawwire", "blindhello", "blindmenu"})) return 2;
    MpWorld::testNoEvictCommit = g_opt.mpMutate == "noevictcommit";
    MpWorld::testNoLandHook = g_opt.mpMutate == "nolandhook";
    MpWorld::testNoReconcile = g_opt.mpMutate == "noreconcile";
    MpWorld::testEcho = g_opt.mpMutate == "echo";   // MP.4: fails leg 6
    MpWorld::testQuietEnds = g_opt.mpMutate == "quietend";       // MPR.1: these three fail leg 9
    MpWorld::testAnyAnswer = g_opt.mpMutate == "stripanswer";
    MpWorld::testNoPark = g_opt.mpMutate == "signslost";
    MpWorld::testStaleEdit = g_opt.mpMutate == "staleedit";      // MPR.4: fails leg 10a
    eden_net::g_testRawWire = g_opt.mpMutate == "rawwire";       // MPR.5: fails leg 12
    eden_net::g_testBlindHello = g_opt.mpMutate == "blindhello"; // MPR.8: fails leg 11f
    eden_net::g_testBlindMenu = g_opt.mpMutate == "blindmenu";   // MPR.10a: fails leg 11g
    MpWorld::testAllow80 = g_opt.mpMutate == "allow80";   // FIX.1: fails leg 6h
    ::g_test_no_cell_pair = g_opt.mpMutate == "nopair";      // FIX.1: fails leg 6h
    ::g_test_count80 = g_opt.mpMutate == "count80";          // FIX.1: fails leg 6h (the fill guard keeps the heap)
    ::g_test_lone_portal = g_opt.mpMutate == "loneportal";   // FIX.1: fails leg 6h
    if (g_opt.mpOverlayMb > 0) MpWorld::overlayCapBytes = (size_t)g_opt.mpOverlayMb << 20;
    MpReplayData rep;
    if (!mp_replay_load(g_opt.mpReplay, rep)) return 1;
    std::string ex = g_opt.mpReplay;
    if (ex.size() > 6 && ex.compare(ex.size() - 6, 6, ".lines") == 0) ex.resize(ex.size() - 6);
    ex += ".expect";
    std::map<std::string, std::string> want;
    if (FILE* f = std::fopen(ex.c_str(), "rb")) {
        char b[512];
        while (std::fgets(b, sizeof b, f)) {
            std::string l(b);
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            const size_t eq = l.find('=');
            if (!l.empty() && l[0] != '#' && eq != std::string::npos) want[l.substr(0, eq)] = l.substr(eq + 1);
        }
        std::fclose(f);
    } else {
        std::fprintf(stderr, "[eden-mp-replay] no %s (port/tools/mp-replay.py expect --write)\n", ex.c_str());
        return 1;
    }
    size_t snapz = 0;
    for (const auto& e : rep.world) snapz += e.kind == eden_net::MpWorldEvent::Snapz ? e.recs.size() : 0;
    std::printf("[eden-mp-replay] %s: %d lines, %zu world events, %zu SNAPZ records, spawn %.2f %.2f %.2f\n",
                g_opt.mpReplay.c_str(), rep.lines, rep.world.size(), snapz, rep.spawn[0], rep.spawn[1], rep.spawn[2]);
    g_app->setFixedEtime(1.0f / 60.0f);
    g_autosave_seconds = 0;
    char d[320];
    auto hex = [](uint64_t h) { char b[24]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)h); return std::string(b); };
    auto report_ws = [&](const char* leg, const MpWorld::WindowState& ws) {
        std::printf("[eden-mp-replay] mp.replay leg=%s hash=%s cells=%d ox=%d oz=%d side=%d missing=%d gblock=%d "
                    "overlay=%zu cells/%zu cols/%zu B dropped=%d\n", leg, hex(ws.hash).c_str(), ws.cells, ws.ox, ws.oz,
                    ws.side, ws.missing, ws.gblockMismatch, MpWorld::overlayCells(), MpWorld::overlayColumns(),
                    MpWorld::overlayBytes(), MpWorld::droppedRecords());
        std::fflush(stdout);
    };
    auto settle = [&]() {   // until the window around the player is resident (a teleport's bulk reload)
        for (int i = 0; i < 1200 && MpWorld::windowState().missing; ++i) tick(1);
        tick(g_opt.frames);
    };
    const std::set<std::string> docs0 = mp_docs_listing();
    if (g_opt.mpLegs == "join") {   // legs 11 and 12 alone: a socket, both threads and the load, for the sanitizer jobs
        const bool ok = mp_leg11() && mp_leg12();
        std::printf("[eden-mp-replay] %s (%d failure(s)) [legs 11, 12]\n", ok && !g_selftestFailures ? "ALL PASS" : "FAILURES", g_selftestFailures);
        return ok && !g_selftestFailures ? 0 : 1;
    }

    if (g_opt.mpLegs == "bench") return mp_bench(rep);

    // ---- leg 1: the join burst lands as flat + overlay -----------------------------------------
    if (!mp_replay_open(rep, rep.spawn)) return 1;
    settle();
    const MpWorld::WindowState w1 = MpWorld::windowState();
    report_ws("1", w1);
    std::snprintf(d, sizeof d, "hash %s cells %d window (%d,%d) side %d; expect %s cells %s window (%s,%s)",
                  hex(w1.hash).c_str(), w1.cells, w1.ox, w1.oz, w1.side, want["spawn.hash"].c_str(),
                  want["spawn.cells"].c_str(), want["spawn.ox"].c_str(), want["spawn.oz"].c_str());
    check(w1.missing == 0 && w1.gblockMismatch == 0, "leg 1: the whole window is resident and blockarray agrees", d);
    check(hex(w1.hash) == want["spawn.hash"] && std::to_string(w1.cells) == want["spawn.cells"] &&
          std::to_string(w1.ox) == want["spawn.ox"] && std::to_string(w1.oz) == want["spawn.oz"] && w1.side == 18,
          "leg 1: the window equals mp-replay.py's flat + replay", d);
    check(w1.cells > 0, "leg 1: the replay has edits in the window", d);

    // ---- the E11 gates, while in the session ---------------------------------------------------
    {
        Terrain* t = World::getWorld->terrain;
        std::snprintf(d, sizeof d, "height %d radius %d seed %d creatures %d gold %d world_name %s", T_HEIGHT, T_RADIUS,
                      t->level_seed, (int)CREATURES_ON, World::getWorld->hud->goldencubes, t->world_name.c_str());
        check(MpWorld::active() && T_HEIGHT == 256 && T_RADIUS <= 9 && t->level_seed == 0 && !CREATURES_ON &&
              World::getWorld->hud->goldencubes == 0, "gates: 256z, radius <= 9, seed 0, no creatures, no gold", d);
        // FIX.8: no creature slot is alive in a session (they are never drawn), and a pick can't land on one.
        const Vector pp = World::getWorld->player->pos;
        int picked = -1;
        for (int y = 0; y < T_HEIGHT && picked == -1; ++y) picked = PointTestModels(pp.x, (float)y, pp.z);
        std::snprintf(d, sizeof d, "alive creatures %d, pick at the player's column -> %d", CountActiveCreatures(), picked);
        check(CountActiveCreatures() == 0 && picked == -1, "gates: no hidden creature is alive or pickable", d);
        const int rc = CmdScript::runLine("set 0 0 0 stone", 0, 40, 0, CmdScript::SRC_HARNESS, nullptr, nullptr);
        const int rc2 = CmdScript::runLine("tp 0 5 0", 0, 40, 0, CmdScript::SRC_HARNESS, nullptr, nullptr);
        std::snprintf(d, sizeof d, "set -> %d, tp -> %d", rc, rc2);
        check(rc == CmdScript::RUN_BAD && rc2 == CmdScript::RUN_BAD, "gates: console world commands are refused", d);
        World::getWorld->fm->saveWorld();   // the pause menu's Save, the bulk reload's, a warp's: to RAM only
    }

    // ---- leg 2: walk out of the window and back -------------------------------------------------
    {
        Terrain* t = World::getWorld->terrain;
        const float X0 = rep.spawn[0], Z0 = rep.spawn[2], Y0 = 60.0f;
        eden_console_teleport(X0, Y0, Z0);
        tick(4);
        const int pcx = (int)X0 / CHUNK_SIZE, pcz = (int)Z0 / CHUNK_SIZE;
        // Local results nobody sent (what fire, liquids and blasts leave): only the evict-commit keeps them.
        struct Col { int cx, cz; };
        const Col E[3] = {{pcx, pcz}, {pcx - 6, pcz + 2}, {pcx + 4, pcz - 5}};
        for (const Col& c : E) {
            const int bx = c.cx * CHUNK_SIZE, bz = c.cz * CHUNK_SIZE;
            for (int k = 0; k < 5; ++k) t->updateChunks(bx + 2 + k, bz + 3 + 2 * k, 200 - 7 * k, TYPE_BRICK);
            t->updateChunks(bx + 9, bz + 9, 32, TYPE_NONE);
            t->setColor(bx + 2, bz + 3, 200, 17);
        }
        tick(4);
        const MpWorld::WindowState w2a = MpWorld::windowState();
        report_ws("2-before", w2a);
        const int bulk0 = g_bulk_reloads, ring0 = g_ring_columns_landed;
        float wx = X0;
        auto walk = [&](float dx) {
            const int steps = (int)std::ceil(std::fabs(dx) / 0.5f);
            for (int k = 1; k <= steps; ++k) { eden_console_teleport(wx + dx * (float)k / (float)steps, Y0, Z0); tick(1); }
            wx += dx;
        };
        const float W = (float)std::max(320, CHUNK_SIZE * (T_RADIUS + 6));
        walk(W);
        tick(120);
        bool gone = true;
        for (const Col& c : E) gone = gone && !isColumnResident(c.cx * CHUNK_SIZE, c.cz * CHUNK_SIZE);
        int keptType = 0, keptColor = 0;
        MpWorld::overlayCell(E[0].cx * CHUNK_SIZE + 2, 200, E[0].cz * CHUNK_SIZE + 3, &keptType, &keptColor);
        walk(-W);
        settle();
        const MpWorld::WindowState w2b = MpWorld::windowState();
        report_ws("2-after", w2b);
        std::snprintf(d, sizeof d, "edited columns streamed out %d; the overlay holds an edit as %d:%d; ring +%d, bulk %d->%d; "
                      "hash %s -> %s", gone, keptType, keptColor, g_ring_columns_landed - ring0, bulk0, g_bulk_reloads,
                      hex(w2a.hash).c_str(), hex(w2b.hash).c_str());
        check(gone && g_ring_columns_landed > ring0 && g_bulk_reloads == bulk0, "leg 2: the walk streams the edited columns out", d);
        check(w2b.hash == w2a.hash && w2b.cells == w2a.cells && w2b.missing == 0 && w2b.gblockMismatch == 0,
              "leg 2: walking out and back keeps every cell (evict-commit to RAM)", d);
        std::snprintf(d, sizeof d, "alive creatures %d after the ring landed %d columns", CountActiveCreatures(),
                      g_ring_columns_landed - ring0);
        check(CountActiveCreatures() == 0, "leg 2: streaming spawns no hidden creature (FIX.8)", d);
    }

    // ---- leg 3 (MP.3b): the live world -- step 5c, reconcile, the pacer ---------------------------
    {
        Terrain* t = World::getWorld->terrain;
        const float X0 = rep.spawn[0], Z0 = rep.spawn[2], Y0 = 60.0f;
        const auto bursts = mp_bursts(rep);
        int64_t (*clock0)() = MpWorld::clockMs;
        MpWorld::clockMs = mp_fake_clock;
        g_mpFakeMs = 1000000;
        MpWorld::resetStats();
        ReplayLink* L = new ReplayLink;
        const int px = mp_lattice(X0), pz = mp_lattice(Z0);
        if (!bursts.empty()) L->answers[std::make_pair(px, pz)] = bursts[0];
        char want0[48];
        std::snprintf(want0, sizeof want0, "REGION:%d:%d", px, pz);

        // 3a: step 5c applies to the resident window, in the frame it drains.
        const int ax = (int)X0 + 6, az = (int)Z0 - 4;
        MpWorld::enqueueAction("server", ax, 45, az, 0, TYPE_BRICK);   // a restore: raw
        MpWorld::enqueueAction("peer", ax, 32, az, 0, TYPE_STONE);     // a peer's build onto grass: no overwrite
        MpWorld::enqueueAction("peer", ax, 46, az, 0, TYPE_COBBLESTONE);
        MpWorld::enqueueAction("peer", ax, 46, az, 3, 21);             // ... and its paint
        tick(1);
        std::snprintf(d, sizeof d, "queued %zu; (%d,45,%d) %d, (%d,32,%d) %d, (%d,46,%d) %d:%d", MpWorld::queuedEvents(), ax, az,
                      t->getLand(ax, az, 45), ax, az, t->getLand(ax, az, 32), ax, az, t->getLand(ax, az, 46), t->getColor(ax, az, 46));
        check(MpWorld::queuedEvents() == 0 && t->getLand(ax, az, 45) == TYPE_BRICK && t->getLand(ax, az, 32) == TYPE_GRASS &&
              t->getLand(ax, az, 46) == TYPE_COBBLESTONE && t->getColor(ax, az, 46) == 21,
              "leg 3: step 5c applies ACTIONs to the resident window the frame they drain (8.2's rules)", d);

        // 3b: a refused edit (a local mine nobody's server accepted) and a re-REGION -> back to flat.
        const int rx = (int)X0 + 12, rz = (int)Z0 - 9;
        t->updateChunks(rx, rz, 32, TYPE_NONE);
        int kx = 0, ky = 0, kz = 0, kt = 0;
        std::sscanf(want["reconcile.keep"].c_str(), "%d:%d:%d:%d", &kx, &ky, &kz, &kt);
        bool kept = false;
        L->onAsk = [&](int, int) {   // changed after the REGION went out: its reply may not know it
            if (kept) return;
            kept = true;
            t->updateChunks(kx, kz, ky, kt);
            MpWorld::noteLocalEdit(kx, ky, kz);
        };
        MpWorld::setLink(L);
        MpWorld::startRegions(true);
        tick_until([] { return MpWorld::stats().reconciles >= 1 && MpWorld::queuedEvents() == 0; }, 600, "the reconcile");
        const MpWorld::Stats s1 = MpWorld::stats();
        const MpWorld::WindowState w3 = MpWorld::windowState();
        report_ws("3-reconcile", w3);
        std::printf("[eden-mp-replay] mp.reconcile sent=%d replies=%d reconciles=%d cells=%d writes=%d frames=%d worst_chunks=%d "
                    "worst_ms=%.2f\n", s1.regionsSent, s1.repliesComplete, s1.reconciles, s1.reconciledCells, s1.residentWrites,
                    s1.applyFrames, s1.worstFrameChunks, s1.worstFrameMs);
        std::snprintf(d, sizeof d, "first line %s (want %s); refused (%d,32,%d) = %d; kept (%d,%d,%d) = %d; restore = %d",
                      L->sent.empty() ? "-" : L->sent[0].c_str(), want0, rx, rz, t->getLand(rx, rz, 32), kx, ky, kz,
                      t->getLand(kx, kz, ky), t->getLand(ax, az, 45));
        check(!L->sent.empty() && L->sent[0] == want0, "leg 3: the first REGION asks the spawn's 128-block lattice point", d);
        check(t->getLand(rx, rz, 32) == TYPE_GRASS && t->getLand(ax, az, 45) == TYPE_NONE,
              "leg 3: a refused edit is back to flat after a re-REGION (reconcile)", d);
        check(t->getLand(kx, kz, ky) == kt, "leg 3: a cell changed after the REGION went out is spared", d);
        std::snprintf(d, sizeof d, "hash %s cells %d; expect %s cells %s; missing %d gblock %d", hex(w3.hash).c_str(), w3.cells,
                      want["reconcile.hash"].c_str(), want["reconcile.cells"].c_str(), w3.missing, w3.gblockMismatch);
        check(hex(w3.hash) == want["reconcile.hash"] && std::to_string(w3.cells) == want["reconcile.cells"] && w3.missing == 0 &&
              w3.gblockMismatch == 0, "leg 3: the window equals mp-replay.py's reconcile model", d);
        std::snprintf(d, sizeof d, "worst frame dirtied %d chunks over %d frames", s1.worstFrameChunks, s1.applyFrames);
        check(s1.worstFrameChunks <= 24 + 6, "leg 3: the play budget caps a frame at 24 chunks (+1 cell)", d);

        // 3c: the lattice switch (> 72 blocks from the point), unanswered asks, the re-ask on return.
        float wx = X0;
        auto walk = [&](float dx) {
            const int steps = (int)std::ceil(std::fabs(dx) / 0.5f);
            for (int k = 1; k <= steps; ++k) { eden_console_teleport(wx + dx * (float)k / (float)steps, Y0, Z0); tick(1); }
            wx += dx;
        };
        char want1[48];
        std::snprintf(want1, sizeof want1, "REGION:%d:%d", mp_lattice(X0 + 80.0f), pz);
        walk(80.0f);
        tick_until([] { return MpWorld::stats().unanswered >= 3; }, 2000, "three unanswered REGIONs");
        const int asked = L->count(want1);
        tick(300);   // 5 s more: the point is given up until it changes
        std::snprintf(d, sizeof d, "%s sent %d then %d times; unanswered %d", want1, asked, L->count(want1), MpWorld::stats().unanswered);
        check(asked == 3 && L->count(want1) == 3 && MpWorld::stats().unanswered == 3,
              "leg 3: walking 80 blocks asks the next lattice point; unanswered 3 times, then it waits", d);
        walk(-80.0f);
        tick_until([] { return MpWorld::stats().reconciles >= 2 && MpWorld::queuedEvents() == 0; }, 600, "the second reconcile");
        settle();
        const MpWorld::WindowState w3b = MpWorld::windowState();
        report_ws("3-return", w3b);
        std::snprintf(d, sizeof d, "%s sent %d times; reconciles %d; kept cell %d; hash %s cells %d, expect %s cells %s", want0,
                      L->count(want0), MpWorld::stats().reconciles, t->getLand(kx, kz, ky), hex(w3b.hash).c_str(), w3b.cells,
                      want["reconcile2.hash"].c_str(), want["reconcile2.cells"].c_str());
        check(L->count(want0) == 2 && MpWorld::stats().reconciles == 2, "leg 3: returning re-asks the spawn's point (never deduplicated)", d);
        // The kept cell was spared only by the REGION it postdated; this reply (which in life would name it,
        // had the server accepted it) doesn't, so it goes.
        check(hex(w3b.hash) == want["reconcile2.hash"] && std::to_string(w3b.cells) == want["reconcile2.cells"] &&
              t->getLand(kx, kz, ky) == TYPE_NONE, "leg 3: a later reply reconciles the spared cell too", d);
        MpWorld::dropLink();
        check(L->released, "leg 3: dropLink releases the link", "");
        delete L;
        MpWorld::clockMs = clock0;
    }

    // ---- leg 6 (MP.4): edits out at the intent sites, a peer's edits in, no echo -----------------
    {
        Terrain* t = World::getWorld->terrain;
        Hud* hud = World::getWorld->hud;
        int64_t (*clock0)() = MpWorld::clockMs;
        MpWorld::clockMs = mp_fake_clock;
        ReplayLink* L = new ReplayLink;   // answers nothing: what it was sent is the evidence
        MpWorld::setLink(L);
        MpWorld::resetStats();
        auto edits = [&](size_t from) {   // the ACTION / SIGNP lines sent since `from` (the pacer's REGIONs aside)
            std::vector<std::string> v;
            for (size_t i = from; i < L->sent.size(); ++i)
                if (L->sent[i].rfind("ACTION:", 0) == 0 || L->sent[i].rfind("SIGNP:", 0) == 0) v.push_back(L->sent[i]);
            return v;
        };
        auto joined = [](const std::vector<std::string>& v) {
            std::string s;
            for (const auto& l : v) s += (s.empty() ? "" : " ") + l;
            return s.empty() ? std::string("(none)") : s;
        };
        auto line = [](const char* fmt, int x, int y, int z, int v) {
            char b[64];
            std::snprintf(b, sizeof b, fmt, x, y, z, v);
            return std::string(b);
        };
        const int bx = (int)rep.spawn[0] + 20, bz = (int)rep.spawn[2] - 30, by = 50;
        bool clear = true;
        for (int dx = -6; dx <= 40; ++dx)
            for (int dz = -6; dz <= 16; ++dz)
                for (int y = by - 2; y <= by + 2; ++y) clear = clear && t->getLand(bx + dx, bz + dz, y) == TYPE_NONE;
        check(clear, "leg 6: the test area is air", "");
        const int savedType = hud->blocktype, savedPaint = hud->block_paintcolor;
        size_t n0 = L->sent.size();

        // 6a: a painted build, then a repaint: the cell as built, one line each.
        hud->blocktype = TYPE_BRICK;
        hud->block_paintcolor = 12;
        MpWorld::intentBuild(bx, bz, by);
        MpWorld::intentPaint(bx, bz, by, 30);
        std::vector<std::string> got = edits(n0);
        std::vector<std::string> want6 = {line("ACTION:%d:%d:%d:0:%d", bx, by, bz, TYPE_BRICK),
                                          line("ACTION:%d:%d:%d:3:%d", bx, by, bz, 12), line("ACTION:%d:%d:%d:3:%d", bx, by, bz, 30)};
        check(got == want6, "leg 6: a painted build and a repaint go out as build + paint, paint", joined(got).c_str());

        // 6b: a door: both halves out on the build and on the mine (U1: retail unknown).
        n0 = L->sent.size();
        hud->blocktype = TYPE_DOOR_TOP;
        hud->block_paintcolor = 0;
        MpWorld::intentBuild(bx + 2, bz, by);
        const int bottom = t->getLand(bx + 2, bz, by - 1);
        MpWorld::intentMine(bx + 2, bz, by);
        got = edits(n0);
        want6 = {line("ACTION:%d:%d:%d:0:%d", bx + 2, by - 1, bz, bottom), line("ACTION:%d:%d:%d:0:%d", bx + 2, by, bz, TYPE_DOOR_TOP),
                 line("ACTION:%d:%d:%d:1%.0d", bx + 2, by - 1, bz, 0), line("ACTION:%d:%d:%d:1%.0d", bx + 2, by, bz, 0)};
        check(bottom >= TYPE_DOOR1 && bottom < TYPE_DOOR_TOP && got == want6, "leg 6: a door goes out as both halves, built and mined",
              joined(got).c_str());

        // 6c: E10 -- a burn on a non-flammable block sends nothing (the server would delete it).
        n0 = L->sent.size();
        MpWorld::intentBurn(bx, bz, by);
        got = edits(n0);
        check(got.empty() && !isOnFire(bx, bz, by), "leg 6: burning brick sends nothing", joined(got).c_str());

        // 6d: TNT: the burn out, then the follow-up mine once its fuse runs out on time.
        const int tx = bx + 30;
        n0 = L->sent.size();
        hud->blocktype = TYPE_TNT;
        MpWorld::intentBuild(tx, bz, by);
        MpWorld::intentBurn(tx, bz, by);
        const bool litTnt = isOnFire(tx, bz, by);
        for (int i = 0; i < 600 && isOnFire(tx, bz, by); ++i) tick(1);
        tick(2);
        got = edits(n0);
        want6 = {line("ACTION:%d:%d:%d:0:%d", tx, by, bz, TYPE_TNT), line("ACTION:%d:%d:%d:2%.0d", tx, by, bz, 0),
                 line("ACTION:%d:%d:%d:1%.0d", tx, by, bz, 0)};
        check(litTnt && got == want6 && t->getLand(tx, bz, by) == TYPE_NONE,
              "leg 6: TNT goes out as build, burn, then one mine when the fuse runs out (the blast is not sent)", joined(got).c_str());

        // 6e: a burn whose cell a server restore mines first: no follow-up mine.
        const int wx = bx + 12;
        n0 = L->sent.size();
        hud->blocktype = TYPE_WOOD;
        MpWorld::intentBuild(wx, bz, by);
        MpWorld::intentBurn(wx, bz, by);
        const bool litWood = isOnFire(wx, bz, by);
        MpWorld::enqueueAction("server", wx, by, bz, 1, -1);
        for (int i = 0; i < 600 && isOnFire(wx, bz, by); ++i) tick(1);
        tick(2);
        got = edits(n0);
        want6 = {line("ACTION:%d:%d:%d:0:%d", wx, by, bz, TYPE_WOOD), line("ACTION:%d:%d:%d:2%.0d", wx, by, bz, 0)};
        check(litWood && got == want6 && t->getLand(wx, bz, by) == TYPE_NONE,
              "leg 6: a burn ended by a restore's mine sends no mine of its own", joined(got).c_str());

        // 6f: a sign on the brick: SIGNP with the wire's y = height.
        n0 = L->sent.size();
        const int su = SignTool::use(bx, bz, by, 0, 1, 0, 0.0f);
        const std::string counter = GLDialog::counterText();
        check(counter == "0/95", "leg 6 (MPR.3): the sign editor counts in a session", counter.c_str());
        SignTool::answer(0, "Hello: MP.4");
        if (GLDialog::active()) GLDialog::dismiss();
        tick(2);
        got = edits(n0);
        char sw[96];
        std::snprintf(sw, sizeof sw, "SIGNP:%d:%d:%d:3:45:%d:Hello: MP.4", bx, by, bz, SignTool::facingForYaw(0.0f));
        check(su == SignTool::USE_PROMPT_NEW && got == std::vector<std::string>{sw}, "leg 6: a placed sign goes out as SIGNP",
              joined(got).c_str());
        hud->blocktype = savedType;
        hud->block_paintcolor = savedPaint;

        // 6f2: a server's signs land as sent: b = 0 (old sidecars carry it; the editor's range check refused
        // them, 2026-10-17), UTF-8 text as '?', text past SGN1's 95 cut, not dropped.
        {
            WorldTrailer* tr = World::getWorld->fm->trailer();
            const int d0 = MpWorld::droppedRecords();
            MpWorld::enqueueSign(bx, by, bz, 0, 0, 0, "Caf\xc3\xa9 \xe2\x86\x92 north");
            MpWorld::enqueueSign(bx, by, bz, 1, 2, 7, std::string(256, 'y').c_str());
            tick(1);
            const int i0 = tr->findSign(TrailerPos::fromEngine(bx, by, bz), 0);
            const int i1 = tr->findSign(TrailerPos::fromEngine(bx, by, bz), 1);
            const bool ok = i0 >= 0 && i1 >= 0 && !std::strcmp(tr->sign((size_t)i0).text, "Caf? ? north") &&
                            tr->sign((size_t)i0).b == 0 && tr->sign((size_t)i1).c == 7 &&
                            std::strlen(tr->sign((size_t)i1).text) == 95 && MpWorld::droppedRecords() == d0;
            check(ok, "leg 6: a server's b = 0 / UTF-8 / 256-byte signs land, cleaned, none dropped",
                  i0 >= 0 ? tr->sign((size_t)i0).text : "(no sign)");
            // 6f3: an empty SIGNP removes the sign on that face only (a newer server relays removals so).
            MpWorld::enqueueSign(bx, by, bz, 1, 2, 7, "");
            tick(1);
            const bool gone1 = tr->findSign(TrailerPos::fromEngine(bx, by, bz), 1) < 0;
            const bool kept0 = tr->findSign(TrailerPos::fromEngine(bx, by, bz), 0) >= 0;
            std::snprintf(d, sizeof d, "face 1 gone %d, face 0 kept %d, dropped %d", (int)gone1, (int)kept0,
                          MpWorld::droppedRecords() - d0);
            check(gone1 && kept0 && MpWorld::droppedRecords() == d0, "leg 6: an empty SIGNP removes that face's sign, no other", d);
            const int k1 = tr->findSign(TrailerPos::fromEngine(bx, by, bz), 1);
            if (k1 >= 0) tr->removeSign((size_t)k1);
            const int j0 = tr->findSign(TrailerPos::fromEngine(bx, by, bz), 0);
            if (j0 >= 0) tr->removeSign((size_t)j0);
        }

        // 6g: a peer's edits in, through the engine's own primitives (doors in pairs, fire runs here),
        // and nothing goes back out (--mp-mutate=echo fails this).
        const int px = bx, pz = bz + 10;
        n0 = L->sent.size();
        const MpWorld::Stats s0 = MpWorld::stats();
        MpWorld::enqueueAction("peer", px, by - 1, pz, 0, TYPE_DOOR1);
        MpWorld::enqueueAction("peer", px, by, pz, 0, TYPE_DOOR_TOP);
        MpWorld::enqueueAction("peer", px, by - 1, pz, 3, 21);   // paintBlock paints the top half too
        tick(1);
        const int topPaint = t->getColor(px, pz, by);
        MpWorld::enqueueAction("peer", px, by, pz, 1, -1);        // destroyBlock takes both halves
        tick(1);
        const int doorAfter = t->getLand(px, pz, by - 1);
        MpWorld::enqueueAction("peer", px + 3, by, pz, 0, TYPE_WOOD);
        MpWorld::enqueueAction("peer", px + 3, by, pz, 2, -1);    // burnBlock(FALSE): the fire runs here
        tick(1);
        const bool peerFire = isOnFire(px + 3, pz, by);
        for (int i = 0; i < 600 && isOnFire(px + 3, pz, by); ++i) tick(1);
        tick(2);
        got = edits(n0);
        std::snprintf(d, sizeof d, "top paint %d, bottom after mine %d, peer fire %d, wood after %d, peer-applied %d; sent %s", topPaint,
                      doorAfter, (int)peerFire, t->getLand(px + 3, pz, by), MpWorld::stats().peerApplied - s0.peerApplied,
                      joined(got).c_str());
        check(topPaint == 21 && doorAfter == TYPE_NONE && peerFire && t->getLand(px + 3, pz, by) == TYPE_NONE,
              "leg 6: a peer's paint, mine and burn apply as the game's (door pairs, the fire runs locally)", d);
        check(got.empty(), "leg 6: applying a peer's edits sends nothing (no echo)", d);

        // 6h (FIX.1): what a peer or the server sends never reaches the mesher as bad bytes. A type-80
        // build is dropped (the mesher counts none of its faces: a heap overrun before FX-1); a server
        // mine of a portal's bottom (setCellState) takes the top and its portal with it; a lone portal
        // top registers no portal (dir would be -75, then enterPortal reads dx[-2]).
        {
            auto portalAt = [&](int x, int y, int z) { return t->portals->hasPortalAt(x, y, z); };
            const int cx = bx + 6, qx = bx + 9, lx = bx + 12, hz = bz + 10;
            const int dr0 = MpWorld::droppedRecords();
            MpWorld::enqueueAction("peer", cx, by, hz, 0, TYPE_CUSTOM);
            MpWorld::enqueueAction("server", cx, by + 1, hz, 0, TYPE_CUSTOM);
            tick(2);
            const int c80a = t->getLand(cx, hz, by), c80b = t->getLand(cx, hz, by + 1);
            const int dropped80 = MpWorld::droppedRecords() - dr0;
            std::snprintf(d, sizeof d, "peer cell %d, server cell %d, dropped %d", c80a, c80b, dropped80);
            check(c80a == TYPE_NONE && c80b == TYPE_NONE && dropped80 == 2, "leg 6h: a peer's or server's type 80 is dropped", d);
            if (c80a != TYPE_NONE) MpWorld::enqueueAction("server", cx, by, hz, 1, -1);
            if (c80b != TYPE_NONE) MpWorld::enqueueAction("server", cx, by + 1, hz, 1, -1);
            // The same bytes from a world file reach the mesher (setCellState, as a load would leave them),
            // beside a brick so its layer is scanned: the count and fill passes must agree.
            const int mm0 = g_mesh_fill_mismatch;
            t->setCellState(cx, hz + 2, by, TYPE_BRICK, 0);
            t->setCellState(cx + 1, hz + 2, by, TYPE_CUSTOM, 0);
            tick(2);
            const int mm = g_mesh_fill_mismatch - mm0;
            std::snprintf(d, sizeof d, "cell %d, meshes dropped %d", t->getLand(cx + 1, hz + 2, by), mm);
            check(t->getLand(cx + 1, hz + 2, by) == TYPE_CUSTOM && mm == 0, "leg 6h: a type-80 cell meshes with count and fill agreeing", d);
            t->setCellState(cx, hz + 2, by, TYPE_NONE, -1);
            t->setCellState(cx + 1, hz + 2, by, TYPE_NONE, -1);

            MpWorld::enqueueAction("server", qx, by - 1, hz, 0, TYPE_PORTAL1);
            MpWorld::enqueueAction("server", qx, by, hz, 0, TYPE_PORTAL_TOP);
            tick(2);
            const bool built = t->getLand(qx, hz, by) == TYPE_PORTAL_TOP && portalAt(qx, by, hz);
            MpWorld::enqueueAction("server", qx, by - 1, hz, 1, -1);   // a restore: writeResident -> setCellState
            tick(2);
            const int topAfter = t->getLand(qx, hz, by);
            const bool portalAfter = portalAt(qx, by, hz);
            std::snprintf(d, sizeof d, "built %d, top after %d, portal after %d", (int)built, topAfter, (int)portalAfter);
            check(built && topAfter == TYPE_NONE && !portalAfter, "leg 6h: a server mine of a portal bottom takes the top and its portal", d);
            if (topAfter != TYPE_NONE) MpWorld::enqueueAction("server", qx, by, hz, 1, -1);

            MpWorld::enqueueAction("server", lx, by, hz, 0, TYPE_PORTAL_TOP);   // air below
            tick(2);
            const bool lone = t->getLand(lx, hz, by) == TYPE_PORTAL_TOP && !portalAt(lx, by, hz);
            std::snprintf(d, sizeof d, "cell %d, portal %d", t->getLand(lx, hz, by), (int)portalAt(lx, by, hz));
            check(lone, "leg 6h: a portal top with no bottom registers no portal", d);
            MpWorld::enqueueAction("server", lx, by, hz, 1, -1);
            tick(2);
            for (int x = cx; x <= lx; ++x)
                for (int y = by - 1; y <= by + 1; ++y)
                    if (t->getLand(x, hz, y) != TYPE_NONE) MpWorld::enqueueAction("server", x, y, hz, 1, -1);
            tick(2);
        }

        // 6i: a liquid flow relayed cell by cell, as a newer client sends it: the source as a build, every
        // cell its flow writes as a build of that level (+ a paint when coloured), the drain as mines. A
        // full cell becomes a source here, a level cell stays as sent; the drain leaves air; nothing echoes.
        {
            const int fx = bx + 20, fz = bz, R = 4, colour = 9;
            for (int dx = -R; dx <= R; ++dx)
                for (int dz = -R; dz <= R; ++dz) MpWorld::enqueueAction("server", fx + dx, by - 1, fz + dz, 0, TYPE_STONE);
            tick(4);
            n0 = L->sent.size();
            auto level = [&](int dx, int dz) { return std::abs(dx) + std::abs(dz); };   // 0 source .. 3 the last level
            auto want = [&](int dx, int dz) {
                const int d = level(dx, dz);
                return d == 0 ? TYPE_WATER : d == 1 ? TYPE_WATER3 : d == 2 ? TYPE_WATER2 : d == 3 ? TYPE_WATER1 : TYPE_NONE;
            };
            int relayed = 0;
            for (int d = 0; d <= 3; ++d)   // in flow order: the source, then each ring the next tick writes
                for (int dx = -d; dx <= d; ++dx)
                    for (int dz = -d; dz <= d; ++dz) {
                        if (level(dx, dz) != d) continue;
                        MpWorld::enqueueAction("peer", fx + dx, by, fz + dz, 0, want(dx, dz));
                        MpWorld::enqueueAction("peer", fx + dx, by, fz + dz, 3, colour);
                        relayed++;
                    }
            tick(3);
            const bool drained = MpWorld::queuedEvents() == 0;
            tick(90);   // three liquid ticks: the local source flows over what was relayed
            int same = 0, painted = 0, extra = 0, below = 0;
            for (int dx = -R; dx <= R; ++dx)
                for (int dz = -R; dz <= R; ++dz) {
                    const int c = t->getLand(fx + dx, fz + dz, by);
                    if (want(dx, dz) != TYPE_NONE) {
                        same += c == want(dx, dz);
                        painted += t->getColor(fx + dx, fz + dz, by) == colour;
                    } else if (c != TYPE_NONE) {
                        extra++;
                    }
                    below += t->getLand(fx + dx, fz + dz, by - 1) != TYPE_STONE;
                }
            const MpWorld::Stats sf = MpWorld::stats();
            std::snprintf(d, sizeof d, "relayed %d, drained %d, as sent %d, painted %d, extra %d, floor gaps %d, worst frame %d chunks",
                          relayed, (int)drained, same, painted, extra, below, sf.worstFrameChunks);
            check(relayed == 25 && drained && same == relayed && painted == relayed && extra == 0 && below == 0,
                  "leg 6i: a relayed flow lands as sent (source + levels, painted) and stays so", d);
            check(sf.worstFrameChunks <= 24 + 6, "leg 6i: the flow burst keeps the play budget", d);

            // The drain: the source first, then every cell the flow had written.
            for (int dx = -3; dx <= 3; ++dx)
                for (int dz = -3; dz <= 3; ++dz)
                    if (want(dx, dz) == TYPE_WATER) MpWorld::enqueueAction("peer", fx + dx, by, fz + dz, 1, -1);
            for (int dx = -3; dx <= 3; ++dx)
                for (int dz = -3; dz <= 3; ++dz)
                    if (want(dx, dz) != TYPE_NONE && want(dx, dz) != TYPE_WATER) MpWorld::enqueueAction("peer", fx + dx, by, fz + dz, 1, -1);
            tick(120);   // four liquid ticks: nothing flows back in
            int wet = 0;
            for (int dx = -R - 1; dx <= R + 1; ++dx)
                for (int dz = -R - 1; dz <= R + 1; ++dz)
                    for (int y = by - 2; y <= by + 1; ++y) {
                        const int c = t->getLand(fx + dx, fz + dz, y);
                        wet += c > 0 && (blockinfo[c] & IS_LIQUID);
                    }
            got = edits(n0);
            std::snprintf(d, sizeof d, "liquid cells left %d; sent %s", wet, joined(got).c_str());
            check(wet == 0, "leg 6i: a relayed drain leaves no liquid", d);
            check(got.empty(), "leg 6i: a relayed flow and drain send nothing (no echo)", d);
            for (int dx = -R; dx <= R; ++dx)
                for (int dz = -R; dz <= R; ++dz) MpWorld::enqueueAction("server", fx + dx, by - 1, fz + dz, 1, -1);
            tick(4);
        }
        const MpWorld::Stats s6 = MpWorld::stats();
        std::printf("[eden-mp-replay] mp.edits actions=%d signs=%d peer_applied=%d\n", s6.actionsSent, s6.signsSent, s6.peerApplied);
        MpWorld::dropLink();
        delete L;
        MpWorld::clockMs = clock0;
    }

    // ---- leg 7 (MP.5): remote players: avatars, dead reckoning, POSVEL out, leaving ----------------
    {
        int64_t (*clock0)() = MpWorld::clockMs;
        MpWorld::clockMs = mp_fake_clock;
        ReplayLink* L = new ReplayLink;
        MpWorld::setLink(L);
        Player* pl = World::getWorld->player;
        const int sent0 = MpWorld::posVelSent();
        const double a[6] = {rep.spawn[0] + 10.0, rep.spawn[1] + 2.0, rep.spawn[2] + 10.0, 0, 0, 0};
        MpWorld::peerSeen("Zed", 3, 2, a);
        const double b[6] = {a[0] + 4.0, a[1], a[2], 4.0, 0, 0};   // 4 blocks east, walking east at 4/s
        MpWorld::peerSeen("Zed", 3, 2, b);
        MpWorld::peerSeen("Amy", 9, 0, a);
        tick(1);
        MpWorld::PeerView v;
        bool have = MpWorld::peerCount() == 2 && MpWorld::peerView(0, &v);
        std::snprintf(d, sizeof d, "peers %d, bodies shown %d, available %d", MpWorld::peerCount(), RemoteBodiesShown(),
                      (int)PlayerBodyAvailable());
        check(have && RemoteBodiesShown() == 2 && PlayerBodyAvailable(), "leg 7: two peers are drawn as bodies in a session", d);
        // Glide: monotone toward (and never past) the extrapolated goal, within the cap.
        float prev = -1e9f;
        bool mono = true, within = true;
        for (int i = 0; i < 40; ++i) {
            tick(1);
            for (int k = 0; k < MpWorld::peerCount(); ++k) {
                if (!MpWorld::peerView(k, &v) || std::strcmp(v.name, "Zed") != 0) continue;
                mono = mono && v.x >= prev - 1e-3f;
                prev = v.x;
                within = within && v.x <= v.tx + 0.6f * 4.0f + 1e-2f;
            }
        }
        MpWorld::peerView(0, &v);
        std::snprintf(d, sizeof d, "Zed x %.2f, last report %.2f, yaw %.1f, motion %d, avatar model %d", v.x, v.tx, v.yaw, v.motion,
                      MpWorld::avatarModel(v.type));
        check(mono && within && v.x > a[0] + 3.0f && v.motion == PB_WALK && std::fabs(v.yaw) < 5.0f,
              "leg 7: a walking peer glides to its report and faces its heading", d);
        check(MpWorld::avatarModel(0) == M_GREEN && MpWorld::avatarModel(10) >= 0 && MpWorld::avatarModel(99) == MpWorld::avatarModel(10) &&
                  MpWorld::avatarModel(-1) == M_GREEN,
              "leg 7: characterType 0..10 maps to a shipped model, out-of-range clamps", "");
        // FT.11: a tag lands where the scene's own matrices (project.c's gluLookAt + gluPerspective, as
        // Camera::render and Graphics::prepareScene build them) put its point, in first and third person.
        // MP.12 mirrored tags through the centre, so a peer up-right of the view must tag up-right.
        {
            Camera* cam = World::getWorld->cam;
            const int mode0 = cam->mode;
            const float bh = pl->boxheight;
            bool sides = true, agree = true, shot = false, drawn = true;
            float worst = 0, tx = 0, ty = 0, gx = 0, gy = 0, px = 0, py = 0;
            for (int m = 0; m < 2; ++m) {
                cam->mode = m;
                Vector eye, at;
                cam->viewPoints(&eye, &at);
                float f[3] = {at.x - eye.x, at.y - eye.y, at.z - eye.z};
                const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
                for (float& c : f) c /= fl;
                const float rl = std::sqrt(f[0] * f[0] + f[2] * f[2]);
                const float r[3] = {-f[2] / rl, 0, f[0] / rl};   // the viewer's right
                // 12 ahead, 3 right, 1.5 up: the tag point (bh/2 + 1 above pos) lands there.
                const double q[3] = {eye.x + 12 * f[0] + 3 * r[0], eye.y + 12 * f[1] + 1.5, eye.z + 12 * f[2] + 3 * r[2]};
                const double pv[6] = {q[0], q[1] - bh * 0.5 - 1.0, q[2], 0, 0, 0};
                MpWorld::peerSeen("Tag", 0, 2, pv);
                MpWorld::peerSeen("Tag", 0, 2, pv);
                tick(1);
                cam->viewPoints(&eye, &at);   // the tick may have moved the player
                int ti = -1;
                for (int k = 0; k < MpWorld::peerCount(); ++k)
                    if (MpWorld::peerView(k, &v) && !std::strcmp(v.name, "Tag")) ti = k;
                const bool on = ti >= 0 && MpWorld::peerTagNdc(ti, &tx, &ty);
                R::proj().push(); R::proj().loadIdentity();
                gluPerspective(eden_fov_degrees > 0.0f ? eden_fov_degrees : 80, P_ASPECT_RATIO, P_ZNEAR, P_ZFAR - 25);
                R::mv().push(); R::mv().loadIdentity();
                gluLookAt(eye.x, eye.y, eye.z, at.x, at.y, at.z, 0, 1, 0);
                double mvd[16], pjd[16], wx = 0, wy = 0, wz = 0;
                for (int k = 0; k < 16; ++k) { mvd[k] = R::mv().top().m[k]; pjd[k] = R::proj().top().m[k]; }
                R::mv().pop();
                R::proj().pop();
                const int vp[4] = {-1, -1, 2, 2};   // window coords = NDC
                gluProject(v.x, v.y + bh * 0.5 + 1.0, v.z, mvd, pjd, vp, &wx, &wy, &wz);
                gx = (float)wx; gy = (float)wy;
                sides = sides && on && tx > 0.05f && ty > 0.02f;
                worst = std::max(worst, std::max(std::fabs(tx - gx), std::fabs(ty - gy)));
                agree = agree && on;
                // The pixels: a frame with no tags, then one with only Tag's. The pill (grey/white) is
                // where they differ; its centre must be gluProject's point. Skipped headless.
                int w = 0, h = 0;
                eden_gl_context_get_drawable_size(&w, &h);
                if (w > 0 && h > 0) {
                    std::vector<unsigned char> a((size_t)w * h * 4), b(a.size());
                    eden_native_gl_set_present(0);
                    MpWorld::testTagOnly = "";
                    tick(1);
                    const bool got = R::readPixels(0, 0, w, h, a.data());
                    MpWorld::testTagOnly = "Tag";
                    tick(1);
                    R::readPixels(0, 0, w, h, b.data());
                    MpWorld::testTagOnly = nullptr;
                    eden_native_gl_set_present(1);
                    // Median, not a bounding box: the other peers animate between the two frames.
                    std::vector<int> xs, ys;
                    for (int y = 0; y < h && got; ++y)
                        for (int x = 0; x < w; ++x) {
                            const unsigned char* q = &b[((size_t)y * w + x) * 4];
                            const unsigned char* o = &a[((size_t)y * w + x) * 4];
                            const int dd = std::abs(q[0] - o[0]) + std::abs(q[1] - o[1]) + std::abs(q[2] - o[2]);
                            const bool grey = std::abs(q[0] - q[1]) < 12 && std::abs(q[1] - q[2]) < 12;
                            if (dd < 60 || !grey) continue;
                            xs.push_back(x); ys.push_back(y);
                        }
                    shot = got;
                    if (const char* dir = std::getenv("EDEN_FT11_DUMP")) {   // the two frames, for a look
                        g_shots::write_bmp((std::string(dir) + "/tags-off-" + std::to_string(m) + ".bmp").c_str(), w, h, a);
                        g_shots::write_bmp((std::string(dir) + "/tags-on-" + std::to_string(m) + ".bmp").c_str(), w, h, b);
                    }
                    if (got) {
                        float mx = -1, my = -1;
                        if (!xs.empty()) {
                            std::nth_element(xs.begin(), xs.begin() + xs.size() / 2, xs.end());
                            std::nth_element(ys.begin(), ys.begin() + ys.size() / 2, ys.end());
                            mx = xs[xs.size() / 2] + 0.5f; my = ys[ys.size() / 2] + 0.5f;
                        }
                        px = mx / w * 2.0f - 1.0f;   // rows are bottom-up, like NDC
                        py = my / h * 2.0f - 1.0f;
                        std::printf("[eden-mp-replay] ft11 mode %d: drawable %dx%d, %zu pill pixels, median %.0f %.0f, want %.0f %.0f\n",
                                    m, w, h, xs.size(), mx, my, (gx + 1) * 0.5f * w, (gy + 1) * 0.5f * h);
                        drawn = drawn && xs.size() > 50 && std::fabs(px - gx) < 0.04f && std::fabs(py - gy) < 0.04f;
                    }
                }
            }
            cam->mode = mode0;
            MpWorld::peerLeft("Tag");
            std::snprintf(d, sizeof d, "last tag ndc %.3f %.3f, gluProject %.3f %.3f, worst diff %.4f", tx, ty, gx, gy, worst);
            check(sides, "leg 7 (FT.11): a peer up-right of the view gets its tag up-right (1st + 3rd person)", d);
            check(agree && worst < 0.01f, "leg 7 (FT.11): the tag sits where the scene's matrices project its point", d);
            std::snprintf(d, sizeof d, "pill centre ndc %.3f %.3f, gluProject %.3f %.3f%s", px, py, gx, gy, shot ? "" : " (headless: skipped)");
            check(!shot || drawn, "leg 7 (FT.11): the drawn pill is centred on the point (pixels, 1st + 3rd person)", d);
        }
        // A far jump snaps.
        const double far_[6] = {a[0] + 200.0, a[1], a[2], 0, 0, 0};
        MpWorld::peerSeen("Amy", 9, 0, far_);
        tick(1);
        for (int k = 0; k < MpWorld::peerCount(); ++k)
            if (MpWorld::peerView(k, &v) && !std::strcmp(v.name, "Amy")) break;
        check(std::fabs(v.x - far_[0]) < 0.5f, "leg 7: a peer reported far away snaps instead of gliding", "");
        // POSVEL out: ~4 Hz while the player moves, then at most 1 Hz still.
        const int64_t t0 = mp_fake_clock();
        const int n0 = MpWorld::posVelSent();
        size_t l0 = L->sent.size();
        for (int i = 0; i < 120; ++i) {   // ~2 s of fake time
            pl->pos.x += 0.2f;
            pl->vel.x = 6.0f;
            tick(1);
        }
        const int moving = MpWorld::posVelSent() - n0;
        const int64_t dt = mp_fake_clock() - t0;
        pl->vel.x = 0;
        const int n1 = MpWorld::posVelSent();
        for (int i = 0; i < 120; ++i) tick(1);
        const int idle = MpWorld::posVelSent() - n1;
        int posvels = 0;
        bool fmt = true;
        for (size_t i = l0; i < L->sent.size(); ++i)
            if (L->sent[i].rfind("POSVEL:", 0) == 0) {
                ++posvels;
                int c = 0;
                for (char ch : L->sent[i]) c += ch == ':';
                fmt = fmt && c == 6;
            }
        std::snprintf(d, sizeof d, "moving: %d POSVEL in %lld ms, idle: %d in the next 120 frames; lines %d, 7-field %d", moving,
                      (long long)dt, idle, posvels, (int)fmt);
        check(moving >= 1 && moving <= (int)(dt / 250) + 1 && idle >= 1 && idle <= (int)(dt / 1000) + 2 && fmt && posvels == moving + idle,
              "leg 7: POSVEL leaves at <= 4 Hz moving and <= 1 Hz still, in the wire format", d);
        (void)sent0;
        // ---- leg 8 (MP.7): chat in, chat out, the rate guard, /login, the panel, the HUD feed ---------
        {
            ChatFeed::reset();
            ChatFeed::clockMs = mp_chat_clock;
            ChatFeed::addWire(false, "Alex", "anyone near spawn?");
            ChatFeed::addWire(true, "", "TNT is disabled on this server.");
            const std::vector<Console::Line>& cl = ChatFeed::lines();
            check(cl.size() == 2 && cl[0].text == "Alex: anyone near spawn?" && cl[0].kind == ChatFeed::K_CHAT &&
                      cl[1].text == "[Server] TNT is disabled on this server." && cl[1].kind == ChatFeed::K_SERVER,
                  "leg 8: relayed chat and [Server] lines land in the scrollback, styled by kind", "");
            const size_t s0 = L->sent.size();
            check(ChatFeed::send("hello") == ChatFeed::SENT && L->sent.size() == s0 + 1 && L->sent.back() == "MSG:hello" &&
                      cl.back().text == "You: hello" && cl.back().kind == ChatFeed::K_SELF,
                  "leg 8: a line goes out as MSG:text with a local echo", L->sent.back().c_str());
            check(ChatFeed::send("a:b:c") == ChatFeed::SENT && L->sent.back() == "MSG:a:b:c", "leg 8: a ':' in the text is safe", L->sent.back().c_str());
            int ok = 2;
            while (ChatFeed::send("burst") == ChatFeed::SENT && ok < 20) ++ok;
            std::snprintf(d, sizeof d, "%d lines passed the 0.5/s burst-5 guard", ok);
            check(ok == 5, "leg 8: the client guard stops the sixth line in a burst (burst 5)", d);
            const size_t sBefore = L->sent.size();
            check(ChatFeed::send("held") == ChatFeed::TOO_FAST && L->sent.size() == sBefore, "leg 8: a refused line is not sent", "");
            check(ChatFeed::send("/msg Alex psst") == ChatFeed::SENT && L->sent.back() == "MSG:/msg Alex psst",
                  "leg 8: a / command is exempt from the guard and goes out verbatim", L->sent.back().c_str());
            g_mpFakeMs += 2500;   // 1.25 tokens
            check(ChatFeed::send("later") == ChatFeed::SENT, "leg 8: the guard refills over time", "");
            const size_t hist0 = ChatFeed::historyCount();
            ChatFeed::send("/login 1234");
            check(L->sent.back() == "MSG:/login 1234" && cl.back().text == "> /login ****" && ChatFeed::historyCount() == hist0,
                  "leg 8: /login is masked in the scrollback and never kept in history", cl.back().text.c_str());
            // MPR.5: a PIN mistyped, or typed on the Console tab, whose history is a file.
            ChatFeed::send("/Login 5678");
            const bool chatHid = cl.back().text == "> /login ****" && ChatFeed::historyCount() == hist0;
            const size_t con0 = Console::historyCount();
            Console::run("/login 5678");
            Console::run("login 5678");
            const char* saved = eden_prefs_get_str("console.history");
            check(chatHid && Console::historyCount() == con0 && !(saved && std::strstr(saved, "5678")) && !ChatFeed::holdsPin("/logins 5678") && !ChatFeed::holdsPin("/login"),
                  "leg 8 (MPR.5): a PIN is kept out of both histories however it is typed", cl.back().text.c_str());
            check(ChatFeed::send("   ") == ChatFeed::EMPTY, "leg 8: an empty line is not sent", "");
            // MPR.7: the slash forgotten, everybody would read the PIN.
            g_mpFakeMs += 10000;
            const size_t sSlip = L->sent.size();
            ChatFeed::send("login 12345678");
            const bool kept = L->sent.size() == sSlip;
            ChatFeed::send("login works again");
            check(kept && L->sent.back() == "MSG:login works again", "leg 8 (MPR.7): a PIN typed without the slash is not said to everyone", L->sent.back().c_str());
            // MPR.7: the button's dot is for what other players said and we haven't opened.
            ChatFeed::markSeen();
            ChatFeed::send("mine");
            ChatFeed::addWire(true, "", "Eve (Type 1) has joined.");
            const bool own = ChatFeed::unseen();
            ChatFeed::addWire(false, "Alex", "hi");
            const bool theirs = ChatFeed::unseen();
            ChatFeed::markSeen();
            check(!own && theirs && !ChatFeed::unseen(), "leg 8 (MPR.7): the unread dot is for other players' lines, not our own or the server's", "");
            ChatFeed::addWire(true, "", "Returned to spawn.", ChatFeed::K_REPLY);
            ChatFeed::addWire(false, "", "[you tell Alex] psst", ChatFeed::K_WHISPER, true);
            const bool quietOwn = !ChatFeed::unseen();
            ChatFeed::addWire(false, "Robo", "beep", ChatFeed::K_BOT);
            const size_t n = cl.size();
            check(quietOwn && ChatFeed::unseen() && cl[n - 3].text == "-> Returned to spawn." && cl[n - 3].kind == ChatFeed::K_REPLY &&
                      cl[n - 2].kind == ChatFeed::K_WHISPER && cl[n - 1].text == "Robo (bot): beep" && cl[n - 1].kind == ChatFeed::K_BOT,
                  "leg 8 (MPR.9): each kind of line has its own words; a reply and our own whisper's copy aren't unread", "");
            ChatFeed::markSeen();
            // The panel: the Console screen on its Chat tile, with the session tiles in front.
            ConsoleMenu* con = World::getWorld->menu->console;
            check(eden_chat_open(0) == 1 && con->isOpen() && con->chatTab() && con->railTabs() == 5,
                  "leg 8: T opens the Console screen on Chat with five tiles in a session", "");
            const double pa[6] = {rep.spawn[0] + 6.0, rep.spawn[1] + 2.0, rep.spawn[2], 0, 0, 0};
            MpWorld::peerSeen("Kim", 2, 0, pa);
            con->setCollapsed(false);   // MP.14: T opens the collapsed bar; the rail (and so Players) is on the full screen
            con->showTab(ConsoleMenu::TAB_PLAYERS);
            tick(1);
            std::snprintf(d, sizeof d, "rows %d peers %d", con->playerRows(), MpWorld::peerCount());
            check(con->playerRows() == MpWorld::peerCount() + 1, "leg 8: Players lists you and every player seen", d);
            con->showTab(ConsoleMenu::TAB_CHAT);
            con->setInput("sent from the panel");
            const size_t s1 = L->sent.size();
            g_mpFakeMs += 3000;
            con->submit();
            check(L->sent.size() == s1 + 1 && L->sent.back() == "MSG:sent from the panel" && con->input().empty(),
                  "leg 8: Send from the panel sends and clears the field", L->sent.back().c_str());
            con->close();
            check(eden_chat_open(1) == 1 && con->input() == "/", "leg 8: / opens Chat with the slash typed", con->input().c_str());
            con->close();
            // The HUD feed: the newest lines (cap 5), gone after 10 s.
            ChatFeed::update(0.0f);
            ChatFeed::renderHud(false);
            const int shown = ChatFeed::feedLines();
            ChatFeed::update(11.0f);
            ChatFeed::renderHud(false);
            std::snprintf(d, sizeof d, "feed %d lines, then %d after 11 s", shown, ChatFeed::feedLines());
            check(shown >= 1 && shown <= 5 && ChatFeed::feedLines() == 0, "leg 8: the HUD feed shows at most 5 lines and they fade out after 10 s", d);
            ChatFeed::clockMs = nullptr;
            ChatFeed::reset();
            MpWorld::peerLeft("Kim");
        }
        // Leaving.
        MpWorld::peerLeft("Zed");
        tick(1);
        std::snprintf(d, sizeof d, "peers %d, bodies shown %d", MpWorld::peerCount(), RemoteBodiesShown());
        check(MpWorld::peerCount() == 1 && RemoteBodiesShown() == 1, "leg 7: a peer that left is gone with its body", d);
        // MPR.3: every player is kept (16 wear bodies), a freed body goes to one without, and tags reach any distance.
        {
            MpWorld::peersClear();
            Camera* cam = World::getWorld->cam;
            Vector eye, at;
            cam->viewPoints(&eye, &at);
            float f[3] = {at.x - eye.x, at.y - eye.y, at.z - eye.z};
            const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            const double q[6] = {eye.x + 200 * f[0] / fl, eye.y + 200 * f[1] / fl - pl->boxheight * 0.5 - 1.0,
                                 eye.z + 200 * f[2] / fl, 0, 0, 0};
            MpWorld::peerSeen("Far", 0, 0, q);
            for (int i = 0; i < 19; ++i) MpWorld::peerSeen(("P" + std::to_string(i)).c_str(), 0, 0, a);
            tick(1);
            std::snprintf(d, sizeof d, "peers %d, bodies shown %d", MpWorld::peerCount(), RemoteBodiesShown());
            check(MpWorld::peerCount() == 20 && RemoteBodiesShown() == 16, "leg 7 (MPR.3): 20 players are all kept, 16 with bodies", d);
            MpWorld::peerLeft("P0");
            tick(1);
            std::snprintf(d, sizeof d, "peers %d, bodies shown %d", MpWorld::peerCount(), RemoteBodiesShown());
            check(MpWorld::peerCount() == 19 && RemoteBodiesShown() == 16, "leg 7 (MPR.3): a freed body goes to a player without one", d);
            float nx = 0, ny = 0;
            std::string text;
            eden_settings_set(eden_settings_index_of("nameplates"), 2.0f);
            const bool any = MpWorld::peerTagNdc(0, &nx, &ny, &text);
            eden_settings_set(eden_settings_index_of("nameplates"), 1.0f);
            const bool nearOnly = MpWorld::peerTagNdc(0, &nx, &ny);
            eden_settings_set(eden_settings_index_of("nameplates"), 0.0f);
            const bool off = MpWorld::peerTagNdc(0, &nx, &ny);
            eden_settings_set(eden_settings_index_of("nameplates"), 2.0f);
            std::snprintf(d, sizeof d, "any %d \"%s\", nearby %d, off %d", (int)any, text.c_str(), (int)nearOnly, (int)off);
            check(any && !nearOnly && !off && text.compare(0, 4, "Far ") == 0 && std::atoi(text.c_str() + 4) >= 150,
                  "leg 7 (MPR.3): a far player's tag carries the distance; Nearby and Off hide it", d);
            MpWorld::peersClear();
            MpWorld::peerSeen("Amy", 9, 0, a);
        }
        MpWorld::dropLink();
        delete L;
        MpWorld::clockMs = clock0;
    }

    // ---- leg 5: a teleport's bulk reload equals a fresh join there ------------------------------
    const float dest[3] = {(float)std::atof(want["dest.x"].c_str()), (float)std::atof(want["dest.y"].c_str()),
                           (float)std::atof(want["dest.z"].c_str())};
    {
        const int bulk0 = g_bulk_reloads;
        eden_console_teleport(dest[0], dest[1], dest[2]);
        tick(2);
        settle();
        const MpWorld::WindowState w5 = MpWorld::windowState();
        report_ws("5-teleport", w5);
        std::snprintf(d, sizeof d, "bulk reloads %d->%d; hash %s cells %d window (%d,%d); expect %s cells %s window (%s,%s)",
                      bulk0, g_bulk_reloads, hex(w5.hash).c_str(), w5.cells, w5.ox, w5.oz, want["dest.hash"].c_str(),
                      want["dest.cells"].c_str(), want["dest.ox"].c_str(), want["dest.oz"].c_str());
        check(g_bulk_reloads > bulk0 && w5.missing == 0 && w5.gblockMismatch == 0, "leg 5: the teleport bulk-reloads the window", d);
        check(hex(w5.hash) == want["dest.hash"] && std::to_string(w5.cells) == want["dest.cells"] && w5.cells > 0,
              "leg 5: the reloaded window equals mp-replay.py's at the destination", d);
        if (!quit_to_menu()) return 1;
        std::snprintf(d, sizeof d, "active %d, overlay %zu cells, creatures %d", (int)MpWorld::active(), MpWorld::overlayCells(),
                      (int)CREATURES_ON);
        check(!MpWorld::active() && MpWorld::overlayCells() == 0, "exit: leaving the session drops the overlay", d);
        if (!mp_replay_open(rep, dest)) return 1;
        settle();
        const MpWorld::WindowState wf = MpWorld::windowState();
        report_ws("5-fresh", wf);
        std::snprintf(d, sizeof d, "teleport %s/%d, fresh join %s/%d", hex(w5.hash).c_str(), w5.cells, hex(wf.hash).c_str(), wf.cells);
        check(wf.hash == w5.hash && wf.cells == w5.cells && wf.missing == 0, "leg 5: a fresh join at the destination matches", d);
        if (!quit_to_menu()) return 1;
    }

    // ---- leg 4 (MP.3b): a 600k-record join through the whole flow, then a relay storm ----------
    {
        const int P = 65536, H = 80;   // a 160x160 area, y 33-44, every cell a painted block: 614,400 records
        std::vector<eden_net::SnapzRec> all;
        for (int cx = (P - H) >> 4; cx < (P + H) >> 4; ++cx)          // the server's order: chunk by chunk,
            for (int cz = (P - H) >> 4; cz < (P + H) >> 4; ++cz)      // then x, z, y, flag inside one
                for (int cy = 2; cy <= 2; ++cy)
                    for (int x = cx * 16; x < cx * 16 + 16; ++x)
                        for (int z = cz * 16; z < cz * 16 + 16; ++z)
                            for (int y = 33; y < 45; ++y) {
                                const int ty = (x + z + y) % 3 == 0 ? TYPE_BRICK : (x + z + y) % 3 == 1 ? TYPE_COBBLESTONE : TYPE_STONE;
                                all.push_back({x, y, z, 0, ty});
                                all.push_back({x, y, z, 3, (x * 7 + z * 3 + y) % 54 + 1});
                            }
        std::vector<std::string> lines;
        for (size_t i = 0; i < all.size(); i += 3000)
            lines.push_back(eden_net::encodeSnapzLine(all.data() + i, std::min<size_t>(3000, all.size() - i), 1));
        if (all.size() % 3000 == 0) lines.push_back(eden_net::encodeSnapzLine(nullptr, 0, 1));
        size_t wire = 0;
        for (const auto& l : lines) wire += l.size() + 1;
        // The net thread's work (base64 + inflate + parse), timed here on the main thread.
        const Uint64 td0 = SDL_GetPerformanceCounter();
        eden_net::MpSession dec;
        for (const auto& l : lines) dec.feedLine(l);
        std::vector<eden_net::MpWorldEvent> frames;
        dec.drainWorld(frames);
        const double decodeMs = (double)(SDL_GetPerformanceCounter() - td0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
        int64_t (*clock0)() = MpWorld::clockMs;
        MpWorld::clockMs = mp_fake_clock;
        g_mpFakeMs = 2000000;
        ReplayLink* L = new ReplayLink;
        for (const auto& f : frames) L->answers[std::make_pair(P, P)].push_back(f.recs);
        L->joinFlow = true;
        MpWorld::resetStats();
        MpWorld::beginSession("replay", 0, "Leg 4");
        MpWorld::setSpawn((float)P + 0.5f, 60.0f, (float)P + 0.5f);
        MpWorld::setLink(L);
        auto frameMs = [] {
            const Uint64 a = SDL_GetPerformanceCounter();
            tick(1);
            return (double)(SDL_GetPerformanceCounter() - a) * 1000.0 / (double)SDL_GetPerformanceFrequency();
        };
        const Uint64 tj0 = SDL_GetPerformanceCounter();
        auto since = [tj0] { return (double)(SDL_GetPerformanceCounter() - tj0) * 1000.0 / (double)SDL_GetPerformanceFrequency(); };
        MpWorld::startRegions(true);
        double syncWorst = 0, loadWorst = 0, syncMs = 0, loadMs = 0;
        int syncFrames = 0, loadFrames = 0;
        for (int i = 0; i < 20000 && L->joinFlow; ++i) { syncWorst = std::max(syncWorst, frameMs()); syncFrames++; }
        syncMs = since();
        for (int i = 0; i < 20000 && game_mode() != 1; ++i) {   // the load lands the whole window before PLAY
            loadWorst = std::max(loadWorst, frameMs());
            loadFrames++;
        }
        loadMs = since() - syncMs;
        const MpWorld::WindowState w4 = MpWorld::windowState();
        report_ws("4-join", w4);
        std::printf("[eden-mp-replay] mp.join records=%zu frames=%zu wire=%zu B decode=%.1f ms sync=%.1f ms/%d frames worst=%.2f ms "
                    "load=%.1f ms/%d frames worst=%.2f ms playable=%.1f ms overlay=%zu B\n", all.size(), frames.size(), wire,
                    decodeMs, syncMs, syncFrames, syncWorst, loadMs, loadFrames, loadWorst, since(), MpWorld::overlayBytes());
        std::snprintf(d, sizeof d, "game_mode %d, window cells %d (want %d), missing %d, gblock %d, sent %zu", game_mode(), w4.cells,
                      2 * H * 2 * H * 12, w4.missing, w4.gblockMismatch, L->sent.size());
        check(game_mode() == 1 && w4.cells == 2 * H * 2 * H * 12 && w4.missing == 0 && w4.gblockMismatch == 0,
              "leg 4: a 600k-record join lands whole through Syncing -> Loading -> Play", d);
        std::snprintf(d, sizeof d, "%d sync frames for %zu SNAPZ frames, worst %.2f ms", syncFrames, frames.size(), syncWorst);
        check(syncFrames >= 2, "leg 4: the join drain is spread over frames (8 ms budget)", d);
        std::snprintf(d, sizeof d, "peak %zu B for %zu records, %zu B after", L->heldPeak, all.size(), MpWorld::heldBytes());
        check(L->heldPeak >= all.size() * sizeof(eden_net::SnapzRec) && MpWorld::heldBytes() == 0,
              "leg 4: held bytes count the queued burst, 0 once applied", d);

        // A 2,000-cell relay storm in play: peers building into air, all over the window.
        Terrain* t = World::getWorld->terrain;
        tick(30);
        MpWorld::resetStats();
        for (int i = 0; i < 2000; ++i)
            MpWorld::enqueueAction("peer", P - 100 + (i % 50) * 4, 50 + (i / 500) * 20, P - 100 + ((i / 50) % 10) * 20, 0, TYPE_BRICK);
        double stormWorst = 0;
        int stormFrames = 0;
        for (int i = 0; i < 2000 && MpWorld::queuedEvents(); ++i) { stormWorst = std::max(stormWorst, frameMs()); stormFrames++; }
        int landed = 0;
        for (int i = 0; i < 2000; ++i)
            landed += t->getLand(P - 100 + (i % 50) * 4, P - 100 + ((i / 50) % 10) * 20, 50 + (i / 500) * 20) == TYPE_BRICK;
        const MpWorld::Stats s4 = MpWorld::stats();
        std::printf("[eden-mp-replay] mp.storm cells=2000 landed=%d frames=%d worst_frame=%.2f ms worst_apply=%.2f ms worst_chunks=%d\n",
                    landed, stormFrames, stormWorst, s4.worstFrameMs, s4.worstFrameChunks);
        std::snprintf(d, sizeof d, "landed %d/2000 over %d frames, worst %d chunks", landed, stormFrames, s4.worstFrameChunks);
        check(landed == 2000 && stormFrames >= 2 && s4.worstFrameChunks <= 24 + 6,
              "leg 4: a 2,000-cell relay storm lands whole, at most 24 chunks (+1 cell) a frame", d);
        std::snprintf(d, sizeof d, "%zu B after the storm", MpWorld::heldBytes());
        check(MpWorld::heldBytes() == 0, "leg 4: held bytes return to 0 after the storm", d);
        if (!quit_to_menu()) return 1;
        check(L->released && !MpWorld::active(), "leg 4: leaving the session releases the link", "");
        delete L;
        MpWorld::clockMs = clock0;
    }

    // ---- leg 9 (MPR.1): only a reply known to be whole erases; signs come back with their block ------
    // A fresh session whose server is the leg: it answers each REGION by hand, late, in pieces, or with a
    // strip nobody asked for in front. `lost` counts the named blocks missing from the window, every frame.
    {
        const auto bursts = mp_bursts(rep);
        check(bursts.size() >= 2 && bursts[0].size() >= 3, "leg 9: the replay has a three-frame spawn reply and a far one", "");
        if (bursts.size() < 2 || bursts[0].size() < 3 || !mp_replay_open(rep, rep.spawn)) return 1;
        settle();
        Terrain* t = World::getWorld->terrain;
        WorldTrailer* tr = World::getWorld->fm->trailer();
        const auto& R0 = bursts[0];
        const auto& Rd = bursts[1];
        const float X0 = rep.spawn[0], Z0 = rep.spawn[2], Y0 = 60.0f;
        const int px = mp_lattice(X0), pz = mp_lattice(Z0);
        eden_console_teleport(X0, Y0, Z0);
        tick(2);
        int64_t (*clock0)() = MpWorld::clockMs;
        MpWorld::clockMs = mp_fake_clock;
        g_mpFakeMs = 3000000;
        MpWorld::resetStats();
        ReplayLink* L = new ReplayLink;   // no answers: nothing is answered but by hand
        MpWorld::setLink(L);
        MpWorld::startRegions(true);

        std::vector<eden_net::SnapzRec> watch;   // the blocks of the reply's second and third frames near the player
        for (size_t f = 1; f < R0.size(); ++f)
            for (const auto& r : R0[f])
                if (r.flag == 0 && std::abs(r.x - (int)X0) < 120 && std::abs(r.z - (int)Z0) < 120) watch.push_back(r);
        auto lostNow = [&] {
            int n = 0;
            for (const auto& r : watch) n += t->getLand(r.x, r.z, r.y) != r.type;
            return n;
        };
        int lost = 0, syncing = 0;
        auto run = [&](int frames) {
            for (int i = 0; i < frames; ++i) { tick(1); lost = std::max(lost, lostNow()); syncing += MpWorld::queuedEvents() > 0; }
        };
        auto give = [&](const std::vector<std::vector<eden_net::SnapzRec> >& b, size_t from, size_t to) {
            for (size_t f = from; f < to && f < b.size(); ++f)
                MpWorld::enqueueSnapz(reinterpret_cast<const MpRec*>(b[f].data()), b[f].size());
        };
        auto line = [](int x, int z) { char l[48]; std::snprintf(l, sizeof l, "REGION:%d:%d", x, z); return std::string(l); };
        auto asked = [&](int x, int z, int n) {   // until the point has been asked n times
            for (int i = 0; i < 400 && L->count(line(x, z)) < n; ++i) run(1);
            return L->count(line(x, z)) >= n;
        };
        auto reask = [&] {
            const int n = L->count(line(px, pz));
            MpWorld::reaskRegion();
            return asked(px, pz, n + 1);
        };
        const TrailerPos sp = TrailerPos::fromEngine((int)X0, 40, (int)Z0);   // the tower's top block, "Hello from MP.3a"
        auto hasSign = [&] { return tr->signsOn(sp).size() == 1; };
        auto hashIs = [&](const char* key) { return hex(MpWorld::windowState().hash) == want[key]; };
        const int rx = (int)X0 + 12, rz = (int)Z0 - 9;   // a refused edit: mined here, never by the server
        auto refuse = [&] { t->updateChunks(rx, rz, 32, TYPE_NONE); };
        auto refusedGone = [&] { return t->getLand(rx, rz, 32) == TYPE_GRASS; };

        // 9a: the first answer; everything the later parts expect to keep.
        asked(px, pz, 1);
        give(R0, 0, R0.size());
        tick(60);
        std::snprintf(d, sizeof d, "watching %zu blocks, %d lost; sign %d", watch.size(), lostNow(), (int)hasSign());
        check(watch.size() > 1000 && lostNow() == 0 && hasSign() && hashIs("reconcile2.hash"), "leg 9a: the first answer makes the server's world", d);

        // 9b: a reply that pauses 0.6 s, then 5 s, in the middle.
        for (int stall : {36, 300}) {
            lost = syncing = 0;
            refuse();
            reask();
            give(R0, 0, 1);
            run(stall);
            const int inStall = lost;
            const bool early = refusedGone();
            give(R0, 1, R0.size());
            run(90);
            std::snprintf(d, sizeof d, "a %d ms pause: %d of %zu blocks vanished, sign %d, refused edit reverted early %d, at the end %d; "
                          "the queue was busy %d frames", stall * 17, inStall, watch.size(), (int)hasSign(), (int)early, (int)refusedGone(), syncing);
            check(lost == 0 && hasSign(), "leg 9b: a reply that stalls half way erases nothing", d);
            check(!early && refusedGone() && hashIs("reconcile2.hash"), "leg 9b: ... and still reconciles once its tail is in", d);
        }

        // 9c: a pushed strip (one far column of the same world) lands while our REGION is in flight.
        {
            std::vector<std::vector<eden_net::SnapzRec> > strip(1);
            const int far_ = ((int)X0 + 145) >> 4;
            for (const auto& f : R0)
                for (const auto& r : f) if (r.x >> 4 == far_) strip[0].push_back(r);
            lost = syncing = 0;
            refuse();
            reask();
            give(strip, 0, 1);
            run(30);
            const int byStrip = lost;
            const bool early = refusedGone();
            give(R0, 0, R0.size());
            run(90);
            std::snprintf(d, sizeof d, "a strip of %zu records: %d of %zu blocks vanished, sign %d; refused edit reverted early %d, by the reply %d; "
                          "the queue was busy %d frames", strip[0].size(), byStrip, watch.size(), (int)hasSign(), (int)early, (int)refusedGone(), syncing);
            check(lost == 0 && hasSign(), "leg 9c: a pushed strip is not the answer to a REGION in flight", d);
            check(!early && refusedGone() && hashIs("reconcile2.hash"), "leg 9c: ... and the real answer behind it still reconciles", d);
        }

        // 9c2: a session whose first reply has no short frame (3000 * n records), then a strip: that isn't the first answer.
        {
            std::vector<std::vector<eden_net::SnapzRec> > strip(1);
            for (const auto& r : R0[0]) if (r.x >> 4 == R0[0][0].x >> 4) strip[0].push_back(r);
            const int n = L->count(line(px, pz));
            MpWorld::startRegions(true);
            asked(px, pz, n + 1);
            lost = 0;
            give(R0, 0, 1);
            run(200);   // past the stall limit
            give(strip, 0, 1);
            run(30);
            std::snprintf(d, sizeof d, "a strip of %zu records: %d of %zu blocks vanished", strip[0].size(), lost, watch.size());
            check(!strip[0].empty() && lost == 0, "leg 9c: ... nor is one behind a first reply without a short frame", d);
            reask();
            give(R0, 0, R0.size());
            run(60);
            check(lost == 0 && hashIs("reconcile2.hash"), "leg 9c: ... and the next answer finds the world whole", d);
        }

        // 9d: an answer later than the 3 s limit, after the player has asked the next point.
        {
            const int qx = px + 128, ex = px + 250;   // ex: a block only the next point's box covers
            auto far_ = [&] { int ty = 0; MpWorld::overlayCell(ex, 33, pz, &ty, nullptr); return ty == TYPE_BRICK; };
            MpWorld::enqueueAction("server", ex, 33, pz, 0, TYPE_BRICK);
            lost = 0;
            reask();
            run(200);   // past the limit
            float wx = X0;
            for (int k = 1; k <= 176; ++k) { eden_console_teleport(wx + 0.5f * (float)k, Y0, Z0); tick(1); }
            const bool next = asked(qx, pz, 1);
            give(R0, 0, R0.size());
            tick(60);
            std::snprintf(d, sizeof d, "asked the next point %d; its block kept %d", (int)next, (int)far_());
            check(next && far_(), "leg 9d: a late answer is not taken for the next point's", d);
            MpWorld::enqueueAction("server", ex, 33, pz, 1, -1);
            for (int k = 176; k-- > 0;) { eden_console_teleport(wx + 0.5f * (float)k, Y0, Z0); tick(1); }
            settle();
        }

        // 9e: signs. A block an answer takes away and the next brings back has its sign again; one a player
        // or the server really removed has not.
        {
            const std::vector<std::vector<eden_net::SnapzRec> > none(1);
            auto answer = [&](const std::vector<std::vector<eden_net::SnapzRec> >& b) { reask(); give(b, 0, b.size()); tick(90); };
            const int sx = (int)X0, sz = (int)Z0;
            answer(none);
            const bool away = t->getLand(sx, sz, 40) == TYPE_NONE && !hasSign();
            answer(R0);
            std::snprintf(d, sizeof d, "away %d, back %d, sign %d", (int)away, lostNow() == 0, (int)hasSign());
            check(away && lostNow() == 0 && hasSign(), "leg 9e: a sign comes back with the block an answer puts back", d);
            t->updateChunks(sx, sz, 40, TYPE_NONE);   // a fire here that the server doesn't have
            const bool burnt = !hasSign();
            answer(R0);
            check(burnt && hasSign(), "leg 9e: ... and after a fire only this client had", "");

            // Really mined by a peer: the server's next answer has air there, then a peer builds anew.
            auto R1 = R0;
            for (auto& f : R1)
                for (auto& r : f) if (r.x == sx && r.y == 40 && r.z == sz) { r.flag = 1; r.type = -1; }
            MpWorld::enqueueAction("peer", sx, 40, sz, 1, -1);
            tick(2);
            const bool mined = t->getLand(sx, sz, 40) == TYPE_NONE && !hasSign();
            answer(R1);
            const bool still = t->getLand(sx, sz, 40) == TYPE_NONE && !hasSign();
            MpWorld::enqueueAction("peer", sx, 40, sz, 0, TYPE_BRICK);
            tick(2);
            const bool rebuilt = t->getLand(sx, sz, 40) == TYPE_BRICK && !hasSign();
            answer(R0);
            std::snprintf(d, sizeof d, "mined %d, still gone after an answer %d, none on the new block %d, nor after the next answer %d",
                          (int)mined, (int)still, (int)rebuilt, (int)!hasSign());
            check(mined && still && rebuilt && !hasSign(), "leg 9e: a block really removed loses its sign for good", d);

            // The server's own removal (an empty SIGNP) while the block is away.
            MpWorld::enqueueSign(sx, 40, sz, 3, 2, 0, "Again");
            tick(2);
            const bool again = hasSign();
            answer(none);
            MpWorld::enqueueSign(sx, 40, sz, 3, 2, 0, "");
            answer(R0);
            check(again && lostNow() == 0 && !hasSign(), "leg 9e: a sign the server removed while its block was away stays gone", "");
        }

        // 9f: after a warp nothing proves an answer is one, so it must say the same twice before it erases.
        {
            const int dx = mp_lattice(dest[0]), dz = mp_lattice(dest[2]);
            eden_console_teleport(dest[0], Y0, dest[2]);
            asked(dx, dz, 1);
            settle();
            const int gx = (int)dest[0] + 7, gz = (int)dest[2] + 40;
            t->updateChunks(gx, gz, 32, TYPE_NONE);
            const int n0 = L->count(line(dx, dz));   // the landing may outlast the 3 s limit
            give(Rd, 0, Rd.size());
            tick(20);
            const bool first = t->getLand(gx, gz, 32) == TYPE_NONE;
            const bool twice = asked(dx, dz, n0 + 1);
            give(Rd, 0, Rd.size());
            tick(30);
            const int after = L->count(line(dx, dz)) - n0;
            tick(300);
            std::snprintf(d, sizeof d, "kept by the first answer %d, asked again %d, reverted by the second %d; asked %d more, then %d",
                          (int)first, (int)twice, t->getLand(gx, gz, 32) == TYPE_GRASS, after, L->count(line(dx, dz)) - n0);
            check(first && twice && t->getLand(gx, gz, 32) == TYPE_GRASS && after == 1 && L->count(line(dx, dz)) == n0 + 1,
                  "leg 9f: after a warp an answer erases only when a second one agrees", d);
        }
        std::snprintf(d, sizeof d, "%zu B, %zu queued", MpWorld::heldBytes(), MpWorld::queuedEvents());
        check(MpWorld::queuedEvents() == 0, "leg 9: nothing is left queued", d);
        if (!quit_to_menu()) return 1;
        delete L;
        MpWorld::clockMs = clock0;
    }

    if (!mp_leg10(rep) || !mp_leg11() || !mp_leg12()) return 1;

    // Nothing a session did reached the save directory (no world file, no thumbnail, no backup slot).
    {
        const std::set<std::string> docs1 = mp_docs_listing();
        std::string extra;
        for (const auto& n : docs1) if (!docs0.count(n)) extra += " " + n;
        check(extra.empty(), "a session writes nothing to the save directory", extra.empty() ? "none" : extra.c_str());
    }
    g_app->setFixedEtime(0.0f);
    std::printf("[eden-mp-replay] %s (%d failure(s))%s\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures,
                g_opt.mpMutate.empty() ? "" : (" [mutation " + g_opt.mpMutate + "]").c_str());
    return g_selftestFailures ? 1 : 0;
}

// --mp-join=HOST[:PORT]: the MP.3b join flow (port/src/seam/MpLink_native.cpp). Interactive: straight from
// the main menu. Headless (run_mp_join): a live gate -- join, wait for play, print the window state, run
// --frames, leave; exit 0 only if the session became playable and left cleanly.
int mp_join_from_args() {
    std::string host = g_opt.mpJoin;
    int port = 27015;
    const size_t c = host.rfind(':');
    if (c != std::string::npos) { port = std::atoi(host.c_str() + c + 1); host.resize(c); }
    return eden_mp_join(host.c_str(), port, g_opt.mpName.c_str(), g_opt.mpType, g_opt.mpPassword.c_str());
}

// MP.4's two-client leg (port/tools/mp-replay.py edits). --mp-edits (the builder): edits near the spawn
// through the intent sites -- a painted build and repaint, a door, a burnt wood block, a TNT blast, a
// mined grass cell, a sign -- then waits for its fires and sends. --mp-hold=FILE (the watcher): plays
// until FILE exists. Both then re-ask their REGION, wait for its reconcile, and print the window hash,
// the session's signs and what they sent; the script compares them with each other and the server.
void mp_wait_ms(Uint32 ms) {
    const Uint64 t0 = SDL_GetTicks();
    while (SDL_GetTicks() - t0 < ms) tick(1);
}
void mp_live_edits(const MpWorld::WindowState& w0) {
    Terrain* t = World::getWorld->terrain;
    Hud* hud = World::getWorld->hud;
    if (g_opt.mpEdits) {
        const Vector p = World::getWorld->player->pos;
        const int bx = (int)p.x + 20, bz = (int)p.z - 30, by = 50, tx = bx + 30, wx = bx + 12;
        hud->blocktype = TYPE_BRICK;
        hud->block_paintcolor = 12;
        MpWorld::intentBuild(bx, bz, by);
        MpWorld::intentPaint(bx, bz, by, 30);
        hud->block_paintcolor = 0;
        hud->blocktype = TYPE_DOOR_TOP;
        MpWorld::intentBuild(bx + 4, bz, by);
        hud->blocktype = TYPE_WOOD;
        MpWorld::intentBuild(wx, bz, by);
        MpWorld::intentBurn(wx, bz, by);
        hud->blocktype = TYPE_BRICK;
        for (int k = -2; k <= 2; k += 4) MpWorld::intentBuild(tx + k, bz, by);   // in the blast
        hud->blocktype = TYPE_TNT;
        MpWorld::intentBuild(tx, bz, by);
        MpWorld::intentBurn(tx, bz, by);
        MpWorld::intentMine(bx, bz + 5, 32);   // natural grass
        SignTool::use(bx, bz, by, 0, 1, 0, 0.0f);
        SignTool::answer(0, "Hello: MP.4");
        if (GLDialog::active()) GLDialog::dismiss();
        tick_until([&] { return !isOnFire(tx, bz, by) && !isOnFire(wx, bz, by); }, 3000, "the builder's fires to burn out");
        check(t->getLand(tx, bz, by) == TYPE_NONE && t->getLand(wx, bz, by) == TYPE_NONE && t->getLand(bx, bz, by) == TYPE_BRICK,
              "edits: the builder's edits landed locally", "");
        mp_wait_ms(1500);   // the net thread writes what is queued
    } else {
        const Uint64 t0 = SDL_GetTicks();
        while (SDL_GetTicks() - t0 < 180000) {
            if (FILE* f = std::fopen(g_opt.mpHold.c_str(), "rb")) { std::fclose(f); break; }
            tick(1);
        }
        mp_wait_ms(1000);
    }
    const MpWorld::WindowState wp = MpWorld::windowState();   // what the relays alone made
    const int r0 = MpWorld::stats().reconciles;
    MpWorld::reaskRegion();
    const bool rec = tick_until([r0] { return MpWorld::stats().reconciles > r0 && MpWorld::queuedEvents() == 0; }, 3000,
                                "the closing reconcile");
    check(rec, "edits: the closing REGION is answered and reconciled", "");
    const MpWorld::WindowState w = MpWorld::windowState();
    const MpWorld::Stats s = MpWorld::stats();
    std::printf("[eden-mp-join] edits role=%s final hash=%016llx cells=%d pre=%016llx/%d (joined %016llx/%d) sent actions=%d "
                "signs=%d peer_applied=%d\n", g_opt.mpEdits ? "builder" : "watcher", (unsigned long long)w.hash, w.cells,
                (unsigned long long)wp.hash, wp.cells, (unsigned long long)w0.hash, w0.cells, s.actionsSent, s.signsSent, s.peerApplied);
    WorldTrailer* tr = World::getWorld->fm->trailer();
    for (size_t i = 0; i < tr->signCount(); ++i) {
        const TrailerSign& sg = tr->sign(i);
        char text[96];
        std::memcpy(text, sg.text, 95);
        text[95] = 0;
        std::printf("[eden-mp-join] sign %d:%d:%d:%d:%d:%d:%s\n", sg.x, sg.z, sg.y, sg.a, sg.b, sg.c, text);   // wire order
    }
    std::fflush(stdout);
}

int run_mp_join() {
    g_selftestTag = "eden-mp-join";
    g_autosave_seconds = 0;
    MpWorld::testEcho = g_opt.mpMutate == "echo";   // MP.4: mp-replay.py edits --mutate echo must fail
    tick(10);
    check(mp_join_from_args() == 1, "the join starts", g_opt.mpJoin.c_str());
    const bool ok = tick_until([] { return game_mode() == 1 && MpWorld::active(); }, 3000,
                               "the session world to be playable");
    check(ok, "the session becomes playable", g_opt.mpJoin.c_str());
    if (ok) {
        const MpWorld::WindowState w = MpWorld::windowState();
        const MpWorld::Stats s = MpWorld::stats();
        std::printf("[eden-mp-join] window hash=%016llx cells=%d ox=%d oz=%d overlay=%zu cells regions=%d replies=%d reconciles=%d\n",
                    (unsigned long long)w.hash, w.cells, w.ox, w.oz, MpWorld::overlayCells(), s.regionsSent, s.repliesComplete,
                    s.reconciles);
        if (g_opt.mpEdits || !g_opt.mpHold.empty()) mp_live_edits(w);
        if (g_opt.mpUnfocusSecs > 0) {
            // QA.8 (U9): an unfocused window keeps the session: the idle branch pumps it at its wait
            // timeout, so after N s the link is still up, nothing queued is left behind and no
            // Disconnected dialog is waiting; the loop slept (<= 20 passes/s) the whole time.
            const int p0 = g_idleMpPumps;
            const int passes = run_unfocused(g_opt.mpUnfocusSecs * 1000.0, nullptr);
            const int pumps = g_idleMpPumps - p0;
            char d[128];
            std::snprintf(d, sizeof d, "(%d s: %d loop passes, %d session pumps)", g_opt.mpUnfocusSecs, passes, pumps);
            std::printf("[eden-mp-join] unfocused %s\n", d);
            check(passes >= 0 && passes <= 20 * g_opt.mpUnfocusSecs, "unfocused: the loop sleeps (<= 20 passes/s)", d);
            check(pumps >= 3 * g_opt.mpUnfocusSecs, "unfocused: the session is pumped at the wait timeout", d);
            tick(30);
            check(MpWorld::active() && MpWorld::link() && !GLDialog::active() && game_mode() == 1,
                  "unfocused: the session is still connected and playing afterwards", d);
            const MpWorld::Stats s2 = MpWorld::stats();
            const int r0 = s2.reconciles;
            MpWorld::reaskRegion();
            check(tick_until([r0] { return MpWorld::stats().reconciles > r0; }, 3000, "a REGION after the unfocused spell"),
                  "unfocused: the server still answers a REGION afterwards", d);
        }
        tick(g_opt.frames);
        check(quit_to_menu() && !MpWorld::active() && !MpWorld::link(), "leaving the session closes it", "");
    }
    std::printf("[eden-mp-join] %s (%d failure(s))\n", g_selftestFailures ? "FAILURES" : "ALL PASS", g_selftestFailures);
    return g_selftestFailures ? 1 : 0;
}

}  // namespace g_mp
}  // namespace harness
