// TextRaster_native.cpp — native implementation of `eden_rasterize_text_rgba`, the one genuinely
// platform-shaped function in port/src/seam/Texture2D.cpp (Phase N Stage 1,
// WORKING/native-migration-plan-2026-09-04.md).
//
// Everything else in Texture2D.cpp is shared verbatim between the two targets — the PNG decode
// (stb_image), the POT rounding, the pixel-format selection, the initData contract. Only the
// string-to-pixels step differed: web has a real DOM and rasterizes through a 2D canvas context,
// and there is no canvas here. `stb_truetype.h` was already vendored at port/src/shim/vendor/ for
// exactly this eventuality (the plan names it as native's text-raster answer).
//
// THE CONTRACT THIS MUST HONOUR, copied from the web twin's header comment because getting either
// half wrong is invisible until something looks subtly wrong on screen:
//   * `outPtr` is width*height*4 bytes, caller-owned and PRE-ZEROED. Doing nothing is therefore a
//     legal outcome — it degrades to a transparent texture rather than to garbage, which is what
//     "no font available" must look like.
//   * Row 0 is the TOP row. This port has a no-V-flip convention throughout (GL's V=0 is the
//     image's top row everywhere here); stb_truetype's bitmaps are already top-down, so like the
//     canvas path and unlike the original CGContext path, no flip is applied.
//   * White (255,255,255) premultiplied by nothing — the glyph coverage goes into ALL FOUR
//     channels' alpha slot only, i.e. RGB stays white and A carries coverage. The engine tints
//     these textures with the current colour, so a coloured raster here would multiply twice.
//
// Real call sites are the same as on web (they are the reason this is not dead code):
// statusbar.cpp's `new Texture2D(status, ...)` draws the world-name label under the menu's world
// picker, and SharedList.mm draws world/date labels.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "eden_text_raster.h"

extern "C" const char* eden_platform_bundle_root(void);   // port/src/shim/foundation/platform_shims.cpp

namespace {

// The BODY face: Rubik Regular (SIL OFL, media/fonts/), bundled beside Jersey. Loaded once, kept for
// the process lifetime. A missing file means blank string textures (the loud line below, once).
struct BodyFont {
    std::vector<unsigned char> bytes;
    stbtt_fontinfo info;
    bool ok = false;

    BodyFont() {
        const std::string path = std::string(eden_platform_bundle_root()) + "/Rubik-Regular.ttf";
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) {
            std::fprintf(stderr, "[eden-text] body face missing (%s) — string textures will be "
                                 "blank.\n", path.c_str());
            return;
        }
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len > 0) {
            bytes.resize((size_t)len);
            if (fread(bytes.data(), 1, (size_t)len, f) == (size_t)len) {
                int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
                ok = offset >= 0 && stbtt_InitFont(&info, bytes.data(), offset);
            }
        }
        fclose(f);
    }
};

// The design system's DISPLAY face (web-port-final:web/docs/design-system.md, "Type"): the Jersey family,
// SIL OFL (media/fonts/, linked into the flat bundle by native/CMakeLists.txt). Jersey 10/15/20/25 share one
// cap height (750 units) and differ in the pixel grid it is drawn on: 10, 15, 20 and 25 cells tall, so a
// cell is 75, 50, 38 and 30 font units. Only GL-kit chrome asks for the family (eden_text_raster_set_face
// below). Jersey 10 is required; the others are optional, and a missing 10 falls back to the body face
// rather than to blank labels.
struct DisplayFont {
    const char* file;
    int cellUnits;   // font units per grid cell
    std::vector<unsigned char> bytes;
    stbtt_fontinfo info;
    bool ok = false;

    void load() {
        const std::string path = std::string(eden_platform_bundle_root()) + "/" + file;
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) {
            std::fprintf(stderr, "[eden-text] display face missing (%s)\n", path.c_str());
            return;
        }
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len > 0) {
            bytes.resize((size_t)len);
            if (fread(bytes.data(), 1, (size_t)len, f) == (size_t)len) {
                int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
                ok = offset >= 0 && stbtt_InitFont(&info, bytes.data(), offset);
            }
        }
        fclose(f);
    }
};

struct DisplayFamily {
    DisplayFont v[4] = { { "Jersey10-Regular.ttf", 75 }, { "Jersey15-Regular.ttf", 50 },
                         { "Jersey20-Regular.ttf", 38 }, { "Jersey25-Regular.ttf", 30 } };
    DisplayFamily() { for (DisplayFont& f : v) f.load(); }
};

int g_face = 0;   // 0 = body (system sans), 1 = display (Jersey)

const stbtt_fontinfo* body_font() {
    static BodyFont b;
    return b.ok ? &b.info : nullptr;
}

// X.22(a): Jersey is a pixel font. At a raster size where one grid cell is not a whole number of device
// pixels every cell edge is antialiased, so the "pixels" go soft. For the display face the size is
// snapped so a cell is a whole number of pixels, but (UI.1) only where that moves the size by at most
// kSnapTol: at the 1-2 px cells a 2 px/pt desktop gives (28.8 px = 1.44 px a cell), rounding to the
// nearest whole cell drew a du 18 label at 0.69x and a du 20 one beside it at 1.25x. Between whole cells
// the glyphs are rasterised at the whole cell below (`raster`) and stretched NEAREST to the asked size
// (`layout`), so every edge stays hard and the size is right; cells are then 1 or 2 px wide in a pattern.
// Below one px a cell is drawn at 1 px (larger than asked: a sub-pixel cell cannot hold the grid).
// The four Jersey grids give four lattices of whole-cell sizes (cap height 10, 15, 20, 25 px and their
// multiples), so the variant whose cell is nearest a whole pixel at the asked size is used; Jersey 10 wins
// whenever it is within kKeep10, so neighbouring sizes keep one look. All four share the cap height, so a
// size asked in px means the same ink height in each. Measuring and rasterising both go through here.
struct FaceScale {
    const stbtt_fontinfo* fi;   // the face (and Jersey variant) to measure and draw with; null = none loaded
    float layout;   // font units -> output px: the advance and the size the caller sees
    float raster;   // font units -> px the glyphs are rasterised at (== layout unless stretched)
    float nominal;  // the unsnapped font units -> px at the asked size (what the ink height is judged against)
};
const float kSnapTol = 0.15f;
const float kKeep10 = 0.04f;
FaceScale face_scale(float fontPx) {
    if (g_face == 1) {
        static DisplayFamily d;
        if (d.v[0].ok) {
            const float scale = fontPx / 1500.0f;   // Jersey 10's own: 1500 font units from descender to ascender
            const float cell10 = 75.0f * scale;     // device px per Jersey 10 grid cell
            if (cell10 < 0.5f) return { &d.v[0].info, scale, scale, scale };   // too small to hold a grid; leave it alone
            if (cell10 < 1.0f) return { &d.v[0].info, 1.0f / 75.0f, 1.0f / 75.0f, scale };
            int best = -1;
            float bestErr = 1e9f, bestSnap = 0.0f;
            for (int i = 0; i < 4; ++i) {
                if (!d.v[i].ok) continue;
                const float cell = d.v[i].cellUnits * scale;
                if (cell < 1.0f) continue;
                const float snapped = std::floor(cell + 0.5f);
                const float err = std::fabs(snapped / cell - 1.0f);
                if (i == 0 && err <= kKeep10) { best = 0; bestErr = err; bestSnap = snapped; break; }
                if (err < bestErr) { best = i; bestErr = err; bestSnap = snapped; }
            }
            if (best >= 0 && bestErr <= kSnapTol) {
                const float k = bestSnap / d.v[best].cellUnits;
                return { &d.v[best].info, k, k, scale };
            }
            return { &d.v[0].info, scale, std::floor(cell10) / 75.0f, scale };
        }
    }
    const stbtt_fontinfo* b = body_font();
    if (!b) return { nullptr, 0.0f, 0.0f, 0.0f };
    const float scale = stbtt_ScaleForPixelHeight(b, fontPx);
    return { b, scale, scale, scale };
}

// UI.1: --fit-selftest's record of every display-face raster since the last take: the text, the
// size asked, the height of the ink drawn and the height the font's own boxes give at that size.
bool g_recordOn = false;
std::vector<EdenRasterRecord> g_records;

}  // namespace

// Selects the face the NEXT rasters use. Sticky, so a caller sets it, builds, and puts it back —
// GLW::Label does exactly that. Every other caller (statusbar.cpp, SharedList.mm) never calls this
// and keeps the body face.
extern "C" void eden_text_raster_set_face(int face) { g_face = (face == 1) ? 1 : 0; }

// N.5.11: the advance width eden_rasterize_text_rgba below would lay `textC` out at, in pixels at
// `fontPx`, in the current face — the same loop as its measuring pass, so the two cannot disagree.
// GLW::Label::width() uses it to shrink-wrap the toast's pill. 0 when no font loaded.
extern "C" float eden_text_raster_measure(const char* textC, float fontPx) {
    if (!textC || fontPx <= 0.0f) return 0.0f;
    const FaceScale fs = face_scale(fontPx);
    const stbtt_fontinfo* fi = fs.fi;
    if (!fi) return 0.0f;
    const float scale = fs.layout;
    float advance = 0.0f;
    for (const char* p = textC; *p; ++p) {
        int aw = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(fi, (unsigned char)*p, &aw, &lsb);
        advance += aw * scale;
        if (p[1]) advance += stbtt_GetCodepointKernAdvance(fi,
                                                           (unsigned char)p[0],
                                                           (unsigned char)p[1]) * scale;
    }
    return advance;
}

namespace {
// The raster proper, at `scale` font units -> px with no snapping of its own.
void raster_at(const stbtt_fontinfo* fi, const char* textC, int width, int height, float scale,
               int align, unsigned char* outPtr) {
    int ascent = 0, descent = 0, lineGap = 0;
    stbtt_GetFontVMetrics(fi, &ascent, &descent, &lineGap);

    // Measure first, so alignment can be applied. ASCII only, matching what the engine actually
    // puts through here (world names and dates); a multi-byte UTF-8 sequence degrades to its
    // individual bytes rather than to a crash.
    float advance = 0.0f;
    for (const char* p = textC; *p; ++p) {
        int aw = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(fi, (unsigned char)*p, &aw, &lsb);
        advance += aw * scale;
        if (p[1]) advance += stbtt_GetCodepointKernAdvance(fi,
                                                           (unsigned char)p[0],
                                                           (unsigned char)p[1]) * scale;
    }

    // Same three cases and the same anchor points as the canvas path: left at x=0, centre at
    // width/2, right at width; baseline placed so the text is vertically centred, which is what
    // `ctx.textBaseline = 'middle'` means.
    float x;
    if (align == 1)      x = (width - advance) * 0.5f;
    else if (align == 2) x = (float)width - advance;
    else                 x = 0.0f;

    const float baseline = height * 0.5f + (ascent + descent) * 0.5f * scale;

    for (const char* p = textC; *p; ++p) {
        const int cp = (unsigned char)*p;
        int gw = 0, gh = 0, gxo = 0, gyo = 0;
        unsigned char* glyph = stbtt_GetCodepointBitmap(fi, scale, scale, cp,
                                                        &gw, &gh, &gxo, &gyo);
        if (glyph) {
            const int gx = (int)(x + 0.5f) + gxo;
            const int gy = (int)(baseline + 0.5f) + gyo;
            for (int row = 0; row < gh; ++row) {
                const int dy = gy + row;
                if (dy < 0 || dy >= height) continue;
                for (int col = 0; col < gw; ++col) {
                    const int dx = gx + col;
                    if (dx < 0 || dx >= width) continue;
                    const unsigned char cov = glyph[row * gw + col];
                    if (!cov) continue;
                    unsigned char* px = outPtr + ((size_t)dy * width + dx) * 4;
                    // Max-blend rather than overwrite so overlapping glyph boxes (kerned pairs,
                    // italics) do not punch holes in each other's coverage.
                    px[0] = 255; px[1] = 255; px[2] = 255;
                    if (cov > px[3]) px[3] = cov;
                }
            }
            stbtt_FreeBitmap(glyph, nullptr);
        }
        int aw = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(fi, cp, &aw, &lsb);
        x += aw * scale;
        if (p[1]) x += stbtt_GetCodepointKernAdvance(fi, cp, (unsigned char)p[1]) * scale;
    }
}

// Rows holding ink (alpha >= 128) from the first to the last; 0 when none.
int ink_rows(const unsigned char* px, int width, int height) {
    int top = -1, bottom = -1;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (px[((size_t)y * width + x) * 4 + 3] >= 128) { if (top < 0) top = y; bottom = y; break; }
    return top < 0 ? 0 : bottom - top + 1;
}

// The ink height the font's glyph boxes give `textC` at `scale`, in px (unsnapped).
float ideal_rows(const stbtt_fontinfo* fi, const char* textC, float scale) {
    int lo = 1 << 30, hi = -(1 << 30);
    for (const char* p = textC; *p; ++p) {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (!stbtt_GetCodepointBox(fi, (unsigned char)*p, &x0, &y0, &x1, &y1) || y1 <= y0) continue;
        if (y0 < lo) lo = y0;
        if (y1 > hi) hi = y1;
    }
    return hi > lo ? (hi - lo) * scale : 0.0f;
}
}  // namespace

extern "C" void eden_rasterize_text_rgba(const char* textC, int width, int height, float fontPx,
                                         int align, unsigned char* outPtr) {
    if (!textC || !outPtr || width <= 0 || height <= 0) return;
    const FaceScale fs = face_scale(fontPx);
    const stbtt_fontinfo* fi = fs.fi;
    if (!fi) return;   // pre-zeroed buffer stands — see the contract note above

    if (fs.raster == fs.layout) {
        raster_at(fi, textC, width, height, fs.raster, align, outPtr);
    } else {
        // UI.1: rasterise at the whole cell below into a buffer 1/f the size, then stretch it NEAREST
        // by f about the same anchor the alignment uses (left / centre / right; vertically centred).
        const float f = fs.layout / fs.raster;
        const int tw = (int)std::ceil(width / f) + 1, th = (int)std::ceil(height / f) + 1;
        std::vector<unsigned char> tmp((size_t)tw * th * 4, 0);
        raster_at(fi, textC, tw, th, fs.raster, align, tmp.data());
        const float ox = align == 1 ? (width - tw * f) * 0.5f : align == 2 ? width - tw * f : 0.0f;
        const float oy = (height - th * f) * 0.5f;
        for (int y = 0; y < height; ++y) {
            const int ty = (int)std::floor((y + 0.5f - oy) / f);
            if (ty < 0 || ty >= th) continue;
            for (int x = 0; x < width; ++x) {
                const int tx = (int)std::floor((x + 0.5f - ox) / f);
                if (tx < 0 || tx >= tw) continue;
                std::memcpy(outPtr + ((size_t)y * width + x) * 4, tmp.data() + ((size_t)ty * tw + tx) * 4, 4);
            }
        }
    }
    if (g_recordOn && g_face == 1) {
        const float ideal = ideal_rows(fi, textC, fs.nominal);
        if (ideal > 0.0f && g_records.size() < 4096)
            g_records.push_back({ std::string(textC).substr(0, 47), fontPx,
                                  (float)ink_rows(outPtr, width, height), ideal });
    }
}

extern "C" int eden_text_raster_ink_sweep(float fromPx, float toPx, float step, char* worst, int worstLen) {
    // UI.1: the display face's raster at every size in [fromPx, toPx], measured like the record above.
    if (worst && worstLen > 0) worst[0] = 0;
    const int face = g_face;
    g_face = 1;
    const bool fi = face_scale(toPx).fi != nullptr;
    int bad = 0;
    float worstErr = 0.0f;
    for (float px = fromPx; fi && px <= toPx + 1e-3f; px += step) {
        const char* text = "Back Down Installed";
        const int w = (int)std::ceil(eden_text_raster_measure(text, px)) + 8, h = (int)std::ceil(px * 1.6f);
        std::vector<unsigned char> buf((size_t)w * h * 4, 0);
        eden_rasterize_text_rgba(text, w, h, px, 1, buf.data());
        const FaceScale fs = face_scale(px);
        const float ideal = ideal_rows(fs.fi, text, fs.nominal);
        const float ink = (float)ink_rows(buf.data(), w, h);
        const float err = std::fabs(ink - ideal) - (0.15f * ideal + 1.5f);
        if (err > 0.0f) {
            bad++;
            if (err > worstErr && worst && worstLen > 0) {
                worstErr = err;
                std::snprintf(worst, (size_t)worstLen, "%.1fpx ink %.0f want %.1f", px, ink, ideal);
            }
        }
    }
    g_face = face;
    return fi ? bad : -1;
}

extern "C" void eden_text_raster_record(int on) { g_recordOn = on != 0; g_records.clear(); }
std::vector<EdenRasterRecord> eden_text_raster_take_records() {
    std::vector<EdenRasterRecord> r;
    r.swap(g_records);
    return r;
}
