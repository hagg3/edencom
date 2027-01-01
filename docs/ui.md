# UI Architecture

## Purpose
Every pixel of UI (HUD, menus, world browser, dialogs) is drawn by the game itself, through the renderer. Text is
rasterised string by string into textures (`Texture2D`'s string constructors) and cached. The one thing the platform
draws is the on-screen keyboard. The look and its rules: [design-system.md](../port/docs/design-system.md).

## Building blocks
- `Texture2D` (`port/src/seam/Texture2D.cpp`): Apple's classic texture class with string rendering and draw helpers. UI
  text is one texture per line, rebuilt only when the string, its width or the density changes.
- `Button` (the plain struct behind `inbox2`/`inbox3` in `Util.cpp`): the HUD's rectangle + pressed state. The menus'
  button is `GLW::Button`.
- `statusbar` (`Classes/statusbar.cpp`): the status line, `setStatus(text, seconds)` / `clear()`; `seconds >= 1000` never
  expires, so the engine's `999` messages do, after ~16 min. Hud's bar calls `useToast()` and draws as **`GLW::Toast`**: a
  dark 85 % box with a 2u grey keyline, white Jersey 10 text, shrink-wrapped and centred `du(16)` above the bottom edge
  (`Toast::setLift` raises it over the hotbar), 0.2 s fade in and out. So `hud->sb->setStatus()` is the call a new in-game
  message makes. Menu's bar only holds its message: the screen draws `current()`. `--shot`'s `hud-status` is the
  artefact; `--ui-selftest` covers the lifetime rules.
- **Warp cover.** `Hud::awarpHome` arms `delayedtimer=2`/`delayedaction=6`; while it counts down (two frames before the
  synchronous `warpToHome`) `Hud::render` draws an 80 % black overlay (the same quad as `fade_out`) and redraws the
  status bar on top, so the 220-330 ms freeze reads as "Saving and warping home..". Death warps fade to black via `fade_out`.
- `showAlert*` (delete world, warp home, world type and height, ...): `port/src/seam/AlertDialogs_native.cpp`, over `GLDialog`.
- `Joystick` (`Classes/Joystick.cpp`): the virtual analog stick, owned by Hud.
- **The 2D brackets.** `Graphics::beginHud/endHud` and `prepareMenu/endMenu` set up the orthographic pass on
  `R::begin2D`/`R::end2D`; a full-screen kit screen opens with `GLW::begin2D()`/`end2D()` (point-space ortho, depth off,
  alpha blend). They and every other 2D site set the **pen** (`Pen::` in `Graphics.h`: colour, blend, depth, cull, texture),
  which `Texture2D` quads and `Pen::strip` draw with; `GLW::fill` and `Graphics::fillRect` state their own. A new 2D site
  either sets the pen before a `Texture2D` draw or states its own `R::State` on an `R::draw2D`; no UI file calls GL
  (`port/tools/gl-call-gate.py`). **Never nest `GLW::begin2D/end2D` inside `Graphics::beginHud`:** it leaves blend off and
  depth on, so everything the HUD draws after it loses alpha. Inside the HUD set the pen like `Hud::renderMenuScreen`
  (`Pen::blend(true)`, `Pen::blendFunc(R::B_ALPHA)`). `ChatFeed` pushes the ortho with `R::begin2D` and pops only the
  matrices for the same reason.
- `Graphics::fillScreen`: a full-screen `fillRect`: the liquid, damage-flash and fade overlays.

## The widget kit (`Classes/GLWidgets*.{h,cpp}`)

`GLW::` is the design system as code. The caller works in **point space with y up**; the kit applies the `SCALE_*`
corrections itself. A new control goes here, not in a screen. `--shot`'s `kit` and `kit-parts` pages draw every part in
every state.

- **Drawing:** the palette (`kWindowFace`, `kPanelLine`, ...), `bevel()` with `BEVEL_RAISED`/`SUNKEN`/`PRESSED` and the two
  surfaces `WINDOW`/`CONTENT`, `icon(id, rect, colour)` (a cell of the Lucide atlas `media/ui/ui_icons.png`, ids in the
  generated `Classes/UIIcons.h`, white art tinted at draw time; ids from `UIICON_PACK_BASE` (64) are the world's pack icons,
  a 512x256 texture `setPackIcons` gets from `ContentPack::loadMods`). The atlas must load **with mips**: its mipmap filter
  over a texture without a chain draws every icon as a black square. `--rejoin-selftest` checks it.
- **`Label`:** one or more lines in a style, wrapped by measuring each line at the size it is drawn; `setClip(w)` ends a
  one-line label in "..." instead. **`Button`:** a label, an icon or both; `setTone()`, `setEnabled()` (solid chrome, grey
  label, no hit), `sizeToFit()` (shrink-wrapped; `setMaxWidth`, `fitWidth()` for right-aligning), `setHitRect()`.
  **Fit rule** (`Button::rebuildLabel`): a large label wider than its room steps down to the small style; past that a
  shrink-wrapped button ends in "..." and a fixed one wraps. Dialog buttons side by side step down together. `setRect()`
  re-wraps only on a width change, because screens lay out every frame.
- **`Toggle`** (the stock on/off art at 85x25 pt; muted = washed toward white, still opaque), **`Slider`** (SUNKEN track, amber
  fill, 14x20 pt thumb; `beginDrag/dragTo/endDrag` report only snapped changes; `setNotches` marks each step),
  **`TextField`** (below), **`TabRail`** (a segmented control: equal RAISED tiles 2 pt apart in a 1 pt frame, the selected one
  PRESSED; at most `GLW_MAX_TABS` = 8), **`IconRail`** (44 pt icon tiles in a 50 pt rail; it scrolls when they overflow, and
  the tile cut off at its end says so), `progressBar()` (a negative fraction is an indeterminate block), `badge()` (BETA,
  EXP, MOD), `radio()`, `arrowTile()`, `categoryHeader()`, `titlebarFace()`.
- **Lists:** `ListRow` (one selectable line, `setDetail` for a right-aligned date), `TwoLineRow` (title over a wrapping
  hint, with a control column), `ScrollView` (*Lists and scrolling* below) and **`RowList`**, the data-driven list the form
  screens are made of.

### Menu sizes are OS points
Menus only; the HUD, toasts and chat keep `u()`/`du()`.

- `osPt(n)` is n OS points in engine points, times the desktop *UI scale* (`eden_display_menu_scale()`: the setting over
  125 %, capped so the window still holds a 568x320 menu; 1 on touch), so a control is the same physical size on every
  device and in every window size. `keyline(n)` is that rounded to whole device pixels, for borders and shadows.
- `tok(Tok)` is a control's drawn size: `TOK_BAR` 35, `TOK_BAR_BTN`/`TOK_BTN`/`TOK_FIELD` 24, `TOK_BTN_L` 40, `TOK_ROW` 30 with
  a mouse and 36 on touch (one- and two-line rows alike), gutter/margin/inset 6.
- Text is set by style, never by number: `Label::set(text, Txt, align, maxW)`, where a `Txt` carries face and size: `TXT_BTN`
  SemiBold 12 em, `TXT_BTN_L` SemiBold 18, `TXT_BODY` Rubik 12, `TXT_DIALOG` Rubik 16, `TXT_ROW`/`TXT_BADGE` Jersey at 1 pt per
  font pixel, `TXT_TITLE` Jersey at 1.5. (`Label`'s unit is ascender to descender: 1.185 em in Rubik, 20 font pixels in
  Jersey.) The float-size overload, `textPt()` and `Button::setHudLabel` are for the HUD.
- **Hit boxes are 44 OS pt on touch** (`touchFloor()`, 0 with a mouse), whatever the art's size: `hitFor()` through
  `setHitRect()`; `titlebarHit()` keeps a bar button's box off the body. In a list the row is the hit box and a control in it
  is as tall as its row. Other stacked tappables keep their centres 44 OS pt apart (the *pitch rule*: `tokGapBetween(artH)`,
  `tokGapBelow(artH)`); `spreadHits(buttons, field)` grows a group to its hit boxes and splits what overlaps in the middle.
- **Text floor:** body 12 OS pt, Jersey 15, on every profile.
- `--fit-selftest` checks all of it per screen from a recorder that every control's `render()` and every `Label::draw` feeds:
  controls inside the safe rect, no two overlapping, text at or above the floor, touch hit boxes 44 pt (or their row) and
  apart, no button, tab or field drawn taller than its token (multi-line fields exempt).

### Rows (`GLW::RowList`)
Each `Row` is plain data (`title`, `hint`, a kind, its value) and ends in one control:

| Kind | Draws |
|---|---|
| `TOGGLE`, `SLIDER` | the control; a slider's value stands left of its track. `notched` = one stop per option, reported once on release |
| `SEGMENT` | equal tiles, no frame |
| `CHOICE` | a `SEGMENT` when up to four options fit, else a -> row whose page the owner shows (`RowList::choicePage`) |
| `RADIO` | consecutive rows are one group; the whole row is the target, and a tap reports `EV_CHOICE` on the row now chosen |
| `ITEM` | a tappable line: optional icon, right-aligned `detail`; `arrow` for a row that opens a page |
| `TEXT`, `BUTTON` | a button (`danger` = the destructive tone); `TEXT`'s owner opens a prompt |
| `FIELD` | a `TextField`, with an optional button beside it |
| `VALUE` | read-only text at the right |
| `SECTION`, `HEADING` | a category header (18 pt grey strip) / a muted title |
| `PARAGRAPH` | text alone, as tall as it needs |
| `CUSTOM`, or any row with `fixedH` | a space the owner draws into |

`child` indents, `muted` greys without disabling, `enabled = false` also stops hits, `hidden` keeps the row and its value.
The screen's touch loop feeds `touchDown/touchHeld/touchUp` and drains `takeChange()`; `setRow(i, row)` changes one row in
place; Return in a field is `EV_COMMIT`. Settings and its pages, Keys, New World, World Properties, the server form,
About, the mod settings page and script menus are each one `RowList`.

### Window frames
`menuFrame()` is a panel the size of the safe rect less `TOK_MARGIN` with a `TOK_BAR` title bar and a body (My Worlds, Get
Worlds, Multiplayer, Mods); `railFrame()` is the same with an icon rail, at most 900 pt wide (Settings, New World, World
Properties, the Console, script menus). `barButton()` places a bar button, `titleY()` the title. Back is at the bar's left;
tabs take the title's place in the middle.

### Text density
The 2D ortho is `SCREEN_* x SCALE_*` units, not the drawable, so text is rasterised at the drawable's real density:
`Texture2D(string, dims, align, font, density)` with `eden_ui_raster_density()` (`DisplayProfile.cpp`: drawable height /
ortho height, clamped 0.5-4, 1 headless). The texture remembers its density; `drawText`/`drawAtPoint` divide by it and snap
the origin to a device pixel, so layout is unchanged. A string drawn any other way rasters at 1 texel a unit and is blurry.

- `Label` measures at the size it rasters (`eden_text_raster_measure`), so wrapping, fitting and drawing agree. Where no
  font loaded, a character counts as 0.52 of the size.
- A raster box is as wide as its text. One past the 4096-texel cap (`Texture2D.cpp`) loses density instead of being cut.
- **The density can change with no relayout** (a window dragged from a 1x to a 2x monitor keeps its point space).
  `eden_ui_raster_generation()` counts such changes, and a `Label` re-rasters itself on its next `width()` or draw when it
  is behind. Gate: `--fit-selftest`'s density leg.
- **Faces:** `FACE_DISPLAY` (Jersey 10), `FACE_BODY` (Rubik Regular), `FACE_STRONG` (Rubik SemiBold), chosen through a sticky
  seam switch, `eden_text_raster_set_face()`, that `Label` sets for its own rasters and puts back to body. The fonts load
  from the bundle (`media/fonts/`; static fonts only), a missing one falls back to body. Jersey is a pixel font:
  `cell_px` (`TextRaster_native.cpp`) draws its cells at a whole number of device pixels.
- Bitmap art (HUD icons, menu atlases) is @2x art drawn magnified; density does not touch it.

### Text entry (`GLW::TextField`, `eden_text_input_*`)
The field draws itself; the platform supplies composed UTF-8 through the calls declared at the bottom of `GLWidgets.h`
(`port/src/seam/Input_native.cpp`, over `SDL_StartTextInput`, which raises the system keyboard on iOS). **While a field has
focus every key belongs to it**: Escape cancels the edit instead of opening the pause menu, "w" does not walk.

- **The caret is a glyph** (`"name|"`, rasterised with the text). Editing is append and backspace only, UTF-8-aware and
  capped in **bytes**. A one-line field drops the head of an over-long text so the caret end shows; `setLines(n)` wraps and
  keeps the caret's last n lines in view.
- The platform ending input on its own (the iOS keyboard dismissed) is `EV_BLURRED`, distinct from Return (`EV_COMMIT`)
  and Escape (`EV_CANCEL`).
- **Keyboard avoidance.** SDL shifts the whole view up until the bottom of the text-input area meets the keyboard.
  On Android the port lifts the view itself, by the same rule (`port/docs/android.md`).
  `setKeepVisible(rect)` widens that area on a phone (a dialog passes its panel, so its buttons stay reachable), clamped by
  `eden_text_input_clamp_keep` to the field plus ~38 % of the screen height so the field is never pushed off the top.
  Desktops ignore it, so the IME window stays on the field.
- A screen that lays itself out around the keyboard instead uses `eden_text_input_keyboard_top()` (iOS and Android),
  `setCodeMode` (no autocorrect or capitalisation) and `takeKey()` (Tab/Up/Down). The Console is the one user
  ([console.md](console.md), *The on-screen keyboard*). A strip layout must reset the `titlebarHit()` boxes the full one left.

### Dialogs (`Classes/GLDialog.{h,cpp}`)
The alert: a centred window 276 pt wide (420 for a multi-line prompt) with a title, an optional wrapped body and up to
`GLDIALOG_MAX_BUTTONS` large buttons, one at a time, answered through a C callback that fires after it closes and may open the next.

- **Where a button is drawn does not change its index.** One fills the width; two sit side by side with the **last on the
  left**; three or more stack with the last set apart at the bottom, or make two columns (an odd last one spanning both)
  when a stack would not fit. The last button is the safe one: grey, and what Escape picks (`GLDialog::escape()`, first in
  the Escape chain). Pass Cancel last. `setDanger(j)` right after `show()` marks a destructive choice.
- `World::update` routes input to it and freezes the screen underneath; `World::render`'s tail draws it on top;
  `eden_ui_wants_cursor()` is true while it is up.
- **`prompt()`** adds a focused `TextField`: Return picks button 0, Escape the last. Check `textEntryAvailable()` first.
  `dismiss()` closes without a callback; `buttonRect(j, &r)` is the harness's.
- **Mod dialogs.** `setOwner(token, footer, link, onEnd)` right after `show()`/`prompt()` marks a dialog as a mod's: a grey
  `Mod: <pack>` line and, when `link` is given, a footer link that is **not** one of the buttons (so Escape still picks the
  script's own last one). A dialog that ends without one of its buttons calls `onEnd(token, why)`: `END_REPLACED` when
  another opens over it or `dismiss()` closes it, `END_LINK` when the link was tapped. It must not run script code.
- **The body is clamped:** `layout()` cuts it with "..." to the height left after everything else, so a mod's text cannot
  push the buttons off screen (a single unbroken word longer than the panel still overflows sideways). Gate:
  `--lua-selftest` leg 25.

## The point space

`SCREEN_WIDTH`/`SCREEN_HEIGHT` are derived from the window's aspect and the UI scale (`port/src/seam/DisplayProfile.cpp`),
and can change mid-session. Stock's 568x320 is one value among many, and the HUD's numbers in this file are exact there.

- **Layout lives in re-runnable methods.** `Hud::layoutForScreen()` and `Menu::layoutForScreen()` hold everything that
  reads `SCREEN_*` and **must stay idempotent** (`Hud.cpp`'s file-static margins are reset at the top).
- **Edge anchors use the safe rect.** `GLW::safeRect()` is the point space less the window's unsafe insets (Dynamic
  Island, rounded corners, home bar), the whole screen where there are none. The HUD's edge controls, the joystick, every
  window, the toast and the version tag frame themselves in it; the world and full-screen scrims stay full-bleed. Gate:
  `--touch-selftest --device=iphone16`.
- **The block/colour picker** keeps stock's exact margin at 568 points and splits any further width evenly.
- **Vertical anchors:** `rpaintframe` (the picker's panel) hangs from the top like the grids it backs, and the four mode
  buttons keep the 320-point pitch from the top edge instead of spreading down a taller screen.
- `Menu_background`'s scrolling strips are loops over the screen's width.
- `--display-selftest` pins the stock 568x320 rects byte-exact and the idempotence.

## HUD (`Classes/Hud.cpp`, ~2,400 lines)

State machine over `mode`:
`MODE_CAMERA(0)`, `MODE_PICK_BLOCK(1)`, `MODE_BUILD(2)`, `MODE_MINE(3)`,
`MODE_BURN(4)`, `MODE_PAINT(5)`, `MODE_PICK_COLOR(6)`, `MODE_SELECT(7)` (the `MODE_*` defines in `Hud.h`).

Responsibilities:
- Mode buttons (build/mine/burn/paint/camera), jump button, joystick or lefty D-pad
  (`leftymode`, `use_joystick`), in-game-menu buttons (save/home/exit/settings).
- **In-game menu** (`renderMenuScreen` / `handlePickMenu`, opened by the corner
  `ICO_OPEN_MENU` icon, gated on `inmenu`): `layoutPauseMenu()` lays out an alert-width window ("Paused"), Resume on top of
  a two-column grid of large buttons (an odd last one spans both; no icons), and sets the `rresume`/`rsave`/`rhome`/`rcam`/
  `rsettings`/`rexit`/... hit rects from it, so the stock touch-down claim (`inbox3`) and release (`handlePickMenu` →
  `inbox2`) paths are unchanged. `inbox2`/`inbox3` add 4 pt of slop a side and `handlePickMenu` runs every action whose
  rect matches, so the hit rects are pulled in from the art to stay over 8 pt apart.
- **Mods page (K.2-5, D13).** After the two stock pages, one page per 35 loaded mod blocks whose pack says
  `"picker": true` (`ContentPack::modReport().blocks`, load order); `Hud::pickerPageCount/pickerCellCount/pickerCell`
  are dynamic, the page dots follow, and a multiplayer session (or no pack) shows only the two stock pages. A mod
  cell is `HUD_MOD_BASE (2000) + index into modReport().blocks`: never a table index (`hud_picker_is_tool` is true
  for it, `hud_picker_is_mod` tells it from SIGN/CMD), drawn by `mod_icon` straight from its `BlockDef` (a
  `missingTexture` block shows the magenta tile). Selecting one stores the **name** (`Hud::modSelection`), never a
  palette id: the id is taken at the first placement by `Hud::resolveModBlock` (called from `Player::processInput`
  before the tool branch), which turns `blocktype` into the world's real id (`BlockRegistry::acquire`; failure text
  such as "palette full" is a status toast). In an unflagged world the first placement asks once per world
  ("Use a mod block?": Place it / Cancel; Cancel places nothing and leaves the file untouched). `worldLoaded()`
  re-points a stale sentinel or resolved id by name (else brick). A hotbar slot keeps a mod block by name (UX.8-3, "Hotbar" below).
  Gate: `--packs-selftest` (pages, tap-select, resolve, re-point, confirm Cancel/OK, session = 2 pages).
- **Block picker** (`renderBlockScreen` / `handlePickBlock`): `NUM_DISPLAY_BLOCKS 35`
  tiles; picking a second block for ramps (`pickSecondBlock`). Sets `blocktype`.
  **Two pages since D.2p (2026-10-10).** Since K.2-3 both pages (and `hudBlocksMap`, each cell's BT second
  block) are data: the stock pack's `"picker_pages"` and each block's `"bt"` (`media/packs/eden/pack.json`,
  [content-packs.md](content-packs.md); `Hud::setPickerPages` at boot), and `picker_page_of` finds a block's
  page by searching page 2. Page 1 is the stock 35 (`hudBlocks[]`); page 2
  (`hudBlocks2[]`, 20 cells in the first 20 `blockBounds[]` slots) is ids 112…127 in **id order**
  (the 2026 game shows 113 first; the user chose id order), then the 1.x flower block `TYPE_GRASS3` (12; H.14, no BT
  variant, so it opens on page 2), then weeds `TYPE_GRASS2` (11; FT.1; no BT variant; its HUD icon is tinted by `blockColor` like the world mesh), then the tools `HUD_TOOL_SIGN` (1000)
  and `HUD_TOOL_CMD` (1001). The tools are **sentinels, not block ids** — `hud_picker_is_tool()`
  guards every table read (`picker_bt()` for `hudBlocksMap`), they draw as pictured cells, and
  `Hud::pickerToolEnabled()` keeps a tool veiled (a tap is consumed, picks nothing) until its row
  turns it on. **SIGN is on since D.3c (2026-10-10) wherever GL text entry exists**
  (`GLDialog::textEntryAvailable()` — every native target, iOS included); **CMD since D.4b**, under the same rule. Both cells (and the HUD's current-block button
  with a tool armed, at 0.6 of the button's short side, centred) show the community art
  (`Resources::getArtTex`, `ART_SIGN_ICON` / `ART_CMD_BLOCK`, 2026-10-27); until then they were
  "SIGN" / "CMD" captions in the body face. Picking SIGN sets `block_paintcolor` to the last picked colour (`paintColor`; 0 = none, so the charcoal default), which `SignTool` reads; CMD clears it. Picking an enabled tool goes through `Hud::touchPickRelease`'s ordinary release
  path, so `mode` = `MODE_BUILD` and `blocktype` = the sentinel; `Player::processInput` hands a
  build tap with a tool armed to the tool (`SignTool::tap` / `CmdTool::tap`) and never lets the
  sentinel become a preview type, and `renderBlockAndBorder` draws the build background + the
  tool's caption instead of an atlas face. **A sentinel must never index a block table** — note
  that `Player::test` reads `blockinfo[hud->blocktype]`, so `CmdTool` swaps in `TYPE_STEEL` around
  it. Both tools do nothing while a `GLDialog` is up (a tap under a modal never re-opens it).
  **The CMD tool** (`CmdTool`, in `Classes/SignTool.{h,cpp}`): a tap on a command block (a non-air
  block with a `CMB1` record) opens a 6-line prompt prefilled with its script (511 bytes, printable
  ASCII; OK with an empty/blank answer keeps the block and clears the script, as cmd.html says); a
  tap on anything else places one in the cell in front of the face — the build rules (air or a
  liquid below level 4, not inside the player), unpainted `TYPE_STEEL` through `buildBlock`, plus a
  record with an empty script and `flags` 0 — refused with a toast at 512 per world. No prompt on
  placing: tap it again to write the script. The skin is docs/rendering.md's.
  **Pushing a command block (D.4c, `Classes/CmdScript.{h,cpp}`):** the *Use* action
  (player-input-camera.md "Use") on one runs its script (`CmdScript::press`) and plays the door
  sound (the 2026 game's). Using a block whose script is still running (a
  `wait`) starts another run beside it. A build tap on it builds against it; SIGN armed hangs a sign on it, CMD armed edits it. The language and its
  rules: [console.md](console.md) "What a script does" and the header comment of `CmdScript.h`;
  docs/eden-file-format.md "Command-block scripts".
  **Multi-line prompts (D.4b):** `GLDialog::prompt(..., lines)` / `GLW::TextField::setLines(n)`
  wrap the field to its width (`Label::set`'s `keepLastLines`, which also cuts a word longer than a
  line) and keep the caret's last n lines in view; Return still commits. Signs use 3, scripts 6. **The SIGN tool** (`Classes/SignTool.{h,cpp}`; K.6-3: the prompt's answer and `eden.setsign` (`SignTool::set`, no prompt, no sound, text refused rather than trimmed) share one commit, `commitSign`: trailer edit, the renderer's `forget` of the old text's texture, the server; only the prompt fires the `sign` script event): the face is the
  `FC_PLACE` − `FC_DESTROY` cell delta; the bottom is refused with the toast "Can't place a sign
  under the block"; otherwise `GLDialog::prompt` (95 bytes, printable ASCII kept; in a multiplayer session `GLDialog::setCounter` shows used/95 at the title's right) — a new sign,
  or, on a face that already has one, an edit prefilled with its text, where an empty answer
  deletes it. Colour = the build paint (`block_paintcolor`, set by tapping build in paint mode or by a hotbar painted slot)
  or 45 (charcoal); an edit recolours only when a paint is picked. Refusals from the trailer
  (full, unreadable) toast through `fm->reportTrailerRefusal`. `pickerPage` + the ◀ ▶ strip (`pickerPrev` /
  `pickerNext`, laid out by `layoutForScreen()` under the grid's last row; hit boxes grow DOWNWARD
  to `touchFloor()` so they never steal the last row's taps) are the only additions: page 1's
  `blockBounds[]` are byte-identical. The window keeps page 1's size on both pages, grown over the
  strip; page dots sit between the arrows. `Hud::pickerPageStep(delta)` (wraps) is the one entry
  point: the arrows, native `[` `]` (`Input_native.cpp`, fixed keys, not keybind rows) and the
  wheel (`eden_ui_take_wheel()` in `Hud::updateTimers`). The keys go through `eden_picker_page_step`
  (`Input.cpp`), which answers 0 when the picker is closed so the key keeps its usual meaning. On keyboard + mouse the arrows read `[ <` and `> ]` (UX.8-6 hint; touch keeps `<` `>`). Reopening the picker lands on the current block's page. A page turn keeps a
  pending Block-TNT second pick; no page-2 cell has a BT variant, so all of page 2 is veiled during it.
- **Color picker** (`renderColorPickScreen` / `handlePickColor`): the 54-color grid +
  "no color"; sets `paintColor` (the paint-mode colour, index+1, 0 = none) and enters paint mode; `block_paintcolor`
  (what a placed block carries) is set by `Hud::applyHand` or a painted pick; the pick lands in the hotbar (smart replace, "Hotbar model").
- **Both pickers draw on `GLWidgets`; the hit path is stock.**
  `blockBounds[]`/`colorBounds[]`, `rpaintframe`, `handlePick*` and `Hud::touchPickRelease`
  are untouched (the display-profile test pins the classic rects). Only drawing moved: a WINDOW
  bevel shrink-wrapped to the grid is the panel (`rpaintframe`
  is computed and drawn by nothing); each cell is a RAISED bevel — PRESSED while held
  **and for the current choice** (`blocktype`, `paintColor-1`; stock showed only the press) — with
  the atlas face or the item icon inside it; the TNT second-block pick rings the blocks it accepts
  in lime and veils the rest grey instead of the `*_BORDER_ACTIVE` glow and a 50% fade. Ramps keep
  their triangle face. Both draw only while their mode is open (the kit snaps; `at2`/`at3` still
  count but no longer fade anything). Also generates `colorTable[256]`
  (`Hud::genColorTable`) — a **global** consumed by the mesher; the HUD owns
  the game's color palette, an inversion worth knowing about.
- `MODE_CAMERA`: hides UI, screenshot capture (`take_screenshot` →
  glReadPixels → PNG in Documents + MD5 hash → `FileManager::setImageHash`). Port (H.16): `takeScreenshot()` in
  `Classes/Util.cpp` reads the real drawable size (`eden_gl_context_get_drawable_size`; `R::pickViewport` answers the point space for picking, so never size from it, H.16b), reads the frame with `R::readPixels` (G.5b-3), centre-crops to 3:2, box-downsizes to a long side ≤ 1440 and
  writes `<world>.png` with its own zlib PNG encoder (`photoEncodePNG`; the stock body is under `#if 0`
  because the shim's `UIImagePNGRepresentation` is a nil stub). Gate: `--photo-selftest`. A mouse click in camera mode is the shutter too: `eden_click_begin` forwards it without resolving a tool mode (X.24); `--shot` takes its photo that way.
- `MODE_SELECT` (the building tools; player-input-camera.md "Select mode"): the way in is `rtools`, a 45-point flag 50 points under the gear, there while
  `BuildTools::available()`. Below it, or in its place while there are no building tools, is `rsize`, the small-block size button (`sizeButtonShown()`:
  *Small blocks* on, single-player, not in Select mode): `blocktoggle1.png` on whole blocks, `blocktoggle2.png` on 1/2 or 1/4. The flag has the tools' yellow halo in the mode. In the mode the tool column, size badge, hotbar, version tag and controller hints are gone (the square under the flag, where the size button was, opens
  the pickers for the tools' block; player-input-camera.md), and `BuildTools::render()` draws a
  toolbar along the top (`kSelectBar[]`, or `kPasteBar[]` in the paste step), Undo, Redo, Out, In and *Move box* on the right, and *Corner here* and *Polygon* at the bottom. The paste step
  has *Lock* / *Place* instead of the last two, above Jump on touch. A button shows its
  key's cap or controller picture (`GLW::drawHintButton`). All its rectangles go into one `FillBatch` and all its words into one
  `GLW::WordSheet`, a draw each. The sheet is one texture that starts over when full, so its text may change without end (sizes, block names); `hintLabel`
  keeps a texture for every text it is given. `BuildTools::hit()` and `buttonRect()` are the one layout; a touch on it is claimed as `TOUCH_HUD_TOOLS`.
- Golden-cube counter, health/damage flash (`flash`, `flashcolor`), underwater tint
  (`underLiquid`), FPS counter, fade-in on load (`fade_out`, `justLoaded`).
- `worldLoaded()` resets per-world UI state.

`Hud::update` consumes touches (marks `inuse`) **before** `Player::processInput` sees
them — the ordering in `World::update` is the arbitration.

**Crosshair.** `Hud::render` draws a gapped dark+light cross at the screen centre after `sb->render()` when
Settings › Interface › Crosshair (`eden_get_crosshair()`) is on (default ON on keyboard+mouse, OFF on touch: seeded once from the input profile, FT.13), `mode` is not `MODE_NONE` (unless the *Use* hint shows)/`MODE_PICK_BLOCK`/
`MODE_PICK_COLOR`, and no picker is fading (`at2`/`at3`). Camera mode and `hideui` return earlier, so it is hidden there too.

### Block icon (`Classes/BlockIcon.{h,cpp}`, UX.8-1/-2)
The build button's fake-isometric block picture is `BlockIcon::cube(type, colour, Geo, flags)`, a function of
its arguments instead of `Hud` members, so other HUD parts (the hotbar, UX.8) can draw any block. Everything
is in the pass's **raw units** (the HUD's ortho units, i.e. already ×`SCALE_*` on an iPad-scale UI).
- **Cube:** three `Pen::strip` quads (front, top, side), each with its **own face tile** (`blockTypeFaces`
  slots 0/5/3, the unpainted twin when unpainted: grass shows its dirt side) and a flat shade (front .84, top 1,
  side .66). TNT, firework, ladder and `IS_BLOCKTNT` keep one picture on every face (the block-TNT top shows
  its `blockTntMap` block). `FRONT_ONLY` draws the front alone (the Moof).
- **Ramps and sides (`*_RAMP1..4`, `*_SIDE1..4`):** drawn from the world mesher's own triangles
  (`Geometry.cpp` `rampNShortVertices`/`sideNShortVertices` + `*Texture`), projected like the cube (x mirrored:
  the front face is seen from outside) and back-face culled by screen winding, so each orientation looks like the
  placed block. Shade by triangle normal. `Strip(first,…)` indexes vertices and st arrays together: pass st arrays
  as long as the vertex array.
- **`BlockIcon::flat`** (flower, golden cube, door top, portal top: `isFlat`) is the recoloured picture
  (`Resources::getPaintedTex`, 16-entry LRU) scaled into the box with `drawInRect` (which multiplies by
  `SCALE_*` on an iPad: `flat` divides first), so its rect is in raw pass units like the rest of `BlockIcon`.
  The build button's rect is in points, so `renderBlockAndBorder` draws the same texture with stock's
  `drawTextHalfsies(recto)` instead (a point rect given to `flat` lands at half position and size: UI.17's
  floating icon). Those icon textures load with a world, not in the menu.
- **`cubeMod` / `drawMod(name, colour, rect)`:** a mod block as the same iso cube from its `BlockDef`
  (faces, atlas, tint, `paint_art` ICON); nothing if undefined. The build button's mod branch still draws the
  flat `mod_icon` in `Hud.cpp` (UX.8-4 may switch it).
- **Furniture:** `chip(colour, rect)` (painted block's corner chip, bottom-right), `drawSwatch(colour, rect)`
  (a colour slot's paint chip: keyline, paint, bevel edges; no brush glyph, `UIIcons` has none), `drawEmpty(rect)`
  (dim "+"); plain `Graphics::fillRect` fills.
- It draws no frame: `Hud::renderBlockAndBorder` keeps the build-button art, the tool-sentinel pictures and the
  **stock pixel sizes** it passes as a `Geo` (`size` 29, ×2 under `IS_IPAD`).
  `fit(rect)` / `draw(type, colour, rect)` scale the build-size-1 proportions to any box.
  `type` must be a table row (never a tool or mod sentinel); a palette byte with no definition draws the
  magenta missing block.
- UX.8-1 was a pure extraction (byte-identical A/B); **UX.8-2 changes the build button on purpose** (shading,
  side tiles, real ramp/side wedges). Review artefact: `--shot` pages `icons` / `icons-2` (64 px) and
  `icons32` (32 px), drawn full-screen in-world after `hud`: block id 1.. row-major (15 columns at 1136 wide),
  then painted stone/grass/wood ramp/wood side/TNT/flower, two mod-block cells, the missing block, two swatches,
  an empty slot. `TESTERS/hotbar/ux8-2/`. Fences: none exist as geometry in stock (`TYPE_BTFENCE` is a
  block-TNT variant), so there is nothing to special-case.

### Hotbar model (`Classes/Hotbar.{h,cpp}`, UX.8-3)
Nine slots per world; the strip and its interaction are the next two sections.
- **A slot** (`HotbarSlot`) is empty, a BLOCK (stock id 1..127, `HUD_TOOL_SIGN/CMD`, or a mod block as `ns:path`, plus
  the `block_paintcolor` a placed block carries) or a COLOUR (1..54, paint mode). Two slots are the same item only if
  kind, type/name and colour all match: painted wood and wood are different items; door and golden cube carry their
  forced colour 20.
- **The hand stays in `Hud`** (`blocktype`, `block_paintcolor`, `paintColor`, `mode`). A slot reaches it only through
  `Hud::applyHand(slot, keepMode)`: BLOCK sets type + colour + `MODE_BUILD`, COLOUR sets `paintColor` + `MODE_PAINT`,
  an open picker is closed (`blocktype_pressed=-1`). A mod slot becomes the pending sentinel `HUD_MOD_BASE+index` and
  the selection name, so a slot never takes a palette id by existing (`resolveModBlock` still does that at the first
  placement). `Hud::handAvailable` says no for a mod block this world has not loaded (or any mod block in a
  multiplayer session), a text tool without text entry, a golden cube with none collected, bedrock: `applyHand` then
  returns false, the hand is unchanged and a mod slot shows a toast.
- **The hand reaches the bar** only through `Hud::noteHand()` (= `Hotbar::noteHand(Hud::handSlot())`), called at the
  three places the hand changes other than a slot select: the picker commit in `Hud::touchPickRelease` (block and colour, on
  the mode change out of the picker), the paint -> build combine on `rbuild`, and the eyedropper
  (`eden_pick_block_at_crosshair`). It is the **smart replace**: the slot that already holds the item is selected;
  else the first empty slot is filled; else the selected slot (slot 1 when none) is replaced. With a **picker
  target** set (`setPickerTarget`, for UX.8-5's re-select) the item lands in the target and, if another slot held
  it, the two swap. A new place that changes the hand must call `noteHand()`.
- `Hotbar::select(i)` (the keys go through `eden_hotbar_key`, see UX.8-5) refuses an empty slot; `scroll(dir)` (wheel, pad
  shoulders) steps to the next slot `handAvailable` accepts, wrapping; with an empty hand
  (`MODE_NONE`) it takes the selected slot again instead. `selected()` is -1 when the hand matches no slot.
- **Persistence** is the sidecar `Worlds/<id>/hotbar.json` (`docs/save-load.md`), read in
  `FileManager::finishLoadOnMain`, written by `saveIfDirty()` after a world save and in `World::exitToMenu`. A bar
  read from the world's own file puts its selected slot back in the hand with the mode kept; a world without one
  starts from prefs `hotbar.last` (the last bar saved anywhere) minus mod slots, else the stock nine, and never
  changes the hand, so a fresh world's HUD is as before.
- Gate: `--hotbar-selftest` (`port/src/harness/mode_hotbar.cpp`).

### Hotbar strip (`Hud::renderHotbar`, UX.8-4)
- **Setting** Settings > Gameplay > *Hotbar* (`hotbar`, `eden_get_hotbar_shown()`): seeded on for keyboard+mouse, off on
  touch. Off = zero draws, no toast lift (HUD shots byte-identical to before); the 1-9 keys work either way.
- **Layout** (point space, drawn after the joystick/chat button and before the toast): desktop = bottom centre, cells
  `du(40)`, `du(8)` above the safe bottom, and `GLW::Toast::setLift` raises the status toast above it. Touch = top
  centre between the version tag (tag end taken as safe-left + 121, + 175 with the chat/console button, + 225 with the server menu's too) and
  `HUDR_X - 8`; cell 44 pt shrinking to a 36 pt floor, else a 7- then 5-cell window centred on the selection (`<` `>`
  at an end mean more slots). Sized from the free width, never from the profile name.
- **Look**: dark plate, 2u `#646464` keyline, 2u hard shadow; the selected cell is lifted 2u with a 3u lime ring
  (dim lime while the hand is mine/burn). Icons are `BlockIcon` (block + colour chip, swatch, tool art, dim `+`);
  a slot `handAvailable` refuses is dimmed. Desktop cells carry the live binding of `hotbarN` as a key hint; while a controller is in use the number goes, and a slot with a button of its own shows its picture instead.
- **Name label** 1.5 s after a selection change (not on the first frame of a world), above (desktop) / below (touch)
  the strip: `Hotbar::label` ("Stone ramp 1", "Sign", "Colour 12", painted adds " (colour N)").
- **Words on the world** (the name label, the chevrons, the controller hint row) are white on a 60 % black plate:
  `kText` is the menus' ink for light panels, and white with only a shadow is lost against a bright sky.
- **Hidden** with F1, camera mode, the pause menu, and under a picker when the picker panel (`rpaintframe`)
  intersects it (always, on the touch top strip).

### Hotbar interaction (UX.8-5)
- **One layout, two users**: `Hud::hotbarLayout` (n, window start, cell, left, y) feeds both `renderHotbar` and
  `Hud::hotbarButton(idx)` (0-8 slot cells, 9/10 chevrons; zero-size when hidden or outside the window). Cells abut (each takes
  half the 2u gap either side, so no two overlap); on touch a cell is at least `touchFloor()` tall, hanging from the top edge.
- **Claim**: a touch that goes down on a cell or chevron (not in the pause menu) gets `inuse = usage_hb (17)`, so the player
  never places a block or turns the camera with it. Desktop: only reachable with the cursor free (a picker open, strip not
  hidden by it); a captured mouse never produces HUD touches.
- **Tap** (release, no drag): `Hud::hotbarActivate(slot)` = a picker open: retarget it to that slot; the *selected* slot
  while the hand is in use, or an *empty* slot: open the block picker for it (the colour picker for a colour slot) with
  `Hotbar::setPickerTarget` and the status line "Choosing for slot N"; else `Hotbar::select`. The 1-9 keys take the same
  route (`eden_hotbar_key`). A select by any route plays `S_MENU_BUTTON_PRESS` once (`Hotbar::select`).
- **Pick lands in the target**: the picker commit goes through `noteHand` as before (swap with the slot that held it). Closing the
  picker any way (commit, Escape, menu) drops the target and the status line (`Hud::updateTimers`, `s_hbChoosing`).
- **Assign by number**: with a picker open and the mouse over a cell, 1-9 assigns that cell to the slot
  (`Hud::hotbarAssignAt` -> `Hotbar::assign`: an item already on the bar swaps places instead of duplicating); the picker stays
  open. Cells that are not items (block-TNT's two-step, `TYPE_CUSTOM`, a tool whose row is off, a golden cube you do not own) refuse.
- **Clear**: long-press (0.5 s, no drag) on a cell, or right-click on one with the cursor free (`eden_hotbar_right_click`);
  `Hotbar::clear`, status "Slot N cleared".
- **Slide** (window < 9 cells): a horizontal drag over the strip moves the window one slot per cell pitch and never selects;
  a chevron tap slides one window. The slide is forgotten when the selection changes (the window re-centres).
- Test hooks: `eden_tap_hud_button_begin/end` ids 11-19 (cells), 20/21 (chevrons); `eden_debug_hotbar_rect/overlaps`;
  `--touch-selftest` (tap, re-tap, pick, long-press, safe rect, overlaps) at `--device=iphone16`, `iphonese` and
  `--window=1024x768 --touch-profile`; `--hotbar-selftest` (assign/clear/activate).

## Menu system (`Classes/Menu.cpp` + satellites)

`Menu` is active in `GAME_MODE_MENU`; `activate()/deactivate()` load/free its textures
(the retina-scale juggling in `World::exitToMenu` wraps `activate`).

- **World list**: `loadWorlds()` lists the Documents directory, reads each file's
  header for the display name (`FileManager::getName`; files returning `error~` are
  skipped), builds a doubly-linked `WorldNode` list (`Util.h`; since G.2b-2 its `display_name`/`file_name`
  are `std::string`, so a node is `new WorldNode()` / `delete`, never malloc/memset/free). Stock drew it as a carousel of atlas blocks
  with arrows and corner icons (create, delete, share, get worlds, options); tap a block to select,
  tap again to load. Create (with `VKeyboard` name entry; flat-vs-default via `a_genFlat`), delete
  (confirm via `Alert`), rename.
  **My Worlds** is laid out like Get Worlds on a
  `menuFrame()`: a bar (**Back** · title · **+**, which opens `NewWorldMenu`), the list (`GLW::ListRow`s in a
  `GLW::ScrollView`) and the selected world's pane: photo (`<world file>.png`, `wp_loadPhoto`), name, type and height,
  file size, a kept original's size, then a large **Play** over **Properties · Share · Delete**. The pane reads
  `FileManager::readWorldProperties` only when the selection changes (`Menu::forgetDetail`). `sbar`'s message is a
  `GLW::Toast` over the window. **The state and the actions are stock:** `selected_world`, tap-the-selected-row-to-play,
  the create branch, `loading`'s ladder in `render()`, `showAlertDeleteConfirm` → `a_deleteConfirm`, `showsettings`.
  Where the host has a file picker for worlds (Android; `eden_pick_world_available`), *Import* sits beside **+** (`Menu::importWorld`) and an export ends in the system's save dialog instead of `Exports/`.
  **Share** (`kit_share`; `WorldShare::offered`)
  opens `Classes/WorldShare.{h,cpp}`'s GLDialog chain: **Export** / **Upload** / **Remove original**
  (only for an `.emod` with its `.eden` kept) → a format picker (Automatic = own format, first; Legacy64z,
  NewDawn256z, NewFormat256z) → the signs question, only when pruning would drop any → a confirm
  showing the pre-flight size and loss sentence → a time-sliced job on the status bar. Export
  writes `Documents/Exports/<name>.eden.gz`; Upload is networking.md § Upload. `WorldShare::startExport/startUpload/lastResult` skip
  the dialogs for `--browser-selftest`. **Get Worlds** is offered wherever the host can fetch (`Menu::browserOffered()` =
  `WorldBrowser::available()`, false only with the `NetNone` backend): a button on the home screen opening
  `WorldBrowser` (below). `controlRect(name)` (incl. `"getworlds"`)/`rowRect(i)` exist for the harness.
  **About (LG.8).** The home screen's **About** button sets `Menu::showabout`, handled before `showhome` in
  `update`/`render` (`layoutAbout`/`renderAbout`/`updateAbout`): a `railFrame` window without the rail, Back in the bar
  and the notices as scrolling `PARAGRAPH` rows (text in `kAboutText`, Menu.cpp: fan-project disclaimer, GPLv3
  notice, Kevin MacLeod CC BY 4.0 credit, third-party list). Keep it in step with `NOTICE`.

  **The home screen (I.7, redrawn UI.28, modified from stock).** Boot lands on it (`Menu::showhome`,
  `layoutHome`/`renderHome`/`updateHome`, kit state in `MenuKit`): the logo over a `BEVEL_WINDOW` headed
  "Community Edition" with a two-column grid of large buttons: **My Worlds** (`TONE_WORLDS`) · **Get Worlds**
  (`TONE_INFO`, disabled where `browserOffered()` is false), **Multiplayer** · **Settings**, **About** · **Mods**,
  and a full-width **Quit** on a desktop. Logo and window are centred together in the safe rect. The list has no
  logo. Back or Escape (`Menu::back()`'s fallback when no screen is open) returns home; Escape on home does
  nothing. **Quit to Menu** (`Menu::activate`) and a finished Get Worlds download (`addImported`) land on the
  list; the browser's Back returns to home. Harness keys `"home.myworlds"`, `"home.multiplayer"`,
  `"home.getworlds"`, `"home.settings"`, `"back"`; the old `"settings"`/`"getworlds"` answer the home's controls.
  **Multiplayer screens (MP.6; redrawn UI.27):** `ServerListMenu` (`TOUCH_SERVERLIST`, `Menu::servers`/`showservers`/
  `openServers()`; updates/renders in the browser's slot, so the loading ladder still draws) is a `menuFrame` window.
  The bar holds Back · Username ("Set username" until one is saved) · Join · + · refresh and a `TabRail` **Suggested**
  (up to 10 listed servers that have players, busiest first; none: the first 10 listed) · **Show all** · **Custom** (the
  saved servers). It opens on Custom if any server is saved, else Suggested. With no matchmaker set there is only Custom
  and the title takes the tabs' place. The list is full width, two-line rows (name; players, ping, message), a lock, and
  a → button per row that opens the server's form (a listed server that is already saved opens as saved). A tap on the
  selected row joins. `ServerFormMenu` (`TOUCH_SERVERFORM`) is one `RowList` with Join now and Save in the bar: Add, Edit
  and "Server" (a listed one) have Name, Address, Password (secure) and Remember password, and Edit adds Move up, Move
  down and a destructive Remove at the end; Profile (Username) is the name field and the characters as radio rows. Hints go red or
  amber live. **Back / Escape asks "Discard changes?" only when a field differs from what the form opened with**
  (`dirty()`, a snapshot taken in `open()`; Save-enabled alone would nag on an unedited Edit). With a keyboard up the
  list is cut to the space above it and the focused row is scrolled into view. The password and error
  prompts are `GLDialog`s (`setPromptSecure`); the Connecting window is drawn like one (stage, bar, the server's lines, Cancel). `Menu::activate` reopens the list when a session ends,
  and `Menu::update` opens it when a join is in progress (`--mp-join`). Remote text is drawn by the ASCII-only raster.
  Harness: `controlRect`/`rowRect`/`debugConnecting`/`debugError`/`debugPassword`.
  **Properties** (`rect_rename`, `controlRect("properties")` = `"rename"`, `Menu::propertiesOffered()`) opens
  `WorldPropertiesMenu` (below); the name is that screen's first field. `Menu::beginRename()` / `renameSelected()` remain for
  the harness. `FileManager::renameWorld()` writes a new `WORLD_HEADER` record for an `.emod`, rewrites the 50-byte name of a
  leftover `.eden` in place, and **refuses** a dropped-in `.eden.gz` / `.zip` (its header is inside the deflate stream).
  **The list is `FileManager::listWorlds` (K.0w-4):** one folder per world under `Documents/Worlds/`, last played
  first (mtime desc, ties by key), then unconverted dropped sources by name; the photo is the folder's `photo.png`.
  **An empty Documents folder means an empty list** — `selected_world` is `NULL` and every
  deref reachable from that state is guarded (`refreshfn`, `activate`, the layout block).
  Stock behaviour was to synthesise one placeholder `WorldNode` so the carousel was never
  empty; that was removed 2026-08-06 because a placeholder is indistinguishable from a saved
  world but has no file behind it, so tapping it lands in `loadWorld()`'s create-a-world branch
  and parks on the Flat/Normal question — which the player reads as "loading forever".
- **`NewWorldMenu`** (`Classes/NewWorldMenu.{h,cpp}`) — the + of My Worlds (`Menu::openNewWorld()`, `shownewworld`). It asks
  everything up front on a `railFrame()`: Back · "New *Type* World" · **Play** (positive tone), an `IconRail` of world types
  (Flat · Normal = `FileManager::genflat` · Classic; the first visit opens on Normal, later ones keep the last type and
  height) and the options as a `RowList`. Types and options are tables (`kTypes[]`, `kRows[]` with a per-type mask).
  - **World name**: 48 bytes (Rename and the console take 49, all the header's `name[50]` holds); the placeholder is the "World N" a
    blank name becomes, peeked from `SettingsMenu::world_counter` so Back burns no number. It takes focus on open under a
    pointer, never on touch. Return in it is Play. **Height**: New Dawn 256 (default) · Original 64.
  - **Classic** (the seeded generator) adds **Seed** (a field and **Random**; the rolled seed is the placeholder;
    `seedFromText()`: digits are the number, other text is FNV-1a, both reduced into [1, 2^24) and never 333333), a
    **Preview** (128×128, `classic_height()` hillshaded, a white cross at spawn; rebuilt only when its inputs change, ~10 ms),
    **Scale** and **Hilliness** (five options each, so notched sliders that name the option), Caves, Trees, Size (segments),
    Flowers and Clouds. Scale is **hidden, not greyed, at Original 64**.
  - **Play** trims the name (blank → `getNewWorldName()`), parks type, height and, on Classic, the encoded GENERATOR record in
    the one-shot pending seam (`eden_menu_set_pending_world_type/height/generator`) and calls `Menu::startNewWorld(name)`, so
    `showAlertWorldType()` and `FileManager::probeWorldHeight()` take the parked answers and **no dialog shows**. The dialogs stay
    for a world made any other way. **Back creates nothing**; Escape is Back, but a focused field takes the first one.
  - Harness: `controlRect("back"|"play"|"name"|"seed"|"dice"|"preview")`, `typeRect`, `choiceRect`/`choice` (segments),
    `sliderRect`, `toggleRect`/`toggle`, `rowVisible`, `seed()`, `classicSettings()`, `showType(t)`.
- **`WorldPropertiesMenu`** (`Classes/WorldPropertiesMenu.{h,cpp}`, `Classes/WorldProps.h`) — the world
  list's **Properties** opens it for the selected world
  (`Menu::openProperties()`, `showprops`, drawn and updated in front of the menu like New World; Escape is
  Back through `Menu::back()`). New World's frame (`GLW::railFrame`): titlebar **Back ·
  "‹name› Properties" · Save** (positive tone, disabled until something differs), rail tiles **World**
  (`UIICON_INFO`) and **Terrain** (`UIICON_MOUNTAIN`), one `RowList`.
  Its own `TOUCH_PROPS`. Rows are built per world at `open()` (`buildRows()`), not from a static table:
  - *World*: first a photo row (`WPK_PHOTO`) — the world's last in-game photo,
    `Documents/<world file>.png` (camera mode, H.16), aspect-fit in a 3:2 sunken frame, loaded once with
    `Texture2D(path)` and sized from its IHDR as Get Worlds' preview is; none → a grey frame, *"No picture
    yet. Take one in camera mode."* Beside it the name, height, type (Flat / Normal / Classic / Classic
    (1.x) / Classic (newer Emod)) and file size. Then the name field (48 bytes, New World's rule; blank
    keeps the name; read-only inside an archive), and read-only `WPK_VALUE` rows (right-hand text): Seed
    (Classic), Height, Saved land (columns), Signs, Golden cubes held, Created / Last saved (the `.emod`
    file header's `created_unix` / the file's mtime), Converted from (`PROVENANCE`), Original kept (S.5). Last, on
    an `.emod`, the **Save plain copy...** button (`WPK_BUTTON`): it asks, then `FileManager::savePlainCopy`
    writes a second world without mod and small blocks (save-load.md), the screen closes and the list is
    rescanned. With unsaved edits on the screen it only says to save them first.
  - *Terrain*: a Classic world gets a lead row (what a change does) and New World's Classic rows over
    the same option tables (`Classes/ClassicOptions.h`): Hilliness (a notched slider), Caves (a detected
    legacy value says so in its hint), Trees, Flowers, Clouds, Size, and Scale — a notched slider on a new 256z
    world, a read-only value on a 1.x one, hidden at 64. Flat / Normal / a record from a newer Emod show
    one type row; an unconverted `.eden` says to play it once first. Seed and height are never editable.
  **Saving:** a name-only change saves at once; a terrain change raises a `GLDialog` (**Change terrain** /
  Cancel) first. Both go through `FileManager::applyWorldProperties()` (save-load.md), then the list entry
  is renamed in place, the status line says *Saved* and the screen closes; a failure is a one-button
  dialog and the screen stays. **Back / Escape** close at once when Save is disabled, else ask "Discard changes?" (Discard / Keep editing; UX.9). Harness surface: `controlRect`
  (`back`/`save`/`name`/`photo`), `tabRect`, `choiceRect`, `toggleRect`, `sliderRect`, `value()`,
  `rowVisible()`/`rowEditable()`, `lastResult()`; gates `--props-selftest` and the Properties cases of
  `--ui-selftest`; `--shot` writes `props-world-nophoto`, `props-world` and `props-terrain`.
- **`Menu_background`** — the animated menu backdrop.
- **`SettingsMenu`** — the settings screen: a generic list over the shared settings table (`port/src/seam/Settings.cpp`'s
  `kSettings[]`, reached through the `eden_settings_*` accessors), on a `railFrame()`: Back · "*Tab* Settings" (· Defaults), an
  `IconRail` of 7 tabs (`kTabs[]`: Gameplay · Audio · Controls · Keys · Video · Experiments · World) and the tab's rows as one
  `RowList`. The panel is the same size on every tab. Rows stay hidden and inert until `eden_settings_loaded()`; rows whose
  effect was web-only are hidden by `eden_settings_native_hidden()`.
  - **Rows:** a toggle; a slider with its readout (two decimals when the step is under 1 or the default is fractional); for
    an enum, a segmented group (`sm_segmented()`: up to 4 options of at most 30 characters together), a **notched slider** when
    the options are more than that and sizes or numbers (`sm_stepped()`: Render distance, UI scale), else a → row showing the
    current option, which opens a **radio page** (titled "*Tab* > *Row*"; Back and Escape return to the row).
  - A hint is there only where the label does not already say it. A row with a `parent` toggle is indented and **muted while
    that toggle is off**: display-only, it still works.
  - Every change goes through `eden_settings_set()`, which clamps, applies and persists; a slider writes on every snapped step,
    a notched one on release. Values are re-read each frame, labels built only on a tab switch or a scale change. Back
    closes through `eden_settings_menu_close()`. The stock toggles (Health, Auto-jump, Creatures, Music, Sound) are ordinary
    rows under their stock prefs names; `load()` runs once, at construction.
  - **Keys** shows the embedded `KeybindsMenu` (below) and adds Defaults to the bar.
  - It also opens in game from the pause menu, as a modal over the frozen world; `resetView()` makes every opening start on
    the first tab. **Escape** is `eden_settings_menu_back()` → `SettingsMenu::back()`: up a level, else close (an armed key
    capture takes it first).
  - Harness: `tabCount()/showTab()/tabName()/tabRowCount()`, `showRow(key, &rect)` (switches tab, scrolls the row into view),
    `openChoice(key)`/`choiceOpen()`/`choiceRect(option, &rect)` for a radio page.
  **Sub-pages** are data: `kPages[]` in
  `SettingsMenu.cpp` (`{id, title, parent tab, shot, reset}`), no rail tile. A `KIND_PAGE` row (kind 5, a → row;
  its `options` is the page id) opens one; the rail keeps the parent selected, the title reads
  "*Parent* > *Page*" (ASCII: the fonts lack U+203A), and **the titlebar Back and Escape go up to the parent tab**,
  scrolled to the opening row (`upLevel()`); only on a tab do they close the screen. A page's `reset` is its
  titlebar **Defaults** action (as on Keys). A row lands on a page by the trailing `Setting::page` field, which is
  **display placement only**: the console name stays `lower(group).key`, so moving a row never renames its cvar.
  `page` may also name another tab's group. `KIND_HEADING` (kind 6) is a category header; its hint,
  if any, is a line of its own under it. Neither kind holds a value, persists or becomes a cvar (`bridgeSettings` skips kind >= 4). **`KIND_ACTION`
  (kind 8)** is a button row, the same control slot as a
  `KIND_TEXT` button, skipped by the console like the other kinds >= 4. No row uses it now (its one use was shelved), so
  the value is reserved and `editText` does nothing for it. Views are
  indexed tabs first, then pages: `tabCount()` = 7 + pages, `railTabCount()` = 7, `currentTab()`, and a page's
  `tabName()` is `<tab>-<page>` (`--shot` writes `settings-experiments-online`, `-video-atmosphere`, `-world-weather`, and the radio page
  `settings-video-choice`).
  **Layout:** World holds day/night, weather and the save rows (`page "World"`) under *All worlds* / *This world* / *Saves*
  headings. Video has *Quality* / *View* / *Comfort* headings. Gameplay keeps Allow fly, the four fly sliders and *Noclip speed* (`NOCLIP_SPEED`, cvar `gameplay.noclip_speed`) inline (no page: they fit). Pages: Experiments > *Online sources*
  (`online`: Matchmakers, Get Mods catalogue). *Crouch mode* is on Gameplay and *Camera view* on Experiments by `page` (cvars
  `experiments.crouch`, `video.camera_view` unchanged). Gate: `--ui-selftest`
  (the Online sources page leg: Back/Escape up a level).
  **Cvar rows, scope, This world.** A `KIND_CVAR` row (kind 7; `options` = a console
  variable's name) shows a value owned elsewhere: `SettingsMenu`'s `sm_*` wrappers draw it as the cvar's own kind (toggle,
  range, enum) with the cvar's range/options and read/write through its `get`/`set` (`Console::init()` on first use;
  an unregistered name draws as a heading and logs once). Its shown values are re-read every frame (the clock runs);
  `refreshValue` re-rasters a readout only when its text changed (`m_valueText`). It holds no value, never persists and is
  never re-bridged (`bridgeSettings` skips kind >= 4). **The rule:** a value that persists in `eden_prefs` is an ordinary
  row whose cvar is derived from it (`eden_settings_cvar(i)`: `lower(group).key`; `bridgeSettings` and `--console-selftest` gate 3 both use it); a value saved elsewhere (the world's
  `.emod`) is a cvar shown by a `KIND_CVAR` row. Trailing `Setting::scope`: 0 always, 1 = only with a world in play
  (`terrain->loaded`), 2 = only without; `build()` filters by it and `layout()` rebuilds when the world opens/closes or a
  multiplayer session starts/ends. World tab: *All worlds* gains *Weather tuning* (page `weathertune`: `snowline`,
  `mistheight`, group `Weather` = cvars `weather.snowline`/`weather.mistheight`, now persisted for all worlds; titlebar
  Defaults `eden_weather_tuning_reset`). Beside it, *Weather frequency* (Rare/Normal/Often) and *Storms* (Off/Rare/Normal/Often): group `Weather` enums = cvars `weather.frequency`/`weather.storms`, applied through `Weather::setFrequency`/`setStorms` (SX.9), muted under the *Weather* toggle. *This world* (scope 1): *Time of day* (`world.time`, readout a 24-hour clock),
  *Lock time of day* (`world.locktime`, muted under Day/night cycle), *Weather now* (`weather.now`: Clear, Overcast, Rain,
  Storm, Snow) and *Lock weather* (`weather.lock`), both muted under Weather; saved with the world at its next save
  (`SKY_CLOCK`, `WEATHER`). On the title screen a scope-2 heading says "Open a world to change its time and weather". In a
  multiplayer session (U3) the section stays and its heading's hint becomes "Temporary: this device only..." (`sm_hint`;
  the rows write local state only). `rowHint(key)` is the harness accessor. Gate: `--ui-selftest` (title-screen scope;
  in a world: time, weather, both locks through the controls, quit, reopen, read back via the cvars; the badge with
  `fm->sessionWorld` set).
- **`KeybindsMenu`** (`Classes/KeybindsMenu.{h,cpp}`) — the content of Settings' Keys tab: every rebindable action
  against its current key, a category header per group, a `TEXT` row per action (the title, "also X" as the hint, a 96 pt
  key button). `SettingsMenu` owns the panel, the bar, the touch claim and the scroll gestures, and forwards row taps (a
  capture is armed on release, so a drag that starts on a button still scrolls). While a capture is armed the screen is
  inert and any tap cancels it; the "Press a key" modal (`renderCapture`) is a second full-screen scrim.
  - **The data is not here.** Bindings live in the shared model (*The keybind model* below), and so does the armed capture
    (`eden_keybind_capture_begin`): the engine's `Input` carries touches only, so `Input_native.cpp` feeds the key to
    `eden_keybind_capture_feed()` **ahead of every other dispatch**, which stops the key you are binding also walking the
    player. Escape cancels, and therefore cannot be bound from this screen.
  - Only the PRIMARY binding is rebindable; a fixed secondary (arrow keys, right-hand modifiers) is the "also X" hint.
  - Harness: `SettingsMenu::showKeybinds()`, `keyRect(action, &r)`, `defaultsRect()`.
- **`WorldBrowser`** (`Classes/WorldBrowser.{h,cpp}`) — "Get
  Worlds": the source tabs in the bar with Featured/Recent at its right (servers only); the list with a search strip
  on top; a pane about a third wide (186 to 300 pt) with the picture, name, date, author, size, file and tags, and a large
  Download at its foot, which a progress bar and Cancel replace while one runs. `--fit-selftest` asserts at least five rows
  show on every touch device. One `TabRail` tab per SOURCE: **Archive** (the community's
  `hagg3.github.io/edenarchive` manifest), **Current
  server** (`app2`/`files2.edengame.net`) and **Legacy server** (`app`/`files.edengame.net`). The
  servers keep stock's modes as a second rail — Featured (`popularlist.txt`) / Recent
  (`list2.php?start=N&sort=2`, paged by the **Load more worlds** row) — plus server-side Search on Return; the archive
  filters its whole catalogue as you type (name, author, tags). A row tap selects (a tap on the
  selection downloads, as the menu plays); the detail pane shows the preview (`<id>.eden.png`,
  fetched 0.25 s after the selection settles), the date (an official id IS the upload's unix time;
  the only detail a row shows), author / size / tags where the archive has them, and the download's progress. **Download** streams
  through the net seam to `Worlds/.<id>.partial/download-N` (preview: `.emod-preview.png`), then **unpacks a few MB per frame** over
  zlib — gzip (multi-member), a single-entry zip (central directory trusted over a streamed local
  header) and the archive's zip-in-a-zip, up to four layers — and converts as it unpacks (S.5:
  `emod::ImportJob`, `DL_CONVERT`; no inflated `.eden` is written; an uncompressed payload must
  describe itself, `WorldFileHeader::directory_offset` inside the file). The world lands as
  `<id>.emod` or `<id>-N.emod` (never replacing a world the player already has; 64z worlds upgrade
  per Settings › World › Saves `upgrade_256z`, no prompt), is named from its own header, added as a
  `WorldNode` and selected, the download is deleted, and the browser hands back to the menu. Ids that are not
  `[A-Za-z0-9_-]` drop their entry (they become paths); names are UTF-8-cleaned before they become
  textures. Back cancels an in-flight download. Each source keeps its list, scroll, selection and
  query across tab switches and across closing the screen. **The HTTP stack is the host's** —
  `eden_net_*` (declared in `WorldBrowser.h`): `port/src/seam/Net_native.cpp` over AppleNet (NSURLSession) /
  libcurl / WinHTTP, `native/README.md`), or `NetNone` (no network: Get Worlds is not offered).
  Harness: `--browser-selftest` (offline fixtures), `--net-live-selftest`, `--shot`'s `-browser*`.
- `statusbar` instances show progress ("Loading World… 47%", "Converting World…").
  `statusbar::current()` returns the live message for a screen that draws it itself (null when nothing shows).

### The Console screen (Stage C / C.3)

`Classes/ConsoleMenu` is the one screen that runs over a **running** world: it is `Menu::console` /
`showconsole`, updated first in `World::update`'s play step and drawn after the HUD, and it claims every
touch while the play step goes on. Its layout is two: the `railFrame()` panel (Console / Variables / Help
tiles, `UIICON_TERMINAL` is the Console tile) and a top-docked strip. The singleplayer HUD console button (`Hud::rcons`, beside the gear where chat sits in a session; shown only with
Settings › Experiments › *Developer tools*, `DEV_TOOLS_ALLOWED`, default off) shows
`ART_CONSOLE` (console_button.png); the pause menu has no Console entry. That menu has eight buttons at most (Resume, Save,
Warp home, Photo, Settings, Mods, Debug, Quit), which fit a 320-point phone. See [console.md](console.md) for the
behaviour, the routing (`eden_console_menu_*`, `eden_ui_captures_keys`) and the cost notes.

**MP.7 (a multiplayer session):** the rail gains **Chat** and **Players** tiles in front (`UIICON_MESSAGE_SQUARE`, `UIICON_USERS`; the UI atlas is
now 512×512, 8×8 cells), tab ids `TAB_CHAT = 3`, `TAB_PLAYERS = 4` appended, rail order mapped by `tabOfTile`/`tileOfTab`. Chat is the
Console tab over `ChatFeed`'s lines (`srcLines()`; the label cache is flushed when the source changes) and `openChat()` is its entry
(`eden_chat_open`: T, `/`, the HUD's `rchat` button). The HUD feed and the button are `ChatFeed::renderHud` / `renderButton`, drawn from
`Hud::render`; `Hud::rchat` is claimed on the down edge like `rmenu`. Details: [networking.md](networking.md) "Chat".

**MP.8 / the home screen:** the home **Multiplayer** tile wears an amber **BETA** badge straddling its top-right corner (`Menu::renderHome`,
`MenuKit::betaTag`, `GLW::badge()`). The server list's Suggested and Show all tabs need addresses in Experiments › Matchmakers
([networking.md](networking.md) "Matchmakers"). `SettingsMenu` draws a `KIND_TEXT` row as a button that opens a prompt.

### The server menu (MPR.10a)

`Classes/ServerMenu` is the menu a multiplayer server describes ([networking.md](networking.md) "The server menu"), over the running world
like the Console: `railFrame()` without a rail, a `TabRail` for two or more tabs, a `RowList`. Updated and drawn in the Console's slot, touch claim
id 25 (`TOUCH_SERVERMENU`), every touch claimed while it is open; it closes the Console on opening, and the Console and chat keys refuse while it is up.
- **Four `RowList`s:** the tab's rows; the form; a picked field's page; the strip *The server says* under either (the answers since the last tap, at most 40% of the
  height, sized with `RowList::contentHeight()`, away while a keyboard covers the panel). List, form and page are separate, so Back finds each as it was.
- **List:** a row without an arrow sends on tap (or asks first, below); one with an arrow opens a form. The tab that can log in (else *You*, else the first) starts with
  who you are, and a masked PIN row while the name needs one.
- **Form:** a field per row with its error under the label, *Sends:* and the command as it will go, *Send* in the titlebar, enabled once it is
  complete. An optional field is grey until the one before it is filled. Return goes to
  the next typed field, then sends. The form stays open; a command flagged `moves` closes the screen so you see where you are.
- **Picked fields** (`player`, `block`, `color`, a choice) are rows with an arrow, showing the value, *Choose* or *Optional*. Their page is
  one row per option (*Leave empty* first when optional), scrolled to the chosen one, else the one in hand, and marked *Chosen* / *In hand*.
  Players are those in sight; blocks are the picker grid's stock ones with *Air*, drawn with `Hud::drawSlotIcon`; colours are *No paint* and
  the 54, named by tone and hue. Player and block pages start with a typed box (someone offline, a block the grid lacks). The id or name is what is sent.
- **Are you sure:** a command flagged `confirm` goes through a `GLDialog` (*Send* in the danger tone, *Cancel*) that says the player or zone and the
  whole command: on tap when it has no fields, else on *Send*. Closing the screen takes the question with it.
- **Server text** can be any length: tab labels are cut to their tile, titles to the bar, the rest wraps or is clipped by its row.
- **HUD button** `Hud::rservermenu`, right of `rchat`, `ART_SERVER_MENU` (`server_menu_button.png`), only while the server offers a menu; claimed on the
  down edge like `rchat`. Key `serverMenu` (O; it closes the screen too) and a controller action of the same name, unbound: every button has a job.
- Pages `session-menu-*` for `--shot` / `--fit-selftest`: asking, login, list, form, keyboard, the pickers, the question, and one menu at every cap.

### The Mods screen (K.3-5 / K.3-6)

`Classes/ModsMenu` (`Menu::mods` / `showmods`, `Menu::openMods()`; updated and drawn in the slot of `showbrowser`, touch claim id 20) is
WorldBrowser's shape: a bar (Back; title or `TabRail`; *Install from file...* and *Settings*, or *Refresh*), then list + scrollbar beside a pane with the selection's actions at its foot: a large *Turn off/on*, then *Up* and *Down* (arrow icons) and *Remove*. Opened by the home screen's
**Mods** button (control key `home.mods`). Escape = a row of `Menu::back()`
(`Classes/Menu.cpp`, QA.22). No text input anywhere on it, so the touch keyboard cannot cover anything.

- **Installed** (always): `ContentPack::scanPacks(documents, &lines)` on open and after every change, one row per pack folder (name, else id,
  else folder; right-hand word On / Off / Refused / Skipped). The pane's buttons act on the selection: *Turn off/on* (`setPackEnabled`), *Up*/*Down*
  (`movePack`; `--packs=` rows are fixed and the detail pane says so), *Remove* (`removePackFolder` behind a `GLDialog` naming `Packs/<folder>`);
  a Refused pack has Remove only. The bar's *Install from file...* (desktop and Android: `eden_pick_zip_*` in `Input_native.cpp`, SDL's open-file dialog or Android's picker;
  iOS/Android report it unavailable and the button is not drawn; the result goes to `PackInstall::installZip(path, docs, "")`; a zip older than the installed pack asks first, below). Over the pane's buttons:
  "Changes apply when a world opens" until an action replaces it with its outcome. The pane above that: id/version, the loader's `why` (amber, ahead of what a short pane cuts), folder, state + block count,
  requires/conflicts, then the validator lines (errors red, `warning:` grey). K.8-6: a pack with scripts also gets
  "Runs scripts (N files)" (the row says "..., Scripts"; a Get Mods entry says "Runs scripts" when the catalogue entry has `"scripts": true`) and, from
  `ModScript::lastReport()`, "Scripts stopped: <reason>" or "N script errors. Last: file:line: message". The report is kept when a world closes
  (`closeAll()` snapshots it), so the main-menu screen shows what the last world's scripts did; it is empty before any world has run scripts.
- **Settings page** (K.7-2b): the bar's *Settings* button (enabled for an installed pack whose `pack.json` declares `"settings"`) swaps the list and pane for a form page (at most 900 pt wide): Back, "<pack> settings", a `GLW::RowList`, and a line under it ("Saved as you change them..." or a save failure). Every change is saved at once (`ContentPack::saveSetting`, `Packs/.settings/<id>.json`; [content-packs.md](content-packs.md) "Setting values"); a text row opens `GLDialog::prompt` (Save/Cancel) with the current text. Back or Escape goes up a level: from a choice page to the settings, then to the list (`ModsMenu::back` closes the page before the screen). A choice of more than four options opens its own page, titled "<page> > <label>".
- **Get Mods** (K.3-6): the tab rail exists only while the setting `mods_catalogue_url` (Settings > Experiments > *Get Mods catalogue*, a
  `KIND_TEXT` row; http/https only) is non-empty (K.3-8: it defaults to `https://hagg3.github.io/emod-packs/index.json`). The catalogue is `eden_net_fetch(url, NULL)` on first show / *Refresh*, parsed by
  `PackInstall::parseCatalogue`; rows say "Installed" by id and the detail pane "installed vX". *Install* downloads to
  `Packs/.download.partial` (progress bar, polled per frame, *Cancel* in place), then `installZip(partial, docs, entry.sha256, entry.id)` (a zip holding another pack's id is refused); the partial is
  always deleted and a failure shows `error` plus the validator lines. An install that would replace a newer pack (`Result::downgrade`) changes nothing and opens a
  `GLDialog` ("Install older <name>?": *Install older version* / *Keep the installed one*); a download is kept as `Packs/.download.downgrade` until answered. No catalogue host exists yet.
- **World entry notice**: `World::modsNoticePending` (set where `loadMods` runs, never in a session) is consumed on the first non-wait frame;
  any `ContentPack::worldMods` entry that is not loaded makes one status toast "This world uses mods that are off or missing: a, b".
- **Multiplayer**: `EdenMpServerRow::usesMods` (INFO `mods=` present; `modsCompatible(info, "")` false) makes the server row read "Uses mods"
  and `ServerListMenu::join` refuse with the toast "This server uses mods (not supported yet)" before any connection.
- Gates: `--ui-selftest` (`mods_ui_checks` in `mode_ui.cpp`: open, select, toggle, move, remove with confirm, install from file, tab hidden /
  shown, catalogue bytes via `ModsMenu::feedCatalogue`, failed download leaves no partial; the settings page: toggle, slider, choice and text rows write the file, Back, a hand-broken value reads as the default, reinstalling the zip keeps the file; `--ui-mutate=settingsinpack` stores the file in the pack folder and must FAIL it); `--shot` pages `mods`, `mods-settings`, `mods-skipped`,
  `mods-refused`, `mods-get` (`TESTERS/k3/`: desktop 1280x800, iPad `--window=1024x768 --touch-profile`, phone `--window=844x390 --touch-profile`).

### Pause-menu Mods page (K.7-3b)

The pause menu's *Mods* button (`PM_MODS`, between Settings and Quit; `Hud::rmods`) is laid out only while
`ModScript::modsPageAvailable()`: a world is open (not a multiplayer session) and a loaded pack declares settings in
`pack.json` or has an `eden.on("menu")` handler. Tapping it closes the pause menu and opens `ModMenuScreen` with serial
`ModScript::MODS_PAGE` (-1) and an engine-built spec: title *Mods*, no `Mod: <pack>` footer, one tab per such pack (at most 8,
the pack's name; TabRail), each tab an *Open* button row (only with a `menu` handler) then the pack's settings (toggle, slider,
choice as themselves; text as a button showing the value, edited through `GLDialog::prompt`). Back / Escape return to play.
`drainChanges` hands the page's changes to `ModScript::modsPageInput` instead of `menuInput`. A change is saved at once
(`ContentPack::saveSetting`) and queues the pack's `setting` event; a drag inside one step saves and fires nothing. Gate:
`--lua-selftest` leg 28.

### Script menus (K.7-3a)

`Classes/ModMenuScreen` draws a script's `eden.menu` ([scripting.md](scripting.md) "Menus"): the Console's shape (a
`railFrame()` panel over the running world, scrim, Back at the titlebar's left, the title centred, a `Mod: <pack>` footer at
its right) with a `GLW::RowList` for the rows. Two or more tabs that all have an icon are an `IconRail`; otherwise two or
more are a `TabRail` across the top of the content (the content then takes the rail's width), and one tab has neither.
Updated and drawn in the Console's slot of `World::update` / `render` (after the Console; a `GLDialog` draws over it), touch
claim id 23, every touch claimed while it is open. One at a time across all packs; opening it closes the Console, and the
Console key and chat refuse while it is open (`eden_console_menu_toggle`, `eden_chat_open`). `eden_ui_captures_keys()` and
`eden_ui_wants_cursor()` answer 1 while it is open, so no key walks the player. Escape is a row of `Menu::back()` in play,
after the server menu's (`ModMenuScreen::back`: closes, then `ModScript::menuClosed`). Focus: `Focus::screen(owner, NULL, true)`, Back and every
enabled row is a Tab stop in row order (an ITEM row is its own `FI_BUTTON` stop with a ring; RowList's other kinds register
their controls), Return taps the focused one; nothing on touch.
A screen of the game's own uses it too: `Spec::pressed` takes the taps instead of `ModScript`, and `Row::pictureH` with `setPicture()` gives a row a
picture (the prefab list, player-input-camera.md "Prefabs").

- Gates: `--lua-selftest` leg 27 (open, the clock runs, a tap's edit lands that frame, `m:set`, values, busy, caps with paths, Tab
  order + Return on a pointer profile, no ring or tint on touch, Back / Escape / `m:close` with `on_close` once, the world's close);
  `--shot` / `--fit-selftest` pages `mod-menu` (every row type), `mod-menu-rail`, `mod-menu-tabs` (opened directly with a C++ spec).

### Script HUD panels (MX.3a)

`Hud::renderModHud` draws the panels of scripts' `eden.hud` ([scripting.md](scripting.md) "HUD panels"), at the top of
`playRect()` between the corner buttons and the tool column, only while nothing is over play. Words are menu-sized
(`TXT_BTN`, OS points), not HUD units. `Hud::modHud` records what the last frame drew, and `placeUseButton` keeps the
touch Use button off the panels.

### The map (`Classes/MapScreen`, `Classes/MapTiles`)
A play-only screen over a frozen world, like Settings: `World::update` runs `MapScreen::update` and nothing else while it is open. It is there while
`BuildTools::available()` (Settings › Experiments › *Building tools*, and not in a session): the pause menu's *Map*, key `map` (M), or a controller
button of your choice. A tap picks a block and shows *Teleport here* and *Save this place*; `Terrain::warpToPoint` does the rest, then the player is put on
the surface that was really loaded (the generator's may be a few blocks out), or at the top of water. Escape and B let go of the spot first, then close.
On a controller the stick or D-pad moves the map, LT / RT zoom, X finds the player (or saves the chosen spot), Y lists the places and A picks the block under the cross.
`GLW::Focus` holds only the cross or the spot's buttons, so the title bar's buttons are not drawn then.

**Saved places** (`Classes/Places`; `Classes/PlacesMenu`, the list behind *Places*, a `ModMenuScreen` over the map) are up to 64 named spots, kept in
the world's file (`PLACES`, [emod-file-format.md](emod-file-format.md)). *Save where you are* keeps the feet and view exactly; a spot tapped on the map is kept on
top of what is there. Each is a blue pin; a tap within a finger of one chooses it and offers *Go to*. `Places::go` warps, puts the player on the exact
spot, lifts them out of anything built there since, and starts flying if there is nothing within 4 blocks below (only with *Allow fly*).
A change is saved with the next save of any kind, and is reason enough for an autosave. The list is read again by every warp, so nothing may hold a
reference into it across one.

`MapTiles` makes the pictures, on the main thread, only while the map is open, for 10 ms a frame. A surface is made in small steps
(checksums, saved columns, the cache record, loaded and generated columns, colours) with the clock asked after each, so new work there is a step, not a loop. North (-z) is up.
- A **tile** is 256 × 256 pixels of 2^level blocks (levels 0–4), a texture; a **surface** is 256 × 256 blocks (`top`, `type`, `paint`), what it is
  built and cached from. At most 24 tiles are held on `mobile_low` (6 MB) and 64 elsewhere, but never fewer than the view needs; closing frees everything.
- A column's surface comes from the loaded area, else its saved record, else `horizon::Generator`. So edits not yet saved show, and the
  surface rule and the colours are the horizon's (`horizon::surfaceOf`, `horizon::Palette`), mod blocks included.
- **`map.cache`**, beside the world, keeps the surfaces read from saved columns (never the loaded area): append-only, `EMODMAP1` then records of a
  32-byte head and a zstd frame. A record's tag is a hash of its columns' record CRCs, so an edit saved by the game or by another program rebuilds just
  that surface. A damaged, foreign or missing file is built again, and one that is over half waste (past 4 MB) starts over. Safe to delete.
- Gate: `--map-selftest`.

### Lists and scrolling
- **`GLW::ScrollView`** scrolls by points: `offset()` runs from 0 to `maxOffset()` and stops dead at both ends. A
  screen calls `update(etime)` once a frame, gives it the rows (`setRows` / `setRowHeights`) and the bar's rect, and
  draws rows `shownFrom()` up to `shownTo()` at `rowOffset(i)` (snapped to device pixels) between
  **`GLW::clipTo(view)`** and `clipOff()`. `first()`, `visible()` and `wholeRow()` count only rows that show whole.
- **Touch:** the content follows the finger past an 8 pt slop; on release it glides at the speed of the last tenth of
  a second, dying away with a time constant of 0.325 s, the same path at any frame rate. A touch that lands on a
  glide stops it and presses nothing. There is no bar column (`GLW::barColumn()` is 0): a 3 pt marker lies over the
  list's right edge while it moves and fades after. **Mouse:** the scrollbar (thumb drag, a track click pages) and the
  wheel; a notch is one row.
- **The clip:** `R::setClip` (`port/docs/renderer.md`) hides the pixels, and inside `clipTo` a control's hover, focus
  rect and recorded hit box are cut to what shows. A screen's own touch code is not: test the touch against the list's
  rect as well as the row's, or a row can be pressed through its hidden part.
- A screen with a pool of row widgets keys it by `index % pool`, so a row keeps its label and its focus identity while
  the list moves.
- Gates: `--ui-selftest` (drag, wheel, bar, flick, a tap during a glide, a cut row), `--fit-selftest` (no screen clips
  outside a 2D bracket).

## Keyboard focus and hover (UX.7)

`GLW::Focus` (`Classes/GLWidgets.{h,cpp}`) is the kit's focus model. There is no per-screen list of
controls: **every kit control's `render()` registers itself** (rect + kind), and the keys act on what the
top screen drew last frame.

- **Opting in is one call** at the top of a screen's `render()`: `GLW::Focus::screen(this, &defaultButton)`.
  The last `screen()` call of a frame wins (painter's order), so a `GLDialog` over a screen, or Settings
  over the pause column, takes the focus without the screen under it knowing. Controls drawn under another
  owner are not focusable and not hovered. `keys = false` (the Console) gives the keyboard hover only: its code
  field owns Tab and the arrows. A controller navigates it like any other screen. Wired: home, My Worlds, About, Settings (+ Keys), New World, World Properties,
  Mods, Get Worlds, the server list, its form and Connecting window, `GLDialog`, the pause menu, the Console, and the block and colour pickers (controller only, below).
- **Keys** (from `Input_native.cpp`, only while the cursor is free and a keys screen is up; they then win
  over play bindings such as Space = jump): Tab / Shift-Tab step through the stops, sorted top to bottom
  then left to right; a list's rows, a `TabRail` and an `IconRail` are **one stop each**, entered at the
  selected member. Arrows go to the nearest control that way, one on the same line first; a list or tab strip is entered at its
  selected member. Inside a list Up/Down take the next line, **select** a list row (a row already selected is not
  tapped: that would open it) and scroll at the edge (then leave the list when there is no more to show), and
  Left/Right stay on the line; Left/Right on a `Slider`
  changes the value. **Return** activates a focused button, otherwise the screen's default button
  (Play, Join, Save, Download, Resume, a prompt's or a one-button dialog's button 0); **Space** activates
  the focused control. A two-button confirm has **no** Return default (Delete / Cancel needs a focused
  button). Escape is not Focus's: the back chain keeps it.
- **Activation is a synthetic tap** on the control's rect (`eden_input_pointer_event`, identity -24, down
  and up two frames apart), the trick the HUD keys already use, so a screen's claim protocol runs unchanged
  and there is no second action path. Scrolling calls the list's `ScrollView` directly. A control cut off
  by its list's edge is scrolled whole into view first and tapped a frame later. So a new kit screen gets keyboard
  navigation from `Focus::screen()` alone, provided it acts on taps.
- **In a text field** every key is the field's (the text seam); a non-code field hands Tab, Shift-Tab
  (`EDEN_TEXT_KEY_BACKTAB`), Up and Down to `Focus::key()`, which blurs it and moves on. Tab onto a field
  taps it, so the screen's own focus rule (keep-visible rect, keyboard kind) applies.
- **A ScrollView's `render()` adopts** the controls drawn since the previous one that sit beside its bar and
  left of it (that is how Up/Down know which list to scroll): draw a list's rows before its `ScrollView`.
  A row a screen draws itself (the server list) calls `GLW::Focus::row()` after its background.
- **The ring** is 2u of `--eden-green-700`, 2u outside the control (inside a list row), drawn by the
  control's own `render()`. It shows only after a navigation key and goes at the next click or touch. While a
  controller is in use it shows as soon as a screen opens: on the field with the caret, else the default button,
  else the first stop, without tapping or selecting anything.
- **A controller** feeds the same model from `gamepad_menu_tick()` (`Input_native.cpp`); no screen has pad code. The
  D-pad or left stick is the arrows (repeating after 0.4 s, 10 a second), A is Space (never Return, so it can't press
  what is not highlighted), LB / RB are `K_PREVTAB` / `K_NEXTTAB` (the topmost tab strip, no wrap), and the right stick
  scrolls through `eden_ui_take_scroll()`. Its highlight never goes out while a screen is up:
  - It starts on the caret, else the control `Focus::screen()`'s `first` names, else the default button, else the top of
    the list. A dialog with two buttons or a danger button starts on its last one, the safe one.
  - Leaving a screen puts it back on the control that opened it (`Focus` keeps the owners under the current one).
  - A screen that shows something else under the same owner (a tab, a page of choices, the next dialog) calls
    `Focus::restart(owner, at)`: `at` is the row to highlight, none = the top.
  - A control that goes away hands it to the nearest one left in its list.
  - Arriving on a text field does not start typing (a phone would raise its keyboard); A does. New World and the server
    form don't take the caret on open, and the Console's buttons don't give it back.
- **Hover** is a TINT wash (lime; white on a toned button) in each control's `render()` while
  `eden_ui_pointer()` reports the mouse inside its hit box: cursor free, no button down, last input not a
  finger. Pressed, selected and disabled controls do not tint.
- **Touch shows neither.** On the touch input profile (`GLW::touchFloor() > 0`) there is no ring, no tint
  and the keys are not consumed, except that a controller in use (`eden_pad_in_use()`) brings the ring and keys back.
- `Focus::frame()` runs once a frame from `eden_native_input_tick()` (before `World::update`): it swaps the
  collected list in, ends a pending tap, then acts on queued keys. A harness mode that does not run the
  input tick (`--shot`) therefore draws no ring and no tint, except its `menu-focus` page, which steps the
  model by hand.
- Gate: `--ui-selftest` (pointer: hover counts, Tab order on My Worlds, wrap, arrows move
  `selected_world` and scroll, dialog focus, Tab cycles, the New World field, Settings Space/Right, Return
  plays; `--touch-profile`: zero rings, zero tints, keys untouched). Headless has no pixels, so the touch
  leg asserts the kit's ring/tint draw counters (`Focus::debugCounts`) rather than a pixel. `--gamepad-selftest` sweeps
  every screen with a virtual controller: the D-pad must reach every control that registers, the hint bar must be clear of
  them all, and B must leave. A new
  row in `Menu.cpp`'s `kScreens[]` fails it until the sweep's `kOpen[]` can open it.
- **The pickers** (`Hud::renderBlockScreen` / `renderColorPickScreen`) register their cells with `Focus::button`
  (ring outside the cell) under `keys = false`, so the keyboard and mouse keep their own picker controls. The
  highlight opens on the current block or colour. A is the usual synthetic tap on the cell, so `handlePick*` runs
  unchanged. `Focus::sideways` hands Left / Right to `Hud::pickerSideways`: off a row's end the block picker turns
  its page and the highlight enters from the other side. During Block-TNT's second pick only the cells it takes are
  registered. LT / RT turn pages and X puts the highlighted cell in the slot being chosen for, else the selected one
  (`Hud::pickerAssignFocused`; into the selected slot it also becomes the hand); B or Y closes.
- Not done: the HUD's own buttons are not kit screens and have no focus or hover.

### Button pictures and the hint bar
- **Pictures** are cells of `media/ui/pad_glyphs.png` (`port/tools/pad-glyphs.py`, which also writes `Classes/PadGlyphs.h`),
  one set each for Xbox, PlayStation and Switch. `eden_pad_kind()` (`Input_native.cpp`) picks the set from SDL's type of
  the pad, a face button's from what is printed on it; an unknown pad is Xbox, and the *Button pictures* row overrides it. Face
  buttons go by position: the bottom one selects on every pad.
- `GLW::padGlyph("jump")` asks by action, so a rebind changes the picture; `padGlyphOf(code)` is for a menu's fixed
  buttons. -1 = no picture (unbound, a paddle, PlayStation's Share): show `eden_padbind_code_label()`. `drawPadGlyph()` draws
  at a whole number of device pixels a texel, about 16 OS pt; `Button::setGlyph()` and `RowList::Row::glyph` put one on a button.
- **The hint bar** is drawn once a frame by `Focus::drawHints()` at the end of `World::render`, only while a pad is in use
  and a `Focus::screen()` is up. A, B and LB / RB come from what the screen draws (on a slider, Left / Right *Change*). After
  `screen()`, a screen calls `Focus::hint(PAD_X, "New world", &create)`: that names X **and** makes X tap that control
  (`K_SECOND`), and both are gone while the control is disabled or not drawn. `hint(PAD_B, "Close")` renames, NULL removes; `PAD_LB` names LB and RB together.
  Settings gives X nothing, because its *Defaults* resets without asking. What does not fit is dropped from the end.
- **Typing with a pad** is the system's keyboard where there is one. Where there isn't (`eden_screen_keyboard()` is 0), the
  bar says *Use a keyboard to type* in place of A while a field has the caret. Nothing needs the field: New World has a name ready.
- **Hints in play** (`Hud::renderPadHints`), only while a pad is in use and *Button hints in play* is on: the
  `hotbarPrev` / `hotbarNext` pictures at the ends of the hotbar, and a row of up to three hints (Mine; Build, Paint or
  Burn as the hand has it; Pick) above the strip at the bottom of the screen, below it at the top. With the hotbar off the
  row stays at the bottom. An unbound action has no hint. None with the HUD hidden or in a menu or picker; an empty hand has
  only the wheel's. `Hud::padHints()` says what was drawn (`--gamepad-selftest`). The *Use* hint is separate: player-input-camera.md "Use".
- **Controls card** (`eden_pad_card_show()`, `Classes/Hud.cpp`): a `GLDialog` with `setPadList()`, two columns of button
  picture and name, read from the live bindings (the sticks and Start are fixed). `gamepad_tick()` opens it once, the first
  time a pad is in use in play (stored marker `pad_card_v1`); *Settings > Controls > Controller > Controls card*
  (`gamepad_card`, the one `KIND_ACTION` row) opens it any time. With *Fullscreen* on, off the touch profile, it also offers
  *Bigger text*: one step up *UI scale*, then the card again.
- **Tool wheel** (`Classes/ToolWheel`), on the `toolWheel` button (D-pad down): paint in the last colour, build with the last
  block and *No tool* in the top half; whole, half and quarter blocks and the building tools (`TOOLS`) in the bottom half. With their setting
  off, or in multiplayer, the sizes or `TOOLS` are not there; the top half keeps its places, so a flick learned once stays right, and the bottom
  half shares its room (`ToolWheel::angleOf`). The tool in hand and the
  size in use have a lime border. It takes no input itself: `pad_wheel_tick()` (`Input_native.cpp`) opens, aims and
  closes it, and `World`'s update runs on.
  - The press opens it. **Let go within 0.2 s, it stays open** (the D-pad and the left stick share a thumb): A takes the item
    aimed at, B or the button again closes. **Held longer, letting go takes** it. The aim outlives the stick's return to
    the middle by 150 ms, so a flick counts; after that a centred stick takes nothing.
  - While it is open the right stick aims instead of looking, walking goes on, mining stops, A and B neither jump nor crouch, and
    every other button but the menu's waits. A menu or another input taking over closes it. After it closes the stick turns the view
    again once it has been at rest, or after 0.3 s.
  - `ToolWheel::choose()`: paint and build select the hotbar slot that holds the item (`Hotbar::select`), else set the mode and leave
    the bar alone. A size is set, not cycled (`Hud::setBuildDiv`), and keeps the tool; with an empty hand it arms build.
  - *No tool* is `MODE_NONE`: no hotbar, no crosshair, and the triggers do nothing. The hints then show the wheel's button alone (*Tools*).
    The first LB or RB takes the selected slot again without stepping (`Hotbar::scroll`, so the mouse wheel too).
  - It opens with an empty hand, not with the HUD hidden. It is laid out in `Hud::playRect()`, clear of the hotbar and its
    hints, whose row says *A Take, B Cancel* meanwhile.
- **The tool's menu** (`toolMenu`, Y; `Hud::openToolMenu`): the colour picker with paint in hand, else the block picker. It asks
  `eden_build_tool_mode()`, because mining sets `mode` to `MODE_MINE` with paint still in hand. In either picker LB / RB open the other
  (`Hud::switchPicker`). Closing without a pick returns to `Hud::pickerBack`, the mode it was opened from, an empty hand included.
- **The hint bar's room:** lay a menu window out in `menuRect()`, the safe rect less the bar while a pad is in use. Over play
  (the pickers, the Console's strip) `hintsUnder(panel)` puts the bar under the panel, clear of the hotbar.

## Common pitfalls
- Layout constants are absolute points written for specific devices; the port derives the point
  space at run time (*The point space* above), so test with `--shot`, `--display-selftest`
  and `--touch-selftest --touch-profile` rather than per device (`IS_IPAD` still means "2× UI
  scale", see [conventions-and-pitfalls.md](conventions-and-pitfalls.md)).
- A `Label` owns its textures; anything that builds a string `Texture2D` itself must free it when the string changes.
- The HUD directly mutates gameplay globals (`blocktype`, `goldencubes`,
  `block_paintcolor`) that Terrain reads mid-edit.
- Menu and game share the GL context and `Resources` texture slots; menu textures are
  unloaded during play (memory), so any menu code reachable in-game must not touch
  them.

## Safe vs. risky to modify
- **Safe:** layouts, adding buttons/modes following existing patterns, statusbar
  messages.
- **Caution:** touch-consumption ordering vs. Player, `genColorTable` (changes every
  painted block in every saved world!), texture load/unload pairing across
  menu↔game transitions.

## The keybind model

**Where it lives:** `port/src/seam/Settings.cpp`, in its own `KEYBINDS` section; `KeybindsMenu`
(the Keys tab) is its one front end since the web build (and its DOM Keys tab) retired. Read that section's header comment before
changing anything here; the summary:

- **A binding is an integer: the key's USB HID usage ID.** SDL3's `SDL_Scancode` values *are* those
  IDs (the retired browser's `event.code` strings were a 1:1 renaming of the same table). An int below 512 is exactly representable in a float and persists as an `NSNumber`.
  `port/src/seam/Input_native.cpp` carries `static_assert`s on the scancode/HID identity, so an
  SDL that renumbered would break the build rather than silently rebind every keyboard.
- **`kKeyNames[]`** is the one place the key's spelling, the HID number and the display label are
  related.
- **`kKeybinds[]`** is the action table: id, label, group, default primary, and a fixed secondary.
  Every row is offered on every host.
- **These are NOT `kSettings[]` rows.** The stage plan called for a `KIND_KEY` row type inside
  `Setting`; a keybind carries fields a float row has no place for, and `min/max/step/def`
  would all be dead weight. `KIND_KEY` exists as a kind constant for row dispatch, not as a member
  of `kSettings[]`. `eden_settings_reset_all()` resets both tables.
- **Conflicts are allowed, deliberately.** Ctrl ships bound to *both* `flyDown` and `crouch`, so a
  "clear the other binding" rule would fight the shipped configuration on the first rebind. The
  lookup is therefore an iterator (`eden_keybind_action_after(prev, code)`), and every caller must
  walk it rather than stop at the first hit.
- **One-time reset (`use_key_v1`).** E is *Use*, so the block picker's default is Q. The first load
  without the marker returns the stored `blockPicker` key, and any other binding stored on Q or E, to its default;
  a rebind made after that stays, and an action put on E then shares it with *Use*.
- **Gate:** `./build/eden_native --keybind-selftest` asserts both directions of a rebind — that the
  new key works *and* that the old one has stopped — because a test of only the new key would pass
  against an input path that still had its hard-coded `switch (sc)` and merely also consulted the
  model. It measures "stopped" against an unbound control key rather than a fixed epsilon, since a
  flying player drifts and the drift is a property of the world, not of the binding.

### Controller buttons
`kPadbinds[]`, beside `kKeybinds[]` in `Settings.cpp`, is the same model for a controller (`eden_padbind_*`), stored as
`padbind.<action>`; an action both devices have keeps one name, and the console calls them `pad.<action>`. What differs:
- **A code** is an `SDL_GamepadButton` value (asserted in `Input_native.cpp`) or `EDEN_PAD_LT` / `EDEN_PAD_RT`. A is 0, so
  unbound is `EDEN_PAD_NONE` (-1).
- **Start is fixed:** it always opens the pause menu (`eden_padbind_fixed()`), can't be bound to anything else, and cancels
  a capture. B, Start and Back keep their menu jobs whatever they are bound to in play.
- **Capture** (`eden_padbind_capture_*`) takes the next press, a trigger included. The button the action already has clears
  it, which is how a player frees one that two actions share. It gives up after 5 s, since the controller may be gone.
- **The screen** is Settings › Controls › *Controller* (`kPages[]` id `controller`): its `kSettings[]` rows, then a button row
  per action, built by `SettingsMenu::buildRows()`. While a pad is in use a row shows its button's picture. A row says which other actions share its button. *Defaults* resets the
  page's rows and all the buttons. Harness: `SettingsMenu::padRect(action, &r)`.
- **Gate:** `--gamepad-selftest`.

## Fly buttons (FM.3)
Bottom-right row, right to left: **jump**, **crouch**, **fly-cycle**, 10 pt apart (`flyGap` in
`Hud::layoutForScreen`; `inbox2/3` add 4 pt slop per side, so a gap under 8 made hit rects overlap).
Hit rects equal the render rects (jump's still runs on to the screen edge). While `FLY_MODE`
(Fly or Noclip) the jump slot is **Fly up** and the crouch slot **Fly down** (shown even with
Crouch off): the touch sets the frame-derived `hud->m_flyup/m_flydown` instead of `m_jump/m_crouch`
and `Player` ORs them with the keyboard `FLY_UP/FLY_DOWN`. The old tap-latch on the fire/pickaxe
buttons is gone: they no longer move y. The cycle button (`rflyhit/rflyrender`) exists only when
*Allow fly* is on and the menu is closed; a tap (claim on down, act on release, like `rchat`) calls
`fly_cycle_state()`. Its picture is
`fly_off.png` (grey wings), `fly_on.png` or `fly_noclip.png` (a ghost), on jump's round button.

## Version tag
`GLW::drawVersionTag()` (GLWidgets.cpp) draws "Emod <version>" (white, 1u black shadow; size `textPt(14, FACE_DISPLAY)`, so never under 15 OS pt) in the top-left
corner: from `Menu::render` on the home screen only (every other menu screen has its bar there) and at the end of
`Hud::render` (hidden with the UI and in camera mode), where `drawVersionTag(xOffset)` moves it right of the corner buttons (menu gear, then chat/console, then the server menu). The touch jump button is not drawn when `!eden_profile_touch_chrome()` (its hit rect stays: Space drives it). The string is `EMOD_VERSION_STRING`, defined by
`native/CMakeLists.txt` from the repo-root `VERSION.txt` (fallback "dev"); the iOS Info.plist takes the
same value. Change it with `./bump-version.sh`. (Not `VERSION`: on case-insensitive filesystems
`#include <version>` finds it.)

## Hide-HUD and screenshot keys (H.5)
Two native-only `kKeybinds[]` rows (`Settings.cpp`): **F1** `hideHud` flips `hud->hideui`
(`Hud::render` already skips the HUD when set), **F2** `screenshot` sets `MODE_CAMERA` + `take_screenshot`
so `Hud::render`'s camera branch takes the shot, flashes, plays the shutter and returns to build mode
(one path with the on-screen camera button). 

**Atmosphere settings (Stage AT.1a).** Gameplay › *Weather* (`weather`, default off; `eden_weather_enabled()`), Video › *Atmosphere* Off/Low/High/Custom
(`atmosphere`; default High, seeded Off once on Air 2-class iOS; one of the Graphics preset's knobs: Low Off, Default the device default, High High)
and Video › *Reduce flashing* (`reduce_flashing`). A tier change writes seven element rows (group `Atmo`, drawn on the Video › *Atmosphere details* page (SX.5, `kPages[]` id `atmosphere`), cvars `atmo.precip`, `splash`, `clouds`,
`height_fog`, `ambient`, `water_tint`, `halos`) from `kAtmoTier[]` in `Settings.cpp`; the renderer reads `eden_atmo_element(AT_*)` (the `AT_*` enum is in `Classes/Weather.h`, QA.25; insert new elements before `AT_COUNT`),
which is 0 whenever the tier is Off (callers do not re-test `eden_atmo_tier()>0`; the High-only `>=2` tests stay, because a Low tier can carry a hand-set High-only row). SX.5: editing an element row so the seven match no tier sets the tier to *Custom* (3; `eden_atmo_tier()` clamps it to 2 so Custom gates like High and the rows decide); restoring a tier's rows snaps it back (`eden_atmo_sync`). Custom drops the Graphics preset to Custom. `--atmo=off|low|high` and `--weather=off|clear|overcast|rain|snow|storm` override for one run (not stored);
`--stage1`, `--scene-shot` and `--sky-shot` force both off unless given. Gate: `--weather-selftest=settings`.

**Day/night cycle (Stage DN).** Experiments › *Day/night cycle* (`day_night_cycle`, default off) and *Day length*
(`day_length`, 10/20/40/60 min, default 20; `Settings.cpp`). While on, the sky brush shows a status-bar toast
(*"The day/night cycle is on: it sets the sky…"*, `Player.cpp`) and paints nothing. World Properties › World has
*Lock time of day* (Emod worlds; `WorldProps.skyLocked`/`skyT`, written as `SKY_CLOCK` in the Save batch; the live
clock if that world is open). AT.1c adds *Lock weather* the same way (`WorldProps.weatherLocked`, `WEATHER` flag bit 0, `WP_WROTE_WEATHER`). LM.2 adds *Lamp light* (Legacy / New Dawn; `WorldProps.lampMode`, `LIGHTING` record 14, `WP_WROTE_LIGHTING`): a pick writes origin 1 in the Save batch and, if that world is open, switches the profile at once (`light_setWorldProfile`). LM.3's Settings › World › *Auto-detect lamp light* (default on; read at the next world open) decides what a world with no pick opens in. Look and clock: `docs/lighting-liquids-effects.md`.

**Camera view (H.12).** Experiments › *Camera view* (`camera_view`, enum First person / Third person /
Third person (front), default first) and a native-only `kKeybinds[]` row **F5** `cameraView` (Interface)
that cycles it. The key goes **through** the setting (`eden_cycle_camera_view`, `Settings.cpp`), so the
live `CAMERA_VIEW`, the Settings row and the persisted value never disagree; touch devices use the row. No
gamepad binding. Engine side: [player-input-camera.md](player-input-camera.md) § Camera.

## Debug menu (`Classes/DebugMenu.{h,cpp}`)
Experiments › *Developer tools* (`developer_tools`, which sets `DEV_TOOLS_ALLOWED` (the console button and the Debug menu), default off; it replaced the separate `dev_console` and `debug_menu` rows, and a prefs file with either old key on turns it on once) adds **Debug** to the pause menu
(`PM_DEBUG`, `Hud::rdebug`, before Quit; hidden in a multiplayer session, like Save). It closes the pause menu and
shows a paged `GLDialog` (the button cap `GLDIALOG_MAX_BUTTONS` is 8 for it): each button acts, then re-shows its
page with the result in the body, so the world is frozen under it like any dialog and Escape is Back / Close.
Most actions are console lines run through `Console::run` (the body shows the last line printed, errors too) or
`Console::cvarSet`, so they obey what the console does (`weather.now` needs Gameplay › *Weather*).
- **Screenshot**: *Shot now* / *Shot in 5 s* queue a shot that `DebugMenu::tick` (from `World::update` in play, after
  the Console) fires a few frames after the dialog and pause menu are gone, through the F2 path (`MODE_CAMERA` +
  `take_screenshot`); `Hud::render`'s camera branch then calls `DebugMenu::captureNow()` instead of `takeScreenshot()`:
  the whole drawable, no 3:2 crop or downscale, no HUD, to `<Documents>/Screenshots/emod-YYYYMMDD-HHMMSS.png`
  (the world thumbnail is untouched). The path and the pose go to the console scrollback and stdout (`[debug]`).
  *1280x720 px* / *1920x1080 px* size the window so its drawable is that many device pixels
  (`eden_window_set_pixel_size`, desktop and not fullscreen/maximized); *Open folder* is `eden_reveal_folder`
  (`SDL_OpenURL`, desktop). Those seam calls and `eden_clipboard_set` live in `WindowState_native.cpp`.
- **Time & weather**: dawn (`world.time 0.27`), `noon`, dusk (`world.time 0.73`), `midnight`, `timefreeze on|off`, and
  *Next weather* steps `weather.now` Clear → Overcast → Rain → Storm → Snow.
- **Player**: Fly / Noclip cycle through `fly_set_state` (ignores Gameplay › *Allow fly*), `heal`, `gold 100`, `save`.
- **View**: HUD on/off (`hud->hideui`, as F1), `video.camera_view`, `video.fov` presets 60/70/80/95/110, `atmo.clouds`.
- **Copy pose**: `--at=X,Y,Z --look=YAW,PITCH` (Player `pos`/`yaw`/`pitch`, the harness's pose flags) to the clipboard
  and the console, so a frame found by hand can be re-shot by a deterministic mode (`--sign-shot`, `--pass-probe`).
Gates: `--ui-selftest` (the button appears only with the toggle, opens the dialog, *Shot now* returns to play) and
the windowed `--shot` tour (`pausemenu-debug`, `debug`, `debug-shot` pages, then a real PNG; it prints
`[eden-shot] debug screenshot <path> (<bytes> bytes)`).

## Strings, tones and hint colour (UX.4)
- **Sentence case** for every label and title except proper names (`My Worlds`, `Get Worlds`, `Get Mods`, `About Emod`): `port/tools/ui-string-gate.py` fails a Title Case literal on a `setLabel`/`.set`/`setTitle` line or one marked `// ui-label` (the pause-menu and dialog button arrays); names go in its `NAMES`.
- **Danger tone** on destructive choices: My Worlds *Delete* (`k->del`), the delete dialog and *Change terrain* (`GLDialog::setDanger(j)`, called right after `show()`; reset with the dialog).
- **Colours:** `kTextHint` #6b6b6b (5.3:1) for list dates and "not running" sub-lines; `kTextMuted` #979797 only for rows meant to look inert (muted, disabled).
- A mod dialog's `Mod: <pack>` line and the Connecting window's server lines are `kTextSecondary` (#646464): muted grey is unreadable on the window face.

## Desktop window basics (UX.5)
`port/src/seam/WindowState_native.cpp` (no-ops on iOS): minimum window 568x320 (no window aspect floor: `SDL_SetWindowAspectRatio` with min != max makes AppKit trap when leaving fullscreen on macOS with SDL 3.4.12, so a window narrower than 1.2:1 is allowed and `DisplayProfile` letterboxes it), the windowed rectangle saved at quit as prefs `window.x/y/w/h` (an interactive run only, and a size that fails `eden_window_size_ok` is ignored), and the Settings > Video *Fullscreen* toggle (`fullscreen`, hidden on iOS) that F11 (`fullscreen` keybind, native) flips; the OS's own fullscreen changes write back to the setting. The home screen's **Quit** row shows only for the desktop input profile (`eden_home_quit_offered`), so `--device=iphone16` has none.
