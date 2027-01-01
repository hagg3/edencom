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

A line is **statements separated by `;`** (a line break works too, in a script that has one): `fill 0 0 0 3 0 3 stone; spawn moof 0 1 0`. They run in order, at once, up to a
`wait`.

- **A line with any mistake runs nothing.** Every mistake is printed as `N: message` (N = the statement number), then
  `line not run`. (A command *block* instead runs its good statements and toasts the bad ones, so a saved world's scripts
  never change meaning.)
- **`wait S`** (0 to 600 seconds, at least one frame) pauses *this line* only; the game and other lines keep running.
  The console prints `[job N] waiting S s`, and `[job N] done` at the end. At most **4** lines wait or loop at once.
  `jobs` lists them, `stop N` ends one, `stop` ends every console job, `stop all` also stops every running command block.
  Closing the world stops everything.
- **`if X Y Z TYPE`** / **`unless X Y Z TYPE`** make the *next* statement conditional, and only that one: in `if A; if B; X` a false A skips
  `if B`, and X runs.
- **Blocks** (`if`, `unless`, `repeat`, `while` … `end`) run several statements: see *Blocks* below.
- **`run X Y Z`** pushes the command block at that spot; it starts when your line next waits or ends. Scripts chain up to
  **8** deep, with at most **32** command-block runs at once. A block can run more than once at a time.
- Work is capped per frame (20,000 statements and filled cells); past that a line pauses until the next frame. Command
  blocks have their own, smaller limits (*Blocks* below).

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
| A bad `$` expression | counts as 0, with a message | runs nothing |
| `@touch` / `@step` / `@near N` / `@timer N` header, as the script's first character | allowed | refused |
| A mistake in the line | toasts it, runs the rest | runs nothing |
| Console verbs (`help`, `anchor`, variables…) | *Unknown command* | work, in the same line |
| Output | toasts | the scrollback |
| Waiting | an instance on the block (32 at once) | a job (4 at once) |
| `stop` | ends the script | stops jobs (*Console verbs*) |

Everything a block can do, the console can do; a line you typed standing on a block does exactly what pressing that
block would (that is a tested guarantee).

## Expressions and variables

An argument that starts with **`$`** is worked out when the statement runs, and its number takes the argument's place:
`set 0 $n 0 glass`, `if 0 1 0 $t`, `say you have $gold cubes`. Write it without spaces. `let NAME EXPR` sets a variable;
there spaces are fine and no `$` is needed: `let score score + 10`.

| | |
|---|---|
| Operators, weakest first | `\|\|` · `&&` · one of `< <= > >= == !=` (gives 1 or 0) · `+ -` · `* / %` · `-x` `!x` · `( )` up to 16 deep |
| The player | `px py pz` (position, with decimals; `py` is the middle of the body), `health` (0 to 100), `gold` (cubes held), `dist` (blocks to this command block) |
| This block | `bx by bz` (the anchor, in the console). `$floor(px)-bx` is the player's X as a coordinate |
| The world | `time` (0 dawn, 0.25 noon, 0.5 dusk, 0.75 midnight), `isnight`, `weather` (0 clear, 1 cloudy, 2 rain, 3 storm, 4 snow, 5 mist), `raining` (1 while rain or snow falls on the player) |
| Functions | `block(x,y,z)` and `color(x,y,z)` (a cell from the anchor, height in the middle; -1 if it isn't loaded), `rand` (0 up to 1), `rand(a,b)` (a whole number from a to b), `min(a,b)` `max(a,b)` `abs(a)` `floor(a)` `sqrt(a)` |

- **Variables** hold numbers. Every script in the world shares them, up to **256**; one that was never set is 0. A name is
  letters, digits and `_`, at most 24, not starting with a digit; capitals don't matter, and the names above except the
  functions are taken. They last until the world closes and aren't saved.
- Whole numbers show without decimals, others with 4. Dividing by zero gives 0.
- **A mistake** (`$n+`) counts as 0 in a command block and shows a message; the console doesn't run the line.
- In text, `$` starts an expression only at the start of a word: `say $5` shows 5, `say US$5` shows US$5.
- A counter: `let n n + 1; say Visitor $n; set 0 $n+1 0 lamp $rand(1,53)`.

## Blocks

```
if gold>=5; say Rich!; else; say Poor; end
let i 0; repeat 10; set $i 1 0 lamp $i+1; let i i+1; wait 0.2; end
while dist<10; set 0 1 0 lamp $rand(1,53); wait 0.5; end
```

- **`if EXPR … else … end`** runs the first part when EXPR isn't 0, else the second. The `else` can be left out. `unless`
  is the opposite. **`repeat N … end`** runs its part N times. **`while EXPR … end`** runs it as long as EXPR isn't 0.
- Write EXPR **without spaces**; the `$` is optional: `if n>2&&n<5`. (With four words, `if X Y Z TYPE` guards one statement;
  if that statement opens a block, the whole block.)
- Blocks go inside each other up to **8** deep. A missing `end` means the end of the script (a loop then runs once).
- `repeat` and `while` go round at most **10,000** times. They don't wait: put a `wait` inside to see each step.
- **`stop`** ends the script there. In the console it stops jobs instead.
- **A command block's limits.** Each run gets 400 statements a frame (2,000 for all scripts together) and all scripts together
  change 2,048 blocks a frame; past that they carry on in the next frame. A run ends with a message after 100,000
  statements, 20,000 changed blocks, 20 `explode`, 50 `fire` or 10 `spawn`.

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
| `paint` | `X Y Z COLOR` | Repaints an existing block (colour 0-54; a higher number paints nothing). |
| `clone` | `X1 Y1 Z1 X2 Y2 Z2 DX DY DZ` | Copies the box between the first two corners (up to 4096 blocks, with paint) so its lowest corner lands on DX DY DZ. |
| `explode` | `X Y Z` | Drops a lit TNT block there: real fuse, real blast. |
| `fire` | `X Y Z` | Ignites the block there, if it burns. |
| `spawn` | `CREATURE [X Y Z]` | Spawns a creature, on the anchor unless you give a spot. |
| `day` | - | Morning (time 0.1). |
| `noon` | - | Noon (time 0.25). |
| `night` | - | Night (time 0.75). |
| `midnight` | - | The same as night (time 0.75). |
| `time` | `T` | Sets the time, T from 0 to 1: 0 is dawn, 0.25 noon, 0.5 dusk, 0.75 midnight. |
| `timefreeze` | `on\|off` | Stops or restarts the day/night clock; saved with the world. time T still sets it. |
| `weather` | `clear\|cloudy\|rain\|storm\|snow\|mist\|auto` | Holds that weather (fog is mist) until auto hands it back. Needs Settings > Gameplay > Weather. |
| `heal` | - | Full health. |
| `hurt` | `N` | Deals N% damage. Only bites with Health on. |
| `gold` | `N` | Grants N golden cubes (the purse holds 999). |
| `sound` | `N` | Plays sound effect number N, as Eden numbers them. One Eden CE doesn't have is silent. |
| `flash` | - | White screen flash. |
| `lightning` | `[X Y Z]` | Lightning and thunder at the block, or at the spot. Needs Settings > Gameplay > Weather. |
| `wait` | `S` | Pauses this script S seconds (up to 600). Everything else keeps running. |
| `run` | `X Y Z` | Pushes the command block at that spot; it starts when this script next waits or ends. Chains up to 8 deep. press is the same. |
| `if` | `X Y Z TYPE` | The next statement runs only if that cell holds that block. |
| `unless` | `X Y Z TYPE` | The next statement runs only if it doesn't. |
| `if` | `EXPR` | Runs the statements up to its end only if EXPR isn't 0, e.g. if gold>=5; say Rich!; else; say Poor; end. |
| `unless` | `EXPR` | Runs the statements up to its end only if EXPR is 0. |
| `else` | - | The statements from here to the end run when the block's if (or unless) didn't. |
| `repeat` | `N` | Runs the statements up to its end N times (up to 10000). |
| `while` | `EXPR` | Runs the statements up to its end again and again while EXPR isn't 0 (up to 10000 times). |
| `end` | - | Closes an if, unless, repeat or while block. Blocks nest up to 8 deep. |
| `stop` | - | Ends this script; what it pushed with run carries on. (In the console, stop ends jobs.) |
| `let` | `NAME EXPR` | Sets a variable every script in this world can read as $NAME, e.g. let n n + 1. |
<!-- END generated:block-verbs -->

Limits and refusals worth knowing:

- `set` / `fill` skip bedrock, one half of a door or portal, a cell inside the player, and cells outside the loaded
  area; a solid block will not overwrite a command block (`air` removes it, like mining). They never place doors,
  portals or custom blocks. The console prints `N cells set, M refused` whenever the line yields or ends.
- `fill` covers at most **4096** cells. `paint` only repaints a block that exists.
- `hurt` does nothing with *Health* off; `gold` fills a purse of at most **999**; `sound N` is one of Eden's
  sound numbers, 0 to 89. 0 to 52 and 86 (thunder) play here; the others are silent.
- `time T` takes any T from 0 to 1, counted from dawn: 0 dawn, 0.25 noon, 0.5 dusk, 0.75 midnight. `day` is 0.1, `noon`
  0.25, `night` and `midnight` 0.75. The variable `world.time` counts from midnight instead (0.5 is noon). With *Day/night
  cycle* off there is no clock: the day half gives the region its day sky, the night half paints it night.
- A block takes the official game's names too: `none log cobblestone goldcube light lightbox button jungle iceplains
  futuretech lavafield voidstone skypillar`.
- `@near` alone is 3 blocks (1 to 64 allowed). `@timer` alone is 5 seconds (0.5 at least) and runs while a player is
  within 48 blocks, however high or low.
- `spawn CREATURE` with no position spawns on the anchor.
- `clone` copies up to **4096** cells, type and paint, air included. It reads the whole box before writing, so the two
  may overlap; each cell is then refused as `set` would refuse it, and so is one that isn't loaded. Signs, command-block
  scripts and small blocks are not copied. `press` is another name for `run`.
- `weather` holds that weather until `weather auto`, which gives the sky back to the usual changes (*Lock weather* stays
  as it was). `fog` is `mist`. The sky changes over about 45 seconds, and the hold is not saved: reopening the world ends
  it. `lightning` is a flash and thunder, with no bolt drawn; flashes come at most once a second. Both need *Weather* on
  (*Settings > Gameplay*) and otherwise only say so.
- Example: `fill 0 0 0 4 0 4 stone; wait 2; fill 0 0 0 4 0 4 air` (a stone pad that vanishes after two seconds).

## Console verbs

Only in the console (a command block does not know them). Block verbs always win a name clash, so a saved world's
meaning can never change; only `stop` means the console's own verb here.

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
| `experiments.small_blocks` | on / off | off | at once | Half and quarter blocks (the size button on the left, key X). Off hides the size control; existing small blocks stay. |
| `experiments.build_tools` | on / off | off | at once | Copy, move or clear a box of blocks, with undo: the flag under the gear, or key G. Also a map to teleport with: the pause menu, or key M. Not in multiplayer. |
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
| `audio.chat_sound` | on / off | on | at once | When another player says something. |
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
| `interface.nameplates` | Off, Nearby, Any distance | Any distance | at once | Over other players. Nearby is within 64 blocks. |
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
| `keys.serverMenu` | a key name, or none | - | at once | Server menu |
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
| `keys.toolsPolygon` | a key name, or none | - | at once | Polygon |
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
| `pad.serverMenu` | a button name, or none | - | at once | Server menu |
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
