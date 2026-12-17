// MB.4: the exact ray pick of small blocks (docs/player-input-camera.md "Small blocks"). Pure functions over plain
// floats, so --smallblocks-selftest checks them without a window: findWorldCoords (Util.cpp) is the only engine caller.
//
// Axis order in every array is world x, y (UP), z; faces are numbered like findWorldCoords' fx/fy/fz tables:
// 0 = -x, 1 = +x, 2 = -y, 3 = +y, 4 = -z, 5 = +z. A cell of a host is addressed (cx, cz, cy) like SmallHost::cells
// (sh_index), so callers pass cz before cy to sh_index and to Terrain::setCell.
#ifndef Eden_SmallPick_h
#define Eden_SmallPick_h

#include <math.h>
#include "SmallHost.h"

// The ray o + t*d against the box [lo, hi]: the entry t (>= 0) and the face it enters through. False when the ray
// misses, points away, or starts inside the box (an origin inside a block has no face to pick).
static inline bool sp_rayBox(const float o[3], const float d[3], const float lo[3], const float hi[3], float* tOut, int* faceOut) {
    float t0 = -1e30f, t1 = 1e30f;
    int face = -1;
    for (int a = 0; a < 3; a++) {
        if (fabsf(d[a]) < 1e-9f) {
            if (o[a] < lo[a] || o[a] > hi[a]) return false;
            continue;
        }
        const float inv = 1.0f / d[a];
        float ta = (lo[a] - o[a]) * inv, tb = (hi[a] - o[a]) * inv;
        int fa = 2 * a;   // d > 0 enters through the low side: the -axis face
        if (ta > tb) { const float s = ta; ta = tb; tb = s; fa = 2 * a + 1; }
        if (ta > t0) { t0 = ta; face = fa; }
        if (tb < t1) t1 = tb;
        if (t0 > t1) return false;
    }
    if (face < 0 || t0 < 0) return false;
    *tOut = t0;
    *faceOut = face;
    return true;
}

// The nearest non-air cell of host h (in voxel vx, vy, vz) the ray enters. False when it threads the air cells.
static inline bool sp_rayHost(const float o[3], const float d[3], int vx, int vy, int vz, const SmallHost& h, float* tOut, int* faceOut) {
    const int n = h.n;
    const float s = 1.0f / (float)n;
    bool any = false;
    float best = 0;
    int bestFace = 0;
    for (int cx = 0; cx < n; cx++)
        for (int cz = 0; cz < n; cz++)
            for (int cy = 0; cy < n; cy++) {
                if (!h.type(sh_index(n, cx, cz, cy))) continue;
                const float lo[3] = { vx + cx * s, vy + cy * s, vz + cz * s };
                const float hi[3] = { lo[0] + s, lo[1] + s, lo[2] + s };
                float t;
                int f;
                if (sp_rayBox(o, d, lo, hi, &t, &f) && (!any || t < best)) { any = true; best = t; bestFace = f; }
            }
    if (any) { *tOut = best; *faceOut = bestFace; }
    return any;
}

// The cell of the 1/m grid a hit on `face` at p names. outward: the cell touching the face from outside (where a
// placed block goes, in the voxel the face points into); otherwise the cell just inside it (what a mine or a paint
// takes). vox is the voxel (x, y, z) and cell the cell in it (x, y, z); both are clamped to the grid.
static inline void sp_target(const float p[3], int face, int m, bool outward, int vox[3], int cell[3]) {
    float q[3] = { p[0], p[1], p[2] };
    const int a = face >> 1;
    const float sgn = (face & 1) ? 1.0f : -1.0f;
    q[a] += (outward ? sgn : -sgn) * 0.03f;   // world coordinates near 65536 carry ~0.008 of float error; a 1/4 cell is 0.25
    for (int i = 0; i < 3; i++) {
        const float f = floorf(q[i]);
        vox[i] = (int)f;
        int c = (int)floorf((q[i] - f) * (float)m);
        cell[i] = c < 0 ? 0 : (c >= m ? m - 1 : c);
    }
}

// The cell of host h that the 1/m cell (cx, cz, cy) names: the cell itself when the host is as fine or finer-grained than
// m asks for; when it is coarser (a 1/2 cell on a 1/4 host) the first NON-AIR of the cells it covers, else the first.
// A pick at 1/2 can hit a 1/4 cell that is not the covered corner, so the corner alone would read air and the block
// could never be mined. Type and paint.
static inline int sp_hostIndex(const SmallHost& h, int m, int cx, int cz, int cy) {
    const int n = h.n;
    if (m >= n) { const int f = m / n; return sh_index(n, cx / f, cz / f, cy / f); }
    const int k = n / m;
    for (int a = 0; a < k; a++)
        for (int b = 0; b < k; b++)
            for (int c = 0; c < k; c++) {
                const int i = sh_index(n, cx * k + a, cz * k + b, cy * k + c);
                if (h.type(i)) return i;
            }
    return sh_index(n, cx * k, cz * k, cy * k);
}
static inline int sp_cellType(const SmallHost& h, int m, int cx, int cz, int cy) { return h.type(sp_hostIndex(h, m, cx, cz, cy)); }
static inline int sp_cellPaint(const SmallHost& h, int m, int cx, int cz, int cy) { return h.paint(sp_hostIndex(h, m, cx, cz, cy)); }

// The Build-size cycle: 1 -> 1/2 -> 1/4 -> 1, stored as the grid divisor (1, 2 or 4).
static inline int sp_nextDiv(int div) { return div == 1 ? 2 : (div == 2 ? 4 : 1); }

#endif
