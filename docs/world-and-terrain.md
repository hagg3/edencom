# World Representation & Terrain System

## Purpose
How voxels are stored in memory, how the "infinite" world illusion works, how blocks
are read/edited, and how gameplay dynamics (fire, TNT, doors, portals) are layered on
top of the voxel grid.

## Key constants (`Classes/Constants.h`)

| Constant | Value | Meaning |
|---|---|---|
| `CHUNK_SIZE` | 16 | Blocks per chunk edge |
| `T_SIZE` | **288 by default, runtime** | Resident window edge, in blocks (`CHUNKS_PER_SIDE`×16; 512 at radius 16) |
| `T_HEIGHT` | **64 or 256, runtime** | World height, blocks (4 or 16 chunks) |
| `T_RADIUS` | **9 by default, runtime (4–16)** | Half the window, in chunks — the *Render distance* setting (B.5b-2) |
| `CHUNKS_PER_SIDE` | **18 by default, runtime** | Window edge in chunks (`2·T_RADIUS`) |
| `CHUNKS_PER_COLUMN` | **4 or 16, runtime** | Vertical chunks |
| `STOCK_BLOCK_MAX` | 127 | Highest stock block type id (111 until Stage D.2a; the stock id space is full). Was `NUM_BLOCKS` until K.1-1 |
| `BLOCK_IDS` | 256 | Rows in every per-type table, one per value of the unsigned type byte (K.1-1) |
| `BLOCK_SIZE` | 1.0f | World units per block |

## Runtime world height (2026-08-06)

World height used to be hard-capped at 64 by a `#define`. It is now a **per-world runtime
value**: 64 or 256 — the 256-block-tall "New Dawn" variant (header `version` 5 or 6 in a `.eden`,
16 bands in an `.emod`; see [eden-file-format.md](eden-file-format.md)). One binary opens both, and
**a 64z world costs exactly what it always cost**. A new world gets the height the New World screen
parked (its default choice is New Dawn 256, `NewWorldMenu.cpp` `kHeights`, S.5e); conversion writes
256z by default too (the `upgrade_256z` setting).

`T_HEIGHT`, `T_BLOCKS`, `CHUNKS_PER_COLUMN` and `MAX_CREATURES_SAVED` are now macros over
globals (`g_world_height`, `g_t_blocks`, `g_chunks_per_column`, `g_max_creatures_saved`), set
by `eden_set_world_height()` / `eden_set_creature_slots()` in `Classes/Globals.cpp`. Three
rules follow, and breaking any of them is silent:

1. **A fixed-size declaration cannot use them.** Use `T_HEIGHT_MAX` (256),
   `CHUNKS_PER_COLUMN_MAX` (16) or `MAX_CREATURES_SAVED_MAX` (400) for anything whose size is
   fixed at compile time (`creatureData[]`, `renderList[]`, `TerrainGenerator`'s `tblocks`/
   `tcolors` scratch, the `columns[]` locals, `TerrainStream.cpp`'s `rebuildList`). The
   compiler catches this one — a VLA at file scope is an error.
2. **The height must be set before `Terrain::allocateMemory()`**, which sizes `blockarray`,
   `lightarray` and the chunk table from it. `World::loadWorld` does that by probing the save
   file's header (`FileManager::probeWorldHeight`) before it allocates. A world that does not
   exist yet answers 256 if the New World screen parked 256 for it, else 64.
3. **The hot path pays for the stride, not the multiply.** `GBLOCKIDXCLEAN` uses a precomputed
   `g_xz_stride` (`T_SIZE*g_world_height`) rather than multiplying two globals per access.
   Measured on the load+mesh path (on the retired web build, `web-port-final:web/tools/headless-load-timing.js`,
   9 runs per build, 2026-08-06): median first-load 67.0 ms with runtime height vs 67.0 ms with the
   old literal constants. The cost is not detectable. (Native equivalent: `--stage1 --mesh-bench=N`.)

## Runtime window radius (B.5b-2, 2026-10-12) — *modified from stock*

The resident window is runtime too, by the same mechanism as the height. `T_SIZE`, `T_RADIUS` and
`CHUNKS_PER_SIDE` are macros over `g_t_size`, `g_window_radius`, `g_chunks_per_side`, set by
`eden_set_window_radius()` (`Globals.cpp`; it also re-derives `g_xz_stride`, `g_t_blocks` and the
toroidal offsets `g_offcx/z = T_SIZE*100`). `World::loadWorld` calls it right after
`eden_set_world_height`, before `Terrain::allocateMemory`, with `eden_window_radius_for_world(height)`
(`port/src/seam/Settings.cpp`): the **Render distance** setting (key `render_radius`: 4–10 / 12 / 16 chunks,
default 9; iOS stops at 12, which carries a 2 GB warning. X.17 added 4–8 under a new key because the value is stored as an index;
the old `render_distance` index migrates once);
`EDEN_WINDOW_RADIUS=N` overrides it (the native harness pins 9 for every scripted mode unless
`--radius=N`). It applies at the next world entry, never to an open world; leaving Settings in a single-player world
with a larger value than the live window shows a "Reopen this world" dialog (`eden_settings_menu_close`). The height's three rules
hold unchanged: fixed-size declarations use `CHUNKS_PER_SIDE_MAX` (32) / `T_SIZE_MAX` (512) —
`renderList`/`renderList2`, `rebuildList`, the dirty `list`, `stale[]`/`ring[]`, the stack `isloaded`
(a stack VLA compiles on clang but not on every toolchain, so it is `[MAX][MAX]` too); set before
allocate (`allocateMemory` also reallocates if it ever sees a live table of another shape); and the
hot path was measured first. Nothing on disk depends on it (§1.2 of the plan; `GSIZE` is the literal
2880 since B.5g).

- **Hot-path cost: not measurable.** `GBLOCKIDXCLEAN`'s `%T_SIZE` is now a real divide (`sdiv` in
  `TerrainChunk.cpp.o`), where 288 compiled to a multiply. Native `--stage1 --mesh-bench=15` (Mac,
  Release, 490 chunks re-meshed synchronously, medians of 15, three runs): 64z 42.3 ms literal vs
  41.8 ms runtime, 256z 42.9 vs 42.4; the raw window read (5.3 M `GBLOCK`s) 0.67 vs 0.67 ms.
- **Thresholds are fractions now:** the bulk reload's `count>140` / `count>300` became
  `count*324 > 140*(2R)²` (exactly 140/300 at R9). Per-frame budgets stay absolute (the ring's 1
  column, `BULK_RELOAD_CHUNK_BUDGET`, the lighting sweep's 108 columns): a bigger window takes more
  frames, not more per frame.
- **Fog follows the meshed radius** (`eden_meshed_radius_blocks()` = `(R−1)·16−8`: 120 at R9, 136 /
  168 / 232 at R10 / 12 / 16): see [rendering.md](rendering.md) `setZFAR`.
- **Per-frame whole-window loops** (`renderTree` ×1 since P.7, the dirty and upload scans, the outer-ring sweep)
  grow with (2R)²·`CHUNKS_PER_COLUMN` — 16,384 chunks at R16 256z. Headless Mac frame (update +
  render, GL no-op'd): p50 0.042 ms at R9 256z, 0.154 ms at R16 256z; windowed `--preset-probe`
  view Auto 2.03 → 2.41 ms. Cheap enough not to cap the radius or rewrite them (decision 2).
- **Memory** (Mac headless footprint, CPU side): 64z 36 / 43 / 48 / 73 MB and 256z 84 / 102 / 141 /
  230 MB at R9 / 10 / 12 / 16. The iPad's numbers are owed (ROADMAP Stage T.B16). (The retired web
  build held 256z to R12: R16 256z measured 342 MB of its 512 MB linear-memory cap.)
- Gates: the B.5b-1 walk/evict/light gates at R12 and R16, both heights (CI runs `--evict-selftest`,
  `--ring-light-selftest` and `--shadow-selftest` at `--radius=16`); at the time, native matched the
  web checksums at R16 64z and R12 256z; ASan clean at R4, R10, R12 and R16 (it found `rebuildList[13000]`, which a
  16,384-chunk window overran). `WORKING/render-distance-runtime-plan-2026-10-11.md` §4.1.

### The horizon grid

`Classes/Horizon` holds low-detail land past the resident window: a grid of 4×4-block cells (`top`, `type`, `paint`,
3 bytes) round the player, 512 blocks out (Near) or 1024 (Far, 0.9 MB), and draws it
([rendering.md](rendering.md) "The horizon"). `horizon::g_mode` follows Settings > Experiments > *Horizon* (Off, Near, Far; read
live). `--horizon=off|near|far` overrides it for one run, and the reference-pinned harness modes force Off. Off allocates
nothing. Default: Off on every device class; the Graphics preset does not touch it.
- **Cell rule** (`horizon::summarise`, the twin of `emod.py`'s `horizon_cells`): a block column's surface is its highest
  block that is not air, a cloud (19, 101) or a small-block host (80); liquids count. A cell's `top` is the second
  highest of its 16 surfaces + 1 (held to 255), so a lone post does not raise it; its colour is the most common
  (type, paint) at that height or one lower. Types are the stored bytes, palette ids included.
- **Sources, per chunk column:** the world's committed column if the `.emod` has one, else its generator
  (`Generator::column`: the baked `eden-4.png`, the flat slab, `classic_height`, or void). The grid is toroidal by chunk
  column; a column is `UNKNOWN`, `OWED` (saved, not read yet) or `FILLED`, never a guess.
- **When:** `horizon::update` runs last in `World::update`'s play branch, on the main thread, for 2 ms a frame (1 ms on
  mobile): first the patch meshes whose columns are all in (nearest first, at most 2 a frame), then the grid: generator
  columns, then saved ones, each nearest first. At least one unit of work a frame. `saveEmodWorld` summarises each column
  from the bytes it stages and hands them over only after `commitBatch` succeeds, so an unsaved edit never shows and a
  failed save changes nothing; the patches that show a changed column are rebuilt. The file is only read.
  `World::exitToMenu` frees it; a multiplayer session forces it off.
- **Following the player:** once the eye is 16 blocks from the middle column's centre (along x or z) the grid re-centres
  on it: columns still in range keep their cells, the rest are `UNKNOWN`, and both passes start again from the eye out.
  Patches out of reach are freed; new ones draw nothing until their columns land. A teleport is the same, with nothing
  kept. A new block definition (`BlockRegistry::resolveCount`) or new atlas tiles (`Resources::atlasUploads`) rebuilds
  every patch.
- The map ([ui.md](ui.md) "The map") uses `surfaceOf`, `Generator` and `Palette` on its own, with the horizon on or off.
- Gate: `--horizon-selftest`.

### Memory: what a tall world actually costs

The per-world arrays scale 4× at 256z: `blockarray` 5.4 → 21.5 MB and 1296 → 5184 chunk objects at
8 KB each at the default radius (the dense `lightarray`, 15.9 → 63.7 MB, is gone since Stage R / R.3:
the light field is a sparse brick store, ~0.1–0.2 MB on a world with a few lightboxes). The rest is
**mesh** memory, which scales with how much solid terrain there is, not with the height alone — a
tall world that is mostly air costs much less. Native per-radius footprints are in the bullets above;
the 2026-08-06 wasm-heap table (413 MB for a full 256z world) is at `web-port-final`.

## Block identity: type + color

Every voxel is two bytes:
- `block8` type — `enum BLOCK_TYPES` in `Constants.h` (0 = air, 1 = bedrock, …,
  ramps/side-ramps in groups of 4 orientations, liquids at 4 fill levels, doors and
  portals as 2-block-tall composites, `TYPE_BT*` = "block TNT" variants that explode
  into a 5×5 patch of their base material).
- `color8` paint — index into the global `colorTable[256]`; 0 = unpainted.
  The table is generated procedurally in `Hud::genColorTable()`:
  entry 0 is white, then 54 entries = 9 hues × 6 shades via HSV (hue column 8 is the
  grayscale ramp). `NUM_COLORS` is 54.

Per-type static properties are tables in `Globals.cpp` whose stock rows 0..127 come from the **stock content pack**
`media/packs/eden/pack.json` since K.2-3 (loaded at boot by `Classes/ContentPack`, before any mode; schema and
rules in [content-packs.md](content-packs.md); the C initialisers are gone, `pristine-engine` keeps them):
- `blockinfo[BLOCK_IDS]` — bit flags (`IS_FLAMMABLE`, `IS_NOTSOLID`, `IS_RAMP`,
  `IS_ATLAS2` = drawn in transparent pass, `IS_LIQUID`, `IS_WATER/IS_LAVA`,
  `IS_OBJECT` = rendered as a mesh object not a cube, `IS_DOOR`, `IS_PORTAL`,
  `IS_HARD`, `IS_BLOCKTNT`, …; K.2-2's behaviour traits `IS_CLIMB` … `IS_NOSHADOW` are bits 18–23, see
  "Per-type behaviour" below). **This table is the single source of truth for block
  behaviour**; a stock row is a block's `traits`/`flags` in the pack, and a new block is a
  definition (K.2-4 mod packs), never a new enum entry (the stock id space is full).
- `blockTypeFaces[type][6]` — which atlas tile each of the 6 faces uses.
- `blockColor[type][3]` — intrinsic tint.

**Ids 112–127 (Stage D.2a, 2026-10-10)** are the 16 blocks the 2026 game added to NewFormat256z
worlds: `TYPE_ORE_SAND`=112, `SPACE_STONE`, `CARPET`, `SNAKESKIN`, `OBSIDIAN`, `CHEESE`,
`SPACE_DIRT`, `SPACE_GRASS`, `MOSS`, `DARK_MATTER`, `SPACE_SAND`, `SNOW`, `MOONROCK`, `BASALT`,
`DARK_TILE`, `TYPE_ALGAE`=127 (names from VuencEdit). **Textures since D.2t (2026-10-10):** the
2026 game's art, appended to `atlas.png` as tiles 32–47 (colour) and 48–63 (greyscale) —
`blockTypeFaces` = `TEX_NEWBLOCK+i`×6 and unpainted faces swap to `TEX_NEWBLOCK_COLOR+i` drawn white,
exactly as grass/TNT/brick swap to their `_COLOR` tiles ([rendering.md](rendering.md)). `blockColor`
keeps VuencEdit's `BLOCK_RGB` for every place one flat colour stands in. (D.2a drew them as
`TEX_CLOUD`×6 — the pure-white tile 25 — times `blockColor`.) `blockinfo` = plain solid
(`IS_HARD`, like stone; nothing flammable), `hudBlocksMap` = −1 (no BT variants exist, so the TNT
second-block pick veils them), `blockTntMap` = 0 (only read for `IS_BLOCKTNT` types). Before D.2a,
`rebuild2()`'s `type>NUM_BLOCKS` repair turned every one of them into stone in the world and the
next save kept it (D.2c). K.1-3 removed the repair altogether: no byte is ever rewritten by the mesher.
**127 is the last stock id**: no further stock type can be appended, and these 16 can never get BT
shadows. **Since K.1-1 (2026-10-31) `block8` is an unsigned char** (it was signed) and every per-type
table (`blockinfo`, `blockColor`, `blockTypeFaces`, `hudBlocksMap`, `blockTntMap`, `g_shadow_caster`)
has `BLOCK_IDS` = 256 rows. Before K.1-1 a byte ≥ 128 was negative and indexed the tables out of bounds;
`getLand()` callers that treated it as "invalid" (`< 0`) now see a solid type. The non-type byte arrays
that used to borrow `block8` (stock `TerrainGen2`'s `elevation`/`biomez`, `TerrainGenerator` `tcolors`) are `sbyte`.

### The block registry and the world palette (K.1-3, 2026-10-31)
`Classes/BlockRegistry.{h,cpp}`; plan `WORKING/block-registry-plan-2026-10-31.md` §4. Type bytes 0–127 are
the stock ids, fixed forever; each has a canonical name, the enum minus `TYPE_`, lowercased, under
`eden:` (`TYPE_STONE_RAMP1` → `eden:stone_ramp1`, `TYPE_BTGRASS` → `eden:btgrass`). The console's short
names (`stone`, `lamp`, `oresand`, …, moved from `CmdScript` in K.1-3) are aliases; an unqualified name
resolves to aliases only. Since K.2-3 both are a view of the stock pack (its block ids and `"aliases"`,
`BlockRegistry::setStock` at boot); `stockName()` is NULL before it loads. Bytes **128–255 are world-local**: the world's `BLOCK_PALETTE`
record ([emod-file-format.md](emod-file-format.md)) maps each to a `namespace:path` name, at most 128 a
world, never freed (D8).
- **Load never rewrites a voxel (D11).** `FileManager::loadWorld` calls `BlockRegistry::resetWorld()` first
  (new worlds and multiplayer sessions have no palette); `loadEmodWorld` reads the record and calls
  `loadPalette`, which runs `resolve()` before the first column is read: rows 128–255 of every per-type
  table (the `BLOCK_TABLES` list in `Globals.h`) come from the definition registered under each name, and
  `g_shadow_caster` is rebuilt (`shadow_buildCasterTable`).
- **The missing block (D4/D10/D12).** A byte with no entry, or whose definition is not loaded, gets the
  placeholder rows (`block_row_missing`, `Globals.cpp`; static init fills all 128 with them):
  `blockinfo` = `IS_HARD | IS_MISSING` (solid, breakable like stone, not flammable), every face
  `TEX_MISSING` (atlas tile 65, a magenta/black checker), `blockColor` magenta (particles), `hudBlocksMap`
  −1, `blockTntMap` 0, `blockSoundSet` 0 (`eden:generic`), `blockPaintArt` 0. `IS_MISSING` (bit 17, runtime only) makes the fill pass draw it unpainted; its
  paint byte is kept. Toggling a mod off and on loses nothing.
- **Definitions** (`BlockDef`: name, fallback stock type + paint, and a `BlockRow`, one field per `BLOCK_TABLES` entry) are keyed by name.
  Since K.2-4 the game registers them from **mod packs** at every world entry (`ContentPack::loadMods`,
  `World::loadWorld`, before the load pthread; `docs/content-packs.md` "Mod packs"): one definition per valid
  block, named `<pack id>:<block id>`, kind `cube` + traits, and the previous load's are unregistered first
  (only the ones the loader registered: `--registry-selftest`'s programmatic `emod:test_0…128`, D18, stay).
  `--packs-selftest` is the end-to-end gate with the bundled example pack.
- **Allocation** happens only when the console or a command block first places a name whose definition is
  loaded (`BlockRegistry::acquire`; `CmdScript` parses it as `TYPE_BY_NAME` so parsing never uses a slot).
  On an unflagged world it first runs `FileManager::preparePaletteAllocation`: the **flag compaction**
  (`EdenWorldStore::compact(true)`), which reserves every latent byte ≥ 128 in the file as
  `emod:unknown_<id>` (D13), then reloads that palette, so the new id is never one old garbage holds. The
  lowest free id wins; the 129th name is refused (D17). A dirty palette is written by the next save's batch.
  Refused in a multiplayer session (D7), and while the palette is locked (a flagged file whose record does
  not decode, or decoded only from an older version).
- **Interchange (K.1-4):** an own-format `.eden` export keeps the bytes and carries the palette as a `BPL1`
  trailer section, which import/download turns back into the record and flag; every other export target and
  every upload write each byte's fallback (`fallback_type`, plus `fallback_paint` when non-zero; no entry →
  stone), counted per name in the export report. Convert to 64z keeps the palette. Details:
  `save-load.md` "Export", `emod-file-format.md` "Target formats".

Gates: `--registry-selftest` (CI, every leg) and `--newblocks-selftest` (manual; it also checks the
missing-block rows with no world open).

### Per-type behaviour: traits as tables (`Classes/BlockTraits.{h,cpp}`, K.2-1 + K.2-2, 2026-11-01)
Plan `WORKING/data-driven-content-plan-2026-11-01.md` (D8, D9, D11). Each per-type decision a mod block could
share is one inline function in `BlockTraits.h` (K.2-1 extracted them verbatim from their sites), and since
K.2-2 each is a **table read**. The stock rows were generated from K.2-1's oracle, so they answer exactly what
the old `type==TYPE_X` chains did (quirks included); a mod definition (K.2-4) carries the same rows. Every
function bounds its argument (callers pass −1, Model's 999999 sentinel, HUD tool cells ≥ 1000): out of range
is "no trait" and sound set 0.

| Function | Reads | Sites (all callers) | Notes |
|---|---|---|---|
| `trait_buildSound` / `breakSound` / `landSound` / `stepSound` / `tntGroup` | `blockSoundSets[blockSoundSet[t]]` | `Player::placeJumpBuild` / `tapBuild` / `tap` (mine), `Player::pushOut` landing, `Player::move` footsteps, `Terrain::tntSoundForBlast` | 25 `eden:` sets (below); land/step −1 = silent; the landing site still skips ice |
| `trait_climbable` | `IS_CLIMB` (bit 18) | `Player::vertc` (`ladderInReach`, `collideBlock`), Player autojump, `Player::boxBlocked`, creature autojump (`Model.cpp`) | ladder, vine. |
| `trait_bouncy` | `IS_BOUNCY` (19) | `Player::pushOut`, `Model.cpp` | trampoline |
| `trait_slippery` | `IS_SLIPPERY` (20) | `Player::pushOut`, `Model.cpp` | ice + ice ramps/sides; `IS_ICE` still means "melts" |
| `trait_blastproof` | `IS_BLASTPROOF` (21) | `Terrain::explode` ×2 | bedrock, steel |
| `trait_unbreakable` | `IS_UNBREAKABLE` (22) | mine path, `Terrain::destroyBlock`, `CmdScript` `explode` | bedrock, golden cube |
| `trait_noShadow` | `IS_NOSHADOW` (23) | `shadow_buildCasterTable` | cloud, glass, weave |
| `trait_paintArt{Chunk,Batch,Cursor,Icon,Picker}`, `trait_paintArtParticle(t, tile)` | `blockPaintArt[t]` (`ART_*` site mask), `tileParticleArt[tile]` | `TerrainChunk` chunk/batch paths, `Graphics::drawCube`, `Hud` icon + picker, `BlockBreak` ×2 | the six old lists disagreed, so the trait is a per-site mask; a mod block's `paint_art` is `ART_ALL` |
| `trait_hasUnpaintedTwin` / `trait_unpaintedTwin` | `tileTwin[tile]` (0 = none) | `TerrainChunk` ×2 swap chains, `Graphics` cursor | grass side, TNT side/top, brick, 112–127 greyscale → colour; indexes `atlas.png` tiles |

**Sound sets** (`blockSoundSets[]`, `{name, build, brk, land, step, tnt}`, in order of the first stock type
using each): `generic` (0: air, trampoline, cloud, shingle, gradient, golden cube, portals, 112–127, the
missing block), `bedrock`, `stone` (stone, dark stone, cobblestone), `dirt` (dirt, grass ×3), `sand`, `leaves`,
`tree` (+ wood ramps), `wood` (+ ladder, wood sides), `tnt` (+ firework), `brick`, `ice`, `crystal`, `water`
(×4), `weave`, `vine`, `lava` (×4), `stone_shaped` (stone ramps + sides), `shingle_ramp`, `ice_shaped`,
`shingle_side`, `glass`, `flammable` (doors + the block-TNT family), `lightbox`, `flower`, `steel`. The old
chains were per-event, so a set is a tuple, not a material (brick builds as stone but mixes into a blast as
"other"; sand builds generic and breaks as dirt). **D9, deliberate:** the chains tested `IS_FLAMMABLE` live, so
with *Fire melts ice* on ice built and broke as wood; the tables do not (`--content-dump` fails if a fire toggle
moves a sound).

Rows 128–255: `blockSoundSet` and `blockPaintArt` are `BLOCK_TABLES` entries (`Globals.h`), so a `BlockDef` carries
them beside `info`, `resolve()` writes them, and the missing block has set 0 / no art. Since K.2-3 every stock
row of these tables (sets, per-type set and art mask, tile twins) is data in the `eden` pack
([content-packs.md](content-packs.md)): `"sound_sets"`, each block's `"sounds"`/`"paint_art_sites"`/`paint_art`
trait, each tile's `"unpainted"`/`"particle_art"`.

**What still names a `TYPE_*` (K.2-2 audit, `grep TYPE_` by file, comments excluded):**

| Where | Lines | Verdict |
|---|---|---|
| `TerrainGenerator`, `MpWorld` (stock worldgen, the wire's default column) | 58 + 17 | stock ids by design: worldgen is K.2-W |
| `Hud.cpp` | 172 | the stock picker pages + `hudBlocksMap` (pack data since K.2-3; `picker_page_of` reads the pages); the icon/picker tile picks (TNT side, firework, brick colour, ladder face 3, ramp shape) and the object icons (flower, golden cube, door, portal) are bespoke kinds; cloud + held creature is the creature tool |
| `Terrain*.cpp` | 132 | kinds: TNT/firework/block TNT, doors, portals, golden cube, lightbox light, liquids, ramps (ice ramp melt), fire, `blockTntMap` (data) |
| `Player.cpp` | 72 | kinds: liquids (water/lava physics), ramps (`pushOut`'s ramp + ice-ramp ranges), golden cube pickup, portals, firework/lightbox placement, cloud = creature preview. **Stock-only on purpose:** the climb sound (`collided==TYPE_VINE` → `S_VINE`, else `S_LADDER`: a mod climbable sounds like a ladder; a climb sound per set is K.2-A) |
| `TerrainChunk.cpp` | 53 | kinds: ramp/side meshes, custom, lightbox, objects, liquids; the paint-art branch's `type!=TYPE_VINE` (vine keeps white with no twin: a mod gets that by naming a tile as its own twin) and grass-top / dirt tints stay |
| `Liquids`, root `Lighting.cpp`, `Firework`, `Resources`, `Util`, `Graphics` (ramp shapes, cloud alpha), `BlockBreak` (cloud = generic debris tile, firework, dirt tint) | 38 + 6 + 2 + 11 + 6 + 14 + 9 | kinds (liquid levels, light emitters = K.2-L, shapes = K.2-S) |
| `Model.cpp` | 14 | ramps/ice-ramp ranges (kinds); creature spawn refuses leaves (stock-only: creatures, K.2-C); creature grass recolour |
| `CmdScript.cpp` | 12 | `set`/`fill` refuse bedrock only (the world floor; a mod `unbreakable` block stays settable, as the golden cube is); `explode` skips TNT and relights a lightbox (kinds) |
| `FileManager`, `FileManagerHelper`, `SignTool`, `Input`, `EdenWorldStore.h`, `WorldProps*` | small | file conversion, the sign tool's steel post, `TYPE_NORMAL`/`TYPE_FLAT` are world types, not blocks |

**`--content-dump`** prints every per-type table (`blockinfo`, `blockColor`, `blockTypeFaces`, `hudBlocksMap`,
`blockTntMap`, `g_shadow_caster`, the stock names), the console aliases, both picker pages, the oracle (each
function above over all 256 type values, the twins over every atlas tile), and since K.2-2
the `## sound sets` and `## traits` (per-type set name + art mask) sections, then its SHA-256. `.github/scripts/check-content-dump.py` (CI, every leg incl. the iOS simulator) pins the SHA, diffs
against `port/tools/fixtures/content/stock-dump.txt`, and separately pins the `## oracle` + `## tiles` text
(`ORACLE_PINNED`, K.2-1's, never moves in K.2). A deliberate behaviour or table change re-pins `PINNED` and the
fixture in the same commit. Since K.2-3 this text is what the `eden` pack compiles to: the engine prints it
from the tables `loadStock` filled.

## The toroidal resident window

The world is conceptually huge (chunk coordinates are packed into 15 bits each by
`twoToOne` (`Util.cpp`) — so the addressable world is 32,768 × 32,768 chunks;
the default world's centre sits at chunk (4096, 4096) ⇒ block ≈ 65,536).

Only a **`T_SIZE`×`T_SIZE`×`T_HEIGHT` window around the player** (288 wide by default, up to 512 at Render distance 16 — B.5b-2; 64 tall normally, 256 for a v5/v6 world) is in memory, in two parallel
structures, both indexed *modulo the window size* so absolute world coordinates can be
used directly:

1. **`block8* blockarray`** — flat type-only cache used by all hot-path reads
   (meshing, collision, lighting). Access macros in `Terrain.h`:
   ```c
   GBLOCKIDX(x,z,y) = ((x+g_offcx)%T_SIZE)*g_xz_stride
                    + ((z+g_offcz)%T_SIZE)*g_world_height + y
   // g_xz_stride == T_SIZE*T_HEIGHT, precomputed; the height is runtime (see above)
   ```
   `g_offcx = g_offcz = T_SIZE*100` exist only to keep the `%` result positive.
   Because indexing is modular, **no data moves when the player walks** — streaming
   overwrites the cells that now map to the newly-entered columns.
   Note colors are *not* in this array; color reads go through the chunk objects.

2. **`TerrainChunk** chunkTable`** — `CHUNKS_PER_SIDE`²×`CHUNKS_PER_COLUMN` = 1296 chunk objects at the default 18×18 (5184 at 256z; 16,384 at radius 16, 256z), allocated once per world in
   `Terrain::allocateMemory()` and **reused forever** (never
   freed/reallocated during play; `resetForReuse()`/`setBounds()` repurpose them).
   Indexed by the `threeToOne(cx,cy,cz)` macro (`Terrain.h`), again modulo
   `CHUNKS_PER_SIDE`. A chunk knows its absolute bounds in `pbounds[6]` — comparing
   `pbounds` against the expected coordinates is how the code detects that a table
   slot still holds a stale, faraway chunk (see streaming below).

Each `TerrainChunk` (`TerrainChunk.h`) owns:
- `pblocks`, `pcolors` — authoritative type+color, 4096 bytes each, layout `CC(x,z,y) =
  x*256 + z*16 + y` (y fastest ⇒ vertical strips are contiguous, matching the save
  format). **They are read-only views (OPT.F4, lazy storage):** a chunk that has never held a
  non-zero byte owns no storage and both point into one shared, read-only, all-zero `g_airPlane`.
  Writers go through `putBlock`/`putColor` (a zero written into a lazy chunk allocates nothing),
  `wblocks()`/`wcolors()` (allocate one 8 KB block on first use) or `landPlanes(blocks, colors)`
  (a landing band: two all-zero planes, or `NULL` for air, leave the chunk lazy and free what it
  owned). `Terrain::addChunk` frees the storage of a band that landed all-air through a per-voxel
  path (`dropPlanesIfAir`); a chunk dug back to air keeps its storage until its slot takes a new
  column. The `const` views make a writer that forgets the allocate a compile error; a `const_cast`
  write faults (the plane is in read-only memory). Readers, the mesher and the save copy read
  through the views and see the same bytes either way, so nothing on disk changes.
- Mesh state (see [rendering.md](rendering.md)): staging vertex arrays, per-face
  vertex counts, GL buffer names — one copy (the `rt*`-prefixed twin set `prepareVBO()` used to
  publish into went in SM.8).
- `StaticObject* objects` — extracted door/portal/golden-cube/flower instances.
- `modified` flag — set on any edit; drives incremental saving.

The colored point-light field (RGB byte per voxel, same toroidal indexing) was stock's dense
`Vector8* lightarray`; since Stage R / R.3 (2026-10-03) it is `lightbricks`, one optional 12 KB
brick per toroidal chunk slot, allocated only where a lightbox's light lands and never freed during
play; see [lighting-liquids-effects.md](lighting-liquids-effects.md).

### Memory budget
Measured on the default world (`--perf-probe`, headless, malloc in-use from menu to the end of a walk): the resident
world costs `chunks × 336 B + owned × 8,192 B + (T_SIZE+1)² × (T_HEIGHT+1) B + ~8 MB`, where `chunks = (2R)² ×
T_HEIGHT/16`, a chunk object is 336 B of bookkeeping and `owned` counts the chunks holding a non-zero byte (the
lazy storage above; the `--perf-probe` ledger prints it as `plane_chunks`). On the default map 39 % of the
resident chunks are all air at 64z and 85 % at 256z, so the 256z window costs little more than the 64z one beyond
its `blockarray`. The fixed ~8 MB is decoded PNGs kept for the recolour pipeline, two buffers allocated in
`Terrain::render` and fonts. Totals: 64z 15/25/50 MB and 256z 18/41/103 MB at R = 4/9/16 (before lazy storage
every chunk owned 8.5 KB: 256z was 77 MB at R9, 126 MB at R12). Chunk meshes live in GL buffers, not malloc, and
are not counted. Stock also had
lightarray ≈ 15.9 MB and a low-memory mode that dropped it; with R.3's brick store the light costs ~12 KB per lit chunk
(none in the default world), and that mode is gone.

## Reading and writing blocks (`TerrainOps.cpp`)

Read APIs (world coordinates, `(x, z, y)` order — see
[conventions-and-pitfalls.md](conventions-and-pitfalls.md)):
- `getLandc(x,z,y)` — free function, raw `GBLOCK`, no bounds check except what the
  macro provides. Fast path used everywhere.
- `Terrain::getLand` — adds y bounds check and a fully-wrapped `GBLOCK_SAFE`.
- `getColorc` / `Terrain::getColor` — go through the chunk's `pcolors`.

Write path — always go through these, never poke arrays directly:
- `Terrain::setLand(x,z,y,type,chunkToo)` — writes `blockarray` and (if `chunkToo`)
  the owning chunk's `pblocks` + `modified` flag. Does **not** mark meshes dirty — except, since
  H.2 (*modified from stock*), `shadow_onSetLand` after the write, with shadows on, dirties the chunks a block turning into or out of a caster re-shades (3×3 columns ×
  `[y−23, y−1]`; docs/lighting-liquids-effects.md "Baked shadows"). Every runtime edit comes
  through here; the landing paths (`readColumn`, `fmh_readColumnFromDefault`, TerrainGenerator)
  do not, and need no shadow upkeep (the mesher reads `blockarray` directly). AT.2b: `Precip::onSetLand` / `Precip::onLanded` (from
  `addChunk`) keep the rain's column-top cache current the same way (no-ops while rain is off;
  docs/lighting-liquids-effects.md "Weather" › Rain).
- `Terrain::updateChunks(x,z,y,type)` — the standard "place a
  block" primitive: clears color if erasing, calls `setLand`, then marks the chunk
  and all 6 face-neighbouring chunks dirty via `addToUpdateList`. **Modified from stock
  (D.3c, 2026-10-10):** erasing (type 0) also calls `SignTool::anchorBecameAir`, which drops
  every sign and the command-block (`CMB1`) record anchored on that block (and, since D.4b, its
  runtime "running" flag) — mining, TNT
  (`destroyBlock(…, blast=true)`), fire and receding liquids all write air through here, so this is the one
  hook. Load and column streaming never come through it, so out-of-window records are never
  touched; a block placed *in front* of a sign only hides it (docs/rendering.md).
  Command-block scripts (D.4c, `CmdScript::setCell`) write through the same pair as a build
  (`updateChunks` + `setColor`, lightbox light out/in, liquid sources removed/added — since MP.3b that
  sequence is `Terrain::setCellState`, which a multiplayer session's remote edits share; since FIX.1
  overwriting a door or portal half with anything outside its family clears the partner half and
  the portal entry, as `destroyBlock` does), so their `set
  … air` takes a command block's record too. They never write a non-resident cell (the toroidal
  arrays would wrap it onto another column: `CmdScript.cpp`'s `resident()` checks the chunk's
  `pbounds`), bedrock, a door/portal half, the player's cell or (with a solid block) another command
  block.
- `Terrain::setColor` — writes chunk color, returns whether it changed.
- `Region::write` — a whole box in one call, past all of the above ("Boxes of blocks" below).

### Small blocks (MB.2, 2026-11-29) — *modified from stock*
A **host** is a voxel whose type byte is 80 (`TYPE_CUSTOM`, row 80 `custom` in the stock pack) and paint 0; its
n³ cells (n = 2 for ½ blocks, 4 for ¼) are in its chunk's `TerrainChunk::hosts`, a vector of `SmallHost`
(`Classes/SmallHost.h`: `idx` = CC index, `n`, `cells` = n³ types then n³ paints, index `(cx·n + cz)·n + cy`)
sorted by `idx`, empty in almost every chunk (24 B per chunk + 132 B per host, ≤ 256 hosts per chunk). Stock
had only commented-out scaffolding (a dense `SmallBlock*` array that never shipped); it is gone.
- **First use asks once** (`Hud::confirmSmallBlocks`; every player path that can set the bit: building, mining and painting at ½/¼ in `Player::smallEdit`, and placing a copy or prefab that holds small blocks in Select mode): a world without FileHeader bit 1 shows "This world will need Emod 0.7+"; OK lets the next try do it (and `prepareSmallBlocks` sets the bit), Cancel changes nothing. `Terrain::setCell` and `Region::write` never ask, so scripts don't.
- **Badges:** `FileManager::getName(name,&badges)` and `WorldProps::badges` read bit 1 (EXP) and the palette bit (MOD) from the header-only open; the My Worlds row draws them as chips (`ListRow::setBadges`), World Properties as two value rows.
- **One API** on `Terrain`: `hostAt`, `setCell(x,z,y, m, cx,cz,cy, type, paint, &why)` (a 1/m cell; a plain voxel
  of an allowed type becomes a host of itself first, a ¼ cell upgrades a ½ host losslessly, and the result is
  stored canonical: uniform → that block or air, a ¼ host that fits ½ → ½) and `clearHost`. It refuses in a
  session, for a cell type `trait_smallCellAllowed` rejects (plain cubes and grasses, stock list
  `emod::small_cell_type_ok`, plus every palette id), splitting a block that is not allowed, a non-resident
  column, the 257th host in a chunk, splitting a block with a sign or command block on it, and a file that cannot be
  flagged (`FileManager::prepareSmallBlocks`). Edits go through `updateChunks`, so the chunk is `modified` and
  re-meshed; an edit that leaves the host as it was returns before that. `paintCell` is the same call for paint
  alone: types and air stay.
- **The choke point:** `Terrain::setLand` erases the host entry whenever anything but 80 is written over an 80,
  so mining, TNT, fire, a console `set` or a remote edit can never leave stale cells. `setBounds` and
  `resetForReuse` empty the vector, so a column landing in a slot never inherits the old occupant's hosts.
- **Load:** `FileManager::readColumn` fills `hosts` from the column's `SMALL_BLOCKS` in the same call;
  `Terrain::addChunk` runs `resolveHosts` first (an 80 without cells → air, not `modified`; `g_orphan80`).
  Save and the file side: save-load.md "`.emod` worlds", emod-file-format.md "SMALL_BLOCKS".
- **Meshing:** each non-air cell is drawn as a cube of its own size with the cropped tile (rendering.md
  "Small-block hosts"); a full block always draws its face toward a host. A host is solid to every other
  reader. Gate: `--smallblocks-selftest`.
- **Rules (MB.6):** a host is solid to liquids (water spreads around it, never into it), never burns, and a mine or
  an explosion removes it whole; creatures see a full voxel. A sign (`SignTool::use`/`set`, `eden.setsign`) can't
  hang on one; the command-block tool only ever places into an empty cell, and a block with a sign or command block is
  never split by mining or painting, so those edits never make a host of an anchor. Type 80
  stays unplaceable by `set`/`fill`/`eden.set` (`CmdScript.cpp` `placeable`); `set … air` over a host removes it
  through the `setLand` choke point. Gate: `--smallblocks-selftest` section 7.
- **Editing (MB.4):** `Terrain::smallCellFree`, `paintHost` (a size-1 paint: every cell takes the colour, the voxel's
  own paint byte stays 0; a repaint changes nothing and sends mods no
  `paint` event, a change sends one with the painted colour) and `destroyBlock` on a host (clears it; the break or blast debris is the host's most common cell type). The pick, the Build size and the
  badge: player-input-camera.md "Block picking".

### Boxes of blocks (`Classes/Region`)
Reads a box of the world as data (a `Clip`), turns or flips it, writes it back anywhere in the loaded area. The building tools and mod scripts ([scripting.md](scripting.md) "Clips") use it. It is the only bulk
writer of voxels, has no UI, and is single-player only. Main thread, before the frame's mesh pass.
- **A clip** holds types and paints (`(x·nz + z)·ny + y`, y fastest), the cells of each small-block voxel, and the name and stand-in of
  each mod block, and its signs and command blocks (`Hung`: the record with its position zeroed, and its cell).
- **A clip can have a shape,** seen from above: `Clip::columns`, a byte a column, empty = the whole box. `read` takes one and neither reads nor counts what is
  outside it; `write` leaves those columns to the world, whatever its flags and mask; `turn`, `flip`, `fill` and `repeat` carry it along. Sizes and limits are
  those of the box round it. `footprint(points)` makes one from an outline: the columns inside by the even-odd rule, and every one the outline crosses.
- **Two kinds of read.** A copy (`flags` 0) is made fit to place elsewhere: half a door or portal at the edge becomes air, air is
  unpainted, mod blocks get their names, and signs and command blocks come along. `EXACT` keeps the bytes as they are and reads no signs or command blocks, for undo in the same world; give `write` the same flag. It also lifts the size cap,
  since such a box can be a row taller than the edit.
- **`write` is whole or nothing.** It refuses, with a reason and nothing changed, a box that is empty, over `maxCells()` (64³ on Air 2-class
  devices, 128³ elsewhere), outside the world or not wholly loaded, a session, a chunk that would hold more than 256 small-block voxels,
  and a file that cannot take small blocks. Otherwise every cell is in when it returns (128³: about 4 ms on a Mac); only the meshes and
  the lamps' light follow over the next frames (lighting-liquids-effects.md "Light after a bulk edit").
- **`replace`, `repaint` and `repeat`** change or tile a clip and give the mask of cells to write; the first two work on an `EXACT` read.
- **It does itself what `setLand` and `setCellState` do for one block:** both copies of the voxels, the empty bit, `modified`, the small-block
  entries, the rain and lamp caches, and one mark per chunk that shows the change (a block to each side, and as far down as shadows
  reach). A new side effect of `setLand` belongs here too.
- **Not like block by block:** bedrock is neither written nor overwritten. The other half of a door or portal goes with the half that was
  written over, so `Result::changed` can be one row taller than the box. Written liquids do not start to flow, liquid already running in the box
  stops there, fires in the box go out and leave their block, and doors in it are shut.
- **`SKIP_AIR` and `mask`** leave cells to the world. The rules above follow the cells written, not the box.
- **Signs and command blocks** go with a block that becomes air. An `EXACT` write leaves the others alone, except a command block that is no longer
  steel. A copy brings its own: a cell it writes gets the clip's records in place of those it had, and one that is there already, byte for byte, stays, so a
  copy pasted over itself changes nothing (VuencEdit's rule too). New ones go at the end of the trailer. What the world can't take (512 command blocks, 1 MiB, a
  trailer that can't be read) is left out and counted (`leftSigns`, `leftCmds`); the blocks land all the same. `Result` returns those that went, with their
  place in the trailer, and those that came.
- **Turning.** `turn` sends `(x, z)` to `(z, nx−1−x)`, the direction VuencEdit's rotate uses. A type that faces somewhere is one of four in a row,
  and a turn subtracts 1 within its four:

  | Types | Offset 0, 1, 2, 3 |
  |---|---|
  | Ramps 24–39 | high side +z, −x, −z, +x |
  | Corner pieces 40–55 | solid sides +x+z, −x+z, −x−z, +x−z |
  | Doors 66–69, portals 75–78 | faces −z, +x, +z, −x |

  A sign's side (`a`) and the way it reads (`c`) turn and flip with it.

- **Mod blocks** pasted into another world take that world's number for the name. Where the name has no definition they become the stand-in its
  palette recorded; in a small block, stone if the stand-in cannot be a small cell.
- **Gate:** `--region-selftest`; its mutants `--region-mutate=norelight` and `=wholebox` (a write ignores the shape).

### Undo for boxes (`Classes/RegionUndo`)
A building tool writes through `RegionUndo::edit`, never `Region::write`. `step(redo)` undoes or redoes one edit; `press(redo)` is that for a button or
key, with the result in the status line. The tools themselves are Select mode ([player-input-camera.md](player-input-camera.md) "Select mode").
- **An entry** is the box that changed, before and after, packed with zstd, and the signs and command blocks the last write there took down and put up. A 128³
  edit of a building holds about 13 KB and takes about 20 ms on a Mac, its undo the same; 64³ about 2 ms. An edit that changes nothing makes no entry.
- **The limit** is 2 MB on Air 2-class devices, 8 MB elsewhere. The oldest go first. An edit too large to hold alone is refused before anything is written.
- **Only cells the edit changed are written back**, and of those only the ones still as the edit left them. Anything placed, painted, mined or burnt since
  stays and is counted (`Outcome::kept`). A liquid that ran into the gap or out of it is no such change: it is less than a full block, or has its own kind above.
- **Signs and command blocks** come back byte for byte to their old place in the trailer (`WorldTrailer::insertSign` / `insertCmd`), so an edit and its undo leave the
  same trailer bytes. Those a paste brought go again, unless their block or their words were changed since. A sign hung by hand since goes only if its block becomes air, and returns with the redo.
- **Not loaded:** `step` answers `AWAY` and changes nothing; `goThere` warps to the chunk corner in the middle of the box, whose window holds any box that
  was ever loaded whole. `press` asks first.
- **A player buried** by an edit or an undo is lifted to the first free space above (`Player::unstick`), except in noclip.
- **It ends with the world** (`Terrain::unloadTerrain(true)`); a warp keeps it. Nothing is allocated before the first edit.
- **Gate:** `--region-selftest`; its mutants `--region-mutate=clobber` and `=keepsigns` (an undo leaves the signs a paste brought).

Dirty-list mechanics: `chunksToUpdate[]` (per chunk) + `columnsToUpdate[]` (per
column, an iteration accelerator). Drained once per frame by
`prepareAndLoadGeometry`, which calls `prepareVBO()` on each chunk straight after its successful
`rebuild2()` (mesh-before-upload by construction). `refreshChunksInRadius` marks the 27 chunks at
{-r,0,+r}³ around a block (r ≤ `CHUNK_SIZE`).

## Gameplay operations on blocks

All in `TerrainOps.cpp`:

- **`buildBlock(x,z,y)`** — places `hud->blocktype` with
  `hud->block_paintcolor`. Ramp types auto-orient: `getRampType` inspects which of the
  4 side neighbours are solid; two adjacent solid sides ⇒ becomes a corner ("side")
  piece, otherwise faces the player's yaw quadrant (`yawQuadrant()`; block TNT's side fill passes
  `fullWhenEnclosed`, which makes three or more solid sides the full block). Doors/portals place two stacked
  blocks (`TYPE_*1+r` bottom encoding direction, `TYPE_*_TOP` top). Lightboxes call
  `addlight(…, +1)` and refresh chunks in `light_refreshRadius()` (the lamp light profile's radius, `docs/lighting-liquids-effects.md`). Golden cubes decrement the
  `goldencubes` inventory.
- **`destroyBlock(x,z,y,blast)`** — one removal for a break and a blast: a break refuses
  `trait_unbreakable` (bedrock, golden cube) and spawns break particles; a blast (`blast=true`,
  from `explode`, whose caller already skips `trait_blastproof`) refuses only the golden cube and
  spawns explode particles. Both remove liquid sources, keep the paint on the air cell, remove
  paired door/portal halves, and lightboxes subtract their light.
- **`paintBlock(x,z,y,color)`** — recolors, handles lightbox re-light and painting
  both door/portal halves.
- **`burnBlock(x,z,y,causedByExplosion)`** — adds a `BurnNode` to the global
  singly-linked `burnList` if the type `IS_FLAMMABLE`. Life: 6 s normal blocks; 4 s
  TNT (0.5–0.8 s if chained from an explosion). Registers a looping fire sound and a
  fire particle emitter. `BurnNode::mpLit` (MP.4, in-memory only) marks a fire the
  local player lit in a multiplayer session: its timed expiry, with the cell still
  solid, sends the follow-up mine (`MpWorld::burnFuseOut`, [networking.md](networking.md)).
- **Fire propagation** (`Terrain::update`): 1 s after ignition
  (`BURN_SPREAD_TIME`) a burning block ignites its 6 neighbours. On expiry: TNT →
  `explode` (sphere radius `EXPLOSION_RADIUS=5`; if the TNT was painted, the
  explosion *paints* instead of destroys — that's the paint-bomb feature), firework
  blocks launch, `TYPE_BT*` → `blocktntexplode` (builds a diamond of the base
  material, or ramps for the side variants). More than 300 simultaneous burns trips
  `endDynamics` which clears all fire/liquids/effects — the anti-meltdown valve.
- **Spread stops at the window edge** (modified from stock by B.5b-1b, 2026-10-12): `burnBlock`, the
  liquid spread in `Liquids.cpp` and `explode`'s block loop first ask `isColumnResident(x,z)`
  (`Terrain.h`: does the slot for that column hold it?). The toroidal arrays alias columns `T_SIZE`
  blocks apart (288 at the default radius), so stock fire or water reaching past the edge wrote into the opposite edge.
- **`warpToPoint` / `warpToHome`** — save the world with a warp position, then
  unload+reload terrain around the target. Warping is implemented as a save/load
  cycle, not a teleport; the `.emod` store stays open across it.

Doors and portals are *stored* as voxels but *rendered and animated* as extracted
`StaticObject`s (see [rendering.md](rendering.md)); portal linking/teleportation is in
`Portal.cpp` ([lighting-liquids-effects.md](lighting-liquids-effects.md)).

### Doors
A door is `TYPE_DOOR1`–`4` (the bottom half, which holds the facing) under `TYPE_DOOR_TOP`.
- **Open or shut** is a set of bottom-half positions on `Terrain`, outside the voxels: `doorIsOpen(x,z,y)` takes either
  half, and drawing, the remesh and both collisions read it. *Use* flips it (`toggleDoor`, which plays the sound), each door on its own; nothing
  else does. It is never saved: every door is shut when a world is entered. It outlives a remesh, streaming out and a
  warp. `setLand` drops a door's entry when either half becomes another type, and `Region::write` that of every door it writes, so a new door there starts shut.
- **Shutting is refused** while the player's box is in the panel or a creature is anywhere in the doorway (`CreatureTouches`).
- **Shut, it blocks:** the player by a thin panel (`doorBlocks`), a creature by its two whole blocks.

  | Bottom half − `TYPE_DOOR1` | Shut on | Open on |
  |---|---|---|
  | 0 | z min | x max |
  | 1 | x max | z max |
  | 2 | z max | x min |
  | 3 | x min | z min |

- **In a multiplayer session** the set is not used: a door is open while the player is under 2 blocks away, never blocks
  the player, stays a wall to creatures, and `Terrain::render` plays the sounds of the ones it draws.
- **Gates:** `--door-selftest`; *Use* on a door, `--gamepad-selftest`.

## Streaming (ring streaming + the bulk reload)

**Modified from stock by B.5b-1a (2026-10-11): walking now streams column by column ("ring
streaming"); the `count > 140` bulk reload is left for jumps.** The stock description stays under
item 3, because the bulk path still runs it for teleports. Plan and gates:
`WORKING/render-distance-runtime-plan-2026-10-11.md` §3.

`Terrain::prepareAndLoadGeometry` (`TerrainStream.cpp`), every frame while `loaded`, one function per
step and in this order (load-bearing): `scanWindow` → `followWindowShift` → `startBulkReload` /
`bulkReloadSlice` (a jump) or `ringSlice` (a walk) → `light_syncLandedColumns` → `light_relightSlice` → `dropOuterRingMeshes` →
`pickDirtyChunks` → `meshPickedChunks` → `lightingSlice` (while a full light sweep is owed). Both landing
paths take their columns from `staleNearestFirst`. In detail:

1. Compute desired window origin `m_chunkOffset* = windowOriginChunk(player.pos)` (`Terrain.h`):
   `floor((pos+8)/16) − T_RADIUS`, centred on the nearest chunk **corner**, so every edge is
   136–152 blocks away. Stock was `pos/16 − T_RADIUS` (+edge 128–144, −edge 144–160).
   `FileManager::loadWorld` uses the same helper, so a load reads exactly the window the streamer
   wants. **Per window shift** (B.5b-1a): `fm->chunkOffsetX/Z` (the render origin, and "the
   window" for creature activation) follows `m_chunkOffset*` the frame it changes, and
   `loaded_new_terrain` (sky regions) is set; the creature top-up waits until the ring has caught
   up (2a). Stock moved the render origin only on a bulk reload.
2. For each of the `CHUNKS_PER_SIDE`² ground-level chunk slots (18×18 by default), compare `pbounds` with the desired
   absolute coordinates → count stale slots.

   **2a. Ring streaming (`0 < count ≤ 140`, B.5b-1a).** Each frame lands the nearest stale
   columns, `RING_COLUMN_BUDGET` (1) of them. Per column (`Terrain::landColumn`, which the bulk
   reload's slices below call too):
   - **drop the departing occupant's dynamics** (B.5b-1b, `Terrain::dropDynamicsInColumn`): its
     burn nodes end the way `endDynamics` ends them (the block becomes air) and its liquid nodes are
     dropped (`Liquids::dropColumn`). They are keyed by absolute coordinates and read through the
     toroidal arrays, so left alone they would simulate against the column landing in the slot and
     get it saved with water or air in it;
   - if the occupant has a `modified` chunk, **evict-save** first (save-before-stream):
     `FileManager::saveWorldKeepDynamics()`, i.e. `saveWorld()` without `endDynamics`, so fire and
     water elsewhere in the window carry on. One save covers every modified resident column;
   - `readColumn`.

   **Autosave** (B.5b-1b): `Terrain::update` saves with `saveWorldKeepDynamics()` once
   `g_autosave_seconds` (60) of engine time have passed since the last commit of any kind
   (`g_seconds_since_save`, zeroed by `saveEmodWorld`) and a resident chunk is `modified`; not
   mid-load or mid-bulk-reload. It replaces the periodic save the walk reload used to be. The
   **Autosave** setting (`Settings.cpp`, Saves: Off / 1 / 2 / 5 min, default 1 min) sets the
   period; Off leaves the evict-saves, which are not optional. One autosave is an `.emod` append of
   the dirty columns + creature record + header (measured: 1.7 KB for two edited columns), never a
   rewrite of the file. Warp,
   exit, the Save button, app background and the bulk reload keep the full `saveWorld()`.
   `--evict-selftest` (native) is the gate: edits survive a walk out and back and a reload, a fire
   tower + water in the evicted column leave no node outside the window and no other column changed,
   an edit to a not-yet-landed slot during a bulk reload survives the return trip (FX-8), and its
   `--evict-mutate=nosave|nodrop` legs fail.

   When `count` is back to 0 the ring settles what it owes: `addMoreCreaturesIfNeeded()` after a
   shift. Light is per column (B.5b-1c, 2026-10-12): after the ring's landings and before meshing,
   `light_syncLandedColumns()` re-lights the 3×3 of slots around every slot whose occupant changed,
   from the lightboxes of the 5×5 around it, byte-identical to a full sweep
   (docs/lighting-liquids-effects.md). It replaced 1a's stopgap of a full window sweep after any
   lit slot was overwritten. A straight walk needs < 0.4 columns a frame (18 per
   crossing), a diagonal ~0.8; T.B15 tunes the budget on the device. Measured on the Mac
   (`--stage1 --walk`, `port/tools/ring-walk-gate.sh`): a 160-block walk lands 180 columns with 0 bulk
   reloads and ends identical (geometry + chunk-state hashes) to a fresh load at the end point, at
   64z and 256z, for ±x, ±z, diagonal, there-and-back and a square. Known costs: pacing across a
   chunk **centre** line shifts the window back and forth and re-reads 18 columns per shift (no
   hysteresis yet). Light (B.5b-1c) costs ~0.1–0.35 ms per landed column on the Mac; since P.10
   (2026-10-14) a slot already known to hold no lightbox is not rescanned, ≈ 0.01–0.02 ms with none.

   **The outer ring is data-only.** `columnMeshable` (was `columnMeshableDuringReload`, asked only
   mid-reload) is asked every frame, and a lateral outside the window counts as not resident, so
   the window's outer ring of 68 columns is never meshed; it is there so its inner neighbours can
   mesh. (Stock folded the laterals round the window and meshed an edge column against the opposite
   edge's data.) Two things keep the ring undrawn. `Terrain::addChunk` calls
   `TerrainChunk::dropGeometry()` on every landing, because the slot's old mesh belongs to the column
   that left. A per-frame sweep drops whatever a ring chunk still holds (a trailing column that was
   inner before the shift) and re-dirties it. `dropGeometry` keeps the GL
   buffer names (M3(a)) and resets the flags `rebuild2()` leaves, so a dropped chunk hashes the same
   however it got there. The ring stays dirty while it is the ring, and `f3_frameEnd` ignores it.
   **With baked shadows on (H.2)** `columnMeshable` also waits for the 4 diagonal columns, because a
   top face reads its 8 neighbours' shadow tops; all 8 neighbours of a meshable column are inside the
   window, and a column that becomes meshable late is still dirty from its own landing. Off, it is
   the 4-wait above. `--shadow-selftest --shadow-mutate=nodiag` is the gate that this matters.
   Meshed radius: `(R−1)·16−8` blocks (120 at the default radius), past every fog end. `eden_debug_terrain_geometry()` reports
   `ring_cols` and `bulk_reloads` since launch.
3. If `count > 140`: a two-frame hysteresis
   (`hit_load_counter`) shows the "Loading" status bar, then the steps below run. **Stock (before B.5b-1a): walking did
   not stream column by column.** Crossing one chunk boundary makes only 18 slots stale, and the
   `count ≤ 140` branch did nothing. Stale far-edge slots stay drawn at their old positions, outside
   the view distance, until more than 140 have built up. A straight walk therefore reloads every
   **8 chunk rows (128 blocks)**, about 144 columns in one go. A diagonal walk reloads after about
   5 chunks, about 155 columns. At 256z that is ~18 MB of column reads per reload (~4.5 MB at 64z).
   A **warp** takes a different path: `warpToPoint`/`warpToHome` → `saveWorld(Vector)` +
   `loadTerrain`, which reads all 324 columns synchronously. (Corrected 2026-10-03 by the `.emod`
   F.2 code read. This line used to say "player crossed roughly a chunk boundary".)
   **What the player sees (confirmed on screen 2026-10-11, `WORKING/b5-walk-lag/`):** after k crossings
   only 9−k resident columns lie ahead, so from the 3rd crossing the window edge sits inside the fog
   distance, and at k=7 the terrain ends 1–2 chunks ahead with bare sky beyond. This is stock 2.1.1.
   Two more facts belong with it. (a) The window is not centred on the player: `floor(pos/16)−T_RADIUS`
   puts the +edge 129–144 blocks away and the −edge 144–159. (b) This reload is also the walk's
   autosave, and `saveWorld` starts with `endDynamics(TRUE)`, so every ~128 blocks walked puts out every
   fire and stops every liquid. **Ring streaming (2a, B.5b-1a) removes the visible edge and the walk
   reload, and corner-centres the window.** The bulk reload now runs for jumps only, and it still
   saves with `endDynamics` (a jump re-homes nearly every slot, so every node would alias); walking
   no longer stops fire or water (B.5b-1b).
   - `fm->saveWorld()` (flush modified columns **before** they get overwritten!),
   - update `fm->chunkOffsetX/Z` (the render-origin rebase),
   - `updateLightingBegin()` (zero the light; the *recompute* is deferred, below. Since R.3 this
     zeroes only the lit bricks, where it was a 16 / 64 MB memset),
   - **frame-budgeted from here on** (modified from stock, 2026-08-13 — the whole reload used
     to happen inside this one call, a measured 104–131 ms main-thread block on a teleport or a
     Warp Home): `bulk_reload_active` latches, and each frame spends
     `BULK_RELOAD_CHUNK_BUDGET` (96) chunks' worth of `landColumn(cx,cz)` (the ring's
     drop-dynamics → evict-save-if-modified → `readColumn`; the start's save leaves nothing modified,
     so the evict-save only fires for an edit made to a still-stale slot during the slices: a command
     block, Lua, an MP `writeResident`) — **nearest-to-the-player first**, since collision reads
     `blockarray` directly — from the save
     file if the directory has it, else from the bundled default world / generator. The budget is
     in chunks rather than columns so it stays flat at 256z, where a column is 4× the bytes and
     4× the mesh work. The file handle is reopened per slice, because an autosave in between
     renames a `.savetmp` over it.
     The same budget limits every mesh pass (item 4), so a reload's meshing spreads over frames too.
     **The reload's frame also has one clock (OPT.F12)**, started at the top of the pass, before the save:
     reads stop after `Terrain::streamFrameMs` (`STREAM_FRAME_BUDGET_MS`, 4 ms) and meshing at the latest
     `PASS_MESH_AFTER_STREAM_MS` (4 ms) after that, so save + reads + meshing no longer add up (an Air 2
     spent 28-31 ms in a teleport's first frame when each had its own allowance). The 3x3 columns around
     the player, and at least one column a frame, land whatever the clock says. Harness:
     `--stream-frame-ms=` (0 = the chunk budget only).
     **Since Stage R / R.2b (2026-10-03) a landed column is charged its *occupied* chunks**
     (non-`typesEmpty` bands, at least 1), not `CHUNKS_PER_COLUMN`, and a frame reads at most the 64z
     column count (`BULK_RELOAD_CHUNK_BUDGET/4` = 24). Emptiness is only known after the read, so the
     column that crosses the budget still lands. 64z is unchanged (the cap is the old
     budget); a 256z column of 64z-shaped terrain now costs what the 64z column costs, so the reload
     reads ~24 columns a frame instead of 6. **What grows is bytes per frame at 256z** (`.eden` stores
     an air band as 8 KB of zeros), up to 4×: ~3 MB a frame. Mac, F.3 hooks, same binary A/B, medians
     of 3: 144-column walk reload (E2) **27 → 10 frames, 361 → 213 ms**, the same 10 frames as 64z;
     the E2 worst frame went 28 → 40 ms (per rep 28.6/14.6/27.8 → 39.9/39.8/29.8), which is 64z's own
     spread with identical scheduling (40.3/39.5/26.7). Warps (E1) are unchanged: they read
     synchronously in `loadWorld`. On cold flash (F.3: ~70 MB/s at 256z) 3 MB is ~45 ms, so whether
     the worst frame is acceptable on a device is ROADMAP R.4's call. **R.4 (2026-10-04, iPad Air 2)
     said no, so it ships OFF** (`g_read_budget_bands=false`, the stock count; this paragraph now
     describes the opt-in path, native `--read-budget-bands=1`). 256z E2 on the device: on = 10
     frames, 400–580 ms, worst frame **69–97 ms**; off = 27 frames, 580–650 ms, worst frame
     **33–39 ms** (64z: 52–67 ms; F.3, before Stage R: 69 frames, 1430 ms, 48 ms). Revisit after
     S.4, when `.emod` stops storing air bands as bytes.
   - when every column has landed *and* the meshing they dirtied has drained:
     `addMoreCreaturesIfNeeded()`, `loaded_new_terrain`, and the lighting recompute
     (`update_lighting` → `calculateLightingSlice()` at the tail of the same pass —
     itself frame-budgeted since 2026-08-27: the full `calculateLighting` scan is
     O(window volume) and was a ~20 ms / ~80 ms (64z / 256z) unbudgeted stall here,
     the real 256z reload spike; it now sweeps a strip of columns per frame and
     `update_lighting` stays set until the sweep reports done).
   - **Measured on an iPad Air 2 (F.3, 2026-10-03; `WORKING/emod-format-phase0-f3-results-2026-10-03.md`):**
     the same 144-column reload takes ~15 engine frames at 64z and **69 at 256z** (48 mesh-span + 21
     sweep). (R.1, R.2 and R.2b since cut it to 10 frames on the Mac, the same as 64z — with R.2b off by default since R.4, 27 frames on the iPad; see the read-budget note above and the mesh-budget note under item 4.) The extra mesh frames exist because the 96-chunk budget counts an all-air chunk as a full
     unit: 12 more bands per column × ~200 columns is ~2400 empty chunks, each ~11 µs on the A8X (4 µs on a
     Mac) to "mesh". A non-empty chunk costs the same ~0.41 ms at both heights, so the 256z premium is
     scheduling and empty-chunk overhead, not meshing work. Reading is a minor share (14% of a warp's
     premium) except on the first touch of new territory, which reads at ~40–70 MB/s cold against
     330–430 MB/s warm; that is the only cost a smaller on-disk format would remove. A Warp Home's worst
     frame (the synchronous 324-column `loadWorld`) is 289–397 ms at 64z and 438–542 ms at 256z.
4. Drain dirty lists → `rebuild2()` each chunk → queue VBO uploads, all inline on the main thread
   (the dormant worker-pool mesher was deleted in SM.8; see rendering.md "Off-thread meshing"). Two things modify this pass.
   A column is skipped, flags intact, unless it **and its four lateral neighbours** have all
   streamed in, because `rebuild2()` reads one block across each side face and meshing early just
   builds geometry for data about to be replaced. **Since B.5b-1a this test runs every frame**, with
   no fold at the window edge, which is what leaves the outer ring unmeshed (2a); before, it ran only
   mid-bulk-reload. And **every pass is budgeted (OPT.F1)**: a load's first frame, a bulk reload, the
   ring, a flight, a whole-window re-mesh (`terrain_requestWindowRemesh`: the day/night flip, sky
   painting, a Shadows change) and an edit alike. Dirty meshable columns are taken **nearest to the
   player first**; the pass picks at most `BULK_RELOAD_CHUNK_BUDGET` (96) counted chunks, and the
   rebuild loop stops once `Terrain::meshFrameMs` (`MESH_FRAME_BUDGET_MS`, 6 ms; the first chunk always
   meshes) has gone, re-dirtying what it did not reach. Either limit sets `mesh_backlog`, which a bulk
   reload waits on before it ends. A whole window in one frame costs 37–54 ms at radius 9 and ~140 ms
   at 16 on an M2 (~0.2–0.4 s at radius 9 on an Air 2), so a warm load now fills in over a few frames
   from the player outwards, as a cold load always has; an edit dirties a few chunks next to the
   player and still meshes in its own frame. Harness: `--mesh-frame-ms=` (0 = chunk budget only).
   **Since Stage R / R.2 (2026-10-03) an all-air chunk (`typesEmpty`) does not count against that
   budget, and stays inline instead of going to a mesh worker.** `rebuild2()` returns for it before
   the scan, so it costs next to nothing. A chunk over budget is left dirty and the walk continues
   (it used to stop there), so all-air chunks further on still clear in the same frame.
   `rebuildList` has room for the whole window, and a pass picks each chunk at most once. R.2 left the column-**read** budget alone (a
   column's emptiness is not known until it has been read), so 256z reloads then sat on it: 144
   columns ÷ 6 per frame = 24 frames. R.2b (item 3 above) counts the read in occupied chunks too.
   `--empty-shortcut=0` (native) restores the old mesh scheduling for an A/B.

   **The per-chunk empty bit (`TerrainChunk::typesEmpty`, R.2).** TRUE only if every `pblocks`
   byte is known to be 0; FALSE means "not known". It is about **types only**: paint on air does
   not mesh, and `rebuild2()`'s own empty test has always ignored `pcolors`. (`.emod`'s planned
   `band_mask` is about storage and counts paint too. Seeding this bit from it is still safe,
   because "band empty" implies "types all air"; a band with paint on air just stays FALSE, which is
   the conservative answer.) Writers of `pblocks` and how each keeps it
   true:
   - `Terrain::addChunk` recomputes it from the voxels (a word-at-a-time OR, ~0.1 µs). **Every
     column landing ends there after `pblocks` is final**: `fmh_publishColumn` (what
     `FileManager::readColumn` and `fmh_readColumnFromDefault` land through) and every
     `TerrainGenerator` column (`setLandt` writes before its `addChunk`).
   - `Terrain::setLand(...,chunkToo)` and `TerrainChunk::setLand` clear it on a non-zero write,
     before the next mesh decision. A write of air leaves it alone; the `rebuild2()` scan that
     the edit triggers sets it again if the chunk is now all air.
   - The constructor and `resetForReuse()` set FALSE until `addChunk` says otherwise.
   - Anything new that writes `pblocks` owes one of these, and goes through the chunk's write API
     (`putBlock`, `wblocks()`, `landPlanes`: the lazy storage above). `eden_debug_chunk_state()` reports
     `stale` (the bit says empty, the voxels disagree: dropped geometry) and must read 0.
   The neighbourhood test means each chunk is meshed exactly once per reload — 1296 rebuilds and
   107 ms of mesh CPU per burst, against 1949 and 144 ms for a test that asked only about the
   column itself (measured on the retired web build, `web-port-final:web/tools/headless-mesh-burst-probe.js`, same-session A/B;
   native: `--stage1 --pass-probe` / `--mesh-bench`).

   That neighbourhood test was written, reverted and restored: it is the only thing in the engine
   that draws a chunk which has not been meshed since it was allocated, and until 2026-08-27
   `TerrainChunk`'s constructor left the whole mesh-count block uninitialised, so
   `render()`'s `n_vertices==0` guard read garbage from a recycled heap and the index `memcpy`
   walked off the old index array. See [rendering.md](rendering.md) and
   `WORKING/chunk-streaming-redesign-prompt.md` §2. **Any future deferral that leaves a resident
   chunk unmeshed depends on that initialisation.**

The old octree (`TreeNode troot`, `addToTree`, …) is deleted: profiling showed it was
useless, and `Terrain::renderTree` just iterates the chunk table.

## Lifecycle
- `Terrain()` constructed at app start; `allocateMemory()` only when entering a world;
  `deallocateMemory()` on exit to menu (frees blockarray/the light bricks/chunk objects).
- `loadTerrain(name, fromArchive)` → `FileManager::loadWorld` does the real work.
- **A multiplayer session (MP.3a)** has no file: every column is the flat recipe (`generateColumn`'s seed-0 branch) plus
  `MpWorld`'s overlay, written by `MpWorld::applyDelta` in that branch after the recipe and before the `GBLOCK` copy and
  `addChunk` (so `blockarray`, `typesEmpty`, light and shadows see final voxels). Always 256z, Render distance capped at 9,
  unbounded. The streamer is unchanged; its saves commit to RAM. [networking.md](networking.md) "The session world".
- `unloadTerrain(exitToMenu)` only clears portals/fireworks
  when `exitToMenu==TRUE` — i.e. when actually leaving the world, not on the
  internal `unloadTerrain(FALSE)` calls (`warpToHome` among them) that keep chunk
  objects around for reuse. It used to clear the portal registry unconditionally, which
  silently broke both portal teleportation (`Portal::enterPortal`) and portal proximity
  ambience ([resources-and-audio.md](resources-and-audio.md)) for any portal whose
  chunk wasn't freshly remeshed afterward — `Portal::addPortal` only runs from a mesh
  rebuild (`TerrainChunk.cpp`), which most portals never get again once meshed unless
  their chunk is dirtied or streams back in fresh. Fixed by gating the registry wipe on
  the same `exitToMenu` flag as the mesh-cache reset right next to it.

## Common pitfalls
- **Argument order is `(x, z, y)` with y vertical** in nearly every terrain API, but
  storage order and some structs differ. Triple-check every call site you write.
- `getLandc` returns garbage (wrapped data) for coordinates outside the resident
  window rather than failing — callers guard with `y` checks only.
- `Terrain::getLand` returns `-1` for out-of-height; `getColorc` returns 0. Several
  callers rely on `-1` being distinct from `TYPE_NONE==0`.
- Editing blocks without `updateChunks` leaves stale meshes; editing during the
  streaming save window can be lost.
- `blockarray` holds **types only**. Any new per-voxel attribute needs either the
  chunk arrays (persisted) or a parallel toroidal array (transient, like light).

## Safe vs. risky to modify
- **Safe:** stock block properties in `media/packs/eden/pack.json` (K.2-3; never renumber a `stock_id`
  — saved worlds store raw type bytes — and re-pin `--content-dump`), explosion radii, burn times, new gameplay ops
  built from `updateChunks`/`setColor`.
- **Caution:** anything touching `GBLOCKIDX`/`threeToOne` indexing, `T_HEIGHT`
  (changes save format column size! `SIZEOF_COLUMN` depends on it), `T_SIZE` (runtime since B.5b-2;
  reaches no save file — settled 2026-10-11 — and `GSIZE` is the literal 2880 since B.5g; see
  `WORKING/render-distance-runtime-plan-2026-10-11.md` §1.2 and §2), the streaming
  threshold logic, chunk reuse (`resetForReuse` assumes the slot is being overwritten).

### Q.1a notes (2026-10-21)
- **F17:** `blocktntexplode`'s three `j`/`k` loops skip non-resident columns (`isColumnResident`), as `explode()` does (B.5b-1b rule).
