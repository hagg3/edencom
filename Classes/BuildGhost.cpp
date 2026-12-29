// BuildGhost.cpp - see BuildGhost.h.
#include "BuildGhost.h"
#include "BlockRegistry.h"
#include "Horizon.h"
#include "Renderer.h"
#include "Resources.h"
#include "TerrainChunk.h"   // tc_quadIndices
#include <algorithm>
#include <cmath>

namespace BuildGhost {

namespace {

const R::VertexFormat kFmt = {sizeof(Vert), {R::A_S16, 3, 0}, {R::A_U8N, 4, 8}, {}, {}, {}, {}, {}};
const horizon::Face kFace[6] = {horizon::FACE_XN, horizon::FACE_XP, horizon::FACE_DOWN, horizon::FACE_UP, horizon::FACE_ZN, horizon::FACE_ZP};
const int UNIT = 4;           // of a vertex, in a block

R::Buf g_buf = 0;
int g_quads = 0;
// The tiles' average colours, kept between previews: reading them decodes both atlases. A mod pack brings tiles of its own
// and uploads its atlas again, which reads them again.
const horizon::Palette& palette() {
    static horizon::Palette p;
    static int read = -1;   // the atlas uploads it was read after
    const int uploads = Resources::getResources->atlasUploads(1) + Resources::getResources->atlasUploads(2);
    if (uploads != read) for (int atlas = 0; atlas < 2; ++atlas) p.build(atlas);
    read = uploads;
    return p;
}

// What a block of the clip looks like in this world: a mod block's byte is the number it had where it was copied.
struct Looks {
    uint8_t type[256];
    int paint[256];           // -1 = the clip's
    explicit Looks(const Region::Clip& k) {
        for (int i = 0; i < 256; ++i) { type[i] = (uint8_t)i; paint[i] = -1; }
        for (const Region::LocalName& l : k.names) {
            const int id = l.name.empty() ? -1 : BlockRegistry::idOf(l.name);
            type[l.id] = id >= 0 ? (uint8_t)id : l.standType;
            if (id < 0) paint[l.id] = l.standPaint;
        }
    }
};

struct Builder {
    const Looks looks;
    std::vector<Vert>& out;
    // The rectangle lo..hi of side `face` (2 * axis + 1 for the high end), where lo and hi agree on that axis.
    bool quad(int face, const int lo[3], const int hi[3], int type, int paint) {
        if (out.size() >= (size_t)MAX_QUADS * 4) return false;
        const int a = face / 2, u = (a + 1) % 3, v = (a + 2) % 3;
        uint8_t rgb[3];
        palette().colour(looks.type[type], looks.paint[type] >= 0 ? looks.paint[type] : paint, kFace[face], rgb);
        for (int i = 0; i < 4; ++i) {   // tc_quadIndices' order, counter-clockwise from outside
            const bool far = (i >= 2) == (face & 1), up = !(i & 1);
            int p[3];
            p[a] = lo[a];
            p[u] = far ? hi[u] : lo[u];
            p[v] = up ? hi[v] : lo[v];
            out.push_back({(int16_t)p[0], (int16_t)p[1], (int16_t)p[2], 0, {rgb[0], rgb[1], rgb[2], 255}});
        }
        return true;
    }
};

// The small blocks of one voxel, each a cube: only what faces another cell of it is left out.
bool host(Builder& b, const SmallHost& h, const int at[3]) {
    const int n = h.n, s = UNIT / n;
    for (int x = 0; x < n; ++x)
        for (int y = 0; y < n; ++y)
            for (int z = 0; z < n; ++z) {
                const int i = sh_index(n, x, z, y), cell[3] = {x, y, z};
                if (!h.type(i)) continue;
                for (int f = 0; f < 6; ++f) {
                    const int a = f / 2;
                    int next[3] = {x, y, z}, lo[3], hi[3];
                    next[a] += f & 1 ? 1 : -1;
                    if (next[a] >= 0 && next[a] < n && h.type(sh_index(n, next[0], next[2], next[1]))) continue;
                    for (int k = 0; k < 3; ++k) { lo[k] = at[k] * UNIT + cell[k] * s; hi[k] = lo[k] + s; }
                    lo[a] = hi[a] = f & 1 ? hi[a] : lo[a];
                    if (!b.quad(f, lo, hi, h.type(i), h.paint(i))) return false;
                }
            }
    return true;
}

}  // namespace

bool mesh(const Region::Clip& k, std::vector<Vert>* out) {
    out->clear();
    Builder b = {Looks(k), *out};
    const int N[3] = {k.nx, k.ny, k.nz};
    // The air that reaches the outside: flooded a vertical run at a time, from a layer of air round the clip that is itself
    // inside a layer of walls, so no step needs a bounds check. 0 = air not reached, 1 = reached, 2 = solid or wall.
    const int Y = k.ny + 4, Z = k.nz + 4, DX = Y * Z;
    const auto id = [&](int x, int y, int z) { return (x * Z + z) * Y + y; };   // of a clip cell; -1 = the air round it
    std::vector<uint8_t> air((size_t)(k.nx + 4) * DX, 2);
    for (int x = -1; x <= k.nx; ++x)
        for (int z = -1; z <= k.nz; ++z) std::fill_n(&air[id(x + 2, 1, z + 2)], Y - 2, (uint8_t)0);
    for (int x = 0; x < k.nx; ++x)
        for (int z = 0; z < k.nz; ++z) {
            const uint8_t* t = &k.types[k.at(x, z, 0)];   // y is consecutive
            for (int y = 0; y < k.ny; ++y)
                if (t[y] && t[y] != TYPE_CUSTOM) air[id(x + 2, y + 2, z + 2)] = 2;
        }
    std::vector<int> todo(1, id(1, 1, 1));
    while (!todo.empty()) {
        int i = todo.back();
        todo.pop_back();
        if (air[i]) continue;
        while (!air[i - 1]) --i;
        for (bool in[4] = {}; !air[i]; ++i) {
            air[i] = 1;
            const int side[4] = {i - DX, i + DX, i - Y, i + Y};
            for (int f = 0; f < 4; ++f) {   // one cell of each run beside this one
                const bool open = !air[side[f]];
                if (open && !in[f]) todo.push_back(side[f]);
                in[f] = open;
            }
        }
    }
    std::vector<int> face;   // one layer: type and paint where it shows, else 0
    for (int f = 0; f < 6; ++f) {
        const int a = f / 2, u = (a + 1) % 3, v = (a + 2) % 3, step = f & 1 ? 1 : -1;
        face.assign((size_t)N[u] * N[v], 0);
        for (int s = 0; s < N[a]; ++s) {
            for (int i = 0; i < N[u]; ++i)
                for (int j = 0; j < N[v]; ++j) {
                    int p[3];
                    p[a] = s; p[u] = i; p[v] = j;
                    const int o = k.at(p[0], p[2], p[1]), t = k.types[o];
                    p[a] += step;
                    face[i * N[v] + j] = t && t != TYPE_CUSTOM && air[id(p[0] + 2, p[1] + 2, p[2] + 2)] == 1 ? t | k.paints[o] << 8 : 0;
                }
            for (int i = 0; i < N[u]; ++i)
                for (int j = 0; j < N[v];) {
                    const int look = face[i * N[v] + j];
                    if (!look) { ++j; continue; }
                    int w = 1, h = 1;
                    while (j + w < N[v] && face[i * N[v] + j + w] == look) ++w;
                    const auto row = [&](int r) {
                        for (int c = 0; c < w; ++c) if (face[r * N[v] + j + c] != look) return false;
                        return true;
                    };
                    while (i + h < N[u] && row(i + h)) ++h;
                    for (int r = i; r < i + h; ++r) std::fill_n(face.begin() + r * N[v] + j, w, 0);
                    int lo[3], hi[3];
                    lo[a] = hi[a] = (s + (f & 1)) * UNIT;
                    lo[u] = i * UNIT; hi[u] = (i + h) * UNIT;
                    lo[v] = j * UNIT; hi[v] = (j + w) * UNIT;
                    if (!b.quad(f, lo, hi, look & 255, look >> 8)) { out->clear(); return false; }
                    j += w;
                }
        }
    }
    for (const Region::Clip::Host& h : k.hosts) {
        const int col = h.at / k.ny, at[3] = {col / k.nz, h.at % k.ny, col % k.nz};
        if (!host(b, h.h, at)) { out->clear(); return false; }
    }
    return true;
}

std::vector<uint8_t> picture(const Region::Clip& k, int side) {
    std::vector<uint8_t> px((size_t)side * side * 4, 0);
    const Looks looks(k);
    const double N[3] = {(double)k.nx, (double)k.ny, (double)k.nz};
    // Looking along (-1, -1, -1): right is (1, 0, -1), up (-1, 2, -1). How much of each the box takes, corner to corner.
    const double r2 = std::sqrt(2.0), r6 = std::sqrt(6.0);
    const double span = std::max((N[0] + N[2]) / r2, (N[0] + N[2] + 2 * N[1]) / r6) * 1.02;
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            const double u = ((i + 0.5) / side - 0.5) * span / r2, v = (0.5 - (j + 0.5) / side) * span / r6;
            double p[3] = {N[0] / 2 + u - v, N[1] / 2 + 2 * v, N[2] / 2 - u - v};
            // On to where the line has come in by all three high sides, the last of them the face it enters.
            int face = 0;
            for (int a = 1; a < 3; ++a) if (p[a] - N[a] > p[face] - N[face]) face = a;
            const double back = p[face] - N[face];
            int c[3];
            double next[3];   // how far to the next cell down, by axis
            for (int a = 0; a < 3; ++a) {
                p[a] -= back;
                c[a] = a == face ? (int)N[a] - 1 : (int)std::floor(p[a]);
                next[a] = p[a] - c[a];
            }
            while (c[0] >= 0 && c[1] >= 0 && c[2] >= 0) {
                const int at = k.at(c[0], c[2], c[1]);
                int type = k.types[at], paint = k.paints[at];
                if (type == TYPE_CUSTOM) {   // one of its small blocks for all
                    const SmallHost* h = k.hostAt(at);
                    type = 0;
                    for (int s = h ? h->count() - 1 : -1; s >= 0 && !type; --s) { type = h->type(s); paint = h->paint(s); }
                }
                if (type) {
                    uint8_t* out = &px[((size_t)j * side + i) * 4];
                    palette().colour(looks.type[type], looks.paint[type] >= 0 ? looks.paint[type] : paint, kFace[2 * face + 1], out);
                    out[3] = 255;
                    break;
                }
                face = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : next[1] < next[2] ? 1 : 2;
                next[face] += 1;
                --c[face];
            }
        }
    return px;
}

void set(const Region::Clip& k) {
    std::vector<Vert> v;
    mesh(k, &v);
    g_quads = (int)(v.size() / 4);
    if (!g_quads) return;
    if (!g_buf) g_buf = R::bufCreate(R::BK_VERTEX, R::U_STATIC);
    R::bufData(g_buf, v.data(), v.size() * sizeof(Vert));
}

void drop() {
    if (g_buf) R::bufDestroy(g_buf);
    g_buf = 0;
    g_quads = 0;
}

int quads() { return g_quads; }

void render(float x, float y, float z) {
    if (!g_quads) return;
    const R::Geometry g = {&kFmt, g_buf, nullptr, tc_quadIndices(false, g_quads), nullptr, R::I_U16, 0, g_quads * 6, R::TRIANGLES};
    R::mv().push();
    R::mv().translate(x, y, z);
    R::mv().scale(1.0f / UNIT, 1.0f / UNIT, 1.0f / UNIT);
    // First its depth alone, then its colours a hair nearer: one layer of it shows, not every wall behind the first. Both
    // are clear of the faces of blocks already there.
    R::setState({R::B_ALPHA, true, true, true, -1, -2});
    R::drawWorld(g, 0, R::Rgba{1, 1, 1, 0});
    R::setState({R::B_ALPHA, true, true, true, -1, -6});
    R::drawWorld(g, 0, R::Rgba{1, 1, 1, 0.75f});
    R::mv().pop();
}

}  // namespace BuildGhost
