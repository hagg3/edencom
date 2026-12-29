// MB.2: small-block hosts in RAM (docs/world-and-terrain.md "Small blocks"; the record is docs/emod-file-format.md
// "SMALL_BLOCKS"). A host is a voxel whose type byte is 80 (TYPE_CUSTOM) and whose paint byte is 0; its n^3 cells
// (n = 2: 1/2 blocks, n = 4: 1/4 blocks) live in its chunk's `hosts` vector, sorted by the chunk-local CC index.
// Pure data and pure functions: Terrain's host API (hostAt / setCell / clearHost) and the load and save paths
// (FileManager::readColumn, saveEmodWorld) are the only callers, and --smallblocks-selftest checks every function.
#ifndef Eden_SmallHost_h
#define Eden_SmallHost_h

#include <stdint.h>
#include <string.h>
#include <vector>
#include <algorithm>

struct SmallHost {
    uint16_t idx;          // CC(x, z, y) inside the chunk
    uint8_t n;             // 2 or 4
    uint8_t pad;
    uint8_t cells[128];    // n^3 types, then n^3 paints; cell (cx, cz, cy) at (cx * n + cz) * n + cy (y fastest, like CC)
    int count() const { return n * n * n; }
    uint8_t type(int i) const { return cells[i]; }
    uint8_t paint(int i) const { return cells[count() + i]; }
};

static inline int sh_index(int n, int cx, int cz, int cy) { return (cx * n + cz) * n + cy; }

// A host whose every cell is (type, paint): what a voxel turns into when its first cell is split off.
static inline void sh_fill(SmallHost& h, int n, int type, int paint) {
    h.n = (uint8_t)n; h.pad = 0;
    memset(h.cells, 0, sizeof h.cells);
    const int c = n * n * n;
    memset(h.cells, type, (size_t)c);
    memset(h.cells + c, type ? paint : 0, (size_t)c);
}

// 1/2 -> 1/4 with no loss (D1): each 1/2 cell becomes the 8 1/4 cells it covers.
static inline void sh_upgrade(SmallHost& h) {
    if (h.n != 2) return;
    uint8_t t[8], p[8];
    memcpy(t, h.cells, 8); memcpy(p, h.cells + 8, 8);
    h.n = 4;
    for (int x = 0; x < 4; x++)
        for (int z = 0; z < 4; z++)
            for (int y = 0; y < 4; y++) {
                const int s = sh_index(2, x / 2, z / 2, y / 2), d = sh_index(4, x, z, y);
                h.cells[d] = t[s];
                h.cells[64 + d] = p[s];
            }
}

// One cell of size 1/m (m = 2 or 4) at (cx, cz, cy) in that size's grid, written into h (upgraded first when m is
// finer than h). A 1/2 cell on a 1/4 host writes the 8 cells it covers. Air always carries paint 0.
static inline void sh_set(SmallHost& h, int m, int cx, int cz, int cy, int type, int paint) {
    if (m > h.n) sh_upgrade(h);
    if (!type) paint = 0;
    const int k = h.n / m, c = h.count();   // 1, or 2 for a 1/2 cell on a 1/4 host
    for (int x = 0; x < k; x++)
        for (int z = 0; z < k; z++)
            for (int y = 0; y < k; y++) {
                const int i = sh_index(h.n, cx * k + x, cz * k + z, cy * k + y);
                h.cells[i] = (uint8_t)type;
                h.cells[c + i] = (uint8_t)paint;
            }
}

// The paint of the non-air cells under that same 1/m cell; types and air stay. Returns true when any paint changed.
static inline bool sh_paint(SmallHost& h, int m, int cx, int cz, int cy, int paint) {
    const bool finer = m > h.n;
    if (finer) sh_upgrade(h);
    const int k = h.n / m, c = h.count();
    bool changed = false;
    for (int x = 0; x < k; x++)
        for (int z = 0; z < k; z++)
            for (int y = 0; y < k; y++) {
                const int i = sh_index(h.n, cx * k + x, cz * k + z, cy * k + y);
                if (!h.cells[i] || h.cells[c + i] == paint) continue;
                h.cells[c + i] = (uint8_t)paint;
                changed = true;
            }
    return changed;
}

// The same size and the same cells.
static inline bool sh_same(const SmallHost& a, const SmallHost& b) {
    return a.n == b.n && !memcmp(a.cells, b.cells, (size_t)(2 * a.count()));
}

// D7, the canonical form, applied in place. Returns true when the host collapses to a plain voxel (*type, *paint):
// every cell the same (all air is air, paint 0). Otherwise false, and a 1/4 host whose every 2x2x2 group is uniform
// has become the equivalent 1/2 host.
static inline bool sh_canonical(SmallHost& h, int* type, int* paint) {
    const int c = h.count();
    bool same = true;
    for (int i = 1; i < c && same; i++) same = h.cells[i] == h.cells[0] && h.cells[c + i] == h.cells[c];
    if (same) { *type = h.cells[0]; *paint = h.cells[0] ? h.cells[c] : 0; return true; }
    if (h.n == 4) {
        uint8_t t[8], p[8];
        for (int gx = 0; gx < 2; gx++)
            for (int gz = 0; gz < 2; gz++)
                for (int gy = 0; gy < 2; gy++) {
                    const int g = sh_index(2, gx, gz, gy), f = sh_index(4, gx * 2, gz * 2, gy * 2);
                    for (int x = 0; x < 2; x++)
                        for (int z = 0; z < 2; z++)
                            for (int y = 0; y < 2; y++) {
                                const int i = sh_index(4, gx * 2 + x, gz * 2 + z, gy * 2 + y);
                                if (h.cells[i] != h.cells[f] || h.cells[64 + i] != h.cells[64 + f]) return false;
                            }
                    t[g] = h.cells[f]; p[g] = h.cells[64 + f];
                }
        memset(h.cells, 0, sizeof h.cells);
        memcpy(h.cells, t, 8); memcpy(h.cells + 8, p, 8);
        h.n = 2;
    }
    return false;
}

// The chunk's sorted store.
static inline SmallHost* sh_find(std::vector<SmallHost>& v, int idx) {
    auto it = std::lower_bound(v.begin(), v.end(), idx, [](const SmallHost& a, int i) { return a.idx < i; });
    return it != v.end() && it->idx == idx ? &*it : nullptr;
}
static inline const SmallHost* sh_find(const std::vector<SmallHost>& v, int idx) {
    return sh_find(const_cast<std::vector<SmallHost>&>(v), idx);
}
static inline void sh_put(std::vector<SmallHost>& v, const SmallHost& h) {
    auto it = std::lower_bound(v.begin(), v.end(), (int)h.idx, [](const SmallHost& a, int i) { return a.idx < i; });
    if (it != v.end() && it->idx == h.idx) *it = h;
    else v.insert(it, h);
}
static inline bool sh_erase(std::vector<SmallHost>& v, int idx) {
    auto it = std::lower_bound(v.begin(), v.end(), idx, [](const SmallHost& a, int i) { return a.idx < i; });
    if (it == v.end() || it->idx != idx) return false;
    v.erase(it);
    return true;
}

#endif
