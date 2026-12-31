// WireText.h: what the client takes from the wire as text or as a place. The server, a matchmaker and other players
// are strangers: whatever they send reaches a screen, a texture and the terminal only through here.
#pragma once
#include <cstddef>
#include <string>

namespace eden_net {

constexpr size_t kMaxText = 2048;    // one chat or [Server] line; the longest real one is a /list of 64 names
constexpr size_t kMaxName = 31;      // a player name: servers allow 20 bytes, MpWorld::PeerView holds 31
constexpr size_t kMaxHello = 512;    // an EMOD:hello line, either way
constexpr double kMaxPlace = 2e7;    // positions and speeds: past the 24-bit coordinates every server uses
inline bool g_testRawWire = false;   // --mp-mutate=rawwire: text passes uncleaned (fails --mp-replay leg 12b)

// No control bytes, no broken UTF-8, at most `cap` bytes (never splitting a character).
inline std::string cleanText(const std::string& s, size_t cap) {
    if (g_testRawWire) return s;
    std::string o;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        const size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool ok = len && i + len <= s.size() && c >= 0x20 && c != 0x7f;
        for (size_t k = 1; ok && k < len; ++k) ok = ((unsigned char)s[i + k] & 0xC0) == 0x80;
        if (!ok) { ++i; continue; }
        if (o.size() + len > cap) break;
        o.append(s, i, len);
        i += len;
    }
    return o;
}

}  // namespace eden_net
