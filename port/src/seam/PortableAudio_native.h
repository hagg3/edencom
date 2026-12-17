// PortableAudio_native.h — the two platform jobs under the audio backend, behind a plain-C wall:
// decode one file to PCM, and stream one long file. PortableAudio_native.cpp implements both on every
// target (dr_mp3, dr_wav, a hand-written IMA4/LPCM .caf and AIFF decoder; one SDL logical device
// stream per streaming channel); SimpleAudioEngine_native.cpp owns the voice pool, clip cache,
// channel model and volumes above it.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Decode any file the library holds (.caf incl. IMA4, .mp3, .wav, .aif). On success returns 1 and
// fills the out-params; `*pcm` is malloc'd interleaved signed 16-bit, the caller frees it with
// eden_audio_free. On failure returns 0 and touches nothing.
int  eden_audio_decode(const char* path, int16_t** pcm, int* frames, int* channels, int* rate);
void eden_audio_free(int16_t* pcm);

// One long file, played without being decoded into memory. Create returns NULL if it cannot be opened.
typedef struct EdenAudioPlayer EdenAudioPlayer;

EdenAudioPlayer* eden_audio_player_create(const char* path);
void  eden_audio_player_destroy(EdenAudioPlayer* p);
void  eden_audio_player_play(EdenAudioPlayer* p);
void  eden_audio_player_pause(EdenAudioPlayer* p);
void  eden_audio_player_stop(EdenAudioPlayer* p);          // stop and rewind to 0
void  eden_audio_player_rewind(EdenAudioPlayer* p);
void  eden_audio_player_set_loop(EdenAudioPlayer* p, int loop);
void  eden_audio_player_set_volume(EdenAudioPlayer* p, float v);
int   eden_audio_player_is_playing(EdenAudioPlayer* p);
unsigned int eden_audio_player_device(EdenAudioPlayer* p);   // its SDL logical device id (0 = none); --audio-selftest
// Non-NULL only while the last create failed; for the one error message worth printing.
const char* eden_audio_last_error(void);

#ifdef __cplusplus
}
#endif
