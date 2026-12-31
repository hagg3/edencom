# Conventions, Technical Debt, Assumptions & Limitations

Read this before writing any code. These are the implicit rules the codebase follows
(or violates consistently), plus the traps that bite newcomers.

## Coordinate & naming conventions

1. **Argument order is `(x, z, y)` and y is UP.**
   Nearly every terrain function — `getLand(x,z,y)`, `setLand(x,z,y,…)`,
   `buildBlock(x,z,y)`, `addlight(x,z,y,…)` — takes horizontal x, horizontal z,
   *then* vertical y. But `Vector` fields are `.x/.y/.z` with `.y` up, `Point3D` is
   `{x,y,z}`, chunk indices go `(cx, cy, cz)` in `threeToOne`, and bounds arrays are
   `[x, y, z, x2, y2, z2]`. **Every off-by-one-axis bug in this codebase comes from
   here.** When in doubt, read the callee's loop body.
2. **Storage order**: within a chunk, `CC(x,z,y) = x·256 + z·16 + y` (y fastest —
   vertical strips contiguous). `blockarray`: `x·g_xz_stride + z·g_world_height + y` (the height is runtime — see world-and-terrain.md).
   The RLE bundle transposes to `CC(y,z,x)`.
3. **Two coordinate spaces**: absolute world blocks (≈65,000 near spawn) for logic
   and storage; render space rebased by `fm->chunkOffsetX/Z · 16` for GL. Terrain
   vertex data is additionally in quarter-block units (×4 shorts, ×0.25 modelview).
4. **Screen metrics are derived and change mid-session.** `SCREEN_WIDTH/HEIGHT` come from the window aspect and
   `ui_scale` (`port/src/seam/DisplayProfile.cpp`); `IS_IPAD`/`IS_RETINA` are always true on the port. Layout code
   must be re-runnable and idempotent: `Hud::layoutForScreen()`/`Menu::layoutForScreen()` reset the file-static
   margins they mutate (`marginLeft2` and friends); `Input::screenMetricsChanged()` reads `SCREEN_*`.
   `IS_WIDESCREEN` = more width than the 480-point layout was drawn for.
5. **Singletons as static members**: `World::getWorld`, `Resources::getResources` are
   public static *pointers*, assigned in constructors. `Input::getInput()` is a
   function. Hot data are C globals (`blockarray`, `colorTable`, `blockinfo`…).
6. **`c` suffix** on globals (`chunkTablec`, `getLandc`) ≈ "C/global fast path".
7. **Return conventions**: `-1` = invalid/out-of-bounds block type (distinct from
   air = 0); color 0 = unpainted; hashmap key 0 = invalid.

## Warning policy (QA.23)
Every build compiles with `-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers` (the 2 dropped are
noise: stock params, seam designated tables). About 90 stock warnings remain: fix the ones in any function you touch. **A new uninitialised read or constructor reorder is a build error on the CI linux leg**
(`-DEDEN_WERROR_INIT=ON`: `-Werror=sometimes-uninitialized/uninitialized/reorder-ctor`, clang), not locally.
Initialise to a safe default rather than relying on every branch assigning.
`Terrain::allocateMemory` zeroes `chunksToUpdate`/`columnsToUpdate` (REL.3): they were `malloc`'d and read before written,
so a reused heap block meshed stray columns (the X.28 convert-prompt `keep` leg's flake).

## Technical debt register (the honest list)

- **Threading scars**: a background chunk-mesher and streaming thread were removed
  after race conditions (the author's `//issue #1/#2/#3` comments in `TerrainOps.cpp`
  mark the exact hazards; `archive/crashes/` holds the resulting App Store crash logs). The
  double-buffered chunk fields (and the `chunksToUpdateImmediatley` upload list, since removed), and the sanity-check
  printouts are all scaffolding of that design. The load pthread survives, unlocked. *(Port:
  a later worker pool for meshing and column decode, `MeshPool`, only the retired web build compiled; SM.8
  deleted it, so every target meshes inline. It is in git history.)*
- **Global mutable state**: FileManager's static file handle/header, Terrain's file
  statics, Model's static pools — none of it is re-entrant; exactly one world at a
  time, one of each system.
- **The octree is gone**: `renderTree` is one linear scan of the chunk table (the
  `TreeNode`/`addToTree` code was deleted).
- **Disabled systems kept in-tree**: face merging (meshing), the 1.x shadow columns (`getShadow`, deleted; superseded by H.2's
  `Classes/Shadow.cpp`, which is live), FileArchive compression,
  occlusion queries, noise-seeded runtime worldgen,
  biome-marker PNG input, TestFlight.
- **Copy-paste blocks**: door/portal/golden-cube render loops share 80% of their bodies.
  When fixing a bug in one, grep for its twin.
- **Magic numbers**: streaming threshold `count>140`, progress `/324`, burn cap 300,
  spawn tables, hard-coded layout rects, memory thresholds — all inline. *(Port: the first two now
  scale with the runtime window — `count*324>140*ncols`, progress over `CHUNKS_PER_SIDE²` — B.5b-2.)*
- **The window origin has one formula** (B.5b-1a, 2026-10-11): `windowOriginChunk(pos)` in
  `Terrain.h`, corner-centred. A site that computes `pos/16 - T_RADIUS` itself disagrees with the
  streamer by one row half the time, and the streamer then re-reads that row. The outer ring of the
  window is never meshed (data for its neighbours), so an "is it drawn" or "is it settled" check over
  `chunksToUpdate` must skip it (`slotOnOuterRing`, as `f3_frameEnd` does).
- **Error handling** is `printg`/`printf` logging plus soldier-on; in stock, file I/O failures
  during save could silently corrupt worlds (no atomic writes). *(Port: `.emod` saves are atomic —
  one commit record per save, [save-load.md](save-load.md).)*
- **Stock UB the sanitizer leg found and fixed** (G.2s, 2026-10-24; `-DEDEN_SANITIZE=ON`, CI job `sanitize`):
  `Hud::m_jump`/`take_screenshot` never initialised (heap garbage read on the first frame); `Hud::renderBlockAndBorder`
  copied 36 floats from a 24-float array; `Player` indexed `blockinfo[-1]` when `getLand` answered invalid (flying above
  the world); `CPVRTModelPOD::SetFrame` (now `CreatureModel::SetFrame`) let the last frame blend one key past the animation arrays; `Model.cpp`'s
  `&((unsigned short*)0)[n]` VBO offset. New code: a `getLand`/`getBlock` result can be `-1`, so check it before
  indexing a block table.
- **`Hud::paintColor` was never initialised** (found by G.5b-0's `--scene-shot`, 2026-10-25): heap garbage
  drew the paint button in a different colour each launch until the first pick. The class of bug is
  general: Objective-C `alloc` zeroed every ivar, a C++ `new` does not, so any member the stock `init`
  never assigned is garbage since the de-ObjC conversion. `Hud::Hud` now sets it to 0. When a capture
  differs run to run, suspect this before the renderer.
- **Engine randomness goes through one hook** (G.5b-0): `eden_prefix.h` renames every engine
  `arc4random()` to `eden_arc4random()` (`port/src/shim/foundation/platform_shims.cpp`), a PCG32 a harness
  can pin with `eden_rng_seed()`; unpinned it is `arc4random()`. New engine code that wants a random
  number should call `arc4random()` so captures stay reproducible. (`rand()`/`random()` are not routed.)

## Assumptions the code makes

- Exactly one GL context (GL 3.3 core / ES 3.0), main thread only; the engine draws through `R::`
  (`Classes/Renderer.h`), and `port/tools/gl-call-gate.py` fails any GL call outside `port/src/render/`.
- 32-bit-era struct layout, little-endian, for every byte written to disk
  (`WorldFileHeader` = 192 bytes, `ColumnIndex` = 16, `EntityData` = 60). Compiling
  for a platform that pads differently silently corrupts save files.
- `block8` is *unsigned* since K.1-1 (stock types ≤ `STOCK_BLOCK_MAX` 127; 128–255 the per-world block
  palette, K.1-3: drawn from their definition's rows or as the "missing" block, never rewritten), `color8` unsigned. Before K.1-1 it was signed and
  a byte ≥ 128 was a negative "corrupt" value; a `block8` read widened to `int` is never `< 0` now (only
  `getLand()`'s explicit `-1` is). Non-type byte arrays use `sbyte`.
- Chunk size exactly 16. Height (64/256) and window radius (4–16) are runtime; compile-time sizes use `*_MAX`.
- Chunk coordinates fit in 15 bits (`twoToOne`), non-negative.
- The bundled map exists and matches `DEFAULT_LEVEL_SEED` worlds. *(Port: the bundle is `Eden.emod`;
  the repo-root `Eden.eden` is its source and is not shipped.)*
- Frame time ≈ 1/60 s; physics constants are tuned for it (with a 50 ms clamp).
- Documents holds loose `.eden`/`.emod` sources only transiently: since K.0w every local world lives in
  `Documents/Worlds/<id>/` (`world.emod` plus `photo.png`, `original.<ext>`, `signs/`), and
  `Worlds/.<id>.partial|.migrating` dirs are in-flight staging. Nothing else may be written into `Worlds/`
  (the lister treats every valid-id folder as a world; `FileManager::removeWorldDir` refuses anything else).
  See `save-load.md` "World folders".

## Known limitations

- 1296 resident chunks at 64z, 5184 at 256z (`CHUNKS_PER_SIDE²·CHUNKS_PER_COLUMN`) at the default radius 9; 16,384 at radius 16, 256z.
- One liquid update queue globally; heavy flow re-meshes chunks every tick.
- 200 persisted creature slots in a 64z save (400 in a 256z one, and the real number is
  **derived from the file**, not the version — a save can legitimately have none); 300 live;
  1000 portals; 80 fireworks; 32k vertices per chunk stream (excess silently dropped).
- No multiplayer of any kind; "sharing" is file upload/download. *(Port: Stage MP adds a client —
  [networking.md](networking.md).)*
- *(Port)* The native text raster (`TextRaster_native.cpp`) draws ASCII only: "•", "·", "…" and
  non-ASCII remote names/MOTDs come out as mojibake, so UI strings use `*`, ", " and "...".
- Worlds from 2.2.7+ App Store builds ("New Dawn", 256-block-tall, header `version` 5 or 6) load
  and play natively as of 2026-08-06 — see [world-and-terrain.md](world-and-terrain.md) "Runtime
  world height". They never loaded "height-truncated" as the README claimed: before the Stage-0
  guard this build read every column past the first at the wrong stride (garbage) and the next
  autosave silently overwrote the file at 64 blocks tall, destroying it. A version **above** 6 is
  still refused outright rather than guessed at.
  New World offers both heights (New Dawn 256 is its default, `NewWorldMenu.cpp`), and a 256z world
  saves keeping its own version.
- Stock: backgrounding does not save; only streaming/warp/exit do. *(Port: also on app background,
  on ring eviction of a modified column and on the 60 s autosave — [save-load.md](save-load.md).)*

## When you change X, also check Y

| If you change… | Also check… |
|---|---|
| Block type enum / tables | Save compat (raw bytes on disk!), `enum BLOCK_TYPES` (`Constants.h`), the stock rows of `blockinfo`, `blockTypeFaces`, `blockColor`, `blockTntMap`, `hudBlocksMap`, the sound sets, paint art, tile twins, names/aliases and both picker pages — all data in `media/packs/eden/pack.json` since K.2-3 (`docs/content-packs.md`; `--check-pack` + a `--content-dump` re-pin), atlas tile, and the type's flags in meshing/physics/fire. **The stock id space is full at 127** (`STOCK_BLOCK_MAX`; ids 112–127 since Stage D.2a): there is no room to append another stock type. Tables are `[BLOCK_IDS]` (256) since K.1-1; rows 128–255 belong to the world's palette and are rebuilt at every world load by `BlockRegistry::resolve` (K.1-3; the missing block's rows, `block_row_missing`, until a definition fills one), so a new per-type table is a `BLOCK_TABLES` entry (`Globals.h`), and anything built once from `blockinfo` (like `g_shadow_caster`) must be rebuilt in `resolve()`. Ranges meaning "stock ids" must stay bounded by `STOCK_BLOCK_MAX`; a new block is a registry definition (K.2), not an enum entry |
| `horizon::surfaceOf`, `horizon::Generator` or `horizon::Palette` | The map draws with them too (`Classes/MapTiles`). `surfaceOf`'s results are kept in `map.cache` and tagged by the columns, not by the rule: a new rule needs a new `kMagic` there ([ui.md](ui.md) "The map"). Gate `--map-selftest` |
| What an unsaved column's surface is (`TerrainGenerator::generateColumn`), or which blocks count as a surface | The horizon's copy: `horizon::Generator::column` and the cell rule `horizon::summarise`, whose twin is `emod.py` `horizon_cells` (re-bake `media/horizon/eden-4.png`); `--horizon-selftest` compares all three |
| A per-type behaviour (a sound, climbing, bounce, slip, blast, mining, shadow, unpainted art; K.2-1/K.2-2) | Make it a trait: a `blockinfo` bit, a `blockSoundSets` row or a `blockPaintArt`/`tileTwin` entry read through `Classes/BlockTraits.h`, never a new `type==TYPE_X` at a site (a mod block could never share it). A new per-type table is one `BLOCK_TABLES(X)` entry in `Classes/Globals.h` (which gives it a `BlockRow`/`BlockDef` field, the `defLike` copy, the `resolve()` write and the stock commit/compare) plus its value in `block_row_missing()` and its `pack.json` parsing. Its stock rows go in `media/packs/eden/pack.json` (a schema change updates `docs/content-packs.md` and `Classes/ContentPack.cpp` together, with a fixture under `port/tools/fixtures/content/packs/` whose `expect.txt` `--pack-selftest` must match). Every such change moves `--content-dump`: re-pin `PINNED` in `check-content-dump.py` and `port/tools/fixtures/content/stock-dump.txt` together and say so in the commit; `ORACLE_PINNED` must not move in K.2 (docs/world-and-terrain.md "Per-type behaviour") |
| The block atlases, or the mod-pack schema / loader (K.2-4) | `atlas.png` 66–127 and `atlas2.png` 32–127 are the mod packs' (`ContentPack::loadMods`, `Resources::setModTiles`): a stock tile moved there would be overwritten at world entry. Every atlas2 tile is an **8-frame strip** (`Terrain::render2` shifts V by `frame/16`), so a transparent tile takes 8 slots. The texture is re-created on a change (new `atlas->name`): read it at draw time, never cache it. A mod-schema rule changes `ContentPack::compileMod` with a `mod-*` fixture; an allocation change touches `loadMods` and `--packs-selftest` |
| Anything `World::World()` calls (`Graphics::initGraphics`, `Hud::Hud()`, `Menu::Menu()`) that reads `World::getWorld->…` | The ctor builds `terrain`, then runs `initGraphics`, then `cam`, `player`, `hud`, `fm`, `effects`, `menu`; a C++ `new` does not zero. Since X.34 every subsystem pointer in `World.h` has a `nullptr` default member initialiser (before it, `initGraphics` → `underwaterFog()` read a garbage `hud` whenever the Atmosphere tier was on at boot, i.e. under `--atmo=low/high`, and the iPad Air 2 died with no crash report; UBSan on the Mac shows it as a misaligned `Hud` access at 0xbebebebe…). Null-check what you read: a member is null until its line in the ctor has run |
| `Player` or `Model` movement code, in a change that must not alter how anything moves | `cmp` a `--move-dump=FILE` from before with one from after (port/docs/harness-modes.md) |
| `Player::update`'s tail (after `move()`) | It lives in `postMove`, shared with the noclip branch (`noclipUpdate`, which never calls `move()`); change it there and `--fly-selftest` (`--fly-mutate=move` must fail it). It runs once per sub-step (about 12 a frame in Fly); once-a-frame work goes in `preupdate`, beside `updateAmbience` |
| A new damage source | Route it through `Player::takeDamage`, or noclip stops being invulnerable (it returns early there) |
| A trigger in `Player::move()`/`vertc` (portals, pickups, ladders, liquids, lava, footsteps) | Noclip skips `move()` entirely, so it never fires there; decide if that is intended |
| The jump/crouch HUD slots or `Hud::m_flyup/m_flydown` | While flying they are fly up/down, not jump/crouch; the cycle button is `rflyhit`; `--fly-selftest` taps them via `eden_tap_hud_button_begin(8/9/10)` |
| `colorTable` generation | Every painted block in every existing world re-tints |
| Anything that tests or bakes "night" (skylight 0.35, lamp lights, night LightSets) | Use `sky_isNight()` (`Classes/SkyCycle.h`), never `final_skycolor == colorTable[54]`; code that compares a *painted* sky colour (`paintSky`, `setSky`, the region walk) uses `sky_paintedNight()` and leaves the re-mesh to the cycle while it is on. A new baked consumer must agree with `TerrainChunk::bakedNight` / `SkyCycle::worldLight` (DN.5), or the day/night flip patchworks |
| A block type's flags (`IS_LIQUID`/`IS_OBJECT`) or `TYPE_CLOUD`/`GLASS`/`WEAVE` | Whether it casts a baked shadow (`g_shadow_caster[]`, `Classes/Shadow.cpp`, built from the flags), and so CI's "geometry 64z shadows" `full` if the bundled map holds it |
| Touch arbitration in `Player::processInput` (`inuse`, `movecam`, `placeBlock`, the `num > 1` rule) or the touch look (Stage L) | `Classes/TouchLook` owns the arithmetic only; the slop must stay ONE threshold for tap and look (a look below the tap threshold turns the camera and then builds where the world moved to); the release loop runs before the look loop, so a look's last frame is consumed in `touchlook_end`; `TOUCH_PT_SCALE` is written in `eden_display_apply()` beside `SCREEN_WIDTH`. Gate: `--look-selftest` and its `--look-mutate=` legs; then a device (docs/player-input-camera.md "Touch look") |
| `CHUNK_SIZE` | `SIZEOF_COLUMN` (file format!), progress divisors |
| A save site, or anything that opens `<docs>/<world_name>` (MP.3a) | The multiplayer session redirect: `FileManager::sessionWorld` → `commitSession` (commit to RAM). A session's name `mp:<host>:<port>` is not a path; a new file open must check `sessionWorld` (`--mp-replay`'s last check fails if a session writes to the save directory) |
| A save call followed by something that drops or overwrites the window (exit, warp, streaming) | QA.5: `saveWorld*` return `bool`; go ahead only on `true` (or when `anyChunkModified()` is false and only the window is at stake), else keep the window. Automatic retries respect `saveHeld()`. Table: save-load.md "When a save fails"; gate `--save-fail-selftest` |
| `Classes/Region`, or what `Terrain::setLand` / `setCellState` / `updateChunks` do besides the bytes (a cache, a dirty mark, an entry dropped) | `Region::write` goes past all three and repeats their side effects itself, so a new one goes in both ([world-and-terrain.md](world-and-terrain.md) "Boxes of blocks"). A new block type that faces somewhere needs its four in `base4`, `turnType` and `flipType`. A tool writes through `RegionUndo::edit`, or its edit cannot be undone. A tool reads the box with `BuildTools::readBox`, never `Region::read`, or it loses the box's shape. Gates: `--region-selftest` and its `norelight`, `clobber` and `wholebox` mutants |
| `Classes/Prefab`, or a field of `Region::Clip` | VuencEdit reads the same files: bytes and order are fixed ([prefab-file-format.md](prefab-file-format.md)), and a file comes from anyone, so nothing in it is believed. A new field of `Clip` also goes through `rearrange` (turn, flip), `Prefab::stock` and `encode` / `decode`. Gates: `--region-selftest` and its `prefabaxes` mutant |
| A key, button, HUD rect or tool that acts in play | Select mode (`BuildTools::inMode()`: `active()`, or `picking()` under a picker) turns the hand's tools off and gives the number keys, mouse buttons, D-pad, LB / RB, X, Y and R3 other jobs: say what the new one does there ([player-input-camera.md](player-input-camera.md) "Select mode"). Gates: `--input-selftest`, `--touch-selftest`, `--gamepad-selftest` |
| Any new writer of a chunk's voxels, or `TerrainChunk`'s storage (OPT.F4) | `pblocks`/`pcolors` are `const` views onto a shared air plane until the chunk owns storage: write through `putBlock`/`putColor`, `wblocks()`/`wcolors()` or `landPlanes` (never a `const_cast`: the plane is read-only and a stray write would reach every all-air band on the next save); keep the R.2 empty bit (`docs/world-and-terrain.md`); `--empty-bit-selftest --height=256` and its `noalloc` mutant |
| A new path that writes `pblocks` on landing, or the flat branch of `generateColumn` | `MpWorld::applyDelta` must stay after the recipe and before the `GBLOCK` copy/`addChunk`; `--mp-replay` leg 1 |
| A new world-changing feature (block-painting creature, console verb, script op, inventory) | Is it an E11 gate in a session (`MpWorld::active()`; engine plan §11)? An edit nobody else sees is a silent desync |
| `Terrain::setCellState`, `CmdScript::setCell`, or `World::update`'s order around step 5c (MP.3b) | Both callers share the write sequence (`--cmds-selftest`, `--console-selftest`, `--mp-replay` legs 3-4); remote edits must stay after local ones and before meshing, and the two modal early-outs must keep calling `MpWorld::update` |
| A command-block verb (`kVerbs`, `CmdScript::execute`), or `MpWorld::intentBuild/Mine/Paint/Burn` (K.4) | Mod scripts reach every verb through `CmdScript::runNow`; a row's `luaArgs`/`luaDoc` make its `eden.*` wrapper and stub (`apiVerb` in `Classes/ModScriptApi.cpp` builds the line by the row's `kinds[]`; the parser reads the same kinds, so the `needs` wording must stay byte-identical: saved worlds' blocks toast it). A new verb wants a line in `docs/scripting.md` and `docs/eden-api.lua` regenerated (`--lua-api-dump`); the intent sites queue the scripts' `build`/`mine`/`paint`/`burn` events (`ModScript::noteEdit`). Gate: `--lua-selftest` (legs 3-4) |
| `Classes/ModScript*.cpp`, or anything that calls into Lua | Any Lua call that allocates must run inside `lua_resume` or `protect()` (else Lua's panic aborts); after a yield pop only the yielded values; `--lua-selftest` under `-DEDEN_SANITIZE=ON` and both `--lua-mutate=` legs (they must fail). A library function newly reachable from a script that loops over a count the script picks (C code: the hook can't stop it) needs a cap in the vendored Lua, recorded in `port/tools/vendor-lua-emod.patch`, and a leg-12 case (QA.3) |
| A mine/build path a remote edit could take (MP.3b/MP.4) | A relayed edit must never reach an intent site that sends (echo); remote applies call `setCellState`/engine primitives, never `MpWorld::intent*` (`--mp-replay` leg 6, `--mp-mutate=echo`) |
| A new player edit path (a tool, a gesture, a world-changing move like the portal exit) | Is it an intent site? In a session it must go through `MpWorld::intent*` (or send its own line), else reconcile reverts it on the next `REGION` and nobody else sees it |
| `MpWorld::answerOf`, the burst end, or anything that lets a `SNAPZ` burst erase cells (MPR.1) | Only a burst that is certainly the whole answer to our `REGION` may erase: half a reply, a late one or a pushed strip looks the same on the wire (`docs/networking.md` "Which burst is our answer"; `--mp-replay` leg 9, `--mp-mutate=quietend` / `stripanswer`) |
| Anything that runs once per record or per cell of a `SNAPZ` reply | A town's reply is hundreds of thousands of cells and comes again at every lattice point: no clock read, allocation or hash node per cell (`CellSet`, `Budget::overCell`). Time it with `--mp-replay=… --mp-legs=bench` |
| Anything that writes snapshot cells, or moves the player, in a session (MPR.4) | A snapshot is older than the edits made since its `REGION`: check `editedSince` at the moment of the write. A `SPAWN` arrives before its land: go through `serverSpawn`, which holds the player (`--mp-replay` legs 10a/10b, `--mp-mutate=staleedit`) |
| A queue, set or buffer the server's data can grow (MP) | Count it in `MpWorld::heldBytes()` (or the session's own byte count), or it escapes the 256 MB `TooMuchData` cap (Q.6; `--mp-selftest` `legRobustness`, `--mp-replay` leg 4's held-bytes check) |
| A new server verb, or remote text or a remote position used in a new place (MP) | The sender may be hostile: text through `cleanText`, numbers through `parseNum`'s range, counts and sizes capped before they allocate (`port/src/net/WireText.h`). Add it to `fz_session.cpp` and to `mp_hostile_line` (`--mp-replay` leg 12, `--mp-mutate=rawwire`) |
| A new line or field we send to a server (MP) | The official server must never see it: send it only after the `EMOD` hello was answered and its `use=` names the feature (`docs/networking.md` "Extras"; `--mp-replay` leg 11f, `--mp-mutate=blindhello`) |
| `BurnNode` or the burn list's expiry in `Terrain::update` | `mpLit` (MP.4): the follow-up mine goes out only on a timed expiry with the cell still solid (`--mp-replay` leg 6's TNT and restore cases) |
| `T_SIZE`/`T_RADIUS`/`CHUNKS_PER_SIDE` (window; **runtime** since B.5b-2) | **not** the file format (no save field depends on it; 2026-10-11; `GSIZE` is the literal 2880 since B.5g). Same rules as the height: anything sized at compile time uses `CHUNKS_PER_SIDE_MAX`/`T_SIZE_MAX`; set by `eden_set_window_radius()` before `allocateMemory`; per-frame loops over the window cost (2R)²·bands. Inventory: `WORKING/render-distance-runtime-plan-2026-10-11.md` §2 |
| `T_HEIGHT`/`CHUNKS_PER_COLUMN` (now **runtime** globals) | Anything sized at COMPILE time must use `T_HEIGHT_MAX`/`CHUNKS_PER_COLUMN_MAX`/`MAX_CREATURES_SAVED_MAX` instead — a file-scope VLA is a build error, a stack one is not |
| `WorldFileHeader`/`EntityData`/`ColumnIndex` | All existing saves + the bundled `Eden.emod`/`Eden.eden` + the upload server; the header is also an `.emod` `WORLD_HEADER` record checked against `sizeof(WorldFileHeader)` |
| `findWorldCoords`, `Hud::smallDiv`/`buildDiv`, `Player::smallEdit` (small-block edits) | [player-input-camera.md](player-input-camera.md) "Block picking": the pick returns a voxel plus `fwc_cell`, and every caller reads both right after the call; a new caller that places or mines must handle `fwc_cell.m != 0` or pin the size (tools, doors and burn already get `smallDiv() == 1`). World coordinates near 65536 have ~0.008 of float error: never compare a hit point to a face with less than 0.03. `--smallblocks-selftest` section 5 |
| The `.emod` container (`EdenWorldStore`) | [emod-file-format.md](emod-file-format.md) is normative: change it, `port/tools/emod.py` and the fixture pack `port/tools/fixtures/emod/` together (`--emod-selftest` byte-compares them on every target). A new record type also gets a decode ceiling: `record_decoded_max()` + `emod.py` `DECODED_MAX` + the spec's "Reading" (QA.4; otherwise it falls to 16 MiB). The scan's resync is budgeted (QA.13: 4 × file size + 64 MiB, 32 + `payload_len` per candidate, running out = damage): a change to `scan`/`frame` must keep `emod.py` `_scan`/`_frame` charging the same bytes (both selftests assert the exact count). `SMALL_BLOCKS` (16, MB.1) is **keyed by (x, z) like COLUMN**, not a singleton: `smallIndex_` / emod.py's `('S', x, z)` history, never `latestT_` or the reserved-type pass (`--emod-mutate=smallnewest`). MB.2: the engine side (`readColumn`, `saveEmodWorld`, `resolveHosts`, the `setLand` choke, `Terrain::setCell`) is world-and-terrain.md "Small blocks"; a change there runs `--smallblocks-selftest` and its two legs, and every `.eden` output must keep writing 80 as air (`EdenExporter::transform` and `emod.py` `drop_hosts` together) and the version + creature slots Eden assumes (`EdenExporter::begin` and `emod.py` `eden_shape` together; leg `--export-mutate=sourceshape`) |
| `Classes/Places`, or the `PLACES` record | The rules are the format's (`places_parse`, mirrored by `emod.py` `parse_places` with the same messages; spec "PLACES"). A new kind of place takes a `kind` value; a new field needs version 2, which older builds then leave alone. Gates: `--map-selftest` and its `forgetplaces` mutant, `--emod-selftest`, `--save-fail-selftest` |
| `MOD_DATA` / `eden.store` (K.6-5) | The record's framing is the format's (`mod_data_parse`, mirrored by `emod.py` `parse_mod_data` with the same messages; spec "MOD_DATA"); an entry's bytes are the runtime's (`ModScriptStore.cpp`, `docs/scripting.md` "Saved data"). A change to the value encoding needs a new blob version byte, never a reinterpretation: an entry the runtime did not touch (pack not loaded, read only, undecodable) must still go out byte for byte (`--lua-selftest` leg 22). Compaction copies `MOD_DATA` verbatim in the reserved-type pass |
| zstd (version, level, compile flags) | Byte-identical output on every target (the fixture gate); re-bake `Eden.emod` with `emod.py bake-default` |
| `WorldTrailer` records (`SGN1`/`CMB1`) | `static_assert`ed at 120/528 bytes in `WorldTrailer.h`; existing saves, `emod.py trailer` |
| Block-palette interchange (`BPL1`, export fallbacks; K.1-4) | Two implementations held byte-identical by the fixture pack: `EdenWorldStore.cpp` `trailer_find_palette`/`trailer_put_palette`/`converted_palette` + `EdenEmodConverter::finish` vs `emod.py`'s same-named functions + `write_converted`/`export`; the exporter's target rules (`EdenWorldExport.cpp`, `--emod-selftest` "interchange"); regenerate with `emod.py fixtures-pack` and keep every old line and file byte-identical |
| Meshing (`rebuild2`) | Counting pass and fill pass must agree exactly; a face is `FACE_VERTS` (4) corners drawn through the shared quad index list (OPT.F8: a new face table must pass `tc_initGeometry`'s quad check, and a new opaque bucket goes in `kOpaqueOrder`); `prepareVBO` swap; the CI geometry checksums (`.github/scripts/check-stage1.py`: re-pin only for a deliberate change, and say so in the commit) |
| Shade formula or `SHADOW_REACH_*` (`Shadow.cpp`) | The pinned Classic `full` in `check-stage1.py --shadows` |
| Code that binds a `Texture2D`'s `name` and draws it with its own UVs | Since Q.2 uploads are NPOT (no POT canvas unless `sizeToFit`): the art must be POT or the UVs in image units. Since Q.4 a grey+alpha PNG is LA88, and desktop core turns L/A/LA into R8/RG8 + a per-texture swizzle, so re-uploading RGBA into a name that held LA would keep the swizzle (`port/docs/history/gl-shim.md`) |
| Code that keeps an `R::Tex` / `Texture2D::name` it does not own (a cached name, the pen, a draw state), or destroys one | The owner may destroy it (world exit, `replaceFromImage`, an LRU cache): read the name at draw time, zero your copy when you destroy it, never destroy a name twice. Drivers reuse a freed name at once, so a stale destroy deletes someone else's texture. The texture ledger logs `[texledger] STALE …`; gate `--rejoin-selftest` (+ `--rejoin-mutate=doubledestroy`), `port/docs/renderer.md` § Instruments |
| Anything that calls `Resources::getTex` before a world is entered | Since Q.3 the game set (76 textures) loads at world entry (`DEFER_GAME_TEXTURES`); `getTex` finishes the whole set if it is incomplete, which costs the decode at the menu. A selftest that needs game art calls `loadGameAssets()` first (`--recolor-selftest` does) |
| A GL entry point the GL backend (`port/src/render/gl/`) starts calling | Linux and Windows resolve every GL call through `port/src/render/gl/gl_loader_native.h`: add it to BOTH lists (the X-macro and the `#define` rename), or Windows fails to link (Q.5 added `glMapBufferRange`/`glUnmapBuffer`) |
| A GL call in the backend (`port/src/render/gl/`) that changes or depends on the texture binding, blend, depth test/write, cull or polygon offset | Go through `gl_state`'s ACTUAL cache (`bindTextureNow`, `depthWriteNow`, `applyRenderer`), never raw `glBindTexture`/`glDepthMask`: the cache would go stale and the next draw elide a bind it needs. An upload binds with `bindTextureForUpload` (a real bind, X.32), never an elidable one. Anywhere else a GL call fails `gl-call-gate.py` (the engine has had no GL headers since SM.7). `--render-selftest-gl`'s R3 lines; `--scene-shot` A/B |
| `glMatrixMode`/push/pop/load semantics, or a draw site moving to `R::` | The stacks are `R::mv()/proj()/uv()` (R2); a ported site states everything per draw (`port/docs/renderer.md`). Gates: `--scene-shot` byte-identical against the tree before the change, `--render-selftest` (CI) and `-gl` |
| 2D code that sets a colour / blend / depth / cull / texture for the draws after it (HUD, menus, kits, `Texture2D` callers) | That state is the **pen** (`Pen::` in `Graphics.h`, G.5b-7); only `Texture2D` quads, `Pen::strip` and the preview cubes' tint read it, an `R::` draw never does. Keep the order of pen calls when moving code (a later `Texture2D` draw sees whatever the last call set; `Terrain`'s exit hand-offs set it for the HUD) and diff `--state-trace` before/after |
| A scrolling list, or anything drawn inside `GLW::clipTo` / `R::setClip` | Inside a 2D bracket only, one level, cleared before the bracket ends; flush a `FillBatch` on both sides. Touches are tested against the list's rect too (the clip hides pixels, not hits), `gliding()` before a press that shows on the down edge, and `ScrollView::update(etime)` runs once a frame. `docs/ui.md` "Lists and scrolling"; gates `--ui-selftest`, `--fit-selftest`, `--render-selftest` |
| A setting (a `kSettings[]` row) | `docs/console-reference.md`'s generated tables: rerun `port/tools/console-reference.py native/build/eden_native` or `--console-selftest` fails (G.5b-4 bit it); Settings › that tab's `--shot` page changes |
| The world fog (colour, start/end, `setZFAR`) | G.5b-6: the colour goes through `Graphics::setFogColor` (Terrain) and the terrain passes state it with `Graphics::applyWorldFog()`; creatures (`RenderModels`) use `applyWorldFog()` too since G.5b-7. Fog is off from the sky to the end of pass 1 (portal swirls unfogged, as stock). The start and end are `Graphics::worldFogRange`'s for every pass, the horizon included, and `horizon::drawn()` changes them; photo mode must never be foggier than play (`--photo-selftest`, `--horizon-selftest`) |
| A vertex colour rule in `TerrainChunk::rebuild2` (paint, `blockColor`, tile twins, face shades) | Its copy for distant land, `horizon::Palette::colour` (`Classes/HorizonDraw.cpp`): the two meet at the voxels' edge (`--horizon-shot`) |
| A new draw in the scene pass, or anything about its depth (`R::depthRange`, near/far planes) | While the horizon is on, voxel-space draws stay in [0, 0.9) and only the horizon, the sky and the clouds go behind it ([rendering.md](rendering.md) "The horizon"); whoever changes the range puts it back, or `--render-selftest` fails |
| The lamp light radius or splat (`Lighting.cpp` `light_splat`, the profiles in `Lighting.h`) | R ≤ `LIGHT_RADIUS_MAX` (17) or the per-column 3×3/5×5 rebuild stops being exact (`--light-mutate=r18` must keep failing `--ring-light-selftest`); `refreshChunksInRadius` takes `light_refreshRadius()`, never a raw radius above `CHUNK_SIZE`; Legacy's `.light` hashes must not move (`--stage1` on a `--light-lattice` world, `--light-selftest`); `--light-selftest=modes` (`docs/lighting-liquids-effects.md`) |
| Lighting through `R::drawLit`, or `LightSet` | `--lit-oracle` (Mac, window) compares against real fixed-function GL within 2/255; *Original lighting* off must stay byte-identical (`--scene-shot` with `--set=original_lighting=0`). A light loaded under a non-identity matrix is transformed by it (BlockBreak's is, `port/docs/renderer.md` § Original lighting) |
| A way a live creature dies, leaves or has its slot reused (`Model.cpp`) | Go through `slotGone` (script event `gone`, then `slotChanged`: handles, walk, label, Use verb). `--lua-selftest` legs 29 and 32 |
| A creature type (name, `.edm`, shadow, debris colour, animation frames) | One row of `kCreatureDefs[]` (`Model.cpp`, declared in `Model.h`, MO-4); the console names and the debris colour read it. Still separate, keyed by the same `M_*`: voices (`Resources.cpp` `voFiles`), the model-space boxes, `MpWorld::avatarModel`, `--creature-selftest`'s pins. The recolourable skins/masks (5 of 7) are by file name in `Resources.cpp` `kRecolourSources[]`; add the PNG names there, load order is free |
| A creature model or its draw (`.edm` layout, `Model.cpp` `LoadVbos`/`DrawModel`) | `meshFormat` builds one `R::VertexFormat` per mesh from the position stride (it warns once if another attribute's differs) and a bone batch over 16 matrices is truncated (warned): `pod2edm.py` must keep both true. Gate: `--scene-shot` A/B, whose log line `[eden-scene] … models {"nNumMesh":…}` must show the models loaded (an A/B binary run outside its build dir loads none: `EDEN_BUNDLE`, `port/docs/history/gl-shim.md`), plus `--creature-selftest` |
| A draw from client memory (`R::Geometry` with `vmem`/`imem`, no `Buf`) | The backend copies it into its stream rings (Q.5): interleaved arrays share one copy, only `[min,max]` vertices go up and indices are rebased. VBO indices with client arrays is unsupported (draws wrong geometry); `--shot` UI regions are the visual check |
| A new engine source file | `port/tools/engine-sources.txt`; a seam replacement for a stock file means deleting that file's line from `engine-sources.txt` (archive the file) and adding the seam to `native/CMakeLists.txt` |
| Update order in `World::update` | Streaming/save/mesh/upload dependencies (see execution-flow.md) |
| Anything in a `.h` under `Classes/` | Massive rebuild — headers include each other liberally (Terrain.h ↔ World.h ↔ Player.h circular, broken by forward decls) |
| A preference (a new key, a setting, keybind, console history, MP profile) | Since G.2b-1 every target reads and writes `eden_prefs_*` (`port/src/shim/foundation/eden_prefs.h`; one flat file, `port/src/seam/Prefs_native.cpp`); nothing calls `NSUserDefaults` any more. Keys must not contain TAB/CR/LF, string values not CR/LF. Every `--*` mode runs prefs-ephemeral (`eden_prefs_set_ephemeral`, X.21/Q.1 F13) on every target, so a selftest must not expect a value to persist; `--base-selftest` covers the store |
| Touch delivery (`Input::touches*`, `itouch::touch_id`, anything that reads `isReal`) | G.2b-1: a touch is `EdenTouch` (`Classes/Input.h`), one heap object per live pointer owned by `Input.cpp`'s `activeTouches()`; slots match it by pointer. Don't key on `identity` (0 is a real finger), don't free a touch the engine still holds before its `touchesEnded`/`Cancelled`. Gates: `--touch-selftest` (+ `--window=1024x768 --touch-profile`), `--look-selftest` and its 10 mutations, `--fly-selftest` (+ `--fly-mutate=move`) |
| A `Texture2D` constructor or a recolour source | G.2b-1 (plan D1/D11): paths and label text are `const std::string&` (never add a `const char*` overload: the raw-data constructors take `const void*`), images are `const EdenImage*` that the caller still owns and frees (`eden_image_free`), a font is a `float` point size. `--recolor-selftest`, `--leak-probe`, `--ui-selftest` |
| An engine header (`Classes/*.h`, root `Lighting.h`), or a new one | Every engine header is plain C++ (G.2b-2), and since G.3 nothing compiles ObjC except the Apple walls in `port/src/seam/` and there is no Foundation/UIKit on any include path, so an `@interface`, `NSString*` or `#import <Foundation/…>`/`<UIKit/…>` fails the build on every leg (`Classes/HeaderProbe.cpp`, the G.2b-2 proof, went in G.3). `port/tools/objc-surface.py --check` fails a new `.mm`/`.m` |
| A world name, file name or status-line text in the engine | G.2b-2: they are `std::string` (`Terrain::world_name`, `Menu::session_world_name`, `WorldNode::display_name/file_name`, `statusbar::setStatus/current`, every `FileManager.h` name). `""` is "none" where `nil` was; `statusbar::current()` returns null when nothing shows. Where the old code relied on `stringWithUTF8String:` returning nil for bad UTF-8 (Menu's rename, Console's text, `Menu`'s new-world name), the check is now `utf8_valid()` (`StrUtil.h`, Apple's strict rules); keep one wherever outside text becomes a name. A `WorldNode` is `new`/`delete`. `--base-selftest` covers `utf8_valid`; save gates in `native/README.md` |
| File I/O or a header string field in the engine (`FileManager`, `FileManagerHelper`, since G.2b-4) | It is `EdenFile` / `eden_fs_*` / `eden_bundle_path` (`port/src/shim/foundation/eden_fs.h`): a missing file opens as null, a bundle miss is `""`, nothing makes a `.bak`. A header `name`/`hash` that was written with `getCString:maxLength:` (the save's name and hash, `setImageHash`) is now `eden_cstr_copy(dst, 49/33, s)` (empty on overflow, Apple's rule, D4); the rename paths (`emodSetHeaderName`, `renameWorld`, `applyWorldProperties`) were always plain C `strncpy` (truncating). Keep each as it is, or that field's bytes change. A string that came from outside and may not be UTF-8 goes through `FileManager.cpp`'s `fm_ns` (the old `nil`). Gates: `--save-roundtrip`, `--emod-selftest` and a byte A/B of the saved file |

### Q.1a notes (2026-10-21)
- **Q.1a:** `threeToOne` doesn't wrap `cy`, so `addToUpdateList*` now reject `cy` outside `[0,CHUNKS_PER_COLUMN)` (F16). `Portal::paintPortal` takes `(x,y,z)` with y vertical, unlike the Terrain `(x,z,y)` convention; `paintBlock` passed them swapped (F28).
