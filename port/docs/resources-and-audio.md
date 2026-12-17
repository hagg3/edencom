# Resources & Audio (Port Layer)

> Written for the web build (retired 2026-10-13); the audio half is rewritten for the native backend.
> The web audio seam (Web Audio + `<audio>` channels, `.caf` decoders, media-session and
> visibility handling, the HTTP-served audio manifest) is at tag `web-port-final`
> ([web-port-archive](../../docs/web-port-archive.md)).

Read [`../../docs/resources-and-audio.md`](../../docs/resources-and-audio.md) first —
the `Resources` manager, texture atlas layout, and asset catalog are unchanged. This
file covers the two engine files that were seam-replaced (audio, textures) plus asset packaging.

## Audio: `port/src/seam/SimpleAudioEngine_native.cpp`
Replaces `Classes/SimpleAudioEngine.mm` (the CocosDenshion/OpenAL façade). The header comment of
that file is the reference; in short:
- **Effects** are decoded once, cached by name (a 16 MB byte LRU: the least recently played clip with no voice on it is dropped, and decodes again on its next play), and mixed as `SDL_AudioStream`s bound to one playback
  device; `setEffectsVolume`/`getEffectsVolume` scale every voice. A voice also has its own gain (`playEffect(name, loop, gain)`, `setEffectGain`), the engine's distance
  attenuation (`Resources::distanceGain`; `docs/resources-and-audio.md`); `--audio-selftest` reads it back with `eden_native_audio_voice_gain`.
- **Six channels** stream long files: `0` = music, `1` = ambience bed, `2` = water/lava proximity,
  `3` = portal proximity, `4` = treasure-cube proximity, `5` = rain (docs/resources-and-audio.md's ambience
  write-up). `Classes/SimpleAudioEngine.h` exposes channel 0 as the unchanged
  `playBackgroundMusic`/`stopBackgroundMusic`/`get·setBackgroundMusicVolume`/`isBackgroundMusicPlaying`,
  and channels 1–5 as `playAmbience(layer,…)`/`stopAmbience`/`isAmbiencePlaying`/`setAmbienceFade`/
  `get·setAmbienceVolume` (`layer` = channel − 1; one settings slider drives all five). The effective
  volume is slider × fade × master (Settings › Audio › Master volume; 0 while *Mute in background* is on
  and the window is unfocused); effects are effects slider × master. A channel at volume 0 still decodes. Every channel
  separates the settings-slider volume from the engine's per-frame crossfade: volume =
  `userVolume × clamp(engineFade, 0, 1)`. **Since 2026-10-05 music does too**:
  `setBackgroundMusicVolume` is the slider and `setBackgroundMusicFade` is `Resources::update`'s song
  crossfade (before that both wrote one knob and the slider moved the volume for one frame).
  `--audio-selftest` asserts the slider value survives 30 engine frames.
- **One audio path on every platform:** two jobs, "decode any format" and "stream one long file", sit behind
  the C wall `PortableAudio_native.h`; `PortableAudio_native.cpp` (dr_mp3/dr_wav + a hand-written IMA4/LPCM
  `.caf` and AIFF decoder; one SDL logical device stream per channel, a pull callback) implements it, macOS and
  iOS included. `SDL_AUDIO_DRIVER=dummy` therefore mutes music too; `--audio-selftest` asserts channel 0 has an
  SDL device id while music plays. SDL applies a channel's gain per buffer, so fades step in buffers. The library is 436 `.caf` (428 IMA4), 104 `.mp3`, 16 `.wav`, 1 `.aif`.
- **Bare file names**: the engine asks for `"explosion.caf"`; CMake links the `media/` tree flat beside
  the executable (the iOS bundle's layout), so no manifest is needed.
- **Door-sound trim: not on native.** The web seam played `door_open.mp3`/`door_close.mp3` at 0.5×
  (they are mastered hotter than the rest); the native seam has no equivalent, so doors are louder
  there. A parity gap, not a decision.
- `eden_native_audio_tick()` runs once per frame after the engine tick; harness modes other than
  `--audio-selftest` and `--audio-bench` disable audio (`--background-selftest` and `--weather-selftest=rain-audio`
  switch it on for one leg). `--audio-bench` measures (`port/docs/harness-modes.md`);
  `eden_native_audio_stats()` is its counter set (cache, voice peak, decodes and their ms, channel opens).
- **Measured on an M-series Mac (2026-12-15):** the 541 short sounds decode to 63 MB of PCM, so the 16 MB
  effect cache does fill and evict in a long session; that cache is the whole of audio's memory cost
  (footprint +17 MB). A cache miss decodes on the main thread (ExtAudioFile max 14.5 ms before AUD.2;
  PortableAudio's decoders were 2.6× faster). dr_mp3 streams at 0.41 ms per second of audio. All audio costs ~0.3 % of one core.
- **dr_mp3 is upstream's post-0.7.4 header** (AUD.3a): 0.7.4 decoded 0 frames from 12 short LAME 3.98 effects (menu
  button press/release, joystick, electric light), silent on Linux/Windows. `--audio-selftest` asserts every bundle
  sound decodes to > 0 frames (Apple's decoder passes either way; Linux/Windows CI is the real check).
- **iOS audio session (SDL 3.4.12, AUD.1):** SDL owns it; `init_audio_subsystem()` sets `SDL_HINT_AUDIO_CATEGORY`
  `ambient` before the first device opens, so the category is **Ambient** from the first sound (the title tune's
  channel or a menu click): other apps' audio keeps playing undimmed and the silent switch mutes the game. No
  `UIBackgroundModes`. **Music gate:** each time channel 0 starts a track (and when it is replayed on the way back),
  `secondaryAudioShouldBeSilencedHint` is read once; while it was set, that track plays at volume 0 (ambience and
  effects still play), the rule stock 2.1 had. The next track start reads it again, so the title tune returns once
  the user's music has stopped and the current silent track ends. **Lifecycle:** the event watch calls
  `eden_native_audio_suspend(1)` on `SDL_EVENT_WILL_ENTER_BACKGROUND` (on iOS that is every resign-active: Home,
  Control Center, Siri, a call): every voice is dropped, every channel destroyed (the playing ones remembered),
  the effects device closed, so SDL's physical device and AudioQueue go too (a paused logical device would leave
  them running), then `AppleSession_native.mm` calls `setActive:NO` with notify-others. SDL cannot do this itself:
  its device close counts the closing device as still open (`SDL_coreaudio.m` `UpdateAudioSession`).
  `SDL_EVENT_DID_ENTER_FOREGROUND` calls `eden_native_audio_suspend(0)`: `setActive:YES` (SDL's `session_active`
  flag still says active, so its next open would not), then the remembered channels replay from the start. A
  play or stop the engine asks for in between updates the remembered set; no effect plays and no device opens
  until the return. Looping effects (the ice slide) are dropped like on `SDL_EVENT_LOW_MEMORY`. Interruptions
  that are not a resign-active (a Clock timer) are SDL's: it pauses and restarts its AudioQueue. Route changes
  (headphones out) are not handled: playback moves to the speaker. Desktop never sends these events (focus loss
  only idles the loop; *Mute in background* zeroes the master gain). `--background-selftest` pins the suspend
  and the gate on every platform (the hint through `eden_native_audio_test_other_audio()`); the category, the
  real hint and the volume buttons are a device check.

## Textures: `src/seam/Texture2D.cpp`
Replaces `Classes/Texture2D.mm` (`UIImage`/`CoreGraphics` decode — no web
equivalent), following the "reuse the original `.h`, replace only the `.mm`" pattern
forced because `Texture2D.h` is quote-included by 8+ other engine headers. Decodes
PNGs via **stb_image** (`src/shim/vendor/stb_image.h`, see
[docs/third-party.md](../../docs/third-party.md)) instead of `CGBitmapContext`. An early
"X-mirror" bug suspected in this path was tracked down and proven to be a V-flip
elsewhere, not a flaw in the decode — this file carries no flip logic; don't
re-investigate that theory without a fresh measurement.

### The recolor pipeline (audit row 11 / A5 — implemented 2026-07-31)
`ManipulateImagePixelData()` used to be a stub returning null — pixel-level recolor
was deferred as "P2b (creature skin/mask recolor pipeline)" and then never picked up.
Four live call sites went through it, and all four drew nothing: the HUD paint icon
(`Resources::getPaintTex`), the painted build icons for flowers/gold cubes/portals/
doors (`getPaintedTex`), door blocks in the world (`Resources::getDoorTex`, called from `TerrainRender.cpp`),
and creature skins (`getSkin`, `Model.cpp`). The mechanism is worth remembering because
it is completely silent: a null `CGImageRef` reaches `new Texture2D(cgimage, …)`,
`initFromImage`'s `if (image == NULL) return;` leaves the GL `name` at 0, and every
subsequent draw binds "no texture" — no GL error, no warning, just missing art. That
is the invisible-paint-icon bug root-caused in pass 49.

It is now real. **Since G.2b-1 (de-ObjC plan D11)** the image is `EdenImage` (`src/shim/foundation/eden_image.h`,
plain C/C++, the same struct that was `CGImage`), `Resources.cpp` holds `EdenImage*` directly, `Texture2D`
takes `const EdenImage*` (no orientation), paths/text as `const std::string&` and a font as a `float`
point size; `UIImage` and `CGImageRef` survive in the shim only for dead stock code until G.3.

- **`EdenImage` (was `CGImage`) is a real struct** (`src/shim/foundation/eden_image.h`): one
  tightly-packed RGBA8 buffer, row 0 = top, **straight (non-premultiplied) alpha**.
  Straight because stb_image never premultiplies, so every other texture in the port
  is straight too; CoreGraphics' `CGBitmapContext` does premultiply, but inside the
  recolored region the source art is alpha 255 (measured: 487 of 490 masked pixels on
  the real assets), so the two agree exactly where it matters.
- *(Before G.2b-1)* **`UIImage` was a retain-counted owner of one `CGImage`.** Both ivars are POD
  on purpose — see [objc-runtime.md](history/objc-runtime.md) on why a C++ ivar in a shim
  `@implementation` is never constructed or destroyed (Linux/Windows).
- **`Texture2D::initFromImage` carries the upload pipeline** (POT rounding for `sizeToFit`
  only since Q.2, otherwise the image's own size with the width rounded up so a 16/24/8-bit row
  stays 4-byte aligned; canvas placement; pixel-format packing; since Q.4 a grey+alpha PNG asked
  for `Automatic` packs as LA88) and `initFromPath` decodes to an `EdenImage` and calls
  it — which is the engine's own shape, and means the PNG path and the recolor path
  share one code path instead of two.
- **`initFromPath` fills the recolour sources by file name** (CX-12): `Resources.cpp`'s `kRecolourSources[]`
  maps 30 bare file names (10 creature skins, 10 masks, door, palette, golden cube, flower, door and portal icons
  with their masks) to `storedSkins[5][2]`/`storedMasks[5][2]`/`storedPaint`/… and `eden_recolour_slot()` answers
  the lookup. Load order does not matter; the Rage skins are not stored. A failed decode stores null, so only that
  asset's recolour no-ops.
- **Ownership (since G.2b-1)**: the ~14 images the recolor reads back from are kept as the
  `EdenImage` itself (~5.4 MB, dominated by the 20 256×256 skin/mask pairs; a reload frees the
  slot's previous one); the other ~110 are freed (`eden_image_free`) as soon as their pixels are in
  GL. A recolour's result is freed by `Resources.cpp` right after `new Texture2D(image, …)` copies it.
  No autorelease pool is involved any more. *Before G.2b-1:* the load path used
  `-[UIImage initWithCGImage:]`, **not** `+imageWithCGImage:` — `loadResources` runs
  during `World` construction, before any frame and therefore before any real
  autorelease pool exists, and the shim's fallback root pool is never drained. Using
  the autoreleased form there would keep every decoded texture resident for the life
  of the process. The recolor path itself is per-frame, so it correctly uses the
  autoreleased form and audit row A2's per-frame pool disposes of it.

Native `--recolor-selftest` guards all of this (asset capture, decode sizes, non-zero GL names,
per-colour cache behaviour, and the 10 skin and 10 mask slots filled by name; W.2, it
replaced the web `headless-recolor-test.js`). The probe it drives (`eden_debug_recolor_state`) is
`EDEN_DIAGNOSTICS`-gated like every other probe in `probes.cpp`.

`ManipulateImagePixelData2` (the maskless variant) is implemented too, faithfully
including its quirk of deriving luminance from the blue channel alone. Every call site
of it is commented out in `Resources.cpp`; it is implemented rather than stubbed so the
symbol does not lie about what it does.

## Asset packaging
`native/CMakeLists.txt` ("The bundle: a FLAT directory of assets beside the executable") links every
asset from `media/` (textures, UI, HUD art, models, sounds, music, fonts) flat beside the executable
— the layout Xcode's Copy-Bundle-Resources phase produced — and the iOS target copies the same set
into the `.app`. The bundled map is `Eden.emod`. `screens/` (marketing art) is not shipped.

## Memory note
Decoded textures are RGBA8; since P.15 only textures that ask for mips get a chain (history/gl-shim.md
"Texture uploads"). No compressed texture formats are used — a plausible future memory win, not
implemented (audit row C3).

On top of the GL-side cost, the recolor pipeline keeps ~5.4 MB of **decoded source
pixels** resident: 10 creature skins + 10 masks at 256×256 RGBA8 are ~2.6 MB each, and
the paint/door/icon pairs add ~0.2 MB. That is not removable — `getSkin` recolors on
demand at runtime whenever its cache misses, so the sources have to stay. The original
iOS build paid exactly the same cost.
