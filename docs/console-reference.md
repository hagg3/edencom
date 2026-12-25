# Console and command-block reference

*Emod only.* What you can type, for people. How it is built (parser, registry, jobs, the screen's code) is
[console.md](console.md); the player-facing short version is the `README.txt` Emod writes into its worlds folder.

**The tables below between `<!-- BEGIN generated:… -->` markers are generated from the binary — never edit them.**
Regenerate with `port/tools/console-reference.py native/build/eden_native` (a `-DEDEN_DIAGNOSTICS=ON` build, so the
diagnostics rows are listed); `--console-selftest` fails if a verb, variable or group is missing from this file.

## Opening it, typing, leaving

- **Open:** the pause menu's *Console* button, or the `console` key (default `` ` ``; desktop). The world keeps running
  behind it, and every touch and game key belongs to the console until you close it.
- **Type** a line and press Return (or tap *Run*). **Tab** completes the word you are on (one match completes; several
  are listed and the line takes their common prefix). **Up/Down** step through the last 50 lines you ran (kept between
  sessions). On a touch screen the *Tab / Up / Down* buttons do the same. Tapping an old line in the scrollback puts it
  back in the input.
- **Tabs:** *Console*, *Variables* (every variable and its value; tap one to start typing it), *Help* (every verb; tap
  to start typing it). *Collapse* shrinks the console to a strip at the top so you can watch the world.
- **Close:** *Back*, the `console` key (only while the input is not focused), or Escape twice (the first leaves the
  input). Closing returns to play, not to the pause menu.
- The scrollback keeps 200 lines. A line is at most **511 bytes**.

## Lines, statements, jobs

A line is **statements separated by `;`**: `fill 0 0 0 3 0 3 stone; spawn moof 0 1 0`. They run in order, at once, up to a
`wait`.

- **A line with any mistake runs nothing.** Every mistake is printed as `N: message` (N = the statement number), then
  `line not run`. (A command *block* instead runs its good statements and toasts the bad ones, so a saved world's scripts
  never change meaning.)
- **`wait S`** (0 to 600 seconds, at least one frame) pauses *this line* only; the game and other lines keep running.
  The console prints `[job N] waiting S s`, and `[job N] done` at the end. At most **4** lines wait at once.
  `jobs` lists them, `stop N` ends one, `stop` ends every console job, `stop all` also stops every running command block.
  Closing the world stops everything.
- **`if X Y Z TYPE`** / **`unless X Y Z TYPE`** make the *next* statement conditional; `if A; if B; X` means A and B.
- **`run X Y Z`** pushes the command block at that spot; scripts chain up to **8** deep, with at most **32** command
  blocks running at once.
- Work is capped per frame (20,000 statements and filled cells); past that a line pauses until the next frame.

## Coordinates

A position is three numbers, **X, height, Z** (height is up). They are measured from the **anchor**:

| Written | Means |
|---|---|
| `0 0 0` | the anchor itself — by default **the block under your feet** |
| `3 1 -2` | 3 along X, 1 up, 2 back along Z from the anchor (within ±100,000) |
| `~`, `~5` | `~` alone is 0; `~5` is 5 (a leading `~` changes nothing) |
| `=64` | **console only:** the world's own coordinate 64 on that axis, not a distance from the anchor (within ±10,000,000). Mix freely: `tp =100 30 =100` |

`where` prints your cell, the anchor, and the cell you are looking at, each with its offset from the anchor.
`anchor look` moves the anchor to the cell under the crosshair (so you can test a command block's lines from the
console); `anchor X Y Z` fixes it; `anchor me` (or closing the world) puts it back under your feet. In a **command
block** the anchor is the block itself.

## Command blocks versus the console

| | Command block | Console |
|---|---|---|
| Anchor | the block | the cell under your feet (or `anchor`) |
| `=N` coordinates | not a coordinate | the world's coordinate |
| `@touch` / `@step` / `@near N` / `@timer N` header | allowed | refused |
| A mistake in the line | toasts it, runs the rest | runs nothing |
| Console verbs (`help`, `anchor`, variables…) | *Unknown command* | work, in the same line |
| Output | toasts | the scrollback |
| Waiting | an instance on the block (32 at once) | a job (4 at once) |

Everything a block can do, the console can do; a line you typed standing on a block does exactly what pressing that
block would (that is a tested guarantee).

## Block verbs

They work in a command block and in the console. Arguments: a **coordinate** (above), a **block** (a short name such as
`stone`, `glass`, `air`; a canonical `eden:` name, the block's enum lowercased, e.g. `eden:stone_ramp1`; a mod
block's full `namespace:path` name; or a number: 0–127 always, 128–255 only when this world's block palette
assigns it, because those ids are world-local and only names are portable), a **colour** (the stored paint byte, 0 = unpainted … 54), a **creature**
(`moof`, … `stalker`, or 0–6), a **number**.

A mod block name is accepted only when its definition is loaded (none are in the game until K.2; otherwise
`Unknown block: X`). The first `set`/`fill` that places it gives it this world's next free id 128–255 (a
world's first one first rewrites the save file once to mark it as using a block palette); parsing a line or
an `if`/`unless` test never uses up an id. Mod blocks are refused in a multiplayer world, and a world holds at
most 128 of them. A byte whose definition is not loaded draws as the magenta "missing" block and keeps its value.

<!-- BEGIN generated:block-verbs -->
| Verb | Usage | What it does |
|---|---|---|
| `say` | `TEXT` | Shows TEXT on screen as a status message. |
| `tp` | `X Y Z` | Teleports the player, feet landing at that cell. |
| `set` | `X Y Z TYPE [COLOR]` | Places or replaces one block; air removes it. Optional paint colour. |
| `fill` | `X Y Z X2 Y2 Z2 TYPE [COLOR]` | Fills the box between the two corners, up to 4096 blocks. |
| `paint` | `X Y Z COLOR` | Repaints an existing block (colour 0-54). |
| `explode` | `X Y Z` | Drops a lit TNT block there: real fuse, real blast. |
| `fire` | `X Y Z` | Ignites the block there, if it burns. |
| `spawn` | `CREATURE [X Y Z]` | Spawns a creature, on the anchor unless you give a spot. |
| `day` | - | Gives the region its day sky back (time 0.25). |
| `noon` | - | The day sky (time 0.5). |
| `night` | - | Paints the region's sky night (time 0.75). |
| `midnight` | - | The night sky (time 0). |
| `time` | `T` | Sets the time, T from 0 to 1: 0.25..0.75 is day, the rest night. |
| `timefreeze` | `on\|off` | Stops or restarts the day/night clock; saved with the world. time T still sets it. |
| `heal` | - | Full health. |
| `hurt` | `N` | Deals N% damage. Only bites with Health on. |
| `gold` | `N` | Grants N golden cubes (the purse holds 999). |
| `sound` | `N` | Plays sound effect number N. |
| `flash` | - | White screen flash. |
| `wait` | `S` | Pauses this script S seconds (up to 600). Everything else keeps running. |
| `run` | `X Y Z` | Pushes the command block at that spot. Chains up to 8 deep. |
| `if` | `X Y Z TYPE` | The next statement runs only if that cell holds that block. |
| `unless` | `X Y Z TYPE` | The next statement runs only if it doesn't. |
<!-- END generated:block-verbs -->

Limits and refusals worth knowing:

- `set` / `fill` skip bedrock, one half of a door or portal, a cell inside the player, and cells outside the loaded
  area; a solid block will not overwrite a command block (`air` removes it, like mining). They never place doors,
  portals or custom blocks. The console prints `N cells set, M refused` whenever the line yields or ends.
- `fill` covers at most **4096** cells. `paint` only repaints a block that exists.
- `hurt` does nothing with *Health* off; `gold` fills a purse of at most **999**; `sound N` is a sound-effect number.
- `day`/`noon` give the region its day sky (time 0.25 / 0.5), `night`/`midnight` paint it night (0.75 / 0); `time T`
  takes any T from 0 to 1 (0.25 to 0.75 is day). Eden has no clock: this is a repaint of the region's sky.
- `spawn CREATURE` with no position spawns on the anchor.
- Example: `fill 0 0 0 4 0 4 stone; wait 2; fill 0 0 0 4 0 4 air` (a stone pad that vanishes after two seconds).

## Console verbs

Only in the console (a command block does not know them). Block verbs always win a name clash, so a saved world's
meaning can never change.

<!-- BEGIN generated:console-verbs -->
| Verb | Usage | What it does | Needs |
|---|---|---|---|
| `help` | `[VERB or VARIABLE]` | Lists the verbs, or explains one. | - |
| `find` | `TEXT` | Every verb and variable whose name or description has TEXT. | - |
| `cvars` | `[GROUP]` | Lists the variables (every one of a GROUP). | - |
| `toggle` | `VARIABLE` | Flips an on/off variable; steps a choice to the next option. | - |
| `reset` | `VARIABLE \| GROUP \| all` | Back to the default. `reset all yes` resets every setting and key. | - |
| `clear` | - | Empties the scrollback. | - |
| `history` | - | The lines you ran last. | - |
| `echo` | `[TEXT]` | Prints TEXT here only (say also toasts). | - |
| `where` | - | Your cell, the anchor and the cell you look at, with their offsets. | a world |
| `anchor` | `[me \| look \| X Y Z]` | What 0 0 0 means: the cell under you (me), the cell you look at, or a fixed cell. | a world |
| `jobs` | - | The lines still waiting on a `wait`. | - |
| `stop` | `[JOB \| all]` | Stops one job, every job, or all (blocks too). | - |
| `save` | - | Saves the world (the pause menu's Save). | a world |
| `packs` | `[PACK \| on PACK \| off PACK]` | The mod packs this world loaded, with every problem; or the blocks of one PACK; on/off switches a pack for the next world load. | - |
| `lua` | `CODE` | Runs Lua in the console's own sandboxed state (an expression prints its value). One line, no ';'. | a world |
| `scripts` | `[reload]` | The mod packs' Lua scripts: memory, CPU, errors; reload re-reads their script files and restarts them. | - |
| `mod` | `[NAME \| PACK:NAME] [ARGS...]` | Lists the commands mod scripts added, or runs one (PACK:NAME when two packs share a name). | a world |
| `getblock` | `X Y Z` | The raw type:colour of a cell. | a world, a diagnostics build |
| `cmdtrace` | `[0\|1]` | Prints every statement a script runs. | a diagnostics build |
| `stats` | - | The command interpreter's counters. | a diagnostics build |
<!-- END generated:console-verbs -->

- `help` alone lists every verb; `help NAME` gives a verb's usage or a variable's range and default. `find TEXT` searches
  names and descriptions of both.
- `reset all` only explains; `reset all yes` resets **every** setting and key (a typed line has no dialog).
- `toggle` flips an on/off variable and steps a choice variable to its next option; it refuses a number.
- `where` and `anchor` need a world open.

## Variables

A variable is `group.name`. **`NAME`** prints it, **`NAME VALUE`** sets it. Names are not case-sensitive.

- **on/off** variables take `on off 1 0 yes no true false`.
- **Number** variables take a number; out of range is clamped and says so.
- **Choice** variables take the option's label in any case, spaces optional (`saves.autosave 2min`), or its position
  (the label list below is in order; position 0 is the first).
- **Text** variables (`world.name`, the `keys.` group) take the rest of the line. A key takes a key name as shown in
  Settings (`Space`, `F9`, `` ` ``) or `none`; `keys.jump F` rebinds at once and the old key stops working. The `pad.`
  group is the same for controller buttons (`pad.jump LT`, `pad.fireTool D-pad up`); Start can't be bound.
- **Applies** says when a change takes effect: *at once*, *when a world opens*, *at the next conversion*, or
  *read-only in game* (the seed, size and generator values of an open world; change terrain in World Properties from
  the world list). `world.name` and `world.gold` are live.
- Every Settings row and every rebindable key is a variable automatically; the tables are the full list.

<!-- BEGIN generated:variables -->
#### `gameplay.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `gameplay.health` | on / off | on | at once | Health |
| `gameplay.autojump` | on / off | on | at once | Auto-jump |
| `gameplay.creatures` | on / off | on | at once | Creatures |
| `gameplay.hotbar` | on / off | on | at once | Hotbar |
| `gameplay.fly` | on / off | off | at once | Allow fly |
| `gameplay.fly_accel` | 0.05 to 1 | 1 | at once | Fly acceleration |
| `gameplay.fly_max_speed` | 0 to 100 | 0 | at once | 0 is unlimited. |
| `gameplay.fly_braking` | 0 to 1 | 0 | at once | Fly braking |
| `gameplay.fly_vertical` | 0.05 to 1 | 1 | at once | Fly rise/fall speed |
| `gameplay.noclip_speed` | 10 to 100 | 60 | at once | Noclip speed |
| `gameplay.day_night_cycle` | on / off | off | at once | Day/night cycle |
| `gameplay.day_length` | 10 min, 20 min, 40 min, 60 min | 20 min | at once | Day length |
| `gameplay.weather` | on / off | off | at once | Rain, snow, storms and mist come and go. |

#### `experiments.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `experiments.crouch` | on / off | off | at once | Crouch mode |
| `experiments.small_blocks` | on / off | off | at once | Half and quarter blocks (Build long-press, key X). Off hides the size control; existing small blocks stay. |
| `experiments.build_tools` | on / off | off | at once | Copy, move or clear a box of blocks, with undo: the cube under the gear, or key G. Also a map to teleport with: the pause menu, or key M. Not in multiplayer. |
| `experiments.developer_tools` | on / off | off | at once | Developer console and debug menu |

#### `weather.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `weather.frequency` | Rare, Normal, Often | Normal | at once | Normal is about 4 days in 10. |
| `weather.storms` | Off, Rare, Normal, Often | Normal | at once | Storms |
| `weather.snowline` | 0 to 1 | 0.75 | at once | Snowline |
| `weather.mistheight` | 0 to 1 | 0.4 | at once | Mist height |
| `weather.now` | Clear, Overcast, Rain, Storm, Snow | Clear | at once | The weather here now; setting it starts that kind (a drawn length). Needs Gameplay > Weather. |
| `weather.lock` | on / off | off | at once | On: the current weather never ends. Saved with the world. Needs Gameplay > Weather. |

#### `audio.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `audio.master_volume` | 0 to 1 | 1 | at once | Master volume |
| `audio.mute_in_background` | on / off | off | at once | Mute in background |
| `audio.music` | on / off | on | at once | Music |
| `audio.music_volume` | 0 to 1 | 1 | at once | Music volume |
| `audio.ambience_volume` | 0 to 1 | 1 | at once | Ambience volume |
| `audio.night_ambience` | on / off | off | at once | Night ambience |
| `audio.sound` | on / off | on | at once | Sound effects |
| `audio.effects_volume` | 0 to 1 | 1 | at once | Effects volume |
| `audio.creature_walk_voices` | on / off | off | at once | Creature walking sounds |
| `audio.touch_controls_sound` | on / off | off | at once | Touch controls sound (diagnostics builds) |

#### `controls.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `controls.input_mode` | Auto, Touch, Keyboard+Mouse | Auto | at once | Input mode |
| `controls.hold_to_act` | on / off | on | at once | Hold to mine/build |
| `controls.mouse_sensitivity` | 0.25 to 3 | 1 | at once | Mouse sensitivity |
| `controls.mouse_sensitivity_y` | 0.25 to 3 | 1 | at once | Mouse sensitivity (Y) |
| `controls.invert_look` | on / off | off | at once | Invert look |
| `controls.key_hints` | on / off | on | at once | Names the key when there is something to use. |
| `controls.touch_look_speed` | 0.25 to 3 | 1 | at once | Touch look speed (X) (diagnostics builds) |
| `controls.touch_look_speed_y` | 0.25 to 3 | 1 | at once | Touch look speed (Y) (diagnostics builds) |
| `controls.touch_look_smoothing` | 0 to 1 | 0.2 | at once | Touch look smoothing (diagnostics builds) |
| `controls.touch_look_glide` | 0 to 0.6 | 0 | at once | Touch look glide (diagnostics builds) |
| `controls.gamepad` | on / off | on | at once | Use controller |
| `controls.gamepad_look_sensitivity` | 0.25 to 3 | 1 | at once | Look speed (X) |
| `controls.gamepad_look_sensitivity_y` | 0.25 to 3 | 1 | at once | Look speed (Y) |
| `controls.gamepad_invert_look` | on / off | off | at once | Up and down only. |
| `controls.gamepad_deadzone` | 0.05 to 0.5 | 0.15 | at once | Raise it if you walk without touching the stick. |
| `controls.gamepad_deadzone_right` | 0.05 to 0.5 | 0.15 | at once | Raise it if the camera drifts. |
| `controls.gamepad_trigger_point` | 0.1 to 0.9 | 0.5 | at once | How far a trigger is pulled before it acts. |
| `controls.gamepad_toggle_crouch` | on / off | off | at once | Press once to crouch, again to stand. |
| `controls.gamepad_vibration` | Off, Low, High | High | at once | Breaking blocks, getting hurt and explosions. |
| `controls.gamepad_aim_slowdown` | on / off | on | at once | Turning slows a little as the crosshair reaches a new block. |
| `controls.gamepad_pictures` | Auto, Xbox, PlayStation, Switch | Auto | at once | Auto picks them from the controller. |
| `controls.gamepad_hints` | on / off | on | at once | Shown while you play with a controller. |

#### `video.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `video.graphics_preset` | Custom, Low, Default, High | Default | at once | Sets render distance, scale and atmosphere. |
| `video.render_radius` | 4, 5, 6, 7, 8, 9, 10, 12, 16 | 12 | when a world opens | Render distance |
| `video.render_scale` | 50%, 75%, 100%, 125% | 100% | at once | Render scale |
| `video.shadows` | Off, Classic, Smooth | Classic | at once | Shadows |
| `video.shadow_lamp_tint` | on / off | off | at once | Lamp light colours shadows, even by day. |
| `video.atmosphere` | Off, Low, High, Custom | High | at once | Clouds, precipitation and ambient particles. |
| `video.fps_cap` | Uncapped, 30, 45, 60 | Uncapped | at once | Frame rate cap |
| `video.original_lighting` | on / off | on | at once | Original lighting |
| `video.fov` | 60 to 110 | 80 | at once | 80 is the original. |
| `video.ui_scale` | Auto, 100%, 125%, 150%, 175%, 200% | Auto | at once | UI scale |
| `video.reduce_flashing` | on / off | off | at once | Reduce flashing |
| `video.fullscreen` | on / off | off | at once | Fill the screen. F11 toggles it. |
| `video.display_layout` | Auto, Classic 16:9, Adaptive | Auto | at once | Layout aspect (diagnostics builds) |
| `video.camera_view` | First person, Third person, Third person (front) | First person | at once | Camera view |
| `video.sharp_ui` | on / off | on | at once | Force sharp UI |
| `video.horizon` | Off, Near, Far | Off | at once | Low-detail land past the render distance. |

#### `interface.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `interface.crosshair` | on / off | on | at once | Crosshair |
| `interface.block_preview` | on / off | off | at once | Block preview |

#### `atmo.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `atmo.precip` | on / off | on | at once | Rain and snow |
| `atmo.splash` | on / off | on | at once | Rain splashes |
| `atmo.clouds` | on / off | on | at once | Clouds |
| `atmo.height_fog` | on / off | on | at once | Height fog |
| `atmo.ambient` | on / off | on | at once | Ambient particles |
| `atmo.water_tint` | on / off | on | at once | Water tint |
| `atmo.halos` | on / off | on | at once | Lamp halos |

#### `saves.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `saves.autosave` | Off, 1 min, 2 min, 5 min | 5 min | at once | Autosave |
| `saves.upgrade_256z` | on / off | on | at the next conversion | Convert to 256 high |
| `saves.auto_lamp_light` | on / off | on | when a world opens | Auto-detect lamp light |
| `saves.server_lamp_light` | Legacy, New Dawn | New Dawn | when a world opens | Server lamp light |

#### `keys.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `keys.moveForward` | a key name, or none | - | at once | Move forward |
| `keys.moveBack` | a key name, or none | - | at once | Move back |
| `keys.moveLeft` | a key name, or none | - | at once | Strafe left |
| `keys.moveRight` | a key name, or none | - | at once | Strafe right |
| `keys.sprint` | a key name, or none | - | at once | Sprint |
| `keys.walk` | a key name, or none | - | at once | Walk (slow) |
| `keys.jump` | a key name, or none | - | at once | Jump / fly up |
| `keys.flyDown` | a key name, or none | - | at once | Fly down |
| `keys.crouch` | a key name, or none | - | at once | Crouch |
| `keys.use` | a key name, or none | - | at once | Use |
| `keys.fireTool` | a key name, or none | - | at once | Fire tool |
| `keys.flyToggle` | a key name, or none | - | at once | Cycle fly mode |
| `keys.blockPicker` | a key name, or none | - | at once | Block picker |
| `keys.colorPicker` | a key name, or none | - | at once | Colour picker |
| `keys.menu` | a key name, or none | - | at once | Menu / pause |
| `keys.console` | a key name, or none | - | at once | Console |
| `keys.chat` | a key name, or none | - | at once | Chat |
| `keys.chatCommand` | a key name, or none | - | at once | Chat command |
| `keys.buildSize` | a key name, or none | - | at once | Cycle block size |
| `keys.blockPreview` | a key name, or none | - | at once | Toggle block preview |
| `keys.hideHud` | a key name, or none | - | at once | Hide HUD |
| `keys.screenshot` | a key name, or none | - | at once | Screenshot |
| `keys.cameraView` | a key name, or none | - | at once | Camera view |
| `keys.fullscreen` | a key name, or none | - | at once | Fullscreen |
| `keys.hotbar1` | a key name, or none | - | at once | Hotbar 1 |
| `keys.hotbar2` | a key name, or none | - | at once | Hotbar 2 |
| `keys.hotbar3` | a key name, or none | - | at once | Hotbar 3 |
| `keys.hotbar4` | a key name, or none | - | at once | Hotbar 4 |
| `keys.hotbar5` | a key name, or none | - | at once | Hotbar 5 |
| `keys.hotbar6` | a key name, or none | - | at once | Hotbar 6 |
| `keys.hotbar7` | a key name, or none | - | at once | Hotbar 7 |
| `keys.hotbar8` | a key name, or none | - | at once | Hotbar 8 |
| `keys.hotbar9` | a key name, or none | - | at once | Hotbar 9 |
| `keys.buildTools` | a key name, or none | - | at once | Building tools |
| `keys.toolsUndo` | a key name, or none | - | at once | Undo |
| `keys.toolsRedo` | a key name, or none | - | at once | Redo |
| `keys.toolsOut` | a key name, or none | - | at once | Side out |
| `keys.toolsIn` | a key name, or none | - | at once | Side in |
| `keys.toolsMove` | a key name, or none | - | at once | Move box |
| `keys.toolsTurn` | a key name, or none | - | at once | Rotate copy |
| `keys.toolsFlip` | a key name, or none | - | at once | Flip copy |
| `keys.toolsPlace` | a key name, or none | - | at once | Lock, then place |
| `keys.map` | a key name, or none | - | at once | Map |

#### `pad.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `pad.jump` | a button name, or none | - | at once | Jump / fly up |
| `pad.crouch` | a button name, or none | - | at once | Crouch |
| `pad.flyDown` | a button name, or none | - | at once | Fly down |
| `pad.sprint` | a button name, or none | - | at once | Sprint |
| `pad.flyToggle` | a button name, or none | - | at once | Cycle fly mode |
| `pad.mine` | a button name, or none | - | at once | Mine |
| `pad.build` | a button name, or none | - | at once | Build, paint or burn |
| `pad.use` | a button name, or none | - | at once | Use |
| `pad.pickBlock` | a button name, or none | - | at once | Pick block |
| `pad.toolMenu` | a button name, or none | - | at once | Blocks or colours |
| `pad.toolWheel` | a button name, or none | - | at once | Tool wheel |
| `pad.blockPicker` | a button name, or none | - | at once | Block picker |
| `pad.colorPicker` | a button name, or none | - | at once | Colour picker |
| `pad.fireTool` | a button name, or none | - | at once | Fire tool |
| `pad.buildSize` | a button name, or none | - | at once | Cycle block size |
| `pad.buildTools` | a button name, or none | - | at once | Building tools |
| `pad.map` | a button name, or none | - | at once | Map |
| `pad.menu` | a button name, or none | - | at once | Menu / pause |
| `pad.cameraView` | a button name, or none | - | at once | Camera view |
| `pad.chat` | a button name, or none | - | at once | Chat |
| `pad.console` | a button name, or none | - | at once | Console |
| `pad.hideHud` | a button name, or none | - | at once | Hide HUD |
| `pad.screenshot` | a button name, or none | - | at once | Screenshot |
| `pad.blockPreview` | a button name, or none | - | at once | Toggle block preview |
| `pad.hotbarPrev` | a button name, or none | - | at once | Hotbar left |
| `pad.hotbarNext` | a button name, or none | - | at once | Hotbar right |
| `pad.hotbar1` | a button name, or none | - | at once | Hotbar 1 |
| `pad.hotbar2` | a button name, or none | - | at once | Hotbar 2 |
| `pad.hotbar3` | a button name, or none | - | at once | Hotbar 3 |
| `pad.hotbar4` | a button name, or none | - | at once | Hotbar 4 |
| `pad.hotbar5` | a button name, or none | - | at once | Hotbar 5 |
| `pad.hotbar6` | a button name, or none | - | at once | Hotbar 6 |
| `pad.hotbar7` | a button name, or none | - | at once | Hotbar 7 |
| `pad.hotbar8` | a button name, or none | - | at once | Hotbar 8 |
| `pad.hotbar9` | a button name, or none | - | at once | Hotbar 9 |

#### `world.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `world.name` | text | - | at once | World name |
| `world.file` | text | - | read-only in game | File name |
| `world.seed` | text | - | read-only in game | Seed |
| `world.height` | text | - | read-only in game | Height (64 or 256) |
| `world.type` | text | - | read-only in game | Generator |
| `world.signs` | text | - | read-only in game | Signs |
| `world.cmdblocks` | text | - | read-only in game | Command blocks |
| `world.gold` | 0 to 999 | 0 | at once | The purse (0..999). |
| `world.time` | 0 to 1 | 0.3 | at once | 0 midnight, 0.25 sunrise, 0.5 noon, 0.75 sunset. The clock runs with Gameplay > Day/night cycle. |
| `world.locktime` | on / off | off | at once | Keeps this world's clock still (the day/night cycle's time does not move). Saved with the world. |

#### `gen.`

| Variable | Values | Default | Applies | What |
|---|---|---|---|---|
| `gen.hills` | text | - | read-only in game | Hills |
| `gen.caves` | text | - | read-only in game | Caves |
| `gen.trees` | text | - | read-only in game | Trees |
| `gen.flowers` | text | - | read-only in game | Flowers |
| `gen.clouds` | text | - | read-only in game | Clouds |
| `gen.size` | text | - | read-only in game | World size |
| `gen.scale` | text | - | read-only in game | Scale |

<!-- END generated:variables -->

## Adding to it

- **A variable:** add a row to `kSettings[]` (`port/src/seam/Settings.cpp`) or a keybind — `Console::init()` registers
  it with no console code. A feature with its own state calls `Console::addCvar(Cvar{…})` from its init path.
- **A console verb:** `Console::addCommand(name, usage, help, flags, argKinds, fn)` from the feature's init path (not a
  static initialiser). Flags: `CF_WORLD` needs a world, `CF_DIAG` exists only in diagnostics builds, `CF_EDITS` marks
  world changes, `CF_CHEAT` is reserved. No `.` in a verb's name; it may not repeat a block verb.
- **A block verb** is a row in `kVerbs[]` plus a case in `CmdScript::execute()` — it changes what saved worlds can
  contain, so read [console.md](console.md) and `Classes/CmdScript.h` first.
- Then run `port/tools/console-reference.py` and commit the result; `--console-selftest` fails until the file names the
  new thing.
