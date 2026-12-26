// SimpleAudioEngine_native.cpp — Phase N Stage 2's audio row. Replaces the inert stub that lived
// in seam_link_stubs_native.cpp (that section is deleted; keeping it would be a duplicate symbol),
// and is the native twin of web-port-final:web/src/seam/SimpleAudioEngine_web.mm. Read that file first: the
// SHAPE here is deliberately identical to it, because the engine's audio contract is the same on
// both and any divergence would be a second behaviour model rather than a second backend.
//
//   * EFFECTS are short, overlap, and need low latency -> decoded once, cached by name, and mixed
//     as SDL_AudioStreams bound to one playback device. Same role Web Audio's AudioBuffers play.
//   * The SIX CHANNELS (0 = music, 1-5 = ambience bed, proximity layers, rain) are minutes long ->
//     streamed by PortableAudio (one SDL logical device stream each, decoded as it plays), the
//     role the <audio> element plays on web. Decoding a 4-minute mp3 into PCM would cost ~40 MB
//     per channel.
//
// The engine passes BARE FILENAMES with no directory ("explosion.caf", "Eden_title.mp3", and one
// with a space in it — "block break_leaves_1.caf"). On iOS those resolved against the flat app
// bundle; here they resolve against the executable's directory, where CMake symlinks the media/
// tree flat for exactly this reason. That is why this file needs no equivalent of web's
// public/audio-manifest.json.
//
// Decoding sits behind ONE function, `decode_file()`: path in, interleaved 16-bit PCM + rate +
// channels out, by PortableAudio_native.cpp (dr_mp3, dr_wav, hand-written CAF/IMA4 and AIFF) on every
// platform. The library is 436 .caf (428 Apple IMA4), 16 .wav, 1 .aif and 104 .mp3.
//
// The device opens when the engine first asks for a sound. The app-lifecycle policy (AUD.1) is
// eden_native_audio_suspend(): leaving the foreground closes every voice, channel and device (and, on
// iOS, deactivates the session); coming back replays the channels that were playing. On iOS the session
// is SDL's, category Ambient (mixes with other apps, obeys the silent switch, ducks nobody), and the
// music channel stays silent while another app's audio asks for it (secondaryAudioShouldBeSilencedHint).

#include "../../../Classes/SimpleAudioEngine.h"
#include "SimpleAudioEngine_native.h"
#include "PortableAudio_native.h"

#include "../../../port/src/shim/foundation/platform_shims.h"   // eden_platform_bundle_root

#include <SDL3/SDL.h>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_IOS
extern "C" int eden_ios_audio_secondary_silenced(void);   // AppleSession_native.mm
extern "C" int eden_ios_audio_set_active(int on);
#endif

#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

// ---------------------------------------------------------------------------------------------
// Enable/disable
// ---------------------------------------------------------------------------------------------
// Off for the scripted/headless modes, the same way eden_native_gl_set_headless() takes the GL
// backend out. Not just noise-avoidance: --stage1 and --input-selftest run thousands of frames in
// a few seconds, so every sound the engine fires would be decoded and queued at ~50x real time.
bool g_enabled = true;
bool g_deviceTried = false;
bool g_suspended = false;         // AUD.1: between eden_native_audio_suspend(1) and (0): no device, no sound
SDL_AudioDeviceID g_device = 0;
SDL_AudioSpec g_deviceSpec = {SDL_AUDIO_F32, 2, 48000};

// Every SDL audio open goes through here first. The category hint is read by SDL's iOS backend at each
// device open (UpdateAudioSession), so it is set before the first one; other platforms ignore it.
bool init_audio_subsystem() {
    SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "ambient");
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) return true;
    std::fprintf(stderr, "[eden-audio] SDL_InitSubSystem(AUDIO) failed: %s\n", SDL_GetError());
    return false;
}

// AUD.1: another app's audio asks games to keep their soundtrack quiet. Read at each music track start
// and on the way back to the foreground; only channel 0 obeys it (ambience and effects still play).
int g_otherAudioOverride = -1;    // --background-selftest's stand-in for the iOS hint; -1 = ask the OS
bool other_audio_silences_music() {
    if (g_otherAudioOverride >= 0) return g_otherAudioOverride != 0;
#if defined(__APPLE__) && TARGET_OS_IOS
    return eden_ios_audio_secondary_silenced() != 0;
#else
    return false;
#endif
}

// ---------------------------------------------------------------------------------------------
// Path resolution
// ---------------------------------------------------------------------------------------------
// The bundle resource path (eden_platform_bundle_root) for a non-.app executable IS the executable's directory
// (Stage 1's finding, and why the assets are symlinked flat next to the binary). Bare filenames
// therefore resolve with a plain join — pathForResource: would also work but silently returns nil
// for a name containing a space, and one of the sound files has one.
std::string resolve_path(const char* name) {
    if (!name || !*name) return std::string();
    return std::string(eden_platform_bundle_root()) + "/" + name;
}

// ---------------------------------------------------------------------------------------------
// Decode — THE SEAM (see this file's header)
// ---------------------------------------------------------------------------------------------
struct Clip {
    std::vector<Sint16> pcm;   // interleaved
    int channels = 0;
    int rate = 0;
    unsigned long long lastUse = 0;   // g_useTick at the last clip_for hit: the LRU key
    bool keep = false;                // preloaded: never evicted, until unloadEffect
    bool ok() const { return !pcm.empty() && channels > 0 && rate > 0; }
};

// path in, interleaved signed-16 PCM out (PortableAudio_native.h).
bool decode_file(const std::string& path, Clip* out) {
    Sint16* pcm = nullptr;
    int frames = 0, channels = 0, rate = 0;
    if (!eden_audio_decode(path.c_str(), &pcm, &frames, &channels, &rate)) return false;
    out->pcm.assign(pcm, pcm + (size_t)frames * (size_t)channels);
    eden_audio_free(pcm);
    out->channels = channels;
    out->rate = rate;
    return out->ok();
}

// ---------------------------------------------------------------------------------------------
// Effects: cache + voice pool
// ---------------------------------------------------------------------------------------------
std::unordered_map<std::string, Clip> g_clips;   // name -> decoded PCM; a failed decode caches an
                                                 // empty Clip so it is attempted exactly once
float g_effectsVolume = 1.0f;
float g_masterVolume = 1.0f;      // SX.7: Settings > Audio > Master volume
bool  g_bgMuted = false;          // SX.7: mute-in-background is on AND the window lacks focus
float master_gain() { return g_bgMuted ? 0.0f : g_masterVolume; }

struct Voice {
    unsigned int id = 0;
    SDL_AudioStream* stream = nullptr;
    const Clip* clip = nullptr;
    bool loop = false;
    bool paused = false;
    float gain = 1.0f;    // AUD.3b: the engine's per-voice distance gain, times the effects slider and master
};
std::vector<Voice> g_voices;
unsigned int g_nextVoiceId = 1;

// A ceiling on simultaneous voices. The engine fires a sound per broken block and per creature
// noise with no throttle of its own, and a TNT chain reaction can ask for dozens in one frame.
constexpr size_t kMaxVoices = 48;

// AUD.0: what the backend did, for --audio-bench (and any run that wants the numbers). Diagnostics only: plain
// counters on the main thread, nothing reads them back.
struct Stats {
    int voicePeak = 0, voicesRefused = 0, decodes = 0, channelOpens = 0;
    double decodeMs = 0, decodeMsMax = 0, channelOpenMsMax = 0, tickMsMax = 0;
} g_stats;
double ms_since(Uint64 t0) { return (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency(); }

// Defined with the channel model further down; declared here because shutdown has to reach it.
void destroy_all_channels();

bool ensure_device() {
    if (!g_enabled || g_suspended) return false;
    if (g_device) return true;
    if (g_deviceTried) return false;
    g_deviceTried = true;
    if (!init_audio_subsystem()) return false;
    g_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, NULL);
    if (!g_device) {
        std::fprintf(stderr, "[eden-audio] SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return false;
    }
    // The device picks its own format; every stream converts into it. Asking rather than assuming
    // matters because the conversion is per-stream and gets it wrong silently otherwise.
    SDL_GetAudioDeviceFormat(g_device, &g_deviceSpec, NULL);
    std::fprintf(stderr, "[eden-audio] device open: %d Hz, %d ch\n",
                 g_deviceSpec.freq, g_deviceSpec.channels);
    return true;
}

// OPT.F6: the decoded-PCM cache is bounded by bytes. A clip a voice still points at is never
// evicted (a looping voice re-reads clip->pcm every tick); the clip just requested is exempt, so one
// clip larger than the cap still plays. An evicted clip decodes again on its next play.
long long g_clipCap = 16ll * 1024 * 1024;
unsigned long long g_useTick = 0;

void evict_clips_to_cap(const Clip* keep) {
    for (;;) {
        long long total = 0;
        for (auto& kv : g_clips) total += (long long)kv.second.pcm.size() * (long long)sizeof(Sint16);
        if (total <= g_clipCap) return;
        auto victim = g_clips.end();
        for (auto it = g_clips.begin(); it != g_clips.end(); ++it) {
            const Clip* c = &it->second;
            if (c == keep || c->keep || c->pcm.empty()) continue;
            bool busy = false;
            for (const Voice& v : g_voices) if (v.clip == c) { busy = true; break; }
            if (busy) continue;
            if (victim == g_clips.end() || c->lastUse < victim->second.lastUse) victim = it;
        }
        if (victim == g_clips.end()) return;   // everything left is playing
        g_clips.erase(victim);
    }
}

const Clip* clip_for(const char* name) {
    if (!name || !*name) return nullptr;
    std::string key(name);
    auto it = g_clips.find(key);
    if (it != g_clips.end()) {
        it->second.lastUse = ++g_useTick;
        return it->second.ok() ? &it->second : nullptr;
    }

    Clip c;
    const std::string path = resolve_path(name);
    const Uint64 t0 = SDL_GetPerformanceCounter();
    const bool decoded = !path.empty() && decode_file(path, &c);
    const double ms = ms_since(t0);
    ++g_stats.decodes;
    g_stats.decodeMs += ms;
    if (ms > g_stats.decodeMsMax) g_stats.decodeMsMax = ms;
    if (!decoded) {
        std::fprintf(stderr, "[eden-audio] cannot decode '%s'\n", name);
        c = Clip();                       // negative-cached: never retried
    }
    c.lastUse = ++g_useTick;
    auto ins = g_clips.emplace(std::move(key), std::move(c));
    evict_clips_to_cap(&ins.first->second);
    return ins.first->second.ok() ? &ins.first->second : nullptr;
}

int clip_bytes(const Clip& c) { return (int)(c.pcm.size() * sizeof(Sint16)); }

}  // namespace

// ---------------------------------------------------------------------------------------------
// Host hooks (declared in SimpleAudioEngine_native.h)
// ---------------------------------------------------------------------------------------------
extern "C" void eden_native_audio_set_enabled(int on) {
    g_enabled = (on != 0);
}

// Called once per frame by the host loop. Two jobs, both of which the browser did for us: reap
// voices that have drained, and re-feed the looping ones. A voice is finished when its stream has
// no bytes left to hand the device — SDL keeps the stream alive and silent otherwise, so without
// this the pool fills up and the 48-voice ceiling starts refusing new sounds after a few minutes.
extern "C" void eden_native_audio_tick(void) {
    if (!g_device) return;
    const Uint64 t0 = SDL_GetPerformanceCounter();
    for (size_t i = 0; i < g_voices.size();) {
        Voice& v = g_voices[i];
        const int avail = SDL_GetAudioStreamAvailable(v.stream);
        if (v.loop && v.clip && avail < clip_bytes(*v.clip)) {
            // Top up to keep at least one whole copy queued ahead, so the loop point never
            // underruns into a click.
            SDL_PutAudioStreamData(v.stream, v.clip->pcm.data(), clip_bytes(*v.clip));
        } else if (!v.loop && avail <= 0) {
            SDL_DestroyAudioStream(v.stream);       // unbinds from the device as it goes
            g_voices.erase(g_voices.begin() + (long)i);
            continue;
        }
        ++i;
    }
    const double ms = ms_since(t0);
    if (ms > g_stats.tickMsMax) g_stats.tickMsMax = ms;
}

extern "C" int eden_native_audio_probe(const char* name, int* frames, int* channels, int* rate) {
    const Clip* c = clip_for(name);
    if (!c) return 0;
    if (frames)   *frames   = (int)(c->pcm.size() / (size_t)c->channels);
    if (channels) *channels = c->channels;
    if (rate)     *rate     = c->rate;
    return 1;
}

extern "C" int eden_native_audio_voice_count(void) { return (int)g_voices.size(); }
extern "C" float eden_native_audio_voice_gain(unsigned int id) {   // AUD.3b; 0 = the newest voice
    if (g_voices.empty()) return -1.0f;
    if (id == 0) return g_voices.back().gain;
    for (const Voice& v : g_voices) if (v.id == id) return v.gain;
    return -1.0f;
}

extern "C" int eden_native_audio_stats(char* buf, int n) {
    return std::snprintf(buf, (size_t)n,
        "{\"clips\":%d,\"clip_bytes\":%lld,\"voices\":%d,\"voice_peak\":%d,\"voices_refused\":%d,\"decodes\":%d,"
        "\"decode_ms\":%.1f,\"decode_ms_max\":%.2f,\"channel_opens\":%d,\"channel_open_ms_max\":%.2f,\"tick_ms_max\":%.3f}",
        (int)g_clips.size(), eden_native_audio_clip_bytes(), (int)g_voices.size(), g_stats.voicePeak, g_stats.voicesRefused,
        g_stats.decodes, g_stats.decodeMs, g_stats.decodeMsMax, g_stats.channelOpens, g_stats.channelOpenMsMax, g_stats.tickMsMax);
}

// QA.18: the decoded-PCM cache, for --mem-trace and the low-memory path.
extern "C" int eden_native_audio_clip_count(void) { return (int)g_clips.size(); }
extern "C" long long eden_native_audio_clip_bytes(void) {
    long long n = 0;
    for (auto& kv : g_clips) n += (long long)kv.second.pcm.size() * (long long)sizeof(Sint16);
    return n;
}
extern "C" void eden_native_audio_set_clip_cap(long long bytes) {   // OPT.F6 selftest hook
    g_clipCap = bytes;
    evict_clips_to_cap(nullptr);
}
// SDL_EVENT_LOW_MEMORY: voices point into g_clips (a looping one re-reads clip->pcm every tick), so
// they go first; the next playEffect decodes again. Streaming channels are untouched.
extern "C" void eden_native_audio_drop_clips(void) {
    for (Voice& v : g_voices) SDL_DestroyAudioStream(v.stream);
    g_voices.clear();
    g_clips.clear();
}


extern "C" void eden_native_audio_shutdown(void) {
    for (Voice& v : g_voices) SDL_DestroyAudioStream(v.stream);
    g_voices.clear();
    destroy_all_channels();
    if (g_device) { SDL_CloseAudioDevice(g_device); g_device = 0; }
}

// ---------------------------------------------------------------------------------------------
// The six streaming channels (0 = music, 1-5 = ambience), PortableAudio streams
// ---------------------------------------------------------------------------------------------
// The volume split is web's, exactly: `userVolume` is the settings slider, `engineFade` is the
// per-frame crossfade Resources::update computes, and the player's volume is their product. They
// are kept apart because the engine writes one of them 60 times a second and the player writes
// the other once — folding them would make each stomp the other.
namespace {

constexpr int kChannelCount = 6;   // AT.2d: channel 5 = ambience layer 4 (rain)
EdenAudioPlayer* g_players[kChannelCount] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
std::string g_channelName[kChannelCount];
float g_channelUserVolume[kChannelCount] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
float g_channelFade[kChannelCount] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
bool g_musicSilenced = false;     // AUD.1: channel 0 started while other audio asked for quiet
// AUD.1: while suspended there are no players; what each channel should play on the way back lives here
// (filled by the suspend, kept current by the engine's play/stop calls in between).
std::string g_resumeName[kChannelCount];
bool g_resumeLoop[kChannelCount] = {};

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
float voice_gain(const Voice& v) { return clamp01(g_effectsVolume) * master_gain() * clamp01(v.gain); }

// The channel's own volume: slider x engine fade x the music gate. Master is applied on top.
float channel_level(int ch) {
    return (ch == 0 && g_musicSilenced) ? 0.0f : clamp01(g_channelUserVolume[ch]) * clamp01(g_channelFade[ch]);
}

void apply_channel_volume(int ch) {
    if (ch < 0 || ch >= kChannelCount || !g_players[ch]) return;
    eden_audio_player_set_volume(g_players[ch], channel_level(ch) * master_gain());
}

// A music track is starting: decide the gate for it (stock 2.1's "effects, plus music if no other audio").
void gate_music(int ch) {
    if (ch != 0) return;
    g_musicSilenced = other_audio_silences_music();
    if (g_musicSilenced) std::fprintf(stderr, "[eden-audio] other audio is playing: music stays silent\n");
}

void play_channel(int ch, const char* name, bool loop) {
    if (!g_enabled || ch < 0 || ch >= kChannelCount || !name || !*name) return;
    if (g_suspended) { g_resumeName[ch] = name; g_resumeLoop[ch] = loop; return; }
    // Same as the web twin: asking for the track that is already on this channel is a resume, not
    // a restart (Resources re-issues the rain play every 60 frames while it reports not playing).
    // A channel only starts a new file when its layer switches.
    if (g_players[ch] && g_channelName[ch] == name) {
        g_resumeLoop[ch] = loop;
        eden_audio_player_set_loop(g_players[ch], loop ? 1 : 0);
        if (!eden_audio_player_is_playing(g_players[ch])) {
            gate_music(ch);
            apply_channel_volume(ch);
            eden_audio_player_play(g_players[ch]);
        }
        return;
    }
    const std::string path = resolve_path(name);
    if (path.empty() || !init_audio_subsystem()) return;
    const Uint64 t0 = SDL_GetPerformanceCounter();
    EdenAudioPlayer* p = eden_audio_player_create(path.c_str());
    const double openMs = ms_since(t0);
    ++g_stats.channelOpens;
    if (openMs > g_stats.channelOpenMsMax) g_stats.channelOpenMsMax = openMs;
    if (!p) {
        const char* e = eden_audio_last_error();
        std::fprintf(stderr, "[eden-audio] channel %d cannot open '%s': %s\n",
                     ch, name, e ? e : "?");
        return;
    }
    if (g_players[ch]) eden_audio_player_destroy(g_players[ch]);
    g_players[ch] = p;
    g_channelName[ch] = name;
    g_resumeLoop[ch] = loop;
    eden_audio_player_set_loop(p, loop ? 1 : 0);
    gate_music(ch);
    apply_channel_volume(ch);
    eden_audio_player_play(p);
    // Worth a line: which file a channel switched to is the only externally visible trace of the
    // engine's ambience-bed selection, and a bed that never starts and a bed that starts silently
    // look identical from outside.
    std::fprintf(stderr, "[eden-audio] channel %d -> %s (loop=%d, vol=%.2f)\n",
                 ch, name, loop ? 1 : 0, channel_level(ch));
}

void stop_channel(int ch) {
    if (ch < 0 || ch >= kChannelCount) return;
    if (g_suspended) g_resumeName[ch].clear();
    if (g_players[ch]) eden_audio_player_stop(g_players[ch]);
}

void destroy_all_channels() {
    for (int ch = 0; ch < kChannelCount; ++ch) {
        if (!g_players[ch]) continue;
        eden_audio_player_destroy(g_players[ch]);
        g_players[ch] = nullptr;
        g_channelName[ch].clear();
    }
}

}  // namespace

// AUD.1. Leaving the foreground ends all audio I/O, because on iOS an app whose session stays active with
// its I/O running keeps the volume buttons on media volume and holds the session: voices go (as on
// SDL_EVENT_LOW_MEMORY; the next play makes new ones), channels go but are remembered, the device closes
// (a paused logical device leaves the physical one running), then the session is deactivated. Coming back
// reactivates it and replays the remembered channels from the start, the music gate decided afresh.
extern "C" void eden_native_audio_suspend(int on) {
    if ((on != 0) == g_suspended) return;
    if (on) {
        for (int ch = 0; ch < kChannelCount; ++ch) {
            const bool playing = g_players[ch] && eden_audio_player_is_playing(g_players[ch]);
            g_resumeName[ch] = playing ? g_channelName[ch] : std::string();
        }
        for (Voice& v : g_voices) SDL_DestroyAudioStream(v.stream);
        g_voices.clear();
        destroy_all_channels();
        if (g_device) { SDL_CloseAudioDevice(g_device); g_device = 0; }
        g_deviceTried = false;    // the next effect after the return opens it again
        g_suspended = true;
#if defined(__APPLE__) && TARGET_OS_IOS
        eden_ios_audio_set_active(0);
#endif
        return;
    }
    g_suspended = false;
#if defined(__APPLE__) && TARGET_OS_IOS
    eden_ios_audio_set_active(1);
#endif
    for (int ch = 0; ch < kChannelCount; ++ch) {
        if (g_resumeName[ch].empty()) continue;
        const std::string name = g_resumeName[ch];
        g_resumeName[ch].clear();
        play_channel(ch, name.c_str(), g_resumeLoop[ch]);
    }
}

extern "C" int eden_native_audio_device_open(void) { return g_device ? 1 : 0; }
extern "C" void eden_native_audio_test_other_audio(int playing) { g_otherAudioOverride = playing; }

// Channel probes, defined here because they read the channel model just above.
extern "C" float eden_native_audio_channel_volume(int ch) {
    if (ch < 0 || ch >= kChannelCount || !g_players[ch]) return -1.0f;
    return channel_level(ch);
}

extern "C" unsigned int eden_native_audio_channel_device(int ch) {
    return (ch < 0 || ch >= kChannelCount) ? 0 : eden_audio_player_device(g_players[ch]);
}

extern "C" const char* eden_native_audio_channel_name(int ch) {
    if (ch < 0 || ch >= kChannelCount) return "";
    return g_channelName[ch].c_str();
}

// ---------------------------------------------------------------------------------------------
// The façade the engine actually calls
// ---------------------------------------------------------------------------------------------
namespace CocosDenshion {

static SimpleAudioEngine* g_sharedEngine = nullptr;

SimpleAudioEngine::SimpleAudioEngine() {}
SimpleAudioEngine::~SimpleAudioEngine() {}

// Returns a real singleton rather than null: callers message the result without checking
// (unchanged from the stub this replaces, and from the web twin).
SimpleAudioEngine* SimpleAudioEngine::sharedEngine() {
    if (!g_sharedEngine) g_sharedEngine = new SimpleAudioEngine();
    return g_sharedEngine;
}

void SimpleAudioEngine::end() { eden_native_audio_shutdown(); }

unsigned int SimpleAudioEngine::playEffect(const char* pszFilePath, bool bLoop, float gain) {
    if (!g_enabled || !pszFilePath) return 0;
    if (!ensure_device()) return 0;
    const Clip* c = clip_for(pszFilePath);
    if (!c) return 0;
    if (g_voices.size() >= kMaxVoices) { ++g_stats.voicesRefused; return 0; }   // drop rather than stall; see kMaxVoices

    SDL_AudioSpec srcSpec;
    srcSpec.format = SDL_AUDIO_S16;
    srcSpec.channels = c->channels;
    srcSpec.freq = c->rate;
    SDL_AudioStream* s = SDL_CreateAudioStream(&srcSpec, &g_deviceSpec);
    if (!s) return 0;
    SDL_SetAudioStreamGain(s, clamp01(g_effectsVolume) * master_gain() * clamp01(gain));
    SDL_PutAudioStreamData(s, c->pcm.data(), clip_bytes(*c));
    if (bLoop) SDL_PutAudioStreamData(s, c->pcm.data(), clip_bytes(*c));   // one copy of headroom
    if (!SDL_BindAudioStream(g_device, s)) { SDL_DestroyAudioStream(s); return 0; }

    Voice v;
    v.id = g_nextVoiceId++;
    v.stream = s;
    v.clip = c;
    v.loop = bLoop;
    v.gain = gain;
    g_voices.push_back(v);
    if ((int)g_voices.size() > g_stats.voicePeak) g_stats.voicePeak = (int)g_voices.size();
    return v.id;
}

void SimpleAudioEngine::setEffectGain(unsigned int nSoundId, float gain) {
    for (Voice& v : g_voices)
        if (v.id == nSoundId) { v.gain = gain; SDL_SetAudioStreamGain(v.stream, voice_gain(v)); return; }
}

void SimpleAudioEngine::stopEffect(unsigned int nSoundId) {
    for (size_t i = 0; i < g_voices.size(); ++i) {
        if (g_voices[i].id != nSoundId) continue;
        SDL_DestroyAudioStream(g_voices[i].stream);
        g_voices.erase(g_voices.begin() + (long)i);
        return;
    }
}

void SimpleAudioEngine::stopAllEffects() {
    for (Voice& v : g_voices) SDL_DestroyAudioStream(v.stream);
    g_voices.clear();
}

// Pause/resume are per-voice on iOS. SDL has no per-stream pause, so this is expressed as "stop
// feeding the device" — SDL_UnbindAudioStream leaves the queued data intact, and rebinding
// resumes from exactly where it stopped.
void SimpleAudioEngine::pauseEffect(unsigned int nSoundId) {
    for (Voice& v : g_voices)
        if (v.id == nSoundId && !v.paused) { SDL_UnbindAudioStream(v.stream); v.paused = true; }
}
void SimpleAudioEngine::resumeEffect(unsigned int nSoundId) {
    for (Voice& v : g_voices)
        if (v.id == nSoundId && v.paused) { SDL_BindAudioStream(g_device, v.stream); v.paused = false; }
}
void SimpleAudioEngine::pauseAllEffects() {
    for (Voice& v : g_voices)
        if (!v.paused) { SDL_UnbindAudioStream(v.stream); v.paused = true; }
}
void SimpleAudioEngine::resumeAllEffects() {
    for (Voice& v : g_voices)
        if (v.paused) { SDL_BindAudioStream(g_device, v.stream); v.paused = false; }
}

// Decode now so the first play does not pay for it, and keep the clip: a rare sound warmed at world load
// would otherwise be the cache's least recently used long before it plays.
void SimpleAudioEngine::preloadEffect(const char* pszFilePath) {
    if (!g_enabled || !pszFilePath) return;
    if (!ensure_device()) return;
    if (clip_for(pszFilePath)) g_clips[pszFilePath].keep = true;
}

void SimpleAudioEngine::unloadEffect(const char* pszFilePath) {
    if (!pszFilePath) return;
    auto it = g_clips.find(std::string(pszFilePath));
    if (it == g_clips.end()) return;
    for (size_t i = 0; i < g_voices.size();) {   // Q.1 F8: a looping voice re-reads clip->pcm every tick
        if (g_voices[i].clip == &it->second) {
            SDL_DestroyAudioStream(g_voices[i].stream);
            g_voices.erase(g_voices.begin() + (long)i);
            continue;
        }
        ++i;
    }
    g_clips.erase(it);
}

float SimpleAudioEngine::getEffectsVolume() { return g_effectsVolume; }
void SimpleAudioEngine::setEffectsVolume(float volume) {
    g_effectsVolume = clamp01(volume);
    for (Voice& v : g_voices) SDL_SetAudioStreamGain(v.stream, voice_gain(v));
}

static void reapply_all_volumes() {
    for (Voice& v : g_voices) SDL_SetAudioStreamGain(v.stream, voice_gain(v));
    for (int ch = 0; ch < kChannelCount; ++ch) apply_channel_volume(ch);
}

// --- channel 0: music ---
void SimpleAudioEngine::preloadBackgroundMusic(const char* pszFilePath) { (void)pszFilePath; }
void SimpleAudioEngine::playBackgroundMusic(const char* pszFilePath, bool bLoop) {
    play_channel(0, pszFilePath, bLoop);
}
void SimpleAudioEngine::stopBackgroundMusic(bool bReleaseData) { (void)bReleaseData; stop_channel(0); }
void SimpleAudioEngine::pauseBackgroundMusic()  { if (g_players[0]) eden_audio_player_pause(g_players[0]); }
void SimpleAudioEngine::resumeBackgroundMusic() { if (g_players[0]) eden_audio_player_play(g_players[0]); }
void SimpleAudioEngine::rewindBackgroundMusic() { if (g_players[0]) eden_audio_player_rewind(g_players[0]); }
bool SimpleAudioEngine::willPlayBackgroundMusic() { return true; }
bool SimpleAudioEngine::isBackgroundMusicPlaying() {
    return g_players[0] && eden_audio_player_is_playing(g_players[0]);
}
// Music has the same user/fade split as the ambience channels: Volume is the settings slider,
// Fade is Resources::update's song crossfade. (They used to share one knob, last write wins, and
// the engine wrote it every frame — so the slider did nothing.) Same as web.
float SimpleAudioEngine::getBackgroundMusicVolume() { return g_channelUserVolume[0]; }
void SimpleAudioEngine::setBackgroundMusicVolume(float volume) {
    g_channelUserVolume[0] = clamp01(volume);
    apply_channel_volume(0);
}
void SimpleAudioEngine::setBackgroundMusicFade(float fade) {
    g_channelFade[0] = fade;
    apply_channel_volume(0);
}

// --- channels 1-4: ambience ---
void SimpleAudioEngine::playAmbience(int layer, const char* pszFilePath, bool bLoop) {
    play_channel(layer + 1, pszFilePath, bLoop);
}
void SimpleAudioEngine::stopAmbience(int layer) { stop_channel(layer + 1); }
bool SimpleAudioEngine::isAmbiencePlaying(int layer) {
    const int ch = layer + 1;
    return ch >= 0 && ch < kChannelCount && g_players[ch] &&
           eden_audio_player_is_playing(g_players[ch]) != 0;
}
void SimpleAudioEngine::setAmbienceFade(int layer, float fade) {
    const int ch = layer + 1;
    if (ch < 0 || ch >= kChannelCount) return;
    g_channelFade[ch] = fade;
    apply_channel_volume(ch);
}
float SimpleAudioEngine::getAmbienceVolume() { return g_channelUserVolume[1]; }
void SimpleAudioEngine::setAmbienceVolume(float v) {
    for (int ch = 1; ch < kChannelCount; ++ch) {
        g_channelUserVolume[ch] = clamp01(v);
        apply_channel_volume(ch);
    }
}

}  // namespace CocosDenshion

// SX.7 seam: master volume and background mute (called from Settings.cpp / harness/core.cpp).
void eden_audio_set_master(float v) { g_masterVolume = clamp01(v); CocosDenshion::reapply_all_volumes(); }
void eden_audio_set_bg_muted(int m) { g_bgMuted = m != 0; CocosDenshion::reapply_all_volumes(); }
