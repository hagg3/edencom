// MPR.5: everything a server, a matchmaker or a saved list can say to the client, through the parsers the session, the
// server list and the matchmaker tab use. Input: one mode byte, then lines. Asserts what the screens rely on.
#include "MpSession.h"
#include "ServerList.h"
#include "WireText.h"

#include <cmath>
#include <cstdlib>
using namespace eden_net;

static void must(bool ok) { if (!ok) std::abort(); }
static void text(const std::string& s, size_t cap) {
    must(s.size() <= cap);
    for (unsigned char c : s) must(c >= 0x20 && c != 0x7f);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
    if (!n) return 0;
    const std::string all((const char*)d + 1, n - 1);
    if (d[0] % 4 == 3) {   // servers.txt: a rewrite loses no server
        ServerFile f, g, h;
        if (!parseServers(all, f)) return 0;
        must(parseServers(formatServers(f), g) && parseServers(formatServers(g), h) && g.count() == h.count());
        return 0;
    }
    MpSession s;
    if (d[0] % 4) s.feedLine("[Server] Welcome, Sam! (Character Type: 3)");
    s.sendHello("0");   // else EMOD lines are ignored unread
    size_t i = 0;
    while (i <= all.size()) {
        size_t e = all.find('\n', i);
        if (e == std::string::npos) e = all.size();
        const std::string l = all.substr(i, e - i);
        i = e + 1;
        s.feedLine(l);
        ServerInfo info;
        if (parseInfoLine(l, info)) { text(info.name, 48); text(info.motd, 128); text(info.flags, 16); must(info.players <= 9999 && info.max <= 9999); }
        MatchRow row;
        if (parseMatchLine(l, row)) { text(row.name, 48); must(row.port >= 1 && row.port <= 65535 && !row.host.empty() && row.players <= 9999); }
    }
    std::vector<MpSideEvent> side;
    std::vector<MpWorldEvent> world;
    s.drainSide(side);
    s.drainWorld(world);
    for (const auto& e : side) {
        if (e.kind != MpSideEvent::Error) text(e.text, kMaxText);
        text(e.name, kMaxName);
        for (double v : e.v) must(std::fabs(v) <= kMaxPlace);
    }
    for (const auto& w : world) must(w.recs.size() <= kSnapzMaxRecords);
    return 0;
}
