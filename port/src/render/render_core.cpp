// render_core.cpp — the backend-independent half of the engine-owned renderer (G.5b-0; plan:
// WORKING/renderer-interface-plan-2026-10-25.md §4–§5). Owns the matrix stacks (R2: the GL shim's
// glPushMatrix/glLoadIdentity/... forward here, so ported and unported code always share one stack),
// the per-draw state, the frame/scene/2D brackets and their invariants, and the dispatch to the GL
// backend (a context is live) or the null backend (none). Plain C++, no GL.
#include "render_internal.h"
#include "render_passes.h"
#include "../../../Classes/PassTimers.h"

#include "gl/gl_context.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#if !defined(_WIN32)
#include <dlfcn.h>   // --state-trace's call-site symbols (G.5b-0)
#endif

// The pick viewport (R::pickViewport): the engine's POINT space x SCALE_*, never the drawable (see
// gl_context.h). DisplayProfile writes it through eden_gl_set_pick_viewport (gl_context_native.cpp); the
// initialiser is the 568x320@2x profile the headless build and the pre-layout frames get. Was the
// shim's kPickViewport until G.5b-7.
int g_pick_viewport[4] = {0, 0, 1136, 640};

namespace R {

// ---- matrix math: moved verbatim from the shim (its results are the pinned look) ------------------
void mat4Identity(Mat4& out) {
    std::memset(out.m, 0, sizeof(out.m));
    out.m[0] = out.m[5] = out.m[10] = out.m[15] = 1.0f;
}

void mat4Multiply(Mat4& out, const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            r.m[col * 4 + row] = sum;
        }
    }
    out = r;
}

// ES 1.1 starts EVERY stack at identity (a zero texture matrix collapsed every UI texcoord to one
// texel once; see the shim's history), so stack[0] is identity, not static zero.
MatrixStack::MatrixStack() : top_(0), version_(1), overflows_(0), underflows_(0) {
    mat4Identity(stack_[0]);
}

void MatrixStack::push() {
    if (top_ + 1 >= kMaxDepth) { ++overflows_; return; }
    stack_[top_ + 1] = stack_[top_];
    ++top_;
    ++version_;
}

void MatrixStack::pop() {
    if (top_ == 0) { ++underflows_; return; }
    --top_;
    ++version_;
}

void MatrixStack::loadIdentity() { mat4Identity(stack_[top_]); ++version_; }

void MatrixStack::load(const float* m) {
    std::memcpy(stack_[top_].m, m, sizeof(float) * 16);
    ++version_;
}

void MatrixStack::mult(const float* m) {
    Mat4 rhs;
    std::memcpy(rhs.m, m, sizeof(float) * 16);
    mat4Multiply(stack_[top_], stack_[top_], rhs);
    ++version_;
}

void MatrixStack::translate(float x, float y, float z) {
    Mat4 t;
    mat4Identity(t);
    t.m[12] = x; t.m[13] = y; t.m[14] = z;
    mat4Multiply(stack_[top_], stack_[top_], t);
    ++version_;
}

void MatrixStack::scale(float x, float y, float z) {
    Mat4 s;
    mat4Identity(s);
    s.m[0] = x; s.m[5] = y; s.m[10] = z;
    mat4Multiply(stack_[top_], stack_[top_], s);
    ++version_;
}

void MatrixStack::rotate(float angle_deg, float x, float y, float z) {
    float len = std::sqrt(x * x + y * y + z * z);
    if (len < 1e-6f) return;
    x /= len; y /= len; z /= len;
    float rad = angle_deg * 3.14159265358979323846f / 180.0f;
    float c = std::cos(rad), s = std::sin(rad), ic = 1.0f - c;
    Mat4 r;
    mat4Identity(r);
    r.m[0] = x * x * ic + c;       r.m[4] = x * y * ic - z * s;    r.m[8]  = x * z * ic + y * s;
    r.m[1] = y * x * ic + z * s;   r.m[5] = y * y * ic + c;        r.m[9]  = y * z * ic - x * s;
    r.m[2] = x * z * ic - y * s;   r.m[6] = y * z * ic + x * s;    r.m[10] = z * z * ic + c;
    mat4Multiply(stack_[top_], stack_[top_], r);
    ++version_;
}

void MatrixStack::ortho(float left, float right, float bottom, float top, float near_, float far_) {
    Mat4 o;
    mat4Identity(o);
    o.m[0]  = 2.0f / (right - left);
    o.m[5]  = 2.0f / (top - bottom);
    o.m[10] = -2.0f / (far_ - near_);
    o.m[12] = -(right + left) / (right - left);
    o.m[13] = -(top + bottom) / (top - bottom);
    o.m[14] = -(far_ + near_) / (far_ - near_);
    mat4Multiply(stack_[top_], stack_[top_], o);
    ++version_;
}

void MatrixStack::frustum(float left, float right, float bottom, float top, float near_, float far_) {
    Mat4 f;
    std::memset(f.m, 0, sizeof(f.m));
    f.m[0]  = (2.0f * near_) / (right - left);
    f.m[5]  = (2.0f * near_) / (top - bottom);
    f.m[8]  = (right + left) / (right - left);
    f.m[9]  = (top + bottom) / (top - bottom);
    f.m[10] = -(far_ + near_) / (far_ - near_);
    f.m[11] = -1.0f;
    f.m[14] = -(2.0f * far_ * near_) / (far_ - near_);
    mat4Multiply(stack_[top_], stack_[top_], f);
    ++version_;
}

MatrixStack& mv()   { static MatrixStack s; return s; }
MatrixStack& proj() { static MatrixStack s; return s; }
MatrixStack& uv()   { static MatrixStack s; return s; }

void uvScaleOffset(float out[4]) {
    const Mat4& t = uv().top();
    out[0] = t.m[0]; out[1] = t.m[5]; out[2] = t.m[12]; out[3] = t.m[13];
}

}  // namespace R

namespace rcore {

DrawState& ds() { static DrawState s; return s; }
Invariants& inv() { static Invariants i; return i; }

namespace {
bool g_inFrame = false;
int  g_frameDepth[3] = {0, 0, 0};
int  g_open2D = 0, g_openScene = 0;
float g_size2D[4][2];              // the open begin2D brackets' w and h (setClip's units)
bool g_clip = false, g_clipLeak = false;
bool g_depthLeak = false;
bool g_contracts = false;
bool g_originalLighting = true;   // Settings › Video › Original lighting (plan §7), default on

int frame_mark_depth(int i) {
    return i == 0 ? R::mv().depth() : i == 1 ? R::proj().depth() : R::uv().depth();
}
}  // namespace

void fail(const char* what) {
    if (inv().firstFailure.empty()) inv().firstFailure = what;
}
bool inFrame() { return g_inFrame; }
bool clipSet() { return g_clip; }
void mutateClipLeak(bool on) { g_clipLeak = on; }
void mutateDepthLeak(bool on) { g_depthLeak = on; }
void setPassContracts(bool on) { g_contracts = on; }
bool passContracts() { return g_contracts; }

void noteDraw(bool renderer) {
    ++inv().draws;
    if (renderer) ++inv().rdraws;
    if (!g_inFrame) {
        if (inv().drawsOutsideFrame++ == 0) fail("a draw outside beginFrame/endFrame");
    }
}

}  // namespace rcore

using namespace rcore;

// The scene bracket: R::beginScene/endScene (World::renderFrame since FT.16) forward to
// eden_scene_pass_begin/end (gl_context_native.cpp), which report both ends here.
extern "C" void eden_render_note_scene(int begin) {
    if (begin) { ++g_openScene; return; }
    if (--g_openScene < 0) { g_openScene = 0; if (inv().unbalancedScene++ == 0) fail("endScene without beginScene"); }
}

// The signs pass contract (plan §5) was the ES 1.1 state the signs pass entered and left with (texture
// on, lighting off, blend off, cull on, array buffer 0), read from the shim. With the shim gone (G.5b-7)
// no draw inherits state, so the check is only counted: the pass still brackets correctly.
extern "C" void eden_render_pass_contract(int pass, int begin) {
    (void)begin;
    if (!g_contracts || pass != P_R_SIGNS) return;
    ++inv().contractChecks;
}

// ---- --state-trace (G.5b-0; the shim's half moved here in G.5b-7) ------------------------------------
// One line per draw while a harness has the trace open (one frame of --scene-shot). The call site is the
// R:: entry's return address, symbolised where dladdr can (exported symbols on macOS; the address elsewhere).
static FILE* g_trace = nullptr;
static long  g_trace_n = 0;
extern "C" void eden_gl_trace_begin(FILE* f) { g_trace = f; g_trace_n = 0; }
extern "C" void eden_gl_trace_end(void) { g_trace = nullptr; }
static void traceLine(void* site, const char* body) {
    char sym[160];
    std::snprintf(sym, sizeof(sym), "%p", site);
#if !defined(_WIN32)
    Dl_info info;
    if (dladdr(site, &info) && info.dli_sname)
        std::snprintf(sym, sizeof(sym), "%s+%ld", info.dli_sname,
                      (long)((const char*)site - (const char*)info.dli_saddr));
#endif
    std::fprintf(g_trace, "draw=%ld pass=%s cat=%s site=%s call=R %s stack=%d/%d/%d\n", g_trace_n++,
                 eden_render_pass_name(eden_render_pass_innermost()),
                 eden_render_category_name(eden_render_draw_category()), sym, body,
                 R::mv().depth(), R::proj().depth(), R::uv().depth());
}

namespace R {

static void clipMustBeOff(const char* what);   // below, with setClip
static void depthMustBeWhole(const char* what);   // below, with depthRange

void beginFrame() {
    if (g_inFrame) { if (inv().nestedFrames++ == 0) fail("beginFrame inside a frame"); }
    g_inFrame = true;
    for (int i = 0; i < 3; ++i) g_frameDepth[i] = frame_mark_depth(i);
    g_open2D = 0;
    { float* w = ds().worldLight; w[0] = w[1] = w[2] = 1.0f; }   // DN.5: a frame starts unlit-by-the-clock
    ds().hfogOn = false;                                          // AT.5: and without height fog
    ds().wtOn = false;                                            // AT.8: or water tint
    ds().depthNear = 0.0f; ds().depthFar = 1.0f;
    if (eden_gl_have_context()) rgl::beginFrame();
}

void endFrame() {
    if (!g_inFrame) { if (inv().endWithoutBegin++ == 0) fail("endFrame without beginFrame"); return; }
    ++inv().frames;
    clipMustBeOff("endFrame with a clip still set");
    depthMustBeWhole("endFrame with the depth range still split");
    bool stacks = true;
    for (int i = 0; i < 3; ++i) if (frame_mark_depth(i) != g_frameDepth[i]) stacks = false;
    if (!stacks) {
        char msg[160];
        std::snprintf(msg, sizeof msg, "matrix stacks unbalanced over a frame: mv %d->%d proj %d->%d uv %d->%d",
                      g_frameDepth[0], frame_mark_depth(0), g_frameDepth[1], frame_mark_depth(1),
                      g_frameDepth[2], frame_mark_depth(2));
        if (inv().stackUnbalancedFrames++ == 0) fail(msg);
    }
    if (g_open2D != 0) { if (inv().unbalanced2D++ == 0) fail("begin2D without end2D in a frame"); g_open2D = 0; }
    if (g_openScene != 0) { if (inv().unbalancedScene++ == 0) fail("beginScene without endScene in a frame"); g_openScene = 0; }
    if (g_pass.track && (eden_render_pass_depth() != 0 || eden_render_pass_unbalanced() != 0)) {
        if (inv().passUnbalancedFrames++ == 0) fail("pass_begin/pass_end unbalanced over a frame");
        eden_render_pass_reset();
    }
    g_inFrame = false;
    if (eden_gl_have_context()) rgl::endFrame();
}

extern "C" void eden_scene_pass_begin(void);
extern "C" void eden_scene_pass_end(void);
void beginScene() { eden_scene_pass_begin(); }
void endScene()   { depthMustBeWhole("endScene with the depth range still split"); eden_scene_pass_end(); }

void depthRange(float n, float f) {
    if (g_depthLeak && g_inFrame && n == 0.0f && f == 1.0f) return;
    ds().depthNear = n; ds().depthFar = f;
}
// The 2D passes and the next frame's sky would land in the split's part of the buffer.
static void depthMustBeWhole(const char* what) {
    DrawState& d = ds();
    if (d.depthNear == 0.0f && d.depthFar == 1.0f) return;
    if (inv().depthRangeLeft++ == 0) fail(what);
    d.depthNear = 0.0f; d.depthFar = 1.0f;
}

void begin2D(float w, float h, float zfar) {
    const int k = g_open2D < 4 ? g_open2D : 3;
    g_size2D[k][0] = w; g_size2D[k][1] = h;
    ++g_open2D;
    proj().push(); proj().loadIdentity(); proj().ortho(0, w, 0, h, -zfar, zfar);
    mv().push();   mv().loadIdentity();
}

void end2D() {
    if (g_open2D <= 0) { if (inv().unbalanced2D++ == 0) fail("end2D without begin2D"); return; }
    clipMustBeOff("end2D with a clip still set");
    --g_open2D;
    mv().pop();
    proj().pop();
}

void setClip(float x, float y, float w, float h) {
    if (g_open2D <= 0) { if (inv().clipMisuse++ == 0) fail("setClip outside begin2D"); return; }
    const float* s = g_size2D[g_open2D < 4 ? g_open2D - 1 : 3];
    g_clip = true;
    if (eden_gl_have_context()) rgl::setClip(x / s[0], y / s[1], (x + w) / s[0], (y + h) / s[1]);
}

void clearClip() {
    if (g_clipLeak || !g_clip) return;
    g_clip = false;
    if (eden_gl_have_context()) rgl::clearClip();
}

// A bracket's end with the clip still on: the next screen would lose its pixels.
static void clipMustBeOff(const char* what) {
    if (!g_clip) return;
    if (inv().clipMisuse++ == 0) fail(what);
    clearClip();
}

// The clear (G.5b-7; was the shim's glClear/glClearColor). With a --scene-shot pass mask the sky may be
// masked out and prepareScene clears only depth (the sky covers the frame), so a masked frame clears
// colour too: pass-alone captures then start from the clear colour, not from the last frame.
static Rgba g_clearColor = { 0, 0, 0, 0 };
void setClearColor(const Rgba& c) { g_clearColor = c; }
void clear(bool color, bool depth) {
    if (eden_render_mask_active() && depth) color = true;
    if (!color && !depth) return;
    if (eden_gl_have_context()) rgl::clear(color, depth, g_clearColor);
}

void setState(const State& s) { ds().state = s; }
void setFog(const Rgba& c, float start, float end) {
    ds().fogOn = true; ds().fogColor = c; ds().fogStart = start; ds().fogEnd = end;
}
void fogOff() { ds().fogOn = false; }
void setLights(const LightSet& l) { ds().lights = l; }
void setWorldLight(float r, float g, float b) { float* w = ds().worldLight; w[0] = r; w[1] = g; w[2] = b; }
void setHeightFog(const float plane[4], const float params[4]) {   // AT.5
    DrawState& d = ds();
    d.hfogOn = true;
    for (int i = 0; i < 4; ++i) { d.hfogPlane[i] = plane[i]; d.hfogParams[i] = params[i]; }
}
void heightFogOff() { ds().hfogOn = false; }
void setWaterTint(const float tint[4]) {   // AT.8
    DrawState& d = ds();
    d.wtOn = true;
    for (int i = 0; i < 4; ++i) d.wtTint[i] = tint[i];
}
void waterTintOff() { ds().wtOn = false; }
bool originalLighting() { return g_originalLighting; }
void setOriginalLighting(bool on) { g_originalLighting = on; }

static Counts g_counts;
const Counts& counts() { return g_counts; }
void resetCounts() { g_counts = Counts(); }
long drawsIn(int bit) { int i = 0; while (i < 9 && !((bit >> i) & 1)) ++i; return g_counts.draws[i]; }
static void countDrawAs(int bit, const Geometry& g) {
    int i = 0;
    while (i < 9 && !((bit >> i) & 1)) ++i;
    ++g_counts.draws[i];
    g_counts.verts[i] += g.count;
}
static void countDraw(const Geometry& g) { countDrawAs(eden_render_draw_category(), g); }   // QA.24: per pass category, whatever the backend

// ---- X.32 texture ledger ---------------------------------------------------------------------------
// Every live texture name with the label and call site that created it, and the last owner of each
// destroyed name until a create hands it out again. A texDestroy of a name that is not live is a STALE
// destroy (a double destroy, or a name kept past its owner): on a driver that reuses freed names at once
// (the Windows report X.32) it deletes whichever texture now holds that name. The null backend never
// reuses a name, so a headless run catches every stale destroy whatever the driver would have done.
// Always on (diagnostics are always compiled in): a map insert/erase per create/destroy, which are rare.
namespace {
struct TexRec { std::string label; void* createSite; void* destroySite; long serial; };
std::unordered_map<uint32_t, TexRec>& texLiveMap() { static std::unordered_map<uint32_t, TexRec> m; return m; }
std::unordered_map<uint32_t, TexRec>& texDeadMap() { static std::unordered_map<uint32_t, TexRec> m; return m; }
long g_texSerial = 0, g_texStale = 0;
void texSiteName(void* site, char* out, size_t n) {
    std::snprintf(out, n, "%p", site);
#if !defined(_WIN32)
    Dl_info info;
    if (site && dladdr(site, &info) && info.dli_sname)
        std::snprintf(out, n, "%s+%ld", info.dli_sname, (long)((const char*)site - (const char*)info.dli_saddr));
#endif
}
// Rule 8: all GL on the main thread. The first texture call is the boot's, on the main thread; a later one
// from any other thread (the world-load pthread) is logged and counted. No lock: the counter is the signal.
std::thread::id g_texThread;
long g_texOffThread = 0;
void ledgerThread(const char* what, void* site) {
    const std::thread::id me = std::this_thread::get_id();
    if (g_texThread == std::thread::id()) { g_texThread = me; return; }
    if (me == g_texThread) return;
    ++g_texOffThread;
    char by[160];
    texSiteName(site, by, sizeof by);
    std::fprintf(stderr, "[texledger] OFF-THREAD %s from %s (all GL is the main thread's)\n", what, by);
}
void ledgerCreate(uint32_t t, const char* label, void* site) {
    ledgerThread("texCreate", site);
    if (!t) return;
    auto& live = texLiveMap();
    if (live.count(t)) {   // only possible if a name was freed outside R:: (nothing may do that)
        ++g_texStale;
        std::fprintf(stderr, "[texledger] STALE create: name %u handed out while still owned by '%s'\n", t,
                     live[t].label.c_str());
    }
    texDeadMap().erase(t);
    live[t] = TexRec{label ? label : "", site, nullptr, ++g_texSerial};
}
void ledgerDestroy(uint32_t t, void* site) {
    if (!t) return;
    ledgerThread("texDestroy", site);
    auto& live = texLiveMap();
    auto it = live.find(t);
    if (it != live.end()) {
        it->second.destroySite = site;
        // The history only names a stale call's victim; detection needs just `live`. Bounded, because the null
        // backend never reuses a name and text textures come and go all session (--leak-probe must stay flat).
        if (texDeadMap().size() >= 4096) texDeadMap().clear();
        texDeadMap()[t] = std::move(it->second);
        live.erase(it);
        return;
    }
    ++g_texStale;
    char by[160], first[160];
    texSiteName(site, by, sizeof by);
    auto d = texDeadMap().find(t);
    if (d != texDeadMap().end()) {
        char made[160];
        texSiteName(d->second.destroySite, first, sizeof first);
        texSiteName(d->second.createSite, made, sizeof made);
        std::fprintf(stderr, "[texledger] STALE destroy: name %u by %s; it was '%s' (#%ld, created by %s), "
                     "already destroyed by %s\n", t, by, d->second.label.c_str(), d->second.serial, made, first);
    } else {
        std::fprintf(stderr, "[texledger] STALE destroy: name %u by %s; never created through R::\n", t, by);
    }
}
// A draw naming a texture that is not live. In a core-profile context the bind
// fails (GL_INVALID_OPERATION) but the binding cache records it, so when a driver hands that name to the
// next texCreate, the create's bind is elided and its upload lands in whatever is really bound (X.32).
// Logged once per name; counted always.
long g_texStaleUses = 0;
uint32_t g_texStaleLastLogged = 0;
void ledgerUse(uint32_t t, void* site) {
    if (!t || texLiveMap().count(t)) return;
    ++g_texStaleUses;
    if (t == g_texStaleLastLogged) return;
    g_texStaleLastLogged = t;
    char by[160];
    texSiteName(site, by, sizeof by);
    auto d = texDeadMap().find(t);
    std::fprintf(stderr, "[texledger] STALE use: a draw from %s names texture %u, %s%s%s\n", by, t,
                 d != texDeadMap().end() ? "destroyed, was '" : "never created through R::",
                 d != texDeadMap().end() ? d->second.label.c_str() : "", d != texDeadMap().end() ? "'" : "");
}
}  // namespace
long texStaleDestroys() { return g_texStale; }
long texStaleUses() { return g_texStaleUses; }
long texOffThread() { return g_texOffThread; }
long texLiveCount() { return (long)texLiveMap().size(); }
bool texLive(Tex t) { return t && texLiveMap().count(t) != 0; }
const char* texOwner(Tex t) {
    auto it = texLiveMap().find(t);
    return it == texLiveMap().end() ? nullptr : it->second.label.c_str();
}

Tex texCreate(const TexDesc& d, const void* px) {
    ++g_counts.texCreates;
    const Tex t = eden_gl_have_context() ? rgl::texCreate(d, px) : rnull::texCreate(d);
    ledgerCreate(t, d.label, __builtin_return_address(0));
    return t;
}
void texUpdate(Tex t, int x, int y, int w, int h, TexFormat f, const void* px) {
    ++g_counts.texUpdates;
    ledgerThread("texUpdate", __builtin_return_address(0));
    ledgerUse(t, __builtin_return_address(0));   // FX-17: a stale name would upload into whatever is bound
    if (eden_gl_have_context()) rgl::texUpdate(t, x, y, w, h, f, px);
}
void texDestroy(Tex t) {
    ledgerDestroy(t, __builtin_return_address(0));
    if (eden_gl_have_context()) rgl::texDestroy(t); else rnull::texDestroy(t);
}

void texSampling(Tex t, const TexDesc& d) {
    ledgerThread("texSampling", __builtin_return_address(0));
    ledgerUse(t, __builtin_return_address(0));
    if (eden_gl_have_context()) rgl::texSampling(t, d);
}
Buf bufCreate(BufKind k, Usage u) {
    ++g_counts.bufCreates;
    return eden_gl_have_context() ? rgl::bufCreate(k, u) : rnull::bufCreate();
}
void bufData(Buf b, const void* data, size_t bytes) {
    ++g_counts.bufUploads;
    if (eden_gl_have_context()) rgl::bufData(b, data, bytes);
}
void bufSubData(Buf b, size_t offset, const void* data, size_t bytes) {
    ++g_counts.bufUploads;
    if (eden_gl_have_context()) rgl::bufSubData(b, offset, data, bytes);
}
void bufDestroy(Buf b) {
    if (eden_gl_have_context()) rgl::bufDestroy(b); else rnull::bufDestroy(b);
}

// One --state-trace line per renderer draw: the fields of the shim's line a ported call site must state.
static void traceDraw(void* site, const char* prog, const Geometry& g, Tex t, const Rgba& tint, float alphaRef) {
    ledgerUse(t, site);                         // X.32: every draw passes here, whatever the backend
    if (!g_trace) return;
    static const char* const kPrim[] = {"tri", "strip", "fan", "lines", "lstrip", "points"};
    static const char* const kBlend[] = {"off", "SA,1-SA", "SA,1", "1,1"};
    const DrawState& d = ds();
    char col[64], fog[96], off[48] = "", alpha[24] = "off", lit[160] = "";
    if (g.fmt && g.fmt->color.type != A_NONE) std::snprintf(col, sizeof col, "array");
    else std::snprintf(col, sizeof col, "tint(%.3f,%.3f,%.3f,%.3f)", tint.r, tint.g, tint.b, tint.a);
    if (d.fogOn) std::snprintf(fog, sizeof fog, "%.2f..%.2f(%.3f,%.3f,%.3f)", d.fogStart, d.fogEnd, d.fogColor.r, d.fogColor.g, d.fogColor.b);
    else std::snprintf(fog, sizeof fog, "off");
    if (d.state.offsetFactor != 0.0f || d.state.offsetUnits != 0.0f)
        std::snprintf(off, sizeof off, " offset=%g,%g", d.state.offsetFactor, d.state.offsetUnits);
    if (alphaRef >= 0.0f) std::snprintf(alpha, sizeof alpha, ">%.3f", alphaRef);
    // DN.5: the world light only when it is not (1,1,1), so a trace with the cycle off is unchanged.
    const float* wl = d.worldLight;
    const bool wlOn = (!std::strcmp(prog, "world") || (!std::strcmp(prog, "lit") && !g_originalLighting)) &&
                      (wl[0] != 1.0f || wl[1] != 1.0f || wl[2] != 1.0f);
    char wlb[192] = "";
    if (wlOn) std::snprintf(wlb, sizeof wlb, " wlight=(%.3f,%.3f,%.3f)", wl[0], wl[1], wl[2]);
    // AT.5: the height-fog twin only when it is selected, so a trace without it is unchanged.
    if (!std::strcmp(prog, "world") && d.fogOn && d.hfogOn) {
        const size_t n = std::strlen(wlb);
        std::snprintf(wlb + n, sizeof wlb - n, " hfog=(%.1f,%.3f,%.4f,%.2f)", d.hfogParams[0], d.hfogParams[1],
                      d.hfogParams[2], d.hfogParams[3]);
    }
    if (d.depthNear != 0.0f || d.depthFar != 1.0f) {   // RD.7c: only while the horizon splits it
        const size_t n = std::strlen(wlb);
        std::snprintf(wlb + n, sizeof wlb - n, " range=%.3f..%.3f", d.depthNear, d.depthFar);
    }
    if (!std::strcmp(prog, "lit")) {
        const LightSet& L = d.lights;
        std::snprintf(lit, sizeof lit, " lights=%d%d%s l0=(%.2f,%.2f,%.2f,%.0f a%.2f d%.2f) amb%.2f spec%.2f^%g",
                      L.light[0].on, L.light[1].on, L.flat ? " flat" : "", L.light[0].pos[0], L.light[0].pos[1],
                      L.light[0].pos[2], L.light[0].pos[3], L.light[0].ambient[0], L.light[0].diffuse[0],
                      L.modelAmbient[0], L.matSpecular[0], L.shininess);
        if (!g_originalLighting) std::snprintf(lit, sizeof lit, " (Original lighting off: world)");
    }
    float so[4];
    uvScaleOffset(so);
    const bool uvI = so[0] == 1.0f && so[1] == 1.0f && so[2] == 0.0f && so[3] == 0.0f;
    char uv[64] = "I";
    if (!uvI) std::snprintf(uv, sizeof uv, "X(s%g,%g t%g,%g)", so[0], so[1], so[2], so[3]);
    char body[640];
    std::snprintf(body, sizeof body, "prim=%s n=%d prog=%s tex=%u col=%s fog=%s blend=%s depth=%d/%d cull=%d%s alpha=%s%s texmat=%s%s",
                  kPrim[g.prim], g.count, prog, (unsigned)t, col, fog, kBlend[d.state.blend], d.state.depthTest ? 1 : 0,
                  d.state.depthWrite ? 1 : 0, d.state.cull ? 1 : 0, off, alpha, lit, uv, wlb);
    traceLine(site, body);
}

void drawWorld(const Geometry& g, Tex t, const Rgba& tint, float alphaRef) {
    if (!eden_render_draw_allowed()) return;
    traceDraw(__builtin_return_address(0), "world", g, t, tint, alphaRef);
    noteDraw(true);
    countDraw(g);
    if (eden_gl_have_context()) rgl::drawWorld(g, t, tint, alphaRef); else rnull::draw(g);
}
void draw2D(const Geometry& g, Tex t, const Rgba& tint) {
    if (!eden_render_draw_allowed()) return;
    traceDraw(__builtin_return_address(0), "ui", g, t, tint, -1.0f);
    noteDraw(true);
    countDraw(g);
    if (eden_gl_have_context()) rgl::draw2D(g, t, tint); else rnull::draw(g);
}
void drawSprites(const Geometry& g, Tex t, const SpriteParams& p) {
    if (!eden_render_draw_allowed()) return;
    traceDraw(__builtin_return_address(0), "sprite", g, t, Rgba{1, 1, 1, 1}, -1.0f);
    noteDraw(true);
    countDraw(g);
    if (eden_gl_have_context()) rgl::drawSprites(g, t, p); else rnull::draw(g);
}
void drawSkinned(const Geometry& g, Tex t, const Rgba& tint, const float* palette, int nmat, int bonesPerVertex) {
    if (!eden_render_draw_allowed()) return;
    traceDraw(__builtin_return_address(0), "skinned", g, t, tint, -1.0f);
    noteDraw(true);
    countDraw(g);
    if (eden_gl_have_context()) rgl::drawSkinned(g, t, tint, palette, nmat, bonesPerVertex); else rnull::draw(g);
}
void drawLit(const Geometry& g, Tex t, const Rgba& tint) {
    if (!eden_render_draw_allowed()) return;
    traceDraw(__builtin_return_address(0), "lit", g, t, tint, -1.0f);
    noteDraw(true);
    countDraw(g);
    if (!eden_gl_have_context()) { rnull::draw(g); return; }
    if (g_originalLighting) rgl::drawLit(g, t, tint);
    else rgl::drawWorld(g, t, tint, -1.0f);   // R8: OFF is today's unlit draw
}

void drawPrecip(const Geometry& g, const PrecipParams& p) {   // AT.2b
    if (!eden_render_draw_allowed()) return;
    traceDraw(__builtin_return_address(0), "precip", g, p.tops, p.color, -1.0f);
    noteDraw(true);
    countDraw(g);
    if (eden_gl_have_context()) rgl::drawPrecip(g, p); else rnull::draw(g);
}

void drawClouds(const Geometry& g, const CloudParams& p) {   // AT.6
    if (!eden_render_draw_allowed()) return;
    traceDraw(__builtin_return_address(0), "clouds", g, p.tex, p.lit, -1.0f);
    noteDraw(true);
    countDraw(g);
    if (eden_gl_have_context()) rgl::drawClouds(g, p); else rnull::draw(g);
}

// OPT.F9: the combinations the play frame draws (program, vertex format, blend, depth, cull, discard), one
// zero-area triangle each. The driver's pipeline key is all of these, so a format a pass uses alone needs its own row.
bool warmPipelines(int step) {
    enum Prog { WORLD, LIT, SPRITE, UI, PRECIP, CLOUDS };
    struct Combo { Prog prog; const VertexFormat* fmt; Blend blend; bool depthTest, depthWrite, cull; float alphaRef; };
    // The sky's and the glow's formats are private to SkyLook.cpp / Ambient.cpp: same layout, so the same pipeline.
    static const Attr none = {A_NONE, 0, 0};
    static const VertexFormat fmtSky = {16, Attr{A_F32, 3, 0}, Attr{A_U8N, 4, 12}, none, none, none, none, none};
    static const VertexFormat fmtGlow = {24, Attr{A_F32, 3, 0}, Attr{A_U8N, 4, 12}, Attr{A_F32, 2, 16}, none, none, none, none};
    static const Combo kCombos[] = {
        {WORLD,  &kFmtTerrain, B_OFF,   true,  true,  true,  0.5f},    // opaque chunks (alpha test)
        {WORLD,  &kFmtTerrain, B_OFF,   true,  true,  true,  -1.0f},
        {WORLD,  &kFmtTerrain, B_ALPHA, true,  false, true,  -1.0f},   // sorted transparent chunks
        {WORLD,  &kFmtObject,  B_ALPHA, true,  false, false, 0.5f},    // doors, signs, flowers, fire
        {WORLD,  &kFmtObject,  B_OFF,   true,  true,  true,  -1.0f},
        {WORLD,  &kFmtCube,    B_OFF,   true,  true,  true,  -1.0f},   // golden cube, portals
        {WORLD,  &kFmtBreak,   B_OFF,   true,  true,  false, -1.0f},   // block-break outline
        {WORLD,  &fmtGlow,    B_ADD,   true,  false, false, -1.0f},   // lamp halos
        {LIT,    &kFmtObject,  B_OFF,   true,  true,  true,  -1.0f},
        {LIT,    &kFmtCube,    B_OFF,   true,  true,  true,  -1.0f},
        {LIT,    &kFmtBreak,   B_OFF,   true,  true,  true,  -1.0f},   // debris
        {SPRITE, &kFmtSprite,  B_ALPHA, true,  false, false, -1.0f},   // smoke, fireflies
        {SPRITE, &kFmtSprite,  B_ADD,   true,  false, false, -1.0f},
        {UI,     &fmtSky,      B_OFF,   false, false, false, -1.0f},   // sky gradient, glow, stars
        {UI,     &fmtSky,      B_ALPHA, true,  false, false, -1.0f},
        {UI,     &kFmtUI3UV,   B_ALPHA, false, false, false, -1.0f},   // HUD quads
        {UI,     &kFmtUI3UV,   B_OFF,   false, false, false, -1.0f},
        {UI,     &kFmtUI3UV,   B_ALPHA, true,  false, false, -1.0f},   // shadow blob
        {UI,     &kFmtUI2,     B_ALPHA, false, false, false, -1.0f},
        {UI,     &kFmtUI2UV,   B_ALPHA, false, false, false, -1.0f},
        {PRECIP, &kFmtPrecip,  B_ALPHA, true,  false, false, -1.0f},
        {CLOUDS, &kFmtClouds,  B_ALPHA, true,  false, false, -1.0f},
    };
    if (step < 0 || step >= (int)(sizeof kCombos / sizeof kCombos[0])) return false;
    if (!eden_gl_have_context()) return true;   // headless: nothing to compile
    const Combo& c = kCombos[step];
    static unsigned char zeros[3 * 64];       // every format's stride is <= 64: three identical points
    Geometry g = {};
    g.fmt = c.fmt; g.vmem = zeros; g.itype = I_NONE; g.first = 0; g.count = 3; g.prim = TRIANGLES;
    State st = {};
    st.blend = c.blend; st.depthTest = c.depthTest; st.depthWrite = c.depthWrite; st.cull = c.cull;
    setState(st);
    fogOff();
    const Rgba tint = {1, 1, 1, 1};
    switch (c.prog) {
        case WORLD: drawWorld(g, 0, tint, c.alphaRef); break;
        case LIT: drawLit(g, 0, tint); break;
        case SPRITE: { SpriteParams sp = {}; sp.size = 1; sp.atten[0] = 1; drawSprites(g, 0, sp); break; }
        case UI: draw2D(g, 0, tint); break;
        case PRECIP: { PrecipParams pp = {}; pp.size[0] = pp.size[1] = pp.size[2] = 1; pp.topsN = 1; drawPrecip(g, pp); break; }
        case CLOUDS: { CloudParams cp = {}; cp.period = 1; drawClouds(g, cp); break; }
    }
    return true;
}

void pickViewport(int out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = g_pick_viewport[i];
}

bool texReadLevel(Tex t, int level, int w, int h, void* rgba) {
    ledgerThread("texReadLevel", __builtin_return_address(0));
    ledgerUse(t, __builtin_return_address(0));
    return eden_gl_have_context() && rgl::texReadLevel(t, level, w, h, rgba);
}
bool readPixels(int x, int y, int w, int h, void* rgba) {
    if (eden_gl_have_context()) return rgl::readPixels(x, y, w, h, rgba);
    if (rgba && w > 0 && h > 0) std::memset(rgba, 0, (size_t)w * (size_t)h * 4u);
    return false;
}

void drawableSize(int& w, int& h) { eden_gl_context_get_drawable_size(&w, &h); }

unsigned takeError() { return eden_gl_have_context() ? rgl::takeError() : 0u; }
const char* driverString(DriverString w) { return eden_gl_have_context() ? rgl::driverString((int)w) : ""; }

}  // namespace R

