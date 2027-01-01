// NetSelftest.cpp — MP.1/MP.2 gates: `--net-selftest` (framer, base64, SNAPZ codec, socket) and
// `--mp-selftest` (the protocol session). Both run fully offline against an in-process mock
// server on loopback, so every CI leg runs them; with `--server=host:port` (a local
// `edenserver`, see port/tools/mp-live-gate.sh) they add a live leg. No engine, no window.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "MpSession.h"
#include "MpExtras.h"
#include "NetFramer.h"
#include "NetSock.h"
#include "ServerList.h"
#include "Snapz.h"
#include "WireText.h"

using namespace eden_net;

namespace {

int g_checks = 0, g_fail = 0;
const char* g_tag = "net-selftest";

void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) { ++g_fail; std::printf("[%s] FAIL %s\n", g_tag, what); }
}
#define CHECK(c) check((c), #c)

// ---- mock server --------------------------------------------------------------------------

bool readLine(Sock& s, LineFramer& fr, std::string& out, int ms) {
    const int64_t t0 = nowMs();
    char buf[4096];
    for (;;) {
        if (fr.next(out)) return true;
        if (nowMs() - t0 > ms) return false;
        if (!waitReadable(s, 20)) continue;
        const int r = recvSome(s, buf, sizeof buf);
        if (r > 0) fr.feed(buf, (size_t)r);
        else if (r == 0 || r == IO_ERROR) return fr.next(out);
    }
}

void putLine(Sock& s, const std::string& l, size_t chunk = 0) {
    const std::string d = l + "\n";
    if (!chunk) { sendAll(s, d.data(), d.size(), 3000); return; }
    for (size_t i = 0; i < d.size(); i += chunk) {   // dribble, to exercise reassembly
        sendAll(s, d.data() + i, std::min(chunk, d.size() - i), 3000);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

struct Mock {
    Sock ls;
    int port = 0;
    std::thread th;
    bool start(std::function<void(Sock&)> script) {
        if (!tcpListen(0, ls, &port)) return false;
        th = std::thread([this, script] {
            Sock c;
            if (tcpAccept(ls, 5000, c)) { script(c); closeSock(c); }
        });
        return true;
    }
    void finish() { if (th.joinable()) th.join(); }   // happens-before for state the script wrote
    ~Mock() { if (th.joinable()) th.join(); closeSock(ls); }
};

// ---- event collection ---------------------------------------------------------------------

struct Got {
    std::vector<MpSideEvent> side;
    std::vector<MpWorldEvent> world;
    bool has(MpSideEvent::Kind k) const { for (auto& e : side) if (e.kind == k) return true; return false; }
    const MpSideEvent* find(MpSideEvent::Kind k) const { for (auto& e : side) if (e.kind == k) return &e; return nullptr; }
    const MpSideEvent* error() const { return find(MpSideEvent::Error); }
    int count(MpSideEvent::Kind k) const { int n = 0; for (auto& e : side) n += e.kind == k; return n; }
};

// Pump until `done(got)` or timeout.
bool pump(MpSession& s, Got& g, int ms, const std::function<bool(const Got&)>& done) {
    const int64_t t0 = nowMs();
    while (nowMs() - t0 < ms) {
        s.drainSide(g.side);
        s.drainWorld(g.world);
        if (done(g)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    s.drainSide(g.side);
    s.drainWorld(g.world);
    return done(g);
}

bool closedStage(const Got& g) {
    for (auto& e : g.side) if (e.kind == MpSideEvent::Stage && e.stage == MpStage::Closed) return true;
    return false;
}

MpConfig cfgFor(int port) {
    MpConfig c;
    c.host = "127.0.0.1";
    c.port = port;
    c.username = "Sam";
    c.characterType = 3;
    c.password = "pw";
    c.connectTimeoutMs = 2000;
    return c;
}

std::vector<SnapzRec> sampleRecs(int n, int seed) {
    std::vector<SnapzRec> r;
    for (int i = 0; i < n; ++i)
        r.push_back(SnapzRec{65536 + i * 3 - seed, (i * 7 + seed) % 256, 65500 + i, i % 3 == 0 ? 1 : (i % 3 == 1 ? 0 : 3),
                             i % 3 == 0 ? -1 : (i * 5 + seed) % 55});
    return r;
}

bool sameRecs(const std::vector<SnapzRec>& a, const std::vector<SnapzRec>& b) {
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(SnapzRec)));
}

// ---- --net-selftest legs ------------------------------------------------------------------

void legFramer() {
    // Every split point of a three-line stream yields the same lines.
    const std::string stream = "alpha\nbe:ta\r\n\ngamma\n";
    for (size_t cut = 0; cut <= stream.size(); ++cut) {
        LineFramer f;
        std::vector<std::string> got;
        std::string l;
        f.feed(stream.data(), cut);
        while (f.next(l)) got.push_back(l);
        f.feed(stream.data() + cut, stream.size() - cut);
        while (f.next(l)) got.push_back(l);
        if (!(got.size() == 4 && got[0] == "alpha" && got[1] == "be:ta\r" && got[2].empty() && got[3] == "gamma")) {
            check(false, "framer reassembles at every split point");
            return;
        }
    }
    check(true, "framer reassembles at every split point");
    CHECK(kMaxLine == 8192 && kMaxSnapzLine >= kSnapzMaxRecords * kSnapzRecBytes / 3 * 4 + 64);   // the largest frame the codec takes

    LineFramer f(16, 64);   // tiny caps, same logic as 8 KB / 64 MB
    std::string l;
    f.feed("0123456789abcdef\n", 17);   // exactly the cap: accepted
    CHECK(f.next(l) && l.size() == 16);
    f.feed("0123456789abcdefX", 17);    // one past the cap with no newline
    CHECK(!f.next(l) && f.overflowed());
    LineFramer g(16, 64);
    g.feed("SNAPZ:3:", 8);
    std::string big(40, 'A');
    g.feed(big.data(), big.size());
    CHECK(!g.next(l) && !g.overflowed());   // a SNAPZ line may pass the short cap
    g.feed("\n", 1);
    CHECK(g.next(l) && l.size() == 48);
    LineFramer h(16, 64);
    h.feed("SNAPZ:", 6);
    std::string huge(70, 'A');
    h.feed(huge.data(), huge.size());
    CHECK(!h.next(l) && h.overflowed());    // ...but not the SNAPZ cap
    LineFramer w(16, 64);
    std::string whole(30, 'x');
    whole += "\n";
    w.feed(whole.data(), whole.size());
    CHECK(!w.next(l) && w.overflowed());    // an over-long line that arrived complete
}

void legBase64() {
    const char* vec[][2] = {{"", ""}, {"f", "Zg"}, {"fo", "Zm8"}, {"foo", "Zm9v"}, {"foob", "Zm9vYg"}, {"fooba", "Zm9vYmE"}, {"foobar", "Zm9vYmFy"}};
    bool ok = true;
    for (auto& v : vec) {
        std::string d;
        ok = ok && base64Encode(v[0], std::strlen(v[0])) == v[1] && base64Decode(v[1], std::strlen(v[1]), d) && d == v[0];
    }
    check(ok, "base64 RFC 4648 vectors (unpadded)");
    std::string d;
    CHECK(base64Decode("Zm9vYg==", 8, d) && d == "foob");   // padding tolerated
    CHECK(!base64Decode("Zm9v!g", 6, d));
    CHECK(!base64Decode("Zm9vY", 5, d));                     // length % 4 == 1
    std::string all;
    for (int i = 0; i < 256; ++i) all += (char)i;
    CHECK(base64Decode(base64Encode(all.data(), all.size()).c_str(), base64Encode(all.data(), all.size()).size(), d) && d == all);
}

void legSnapz() {
    std::vector<SnapzRec> out;
    const char* why = nullptr;
    for (int n : {0, 1, 7, 3000}) {
        const auto in = sampleRecs(n, n);
        const std::string line = encodeSnapzLine(in.data(), in.size(), n == 7 ? 6 : 1);
        CHECK(parseSnapzLine(line, out, &why) && sameRecs(in, out));
    }
    CHECK(parseSnapzLine("SNAPZ:0:", out, &why) && out.empty());   // the server's empty-region frame
    const auto in = sampleRecs(40, 1);
    std::string line = encodeSnapzLine(in.data(), in.size());
    std::string lie = "SNAPZ:41" + line.substr(line.find(':', 6));
    CHECK(!parseSnapzLine(lie, out, &why));                       // count longer than payload
    lie = "SNAPZ:39" + line.substr(line.find(':', 6));
    CHECK(!parseSnapzLine(lie, out, &why));                       // count shorter than payload
    CHECK(!parseSnapzLine(line.substr(0, line.size() - 6), out, &why));   // truncated stream
    CHECK(!parseSnapzLine("SNAPZ:x:AAAA", out, &why));
    CHECK(!parseSnapzLine("SNAPZ:99999999999:AAAA", out, &why));
    // A bomb: 4M records claimed, a tiny payload that cannot hold them.
    const std::vector<SnapzRec> zeros(1);
    const std::string tiny = encodeSnapzLine(zeros.data(), 1, 9);
    CHECK(!parseSnapzLine("SNAPZ:4000000" + tiny.substr(tiny.find(':', 6)), out, &why));
    // Reply order across cells is the server's; the codec must not reorder.
    const auto many = sampleRecs(500, 9);
    CHECK(parseSnapzLine(encodeSnapzLine(many.data(), many.size()), out, &why) && sameRecs(many, out));
}

void legSocket() {
    startup();
    // Loopback round trip with the server dribbling a long SNAPZ line in odd chunks.
    const auto recs = sampleRecs(3000, 4);
    const std::string snap = encodeSnapzLine(recs.data(), recs.size());
    Mock m;
    CHECK(m.start([&](Sock& c) {
        putLine(c, "hello:world", 3);
        std::string both = "second\n" + snap + "\nthird\n";
        for (size_t i = 0; i < both.size(); i += 1301) sendAll(c, both.data() + i, std::min<size_t>(1301, both.size() - i), 3000);
        LineFramer fr;
        std::string l;
        if (readLine(c, fr, l, 3000)) putLine(c, "echo:" + l);
    }));
    Sock s;
    int ms = -1;
    CHECK(tcpConnect("127.0.0.1", m.port, 2000, s, &ms) == CONN_OK && ms >= 0 && s.valid());
    LineFramer fr;
    std::string l;
    CHECK(readLine(s, fr, l, 3000) && l == "hello:world");
    CHECK(readLine(s, fr, l, 3000) && l == "second");
    std::vector<SnapzRec> got;
    const char* why = nullptr;
    CHECK(readLine(s, fr, l, 3000) && parseSnapzLine(l, got, &why) && sameRecs(recs, got));
    CHECK(readLine(s, fr, l, 3000) && l == "third");
    putLine(s, "ping");
    CHECK(readLine(s, fr, l, 3000) && l == "echo:ping");
    CHECK(!readLine(s, fr, l, 300));   // peer closed: no more lines
    CHECK(recvSome(s, &ms, 1) == 0 || recvSome(s, &ms, 1) == IO_ERROR);
    closeSock(s);

    // Connect failures map to their own codes.
    int deadPort = 0;
    { Sock t; tcpListen(0, t, &deadPort); closeSock(t); }
    Sock d;
    CHECK(tcpConnect("127.0.0.1", deadPort, 6000, d) == CONN_REFUSED);   // Windows reports a closed loopback port only after ~2 s of SYN retries
    CHECK(tcpConnect("no-such-host.invalid", 27015, 2000, d) == CONN_DNS);
}

// QA.15 (A3-07): download ceilings, through the fixture path of Net_native.cpp (same on_data as the real backends).
extern "C" {
void eden_net_set_fixture_root(const char* dir);
int  eden_net_fetch(const char* url, const char* destPath, long long maxBytes);
int  eden_net_poll(int job, long long* got, long long* total);
const char* eden_net_error(int job);
void eden_net_release(int job);
}

int runFetch(const char* url, const char* dest, long long maxBytes, std::string* err) {
    const int j = eden_net_fetch(url, dest, maxBytes);
    if (!j) return -2;
    int st = 0;
    for (int i = 0; i < 5000 && (st = eden_net_poll(j, nullptr, nullptr)) == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (err) *err = eden_net_error(j);
    eden_net_release(j);
    return st;
}

void legDownloadCeilings() {
    namespace fs = std::filesystem;
    const fs::path root = fs::current_path() / "net-ceilings-tmp";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "h", ec);
    {   // a 3 MB "endless" body
        FILE* f = std::fopen((root / "h" / "big").string().c_str(), "wb");
        std::vector<char> z(1 << 20, 'x');
        if (f) { for (int i = 0; i < 3; ++i) std::fwrite(z.data(), 1, z.size(), f); std::fclose(f); }
    }
    eden_net_set_fixture_root(root.string().c_str());
    const std::string dest = (root / "out.bin").string();
    std::string err;
    CHECK(runFetch("http://h/big", dest.c_str(), 1 << 20, &err) == -1 && err == "the download is too big");
    CHECK(!fs::exists(dest) && !fs::exists(dest + ".part"));          // aborted: nothing left behind
    CHECK(runFetch("http://h/big", nullptr, 1 << 20, &err) == -1 && err == "the reply is too big");
    CHECK(runFetch("http://h/big", dest.c_str(), 0, &err) == 1 && fs::exists(dest));   // 0 = no cap for a file
    fs::remove(dest, ec);
    CHECK(runFetch("http://h/big", dest.c_str(), 4ll << 20, &err) == 1);
    fs::remove(dest, ec);
#if defined(_WIN32)
    _putenv_s("EDEN_TEST_FREE_BYTES", "1000");
#else
    setenv("EDEN_TEST_FREE_BYTES", "1000", 1);
#endif
    CHECK(runFetch("http://h/big", dest.c_str(), 0, &err) == -1 && err == "stopped: the disk is nearly full");
    CHECK(!fs::exists(dest) && !fs::exists(dest + ".part"));
#if defined(_WIN32)
    _putenv_s("EDEN_TEST_FREE_BYTES", "");
#else
    unsetenv("EDEN_TEST_FREE_BYTES");
#endif
    eden_net_set_fixture_root(nullptr);
    fs::remove_all(root, ec);
}

void legLiveNet(const std::string& server) {
    const size_t c = server.rfind(':');
    const std::string host = server.substr(0, c);
    const int port = c == std::string::npos ? 27015 : std::atoi(server.c_str() + c + 1);
    Sock s;
    CHECK(tcpConnect(host.c_str(), port, 3000, s) == CONN_OK);
    if (!s.valid()) return;
    LineFramer fr;
    std::string l;
    putLine(s, "PING");
    CHECK(readLine(s, fr, l, 3000) && l == "PONG");
    putLine(s, "JOIN:NetSelf:0::zr");
    putLine(s, "SIGNQ");
    putLine(s, "REGION:65536:65536");
    bool welcome = false, caps = false, snapz = false;
    for (int i = 0; i < 40 && !(welcome && caps && snapz); ++i) {
        if (!readLine(s, fr, l, 3000)) break;
        if (l.compare(0, 18, "[Server] Welcome, ") == 0) welcome = true;
        else if (l == "CAPS:region") caps = true;
        else if (l.compare(0, 6, "SNAPZ:") == 0) {
            std::vector<SnapzRec> r;
            const char* why = nullptr;
            check(parseSnapzLine(l, r, &why), "live SNAPZ frame decodes");
            snapz = true;
        }
    }
    CHECK(welcome);
    CHECK(caps);
    CHECK(snapz);
    closeSock(s);
}

// ---- --mp-selftest legs -------------------------------------------------------------------

void legJoin() {
    const auto r1 = sampleRecs(3000, 1), r2 = sampleRecs(120, 2);
    std::vector<std::string> seen;   // what the client sent, in order
    Mock m;
    CHECK(m.start([&](Sock& c) {
        LineFramer fr;
        std::string l;
        for (int i = 0; i < 3 && readLine(c, fr, l, 3000); ++i) seen.push_back(l);
        putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
        putLine(c, "[Server] Be nice.");
        putLine(c, "[Server] The name Sam is already in use; you are Sam-2.");
        putLine(c, "CAPS:region");
        putLine(c, "SPAWN:65536.00:34.00:65540.50");
        putLine(c, "SIGNP:server:65530:33:65531:1:0:2:Hello: a sign", 7);
        putLine(c, encodeSnapzLine(r1.data(), r1.size()), 997);
        putLine(c, encodeSnapzLine(r2.data(), r2.size()));
        putLine(c, "[Bob (T2)] hi: there");
        putLine(c, "POSVEL:Bob:2:100.00:34.00:200.50:1.00:0.00:-1.50");
        putLine(c, "POS:Bob:2:1.00:2.00:3.00");
        putLine(c, "VEL:Bob:2:4.00:5.00:6.00");
        putLine(c, "ACTION:Bob:2:65540:33:65541:3:17");
        putLine(c, "ACTION:server:0:65540:33:65541:1");
        putLine(c, "WHATEVER:ignored");
        // Lines a newer server relays (command blocks, PvP): this client ignores them, no event, no error.
        putLine(c, "CMDP:Bob:65540:34:65541:@step;say hi: there");
        putLine(c, "CMDP:Bob:65540:34:65541:");
        putLine(c, "CMDA:Bob:65540:34:65541");
        putLine(c, "CMDQ");
        putLine(c, "PVPMODE:1");
        putLine(c, "PVPHP:Bob:80");
        putLine(c, "PVPKO:Bob:Sam");
        putLine(c, "SIGNP:server:65530:33:65531:1:0:2:");   // empty text: a removal, passed on as one
        while (readLine(c, fr, l, 4000)) {
            seen.push_back(l);
            if (l == "PING") putLine(c, "PONG");
            if (l == "MSG:last: line") break;
        }
    }));
    MpSession s;
    MpConfig cfg = cfgFor(m.port);
    cfg.pingIntervalMs = 100;
    CHECK(s.start(cfg));
    Got g;
    CHECK(pump(s, g, 5000, [](const Got& x) { return x.count(MpSideEvent::Pong) >= 1 && x.world.size() >= 6; }));
    const bool cleanSoFar = !g.error();
    s.sendChat("hello: world");
    s.sendAction(65540, 33, 65541, 0, 17);
    s.sendAction(65540, 33, 65541, 1, 5);   // mine carries no payload
    s.sendPosVel(1, 2, 3, 0, 0, 0);
    s.sendChat("last: line");
    pump(s, g, 800, [](const Got&) { return false; });
    s.stop();
    pump(s, g, 100, [](const Got&) { return false; });

    CHECK(seen.size() >= 3 && seen[0] == "JOIN:Sam:3:pw:zr" && seen[1] == "SIGNQ" && seen[2] == "REGION:65536:65536");
    auto sent = [&](const char* l) { for (auto& x : seen) if (x == l) return true; return false; };
    CHECK(sent("MSG:hello: world"));
    CHECK(sent("ACTION:65540:33:65541:0:17"));
    CHECK(sent("ACTION:65540:33:65541:1"));
    CHECK(sent("POSVEL:1.00:2.00:3.00:0.00:0.00:0.00"));
    CHECK(sent("PING"));

    // Stages go Connecting, Joining, Receiving in order.
    std::vector<MpStage> st;
    for (auto& e : g.side) if (e.kind == MpSideEvent::Stage) st.push_back(e.stage);
    CHECK(st.size() >= 3 && st[0] == MpStage::Connecting && st[1] == MpStage::Joining && st[2] == MpStage::Receiving);
    const MpSideEvent* w = g.find(MpSideEvent::Welcome);
    CHECK(w && w->name == "Sam" && w->type == 3);
    const MpSideEvent* rn = g.find(MpSideEvent::Renamed);
    CHECK(rn && rn->text == "Sam-2");
    CHECK(g.has(MpSideEvent::Caps));
    const MpSideEvent* sp = g.find(MpSideEvent::Spawn);
    CHECK(sp && sp->v[0] == 65536.0 && sp->v[1] == 34.0 && sp->v[2] == 65540.5);
    CHECK(g.count(MpSideEvent::Pong) >= 1);
    CHECK(cleanSoFar);

    bool motd = false, bob = false;
    for (auto& e : g.side)
        if (e.kind == MpSideEvent::Chat) {
            if (e.fromServer && e.text == "Be nice.") motd = true;
            if (!e.fromServer && e.name == "Bob" && e.type == 2 && e.text == "hi: there") bob = true;
        }
    CHECK(motd);
    CHECK(bob);
    int posvel = 0, pos = 0, vel = 0;
    for (auto& e : g.side)
        if (e.kind == MpSideEvent::Peer) {
            if (e.peerVerb == 2 && e.name == "Bob" && e.v[0] == 100 && e.v[2] == 200.5 && e.v[3] == 1 && e.v[5] == -1.5) ++posvel;
            if (e.peerVerb == 0 && e.v[2] == 3) ++pos;
            if (e.peerVerb == 1 && e.v[3] == 4 && e.v[5] == 6) ++vel;
        }
    CHECK(posvel == 1 && pos == 1 && vel == 1);

    // World stream: signp, two snapz frames, two actions, then the empty signp — in server order.
    // The CMD*/PVP* lines between them add nothing.
    std::vector<MpWorldEvent> sn;
    int signs = 0, acts = 0;
    bool order = true;
    int idx = 0;
    for (auto& e : g.world) {
        if (e.kind == MpWorldEvent::SignP) {
            ++signs;
            order = order && (idx == 0 || idx == 5);
            CHECK(e.who == "server" && e.x == 65530 && e.y == 33 && e.z == 65531 && e.sc == 2 &&
                  e.text == (idx == 0 ? "Hello: a sign" : ""));
        }
        else if (e.kind == MpWorldEvent::Snapz) { sn.push_back(e); order = order && idx >= 1 && idx <= 2; }
        else { ++acts; order = order && idx >= 3 && idx <= 4; }
        ++idx;
    }
    CHECK(order && signs == 2 && acts == 2 && sn.size() == 2 && g.world.size() == 6);
    bool leaked = false;   // an ignored line must not surface as chat either
    for (auto& e : g.side)
        if (e.kind == MpSideEvent::Chat && (e.text.find("CMD") != std::string::npos || e.text.find("PVP") != std::string::npos)) leaked = true;
    CHECK(!leaked);
    CHECK(sn.size() == 2 && sameRecs(r1, sn[0].recs) && sameRecs(r2, sn[1].recs));
    bool a1 = false, a2 = false;
    for (auto& e : g.world)
        if (e.kind == MpWorldEvent::Action) {
            if (e.who == "Bob" && e.type == 2 && e.x == 65540 && e.mode == 3 && e.extra == 17) a1 = true;
            if (e.who == "server" && e.mode == 1 && e.extra == -1) a2 = true;
        }
    CHECK(a1 && a2);
    CHECK(s.snapzRecords() == r1.size() + r2.size());
}

// One scripted refusal / failure; returns the session's Error (or null) once Closed.
struct Outcome { Got g; MpError err = MpError::None; std::string text; bool errored = false; };

Outcome runScript(const std::function<void(Sock&)>& script, const std::function<void(MpConfig&)>& tweak = nullptr) {
    Mock m;
    m.start(script);
    MpSession s;
    MpConfig cfg = cfgFor(m.port);
    if (tweak) tweak(cfg);
    s.start(cfg);
    Outcome o;
    pump(s, o.g, 6000, closedStage);
    if (const MpSideEvent* e = o.g.error()) { o.errored = true; o.err = e->err; o.text = e->text; }
    return o;
}

void drain(Sock& c) { LineFramer fr; std::string l; readLine(c, fr, l, 3000); }   // JOIN

void legErrors() {
    Outcome o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Server full."); });
    CHECK(o.errored && o.err == MpError::ServerFull);

    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Wrong password."); });
    CHECK(o.errored && o.err == MpError::WrongPassword);

    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Invalid name (too long)."); });
    CHECK(o.errored && o.err == MpError::InvalidName && o.text == "too long");

    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Maintenance, back soon."); },
                  nullptr);
    CHECK(o.errored && o.err == MpError::ServerClosed && o.text == "Maintenance, back soon.");

    o = runScript([](Sock& c) { drain(c); });   // closes at once with nothing said
    CHECK(o.errored && o.err == MpError::ServerClosed && o.text.empty());

    o = runScript([](Sock& c) { drain(c); std::this_thread::sleep_for(std::chrono::milliseconds(1500)); },
                  [](MpConfig& c) { c.welcomeTimeoutMs = 400; });
    CHECK(o.errored && o.err == MpError::NoWelcome);

    // After the welcome a close is Lost, with one terminal Error only.
    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Welcome, Sam! (Character Type: 3)"); });
    CHECK(o.errored && o.err == MpError::Lost && o.g.count(MpSideEvent::Error) == 1 && o.g.has(MpSideEvent::Welcome));

    // MPR.7: a refusal whose socket is held open and silent (a ban) is told at once; any other last line at the timeout.
    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] You are banned from this server."); std::this_thread::sleep_for(std::chrono::milliseconds(1500)); },
                  [](MpConfig& c) { c.welcomeTimeoutMs = 400; });
    CHECK(o.errored && o.err == MpError::ServerClosed && o.text == "You are banned from this server.");
    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Not today."); std::this_thread::sleep_for(std::chrono::milliseconds(1500)); },
                  [](MpConfig& c) { c.welcomeTimeoutMs = 400; });
    CHECK(o.errored && o.err == MpError::NoWelcome && o.text == "Not today.");
    // MPR.7: a kick's reason comes with the error; a line that has nothing to do with it does not.
    const std::string hi = "[Server] Welcome, Sam! (Character Type: 3)";
    o = runScript([&](Sock& c) { drain(c); putLine(c, hi); putLine(c, "[Server] You were kicked by the operator."); });
    CHECK(o.errored && o.err == MpError::Lost && o.g.error()->name == "You were kicked by the operator.");
    o = runScript([&](Sock& c) { drain(c); putLine(c, hi); putLine(c, "[Server] Eve has left."); });
    CHECK(o.errored && o.err == MpError::Lost && o.g.error()->name.empty());

    // PONG silence past the limit is Lost too (the mock stays up and says nothing).
    o = runScript([](Sock& c) {
        drain(c);
        putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    }, [](MpConfig& c) { c.pingIntervalMs = 100; c.pongSilenceMs = 500; });
    CHECK(o.errored && o.err == MpError::Lost && o.text.find("no reply") != std::string::npos);

    // A corrupt SNAPZ and an oversize line are protocol errors, not crashes.
    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Welcome, Sam! (Character Type: 3)"); putLine(c, "SNAPZ:5:AAAA"); });
    CHECK(o.errored && o.err == MpError::Protocol);
    o = runScript([](Sock& c) {
        drain(c);
        std::string junk(9000, 'j');
        putLine(c, junk);
    });
    CHECK(o.errored && o.err == MpError::Protocol);
    o = runScript([](Sock& c) { drain(c); putLine(c, "[Server] Welcome, Sam! (Character Type: 3)"); },
                  [](MpConfig& c) { c.worldQueueCapBytes = 100; });   // cap is only hit by world events
    CHECK(o.errored && o.err == MpError::Lost);
    {
        const auto big = sampleRecs(50, 3);
        o = runScript([&](Sock& c) {
            drain(c);
            putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
            putLine(c, encodeSnapzLine(big.data(), big.size()));
        }, [](MpConfig& c) { c.worldQueueCapBytes = 100; });
        CHECK(o.errored && o.err == MpError::TooMuchData);
    }

    // Connect failures.
    int deadPort = 0;
    { Sock t; tcpListen(0, t, &deadPort); closeSock(t); }
    {
        MpSession s;
        MpConfig cfg = cfgFor(deadPort);
        cfg.connectTimeoutMs = 6000;   // Windows reports a closed loopback port only after ~2 s of SYN retries
        s.start(cfg);
        Got g;
        pump(s, g, 9000, closedStage);
        CHECK(g.error() && g.error()->err == MpError::Refused);
        MpSession s2;
        cfg.host = "no-such-host.invalid";
        s2.start(cfg);
        Got g2;
        pump(s2, g2, 8000, closedStage);
        CHECK(g2.error() && g2.error()->err == MpError::Dns);
    }
    // MPR.7: a name whose first address never answers (192.0.2.1, reserved for examples) still connects to its second.
    {
        Mock m;
        m.start([](Sock& c) { drain(c); });
        g_testConnectFirst = "192.0.2.1";
        Sock s;
        const ConnErr e = tcpConnect("127.0.0.1", m.port, 2500, s);
        g_testConnectFirst = nullptr;
        CHECK(e == CONN_OK);
        closeSock(s);
        if (e != CONN_OK && tcpConnect("127.0.0.1", m.port, 1000, s) == CONN_OK) closeSock(s);   // lets the mock end
    }
    // Bad input never reaches the network.
    {
        MpSession s;
        MpConfig cfg = cfgFor(1);
        cfg.username = "a:b";
        CHECK(!s.start(cfg));
        Got g;
        pump(s, g, 50, [](const Got&) { return false; });
        CHECK(g.error() && g.error()->err == MpError::BadInput);
        cfg.username = "ok";
        cfg.password = "x:y";
        CHECK(!s.start(cfg));
    }
    // characterType is clamped to 0..10 on the wire.
    std::string join;
    Mock m;
    m.start([&](Sock& c) { LineFramer fr; readLine(c, fr, join, 3000); });
    MpSession s;
    MpConfig cfg = cfgFor(m.port);
    cfg.characterType = 99;
    cfg.password.clear();
    s.start(cfg);
    Got g;
    pump(s, g, 3000, closedStage);
    m.finish();
    CHECK(join == "JOIN:Sam:10::zr");
}

// ---- Q.6: memory caps and a non-blocking cancel -------------------------------------------

void legRobustness() {
    // The framer frees a big line's buffer once it is consumed (F21: it kept up to 64 MB).
    {
        LineFramer f;
        std::string big = "SNAPZ:1:" + std::string(size_t(3) << 20, 'A') + "\n";
        f.feed(big.data(), big.size());
        std::string l;
        CHECK(f.next(l) && l.size() == big.size() - 1);
        CHECK(f.capacity() <= kShrinkAbove);
    }
    // ACTION and SIGNP count against the cap too, not only SNAPZ.
    {
        Outcome o = runScript([](Sock& c) {
            drain(c);
            putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
            putLine(c, "ACTION:bob:1:10:20:30:0:5");
        }, [](MpConfig& c) { c.worldQueueCapBytes = 100; });
        CHECK(o.errored && o.err == MpError::TooMuchData);
    }
    // The cap spans drains: what the consumer still holds (setHeldBytes) counts. Two frames 300 ms
    // apart, each under the cap; drained between them, so only the held bytes can trip it.
    const auto recs = sampleRecs(200, 5);
    MpWorldEvent probe;
    probe.kind = MpWorldEvent::Snapz;
    probe.recs = recs;
    const size_t one = MpSession::eventBytes(probe);
    for (int hold = 0; hold < 2; ++hold) {
        Mock m;
        m.start([&](Sock& c) {
            drain(c);
            putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
            putLine(c, encodeSnapzLine(recs.data(), recs.size()));
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            putLine(c, encodeSnapzLine(recs.data(), recs.size()));
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        });
        MpSession s;
        MpConfig cfg = cfgFor(m.port);
        cfg.worldQueueCapBytes = one + one / 2;
        s.start(cfg);
        Got g;
        size_t held = 0;
        const int64_t t0 = nowMs();
        while (nowMs() - t0 < 3000 && !closedStage(g)) {
            s.drainSide(g.side);
            std::vector<MpWorldEvent> w;
            if (s.drainWorld(w)) {
                for (auto& e : w) held += MpSession::eventBytes(e);
                if (hold) s.setHeldBytes(held);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        s.drainSide(g.side);
        const bool tooMuch = g.error() && g.error()->err == MpError::TooMuchData;
        if (hold) check(tooMuch, "held bytes count against the cap across drains");
        else check(!tooMuch && held == 2 * one, "without held bytes two drained frames fit");
    }
    // MPR.6: ... and with nothing more arriving: applied, a hostile frame can take more room than it did queued.
    {
        Mock m;
        m.start([](Sock& c) {
            drain(c);
            putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        });
        MpSession s;
        MpConfig cfg = cfgFor(m.port);
        cfg.worldQueueCapBytes = 1000;
        s.start(cfg);
        Got g;
        pump(s, g, 1000, [](const Got& x) { return x.count(MpSideEvent::Welcome) > 0; });
        s.setHeldBytes(1001);
        pump(s, g, 1000, closedStage);
        check(g.error() && g.error()->err == MpError::TooMuchData, "held bytes past the cap end the session with no new data");
    }
    // QA.8 (A3-08): a chat flood while the consumer is paused (an unfocused window that stopped
    // pumping, a long stall) ends the session at the side cap instead of growing without bound; the
    // same flood drained as it arrives fits.
    for (int paused = 0; paused < 2; ++paused) {
        Mock m;
        m.start([](Sock& c) {
            drain(c);
            putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
            const std::string body(1000, 'x');
            for (int i = 0; i < 200; ++i) {
                putLine(c, "[Bob (T2)] " + body);
                if (i % 20 == 19) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        });
        MpSession s;
        MpConfig cfg = cfgFor(m.port);
        cfg.sideQueueCapBytes = 64 << 10;   // ~55 of the 200 lines
        s.start(cfg);
        Got g;
        if (paused) std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        pump(s, g, 3000, closedStage);
        const bool tooMuch = g.error() && g.error()->err == MpError::TooMuchData;
        if (paused) {
            check(tooMuch, "a chat flood into a paused consumer hits the side cap");
            check(g.count(MpSideEvent::Chat) * (sizeof(MpSideEvent) + 1000 + 3) <= (64 << 10),
                  "the side queue never held more than its cap");
        } else {
            check(!tooMuch && g.count(MpSideEvent::Chat) == 200, "the same flood drained as it arrives fits");
        }
    }
    // F20: detach() returns at once, even mid-connect; the thread finishes alone and frees the session.
    {
        auto s = std::make_shared<MpSession>();
        MpConfig cfg = cfgFor(9);
        cfg.host = "10.255.255.1";   // unroutable: the connect hangs to its timeout (or fails fast)
        cfg.connectTimeoutMs = 1500;
        std::weak_ptr<MpSession> wk = s;
        s->start(cfg);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const int64_t t0 = nowMs();
        s->detach();
        s.reset();
        check(nowMs() - t0 < 100, "detach returns without waiting for the connect");
        const int64_t t1 = nowMs();
        while (!wk.expired() && nowMs() - t1 < 4000) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        check(wk.expired(), "a detached session frees itself when its thread ends");
    }
    // A stack session can't be kept alive by its thread: detach() falls back to a join.
    {
        int deadPort = 0;
        { Sock t; tcpListen(0, t, &deadPort); closeSock(t); }
        MpSession s;
        s.start(cfgFor(deadPort));
        s.detach();
        CHECK(s.stage() == MpStage::Closed);
    }
}

// MPR.4: the network thread stands still (a suspended app, a closed lid) while the server doesn't.
void legSuspend() {
    // Longer than the PONG limit, and the server still there: the session goes on.
    {
        Mock m;
        std::atomic<bool> stalled{false};
        m.start([&](Sock& c) {
            LineFramer fr;
            std::string l;
            readLine(c, fr, l, 2000);
            putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
            const int64_t t0 = nowMs();
            while (nowMs() - t0 < 3500)
                if (readLine(c, fr, l, 50) && l == "PING" && !stalled) putLine(c, "PONG");
        });
        MpSession s;
        MpConfig cfg = cfgFor(m.port);
        cfg.pingIntervalMs = 100;
        cfg.pongSilenceMs = 800;
        cfg.suspendGapMs = 500;
        s.start(cfg);
        Got g;
        pump(s, g, 2000, [](const Got& k) { return k.has(MpSideEvent::Pong); });
        stalled = true;   // what it asks now is answered only by the pause's end
        s.testStallMs = 1200;
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        stalled = false;
        const int pongs = g.count(MpSideEvent::Pong);
        pump(s, g, 1200, [&](const Got& k) { return k.error() || k.count(MpSideEvent::Pong) >= pongs + 3; });
        check(!g.error() && g.count(MpSideEvent::Pong) >= pongs + 3, "a pause longer than the PONG limit doesn't end a live session");
        s.stop();
    }
    // The link was reset meanwhile, and the first thing this end does is send: the loss still has a reason to show.
    {
        Mock m;
        m.start([](Sock& c) {
            LineFramer fr;
            std::string l;
            readLine(c, fr, l, 2000);
            putLine(c, "[Server] Welcome, Sam! (Character Type: 3)");
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        });   // closed with unread PINGs: a reset
        MpSession s;
        MpConfig cfg = cfgFor(m.port);
        cfg.pingIntervalMs = 50;
        s.start(cfg);
        Got g;
        pump(s, g, 2000, [](const Got& k) { return k.has(MpSideEvent::Welcome); });
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        s.testStallMs = 700;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        m.finish();
        s.sendSignQ();
        pump(s, g, 3000, closedStage);
        check(g.error() && g.error()->err == MpError::Lost && !g.error()->text.empty(), "a send that finds the link reset says why the session ended");
    }
    // Playing after the link is gone is not a stage.
    {
        int deadPort = 0;
        { Sock t; tcpListen(0, t, &deadPort); closeSock(t); }
        MpSession s;
        s.start(cfgFor(deadPort));
        Got g;
        pump(s, g, 3000, closedStage);
        s.setPlaying();
        check(s.stage() == MpStage::Closed, "a closed session stays closed");
    }
}

// ---- MP.6: servers.txt and the probe ------------------------------------------------------

void legServerList() {
    std::string h, err;
    int p = 0;
    CHECK(parseAddress("castle.example", h, p, &err) && h == "castle.example" && p == 27015);
    CHECK(parseAddress(" 10.0.0.2:27016 ", h, p, &err) && h == "10.0.0.2" && p == 27016);
    CHECK(parseAddress("[::1]:9", h, p, &err) && h == "::1" && p == 9);
    CHECK(parseAddress("[::1]", h, p, &err) && h == "::1" && p == 27015);
    CHECK(!parseAddress("", h, p, &err) && err == "Enter an address");
    CHECK(!parseAddress("a b", h, p, &err) && err == "No spaces in an address");
    CHECK(!parseAddress("host:0", h, p, &err) && err == "Port must be 1-65535");
    CHECK(!parseAddress("host:65536", h, p, &err) && err == "Port must be 1-65535");
    CHECK(!parseAddress("host:", h, p, &err));
    CHECK(!parseAddress("::1:5", h, p, &err));
    CHECK(!parseAddress(std::string(254, 'a'), h, p, &err));
    CHECK(nameProblem("Sam").empty());
    CHECK(!nameProblem("").empty() && !nameProblem(std::string(21, 'a')).empty());
    CHECK(!nameProblem("a:b").empty() && !nameProblem("[x]").empty() && !nameProblem(" a").empty());
    CHECK(!nameProblem("Server").empty() && !nameProblem("caf\xC3\xA9").empty());

    // Round trip: unknown cache keys and unparsable lines survive, order is kept, specials escape.
    const std::string text =
        "emod-servers 1\n"
        "Castle\tcastle.example\t27015\tpw\tname=Castle Build;players=12;max=64;locked=1;flags=tf;motd=Hi%3B there;seen=1700000000;zz=keep\n"
        "a line from a newer Emod\n"
        "LAN\t192.168.1.20\t27016\t\tlocked=?\n";
    ServerFile f;
    CHECK(parseServers(text, f));
    CHECK(f.count() == 2 && f.lines.size() == 3 && !f.lines[1].parsed);
    const ServerEntry* a = f.at(0);
    CHECK(a && a->label == "Castle" && a->password == "pw" && a->cache.name == "Castle Build" && a->cache.players == 12 &&
          a->cache.max == 64 && a->cache.locked == 1 && a->cache.flags == "tf" && a->cache.motd == "Hi; there" &&
          a->cache.seen == 1700000000 && a->cache.extra.size() == 1 && a->cache.extra[0].first == "zz");
    const ServerEntry* b = f.at(1);
    CHECK(b && b->port == 27016 && b->cache.locked == -1 && b->password.empty());
    CHECK(formatServers(f) == text);
    CHECK(f.move(1, -1) && f.at(0)->label == "LAN" && f.lines[1].raw == "a line from a newer Emod");
    f.remove(0);
    CHECK(f.count() == 1 && f.at(0)->label == "Castle" && f.lines.size() == 2);
    ServerEntry e;
    e.label = "Tab\there";
    e.host = "x";
    e.cache.motd = "a=b;c%";
    f.add(e);
    ServerFile g;
    CHECK(parseServers(formatServers(f), g) && g.count() == 2 && g.at(1)->label == "Tab here" && g.at(1)->cache.motd == "a=b;c%");
    CHECK(!parseServers("nope\n", g));

    ServerInfo i;
    CHECK(parseInfoLine("INFO:rev=1:name=Castle:players=3:max=64:locked=0:flags=t:new=x:motd=Hi: all\x01", i));
    CHECK(i.name == "Castle" && i.players == 3 && i.max == 64 && i.locked == 0 && i.flags == "t" && i.motd == "Hi: all");
    CHECK(!parseInfoLine("[Server] hi", i));
    // K.3: `mods=` (the server's mod-list hash); absent = vanilla, any client may join.
    CHECK(i.mods.empty() && modsCompatible(i, ""));
    const std::string mh(64, 'a');
    CHECK(parseInfoLine("INFO:rev=2:name=M:mods=" + mh + ":motd=", i) && i.mods == mh);
    CHECK(!modsCompatible(i, "") && modsCompatible(i, mh));
    CHECK(parseInfoLine("INFO:rev=2:mods=XYZ:motd=", i) && i.mods == "?" && !modsCompatible(i, ""));
    ServerFile mf;
    ServerEntry me;
    me.host = "m";
    me.cache.mods = mh;
    mf.add(me);
    ServerFile mg;
    CHECK(parseServers(formatServers(mf), mg) && mg.at(0)->cache.mods == mh);
}

void legProbe() {
    // INFO answered: Online with every field; the first (only) line the server sees is INFO.
    std::string first;
    {
        Mock m;
        m.start([&](Sock& c) {
            LineFramer fr;
            readLine(c, fr, first, 2000);
            putLine(c, "INFO:rev=1:name=Mock:players=2:max=64:locked=1:flags=:motd=Welcome!");
        });
        ProbeResult r = probeServer("127.0.0.1", m.port);
        CHECK(r.status == ProbeStatus::Online && r.hasInfo && r.info.name == "Mock" && r.info.players == 2 &&
              r.info.locked == 1 && r.info.motd == "Welcome!" && r.pingMs >= 0);
    }
    CHECK(first == "INFO");
    // Silent (an official server, or ewb-server before MP.9 / --no-info): the fallback row, in ≤ 1.5 s.
    {
        Mock m;
        m.start([](Sock& c) { std::this_thread::sleep_for(std::chrono::milliseconds(2500)); (void)c; });
        const int64_t t0 = nowMs();
        ProbeResult r = probeServer("127.0.0.1", m.port, 3000, 600);
        CHECK(r.status == ProbeStatus::OnlineBasic && !r.hasInfo && nowMs() - t0 < 1500);
    }
    {
        Mock m;
        // Written at accept, before any line is read (the official server); reading our INFO before
        // the close keeps a loopback RST from racing the line.
        m.start([](Sock& c) { putLine(c, "[Server] Server full."); drain(c); });
        CHECK(probeServer("127.0.0.1", m.port).status == ProbeStatus::Full);
    }
    {
        Mock m;
        m.start([](Sock& c) { drain(c); });   // reads, closes, says nothing
        CHECK(probeServer("127.0.0.1", m.port).status == ProbeStatus::OnlineBasic);
    }
    int deadPort = 0;
    { Sock t; tcpListen(0, t, &deadPort); closeSock(t); }
    CHECK(probeServer("127.0.0.1", deadPort).status == ProbeStatus::NotRunning);
    CHECK(probeServer("no-such-host.invalid", 27015).status == ProbeStatus::UnknownHost);

    // The prober: results come back by id; a cancel drops what was still to come.
    ServerProber pr;
    ProbeResult fake;
    fake.status = ProbeStatus::Online;
    fake.pingMs = 7;
    pr.setMock({{"mock.a", fake}});
    for (int k = 0; k < 12; ++k) pr.request(k, k == 11 ? "127.0.0.1" : "mock.a", deadPort);
    std::vector<ProbeResult> got;
    const int64_t t0 = nowMs();
    while ((int)got.size() < 12 && nowMs() - t0 < 5000) {
        pr.drain(got);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    int ids = 0;
    for (auto& r : got) ids |= 1 << r.id;
    CHECK(got.size() == 12 && ids == 0xfff && pr.pending() == 0);
    for (auto& r : got) if (r.id == 11) CHECK(r.status == ProbeStatus::NotRunning);
    got.clear();
    for (int k = 0; k < 20; ++k) pr.request(100 + k, "mock.a", 1);
    pr.cancel();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    pr.drain(got);
    CHECK(got.empty());
}

void legLiveMp(const std::string& server) {
    const size_t c = server.rfind(':');
    MpConfig cfg;
    cfg.host = server.substr(0, c);
    cfg.port = c == std::string::npos ? 27015 : std::atoi(server.c_str() + c + 1);
    cfg.username = "MpSelf";
    cfg.characterType = 2;
    cfg.pingIntervalMs = 200;
    // MP.6: the probe against a real server is Online (an INFO build, MP.9) or the fallback row;
    // never a JOIN, so the session below is the only player it ever sees.
    {
        ProbeResult r = probeServer(cfg.host, cfg.port);
        CHECK((r.status == ProbeStatus::Online || r.status == ProbeStatus::OnlineBasic) && r.pingMs >= 0);
        std::printf("[mp-selftest] live probe: %s ping=%d ms\n", r.hasInfo ? "INFO" : "no INFO (fallback row)", r.pingMs);
    }
    MpSession a, b;
    CHECK(a.start(cfg));
    Got ga, gb;
    CHECK(pump(a, ga, 8000, [](const Got& x) { return x.has(MpSideEvent::Caps) && x.has(MpSideEvent::Welcome) && x.count(MpSideEvent::Pong) >= 1; }));
    CHECK(pump(a, ga, 8000, [&](const Got&) { return a.snapzRecords() > 0 || !ga.world.empty(); }));
    CHECK(!ga.error());
    const MpSideEvent* w = ga.find(MpSideEvent::Welcome);
    CHECK(w && w->name == "MpSelf" && w->type == 2);

    // A second client under the same name is renamed, and sees the first one's chat.
    CHECK(b.start(cfg));
    CHECK(pump(b, gb, 8000, [](const Got& x) { return x.has(MpSideEvent::Welcome); }));
    CHECK(pump(b, gb, 3000, [](const Got& x) { return x.has(MpSideEvent::Renamed); }));
    a.sendChat("from a");
    CHECK(pump(b, gb, 5000, [](const Got& x) {
        for (auto& e : x.side) if (e.kind == MpSideEvent::Chat && !e.fromServer && e.text == "from a") return true;
        return false;
    }));
    a.sendPosVel(65536, 40, 65536, 0, 0, 0);
    CHECK(pump(b, gb, 5000, [](const Got& x) { return x.has(MpSideEvent::Peer); }));
    b.stop();
    a.stop();
}


// ---- MPR.5: a server, a matchmaker or another player that means harm ----------------------------

// Sends `unit` over and over, as fast as the client takes it, until it hangs up or `ms` pass; the bytes sent.
size_t flood(Sock& c, const std::string& unit, int ms) {
    std::string block;
    while (block.size() < (size_t(256) << 10)) block += unit;
    size_t sent = 0;
    const int64_t t0 = nowMs();
    while (nowMs() - t0 < ms) {
        const int r = sendSome(c, block.data(), block.size());
        if (r == IO_ERROR) break;
        if (r > 0) sent += (size_t)r;
        else std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    return sent;
}

bool plainText(const std::string& s, size_t cap) {   // what a screen or a terminal may be handed
    if (s.size() > cap) return false;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) return false;
        const size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (!len || i + len > s.size()) return false;
        for (size_t k = 1; k < len; ++k) if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        i += len;
    }
    return true;
}

void legHostile() {
    const std::string welcome = "[Server] Welcome, Sam! (Character Type: 3)";
    // A server that never stops sending: the welcome still times out, ...
    {
        const int64_t t0 = nowMs();
        Outcome o = runScript([](Sock& c) { drain(c); flood(c, "x\n", 3000); }, [](MpConfig& c) { c.welcomeTimeoutMs = 400; });
        check(o.errored && o.err == MpError::NoWelcome && nowMs() - t0 < 2000, "a flood before the welcome doesn't hold off its timeout");
    }
    // ... our own lines still go out, and stop() (Cancel, Exit) still ends the thread.
    {
        Mock m;
        std::atomic<bool> pinged{false}, on{true};
        m.start([&](Sock& c) {
            drain(c);
            putLine(c, welcome);
            std::string in, block;
            while (block.size() < (size_t(256) << 10)) block += "x\n";
            char b[4096];
            const int64_t t0 = nowMs();
            while (on && nowMs() - t0 < 4000) {
                if (sendSome(c, block.data(), block.size()) == IO_ERROR) break;
                const int r = recvSome(c, b, sizeof b);
                if (r > 0) in.append(b, (size_t)r);
                if (in.find("PING\n") != std::string::npos) pinged = true;
            }
        });
        MpSession s;
        MpConfig cfg = cfgFor(m.port);
        cfg.pingIntervalMs = 100;
        s.start(cfg);
        Got g;
        pump(s, g, 1500, [&](const Got&) { return pinged.load(); });
        check(pinged, "a flood doesn't keep our own lines from going out");
        const int64_t t0 = nowMs();
        s.stop();
        check(nowMs() - t0 < 500, "a flood doesn't keep a stopped session's thread running");
        on = false;
    }
    // Text: names and lines come out clean, whole characters only, and bounded.
    {
        MpSession s;
        s.feedLine(welcome);
        s.feedLine("[Bob (T3) (T12)] hi");   // a legal name that looks like the end of one
        s.feedLine("[Eve (T1)] a\x1b[2Jb\rc\x7f d\xc3\xa9 \xff\xc3(\xe2\x82");
        s.feedLine("[Server] \x1b]0;x\x07owned");
        s.feedLine("[Eve (T1)] " + std::string(8000, 'x'));
        s.feedLine("[" + std::string(4000, 'N') + " (T1)] hi");
        s.feedLine("POSVEL:" + std::string(3000, 'N') + "\x1b:1:1:2:3:0:0:0");
        s.feedLine("[no close");
        std::vector<MpSideEvent> ev;
        s.drainSide(ev);
        bool bob = false, eve = false, clean = true;
        for (const auto& e : ev) {
            bob = bob || (e.kind == MpSideEvent::Chat && e.name == "Bob (T3)" && e.type == 12 && e.text == "hi");
            eve = eve || (e.kind == MpSideEvent::Chat && e.name == "Eve" && e.text == "a[2Jbc d\xc3\xa9 (");
            clean = clean && plainText(e.text, kMaxText) && plainText(e.name, kMaxName);
        }
        check(bob, "a name with \"(T3)\" in it is not cut to somebody else's");
        check(eve, "control bytes and broken UTF-8 are dropped from chat, the rest kept");
        check(clean, "every name and line is bounded and printable");
    }
    // Numbers: a place no world has is no place.
    {
        MpSession s;
        for (const char* v : {"1e300", "-1e300", "3e38", "nan", "inf", "99999999"}) {
            s.feedLine(std::string("SPAWN:") + v + ":34:65536");
            s.feedLine(std::string("POS:Eve:1:65536:") + v + ":65536");
            s.feedLine(std::string("VEL:Eve:1:0:0:") + v);
        }
        std::vector<MpSideEvent> ev;
        s.drainSide(ev);
        check(ev.empty(), "positions and speeds out of any world's range are dropped");
        s.feedLine("SPAWN:16777215:272:0");
        s.feedLine("POSVEL:Eve:1:16777215:272:0:-4096:4096:0");
        s.drainSide(ev);
        check(ev.size() == 2, "... and the edges of the server's own range are not");
    }
    // A snapshot that inflates a thousandfold: no real frame holds more than 3000 records.
    {
        const std::vector<SnapzRec> zeros(size_t(4) << 20);
        const std::string bomb = encodeSnapzLine(zeros.data(), zeros.size(), 9);
        std::vector<SnapzRec> out;
        const char* why = nullptr;
        check(!parseSnapzLine(bomb, out, &why), "an 84 MB snapshot in a 100 KB line is refused");
        const auto real = sampleRecs(12000, 4);
        check(parseSnapzLine(encodeSnapzLine(real.data(), real.size()), out, &why) && sameRecs(real, out), "... four times a real frame is not");
    }
    // The server list's probe and a matchmaker's list never expect a SNAPZ line, so none may grow in their buffer.
    for (int match = 0; match < 2; ++match) {
        size_t took = 0;
        Mock f;
        f.start([&](Sock& c) {
            drain(c);
            const std::string head = "SNAPZ:";
            sendAll(c, head.data(), head.size(), 1000);
            took = flood(c, "A", 4000);
        });
        if (match) fetchMatchList("127.0.0.1", f.port);
        else probeServer("127.0.0.1", f.port);
        f.finish();
        check(took < (size_t(24) << 20), match ? "a matchmaker can't fill memory with one line" : "a probed server can't fill memory with one line");
    }
    {
        ServerInfo i;
        MatchRow r;
        CHECK(parseInfoLine("INFO:players=2000000000:max=9999999999:motd=x", i) && i.players <= 9999 && i.max <= 9999);
        CHECK(parseMatchLine("SERVER:a:1.2.3.4:27015:0:2000000000", r) && r.players <= 9999);
        CHECK(!parseMatchLine("SERVER:a:1.2.3.4:99999999999999999999:0:1", r));
    }
}

// The EMOD handshake: when INFO is asked for, whom we say hello to, and what we take for an answer. That no EMOD byte
// reaches a server without the flag is --mp-replay leg 11f, through the real join.
void legExtras() {
    ProbeResult yes, no, silent, full, shut;
    yes.status = no.status = ProbeStatus::Online;
    yes.hasInfo = no.hasInfo = true;
    CHECK(parseInfoLine("INFO:rev=1:name=a:players=1:max=64:locked=0:flags=zx:motd=hi", yes.info));
    CHECK(parseInfoLine("INFO:rev=1:name=flags=x:players=1:max=64:locked=0:flags=tfzp:motd=:flags=x:use=x", no.info));
    silent.status = ProbeStatus::OnlineBasic;
    full.status = ProbeStatus::Full;
    shut.status = ProbeStatus::NotRunning;
    {
        ExtrasAsk a;
        CHECK(!a.due(5));   // nothing before the welcome
        a.start(100);
        CHECK(a.due(100) && !a.due(101) && !a.due(1000000));
        CHECK(a.answered(200, yes));
    }
    for (const ProbeResult* r : {&no, &silent}) {   // it took the question: never asked twice
        ExtrasAsk a;
        a.start(0);
        CHECK(a.due(0) && !a.answered(10, *r) && !a.due(1000000));
    }
    {
        ExtrasAsk a;
        a.start(0);
        CHECK(a.due(0) && !a.answered(100, full));
        CHECK(!a.due(10099) && a.due(10100) && !a.answered(10200, shut));
        CHECK(!a.due(70199) && a.due(70200) && !a.answered(70300, full));
        CHECK(!a.due(100000000));
    }
    auto extras = [](MpSession& s) {
        std::vector<MpSideEvent> ev;
        s.drainSide(ev);
        std::vector<std::string> out;
        for (const auto& e : ev) if (e.kind == MpSideEvent::Extras) out.push_back(e.text);
        return out;
    };
    const std::string answer = "EMOD:hello:rev=1:use=nostrips";
    {
        MpSession s;
        s.feedLine(answer);
        CHECK(extras(s).empty());   // we said nothing: neither did it
        s.sendHello("0.11");
        for (const std::string& bad : {std::string("EMOD:hello:use=nostrips"), std::string("EMOD:hello:rev=x:use=a"), std::string("EMOD:hello:rev=0:use=a"),
                                       std::string("EMOD:menu:rev=1"), std::string("EMOD:"), std::string("EMOD"), answer + ":z=" + std::string(600, 'a')})
            s.feedLine(bad);
        CHECK(extras(s).empty());
        s.feedLine("EMOD:hello:zz=1::use=nostrips,\x1bmenu:rev=7");
        const auto got = extras(s);
        CHECK(got.size() == 1 && got[0] == "nostrips,menu");
        s.feedLine(answer);
        CHECK(extras(s).empty());   // one answer a session
    }
    // `kinds`: the tag is read only once agreed, and only ever as chat.
    auto chats = [](MpSession& s) {
        std::vector<MpSideEvent> ev;
        s.drainSide(ev);
        std::vector<std::pair<MpSay, std::string>> out;
        for (const auto& e : ev) if (e.kind == MpSideEvent::Chat) out.push_back({e.say, e.text});
        return out;
    };
    {
        MpSession s;
        s.sendHello("0.11");
        s.feedLine("EMOD:say:bot:[Robo (T1)] beep");
        s.feedLine("EMOD:hello:rev=1:use=nostrips");
        s.feedLine("EMOD:say:bot:[Robo (T1)] beep");
        CHECK(chats(s).empty());   // never agreed
    }
    {
        MpSession s;
        s.sendHello("0.11");
        s.feedLine("EMOD:hello:rev=1:use=nostrips,kinds");
        s.feedLine("EMOD:say:bot:[Robo (T1)] beep");
        s.feedLine("EMOD:say:whisper:[Kim whispers] see (T1] this");
        s.feedLine("EMOD:say:told:[you tell Kim] ok");
        s.feedLine("EMOD:say:reply:[Server] Returned to spawn.");
        s.feedLine("EMOD:say:staff:[Alert] burn");
        s.feedLine("EMOD:say:later:[Server] new");
        s.feedLine("[Server] plain");
        const auto got = chats(s);
        const std::vector<std::pair<MpSay, std::string>> want = {
            {MpSay::Bot, "beep"}, {MpSay::Whisper, "[Kim whispers] see (T1] this"}, {MpSay::Told, "[you tell Kim] ok"},
            {MpSay::Reply, "Returned to spawn."}, {MpSay::Staff, "[Alert] burn"}, {MpSay::Plain, "new"}, {MpSay::Plain, "plain"}};
        CHECK(got == want);
        for (const char* bad : {"EMOD:say:bot", "EMOD:say:bot:", "EMOD:say:bot:PONG", "EMOD:say:bot:ACTION:x:1:1:1:1:0",
                                "EMOD:say:bot:EMOD:say:bot:[Server] twice"})
            s.feedLine(bad);
        std::vector<MpSideEvent> none;
        s.drainSide(none);
        CHECK(none.empty());
    }
}

// MPR.10a: the menu a server describes, one meant to do harm included.
void legMenu() {
    const std::string begin = "EMOD:menu:begin\ttitle=My: world\tlevel=1\tlogin=needed\tfrozen=0\tzz=1", end = "EMOD:menu:end";
    auto item = [](const std::string& run, const std::string& label = "Do it") { return "EMOD:menu:item\tlabel=" + label + "\trun=" + run; };
    auto menus = [](MpSession& s) {
        std::vector<MpSideEvent> ev;
        s.drainSide(ev);
        std::vector<MpMenu> out;
        for (const auto& e : ev) if (e.kind == MpSideEvent::Menu) out.push_back(*e.menu);
        return out;
    };
    auto read = [&](const std::vector<std::string>& lines) {
        MpSession s;
        s.sendHello("0.11");
        s.feedLine("EMOD:hello:rev=1:use=nostrips,kinds,menu");
        for (const std::string& l : lines) s.feedLine(l);
        return menus(s);
    };
    {   // only once agreed
        MpSession s;
        s.sendHello("0.11");
        s.feedLine("EMOD:hello:rev=1:use=nostrips,kinds,menus");
        s.feedLine(begin);
        s.feedLine(end);
        CHECK(menus(s).empty());
    }
    {
        const auto got = read({begin, item("/lost"), "EMOD:menu:tab\ttitle=Travel", "[Server] chat between", "EMOD:menu:later\tx=1", "EMOD:menu:text\ttext=Read\x1b me",
                               "EMOD:menu:item\tflags=moves,new\thint=go: home\trun=/spawn\tlabel=Home", "EMOD:menu:tab\ttitle=Staff",
                               "EMOD:menu:item\tlabel=Freeze\trun=/freeze {Player:player} {Minutes:number?} {Reason: why:text?}\tflags=confirm", item("say hi"), item(" /x"), item(""), end});
        CHECK(got.size() == 1);
        if (got.size() == 1) {
            const MpMenu& m = got[0];
            CHECK(m.title == "My: world" && m.level == 1 && m.login == MpMenu::Needed && !m.frozen && m.tabs.size() == 2);
            CHECK(m.tabs[0].title == "Travel" && m.tabs[0].rows.size() == 2 && m.tabs[0].rows[0].text == "Read me" && m.tabs[0].rows[0].run.empty());
            const MpMenuRow& home = m.tabs[0].rows[1];
            CHECK(home.text == "Home" && home.hint == "go: home" && home.run == "/spawn" && home.moves && !home.confirm && home.fields.empty());
            CHECK(m.tabs[1].rows.size() == 1);   // what isn't a `/` command is not there
            const MpMenuRow& fr = m.tabs[1].rows[0];
            CHECK(fr.confirm && !fr.moves && fr.fields.size() == 3 && fr.fields[1].type == "number" && fr.fields[1].optional && !fr.fields[0].optional &&
                  fr.fields[2].label == "Reason: why" && fr.prose(2) && !fr.prose(0));
        }
    }
    // Half a menu, a new begin, an end alone, nothing in it.
    CHECK(read({begin, "EMOD:menu:tab\ttitle=A"}).empty() && read({end, "EMOD:menu:tab\ttitle=A", end}).empty() && read({begin, end}).size() == 1);
    {
        const auto got = read({begin, "EMOD:menu:tab\ttitle=Old", "EMOD:menu:begin", "EMOD:menu:tab\ttitle=New", end});
        CHECK(got.size() == 1 && got[0].tabs.size() == 1 && got[0].tabs[0].title == "New" && got[0].login == MpMenu::None);
    }
    // At a cap it shows, one past it nothing does.
    auto sized = [&](int tabs, int rows, size_t label, size_t hint, size_t run) {
        std::vector<std::string> l = {begin};
        for (int t = 0; t < tabs; ++t) {
            l.push_back("EMOD:menu:tab\ttitle=T");
            for (int r = 0; r < rows; ++r) l.push_back(item("/" + std::string(run - 1, 'r'), std::string(label, 'l')) + "\thint=" + std::string(hint, 'h'));
        }
        l.push_back(end);
        return read(l).size() == 1;
    };
    CHECK(sized(8, 1, 40, 200, 256) && !sized(9, 1, 1, 1, 2) && sized(1, 48, 1, 1, 2) && !sized(1, 49, 1, 1, 2) && sized(4, 40, 1, 1, 2) && !sized(5, 33, 1, 1, 2));
    CHECK(!sized(1, 1, 41, 1, 2) && !sized(1, 1, 1, 201, 2) && !sized(1, 1, 1, 1, 257) && !sized(2, 40, 40, 200, 256));   // the last: over 32 KB
    CHECK(read({begin, "EMOD:menu:tab\ttitle=T\tx=" + std::string(1100, 'x'), end}).empty());
    // Commands that can't be filled in are not items.
    MpMenuRow r;
    for (const char* bad : {"/", "/a {b", "/a {b}", "/a {:text}", "/a {b:}", "/a {b:?}", "/a {b:text} c", "/a {b:word?} c", "/a {b:word?} {c:word}", "/a {b:word}c",
                            "/a b}", "{a:word}", "/a {b{c:word}"})
        CHECK(!parseMenuRun(bad, r));
    // What a form sends.
    std::string cmd, why;
    int bad = 0;
    auto fill = [&](const char* run, std::vector<std::string> v, bool mask = false) {
        CHECK(parseMenuRun(run, r));
        return fillMenuRun(r, v, cmd, bad, why, mask);
    };
    const char* const freeze = "/freeze {Player:player} {Minutes:number?} {Reason:text?}";
    CHECK(fill(freeze, {" Bob ", "", ""}) && cmd == "/freeze Bob");
    CHECK(fill(freeze, {"Bob", "5", "too: rude "}) && cmd == "/freeze Bob 5 too: rude");
    CHECK(fill(freeze, {"Bob", "", "being rude"}) && cmd == "/freeze Bob being rude");
    CHECK(!fill(freeze, {"", "5", ""}) && bad == 0 && why.empty() && cmd == "/freeze <Player> 5");
    CHECK(!fill(freeze, {"Bob B", "", ""}) && bad == 0 && !why.empty() && !fill(freeze, {"Bob", "five", ""}) && bad == 1);
    CHECK(fill("/verify {Player:player} confirm", {"Bob"}) && cmd == "/verify Bob confirm");
    CHECK(!fill("/near {Radius:number?} {Minutes:number?}", {"", "5"}) && bad == 1 && why == "Fill in Radius first.");
    CHECK(fill("/tp {X:number} {Y:number} {Z:number}", {"~", "~-3", "-65536.5"}) && cmd == "/tp ~ ~-3 -65536.5" && !fill("/up {N:number}", {"-"}) && !fill("/up {N:number}", {"1.2.3"}));
    CHECK(fill("/rotate {D:90|180|270}", {"180"}) && !fill("/rotate {D:90|180|270}", {"18"}) && !fill("/rotate {D:90|180|270}", {"90|180"}));
    CHECK(fill("/new {A:later}", {"two words"}) && cmd == "/new two words" && !fill("/new {A:later} {B:word}", {"two words", "x"}));
    CHECK(fill("/login {PIN:pin}", {"123456"}, true) && cmd == "/login ****" && fill("/login {PIN:pin}", {"123456"}) && cmd == "/login 123456");
    CHECK(fill("/r {M:text}", {std::string(253, 'x')}) && !fill("/r {M:text}", {std::string(254, 'x')}) && bad == -1 && !why.empty());
}

}  // namespace

extern "C" int eden_net_selftest_run(const char* server) {
    g_tag = "net-selftest";
    g_checks = g_fail = 0;
    startup();
    legFramer();
    legBase64();
    legSnapz();
    legSocket();
    legDownloadCeilings();
    if (server && *server) legLiveNet(server);
    std::printf("[net-selftest] %d checks, %d failed%s\n", g_checks, g_fail, server && *server ? " (live leg ran)" : " (offline)");
    return g_fail ? 1 : 0;
}

extern "C" int eden_mp_selftest_run(const char* server) {
    g_tag = "mp-selftest";
    g_checks = g_fail = 0;
    startup();
    legJoin();
    legErrors();
    legRobustness();   // Q.6
    legSuspend();      // MPR.4
    legHostile();      // MPR.5
    legExtras();       // MPR.8
    legMenu();         // MPR.10a
    legServerList();   // MP.6
    legProbe();
    if (server && *server) legLiveMp(server);
    std::printf("[mp-selftest] %d checks, %d failed%s\n", g_checks, g_fail, server && *server ? " (live leg ran)" : " (offline)");
    return g_fail ? 1 : 0;
}
