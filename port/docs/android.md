# Android: the platform differences

Android compiles the same sources as every other target. It is an arm64-v8a build for Android 11 and later (API 30), landscape only;
x86_64 is built too, for the emulator. Both come from `.github/workflows/android.yml`, the only place the target is built.
**State:** a library, not yet an installable APK.

## Shape of the build
- `native/CMakeLists.txt`'s `if(ANDROID)` blocks, configured with the NDK's toolchain file. The engine is a **shared library**,
  `libmain.so`; SDL's Java activity loads it after `libSDL3.so` and calls its exported `SDL_main` (`main()`, renamed by `SDL_main.h`).
- That call comes on a thread SDL makes, not on Android's UI thread. It is the engine's main thread: GL and engine state stay on it.
- `eden_headless` (`native/android/headless_main.cpp`) runs the same library from `adb shell`, with no APK and no Java VM. SDL's
  storage call crashes there (`eden_android_files_dir()` guards it), so pass `--docs=` and `--bundle=`. `.github/scripts/android-headless.sh` runs `--stage1` that way.
- Assets are copied into `<build>/bundle`, apart from the libraries. At run time they are read from `<internal storage>/bundle`.
- OpenGL ES 3.0, linked directly (`libGLESv3`), with no entry-point loader. No HTTP backend: Get Worlds is not offered.

**`char` is signed by flag.** arm64 Android (and arm64 Linux) make plain `char` unsigned; every other target makes it signed, and
the engine relies on that. `-fsigned-char` is on for every target, and `eden_prefix.h` has a `static_assert` for it. The x86_64
emulator can't show this fault, because `char` is signed there anyway.

**`far` is defined as itself.** The NDK's `zconf.h` otherwise defines it as nothing, and any variable called `far` after
`<zlib.h>` stops compiling.

## Which macro
| Macro | Meaning |
|---|---|
| `EDEN_PLATFORM_MOBILE` | iOS and Android answer alike |
| `EDEN_GL_ES_DIALECT` | the GL context is ES 3.0 (both phones) |
| `EDEN_PLATFORM_IOS`, `EDEN_PLATFORM_ANDROID` | only that one |

## Every platform site and its Android answer
| Site (`port/src/`) | What it decides | Android |
|---|---|---|
| `harness/core.cpp` `default_bundle` | asset root | its own: internal storage `/bundle` |
| `harness/core.cpp` `default_docs` | save folder | its own: internal storage `/Documents` |
| `harness/core.cpp` `migrate_legacy_saves` | rescue of old macOS saves | shared non-Apple path; finds nothing |
| `harness/main.cpp` `SDL_main.h` | SDL supplies the entry point | as iOS |
| `harness/main.cpp` `arg_error_exit` | a bad option ends the process | its own: returns, because SDL's activity must not be `exit()`ed under |
| `harness/main.cpp` `emod-last-run.log` | the log is always a file | as iOS |
| `harness/main.cpp` `eden-args.txt` | one-launch arguments | iOS only |
| `harness/main.cpp` `exit`/`_Exit` after `main` | iOS keeps the process alive | iOS only: Android returns |
| `harness/main.cpp` `--touch-selftest` window, detected touch | a phone has a screen and fingers | as iOS |
| `harness/mode_packs.cpp`, `mode_shots.cpp`, `mode_ui.cpp` | fixtures, render scales, preset values in tests | as iOS |
| `harness/mode_weather.cpp` | Atmosphere may default to Off | iOS only (its Air 2 list) |
| `harness/mode_audio.cpp`, `mode_perf.cpp`, `seam/SimpleAudioEngine_native.cpp` | Apple audio session, thread QoS | Apple only |
| `render/gl/framework/GLES/gl.h` | GL header | its own: `<GLES3/gl3.h>` |
| `render/gl/gl_context_native.cpp` context request, VAO and point size, depth discard, version ladder, loader | ES 3.0 or desktop core | ES |
| `render/gl/gl_context_native.cpp` window flags, `EDEN_WINDOW_DISPLAY` | full screen, no window manager | as iOS |
| `render/gl/gl_context_native.cpp` present guard, view colour format | SDL's UIKit view draws to a renderbuffer | iOS only: Android presents framebuffer 0 |
| `render/gl/gl_programs.cpp`, `gl_state.cpp`, `gl_renderer.cpp`, `gl_textures.cpp` | shader preamble, `glDepthRangef`, unsized L/A formats | ES |
| `seam/App.cpp` `eden_native_thermal_state` | thermal state | -1 (unknown), as on desktops |
| `seam/DisplayProfile.cpp` Air 2 hardware list | 75% scale, 30 fps defaults | iOS only |
| `seam/DisplayProfile.cpp` `eden_device_class` | option lists, memory caps | its own: `mobile_low` at 3 GB or less, else `mobile`; never `mobile_high` |
| `seam/Input_native.cpp` keyboard height, keep-visible area | the on-screen keyboard covers a field | iOS only: `eden_text_input_keyboard_top()` answers 0 on Android, so a field can be covered |
| `seam/Input_native.cpp` `eden_pick_zip_available` | install a mod from a file | as iOS: not offered |
| `seam/WindowState_native.cpp` | window size, Quit button | as iOS |
| `seam/Prefs_native.cpp` | prefs file | its own: internal storage `/prefs` |
| `seam/HeapProbe_native.cpp` | memory probe | `/proc/self/status`; live bytes read as resident memory (no `mallinfo2`) |
| `shim/foundation/eden_fs.cpp` `eden_fs_move_new` | rename that never replaces | as Linux: `renameat2`; its `link()` fallback is untested in an app's storage |
