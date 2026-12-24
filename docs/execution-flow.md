# Execution Flow, App Lifecycle & Threading

## Purpose
How the app boots, how a frame runs, the game-mode state machine, and which code runs
on which thread.

The live boot and loop are the native port's (next section). The stock iOS shell sections after it
(`main.m`, `EdenAppDelegate`, `EdenViewController`, `EAGLView`, CADisplayLink) describe the 2.1.1
app; those files are seam-excluded on every port target and kept as reference. `World` and
everything below it are shared.

## Native boot and loop (the port; `port/src/`)
- **Boot** (`main()` in `port/src/harness/`): parse `--*` options →
  `SDL_InitSubSystem(EVENTS)` → `SDL_AddEventWatch` (background/terminate save, below) →
  `eden_gl_context_create()` (window + GL context; must precede the engine, because
  `World::World()` issues real GL calls; a failure leaves the engine running headless) →
  `App::boot()` (`port/src/seam/App.cpp`: publishes the screen-metric globals that
  `EAGLView` used to set, builds the `World` (`new World()`) and `startAnimation()`) → input init → settings
  load → either a `--*` harness mode or the interactive loop. The default and saves directories
  come from `eden_platform_documents_root()` (`port/src/eden_app_identity.h`).
- **Interactive loop**: sleep to the Settings fps cap (`eden_get_fps_cap()`; 0 = uncapped,
  vsync-bound), then `pump_events()` (SDL events: quit, focus, resize, input) → `settings_pump()` →
  `eden_native_input_tick()` (queued input, *before* the engine tick that consumes it) →
  `App::drawFrame(true)` → `eden_native_audio_tick()` → `eden_heap_pressure_tick()`.
- **`drawFrame`** (`port/src/seam/App.cpp`): wall-clock `etime`, clamped to
  0.1 s (a harness may fix it), inside an autorelease pool → `world->update(etime)` →
  `world->renderFrame(draw)` (always called, even when not drawing — it owns the WAIT promotion and
  the exit check) → present. The `TRUE` "retina swap" answer of `World::update` is **ignored by
  design**: `IS_IPAD`/`SCALE_*` are the layout point space here, not the resolution.
- **Lifecycle**: `SDL_EVENT_QUIT` and (via the event watch) `SDL_EVENT_WILL_ENTER_BACKGROUND` /
  `SDL_EVENT_TERMINATING` call `App::onPageHide()` — save the open world
  (`eden_app_will_background()`, docs/save-load.md "Save-on-background"), then `stopAnimation()`, then
  `eden_native_audio_suspend(1)` closes all audio (and the iOS session); `SDL_EVENT_DID_ENTER_FOREGROUND` reopens it
  and replays the channels that were playing (port/docs/resources-and-audio.md).
  Focus loss only pauses the loop (`onVisibilityHidden`, no save); focus gain / foreground resume it.
- **Idle branch (QA.8)**: the interactive loop body is `interactive_iteration()` (`port/src/harness/core.cpp`).
  While `!isAnimating()` it draws nothing and calls no `World::update`: it blocks in
  `SDL_WaitEventTimeout(nullptr, 100)` (any event wakes it), pumps events and, in a multiplayer session, runs
  `eden_mp_idle_pump` (`MpWorld::tick` + `MpWorld::update`, the GLDialog modal's path: queues drain, POSVEL goes out,
  edits land and are meshed on the first frame back). Single-player stays frozen. ~10 passes/s (it spun a core at
  91–100 % before). PW.7 / FT.18 add callers to this branch.
- `LOW_MEM_DEVICE` and `LOW_GRAPHICS` are never set on native (a decision, commented above
  `App::boot()` in `main()`), and `eden_low_memory()` stays 0.

## Important files (stock iOS shell)
- `main.m` — trivial `UIApplicationMain`.
- `Classes/EdenAppDelegate.mm` — sets root VC, starts Flurry + Appirater, forwards
  foreground/background to `startAnimation`/`stopAnimation`.
- `Classes/EdenViewController.mm` — owns the `EAGLContext` (ES 1.1), the CADisplayLink
  loop, device-capability detection, and the `World` instance.
- `Classes/EAGLView.mm` — CAEAGLLayer framebuffer management, screen-metric globals,
  touch forwarding to `Input`.
- `Classes/World.cpp` — game-mode dispatch.

## Boot sequence (stock iOS)

1. `MainWindow.xib` instantiates `EdenAppDelegate`, `EdenViewController`, `EAGLView`.
2. `EAGLView initWithCoder:` (runs first) sets the global screen metrics:
   `IS_IPAD`, `IS_RETINA`, `SUPPORTS_RETINA`, `IS_WIDESCREEN`, `SCREEN_WIDTH/HEIGHT`,
   `SCALE_WIDTH/HEIGHT`, `P_ASPECT_RATIO`, and probes for an ES2 context purely to
   decide the far plane: `P_ZFAR=120` if ES2-capable hardware, else `20`
   (in `initWithCoder:`; on the port `App::boot()` sets the screen metrics and the far
   plane is set by `Graphics::setZFAR` per the view-distance setting). **Pitfall:** on a Retina iPhone, `IS_IPAD` is set to `TRUE` —
   the flag really means "2× logical scale", not "is an iPad".
3. `EdenViewController awakeFromNib`:
   - creates the ES1 context, sets `LOW_GRAPHICS` / `LOW_MEM_DEVICE` from
     `physicalMemory` thresholds (~480 MB / ~300 MB, in `awakeFromNib`).
   - `world = new World()`.
4. `World::World()`:
   - `new Resources()` (loads menu textures, audio engine; since Q.3 not the game textures),
   - `tc_initGeometry()` (fills the geometry tables),
   - `new Terrain()` (which creates TerrainGenerator/Liquids/Portal/Firework —
     but **does not allocate the block arrays yet**),
   - `Graphics::initGraphics()`,
   - `new Camera/Player/Hud/FileManager/SpecialEffects/Menu`,
   - starts the menu music. Game starts in `GAME_MODE_MENU`.
   - `FileManager::FileManager()` also calls `fmh_init()` which opens the **bundled**
     default world — `Eden.emod` through `EdenWorldStore` since S.6 (stock: the RLE `Eden.eden`
     and its directory hashmap).
5. `viewWillAppear` → `startAnimation` → CADisplayLink at 60 Hz calling `drawFrame`.

(Stock had a compile-time `JUST_TERRAIN_GEN` mode that turned the app into the offline default-world
generator; it was deleted, see [terrain-generation.md](terrain-generation.md).)

## Frame loop (stock iOS)

`EdenViewController drawFrame` (stock; the port's twin is above):

```
etime = now - last            // wall-clock delta, float seconds
setFramebuffer
world->update(etime)          // returns TRUE => retina framebuffer swap requested
world->render()
presentFramebuffer            // discards depth attachment first
[optional] delete + recreate framebuffer at other scale ("retinaSwap")
```

The retinaSwap dance exists because the menu renders at Retina resolution but the
game world runs at 1× on Retina iPhones for fill-rate reasons; entering/leaving a
world flips the CAEAGLLayer `contentsScale` and the `IS_IPAD/IS_RETINA/SCALE_*`
globals (the tail of `drawFrame`, `World::update` GAME_MODE_WAIT branch,
`World::exitToMenu`). The port ignores the swap (above).

## Game-mode state machine

`World::game_mode` ∈ `GAME_MODE_MENU (0)`, `GAME_MODE_PLAY (1)`, `GAME_MODE_WAIT (2)`.

```mermaid
stateDiagram-v2
    MENU --> WAIT : loadWorld() done (doneLoading==2)
    WAIT --> PLAY : one render() tick (target_game_mode)
    PLAY --> WAIT : exit button (exit_to_menu global)
    WAIT --> MENU : target_game_mode==WAIT
```

- `GAME_MODE_WAIT` is a one-frame buffer state: `World::render()` in WAIT does nothing
  but promote `target_game_mode` — this gives the framebuffer swap a clean frame.
- `exit_to_menu` is a file-static bool in `World.cpp` set by the HUD menu; it is checked
  at the *end* of `World::render()` so teardown never happens mid-frame.
- **Modified from stock (2026-07-30):** those two transitions are the reason
  `render()` is now a one-line wrapper over `World::renderFrame(bool draw)`.
  `renderFrame(FALSE)` draws nothing but still runs the WAIT promotion and the
  `exit_to_menu` check, so a caller that wants to drop a frame's *drawing* (the native
  `drawFrame(false)`; first the web build's frame-rate cap) can do so without wedging a
  loading world in WAIT forever. `render()` itself is behaviourally unchanged.

### update() in PLAY mode (`World::update`)
Order matters and is load-bearing. Ahead of the steps, two port early-outs (modified from stock):
while a `GLDialog` is active only the dialog updates, and while the in-game Settings modal is open
(`menu->showsettings`) only `SettingsMenu` does — the world underneath is frozen. **MP.3b:** before
both, in every game mode, `MpWorld::tick()` pumps a multiplayer session's link, runs its `REGION` pacer
and (before the session world has loaded) drains the world queue into the overlay; and both early-outs
call `MpWorld::update` (step 5c) too, since a session can't freeze: the server keeps talking. Outside a
session both are no-ops ([networking.md](networking.md) "The live world").
1. `etime` clamped to max 1/20 s (physics stability).
2. `cam->update`, `terrain->update` (fire/liquids/fireworks/sky), `hud->update`.
3. `UpdateModels` (creatures) unless dead or `CREATURES_ON==false`.
4. `player->preupdate` — **this is where input is processed and blocks are edited**.
5. `effects->update`.
5a. `UseAction::update()`: finds what the player could use and does it if asked ([player-input-camera.md](player-input-camera.md) "Use").
5b. **`CmdScript::update(etime)` — not stock (D.4c, 2026-10-10):** command-block scripts resume their
   `wait`s and `@step`/`@near`/`@timer` triggers fire. Their edits go through `updateChunks` like a
   build, so they land before this frame's meshing (edit-before-mesh). Using a command block runs
   its script in step 5a. `Terrain::unloadTerrain` (exit, warp, the
   `do_reload` path — never ordinary streaming) calls `CmdScript::reset()`: no run survives it.
   Console jobs (C.1, [console.md](console.md): typed lines still waiting) resume here too;
   `CmdScript::runLine` executes a line at once, in the input phase.
5c. **`MpWorld::update(etime)` — not stock (MP.3b, 2026-10-17):** a multiplayer session's queued world
   events (`SNAPZ`, `ACTION`, `SIGNP`) in server order, into the overlay and the resident window
   (`Terrain::setCellState`), under a 2 ms / 24-chunk budget, plus reconcile. After this frame's local
   edits (4, 5b), before meshing (6), so remote edits are meshed this frame and this frame's landings see
   them. Play only, never while the load pthread runs.
6. `terrain->prepareAndLoadGeometry()` — streaming + chunk re-meshing (CPU). A bulk window
   reload (the `count>140` path) is **spread over several frames** on a fixed per-frame chunk
   budget rather than done inside this one call — modified from stock, 2026-08-13; see
   [world-and-terrain.md](world-and-terrain.md) "Streaming". The save that opens a reload is
   still synchronous and still strictly before the first overwrite; with edits resident the reload
   starts only if it committed (QA.5, docs/save-load.md "When a save fails").
   Each chunk it re-meshes is uploaded (`prepareVBO`, GL, main thread only) right after its own
   `rebuild2()`, so a chunk never waits between mesh and upload (pass timer `u_upload`, nested in `u_mesh`).
7. `horizon::update()` — follows the player, builds the horizon's patch meshes and fills its grid within its budget (its first three frames decode one PNG each) (world-and-terrain.md "The horizon grid"); returns at
   once while it is off.

### render() in PLAY mode (`World::renderFrame`)
1. `Graphics::prepareScene` (clear, perspective).
2. `cam->render` (modelview from player pos/yaw/pitch).
3. `terrain->render` — opaque terrain, doors, golden cubes, sky, portals.
4. `RenderModels` — creatures. `SignRenderer::render()` (D.3b, port) draws signs after the
   opaque pass, before the sorted transparent one.
5. `terrain->render2` — transparent terrain (water/lava/glass/leaves...), flowers.
6. Effects, fireworks, player (the build preview; in third person the fallback body box when the
   creature PODs are not loaded — the Green body itself draws in step 4), HUD last.

Port additions: the 3D pass is bracketed by `R::beginScene/endScene` (render scale: it may draw
offscreen and be composited by a quad; the HUD draws at full resolution — rendering.md "Scene-pass bracket"),
and the in-game Settings modal and an active `GLDialog` draw last, on top.

Note the world-to-GL translation: everything after the chunk passes runs inside
`glTranslatef(-chunkOffsetX*CHUNK_SIZE, 0, -chunkOffsetZ*CHUNK_SIZE)` because world
coordinates are huge (≈65,000) and must be rebased near the origin for float precision.

## World loading flow

`Menu` → `World::loadWorld(name)` — called **every frame** while
loading; `doneLoading` acts as the state: 0 idle → 1 loading → 2 finished. Since QA.7 it is a
`std::atomic<int>` (the thread's store of 2 is a release, so everything it wrote is visible to the main
thread that reads 2; it was a plain `int`, measured racing by TSan), and `Terrain::counter` (the progress the
menu and the MP join window read) is atomic too.

- **Convert first (S.5, port):** a `.eden` or archive is converted to an `.emod` before
  `doneLoading` leaves 0 — `FileManager::convertHeightGate` (the "Convert world" height prompt),
  then one `FileManager::convertStep` time slice per call with "Converting World… N%" on the
  status bar; a failed conversion backs out to the menu with the converter's reason. The load then proceeds on
  the `.emod`. Next, `probeWorldHeight` + `eden_set_world_height` and `eden_set_window_radius`
  size the arrays before `allocateMemory()`.

- Normal devices: `terrain->allocateMemory()` then a **pthread**
  (`loadWorldThread`) runs `terrain->loadTerrain(name, TRUE)` while the main thread
  keeps rendering the menu + progress bar (progress = `terrain->counter /
  CHUNKS_PER_SIDE²`; stock hard-coded 324 = 18×18). QA.7: the handle is kept in
  `World::loadThread` and **joined** first thing in the `doneLoading==2` branch (it was never joined or
  detached: one 16 KB stack leaked per load). QA.14 kept the join instead of detaching: the port's quit
  path also joins (`eden_world_load_join` → `World::joinLoadThread`), so quitting during "Loading World…"
  waits out the load and `main()` never returns under the thread. If `pthread_create` fails the load runs
  inline (it used to leave `doneLoading` at 1 forever).
- **What the thread does not do (QA.14, A2-03).** `World::loadWorld` sets `fm->loadOnThread` before
  `pthread_create`; with it set, `FileManager::loadWorld` skips its opening `Player::reset` and leaves its
  tail to `FileManager::finishLoadOnMain()`, which the `doneLoading==2` branch calls after the join and the
  `eden_load_failed()` check: a new world's first save (`firstSaveOwed`; `saveWorld` → `endDynamics` →
  `Resources::endBurn` reaches audio), `Input::clearAll`, `effects->clearAllEffects`, `hud->worldLoaded`,
  the generator toast. All four raced the main thread, which keeps ticking input, audio and the menu during
  the load. An inline load (warp, reload, `LOW_MEM_DEVICE`, a failed `pthread_create`) has the flag false
  and does all of it inside `loadWorld`, as before. So a new world's `.emod` does not exist until the
  frame the load finishes. The port's `eden_native_input_tick` also skips its per-frame player writes
  (`eden_set_move_input`, fly thrust, crouch) while `eden_world_loading()`.
- `LOW_MEM_DEVICE`: fully synchronous on the main thread (stock only; never set on the port).
- **Pre-flight 256z refusal (2026-08-31, ROADMAP Phase M / M5.3; dead on native):** before
  `allocateMemory()`, if the world is 256z **and** `eden_low_memory()` is set, `loadWorld` reports
  `eden_report_load_failure(name, "TALL_WORLD_LOW_MEM")` and resets `doneLoading`/`menu->loading`
  without touching `Terrain`. Only the retired web page ever set that flag.
- While it loads (`doneLoading` 1 and 2), `World::loadWorld` also decodes and uploads the game texture set (since Q.3
  deferred to world entry on every target, `DEFER_GAME_TEXTURES`) a slice per frame on the main thread
  (`Resources::stepGameTextures`, `GAME_TEX_FRAME_MS` = 5 ms, at least one texture a frame); a load that finishes first
  waits in the loading state for the rest, so the join frame no longer pays the whole ~36 ms. A failed load frees the
  half-built set (`abandonGameTextures`).
- On completion: unload menu textures, `loadGameAssets` (finishes any textures left), reset camera/player,
  `LoadModels` (creatures' POD files), switch to WAIT→PLAY. The K.3-6 "This world uses mods that are off or
  missing" notice (`World::showModsNotice`) is said here, right after `loadGameAssets`, from the new world's
  palette (QA.7, A2-04: it ran at the top of the next `World::update`, i.e. on the load's first frame, reading
  the previous world's palette while the thread's `BlockRegistry::resetWorld` cleared it). Gate: `--mods-selftest` leg 9.
- **The `doneLoading==2` transition does not, by itself, mean the load succeeded** —
  it only means the loader thread returned. `FileManager::loadWorld()` can bail out
  early (a corrupt/truncated save) without populating `Terrain` at all, and nothing
  in the pre-2026-07 state machine distinguished that from a real success. Fixed on
  the port (2026-07-28): the transition checks `eden_load_failed()`
  (`port/src/seam/LoadFailure.{h,mm}`, compiled on every target) and, if set, resets
  `doneLoading`/`menu->loading` and stays in `GAME_MODE_MENU` instead of advancing to
  WAIT→PLAY. Advancing anyway crashes within a frame or two rendering a cleared-but-never-
  repopulated `Terrain`. QA.6: `World::loadWorld` clears the flag where a load starts (it was sticky:
  one bad world refused every later one until restart), and the refusal puts "Could not load this world: <reason>"
  on the menu status bar (`eden_load_failed_reason()`). The refused load is also undone: the window is freed,
  the store closed and the title music restarted. Gate: `--load-fail-selftest`.

Leaving a world with its save goes through **`World::requestExit()`** (K.6-2): the mods' `leave` handlers
(`ModScript::leaving()`), then `fm->saveWorld()`, then `exitToMenu()`; on a failed save it returns false and the
world stays open (QA.5: the HUD shows the Try again / Leave without saving / Stay dialog; Try again calls it again,
so `leave` fires again). The order is load-bearing (rule 7): what a `leave` handler edits or stores must be in that
save. A clean app quit (`SDL_EVENT_QUIT` → `App::onQuit` → `eden_app_will_quit`) runs `leave` and the same save;
going to the background (`eden_app_will_background`), "Leave without saving", a multiplayer exit and a warp do not.

**Mod dialogs (K.7-1b).** `eden.ask`/`eden.input` park the coroutine (`Co::ticket`, "WAIT_UI": no timer, no work budget) and
queue a request; `ModScript::update` shows at most one at its end (`pumpDialogs`). While a `GLDialog` is up `World::update`
returns at its head, so scripts and the game clock stand still. The dialog's callback only **records** the answer
(`g_dlgResults`; no Lua runs there, rule 7); the next frame's `ModScript::update` step 1 resumes the handler, so an
edit it makes in response is meshed that frame like any script edit. If an engine dialog replaces a mod's, the waiter is
resolved `nil, "replaced"` but resumes only once the engine dialog is gone (the world is frozen under it).

**Mod menus (K.7-3a).** `eden.menu`'s screen (`Classes/ModMenuScreen`) is updated in the Console's slot of `World::update`
(after `menu->console->update`, before the sky clocks, which it holds like `hud->inmenu`) and drawn after the Console. The
world runs under it. Its update only **records** what the player did (`ModScript::menuInput` / `menuClosed` push onto
`g_menuEvents`); step 2 of the same frame's `ModScript::update` (`dispatchMenus`, after the world events) runs
`on_action` / `on_close` as handler coroutines, so an edit made in response is meshed that frame. `World::update` closes the
screen when the game leaves play, and `ModScript::closeAll` / `closePack` close it with the states (no `on_close`).

`World::exitToMenu` reverses it: `unloadTerrain`, `UnloadModels`,
`unloadGameAssets` (frees the game textures again since Q.3), `terrain->deallocateMemory()`, reload menu textures, menu music.

## Threading model

| Thread | What runs there |
|---|---|
| Main (stock CADisplayLink; port SDL loop) | Everything during gameplay: update, meshing, VBO upload, render, file streaming I/O, `.emod` commits |
| Load pthread (`loadWorldThread`) | Only `Terrain::loadTerrain` during the initial world load, minus `FileManager::finishLoadOnMain` (QA.14). It writes the window arrays, chunk tables, header/palette/trailer/sky state in `FileManager`/`BlockRegistry`/`SkyCycle`/`Weather`, `player->pos`/`yaw`, `hud->goldencubes`/`justLoaded`, the fog colour and `P_ZFAR` values (plain data, no GL), and creature slots (`LoadModels2`); it opens and reads the `.emod` store (compaction at open included) but never saves. Joined at `doneLoading==2` and at quit. In a multiplayer session that includes reading `MpWorld`'s overlay through the flat branch's landing hook (MP.3a); the overlay is frozen then (nothing merges while `doneLoading==1`), so it is read-only work of the kind the thread already does |
| Stock: NSURLConnection callbacks | Networking delegates (ShareUtil/FileDownload/FileUpload) on the main run loop — seam-excluded on the port |
| Port: one detached `std::thread` per HTTP request | `eden_net_fetch`/`eden_net_post_file` (`Net_native.cpp`) run the backend (AppleNet/WinHTTP/libcurl) there; the main thread polls the job (`WorldBrowser`/`WorldShare`) |
| Port: the multiplayer network thread (one `std::thread` per `MpSession`, `port/src/net/`, MP.2) | connects, reads/writes the socket, frames lines, inflates `SNAPZ` and classifies lines into plain data on mutex-guarded queues; never touches engine state. The main thread drains with `drainSide`/`drainWorld`. Started by the join flow (`port/src/seam/MpLink_native.cpp`, MP.3b; `MpWorld::tick` pumps it each frame), stopped (joined) when `MpWorld::endSession`/`dropLink` releases the link. `--mp-replay` feeds recorded lines with no thread |
| Port: server-list probe workers (`port/src/net/ServerList`, ≤ 8) and matchmaker fetch threads (`MatchFetcher`, one per address, ≤ 8) | turn an `INFO` reply or a matchmaker `LIST` reply into plain results; never touch engine state. A cancelled multiplayer connect is detached, not joined, and finishes alone, touching only its own `MpSession` |
| Port: SDL's audio device thread | mixes the `SDL_AudioStream`s that `eden_native_audio_tick()` feeds from the main thread; no engine code runs there |

There is no meshing or column-decode worker: the dormant `MeshPool` was deleted in SM.8
(docs/rendering.md "Off-thread meshing").

Historically there was a chunk-building background thread and a column-streaming
thread — the chunk-building thread is gone (CUT.13) and the streaming one is commented out in
`World.cpp`, with the author's own race-condition annotations left in place. The `rt*` double-buffered chunk fields went in SM.8, and the `chunksToUpdateImmediatley` upload list
(a second window scan) went later.
**Caution:** the load pthread *does* touch the same chunk table the render thread reads
(`doneLoading` handshake is the only synchronization; there are no locks). Don't add
work to the loading thread without understanding this. The rule for anything a load must do: if the
main thread reads or writes it while the menu is up (touches, HUD widgets, effects, audio, anything
`World::update`/`Menu` ticks), it goes in `FileManager::finishLoadOnMain`, not in `loadWorld`'s body.
CI's `tsan` job (QA.7) enforces it with `halt_on_error=1`; since QA.14 `port/tools/tsan-suppressions.txt`
has no engine lines (only `--mp-selftest`'s mock server). TSan sees only what its legs run, so the list
of thread writes in the table above is what was read in code, not what was proved race-free.

## Common pitfalls
- Anything GL (VBO creation, texture loads) must stay on the main thread; the load
  thread only fills CPU-side arrays and marks chunks dirty.
- `World::update` returning `TRUE` means "swap retina framebuffer", not an error.
- `etime` is real time; long hitches are clamped to 50 ms in PLAY but *not* in menu code
  (the native loop's 0.1 s clamp is the only bound there).
- The app has no pause/resume state beyond stopping the loop. Stock did not save on
  backgrounding; the port does (and on window close) — docs/save-load.md "When saves happen".

## Safe vs. risky to modify
- **Safe:** frame-rate interval, device-capability thresholds, adding update/render
  steps at the end of the PLAY branches.
- **Caution:** reordering the update steps (streaming depends on player position being
  final; meshing depends on edits being done), the WAIT-state handshake, the retina
  swap, anything touching `doneLoading` (including its now load-failure-gated
  transition, see "World loading flow" above).
