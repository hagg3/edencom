// MpExtras.h: may we say `EMOD:hello` to this server? Only one whose INFO reply has the flag `x` may ever hear the word
// (docs/networking.md "Extras"); the official server must see nothing new. When to ask, and what the answer means.
#pragma once
#include <cstdint>

#include "ServerList.h"

namespace eden_net {

inline bool g_testBlindHello = false;   // --mp-mutate=blindhello: hello whatever INFO says (fails --mp-replay leg 11f)

inline bool g_testBlindMenu = false;    // --mp-mutate=blindmenu: a menu offered whatever the hello says (fails leg 11g)

class ExtrasAsk {
public:
    void start(int64_t now) { due_ = now; tries_ = 0; }   // at the welcome: a socket that waits to join is rationed
    // TRUE: probe the server now, and hand the result to answered().
    bool due(int64_t now) {
        if (due_ < 0 || now < due_) return false;
        due_ = -1;
        ++tries_;
        return true;
    }
    // TRUE: say hello. A server that took the question and said nothing (the official one) is never asked again; one that
    // was full or didn't let us connect is, after 10 s and once more after 60 s.
    bool answered(int64_t now, const ProbeResult& r) {
        if (g_testBlindHello) return true;
        if (r.hasInfo) return r.info.flags.find('x') != std::string::npos;
        if (r.status != ProbeStatus::OnlineBasic && tries_ < 3) due_ = now + (tries_ == 1 ? 10000 : 60000);
        return false;
    }

private:
    int64_t due_ = -1;
    int tries_ = 0;
};

}  // namespace eden_net
