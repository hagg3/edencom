# Eden: Community Edition — Design System

The single visual language of the engine's GL screens on every target: home, My Worlds, New World, Settings, the pause
menu, dialogs, Get Worlds, Multiplayer, Mods, the Console and the in-game chrome. The code is `GLW::`
(`Classes/GLWidgets.h`); the icon set is [`../tools/eden-icons.js`](../tools/eden-icons.js) (Lucide SVG paths, rasterised by
`port/tools/ui-icons.py` into `media/ui/ui_icons.png`). How the parts are used: `docs/ui.md`, "The widget kit".

This document explains the *why*. When it and `GLWidgets` disagree, the code is right.

## The look, in one paragraph

Chunky, tactile, hardware-rendered "arcade cabinet" skeuomorphism. Thick light-gray beveled
controls that look pressable, **hard-edged drop shadows** (zero blur anywhere), dense
inset keylines, **square corners** (radius 0, no exceptions), and a pixel display face (Jersey 10)
for titles and row names. Color is reserved for a few jobs: the lime
"on" state and selection, the pale button tones, the slider's amber, the badges, and the painted voxel background art. No soft shadows, no `backdrop-filter`,
no rounded corners, no eased transitions: every control snaps between DEFAULT / HOVER / PRESS.

## The three mechanics

Everything is built from these. **Do not invent a fourth.**

| | Recipe | Used for |
|---|---|---|
| **RAISED** | dark inset keyline + hard offset drop shadow + inset highlight on the far corner (fake top-left light source) | anything you press: buttons, tab tiles, the scrollbar thumb, the slider thumb |
| **SUNKEN** | the same keyline + an inset shadow pointing INWARD, no drop shadow | anything you set a value in: text field, scroll track, toggle track, slider track, progress track |
| **PRESSED** | gradient removed for a flat mid-gray fill, keyline becomes a plain solid border, deep inset shadow, label recolors light with a **black** text-shadow | held down **and** selected — in this system those are the same visual |

In code: `BEVEL_RAISED` / `BEVEL_SUNKEN` / `BEVEL_PRESSED`, plus `BEVEL_WINDOW` / `BEVEL_CONTENT` for the two surfaces.

That "pressed == selected" equivalence is load-bearing. It is why the segmented control, the tab
rail and the current cell of a picker are ordinary buttons drawn PRESSED when selected. A pressed
button's inner shadow falls across its border as well as its face.

### The top highlight

A button face is flat, with a hard white strip over the top 9 % of its height (the HUD's: 6 % white). It is **not a blend**: it
fakes a lit top edge and is the most recognizable thing about this button. Don't smooth it.

## Scale: OS points in menus, `u` in the HUD

**Menus** are sized in OS points: `osPt(N)`, the `TOK_*` sizes and `keyline(N)` for borders and shadows, times the
desktop's *UI scale*. A control is the same physical size on a phone, a tablet, a small window and a full screen; a
bigger screen shows more, not bigger. The tokens are listed in `docs/ui.md` ("Menu sizes are OS points").

**The HUD** (hotbar, toast, chat, block picker) keeps the mockup unit: `du(N)` / `N * GLW::u()`, with
`u = min(W/783, H/587)` in point space, clamped 0.7–2.4.

## Type and icons

### Type

Styles, not sizes: `TXT_TITLE` 21 pt and `TXT_ROW`/`TXT_BADGE` 14 pt Jersey, `TXT_BTN_L` 18 and `TXT_BTN` 12 pt SemiBold,
`TXT_DIALOG` 16 and `TXT_BODY` 12 pt Regular. 12 pt is the smallest menu text.

Two families. **Jersey 10** (the bundled pixel display face) is for screen titles, row names, world and server names and
badges. **Rubik** is for the rest: SemiBold on buttons, tabs and dialog titles, Regular for hints, values, fields and
sentences. The HUD keeps Jersey on its toast, labels and picker arrows. Jersey is only drawn at whole device pixels per
font pixel, which is why its menu sizes are 1 and 1.5 pt a pixel and nothing between.

Raised chrome text is black with a white 1px offset shadow; pressed chrome inverts **both**. That
inversion is the press cue.

### Iconography

Icons are the open, ISC-licensed **Lucide** set, white art tinted at draw time, which is what makes them invert with the
button's press state. Rail icons are `#646464`.

Default stroke weight is **2.4**, not Lucide's 2 — at 2 they read as spindly next to this UI's
2–3px keylines.

**Raster art is the deliberate exception**, and every instance of it is the *engine's own* art,
never a new PNG: the home screen's logo and parallax layers (`media/ipad_menu/`), the toggle, and the HUD's own buttons
(`media/ui/`). A raster icon does **not** invert with the press state, which is fine for full-colour objects and wrong for
glyphs.

### In-game chrome

The hotbar, toast and status line sit **over the rendered world** rather than on a panel, so they
invert the palette: dark surfaces, light text. Same bevel mechanics, flipped colors — recognizably
part of the same UI without fighting the scene for attention. The hotbar strip (`Hud::renderHotbar`) follows this:
dark cells, square corners, hard shadows, no motion; the selected cell is outlined, empty and unavailable cells read
differently (chip, dimmed). Cell art is the shared `BlockIcon`; sizes scale with `GLW::du()` and keep the `touchFloor()`
hit size. Desktop: bottom centre with the live key binding as a hint; touch: top centre, 9/7/5 sliding window
(`docs/ui.md` "Hotbar strip").

### Disabled controls

`Button::setEnabled(false)`: **solid chrome**, grey label, no hover, no press, no hit. Not a translucent ghost: the
background showing through reads as a rendering bug. A disabled rail tile and a muted toggle follow the same rule.

## Input

Hit boxes are 44 pt on touch, whatever the art's size, and in a list the row is the target. Every screen has a keyboard
path: Tab and arrows move a focus ring, Return is the default action, Escape is Back. Hover is a tint and exists only with a
mouse. (`docs/ui.md`, "Keyboard focus and hover".)

## Motion

There is none, by design — controls snap between three discrete states. The exceptions are
decoration or progress: the menu's parallax drift (`Menu_background::update`), the progress-bar
fill, and the status toast's 0.2 s fade.

## The parts

Sizes in points. Everything is hard-edged rectangles, drawn in code; the only atlas is the icons.

| Part | Spec |
|---|---|
| Window | 6 from the safe area, 3 `#404040` border, `#c9c9c9` at 90 %, hard shadow 4,4 black 50 %. A rail screen is at most 900 wide |
| Title bar | 35 tall, `#b9b9b9`, a 1 `#909090` line below; end buttons 6 from the inner edge, 6 between buttons |
| Content panel | white, 1 `#909090` border |
| Button | small 24 (text 12), large 40 (text 18); 2 `#646464` border, inner bottom-right line `#646464` 47 %, shadow 2,2 black 25 % |
| Button tones | default `#cccccc`, cancel `#a7a7a7`, action `#b4dda8`, destructive `#d2aaaa` with `#7a0205` text; Home's My Worlds `#a8deaa`, Get Worlds `#a3dded` |
| Segmented control | equal tiles 2 apart in a 1 `#909090` frame (no frame inside a row); selected `#8c8c8c`, white text. At most 4 options |
| Row | 36 on touch, 30 with a mouse, one or two lines (a Jersey title over a Rubik hint); 1 `#909090` divider; taller only when text wraps. A paragraph is as tall as its text |
| Selected row | a tint, `#e4f7bd`, edge to edge; the title stays black |
| Category header | 18 tall, `#b9b9b9`, 12 SemiBold |
| Rail | 50 wide, 44 tiles every 46, the last one cut off when they don't fit |
| Toggle | the stock on/off art, 85x25 |
| Slider | 176x10 `#454545` track, amber `#b99d0e` fill, 14x20 thumb with three grip lines, the value at its left; marks on the track when each step is an option |
| Radio button | 17 square, 2 `#646464` border, `#efefef`; selected = an 8 `#646464` centre |
| Badge | 18 tall, as wide as its text; BETA/EXP `#ed9f31` with black text, MOD `#2f64a9` with white |
| Text field | SUNKEN white, 24 tall; the caret is a glyph |
| Progress | SUNKEN track, lime fill; a moving block when the length is unknown |
| Scrolling | touch: drag and flick, a 3 marker while it moves; mouse: a bar (thumb, track click, wheel). Lists stop dead at the ends, rows cut off at the edge |

### The alert

What `GLDialog` draws, 276 wide with 9 padding (a multi-line prompt is 420):

```
+------------------------------+   +------------------------------+
| Delete world?                |   | Castle Build is locked       |  title, 18 SemiBold, LEFT
| "Castle" can't be brought    |   | Enter the server password.   |  body, 16 Regular
| back.                        |   | [________________________]   |
| +-----------+  +-----------+ |   | +--------------------------+ |
| |  Cancel   |  |  Delete   | |   | |           Join           | |  large buttons, 6 apart
| +-----------+  +-----------+ |   | +--------------------------+ |
+------------------------------+   | |    Join and remember     | |
                                   | +--------------------------+ |
                                   |                              |  16 above the last one
                                   | +--------------------------+ |
                                   | |          Cancel          | |
                                   | +--------------------------+ |
                                   +------------------------------+
```

1. **The safe choice is passed last.** It is grey, Escape picks it, and it is drawn on the left of a pair, or apart at the
   bottom of a stack. When a stack would not fit the screen the buttons make two columns.
2. **The title is left-aligned with a sentence under it.** A dialog with nothing to explain passes `NULL` for the body.
3. **Buttons side by side share one text size:** if one label has to step down, they all do.
4. The Connecting window and the pause menu are this window with their own contents.

## Adding to the system

- New dimension? `osPt(N)`, or a `TOK_*` token, in a menu; `du(N)` in the HUD.
- New surface? Compose a `WINDOW` + `CONTENT` + existing `GLW::` controls. If you think you need a
  new bevel, you almost certainly need RAISED, SUNKEN or PRESSED.
- One choice of several? Up to four short options that fit are a `SEGMENT`; more are a notched `SLIDER` when they form a
  scale, else a row with an `arrow` that opens a page of `RADIO` rows. On/off is a toggle.
- New control that holds a value? It is SUNKEN.
- New widget? Add it to `GLWidgets`, not to a screen (`docs/ui.md`, "The widget kit").
- New icon? Add the Lucide path to `../tools/eden-icons.js` and re-run `ui-icons.py` (regenerates
  `media/ui/ui_icons.png` and `Classes/UIIcons.h`). Never a *new* PNG; the only raster allowed is art
  the engine already ships and the controller button pictures (`pad-glyphs.py`, pixel art drawn at whole device pixels). **Append to `ICONS` only** (K.7-3a): a cell's Lucide name is mod API (`eden.menu`'s
  `icon = "zap"`, looked up through the generated `kUIIconNames`), so a name is never removed, renamed or re-pointed.
  The 8x8 atlas holds 64; 58 are used.
- New setting row? Add it to `kSettings[]` in `src/seam/Settings.cpp`; the GL Settings screen
  renders the table generically.
