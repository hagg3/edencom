// BuildBox.cpp - the building tools' box in the world, and the preview's copies in it. See BuildTools.h.
#include "BuildToolsState.h"
#include "BuildGhost.h"
#include "Camera.h"
#include "FileManager.h"
#include "Hud.h"
#include "Renderer.h"
#include "World.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace BuildTools {

namespace {

const State& g = state();

struct Vert { float x, y, z; unsigned char c[4]; };
const R::VertexFormat kFmt = {sizeof(Vert), {R::A_F32, 3, 0}, {R::A_U8N, 4, 12}, {}, {}, {}, {}, {}};
std::vector<Vert> g_verts;

void quad(const float p[4][3], unsigned rgb, float alpha) {
    static const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int i : order)
        g_verts.push_back({p[i][0], p[i][1], p[i][2],
                           {(unsigned char)(rgb >> 16), (unsigned char)(rgb >> 8), (unsigned char)rgb, (unsigned char)(alpha * 255)}});
}

// An edge as a ribbon that faces the eye, as wide on the screen wherever it is: in pieces, each end sized by its distance.
void edge(const float a[3], const float b[3], const float eye[3], unsigned rgb, float alpha) {
    const float len = fabsf(b[0] - a[0]) + fabsf(b[1] - a[1]) + fabsf(b[2] - a[2]);   // along one axis
    const int n = std::min(std::max((int)(len / 8), 1), 16);
    float was[2][3];
    for (int i = 0; i <= n; i++) {
        float p[3], to[3], along[3];
        for (int k = 0; k < 3; k++) {
            p[k] = a[k] + (b[k] - a[k]) * i / n;
            to[k] = eye[k] - p[k];
            along[k] = (b[k] - a[k]) / len;
        }
        const float s[3] = {along[1] * to[2] - along[2] * to[1], along[2] * to[0] - along[0] * to[2], along[0] * to[1] - along[1] * to[0]};
        const float sl = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]), far = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
        const float half = sl > 1e-5f ? 0.0022f * far / sl : 0;
        float now[2][3];
        for (int k = 0; k < 3; k++) { now[0][k] = p[k] - s[k] * half; now[1][k] = p[k] + s[k] * half; }
        if (i) {
            float q[4][3];
            for (int k = 0; k < 3; k++) { q[0][k] = was[0][k]; q[1][k] = was[1][k]; q[2][k] = now[1][k]; q[3][k] = now[0][k]; }
            quad(q, rgb, alpha);
        }
        memcpy(was, now, sizeof was);
    }
}

void draw(const R::State& s) {
    R::setState(s);
    const R::Geometry geo = {&kFmt, 0, g_verts.data(), 0, nullptr, R::I_NONE, 0, (int)g_verts.size(), R::TRIANGLES};
    R::drawWorld(geo, 0, R::Rgba{1, 1, 1, 1});
}

// One box: faint through what is in front of it, then its faces, by `alpha(face)`, and edges.
template <class Alpha> void outline(const Region::Box& b, unsigned rgb, Alpha alpha) {
    World* w = World::getWorld;
    const int ox = w->fm->chunkOffsetX * CHUNK_SIZE, oz = w->fm->chunkOffsetZ * CHUNK_SIZE;   // int first: x and z reach 65536
    Vector e, at;
    w->cam->viewPoints(&e, &at);
    const float eye[3] = {e.x - ox, e.y, e.z - oz}, out = 0.02f;   // clear of the blocks' own faces
    const float lo[3] = {b.x - ox - out, b.y - out, b.z - oz - out};
    const float hi[3] = {b.x - ox + b.nx + out, b.y + b.ny + out, b.z - oz + b.nz + out};
    const auto edges = [&](float a0) {
        g_verts.clear();
        for (int a = 0; a < 3; a++)
            for (int i = 0; i < 4; i++) {
                float p[3], q[3];
                const int b = (a + 1) % 3, c = (a + 2) % 3;
                p[a] = lo[a]; q[a] = hi[a];
                p[b] = q[b] = i & 1 ? hi[b] : lo[b];
                p[c] = q[c] = i & 2 ? hi[c] : lo[c];
                edge(p, q, eye, rgb, a0);
            }
    };
    edges(0.35f);
    draw({R::B_ALPHA, false, false, false, 0, 0});   // what is behind something, faintly
    g_verts.clear();
    for (int f = 0; f < 6; f++) {
        const int a = f / 2, b = (a + 1) % 3, c = (a + 2) % 3;
        float q[4][3];
        for (int i = 0; i < 4; i++) {
            q[i][a] = f & 1 ? hi[a] : lo[a];
            q[i][b] = i == 1 || i == 2 ? hi[b] : lo[b];
            q[i][c] = i >= 2 ? hi[c] : lo[c];
        }
        quad(q, rgb, alpha(f));
    }
    draw({R::B_ALPHA, true, false, false, -1, -2});
    edges(1);
    draw({R::B_ALPHA, true, false, false, -1, -2});
}

// The preview's copies: as many as come to four copies' worth of the largest, the box round them shows the rest.
void ghosts() {
    const Region::Box b = g.step == PASTING ? g.paste : g.box;
    World* w = World::getWorld;
    const int ox = w->fm->chunkOffsetX * CHUNK_SIZE, oz = w->fm->chunkOffsetZ * CHUNK_SIZE;
    if (g.step == PASTING) { BuildGhost::render((float)(b.x - ox), (float)b.y, (float)(b.z - oz)); return; }
    if (!BuildGhost::quads()) return;
    const Region::Box all = stackBox();
    const int len = g.axis == 0 ? b.nx : g.axis == 1 ? b.ny : b.nz;
    const int n = std::min(g.copies, std::max(1, 4 * BuildGhost::MAX_QUADS / BuildGhost::quads()));
    for (int i = 0; i < n; i++) {
        int at[3] = {all.x - ox, all.y, all.z - oz};
        at[g.axis] += (g.up ? i : g.copies - 1 - i) * (len + g.gap);   // the nearest ones first
        BuildGhost::render((float)at[0], (float)at[1], (float)at[2]);
    }
}

}  // namespace

void renderBox() {
    if (!active() || (g.step != PASTING && !g.corners) || hud()->hideui) return;
    const unsigned green = 0xc6f175, blue = 0x8cc8ff, red = 0xe05040;
    R::fogOff();
    if (g.step == PASTING || g.step == STACKING) ghosts();
    if (g.step == PASTING)   // its footprint, for a copy too large to preview
        outline(g.paste, g.fits ? blue : red, [](int f) { return f == 2 && !BuildGhost::quads() ? 0.4f : 0.1f; });
    else if (g.step == STACKING) {
        outline(g.box, green, [](int) { return 0.1f; });
        outline(stackBox(), g.fits ? blue : red, [](int) { return 0.1f; });
    } else
        outline(g.box, g.fits ? green : red,
                [](int f) { return g.step == REPLACING ? 0.1f : g.corners < 2 ? 0.25f : g.whole ? 0.2f : f == g.side ? 0.35f : 0.1f; });
}

}  // namespace BuildTools
