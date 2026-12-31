#include "Places.h"
#include "Player.h"
#include "Resources.h"
#include "StrUtil.h"
#include "Terrain.h"
#include "World.h"
#include <algorithm>
#include <cmath>

extern bool FLY_ALLOWED;

namespace Places {

bool testForget = false;

namespace {

std::vector<Place> g_list;
bool g_dirty = false, g_newer = false;

Player* player() { return World::getWorld->player; }
void changed() { g_dirty = !testForget; }

std::string cleanName(const std::string& typed) {
    std::string s;
    for (unsigned char c : typed) if (c >= 32 && c != 127) s += (char)c;
    if (s.size() >= emod::PLACES_NAME) {
        size_t n = emod::PLACES_NAME - 1;
        while (n && ((unsigned char)s[n] & 0xc0) == 0x80) --n;   // not half a letter
        s.resize(n);
    }
    const size_t a = s.find_first_not_of(' ');
    s = a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(' ') - a + 1);
    return utf8_valid(s) ? s : "";
}

// Into what the record allows (places_parse): one that isn't would fail the whole save. A NaN becomes the high end.
void inside(Place* p) {
    const auto to = [](float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); };
    p->x = to(p->x, 0, 524287);
    p->z = to(p->z, 0, 524287);
    p->y = to(p->y, -1024, 1024);
    p->yaw = to(std::fmod(p->yaw, 360.0f), -360, 360);
    p->pitch = to(p->pitch, -90, 90);
}

bool overNothing() {   // a drop of more than 4 blocks, and not into water
    Player* p = player();
    const Vector at = p->pos;
    const int feet = (int)std::floor(at.y - p->boxheight / 2);
    bool land = false;
    for (int d = 0; d <= 4 && !land; ++d) {
        p->pos.y = at.y - d - 0.1f;
        land = p->boxBlocked() || getLandc((int)at.x, (int)at.z, feet - d) > 0;
    }
    p->pos = at;
    return !land;
}

}  // namespace

const std::vector<Place>& list() { return g_list; }
const char* closed() { return g_newer ? "A newer Eden CE saved the places in this world. Update to use them." : NULL; }
bool full() { return g_list.size() >= emod::PLACES_MAX; }

Place here() {
    const Player* p = player();
    Place a;
    a.x = p->pos.x;
    a.y = p->pos.y - p->boxheight / 2;
    a.z = p->pos.z;
    a.yaw = p->yaw;
    a.pitch = p->pitch;
    inside(&a);
    return a;
}

Place onTop(int x, int z, float top) {
    Place a = here();
    a.x = x + 0.5f;
    a.y = top;
    a.z = z + 0.5f;
    a.pitch = -15;   // Player::reset's
    return a;
}

std::string freeName() {
    for (int i = 1;; ++i) {
        const std::string s = strf("Place %d", i);
        if (std::none_of(g_list.begin(), g_list.end(), [&](const Place& p) { return p.name == s; })) return s;
    }
}

void add(Place p, const std::string& typed) {
    if (closed() || full()) return;
    p.name = cleanName(typed);
    if (p.name.empty()) p.name = freeName();
    inside(&p);
    g_list.push_back(std::move(p));
    changed();
}
void rename(size_t i, const std::string& typed) {
    const std::string name = cleanName(typed);
    if (closed() || i >= g_list.size() || name.empty() || name == g_list[i].name) return;
    g_list[i].name = name;
    changed();
}
void remove(size_t i) {
    if (closed() || i >= g_list.size()) return;
    g_list.erase(g_list.begin() + (long)i);
    changed();
}

bool go(Place a) {   // a copy: the load fills the list again
    Resources::getResources->playSound(S_WARP_HOME_ACTIVATED);   // before the load, which drops sounds
    if (!World::getWorld->terrain->warpToPoint(std::floor(a.x), std::floor(a.z), a.y)) return false;
    Player* p = player();
    p->pos = MakeVector(a.x, a.y + p->boxheight / 2 + 0.01f, a.z);
    p->vel = MakeVector(0, 0, 0);
    p->yaw = a.yaw;
    p->pitch = a.pitch;
    p->unstick();   // something was built there since
    p->lpos = p->pos;
    if (FLY_ALLOWED && overNothing()) fly_set_state(1);
    return true;
}

void load(const uint8_t* rec, size_t n) {
    std::vector<Place>().swap(g_list);
    g_dirty = g_newer = false;
    std::string why;
    if (!n || emod::places_parse(rec, n, &g_list, &why)) return;
    g_newer = n >= 4 && (rec[0] | rec[1] << 8 | (uint32_t)rec[2] << 16 | (uint32_t)rec[3] << 24) > (uint32_t)emod::PLACES_VERSION;
    printg("places: ignored: %s\n", why.c_str());
}
bool needsSave() { return g_dirty; }
std::vector<uint8_t> encode() {
    std::vector<uint8_t> b;
    emod::places_build(g_list, b);
    return b;
}
void saved() { g_dirty = false; }

}  // namespace Places
