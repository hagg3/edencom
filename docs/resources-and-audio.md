# Resources & Audio

## Purpose
`Resources` is the asset manager: texture atlases, UI textures, creature skins, and
the entire audio layer (sound effects, ambience, music, creature voices).

## Important files
- `Classes/Resources.cpp/.h` — the manager, `Resources::getResources` singleton.
- `Classes/Texture2D.mm` — texture loading (PNG/PVR paths) + string rasterization. *Port:*
  seam-excluded; `port/src/seam/Texture2D.cpp` (stb_image decode, 4096 px cap, NPOT uploads
  since Q.2; since G.5b-3 the upload is `R::texCreate` and every draw method is one `R::draw2D`, see
  `port/docs/renderer.md`) and
  `port/src/seam/TextRaster_native.cpp` (string raster) replace it.
- Audio: `Classes/SimpleAudioEngine.h` is the contract. Stock implements it with
  `Classes/SimpleAudioEngine.mm` (C++ wrapper) over `SimpleAudioEngine_objc` / `CocosDenshion` /
  `CDAudioManager` (OpenAL). *Port:* none of that is compiled; `port/src/seam/SimpleAudioEngine_native.cpp`
  implements the contract (effects decoded once and mixed as `SDL_AudioStream`s; music + five ambience
  layers streamed), decoding and streaming through `PortableAudio_native.cpp` on every platform. Gate: `--audio-selftest` (CI; decoders, mixer, slider vs fade).
- Sound assets: the hundreds of `.caf`/`.mp3` files under `media/` (block break/build per material
  with up to 8 variants, footsteps, creature voice sets per species×emotion×5, ambience loops, UI
  clicks, music: only `media/music/ether-vox.mp3`, the title track ("Ether Vox" by Kevin MacLeod, CC BY 4.0); the stock Eden tracks were removed in LG.5).

## Textures
- `atlas` — the opaque block atlas: a vertical strip of `ATLAS_TILES` (128) tiles; the mesher stores
  a tile index and the texture matrix scales v by 1/`ATLAS_TILES` ([rendering.md](rendering.md)).
  Tiles 0–31 are stock; 32–47 / 48–63 are blocks 112–127 in colour / greyscale (D.2t, 2026-10-10,
  from the 2026 game's atlas via `archive/tools/atlas-d2t.py`, which also pads `atlas2` to 64). Tile 64 is the 1.x flower patch (H.14, `port/tools/atlas-h14.py`, which grows both to 128).
  `getBlockTexShort(texId)` returns the tile origin/height.
- `atlas2` — the transparent/animated atlas (water/lava frames, glass, leaves…);
  rows are animation frames advanced by the render pass.
- **Mod pack tiles (K.2-4, 2026-11-01).** `atlas.png` 66–127 and `atlas2.png` 32–127 are free (atlas2 in 8-slot
  strips: the transparent pass animates every atlas2 tile over 8 rows, `Terrain::render2`); a mod pack's PNG
  tiles are placed there at world entry (`ContentPack::loadMods`, allocation rules in
  [content-packs.md](content-packs.md) "Mod packs") and `Resources::setModTiles` re-uploads an atlas whose
  content changed: the stock strip (decoded from the bundle once, the first time a pack has a tile, then kept,
  512 KiB each) plus the tiles, through `Texture2D::replaceFromImage` (new GL name, mips regenerated, same
  format: RGB565 for `atlas.png`, so a mod tile's alpha only counts in `atlas2.png`). No pack tiles = the
  stock upload, untouched; `atlasUploads()` counts re-uploads (`--packs-selftest`).
- `textures` / `menutextures` vectors — indexed by `ICO_*` enums (sky boxes, swirl,
  flower sheet, spheremap, HUD icons…). Game vs. menu sets are loaded/unloaded on
  world enter/exit (`loadGameAssets`/`unloadGameAssets`,
  `loadMenuTextures`/`unloadMenuTextures`) to fit early-device memory.
  Q.3: the game set (76 textures) is also deferred to world entry on every platform via the
  `DEFER_GAME_TEXTURES` global (default on);
  `World::loadWorld` loads it a few ms a frame while the world loads (`stepGameTextures`, `GAME_TEX_FRAME_MS`; OPT.F2);
  `getTex` finishes an incomplete set on first use, and `--recolor-selftest` calls `loadGameAssets()` first.
  Each load re-stores the recolour sources (`storedSkins`/`storedMasks`/`storedDoor`…, kept as
  `EdenImage*` since G.2b-1, `UIImage`s before), so `Texture2D.cpp` frees a slot's previous image before overwriting it; without
  that every world entry leaked ~5 MB (`--leak-probe`, 2026-10-22).
- `getDoorTex(color)`, `getPaintTex`, `getPaintedTex(type,color)`,
  `getSkin(model,color,state)` — lazily-built colored variants. `getPaintedTex` keeps 16 recoloured
  icons (`build_cache`, type + colour, least recently used out; UX.8-1: it was one entry rebuilt on every
  miss, so two differently painted doors on screen rebuilt a texture each frame); the returned pointer is
  only good until the 16th other icon is asked for, so draw with it, never store it. `getSkin` keeps at most
  `SKIN_CACHE_SIZE` 48 recoloured creature skins, evicting the least recently used (P.15; was 200,
  worst case ≈ 68 → 16 MB). Gate for the recolour inputs: `--recolor-selftest`.

## Audio
- **Block sounds are sound sets** (K.2-2, 2026-11-01): which effect a block's build, break, landing,
  footstep and blast-mix events play is one row of `blockSoundSets[]` (`Classes/BlockTraits.{h,cpp}`),
  picked per type by `blockSoundSet[256]`; 25 `eden:` sets reproduce the old per-site `if` chains exactly
  (pinned by `--content-dump`; `docs/world-and-terrain.md` "Per-type behaviour"). **Changed on purpose
  (plan D9):** the chains tested `IS_FLAMMABLE` live, so with *Fire melts ice* on, ice built and broke with
  the wood sounds; the tables do not, so ice always sounds like ice (`--content-dump` fails if a fire toggle
  moves any sound). The ladder/vine climbing sound and `S_BOUNCE` are still per-site.
- H.6/H.9 (2026-10-14): `S_JUMP` (73, `player_jump_1/2`, on grounded jumps), `S_TNT_DIRT/STONE/MIX/MIX_GLASS`
  (74–77, picked by `Terrain::tntSoundForBlast` from the blast sphere's majority material; painted TNT
  keeps `S_GOOP_EXPLODE`) `S_THUNDER` (79, AT.4: `thunder_01..03.mp3`, played by `Resources::playThunder(variation)` from `Weather`, bypassing `playSound`'s repeat filter and random variation), `S_CHAT` (80, `chat_blip.mp3`, the multiplayer chat sound) and `S_RESPAWN` (78, `pendingRespawnSound` set in `Hud::updateTimers`' death warp,
  played in `Terrain::render` right after `firstframe` clears). `Player::takeDamage(damage, cause)` picks the
  death sound by `DEATH_*` cause, not the damage float. Break tables use the shipped variations 5–7/`_v2`
  (wood/leaves/glass 7, stone/dirt 8; `MAX_VARIATIONS2` 8). Nergle's `VO_STRETCHING` is `Nergle_Stretch_1/2`.
- H.11: `CREATURE_WALK_VOICES` (Experiments "Creature walking sounds", off) plays `VO_WALKING` on a
  creature's transition into `DEFAULT_WALK`, at most once per creature per 8 s, never for Batty
  (`Model.cpp setState`).
- `playSound(soundId)` — `NUM_SOUNDS 80` effect groups (`enum SOUND_TYPES`,
  `Resources.h`), each with random variants, decoded on first play into a 16 MB least-recently-used cache.
  The firework fuse and the three thunders are slow to decode (16 ms or more on an iPad Air 2), so
  `Resources::stepGameSounds` preloads them, one a loading frame; `preloadEffect` keeps a clip until
  `unloadEffect`. `S_MENU_BUTTON_PRESS`/`_RELEASE`,
  `S_SKY_CHANGE_DARK_TO_LIGHT`/`_LIGHT_TO_DARK`/`S_SKY_PAINTING`,
  `S_WARP_HOME_ACTIVATED`/`_LOCATION_SET`, `S_WORLD_SAVED`, `S_EXIT_WORLD` (53-61)
  were appended to wire up `media/new_sound/*.mp3` files that shipped in the repo
  but were never referenced from any call site — call sites: `Hud.cpp`'s HUD
  menu-icon press/release (`rcam`/`rhome`/`rsave`/`rexit`/`rmenu`), its
  `handlePickMenu` Save button and `delayedaction` 5/6 (exit-to-menu / warp-home)
  branches, `asetHome()`, and `SkyLook.cpp`'s `paintSky()` (direction inferred
  from whether `final_skycolor` was/becomes `colorTable[54]`, the night/black
  entry). `S_SWITCH_TOGGLE_ON`/`_OFF` (62-63, single-variation each) were added
  later, sourced from `menu_button_press_01.mp3`/`menu_button_release_01.mp3` —
  those two files were pulled OUT of `S_MENU_BUTTON_PRESS`/`_RELEASE`'s random-
  variation pool (now 4 variations, `_02` through `_05`) because variation 01
  audibly stands out from the rest; it's reserved for the menus'
  toggles and no longer turns up on an ordinary button click. The menus' own sounds come from one
  place, `GLW::Focus::clickSounds()`: each tick it matches the touches against the kit controls the last
  frame drew. A screen that plays its own (the HUD's pause menu and pickers) says `Focus::ownSounds()`. Appending/reorganizing sound
  IDs freely is fine — unlike block types/`colorTable`, sound IDs aren't part of
  any on-disk struct, so the format-freeze rule doesn't apply to them.
  `S_ICE_LOOP_SLOW`/`_MEDIUM`/`_FAST` + `S_ICE_TURN`, `S_JOYSTICK_BEGIN`/`_RELEASE`,
  `S_JUMP_BUTTON_PRESS`/`_RELEASE`, and `S_MODE_SELECTION` (64-72) wire up the last
  batch of previously-unused `media/sound/game/*.caf` + `media/new_sound/*.mp3` files.
  Call sites: `Player::move`'s ice-sliding block picks a loop by current speed (`mag`,
  thresholds at 4/8 — a heuristic off `max_walk_speed`'s ~5.85 baseline, since ice
  sliding has no speed cap) via the new `playLoopedSound` (a real `bLoop=TRUE` voice,
  unlike `playSound`'s one-shot-only `playEffect` call) and restarts it on a bucket
  change, held for at least .4s (`iceBucketHoldTimer`) before another switch is allowed:
  `mag` is re-evaluated every frame and naturally hovers right on a threshold during
  normal sliding. The hold was found on the retired web build, whose `playEffect` fetched and
  decoded asynchronously, so a same-frame stop+restart cancelled the new voice before it
  started: without the hold, only whichever bucket `mag` stayed in longest was ever heard, and an
  occasional switch that *did* survive read as a quiet, cut-off blip. It stays to keep the loop
  from flapping at a threshold. `S_ICE_TURN` fires on the existing 45°-cross-product wedge/ramp auto-turn
  detection, which already only fires once per real turn. `Joystick.cpp`'s drag-begin
  (first frame a touch claims the joystick, `touches[i].inuse==0`) and release
  (`touches[i].down==M_RELEASE`); `Hud.cpp`'s jump button needed a prev-frame latch
  (`wasJumpPressed`) since `m_jump` is re-derived from touches every frame (level, not
  edge — see `port/CLAUDE.md`'s "any `hud->` input flag" note) and would otherwise fire
  every frame it's held. `S_MODE_SELECTION` plays from `eden_menu_create_world`
  (`port/src/seam/Menu.cpp`) on a successful world creation.
- **Touch-controls sounds** (joystick begin/release, jump-button press/release) are
  gated on two independent things: the `touch_controls_sound` setting
  (`Settings.cpp`, `bool touchControlsSoundEnabled` in `Classes/Player.cpp`) — off by
  default — and, regardless of that setting, `EdenTouch::isReal` (`Classes/Input.h`; `UITouch`'s
  `isRealTouch` in the shim before G.2b-1), which is false for a synthetic touch
  `Input.cpp` manufactures to drive a HUD button from the keyboard or mouse (its
  identity is negative; only a real SDL finger id is `>=0`) — so
  e.g. Space-to-jump can never make a sound even with the setting on. Keeping the
  identity-numbering scheme itself in the seam (`isReal` is a yes/no flag `Input.cpp` sets,
  not a raw identity comparison) is what lets `Classes/Hud.cpp`/`Joystick.cpp` ask the
  question without knowing a platform detail, per `port/CLAUDE.md` rule 2.
- **Bugs fixed alongside the above** (all previously-shipped, previously-silent):
  `S_WARP_HOME_ACTIVATED` was called *after* `Terrain::warpToHome()`, which calls
  `loadTerrain()`, which sets the file-scope `firstframe=TRUE` for the rest of that
  frame — and `Resources::playSound`'s `!firstframe` guard silently drops everything
  while it's set, so the sound never played; fixed by playing it first (`Hud.cpp`).
  `S_EXPLODE` and `S_ATTEMPT_FIRE` both had more files
  listed in `soundFiles[]` than `sfxNumVariations[]` allowed (1 each), so only their
  first variation ever played despite the others already existing on disk —
  `S_ATTEMPT_FIRE` now also cycles `attempt_fire.caf`/`attempt_fire_v2.caf` (3
  variations total) and `S_EXPLODE` now also cycles `explosion_1_v2..4_v2.caf` (8
  variations total, `MAX_VARIATIONS2` raised from 6 to 8 to fit — just an array width,
  not an on-disk format).
- **More bugs found from live play feedback on the above** (all previously-shipped):
  - Ambience channels kept playing into the menu after `World::exitToMenu()`: the
    fade-stepping in `Resources::update` ran inside `if(playmusic)` only, never gated on
    `game_mode==GAME_MODE_PLAY`, and `soundEventBed`/`Proximity`/`PortalProximity`/
    `TreasureProximity` all early-return (without stopping anything) once `game_mode`
    leaves `PLAY` — so whatever was last playing (night ambience was the one that
    surfaced it) just kept looping since nothing ever called `stopAmbience` again.
    Fixed by forcing every target to 0 and stopping+clearing a channel once it's
    actually faded silent, whenever `game_mode!=GAME_MODE_PLAY`.
  - The door sounds (`S_DOOR_OPEN`, `S_DOOR_CLOSED`) play once, from `Terrain::toggleDoor`. In a multiplayer session doors go
    by distance and `Terrain::render` plays them when a drawn door changes; the mesher seeds each rebuilt `StaticObject`
    from `doorIsOpen`, or every remesh would sound one.
  - Portal proximity ambience (and, more seriously, `Portal::enterPortal` itself —
    actual teleporting) silently stopped finding portals whose chunk hadn't been
    remeshed since the *last* `Terrain::unloadTerrain(FALSE)` call (`warpToHome`, and a
    few other internal reload paths) — `unloadTerrain` cleared `portals->
    removeAllPortals()` unconditionally, but `Portal::addPortal` only runs from a mesh
    rebuild (`TerrainChunk.cpp`), which most portals never get again unless their chunk
    is dirtied or streams back in fresh. Moved the registry wipe (and the fireworks
    one alongside it) to only happen when `exitToMenu==TRUE`, i.e. when the world
    is actually being left — see `docs/world-and-terrain.md`.
  - The touch-only sounds below additionally needed a settings toggle and a real
    touch-vs-synthetic check — see the touch-controls paragraph.
- Burn loop management: `startedBurn(length, pos)/endBurnId/endBurn` reference-count the
  fire loop so 50 burning blocks don't play 50 loops.
- `soundEventBed(action[, location])`/`soundEventProximity(action[, location])` —
  one call per independent ambience layer (see below). The bed's distance term (`2·(12−d)/12`, ×2 for
  most types) barely moves for the locations the callers pass (the player's own position or a point at
  most 9 blocks above or below it), and values over 1 clamp: the bed is 0.7 for open land and the
  biomes, 0.14 for the oasis, 1 for cave/underwater/sky. Water/lava, portal and golden-cube
  layers use `Resources::distanceGain` (below). `soundEvent` (singular) no longer exists as of the web port's
  audio-channel split — every call site names the layer it means.
- **One distance rule:** `Resources::distanceGain(pos, range)` is 1 at the source and falls linearly to 0
  at `range` blocks from the player. Creature voices (`voSound`, 12), TNT and firework bursts
  (`playSoundAt`, `EXPLOSION_SOUND_RANGE` 48), the fire loop (one voice at the gain of the nearest burning
  node, 20, refreshed each frame from `Resources::update`), water/lava (7) and the portal and golden-cube
  layers (15) all use it. The façade carries it as a per-voice gain (`playEffect(name, loop, gain)`,
  `setEffectGain(id, gain)`) that the effects slider and master volume multiply.
- `voSound(action, creatureType, location)` — creature voice lines
  (`VO_*` actions × 7 species × 5 variants), at `distanceGain(location, 12)`; none beyond 12 blocks.
- Ambience: `NUM_AMBIENT 17` environment loops (`AMBIENT_UNDERWATER`, `_CAVE`,
  `_GRASSLANDS`, `_PYRAMID`, `_NIGHT`…), split into **four** independent, simultaneously-
  audible layers (plus the rain layer 4 below) (each with its own crossfade state, stepped every frame in
  `update(etime)`):
  - **Rain layer (4, AT.2d, `Resources.cpp` `rainWanted`)**: `rain_ambience.mp3` (CC0, `media/new_sound/CREDITS-weather.txt`)
    plays *alongside* the exclusive bed, so caves and biomes keep their sound. Target = `Weather::precipAmount()` while
    `precipAt` at the camera is rain (snow, dry regions, weather off, not in play: 0); under a roof (`Precip::top` of the
    eye column above the eye) it is ×0.3. Same `FADE_SPEED` ramp as the other layers; once silent for 3 s the stream is
    stopped, not left decoding at volume 0. One loop for all intensities (the plan's light/heavy crossfade needs a second
    channel; volume alone carries it). Native backend: `kChannelCount` 6 (channel 5). Gate: `--weather-selftest=rain-audio`.
    AT.11: the play is re-issued (at most every 60 frames) when `rainplaying` is set but the engine has no such stream:
    a play started while audio was off is a no-op, so turning sound on mid-shower never brought the rain in, and the
    full `--weather-selftest` failed this leg after the muted `precip` leg. Measured (ffmpeg `volumedetect`): the loop is
    27 s, mean −22.7 dB, seam level (first/last 0.3 s −22.8 / −23.3 dB); the stock `ambience_open.wav` is −55 dB, so
    the rain sits ~20 dB above the open-air bed even at ×0.3: an ear check for AT.12.
  - `Player::updateAmbience` picks all four layers below once a frame, from where the player ended up.
  - **Bed layer** (`soundEventBed`, `Player.cpp`): exactly one of
    {underwater, sky-high, cave, open, the 11 biome ambiences} at a time, chosen by the
    same underwater>sky-high>cave>biome priority chain as before, crossfading between
    changes. `AMBIENT_NIGHT` (`night_time_ambience.mp3`, which shipped with no call site) substitutes
    for `AMBIENT_OPEN` whenever `Terrain::final_skycolor` equals the night sky color
    (`colorTable[54]`, the same test `Terrain::render` uses to dim the world lights for lamps to
    matter), but only when the Audio setting `night_ambience` is on (`nightAmbienceEnabled`,
    `Player.cpp`; off by default because the loop is repetitive). Off, night keeps `AMBIENT_OPEN`. It
    plays instead of, never alongside, the plain overworld ambience, and every
    biome/cave/underwater/sky-high ambience still takes priority over it.
  - **Three of the bed layer's filenames never resolved** (found 2026-09-05, Phase N Stage 2,
    and dead on every target — assets are looked up flat by basename, so a name with no file
    behind it just resolves to null and the bed plays silence). `AMBIENT_GRASSLANDS` asked for
    `ambience_open.mp3`, which has never existed; the shipped file is
    `media/new_sound/grasslands_ambience.mp3`, and `ambience_open` is the name of the `.wav` bed.
    That is the bed for ordinary daytime open terrain, i.e. the one a player hears most. Fixed in
    the `ambientFiles[]` table. The other two were broken the other way round — the table's
    spelling was the sensible one — and were fixed by renaming the ASSET:
    `reverlands_ambience.mp3` → `riverlands_ambience.mp3`, and
    `" mountain_grass_badlands_ambience.mp3"` (leading space) → without it. All 17 entries in
    `ambientFiles[]` now resolve.
  - **Water/lava proximity layer** (`soundEventProximity`, `Player.cpp`): water/lava
    adjacency only (`AMBIENT_RIVER`/`AMBIENT_LAVA`/`AMBIENT_NONE`), independent of the
    bed layer — it no longer preempts (or gets preempted by) the bed layer or music, so
    e.g. standing near lava inside a normal biome plays both the biome bed ambience and
    the lava proximity ambience together. `Player.cpp` explicitly calls
    `soundEventProximity(AMBIENT_NONE, pos)` when no water/lava block is nearby, so this
    layer fades out on its own instead of relying on the bed chain's old mutual
    exclusion.
  - **Portal proximity layer** (`soundEventPortalProximity(active, location)`,
    `Player.cpp`): fades in `ambience_nearby_portal.mp3` within 15 blocks of the nearest
    portal. Unlike the water/lava layer this isn't part of the `AMBIENT_*` table (a
    single always-the-same file, on/off + distance rather than an enum lookup) — driven
    by `Portal::nearestPortal(pos,&outPos)` (Portal.h/.mm), a linear scan of the portal
    registry (portals are rare and already tracked there for teleport pairing).
  - **Treasure-cube proximity layer** (`soundEventTreasureProximity(active, location)`,
    `Player.cpp`): same shape as the portal layer, `ambience_nearby_treasure_cube.mp3`
    within 15 blocks of the nearest `TYPE_GOLDEN_CUBE`. Treasure cubes are plain voxels
    with no position registry, so `Player.cpp` runs a flat 31×31×4 box scan around the
    player to find the true nearest one — throttled to 4×/sec (a static timer) since the
    ambience fade is slow enough that this cadence reads as continuous, and doing it
    every frame would be needlessly expensive when nothing is nearby.
  - All four layers are gated on `playmusic`/`GAME_MODE_PLAY` exactly as the old single
    `soundEvent` was, and no longer gated on `songisplaying` — music and ambience are
    fully independent channels now (see `Classes/SimpleAudioEngine.h`'s `playAmbience`/
    `setAmbienceFade`/`setAmbienceVolume` family, a port addition implemented in
    `SimpleAudioEngine_native.cpp`; see `port/docs/resources-and-audio.md`). `playAmbience`'s `layer` parameter: 0=bed,
    1=water/lava proximity, 2=portal proximity, 3=treasure-cube proximity, 4=rain. Each layer is written only through its
    own layer number and a channel play replaces only that channel, which is why one layer can never cut another off
    (stock 2.1 played every ambience through the one music channel, so lava near a biome replaced its bed).
  - Fades step 6 per second (`FADE_PER_SECOND`, scaled by the frame time), so they take the same time at any frame rate.
    While the player is underwater or above `T_HEIGHT−9`, `Player.cpp` skips the proximity scans and
    switches the proximity, portal and golden-cube layers off instead, so they fade out rather than freeze.
- Music: `playMenuTune/stopMenuTune` — title screen rotates randomly (no immediate
  repeat) through `NUM_TITLE_SONGS 1` track (`titleSongFiles`: `ether-vox.mp3`; LG.5 removed the stock tracks),
  cued non-looping and advanced to the next random track by a per-frame
  `GAME_MODE_MENU` poll of `isBackgroundMusicPlaying()` in `update(etime)`; in-game
  music tracks (`NUM_SONGS 0` since LG.5, so the cue is off and in-game is silent until tracks are added; `songFiles`) would rotate the same way via the same engine
  but on a `TIME_BETWEEN_SONGS` cadence instead of track-end. **Port (2026-10-05):** the
  crossfade drives `setBackgroundMusicFade`, not the user's volume (port/docs/resources-and-audio.md),
  and the Music setting's side effect is `Resources::musicToggled()` — title tune in the menu, the
  next in-game song in a world. The port used to call `playMenuTune()` on every switch-on, which
  started a title track over gameplay.
  On iOS a track started while another app plays audio stays silent (the port's music gate,
  port/docs/resources-and-audio.md).
- User toggles `playmusic`/`playsound` come from the settings menu.

## Lifecycle
Constructed first thing in `World::World()` (before Terrain, because loading screens
need textures/sounds). Menu assets live while in menu; game assets while playing;
both swapped in `World::loadWorld`/`exitToMenu`.

## Common pitfalls
- Texture loads must happen with the GL context current (main thread).
- **Everything under `media/` that the globs in `native/CMakeLists.txt` match ships in every package.** Art and sounds
  nothing loads are in `media/legacy/`, which they do not reach. Before moving a sound there, check `soundFiles[]`: a
  command-block script can play any of the first 53 `S_*` sounds by number, and a pack can name any of them, so a sound
  with no call site is still in use.
- The `ICO_*` and `MENU_*` enums and their file tables (`kGameTexFiles`, `menuTexFiles`) are in the same order: a new
  picture goes in both, before the masks. New port art goes in `ART_*` instead (`Resources.h`; files in `media/ui/`):
  `Resources::getArtTex(id)` loads each on first use (mipmapped) and keeps it for the app's life, so
  it does not touch the `ICO_*` order. It drains (and prints) any GL error
  already pending first, because `Texture2D::initData` used to check `glGetError` after its upload and a
  stale one blanked the texture — the HUD's first frame leaves a stale `GL_INVALID_ENUM` (0x0500,
  source not yet found, 2026-10-27) that blanked the crouch button. Since G.5b-3 `initData` uploads through
  `R::texCreate` and checks only that it returned a texture, so a stale error can no longer blank one; the
  drain stays as a diagnostic.
- `Sound.h/.m` (a distinct, older wrapper) coexists with CocosDenshion in stock; neither is compiled
  by the port (both in `archive/stock-unbuilt/` since G.2b-2, which also dropped `Resources`' dead
  `Sound* sound` member and `Resources.cpp`'s dead `CDAudioManager.h` import). `Resources` is the only sanctioned entry point — don't call the engines directly.

## Safe vs. risky to modify
- **Safe:** adding sounds/textures via the existing tables, tuning ambience rules.
- **Caution:** atlas layout (coupled to `blockTypeFaces` and the 1/`ATLAS_TILES` texture-matrix
  scale), load/unload pairing (double-frees on the menu↔game boundary are a classic
  crash here).
- **Caution (port, Q.2, 2026-10-22):** a PNG loaded with `sizeToFit == FALSE` (every texture but the
  two block atlases) is uploaded at its **own size**, not padded to a power of two, so its canvas
  is the image and `_maxS`/`_maxT` are 1. `Texture2D`'s draw methods never cared (they scale by
  `_maxS`/`_maxT`); code that binds `->name` and supplies **its own** texcoords does, so such a
  texture must be POT art or its UVs must be in image units. Every current one is POT (sky boxes,
  skins, shadow, smoke, flame, sphere map, portal, swirl, flower, door, `ui_icons.png`, the atlases).
  `drawNumbers` assumes its sheet is 16 cells across the *texture* (`text_numbers.png`, 512 wide).
- **Port, Q.4 (2026-10-22):** a grey+alpha PNG loaded with `kTexture2DPixelFormat_Automatic` uploads
  as LA88, not RGBA8888 (half the bytes, same sampled colour); today that is only `ipad~pinwheel.png`.
  New grey+alpha art gets the same treatment; the stored `EdenImage` copy the recolor path reads stays
  RGBA8. Desktop GL mapping: `port/docs/history/gl-shim.md`.
  Plan and audit: `WORKING/npot-textures-plan-2026-10-22.md`.

### Q.1a notes (2026-10-21)
- **F5:** `loadMenuTextures` leaves `MENU_CLOUD`/`MENU_MOUNTAINS`/`MENU_CLOUD2`/`MENU_CLOUD3` as `NULL` (never drawn). **F8 (native audio):** `unloadEffect` destroys every voice playing the clip before erasing it (a looping voice re-reads `clip->pcm` each tick).
