# Save / Load Pipeline

> ## Stage S / S.8 (2026-10-11): `.eden` is no longer created, played or saved
> **Every world is an `.emod`.** A `.eden` (or `.eden.gz` / `.gz` / `.zip`) is only ever a *source*: it is listed,
> flagged, and converted to `<stem>.emod` when played (S.5d, on every target); the
> `.eden` is never opened for update. `.emod` → `.eden` / `.eden.gz` **export** stays (Share › Export, `--export`,
> and the upload path). Deleted with S.8: `g_world_format` and its Settings toggle, `--world-format=` (still
> *accepted*, ignored), `EDEN_NO_CONVERT`, the `.eden` branch of `saveWorld`/`loadWorld`, `saveColumn`,
> `saveCreatures`/`LoadCreatures`, the pre-v1 `convertFile`, the B5 rollback journal + whole-file scratch copy
> + `recoverInterruptedSave`, and `--save-inplace`. **Sections below that describe the `.eden` load flow, the
> two save strategies, the journal and `convertFile` are historical** -- they document stock/early-fork
> behaviour that no longer exists in `Classes/` (`git show 35ecf78:Classes/FileManager.mm` has it). What stays
> in `FileManager.cpp` for `.eden` is read-only: `getName`/header peeks for the world list, `probeWorldHeight`,
> the converter's source side. The `.eden` directory writer/reader (`fwriteDirectory`, `readDirectory`, `deriveColumnSpans`, `dir_trailer`),
> `setName`, `compressLastPlayed` and `readColumn`'s `.eden`/RLE branches are deleted (their descriptions below are history).
> `convertWorldTo64` only converts an `.emod` (its `.eden` branch is gone; an `.eden` is imported instead): `convertEmodTo64` (X.9, 2026-10-12): Legacy64z export to a scratch `.eden`, `ImportJob` with upgrade off, one atomic replace.
> It has no native UI caller yet (the retired web Storage tab's "Convert to 64z" was the only one; a native
> Storage page is ROADMAP W.6) — `--convert64-selftest` drives it.

## Purpose
How world files are opened, streamed, saved and migrated at runtime. The on-disk
format itself is specified in [eden-file-format.md](eden-file-format.md).

## Important files & types
- `Classes/FileManager.cpp/.h` — everything: `loadWorld` (routes to `loadEmodWorld`), `saveWorld` /
  `saveWorldKeepDynamics` (both end in `saveEmodWorld`), `readColumn`,
  `convertStep` (convert-on-play), `renameWorld`/`deleteWorld`, the read-only `.eden` directory
  machinery.
  (`saveColumn` and `convertFile` were deleted with S.8.)
  **Since G.2b-2 (2026-10-24) `FileManager.h` is plain C++:** every name/path parameter is a
  `const std::string&`, `documents` is a `std::string`, and a `std::string` return of `""` means what
  `nil` meant (`pairedEmodFor`, `originalOf`, `conversionError`, `pendingOriginal`; `getName` for a
  name that isn't valid UTF-8). The column readers take an `EdenFile*` (`port/src/shim/foundation/eden_fs.h`)
  instead of an `NSFileHandle*`; null still means "no `.eden` to read from".
  **Since G.2b-4 (2026-10-24) both files are plain C++ (`.cpp`), Foundation-free:** paths are
  `std::string`, directory work is `eden_fs_*` (`eden_fs_list` is sorted, where Foundation's order was
  unspecified; since FX-3 `worldExists`, the size/mtime probes and the `.eden` header reads go through
  `eden_fs_exists`/`eden_fs_size`/`eden_fs_mtime`/`eden_fs_fopen` too, so on Windows they read a path as
  UTF-8 exactly as `EdenWorldStore` does: a narrow `fopen` that disagreed made `saveEmodWorld` take the
  new-world branch over an existing world), the bundle lookup is `eden_bundle_path` (`""` on a miss) and every `.eden` read/write is
  an `EdenFile` (null on a missing file, no backups: D5). Rules the port kept, so the bytes did not move:
  the header's `name`/`hash` are written with `eden_cstr_copy(…, 50/33, …)` (`getCString:maxLength:`'s
  empty-on-overflow, D4), and a save leaves the name alone unless the new one is 1 to 49 bytes; a display name or hash with no UTF-8 form is treated as the old `nil` (`fm_ns`:
  a nil display name leaves the header's name alone, a nil hash writes an empty one); the static
  `.eden` handle's calls go through `fh_*` wrappers that are no-ops on null, as messages to a nil
  handle were; a converted world's `.png` is moved only if the target name is free (Apple's
  `moveItemAtPath:` never replaced). Proof: the save/format gates plus a byte A/B against the
  pre-change binary (`.eden` → `.emod` conversion both answers, `.emod` → `.eden` export own and
  Legacy64z: identical; engine saves identical up to the creature records, which vary between two
  runs of one binary).
- `Classes/FileManagerHelper.cpp` — read-only access to the **bundled** default world (its own
  state; the comment at the top warns the identically-named statics refer to the *default*
  world, not the active one). **Since S.6 (2026-10-10) the bundled map is `Eden.emod`**
  (repo root; 11.8 MB, 32,400 columns, 4 bands, zstd-19, baked from `Eden.eden` by
  `port/tools/emod.py bake-default` and checked by `verify-default`). `fmh_init()` opens it with
  `emod::EdenWorldStore` read-only, in place, on every target, iOS included. `fmh_readColumnFromDefault` reads a column
  into one static buffer (main thread, or the load thread during a load) and lands its bands straight from it. Stage 4.4's
  `Eden.eden.gz` and the 52.5 MiB `<documents>/Eden.eden.cache` it inflated are gone; `fmh_init()`
  deletes a leftover cache once. Gate: `eden_native --bundled-map-selftest` reads all 32,400 columns
  back from `Eden.emod` (`fmh_selftestReadAll`); `emod.py verify-default` checks the bake against `Eden.eden`.
- File-scope statics in `FileManager.cpp`: `file_version`,
  `imgHash` (a `std::string`, `""` = none), and since Stage S/D `emodStore` (the open `EdenWorldStore`), `emodHeader` (its in-memory header), `worldTrailer`.
  **Header values are sanitised at read (QA.2):** `loadEmodWorld` runs `fm_sanitizeHeader` on the in-memory copy before anything reads `emodHeader`: `pos`/`home` must be finite and within ±10,000,000 (else the default map centre for `home`, `home` for `pos`), `yaw` finite (else 0); stderr says `[eden] header: …`. The 192 bytes on disk are not rewritten by the load (rule 5); a bad value is replaced by whatever normal commit comes next. Gate: `port/tools/hostile-world-gate.sh` (`emod.py hostile` writes the bad header/creature).
  **The FileManager is effectively a singleton with global mutable state**
  — two worlds can never be open at once.

## Load flow — `FileManager::loadWorld(name)` (stock `.eden` flow — historical)

> The live path: `loadWorld` sends an `.emod` to `loadEmodWorld` ("`.emod` worlds" below); a `.eden` is
> converted first by `convertStep`. The chart is the stock 2.1.1 `.eden` flow, kept for reference.

```mermaid
flowchart TD
    A[loadWorld] --> B{file exists in Documents?}
    B -- no --> N[New world path]
    B -- yes --> E[Existing world path]
    N --> N1[choose seed: flat=0 / default=333333]
    N1 --> N2[pick spawn: default world → 1 of 10<br/>hand-authored spawn points]
    N2 --> N3[readWindowAroundPlayer: the window round<br/>the spawn ← bundled map / generator]
    N3 --> N4[first saveWorld → creates the .emod<br/>main thread, finishLoadOnMain]
    E --> E1[read header, detect version]
    E1 --> E2{version garbage?}
    E2 -- yes --> E3[convertFile: 1.x → v2 rewrite]
    E2 -- no --> E4[v3→v4 in-place header upgrade]
    E3 --> E4
    E4 --> E5[readDirectory into hashmap]
    E5 --> E6[readWindowAroundPlayer: origin = windowOriginChunk,<br/>nearest chunk corner − 9]
    E6 --> E7[readColumn ×18×18 window]
    E7 --> E8[LoadCreatures]
    N4 --> Z[set ZFAR, clear input/effects,<br/>updateSkyColor, loaded=TRUE]
    E8 --> Z
```

Notes:
- New-world types: the bundled map, a Classic world, or flat (`genflat`);
  types 0–8 (dirt/rivers/mountains/desert/ponies/beach/mix/flat) are the offline
  generator's biome recipes and are only reachable by editing the code. The menu's
  "flat world" option sets `genflat` → seed 0.
- A new world's first save is not in `loadWorld`'s body since QA.14: it sets `firstSaveOwed`, and
  `FileManager::finishLoadOnMain` saves on the main thread (at once on an inline load; in
  `World::finishLoad` on a threaded one, docs/execution-flow.md). The save's
  `endDynamics` reaches audio, which the main thread ticks during the load.
- The 10 default spawn points (`spx/spz/spy/spyaw` arrays in `fm_scenicSpawn`) are
  hand-picked scenic locations; consecutive new worlds avoid repeating the last one.
- `player->pos`/`yaw`, `home`, seed, golden cubes, region sky colors all come from the
  header. `chunkOffsetX/Z` (the render-origin/streaming anchor owned by FileManager)
  is derived from the player position by `FileManager::readWindowAroundPlayer`, which every loader
  (new, `.emod`, session) ends on, through `windowOriginChunk` (corner-centred, the helper the streamer
  uses, so nothing streams back on the first frame). Since B.5b-1a the streamer moves it on every window shift, not
  only on a bulk reload (docs/world-and-terrain.md "Streaming").

## Column streaming — `readColumn(cx, cz, file)`

Resolution order for a requested column:
1. **Directory hit** → seek `chunk_offset`, read 4 chunks of raw type+color bytes
   into the (reused) `TerrainChunk` objects, memcpy type strips into `blockarray`,
   `ter->addChunk(...)` marks the chunk + neighbours dirty for meshing.
2. **Directory miss, seed == 333333** → `fmh_readColumnFromDefault`: same procedure
   against the bundled map (`Eden.emod` since S.6; stock RLE-decoded and transposed `Eden.eden`). If even
   the bundle lacks the column (outside the generated 2880×2880 area) →
   `generateEmptyColumn` (air).
3. **Directory miss, other seed** → `TerrainGenerator::generateColumn` (flat-world
   layers; see [terrain-generation.md](terrain-generation.md)).

Called from two places: initial load (the window loop in `loadWorld`) and the per-frame
streaming check in `Terrain::prepareAndLoadGeometry` (which opens a fresh read-only
`EdenFile` each streaming event; an `NSFileHandle` before G.2b-2). An `.emod` world reads from the store instead of a
directory hit ("`.emod` worlds" below); the fall-through to bundle/generator is the same.

## Save flow — `FileManager::saveWorld(warpPos)`

Step 1 is live. **Steps 2–7 are the stock/pre-S.8 `.eden` writer (historical):** today `saveWorld`
calls `saveEmodWorld`, which rebuilds the header (from the loaded one) and commits one batch
("`.emod` worlds" below); a non-`.emod` world is logged and not saved.


1. `terrain->endDynamics(TRUE)` — extinguish fires, clear liquids/effects (dynamics
   are **not** persisted; a burning world saves as not-burning). **Modified from stock by B.5b-1b
   (2026-10-12):** `saveWorldKeepDynamics()` is the same save without this step. Ring streaming's
   evict-save (a modified column is about to leave the window) and the 60 s autosave use it, so
   walking no longer puts out fires; the departing column's own nodes are dropped instead
   (docs/world-and-terrain.md, Streaming 2a). Warp, exit, the Save button, app background and the
   bulk reload keep this step.
2. Rebuild header from live state (seed, home, pos←warp, yaw, golden cubes, sky
   colors, display name from the menu's selected world, image hash).
3. If the file doesn't exist: create it with a fresh header (v2 bootstrap).
4. `readDirectory()` — re-read the on-disk directory into the hashmap (source of
   truth for existing column offsets).
5. For each of the 18×18 resident columns: `saveColumn(cx,cz)`:
   - skip unless any chunk in the column has `modified` set (flags are cleared here);
   - existing directory entry → overwrite in place at its `chunk_offset`;
   - new entry → `chunk_offset = directory_offset − sizeof(EntityData)·MAX_CREATURES_SAVED`
     (i.e. where the creature block currently starts), `directory_offset += SIZEOF_COLUMN`,
     `writeDirectory=TRUE`;
   - write `CHUNKS_PER_COLUMN`×(pblocks, pcolors) raw.
6. `saveCreatures()` — `SaveModels()` fills `creatureData[]`, written at
   `directory_offset − sizeof(EntityData)·MAX_CREATURES_SAVED`. (A file with no creature block
   yet gets the block appended. Stock asked `version<3`; since S.3b (2026-10-09) the flag
   `creature_block_on_disk` comes from the file in `deriveColumnSpans` — v≥3, or a non-zero
   whole-slot gap — because the 2026 game's v2 256z worlds already carry 400 slots.)
7. Stamp `version=4` — **unless the file arrived as version ≥ 5, or the world is 256z** (S.3b: a
   v2 256z world), in which case it keeps its own version. If any column was appended — **or the
   world's trailer model is dirty** (Stage D / D.3a: a sign or command block was edited; the
   directory region is the trailer's only home, so this forces the rewrite with zero dirty columns)
   — `fwriteDirectory()` rewrites the whole directory at
   `directory_offset` (plus the sign trailer, below), then the header is rewritten at offset 0 —
   **header last**, because it is the only thing that says where the directory is, and on the
   in-place path below it is the nearest thing this format has to a commit record.

### Two save strategies, chosen by file size (2026-08-25) — historical, deleted with S.8
Steps 3–7 above run against a **scratch copy** of the world (`<file>.savetmp`), which one
`rename()` swaps in at the very end — so any crash before that rename leaves the previous save
byte-identical. That is still what happens for a file **below `g_save_inplace_threshold`**
(`Constants.h`, 16 MiB by default), which is every ordinary world.

At or above the threshold the copy is the problem, not the protection: it is O(file size) in time
*and* in peak memory, and a 256z world can be gigabytes. Measured on a real 279 MB 256z specimen
with **nothing edited** (`headless-save-io-probe.js`, retired with the web build 2026-10-13; at tag `web-port-final`): 558 MB read + 558 MB written per
save, against ~155 KB of genuinely-changed bytes. So above the threshold `saveWorld` writes
straight into the world file and protects it with a **rollback journal** instead:

The journal has **two phases**, written in that order and both before the first destructive byte:

- **Phase 1 — the structural tail.** `beginSaveJournal()` writes `<file>.savejrnl`: a small header
  (magic `EDNJRNL`, version 2, original length, region offset/length) plus the world's current
  192-byte header and the file's tail from `directory_offset − creature block` to EOF. That tail
  is exactly the region an *append* destroys: a new column record starts at
  `directory_offset − creature block` and overwrites the old creature block and the front of the
  old directory. O(number of columns), not O(file size) — about 410 KB for a 3.97 GB world.
- **Phase 2 — the dirty columns** (2026-09-02, ROADMAP C3). `journalDirtyColumns()` appends one
  `EDNJCOL` record per column this save is about to overwrite *at its own existing offset*,
  holding that column's original bytes. It runs after `readDirectory()`, because "does this column
  already have a directory row" is what separates an overwrite (needs a pre-image) from an append
  (phase 1 already covers it) — and `readDirectory()` only reads, so this is still ahead of every
  destructive write. It must not clear `modified`; `saveColumn()` owns that flag, and if the
  journal fails the save is skipped and the flags have to survive for the next attempt.
- Removing the journal after `closeFile` is the commit. `recoverInterruptedSave()` (called from
  `probeWorldHeight`, i.e. before anything reads the header, and again from `loadWorld`) replays a
  surviving journal: restore the region, truncate to the original length, restore the header, then
  write back each `EDNJCOL` pre-image. It is idempotent; a journal too short to be complete is
  discarded because it proves the crash happened *before* the world file was touched, and the
  record scan stops at the first torn record for the same reason (a half-written pre-image proves
  its column had not been reached yet). Records are disjoint by construction — one per column per
  save — so replay order does not matter.
- **What it costs, measured.** Phase 2 is one extra read + write of exactly the columns the save
  was already writing. On the real 279 MB 256z specimen: a steady-state autosave with nothing
  edited is **unchanged** (127 KB read / 83 KB written — zero dirty columns means zero records),
  and a save with one edited column goes **155 KB → 259 KB read and 214 KB → 345 KB written**
  (+131,096 B = one 131,072 B column plus a 24-byte record header). The in-place path stays
  O(dirty columns) and never returns to O(file size). `g_save_journal_columns`
  (`Classes/Constants.h`, default on) turns phase 2 off, reproducing the pre-C3 behaviour; it
  exists so the cost can be A/B'd and as a one-flag rollback.
- **What it replaced.** Through 2026-09-01 the journal was phase 1 only, and this list ended with
  an honest caveat: a crash between journal and commit could leave an individual dirty column
  half-old/half-new — the file still loaded and the directory was still valid, but a chunk of
  terrain was garbage and nothing could detect or repair it. The estimate that made that trade
  look right ("up to ~42 MB per save at 256z") was the worst case — every column in the resident
  window dirty at once — and the typical case is the two numbers above. The in-place save path is
  fully atomic again.
- Above the threshold the port also stops maintaining a **whole-file backup slot**
  (`<file>.savetmp.bak` / `<file>.bak`, `port/src/shim/foundation/NSFileHandle.mm`) and deletes any
  stale one it finds: nothing above the threshold would ever refresh it, so it is a permanent
  second copy of the world that the load-failure dialog would offer as if it were the previous
  save. Durability above the threshold is the journal.
- If **either phase** of the journal cannot be written (or, below the threshold, if the scratch
  copy fails), the save is **skipped** with a log line and the last complete save is left intact —
  rather than finishing a save with neither protection, which is the one path that can leave a
  world unloadable.

Regression cover, while it existed: the web `headless-save-inplace-test.js` (tag `web-port-final`) —
both paths, a real engine-written journal replayed against a half-written file, a torn dirty column
repaired from its `EDNJCOL` pre-image, and journal hygiene on world delete. Native
`--save-roundtrip` now covers the `.emod` save; `deleteWorld` still removes a stray `.savejrnl`.

**Every one of those sizes is per-world runtime now** (2026-08-06): `SIZEOF_COLUMN` is 32,768 or
131,072 and `MAX_CREATURES_SAVED` is whatever the file actually has room for. See
"Runtime world height" in [world-and-terrain.md](world-and-terrain.md) and the 256z section of
[eden-file-format.md](eden-file-format.md).

### Two quantities that are DERIVED FROM THE FILE, not from its version
`FileManager::deriveColumnSpans()` (run at the end of every `readDirectory()`) computes both,
from the directory alone, with no extra I/O:

- **Creature-block size** = `directory_offset − (highest chunk_offset + SIZEOF_COLUMN)`, accepted
  only if it is a whole number of 60-byte `EntityData` slots and ≤ 400; otherwise the
  version-implied default (200, or 400 for v≥5). This exists because the version is *not*
  trustworthy: the sibling world editor writes v5 saves with **no creature block at all**, and
  that case is a checked test, not a hypothetical. Zero slots is legal in a source; the engine
  gives such a world the default when it loads it, so its creatures are saved.
- **Per-column span** = the gap to the next-highest `chunk_offset` (or to the start of the
  creature block, for the last column). A column whose span is *shorter* than `SIZEOF_COLUMN` is
  recorded, and `readColumn` then reads only the bands that are really there and zero-fills the
  rest. The one measured New Dawn world has exactly one such column (107,072 B where 131,072 was
  expected); reading it at full stride would silently splice in 24,000 bytes of its neighbour.

### When saves happen
- **Evict-save** (B.5b-1b): a modified column is saved as the streaming ring evicts it
  (`saveWorldKeepDynamics`). Stock instead saved the whole window at every streaming boundary.
- **Autosave** every `g_autosave_seconds` (default 60) while edits are pending — Settings › World › Saves ›
  Autosave (Off / 1 / 2 / 5 min; `Terrain::update`). Off still saves on exit and warp.
- `warpToPoint`/`warpToHome` (portal travel, home warp) — save-with-warp then reload from the store that save
  went to (`FileManager::loadWorld` keeps an open store of the same path: no second open, no re-scan, no
  compaction in play); also the bulk reload.
- HUD save button, exit to menu, new-world creation.
- App background / termination and closing the window (port addition, below). **Stock iOS did NOT
  save there**; the 2010 target could get away with that, but a modern iOS kills a backgrounded app
  with no further callback.

#### When a save fails (QA.5, 2026-11-12; audit A2-01)
`saveWorld()`, `saveWorld(Vector)`, `saveWorldKeepDynamics()` and `saveEmodWorld` return `bool`
(`true` = committed; a session's RAM commit is always `true`). A failure (the commit's write, most
often a full disk: the store says "write failed (disk full?)"; or a record that would not stage, the
`CREATURES`/`WORLD_HEADER` puts included) goes through `FileManager::saveFailed`: an
`emod: save failed: <why>` line on stderr (the first of a run, then every 30th; `emod: save committed
again after N failure(s)` when one succeeds), the HUD status line ("Could not save: the device may be
full. ..."), `saveFailing()`/`lastSaveError()`, `g_save_failures`. The store has rolled back and every
`modified` flag is still set, so **nothing is lost while the window stays as it is**, and the rule for
callers is: whatever would overwrite or drop the window does not go ahead on a failed save.

| Caller | On a failed save |
|---|---|
| Save & Quit (`Hud`, `delayedaction==5`) | stays in the world; `GLDialog` "Could not save this world": **Try again** (the same Save & Quit), **Leave without saving** (`exit_to_menu`, logs `emod: left the world without saving`), **Stay** |
| `warpToHome` / `warpToPoint` (now `bool`) | return `false` before `unloadTerrain`: no reload, the player stays put. The HUD warp keeps the status line; a death respawn waits out `saveHeld()` and retries |
| Bulk reload (a jump) | starts only if the save committed or `anyChunkModified()` is false; else `hit_load_counter` stays 1 and it retries after the hold. Nothing streams meanwhile |
| Evict-save (a walk, or a bulk reload's slice: `Terrain::landColumn`) | the slot keeps its modified occupant and the incoming column waits (`g_ring_evict_held`); one failed attempt a frame |
| Autosave, Save button, Set Home, console `save` | report only (the button no longer says "World Saved"; `save` prints the error) |
| App background / terminate | can't stay: logs, and `eden_app_will_background` answers `EDEN_BG_FAILED` (3) |

**The hold:** for `SAVE_RETRY_HOLD_MS` (2 s) after a failure `saveHeld()` is true and the automatic
saves (`saveWorldKeepDynamics`: evict and autosave; the bulk reload's and a respawn's) skip without
writing, so a stream against a full disk does not retry every frame. The player's own saves always
try. Gate: `--save-fail-selftest` (RLIMIT_FSIZE at the file's size, SIGXFSZ ignored; stdout/stderr
relayed through a `cat` forked first, or the limit would also stop the log); `--save-fail-mutate=exit`
/ `=stream` / `=reopen` must fail it (linux and macos).

**A warp whose load fails** (the save committed, then the store's header did not read back) returns `false` too,
but nothing is left to play: `warpToPoint` sets `exit_to_menu`, the frame's end leaves for the menu, and its status
line gives the reason. Until then the live state is a reset one, so `saveEmodWorld` refuses while `eden_load_failed()`.

#### Save-on-background — the ports' addition (Phase N Stage 4.2, 2026-09-06)
`eden_app_will_background()` (`port/src/seam/AppLifecycle.cpp`, a portable seam file the native
build compiles unchanged) is the one entry point every host calls when the app is going away. It
owns the "is it safe?" policy, so no host re-implements it:

| Answer | When |
|---|---|
| `EDEN_BG_SAVED` (0) | `game_mode == GAME_MODE_PLAY`, `target_game_mode == GAME_MODE_PLAY`, `menu->loading == 0`, `terrain->loaded`, and both `menu->selected_world` and `terrain->world_name` are non-NULL → `fm->saveWorld()` |
| `EDEN_BG_NO_WORLD` (1) | on the menu / between worlds |
| `EDEN_BG_BUSY` (2) | a load is in flight, or the world is not settled |
| `EDEN_BG_FAILED` (3) | QA.5: settled, but the save failed (stderr says why; the last commit is intact, the edits since are lost when the OS ends the process) |
| `EDEN_BG_NO_ENGINE` (-1) | `World::getWorld` not up (or already gone) |

Two things about this that are easy to get wrong:
- **`World::target_game_mode` is never initialised by `World::World()`** — its only assignments are
  in `World::finishLoad` and `World::exitToMenu`.
  It is indeterminate until the first world has been loaded or exited, so nothing may read it
  before `game_mode == GAME_MODE_PLAY` has already been established.
- **A background save clears dynamics.** `saveWorld()` opens with `terrain->endDynamics(TRUE)`
  (liquids, burn list, all particle effects), so backgrounding stops flowing water and puts fires
  out — exactly as the in-game Save button already does (the HUD Save handler in `Hud.cpp`). Accepted, not overlooked.

Host wiring (native): `EdenAppDelegate::onPageHide()`, driven both by `SDL_EVENT_QUIT` from the poll loop (which until
Stage 4.2 meant closing the window threw away everything since the last streaming boundary) and by
`SDL_EVENT_WILL_ENTER_BACKGROUND`/`SDL_EVENT_TERMINATING` from an `SDL_AddEventWatch()` callback.
The watch is not a stylistic choice: `SDL_events.h` requires it for those events, because on
iOS/Android they are delivered synchronously from inside the OS's background callback and the main
loop may never reach `SDL_PollEvent` again. `SDL_EVENT_WINDOW_FOCUS_LOST` deliberately does **not**
save — a desktop window that lost focus is not going anywhere (it only pauses the loop,
`onVisibilityHidden`; since QA.8 the paused loop sleeps in `SDL_WaitEventTimeout`, docs/execution-flow.md). `SDL_EVENT_LOW_MEMORY` (QA.18, iOS/Android warning before jetsam/LMK) runs the same save without stopping the loop (`eden_app_low_memory`) and frees the audio clip cache. Regression gates: `eden_native --background-selftest` (policy and SDL wiring; the web policy test is retired).

## `.emod` worlds (Stage S / S.4, 2026-10-09) — modified from stock
The port's second world container: an append-only log of per-column zstd records
([emod-file-format.md](emod-file-format.md), `Classes/EdenWorldStore.{h,cpp}`). **A world is an
`.emod` iff its file name ends in `.emod`**, and every FileManager entry point routes on that one test
(`isEmodName`), so a `.eden` world takes exactly the code it always did.
- **No switch (S.8).** New worlds are always `<hash>.emod` (`FileManager::newWorldFileName`); a `.eden` or
  archive converts when played. (Through S.7 this was `g_world_format`, default 1 from 2026-10-10.)
- **Load** (`loadEmodWorld`): opens the store (scan + recovery; compaction at open only, refused
  while damaged), takes `WORLD_HEADER` as the header (version kept verbatim, plus the `.eden` path's
  v3 → v4 fixup), `CREATURES` as the creature block, `bands` as the height (`probeWorldHeight` asks
  the store, no directory scan). The store stays open, owned
  like every other FileManager static: by the load pthread during the load, the main thread after —
  never both.
- **`readColumn`**: one store read into a static column buffer, then `fmh_publishColumn`, the landing it
  shares with the bundled map's columns; a band whose `band_mask` bit is clear lands as air, and `Terrain::addChunk` sets R.2's empty bit from those
  zeros (it stays the bit's only writer). A column the store does not have falls through to the
  default map / generator exactly as for `.eden`. A live record that **fails to decode** loads its
  previous committed version, or air **without** `modified`, so the next save cannot bury it; both
  print an `emod:` line on stderr (`printg`/`NSLog` compile out of Release). A record lost to a
  **frame CRC** failure has no trustworthy key, so that column reads as never saved (the spec's
  rule); its bytes stay in the file because damage blocks compaction.
  **QA.17 (A2-06, U8 = notice only):** a damaged store also says so **once per load** on the HUD status
  line ("Part of this world's file is damaged…", `fm_damageNotice`): from `finishLoadOnMain` (damage found at
  open or by the load's column reads, which may be on the load thread) or from a column read in play
  (`doneLoading==0`, main thread). No repair (export + reimport is the remedy; a one-tap repair is a Stage E
  row). Gate: `--load-fail-selftest`'s last three legs (a byte of the first batch flipped).
- **Small files are written whole and atomically (QA.17, A2-08):** prefs, `servers.txt`, `mods.json`,
  `hotbar.json` and a finished download go through `eden_fs_write_atomic` / `eden_fs_replace_atomic`
  (`port/src/shim/foundation/eden_fs.h`: `.tmp`, every write + `fsync` + `fclose` checked, one replacing
  rename, `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)` on Windows). A failed write leaves the old file
  byte for byte; prefs keep the new value in memory and print one `emod: could not write …` line per 50.
  The old code renamed an unchecked scratch file over prefs (a full disk lost every setting) and, on
  Windows, removed the old file first. Gate: `--base-selftest`'s `test_prefs_full_disk` (RLIMIT_FSIZE at
  half the file, SIGXFSZ ignored; SKIP on Windows). A new whole-file writer (the mod manager's `Packs/mods.json`) uses it too.
- **Save** (`saveEmodWorld`, from `saveWorld` after `endDynamics`, or from `saveWorldKeepDynamics`
  without it — B.5b-1b's evict-save and autosave; a commit zeroes `g_seconds_since_save`): every resident column with a
  `modified` chunk, plus `CREATURES` and `WORLD_HEADER`, in **one** committed batch (the store adds
  `SUMMARY` + `COMMIT`, one write, `fsync`). The steps, in order: `fm_collectHeader`, `fm_stageColumns`,
  `fm_stageCreaturesAndHeader`, `fm_collectRecords`, `fm_stageRecords`, commit, `fm_saveDurable`; a failed step aborts the batch. Flags are cleared, and the horizon's cells for those columns
  replaced ([world-and-terrain.md](world-and-terrain.md) "The horizon grid"), only after the commit is durable; a
  failed commit truncates back and keeps every flag (the `.eden` "save skipped, flags survive"
  contract). No scratch copy, no journal, no threshold, no backup slot. `PROVENANCE` is never
  rewritten; `SIGN_TRAILER` only when the trailer model is dirty (D.3a: the batch carries a new
  record, an empty one when the last record was removed), so an untouched trailer survives every
  save as committed (alpinecraft's 40,032-byte trailer, measured). The version stamp is the `.eden`
  writer's rule. **DN.2:** `SKY_CLOCK` (record 11) rides in the batch when `SkyCycle::needsSave()` (the
  time or the lock moved since the load or the last commit); `SkyCycle::saved()` after the commit. Exit and
  warp always commit, so they keep the time with no edits; the autosave still needs an edit. The load
  reads it (`SkyCycle::load`; none or malformed → `SkyCycle::reset`, t 0.30); `FileManager::loadWorld`
  resets first, except in a session, whose clock `MpWorld::beginSession` resets once.
  **AT.1b:** `WEATHER` (record 12) follows the same rules through `Weather::needsSave()` / `saved()` /
  `load()` / `reset()`, with coarse steps (kind or flags, ≥ 30 s left, ≥ 0.1 intensity) so a running storm
  adds nothing between real saves; it never marks the world dirty, and a `--weather=KIND` run never stages it.
  **LM.2:** `LIGHTING` (record 14) is read by `finishLoadOnMain` (main thread, before the first light sweep) and applied with `light_setWorldProfile`; an unreadable record or an `.eden` loads Legacy, so a world never inherits the last world's profile. **LM.3:** with no record, `finishLoadOnMain` runs the detector (`light_detectMode`: toggle on, 16 bands, `PROVENANCE`, flag 256 clear = New Dawn) and `saveWorld` stages the result once (`fm_lightingOwed`, origin 0) while the file has none; a session (no store) follows the same rule from its height and stores nothing. World Properties writes origin 1 (`applyWorldProperties`). A harness `--lamp-light=` forces the profile over every world's record.
  **BLD.8:** `PLACES` (record 17) follows `MOD_DATA`'s path through `Places::needsSave()` / `encode()` / `saved()` / `load()`, except that the autosave
  also runs for a changed place without an edit.
  **K.6-5:** `MOD_DATA` (record 13, `eden.store`) rides in the batch when `ModScript::storeNeedsSave()` (a pack
  stored something since the load or the last commit); `ModScript::storeSaved()` after the commit, so a failed
  save keeps it dirty. Never staged in a session (a session never reaches `saveEmodWorld`, and the store is
  empty there). The load is not `loadEmodWorld`'s (that runs on the load thread) but `finishLoadOnMain`'s, on the
  main thread after the join, so nothing the main thread owns is written from the load thread;
  `ModScript::worldEntered` (before the load) and `ModScript::reset` (after the exit save) drop the last world's.
  A record that breaks its framing rules is ignored and never overwritten until a pack stores something.

**MB.2 (small blocks):** `readColumn` reads a column's `SMALL_BLOCKS` from the same store, in the same call, as
its bytes, and hands each band its hosts (`TerrainChunk::hosts`, `Classes/SmallHost.h`), so a host is never
resident without its cells; on the load pthread this is part of the per-column read it already did. A damaged
record falls back like a column and raises the same damage notice. `Terrain::addChunk` then resolves the
column (`resolveHosts`): an entry whose voxel is not 80 is dropped, and an 80 with no entry (an unflagged world,
a damaged record) becomes air **without** `modified`, counted in `g_orphan80` and logged once per load.
`saveEmodWorld` stages `SMALL_BLOCKS (x, z)` right after `COLUMN (x, z)` for every saved column that has hosts or
whose live record has any (a count-0 record when the last one went), so the 80s and their cells commit
together; a host in an unflagged file makes the save fail. The first host runs the small-blocks flag
compaction first (`FileManager::prepareSmallBlocks`, refused in a session or on a damaged file).

**K.1-3 (block palette):** `loadWorld` calls `BlockRegistry::resetWorld()` before any branch; `loadEmodWorld`
reads a flagged file's `BLOCK_PALETTE` and resolves rows 128–255 before the first column read (an unreadable
record locks the palette). The first mod-block allocation in an unflagged world runs the flag compaction
(`FileManager::preparePaletteAllocation`); afterwards a dirty palette rides in `saveEmodWorld`'s batch, and a
dirty palette in an unflagged file aborts the save (D14). Detail: [world-and-terrain.md](world-and-terrain.md).

### A multiplayer session: commit to RAM (MP.3a, 2026-10-17)
`FileManager::sessionWorld` (set by `MpWorld::beginSession`) redirects every save: `saveWorld(warp)` (after its
`endDynamics`) and `saveWorldKeepDynamics()` call `commitSession(warp)`, which moves the session header's pos/home/yaw and
runs `MpWorld::commitModified()`: each resident column with a `modified` chunk is diffed against the flat recipe into the
in-memory overlay and its flags cleared, as a durable `.emod` commit would. Rule 7's save-before-stream holds unchanged, so a
walk out and back keeps local results. `loadWorld` takes `loadSessionWorld()` (no file, no directory, no convert gate) and keeps
the session trailer across warps. Nothing reaches disk; the world name `mp:<host>:<port>` is never a path (`takeScreenshot` and
the streamer's file handles check `sessionWorld`). Leaving the session drops it. [networking.md](networking.md) "The session world".

### The trailer model (Stage D / D.3a, 2026-10-10)
`Classes/WorldTrailer.{h,cpp}` parses the open world's trailer (signs `SGN1`, command blocks `CMB1`,
unknown sections verbatim; format: eden-file-format.md "The trailer model"). `FileManager` owns one
instance (`fm->trailer()`), loads it in `loadWorld` (`.eden`: from `dir_trailer` after
`readDirectory`) and `loadEmodWorld` (the `SIGN_TRAILER` record; an undecodable one loads as none and
stays clean), and clears it for a new world. Edits mark it dirty; `saveWorld` then swaps the model's
bytes into `dir_trailer` after its own `readDirectory()` and forces `writeDirectory` (`.eden`, both
save strategies — phase 1 of the journal already covers the old directory and trailer), or puts a
`SIGN_TRAILER` record in the batch (`.emod`). `markSaved()` runs only once the save has landed (the
rename, the journal commit, the `.emod` commit), so a skipped save keeps the mark and the next one
retries. An untouched trailer is never re-serialised: `encode()` hands back the bytes it was loaded
from. **Sidecars:** the 2026 game keeps a local world's records in `signs_<world>.eden.dat` /
`cmd_<world>.eden.dat` (one bare section each); a world loaded with them next to it and no section of
that magic adopts them (dirty), and the save that writes them in renames them `*.adopted`, so deleting
every sign later cannot resurrect them. Refused edits (over 1 MiB, an opaque trailer) toast through
`fm->reportTrailerRefusal()`. Gate: `eden_native --trailer-selftest` (`port/docs/harness-modes.md`).
- **Durability level (`F_BARRIERFSYNC` decision).** Every commit uses plain `fsync`
  (`eden_fs_sync_file`, `EdenWorldStore::fsyncFile`). On Apple platforms that reaches the drive but not
  its write cache, so a power cut (not an app crash or OS panic) can in theory lose the last commit; the
  `.emod` stays consistent either way, because a reader ignores an uncommitted or torn tail. Measured on
  an iPad Air 2 (`--save-bench=1,10,50,144`, plain fsync): 4 to 9 ms per save at 1 to 144 dirty columns,
  flat in the dirty count, so the fsync itself is the floor. Decision: **keep plain `fsync`**. The
  barrier variant was never measured on the device, so no data supports paying for it; if it is ever
  added it goes behind `__APPLE__` in `eden_fs_sync_file` (the store's `emod::io::sync_file` forwards to it),
  and is measured with the same bench first.
- **One file-I/O layer (CX-10).** The `.emod` store's `emod::io` primitives (`fopen_utf8`, `sync_file`,
  `replace_file`, `remove_file`, the first commit's no-replace rename) are thin forwards to `eden_fs`
  (`eden_fs_fopen`, `eden_fs_sync_file`, `eden_fs_replace_atomic`, `eden_fs_remove`, `eden_fs_move_new`), so
  the store, the exporter, prefs, downloads and the world folders share one set of UTF-8-path, fsync and rename
  rules. `eden_fs_move_new` is an atomic no-replace on every target (`MoveFileExW` without `REPLACE_EXISTING`,
  `RENAME_EXCL`, `RENAME_NOREPLACE` or link + unlink) and fsyncs the parent directory.
- **Rename / image hash / share-name** (`renameWorld`, `setImageHash`): a new
  `WORLD_HEADER` record in its own batch. **World Properties** (H.15, `applyWorldProperties`, below) is the
  same idea with a `GENERATOR` beside it. **Delete** closes the store first (Windows) and removes the
  converter's temp names. **`convertWorldTo64`** on an `.emod` (X.9) exports Legacy64z to `<world>.64zsrc`,
  re-converts it with the 256z upgrade off to `<world>.64zconv`, then `replace_file`s it over the world (temps removed
  on failure; refuses the open world and an already-64z one). The Share > Export Legacy64z target (below) is the
  same cut written out as a `.eden`. K.1-4: the scratch export uses `ExportOptions::keepPalette`, so mod blocks
  (bytes ≥ 128) stay raw and the scratch `.eden` carries a `BPL1`-only trailer, which the converter turns back
  into the new world's `BLOCK_PALETTE` and flag (byte for byte the old record unless latent bytes add
  reservations).
- **Converting, importing, pairing (S.5 / S.5d, 2026-10-10).** One job does every `.eden`/archive →
  `.emod` conversion: `emod::ImportJob` (`Classes/EdenWorldSource.{h,cpp}`) — convert-on-play
  (`FileManager::convertStep`), Get Worlds (`WorldBrowser`'s `DL_CONVERT`) and the `--import=` harness
  (the retired web build's Storage-tab import was a third caller). It sniffs the bytes, not the name (a zip called `.eden` is an
  archive), unpacks nested gzip/zip layers to `<out>.layerN` temps while still compressed, and
  streams the innermost `.eden` into the converter, so **no inflated `.eden` is ever written**. The
  pre-flight wants `need = 6 × archive bytes` (or `2 × columns × 900 B` for a plain `.eden`)
  `+ 64 MB`, capped at the temp cap + 64 MB, free on the volume, and refuses with "not enough free
  space (needs about N MB)" before writing a byte. While running it rechecks every 8 MB and stops
  below 32 MB free; the converter's spill and each layer are held to **500 MB** (`tempCap()`).
  Test hooks: `EDEN_TEST_FREE_BYTES=<n>` or `<pre-flight>,<later>`, `EDEN_TEST_TEMP_CAP=<n>`. A
  failure or a kill leaves the source untouched (SHA-256 checked) and only temp names, which
  `cleanConversionTemps` removes on the next `Menu::loadWorlds` (`.spill`, `.converting`,
  `.emod.layerN`, `.exporting`, `.upload-body`). Get Worlds deletes the download after the commit.
- **The height a conversion writes (S.5e, 2026-10-10).** Every `.emod` is 256z by default: Settings
  › Saves › "Upgrade 64z worlds to 256z when converting" (`upgrade_256z`, on; read through
  `eden_get_upgrade_256z()`, which `EDEN_UPGRADE_256Z=0|1` overrides) is passed to `ImportJob::begin`
  by every caller. Convert-on-play also asks first: `World::loadWorld` calls
  `FileManager::convertHeightGate(name)` before the first `convertStep`, which — toggle on, source not
  already 256z (a plain `.eden` is probed; an archive cannot be, so it asks "if it is a Classic
  64-tall world"), `EDEN_CONVERT_PROMPT` not 0 — raises **"Convert world"** (`showAlertConvertHeight`:
  Upgrade to 256 · Keep 64 · Cancel) and holds the load until `answerConvertHeight()`; Cancel backs
  out to the menu with nothing written. The answer is consumed by that one conversion. Get Worlds and
  `--import` follow the toggle only. Exports are unchanged: an upgraded world's own-format export
  is a canonical 256z v5 `.eden`; Legacy64z is the way back (byte-identical to the source's own
  Legacy64z export for a v4 source). Native harness modes pin the toggle to 0 unless
  `--upgrade-256z=1` (gates measure the source's height). Cost: +46 MB per open world on the iPad Air
  2 (N.4.10), ~0 on disk. Gates: `WORKING/s5e-results-2026-10-10.md`.
- **The world list (S.5).** A `.eden` whose `.emod` pairs with it (same stem, PROVENANCE
  `source_size` = its size; archives by name + mtime) is hidden, and the `.emod`'s row says
  **"(+X MB original kept)"** (`WorldNode::original_bytes`). Share > **Remove original** deletes it
  (`FileManager::removeOriginal`). A `.eden` re-imported under the same stem with other bytes does
  not pair, so it lists on its own as "(needs conversion)".
- **Export (S.5 + S.5b).** `emod::EdenExporter` (`Classes/EdenWorldExport.{h,cpp}`) turns an `.emod`
  or a `.eden` back into a `.eden` as a pulled byte stream — a pre-flight `begin()` that knows the
  exact output size and every loss before any byte, then `read()` a column at a time. Four targets:
  **own format** (byte-identical to a source `.eden` whose version and creature block have the shape below;
  an `.emod` exports to the `.eden` it was converted from), **Legacy64z** (bands 0–3 with `convertWorldTo64`'s cut rules, version 4 from a
  256z source, ≤ 200 creature slots), **NewDawn256z** (version 5, 64z padded with air, 400 slots)
  and **NewFormat256z** (version 5). Every 256z output is version 5 with 400 creature slots and every 64z one of
  version ≥ 3 has 200, because Eden assumes that count and writes it back in place on save
  (`eden-file-format.md` "The creature contract"). Legacy64z and NewDawn map ids
  112–127 to stone (D.2b refines it) and drop the sign trailer (signs and command blocks, counted in
  the report); own/NewFormat can prune trailer records outside the world's columns. **Mod blocks
  (K.1-4):** own format keeps bytes ≥ 128 and writes the world's palette as a `BPL1` trailer section; every
  other target, and every **upload** (`begin_upload_body` sets `paletteFallbacks`; Share's confirm dialog
  pre-flights with it, so the dialog names the substitutions), writes each byte's fallback stock block
  (rules: `emod-file-format.md` "Target formats"). Importing or downloading a `.eden` with a `BPL1` gives the
  `.emod` its palette and flag (`EdenEmodConverter`). **`.eden.gz` is
  the default export on every target**: native writes `Documents/Exports/<name>.eden.gz` through a
  time-sliced `ExportFileJob` (`.exporting` temp, fsync, rename; free space checked up front and every
  64 MB). (The retired web build streamed 1 MB chunks into a Blob.) Test CLI: `eden_native --export=… [--export-target= --export-gz
  --export-dry]`, `--import=…` (`port/docs/harness-modes.md`).
- **Export's `.emod` copy and saved mod data (K.6-5b, U1).** Share › Export's last format, *World copy (.emod)*, writes
  `Exports/<name>.emod` (`emod::copy_emod_world`: `.exporting`, fsync, atomic rename; synchronous). When the world
  holds a usable `MOD_DATA` record (`emod::world_mod_data_packs`; one that breaks its framing names no pack) a dialog
  first says "This world holds data saved by mods: a, b. Include it?" (Include / Leave out / Cancel). *Include* is the
  source byte for byte; *Leave out* is the copy compacted without record 13 (`EdenWorldStore::compactWithoutModData`),
  which verifies clean; the source is only read. No record, no dialog. `.eden` export and upload have no slot for the
  record and never carry it. `--emod-selftest` (moddata section) pins it; `--emod-mutate=stripalways` must fail it.
- **Save plain copy (MB.14).** World Properties › *Save plain copy...* (`FileManager::savePlainCopy`), for tools that
  read `.emod` but not mod or small blocks: a new folder world "<name> (plain)" (the name cut to fit 49 bytes) with
  its photo. The file is copied into a staging dir and compacted there with `EdenWorldStore::compactPlain`: every type
  byte >= 128 and every small-block host becomes air (not the palette's fallback block), no `SMALL_BLOCKS` or
  `BLOCK_PALETTE` is written, both `FileHeader` flags are clear and every other record is copied. The source is only
  read. `--folders-selftest` pins it.
- Measured (S.4, on the retired web build): a 100-column world is 61 KB as `.emod` vs 3.29 MB as
  `.eden`; a one-column save appends 1,104 B vs 91,584 B written in place; a no-edit save 664 B vs
  26,024 B.

## World folders: adoption of loose worlds (K.0w-2, 2026-10-31) — modified from stock
Plan: `WORKING/world-folders-plan-2026-10-30.md` (§3 layout, §4 adoption). A local world is moving from a loose
`Documents/<X>.emod` to `Documents/Worlds/<id>/world.emod`; the world *key* (`WorldNode::file_name`,
`Terrain::world_name`) is the Documents-relative path, so a folder world's key is `Worlds/<id>/world.emod` and every
`docs+"/"+key` join still works. New worlds save into a folder since K.0w-1 (`newWorldFileName`).
**Not yet (K.0w-3/4):** convert-on-play and Get Worlds still write a loose `.emod` into the root (the
next scan adopts it); the shared lister and "last played first" order.

`FileManager::adoptLooseWorlds()` runs when the menu is built (`Menu::loadWorlds`, whose one game caller is the `Menu` constructor) and in the harness's `play_file`/`open_props`. It is a no-op while a conversion
(`conversionActive`), a Get Worlds download (`WorldBrowser::anyBusy`, a static: `Menu`'s constructor scans before
`World::menu` is set) runs, and it never touches the open world
(`emodStore->path()` or `Terrain::world_name`).
- **Recovery first.** Each `Worlds/.<id>.migrating/`: holding `world.emod` → roll forward (delete the `.adopt`
  journal, then no-replace rename to `<id>`, a fresh `<id>-xxxx` on a clash); not holding it → roll back (each
  journalled sidecar still in the dir moves back to its root name, no-replace; the dir goes only when nothing but the
  journal is left). No readable journal and other files → left alone and logged (`adopt:` on stderr); empty, or only
  `.adopt.tmp` → removed.
- **Then each loose `<X>.emod`:** header-only probe (`open(path,false,true,true)`; a refused file stays loose, and
  lists exactly as before: an unreadable one is `error~`, hidden). Id: a digits-only stem keeps it (a download),
  else `<created_unix>-<name4>` (`name4` as for a new world, from the header name; the file's mtime when `created_unix` is 0 or in the future); an id is free when none
  of `Worlds/<id>`, `.<id>.partial`, `.<id>.migrating` exists. Neighbours: `<X>.emod.png` → `photo.png`; the
  PROVENANCE-paired original (`originalOf`, its last root use for this world) → `original<ext>` (ext verbatim, e.g.
  `original.eden.gz`); `signs_<stem>.eden.dat[.adopted]` / `cmd_…` → `signs.eden.dat[.adopted]` / `cmd.eden.dat…`.
  Stale `.savejrnl/.converting/.spill/.creating/.compact` are deleted. Then: `mkdir .<id>.migrating`, journal
  (`.adopt`, one `root<TAB>folder` line per sidecar, written as `.adopt.tmp`, fsynced, no-replace renamed), sidecars
  in, **the world file in: the single commit point, one `eden_fs_move_new` rename**, journal out, dir renamed to
  `<id>`, directory fsyncs. Any failure rolls back and leaves the world loose. The world file is never opened
  writable, copied or rewritten.
- **Other files in a world's folder are kept**: Emod reads and writes only the names it knows
  (`world.emod`, `signs.eden.dat`, `cmd.eden.dat`, `original*`, the photo and its own temporaries). Any other file
  in the folder (another game's per-world data such as `bosses.dat`) is never read, renamed or deleted, and goes
  wherever the folder goes (adoption renames the whole folder). It is removed only when the user deletes the world.
- **Folder-aware readers since K.0w-2:** `loadTrailer` reads `signs.eden.dat`/`cmd.eden.dat` from the folder
  (`sidecarPathOf`; `.adopted` renames there); `originalOf` returns `Worlds/<id>/original.*` (so `removeOriginal`,
  Properties' size and the list row's "(+X MB original kept)", which `Menu::loadWorlds` now sets for a folder
  world, work); photo paths go through `photoPathOf` (K.0w-1).
- **Gates:** `--folders-selftest` (fixture of plan §6: layout, SHA-256 of every world unchanged, each `.migrating`
  state, idempotence, list, rename, photo, delete, the rule-4 guard, the open world skipped, a 49-byte name through Save & Quit and no save blanking a name) and
  `port/tools/folders-crash-gate.sh` (`EDEN_TEST_ADOPT_KILL_AFTER=<n>` `_Exit(86)`s after the n-th mutating step;
  for every n: kill, rerun, each world present once with its bytes, no sidecar lost, no `.migrating` left; 29 kill
  points on the fixture). Every existing gate that writes a loose world and plays it now goes through adoption.

### World folders: staging (K.0w-3)
Convert-on-play (`FileManager::convertStep`) and Get Worlds (`WorldBrowser`) no longer write into the Documents root. Each writes `Worlds/.<id>.partial/world.emod`
(Get Worlds also `download` there; id = `downloadWorldId`, else `newWorldId`; a new or converted world's id is `<unix>-<name4>`: the first 4 `[A-Za-z0-9]` of its display name, lowercased, else 4 random a-z; a taken id gets `-<4 a-z>`; a rename never moves the folder), and the **commit point is one
no-replace rename** of that dir to `Worlds/<id>` (`FileManager::commitStaging`; a fresh `-xxxx` id if taken).
Before it the world is only a dot-dir (swept by `cleanConversionTemps` when no job is live; the browser removes
its own on cancel/fail); after it the world lists. A converted `.eden` then moves in **after** the commit, sidecars
first and the source last (all no-replace): `signs_/cmd_<stem>.eden.dat[.adopted]` -> `signs/cmd.eden.dat[.adopted]`,
`<src>.png` -> `photo.png`, the source -> `original.<ext>`. A kill between the commit and the source move leaves the
world listed and the source loose, so it converts again as a second world (nothing is lost). `resolveOriginal(true)`
deletes `Worlds/<id>/original.<ext>`; Keep leaves it. `--import=` with `--import-out=` still writes exactly where told.
Gates: `EDEN_TEST_STAGE_KILL_AFTER=<n>` (`FileManager::stageStep`, `_Exit(86)`), `port/tools/folders-stage-gate.sh`
(7 kill points of a conversion), `--browser-selftest` (downloads land in `Worlds/<id>/`, a repeat in `<id>-xxxx`, no
staging dir left).

## Legacy conversion (`convertFile`) — historical, deleted with S.8
1.x files (version field is garbage) are rewritten: each old column
(4 chunks × 4096 type bytes, no colors) is mapped through `convertType[31]` /
`convertColor[31]` — old baked-color block types (colored crystals/leaves/"blank"
blocks) become modern type+paint pairs — into a temp file which replaces the
original. (Convert-on-play reports progress through `convertStep`'s percent. A 1.x file is not converted.)

## Renaming, hashes, deletion
- **World Properties (H.15, 2026-10-15)** — `FileManager::readWorldProperties(file, WorldProps*)` and
  `applyWorldProperties(file, const WorldProps&)` (`Classes/WorldProps.h`), the world list's Properties
  screen (ui.md). Both work on a CLOSED world (the screen is list-only) but share the open store when the
  path matches (`fm_storeForWrite`). *Read* opens the store read-only once, **header-only** (X.12,
  2026-10-16: `EdenWorldStore::open(path,false,true,true)` frames each record from its 32-byte header and
  never reads or CRCs payloads, so Quarry's 30k columns no longer cost a whole-file read; the Air 2 took
  ~755 ms before, still ~575 ms with the 32-byte-header scan alone because stdio refilled 4 KB after every seek; the header-only open now also sets the stream unbuffered (`setvbuf`), Air 2 re-measure owed; Mac 34k columns 7 ms; reads of the few records it wants still decode), (`WORLD_HEADER`,
  `GENERATOR`, `PROVENANCE`, `SIGN_TRAILER` parsed through a local `WorldTrailer` for the sign count,
  `columnCount`, `created_unix`; the original's size via `originalOf`) and resolves a Classic world's
  settings with `fm_resolveGenerator()` — the function the load itself now uses, so the screen shows what
  the next load generates (a legacy world's caves are detected there too, ≤ 64 columns). `.eden`: the raw
  header and `probeWorldHeight`; archives: `peekArchiveHeader`. Cost (gate 4): one store scan, 25 ms on the
  M2 for 72,301 columns. *Apply* re-reads, diffs, and writes only what differs, in **one committed
  batch**: a newer `WORLD_HEADER` (the name; `home`/`pos` lifted) and, for a Classic world, a newer
  `GENERATOR` — always with the header's own seed and the record's profile, the scale kept on a 1.x or
  64z world, the detected-caves flag dropped when Caves changed. A legacy/mirror world gets its record on
  any save (what its next load would write anyway). The newest committed singleton wins, so this is no
  format change. **The lift (plan §3.4):** when the terrain changed, `home` and `pos` whose column the
  store does not hold are moved to the new surface — the column is generated with the new settings and
  the feet go in the first two air cells above its top dirt (a cave mouth drops to its floor first); `pos`
  is one block above `home`, as the new-world branch sets them. Saved land is not touched; x/z never
  change; creatures are not moved. Returns `WP_WROTE_*`/`WP_LIFTED_*` bits, 0 (nothing differed) or -1
  (nothing written). `.eden`: the name only, through `renameWorld`; an archive: nothing. Gate:
  `--props-selftest` (`port/docs/harness-modes.md`).
- (`setName(file,display)`, stock's header-name rewrite, never worked and is deleted.) **`renameWorld(file,display)` (N.4.5, 2026-10-04) is the
  one the port's menu rename uses**. On an `.emod` it appends a new `WORLD_HEADER` record
  (`emodSetHeaderName` → `fm_rewriteHeader`, which `setImageHash` shares); on a leftover `.eden` it opens `"r+b"`, reads the header first and refuses a
  short file, then writes ONLY the 50 bytes at `offsetof(WorldFileHeader,name)`
  (`--ui-selftest` diffs the file and asserts exactly that).
  A world that was created but never played has no file; it returns TRUE without writing and the
  first save takes the name from `Menu::selected_world`.
- `setImageHash(md5)` rewrites the header when a new preview screenshot is taken
  (`md5.c` computes it; sharing uses it to pair world+png server-side).
- `deleteWorld` removes the file, its `.png`, and (for an `.emod`, after closing the store) its
  `.converting`/`.spill`/`.creating`/`.compact` temps. It still removes a stray `.savejrnl` from the
  pre-S.8 journal: a journal must never outlive the world it belongs to.
- `cleanConversionTemps` (in `Menu::loadWorlds`, before `adoptLooseWorlds`) deletes those temps, except a
  `.creating` that opens with a commit (FX-9: a new world's first save committed but its rename failed): loose
  `<X>.emod.creating` or a folder's `Worlds/<id>/world.emod.creating` is moved to its final name with
  `eden_fs_move_new` (never over a file that is there; then it is deleted as before). The open store's own
  `.creating` (its rename is still being retried) is skipped. `--folders-selftest` covers both.
- World *files* in Documents are the identity; the display name lives only in the
  header. `Menu::loadWorlds` lists Documents and reads each header for the name.
- **The header is zeroed before it is filled** (`memset` in `fm_collectHeader`
  when there is no loaded header to start from). Before Phase N Stage 3 it was not, and the untouched bytes — the tails of
  `name[]`/`hash[]`, all of `reserved[]`, the struct padding — went to disk as uninitialised
  heap. Full reasoning and its consequences for `reserved[]` are in
  [eden-file-format.md](eden-file-format.md#header--worldfileheader-filemanagerh20-35).
- **Every `fopen` in this pipeline opens a save, so every one of them is `"b"` mode** (Phase N
  Stage 3, 2026-09-06). `getName` is the one where it bites: it is called for every file in the
  directory when the menu builds its world list, and the MS CRT's text mode translates CRLF to LF
  and treats an embedded 0x1A as end-of-file — so on Windows a text-mode `fread` of the 192-byte
  `WorldFileHeader` comes up short and every world lists as `error~`. POSIX ignores the flag, so
  this is portability only; nothing on macOS/Linux changed.
- (`setName` never worked, on any platform: its `"rw"` mode is a read-only `"r"`. It had no caller and is deleted; a share flow should use `renameWorld`.)

## Where "Documents" is (Phase N Stage 2, 2026-09-05)
`FileManager`'s constructor takes the save directory from `eden_platform_documents_root()` (QA.21 turned the
`eden_documents_root_hook` and `eden_save_backup_hook` function pointers into this direct call; the backup hook had
no caller since S.8, and `save_backup.cpp` went with it: an `.emod` save makes no `.bak`, the append-only commit is the protection).

- **The save directory.** returns the save directory. NULL falls back to
  `eden_platform_documents_root()` (G.2b-4; before that, the stock
  `NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES)` + `objectAtIndex:0`
  lookup, which the retired web build's Foundation shim answered with that same root). The native build installs it and points it at `~/Library/Application Support/Emod` on macOS, `%APPDATA%\Emod\
  Documents` on Windows (read through narrow `getenv`, which is UTF-8 because the executable's manifest sets
  the UTF-8 code page: `native/windows/eden_native.manifest`, FX-3), `$XDG_DATA_HOME/emod/Documents` on Linux (**Emod, not Eden** — this is a
  community fork and must not share a directory with the shipped game; it did until 2026-09-06,
  and on the development machine another application was writing in the same folder. The rule and
  the one-time migration are in `port/src/eden_app_identity.h`) — and, since Phase N Stage 4.1
  (2026-09-06), **`<app container>/Documents` on iOS**. That last one is the opposite of the macOS
  choice on purpose: the argument for Application Support is that `~/Documents` is the *user's*
  folder and a world file is the app's own store, and inside an iOS sandbox `Documents` IS the
  app's own store. It is additionally the only directory the Files app and Finder file sharing can
  reach (`UIFileSharingEnabled` + `LSSupportsOpeningDocumentsInPlace` in `native/ios/
  Info.plist.in`), i.e. the only way a `.eden` world gets off the device — and unlike
  `Library/Caches` it is backed up and never purged.
  Why the else branch was once load-bearing for the web build's Foundation shim is in the comment
  above it in `FileManager.cpp`; since G.2b-4 it asks the seam directly.
Why the native default is not `~/Documents`: macOS will not let an unsigned command-line tool
write there and **redirects the writes into `~/Library/Containers/<UUID>/Data/Documents` with no
error at any layer** — so every pre-Stage-2 native save landed in an opaque directory the OS may
discard, while the process cheerfully printed `~/Documents` as its destination. The native entry
point migrates those in once (`migrate_legacy_saves`, `port/src/harness/`).

## Common pitfalls
- **Global statics**: stock `sfh` sometimes pointed into an autoreleased NSData and sometimes into a
  malloc'd block; today an `.emod` world's header is `emodHeader`, the store is `emodStore`, and
  both are owned by the load pthread during a load and the main thread after — never both.
  Lifetime bugs lurk if you reorder operations.
- A modified column must be saved **before** streaming overwrites it — the evict-save in the ring
  streamer and the call order in `prepareAndLoadGeometry` are deliberate. **And only if that save
  committed** (QA.5): check the `bool`; "When a save fails" lists what each caller does instead.
- (`.eden`, historical) The directory hashmap and the file could diverge between `readDirectory()`
  calls; the stock save re-read it at the start of every save.
- (`.eden` layout) Appended columns place themselves relative to the creature block, whose size is now derived
  per file (above). `EntityData`'s 60-byte layout is still frozen — changing it breaks every
  existing file.
- `twoToOne` returns 0 for out-of-range chunk coords and 0 is treated as
  "corrupt/skip" — worlds cannot extend to negative or ≥ 32768 chunk coordinates.
- ~~Column writes are not atomic; a crash mid-save can corrupt a world (there is no
  journaling; the community's corrupted-world lore is real).~~ **No longer true as of this fork**
  — stock 2.1.1 wrote the world file in place with no protection at all, which is where the
  community's corrupted-world lore comes from. Since S.8 every save is one `.emod` commit record
  (append, `fsync`; a reader ignores an uncommitted or torn tail and the next writer truncates it), so it is all-or-nothing. (Between
  2026-08-25 and S.8 the `.eden` save used a scratch copy or a rollback journal — "Two save
  strategies" above.)
- **`FileManager::loadWorld()` bailing out early (a corrupt/truncated header) does
  NOT, by itself, stop `World::loadWorld()`'s caller from proceeding as if the load
  had succeeded.** `loadWorldThread`/`World::loadWorld` (`World.cpp`) unconditionally
  advance `doneLoading` 1→2 and flip `game_mode` to `GAME_MODE_PLAY` once the loader
  thread returns, whether or not it actually populated `Terrain`. The port's fix: `FileManager`
  reports a refused load through `eden_report_load_failure` (`port/src/seam/LoadFailure.cpp`),
  and `World::finishLoad` checks `eden_load_failed()` and stays on
  the menu, or the engine would render a `Terrain` that was cleared-but-never-repopulated
  (reproducibly crashed within a frame or two). QA.6: the flag is cleared where the next load starts (it used to
  stay set, refusing every later world until restart), and the menu status bar shows the reason. The web build's
  recovery dialog and its `eden_load_restore_backup()`/`eden_load_failed_world()` exports are gone.
  Gate: `--load-fail-selftest` (a world with a flipped file-header CRC, then a good one in the same process; a version 9 `.eden` that
  the converter refuses).

## Safe vs. risky to modify
- **Safe:** adding data to the `reserved` header bytes (that's what it's for —
  subtract from `reserved` as the comment instructs), new save triggers, better
  progress reporting.
- **Caution:** anything that changes `SIZEOF_COLUMN`, the 192-byte header size, the
  append arithmetic, or the `modified`-flag protocol; touching the static file-handle
  state; calling save/load from any thread but the ones that already do.
- **Caution (`.emod`):** record types and the commit protocol are a normative spec
  ([emod-file-format.md](emod-file-format.md)) with a cross-target byte gate (`--emod-selftest`
  against `port/tools/fixtures/emod/`); clear `modified` only after the commit is durable.

## Unbounded-world scan (X.6, 2026-10-11)
A new world sets it FALSE (and its creature slots to 200, or 400 at 256z): nothing carries over from the world before.
`loadWorld`/`loadEmodWorld` set `FileManager::worldUnbounded` (derived, never persisted): TRUE if the header
`pos`/`home` or any saved column (`.eden` directory / `.emod` `columnKeys()`) lies outside the bundled
2880 square. Post-2.1 clients have no edge wall, so `Player::update` skips its clamp for such worlds.

### Q.1a notes (2026-10-21)
- **F12:** `getName`, `probeWorldHeight` and `emodPairsWith` open the `.emod` header-only (`open(path,false,true,true)`). A world whose column records are corrupt is no longer listed as `error~`; it fails on load via the load-failure path.

### World folders: the shared lister (K.0w-4)
`FileManager::listWorlds(std::vector<WorldEntry>*)` is the only world list: `Menu::loadWorlds` calls it (after `adoptLooseWorlds`). Order (D6):
folder worlds and loose `.emod` by `world.emod` mtime, newest first, ties by key; then dropped sources
(`needs_convert`) by name. A `.eden`/archive with a paired `.emod` is hidden and its size goes on that entry's
`original_bytes` (a folder world reads its `original.*`). Skips: `Eden.eden.archive`, PNGs, `error~` names. Behaviour
change: Storage now lists archives too (the menu always did). Delete, photo, share and trailer paths were already on
`worldDirOf`/`photoPathOf`/`sidecarPathOf` (K.0w-1…3).

## The hotbar sidecar `Worlds/<id>/hotbar.json` (UX.8-3)
Not part of the save format: a small JSON file beside `world.emod`, owned by `Classes/Hotbar` (model in `docs/ui.md`
"Hotbar model"). Never exported into `.eden`, never sent in multiplayer; deleting it only resets that world's bar.
```
{ "v":1, "sel":3, "bars":[[ {"id":2}, {"id":7,"c":12}, {"mod":"wonders:marble"}, {"c":31}, null, ... ]] }
```
- `id` = stock block id 1..127 (frozen, rule 4) or a tool sentinel (1000 sign, 1001 command block); `mod` = a mod
  block's `ns:path` (at most 64 chars; never a palette id, which is per world); `c` = paint colour 0..54 (alone: a
  colour slot, 1..54); `null` = empty. `sel` -1..8. `bars` holds 1..8 bars of at most 9 slots (short ones are padded);
  only the first is used until bar flipping exists. Unknown keys are ignored.
- **Untrusted input.** Read through `Classes/Json` with a 64 KiB cap; any wrong type or out-of-range field refuses the
  whole file and the world gets the default bar (prefs `hotbar.last` without mod slots, else the stock nine), with one
  stderr line. A refused file is replaced by the next write, **except** one with `"v"` above 1 (a newer build's),
  which is never overwritten.
- **Read** in `FileManager::finishLoadOnMain` (main thread). **Written** only when the bar changed: after
  `FileManager::saveWorld` and in `World::exitToMenu`, as `hotbar.json.tmp` + rename. Every write also stores the
  same text in prefs as `hotbar.last`; a world with no folder (loose key, multiplayer session) has only that.
- Gate: `--hotbar-selftest`.
