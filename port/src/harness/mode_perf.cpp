// OPT.0: --perf-probe, the RAM/CPU baseline of one render distance (lane OPT; usage in
// port/docs/harness-modes.md). Harness only: it reads the probes that already
// exist (HeapProbe_native.cpp, PassTimers.h, the GL backend's buffer/texture tallies) and changes nothing.
//
// One process per radius (`--radius=N` before the world exists: the window is allocated once), so every
// peak is that radius's own. Phases, each one `[eden-perf] <phase> {json}` line:
//   menu     settled at the main menu (no world yet).
//   (--at defaults to the map centre, see run_perf_probe.)
//   load     open_world (menu -> PLAY; the world-load thread included), teleport to --at, then --frames
//            timed frames while the window streams, lights and meshes around the player.
//   idle     --frames timed frames standing still at --at: the steady-state cost of this radius.
//   walk     a fixed 4 x 192-block square from --at at 0.25 block/frame (15 blocks/s at 60 fps, y pinned:
//            --stage1 --walk's step), so the window streams column by column the whole way.
//   save     the HUD's Save, timed as one block of frames.
//   menu2    quit to the menu and settle: what a world leaves behind.
// Every phase carries the memory columns (footprint = phys_footprint on Apple, the column iOS kills on;
// os_peak = the kernel's lifetime peak, which a sampled peak can miss), the GL tallies (bytes the app asked
// glBufferData / texCreate for; 0 headless, where the null backend draws), and for the timed phases frame
// ms percentiles (whole tick: event pump, update, render, present; vsync OFF windowed, so a frame is its
// cost, not 16.7) plus the PassTimers passes that matter here: mesh = u_mesh (Terrain::prepareAndLoadGeometry
// whole: column streaming, per-column light, meshing, VBO upload), and inside it stream = u_stream (landColumn:
// read + decode + publish) and light = u_light; dynamics = u_terrain (fire, liquids, autosave); update, render,
// present. Ticks are timed back to back (no yield) unless --perf-paced, which sleeps out each 60 fps frame.
#include "harness.h"

#include <array>
#include <functional>

#include "../seam/DisplayProfile.h"
#include "../../../Classes/Hud.h"
#include "../../../Classes/World.h"
#include "../../../Classes/Horizon.h"
#include "../../../Classes/Liquids.h"     // getLevel: a liquid top is not dry ground (OPT.3)
#include "../../../Classes/SkyCycle.h"
#include "../../../Classes/F3Timing.h"   // g_f3's rebuild counts, kept in every build (OPT.3)
#include "../../../Classes/Model.h"      // SpawnCreatureAt (EFF.2)
#include "../../../Classes/MpWorld.h"    // the offline session and its peers (EFF.2)
#include "../../../Classes/SignTool.h"
#include "../../../Classes/GLDialog.h"
#include "../../../Classes/BuildTools.h"   // BLD.9: --perf-scenario=build
#include "../../../Classes/MapScreen.h"
#include "../../../Classes/MapTiles.h"
#include "../../../Classes/RegionUndo.h"
#include "../shim/foundation/eden_fs.h"

#include <atomic>
#include <map>
#if defined(__APPLE__)
#include <pthread.h>
extern "C" {   // libsystem_malloc's allocation hook (what MallocStackLogging installs); not in the public headers
typedef void (malloc_logger_t)(uint32_t type, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3, uintptr_t result, uint32_t skip);
extern malloc_logger_t* malloc_logger;
}
#endif

extern "C" uint64_t eden_mem_os_peak(void);              // HeapProbe_native.cpp
extern "C" const char* eden_debug_gl_buffer_bytes(void);  // gl_state.cpp
extern "C" const char* eden_debug_gl_tex_bytes(void);     // gl_textures.cpp (cumulative uploads)
extern "C" void eden_debug_gl_tex_dump(const char* tag);   // gl_renderer.cpp (OPT.2: one line per live texture)
extern "C" const char* eden_debug_gl_tex_live(void);      // gl_renderer.cpp (live)
extern "C" const char* eden_debug_terrain_geometry(void); // probes.cpp
extern "C" const char* eden_debug_world_ram(void);        // probes.cpp (OPT.1)

namespace harness {
namespace g_perf {

namespace {

// OPT.4: allocation churn. EDEN_PERF_ALLOC=1 installs libmalloc's hook (macOS only; elsewhere the columns are absent):
// every malloc/calloc/realloc and free of the process is counted, main thread apart from the rest. The hook costs a
// call per allocation, so a churn run is never a timing run.
struct AllocTally { std::atomic<long> n{0}, bytes{0}, frees{0}; };
AllocTally g_allocMain, g_allocOther;
bool g_allocOn = false;

#if defined(__APPLE__)
void alloc_log(uint32_t type, uintptr_t, uintptr_t a2, uintptr_t a3, uintptr_t, uint32_t) {
    if (type & 16) return;   // vm_allocate / mmap events are not malloc calls
    AllocTally& t = pthread_main_np() ? g_allocMain : g_allocOther;
    if (type & 2) { t.n.fetch_add(1, std::memory_order_relaxed); t.bytes.fetch_add((long)((type & 4) ? a3 : a2), std::memory_order_relaxed); }
    if (type & 4) t.frees.fetch_add(1, std::memory_order_relaxed);
}
#endif

void alloc_enable() {
#if defined(__APPLE__)
    if (std::getenv("EDEN_PERF_ALLOC")) { malloc_logger = alloc_log; g_allocOn = true; }
#endif
}

double now_ms() { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

double pctl(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, (size_t)(q * (double)v.size()))];
}

// Samples of one timed phase: whole-tick ms and the per-pass ms of each tick. `before(k)` runs ahead of tick k
// (timed with it) and returns true when it did an action (an edit, a lamp, a source): those frames also land in `act`.
// One timed frame, kept for the worst-frame table (tour / load scenarios).
struct Rec {
    const char* tag; int k;
    double ms, upd, mesh, stream, light, dyn, rend, pres;
    long allocs, allocKB, rebuilds;
    int renderTop; double renderTopMs;   // the costliest leaf pass inside render
    const char* cause() const {   // the biggest non-nested share of the frame
        const double outside = ms - upd - rend - pres, updRest = upd - mesh - dyn;
        const double v[6] = {mesh, dyn, updRest, rend, pres, outside};
        static const char* const n[6] = {"mesh", "dynamics", "update-other", "render", "present", "outside-passes"};
        int b = 0;
        for (int i = 1; i < 6; ++i) if (v[i] > v[b]) b = i;
        return n[b];
    }
};

// Meshing is still going this frame: chunks were rebuilt (an F3 event's reset makes the delta negative). Not a
// threshold on u_mesh: at R16 on an Air 2 its idle cost (0.20 ms) brushes 0.25 and noise reads as 25 s of settling.
bool mesh_busy(long rebuilds0) { return g_f3.mesh_ne_n + g_f3.mesh_e_n != rebuilds0; }

int render_top_pass() {
    int top = P_R_SETUP;
    for (int i : {P_R_CULL, P_R_CHUNKS, P_R_OBJECTS, P_R_SKY, P_R_HORIZON, P_R_MODELS, P_R_SIGNS, P_R_TCHUNKS, P_R_EFFECTS, P_R_UPSCALE, P_R_HUD})
        if (g_pass.ms[i] > g_pass.ms[top]) top = i;
    return top;
}

struct Phase {
    std::vector<Rec>* sink = nullptr;   // when set every frame is also kept here, tagged
    const char* tag = "";
    std::vector<double> allocs, allocKB;   // main-thread malloc calls / KB per frame (g_allocOn)
    std::vector<double> frame, mesh, stream, light, dyn, update, render, present, act, horizon;
    double passSum[P_COUNT] = {0};
    long drawSum = 0;
    double drawsPass[P_COUNT] = {0};
    long rebuilds = 0, rebuildsEmpty = 0;   // chunk rebuild2() calls during the phase (g_f3), all / to no faces
    // OPT.6: their rebuild2() ms, all / to no faces. Timed only in a -DEDEN_F3_HOOKS=ON build (f3_now() is 0
    // otherwise), and an F3 event inside the phase (a bulk reload, a teleport) resets g_f3 mid-phase: trust these
    // only for phases that start no F3 event, such as `load`'s first window mesh.
    double rebuildMs = 0.0, rebuildEmptyMs = 0.0;
    double wallMs = 0.0;
    int lastBusy = -1;          // index of the last frame that rebuilt a chunk (mesh_busy)
    double busyWallMs = 0.0;    // wall ms up to and including that frame
    using Before = std::function<bool(int)>;
    void one(int k, const Before& before, double w0) {
        // before() is inside the frame's time: a scenario's edit stands for the input that would do it in a tick.
        // For the teleport-only phases it is a few microseconds.
        const long a0 = g_allocMain.n.load(std::memory_order_relaxed), b0 = g_allocMain.bytes.load(std::memory_order_relaxed);
        const long rb0 = g_f3.mesh_ne_n + g_f3.mesh_e_n;
        const double t0 = now_ms();
        const bool acted = before ? before(k) : false;
        pass_frame_reset();
        tick(1);
        const double ms = now_ms() - t0;
        const long da = g_allocMain.n.load(std::memory_order_relaxed) - a0, db = g_allocMain.bytes.load(std::memory_order_relaxed) - b0;
        if (g_allocOn) { allocs.push_back((double)da); allocKB.push_back((double)db / 1024.0); }
        if (sink)
            sink->push_back({tag, k, ms, g_pass.ms[P_UPDATE], g_pass.ms[P_U_MESH], g_pass.ms[P_U_STREAM], g_pass.ms[P_U_LIGHT],
                             g_pass.ms[P_U_TERRAIN], g_pass.ms[P_RENDER], g_pass.ms[P_PRESENT], da, db / 1024,
                             g_f3.mesh_ne_n + g_f3.mesh_e_n - rb0, render_top_pass(), g_pass.ms[render_top_pass()]});
        frame.push_back(ms);
        if (acted) act.push_back(ms);
        mesh.push_back(g_pass.ms[P_U_MESH]);
        stream.push_back(g_pass.ms[P_U_STREAM]);
        light.push_back(g_pass.ms[P_U_LIGHT]);
        dyn.push_back(g_pass.ms[P_U_TERRAIN]);
        update.push_back(g_pass.ms[P_UPDATE]);
        render.push_back(g_pass.ms[P_RENDER]);
        present.push_back(g_pass.ms[P_PRESENT]);
        horizon.push_back(g_pass.ms[P_U_HORIZON] + g_pass.ms[P_R_HORIZON]);
        for (int i = 0; i < P_COUNT; ++i) passSum[i] += g_pass.ms[i];
        drawSum += g_pass.draws[P_RENDER];
        for (int i = 0; i < P_COUNT; ++i) drawsPass[i] += (double)g_pass.draws[i];
        if (mesh_busy(rb0)) { lastBusy = (int)frame.size() - 1; busyWallMs = now_ms() - w0; }
        // --perf-paced: idle out the rest of a 60 fps frame, untimed, as the interactive pacer does. The
        // CPU then sleeps between frames and the OS clocks it as it would for a player.
        if (g_opt.perfPaced && ms < 1000.0 / 60.0) SDL_DelayPrecise((Uint64)((1000.0 / 60.0 - ms) * 1e6));
    }
    void timed(int n, const Before& before) {
        const double w0 = now_ms();
        const long r0 = g_f3.mesh_ne_n + g_f3.mesh_e_n, e0 = g_f3.mesh_e_n;
        const double m0 = g_f3.mesh_ne_ms + g_f3.mesh_e_ms, me0 = g_f3.mesh_e_ms;
        for (int k = 0; k < n; ++k) one(k, before, w0);
        wallMs += now_ms() - w0;
        rebuilds += g_f3.mesh_ne_n + g_f3.mesh_e_n - r0; rebuildsEmpty += g_f3.mesh_e_n - e0;
        rebuildMs += g_f3.mesh_ne_ms + g_f3.mesh_e_ms - m0; rebuildEmptyMs += g_f3.mesh_e_ms - me0;
    }
    // OPT.3: frames until `seconds` of wall time have passed (a sampler attached from outside sees a known window).
    void timedFor(double seconds, const Before& before) {
        const double w0 = now_ms();
        const long r0 = g_f3.mesh_ne_n + g_f3.mesh_e_n, e0 = g_f3.mesh_e_n;
        const double m0 = g_f3.mesh_ne_ms + g_f3.mesh_e_ms, me0 = g_f3.mesh_e_ms;
        for (int k = 0; now_ms() - w0 < seconds * 1000.0; ++k) one(k, before, w0);
        wallMs += now_ms() - w0;
        rebuilds += g_f3.mesh_ne_n + g_f3.mesh_e_n - r0; rebuildsEmpty += g_f3.mesh_e_n - e0;
        rebuildMs += g_f3.mesh_ne_ms + g_f3.mesh_e_ms - m0; rebuildEmptyMs += g_f3.mesh_e_ms - me0;
    }
};

std::string dist(const char* key, const std::vector<double>& v) {
    double sum = 0.0;
    for (double x : v) sum += x;
    char b[256];
    std::snprintf(b, sizeof b, ",\"%s\":{\"p50\":%.3f,\"p95\":%.3f,\"p99\":%.3f,\"max\":%.3f,\"mean\":%.3f,\"total\":%.1f}",
                  key, pctl(v, 0.50), pctl(v, 0.95), pctl(v, 0.99), pctl(v, 1.0), v.empty() ? 0.0 : sum / (double)v.size(), sum);
    return b;
}

double field(const char* json, const char* key) {
    char pat[64];
    std::snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char* k = std::strstr(json, pat);
    return k ? atof(k + std::strlen(pat)) : -1.0;
}

void emit(const char* phase, const Phase* ph, double extraMs) {
    const double MB = 1048576.0;
    const char* h = eden_debug_heap();
    const double fp = field(h, "footprint"), fpPeak = field(h, "peakFootprint"), rss = field(h, "rss");
    const double live = field(h, "heapSize"), livePeak = field(h, "peakSbrkTop");
    const char* gb = eden_debug_gl_buffer_bytes();
    const char* gt = eden_debug_gl_tex_live();
    const char* gu = eden_debug_gl_tex_bytes();
    std::string out;
    char b[1792];
    std::snprintf(b, sizeof b,
        "{\"radius\":%d,\"t_size\":%d,\"headless\":%d,"
        "\"mem\":{\"footprint_mb\":%.1f,\"footprint_peak_mb\":%.1f,\"os_peak_mb\":%.1f,\"rss_mb\":%.1f,"
        "\"malloc_mb\":%.1f,\"malloc_peak_mb\":%.1f},"
        "\"gl\":{\"buf_mb\":%.1f,\"buf_peak_mb\":%.1f,\"buf_count\":%d,\"tex_mb\":%.1f,\"tex_peak_mb\":%.1f,"
        "\"tex_count\":%d,\"tex_uploaded_mb\":%.1f},\"geometry\":%s,\"ledger\":%s,\"mesh_time_cuts\":%d,\"stream_time_cuts\":%d",
        T_RADIUS, T_SIZE, g_opt.headless ? 1 : 0,
        fp / MB, fpPeak / MB, (double)eden_mem_os_peak() / MB, rss / MB, live / MB, livePeak / MB,
        field(gb, "bytes") / MB, field(gb, "peakBytes") / MB, (int)field(gb, "count"),
        field(gt, "bytes") / MB, field(gt, "peakBytes") / MB, (int)field(gt, "count"), field(gu, "bytes") / MB,
        eden_debug_terrain_geometry(), eden_debug_world_ram(), g_mesh_time_cuts, g_stream_time_cuts);
    out += b;
    if (ph) {
        std::snprintf(b, sizeof b, ",\"frames\":%d,\"wall_ms\":%.1f,\"mesh_busy_until_frame\":%d,\"mesh_busy_wall_ms\":%.1f,"
                      "\"rebuilds\":%ld,\"rebuilds_empty\":%ld,\"rebuild_ms\":%.2f,\"rebuild_empty_ms\":%.2f,\"actions\":%d",
                      (int)ph->frame.size(), ph->wallMs, ph->lastBusy, ph->busyWallMs, ph->rebuilds, ph->rebuildsEmpty,
                      ph->rebuildMs, ph->rebuildEmptyMs,
                      (int)ph->act.size());
        out += b;
        out += dist("frame_ms", ph->frame);
        out += dist("mesh_ms", ph->mesh);
        out += dist("stream_ms", ph->stream);
        out += dist("light_ms", ph->light);
        out += dist("dynamics_ms", ph->dyn);
        out += dist("update_ms", ph->update);
        out += dist("render_ms", ph->render);
        out += dist("present_ms", ph->present);
        out += dist("horizon_ms", ph->horizon);   // RD.7e: P_U_HORIZON + P_R_HORIZON, CPU only
        if (!ph->act.empty()) { out += dist("action_frame_ms", ph->act); }
        if (g_allocOn) { out += dist("main_allocs_per_frame", ph->allocs); out += dist("main_alloc_kb_per_frame", ph->allocKB); }
        // every PassTimers pass, mean ms per frame (passes nest: kEdenPassNames / PassTimers.h)
        out += ",\"pass_mean_ms\":{";
        const double nf = std::max<size_t>(1, ph->frame.size());
        for (int i = 0; i < P_COUNT; ++i) {
            std::snprintf(b, sizeof b, "%s\"%s\":%.4f", i ? "," : "", kEdenPassNames[i], ph->passSum[i] / nf);
            out += b;
        }
        std::snprintf(b, sizeof b, "},\"draws_mean\":%.1f,\"pass_draws_mean\":{", (double)ph->drawSum / nf);
        out += b;
        for (int i = 0; i < P_COUNT; ++i) {
            std::snprintf(b, sizeof b, "%s\"%s\":%.1f", i ? "," : "", kEdenPassNames[i], ph->drawsPass[i] / nf);
            out += b;
        }
        out += "}";
    }
    // RD.7e: everything the horizon holds, its grid and patch bookkeeping and then its vertex buffers.
    std::snprintf(b, sizeof b, ",\"horizon_mb\":{\"cpu\":%.2f,\"vb\":%.2f}", (double)horizon::bytes() / MB,
                  horizon::active() ? (double)horizon::stats().vertexBytes / MB : 0.0);
    out += b;
    if (extraMs >= 0.0) {
        std::snprintf(b, sizeof b, ",\"op_ms\":%.1f", extraMs);
        out += b;
    }
    if (g_allocOn) {   // process totals so far: main thread vs every other thread (load, audio, network, GL driver workers)
        std::snprintf(b, sizeof b, ",\"alloc_totals\":{\"main_n\":%ld,\"main_mb\":%.1f,\"main_frees\":%ld,\"other_n\":%ld,\"other_mb\":%.1f,\"other_frees\":%ld}",
                      g_allocMain.n.load(), (double)g_allocMain.bytes.load() / MB, g_allocMain.frees.load(),
                      g_allocOther.n.load(), (double)g_allocOther.bytes.load() / MB, g_allocOther.frees.load());
        out += b;
    }
    std::printf("[eden-perf] %s %s}\n", phase, out.c_str());
    std::fflush(stdout);
    if (std::getenv("EDEN_PERF_TEX")) eden_debug_gl_tex_dump(phase);   // OPT.2
    eden_mem_trace(phase);   // --mem-trace: the footprint's ledgers and VM tags at the same instant
    // EDEN_PERF_HOLD=<phase>[,<seconds>] parks here (default 20 s) so `heap <pid>` / `vmmap` can snapshot the
    // live allocations of exactly this phase (OPT.1).
    if (const char* hold = std::getenv("EDEN_PERF_HOLD")) {
        const size_t n = std::strlen(phase);
        if (!std::strncmp(hold, phase, n) && (hold[n] == 0 || hold[n] == ',')) {
            std::printf("[eden-perf] hold %s pid=%d\n", phase, (int)getpid());
            std::fflush(stdout);
            SDL_Delay(hold[n] == ',' ? (Uint32)(atof(hold + n + 1) * 1000.0) : 20000u);
        }
    }
}


// ---------------------------------------------------------------------------------------------
// OPT.3: --perf-scenario=NAME, the CPU per frame of one play situation, for a sampler attached from outside
// (port/tools/perf-cpu.sh runs `sample` on the window). After the usual `load` phase it sets the scene up
// (untimed except where noted), prints `[eden-perf] scenario <name> pid=<pid> seconds=<s>`, then times
// --perf-seconds of frames and prints `[eden-perf] <name> {json}` (the phase columns + pass_mean_ms).
//   menu   the main menu, before any world exists (the world-less idle).
//   still  standing at --at.
//   walk   the 4 x 192-block square at 0.25 block/frame (15 b/s at 60 fps), looping.
//   fly    a straight 1.5 block/frame line (90 b/s at 60 fps, near the noclip cap) out along +x and back.
//   edit   one stone block built or broken every 4th frame (15 edits/s) in an 8 x 8 patch on dry ground.
//   lamps  midnight; 49 lamps (7 x 7, spacing 5) placed one every 4th frame, then the steady night. The
//          placement is its own line, `lamps-place`.
//   water  4 water sources on dry ground, then the flow spreading.
//   fire   a 10 x 10 wood slab, one corner lit, the fire spreading.
//   pause  standing at --at with the in-game menu open (PW.7's paused cost).
// Spot scenarios (edit, lamps, water, fire) stand 16 blocks south of the patch, 14 up, looking at it.

int groundY(int x, int z) {   // > 0: the top solid block; < 0: the top is a liquid at -y; 0: nothing
    for (int y = g_opt.height - 2; y > 0; --y) {
        const int b = eden_console_getblock(x, z, y);
        if (b > 0) return getLevel(b) > 0 ? -y : y;
    }
    return 0;
}

// The nearest n x n patch (corners + centre sampled) with dry, roughly level ground, spiralling out from (x, z).
bool drySpot(int x, int z, int n, int* ox, int* oz, int* oy) {
    for (int r = 0; r <= 64; r += 4)
        for (int dx = -r; dx <= r; dx += 4)
            for (int dz = -r; dz <= r; dz += 4) {
                if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                const int sx = x + dx, sz = z + dz;
                const int c = groundY(sx + n / 2, sz + n / 2);
                if (c <= 0 || c > g_opt.height - 20) continue;
                bool ok = true;
                for (int k = 0; k < 4 && ok; ++k) {
                    const int g = groundY(sx + (k & 1) * (n - 1), sz + (k >> 1) * (n - 1));
                    ok = g > 0 && std::abs(g - c) <= 3;
                }
                if (ok) { *ox = sx; *oz = sz; *oy = c; return true; }
            }
    return false;
}

// ---------------------------------------------------------------------------------------------
// RD.7e: --perf-scenario=horizon --horizon=near|far. The world opens with the horizon off and its window settles where
// the player was saved (or --at); then the horizon is turned on (`horizon-open`: generator fill plus the backfill of the
// world's saved columns), and then the eye jumps 1,100 blocks along +x, past either reach (`horizon-teleport`). Each
// runs until horizon::settled(). The budget is per frame, so the times are real only with --perf-paced.
bool horizon_fill(const char* phase, const Phase::Before& hold) {
    Phase ph;
    const double w0 = now_ms();
    int drawnAt = -1, nearAt = -1, completeAt = -1;
    double drawnMs = -1, nearMs = -1, completeMs = -1;
    int k = 0;
    for (; k < 100000; ++k) {
        ph.one(k, hold, w0);
        const double t = now_ms() - w0;
        if (drawnAt < 0 && horizon::drawn()) { drawnAt = k + 1; drawnMs = t; }
        if (completeAt < 0 && horizon::complete()) { completeAt = k + 1; completeMs = t; }
        if (nearAt < 0 && horizon::active()) {   // every patch within 256 blocks is built on the current land
            const std::vector<horizon::PatchInfo> v = horizon::patches();
            if (std::all_of(v.begin(), v.end(), [](const horizon::PatchInfo& p) { return p.dist > 256 || (p.built && !p.dirty); }))
                { nearAt = k + 1; nearMs = t; }
        }
        if (horizon::settled()) break;
    }
    ph.wallMs = now_ms() - w0;
    emit(phase, &ph, -1.0);
    const Vector pos = World::getWorld->player->pos;
    const int cx = (int)std::floor(pos.x / CHUNK_SIZE), cz = (int)std::floor(pos.z / CHUNK_SIZE);
    const int r = horizon::reach() / CHUNK_SIZE;
    long saved = 0;
    for (int z = -r; z < r; ++z)
        for (int x = -r; x < r; ++x) saved += World::getWorld->fm->hasSavedColumn(cx + x, cz + z);
    std::printf("[eden-perf] horizon-fill {\"of\":\"%s\",\"reach\":%d,\"saved_columns_in_reach\":%ld,\"settled\":%d,"
                "\"near256_frames\":%d,\"near256_ms\":%.0f,\"drawn_frames\":%d,\"drawn_ms\":%.0f,"
                "\"complete_frames\":%d,\"complete_ms\":%.0f,\"settled_frames\":%d,\"settled_ms\":%.0f}\n",
                phase, horizon::reach(), saved, horizon::settled() ? 1 : 0, nearAt, nearMs, drawnAt, drawnMs,
                completeAt, completeMs, k + 1, ph.wallMs);
    std::fflush(stdout);
    return horizon::settled();
}

int run_horizon_scenario() {
    const char* name = g_opt.world.empty() ? "perf-probe" : g_opt.world.c_str();
    const horizon::Mode want = horizon::g_mode;
    if (want == horizon::MODE_OFF) { std::fprintf(stderr, "[eden-perf] horizon needs --horizon=near|far\n"); return 2; }
    horizon::g_mode = horizon::MODE_OFF;
    if (!open_world(name, g_opt.height)) return 1;
    Player* pl = World::getWorld->player;
    if (g_opt.haveAt) eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    tick(g_opt.frames);
    float pose[3] = {pl->pos.x, pl->pos.y, pl->pos.z};
    const Phase::Before hold = [&](int) { eden_console_teleport(pose[0], pose[1], pose[2]); return false; };
    horizon::g_mode = want;
    if (!horizon_fill("horizon-open", hold)) return 1;
    pose[0] += 1100.0f;
    if (!horizon_fill("horizon-teleport", hold)) return 1;
    g_pass.on = false;
    if (!g_opt.headless) SDL_GL_SetSwapInterval(1);
    return quit_to_menu() ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------
// OPT.4: load time, worst-frame causes, allocation churn.
//   load   the same world opened three times in one process (cold = created, then two warm reloads), every frame of
//          menu -> first settled PLAY frames kept: when the load thread finished, when PLAY began, how long the
//          window kept meshing, and the worst frames of the whole load with their cause.
//   tour   one play session in tagged segments (first frames, still, walk, teleport back, fly, teleport to a spot,
//          edits, HUD Save), every frame kept, then the worst 1 % with the pass that owns each spike.
// `[eden-perf] worst {...}` is one frame; `worst-causes` counts them by cause and by segment. EDEN_PERF_ALLOC=1 adds the
// main-thread malloc counts per frame (and per segment) from libmalloc's hook (see alloc_enable()).

void print_worst(const std::vector<Rec>& all, const char* what) {
    std::vector<const Rec*> v;
    for (const Rec& r : all) v.push_back(&r);
    std::sort(v.begin(), v.end(), [](const Rec* a, const Rec* b) { return a->ms > b->ms; });
    const size_t cap = std::getenv("EDEN_PERF_WORST") ? (size_t)atoi(std::getenv("EDEN_PERF_WORST")) : 60;   // table length (default: worst 1 %, 10..60)
    const size_t n = std::min<size_t>(v.size(), std::getenv("EDEN_PERF_WORST") ? cap : std::min<size_t>(cap, std::max<size_t>(10, v.size() / 100)));
    std::map<std::string, int> byCause, byTag;
    for (size_t i = 0; i < n; ++i) {
        const Rec& r = *v[i];
        std::printf("[eden-perf] worst {\"of\":\"%s\",\"rank\":%d,\"tag\":\"%s\",\"k\":%d,\"ms\":%.2f,\"cause\":\"%s\",\"mesh\":%.2f,\"stream\":%.2f,"
                    "\"light\":%.2f,\"dynamics\":%.2f,\"update\":%.2f,\"render\":%.2f,\"present\":%.2f,\"rebuilds\":%ld,\"allocs\":%ld,\"alloc_kb\":%ld,"
                    "\"render_top\":\"%s\",\"render_top_ms\":%.2f}\n",
                    what, (int)i + 1, r.tag, r.k, r.ms, r.cause(), r.mesh, r.stream, r.light, r.dyn, r.upd, r.rend, r.pres, r.rebuilds,
                    r.allocs, r.allocKB, kEdenPassNames[r.renderTop], r.renderTopMs);
        ++byCause[r.cause()]; ++byTag[r.tag];
    }
    std::string c = "{", t = "{";
    for (auto& kv : byCause) { c += (c.size() > 1 ? "," : "") + std::string("\"") + kv.first + "\":" + std::to_string(kv.second); }
    for (auto& kv : byTag) { t += (t.size() > 1 ? "," : "") + std::string("\"") + kv.first + "\":" + std::to_string(kv.second); }
    std::printf("[eden-perf] worst-causes {\"of\":\"%s\",\"frames\":%d,\"worst\":%d,\"threshold_ms\":%.2f,\"by_cause\":%s},\"by_tag\":%s}}\n",
                what, (int)all.size(), (int)n, n ? v[n - 1]->ms : 0.0, c.c_str(), t.c_str());
    std::fflush(stdout);
}

struct LoadRun { double toThreadDone = -1, toPlay = -1, settleMs = -1; int frames = 0, settleFrames = 0; };

// menu_play -> PLAY -> until the window stops meshing (120 frames with no chunk rebuilt, at most 1,500 frames after PLAY),
// the way open_world does it, but every frame timed and tagged: load-thread (menu up, thread running), finish (thread
// done, main thread's tail), play (first PLAY frames: the window meshes).
bool timed_open(const char* name, int height, const char* phaseName, std::vector<Rec>& all, LoadRun& lr) {
    int idx = -1;
    const int count = eden_menu_world_count();
    for (int i = 0; i < count; ++i)
        if (std::strcmp(eden_menu_world_name(i), name) == 0) { idx = i; break; }
    eden_menu_set_pending_world_type(0);
    eden_menu_set_pending_world_height(height);
    eden_menu_set_pending_generator(nullptr);
    if (idx < 0) {
        std::snprintf(eden_menu_name_buffer(), 128, "%s", name);
        idx = eden_menu_create_world();
        if (idx < 0) { std::fprintf(stderr, "[eden-perf] create_world failed\n"); return false; }
    }
    eden_menu_select(idx);
    Phase ph;
    ph.sink = &all;
    ph.tag = "load-thread";
    const double t0 = now_ms();
    if (eden_menu_play() != 1) { std::fprintf(stderr, "[eden-perf] menu_play refused\n"); return false; }
    const int cap = 60000;
    bool played = false, seenLive = false;
    int quiet = 0, lastBusy = 0, playFrame = 0;
    double lastBusyT = 0.0;
    for (int k = 0; k < cap; ++k) {
        const long rb0 = g_f3.mesh_ne_n + g_f3.mesh_e_n;
        ph.one(k, nullptr, t0);   // no teleport: the world loads where the player was saved (a move would mesh the window again)
        ++lr.frames;
        // The thread stores doneLoading=2 and the main thread joins and resets it inside the same World::update, so
        // a poll between ticks never sees 2: the first frame after which the thread is joined is an upper bound.
        if (World::getWorld->loadThreadLive) seenLive = true;
        if (lr.toThreadDone < 0 && seenLive && !World::getWorld->loadThreadLive) {
            lr.toThreadDone = now_ms() - t0;
            if (!played) ph.tag = "finish";
        }
        if (!played && World::getWorld->game_mode == GAME_MODE_PLAY) {
            played = true;
            lr.toPlay = now_ms() - t0;
            playFrame = k;
            ph.tag = "play";
        }
        if (played) {
            if (mesh_busy(rb0)) { quiet = 0; lastBusy = k; lastBusyT = now_ms() - t0; } else ++quiet;
            if (quiet >= 120 || k - playFrame > 1500) break;
        }
    }
    if (!played) { std::fprintf(stderr, "[eden-perf] never reached PLAY\n"); return false; }
    lr.settleMs = lastBusyT - lr.toPlay;
    lr.settleFrames = lastBusy - playFrame;
    emit(phaseName, &ph, lr.toPlay);
    std::printf("[eden-perf] loadtimes {\"run\":\"%s\",\"menu_play_to_thread_done_ms\":%.1f,\"menu_play_to_play_ms\":%.1f,"
                "\"play_to_mesh_settled_ms\":%.1f,\"play_to_mesh_settled_frames\":%d,\"frames_total\":%d}\n",
                phaseName, lr.toThreadDone, lr.toPlay, std::max(0.0, lr.settleMs), lr.settleFrames, lr.frames);
    std::fflush(stdout);
    return true;
}

int run_load_scenario() {
    const char* name = g_opt.world.empty() ? "perf-probe" : g_opt.world.c_str();
    const int settle = g_opt.frames;
    std::printf("[eden-perf] boot {\"sdl_ticks_at_start_ms\":%llu}\n", (unsigned long long)SDL_GetTicks());
    std::vector<Rec> all;
    // EDEN_PERF_LOADS=N loads (default 3: one cold, two warm); more is for a sampler attached from outside.
    const int loads = std::getenv("EDEN_PERF_LOADS") ? std::max(1, atoi(std::getenv("EDEN_PERF_LOADS"))) : 3;
    for (int i = 0; i < loads; ++i) {
        char nm[32];
        std::snprintf(nm, sizeof nm, i == 0 ? "load-cold" : "load-warm%d", i);
        LoadRun lr;
        if (!timed_open(name, g_opt.height, nm, all, lr)) return 1;
        tick(60);
        const double q0 = now_ms();
        if (!quit_to_menu()) return 1;
        std::printf("[eden-perf] quit {\"run\":\"%s\",\"quit_to_menu_ms\":%.1f}\n", nm, now_ms() - q0);
        tick(settle / 4);
        emit("menu-after", nullptr, -1.0);
    }
    print_worst(all, "load");
    g_pass.on = false;
    return 0;
}

// ---------------------------------------------------------------------------------------------
// BLD.9: --perf-scenario=build, the building tools' and the map's budgets on a device. Give it a COPY of a world
// (--world=NAME): it pastes into it and undoes, and deletes its map.cache. It stands where the player was saved
// (or --at). Per box of 32^3 and 64^3: the cost of update() and of drawing the buttons (`bld-us`), then frames with the
// box, the copy's frame, the preview, the placing and the undoing. Then the map at 1, 1/4 and 1/16 point a block,
// built from nothing and again from its cache.
int run_build_scenario() {
    using namespace BuildTools;
    if (g_opt.world.empty()) { std::fprintf(stderr, "[eden-perf] build needs --world=NAME (a copy)\n"); return 2; }
    bool found = false;
    std::string want = g_opt.world;
    std::replace(want.begin(), want.end(), '_', ' ');
    for (int i = 0; i < eden_menu_world_count(); ++i)
        found = found || g_opt.world == eden_menu_world_name(i) || want == eden_menu_world_name(i);
    if (!found) {   // open_world would make a new one
        for (int i = 0; i < eden_menu_world_count(); ++i) std::printf("[eden-perf] world \"%s\"\n", eden_menu_world_name(i));
        std::fprintf(stderr, "[eden-perf] no world of that name\n");
        return 1;
    }
    g_autosave_seconds = 0;
    const int settle = g_opt.frames;
    if (!open_world(g_opt.world.c_str(), g_opt.height)) return 1;
    Player* pl = World::getWorld->player;
    if (g_opt.haveAt) eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    tick(settle);
    const float at[3] = {pl->pos.x, pl->pos.y, pl->pos.z};
    const auto stand = [&] {
        eden_console_teleport(at[0], at[1], at[2]);
        pl->yaw = 90.0f; pl->pitch = -20.0f;
    };
    const Phase::Before hold = [&](int) { stand(); return false; };
    const auto frames = [&](const std::string& name, int n) { Phase ph; ph.timed(n, hold); emit(name.c_str(), &ph, -1.0); };
    const auto action = [&](const std::string& name, int a) {   // the press, and the frame that does it
        Phase ph;
        ph.timed(1, [&](int) { stand(); press(a); return true; });
        emit(name.c_str(), &ph, -1.0);
    };
    const auto costs = [&](const std::string& name) {
        std::vector<double> up, draw;
        for (int i = 0; i < 100; ++i) {
            tick(1);
            double t = now_ms(); update(0.0f); up.push_back(1000.0 * (now_ms() - t));
            t = now_ms(); render(); draw.push_back(1000.0 * (now_ms() - t));
        }
        std::printf("[eden-perf] bld-us {\"of\":\"%s\"%s%s}\n", name.c_str(), dist("update_us", up).c_str(), dist("buttons_us", draw).c_str());
    };
    frames("bld-off", settle);
    set_setting_by_key("build_tools", 1);
    tick(3);
    enter();
    tick(30);
    if (!active()) { std::fprintf(stderr, "[eden-perf] Select mode did not open\n"); return 1; }
    frames("bld-select", settle);
    costs("select");
    for (int n : {32, 64}) {
        const std::string tag = std::to_string(n);
        const int x = (int)at[0] - n / 2, z = (int)at[2] + 4, y = std::max(0, std::min((int)at[1] - 8, g_opt.height - n));
        for (int c = 0; c < 2; ++c) {
            pl->pos = MakeVector(x + c * (n - 1) + 0.5f, y + c * (n - 1) + pl->boxheight / 2, z + c * (n - 1) + 0.5f);
            press(HERE);
        }
        stand();
        tick(30);
        const Region::Box b = box();
        std::printf("[eden-perf] bld-box {\"asked\":%d,\"got\":[%d,%d,%d],\"at\":[%d,%d,%d]}\n", n, b.nx, b.ny, b.nz, b.x, b.y, b.z);
        frames("bld-box-" + tag, settle);
        costs("box-" + tag);
        action("bld-copy-" + tag, COPY);
        if (!pasting()) { std::printf("[eden-perf] bld-skip {\"size\":%d,\"why\":\"no copy (over the cap?)\"}\n", n); continue; }
        frames("bld-ghost-" + tag, settle);
        costs("ghost-" + tag);
        press(PLACE);
        tick(5);
        action("bld-place-" + tag, PLACE);
        frames("bld-after-place-" + tag, 120);
        std::printf("[eden-perf] bld-undo-bytes {\"size\":%d,\"bytes\":%d}\n", n, (int)RegionUndo::bytes());
        action("bld-undo-" + tag, UNDO);
        frames("bld-after-undo-" + tag, 120);
        if (pasting()) press(DONE);
        tick(5);
    }
    leave();
    tick(30);
    static const struct { const char* name; float scale; } kZoom[] = {{"near", 1.0f}, {"mid", 0.25f}, {"far", 1.0f / 16}};
    for (int pass = 0; pass < 2; ++pass)
        for (const auto& zoom : kZoom) {
            const std::string name = std::string(pass ? "map-cached-" : "map-fresh-") + zoom.name;
            if (!pass) {   // from nothing: the file is held open while the map is, so delete it in between
                MapScreen::open();
                const std::string cache = MapTiles::cachePath();
                MapScreen::close();
                eden_fs_remove(cache);
                tick(5);
            }
            MapScreen::open();
            tick(1);
            if (!MapScreen::isOpen()) { std::fprintf(stderr, "[eden-perf] the map did not open\n"); return 1; }
            MapScreen::lookAt(at[0], at[2], zoom.scale);
            Phase ph;
            const double w0 = now_ms();
            int k = 0;
            for (; k < 6000 && !(k > 1 && MapScreen::view().ready); ++k) ph.one(k, nullptr, w0);
            ph.wallMs = now_ms() - w0;
            const MapTiles::Stats st = MapTiles::stats();
            emit(name.c_str(), &ph, -1.0);
            std::printf("[eden-perf] map {\"of\":\"%s\",\"ready\":%d,\"frames\":%d,\"ms\":%.0f,\"built\":%d,\"cached\":%d,\"columns\":%d,\"held\":%d}\n",
                        name.c_str(), MapScreen::view().ready ? 1 : 0, k, ph.wallMs, st.built, st.fromCache, st.columns, st.held);
            MapScreen::close();
            tick(30);
            emit((name + "-closed").c_str(), nullptr, -1.0);
        }
    set_setting_by_key("build_tools", 0);
    g_pass.on = false;
    if (!g_opt.headless) SDL_GL_SetSwapInterval(1);
    return quit_to_menu() ? 0 : 1;
}

int run_tour_scenario() {
    const char* name = g_opt.world.empty() ? "perf-probe" : g_opt.world.c_str();
    const int settle = g_opt.frames;
    std::vector<Rec> all;
    const double o0 = now_ms();
    if (!open_world(name, g_opt.height)) return 1;
    const double openMs = now_ms() - o0;
    auto seg = [&](const char* tag, int n, const Phase::Before& b) {
        Phase p;
        p.sink = &all;
        p.tag = tag;
        p.timed(n, b);
        emit(tag, &p, -1.0);
    };
    Player* pl = World::getWorld->player;
    float pose[5] = {g_opt.at[0], g_opt.at[1], g_opt.at[2], 45.0f, -10.0f};
    auto hold = [&] {
        eden_console_teleport(pose[0], pose[1], pose[2]);
        pl->yaw = pose[3]; pl->pitch = pose[4];
    };
    seg("play-settle", settle, nullptr);   // where the world saved the player: the first frames after PLAY
    std::printf("[eden-perf] open {\"open_world_ms\":%.1f}\n", openMs);
    seg("teleport-centre", 300, [&](int) { hold(); return false; });   // a move of ~1,400 blocks to --at: the window re-streams
    seg("still", 300, [&](int) { hold(); return false; });
    seg("walk", 900, [&](int k) {   // 15 b/s square: crosses a chunk-column edge every ~1 s
        const float m = std::fmod(0.25f * (float)k, 768.0f);
        const int leg = (int)(m / 192.0f);
        const float t = m - 192.0f * (float)leg;
        const float xs[4] = {t, 192.0f, 192.0f - t, 0.0f}, zs[4] = {0.0f, t, 192.0f, 192.0f - t};
        eden_console_teleport(g_opt.at[0] + xs[leg], g_opt.at[1], g_opt.at[2] + zs[leg]);
        return false;
    });
    seg("teleport-back", 300, [&](int) { hold(); return false; });
    seg("fly", 600, [&](int k) {   // 90 b/s along +x
        eden_console_teleport(g_opt.at[0] + 1.5f * (float)k, g_opt.at[1], g_opt.at[2]);
        return false;
    });
    int sx = 0, sz = 0, sy = 0;
    eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    tick(settle);   // untimed: the window comes back before the spot is searched
    if (!drySpot((int)g_opt.at[0], (int)g_opt.at[2], 10, &sx, &sz, &sy)) { std::fprintf(stderr, "[eden-perf] no dry patch near --at\n"); return 1; }
    pose[0] = sx + 5.5f; pose[1] = sy + 14.0f; pose[2] = sz - 16 + 0.5f; pose[3] = 90.0f; pose[4] = -35.0f;
    seg("teleport-spot", 300, [&](int) { hold(); return false; });
    seg("edit", 240, [&](int k) {   // a block built or broken every 4th frame
        hold();
        if (k % 4) return false;
        const int e = (k / 4) % 128, c = e % 64;
        const int x = sx + 1 + c % 8, z = sz + 1 + c / 8, y = std::abs(groundY(x, z));
        if (e < 64) eden_debug_build_block(x, z, y + 1, TYPE_STONE);
        else eden_debug_light_edit(1, x, z, y, 0);
        return true;
    });
    ensure_hud_menu_open();
    eden_tap_hud_button_begin(3);
    seg("save", 132, [&](int k) { if (k == 6) eden_tap_hud_button_end(3); return false; });
    print_worst(all, "tour");
    g_pass.on = false;
    if (!g_opt.headless) SDL_GL_SetSwapInterval(1);
    return quit_to_menu() ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------
// EFF.2: --perf-scenario=busy, a built site holding what the default map has none of, so every object pass has
// work: a stone platform 64 x 64 over --at with rows of signs, doors and portals in every paint colour, golden
// cubes, flowers, 1/4-block hosts, and creatures walking on it; the camera looks down the rows from the near edge.
// `busy` stands still, `busy-edit` builds and breaks a block on it 15 times a second. EDEN_PERF_BUSY=<kinds> builds
// only those kinds (signs,doors,portals,golden,flowers,small,creatures; `none` = the bare platform), for attribution.
constexpr int kBusySide = 64, kBusyY = 44;

bool busy_has(const char* kind) {
    const char* e = std::getenv("EDEN_PERF_BUSY");
    return !e || !*e || std::strstr(e, kind) != nullptr;
}

void build_busy_site(int x0, int z0) {
    Terrain* t = World::getWorld->terrain;
    const int G = kBusyY;
    for (int x = x0; x < x0 + kBusySide; ++x)
        for (int z = z0; z < z0 + kBusySide; ++z) {
            for (int y = g_opt.height - 1; y > G; --y)
                if (t->getLand(x, z, y) != TYPE_NONE) eden_console_setblock(x, z, y, TYPE_NONE);
            eden_console_setblock(x, z, G, TYPE_STONE);
        }
    tick(4);
    auto paint = [](int x, int z, int y, int n) { eden_debug_light_edit(2, x, z, y, 1 + n % 53); };
    auto object = [&](int x, int z, int type, int n) {
        eden_debug_build_block(x, z, G + 1, type);
        if (n % 9 == 0) return;   // some unpainted
        paint(x, z, G + 1, n);
        if (type != TYPE_GOLDEN_CUBE) paint(x, z, G + 2, n);
    };
    int n = 0;
    if (busy_has("signs"))
        for (int row = 0; row < 4; ++row)
            for (int i = 0; i < 31; ++i) {
                const int x = x0 + 1 + 2 * i, z = z0 + 2 + 2 * row;
                eden_console_setblock(x, z, G + 1, TYPE_STONE);
                SignTool::use(x, z, G + 1, 0, 1, 0, 180.0f);
                char text[32];
                std::snprintf(text, sizeof text, "Sign number %d", n++);
                SignTool::answer(0, text);
                if (GLDialog::active()) GLDialog::dismiss();
            }
    n = 0;
    if (busy_has("doors"))
        for (int row = 0; row < 8; ++row)
            for (int i = 0; i < 31; ++i) object(x0 + 1 + 2 * i, z0 + 11 + 3 * row, TYPE_DOOR_TOP, n++);
    n = 0;
    if (busy_has("portals"))
        for (int row = 0; row < 2; ++row)
            for (int i = 0; i < 31; ++i) object(x0 + 1 + 2 * i, z0 + 36 + 3 * row, TYPE_PORTAL_TOP, n++);
    n = 0;
    if (busy_has("golden"))
        for (int row = 0; row < 4; ++row)
            for (int i = 0; i < 31; ++i) object(x0 + 1 + 2 * i, z0 + 42 + 2 * row, TYPE_GOLDEN_CUBE, n++);
    if (busy_has("flowers"))
        for (int z = z0 + 50; z < z0 + 58; ++z)
            for (int x = x0; x < x0 + kBusySide; ++x) eden_console_setblock(x, z, G + 1, TYPE_FLOWER);
    std::string why;
    if (busy_has("small"))
        for (int z = z0 + 58; z < z0 + 63; ++z)
            for (int x = x0; x < x0 + kBusySide; ++x)
                for (int k = 0; k < 64; k += 5)
                    t->setCell(x, z, G + 1, 4, k / 16, k / 4 % 4, k % 4, TYPE_STONE, 0, &why);
}

// The counts the meshed site really holds, so a refused build can't pass for a cheap one.
void report_busy_site(int x0, int z0, int creatures) {
    Terrain* t = World::getWorld->terrain;
    int doors = 0, portals = 0, golden = 0, flowers = 0;
    for (int cx = x0 / CHUNK_SIZE; cx <= (x0 + kBusySide - 1) / CHUNK_SIZE; ++cx)
        for (int cz = z0 / CHUNK_SIZE; cz <= (z0 + kBusySide - 1) / CHUNK_SIZE; ++cz)
            for (int cy = 0; cy < CHUNKS_PER_COLUMN; ++cy) {
                const TerrainChunk* c = t->chunkTable[threeToOne(cx, cy, cz)];
                for (int i = 0; c && i < c->num_objects; ++i) {
                    const int type = c->objects[i].type;
                    doors += type == TYPE_DOOR_TOP;
                    portals += type == TYPE_PORTAL_TOP;
                    golden += type == TYPE_GOLDEN_CUBE;
                    flowers += type == TYPE_FLOWER;
                }
            }
    std::printf("[eden-perf] busy-site {\"doors\":%d,\"portals\":%d,\"golden\":%d,\"flowers\":%d,\"creatures\":%d}\n",
                doors, portals, golden, flowers, creatures);
}

int run_busy_scenario() {
    const char* name = g_opt.world.empty() ? "perf-busy" : g_opt.world.c_str();
    const int settle = g_opt.frames;
    if (!open_world(name, g_opt.height)) return 1;
    Player* pl = World::getWorld->player;
    const int x0 = (int)g_opt.at[0] - kBusySide / 2, z0 = (int)g_opt.at[2] - kBusySide / 2;
    float pose[5] = {x0 + kBusySide / 2 + 0.5f, kBusyY + 14.0f, z0 - 8 + 0.5f, 90.0f, -28.0f};
    auto hold = [&] {
        eden_console_teleport(pose[0], pose[1], pose[2]);
        pl->yaw = pose[3]; pl->pitch = pose[4];
    };
    for (int k = 0; k < settle; ++k) { hold(); tick(1); }
    World::getWorld->hud->goldencubes = 999;   // the player's supply is 10; a world built over time holds more
    build_busy_site(x0, z0);
    int creatures = 0;
    if (busy_has("creatures"))
        for (int i = 0; i < 100; ++i)
            creatures += SpawnCreatureAt(i % NUM_CREATURES, MakeVector(x0 + 4.5f + 6 * (i % 10), kBusyY + 2.5f, z0 + 4.5f + 6 * (i / 10)));
    for (int k = 0; k < settle * 2; ++k) { hold(); tick(1); }
    report_busy_site(x0, z0, creatures);
    Phase still;
    std::printf("[eden-perf] scenario busy pid=%d seconds=%.1f\n", (int)getpid(), g_opt.perfSeconds);
    std::fflush(stdout);
    still.timedFor(g_opt.perfSeconds, [&](int) { hold(); return false; });
    emit("busy", &still, -1.0);
    Phase edit;
    edit.timedFor(g_opt.perfSeconds, [&](int k) {   // on the sign rows' free lanes, so no object is broken
        hold();
        if (k % 4) return false;
        const int e = (k / 4) % 32, x = x0 + 24 + e % 16, z = z0 + 9;
        if (e < 16) eden_debug_build_block(x, z, kBusyY + 1, TYPE_STONE);
        else eden_debug_light_edit(1, x, z, kBusyY + 1, 0);
        return true;
    });
    emit("busy-edit", &edit, -1.0);
    g_pass.on = false;
    if (!g_opt.headless) SDL_GL_SetSwapInterval(1);
    return quit_to_menu() ? 0 : 1;
}

// EFF.2: --perf-scenario=peers, an offline multiplayer session on the default map (--mp-replay's kind: a session
// world with no socket), timed alone (`peers-none`) and then with 16 peers walking in front of the camera (`peers`).
int run_peers_scenario() {
    MpWorld::beginSession("replay", 0, "Perf");
    MpWorld::setSpawn(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    if (!MpWorld::openSession()) { std::fprintf(stderr, "[eden-perf] openSession refused\n"); return 1; }
    if (!tick_until([] { return game_mode() == 1; }, 60000, "the session world to load")) return 1;
    Player* pl = World::getWorld->player;
    eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    tick(g_opt.frames);
    int sx = 0, sz = 0, sy = 0;
    if (!drySpot((int)g_opt.at[0], (int)g_opt.at[2], 10, &sx, &sz, &sy)) { std::fprintf(stderr, "[eden-perf] no dry patch near --at\n"); return 1; }
    const float pose[3] = {sx + 5.5f, sy + 8.0f, sz - 12 + 0.5f};
    auto hold = [&] {
        eden_console_teleport(pose[0], pose[1], pose[2]);
        pl->yaw = 90.0f; pl->pitch = -25.0f;
    };
    for (int k = 0; k < g_opt.frames; ++k) { hold(); tick(1); }
    Phase alone;
    alone.timedFor(g_opt.perfSeconds, [&](int) { hold(); return false; });
    emit("peers-none", &alone, -1.0);
    const double t0 = now_ms();
    auto walk = [&](int) {
        hold();
        const double s = (now_ms() - t0) / 1000.0;
        for (int i = 0; i < 16; ++i) {   // each on a 2-block circle, 4 a row
            char who[16];
            std::snprintf(who, sizeof who, "peer%d", i);
            const double a = s + i, v[6] = {sx - 1.0 + 4 * (i % 4) + 2 * std::cos(a), sy + 1.0, sz + 4.0 * (i / 4) + 2 * std::sin(a),
                                            -2 * std::sin(a), 0.0, 2 * std::cos(a)};
            MpWorld::peerSeen(who, i % 11, 2, v);
        }
        return false;
    };
    for (int k = 0; k < g_opt.frames; ++k) { walk(k); tick(1); }
    std::printf("[eden-perf] peer-count {\"count\":%d}\n", MpWorld::peerCount());
    Phase with;
    with.timedFor(g_opt.perfSeconds, walk);
    emit("peers", &with, -1.0);
    g_pass.on = false;
    if (!g_opt.headless) SDL_GL_SetSwapInterval(1);
    return quit_to_menu() ? 0 : 1;
}

int run_perf_scenario() {
    if (!g_opt.haveAt && g_opt.perfScenario != "horizon" && g_opt.perfScenario != "build") { g_opt.at[0] = 65536.5f; g_opt.at[1] = 60.0f; g_opt.at[2] = 65536.5f; }
    const std::string sc = g_opt.perfScenario;
    static const char* const kKnown[] = {"menu", "still", "walk", "fly", "edit", "lamps", "water", "fire", "pause", "load", "tour", "horizon", "busy", "peers", "build"};
    alloc_enable();
    if (std::find_if(std::begin(kKnown), std::end(kKnown), [&](const char* k) { return sc == k; }) == std::end(kKnown)) {
        std::fprintf(stderr, "[eden-perf] unknown --perf-scenario=%s\n", sc.c_str());
        return 2;
    }
    const double secs = g_opt.perfSeconds;
    const int settle = g_opt.frames;
    std::printf("[eden-perf] run {\"scenario\":\"%s\",\"paced\":%d,\"radius\":%d,\"height\":%d,\"seconds\":%.1f,\"headless\":%d,\"renderer\":\"%s\"}\n",
                sc.c_str(), g_opt.perfPaced ? 1 : 0, T_RADIUS, g_opt.height, secs, g_opt.headless ? 1 : 0,
                g_opt.headless ? "null" : R::driverString(R::DS_RENDERER));
    if (!g_opt.headless) SDL_GL_SetSwapInterval(0);
    auto begin = [&](const char* name) {
        std::printf("[eden-perf] scenario %s pid=%d seconds=%.1f\n", name, (int)getpid(), secs);
        std::fflush(stdout);
    };
    tick(settle / 4);
    g_pass.on = true;
    if (sc == "load") return run_load_scenario();
    if (sc == "tour") return run_tour_scenario();
    if (sc == "horizon") return run_horizon_scenario();
    if (sc == "build") return run_build_scenario();
    if (sc == "busy") return run_busy_scenario();
    if (sc == "peers") return run_peers_scenario();
    if (sc == "menu") {
        Phase m;
        begin("menu");
        m.timedFor(secs, nullptr);
        emit("menu", &m, -1.0);
        return 0;
    }
    const char* name = g_opt.world.empty() ? "perf-probe" : g_opt.world.c_str();
    const double o0 = now_ms();
    if (!open_world(name, g_opt.height)) return 1;
    const double openMs = now_ms() - o0;
    Phase load;
    eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    load.timed(settle, nullptr);
    emit("load", &load, openMs);

    Player* pl = World::getWorld->player;
    float pose[5] = {g_opt.at[0], g_opt.at[1], g_opt.at[2], 45.0f, -10.0f};
    auto hold = [&] {
        eden_console_teleport(pose[0], pose[1], pose[2]);
        pl->yaw = pose[3]; pl->pitch = pose[4];
    };
    int sx = 0, sz = 0, sy = 0;
    const bool spot = sc == "edit" || sc == "lamps" || sc == "water" || sc == "fire";
    if (spot) {
        if (!drySpot((int)g_opt.at[0], (int)g_opt.at[2], sc == "lamps" ? 31 : 10, &sx, &sz, &sy)) {
            std::fprintf(stderr, "[eden-perf] no dry patch near --at\n");
            return 1;
        }
        const int half = sc == "lamps" ? 15 : 5;
        pose[0] = sx + half + 0.5f; pose[1] = sy + 14.0f; pose[2] = sz - 16 + 0.5f; pose[3] = 90.0f; pose[4] = -35.0f;
        for (int k = 0; k < settle; ++k) { hold(); tick(1); }
        std::printf("[eden-perf] spot {\"x\":%d,\"z\":%d,\"y\":%d}\n", sx, sz, sy);
    }
    Phase ph;
    Phase::Before step = [&](int) { hold(); return false; };
    if (sc == "pause") {
        ensure_hud_menu_open();
        tick(30);
    } else if (sc == "walk" || sc == "fly") {
        // Positions are a function of the frame index, so a wall-time phase can run any number of frames.
        const bool fly = sc == "fly";
        step = [&, fly](int k) {
            const float d = (fly ? 1.5f : 0.25f) * (float)k;
            float x = g_opt.at[0], z = g_opt.at[2];
            if (fly) {   // out 1,080 blocks along +x and back (the map is 2,880 wide around the centre)
                const float m = std::fmod(d, 2160.0f);
                x += m < 1080.0f ? m : 2160.0f - m;
            } else {
                const float m = std::fmod(d, 768.0f);
                const int leg = (int)(m / 192.0f);
                const float t = m - 192.0f * (float)leg;
                const float xs[4] = {t, 192.0f, 192.0f - t, 0.0f}, zs[4] = {0.0f, t, 192.0f, 192.0f - t};
                x += xs[leg]; z += zs[leg];
            }
            eden_console_teleport(x, g_opt.at[1], z);
            return false;
        };
    } else if (sc == "edit") {
        step = [&](int k) {
            hold();
            if (k % 4) return false;
            const int e = (k / 4) % 128, c = e % 64;
            const int x = sx + 1 + c % 8, z = sz + 1 + c / 8, y = std::abs(groundY(x, z));
            if (e < 64) eden_debug_build_block(x, z, y + 1, TYPE_STONE);   // first pass builds a layer
            else eden_debug_light_edit(1, x, z, y, 0);                      // second pass breaks it
            return true;
        };
    } else if (sc == "lamps") {
        SkyCycle::setTime(0.0);
        Phase place;
        place.timed(49 * 4, [&](int k) {
            hold();
            if (k % 4) return false;
            const int i = k / 4, x = sx + (i % 7) * 5, z = sz + (i / 7) * 5;
            eden_debug_light_edit(0, x, z, std::abs(groundY(x, z)) + 1, 0);
            return true;
        });
        emit("lamps-place", &place, -1.0);
        for (int k = 0; k < settle; ++k) { hold(); tick(1); }
    } else if (sc == "water") {
        for (int i = 0; i < 4; ++i) {
            const int x = sx + 2 + (i & 1) * 5, z = sz + 2 + (i >> 1) * 5;
            eden_debug_build_block(x, z, std::abs(groundY(x, z)) + 1, TYPE_WATER);
        }
    } else if (sc == "fire") {
        for (int i = 0; i < 100; ++i) {
            const int x = sx + i % 10, z = sz + i / 10;
            eden_debug_build_block(x, z, std::abs(groundY(x, z)) + 1, TYPE_WOOD);
        }
        for (int k = 0; k < 60; ++k) { hold(); tick(1); }
        World::getWorld->terrain->burnBlock(sx, sz, std::abs(groundY(sx, sz)), false);
    }
    // What the simulation did during the timed phase, so a quiet profile can't hide a scene that never ran:
    // liquid cells in a 30 x 30 box around the patch (water), burning blocks (fire).
    auto sim = [&](const char* when) {
        if (!spot) return;
        int wet = 0;
        for (int x = sx - 10; x < sx + 20; ++x)
            for (int z = sz - 10; z < sz + 20; ++z)
                for (int y = std::max(1, sy - 10); y < std::min(g_opt.height - 1, sy + 4); ++y)
                    if (getLevel(eden_console_getblock(x, z, y)) > 0) ++wet;
        std::printf("[eden-perf] sim {\"when\":\"%s\",\"liquid_cells\":%d,\"burning\":%d}\n", when, wet,
                    World::getWorld->terrain->nburn);
    };
    sim("before");
    begin(sc.c_str());
    ph.timedFor(secs, step);
    emit(sc.c_str(), &ph, -1.0);
    sim("after");
    g_pass.on = false;
    if (!g_opt.headless) SDL_GL_SetSwapInterval(1);
    return quit_to_menu() ? 0 : 1;
}

}  // namespace

int run_perf_probe() {
    if (!g_opt.perfScenario.empty()) return run_perf_scenario();
    // Without --at: --pass-probe's `home` pose (the bundled map's centre, 43 blocks above a lake). The generic
    // harness default (1440,40,1440) is off the map and clamps to its corner, where a walk streams nothing.
    if (!g_opt.haveAt) { g_opt.at[0] = 65536.5f; g_opt.at[1] = 60.0f; g_opt.at[2] = 65536.5f; }
    const char* name = g_opt.world.empty() ? "perf-probe" : g_opt.world.c_str();
    const int settle = g_opt.frames;
    const double t0 = now_ms();

    tick(settle / 4);
    {
        int dw = 0, dh = 0;
        if (!g_opt.headless) eden_gl_context_get_drawable_size(&dw, &dh);
        std::printf("[eden-perf] run {\"paced\":%d,\"radius\":%d,\"height\":%d,\"at\":[%.1f,%.1f,%.1f],\"frames\":%d,\"headless\":%d,"
                    "\"drawable\":[%d,%d],\"render_scale_pct\":%d,\"device_class\":%d,\"renderer\":\"%s\",\"boot_to_menu_ms\":%.0f}\n",
                    g_opt.perfPaced ? 1 : 0, T_RADIUS, g_opt.height, g_opt.at[0], g_opt.at[1], g_opt.at[2], settle, g_opt.headless ? 1 : 0,
                    dw, dh, eden_get_render_scale_pct(), eden_device_class(),
                    g_opt.headless ? "null" : R::driverString(R::DS_RENDERER), now_ms() - t0);
    }
    emit("menu", nullptr, -1.0);

    if (!g_opt.headless) SDL_GL_SetSwapInterval(0);
    g_pass.on = true;

    const double o0 = now_ms();
    if (!open_world(name, g_opt.height)) return 1;
    const double openMs = now_ms() - o0;
    Phase load;
    eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]);
    load.timed(settle, nullptr);
    emit("load", &load, openMs);

    Phase idle;
    idle.timed(settle, [](int) { eden_console_teleport(g_opt.at[0], g_opt.at[1], g_opt.at[2]); return false; });
    emit("idle", &idle, -1.0);

    // The square: +x, +z, -x, -z, 192 blocks each (12 chunks: more than the radius-4 window's 9 x 16 width,
    // so even the smallest window turns over completely on every leg).
    static const float kLeg[4][2] = {{192, 0}, {0, 192}, {-192, 0}, {0, -192}};
    const float step = 0.25f;
    std::vector<std::array<float, 2>> path;
    {
        float x = g_opt.at[0], z = g_opt.at[2];
        for (const auto& l : kLeg) {
            const int n = (int)std::ceil(std::sqrt(l[0] * l[0] + l[1] * l[1]) / step);
            for (int k = 1; k <= n; ++k) path.push_back({x + l[0] * k / n, z + l[1] * k / n});
            x += l[0]; z += l[1];
        }
    }
    Phase walk;
    walk.timed((int)path.size(), [&path](int k) { eden_console_teleport(path[k][0], g_opt.at[1], path[k][1]); return false; });
    emit("walk", &walk, -1.0);

    // save_world()'s taps, with each frame timed: the save runs inside one of them (the stall is frame_ms max).
    ensure_hud_menu_open();
    Phase save;
    eden_tap_hud_button_begin(3);
    save.timed(6, nullptr);
    eden_tap_hud_button_end(3);
    save.timed(126, nullptr);
    emit("save", &save, -1.0);
    g_pass.on = false;

    if (!g_opt.headless) SDL_GL_SetSwapInterval(1);
    const double q0 = now_ms();
    if (!quit_to_menu()) return 1;
    const double quitMs = now_ms() - q0;
    tick(settle / 4);
    emit("menu2", nullptr, quitMs);
    return 0;
}

}  // namespace g_perf
}  // namespace harness
