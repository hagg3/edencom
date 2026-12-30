//
//  MpPeers.cpp
//  Eden
//
//  MP.5: the other players of a multiplayer session (their positions, avatars and name tags) and our own POSVEL out.
//  Declared in MpWorld.h.
//
#include "MpWorld.h"
#include "Globals.h"
#include "World.h"
#include "Player.h"
#include "Camera.h"
#include "Model.h"
#include "GLWidgets.h"
#include "NameTags.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

float eden_nameplates = 2.0f;   // Settings.cpp: 0 off, 1 within NameTags::RANGE, 2 at any distance

namespace MpWorld {

const char* testTagOnly = nullptr;

namespace {

const int kPeerSilenceMs = 30000;     // a peer that said nothing this long is gone (we send/expect 1 Hz at least)
const int kPosVelMovingMs = 250, kPosVelIdleMs = 1000;
const float kSnapDist = 12.0f;        // farther than this from where it should be: jump, don't glide
const float kMaxExtrapolate = 0.6f;   // seconds of dead reckoning past the last report

struct Peer {
    bool used = false;
    std::string name;
    int type = 0;
    Vector pos, target, vel;   // pos: shown; target: last report; vel: last report (blocks/s)
    bool haveVel = false;
    int64_t lastMs = 0;        // last line from them
    float yaw = 0;
    int motion = 0;
    int body = -1;             // Model.cpp's body slot; -1: a tag only (more players than bodies)
    GLW::Label tag;
    std::string tagText;       // what `tag` holds ("" = not rastered)
    float tagPt = 0;
};
Peer g_peers[MAX_PEERS];
int g_posVelSent = 0;
int64_t g_lastSendMs = 0;
float g_lastSent[6] = {0, 0, 0, 0, 0, 0};
bool g_sentOnce = false;

Peer* findPeer(const char* name) {
    for (auto& p : g_peers) if (p.used && p.name == name) return &p;
    return nullptr;
}

void freePeer(int i) {
    g_peers[i].used = false;
    g_peers[i].tag.clear();
    g_peers[i].tagText.clear();
    if (g_peers[i].body >= 0) HideRemoteBody(g_peers[i].body);
    g_peers[i].body = -1;
}

// The lowest body slot no peer wears, or -1.
int freeBody() {
    for (int b = 0; b < MAX_REMOTE_BODIES; ++b) {
        bool worn = false;
        for (const auto& p : g_peers) worn = worn || (p.used && p.body == b);
        if (!worn) return b;
    }
    return -1;
}

float angleLerp(float a, float b, float t) {   // degrees, the short way round
    float d = std::fmod(b - a + 540.0f, 360.0f) - 180.0f;
    return a + d * t;
}

}  // namespace

int avatarModel(int t) {
    // Vanilla's characterType picks one of 18 models, 7 of which Emod ships (the rest are closed assets).
    static const int kMap[11] = {M_GREEN, M_MOOF, M_BATTY, M_NERGLE, M_STUMPY, M_CHARGER, M_STALKER,
                                 M_GREEN, M_MOOF, M_BATTY, M_NERGLE};
    return kMap[t < 0 ? 0 : (t > 10 ? 10 : t)];
}

void peerSeen(const char* name, int characterType, int verb, const double v[6]) {
    if (!name || !*name || !active()) return;
    Peer* p = findPeer(name);
    const int64_t now = clockMs();
    if (!p) {
        if (verb == 1) return;   // a velocity says nothing about where: their next position will
        int slot = -1;
        for (int i = 0; i < MAX_PEERS; ++i) if (!g_peers[i].used) { slot = i; break; }
        if (slot < 0) return;   // the server holds 64 players
        p = &g_peers[slot];
        p->used = true;
        p->name = name;
        p->haveVel = false;
        p->vel = MakeVector(0, 0, 0);
        p->pos = p->target = MakeVector((float)v[0], (float)v[1], (float)v[2]);
        p->tagText.clear();
        p->body = -1;
        p->motion = 0;
        p->yaw = 0;
    }
    p->type = characterType;
    if (verb != 1) p->target = MakeVector((float)v[0], (float)v[1], (float)v[2]);
    if (verb != 0) { p->vel = MakeVector((float)v[3], (float)v[4], (float)v[5]); p->haveVel = true; }
    else if (!p->haveVel) p->vel = MakeVector(0, 0, 0);
    p->lastMs = now;
    if (verb == 1 && !p->haveVel) p->haveVel = true;
}

void peerLeft(const char* name) {
    for (int i = 0; i < MAX_PEERS; ++i)
        if (g_peers[i].used && g_peers[i].name == name) freePeer(i);
}

void peersClear() {
    for (int i = 0; i < MAX_PEERS; ++i) if (g_peers[i].used) freePeer(i);
    g_sentOnce = false;
    g_lastSendMs = 0;   // the next session's first send must not wait on this one's clock
}

void peersUpdate(float etime) {
    World* w = World::getWorld;
    const int64_t now = clockMs();
    const float bh = w->player ? w->player->boxheight : 6.0f;
    for (int i = 0; i < MAX_PEERS; ++i) {
        Peer& p = g_peers[i];
        if (!p.used) continue;
        if (now - p.lastMs > kPeerSilenceMs) { freePeer(i); continue; }
        // Dead reckoning: where the last report says they are now, then glide there.
        const float age = std::min((float)(now - p.lastMs) * 0.001f, kMaxExtrapolate);
        const Vector goal = MakeVector(p.target.x + p.vel.x * age, p.target.y + p.vel.y * age, p.target.z + p.vel.z * age);
        const float dx = goal.x - p.pos.x, dy = goal.y - p.pos.y, dz = goal.z - p.pos.z;
        if (dx * dx + dy * dy + dz * dz > kSnapDist * kSnapDist) {
            p.pos = goal;
        } else {
            const float k = std::min(1.0f, etime * 10.0f);
            p.pos.x += dx * k; p.pos.y += dy * k; p.pos.z += dz * k;
        }
        const float hs2 = p.vel.x * p.vel.x + p.vel.z * p.vel.z;
        if (hs2 > 0.25f) p.yaw = angleLerp(p.yaw, (float)(std::atan2(p.vel.z, p.vel.x) * 180.0 / M_PI), std::min(1.0f, etime * 12.0f));
        p.motion = std::fabs(p.vel.y) > 2.0f ? PB_JUMP : (hs2 > 0.25f ? PB_WALK : PB_IDLE);
        if (p.body < 0) p.body = freeBody();
        if (p.body >= 0) UpdateRemoteBody(p.body, avatarModel(p.type), MakeVector(p.pos.x, p.pos.y - bh * 0.5f, p.pos.z), p.yaw, p.motion, etime);
    }
    // POSVEL out: 4 Hz while anything about the player's motion changed, 1 Hz otherwise.
    Player* pl = w->player;
    if (link() && pl && !pl->dead) {
        const float cur[6] = {pl->pos.x, pl->pos.y, pl->pos.z, pl->vel.x, pl->vel.y, pl->vel.z};
        bool changed = !g_sentOnce;
        for (int k = 0; k < 6; ++k) changed = changed || std::fabs(cur[k] - g_lastSent[k]) > 0.01f;
        const int64_t gap = now - g_lastSendMs;
        if (gap >= kPosVelIdleMs || (changed && gap >= kPosVelMovingMs)) {
            char b[160];
            std::snprintf(b, sizeof b, "POSVEL:%.2f:%.2f:%.2f:%.2f:%.2f:%.2f", cur[0], cur[1], cur[2], cur[3], cur[4], cur[5]);
            link()->sendLine(b);
            std::memcpy(g_lastSent, cur, sizeof cur);
            g_lastSendMs = now;
            g_sentOnce = true;
            ++g_posVelSent;
        }
    }
}

// FT.11: a peer's tag sits a block above its head. `far`: over NameTags::RANGE away, so smaller and with the distance.
static bool tagPoint(const Peer& p, float* sx, float* sy, float* depth, bool* far, int* blocks) {
    const World* w = World::getWorld;
    if (eden_nameplates <= 0.0f || !w->player) return false;
    const float bh = w->player->boxheight;
    const float dx = p.pos.x - w->player->pos.x, dz = p.pos.z - w->player->pos.z;
    const float d = std::sqrt(dx * dx + dz * dz);
    *far = d > NameTags::RANGE;   // by the distance the tag shows, not the camera's depth
    if (*far && eden_nameplates < 2.0f) return false;
    if (!NameTags::point(MakeVector(p.pos.x, p.pos.y + bh * 0.5f + 1.0f, p.pos.z), sx, sy, depth, 1e9f)) return false;
    *blocks = (int)std::lround(d / 5.0f) * 5;   // in fives: a moving peer re-rasters its tag rarely
    return true;
}

void renderPeerTags() {
    World* w = World::getWorld;
    if (!active() || !w->cam) return;
    struct Tag { Peer* p; float sx, sy, depth; bool far; int blocks; };
    Tag tags[MAX_PEERS];
    int n = 0;
    for (auto& p : g_peers) {
        Tag& t = tags[n];
        if (!p.used || !tagPoint(p, &t.sx, &t.sy, &t.depth, &t.far, &t.blocks)) continue;
        if (testTagOnly && p.name != testTagOnly) continue;
        t.p = &p;
        ++n;
    }
    if (!n) return;
    std::sort(tags, tags + n, [](const Tag& a, const Tag& b) { return a.depth > b.depth; });   // near ones on top
    const float nearPt = GLW::textPt(18, GLW::FACE_DISPLAY), farPt = GLW::textPt(13, GLW::FACE_DISPLAY);
    NameTags::begin();
    for (int i = 0; i < n; ++i) {
        Peer& p = *tags[i].p;
        const std::string text = tags[i].far ? p.name + " " + std::to_string(tags[i].blocks) : p.name;
        const float pt = tags[i].far ? farPt : nearPt;
        if (p.tagText != text || p.tagPt != pt) {
            p.tag.set(text.c_str(), pt, UITextAlignmentCenter, 0, GLW::FACE_DISPLAY);
            p.tagText = text;
            p.tagPt = pt;
        }
        NameTags::draw(p.tag, tags[i].sx, tags[i].sy, tags[i].depth);
    }
    NameTags::end();
}

bool peerTagNdc(int i, float* nx, float* ny, std::string* text) {
    if (!World::getWorld->cam) return false;
    int k = 0, blocks = 0;
    float sx, sy, zc;
    bool far = false;
    const float us = NameTags::kitScale();
    for (auto& p : g_peers) {
        if (!p.used || k++ != i) continue;
        if (!tagPoint(p, &sx, &sy, &zc, &far, &blocks)) return false;
        if (text) *text = far ? p.name + " " + std::to_string(blocks) : p.name;
        // Where the pill's centre is drawn: kit point * kit factor, over renderPeerTags' ortho, as NDC.
        *nx = sx * us / (SCREEN_WIDTH * us) * 2.0f - 1.0f;
        *ny = sy * us / (SCREEN_HEIGHT * us) * 2.0f - 1.0f;
        return true;
    }
    return false;
}

int peerCount() {
    int n = 0;
    for (auto& p : g_peers) n += p.used ? 1 : 0;
    return n;
}

bool peerView(int i, PeerView* o) {
    int k = 0;
    for (int s = 0; s < MAX_PEERS; ++s) {
        if (!g_peers[s].used) continue;
        if (k++ != i) continue;
        const Peer& p = g_peers[s];
        std::snprintf(o->name, sizeof o->name, "%s", p.name.c_str());
        o->type = p.type; o->motion = p.motion; o->yaw = p.yaw; o->slot = p.body;
        o->x = p.pos.x; o->y = p.pos.y; o->z = p.pos.z;
        o->tx = p.target.x; o->ty = p.target.y; o->tz = p.target.z;
        return true;
    }
    return false;
}

int posVelSent() { return g_posVelSent; }

}  // namespace MpWorld
