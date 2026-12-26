// AUD.0: --audio-bench, the audio measurements (no assertions; prints `[eden-audio-bench]` JSON lines).
//   library  every sound file in the bundle decoded through the engine's own cache path: count, PCM bytes, decode ms
//   mp3      every mp3 longer than 20 s decoded the way PortableAudio's stream callback does it (dr_mp3, 4096-frame
//            reads): ms of decode per second of audio, i.e. the CPU one streaming channel costs on this machine
//   session  (with --audio-bench=session) a world played in real time for --perf-seconds with every audio layer
//            busy: water, lava, a portal and a golden cube beside the player, plus a scripted stream of effects
//            and creature voices through Resources (footsteps, one random effect a second, a voice every 2 s,
//            a 10-frame explosion chain each minute). Prints the backend counters and process CPU each minute.
// On iOS it also prints the AVAudioSession state at each step (the Apple wall's read-out).
#include "harness.h"

#include <SDL3/SDL.h>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if !defined(_WIN32)
#include <sys/resource.h>
#endif
#include <algorithm>
#include <filesystem>
#include <vector>

#include "../shim/vendor/dr_mp3.h"   // the body lives in PortableAudio_native.cpp
#if defined(__APPLE__) && TARGET_OS_IOS
extern "C" int eden_ios_audio_session(char* buf, int n);   // seam/AppleSession_native.mm
#endif

#if defined(__APPLE__) && !TARGET_OS_IOS
#include <pthread.h>
extern "C" {   // libsystem_malloc's hook, as --perf-scenario's EDEN_PERF_ALLOC uses it (mode_perf.cpp)
typedef void (malloc_logger_t)(uint32_t type, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3, uintptr_t result, uint32_t skip);
extern malloc_logger_t* malloc_logger;
}
static long g_mainAllocs = 0;   // main-thread malloc/calloc/realloc calls while the session leg runs
static void count_alloc(uint32_t type, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t) {
    if (!(type & 16) && (type & 2) && pthread_main_np()) ++g_mainAllocs;
}
#define EDEN_BENCH_ALLOCS 1
#endif

using namespace harness;

namespace harness {
namespace g_audio {

static double now_ms() { return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

static double cpu_ms() {   // process CPU, every thread (the audio ones included); not measured on Windows
#if defined(_WIN32)
    return 0.0;
#else
    rusage r;
    getrusage(RUSAGE_SELF, &r);
    return (r.ru_utime.tv_sec + r.ru_stime.tv_sec) * 1000.0 + (r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1000.0;
#endif
}

static void print_state(const char* at) {
    char st[512];
    eden_native_audio_stats(st, sizeof st);
    std::printf("[eden-audio-bench] stats {\"at\":\"%s\",\"backend\":%s}\n", at, st);
#if defined(__APPLE__) && TARGET_OS_IOS
    char ss[512];
    eden_ios_audio_session(ss, sizeof ss);
    std::printf("[eden-audio-bench] session {\"at\":\"%s\",\"state\":%s}\n", at, ss);
#endif
    std::fflush(stdout);
}

static bool is_audio(const std::string& n) {
    const size_t d = n.rfind('.');
    if (d == std::string::npos) return false;
    std::string e = n.substr(d);
    std::transform(e.begin(), e.end(), e.begin(), ::tolower);
    return e == ".caf" || e == ".wav" || e == ".mp3" || e == ".aif" || e == ".aiff";
}

static int bench_library() {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(eden_platform_bundle_root(), ec))
        if (is_audio(e.path().filename().string())) names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end());
    eden_native_audio_set_clip_cap(1ll << 40);   // nothing evicted while we count
    struct Row { std::string n; double ms, sec; long long bytes; };
    std::vector<Row> rows;
    long long fxBytes = 0, longBytes = 0;
    int fx = 0, lng = 0, failed = 0;
    double fxMs = 0, fxMsMax = 0;
    for (const std::string& n : names) {
        int fr = 0, ch = 0, rate = 0;
        const double t0 = now_ms();
        const bool ok = eden_native_audio_probe(n.c_str(), &fr, &ch, &rate) != 0;
        const double ms = now_ms() - t0;
        CocosDenshion::SimpleAudioEngine::sharedEngine()->unloadEffect(n.c_str());
        if (!ok) { ++failed; continue; }
        const double sec = rate ? (double)fr / rate : 0;
        const long long bytes = (long long)fr * ch * 2;
        rows.push_back({n, ms, sec, bytes});
        if (sec > 20.0) { ++lng; longBytes += bytes; }
        else { ++fx; fxBytes += bytes; fxMs += ms; fxMsMax = std::max(fxMsMax, ms); }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.bytes > b.bytes; });
    std::printf("[eden-audio-bench] library {\"files\":%d,\"failed\":%d,\"effects\":%d,\"effects_pcm_bytes\":%lld,"
                "\"effects_decode_ms\":%.1f,\"effects_decode_ms_max\":%.2f,\"long_files\":%d,\"long_pcm_bytes\":%lld}\n",
                (int)names.size(), failed, fx, fxBytes, fxMs, fxMsMax, lng, longBytes);
    for (size_t i = 0; i < rows.size() && i < 12; ++i)
        std::printf("[eden-audio-bench] biggest {\"file\":\"%s\",\"seconds\":%.1f,\"pcm_bytes\":%lld,\"decode_ms\":%.1f}\n",
                    rows[i].n.c_str(), rows[i].sec, rows[i].bytes, rows[i].ms);
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ms > b.ms; });
    for (size_t i = 0, k = 0; i < rows.size() && k < 40; ++i)   // AUD.3d: what a cache miss can stall the frame on
        if (rows[i].sec <= 20.0 && ++k)
            std::printf("[eden-audio-bench] slowest {\"file\":\"%s\",\"seconds\":%.2f,\"pcm_bytes\":%lld,\"decode_ms\":%.2f}\n",
                        rows[i].n.c_str(), rows[i].sec, rows[i].bytes, rows[i].ms);
    eden_native_audio_set_clip_cap(16ll * 1024 * 1024);
    eden_native_audio_drop_clips();
    std::fflush(stdout);
    return 0;
}

// One streaming channel's decode, as PortableAudio's stream_callback runs it.
static int bench_mp3() {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(eden_platform_bundle_root(), ec)) {
        const std::string n = e.path().filename().string();
        if (n.size() > 4 && n.substr(n.size() - 4) == ".mp3") names.push_back(e.path().string());
    }
    std::sort(names.begin(), names.end());
    std::vector<drmp3_int16> buf(4096 * 2);
    double worst = 0, sumMs = 0, sumSec = 0;
    int n = 0;
    for (const std::string& p : names) {
        drmp3 m;
        const double t0 = now_ms();
        if (!drmp3_init_file(&m, p.c_str(), nullptr)) continue;
        drmp3_uint64 frames = 0, got;
        double chunkMax = 0;
        for (;;) {
            const double c0 = now_ms();
            got = drmp3_read_pcm_frames_s16(&m, 4096, buf.data());
            chunkMax = std::max(chunkMax, now_ms() - c0);
            if (!got) break;
            frames += got;
        }
        const double ms = now_ms() - t0;
        const double sec = m.sampleRate ? (double)frames / m.sampleRate : 0;
        drmp3_uninit(&m);
        if (sec <= 20.0) continue;   // effects (creature voices) are decoded once, not streamed
        const double perSec = ms / sec;
        worst = std::max(worst, perSec);
        sumMs += ms; sumSec += sec; ++n;
        std::printf("[eden-audio-bench] mp3 {\"file\":\"%s\",\"seconds\":%.1f,\"rate\":%u,\"ch\":%u,\"decode_ms\":%.1f,"
                    "\"ms_per_audio_s\":%.2f,\"chunk_ms_max\":%.3f}\n",
                    std::filesystem::path(p).filename().string().c_str(), sec, m.sampleRate, m.channels, ms, perSec, chunkMax);
    }
    const double mean = sumSec > 0 ? sumMs / sumSec : 0;
    // Six channels (music, bed, water/lava, portal, golden cube, rain) at the mean cost, as % of one core.
    std::printf("[eden-audio-bench] mp3-summary {\"streams_measured\":%d,\"mean_ms_per_audio_s\":%.2f,\"worst_ms_per_audio_s\":%.2f,"
                "\"six_channels_pct_of_one_core\":%.2f}\n", n, mean, worst, 6.0 * mean / 10.0);
    std::fflush(stdout);
    return 0;
}

static int bench_session() {
    const char* name = g_opt.world.empty() ? "audio-bench" : g_opt.world.c_str();
    if (!open_world(name, g_opt.height)) return 1;
    print_state("world-open");
    Player* pl = World::getWorld->player;
    const int x = (int)pl->pos.x, z = (int)pl->pos.z, y = (int)pl->pos.y;
    eden_console_setblock(x + 3, z, y, TYPE_WATER);           // the proximity layer (water first, lava nearer later)
    eden_console_setblock(x - 6, z + 6, y, TYPE_PORTAL1);     // the portal layer
    eden_console_setblock(x + 8, z - 2, y, TYPE_GOLDEN_CUBE); // the golden-cube layer
    Resources* r = Resources::getResources;
    long a0 = 0;
#ifdef EDEN_BENCH_ALLOCS
    malloc_logger = count_alloc;
    a0 = g_mainAllocs;
#endif
    const double c0 = cpu_ms(), w0 = now_ms();
    const int frames = (int)(g_opt.perfSeconds * 60.0);
    double footstep = 0, effect = 0, voice = 0;
    int minute = 0, chain = 0;
    for (int k = 0; k < frames; ++k) {
        const double f0 = now_ms();
        tick(1);
        const float t = k / 60.0f;
        if (t - footstep >= 0.35) { footstep = t; r->playSound(k & 1 ? S_FOOTSTEPS_SOFT : S_FOOTSTEPS_HARD); }
        if (t - effect >= 1.0) { effect = t; r->playSound((int)(SDL_rand(NUM_SOUNDS))); }
        if (t - voice >= 2.0) { voice = t; r->voSound((int)SDL_rand(NUM_VO_ACTIONS), (int)SDL_rand(NUM_CREATURES), pl->pos); }
        if (k % 3600 == 1800) { chain = 10; eden_console_setblock(x + 2, z + 1, y, TYPE_LAVA); }
        if (chain > 0) { --chain; r->playSound(S_EXPLODE); }
        if (k % 3600 == 3599 || k == frames - 1) {
            ++minute;
            char at[32];
            std::snprintf(at, sizeof at, "minute-%d", minute);
            print_state(at);
            long allocs = 0;
#ifdef EDEN_BENCH_ALLOCS
            allocs = g_mainAllocs - a0;
#endif
            std::printf("[eden-audio-bench] cpu {\"at\":\"%s\",\"wall_s\":%.1f,\"cpu_s\":%.2f,\"cpu_pct\":%.1f,\"main_allocs_per_frame\":%.1f,"
                        "\"bed\":\"%s\",\"bed_vol\":%.2f,\"prox\":\"%s\",\"prox_vol\":%.2f,\"portal_vol\":%.2f,\"cube_vol\":%.2f}\n",
                        at, (now_ms() - w0) / 1000.0, (cpu_ms() - c0) / 1000.0, 100.0 * (cpu_ms() - c0) / (now_ms() - w0),
                        (double)allocs / (k + 1),
                        eden_native_audio_channel_name(1), eden_native_audio_channel_volume(1),
                        eden_native_audio_channel_name(2), eden_native_audio_channel_volume(2),
                        eden_native_audio_channel_volume(3), eden_native_audio_channel_volume(4));
            std::fflush(stdout);
        }
        const double left = 1000.0 / 60.0 - (now_ms() - f0);   // real time: voices drain on the wall clock
        if (left > 0) SDL_DelayPrecise((Uint64)(left * 1e6));
    }
#ifdef EDEN_BENCH_ALLOCS
    malloc_logger = nullptr;
#endif
    return quit_to_menu() ? 0 : 1;
}

int run_audio_bench() {
    print_state("boot");
    const std::string what = g_opt.audioBench;
    if (what == "session") return bench_session();
    bench_library();
    print_state("after-library");
    return bench_mp3();
}

}  // namespace g_audio
}  // namespace harness
