# Terrain Generation

## Purpose
Where world geometry comes from. There are **two runtime generators** and a pre-generated map streamed
from the bundle — understanding this split explains why "the generator"
seems to do so little at runtime. (Stock's third, offline generator `TerrainGen2.cpp` was deleted from this
tree; `git show pristine-engine:Classes/TerrainGen2.cpp` has it.)

## The paths

| Path | File | When it runs | Output |
|---|---|---|---|
| Runtime generator | `TerrainGenerator.cpp` | Any column missing from both the save file and the bundle: seed 0 → flat, any other seed but 333333 → **Classic** (H.4) | Layered flat columns / the seeded 1.x terrain / air columns |
| Bundle streaming | `FileManagerHelper.cpp` | Seed 333333 (`DEFAULT_LEVEL_SEED`) worlds — i.e. every normal world | columns copied out of the bundled map — `Eden.emod` since S.6 (the zstd bake of `Eden.eden`; the RLE original is not bundled) |

So at runtime, a normal world's "terrain generation" is *file decompression*: every
default world starts as a byte-identical copy-on-write view of the same pre-generated
2880×2880 map, and only columns the player modifies get written into their own save
file. This is why all default worlds share the same landscape and the same 10
hand-picked spawn points (the `spx`/`spz`/`spy` tables in `FileManager::loadWorld`).

## The default map

The 2880×2880-block map is the repo-root `Eden.eden` (RLE), baked to the shipped `Eden.emod` by
`port/tools/emod.py bake-default` (checked by `verify-default`). The generator that produced it
(`TerrainGen2.cpp`: `tg2_init`, the biome recipes, `writeGenToDisk`) was deleted; the map is data now.
`GSIZE` (the literal 2880) and `DEFAULT_LEVEL_SEED` live in `TerrainGen2.h`.

`emod.py bake-horizon` bakes the same map into `media/horizon/eden-4.png`, one cell per 4×4 blocks
(R top, G type, B paint; the cell rule is in `horizon_cells`). `verify-horizon` checks it against a fresh
bake. It is the horizon's land for a default-map world ([world-and-terrain.md](world-and-terrain.md) "The horizon
grid"); `horizon::Generator::column` holds the same for the flat, Classic and void worlds, so a change to
`generateColumn`'s surface changes it too.

Region sky colors: the 4×4 `defaultRegionSkyColors` grid (`FileManager.cpp`) maps
quadrants of the default world to sky palette entries; `updateSkyColor1/2`
(`SkyLook.cpp`) pick the region under the player and drive the sky crossfade.
Painting the sky (paint tool aimed at the sky) calls `paintSky` which edits
`regionSkyColors` — a per-world-region, persisted-in-header effect.

## Runtime generator — `TerrainGenerator.cpp`

- `generateColumn(cx, cz, bgthread)` — three outcomes since H.4 (2026-10-15): **void**
  (`generateEmptyColumn`) when the world's GENERATOR record is from a newer Emod
  (`classicState == CLASSIC_STATE_VOID`) or a Classic "2880 square" world asks outside the square;
  **flat** for `LEVEL_SEED == 0`; otherwise **Classic** (below). Before H.4 the noise branches were dead
  (`FALSE&&LEVEL_SEED!=0`) and every seed got the flat recipe. The flat recipe: bedrock at y=0,
  stone to y=15, dirt to y=31, grass cap at y=32
  (`TerrainGenerator::generateColumn`). Those heights are fixed at `T_HEIGHT_DEFAULT/4` and
  `T_HEIGHT_DEFAULT/2` whatever the world height (2026-10-10). Until then they were `T_HEIGHT/4` and
  `T_HEIGHT/2`, so a 256z world got a 128-tall slab (grass at y=128) and its unsaved preview columns
  sat 96 blocks above the shared 256z worlds' saved ground at y=32 (seen in play on a shared half-adder
  world). Emod-made 256z flat worlds saved before the fix keep their y=128 columns, so they now meet
  newly generated columns at a 96-block cliff. Until H.4 the function also `memset` `CHUNKS_PER_COLUMN`×32³
  bytes of scratch twice per column, ~1 MB at 256z, for a commented-out half-block experiment; those
  memsets are commented out now (nothing reads `tblocks`/`tcolors`). Reuses the chunk objects in the table
  (`resetForReuse` + `setBounds`), copies types into `blockarray`, `addChunk` marks
  meshes dirty.
- `generateEmptyColumn` — same bookkeeping, all air; used beyond the default world's
  edge (this is the "edge of the world" players can reach ~1440 blocks from spawn in
  any direction... after which the world is void). That wall is `Player::update`'s position clamp, not
  terrain; X.6: it is skipped for "unbounded" worlds (see player-input-camera.md).
- `noise2/3` — legacy 1.x-era noise, now mostly referenced by the offline generator (the
  uncalled `placeTree`/`generateCloud` went in OPT.F4; the Classic generator has its own copies).
- **The old noise branch is the 1.x generator, and it still reproduces 1.x
  terrain exactly** (verified 2026-10-15, H.3; `WORKING/feature-archaeology-2026-10-13/generator-plan.md` §1).
  H.4 wrapped that body in `#if 0` (archaeology) and re-implemented it as `classic_generate_window()`;
  the findings below are what the re-implementation keeps or fixes.
  With `genCaves` false it regenerates the unmodified saved columns of archived 2011–2014 worlds
  bit for bit, and the bottom 64 blocks of a 2026-game 256z world.
  - **The surface is not quite the code's.** 1.x flower patches are block 12 `TYPE_GRASS3` on the
    `(x+x%10)%20<4` grid (H.14 restored its flower top, tile `TEX_GRASS_FLOWER`), where the code places `TYPE_FLOWER` (73) on `TYPE_GRASS`, a post-1.x change.
  - **Trees are column-local** (they root only at local x/z 2–13, which leaves tree-free lanes), and clouds sit at y 61–62.
  - **`offsety` is `T_HEIGHT/2`**: that is right only at 64z, and the 1.x scale is 32.
  - **Worlds up to Aug 2011 had caves.** They use the same noise3 with a band reaching ~9 blocks below the surface and
    dark-stone veins at n3 ≤ 0.005. The surviving code has the later, deeper band (`< h−22`) and 0.01.
  - **The noise tables came from unseeded `random()`** in `init()`. macOS and glibc give the same sequence
    (1804289383, …), so those platforms match 1.x. The Windows shim's `random()` is arc4random-based, so on
    Windows the tables differed on every launch. **H.4 bakes them** (`Classes/ClassicNoiseTables.h`, 12,336 B,
    written by `WORKING/feature-archaeology-2026-10-13/h3-tools/bake_tables.py`); the old `init()` survives
    as `init_from_random()`, used only by `--classic-selftest --classic-mutate=tables`.

### Classic (H.4, 2026-10-15)
A pure function `classic_generate_window(g, wx0, wz0, W, D, height, types, colors, decorate)` of the
world's `ClassicGen` (= its GENERATOR record, [emod-file-format.md](emod-file-format.md)) and the block
coordinates: no engine state, no RNG state, so a column streams in identical every time and a 64×64
window equals the 16 columns it covers. Design and every constant: `generator-plan.md` §3 and its
"H.4 as built" notes.
- **Two profiles.** *Legacy* (a 1.x random-seed world, `classic_legacy_params`): scale 1×, Classic
  hilliness, column-aligned 1.x trees, caves off unless detected (below) — its unexplored columns are
  what 1.x would have generated. *New* (New World's Classic tab, `classic_default_params` + the tab's
  choices): trees root ±2 columns across borders (no tree-free lanes), the 1.x flower grid as block 12.
- **The 1.x terrain is bit-exact** at scale 1×, Classic hilliness, caves off: `--classic-selftest`
  regenerates 159 saved columns of a 2011 world (`port/tools/fixtures/classic/legacy-1315365413.bin.gz`)
  byte for byte, and pins four profile hashes that CI checks on every target. Keep the float expressions
  in the 1.x order and the file compiled with `-ffp-contract=off -fno-fast-math`
  (`native/CMakeLists.txt` sets it per source): one fused multiply-add moves a cell.
- **Scale** (`scale4` = 4·s; 256z only): heightmap `n = 8·scale4`, frequency `8/scale4`, amplitude `scale4`;
  bands deepen by `s`. 3D noise (caves, skin) is sampled on a lattice of `scale4/4` blocks and
  trilinearly interpolated (x, then z, then y lazily per node level), so 4× costs about what 1× does.
- **Caves:** *2011* (the Aug-2011 band, `3+R%3` up to ~9·s below the surface, opening into hillsides,
  veins at n3 ≤ 0.005) or *Deep* (the surviving code's band, `h%2+1` to 16·s below; veins 0.01).
- **Decoration** (grass kinds, flowers, trees, clouds) is a SplitMix64 hash of (seed, x, z, y, salt),
  not `arc4random()` as in 1.x.
- **Cost** (M2, generation only): legacy 0.08 ms/column, 1× new 0.20, 2× 256z 0.23, 4× 256z 0.27.
  `Terrain::update`'s bulk reload charges generated columns by time (`GEN_FRAME_BUDGET_MS` 4 ms, at least
  one a frame) rather than against the chunk budget.
- **Legacy cave detection** (`FileManager.cpp` `fm_detectLegacyCaves`, at load, once): ≤ 64 saved columns
  vote with `classic_cave_votes`; ≥ 2,000 cells the 2011 model carves and at least half of them air in the
  save ⇒ caves 2011, `flags` bit 0. The result goes into the GENERATOR record written by the next save.

## Runtime bundle streaming — `FileManagerHelper.cpp`
Opened once at app start (`fmh_init` from the FileManager constructor): opens the bundled
`Eden.emod` read-only through `emod::EdenWorldStore` (S.6). The RLE `Eden.eden` fallback (a file handle plus a
directory hashmap) was deleted: the bundle ships no `Eden.eden`. `--bundled-map-selftest` reads every column back
from the bake. `fmh_readColumnFromDefault(cx,cz)` decodes a column into the reusable chunks (details in
[save-load.md](save-load.md)). Thread-consideration: this is called from
the loading pthread during initial load and from the main thread during streaming.

It is three functions rather than one: a main-thread `fmh_readColumnRawFromDefault` (the store's zstd read, planar
bands flagged `FMH_LEN_PLANAR`), a pure `fmh_decodeColumnBands` (a copy since S.6) and a main-thread
`fmh_publishColumnFromDefault`.

## Seeds
- `LEVEL_SEED == 0` — flat world. New World's Flat / Normal tiles (U.5, `NewWorldMenu.cpp` `kTypes`)
  set `FileManager::genflat`, i.e. seed 0 vs 333333. The Classic tile (H.4) is "normal" to that seam plus
  a parked GENERATOR record (`eden_menu_set_pending_generator`); FileManager's new-world branch takes it,
  sets `LEVEL_SEED` to the record's seed (in [1, 2^24), never 333333; `NewWorldMenu::seedFromText`) and
  spawns on the first dry top found spiralling out from block 4096·16+8 (`fm_classicSpawn`).
- `LEVEL_SEED == DEFAULT_LEVEL_SEED (333333)` — bundled default world.
- Any other value — historical: 1.x used real seeded noise per column; in 2.1 the
  random-seed branch in `loadWorld` still exists (`arc4random()%300000`) but is
  unreachable because `g_terrain_type` is forced to 9 (in `FileManager::loadWorld`).
  Old worlds with such seeds fall through to `generateColumn`'s flat recipe for
  missing columns. Confidence: high (code inspection); behaviour for legacy noise
  worlds' *ungenerated* areas therefore differs from the original 1.x app.
  - Census (H.3, 2026-10-15): 140 of 359 archived worlds have such a seed, all in 1,366–299,743
    (`arc4random()%300000`). 107 of them are 2011 v2 files, and 7 are 2026-game 256z files whose 1.x terrain still lies at y < 64.
  - No world made after 2.0 has a fresh random seed, so "seed ∉ {0, 333333}" means "made by 1.x".
  - H.4 gives their unexplored columns the original terrain again (the legacy profile, always 1×), and
    writes a GENERATOR record at their next save so later builds never have to guess.
  - Which generator a world uses is decided once per load in `fm_setupGenerator` (`FileManager.cpp`):
    seed 0 / 333333 → none; a GENERATOR record → it (unknown revision → void + a toast); else a header
    mirror (an imported `.eden`) → it; else the legacy profile + cave detection. The decision itself is
    `fm_resolveGenerator()` since H.15, which World Properties also calls, so its Terrain tab shows
    exactly what the next load uses.
  - **Changing an existing world's settings (H.15, 2026-10-15).** World Properties (ui.md) appends a newer
    GENERATOR to a closed Classic world: Hilliness, Caves, Trees, Flowers, Clouds, Size and (new 256z
    worlds only) Scale; never the seed, the height or the profile. Because a world stores only the
    columns the player changed and everything else is a pure function of (seed, settings), the change
    reshapes **all unsaved land, explored or not**; saved columns stay byte-for-byte, so their edges can
    show. Setting the old values back restores the old untouched land exactly (gate: `--props-selftest`).
    Changing Caves drops the record's "detected" flag. `home`/`pos` in unsaved columns are lifted to the
    new surface (save-load.md).

## Common pitfalls
- `GSIZE` is the bundled map's side: gen space is 0..2879 and world space is offset by `centerChunk−r`
  (`centerChunk=4096`, `r=GSIZE/CHUNK_SIZE/2=90`).
- The repo-root `Eden.eden` is the source of the shipped `Eden.emod` and the reference specimen for
  the `.eden` format — don't regenerate either casually; every default world's unmodified terrain
  comes from them.

## Safe vs. risky to modify
- **Safe:** the flat-world layer heights.
- **Caution:** `DEFAULT_LEVEL_SEED` handling, spawn-point tables, anything about how
  missing columns resolve (the three-way fallback in `readColumn` is subtle and
  ordering-dependent).

## 2.0 in-app world types, and 1.x seed worlds
The 2.0 New-World menu named "Normal", "Mountains", "Red planet", "River Trees", "Desert" and "Ponies"; each
set `g_terrain_type`, and `FileManager::loadWorld` ran the matching `TerrainGen2` recipe over a
`T_SIZE` (288²) region with a random `LEVEL_SEED`. That code was dead (the RLE default world commit
(2014-05-22) forced `g_terrain_type=9` right after the switch) and is deleted; a new world is always the default map.
Whether a released build ever exposed the menu is unverified. Separately, 1.x seed worlds (the per-column
`generateColumn` path in `TerrainGenerator.cpp`) now fill flat: the `TRUE||LEVEL_SEED==0` flat branch
returns first. The Classic generator (H.4) is what brings the 1.x terrain back.
