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
void edge(const float a[3], const float b[3], const float eye[3], unsigned rgb, float alpha, int most = 16) {
    const float len = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
    if (len < 1e-4f) return;
    const int n = std::min(std::max((int)(len / 8), 1), most);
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

// Where the drawing's corner is in the world, and the eye from it.
struct Origin { int x, z; float eye[3]; };
Origin origin() {
    World* w = World::getWorld;
    Origin o = {w->fm->chunkOffsetX * CHUNK_SIZE, w->fm->chunkOffsetZ * CHUNK_SIZE, {}};
    Vector e, at;
    w->cam->viewPoints(&e, &at);
    o.eye[0] = e.x - o.x; o.eye[1] = e.y; o.eye[2] = e.z - o.z;
    return o;
}

// The shape, one block high, in blocks from the box's corner: made once, and stretched to the box's height.
struct ShapeVert { int16_t x, y, z, pad; };   // no colour: a draw's own is used only without one
const R::VertexFormat kShapeFmt = {sizeof(ShapeVert), {R::A_S16, 3, 0}, {}, {}, {}, {}, {}, {}};
R::Buf g_shape = 0;
int g_shapeFrom[7];       // the first vertex of each side, and the end

void makeShape() {
    std::vector<ShapeVert> v;
    const std::vector<ShapeFace> faces = shapeFaces(g.columns, g.box.nx, g.box.nz);
    for (int side = 0; side < 6; side++) {
        g_shapeFrom[side] = (int)v.size();
        const int a = side / 2, b = (a + 1) % 3, c = (a + 2) % 3;
        for (const ShapeFace& f : faces) {
            if (f.side != side) continue;
            for (int i : {0, 1, 2, 0, 2, 3}) {
                int16_t p[3];
                p[a] = f.lo[a];
                p[b] = i == 1 || i == 2 ? f.hi[b] : f.lo[b];
                p[c] = i >= 2 ? f.hi[c] : f.lo[c];
                v.push_back({p[0], p[1], p[2], 0});
            }
        }
    }
    g_shapeFrom[6] = (int)v.size();
    g_shape = R::bufCreate(R::BK_VERTEX, R::U_STATIC);
    R::bufData(g_shape, v.data(), v.size() * sizeof(ShapeVert));
}

// The box's shape: its sides, by `alpha(side)`, and the straight lines between the points it was made from.
template <class Alpha> void shape(unsigned rgb, Alpha alpha) {
    if (!g_shape) makeShape();
    const Origin o = origin();
    const float x = (float)(g.box.x - o.x), z = (float)(g.box.z - o.z), lo = g.box.y - 0.02f, hi = g.box.y + g.box.ny + 0.02f;
    const size_t n = g.outline.size();
    const int most = std::min(std::max(128 / std::max((int)n, 1), 4), 16);   // of a line's pieces: many lines get fewer each
    const auto lines = [&](float a0) {
        g_verts.clear();
        for (size_t i = 0; i < n; i++) {
            const Region::Column &p = g.outline[i], &q = g.outline[(i + 1) % n];
            const float a[3] = {x + p.x + 0.5f, lo, z + p.z + 0.5f}, b[3] = {x + q.x + 0.5f, lo, z + q.z + 0.5f};
            const float c[3] = {a[0], hi, a[2]}, d[3] = {b[0], hi, b[2]};
            edge(a, b, o.eye, rgb, a0, most);
            edge(c, d, o.eye, rgb, a0, most);
            edge(a, c, o.eye, rgb, a0, most);
        }
    };
    lines(0.35f);
    if (n) draw({R::B_ALPHA, false, false, false, 0, 0});
    R::setState({R::B_ALPHA, true, false, false, -1, -2});
    R::mv().push();
    R::mv().translate(x, lo, z);
    R::mv().scale(1, hi - lo, 1);
    for (int side = 0; side < 6; side++) {
        const int from = g_shapeFrom[side], count = g_shapeFrom[side + 1] - from;
        const R::Geometry geo = {&kShapeFmt, g_shape, nullptr, 0, nullptr, R::I_NONE, from, count, R::TRIANGLES};
        if (count) R::drawWorld(geo, 0, R::Rgba{(rgb >> 16) / 255.0f, (rgb >> 8 & 255) / 255.0f, (rgb & 255) / 255.0f, alpha(side)});
    }
    R::mv().pop();
    lines(1);
    if (n) draw({R::B_ALPHA, true, false, false, -1, -2});
}

// The points tapped so far: their blocks, the first one brighter, the lines between them, and faintly the one that would close it.
void points(unsigned rgb) {
    const Origin o = origin();
    const std::vector<Point>& p = g.points;
    const float out = 0.02f;
    const auto mid = [&](const Point& a, float at[3]) { at[0] = a.x - o.x + 0.5f; at[1] = a.y + 1 + out; at[2] = a.z - o.z + 0.5f; };
    const auto lines = [&](float a0) {
        g_verts.clear();
        for (size_t i = 0; i < p.size(); i++) {
            const float x = (float)(p[i].x - o.x), z = (float)(p[i].z - o.z), y = p[i].y + 1 + out;
            const float c[4][3] = {{x, y, z}, {x + 1, y, z}, {x + 1, y, z + 1}, {x, y, z + 1}};
            for (int k = 0; k < 4; k++) edge(c[k], c[(k + 1) % 4], o.eye, rgb, a0);
            const bool last = i + 1 == p.size();
            if (last && p.size() < 3) break;
            float a[3], b[3];
            mid(p[i], a);
            mid(p[last ? 0 : i + 1], b);
            edge(a, b, o.eye, rgb, last ? a0 * 0.35f : a0);
        }
    };
    lines(0.35f);
    draw({R::B_ALPHA, false, false, false, 0, 0});
    g_verts.clear();
    for (size_t i = 0; i < p.size(); i++) {
        const float lo[3] = {p[i].x - o.x - out, p[i].y - out, p[i].z - o.z - out};
        for (int f = 0; f < 6; f++) {
            const int a = f / 2, b = (a + 1) % 3, c = (a + 2) % 3;
            float q[4][3];
            for (int k = 0; k < 4; k++) {
                q[k][a] = lo[a] + (f & 1 ? 1 + 2 * out : 0);
                q[k][b] = lo[b] + (k == 1 || k == 2 ? 1 + 2 * out : 0);
                q[k][c] = lo[c] + (k >= 2 ? 1 + 2 * out : 0);
            }
            quad(q, rgb, i ? 0.3f : 0.6f);
        }
    }
    draw({R::B_ALPHA, true, false, false, -1, -2});
    lines(1);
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

void dropShape() {
    if (g_shape) R::bufDestroy(g_shape);
    g_shape = 0;
}

std::vector<ShapeFace> shapeFaces(const std::vector<uint8_t>& columns, int nx, int nz) {
    std::vector<ShapeFace> out;
    const auto in = [&](int x, int z) { return x >= 0 && z >= 0 && x < nx && z < nz && columns[(size_t)x * nz + z]; };
    const auto add = [&](int side, int x0, int y0, int z0, int x1, int y1, int z1) {
        out.push_back({side, {(int16_t)x0, (int16_t)y0, (int16_t)z0}, {(int16_t)x1, (int16_t)y1, (int16_t)z1}});
    };
    // Top and bottom: runs along z, each taken on along x while the next row has the same one.
    std::vector<int> open((size_t)nz, 0), next((size_t)nz, 0);   // by a run's start: 1 + the row it began in | its end
    std::vector<int> end((size_t)nz, 0), nextEnd((size_t)nz, 0);
    for (int x = 0; x <= nx; x++) {
        std::fill(next.begin(), next.end(), 0);
        for (int z = 0; z < nz;) {
            if (!in(x, z)) { z++; continue; }
            const int from = z;
            while (in(x, z)) z++;
            const bool same = open[from] && end[from] == z;
            next[from] = same ? open[from] : x + 1;
            nextEnd[from] = z;
            if (same) open[from] = 0;
        }
        for (int z = 0; z < nz; z++)
            if (open[z]) { add(2, open[z] - 1, 0, z, x, 0, end[z]); add(3, open[z] - 1, 1, z, x, 1, end[z]); }
        open.swap(next);
        end.swap(nextEnd);
    }
    // The walls: runs of columns with none beside them on that side.
    for (int up = 0; up < 2; up++) {
        const int d = up ? 1 : -1;
        for (int x = 0; x < nx; x++)
            for (int z = 0; z < nz; z++) {
                const int from = z;
                while (in(x, z) && !in(x + d, z)) z++;
                if (z > from) add(up, x + up, 0, from, x + up, 1, z);
            }
        for (int z = 0; z < nz; z++)
            for (int x = 0; x < nx; x++) {
                const int from = x;
                while (in(x, z) && !in(x, z + d)) x++;
                if (x > from) add(4 + up, from, 0, z + up, x, 1, z + up);
            }
    }
    return out;
}

void renderBox() {
    if (!active() || (g.step == OUTLINING ? g.points.empty() : g.step != PASTING && !g.corners) || hud()->hideui) return;
    const unsigned green = 0xc6f175, blue = 0x8cc8ff, red = 0xe05040;
    R::fogOff();
    if (g.step == PASTING || g.step == STACKING) ghosts();
    const auto selection = [&](unsigned rgb, auto alpha) { if (g.columns.empty()) outline(g.box, rgb, alpha); else shape(rgb, alpha); };
    if (g.step == OUTLINING) points(g.fits ? green : red);
    else if (g.step == PASTING)   // its footprint, for a copy too large to preview
        outline(g.paste, g.fits ? blue : red, [](int f) { return f == 2 && !BuildGhost::quads() ? 0.4f : 0.1f; });
    else if (g.step == STACKING) {
        selection(green, [](int) { return 0.1f; });
        outline(stackBox(), g.fits ? blue : red, [](int) { return 0.1f; });
    } else
        selection(g.fits ? green : red,
                [](int f) { return g.step != BOX ? 0.1f : g.corners < 2 ? 0.25f : g.whole ? 0.2f : f == g.side ? 0.35f : 0.1f; });
}

}  // namespace BuildTools
