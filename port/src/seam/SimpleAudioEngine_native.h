// SimpleAudioEngine_native.h — the three host hooks the audio backend needs from the frame loop.
// Everything else about it is reached through CocosDenshion::SimpleAudioEngine, which the engine
// already calls; see SimpleAudioEngine_native.cpp's header for the design and for what it does
// NOT share with the web twin.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// OFF for the scripted/headless modes. Must be called before the engine's first sound, i.e.
// before App::boot(). Same role eden_native_gl_set_headless() plays for the renderer.
void eden_native_audio_set_enabled(int on);

// Once per frame: reaps drained voices and re-feeds looping ones. Cheap when nothing is playing
// (an early return on "no device"), so the frame loop can call it unconditionally.
void eden_native_audio_tick(void);

// Closes the device and drops every voice. Reached from SimpleAudioEngine::end() as well.
void eden_native_audio_shutdown(void);

// AUD.1: the app-lifecycle event watch (main thread). 1 = leaving the foreground: drop every voice, close
// every channel (remembering the playing ones) and the device, deactivate the iOS session. 0 = back:
// reactivate it and replay the remembered channels. Plays asked for in between are remembered, not opened.
void eden_native_audio_suspend(int on);
int eden_native_audio_device_open(void);   // the effects device: --background-selftest
// --background-selftest: stand in for iOS's "other audio asks for quiet" hint (1/0); -1 = ask the OS.
void eden_native_audio_test_other_audio(int playing);

// AUD.3b: the per-voice (distance) gain of voice `id`, 0 = the newest voice; -1 if there is none.
float eden_native_audio_voice_gain(unsigned int id);

// QA.18: SDL_EVENT_LOW_MEMORY. Stops every effect voice and frees the decoded-clip cache.
void eden_native_audio_drop_clips(void);
int eden_native_audio_clip_count(void);
long long eden_native_audio_clip_bytes(void);
void eden_native_audio_set_clip_cap(long long bytes);   // byte cap of the effects cache (OPT.F6)

// --- probes, for --audio-selftest --------------------------------------------------------------
// Decode `name` (through the same cache a real play uses) and report what came out. Returns 1 on
// success. This is the only way to assert "the decoder handled this format" without a listener,
// which is the whole reason --audio-selftest can exist as a regression test rather than a demo.
int eden_native_audio_probe(const char* name, int* frames, int* channels, int* rate);

// How many effect voices are currently bound to the device. A sound that decoded but never
// reached the mixer reports 0 here while everything else looks healthy.
int eden_native_audio_voice_count(void);

// The volume a streaming channel is ACTUALLY at (userVolume x engineFade, 0 for music silenced by
// other apps' audio; master not included), or -1 if nothing is
// loaded on it, and the file it is playing. A channel that is "playing" at volume 0 is the one
// ambience failure mode that looks identical to a channel that never started.
float eden_native_audio_channel_volume(int ch);
const char* eden_native_audio_channel_name(int ch);
// The SDL logical device id behind a streaming channel, 0 if none: one audio path on every platform (AUD.2).
unsigned int eden_native_audio_channel_device(int ch);

// AUD.0: the backend's counters as one JSON object (cached clips and bytes, voices now and at peak, refusals at the
// 48-voice cap, clip decodes and their ms, channel opens, the worst eden_native_audio_tick). For --audio-bench.
int eden_native_audio_stats(char* buf, int n);

#ifdef __cplusplus
}
#endif
