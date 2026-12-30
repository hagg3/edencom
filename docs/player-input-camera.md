# Player, Input & Camera

## Purpose
Touch handling, the block-pick raycast, player physics/collision, and the camera.

## Important files
- `Classes/Input.cpp/.h` — raw touch bookkeeping (5-slot `itouch` array).
- `Classes/TouchLook.cpp/.h` — **post-import (Stage L, 2026-10-23)**: the touch drag camera's
  arithmetic (degrees per window point, smoothing, glide). See "Touch look" below.
- `Classes/Player.cpp` (~2,300 lines) — input interpretation, physics, block editing,
  portals, damage. The single biggest gameplay file.
- `Classes/Util.cpp` — `findWorldCoords` raycast, SAT polyhedra collision
  (`collidePolyhedra`, `makeBox/makeRamp/makeSide`), math helpers.
- `Classes/Camera.cpp` — view matrix.
- `Classes/Joystick.cpp` — virtual stick used by the HUD. `Joystick::layoutForScreen()` (I.2, run by
  `Hud::layoutForScreen`) puts the pad 20 points in from the safe rect's bottom-left (`docs/ui.md`).
  `padbounds` (the pad's screen rect) is a
  plain global, mutable from outside this file; the web port's "move controls" feature (audit row
  17/G1, `port/src/seam/Input.cpp`'s `eden_joystick_*` exports) set it from a drag gesture.
  Those exports are still compiled but no native UI calls them (a native Controls page is ROADMAP W.6).
  (The `joystickCustomizeMode` flag that paused `Joystick::update` during such a drag was deleted: nothing set it.)

## Input layer (`Input.cpp`)
`EAGLView` forwards `touchesBegan/Moved/Ended/Cancelled` to the `Input` singleton,
which maintains `touches[5]` slots keyed by touch pointer (`UITouch*` in stock; **since G.2b-1** a
`const EdenTouch*`, the engine struct in `Input.h`: `location`, `phase`, `timestamp`, `identity`,
`isReal`, passed as `touchesBegan(const EdenTouch* const* touches, int n)` with no `UIEvent`):
current/previous/first positions (`mx/my`, `pmx/pmy`, `fx/fy`), `down` state
(`M_DOWN/M_RELEASE/M_NONE`), `moved`, `movecam` (was this touch dragging the camera),
per-touch block preview state, and hold time `etime`. **Since Stage L** each slot also carries
`lfx/lfy` (last position, float engine points), `ffx/ffy` (where it went down), `ldx/ldy` (look motion
not yet consumed, summed over *every* event before the int truncation) and `looklatched`; the stock
fields keep their meaning for every other consumer. Consumers (Hud buttons, Player,
Menu) poll this array every frame — there is no event dispatch. `clearAll()` resets on
world load. `keyTyped` feeds the custom GL keyboard (`VKeyboard`).

**On the port** there is no `EAGLView`: SDL events are translated in
`port/src/seam/Input_native.cpp` — mouse buttons and `SDL_EVENT_FINGER_*` become
`eden_input_pointer_event(phase, identity, x, y)` (`port/src/seam/Input.cpp`), which synthesises
the same `touches[]` slots, so every consumer above is unchanged. It keeps **one heap `EdenTouch` per
live pointer identity** from begin to end/cancel, so `touch_id` stays a stable pointer and the `==`
matches keep their meaning (a real finger id 0 is valid and the synthetic keyboard/mouse/HUD ids are
negative, so an `int` id could not stand for "no touch"); `isReal` is `identity >= 0`. Gates: the
look/fly/touch selftests and their mutation legs. Keys go through the keybind model
(docs/ui.md "The keybind model") to movement axes, HUD taps and the picker; `SDL_Gamepad` feeds the
same paths through a table of its own ("Controller buttons" there). `VKeyboard` is seam-excluded; text entry is `GLW::TextField` (docs/ui.md).

Coordinates arrive in screen points; note the axis swap when they reach the raycast
(`findWorldCoords` swaps mx/my and scales by `SCALE_*` on "iPad"/Retina).

`Input::scr_width`/`scr_height` are the point-space dimensions the Y-flip in
`touchesBegan/Moved/Ended` uses. **MODIFIED FROM STOCK (2026-07-31):** the constructor used to
re-derive them from the same three device constants `EAGLView` had just written into
`SCREEN_WIDTH`/`SCREEN_HEIGHT`; it now *reads* those globals, through
`Input::screenMetricsChanged()`, which the constructor calls and which can also be called again
later. That is what lets the point space stop being fixed for the process lifetime — see the
`IS_IPAD` entry in [conventions-and-pitfalls.md](conventions-and-pitfalls.md) for the whole change.
Equivalent on every profile the original shipped; the one branch whose behaviour it *does* change
(non-Retina iPad, which set `scr_*` to 1024×768 while `SCREEN_*` said 480×320) was already
unreachable, because the iPad branch that would have set those metrics is commented out in
`EAGLView initWithCoder:`. A stale `scr_height` inverts the Y of every touch, so anything that changes
`SCREEN_HEIGHT` owes this call.

## Block picking — `findWorldCoords(mx, my, mode, reach)` (`Util.cpp`)
1. Rebuilds the camera matrix, `gluUnProject`s the touch at depth 0 and 1 → ray.
2. Marches the ray in 1/8-block steps up to `reach` blocks (15 unless given).
3. Each step first tests creatures (`PointTestModels`) — a hit stores the creature
   index in the global `fwc_result` and returns.
4. For terrain: precise polyhedron test against the block's actual shape
   (ramps/sides/liquid levels get their real geometry, not a full cube).
5. `FC_PLACE` returns the last *empty* cell before the hit (stored via `offsetdir`
   logic); `FC_DESTROY` returns the hit cell.
6. **Small blocks (MB.4).** At a Build size under 1 (`Hud::smallDiv()` is 2 or 4) a hit on a non-liquid block is
   exact: the ray is tested against the voxel as one box (`sp_rayBox`, `Classes/SmallPick.h`), and against a
   host's non-air cells one by one (`sp_rayHost`), so a ray over a slab's top or through a host's air keeps
   marching. The hit point and face pick a cell of the 1/m grid (`sp_target`): for `FC_PLACE` the cell touching
   the face from outside (the returned voxel is the one the face points into), for `FC_DESTROY` the cell inside
   it. The cell is the global `fwc_cell` (`m` = 0 for a whole-voxel pick, else `m`, `cx`, `cz`, `cy`). A host
   hit at size 1 returns the host voxel (`FC_DESTROY`) or, for `FC_PLACE`, the voxel across the face of the cell hit
   (a slab's top builds above it from any angle; a face inside the voxel, such as a stair's riser, still counts).
   World coordinates near 65536 carry about 0.008 of float error, so `sp_target` nudges 0.03 across the face.
   `Player::smallEdit` turns a tap into `Terrain::setCell` through `MpWorld::intentCell` (single-player: a session
   pins the size to 1, `Terrain::setCell` refuses); a whole-block mine of a host is `destroyBlock` (clears the
   host), a whole-block paint is `paintHost`. Middle-click pick takes the cell's block, never 80.
   **Build size** is `Hud::buildDiv` (1, 2, 4; not saved, reset by `worldLoaded`). The size button
   (`Hud::rsize`, under the building tools' flag) or the `buildSize` key (X) cycles it, and a toast names the new size. The Build
   button shows a "1/2" or "1/4" badge, as do Mine and Paint, which it also applies to; build and mine
   previews draw the cell's box. It applies to blocks `trait_smallCellAllowed` accepts and is 1 for tools,
   doors, ramps, creatures, burn and in a session. Gate: `--smallblocks-selftest` section 5.
7. **Small-block collision (MB.5).** `Player::vertc`, `canFit` and `boxBlocked` test a host voxel (type 80) one box per
   non-air cell, never as a full voxel. Walking (not Fly or Noclip, not in liquid), a sideways hit on a cell whose top is
   at most 1/2 above the feet (`canStep`: 0.52, since gravity sinks the feet a little into the floor each step) lifts the
   player onto it when there is room, so slabs and 1/2 stairs are walked without the autojump option. `stepUp` asks
   `boxBlocked` for that room 0.02 wider along the way in and 0.02 narrower across it: a wall behind the step stops the
   climb, a wall the player leans on does not. A refused lift resolves as a wall. A player whom a small cell carries
   (`onSmallBlock`) and who isn't jumping steps onto a full block the same way, so a slab leads up onto one; from the
   floor, a ramp or a jump a full block's side stays a wall. Autojump fires onto a host only when its top
   cell row is full. Creatures keep full-voxel collision. Gate: `--smallblocks-selftest` section 6.
A miss returns `(-1,-1,-1)` (FIX.3): nothing in 15 blocks, or the ray starts inside a solid cell so
`FC_PLACE` enters no face (noclip in stone). Callers must test `point.x==-1` before a preview
and `getLand` answers -1 above the world, so guard `blockinfo[type]` with `type>0`.
Globals `fwc_result` (creature hit index), `fpoint` (exact hit point) and `fwc_cell` carry side
results — callers read them immediately after the call.
The other way round, `WorldToScreen` (`Util.h`) takes a world point to the point space, for a label or button drawn over a block.

## Use (`Classes/UseAction`)
One action on every input (key E, controller X, both rebindable; a round button on touch) that opens and shuts doors
(`Terrain::toggleDoor`; [world-and-terrain.md](world-and-terrain.md) "Doors"), presses command blocks (`CmdScript::press`) and mod blocks with the `usable` trait (`MpWorld::intentUse`), and talks to a creature a script made usable (`ModScript::noteInteract`; [scripting.md](scripting.md) "Creatures"). A build tap never does.
- **`UseAction::update()`** runs once a frame in `World::update`, after the player moved and before the command blocks. It
  finds the target, then acts on it if `press()` was called since the last frame: once a press, however long it is held.
- **Reach is 3 blocks**, from the eye to the face hit (in third person from the player). With a crosshair the target is what
  a pick at the screen's centre hits; a creature in front blocks it unless it is a usable one. With touch controls shown it is, of everything in reach whose
  centre a pick can see, the one nearest the middle of the screen; it changes only when another is under 0.7 of its
  distance, and never while a finger is on the button. A door is one target, its bottom half, whichever half is hit.
- **No target** in a multiplayer session, in a menu, picker, dialog, the Console or a mod's menu, under the tool wheel, in photo mode, or
  while dead, or in Select mode. The tool in hand does not matter otherwise, `MODE_NONE` included.
- **The hint** (`Hud::renderUse`, under the crosshair) names the live binding, and *Open* or *Close* for a door, a usable creature's own verb, *Use* for the rest. *Key hints in play* and, for a controller,
  *Button hints in play* turn it off; Use still works.
- **The touch button** (`Hud::ruse`, `placeUseButton()`) is 45 points (a capsule, wider, for a long verb), on the target's middle, moved only as far as the safe area, the hotbar, the stick
  and the other buttons need. It claims its touch on the press (`TOUCH_HUD_USE`) and acts on release if the finger is still on it, so it
  never builds or turns the view. It is gone while a controller is in use.
- **Gates:** `--gamepad-selftest` with and without `--touch-profile` (`use_checks`, a usable creature included), `--lua-selftest` (the script event).

## Select mode (`Classes/BuildTools`)
The building tools' hand, `MODE_SELECT` (Settings › Experiments › *Building tools*, `build_tools`, off by default; single-player only): two
corners make a box of blocks, its sides are nudged, and a tool acts on it: Copy, Cut, Paste, Stack, Fill, Replace, Repaint, Clear, Undo and Redo, or it is saved as a prefab. What a tool writes goes
through `RegionUndo` ([world-and-terrain.md](world-and-terrain.md) "Undo for boxes").
- **Files:** `BuildTools.cpp` is the mode and its tools, `BuildButtons.cpp` the buttons and their layout, `BuildBox.cpp` the box and the preview's copies in the
  world. The last two read the tools' state (`BuildToolsState.h`) and do not write it.
- **Every input ends in the same few calls:** `press(action)`, `hold(action, down, source)`, `moveFocus` / `pressFocus` (controller) and `tap`.
  They do nothing while dead or under the pause menu, a dialog or the Console. A corner and a nudge act at once; what edits the world is queued and runs in
  `BuildTools::update()`, in `World::update` after *Use* and before the command blocks and the frame's meshing.
- **A corner** is the block a tap or click hits, up to 64 blocks away, or *Corner here*: the cell the player's feet are in, for a corner in the air.
  A third corner starts a new box. The box stays when the mode is left, and goes with the world or the setting. A
  step half done, a held button and the prefab list end with the mode, also when another tool or a photo ended it (`ended()`). The copy outlives the world too.
- **Out and In** move the side looked at: the one the view enters the box through; from inside, the one it leaves by; past the box, the one that
  faces the player. It is tinted. Held, they repeat after 0.4 s, ten a second, and the side is locked until they are let go. *Move box* shifts the
  whole box along the axis looked along most. A side stops at one block and at the world's floor and top.
- **The box can have a shape** (`BuildTools::select(box, columns)`), made with *Polygon* ([below](#polygon)). Every tool reads it with `BuildTools::readBox` and so keeps to it. Out and
  In then move only its top and bottom, *Move box* all of it, and a new corner ends it. The label and the limit are of the box round it.
- **Size:** the label over the box, red with "too big" past `Region::maxCells()`; the tools refuse such a box.
- **The toolbar** is one row where it fits beside the gear. Where it doesn't, it is Copy, Stack, Fill, Clear, *More*, Done, and *More* turns to Cut, Paste, Replace,
  Repaint, Prefabs. `numberOf(action)` is a button's place in the row shown, which is what the number keys press.
- **Repaint** acts at once with the tools' own colour (0 takes the paint off) and covers everything but air, small blocks too. **Fill** is a step
  ([Stack, Replace and Fill](#stack-replace-and-fill)) with their block and colour. A ramp is filled facing the way one built now would. Doors, portals,
  golden cubes, signs and creatures don't fill.
- **The tools' block and colour** (`BuildTools::block()`) are taken from the hand on every entry: the block, and the paint colour if the tool was Paint, else the
  colour a built block would get. The square button under the flag shows them.
  - **It opens the normal picker** (`Hud::openPicker(colours, MODE_SELECT)`); `BuildTools::picking()` is that back mode, so Back, B, Escape and `closePicker()`
    all return to Select mode. While picking, the column shows Build and Paint only, drawn with the tools' block and colour; they switch pickers or close
    the one open, as the button under the flag closes either.
  - A pick changes only the tools' pair: a block comes unpainted, a colour keeps the block. A door, portal, golden cube, sign or command block is refused.
    *Put in slot* and the hotbar are off. A mod block gets its palette id at the first Fill or Replace (`Hud::modBlockId`).
  - **A middle click** takes the block looked at and its colour (`pickFromView`, 64 blocks).
  - The box, the step and the copy wait under the picker. Death, the pause menu, another tool and a closing world end it.
- **Every tool of the hand is off in it:** no mining, building, painting, *Use*, pick block into the hand, hotbar or tool menu. Moving, looking, jumping and flying go on.
The same setting brings the map and its teleport (key M, the pause menu): [ui.md](ui.md) "The map".

| | Touch | Keyboard and mouse | Controller |
|---|---|---|---|
| In and out | the flag under the gear, *Done* | `buildTools` (G) | the tool wheel; the `buildTools` button, unbound |
| Corner | tap | either mouse button | LT or RT |
| Corner here | button | the *Use* key (E) | X |
| Polygon; then a point, Point here, Close | button; tap, button, button or the first point | `toolsPolygon` (P); click, E, `toolsPlace` (Enter) or the first point | LB / RB, then Y; LT or RT, X, Y (the highlight starts on *Close*) |
| Out, In, Move box (Stack: Add, Remove) | buttons | `]` `[` N | D-pad Right, Left, Up |
| The tools' block and colour | the button under the flag; Paint / Build switch | Q and C (the picker keys); middle click picks from the world | LB / RB to the button, Y; LB / RB switch, A picks, B back |
| Undo, Redo | buttons | Z, Y | R3 undoes; LB / RB highlight either, Y presses it |
| Toolbar | buttons | the number keys, from 1 | LB / RB, then Y |
| Paste: lock, then place | tap locks; *Lock* / *Place* above Jump | a click locks; `toolsPlace` (Enter) or the *Use* key | LT or RT locks; X |
| Paste: Rotate, Flip | buttons | R, H | D-pad Up rotates; LB / RB, then Y |
| Stack, Replace, Fill: lock or do | tap locks (Stack); *Lock*, *Stack*, *Replace*, *Fill* above Jump | as Paste | as Paste |

### Polygon
A step (`BuildTools::outlining()`) that taps out a shape seen from above, up to 32 points. The box from before stays until the outline is closed.
- **Points** are blocks tapped or clicked, or *Point here*. *Undo* and *Redo* are of the points while it lasts. *Cancel* gives the outline up, and so does
  anything that ends a step.
- **Closing:** *Close*, or a point on the first one's column again, from 3 points. `Region::footprint` works out the columns: those inside by the even-odd rule and
  every one the outline crosses. The box goes from the lowest point to the highest; an outline that fills its box is a plain box.
- **The size limit** is of the box round the shape, so a long thin diagonal can be "too big". A shape wider than `maxCells()` columns doesn't close.
- **Drawing** (`BuildBox.cpp`): the shape's surface, equal faces merged (`shapeFaces`), is put in a buffer once, one block high, and stretched to the box's height,
  so Out and In build nothing. Each frame makes only the straight lines between the points (`State::outline`, from the box's corner, so moving the box moves
  them). `BuildTools::select` and `reset` drop the buffer.

### Stack, Replace and Fill
Each is a step with its own toolbar, and ends when it has acted or with *Done*.
- **Stack** repeats the box N times in a row, the way you look along most (up and down too), a gap apart. Out and In become *Add* and *Remove* (1 to 64 copies),
  *Gap -* and *Gap +* set the gap (0 to 32), *Skip air* is the paste step's switch. A tap or *Lock* stops the way following the view, then *Stack* writes it as one
  edit; the gap cells are left alone. All copies and gaps together must fit `maxCells()` and the loaded area (`Region::repeat`). The preview shows at most four
  copies' worth of the largest mesh; the outline shows the whole row. Each copy has the box's signs and command blocks.
- **Replace** changes one block and colour (*This*) into another (*With*). *This* starts as the block looked at and *With* as the tools' block; a tap on a block,
  a middle click or a picker's choice sets whichever button is lit. A ramp or corner piece matches all four ways it faces and each keeps its own if *With* is a ramp; a door or portal matches both
  halves (`Region::replace`). Doors and portals can't be *With*; small blocks can't be tapped, but those inside the box are matched.
- **Fill** writes the tools' block in one of four styles (`Region::fill`); a tap on a block, a middle click or a picker's choice changes the block. *Style*
  goes to the next one: **Solid** every cell; **Hollow** the outer layer on all six sides; **Walls** the outer columns, no floor or ceiling; **Ground** the
  highest cell of each column in the box that isn't air or a flower. Hollow and Walls leave the inside as it is, and a box under 3 wide is all wall.
  *Only empty* writes into air alone (water, lava and flowers stay); it is off for Ground. Both keep their state until the building tools are switched off.

### Paste
Copy and Cut go straight on to the paste step (`BuildTools::pasting()`), which has a toolbar of its own; *Paste* on the first toolbar comes back to it.
- **It follows, is locked, is placed.** `follow()` rests the copy against the block looked at, up to 64 blocks off, by the line from the eye: on a floor it
  reaches away from the player, on a wall towards them, centred sideways; with nothing in reach it hangs in front. A tap, *Lock*, Away or Closer stops it
  there. A tap on a locked copy does nothing: a stray one must not place.
- **Rotate** turns the copy a quarter round its middle, **Flip** swaps its left and right as the player sees them. Both change the copy itself.
- **Skip air** starts off: the copy's air is written too, so the result is what was copied. Lit, the world's blocks stay between. **Place again** (on) stays in the step after
  Place, following again; off, Place goes back to the box, as Done does. Both keep their state until the game closes.
- **A copy** is `Region::read` without `EXACT`: half doors at the edge are left out, mod blocks carry their names. Signs and command blocks come along, and the status line
  counts them; the preview doesn't show them. Placed, they replace those on the blocks written over, and the status line says how many the world can't take ([world-and-terrain.md](world-and-terrain.md) "Boxes of blocks"). Cut empties the box in the same frame, as one edit of its own, so moving something takes two undos.
- **Where it does not fit** (out of the loaded area, a world too low) the box is red, Place says why, and the copy stays locked.
- **The preview** (`Classes/BuildGhost`): the faces the outside air reaches, in the horizon's flat colours, equal ones merged into rectangles. Ramps, doors and other shapes
  are drawn as cubes; small blocks cell by cell. It is meshed once per copy, turn or flip (tens of ms at 128³ on a Mac) and freed when the step ends; the
  tiles' colours are read once, and again after an atlas is uploaded again.
  Past 16,384 rectangles there is only the box, with its footprint darker.

### Prefabs
*Prefabs* on the toolbar opens a list over the running world (`Classes/PrefabMenu`, a `ModMenuScreen` of the game's own): *Save the box*, the folder on a
computer, then each `.epfab` file with its size and a picture. The files: [prefab-file-format.md](prefab-file-format.md).
- **Save** asks for a name (*Prefab 1* and on; without text entry it takes that) and before it replaces one. It says when mod blocks become ordinary ones.
- **A tap on one** offers Place, Rename, Delete. *Place* makes it the copy and goes to the paste step, so it turns, flips and undoes as a copy does.
  A prefab with a shape (`Clip::columns`) leaves the world alone outside it, air or not. *Save the box* writes the box's own shape.
- **Pictures** are made one a frame for the rows in view (`BuildGhost::picture`), and go with the list. The folder is looked at again once a second.

- **Adding a tool:** an `Action`, its place in `kSelectBar[]` or `kPasteBar[]`, its name (`BuildButtons.cpp`), and its work in `press()` or, if it edits the world, `update()`; every input and the layout follow from the table.
- **Gates:** `--region-selftest` (the box, Clear, polygons, the paste step, the preview's mesh, prefabs); `--input-selftest`, `--touch-selftest` and `--gamepad-selftest` each run it on their input.

## Player (`Player.cpp`)

### Update pipeline (`preupdate` → `processInput` → `update` → `move` → collisions)
- **`processInput`**: walks the touch slots. Touches on HUD controls were
  already consumed by `Hud::update` (which sets `inuse`). Its steps: `placeJumpBuild`, `previewTouch` (touch-down and drag),
  `tap` (release; then `tapBuild`, `tapCreature` or `smallEdit`), `lookTouch`; every look turns the view through `turn`. Remaining logic:
  - Short tap (not moved, released quickly) in BUILD/MINE/PAINT/BURN mode →
    raycast → `terrain->buildBlock/destroyBlock/paintBlock/burnBlock` (with a
    collision pre-check so you can't build inside yourself: `Player::test` collides
    the candidate block's polyhedron against the player's box). Since MP.4 these sites
    (and jump-and-build, the portal exit's two mines) call
    `MpWorld::intentBuild/Mine/Paint/Burn` instead, which is the same call outside a
    multiplayer session and also sends the changed cells inside one
    ([networking.md](networking.md) "Edits out and in").
  - Drag → camera look: `lookTouch`, for a `movecam` touch (see "Touch look"). Pitch is
    clamped to ±80 in `Player::update`.
  - "Jump and build" assist (`jumpandbuild`) places a block underneath after a jump (dropped if the mode, block or paint changed since the tap)
    when building below your feet. (There is no long-press-repeat for mine/paint —
    a prior version of this doc claimed one; verified against the code during the
    port's PC-controls audit, 2026-07, and no such mechanism exists in stock. The edit
    fires only on `M_RELEASE`, one block per down/up pair. The port adds a real
    hold-to-repeat itself, as a port-side feature — see WORKING/archive/PORT-STATUS-2026-08-13.md.)
  - **Auto-rejump** (hold jump to bhop): `Player::update`'s re-trigger gate is
    `lastjump != TRUE && !jumping` — `lastjump` is assigned from `jumping` at the
    END of the previous frame (`lastjump=jumping`), not from the jump button, so holding jump
    re-fires automatically ~2 frames after landing (`jumping` clears on landing
    collision in `Player::vertc`, then the gate needs one more frame for `lastjump` to catch
    up). This works out of the box on touch and on the port's keyboard controls —
    no separate mechanism was needed. The 2-frame gap costs lateral speed (ground
    friction `×0.9` plus the jump's own `vel.x*=.9` lateral tax apply
    during it), so chained hops decay rather than build. (The old
    "Advanced movement (bhop)" Experiments row was removed in FT.2 (middle-click pick block also refuses bedrock, FT.1).)
  - Creature interactions: tapping a creature in pick mode grabs it
    (`PickupModel`), tap again places (`PlaceModel`); paint mode colors it
    (`ColorModel`); mine mode hits it (`HitModel`); burn sets it on fire.
- **Movement**: `Hud`'s joystick sets `walk_force`/`max_walk_speed`
  (`setSpeed`, ×`SPEED_M 4.5`); physics integrates with `GRAVITY 20`,
  `JUMP_SPEED 6.7`, ice = low-friction sliding (`onIce`), trampolines invert vertical
  velocity, ladders/vines set `climbing` (`CLIMB_SPEED 3`), liquids damp motion and
  set `inLiquid` (with flow push from `getFlowDirection`), autojump option hops
  1-block steps.
- **Collision**: player is a box (`boxbase=2/3` block wide, `boxheight=1.85`);
  `vertc`/`checkCollision` test the surrounding blocks' polyhedra using the
  SAT implementation in `Util.cpp` (`collidePolyhedra` + `minTranDist` minimum
  translation vector). Ramps are walkable because their true sloped polyhedra
  are tested (`onramp`). `blockShape` (`Util.cpp`) is the one answer to "what solid is this type" (ramp, corner piece,
  liquid level, box) for `vertc`, `canFit`, `Player::test`, creature `CheckCollision` and `findWorldCoords`; what to skip stays with each
  caller. A pass of `vertc` collects the deepest overlap (`collideBlock`, `collideHost`), then `stepUp` or `pushOut` moves
  the player and it runs again; the first pass ends with `updateClimbing`. A shut door is a box 0.15 thick on the side it is drawn on (`Terrain::doorBlocks`, read by
  `vertc`, `canFit` and `boxBlocked`); an open one, and any door in a session, is skipped. `checkCollision` (warps only)
  still counts every block, doors included. Autojump never takes a door's top for a step.
- **Damage/health** (`health_option`): lava contact (`takeDamage(.08)/frame`),
  creature hits, TNT; `life` drives the red `flash`; death → `dead`, respawn at home.
- **Portals** (`Player::move`): standing in a portal block sets `inPortal` once and
  calls `Portal::enterPortal`, which finds the *next portal of the same color* and
  returns its position+exit direction; travel is a `warpToPoint` (save+reload) if the
  destination is outside the resident window.
- **`groundPlayer()`** (the landing step every portal/home warp ends in): searches down
  to the first non-colliding spot, then back up while still colliding. The upward search used to
  stop at a literal `y <= 100`; it is `T_HEIGHT + 36` now, which is the same 100 at 64z and the
  difference between landing and being left embedded in rock in a 256-tall world
  (`WORKING/256z-format-backport-plan-2026-08-05.md`, breaker B2).
- **Fly state** (this fork, FM.1; `FLY_MODE`/`FLY_UP`/`FLY_DOWN`/`NOCLIP_MODE`/`FLY_ALLOWED` at the top
  of `Player.cpp`): the state is Off / Fly / Noclip. `FLY_MODE` means "flying" (Fly *or* Noclip), so
  existing readers stay right; `NOCLIP_MODE` marks Noclip (see **Noclip** below). `fly_set_state(0|1|2)` / `fly_cycle_state()` / `fly_get_state()` (declared in
  `Player.h`) own every transition: they clear `FLY_UP/FLY_DOWN`, and a cycle toasts through
  `hud->sb->setStatus` (*Fly ON* / *NOCLIP on* / *Fly OFF*). `fly_cycle_state()` does nothing
  (silently) unless `FLY_ALLOWED`. `Player::reset()` sets Off, so the state is never saved and a
  world load or respawn starts on foot. The Settings › Gameplay row `fly` (default **off**) is
  now **Allow fly** → `eden_set_fly_allowed` (turning it off while flying drops to Off). V calls
  `eden_cycle_fly_mode`, and a controller's double-tap jump `eden_toggle_fly_mode` (Off <-> Fly); Space/Ctrl rise and fall while flying.
  `eden_set_fly_mode(on)` stays the programmatic switch (on = Fly, ignores *Allow fly*; selftests
  use it); also `eden_get_fly_state/set_fly_state/get_fly_allowed`. Off is stock behaviour.
- **Noclip** (FM.2): `Player::update` branches right after `processInput` and the yaw animation:
  `noclipUpdate(etime)` then `postMove(etime)`, and **never calls `move()`**. `postMove` is the
  tail of `update` after `move()` (map-edge wall, sky colour, camera, third-person body, touch
  `etime`), shared by both paths, so a change there reaches noclip too. Ambience is not a step's business: `preupdate` calls
  `updateAmbience` once a frame, after the last step. Because collision
  and every trigger live in `move()`/`vertc()`, noclip skips: push-out, gravity, ladders, swimming
  and flow, ramps/ice, trampoline, lava damage, golden-cube pickup, portal entry, footsteps/landing
  sounds, autojump and the `y<-10` respawn; `hud->underLiquid` stays false (no tint/underwater bed).
  A new trigger added to `vertc`/`move` is skipped by noclip unless added to the branch too.
  - Movement is Srclike: wish = look forward (yaw **and pitch**) × forward input + right ×
    strafe + up × (`FLY_UP` − `FLY_DOWN`). `walk_force` gives only the direction (the keyboard seam
    folds a frame-rate factor into its length; the joystick passes a unit vector); the magnitude is
    `max_walk_speed/(SPEED_M·1.3)` (1 normal, 0.5 walk, 1.3 sprint / full stick), capped so diagonals
    aren't faster. `vel` approaches `wish·NOCLIP_SPEED·FLY_ACCEL_MULT` by `1−e^(−NOCLIP_RATE·t)`:
    frame-rate independent, and the same law is the crisp stop. `FLY_MAX_SPEED` caps |vel| (3D);
    `fly_braking`/`fly_vertical` don't apply. `pos.y` is clamped to `[1, T_HEIGHT+8]`.
  - **Speeds** (`NOCLIP_SPEED` is the Settings row Gameplay › *Noclip speed* since SX.4, 10–100; `NOCLIP_RATE` has none): `NOCLIP_SPEED` 60 b/s (78 sprinting), `NOCLIP_RATE` 10/s.
    Keep `NOCLIP_SPEED·1.3·FLY_ACCEL_MULT` under **100.5 b/s**: `update()` splits a frame while
    `etime·|vel| > 0.1` and clamps `|vel|` to `JUMP_SPEED*15` first. Fly itself cruises at ~97.5 b/s
    with W held at 60 Hz (measured, `--fly-selftest`), i.e. it rides that clamp.
  - `takeDamage` returns at once in noclip (lava, creatures, TNT, command blocks).
  - The player's box (`testbox`) is only written by `vertc`/`test`/`reset`, so in noclip it is left behind:
    creature collision (`Model.cpp`) skips both of its player tests while `fly_get_state()==2`.
  - **Leaving noclip** (`fly_set_state` to anything else, including *Allow fly* turned off) calls
    `Player::unstick()`: while `boxBlocked()` step up 1 block (cap `T_HEIGHT+36`), then zero `vel` and sync `lpos`, only if it moved the player (SRC.0: momentum survives leaving noclip/fly in open air).
    `boxBlocked()` scans only the cells the box overlaps and counts what `vertc` pushes out of (not
    liquids, flowers, open doors, portals, golden cubes, ladders/vines), so an exit under water stays
    under water and one beside a wall doesn't climb it. `unstick()` leaves out shut doors too: `vertc` pushes the player off the panel sideways. Not `groundPlayer()`: its first loop drops
    the player to the floor. `Player::reset()` clears `NOCLIP_MODE` first, so a load/respawn doesn't
    unstick at the old position.
  - Gate: `--fly-selftest` (`port/docs/harness-modes.md`).
- **Crouch** (port addition, `CROUCH_HELD` global + `Player::canFit`): holding crouch (keyboard,
  Ctrl by default, or the HUD button) eases `boxheight` from `1.85` down to `0.925` over 0.25 s
  (`CROUCH_ANIM_TIME`), feet planted, so the player fits through 1-block gaps. Standing back up is
  rate-limited by `canFit()` scanning the slice being added each frame — under a low ceiling the
  animation just freezes at whatever height still fits instead of snapping into the ceiling block
  (the old instant-toggle version could clip the box into terrain and drop the player through the
  world here). For the keyboard and touch it is gated by `CROUCH_ENABLED` (top of `Player.cpp`,
  default **`false`**); a controller's crouch button (`CROUCH_PAD`) always works. `preupdate` reads
  `CROUCH_PAD || (CROUCH_ENABLED && (CROUCH_HELD || hud->m_crouch))`. `Hud.cpp` additionally wraps the crouch button's hit-test *and* its render call
  in `if (CROUCH_ENABLED)` (`extern bool CROUCH_ENABLED`), so the on-screen button is hidden entirely,
  not just non-functional, when disabled. Settings › Gameplay › **Crouch mode** (`crouch`) flips it
  via `eden_set_crouch_enabled` (`Input.cpp`). See
  [port/docs/player-input-camera.md](../port/docs/player-input-camera.md) for the input wiring.

### Rendering
`Player::render` draws nothing of the player in first person; it exists for the held-block
preview. In third
person (H.12) it draws the **fallback** body only when `!PlayerBodyAvailable()` (Creatures off, or no
`GL_OES_matrix_palette`): `drawCube(..., TYPE_CLOUD, -1)`, which is what reaches `Graphics::drawCube`'s
`THIRD_PERSON && TYPE_CLOUD && buildsize==-1` branch scaling a cube to the collision box
(`0.667 × 1.85 × 0.667`). Stock passed `TYPE_GRADIENT`, so its branch never fired; the `buildsize==-1`
marker keeps a cloud-block build preview 1×1×1. Otherwise the body is a Green creature in `Model.cpp`'s
`PLAYER_BODY` slot ([entities-and-creatures.md](entities-and-creatures.md)), posed each frame from
`Player::update` (`!onground && !FLY_MODE` → jump, horizontal speed > 0.5 → walk, else idle; feet at
`pos.y - boxheight/2`, so crouching lowers it) and hidden in first person and while dead.

## Camera (`Camera.cpp`)
Follows the player exactly: `px/py/pz` = player pos + eye height, plus `player_eye_offset`: after `vertc()`
lifts the player onto a small block, the eye catches up over `EYE_STEP_TIME` (0.12 s). Ramps and every other
height change move the eye at once. `update` smooths
nothing (direct copy); `render` applies pitch/yaw rotations then translates by
`-(pos − chunkOffset·16)` and hands the view-projection to `setFrustum` for culling.
`render2` reproduces the matrix for the picking unproject (in absolute coords: no `chunkOffset`,
because `findWorldCoords` walks absolute blocks). `reset()` on world load.

**Third person (H.12).** `int CAMERA_VIEW` (`Globals.h`; 0 first person, 1 behind, 2 front) is the
runtime switch; `THIRD_PERSON` (`Constants.h`) is `(CAMERA_VIEW!=0)` and `Player::update` copies the view
into `cam->mode`. Stock's four `THIRD_PERSON` sites were all broken (eye 6 below the player, a frustum from
the first-person lookAt, a picking camera that was a *different* camera, pitch forced to 0); they are
repaired rather than replaced:
- `Camera::viewPoints(eye, at)` is the single source of the (eye, target) pair. The **pivot** is the
  first-person eye (`px/py/pz`); the view direction is the engine's own non-unit
  `(cosYaw·(1−|sinP|), sinP, sinYaw·(1−|sinP|))`, normalized (`viewDir`). Behind: eye = pivot − d·dist,
  looking at the pivot. Front: eye = pivot + d·dist, looking back. `render()` feeds the pair to the
  frustum **and** the scene (the scene minus `chunkOffset` on x/z), so they cannot disagree.
- Behind, the eye sits **on** the first-person ray, so the screen-centre ray is the first-person ray:
  aim does not move when the view toggles. `render2()` uses `viewPoints()` for mode 1; mode 2 falls
  through to the first-person matrix (the front camera looks back at the player, so taps and the
  crosshair aim along the player's own look).
- Chunk face culling and the transparent back-to-front sort use the same eye (`g_cullEye`, set once per frame in `Terrain::render`; Q.1 F19, `docs/rendering.md`). Before, they used the pivot, so a strip of camera-facing faces could be culled when eye and pivot were on opposite sides of a chunk plane.
- **Pick origin** (`findWorldCoords`, `Util.cpp`): in mode 1 the ray origin slides forward to the pivot
  (`skip = dot(pivot − wp1, dir)`), so reach stays 15 blocks from the player's eye and blocks between the
  camera and the player can neither be picked nor block the ray.
- **Pull-in** (`Camera::updateThirdPerson`, called from `Player::update` after the camera fields are
  written, so it sees this frame's position): marches from
  the pivot toward the eye in 0.25 steps up to 4.0 (`CAM_TP_DIST`, stock's `n=4.0f`); the first block that
  is not air or shallow liquid (`Player.cpp`'s preview test; `-1` counts as passable) caps `dist` at
  `max(t − 0.3, 0.6)`. Shrinks instantly, grows back at 8 blocks/s. The body is not drawn while
  `dist < 1`.
- Underwater tint and the ambience beds stay **player**-based, so in third person the screen can show the
  camera above water while the tint says under.
- Gate: `--camera-selftest` (`port/docs/harness-modes.md`).

## Touch look (`Classes/TouchLook`, Stage L, 2026-10-23)
**MODIFIED FROM STOCK.** Stock's `movecam` branch turned by the *last* event's int `pmx − mx` at
0.8°/engine point after a 15-engine-point dead zone (`cDist`) re-tested every frame. Measured on an
Air 2 (L.0, `WORKING/touch-camera-plan-2026-10-17.md`): 6.5% of a medium drag lost when two moves land
in one frame (D1), 37% zero-turn frames on slow drags (D2), speed varying with aspect and UI scale (D3),
a ~27 iOS pt dead zone (D4), and a drag sweeping back past its start stopping there (D5). Now:
- **Every event counts**: `Input.cpp` adds each move's float delta to `ldx/ldy`; `touchlook_step`
  consumes it.
- **Degrees per window point** (an iOS pt): `TOUCH_PT_SCALE` (window pt per engine pt) is written by
  `DisplayProfile.cpp` on every display apply, with `TOUCH_LOOK_DEG_PER_PT` 0.5 on a tablet and
  0.65 on a phone (window short side < 500 pt). `TOUCH_LOOK_SENS_X/Y` multiply it (1; the Settings › Controls sliders `touch_look_speed` / `touch_look_speed_y`).
- **One slop for tap and look**, `TOUCH_SLOP_PT` = 12 window pt, Chebyshev from `ffx/ffy`. Inside it
  `ldx/ldy` are discarded (no jump on crossing; only the travel past the edge turns). Crossing it
  clears `placeBlock` (no tap) and **latches** `looklatched` until release.
- **Smoothing**: a One-Euro filter on the finger's *position* in window points (`TOUCH_LOOK_SMOOTH`,
  0 = bypass = raw exactly, default 0.2; min cutoff 30 Hz → 1 Hz as it goes 0 → 1, beta 0.05).
  Filtering position conserves the total; a latched look steps every frame, events or not, so it
  settles when the finger stops, and the release (`touchlook_end`, in the `M_RELEASE` loop, which runs
  *before* the look loop) consumes that frame's motion and flushes the remainder. Stock dropped the
  release frame's motion.
- **Glide** (`TOUCH_LOOK_GLIDE`, a float half-life in seconds, Settings › Controls slider 0–0.6,
  default 0 = off): on release the speed estimate keeps turning the
  camera, halving every `TOUCH_LOOK_GLIDE` s, stopping under max(3°/s, 5% of start); a touch-down or turning it off
  stops it.
- L.7: the `num > 1` rule clears `movecam` only on touches not yet `looklatched`; before, a tap
  landing on a second finger permanently killed the dragging finger's look (`--look-mutate=clearlatch`).
- Unchanged: `inuse`, `movecam`, the `num > 1` rule (a second not-yet-looking world finger gives up the camera), invert
  (`invertcam` negates both axes as before), the pitch clamp, mouse and gamepad look.
- Gate: `--look-selftest` steps 0–9 plus `--look-mutate=` legs (`port/docs/harness-modes.md`). `TOUCH_LOOK_MUTATE`
  bits are test-only hooks in `Input.cpp`/`Player.cpp`/`TouchLook.cpp`; 0 in every real run.

## Common pitfalls
- The same touch can be claimed by HUD, camera-look, and block-edit logic; the
  `inuse`/`movecam` flags are the fragile arbitration — test on device with
  multi-touch when changing anything here.
- `findWorldCoords` mutates GL matrix state (loads identity into MODELVIEW) — call it
  only outside the render passes.
- Physics is frame-rate-dependent in places despite `etime` (forces tuned at 60 fps;
  the 1/20 s clamp in `World::update` is the guard; the native loop also clamps to 0.1 s before
  calling it). That clamp guards only the *slow*
  side. **The fast side has no guard, and walking dies there** (measured 2026-09-25, N.4.7):
  ground friction is per-tick (`vel.x/z *= .90`) while acceleration is `etime`-scaled, so
  steady walk speed is ≈ `9 · 35 · etime` under the `max_walk_speed` clamp. On flat stone
  with the stick at full forward that came to 3.6 u/s at 60 ticks/s, 2.6 at 120 and 1.7 at 240.
  At ~540 ticks/s it was **exactly 0**: positions near the map centre are float32 at ≈ 65536,
  where one ULP is 1/128 block, and a sub-half-ULP `pos += vel*etime` rounds to no movement
  (`vel` stays non-zero, so nothing looks stuck). Fly mode (`*= .995`, ×10 speed) clears the
  ULP, which is why "fly works, walking doesn't" means *tick rate*, not touch delivery or
  `onground` (that read 120/120 throughout). A host must feed the engine **one tick per
  displayed frame**. Native's loop paces to its fps cap (`port/src/harness/`, interactive
  loop) instead of running update-without-draw (the retired web build got that free from rAF).
  The touch joystick's `setSpeed` is not frame-rate-normalised on native (the keyboard path is).
- `Player::test` uses `hud->blocktype` implicitly — it tests the *candidate* block
  shape, not a generic cube.

## Default-seed edge clamp (X.6)
`Player::update` pins default-seed (`LEVEL_SEED==DEFAULT_LEVEL_SEED`) players to the bundled square, blocks
`[4096*CHUNK_SIZE-GSIZE/2, +GSIZE]` on x and z. It is skipped when `FileManager::worldUnbounded` (world data outside
that square, set at load; see save-load.md). Fresh worlds are unchanged (checksum modes depend on the clamp).
Beyond the map unsaved columns are void; walking off falls to the respawn.
H.4: a Classic world made with Size "2880 square" (`classic.size == 1`) gets the same clamp, and its
generator leaves columns outside the square void, so it ends where the bundled map does.

## Safe vs. risky to modify
- **Safe:** speed/jump/gravity constants, fly mode, damage values, adding new
  HUD-mode actions in `processInput`'s mode switch.
- **Caution:** the touch-arbitration flags, collision epsilon handling
  (`minTranDist` thresholds), portal warp flow (it re-enters save/load).
