# Beta 0.11

## New
- **Multiplayer, names at any distance:** you now see where other players are from far away, smaller and with the distance in blocks. *Settings > Interface > Player names* limits them to nearby players or turns them off. More than 16 players can have a name shown.
- **Multiplayer, kinds of message:** on a server that says what each line is, the bot, whispers, answers to your commands and staff alerts each have their own colour and mark, so you can tell them apart. Other servers look as before.
- **Multiplayer, chat sound:** a short blip when another player says something. Turn it off in *Settings > Audio > Chat sound*.
- **Multiplayer, sign length:** the sign editor now counts your characters.
- **Scores and timers for mods:** a mod can keep a small panel on screen while you play, with text, a progress bar and a timer that counts up or down. Mod scripting is now version 3.
- **Characters for mods:** a mod can give a creature a name over its head, let you *Use* it (to talk or trade), walk it somewhere and change its colour, and hears when it arrives or is gone. Mods can also tell whether you are playing with keyboard, touch or a controller.
- **Building tools for mods:** a mod can copy, turn and paste whole buildings, bring its own prefabs, use the box you selected, and hand you a building to place with a preview. With *Building tools* on, Undo can take back what a mod built.
- **Small blocks, a size button (experiment):** a button on the left switches between whole, half and quarter blocks. It replaces holding down the Build button.
- **Building tools (experiment):** the button under the gear is now a red flag.
- **Building tools (experiment), polygons:** select any outline, not only a box. Press *Polygon* (P on a keyboard), tap up to 32 blocks round the area, then tap the first one again or press *Close*. *Out* raises it, and every tool, prefabs too, keeps to the shape.
- **Building tools (experiment), fill styles:** *Fill* now lets you choose *Solid*, *Hollow* (a closed shell), *Walls* or *Ground* (the top block of each column, for roads and lawns over hills), and *Only empty* leaves what is already there. Pick the style, then press the big *Fill* button.
- **Building tools (experiment), block and colour:** a new button under the flag changes the block and colour the tools use, without leaving Select mode, and a middle click takes the block you look at. Your hotbar and the block in your hand stay as they were.
- **Building tools (experiment):** the paste switch *With air* is now called *Skip air*, as in VuencEdit: lit, the world's blocks stay where the copy is empty.
- **Building tools (experiment):** copying, turning and flipping a large box stalls the game much less.
- **Fly button:** it now has pictures that match the other buttons: grey wings for off, wings for flying, a ghost for noclip.
- **Smaller download:** about 160 old pictures and sounds the game no longer used are gone from the app.

## Fixes
- **Small blocks, aiming (experiment):** a full-size block now goes against the side of the small block you aim at: on top of a slab when you aim at its top, even at a shallow angle.
- **Small blocks, editing (experiment):** painting at half size over quarter blocks no longer fills the gaps or changes their block types; a block with a sign or command block can't be cut into small blocks; and painting small blocks at full size now reaches mods.
- **Small blocks, walking (experiment):** you can climb small stairs and slabs while touching a wall, half steps no longer stop you for a moment, and a half slab now leads up onto a full block with *Auto-jump* off too.
- **Small blocks, older builds (experiment):** mining or painting at half or quarter size, and placing a copy with small blocks, now ask first, as building already did, before a world becomes one that Emod builds older than 0.7 can't open.
- **Chat on a phone:** the *Menu* button on the small chat bar did nothing while the keyboard was up. It now puts the keyboard away and opens the full screen, and the bar keeps its *Menu* button while you type.
- **Multiplayer, builds that vanished:** on a slow connection, or while walking, everything around you could disappear, come back a moment later and leave the signs missing until you rejoined. Builds now stay, and signs come back with their block.
- **Multiplayer, your own edits undone:** a block you placed, mined or painted while the area was still arriving could jump back. It now stays.
- **Multiplayer, teleports:** `/tp` and `/home` could drop you to the ground or leave you stuck inside a building. You now wait on the exact spot until the area has arrived.
- **Multiplayer, taken names:** if your name was already in use you became "Name-2" and couldn't see the player who had it. You see each other now.
- **Multiplayer, coming back to the app:** switching away or closing the lid for more than half a minute no longer ends the game if the connection is still there.
- **Multiplayer, safer on servers you don't know:** a server or player can no longer freeze your join, fill the screen with one giant message, use up memory, or keep the game downloading after you leave.
- **Multiplayer, your PIN:** `/login` typed on the *Console* tab, or with capitals, was shown and saved in the console history. It is now hidden there too. If you ever did this, consider changing your PIN.
- **Multiplayer, names in chat:** a player called, say, "Bob (T3)" showed up in chat as "Bob". The full name shows now.
- **Multiplayer, why you were disconnected:** if you are kicked or banned, the message now says what the server said. A ban used to read "No reply from the server" after ten seconds.
- **Multiplayer, back to the same server:** after leaving a game, the server list has that server selected. A server you saved also uses its saved password when you join it from *Suggested* or *Show all*.
- **Multiplayer, losing the connection while typing:** the keyboard no longer stays up over the *Reconnect* and *Exit* buttons.
- **Multiplayer, PIN safety:** `login 1234` without the slash would have been shown to everyone. It is no longer sent, and the slash is added for you.
- **Multiplayer, chat dot:** the green dot on the chat button now means another player wrote something. Your own lines and server messages no longer light it.
- **Multiplayer, smaller fixes:** the small chat bar is easier to read, *Players* shows the name the server gave you, an empty password is no longer called wrong, joining a server that uses mods says why it can't, and servers whose first address is dead still connect. All signs show on servers with thousands of them, slow servers no longer leave you in an empty world, and a player who had just joined no longer appears at the edge of the map for a moment.
- **Multiplayer, less waiting in big towns:** walking through a heavily built area catches up more than twice as fast, so *Syncing...* clears sooner. Places with hundreds of signs run a little smoother.
- **Multiplayer, less data:** on community servers that support it, walking through a big town downloads about a quarter less.

# Beta 0.10

## New
- **Building tools (experiment):** pick two corners, stretch or move the box, then copy, cut, clear, fill or repaint everything in it, replace one block with another, or stack copies of it in a row with a gap of your choosing, all with undo and redo. A copy shows a preview where you look: tap to lock it, nudge, rotate or flip it, then place it as often as you like, in other worlds too. Save a box as a prefab to keep it: *Prefabs* lists them with a picture, and opens `.epfab` files from VuencEdit. Turn on *Building tools* in Settings > Experiments, then use the cube under the gear, key G, or the controller's tool wheel. Single-player only for now.
- **Map (experiment):** see your whole world from above, drag and zoom it, and tap a spot to teleport there. Turn on Building tools in Settings > Experiments, then press M or choose Map in the pause menu. Single-player only.
- **Saved places (experiment):** on the map, choose *Places* to save where you stand under a name, or tap a spot and save that. Going back puts you on the exact spot with the same view. Places are kept in the world's file, so they come along when you copy it to another device.
- **Save a plain copy:** *Properties > Save plain copy* makes a second world, "<name> (plain)", with mod blocks and small blocks left out (they become empty space), for other Eden tools such as VuencEdit that can't read them. The original world isn't changed.

## Command blocks
- **Scripts now act as they do in Eden:** a world shared either way keeps its machines working. Old Emod scripts may need a look at these:
  - **Time:** `time` counts from dawn, so 0.25 is noon, 0.5 dusk and 0.75 midnight (it was 0.5 for noon). `night` is now the middle of the night, not sunset. The console's `time` changed too; the *Time of day* setting and mods did not.
  - **Overlapping runs:** pressing or triggering a block that is still running starts it again beside the first run, up to 32 at once.
  - **`run`** starts the other block when your script next waits or ends, not in the middle of it.
  - **`if A; if B; ...`** no longer means "A and B": each `if` or `unless` guards only the one statement after it.
  - **`sound`** uses Eden's numbers. 0 to 52 are unchanged and 86 is thunder; Eden sounds Emod doesn't have are silent.
  - **Triggers:** `@near` and `@timer` work without a number (3 blocks, 5 seconds). A timer fires at most twice a second, and `@near` reaches up to 64 blocks.
- **Numbers and variables in scripts:** start a value with `$` to work it out: `set 0 $n 0 glass`, `say you have $gold cubes`, `$rand(1,6)`. `let score score + 10` sets a variable that every command block in the world can read. Scripts can also read your position, health, the time, the weather and any nearby block. In `say`, a word starting with `$` is now worked out too, so `$5` shows as 5.
- **Blocks and loops in scripts:** `if gold>=5; say Rich!; else; say Poor; end` runs several statements on one condition, `repeat 10; ...; end` runs them ten times, and `while n<5; ...; end` keeps going as long as it holds. `stop` ends a script early.
- **Runaway scripts can't freeze the game:** a script that never waits is spread over many frames, and one that runs far too long, changes more than 20,000 blocks, or sets off more than 20 explosions, 50 fires or 10 creatures in one run is stopped with a message. A very big machine that did all that in one run needs splitting up.
- **More block names:** Eden's own names such as `voidstone`, `skypillar`, `jungle`, `futuretech` and `log` work in scripts and the console.
- **New words:** `clone` copies a box of blocks somewhere else, `weather` holds rain, storms, snow or mist until `weather auto`, `lightning` strikes with thunder, and `press` is another way to say `run`. Weather and lightning need *Settings > Gameplay > Weather* on. Mods get `eden.clone` and `eden.lightning`.

## Fixes
- **Lamp light matches Eden:** in worlds with *New Dawn* lamp light, a lamp now reaches 15 blocks, the same as in the current Eden, instead of 16. Colours already matched.
- **Readable text over the world:** the hotbar's item name and arrows, the controller hints and the fly button's *OFF* are white now, not black on black.
- **Reset all:** `reset all yes` now gives your device its own defaults, not the desktop ones, and so does resetting a single setting from the console.
- **iPhone and iPad settings:** a 60 fps cap saved by an old version stays 60, and a first launch on an older device shows the Default graphics preset.
- **Key names:** the Backslash key is shown with one backslash.
- **Fewer stutters:** the first thunderclap or firework fuse no longer makes older iPads skip a frame.
- **Safer warps:** Warp Home and respawning no longer drop you into an empty world, losing signs and golden cubes, when the world's file can't be opened at that moment. They are a little faster in big worlds too.
- **Lots of signs:** Eden only keeps 2,048 signs in a shared world. Uploads and NewFormat256z exports now include the 2,048 nearest your home instead of letting Eden pick or lose them, and tell you before you send. Your own world keeps every sign.
- **Safer exports and uploads:** some 256-tall worlds, such as ones made in a world editor, could show garbage creatures in the original Eden and lose blocks when saved there. Exported and uploaded worlds now always carry the creature data Eden expects.

# Beta 0.9

## UI overhaul
- **New look for every menu** with sharper text, denser layout and visual consistency.
- **Smooth list scrolling** drag and flick on touch, wheel or bar with a mouse.
- **Multiplayer:** a Suggested tab with the busiest servers, and an arrow on each server for its details.
- **Easier page arrows** in the block picker on small screens.
- **Use:** command blocks and usable mod blocks now have their own action. (E on PC; X on a controller; floating button on touch). Block picker is now Q on PC.
- **Building no longer presses command blocks:** a build tap on one now places a block against it.
- **Doors open on command:** look at a door within 3 blocks and press *Use* to open or close it.

## Improvements
- **Mods:** switching or moving one mod no longer changes the others, and a mod with several script files starts up once, after all of them have loaded.
- **Fixed failed world loads:** a world that can't be opened now says why, the menu music keeps playing, and its memory is freed.
- **Mod sliders:** a slider in a mod's settings can be set to its highest value and keeps it.
- **New title music:** "Ether Vox" by Kevin MacLeod.
- **Clearer photos at high render distances:** taking a photo now thins the fog at every setting.
- **Fixed a building glitch:** switching what you hold while jumping to build under yourself no longer places the wrong block.
- **Fixed ramps feeling jerky:** the view no longer sinks while you walk up or down a ramp. Small-block steps keep their smoothing.
- **Fixed invisible shoves:** in noclip, a creature walking over the spot where you turned it on no longer pushes you.
- **New worlds start faster and smoother:** the land round your spawn point is loaded before you arrive, not after.
- **Fixed lost world names:** a very long name (49 characters) is no longer wiped the next time the world saves.
- **Fixed worlds carrying over to new ones:** a new world now always has its own map edge and creature limit, and worlds that came without creature data now keep their creatures.
- **Fixed creatures running out:** killing or picking up many creatures no longer stops new ones from ever appearing until you reload. They come back once you've left the area.

## Controller support overhaul
- **New default button layout** 
- **Ability to remap buttons in settings** 
- **Tool wheel:** D-pad down opens a radial menu so you can choose between paint mode, build mode, or between block sizes if you have small blocks enabled.
- **Double-tap A to fly** when *Allow fly* is on, and again to stop.
- **Independent X and Y speeds, and an Invert look setting**
- **Smart controls switching:** touch only buttons hide when controller is being used, and show when screen is touched.
- **Losing your controller pauses the game** and says so.
- **Support for controller when browsing menus** 
- **Floating hint bar with glyphs matching your controller** 
- **Vibration:** the controller shakes when you break a block, get hurt or stand near an explosion.
- **Easier aiming:** turning slows a little as the crosshair reaches a new block. *Aim slowdown* turns it off.

## Experimental
- **See much farther:** *Settings > Experiments > Horizon* draws simple, far-off land past your render distance, like the Minecraft mod Distant Horizons.

## Performance
- **Much smoother with lots of doors in view:** they no longer make the graphics driver wait every frame. In a world with about a thousand doors, flowers and portals nearby, frames on a Mac got about four times faster.
- **Smoother teleports on slower devices:** the first moments after a teleport no longer save, load and build terrain all in one long frame.

# Beta 0.8

## New
- **Small blocks toggle** to enable the feature under Experiments Settings (off by default).
- **Breaking half-blocks now works better** 
- **Fixed floating icons of special blocks when armed* 
- **Fixed ghost signs in multiplayer**
- **Better named world folders** (e.g. `1764000000-cast` for "Castle") instead of random letters.

## Performance
- **Farther view by default on desktop:** the default graphics preset is 12 instead of 9.
- **Smoother flying and teleporting:** the world now builds its terrain a few chunks a frame, nearest to you first, instead of all at once. 
- **Tall worlds use about half the memory:** in a 256-high world, empty sky no longer takes up memory.
- **Terrain uses about a third less graphics memory:** each block face is now stored as 4 corners instead of 6.
- **Fixed long standing external audio issues on iOS** 
- **Sounds fade with distance:** creature voices, explosions, fireworks, fires, water and lava now get quieter the farther away they are.
- **Menu clicks on Linux and Windows:** the menu button, joystick and electric-light sounds were silent there; they play now.
- **Sound effects use bounded memory:** decoded sound effects are now capped at 16 MB.

# Beta 0.7

## New
- **Small blocks:** build with ½ and ¼ blocks. Long-press Build (or press X on a keyboard) to change the size; Mine and Paint work at the same size. Single-player only. Shared and uploaded worlds, and `.eden` exports, leave them out, and older Emod builds can't open a world that has them. The first small block in a world asks once before it goes in.
- **Pick block on a small block** (middle-click) now carries the block's paint colour too.
- **Smoother steps:** walking up (or down) a slab or small step no longer snaps the view; the camera eases over about a tenth of a second.
- **EXP and MOD chips:** My Worlds and World Properties mark worlds that use small blocks (orange EXP) or mod blocks (blue MOD).
- **Server lamp light:** Settings › World › *Server lamp light* picks Legacy or New Dawn lamp light on multiplayer servers. It starts on New Dawn, for 64z servers too.
- **More sound variations:** placing a block, dying, and the Stalker's and Charger's idle sounds each have one more, from the original game's unused sound files.

## Interface
- **Falling leaves** take the colour of the painted leaf block they fall from.
- **Sharper menu text** at more window sizes (the game picks the Jersey 10, 15, 20 or 25 pixel grid that fits), and when the window moves between a standard and a Retina/4K monitor.
- **Shared menu layout:** Mods, Get Worlds and Multiplayer have tabs in the title bar and more rows on a phone (six worlds at once on an iPhone SE). Mods has one footer row, and Get Worlds' Download button sits beside the world's details.
- **Compact menus on phones and tablets:** Settings, New World, World Properties, Keybinds, the server and mod menus, the Console, dialogs, the pause menu and the home screen use tighter margins and bars. Every control is still a 44 pt touch target.
- **Compact desktop buttons:** buttons, bars and fields on a computer use compact, fixed sizes and no longer grow with a big window.
- On/off switches use the original Eden art.
- The hotbar key hints on desktop are larger.
- **Sharp UI** is now Experiments › *Force sharp UI*, and starts on for every device: on an iPad Air 2 it showed On while the game drew at the lower resolution.
- **Developer tools:** Experiments › *Allow developer console* and *Debug menu* are one option. It starts on if you had either one on.
- **Render distance on newer iPhones and iPads:** devices with 6 GB of RAM or more (recent iPhones, M-series iPads) offer up to 16 chunks, and the High preset uses it. Older ones keep 12 at most.
- **Render distance:** Video › *View distance* is merged into it, and lowering it takes effect at once inside a world. If View distance was 4–7, Render distance starts one step above it; Graphics preset Low uses 5.
- **Frame-rate normalize** is gone; walking speed is always the same at any refresh rate (it was on by default).
- Downloads keep the game's files in a `data` folder, so the unpacked `Emod` folder shows the program right away (`Emod.exe` on Windows, `emod` on Mac and Linux).
- **Denser pause menu:** the Pause buttons keep their size but sit closer together on touch screens.

## Removed
- **Water glint** (sun sparkles on water at Atmosphere High). Water keeps its tint.
- **Tutorial world** (Experiments › *Generate tutorial world*), its hint card and the pause menu's *Hide tutorial hints* row. A tutorial world already in My Worlds stays a normal world.
- **Sun shadows** (Experiments › *Sun shadows* and the `shadow.*` console variables). The baked *Shadows* setting stays.
- **Fire melts ice** and **Fire chars vines** options. Ice and vines no longer burn (a pack can still mark a block `flammable`).
- **Srclike movement** (Experiments › *Srclike movement*, its settings page and the `move.*` console variables). Walking, jumping and the mouse wheel work as by default.
- **Keep a save backup** (Settings › Saves). It did nothing since worlds became `.emod`: a save never overwrites the previous one.
- **Console `weather` and `weatherlock` commands.** Use `weather.now rain` (Clear, Overcast, Rain, Storm, Snow) and `weather.lock on|off`, the same as Settings › World › *Weather now* and *Lock weather*; `weather.now` alone shows the current weather. Mod scripts keep `eden.weather` and `eden.weatherlock`.

## Fixes
- Escape now backs out of Get Worlds and About on a desktop.
- A chunk with over 32,768 vertices no longer loses faces or reads out of bounds when drawn.
- Aiming at the sky, or standing inside stone with noclip, in Build mode no longer previews a block at a garbage position (or crashes in sanitizer builds).
- A world or server carrying the unused "custom" block (id 80) could crash the game while drawing it. It is now invisible, and multiplayer ignores it.
- **Windows:** a user or game folder with accented or non-Latin letters in its name could crash the game at start, or make it miss an existing world and replace it with a new one. A new world can no longer be saved over an existing world file on any platform.
- If a new world's first save could not be moved into place (on Windows, a virus scanner holding the file), every later save failed and the world was gone at the next start. Later saves now retry, and a world left that way is recovered when the world list opens.
- In multiplayer, tapping could pick up, hit, paint or burn an invisible creature instead of the block you aimed at. With creatures off, explosions no longer reach the hidden ones either.
- Explosions at the bottom of the world no longer reach into the next column's blocks and lamp light, and a paint bomb paints the right block above the blast.
- When a water or lava source is removed, the flow now drains by looking at all four neighbours, so some edges recede differently than before.
- Lock time of day / Lock weather in World Properties no longer stay on in the open world when the save fails.
- Typing or pasting long text with accented or non-Latin letters could drop or split a letter at the edge of a text field.
- Repainting a block in the colour it already has no longer fires a mod script's `paint` event.
- World Properties no longer points to a Settings > Storage > Convert to 64z that doesn't exist.
- A block placed by a command block, a mod script or another player during a far teleport's load could be lost when that spot streamed out.
- A portal top with nothing under it (from a server, a downloaded world or a half mined by another player) no longer sends you to a random place; when a server removes one half of a door or portal, the other half goes too.

# Beta 0.6
Big improvements to the modding APIs.

## Modding
- **Scripting API version 2:** `eden.version` is 2, and a pack can require it with `"requires": ["emod>=2"]`.
- **Signs for scripts:** `eden.sign` reads a sign, `eden.setsign` writes, `sign` event fires if player places or edits a sign.
- **Saved data for scripts:** `eden.store.get`, `eden.store.set` and `eden.store.keys` keep a pack's values in the world. Up to 64 KiB per pack. 
- **Sharing a world with mod data:** Share › Export has a *World copy (.emod)* format. If the world holds data saved by mods, it asks whether to include it or not.
- **`mod <pack>:<name>`** runs a command from a specific pack when two packs use the same name.
- **One pack validator:** `eden_native --check-pack=DIR` is now the only pack checker (the Python `pack.py validate` is gone). It prints the loader's own lines plus Lua syntax errors and exits 1 on an error.
- **`scripts reload`** re-reads the script files from disk.
- **Menus and dialogs for scripts:** `eden.menu` opens a full-screen menu (tabs, rows, buttons, toggles, sliders, choices) over the running world; `eden.ask` and `eden.input` raise a dialog and wait for the answer; `eden.toast` shows a small popup.
- **Pack settings:** a pack's `pack.json` can declare a settings page (toggles, sliders, choices, text). 
- **Pack icons:** a pack can ship its own 64×64 icons for menu rows and tabs.
- **New `use` event:** fires when the player uses a block (for now: a fire tap, on any block, before anything burns).
- **Usable blocks:** a mod block with the `usable` trait fires the `use` event when tapped in build mode, instead of building.
- **Creature handles:** `eden.spawn` returns a handle you can move, launch (`h:setvel`) and remove, and `eden.creatures` finds the ones near a point.
- **`leave` event:** fires as the world closes, before the final save, so what a script stores is in it.
- **More for scripts to read:** `eden.look` (the cell under the crosshair) and a fuller `eden.player` (tool in use, paint colour, block in hand).
- **`eden.fire`** now lights only a flammable block; a fired `eden:firework` launches when its fuse burns down.

## Graphics
- **Lamp light modes:** choice between *Legacy* (pre 2.2 small lamp radius) or *New Dawn* (post 2.2 wider, smoother glow) in World Properties › World. Imported worlds from the New Dawn era open in New Dawn automatically, via Settings › World › *Auto-detect lamp light*.
- **Graphics preset** (Low, Default, High, Custom) sets view distance, render scale, atmosphere and sun shadows together.
- **Sharp UI** (`video.sharp_ui`, on by default) draws the interface at full resolution; applies on relaunch.

## Fixes
- **A script's `load` event now fires after all of its files have run**, even when a long start-up is spread over several frames.
- **Scripts that start many coroutines no longer error at the limit:** extra ticks wait for a free slot instead.
- **Installing from Get Mods only ever replaces the pack you picked**, and installing an older version asks first.
- **Mod scripts share a total memory limit** (64 MiB, 24 MiB on devices with 3 GB of RAM or less).
- **Compacting a world keeps data this version doesn't know about**, such as records a newer Emod saved.
- **Menu icons no longer turn into black squares** after a texture was drawn after being freed: the next texture loaded could overwrite the icon images .

## Experimental
- **Tutorial world:** a Tutorial world can be generated under experimental settings. It is a proof of concept for a possible feature in future.
- **Sun shadows** blocks, leaves and glass near you cast shadows along the sun's angle, with crisp pixel edges. Tunable with the `shadow.*` console variables. Remains experimental/conceptual for now.

# Beta 0.5
This beta is mostly about polish and robustness: a keyboard-friendly interface, a hotbar, desktop window handling, and data safety improvements.

## Interface
- **Hotbar:** Each world remembers its own hotbar. On touch devices it is a Gameplay setting (off by default).
- **Keyboard and mouse navigation in every menu:** 
- **Leaving a form with unsaved changes asks first**
- **Phone layout fixes:** 
- **Cleaner text labels**

## Desktop
- **Proper fullscreen mode** (Settings › Video, or F11).
- **Quit button** on the home screen (desktop only).
- **An unfocused window now sleeps** but multiplayer sessions stay connected.

## Saving and worlds
- **A failed save is now visible.**
- **A bad world file no longer blocks the next load**, and the reason is shown on the status bar.
- **Safer small files:** settings, server list, mod list and hotbar are written atomically.
- **Low-memory warnings** (lower-end devices) now save your world and free audio before the system steps in.
- Switching the day/night cycle on or off streams in over a few frames instead of stalling.

## Mods
- **A mod script can no longer hang the game** (hostile Lua calls are capped).
- Entering a world tells you when mods it uses are off or missing.
- Packs can contribute hotbar slots.

## Fixes
- **Linux builds:** fixed a compile error from Lua's `next` macro clashing with libstdc++.
- Several threading races between loading a world and the main loop are fixed. Input is ignored while a world loads.
- Mod commands now declare whether they are multiplayer-safe, and unknown ones are refused.
- The weather and atmosphere code now agrees on exactly what *Off* renders (the same frame as before the feature existed).

# Beta 0.4
This is a fairly feature-heavy beta. It includes experimental modding support; lots of new features to enhance the in-game atmosphere; and an overhaul to settings.
There are also experimental 'srclike' movement options for anyone who wishes to bhop or surf in an Eden world.
 [Discord server](https://discord.gg/SgEQfurMmj).

## Modding (new)
- **Block registry:** worlds can now hold custom blocks from mod packs. Worlds contain a palette of blocks (`namespace:name`); missing textures show for blocks that are not installed and/or loaded. Stock block numbers are unchanged.
- **Data-driven content packs:** block properties and textures now load from `pack.json` data files (the stock blocks are the built-in `eden` pack). They are stored in `Documents/Packs/`.
- **Mods manager:** enable, disable and install packs, with dependency and conflict checks.
- **Lua mod scripts:** packs can include sandboxed Lua 5.4 scripts that use the `eden.*` API. See `docs/scripting.md`.
- **Wonder Blocks example pack**, contains 23 blocks, many of which have custom features.
- **Block palette import/export** (`BPL1`) for moving custom blocks between worlds.

## Worlds
- **World folders:** each world now lives in its own folder (`Worlds/<id>/world.emod`) with its settings and thumbnail beside it. Existing worlds are adopted automatically.
- **Optional day/night cycle** (Settings › Experiments, off by default): gradual sunrise and sunset colours, a starry night sky, pixel-art sun and moon, and terrain that dims smoothly.

## Atmosphere 
- **Weather:** rain, overcast, snow, storms (with lightning and thunder), and mist.
- **Drifting pixel clouds**, **ambient particles**, and water and light polish, all in Eden's pixel style.
- **Rain ambience and thunder sounds.**
- **Settings › Video › Atmosphere** (Off / Low / High) controls the cost. Older devices such as the iPad Air 2 stay on Off. Off renders exactly as before.

## Controls and movement
- **Srclike movement** (Settings › Experiments, off by default): Ground and air acceleration, strafe jumping, bunnyhopping.
- **Leaving noclip or fly keeps your momentum** instead of stopping you dead in mid-air.
- New *Noclip speed* setting under Gameplay.

## Settings menu
- **Sub-pages:** some settings are grouped into separate pages.
- **New World tile** gathers day/night, weather and save options in one place.
- **Video › Atmosphere details** with a Custom tier; new *UI scale*, *Input mode*, *Master volume* and *Mute in background* settings.


# Beta 0.3
Everything below is new since Beta 2 (0.2). Please send bug reports, suggestions and questions to the [Discord server](https://discord.gg/SgEQfurMmj).

## Heads-up
- **Mac and iPad: your settings start from defaults once.** Settings, key bindings, console history and your multiplayer name now live in one small preferences file on every platform (they used to be in the system defaults on Apple devices), so they reset the first time you run this version. Worlds are not affected.
- **iOS 15 or later is now required.** Devices on iOS 12–14 can no longer install this version.

## Graphics
- **Fixed a bug causing thin strips of other blocks to bleed into some texture edges on certain devices** (most visible on clouds). Texture coordinates now run at full precision on the GPU.
- **iOS render scale is back** (Settings › Video: 50 / 75 / 100 %). The graphics presets set it too, and older iPads such as the Air 2 default to 75 %.
- **Signs** are drawn with the planks texture and a wooden post instead of flat colour.
- Better-suited defaults on lower end devices.
- Improved frame limiter performance on very fast devices.
- Lower GPU power use: the world shaders no longer use `discard`, which let the GPU skip hidden surfaces. The frame limiter now sleeps instead of spinning, which lowers CPU use.

## Multiplayer
- **Fixed: player name tags** were mirrored through the screen centre and sat far from the players; they now appear above their heads.

## Controls and menus
- **Fixed: the collapsed console/chat bar's Back and Menu buttons did nothing on touch**, which blocked the console and multiplayer menu on phones and tablets.
- **The on-screen keyboard no longer covers the text field** you are typing in.
- Text no longer overflows buttons (multiplayer *Add server*, *Playing as*, World Properties); chat and console input no longer flicker in size while typing and use a tighter line gap.
- Scrollbar and slider highlights are thin fixed strips, like button highlights.
- World names accept only letters, digits, spaces and apostrophes, as in Eden 2.1.
- Weeds are in the block picker (with a proper icon), and bedrock can no longer be picked.
- Removed the experimental bunny-hop movement option.
- New-install defaults: autosave every 5 minutes, upgrade-to-64z on, backups off, classic shadows, crosshair chosen by input device.

## Under the hood
- Creature models are now loaded and animated by Emod's own code instead of the PowerVR SDK (whose licence was unclear). They look and move exactly as before.
- The game now draws everything through its own renderer; the old OpenGL ES 1.1 translation layer is gone. Nothing should look different.
- The Objective-C runtime emulation and Foundation shims were removed; the code builds as plain C++20 with one shared source list.

# Beta 2 (0.2)
Everything below is new since Beta 1. Please send bug reports, suggestions and questions to the [Discord server](https://discord.gg/SgEQfurMmj).

## Multiplayer (beta)
- **Join multiplayer servers** from a new server list: add servers by IP, with live server info, plus opt-in matchmakers that list public servers for you. Uses the vanilla Eden wire protocol. The screens are marked with a **Multiplayer BETA** badge.
- Block edits, signs and burning go out and come in live; other players appear in the world with **name tags** above their heads.
- **In-game chat** with a scrolling feed. Tapping the chat button opens a slim, semi-transparent input bar so the game stays visible behind it.
- Creatures are switched off during a session, and their models no longer stay frozen in the world.
- Sturdier networking: bad or slow servers, cancelled connects and dropped links are handled without hanging or corrupting the world.

## Controls
- **Fly modes:** `V` (or gamepad Y) cycles **Off → Fly → Noclip** with an on-screen toast. Noclip passes through blocks at high speed and makes you invulnerable. Settings › Gameplay › *Allow fly* turns the feature on (off by default).
- **Touch fly buttons:** dedicated fly up / fly down buttons on the HUD, replacing the old trick of borrowing the fire and pickaxe buttons, plus a button to cycle the fly mode.
- **New touch camera:** smoother, more precise look control with a small dead zone so taps and aiming no longer jitter the camera. Settings › Controls has new sliders for look speed, vertical speed, smoothing and an optional **glide** (the view coasts to a stop; off by default).
- Fixed: after a tap to break or place a block, the look finger stopped turning the camera while the move stick was held.

## Console
- The console's menu button reads **Menu** while collapsed, so it's clear the rail holds more (Chat, Console, Sessions).
- With the on-screen keyboard up, the hidden tab rail now leaves a hint instead of vanishing.

## Rendering
- **Third-person camera** culling and transparent sorting now use the real eye position, which fixes missing or mis-sorted faces at chunk boundaries.
- **Shadows** re-shade exactly the chunks an edit can affect, so shadows follow block edits correctly.
- Fixed: chunks containing only a door, flower or golden cube sometimes never showed them.
- Golden cubes rotate once per frame instead of once per cube (faster with many cubes).
- Fixed a rare crash from stopping sounds that were still playing when an effect unloaded.
- Fixed a fire list overflow and an overwritten firework slot.
- Fixed portal painting using swapped arguments.
- Fixed TNT explosions reading blocks outside the loaded area.

## Performance and memory (backend)
- **Lower memory:** the menu now holds far less (about 33 MiB was avoidable). Game textures are loaded only when a world starts, source PNG bytes are released after decoding, undrawn menu textures are skipped, and a measured memory leak in object buffers is fixed.
- **Non-power-of-two textures** upload directly instead of being padded, and **two-channel textures** (font and UI masks) upload at half the size.
- **Fewer GL calls and copies:** vertex data streams through ring buffers, with fewer driver stalls and less sign-renderer buffer churn.
- **Lighting:** one light lookup per block instead of three when computing light.
- **Console:** per-tab line caching, so large scrollback is cheap to draw.
- **Downloads:** each Get Worlds download uses its own temp file, so a cancelled download can no longer corrupt the next one, and leftover temp files are cleaned up.
- Chunk update lists are range-checked, and the save-cap bookkeeping keeps a running byte count instead of rescanning.
- The mesher and streaming code paths got further tuning, validated with new frame-time and pass-timing probes. Frame time on the iPad Air 2 stays at 60 fps.
- Dead code was removed (about 9,000 lines of unused PowerVR helper code) for a smaller binary and faster builds.

## Platforms and tooling
- A new command line option, `--docs=<dir>`, runs the game against a separate data folder without touching your saves.
- New automated regression tests (look, fly/noclip, touch, multiplayer replay) are run in CI, each with a mutation leg that checks the test still catches the bug.
- Settings now reset once on Mac and iPad (preferences move to one file shared by every platform).

# Beta 1 (0.1)
Eden: Community Edition (Emod) ports the 2010–2014 iOS release of *Eden: World Builder* (version 2.1.1, Objective-C++ over
OpenGL ES 1.1) and adds new community-designed features, backports newer vanilla features, and restores some lost functionality (like terrain generation and shadows). Long standing bugs are fixed, notably the corruption bugs arising from Eden's file format, which has been reworked entirely.

This was the first beta release of Emod.

## Cross-platform native port
- **Runs on macOS, Linux, Windows and iOS from one codebase**, instead of iOS only. The engine in
  `Classes/` is unchanged in spirit; a seam/shim layer (`port/`) replaces UIKit/EAGLView/CADisplayLink
  with SDL3 + GL and translates the engine's GL ES 1.1 calls to ES3/GL. Windows and Linux builds are
  verified in CI; macOS and iOS are played by a human.
- **Android is planned next** (not yet implemented).
- A large set of developer-facing `--*-selftest` / `--stage1` / `--shot` CLI modes (headless
  regression tests, deterministic screenshot capture, benchmarks) that have no equivalent in the
  shipped iOS app at all.

## In-game console & command-block scripting (new, Emod-only)
- **A typed, in-game console** (`` ` `` to open, or the pause menu's *Console* button) that runs while
  the world keeps playing. It shares one grammar and interpreter (`CmdScript`) with the game's
  command-block language, so anything a command block can do, a typed line can do too, anchored on
  the cell under the player's feet (or a fixed anchor via `anchor`).
- **A console verb/variable registry** (`Console::{h,mm}`): `help`, `find`, `cvars`, `toggle`,
  `reset`, `history`, `echo`, `where`, `anchor`, `jobs`, `stop`, `save`, plus diagnostics-only verbs.
  Every Settings row and every keybind automatically becomes a dotted console variable
  (`video.fov`, `keys.jump`, `world.name`, `gen.*`, …), live-editable from the console.
  Values can be inspected and changed instantly without leaving gameplay — stock has no way to
  change settings without going through the menu, and no way to query/alter world state live.
  Writable: world name and gold; most `world.*`/`gen.*` are read-only in-game via the console.
- **A console screen UI** (`ConsoleMenu`) with scrollback, tab completion, command history (persisted
  across sessions), a Variables tab listing every cvar, and a Help tab listing every verb — effectively
  an in-game reference and REPL that didn't exist before.
- **A touch-aware on-screen-keyboard layout** for the console on mobile/tablet, so the keyboard never
  covers the input field.
- **A `README.txt` written into the player's save folder** documenting the console/command-block
  commands, auto-generated from the same tables that drive the in-game Help tab (kept in sync by
  `--console-selftest`).
- A harness-only `--live-cmds` front end for scripted/automated testing of the above.

Command blocks and signs themselves originate from a later (2026) closed-source update to the
official app that 2.1.1 predates; Emod independently implements placing, editing, rendering and
running them (`SignTool`, `SignRenderer`, the `CmdScript` interpreter) and round-trips their on-disk
representation faithfully. 2.1.1 as shipped has neither feature.

## World management & sharing
- **World Browser** (`WorldBrowser`) — a new "Get Worlds" screen that replaces the stock
  NSURLConnection/UIKit browser with one that talks to the same official servers (current and legacy
  edengame.net endpoints) **plus** a third source: the community's own public world archive
  (`hagg3.github.io/edenarchive`). Supports Featured/Recent/Search on the official servers and
  full-catalogue search on the archive, with progressive download, multi-layer archive unpacking
  (gzip/zip/zip-in-zip), and conversion straight into the new world format without ever writing an
  intermediate file.
- **World sharing / Upload** (`WorldShare`) — upload a world (with format picker: Automatic, Legacy64z,
  NewDawn256z, NewFormat256z) and its preview screenshot to the official server, reproducing the stock
  upload contract from scratch on top of the new networking seam. Stock's own uploader is not compiled
  on the port.
- **Export** to `.eden`/`.eden.gz` for sharing/backward compatibility, with a pre-flight report of
  exactly what content (block types above 63, signs, command blocks) a given export format would lose.
- **World Properties screen** (`WorldPropertiesMenu`/`WorldProps.h`) — a new per-world details/editor
  screen (replacing the old bare "Rename"): shows the world's last in-game photo, type, height, seed,
  saved land size, sign/command-block counts, golden cubes held, created/last-saved timestamps, and
  provenance (what it was converted from); lets you rename a world and, for Classic worlds, tweak
  terrain-generation options for not-yet-generated terrain.
- **New World screen** (`NewWorldMenu`) — replaces stock's two sequential alert dialogs (type, then
  height) with a single screen asking name, world type (Flat / Normal / **Classic**, new), and height
  (64 vs. 256-block-tall "New Dawn") up front, with a live preview of generated terrain for Classic
  worlds (seed entry/"Random" reroll, hilliness, caves, trees, flowers, clouds, world size/scale).
- World list rebuilt on a new GL widget kit (scrollable, variable-height rows) with working native
  delete/rename (stock's delete confirmation was a no-op on the port before this work).

## World generation
- **A third, runtime-seeded "Classic" world generator**, in addition to stock's flat generator and
  the offline-only default-map generator: any seed other than 0 or 333333 now actually generates
  varied, seeded 1.x-style terrain at runtime (hills, caves, trees, biomes) via configurable options
  (hilliness, cave density, tree/flower/cloud density, world size/scale). In stock 2.1.1 this code
  path existed but was dead (always fell back to the flat recipe), so every non-default seed produced
  a flat slab.
- **"Unbounded" Classic worlds** can extend past the ~1440-block edge-of-world wall that otherwise
  clamps player movement.
- A dedicated offline default-map generator workflow (`TerrainGen2`) that bakes the shipped
  2880×2880 default world, now driven through the new save format's compressor.

## New world save format (`.emod`)
- **A new world container format, `.emod`**, replacing `.eden` as the only format the game creates,
  plays or saves. It's an append-only log of CRC-32-checked, zstd-compressed records with one commit
  record per save, so a save is atomic (a torn/interrupted save rolls back cleanly, with no separate
  journal file) — stock's `.eden` saves could be corrupted by an interrupted write. Columns are
  compressed per-chunk and store only their occupied vertical bands, keeping file size proportional to
  actually-built height rather than the full world height.
- `.eden` (and `.eden.gz`/`.zip`) are now **import/export-only**: dropped-in legacy worlds are
  converted to `.emod` on first play and never opened for update again.
- Vendors **zstd** compression into the engine (`Classes/zstd/`) to implement the above; stock links
  only zlib.
- A from-scratch encoder/decoder (`EdenWorldStore`/`EdenWorldSource`/`EdenWorldExport`) and a
  reference/verification tool (`port/tools/emod.py`) with no shared code, used to cross-check every
  byte.
- A one-click, in-game "convert to 64-block height" / "upgrade to 256" path with loss reporting,
  which stock never offered as a round-trippable, lossless-where-possible operation.

## Rendering & lighting
- **Baked top-face shadows** (`Classes/Shadow.{h,mm}`), a Video setting (Off / Classic / Smooth)
  restoring a 1.x-era shading-under-overhangs effect that stock 2.1.1 had disabled (its shadow code
  was dead/commented out, always returning full brightness).
- **Signs**: in-world placeable, paintable, directional sign boards with custom text, rendered as
  textured billboards — a feature stock 2.1.1 (as opposed to a later closed-source update) does not
  have at all.
- **A GL widget toolkit** (`GLWidgets`) — buttons, toggles, sliders, steppers, text fields, scrollable
  lists, tab rails, icon rails, two-line rows, modal dialogs (`GLDialog`) — giving every menu a
  consistent, density-aware (desktop vs. touch) look, replacing stock's one-off per-screen drawing
  code and its UIAlertView-based dialogs (not usable on non-Apple targets).
- A density-correct text rasterizer fix so UI text is crisp on high-DPI displays and no longer
  double-prints in wide status-bar boxes (both stock-era rendering bugs, fixed as part of the new kit).
- Fixed-radius streaming window is now a **runtime-configurable render distance** (Settings › Video,
  4–16 chunks desktop / 4–10-12 on iOS, plus Low/Default/High presets), instead of stock's single
  fixed radius.

## Input & controls
- **Rebindable keyboard controls** (`KeybindsMenu`) — every action key can be remapped from a Settings
  tab, with deliberate support for one key driving two actions (e.g. Ctrl bound to both fly-down and
  crouch). Stock has no rebinding UI at all (hard-coded `switch` on scancodes).
- Hide-HUD (F1), screenshot (F2), and a new double-size (2×2×2) build brush toggle (X, gated behind an
  Experiments setting) — none of which exist in stock.
- A native, cvar-backed Settings screen reorganized into Gameplay/Audio/Controls/Keys/Video/
  Experiments/Saves tabs on the new widget kit, versus stock's flat paginated list.
