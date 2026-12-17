// AppleSession_native.mm — the iOS audio session, iOS only: its own object library because <AVFoundation/...> is
// shadowed in the main target (native/CMakeLists.txt). SDL owns the category (SDL_HINT_AUDIO_CATEGORY "ambient",
// set by SimpleAudioEngine_native.cpp) and activates the session when its first device opens; this file adds the
// two things SDL 3.4.12 does not do (AUD.1): deactivate when the app leaves (its close path still counts the closing
// device as open, so it never reaches setActive:NO) and reactivate on the way back (its own `session_active` flag
// still says active then). Plus the read-outs: the hint that other apps' audio wants ours silenced, and the state
// --audio-bench prints. No observers: every call comes from the main thread (the lifecycle event watch, a track start).
#include <AVFoundation/AVFoundation.h>
#include <stdio.h>

extern "C" int eden_ios_audio_session(char* buf, int n) {
    @autoreleasepool {
        AVAudioSession* s = [AVAudioSession sharedInstance];
        return snprintf(buf, (size_t)n,
                        "{\"category\":\"%s\",\"options\":%lu,\"mode\":\"%s\",\"other_audio_playing\":%d,"
                        "\"silence_secondary_hint\":%d,\"output_volume\":%.2f,\"route\":\"%s\"}",
                        [s.category UTF8String], (unsigned long)s.categoryOptions, [s.mode UTF8String],
                        s.isOtherAudioPlaying ? 1 : 0, s.secondaryAudioShouldBeSilencedHint ? 1 : 0, s.outputVolume,
                        s.currentRoute.outputs.count ? [s.currentRoute.outputs[0].portType UTF8String] : "none");
    }
}

// 1 while another app plays audio that asks games to keep their soundtrack quiet (Music, a podcast).
extern "C" int eden_ios_audio_secondary_silenced(void) {
    @autoreleasepool {
        return [AVAudioSession sharedInstance].secondaryAudioShouldBeSilencedHint ? 1 : 0;
    }
}

// on = 0: deactivate and let the app we interrupted (if any) resume; every SDL device must be closed first or iOS
// refuses (I/O still running). on = 1: activate again. Returns 1 on success; a failure is printed, not fatal.
extern "C" int eden_ios_audio_set_active(int on) {
    @autoreleasepool {
        NSError* err = nil;
        AVAudioSession* s = [AVAudioSession sharedInstance];
        const BOOL ok = on ? [s setActive:YES error:&err]
                           : [s setActive:NO withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation
                                    error:&err];
        if (!ok) fprintf(stderr, "[eden-audio] session setActive:%s failed: %s\n", on ? "YES" : "NO",
                         err ? [[err description] UTF8String] : "?");
        return ok ? 1 : 0;
    }
}
