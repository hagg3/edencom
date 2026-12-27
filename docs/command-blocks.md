# Command blocks

A command block runs a short script: it can talk to the player, build and remove blocks, spawn creatures, change the
time and the weather. Scripts work as they do in Eden, so a world with command blocks can be shared either way. This page
is for writing them; [console-reference.md](console-reference.md) lists every command and its limits, and the in-game
console runs the same commands.

## Making one

Pick **Command block** in the block picker and tap where you want it. Tap it again with the same tool to write its
script (511 characters). To run it, look at it and press **Use** (E on a keyboard, X / Square on a controller, the
floating button on touch).

A script is a list of commands separated by `;`:

```
say Welcome!; wait 2; set 0 3 0 lamp; gold 1
```

## Positions

Positions are three numbers, **X, height, Z**, counted from the command block. `0 1 0` is the block on top of it,
`0 -1 0` the one under it, `5 0 0` five blocks to one side.

## Running by itself

Start the script with one of these to run it without being pressed:

| Start | Runs |
|---|---|
| `@step` | when a player stands on the block |
| `@near 6` | when a player comes within 6 blocks (again after they leave) |
| `@timer 10` | every 10 seconds, while a player is within 48 blocks |

## Commands

| To | Write |
|---|---|
| show a message | `say Hello there` |
| place or remove one block | `set 0 1 0 glass` · `set 0 1 0 air` |
| fill a box (up to 4096 blocks) | `fill -2 0 -2 2 0 2 brick` |
| copy a box somewhere else | `clone -2 0 -2 2 4 2 10 0 -2` (two corners, then where the lowest corner goes) |
| paint | `paint 0 1 0 19`, or a colour number after the block in `set` and `fill` |
| move the player | `tp 0 20 0` |
| blow up, set alight | `explode 0 0 0` · `fire 1 0 0` |
| spawn a creature | `spawn moof 0 2 0` |
| health, golden cubes | `heal` · `hurt 25` · `gold 1` |
| sounds and light | `sound 8` · `flash` · `lightning` or `lightning 10 0 0` |
| time | `day` · `noon` · `night` · `time 0.5` (0 dawn, 0.25 noon, 0.5 dusk, 0.75 midnight) |
| weather | `weather rain` (`clear cloudy rain storm snow mist`), then `weather auto` to let it change again |
| pause the script | `wait 1.5` |
| run another command block | `run 5 0 0` (or `press 5 0 0`) |

`weather` and `lightning` need **Settings > Gameplay > Weather** switched on.

## Choices and loops

`if` checks one block and guards the next command only:

```
unless 0 1 0 gold; say Put a golden cube on me
```

With a single condition (no spaces) it opens a block that runs until `end`:

```
if gold>=5; say The gate opens; fill 2 0 0 2 2 0 air; else; say Come back with 5 cubes; end
```

```
repeat 8; set 0 $n 3 lamp 9; let n n+1; wait 0.2; end
```

```
while dist<8; set 0 1 0 lamp $rand(1,53); wait 0.5; end
```

`stop` ends the script early.

## Numbers and variables

A value that starts with `$` is worked out when the command runs: `say You have $gold cubes`, `set 0 $rand(1,4) 0 ice`.
`let score score+1` sets a variable that every command block in the world shares; variables start at 0 and are forgotten
when you leave the world.

Scripts can read `health`, `gold`, `dist` (how far the player is), `px py pz`, `time`, `isnight`, `weather`, `raining`,
and any block nearby with `block(x,y,z)`. The full list is in [console-reference.md](console-reference.md)
"Expressions and variables".

## Ideas

A bridge that appears as you walk up and goes again:

```
@near 5; fill 1 -1 0 8 -1 0 wood; wait 6; fill 1 -1 0 8 -1 0 air
```

A storm that lasts while you are close:

```
@near 10; weather storm; while dist<12; lightning $rand(-20,20) 0 $rand(-20,20); wait $rand(3,8); end; weather auto
```

A 3 × 3 platform beside the block that slides away one step at a time (build it first, at the block's own height,
starting one block to the side):

```
let n 1; repeat 5; clone $n 0 0 $n+2 0 2 $n+1 0 0; fill $n 0 0 $n 0 2 air; let n n+1; wait 0.5; end
```

## When something doesn't work

- A command with a mistake shows a message and the rest of the script still runs.
- Blocks are only changed in the loaded area around the player. Bedrock, doors, portals and the space you stand in are
  left alone.
- A script that runs a very long time or changes a great many blocks is spread over several frames, and stops with a
  message if it goes too far.
- Signs, and the scripts inside command blocks, are not copied by `clone`.
