// MpSession.cpp — see MpSession.h.
#include "MpSession.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "NetFramer.h"
#include "WireText.h"

namespace eden_net {

// ---- small parse helpers ------------------------------------------------------------------

static std::vector<std::string> splitN(const std::string& s, char sep, size_t maxFields) {
    std::vector<std::string> f;
    size_t pos = 0;
    while (f.size() + 1 < maxFields) {
        const size_t c = s.find(sep, pos);
        if (c == std::string::npos) break;
        f.emplace_back(s, pos, c - pos);
        pos = c + 1;
    }
    f.emplace_back(s, pos, std::string::npos);
    return f;
}

static bool parseInt(const std::string& s, int& v) {
    if (s.empty()) return false;
    char* e = nullptr;
    const long r = std::strtol(s.c_str(), &e, 10);
    if (*e || r < -2147483647L || r > 2147483647L) return false;
    v = (int)r;
    return true;
}

static bool parseNum(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* e = nullptr;
    v = std::strtod(s.c_str(), &e);
    return !*e && std::fabs(v) <= kMaxPlace;   // false for NaN; SPAWN/POS/VEL reach (float) and (int) casts
}

static bool startsWith(const std::string& s, const char* p) { return s.compare(0, std::strlen(p), p) == 0; }

// ---- control ------------------------------------------------------------------------------

void MpSession::setStage(MpStage s) {
    if (stage_.exchange(s) != s) pushStage(s);
}

void MpSession::setPlaying() {   // main thread; the network thread may be closing at the same moment
    MpStage from = MpStage::Receiving;
    if (stage_.compare_exchange_strong(from, MpStage::Playing)) pushStage(MpStage::Playing);
}

void MpSession::pushStage(MpStage s) {
    MpSideEvent e;
    e.kind = MpSideEvent::Stage;
    e.stage = s;
    pushSide(std::move(e));
}

// QA.8 (A3-08): a consumer that stops draining (a stalled main thread, a chat or POSVEL flood) must
// not grow the side queue without bound. Past the cap the session ends with TooMuchData, as the world
// queue does. Stage and Error are exempt: they are few, and fail() itself pushes an Error.
size_t MpSession::eventBytes(const MpSideEvent& e) { return sizeof(MpSideEvent) + e.text.size() + e.name.size() + (e.menu ? e.menu->bytes() : 0); }

void MpSession::pushSide(MpSideEvent&& e) {
    const size_t bytes = eventBytes(e);
    const bool exempt = e.kind == MpSideEvent::Stage || e.kind == MpSideEvent::Error;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (exempt || sideBytes_ + bytes <= cfg_.sideQueueCapBytes) {
            sideBytes_ += bytes;
            sideQ_.push_back(std::move(e));
            return;
        }
    }
    fail(MpError::TooMuchData, "Server sent more than this device can hold");   // net thread: only it parses lines
}

void MpSession::fail(MpError err, const std::string& text, const std::string& lastWords) {
    if (terminal_) return;
    terminal_ = true;
    MpSideEvent e;
    e.kind = MpSideEvent::Error;
    e.err = err;
    e.text = text;
    e.name = lastWords;
    pushSide(std::move(e));
}

// Q.6 (F21): every world event counts against the cap, ACTION and SIGNP too (a flood of them is as
// unbounded as one huge SNAPZ). worldBytes_ is this queue; heldBytes_ what the consumer holds.
size_t MpSession::eventBytes(const MpWorldEvent& w) {
    return sizeof(MpWorldEvent) + w.recs.size() * sizeof(SnapzRec) + w.who.size() + w.text.size();
}

void MpSession::pushWorld(MpWorldEvent&& w) {
    const size_t bytes = eventBytes(w);
    if (worldBytes_ + heldBytes_ + bytes > cfg_.worldQueueCapBytes) { fail(MpError::TooMuchData, "Server sent more than this device can hold"); return; }
    std::lock_guard<std::mutex> g(mu_);   // a drain zeroes worldBytes_ with the queue
    worldBytes_ += bytes;
    worldQ_.push_back(std::move(w));
}

bool MpSession::start(const MpConfig& cfg) {
    stop();
    cfg_ = cfg;
    stop_ = false;
    terminal_ = joined_ = extras_ = kinds_ = menu_ = false;
    menuIn_.reset();
    say_ = MpSay::Plain;
    helloSent_ = false;
    lastServerLine_.clear();
    rxBytes_ = snapzRecs_ = worldBytes_ = heldBytes_ = 0;
    {
        std::lock_guard<std::mutex> g(mu_);
        sideQ_.clear();
        sideBytes_ = 0;
        worldQ_.clear();
        outQ_.clear();
    }
    pendingOut_.clear();
    if (cfg_.characterType < 0) cfg_.characterType = 0;
    if (cfg_.characterType > 10) cfg_.characterType = 10;
    auto bad = [](const std::string& s) { return s.find_first_of(":\n\r") != std::string::npos; };
    if (cfg_.host.empty() || cfg_.username.empty() || bad(cfg_.username) || bad(cfg_.password)) {
        stage_ = MpStage::Closed;
        fail(MpError::BadInput, "name and password may not contain ':' and the host may not be empty");
        return false;
    }
    stage_ = MpStage::Idle;
    // Q.6: a shared_ptr-owned session's thread holds a reference, so detach() can let it outlive
    // its owner (null for a stack session, which must stop()).
    std::shared_ptr<MpSession> self = weak_from_this().lock();
    th_ = std::thread([this, self] { run(); });
    return true;
}

void MpSession::stop() {
    stop_ = true;
    if (!th_.joinable()) return;
    if (th_.get_id() == std::this_thread::get_id()) th_.detach();   // the thread dropped the last reference
    else th_.join();
}

void MpSession::detach() {
    stop_ = true;
    if (!th_.joinable()) return;
    if (weak_from_this().expired()) { th_.join(); return; }   // not shared_ptr-owned: nothing would keep us alive
    th_.detach();
}

bool MpSession::drainSide(std::vector<MpSideEvent>& out) {
    std::lock_guard<std::mutex> g(mu_);
    if (sideQ_.empty()) return false;
    for (auto& e : sideQ_) out.push_back(std::move(e));
    sideQ_.clear();
    sideBytes_ = 0;
    return true;
}

bool MpSession::drainWorld(std::vector<MpWorldEvent>& out) {
    std::lock_guard<std::mutex> g(mu_);
    if (worldQ_.empty()) return false;
    for (auto& e : worldQ_) out.push_back(std::move(e));
    worldQ_.clear();
    worldBytes_ = 0;
    return true;
}

void MpSession::sendLine(const std::string& line) {
    if (stage_.load() == MpStage::Closed) return;
    std::lock_guard<std::mutex> g(mu_);
    outQ_ += line;
    outQ_ += '\n';
}
void MpSession::sendChat(const std::string& t) { sendLine("MSG:" + t); }
void MpSession::sendRegion(int x, int z) { sendLine("REGION:" + std::to_string(x) + ":" + std::to_string(z)); }
void MpSession::sendSignQ() { sendLine("SIGNQ"); }
void MpSession::sendPosVel(double px, double py, double pz, double vx, double vy, double vz) {
    char b[200];
    std::snprintf(b, sizeof b, "POSVEL:%.2f:%.2f:%.2f:%.2f:%.2f:%.2f", px, py, pz, vx, vy, vz);
    sendLine(b);
}
void MpSession::sendAction(int x, int y, int z, int mode, int extra) {
    std::string l = "ACTION:" + std::to_string(x) + ":" + std::to_string(y) + ":" + std::to_string(z) + ":" + std::to_string(mode);
    if (extra >= 0 && (mode == 0 || mode == 3)) l += ":" + std::to_string(extra);
    sendLine(l);
}

void MpSession::sendHello(const std::string& version) {
    helloSent_ = true;
    sendLine("EMOD:hello:rev=1:app=" + version + ":can=nostrips,kinds,menu");
}

bool MpSession::flushOut() {
    std::string& pending = pendingOut_;
    if (pending.empty()) {
        std::lock_guard<std::mutex> g(mu_);
        pending.swap(outQ_);
    }
    while (!pending.empty()) {
        const int r = sendSome(sock_, pending.data(), pending.size());
        if (r > 0) { pending.erase(0, (size_t)r); continue; }
        if (r == IO_WOULDBLOCK) return true;
        pending.clear();
        return false;
    }
    return true;
}

// ---- the network thread -------------------------------------------------------------------

void MpSession::run() {
    setStage(MpStage::Connecting);
    int cms = 0;
    switch (tcpConnect(cfg_.host.c_str(), cfg_.port, cfg_.connectTimeoutMs, sock_, &cms)) {
        case CONN_OK: break;
        case CONN_DNS: fail(MpError::Dns, cfg_.host); goto done;
        case CONN_REFUSED: fail(MpError::Refused, cfg_.host + ":" + std::to_string(cfg_.port)); goto done;
        case CONN_TIMEOUT: fail(MpError::Timeout, cfg_.host + ":" + std::to_string(cfg_.port)); goto done;
        default: fail(MpError::ConnectFailed, cfg_.host + ":" + std::to_string(cfg_.port)); goto done;
    }
    connectMs_ = cms;
    if (stop_) goto done;   // Q.6 (F20): cancelled during the connect; never send the JOIN
    setStage(MpStage::Joining);
    {
        sendLine("JOIN:" + cfg_.username + ":" + std::to_string(cfg_.characterType) + ":" + cfg_.password + ":zr");
        if (cfg_.joinBurst) { sendSignQ(); sendRegion(cfg_.regionX, cfg_.regionZ); }
        joinSentMs_ = nowMs();

        LineFramer fr;
        std::string line;
        std::vector<char> rb(64 * 1024);
        int64_t lastLoop = nowMs();
        while (!stop_ && !terminal_) {
            if (const int ms = testStallMs.exchange(0)) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            const int64_t wake = nowMs(), gap = wake - lastLoop;
            lastLoop = wake;
            if (gap > cfg_.suspendGapMs) {
                if (!joined_) joinSentMs_ += gap;
                else {
                    lastPongMs_ = std::max(lastPongMs_, wake - cfg_.pongSilenceMs + std::min(cfg_.resumeGraceMs, cfg_.pongSilenceMs));
                    lastPingMs_ = pingSentMs_ = wake;
                    sendLine("PING");
                }
            }
            bool closed = !flushOut();   // still read: the server's last words may be waiting
            if (waitReadable(sock_, 15)) {
                // At most 1 MB a round: a server that never pauses must not keep us from stopping, sending or timing out.
                for (int reads = 0; reads < 16 && !stop_; ++reads) {
                    const int r = recvSome(sock_, rb.data(), rb.size());
                    if (r > 0) {
                        rxBytes_ += (size_t)r;
                        fr.feed(rb.data(), (size_t)r);
                        while (!terminal_ && fr.next(line)) {
                            handleLine(line);
                            if (line.capacity() > kShrinkAbove) std::string().swap(line);   // Q.6: not a SNAPZ line's megabytes
                        }
                        if (fr.overflowed()) { fail(MpError::Protocol, "line too long"); break; }
                        continue;
                    }
                    if (r == IO_WOULDBLOCK) break;
                    closed = true;   // 0 = orderly close, IO_ERROR = reset
                    break;
                }
            }
            // What is queued can take more room once applied, with nothing more arriving for pushWorld to refuse.
            if (heldBytes_ > cfg_.worldQueueCapBytes) fail(MpError::TooMuchData, "Server sent more than this device can hold");
            if (terminal_) break;
            if (closed) {
                if (!joined_) fail(MpError::ServerClosed, lastServerLine_);
                else fail(MpError::Lost, "The connection closed", nowMs() - lastServerMs_ <= kLastWordsMs ? lastServerLine_ : "");
                break;
            }
            const int64_t now = nowMs();
            if (!joined_) {
                if (now - joinSentMs_ > cfg_.welcomeTimeoutMs) { fail(MpError::NoWelcome, lastServerLine_); break; }
            } else {
                if (now - lastPongMs_ > cfg_.pongSilenceMs) {
                    fail(MpError::Lost, "no reply for " + std::to_string(cfg_.pongSilenceMs / 1000) + " s");
                    break;
                }
                if (now - lastPingMs_ >= cfg_.pingIntervalMs) {
                    lastPingMs_ = pingSentMs_ = now;
                    sendLine("PING");
                }
            }
        }
        flushOut();   // e.g. a last chat line queued before stop()
    }
done:
    closeSock(sock_);
    setStage(MpStage::Closed);
}

void MpSession::handleLine(const std::string& line) {
    if (line.empty()) return;

    if (startsWith(line, "[Server] ")) {
        const std::string body = cleanText(line.substr(9), kMaxText);
        if (!joined_) {
            if (startsWith(body, "Welcome, ")) {
                // "Welcome, <name>! (Character Type: <n>)"
                MpSideEvent e;
                e.kind = MpSideEvent::Welcome;
                e.text = body;
                const size_t bang = body.find("! (Character Type: ");
                if (bang != std::string::npos) {
                    e.name = cleanText(body.substr(9, bang - 9), kMaxName);
                    parseInt(body.substr(bang + 19, body.size() - bang - 20), e.type);
                } else {
                    e.name = cfg_.username;
                }
                joined_ = true;
                lastPongMs_ = lastPingMs_ = nowMs();
                pushSide(std::move(e));
                setStage(MpStage::Receiving);
                return;
            }
            if (body == "Server full.") { fail(MpError::ServerFull, body); return; }
            if (body == "Wrong password.") { fail(MpError::WrongPassword, body); return; }
            if (startsWith(body, "Invalid name (")) {
                std::string why = body.substr(14);
                if (!why.empty() && why.back() == '.') why.pop_back();
                if (!why.empty() && why.back() == ')') why.pop_back();
                fail(MpError::InvalidName, why);
                return;
            }
            // The server says this, then holds the socket open and silent, so that a client doesn't come back every second.
            if (startsWith(body, "You are banned")) { fail(MpError::ServerClosed, body); return; }
        }
        auto ends = [&body](const std::string& t) { return body.size() > t.size() && body.compare(body.size() - t.size(), t.size(), t) == 0; };
        if (!ends(" has joined.") && !ends(" has left.")) {   // reported if the server then closes (a kick's reason)
            lastServerLine_ = body;
            lastServerMs_ = nowMs();
        }
        if (body.compare(0, 9, "The name ") == 0) {
            const size_t p = body.find("; you are ");
            if (p != std::string::npos) {
                MpSideEvent e;
                e.kind = MpSideEvent::Renamed;
                e.text = body.substr(p + 10);
                if (!e.text.empty() && e.text.back() == '.') e.text.pop_back();
                pushSide(std::move(e));
            }
        }
        MpSideEvent c;
        c.kind = MpSideEvent::Chat;
        c.fromServer = true;
        c.text = body;
        c.say = say_;
        pushSide(std::move(c));
        return;
    }

    if (line[0] == '[') {   // "[name (T3)] text"
        const size_t close = line.find("] ");   // a name holds no ']', but it may hold " (T"
        const size_t paren = close == std::string::npos ? close : line.rfind(" (T", close);
        if (paren != std::string::npos) {
            MpSideEvent c;
            c.kind = MpSideEvent::Chat;
            c.say = say_;
            c.name = cleanText(line.substr(1, paren - 1), kMaxName);
            parseInt(line.substr(paren + 3, close - paren - 4), c.type);
            c.text = cleanText(line.substr(close + 2), kMaxText);
            pushSide(std::move(c));
            return;
        }
        MpSideEvent c;
        c.kind = MpSideEvent::Chat;
        c.say = say_;
        c.text = cleanText(line, kMaxText);
        pushSide(std::move(c));
        return;
    }

    if (line == "PONG") {
        MpSideEvent e;
        e.kind = MpSideEvent::Pong;
        const int64_t now = nowMs();
        e.rttMs = pingSentMs_ ? (int)(now - pingSentMs_) : 0;
        pingSentMs_ = 0;
        lastPongMs_ = now;
        pushSide(std::move(e));
        return;
    }
    if (line == "CAPS:region") {
        MpSideEvent e;
        e.kind = MpSideEvent::Caps;
        e.text = "region";
        pushSide(std::move(e));
        return;
    }
    if (startsWith(line, "SPAWN:")) {
        const auto f = splitN(line, ':', 4);
        MpSideEvent e;
        e.kind = MpSideEvent::Spawn;
        if (f.size() == 4 && parseNum(f[1], e.v[0]) && parseNum(f[2], e.v[1]) && parseNum(f[3], e.v[2])) pushSide(std::move(e));
        return;
    }
    if (startsWith(line, "SNAPZ:")) {
        MpWorldEvent w;
        w.kind = MpWorldEvent::Snapz;
        const char* why = nullptr;
        if (!parseSnapzLine(line, w.recs, &why)) { fail(MpError::Protocol, why ? why : "bad SNAPZ"); return; }
        snapzRecs_ += w.recs.size();
        pushWorld(std::move(w));
        return;
    }
    if (startsWith(line, "SIGNP:")) {   // SIGNP:server:x:y:z:a:b:c:text — text may hold ':'
        const auto f = splitN(line, ':', 9);
        MpWorldEvent w;
        w.kind = MpWorldEvent::SignP;
        if (f.size() == 9 && parseInt(f[2], w.x) && parseInt(f[3], w.y) && parseInt(f[4], w.z) &&
            parseInt(f[5], w.sa) && parseInt(f[6], w.sb) && parseInt(f[7], w.sc)) {
            w.who = f[1];
            w.text = f[8];
            pushWorld(std::move(w));
        }
        return;
    }
    if (startsWith(line, "ACTION:")) {   // ACTION:name:type:x:y:z:mode[:extra]
        const auto f = splitN(line, ':', 9);
        MpWorldEvent w;
        w.kind = MpWorldEvent::Action;
        w.extra = -1;
        if (f.size() >= 7 && parseInt(f[2], w.type) && parseInt(f[3], w.x) && parseInt(f[4], w.y) && parseInt(f[5], w.z) &&
            parseInt(f[6], w.mode) && (f.size() < 8 || parseInt(f[7], w.extra))) {
            w.who = f[1];
            pushWorld(std::move(w));
        }
        return;
    }
    const bool pos = startsWith(line, "POS:"), vel = startsWith(line, "VEL:"), pv = startsWith(line, "POSVEL:");
    if (pos || vel || pv) {   // VERB:name:type:numbers
        const size_t n = pv ? 6 : 3;
        const auto f = splitN(line, ':', 3 + n);
        MpSideEvent e;
        e.kind = MpSideEvent::Peer;
        e.peerVerb = pv ? 2 : (vel ? 1 : 0);
        bool ok = f.size() == 3 + n && parseInt(f[2], e.type);
        for (size_t i = 0; ok && i < n; ++i) ok = parseNum(f[3 + i], e.v[(vel ? 3 : 0) + i]);
        if (ok) {
            e.name = cleanText(f[1], kMaxName);
            pushSide(std::move(e));
        }
        return;
    }
    if (startsWith(line, "EMOD:hello:")) {   // the answer to ours: EMOD:hello:rev=1:use=a,b; once, unknown keys skipped
        if (!helloSent_ || extras_ || line.size() > kMaxHello) return;
        MpSideEvent e;
        e.kind = MpSideEvent::Extras;
        int rev = 0;
        for (const std::string& f : splitN(line, ':', kMaxHello)) {
            if (startsWith(f, "rev=")) { if (!parseInt(f.substr(4), rev)) return; }
            else if (startsWith(f, "use=")) e.text = cleanText(f.substr(4), kMaxHello);
        }
        if (rev < 1) return;
        extras_ = true;
        kinds_ = (',' + e.text + ',').find(",kinds,") != std::string::npos;
        menu_ = (',' + e.text + ',').find(",menu,") != std::string::npos;
        pushSide(std::move(e));
        return;
    }
    if (startsWith(line, "EMOD:say:")) {   // a chat line, and what it is. Only chat: the inner line starts with '['.
        const size_t colon = line.find(':', 9);
        if (!kinds_ || colon == std::string::npos || line.compare(colon + 1, 1, "[") != 0) return;
        static const char* const kWords[] = {"bot", "whisper", "told", "reply", "staff"};   // MpSay from Bot
        const std::string word = line.substr(9, colon - 9);
        for (int i = 0; i < 5; ++i)
            if (word == kWords[i]) say_ = (MpSay)(i + 1);
        handleLine(line.substr(colon + 1));
        say_ = MpSay::Plain;
        return;
    }
    if (startsWith(line, "EMOD:menu:")) {
        MpMenu m;
        if (!menu_ || !menuIn_.line(line, m)) return;
        MpSideEvent e;
        e.kind = MpSideEvent::Menu;
        e.menu = std::make_shared<const MpMenu>(std::move(m));
        pushSide(std::move(e));
        return;
    }
    // Unknown verbs are ignored (protocol: "A verb the server does not know is ignored").
}

}  // namespace eden_net
