// MpSession.h — MP.2: one multiplayer connection. A network thread owns the socket and turns
// bytes into plain data on two locked queues; the main thread drains them (engine plan §4, E4).
// Never includes engine headers. Wire facts: ~/ewb-server/docs/protocol.md.
//
// `JOIN` tag: Emod sends `zr` verbatim (server-list plan §2). To the official server the tag is
// capability letters — `z` the client inflates SNAPZ, `r` the client sends REGION (server
// answers CAPS:region). Without `r` the whole world is pushed at join. ewb-server ignores it.
#pragma once
#include <atomic>
#include <condition_variable>
#include <memory>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "MpMenu.h"
#include "NetSock.h"
#include "Snapz.h"

namespace eden_net {

enum class MpStage { Idle, Connecting, Joining, Receiving, Playing, Closed };

// Why a session ended (UI plan §7 maps these to text; `text` carries the server's own line).
enum class MpError {
    None, BadInput, Dns, Refused, Timeout, ConnectFailed,
    ServerFull, WrongPassword, InvalidName,   // text = the reason for InvalidName
    NoWelcome,                                // 10 s with no welcome after JOIN; text = last [Server] line, if any
    ServerClosed,                             // closed during Joining; text = last [Server] line, no prefix
    Lost,                                     // closed or PONG silence after the welcome
    Protocol,                                 // oversize line, corrupt SNAPZ
    TooMuchData,                              // world queue past its cap
};

// `EMOD:say:<kind>:<line>` (the `kinds` extra); Plain for every other line, and for a kind we don't know.
enum class MpSay { Plain, Bot, Whisper, Told, Reply, Staff };

struct MpSideEvent {
    enum Kind { Stage, Welcome, Renamed, Chat, Spawn, Caps, Peer, Pong, Extras, Menu, Error } kind = Stage;
    MpStage stage = MpStage::Idle;
    MpError err = MpError::None;
    std::string text;       // chat text, welcome line, error text, new name (Renamed), the features both ends have (Extras)
    std::string name;       // chat sender / peer name / own name (Welcome) / what the server said just before it closed (Error, Lost)
    int type = 0;           // characterType (Welcome, Chat, Peer)
    bool fromServer = false;   // Chat: a `[Server] ...` line (prefix stripped)
    MpSay say = MpSay::Plain;  // Chat: what the server says the line is
    int peerVerb = 0;       // Peer: 0 POS, 1 VEL, 2 POSVEL
    double v[6] = {0, 0, 0, 0, 0, 0};   // Spawn: v[0..2]; Peer: position then velocity
    int rttMs = 0;          // Pong
    std::shared_ptr<const MpMenu> menu;   // Menu: a whole one, within its caps
};

struct MpWorldEvent {
    enum Kind { Action, SignP, Snapz } kind = Action;
    std::string who;        // Action: sender ("server" for restores)
    int type = 0;           // Action: sender's characterType
    int x = 0, y = 0, z = 0, mode = 0, extra = 0;   // Action (extra = type/colour, -1 if absent); SignP: x y z
    int sa = 0, sb = 0, sc = 0;   // SignP a b c
    std::string text;       // SignP
    std::vector<SnapzRec> recs;   // Snapz (MP.3b buckets by column and merges flag 0/3)
};

struct MpConfig {
    std::string host;
    int port = 27015;
    std::string username;
    int characterType = 0;      // clamped to 0..10
    std::string password;       // may not contain ':'
    int connectTimeoutMs = 3000;
    int welcomeTimeoutMs = 10000;
    int pingIntervalMs = 10000;
    int pongSilenceMs = 30000;
    int suspendGapMs = 5000;    // MPR.4: this thread stood still that long (a suspended app, a closed lid): the silence was ours,
    int resumeGraceMs = 10000;  // so the server gets this long to answer a fresh PING
    bool joinBurst = true;      // send SIGNQ + REGION right behind JOIN, as retail does
    int regionX = 65536, regionZ = 65536;
    size_t worldQueueCapBytes = size_t(256) << 20;   // Q.6: this queue + setHeldBytes, across drains; the held bytes alone each round
    size_t sideQueueCapBytes = size_t(4) << 20;      // QA.8 (A3-08): chat/peer/pong not yet drained
};

// Q.6 (F20): a session owned by a std::shared_ptr can be detach()ed: its thread keeps it alive and
// finishes a connect or DNS lookup alone, so the UI never waits on it. A stack session can only stop().
class MpSession : public std::enable_shared_from_this<MpSession> {
public:
    MpSession() = default;
    ~MpSession() { stop(); }
    MpSession(const MpSession&) = delete;
    MpSession& operator=(const MpSession&) = delete;

    bool start(const MpConfig& cfg);   // false (+ an Error event) on BadInput
    void stop();                       // closes the socket, joins the thread; no event
    void detach();                     // Q.6: signal and let go; no join (shared_ptr-owned only, else stop())
    MpStage stage() const { return stage_.load(); }
    void setPlaying();                 // MP.3b: after the join burst is applied; nothing once the link is gone

    bool drainSide(std::vector<MpSideEvent>& out);
    bool drainWorld(std::vector<MpWorldEvent>& out);
    // Q.6 (F21): what the consumer still holds of drained world data (MpWorld::heldBytes()); counted
    // against worldQueueCapBytes with this session's own queue, so the cap spans drains.
    void setHeldBytes(size_t n) { heldBytes_ = n; }

    // MP.3a --mp-replay: one recorded server line through the same parser, with no socket and no
    // thread (never call it on a started session). The events land in the queues as if received.
    void feedLine(const std::string& line) { handleLine(line); }

    // Thread-safe sends; each is one line (the `\n` is added). No-ops once closed.
    void sendLine(const std::string& line);
    void sendChat(const std::string& text);                 // MSG:text (text may hold ':')
    void sendRegion(int x, int z);
    void sendSignQ();
    void sendPosVel(double px, double py, double pz, double vx, double vy, double vz);
    void sendAction(int x, int y, int z, int mode, int extra = -1);
    // `EMOD:hello`, only to a server whose INFO says it understands (MpExtras.h). Until it is sent, an EMOD line that arrives is ignored.
    void sendHello(const std::string& version);

    static size_t eventBytes(const MpWorldEvent& w);   // Q.6: what one event counts against the cap
    static size_t eventBytes(const MpSideEvent& e);    // QA.8: the side queue's cap
    size_t bytesReceived() const { return rxBytes_.load(); }
    size_t snapzRecords() const { return snapzRecs_.load(); }
    int connectMs() const { return connectMs_.load(); }
    const std::string& ownName() const { return cfg_.username; }
    std::atomic<int> testStallMs{0};   // --mp-selftest: the network thread stands still this long, once (a suspended app)

private:
    void run();
    void setStage(MpStage s);
    void pushStage(MpStage s);
    void pushSide(MpSideEvent&& e);
    void pushWorld(MpWorldEvent&& w);
    void fail(MpError e, const std::string& text, const std::string& lastWords = std::string());
    void handleLine(const std::string& line);
    bool flushOut();

    MpConfig cfg_;
    std::thread th_;
    std::atomic<bool> stop_{false};
    std::atomic<MpStage> stage_{MpStage::Idle};
    std::atomic<size_t> rxBytes_{0}, snapzRecs_{0}, worldBytes_{0}, heldBytes_{0};
    std::atomic<int> connectMs_{0};
    std::atomic<bool> helloSent_{false};

    std::mutex mu_;                          // guards sideQ_, worldQ_, outQ_
    std::deque<MpSideEvent> sideQ_;
    size_t sideBytes_ = 0;                   // QA.8: what sideQ_ holds, against sideQueueCapBytes
    std::deque<MpWorldEvent> worldQ_;
    std::string outQ_;

    // net thread only
    Sock sock_;
    std::string pendingOut_;   // taken from outQ_, not yet accepted by the socket
    bool joined_ = false, terminal_ = false, extras_ = false;   // extras_: the server answered our hello
    bool kinds_ = false;       // ... and agreed to `kinds`
    bool menu_ = false;        // ... to `menu`
    MpMenuReader menuIn_;
    MpSay say_ = MpSay::Plain;   // the kind of the line being handled
    std::string lastServerLine_;   // the last [Server] line that isn't somebody joining or leaving
    static constexpr int64_t kLastWordsMs = 3000;   // said this shortly before a close, it is taken for the reason
    int64_t lastServerMs_ = 0, joinSentMs_ = 0, lastPingMs_ = 0, lastPongMs_ = 0, pingSentMs_ = 0;
};

}  // namespace eden_net
