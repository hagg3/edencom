//
//  HorizonDraw.cpp
//  RD.7c: the horizon's land as meshes, and their draw (docs/rendering.md "The horizon").
//
#include "Horizon.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "BlockTraits.h"
#include "FileManager.h"
#include "Graphics.h"
#include "Resources.h"
#include "SkyCycle.h"
#include "TerrainChunk.h"     // tc_quadIndices, `meshed`
#include "World.h"
#include "eden_image.h"
#include "port/src/shim/foundation/eden_fs.h"
#include "port/src/shim/foundation/platform_shims.h"   // eden_platform_now_ms

extern Vector colorTable[256];
extern uint8_t cubeColors[3 * 6];
extern Vector g_cullEye;                                   // TerrainRender.cpp: this frame's eye
extern "C" int eden_window_radius_for_world(int height);   // Settings.cpp

namespace horizon {

static const R::VertexFormat kFmtHorizon = {sizeof(Vert), {R::A_S16, 3, 0}, {R::A_U8N, 4, 8}, {}, {}, {}, {}, {}};
static_assert(sizeof(Vert) == 12, "Vert is read by kFmtHorizon at a fixed stride");

// ---- colours ----------------------------------------------------------------------------------
void Palette::build(int a) {
    static const char* const files[2] = {"atlas.png", "atlas2.png"};
    const size_t tilePx = 32 * 32;
    for (auto& tile : avg_[a]) for (float& c : tile) c = 0.6f;
    const std::vector<uint8_t>& mod = Resources::getResources->atlasModPixels(a + 1);
    EdenImage* img = nullptr;
    const uint8_t* px = mod.empty() ? nullptr : mod.data();
    if (!px) {
        img = eden_image_load_file(eden_bundle_path(files[a]).c_str());
        if (img && img->width == 32 && img->height == 32 * ATLAS_TILES) px = img->rgba;
        else std::fprintf(stderr, "horizon: %s did not decode as 32x%d: flat colours\n", files[a], 32 * ATLAS_TILES);
    }
    for (int t = 0; px && t < ATLAS_TILES; ++t) {
        double sum[3] = {0, 0, 0}, w = 0;
        for (size_t i = 0; i < tilePx; ++i) {
            const uint8_t* p = px + (t * tilePx + i) * 4;
            const double alpha = a ? p[3] : 255;   // atlas.png uploads without alpha
            for (int k = 0; k < 3; ++k) sum[k] += p[k] * alpha;
            w += alpha;
        }
        if (w > 0) for (int k = 0; k < 3; ++k) avg_[a][t][k] = (float)(sum[k] / w / 255.0);
    }
    if (img) eden_image_free(img);
}

// The mesher's rule for a block's vertex colour (TerrainChunk::rebuild2), times the tile's average.
void Palette::colour(int type, int paint, Face face, uint8_t out[3]) const {
    const int info = blockinfo[type];
    int tile = blockTypeFaces[type][face];
    float c[3] = {1, 1, 1};
    auto own = [&](int t) { for (int k = 0; k < 3; ++k) c[k] = blockColor[t][k] / 255.0f; };
    const int ownType = (info & IS_BLOCKTNT) ? blockTntMap[type] : type;
    if (paint && !(info & (IS_PORTAL | IS_MISSING))) {
        c[0] = colorTable[paint].x; c[1] = colorTable[paint].y; c[2] = colorTable[paint].z;
    } else if (!trait_paintArtBatch(type)) {
        own(ownType);
    } else if (tile == TEX_GRASS_TOP || tile == TEX_GRASS_TOP2) {
        own(TYPE_GRASS);
    } else if (trait_hasUnpaintedTwin(tile) && tile != TEX_BLOCKTNT) {
        tile = trait_unpaintedTwin(tile);
    } else if (tile != TEX_GRASS_FLOWER && tile != TEX_BLOCKTNT) {
        if (info & IS_BLOCKTNT) own(ownType);
        else if (tile == TEX_DIRT) own(TEX_DIRT);
        else if (!(info & IS_LIQUID) && type != TYPE_VINE) own(type);
    }
    const bool bright = type == TYPE_LIGHTBOX || getBaseType(type) == TYPE_LAVA;
    const float shade = bright ? 1.0f : cubeColors[face * 3] / 255.0f;
    const float* avg = avg_[(info & IS_ATLAS2) ? 1 : 0][tile >= 0 && tile < ATLAS_TILES ? tile : 0];
    for (int k = 0; k < 3; ++k)
        out[k] = (uint8_t)(std::max(0.0f, std::min(1.0f, c[k] * avg[k] * shade)) * 255.0f + 0.5f);
}

// ---- the mesh ---------------------------------------------------------------------------------
// The step x step cell holding block (bx, bz): its highest 4-block cell, the first in z-then-x order on a tie.
// False where the grid has no land to tell of.
bool cellAt(const Grid& g, int step, int bx, int bz, Cell* out) {
    bx &= ~(step - 1);
    bz &= ~(step - 1);
    const int cx = bx >> 4, cz = bz >> 4;
    if (g.state(cx, cz) != Grid::FILLED) return false;
    const ColumnCells& col = g.column(cx, cz);
    *out = Cell{0, 0, 0};
    for (int z = 0; z < step; z += kCellBlocks)
        for (int x = 0; x < step; x += kCellBlocks) {
            const Cell& c = col.c[((bz & 15) + z) / kCellBlocks * kColumnCells + ((bx & 15) + x) / kCellBlocks];
            if (c.top > out->top) *out = c;
        }
    return true;
}

int stepAt(int reach, double dist) {
    if (reach == kReachNear) return dist < 384 ? 4 : 8;
    return dist < 256 ? 4 : dist < 512 ? 8 : 16;
}

int stepFor(int reach, int old, double dist) {
    return std::max(stepAt(reach, dist - kStepHysteresis), std::min(old, stepAt(reach, dist)));
}

bool PatchSteps::operator==(const PatchSteps& o) const { return own == o.own && std::equal(side, side + 4, o.side); }

// Four corners a, b, c, d for the shared quad index list's (a, b, c) (c, b, d), counter-clockwise from outside.
static void topQuad(std::vector<Vert>& v, int x0, int x1, int z0, int z1, int y, const uint8_t rgb[3]) {
    const int p[4][2] = {{x0, z0}, {x0, z1}, {x1, z0}, {x1, z1}};
    for (const auto& q : p) v.push_back(Vert{(int16_t)q[0], (int16_t)y, (int16_t)q[1], 0, {rgb[0], rgb[1], rgb[2], 255}});
}
// The wall under one edge of the square (x0, z0) .. (x1, z1), facing outward.
static void sideQuad(std::vector<Vert>& v, Face face, int x0, int x1, int z0, int z1, int y0, int y1, const uint8_t rgb[3]) {
    int ax, az, bx, bz;   // the wall's left and right ends, seen from outside
    if (face == FACE_XP)      { ax = bx = x1; az = z1; bz = z0; }
    else if (face == FACE_XN) { ax = bx = x0; az = z0; bz = z1; }
    else if (face == FACE_ZP) { az = bz = z1; ax = x0; bx = x1; }
    else                      { az = bz = z0; ax = x1; bx = x0; }
    const int p[4][3] = {{ax, y1, az}, {ax, y0, az}, {bx, y1, bz}, {bx, y0, bz}};
    for (const auto& q : p) v.push_back(Vert{(int16_t)q[0], (int16_t)q[1], (int16_t)q[2], 0, {rgb[0], rgb[1], rgb[2], 255}});
}

static const struct { Face face; int dx, dz; } kSides[4] = {{FACE_XN, -1, 0}, {FACE_XP, 1, 0}, {FACE_ZN, 0, -1}, {FACE_ZP, 0, 1}};

void buildMesh(const Grid& g, const Palette& pal, int px, int pz, const PatchSteps& steps, Mesh* m) {
    const int S = steps.own, X = px * kPatchBlocks, Z = pz * kPatchBlocks;
    m->v.clear();
    uint8_t rgb[3];
    for (int col = 0; col < kPatchColumns * kPatchColumns; ++col) {
        m->first[col] = (uint16_t)(m->v.size() / FACE_VERTS);
        const int cx = col % kPatchColumns * CHUNK_SIZE, cz = col / kPatchColumns * CHUNK_SIZE;
        for (int z = cz; z < cz + CHUNK_SIZE; z += S) {
            Cell run{0, 0, 0};
            for (int x = cx; x < cx + CHUNK_SIZE; x += S) {
                Cell c;
                if (!cellAt(g, S, X + x, Z + z, &c) || !c.top) { run = Cell{0, 0, 0}; continue; }
                if (c == run) {   // the flat top grows along x
                    m->v[m->v.size() - 1].x = m->v[m->v.size() - 2].x = (int16_t)(x + S);
                } else {
                    pal.colour(c.type, c.paint, FACE_UP, rgb);
                    topQuad(m->v, x, x + S, z, z + S, c.top, rgb);
                    run = c;
                }
                const size_t top = m->v.size() - FACE_VERTS;
                for (int k = 0; k < 4; ++k) {
                    // Across a patch edge the neighbour is what its own patch draws, at its own step.
                    const int nx = x + (kSides[k].dx > 0 ? S : kSides[k].dx), nz = z + (kSides[k].dz > 0 ? S : kSides[k].dz);
                    const bool out = nx < 0 || nz < 0 || nx >= kPatchBlocks || nz >= kPatchBlocks;
                    const int ns = out ? steps.side[k] : S, seg = std::min(S, ns);
                    for (int at = 0; at < S; at += seg) {
                        const int ax = kSides[k].dx ? 0 : at, az = kSides[k].dx ? at : 0;
                        Cell nb;
                        if (!cellAt(g, ns, X + nx + ax, Z + nz + az, &nb) || nb.top >= c.top) continue;
                        pal.colour(c.type, c.paint, kSides[k].face, rgb);
                        sideQuad(m->v, kSides[k].face, x + ax, kSides[k].dx ? x + S : x + ax + seg,
                                 z + az, kSides[k].dx ? z + az + seg : z + S, nb.top, c.top, rgb);
                    }
                }
                // Keep the run's top the last quad, so the next cell can grow it.
                std::rotate(m->v.begin() + top, m->v.begin() + top + FACE_VERTS, m->v.end());
            }
        }
    }
    m->first[kPatchColumns * kPatchColumns] = (uint16_t)(m->v.size() / FACE_VERTS);
}

// ---- the open world's patches -----------------------------------------------------------------
void Land::open(int reach, int cx, int cz) {
    reach_ = reach;
    built_ = false;
    atlases_ = 0;
    centre(cx, cz);
}

bool Land::loadAtlas() {
    if (atlases_ == 2) return false;
    pal_.build(atlases_++);
    return true;
}

void Land::centre(int cx, int cz) {
    x_ = cx * CHUNK_SIZE + CHUNK_SIZE / 2;
    z_ = cz * CHUNK_SIZE + CHUNK_SIZE / 2;
    const int r = reach_ / kPatchBlocks + 1, px0 = x_ >> 7, pz0 = z_ >> 7;
    static_assert(kPatchBlocks == 1 << 7, "the patch shift");
    std::vector<Patch> next;
    for (int pz = pz0 - r; pz <= pz0 + r; ++pz)
        for (int px = px0 - r; px <= px0 + r; ++px) {
            const double dist = distance(px, pz);
            if (dist >= reach_) continue;
            Patch p;
            if (Patch* old = const_cast<Patch*>(find(px, pz))) {
                p = *old;
                old->vb = 0;   // it moves with p
                p.step = stepFor(reach_, p.step, dist);
            } else {
                p.px = px; p.pz = pz;
                p.step = stepAt(reach_, dist);
            }
            p.dist = dist;
            next.push_back(p);
        }
    for (Patch& p : patches_) if (p.vb) destroy(p);
    std::stable_sort(next.begin(), next.end(), [](const Patch& a, const Patch& b) { return a.dist < b.dist; });
    patches_.swap(next);
    // A new step, its own or a neighbour's: the walls between them are built for the old one.
    for (Patch& p : patches_) if (p.built && !(p.meshed == stepsOf(p))) p.dirty = true;
}

// A patch that left the reach: its buffer and its share of the count.
void Land::destroy(Patch& p) {
    R::bufDestroy(p.vb);
    p.vb = 0;
    stats_.vertexBytes -= p.first[kPatchColumns * kPatchColumns] * (long)(FACE_VERTS * sizeof(Vert));
}

const Land::Patch* Land::find(int px, int pz) const {
    for (const Patch& p : patches_) if (p.px == px && p.pz == pz) return &p;
    return nullptr;
}

PatchSteps Land::stepsOf(const Patch& p) const {
    PatchSteps st;
    st.own = p.step;
    for (int k = 0; k < 4; ++k) {
        const int px = p.px + kSides[k].dx, pz = p.pz + kSides[k].dz;
        const Patch* n = find(px, pz);
        st.side[k] = n ? n->step : stepAt(reach_, distance(px, pz));
    }
    return st;
}

void Land::close() {
    for (Patch& p : patches_) if (p.vb) R::bufDestroy(p.vb);
    std::vector<Patch>().swap(patches_);
    std::vector<Vert>().swap(mesh_.v);
    std::vector<Vert>().swap(apron_);
    std::vector<Vert>().swap(apronTris_);
    built_ = false;
    stats_ = Stats();
}

double Land::distance(int px, int pz) const {
    const double x0 = px * (double)kPatchBlocks, z0 = pz * (double)kPatchBlocks;
    const double dx = std::max(0.0, std::max(x0 - x_, x_ - x0 - kPatchBlocks));
    const double dz = std::max(0.0, std::max(z0 - z_, z_ - z0 - kPatchBlocks));
    return std::sqrt(dx * dx + dz * dz);
}

void Land::changed(int cx, int cz) {
    // The column's patch, and the ones whose skirts look at it.
    for (Patch& p : patches_)
        if (cx >= p.px * kPatchColumns - 1 && cx <= (p.px + 1) * kPatchColumns &&
            cz >= p.pz * kPatchColumns - 1 && cz <= (p.pz + 1) * kPatchColumns) p.dirty = true;
}

void Land::recolour(bool atlases) {
    if (atlases) for (int a = 0; a < 2; ++a) pal_.build(a);
    for (Patch& p : patches_) p.dirty = true;
}

// Every column the patch and its walls read is in (those past the grid's edge never will be).
bool Land::ready(const Grid& g, const Patch& p) const {
    for (int cz = p.pz * kPatchColumns - 1; cz <= (p.pz + 1) * kPatchColumns; ++cz)
        for (int cx = p.px * kPatchColumns - 1; cx <= (p.px + 1) * kPatchColumns; ++cx)
            if (g.inRange(cx, cz) && g.state(cx, cz) != Grid::FILLED) return false;
    return true;
}

int Land::update(const Grid& g, double deadline) {
    int done = 0;
    for (Patch& p : patches_) {   // nearest first
        if (!p.dirty || !ready(g, p)) continue;
        const PatchSteps st = stepsOf(p);
        buildMesh(g, pal_, p.px, p.pz, st, &mesh_);
        stats_.vertexBytes -= p.first[kPatchColumns * kPatchColumns] * (long)(FACE_VERTS * sizeof(Vert));
        std::copy(std::begin(mesh_.first), std::end(mesh_.first), std::begin(p.first));
        stats_.vertexBytes += (long)(mesh_.v.size() * sizeof(Vert));
        p.top = 0;
        for (const Vert& v : mesh_.v) p.top = std::max(p.top, (int)v.y);
        if (!mesh_.v.empty()) {
            if (!p.vb) p.vb = R::bufCreate(R::BK_VERTEX, R::U_STATIC);
            R::bufData(p.vb, mesh_.v.data(), mesh_.v.size() * sizeof(Vert));
        } else if (p.vb) {
            R::bufDestroy(p.vb);
            p.vb = 0;
        }
        p.meshed = st;
        p.dirty = false;
        p.built = true;
        if (++done == kUploadsPerFrame || g_clock() >= deadline) break;
    }
    // From here on a dirty patch draws its old land until it is rebuilt, and a new one nothing.
    if (!built_) built_ = std::all_of(patches_.begin(), patches_.end(), [](const Patch& p) { return p.built; });
    return done;
}

bool Land::pending() const {
    return std::any_of(patches_.begin(), patches_.end(), [](const Patch& p) { return p.dirty; });
}

std::vector<PatchInfo> Land::patches() const {
    std::vector<PatchInfo> out;
    for (const Patch& p : patches_)
        out.push_back(PatchInfo{p.px, p.pz, p.step, p.meshed, p.dist, p.built, p.dirty, p.first[kPatchColumns * kPatchColumns]});
    return out;
}

size_t Land::bytes() const {
    return patches_.capacity() * sizeof(Patch) + (mesh_.v.capacity() + apron_.capacity() + apronTris_.capacity()) * sizeof(Vert);
}

// ---- the draw ---------------------------------------------------------------------------------
VoxelWindow voxelWindow() {
    // The window less its data-only outer ring, and less what a lower Render distance setting leaves out.
    const FileManager* fm = World::getWorld->fm;
    const int in = T_RADIUS - std::min(eden_window_radius_for_world(0), T_RADIUS) + 1;
    return VoxelWindow{fm->chunkOffsetX + in, fm->chunkOffsetZ + in, CHUNKS_PER_SIDE - 2 * in};
}

static bool columnMeshed(int cx, int cz) {
    TerrainChunk* const* c = World::getWorld->terrain->chunkTable + getColIndex(cx, cz) * CHUNKS_PER_COLUMN;
    if (!c[0] || c[0]->pbounds[0] != cx * CHUNK_SIZE || c[0]->pbounds[2] != cz * CHUNK_SIZE) return false;
    for (int b = 0; b < CHUNKS_PER_COLUMN; ++b) if (!c[b] || !c[b]->meshed) return false;
    return true;
}

// Is the box wholly outside one plane of the clip volume?
static bool outside(const R::Mat4& mvp, const float lo[3], const float hi[3]) {
    unsigned all = 63;
    for (int i = 0; i < 8 && all; ++i) {
        const float p[3] = {i & 1 ? hi[0] : lo[0], i & 2 ? hi[1] : lo[1], i & 4 ? hi[2] : lo[2]};
        float c[4];
        for (int r = 0; r < 4; ++r) c[r] = mvp.m[r] * p[0] + mvp.m[4 + r] * p[1] + mvp.m[8 + r] * p[2] + mvp.m[12 + r];
        unsigned out = 0;
        for (int a = 0; a < 3; ++a) out |= (c[a] < -c[3] ? 1u : 0u) << (2 * a) | (c[a] > c[3] ? 2u : 0u) << (2 * a);
        all &= out;
    }
    return all != 0;
}

static void drawQuads(R::Buf vb, const Vert* mem, int first, int count) {
    if (!count) return;
    R::Geometry g = {};
    g.fmt = &kFmtHorizon; g.vbuf = vb; g.prim = R::TRIANGLES;
    if (vb) {
        g.ibuf = tc_quadIndices(false, first + count);
        g.itype = R::I_U16;
        g.first = first * FACE_INDICES;
        g.count = count * FACE_INDICES;
    } else {
        g.vmem = mem;
        g.first = first; g.count = count;
    }
    R::drawWorld(g, 0, R::Rgba{1, 1, 1, 1});
}

void Land::render(const Grid& grid) {
    stats_.patches = stats_.draws = stats_.holes = stats_.apronQuads = 0;
    stats_.quads = 0;
    if (Graphics::underwaterFog()) return;   // it would be all fog
    const FileManager* fm = World::getWorld->fm;
    const int ox = fm->chunkOffsetX * CHUNK_SIZE, oz = fm->chunkOffsetZ * CHUNK_SIZE;

    // The voxels' own columns: nothing is drawn there (their pits must not be capped).
    const VoxelWindow w = voxelWindow();
    static bool hole[CHUNKS_PER_SIDE_MAX][CHUNKS_PER_SIDE_MAX];
    for (int z = 0; z < w.side; ++z)
        for (int x = 0; x < w.side; ++x) {
            hole[z][x] = columnMeshed(w.x0 + x, w.z0 + z);
            stats_.holes += hole[z][x];
        }
    auto isHole = [&](int cx, int cz) { return w.contains(cx, cz) && hole[cz - w.z0][cx - w.x0]; };

    R::setState(R::State{R::B_OFF, true, true, true, 0.0f, 0.0f});
    Graphics::applyWorldFog();
    float light[3];
    SkyCycle::worldLight(false, light);   // (1,1,1) with the cycle and the weather off
    if (!SkyCycle::enabled() && !LOW_MEM_DEVICE && sky_isNight()) for (float& l : light) l *= SkyCycle::NIGHT_SKYLIGHT;
    R::setWorldLight(light[0], light[1], light[2]);
    R::depthRange(kVoxelDepth, kHorizonDepth);

    // The scene's projection with its own near and far, over the camera's view (the caller has the blocks' x0.25 on).
    R::Mat4 proj = R::proj().top();
    const float zn = 4.0f, zf = reach_ * 1.5f;
    proj.m[10] = -(zf + zn) / (zf - zn);
    proj.m[14] = -2.0f * zf * zn / (zf - zn);
    R::proj().push();
    R::proj().load(proj.m);
    R::mv().push();
    R::mv().scale(4, 4, 4);
    Graphics::applyHeightFog();

    R::Mat4 mvp;
    R::mat4Multiply(mvp, R::proj().top(), R::mv().top());
    const float mist = Graphics::mistCullDistance();
    for (const Patch& p : patches_) {
        const int total = p.first[kPatchColumns * kPatchColumns];
        if (!total) continue;
        const float x = (float)(p.px * kPatchBlocks - ox), z = (float)(p.pz * kPatchBlocks - oz);
        const float lo[3] = {x, 0, z}, hi[3] = {x + kPatchBlocks, (float)p.top, z + kPatchBlocks};
        if (outside(mvp, lo, hi)) continue;
        if (mist > 0) {
            const float ex = g_cullEye.x - ox, ez = g_cullEye.z - oz;
            const float dx = std::max(0.0f, std::max(lo[0] - ex, ex - hi[0])), dz = std::max(0.0f, std::max(lo[2] - ez, ez - hi[2]));
            if (dx * dx + dz * dz > mist * mist) continue;
        }
        ++stats_.patches;
        R::mv().push();
        R::mv().translate(x, 0, z);
        // Columns in a row that are both drawn and adjacent in the buffer go in one draw.
        int from = -1;
        for (int c = 0; c <= kPatchColumns * kPatchColumns; ++c) {
            const bool draw = c < kPatchColumns * kPatchColumns &&
                              !isHole(p.px * kPatchColumns + c % kPatchColumns, p.pz * kPatchColumns + c / kPatchColumns);
            if (draw) { if (from < 0) from = p.first[c]; continue; }
            if (from >= 0 && p.first[c] > from) {
                drawQuads(p.vb, nullptr, from, p.first[c] - from);
                ++stats_.draws;
                stats_.quads += p.first[c] - from;
            }
            from = -1;
        }
        R::mv().pop();
    }

    // The apron: walls down to y 0 round the hole. A cell's top is a summary, so the voxels beside it can stand lower,
    // and without a wall there the sky would show under the horizon's edge.
    apron_.clear();
    uint8_t rgb[3];
    for (int cz = w.z0 - 1; cz <= w.z0 + w.side; ++cz)
        for (int cx = w.x0 - 1; cx <= w.x0 + w.side; ++cx) {
            if (isHole(cx, cz)) continue;
            const int x0 = cx * CHUNK_SIZE, z0 = cz * CHUNK_SIZE;
            static_assert(kPatchColumns == 1 << 3, "the patch shift");
            for (const auto& s : kSides) {
                if (!isHole(cx + s.dx, cz + s.dz)) continue;
                const Patch* p = find(cx >> 3, cz >> 3);
                if (!p || !p->built) continue;   // no land drawn there yet: no wall either
                const int S = p->meshed.own;
                for (int at = 0; at < CHUNK_SIZE; at += S) {
                    const int bx = x0 + (s.dx ? (s.dx > 0 ? CHUNK_SIZE - S : 0) : at);
                    const int bz = z0 + (s.dz ? (s.dz > 0 ? CHUNK_SIZE - S : 0) : at);
                    Cell c;
                    if (!cellAt(grid, S, bx, bz, &c) || !c.top) continue;
                    pal_.colour(c.type, c.paint, s.face, rgb);
                    sideQuad(apron_, s.face, bx - ox, bx - ox + S, bz - oz, bz - oz + S, 0, c.top, rgb);
                }
            }
        }
    stats_.apronQuads = (int)(apron_.size() / FACE_VERTS);
    if (stats_.apronQuads) {   // client memory takes no shared index buffer: two triangles a quad
        apronTris_.clear();
        for (size_t q = 0; q < apron_.size(); q += FACE_VERTS)
            for (int i : {0, 1, 2, 2, 1, 3}) apronTris_.push_back(apron_[q + i]);
        drawQuads(0, apronTris_.data(), 0, (int)apronTris_.size());
        ++stats_.draws;
    }

    R::mv().pop();
    R::proj().pop();
    R::setWorldLight(1, 1, 1);
}

}  // namespace horizon
