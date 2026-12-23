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

// One face, loaded from the flat bundle on first use and kept for the process lifetime. A missing file
// says so once, loudly.
struct FontFile {
    std::vector<unsigned char> bytes;
    stbtt_fontinfo info;
    bool ok = false;

    explicit FontFile(const char* file) {
        const std::string path = std::string(eden_platform_bundle_root()) + "/" + file;
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) { std::fprintf(stderr, "[eden-text] font missing (%s)\n", path.c_str()); return; }
        fseek(f, 0, SEEK_END);
        const long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len > 0) {
            bytes.resize((size_t)len);
            if (fread(bytes.data(), 1, (size_t)len, f) == (size_t)len) {
                const int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
                ok = offset >= 0 && stbtt_InitFont(&info, bytes.data(), offset);
            }
        }
        fclose(f);
    }
};

// eden_text_raster_set_face()'s values (GLW::Face): Rubik Regular, Jersey 10, Rubik SemiBold.
enum { F_BODY = 0, F_DISPLAY = 1, F_STRONG = 2 };
int g_face = F_BODY;

// The face to draw with; a missing one falls back to the body face, null = no body face either.
const stbtt_fontinfo* face_font(int face) {
    static const FontFile body("Rubik-Regular.ttf"), display("Jersey10-Regular.ttf"), strong("Rubik-SemiBold.ttf");
    const FontFile& f = face == F_DISPLAY ? display : face == F_STRONG ? strong : body;
    return f.ok ? &f.info : body.ok ? &body.info : nullptr;
}

// Font units -> px at a size of `fontPx`, which is the height from ascender to descender (1.185 em in
// Rubik; 20 grid cells of 75 units in Jersey 10). Jersey is a pixel font: a grid cell that is not a whole
// number of device pixels has soft or uneven edges, so its size is rounded until one is (never under
// 1 px). Measuring and rasterising both go through here, so layout sees the size drawn.
const float kCellsPerSize = 20.0f, kCellUnits = 75.0f;
// Halfway sizes (a 1.5 pt title cell at 1x or 3x) go to the even count, 2 and 4: 1 px would be no bigger than a row's.
float cell_px(float fontPx) {
    const float c = fontPx / kCellsPerSize, half = std::floor(c) + 0.5f;
    if (std::fabs(c - half) < 1e-2f) return std::fmax(1.0f, 2.0f * std::round(c * 0.5f));
    return std::fmax(1.0f, std::round(c));
}
struct FaceScale {
    const stbtt_fontinfo* fi;   // null = none loaded
    float draw;      // font units -> px the glyphs are measured and drawn at
    float nominal;   // the same at the size asked for, unrounded
};
FaceScale face_scale(float fontPx) {
    const stbtt_fontinfo* fi = face_font(g_face);
    if (!fi) return { nullptr, 0.0f, 0.0f };
    const float scale = stbtt_ScaleForPixelHeight(fi, fontPx);
    const bool grid = g_face == F_DISPLAY && fi != face_font(F_BODY);
    return { fi, grid ? cell_px(fontPx) / kCellUnits : scale, scale };
}

// UI.1: --fit-selftest's record of every display-face raster since the last take: the text, the
// size asked, the height of the ink drawn and the height the font's own boxes give at that size.
bool g_recordOn = false;
std::vector<EdenRasterRecord> g_records;

}  // namespace

// Selects the face the NEXT rasters use. Sticky, so a caller sets it, builds, and puts it back —
// GLW::Label does exactly that. Every other caller (statusbar.cpp, SharedList.mm) never calls this
// and keeps the body face.
extern "C" void eden_text_raster_set_face(int face) { g_face = face == F_DISPLAY || face == F_STRONG ? face : F_BODY; }

// N.5.11: the advance width eden_rasterize_text_rgba below would lay `textC` out at, in pixels at
// `fontPx`, in the current face — the same loop as its measuring pass, so the two cannot disagree.
// GLW::Label::width() uses it to shrink-wrap the toast's pill. 0 when no font loaded.
extern "C" float eden_text_raster_measure(const char* textC, float fontPx) {
    if (!textC || fontPx <= 0.0f) return 0.0f;
    const FaceScale fs = face_scale(fontPx);
    const stbtt_fontinfo* fi = fs.fi;
    if (!fi) return 0.0f;
    const float scale = fs.draw;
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

    raster_at(fi, textC, width, height, fs.draw, align, outPtr);
    if (g_recordOn && g_face == F_DISPLAY) {
        const float ideal = ideal_rows(fi, textC, fs.nominal);
        if (ideal > 0.0f && g_records.size() < 4096)
            g_records.push_back({ std::string(textC).substr(0, 47), fontPx,
                                  (float)ink_rows(outPtr, width, height), ideal });
    }
}

extern "C" float eden_text_raster_ink_tolerance(float fontPx, float idealRows) {
    return idealRows * 0.5f / std::fmax(0.5f, fontPx / kCellsPerSize) + 1.5f;
}

extern "C" int eden_text_raster_ink_sweep(float fromPx, float toPx, float step, char* worst, int worstLen) {
    // UI.1: the display face's raster at every size in [fromPx, toPx], measured like the record above.
    if (worst && worstLen > 0) worst[0] = 0;
    const int face = g_face;
    g_face = F_DISPLAY;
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
        const float err = std::fabs(ink - ideal) - eden_text_raster_ink_tolerance(px, ideal);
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
