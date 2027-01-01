# Android: the platform differences

Android compiles the same sources as every other target. It is an arm64-v8a build for Android 11 and later (API 30), landscape only;
x86_64 is built too, for the emulator. `.github/workflows/android.yml` builds both, and is the check that counts.
**State:** a debug APK that boots; there is no release build yet.

## Shape of the build
- `native/CMakeLists.txt`'s `if(ANDROID)` blocks, configured with the NDK's toolchain file. The engine is a **shared library**,
  `libmain.so`; SDL's Java activity loads it after `libSDL3.so` and calls its exported `SDL_main` (`main()`, renamed by `SDL_main.h`).
- That call comes on a thread SDL makes, not on Android's UI thread. It is the engine's main thread: GL and engine state stay on it.
- **It can't run from `adb shell` without an APK**, headless or not. With no Java VM, SDL's storage and gamepad calls crash and
  `SDL_PollEvent` never returns: the semaphore it waits on is made by SDL's Java start-up. Test modes need the installed app.
- Assets are copied into `<build>/bundle`, apart from the libraries, and packaged under `assets/bundle/` in the APK.
- OpenGL ES 3.0, linked directly (`libGLESv3`), with no entry-point loader. HTTP goes through Java ("Internet").

**`char` is signed by flag.** arm64 Android (and arm64 Linux) make plain `char` unsigned; every other target makes it signed, and
the engine relies on that. `-fsigned-char` is on for every target, and `eden_prefix.h` has a `static_assert` for it. The x86_64
emulator can't show this fault, because `char` is signed there anyway.

**`far` is defined as itself.** The NDK's `zconf.h` otherwise defines it as nothing, and any variable called `far` after
`<zlib.h>` stops compiling.

## The app (`native/android/`)
- A Gradle project that compiles only Java and packages what the workflow built: both libraries, the bundle, and SDL's own
  Java from the **same SDL checkout** as `libSDL3.so` (SDL refuses to start if the two versions differ).
- `EmodActivity` extends `SDLActivity`. Its `main()` runs on SDL's thread, before the engine's:
  - **Assets become real files**, because the engine opens files by path. They are copied to `<internal storage>/bundle` on the
    first launch, after every install, and when a file's size is wrong. The copy is made in `bundle.partial` and renamed.
    A copy that takes over a second shows its progress.
  - **Arguments:** the intent extra `args` becomes `EDEN_ARGS`, **in debug builds only**. Any app can start an exported
    activity, so a release build ignores it. `adb shell "am start -n <package>/io.github.hagg3.emod.EmodActivity --es args '--headless --stage1'"`.
- **The process ends with the activity.** The engine can't start twice in one process, and `SDLActivity` would leave the
  finished one alive for the next launch to trip over, so `EmodActivity.onDestroy` ends it, after giving the engine up to 3 s to
  save and stop. See "Leaving and coming back".
- **The manifest alone sets the orientation** (landscape, either way up). `EmodActivity` drops SDL's own request, which copies the
  window's shape at creation and so locked the app in portrait when it started before the screen had turned.
- Worlds, prefs, `Packs/` and `Documents/emod-last-run.log` are in internal storage. The log ends with `[eden] exit rc=N`, since
  `am start` returns no exit code. In a debug build, `adb shell run-as <package> cat files/Documents/emod-last-run.log` reads it.
- Package `io.github.hagg3.emod`; a debug build adds `.debug`, so both can be installed. `debug.keystore` is committed so that
  each debug build updates the last one and keeps its worlds. `versionCode` comes from `VERSION.txt`: 0.11 is 1100.
- Android's backup is off: it has a size cap that worlds exceed.
- `.github/scripts/android-emulator.sh` installs the APK on an emulator (CI: API 30 and 36, x86_64), checks the first launch, runs
  `gates.sh android`, then checks the repair of an emptied asset and `--shot`. The gates are the iOS simulator's set plus loading a
  world Linux wrote (the same geometry checksum, and no second world made) and the HTTP backend. Each runs through `android-run.sh`, which takes the engine's options and returns
  its log and exit code, and also works against a phone on `adb`. A new emulator applies its overlays some seconds after boot, which makes Android
  make every activity again and so restarts the app: the script waits for that first.
- `.github/scripts/android-lifecycle.sh` (run by the script above, or by hand against a phone) opens a world, places a block, and
  leaves in each of the ways below; the block has to be there at the next launch. One case ends the app with no warning and expects
  the block to be missing, so the check is known to be able to fail.

## Leaving and coming back
SDL sends pause and resume from `onStop` and `onStart`, and handles them on the engine's thread, in its event pump. So the save runs
where every other save does (`eden_lifecycle_event_watch`), just after `onStop` has returned. The log has a
`[eden] leaving the app: save status N, T ms` line for each time (0 = saved, 1 = no world open).

| What happens | What the app does |
|---|---|
| Home, another app, lock, a call | saves, then the engine's thread sleeps until the app is back. A multiplayer session's network thread keeps answering the server until Android freezes the app |
| Android ends the process in the background | nothing to do: it was saved; the next launch starts at the menu |
| Closed from Recents | it was saved on leaving. Android usually kills the process at once; if not, it saves again (a mod's `leave` runs) and ends |
| Low memory | saves and frees decoded sounds. The notice Android sends on every departure (`TRIM_MEMORY_UI_HIDDEN`) is ignored |
| The activity must be made again (an overlay or theme change) | saves and ends, and `RestartActivity` opens the app again at the menu |
| The GL context is gone on return | SDL makes an empty one and sends `SDL_EVENT_RENDER_DEVICE_RESET`; the engine stops drawing and `RestartActivity` opens the app again, with a message. `--lose-context` causes it |
| Left while a world loads | nothing is unsaved; loading goes on after the return |

`RestartActivity` has a process of its own (`:restart`), because the old one has to be gone before the app can start.

## Internet
- **HTTP** (Get Worlds, Get Mods, Share) is `HttpURLConnection` in `Http.java`, called through JNI by
  `seam/NetAndroid_native.cpp`, so no HTTP or TLS library is cross-built. Each request runs on its own worker thread, which
  attaches to the Java VM for the call and detaches after it. Only bytes cross: no engine state.
- A thread Java did not start sees only system classes, so `Http` is looked up on the engine's main thread, in
  `eden_net_backend_available()`, before any worker exists. Addresses cross as UTF-8 bytes: JNI's strings can't hold all of UTF-8.
- Redirects are followed by hand (Java's own never go from http to https). `Accept-Encoding: identity`, or Android asks for
  gzip, unpacks it itself and drops the length the progress bar needs. A cancel is seen between reads; a silent connection
  takes its 30 s timeout to notice, and nothing waits for it.
- **Plain http** is refused by Android except where `res/xml/network_security_config.xml` lists the host: only `edengame.net`,
  whose `app`, `app2`, `files` and `files2` servers answer nothing else. A Get Mods catalogue set to another `http://` address
  fails, as on iOS. `src/debug/` has a copy that also lists `127.0.0.1`, for the selftest.
- **Multiplayer** (the server list, matchmakers, joining) uses plain sockets, as everywhere: no Java, and the rule above
  does not apply to it.
- Check: `--http-selftest` against `port/tools/http-gate.py --adb`, which serves from the machine running adb.

## Back, the keyboard and the screen's edges
- **Back** (button or gesture) reaches the engine as the `AC_BACK` key and does what Escape does, whatever the menu key is bound to
  (`back_button()`, `seam/Input_native.cpp`): it closes what is open, opens the pause menu in play, and leaves the app from the home screen.
- **The keyboard:** the window is `adjustNothing`, so Android moves nothing. SDL's own way, letting Android pan the window, follows the
  place where typing began and not a field that moves. `EmodActivity` reports the height the keyboard covers (`nativeKeyboard`), and
  `android_keyboard_tick()` answers with how far to lift the picture: the field and its keep-visible rect, as SDL does on iOS. Screens that
  lay themselves out above the keyboard (the Console, the server form) are lifted only if the field itself is still covered. The surface view is moved, so
  touches still land where the picture shows. A keyboard the player puts away ends the typing; one that
  goes by itself just after typing began (Android 16, when two dialogs follow each other quickly) is asked for once more. Log: `[eden-input] keyboard N of H px, field A..B, lift L`.
- **Safe area:** SDL counts Android's gesture zones as unsafe even with the system bars hidden. `EmodSurface` keeps that at the sides
  (the Back gesture and round corners) and drops it at the top and bottom, where only a camera cutout counts.
- **Edge swipes:** in play the whole screen is excluded from the Back gesture, so a drag that starts at an edge moves the camera. Over a menu
  the gesture is Back.
- `android-lifecycle.sh` checks Back on the home screen, and types into a dialog with the keyboard up.

## Files in and out
App storage is private, so the system's file picker is the only way a player's files get in or out.
- **Where:** *Import* on My Worlds (`.emod`, `.eden`, `.gz`, `.zip`), *Share > Export* (the save picker, with the file's name
  filled in) and Mods > *Install from file...*.
- **How:** `seam/Input_native.cpp` calls `EmodActivity.pickFile` through JNI. The picker answers with a `content://` URI and the
  engine opens paths, so Java copies the picked file to `cache/picked/` under its own name, on its own thread, and answers through
  `nativePicked`, which only stores the answer. SDL's own dialogs are not used: its save dialog can't suggest a name.
- **Import** moves that copy into `Documents/` under a free name (`FileManager::importWorldFile`): an `.emod` is adopted into
  `Worlds/` at once, a `.eden` or archive is converted on Play. A file that is no world is removed.
- **Export** writes to `Documents/Exports/` as elsewhere, the picker copies it out, and that copy is deleted, also on Cancel.
- Coming back to the app past an open picker counts as Cancel. With *Don't keep activities* on, opening the picker closes the
  game (the world list holds nothing unsaved), so nothing is picked.
- Without a phone: `EDEN_TEST_PICK=<file>` and `EDEN_TEST_SAVE_DIR=<dir>` stand in for the two world pickers on any desktop (the
  picked file is consumed). Gate: `--folders-selftest`'s import checks.

## Which macro
| Macro | Meaning |
|---|---|
| `EDEN_PLATFORM_MOBILE` | iOS and Android answer alike |
| `EDEN_GL_ES_DIALECT` | the GL context is ES 3.0 (both phones) |
| `EDEN_PLATFORM_IOS`, `EDEN_PLATFORM_ANDROID` | only that one |

## Every platform site and its Android answer
| Site (`port/src/`) | What it decides | Android |
|---|---|---|
| `harness/core.cpp` `default_bundle` | asset root | its own: internal storage `/bundle`, filled by `EmodActivity` |
| `harness/core.cpp` `default_docs` | save folder | its own: internal storage `/Documents` |
| `harness/core.cpp` `migrate_legacy_saves` | rescue of old macOS saves | shared non-Apple path; finds nothing |
| `harness/main.cpp` `SDL_main.h` | SDL supplies the entry point | as iOS |
| `harness/main.cpp` `arg_error_exit` | a bad option ends the process | its own: returns, because SDL's activity must not be `exit()`ed under |
| `harness/main.cpp` `emod-last-run.log` | the log is always a file | as iOS |
| `harness/main.cpp` `eden-args.txt` | one-launch arguments | iOS only: Android has the intent extra `args` |
| `harness/main.cpp` `exit`/`_Exit` after `main` | iOS keeps the process alive | iOS only: Android returns, and logs `[eden] exit rc=N` |
| `harness/main.cpp` `--touch-selftest` window, detected touch | a phone has a screen and fingers | as iOS |
| `harness/mode_packs.cpp`, `mode_shots.cpp`, `mode_ui.cpp` | fixtures, render scales, preset values in tests | as iOS |
| `harness/mode_weather.cpp` | Atmosphere may default to Off | iOS only (its Air 2 list) |
| `harness/mode_audio.cpp`, `mode_perf.cpp`, `seam/SimpleAudioEngine_native.cpp` | Apple audio session, thread QoS | Apple only |
| `render/gl/framework/GLES/gl.h` | GL header | its own: `<GLES3/gl3.h>` |
| `render/gl/gl_context_native.cpp` context request, VAO and point size, depth discard, version ladder, loader | ES 3.0 or desktop core | ES |
| `render/gl/gl_context_native.cpp` window flags, `EDEN_WINDOW_DISPLAY` | full screen, no window manager | as iOS |
| `render/gl/gl_context_native.cpp` present guard, view colour format | SDL's UIKit view draws to a renderbuffer | iOS only: Android presents framebuffer 0 |
| `render/gl/gl_programs.cpp`, `gl_state.cpp`, `gl_renderer.cpp`, `gl_textures.cpp` | shader preamble, `glDepthRangef`, unsized L/A formats | ES |
| `seam/DisplayMode_native.cpp`, `seam/Input_native.cpp` look trace | window units to points | its own: window units are pixels, so sizes and safe insets are divided by the display scale |
| `render/gl/gl_stream.cpp` upload path | map a ring range, or `glBufferSubData` | its own: `glBufferSubData` (on Adreno 619 each map cost a pass over the whole ring: 3.5 fps menu); `--stream=map` and `--stream-ring=KB` compare |
| `harness/core.cpp` `graphics_lost`, `gl_context_native.cpp` `--lose-context` | the GL context lost while the app was away | its own: the app starts again; no other target sends the event |
| `seam/NetAndroid_native.cpp` | the HTTP backend | its own: Java, through JNI ("Internet") |
| `harness/mode_browser.cpp` `--http-selftest` | plain http to an unlisted host is refused | its own: only Android's rule is ours to check |
| `seam/App.cpp` `eden_native_thermal_state` | thermal state | -1 (unknown), as on desktops |
| `seam/DisplayProfile.cpp` Air 2 hardware list | 75% scale, 30 fps defaults | iOS only |
| `seam/DisplayProfile.cpp` `eden_device_class` | option lists, memory caps | its own: `mobile_low` at 3 GB or less, else `mobile`; never `mobile_high` |
| `seam/Input_native.cpp` keyboard height, keep-visible area | the on-screen keyboard covers a field | both, each with its own source: `IOSKeyboard_native.mm`, or `EmodActivity` through JNI; Android lifts the picture itself (above) |
| `seam/Input_native.cpp` `g_systemBack`, `kCommandPlaying` | the `AC_BACK` key is the Back button; edge swipes in play | its own |
| `seam/Input_native.cpp` `eden_pick_*` | the system file dialogs: a mod from a file, world import and export | its own: `EmodActivity`'s picker ("Files in and out"); iOS offers none, desktops only the mod dialog |
| `seam/WindowState_native.cpp` | window size, Quit button | as iOS |
| `seam/Prefs_native.cpp` | prefs file | its own: internal storage `/prefs` |
| `seam/HeapProbe_native.cpp` | memory probe | `/proc/self/status`; live bytes read as resident memory (no `mallinfo2`) |
| `shim/foundation/eden_fs.cpp` `eden_fs_move_new` | rename that never replaces | `renameat2` as on Linux; without it check-then-rename, because apps may not `link()` (`--base-selftest` runs both and prints which one the storage takes) |
