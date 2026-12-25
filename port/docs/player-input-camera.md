# Player, Input & Camera (Port Layer)

> First written for the web build (retired 2026-10-13). Its browser input layer (Pointer Lock, the
> `eden-st.html` click/relock fixes, `PointerEvent` profile detection, the DOM hotbar and crosshair)
> is at tag `web-port-final` ([web-port-archive](../../docs/web-port-archive.md)).

Read [`../../docs/player-input-camera.md`](../../docs/player-input-camera.md) first —
`Input.cpp`'s touch-slot model, `findWorldCoords`'s raycast, and `Player.cpp`'s
physics/collision are the engine's. This file covers the input layer the port adds on top.

## Desktop and touch input (`port/src/seam/Input_native.cpp` → `port/src/seam/Input.cpp`)
SDL events are translated in `Input_native.cpp` and reach the engine through the shared C accessors
in `Input.cpp` — `eden_input_pointer_event` (synthetic touches into the `Input` singleton),
`eden_set_move_input`, `eden_apply_look_delta`, `eden_click_begin/end`, the hotbar and picker calls.
Keys are looked up in the keybind model (`kKeybinds[]`, [ui.md](ui.md)); defaults: WASD, Q block picker, C colour picker, Shift sprint,
mouse-look under SDL relative mouse mode (`SDL_SetWindowRelativeMouseMode`, captured while playing
and released whenever `eden_ui_wants_cursor()`), left click mines, right click builds, middle click
eyedrops (below), wheel + digits 1–9 for the hotbar slots, Space jump, Ctrl crouch (held; a no-op
unless the "Crouch mode" setting turned on `CROUCH_ENABLED`), F fly, B block preview, `[` `]` picker
pages, Escape menu/back. A held click repeats the edit every 200 ms (the hold-to-act pulse). Touch:
`SDL_EVENT_FINGER_*` become touches directly; the touch profile shows the on-screen joystick and
buttons.

**Hotbar (strip: UX.8-4, `../../docs/ui.md` "Hotbar strip"; taps UX.8-5).** The 9 slots are the engine's since UX.8-3 (`Classes/Hotbar`,
`../../docs/ui.md` "Hotbar model": block / painted block / colour, per world in `Worlds/<id>/hotbar.json`); the
seam keeps only the wrappers `eden_hotbar_scroll`, `eden_get_hotbar_index`,
`eden_get_hotbar_slot_type` (`eden_set_hotbar_slot_type`, `kHotbarBlocks[]` and `eden_ui_tick`'s picker edge
detector are gone). `Hud::renderHotbar` draws the strip (Settings › Gameplay › Hotbar; `eden_get_hotbar_shown`).
UX.8-5: the number keys call `eden_hotbar_key(n)` (Input.cpp: with a picker open and the pointer over a cell it assigns that
cell to slot n, else `Hud::hotbarActivate`: select, or re-select/empty opens the targeted picker); a right-click on the
strip with the cursor free is `eden_hotbar_right_click` (Input_native.cpp, before the pointer event). Taps and drags are
`Hud::update`'s own (touch claim `usage_hb`); `hudTapButtonRect` ids 11-19 are the cells, 20/21 the chevrons.

## The Y-axis coordinate gotcha
`eden_input_pointer_event(phase, id, x, y)` takes **top-left-origin, Y-down**
coordinates (the UIKit `-locationInView:` convention `Input.cpp` expects) — but
`Input.cpp` flips Y (`scr_height - point.y`) before storing it, so a `Menu.cpp`
`Button` rect's Y range ends up **bottom-left-origin, Y-up**. To synthesize a tap
inside a rect at flipped-space `[y0, y0+h]`, send raw
`y = SCREEN_HEIGHT - (y0 + h/2)` — do not pre-divide by `SCALE_WIDTH`/`SCALE_HEIGHT`
before sending; the engine does that scaling itself.

## Native: a text field takes the keyboard mid-hold (`port/src/seam/Input_native.cpp`, D.4b)

**A press that opens a GL text prompt must not leave anything held behind.** The SIGN tool opens
its prompt from a right-click; the prompt frees the cursor (`eden_ui_wants_cursor()` is 1 under a
`GLDialog`), so the button's release arrived in cursor mode and went to the menu pointer path, and
the hold-to-act pulse (`g_hold`) never ended: every 200 ms it built again and the prompt re-opened
(the user on the Mac, 2026-10-10 — the only way out was F, and then the fire tool repeated). The
field also swallowed key-ups, so a key held at that moment kept walking the player after the prompt
closed. Fixed three ways: `eden_text_input_start` calls `release_held_input()` (ends the pulse,
clears every `g_down`, drops the jump touch); `MOUSE_BUTTON_UP` ends a matching hold whatever the
capture state; `KEY_UP` is no longer filtered while a field is up (releasing a key that isn't down
is a no-op). And in the engine both picker tools ignore a tap while a dialog is up. Gate:
`--signs-selftest`'s two right-click legs, with **the button held 6 frames past the prompt** — a
release in the very frame the prompt opened is processed before capture drops and hides the bug,
which is exactly how the first draft of the gate passed with the bug put back.

## Native touch: SDL's second copy of every finger (`port/src/seam/Input_native.cpp`)

**`SDL_HINT_TOUCH_MOUSE_EVENTS` defaults to `"1"` on every SDL platform, so on a touchscreen every
finger also arrives as a mouse** — `MOUSE_MOTION`/`BUTTON_DOWN`/`BUTTON_UP` with
`which == SDL_TOUCH_MOUSEID`. The translator forwards fingers to `eden_input_pointer_event()` *and*
forwarded that second copy to the desktop mouse path, which while playing (`g_relativeMouse`) is
mouse-look and the hold-to-mine slot. On a real iPad that read as three separate bugs
(2026-09-06 device pass, STATUS §2.0.12):

- **one tap broke a block in two places at once** — the finger path edited where the finger landed,
  the mouse path's hold-to-act edited at the crosshair;
- **the joystick was "broken"** — dragging the on-screen stick fed `eden_apply_look_delta`, so the
  camera swung while you were trying to walk (one 200×120 synthetic delta moves yaw 160° and pins
  pitch at its −80 limit);
- **and pushing forward "nudged a step at a time" rather than walking** is what that looks like from
  the player's side, because the forward vector is re-aimed every frame the finger moves.

The fix is a `which`-field guard on all four mouse cases plus the reverse guard on fingers
(`SDL_MOUSE_TOUCHID`), and the hints turned off in `eden_native_input_init`. **The guards are the
fix and the hints are politeness** — a hint is a request.

*Two things worth keeping from how this was found.* The gate that was supposed to cover touch
(`--touch-selftest`) passed on all four platforms throughout, because `SDL_PushEvent` synthesises
nothing: a test that pushes its own events can never see what the platform adds to real ones. And
the first version of the new assertions *also* passed with the fix removed — they ran with the
in-game menu open, where `g_relativeMouse` is false and the mouse path is switched off anyway. A
gate has to be run once with the bug put back.

## Touch-look trace (`--look-trace`) and the touch-look globals (Stage L)
`--look-trace` (a plain arg, not `EDEN_DIAGNOSTICS`, so it works in the CI ipa via `eden-args.txt`) makes
`Input.cpp` sum, per touch and per frame, every event's **float** delta, and compare it with what
`Classes/TouchLook` consumed (`touchlook_stats`). The frame closes in `eden_look_trace_frame()`, which the
host loop calls after `pump_events()` and before `drawFrame`, so what a frame's events turned is read one
call later. One call after the release is consumed, one line goes to stderr (`emod-last-run.log` on iOS):

`look.trace id= cam= dur= events= frames= multi=% maxev= slop_frames= slop_pt= look_frames= raw_pt= applied_pt= lost=% err=% zero=% (n/m) dt_p50= dt_p99= win_per_pt= pt_scale= slop_win= deg_per_pt= smooth= glide=`

All sums are per axis (|dx|+|dy|, engine points), so an axis-alternating step is not measured as a
diagonal (L.0's negative "lost" was that). `cam=0` means the HUD claimed the touch. `slop_pt` = motion the
slop discarded on purpose; `applied_pt` = what the look consumed; `lost` = raw − applied − slop (≈ 0 now;
0 for a touch that never looked); `err` = per-frame mismatch on look frames (excluding the slop-crossing
frame); `zero` = look frames with motion that turned nothing. `win_per_pt` is Input_native's own
letterbox measure (finger events only), `pt_scale` the engine's `TOUCH_PT_SCALE`.

**Who writes the `TOUCH_*` globals** (`Classes/TouchLook.h`): `DisplayProfile.cpp`'s
`eden_display_apply()` writes `TOUCH_PT_SCALE` (= `eden_display_window_pt_per_point()`) and the phone/tablet
`TOUCH_LOOK_DEG_PER_PT` on *every* apply, before its no-change early return (the box can move without the
point space changing). Headless with no viewport, the scale is 1. The sensitivity, smoothing and glide
globals are written by the `touch_look_*` Settings rows (glide: a half-life slider, 0 = off).

Gate: `--look-selftest` (`port/docs/harness-modes.md`): steps 0–9 of the plan, and nine `--look-mutate=` legs that
must each fail it (linux/windows CI). Plan: `WORKING/touch-camera-plan-2026-10-17.md`.

## Input-mode detection
Touch vs. keyboard+mouse is `eden_effective_input_is_touch()` (`Settings.cpp`): the `input_mode`
setting (hidden on native) or the detected flag, which native sets **once at boot** — touch on iOS,
desktop elsewhere unless `--touch-profile` (`eden_set_detected_touch` in `main()`). It is not
re-detected from real input on native (the web build switched on `PointerEvent.pointerType`). The
profile drives the layout ([ui.md](ui.md) "The point space"); gates: `--touch-selftest
--touch-profile`, `--display-selftest`.

The first time a pad is in use in play, `gamepad_tick()` shows the controls card (`docs/ui.md` "Controls card"); the press that got there does nothing else.

## Input in use
`eden_active_input()` (`src/seam/ActiveInput.h`, set in `Input_native.cpp`) is what the player is using *now*: keyboard and mouse, touch, or a pad. It is separate from the profile above, which decides sizes and stays put. Before any input, and after the pad in use is lost or turned off, it is what the profile suggests.
- **What switches it:** a key (not while a text field has focus: system on-screen keyboards send key events), a mouse button or wheel, 8 px of mouse travel without a 250 ms pause (ignored for 200 ms after mouse capture changes, which warps the cursor), a finger down, a pad button, or a pad stick or trigger *leaving* rest. A stick that rests outside its deadzone therefore takes over once, not every frame. A finger on the glass keeps touch in use, so the on-screen stick always sees its release.
- **While a pad is in use:** `GLW::Focus` is live on every profile and its ring shows as soon as a screen opens; the mouse cursor and hover tints are off; on the touch profile the stick, jump and crouch buttons are not drawn and `Joystick::update` does not run (`eden_touch_controls_shown()`).
- **Crosshair and hotbar** default to off on the touch profile, but show with a pad unless the player turned them off. The profile's default is stored like a choice, so a player's own Off is kept apart (`crosshair_off_chosen`, `hotbar_off_chosen`); `eden_settings_get()` answers the value in use, so the Settings row agrees with the screen.
- **Losing the pad in use** with no other to take over opens the pause menu with "Controller disconnected" (closing a picker first, waiting out a world load). Losing an idle pad does nothing.
- `--pad-in-use` starts any run as if a pad was used last: `--shot` and `--fit-selftest` with the pad's look.

## Gamepad
The web build's `eden-gamepad.js` translator (browser Gamepad API → the keybind action vocabulary) is retired. Native gamepad input is `port/src/seam/Input_native.cpp` (SDL3), gated by `--gamepad-selftest`. Which button does what is the `eden_padbind_*` table ([docs/ui.md](../../docs/ui.md) "Controller buttons"); the default layout is listed in `../../native/README.md`.

`gamepad_tick()` reads every button and both triggers into one array by code, and works in press edges:
- **Look** goes through `eden_turn_view()`, with the controller's own X and Y speed and *Invert look* (up and down only). The mouse's sensitivity and invert are inside `eden_apply_look_delta()` and don't reach it. `gamepad_split_v1` marks the one-time copy of the shared values into the new rows.
- **Triggers** act past *Trigger point* and let go 0.1 below it.
- **Jump** pressed twice within 350 ms starts or stops flying, when *Allow fly* is on. It belongs to the action, not to A.
- **Sprint** is latched by a press while the left stick is pushed, until the stick is let go.
- **Tool wheel** opens on the press of its button; let go within 0.2 s it stays open, held longer the release takes the aim. While it is open it has the right stick, A, B and the hand ([docs/ui.md](../../docs/ui.md) "Button pictures and the hint bar").
- **Select mode** has a table of its own (`kPadTools`, `kPadNudges`): X, Y, R3, LB / RB and the D-pad but for Down change jobs ([docs/player-input-camera.md](../../docs/player-input-camera.md) "Select mode").
- **Vibration** is one call, `eden_pad_rumble(what, amount)` (`ActiveInput.h`): a block mined (`Player`), damage (`Player::takeDamage`) and a TNT blast, by distance squared out to where it is heard (`TerrainOps.cpp`). It decides everything: nothing without a pad in use, with *Vibration* Off, in a menu, picker or the Console, or while the app isn't running frames (`App::stopAnimation`). A weaker one never cuts a stronger one short. `gamepad_drop_holds()` stops it, so menus, a lost pad and *Use controller* off do.
- **Aim slowdown** (`pad_aim_speed()`): when the crosshair reaches another block or creature within reach while the stick is turning, the turn drops to 60% and is back to full speed 150 ms later. It fades out from half tilt to full tilt, so turning around is not slowed, and it only scales the stick's own turn. A small-block cell doesn't count as a target of its own. The mouse and touch never reach it.
- **Typing:** `eden_screen_keyboard()` says whether the system raises a keyboard for a text field: always on iOS; on Linux with Steam's (X11, when Steam sets `SDL_ENABLE_STEAM_SCREEN_KEYBOARD`) or on Wayland with no keyboard attached; never on a Mac or Windows. `SDL_HINT_ENABLE_SCREEN_KEYBOARD` is not set because it changes nothing there: SDL 3.4.12 has a Windows keyboard only in its Xbox (GDK) build, and iOS ignores it. Windows' own `IInputPane2::TryShow` returned false on Windows 11 22H2 with a keyboard attached (a VM without the touch keyboard's host running; not tried on a handheld).
- **Crouch** works on foot only (flying, B is *Fly down*). With *Toggle crouch* a press latches it; menus keep the latch, flying, a world load or another input taking over ends it.

Three rules keep the pad from fighting the other inputs:
- **Menus and pickers** (`eden_ui_wants_cursor()` or `eden_hud_in_menu()`): no button posts a HUD tap, because the HUD's rects are under whatever is on screen. The D-pad, left stick, A, LB / RB and right stick drive the highlight ([docs/ui.md](../../docs/ui.md) "Keyboard focus and hover"); in a picker LB / RB switch between blocks and colours, LT / RT turn the page and X puts the highlighted cell in a hotbar slot; elsewhere X is the action the screen named for the hint bar. A direction still held from play moves nothing until it is let go. B, Start and Back send a focused text field its cancel, else `eden_menu_back()`, else close the pause menu or the picker; Y closes a picker too. While the Controller page waits for a button, the next press goes there and nowhere else.
- **Held actions** live in `g_padHolds[]`, apart from the keyboard's `g_down[]`, and `held()` combines the two. Opening a menu, unplugging or turning *Use controller* off drops the pad's.
- **The on-screen stick** (`Joystick::update`) runs after the pad's tick and zeroes the speed when no finger is on it, so it skips that while `eden_pad_stick_moving()`. `Classes/Gamepad.cpp` (2010 iOS MFi plumbing) is still untouched.

## Frame-rate-dependent movement
`Player::setSpeed` reads `walk_dir`'s MAGNITUDE as the target velocity, so a unit-length direction means a player who does not move. `eden_movement_scale_walk_dir()` (`src/seam/Movement.cpp`: frame-rate factor (always on) × `walk_speed`) is the one implementation; `eden_set_move_input` (`Input.cpp`) applies it on the keyboard/gamepad path. (The web build also `--wrap`ped `Player::setSpeed`/`preupdate` for the touch path and the opt-in bunny-hop; those wraps were removed in W.1.)

## FOV
`Classes/Graphics.cpp` passes `eden_fov_degrees` (the FOV setting; 80 when unset) to `gluPerspective`. Picking follows for free, because `Util.cpp`'s unproject reads the resulting projection matrix back rather than assuming 80°.

## Crouch touch button
A second HUD button next to Jump (`Hud.h`/`.mm`: `rcrouchrender`/`rcrouchhit`/`m_crouch`) drives
crouch on touch, following the same touch-derivation pattern as `m_jump` — never written directly,
re-derived from live touches inside `rcrouchhit` every frame, same as the rule above. Since 2026-10-27 it
draws its own art (`ART_CROUCH` = crouch_pressed.png idle, `ART_CROUCH_ACTIVE` = crouch_depressed.png held,
after stock's jump.png / jump_depressed.png naming). Before that it reused the
Jump icon texture mirrored top-to-bottom (`Texture2D::drawButton`/`drawText`'s `flipX` param, still there —
edited in **both** `Classes/Texture2D.mm` and this port's seam replacement,
`src/seam/Texture2D.cpp`, since Texture2D is fully seam-excluded here; missing either half is a
link-time undefined-symbol error, not a silent bug). `Player::preupdate` wants crouch when
`CROUCH_PAD (a controller) || (CROUCH_ENABLED && (CROUCH_HELD (keyboard) || hud->m_crouch (this button)))` — the
sources are still ORed at the read site rather than having the button write `CROUCH_HELD`, so they
can't stomp each other. `CROUCH_ENABLED` gates the keyboard and touch ones only.

Crouch from the keyboard and touch is **off by default** (`CROUCH_ENABLED=false`, top of `Classes/Player.cpp`) and is a port-exposed
settings toggle (as fly mode now is too): the "Crouch mode" row in the
"Experiments" settings tab (see [ui.md](ui.md)) calls `eden_set_crouch_enabled()`
(`src/seam/Input.cpp`, mirroring `eden_set_fly_mode`/`eden_get_fly_mode`), which is wired through
its `kBindings[]` entry in `src/seam/Settings.cpp`. When it's off, `Hud.cpp` also hides the crouch
button entirely — its hit-test loop and its render/draw call are both wrapped in
`if (CROUCH_ENABLED)` (`extern bool CROUCH_ENABLED`) — so there's no dead button sitting on screen,
matching how `FLY_MODE` hides its own up/down affordances when off.

Fly state seam (FM.1, `Input.cpp`): `eden_cycle_fly_mode` (V), `eden_toggle_fly_mode` (a controller's double-tap jump), `eden_get/set_fly_state`
(0 Off, 1 Fly, 2 Noclip), `eden_set/get_fly_allowed` (the *Allow fly* row); `eden_set/get_fly_mode`
keep their programmatic contract (on = Fly, ignores *Allow fly*).

## Camera view (H.12)
Experiments › *Camera view* (`camera_view`, `KIND_ENUM` 0–2) applies through its `kBindings[]` entry →
`eden_set_camera_view()` (`src/seam/Input.cpp`, beside `eden_set_fly_mode`), which writes the engine's
`CAMERA_VIEW`. The **F5** `cameraView` keybind (resolved as `g_miCameraView` in
`port/src/seam/Input_native.cpp`'s one-shot chain) calls `eden_cycle_camera_view()` (`Settings.cpp`),
which advances `(v+1)%3` **through `eden_settings_set`** — deliberately not fly mode's pattern, whose key
writes the global and lets the Settings row drift. A new mode-style key should write through its setting
the same way. Gate: `--camera-selftest`.
- **Fly tuning (Settings › Gameplay, moved out of Experiments with *Fly mode*).** Four sliders under `fly`
  (`fly_accel`, `fly_max_speed`, `fly_braking`, `fly_vertical`) set the `FLY_ACCEL_MULT`/`FLY_MAX_SPEED`/
  `FLY_BRAKING`/`FLY_VERTICAL_MULT` globals in `Classes/Player.cpp`. Defaults (1, 0 = unlimited, 0, 1) reproduce the
  stock feel bit-for-bit; braking >0 blends the per-frame drag from .995 toward .80 (made frame-rate independent only then).

## Middle-click eyedropper (`eden_pick_block_at_crosshair`, `src/seam/Input.cpp`)
Middle-click raycasts the crosshair block and puts its type and paint colour in the hand
(`Terrain::getLand`), then `Hud::noteHand()` smart-replaces it into the hotbar (UX.8-3: the slot that
already holds it, else the first empty one, else the selected one; mod blocks by name). **Fixed 2026-07-31:** it read type only and dropped the
block's paint color, unlike the real 35-cell picker (`Hud.cpp`) which always sets
`hud->block_paintcolor` alongside `blocktype`. Now also reads `Terrain::getColor(x,z,y)`
and assigns it to `hud->block_paintcolor`, so eyedropping a painted block carries the
color into the next placement.

## Port-invented input
The 9-slot hotbar, the middle-click eyedropper, hold-to-act repeat, fly/crouch keys and the
gamepad mapping are port inventions — the original engine has only the scrolling 35-cell picker and
touch controls.
