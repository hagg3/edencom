# Third-Party & Vendored Code

Licensing overview: Emod as a whole is GPL v3 (`COPYING`; `NOTICE` section 0). Everything below must be GPL-compatible
to ship in a combined binary (zstd BSD, SGI FSL B, ISC, zlib, MIT: yes). The PowerVR SDK, whose licence was doubtful, was removed in LG.7 (2026-10-27).

Roughly half the files in `Classes/` are vendored libraries. Treat them as read-only
dependencies; none have been meaningfully forked except where noted. **Not everything here is
compiled by the port**: what builds is `port/tools/engine-sources.txt`
(the stock files the port replaces or never compiled, e.g. `SimpleAudioEngine.mm`, `Texture2D.mm`, `md5.c`,
`Appirater.mm` and `PVRTglesExt.cpp`, live in `archive/stock-unbuilt/`; the never-called PowerVR modules
Print3D, Shell, Background, ShadowVol, TriStrip and Geometry were deleted in G.1, and the rest of the SDK in LG.7).

| Component | Files | Role | Notes |
|---|---|---|---|
| ~~**PowerVR SDK (PVRT tools)**~~ | ~~`PVRT*.cpp/.h`~~ | **Removed (LG.7, 2026-10-27).** It loaded and animated the creature `.pod` models (`CPVRTModelPOD`) and supplied the math types (`PVRTVec/Mat`). Replaced by Emod's own `Classes/CreatureModel.{h,cpp}` (reads `.edm`, converted offline by `port/tools/pod2edm.py`) and `Classes/VecMath.h`, bit-identical to the SDK's results ([entities-and-creatures.md](entities-and-creatures.md)). The `.pod` art in `media/models/` is Eden's, not the SDK's, and stays as the conversion source. The stock-only `PVRTglesExt.cpp`/`PVRTSingleton.h`/`PVRTools.h` remain in `archive/stock-unbuilt/`. |
| **CocosDenshion** | `CocosDenshion.*`, `CDAudioManager.*`, `CDOpenALSupport.*`, `CDConfig.h`, `SimpleAudioEngine*` | OpenAL audio engine (effects) + AVAudioPlayer (music) | Stock links it as the prebuilt `libCocosDenshion.a`; the C++ wrapper (`SimpleAudioEngine.mm`, namespace `CocosDenshion::`) sits over it. *Port:* none of it is compiled; `Classes/SimpleAudioEngine.h` stays the contract and `port/src/seam/SimpleAudioEngine_native.cpp` implements it ([resources-and-audio.md](resources-and-audio.md)). |
| **cocos2d fragments** | `CCDirector/CCCamera/CCScheduler/CCConfiguration.cpp`, `ccFPSImages.c` | Support code the C++ SimpleAudioEngine port dragged in | Not a real cocos2d integration — the game has its own loop. Not compiled by the port. |
| **Texture2D** | `Texture2D.mm/.h`, `OpenGL_Internal.h` | Apple's classic texture + string-texture class | Extended with `drawSky` etc. — this one *is* locally modified. *Port:* seam-excluded; `port/src/seam/Texture2D.cpp` (stb_image decode) and `port/src/seam/TextRaster_native.cpp` (string raster) replace it. |
| **MESA GLU port** | `glu.h`, `glue.c`, `project.c`, `registry.c`, `error.c`, `gluos.h`, `gluint.h`, `docs/reference/la-map.c` | `gluPerspective`, `gluUnProject` (block picking), `gluLookAt` | SGI Free Software License B headers. |
| **zlib helper** | `zpipe.c/.h` | Deflate/inflate streams | Only caller is the unreachable `Menu::loadShared` (the sharing chain); still compiled until that is removed. |
| **zstd 1.5.7** | `port/src/shim/vendor/zstd/` (`zstd.c`, `zstd.h`, `zstd_errors.h`, `LICENSE`) | Per-column codec for `.emod` (`EdenWorldStore`) | **Added after the import.** Single-file amalgamation, BSD-3-Clause (take BSD, not GPLv2; the notice in `LICENSE` must ship in binary distributions). ONE pinned copy on every target — byte-identical `.emod` output depends on it. Built without the dictionary builder, threading, legacy decoders and asm; CMake (`port/tools/engine-sources.txt`) also compiles out the strategies above level 3's (dfast), so **the engine encodes only at the low levels** (level 19 is `emod.py`'s job). Regenerate with `port/tools/vendor-zstd.sh`. Native include path puts `port/src/shim/vendor/zstd/` first so Homebrew's header is never picked up. |
| **Lua 5.4.9** | `port/src/shim/vendor/lua/` (the core + base/coroutine/string/table/math/utf8 `.c`/`.h`, `LICENSE`, Emod's `lua_onefile.cpp`) | Sandboxed mod scripts (K.4, `Classes/ModScript`, [scripting.md](scripting.md)) | **Added after the import.** MIT (notice in `NOTICE`). Unmodified upstream files; io/os/package/debug, `linit.c` and the `lua`/`luac` programs are deliberately not vendored. Compiled as ONE C++ TU (`lua_onefile.cpp`) so Lua errors are C++ exceptions. No JIT: interpreted, iOS-legal. Refresh with `port/tools/vendor-lua.sh <unpacked lua-5.4.x>` (check the tarball's sha256 against lua.org first; 5.4.9 = `2335b6c5…`). |
| **Kenney Voxel Pack** | `port/tools/fixtures/packs/wonders/textures/*.png`, `port/tools/fixtures/packs/wonders/CREDITS.txt` | Base art of the bundled Wonder Blocks example pack (not loaded by default) | **Added after the import.** CC0 1.0. 48x48 originals (mirror: github.com/minetest-mods/voxelpack_by_kenney; only Kenney's 48x48 tiles are used, not the mirror's other-source files) scaled to 32x32 by `port/tools/wonders-pack-art.py`; `paint_brick.png` is a derived paintable grey, `gold_ore.png` stone + the gold overlay; the icons drawn over them are Emod's own (`ICONS` in that script). |
| **Kenney Input Prompts Pixel 16x** | `port/tools/pad-glyphs-src.png` (the pack's `tilemap_packed.png`, unmodified), `media/ui/pad_glyphs.png`, `Classes/PadGlyphs.h`, `media/ui/KENNEY-LICENSE.txt` | Controller button pictures in the menus | **Added after the import.** CC0 1.0, version 1.0, from Kenney's own OpenGameArt upload (zip sha256 `b0b41fc4…`). Generated: edit the tile map in `port/tools/pad-glyphs.py`, never the PNG/header. The PlayStation, Xbox and Switch symbols are their owners' trademarks: use them only to name the player's own buttons. |
| **Rain loop (Ylmir)** | `media/new_sound/rain_ambience.mp3`, `media/new_sound/CREDITS-weather.txt` | Ambience layer 4: the rain bed (AT.2d) | **Added after the import.** CC0 1.0, from OpenGameArt "Rain (loopable)" (`1.mp3`), re-encoded to 96 kbit/s. |
| **Thunder x3 (generated)** | `media/new_sound/thunder_0[1-3].mp3` | `S_THUNDER` one-shots (AT.4) | **Synthesised in-house** with ffmpeg (filtered brown noise); no third-party audio, so no licence row needed beyond this note. || **Chat blip (generated)** | `media/new_sound/chat_blip.mp3` | `S_CHAT`, another player's chat line | **Synthesised in-house** with ffmpeg (two sine notes); no third-party audio. |
| **Lucide icons** | `media/ui/ui_icons.png`, `Classes/UIIcons.h`, `media/ui/LUCIDE-LICENSE.txt` | GL UI icon atlas (58 glyphs; 40 of them are the names a mod's `eden.menu` may use, K.7-3a), rasterised offline by `port/tools/ui-icons.py` from the paths in `port/tools/eden-icons.js` | ISC; the notice ships beside the atlas. Generated: edit the tool's `ICONS` list, never the PNG/header. |
| **dr_mp3 / dr_wav (dr_libs)** | `port/src/shim/vendor/dr_mp3.h`, `dr_wav.h` | MP3 / WAV decode for the audio seam | **Added after the import.** Single-header, public domain / MIT-0 (no attribution required). |
| **md5** | `md5.c/.h` | Preview-screenshot hash | Public-domain RSA-derivative implementation. *Port:* `port/src/shim/foundation/md5.cpp` replaces it. |
| **Appirater** | `Appirater.mm/.h` | "Rate this app" prompt | Called from the app delegate. Not compiled by the port. |
| **Flurry** | `[Flurry startSession:...]` in the delegate | Analytics | The binary lib (`libFlurry_6.0.0.a`) the Xcode project names is not in this repo, so the stock target cannot link as-is. Session key is hard-coded in `EdenAppDelegate.mm` (seam-excluded on the port). |
| **TestFlight** | `archive/stock-unbuilt/Eden/libTestFlight.a` (not public) | Beta crash reporting | All call sites commented out; the .a remains linked in the project. |

## Non-compiled material in the repo
- `docs/reference/MROB.txt`, `docs/reference/Eden_file_format.txt` — file-format documentation (see
  [eden-file-format.md](eden-file-format.md)).
- `docs/reference/EdenDesignDoc.pdf`, `docs/reference/sound_design_draft.pdf`,
  `archive/proto-screenshots/` — historical design artifacts.
- `docs/reference/pitofoldcode.txt` — a dump of deleted code the author kept.
- `archive/crashes/` — App Store crash logs from 1.1.1 (interesting archaeology for the
  threading bugs that led to the current single-threaded design).
- `archive/stock-unbuilt/tools/AtlasTool` (looks like the texture atlas builder) and `.../tools/eden2` (Java;
  `src/` holds the `List2.java`/`UploadMap2.java` server code, see [networking.md](networking.md)). Moved
  from the root 2026-11-10 with the stock `.xib`s, plists, `iPad/`, `Eden/` and `dummycert.pem`; `archive/`
  is not in the public mirror.
- `archive/Eden-mac/` — an experimental Mac project (`main.c` is a stub); unexplored.
- The upstream source tree (Ari Ronen's repository; provenance in
  `WORKING/feature-archaeology-2026-10-13/sweep-findings.md`) also carries `edenweb/` (the Java server),
  `jetty9/`, `javaworkspace/`, `flurry/`, `RunAndGun/`, `Eden_mac/`, `old website/` and `Classes *.zip`
  snapshots; none of them were imported into this repo.

## Guidance
- Don't "clean up" CocosDenshion warnings; upstream fixes exist and local edits
  make diffing impossible.
- The hard iOS dependencies are OpenGL ES 1.1, NSFileHandle/NSData (FileManager), Texture2D
  (UIKit image loading), CocosDenshion (OpenAL), and UITouch handling — see
  [engine-vs-game.md](engine-vs-game.md) for the seam map. The native port covers every one of them
  with a seam or shim (`../port/CLAUDE.md`).

## Which "original" source tree this is
The original-Eden checkout used for archaeology is Ari Ronen's last commit `23121e6` (2015-03-09) plus four
2018 community commits (`aa224c6`, `4344e0e`, `b66d89e`, `40bcaae`: "Runs in Xcode", new burning
behaviours, a larger light range, an autosave, larger-iPhone fixes). Emod's tag `pristine-engine` is a
*different* community 2.1.1 build (`FLY_MODE=true`, `P_ZNEAR .012f`, the `app2`/`files2.edengame.net` URLs,
no `Autosave.mm`); 20 files differ. Anything sourced from those 2018 commits is a community change, not
Ari's. Details: `WORKING/feature-archaeology-2026-10-13/sweep-findings.md`.
