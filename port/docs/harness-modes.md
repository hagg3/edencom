# Harness modes and measurement notes

Moved out of `native/README.md`. `eden_native --help` lists every mode (`kModeHelp` in `port/src/harness/main.cpp`); this page holds the per-mode caveats and recipes.

## Phone-layout preview, touch, look, weather and fly modes

**The rendered box is fitted to the engine's aspect, and that is not cosmetic.** `src/seam/
DisplayMode_native.cpp` hands the display module the window's shape (`eden_display_set_viewport`)
and then letterboxes the drawable to the aspect the engine chose — the same two steps
the retired web build's `public/eden-viewport.js` did. Without it a 16:9 layout is stretched across a
4:3 screen, and `gluPerspective` and `Util.cpp`'s raycast both assume the rendered box IS the
engine's aspect, so the scene distorts *and every touch misses*. Reproduce either case on a desktop
with `--window=1024x768` (4:3) and `--touch-profile` (the phone/tablet profile: 200% UI scale, the
on-screen joystick, the touch input model); the regression test is `--touch-selftest
--window=1024x768 --touch-profile`.

`--look-trace` (any run, including `eden-args.txt` on a device) prints one `look.trace` line per touch at its
end: events per frame, how much of the drag the touch look turned, lost or discarded in the slop, and
zero-turn frames (fields in `port/docs/player-input-camera.md`). `--look-selftest` (headless) is the Stage L
gate: the trace, no loss, no staircase, the same turn per window point at five window sizes / UI scales,
smoothing at 30/60/120 Hz with the release flush, a wiggle-tap that builds and a drag that does not, glide,
joystick / two-finger / pitch-clamp arbitration and the latched slop. `--look-mutate=<name>` (`lastonly int
enginepts noflush noslop noclear nodecay unlatched multi clearlatch`) puts one fixed bug back; each must make it fail.

`--weather-selftest[=leg]` (headless, Stage AT; leg `settings` (AT.1a): the Weather / Atmosphere / Reduce flashing rows, tier → `atmo.*` element rows, preset sync, `--atmo=` / `--weather=` overrides; AT.1b `Classes/Weather`: `schedule` (seed determinism, the clear–overcast–rain–storm walk and its time shares, Day-length scaling, easing, pause/off, look identities, `--weather=` forcing), `region` (snow mountain / dry regions / snowline, `weather.snowline`), `record` (the 32-byte `WEATHER` codec, malformed records, `needsSave`'s steps), `save` (record 12 through a save and reload, no save wake, off = no record, a pre-AT world loads clear); AT.1c `verbs` (the `weather.now` / `weather.lock` cvars, `eden.weather` / `eden.weatherlock`, the `weather` event); AT.2b/AT.2c `precip` (rain + High splashes: off = absent, caps × intensity, G3's 600 flat frames, the column-top cache under a roof and after a jump, freed at Off); AT.5 `mist` (fog scale identities, dawn mist, height fog stated on High with mist only, culling past a pulled-in fog end, G3, clear noon culls nothing); AT.6 `clouds` (off = absent, the layer on Low without shadows, shadows on High by day only, storm coverage, G3, freed at Off); AT.7 `ambient` (off = absent, tier caps Low 96 / High 256, forced spawns never pass the cap, G3, night spawns no new motes); AT.4 `lightning` (strike rate, peak ≤ 1.5×, ≤ 2 flashes/s, Reduce flashing dims only, thunder delay 0.5–4 s, dry = rarer + distant, off = 1); AT.2d `rain-audio` (ambience layer 4 starts in rain, stops 3 s after clear; enables audio for the leg, run with `SDL_AUDIO_DRIVER=dummy`); AT.11 `halos` (lamp halos: off = absent, none by day or on Low, three at night from one glow texture, G3 600 night frames, a lamp boxed in by stone loses its halo (AT.11b), the nearest-first lamp walk, Off frees the texture); QA.24 `off` (everything Off: 600 frames draw only the stock 7 effects + 1 sky a frame by `R::counts()`, no texture created or uploaded; `--weather-mutate=lowatmo` must fail)). It deletes and recreates its world (`weather-selftest`) first (AT.11b: the save leg's record 12 made a second local run fail).

`--door-selftest` (headless) checks doors (`docs/world-and-terrain.md` "Doors"): in all four directions a shut one stops a walk from
either side and stays shut, an open one lets it by; the open state over a remesh, a stream-out, mining and a reload; no shutting
on the player or a creature; getting out of a shut panel; autojump and standing up at one; a creature through one; the
session's distance rule.

`--map-selftest` (headless, about 4 s) checks the map (`docs/ui.md` "The map") in a 64z and a 256z world: the same picture from the loaded area, the
saved columns and `map.cache`; one surface built again after an edit; damaged, cut, foreign, empty and missing caches; the frame budget on a fake
clock; the setting, key and pause button; the frozen world; drag, pinch, zoom limits; teleport onto land, water and never-saved land, refused where there
is none; textures freed; saved places: named, renamed and deleted in the list, saved from a spot, their pins, the exact spot and view again after a
warp and a reload, lifted out of a new block, flying in the air, the autosave, 64 at most, a newer or damaged record. `--map-mutate=forgetplaces` (a
place is never owed to the file) must fail it. By controller: `--gamepad-selftest`. Pictures: `--shot` (`map`, `map-spot`, `map-far`, `map-place`, `map-places`).

`--region-selftest` (headless, about 6 s) checks boxes of blocks (`docs/world-and-terrain.md` "Boxes of blocks") in a 64z and a 256z world: read,
write and read again over chunk borders and the window's seam; turns and flips against `isFaceSolid`, `doorBlocks` and the portals' exits; the mesh
against the same edit made with `setCellState`; the light against a fresh sweep, in both lamp profiles and while walking; door and portal halves
under random masked writes; bedrock, fire, water, signs, command blocks, small blocks and the 256 a chunk, mod blocks and stand-ins; undo with a mask;
`RegionUndo`: a chain of edits undone and redone with its trailer, cells changed since, running water, the memory limit, an area that is not loaded, the lifted player;
Select mode: the side looked at, nudging and its limits, Clear with undo, a box too big, ended by another tool or a photo, no tools while dead, the setting off;
prefabs: VuencEdit's files byte for byte, damaged and hostile files, the list with its dialogs and folder, one with a shape; the columns of an outline, and every tool on an L;
refusals that change nothing; save and reopen. It prints the times of a 128³ write and of 64³ and 128³ edits with their undo, without a limit. Its lamp checks run at night, since a day mesh
shows no lamp light. `--region-mutate=norelight`, `=clobber` (an undo writes over what was changed since), `=prefabaxes` (prefab files in the wrong order) and `=wholebox`
(a write ignores the clip's shape) must fail it.

`--fly-selftest` (headless, FM.2) checks noclip at a fixed 1/60 s: it prints Fly's measured cruise, then
noclip's cruise (= `NOCLIP_SPEED`) and crisp stop, pitch steering, a wall Fly stops at and noclip passes,
unstick out of stone vs no drop in open air, lava (noclip unhurt, Fly hurt), the y floor, and a 20 s sprint
whose own column must be resident every frame. FM.4 adds the V cycle + toast text, Allow fly pinning Off,
and the touch slots (hold jump/crouch = fly up/down with `m_jump` never set, fire/blocks taps leave y alone,
the cycle button only when allowed). `--fly-mutate=move` calls `move()` in noclip again and must FAIL it
(native.yml linux/windows). Run it at `--radius=9` and `--radius=16`.

`--move-dump[=FILE]` (headless, a new world in `--docs`) is the oracle for refactors of `Player` and `Model`: one line a tick with
the position, velocity and state of the player and of a creature of each type, over courses of ramps, corner pieces, ice, water, lava,
ladders and vines, trampolines, doors, small blocks, portals, a low ceiling and pickups, and for the player Fly and noclip. **For a change that must not alter
movement, write a file before and after it and `cmp` them** (one machine only: libm differs between platforms); the first differing line names
the leg, the tick and who (`P`, or `C` and the creature type). It is fixed-step and seeded, and calls `Player::setSpeed` itself, since the
keyboard path scales a walk by the measured frame time. It fails if the courses stop reaching a kind of movement they exist for. Not covered:
sounds and ambience, touches (`--look-selftest`), building and mining. The gate `move dump` runs it twice (same bytes) and once with
`--move-mutate=friction` (must differ).

### Previewing phone layouts on the Mac
`--device=NAME` = window size in points + touch profile + safe insets: `iphone16` (852×393, insets 59/0/59/21),
`iphone16promax` (932×430, same), `iphonese` (667×375), `iphonese1` (568×320, the smallest screen), `ipadair2` (1024×768), `ipadpro11` (1194×834, bottom 20).
`--safe-area=L,T,R,B` (window points) overrides the insets SDL reports (`SDL_GetWindowSafeArea`) and feeds the same
seam call (`eden_display_set_safe_insets`, I.2), so the HUD and menus move in exactly as on the device; `--shot` also tints
the unsafe bands red. Works with `--shot`, `--smoke`, the interactive mode and the selftests;
`--touch-selftest --device=iphone16` asserts every HUD hit box lies inside the safe rect (and that it would not without the insets).
`--device=iphone16` logs `[eden-display] profile=touch … -> 694x320 points`, which must match the phone's line.
`--fit-selftest --device=NAME` (I.3) runs `--shot`'s tour without writing images and asserts every kit control drawn
on each screen lies inside the safe rect (the pause menu's own screen asserts it fits; its buttons are excused under
the screens opened from it only while it overflows). Green at `iphone16`, `iphonese`, `iphonese1`, `ipadair2`.
(UI.1) It also asserts every display-face (Jersey) label rasterised on each screen draws its glyphs at the size
asked, as near as whole pixels per font cell allow (`display text drawn at its size`), plus a 20–80 px raster sweep that needs no real window; `--window=1700x940`
on a Mac is the 2 px/pt case by hand.
(UI.2) Its last leg fakes a monitor move (the drawable ×2, or ×0.5 from density 2, point space kept) over the Mods
screen and asserts every label drawn afterwards re-rastered at the new density (no stale blit) and that the stock
`statusbar` line did too; `--fit-mutate=noreraster` must FAIL it. By hand: drag the window between a 1x and a 2x
monitor (or `EDEN_WINDOW_DISPLAY=N`) and look for `[eden-display] raster density a -> b`.
(UI.4b) Per screen it also runs the density checks (text at or above the floor, touch hit boxes 44 pt, or their list row, and apart,
chrome at token size; `docs/ui.md`), on every screen. A modal `GLDialog` forgets the controls and text drawn under its scrim.
`port/tools/ui-device-shots.sh [preset…]` writes every `--shot` page to `TESTERS/iphone-ui/<preset>/` (+ `log.txt`);
the preset `desktop` runs without `--device`. MP.6's pages are `mp-list`, `mp-list-empty`, (MP.8) `mp-list-matchmakers`, `mp-form-add`, `mp-form-edit`,
`mp-form-keyboard`, `mp-profile`, `mp-password`, `mp-connecting`, `mp-error-refused`, `mp-error-name` (over a canned
fixture; `--mp-mock` gives the interactive app the same 7-row list, no sockets, nothing written). `session-*` (HUD, chat bar, Chat, Players, the server menu, pause, Disconnected)
are an offline session with canned lines and peers.
`--pad-in-use` shows any page as a controller player sees it (no touch stick or jump button, crosshair and hotbar on), adds `tool-wheel`, `tool-wheel-small` and `no-tool`, and draws the controller's highlight on the picker pages and adds the page `pad-lost`.
The pages `use` and `use-aside` are a command block 2.5 blocks away: the hint under the crosshair, or with `--touch-profile` the round button.
`--touch-profile` now also forces Input mode to Touch in-process, so a saved Keyboard+Mouse no longer undoes it.
Text rasterises at the Mac's 2 px/pt and the mouse is not a finger: crispness and feel stay device-only.

**The touch profile no longer pins 16:9** (2026-09-07). It did until a real iPad reported black
bars on a 4:3 screen; the aspect now follows the window, and what the pin was standing in for — "do
not lay the absolutely-sized HUD out in a box narrower than the 568 points it was drawn for" — is a
FLOOR on the derived point width in `port/src/seam/DisplayProfile.cpp` instead. On 1024x768 that
gives a 568x426 point space filling the whole screen, and the letterbox becomes a no-op. A player
who wants the shipped framing still has the Classic row in Settings.

Three things differ from the desktop legs and all three are in `native/CMakeLists.txt`'s `if(IOS)`
blocks: the GL context is **OpenGL ES 3.0** (the same surface the retired web build got from WebGL 2, so
the renderer's ES dialect is the most-exercised configuration), the assets are **copied** into the
`.app` rather than symlinked (a symlink would point at the build machine), and the ten UIKit class
names this port stubs are registered as `Eden_*` because real UIKit is in the process.


## Scripted modes (Stage 1's harness)

```
./build/eden_native --p1-gate                                     # boot + 3 engine ticks
./build/eden_native --net-selftest [--server=127.0.0.1:27015]    # MP.1: TCP seam, \n framer, SNAPZ codec vs an
                                                                  # in-process mock; --server adds a live leg
./build/eden_native --mp-selftest  [--server=127.0.0.1:27015]    # MP.2: protocol session (join, PING/PONG, chat,
                                                                  # refusals -> errors); port/tools/mp-live-gate.sh
                                                                  # runs both live against a local edenserver
./build/eden_native --mp-replay=../port/tools/fixtures/mp/replay-1.lines   # MP.7 adds leg 8 (chat: MSG out, guard, /login, panel, feed); MP.3a: offline session world from a
                                                                  # recorded server stream (legs 1/2/5 + E11 gates vs
                                                                  # FILE minus .lines + .expect); --mp-mutate=
                                                                  # noevictcommit|nolandhook must FAIL; --mp-overlay-mb=N
                                                                  # sets the overlay cap (default 48). Re-record / re-derive:
                                                                  # port/tools/mp-replay.py record|expect
                                                                  # MP.3b: leg 3 (step 5c, reconcile, the REGION pacer;
                                                                  # noreconcile must FAIL) and leg 4 (600k-record join +
                                                                  # 2,000-cell relay storm: mp.join / mp.storm lines)
                                                                  # MPR.1: leg 9 (stalled, late and pushed SNAPZ bursts,
                                                                  # signs that return with their block; quietend,
                                                                  # stripanswer, signslost must FAIL)
                                                                  # MPR.4: leg 10 (an edit newer than the reply, /tp,
                                                                  # a VEL-only peer, 20,000 signs; staleedit must FAIL)
                                                                  # and leg 11 (the real join against a scripted loopback
                                                                  # server: taken name, late CAPS, SPAWN in the load,
                                                                  # server lost / Cancel / Reconnect at every stage)
                                                                  # MPR.8: 11f, the EMOD handshake; blindhello must FAIL.
                                                                  # MPR.10a: 11g, the server menu; blindmenu must FAIL.
                                                                  # MPR.5: leg 12 (a hostile server through the same join:
                                                                  # impossible places, screen-breaking text, 12,000 seeded
                                                                  # lines; rawwire must FAIL). --mp-legs=join runs legs 11
                                                                  # and 12 only, as the sanitize and tsan jobs do;
                                                                  # --mp-legs=bench times peers, signs, chat and a dense
                                                                  # reply (mp.bench lines) and checks nothing
                                                                  # MP.4: leg 6 (the intent sites' ACTION/SIGNP lines,
                                                                  # E10 burns, a peer's edits through the engine, no
                                                                  # echo; mp.edits line; --mp-mutate=echo must FAIL)
                                                                  # FIX.1: leg 6h (type 80 refused + meshed safely,
                                                                  # portal pairs via setCellState, lone portal tops;
                                                                  # --mp-mutate=allow80|count80|nopair|loneportal FAIL)
                                                                  # MP.5: leg 7 (peer avatars + glide + snap, POSVEL out
                                                                  # rates and format, a peer leaving;
                                                                  # FT.11: name tag vs gluProject, 1st + 3rd person;
                                                                  # add --windowed --window=1280x720 to also check the
                                                                  # drawn pill's pixels; EDEN_FT11_DUMP=DIR writes the frames)
./build/eden_native --mp-join=HOST[:PORT] [--headless]            # MP.3b: join a server (dev path until MP.6's list);
                                                                  # --mp-name= (default Emod) --mp-password= --mp-type=;
                                                                  # --headless = a live gate (playable, mp.join line,
                                                                  # window hash, leave). --mp-reconcile=0: reconcile off.
                                                                  # port/tools/mp-replay.py live --edenserver PATH runs
                                                                  # it against a local edenserver and checks the hash.
                                                                  # QA.8: --mp-unfocus=SECS: after the join, SECS of the
                                                                  # real loop unfocused; the session must stay up (manual:
                                                                  # 60 s against a local edenserver)
                                                                  # MP.4: --mp-edits (builder) / --mp-hold=FILE (watcher):
                                                                  # port/tools/mp-replay.py edits --edenserver PATH runs
                                                                  # two Emods + a recorder (converge, relayed once, no
                                                                  # echo, the sign round-trips); --mutate echo must FAIL
./build/eden_native --headless --stage1 [--height=256]            # geometry checksum + memory
                                                                  # (+ `.chunkstate`: R.2's state
                                                                  # hash and empty-bit audit;
                                                                  # --empty-shortcut=0 for the
                                                                  # pre-R.2 A/B, --empty-selfcheck)
./build/eden_native --headless --stage1 --at=X,Y,Z --walk=DX,DZ[,DX,DZ...]  # B.5b-1a: then walk, report `walked.*`;
                                                                  # must equal a plain --stage1 at walked.end (port/tools/ring-walk-gate.sh)
                                                                  # P.1a: also `walk.frames` {p50/p90/p99/worst ms, % > 16.7 / 33.3, thermal, battery}
                                                                  # per whole tick (incl. present + the 1 ms scripted-mode yield); drop --headless for the GPU/vsync frame
./build/eden_native --headless --stage1 --at=65536.5,60,65536.5 --mesh-bench=15  # B.5b-2: `.bench` line -- median re-mesh of every
                                                                  # meshed chunk, raw GBLOCK window read, headless frame p50/p90
# B.5b-2: every scripted mode runs at window radius 9 (stock) unless --radius=4..16 (EDEN_WINDOW_RADIUS); a player run
#         follows Settings > Video > Render distance (desktop 4-12 and 16; mobile 4-12), applied at the next world entry.
#         port/tools/ring-walk-gate.sh and ring-light-gate.sh take it from the environment: EDEN_WINDOW_RADIUS=16 ...
./build/eden_native --evict-selftest [--height=256] [--evict-mutate=nosave|nodrop]
                                                                  # B.5b-1b: evict-save, node dropping, autosave (plan §3.4
                                                                  # gates 2/3), an edit to a stale slot mid-bulk-reload
                                                                  # (FX-8); each mutation leg must FAIL (gate 6)
./build/eden_native --ring-light-selftest [--height=256] [--lamp-light=newdawn [--lamp-radius=17]] [--light-mutate=nosync|nomark|nolbmark|r18]
                                                                  # B.5b-1c: lightbox lattice at night, two 160-block walks;
                                                                  # P.10: a lightbox in a remembered-free column + 32 more;
                                                                  # walked light + meshes must equal a full re-sweep +
                                                                  # re-mesh of the same window; each mutation must FAIL
                                                                  # (LM.1: r18 = New Dawn one past the R<=17 cap)
./build/eden_native --light-selftest=modes [--height=256] [--lamp-radius=R]
                                                                  # LM.1: one lamp at night: its bytes at d=0..17 per
                                                                  # profile (Legacy R=5, New Dawn R=15 or R), a live
                                                                  # switch each way == a fresh load (light + meshes), cap
# --lamp-light=legacy|newdawn (any mode): the lamp light profile for the run; --lamp-radius=R: New Dawn's radius (1..17)
./build/eden_native --shadow-selftest [--radius=16] [--height=256] [--shadows=smooth] [--shadow-mutate=nodirty|nodiag]
                                                                  # H.2: baked shadows (Classic unless --shadows=): column tops (on-demand scan) after every
                                                                  # edit, a canopy re-shading the chunk below, mining it back to the exact
                                                                  # mesh, a lightbox at night, a walk vs a re-scan + re-mesh, Off unchanged;
                                                                  # each mutation must FAIL
# H.2: the Shadows setting (Video) defaults to Classic. --shadows=off|classic|smooth overrides it for the run WITHOUT storing it (prefs are global,
#      not per --docs). The CI geometry pair runs --shadows=off; "geometry 64z shadows" runs --shadows=classic and
#      check-stage1.py --shadows asserts the same geom and a pinned full. --stage1 also prints `.shadow` (stale must be 0).
./build/eden_native --headless --stage1 --world=g --at=X,Y,Z --light-lattice=23 --docs=DIR
                                                                  # B.5b-1c: prepare (and save) port/tools/ring-light-gate.sh's
                                                                  # lightbox world; the gate then walks copies of DIR
./build/eden_native --newblocks-selftest [--height=256]   # D.2a: ids 112-127 build, mesh, save, reload
./build/eden_native --registry-selftest --docs=DIR      # K.1-3: block names, palette, missing block, flag compaction,
                                                        # save/reload, refusals (session, full), K.1-4 export (BPL1,
                                                        # fallbacks), reset (CI); --height=256 adds Convert to 64z (CI, linux)
./build/eden_native --lua-api-dump > ../docs/eden-api.lua   # K.8-8: the LuaLS stubs (CI: port/tools/check-lua-stubs.py); exit 1 if an API function has no doc line
./build/eden_native --check-pack=DIR                     # K.8-8: validate a pack folder like the loader + a Lua syntax check; exit 1 on an error
./build/eden_native --content-dump                      # K.2-1: every per-type table + the BlockTraits oracle over 256
                                                        # type values (K.2-2: + sound sets, trait rows; K.2-3: what
                                                        # media/packs/eden/pack.json compiles to), then its
                                                        # SHA-256 (CI pins it and the oracle section:
                                                        # .github/scripts/check-content-dump.py LOG)
./build/eden_native --json-selftest                     # K.2-1: Classes/Json (canonical forms, round trips, every
                                                        # refusal's byte offset, depth/size caps) (CI)
./build/eden_native --pack-selftest=../port/tools/fixtures/content/packs
                                                        # K.2-3: the stock pack the boot loaded == a fresh compile of
                                                        # it; every corrupt fixture refused with exactly its
                                                        # expect.txt; 1 MiB cap;
                                                        # a refused pack leaves the tables alone (CI, every leg);
                                                        # K.2-4: `mod-*` cases are mod packs (lines + `= blocks N`)
# Making a block of your own: docs/content-packs.md "Make your first block"
./build/eden_native --packs-selftest --docs=DIR         # K.2-4: mod packs at run time with port/tools/fixtures/packs/emod_example copied
                                                        # into DIR/Packs: refusals (impostor, broken, empty, duplicate
                                                        # id), every block placed by the console, save + reload, the
                                                        # pack removed (placeholders, bytes kept) and restored, the
                                                        # tile budget, a session loads none, atlas uploads (CI, every leg)
./build/eden_native --hotbar-selftest --docs=DIR        # UX.8-3: the hotbar model + Worlds/<id>/hotbar.json: reader refusals,
                                                        # select/scroll, smart replace, target swap, the HUD's pick
                                                        # sites, save + re-enter, hostile files, mod slots, jump-build with the hand switched (CI, every leg)
./build/eden_native --mods-selftest --docs=DIR          # K.3: the mod manager's model in DIR/Packs: mods.json enable
                                                        # list + order, requires/conflicts, the mod-list hash, world
                                                        # mods, zip install/update + refusals, the catalogue parser
                                                        # (K.8-3: a catalogue id the zip does not carry is refused, an older
                                                        # version waits for confirmation; --mods-mutate=anyid must FAIL it)
                                                        # (WB: + the bundled Wonder Blocks seeding into Packs/, which
                                                        # only interactive starts do; harness runs never seed);
                                                        # QA.7 leg 9 plays two 64z worlds: the world-entry "mods that
                                                        # are off or missing" notice names the disabled pack
./build/eden_native --lua-selftest --docs=DIR           # K.4: sandboxed Lua mod scripts (docs/scripting.md): test packs; leg 12 (QA.3): hostile C calls (__gc, patterns, string.rep, table.move) each end < 2 s; legs 29-30 (K.6-4): creature handles, setpos/setvel (--lua-mutate=nogen / nonfinite must fail); leg 29b: dead creatures and the 300-slot pool; leg 31 (K.6-7): eden.player() fields, eden.look() (--lua-mutate=lookbuild must fail); K.8-6: the Mods pane after a world closes (--lua-mutate=noreport must fail); K.6-1b: `use` how="tap"
                                                        # in DIR/Packs; load order, the sandbox, eden.* == the block verbs,
                                                        # player-edit events, eden.wait, the shared work budget, CPU
                                                        # pauses/stops, the memory cap, maxErrors, the pack hash, session
                                                        # and close. --lua-mutate=hook|sandbox|loadearly|caperror|usefilter|signnocache|storenotdirty|leaveaftersave|toastflood|dialognoqueue|dialognoclamp|nogen|clipmem must FAIL it (CI, every leg); leg 33: clips (eden.copy / prefab / selection, clip:*); leg 22 (K.6-5): eden.store saved in MOD_DATA; leg 23 (K.6-2): `leave` before the exit save;
                                                        # K.8: leg 13 `load` once after a paused/starved top level, leg 14 the 64-coroutine cap skips, never errors;
                                                        # K.8-B: leg 15 a clashing short command name (`mod pack:name`), leg 16 the total memory cap,
                                                        # leg 17 `scripts reload` re-reads the script files; K.6-4a: leg 29 creature handles (slot, generation)
./build/eden_native --content-dump --packs=../port/tools/fixtures/packs/emod_example
                                                        # K.2-4: also the `## mods` section
./build/eden_native --keybind-selftest                  # 5.2/5.3: a rebind works AND the old key stops (also: Q the block picker, E Use, and the one-time key reset)
./build/eden_native --recolor-selftest --docs=DIR       # W.2 (b): paint/door/creature-skin recolour inputs + textures
                                                        # (boots with the display profile applied first, like a window)
./build/eden_native --display-selftest --docs=DIR       # W.2 (c): stock 568x320 HUD rects byte-exact, the derived point
                                                        # space, idempotent re-layout, profiles, aspect clamps,
                                                        # X.20's whole-px-per-point snap (desktop)
node ../port/tools/convert64-crosscheck.js ./build/eden_native ABS_DIR
                                                        # W.2 (e): runs --convert64-selftest (256z world with content
                                                        # above y=63; convertWorldTo64 on the .emod and a .eden) and
                                                        # asserts eden-convert.js --to-64 reports the same counters
./build/eden_native --classic-selftest --docs=<scratch dir> [--classic-fixture=PATH] [--classic-mutate=tables|trunc|noborder]
                                                                  # H.4: the seeded Classic generator. 159 saved columns of a 2011 world
                                                                  # (port/tools/fixtures/classic/, the default path from native/)
                                                                  # regenerate byte for byte; four per-profile hashes are pinned (macOS
                                                                  # arm64 values; every CI target must match); a 64x64 window == its 16
                                                                  # columns; the GENERATOR record + .eden mirror; then worlds in --docs:
                                                                  # legacy load + cave detection + record written once, export mirror,
                                                                  # mirror import, an unknown revision => void. Each mutation must FAIL.
./build/eden_native --headless --stage1 --classic=SEED[,SCALE4[,CAVES[,HILLS[,TREES]]]] [--height=256] ...
                                                                  # H.4: a world the run CREATES is Classic (the tab's defaults; SCALE4
                                                                  # 4/6/8/12/16 at 256z). CLASSIC=--classic=... port/tools/ring-walk-gate.sh. CAVES 0 Off/1 2011/2 Deep (X.13). `--world=` also accepts `_` for a space (X.16); stage1 prints `first-load N ms`.
./build/eden_native --props-selftest --docs=<scratch dir> [--props-world=FILE] [--props-mutate=nogen|nolamp]
                                                                  # H.15: World Properties through the real screen. Caves Off -> Deep on
                                                                  # a Classic world (Cancel first: nothing written) regenerates untouched
                                                                  # land and keeps an edited column byte-equal; Caves back restores it;
                                                                  # home lifted to the new surface, pos on saved land kept; a 1.x world's
                                                                  # detected caves + one record on a name-only save (no dialog); Scale
                                                                  # read-only on 1.x / a slider on 256z; Flat's type row. LM.2: Lamp light record round trip. LM.3: auto-detect legs
                                                                  # (imported 256z / promoted / 64z / Emod-made / player's pick / toggle off). Uses the
                                                                  # --classic-fixture default. --props-world times reading one more world
                                                                  # in --docs (gate 4). LM.2: Lamp light row (record 14: pick, reopen, compaction, unknown mode kept, applied at load, next world back at
                                                                  # Legacy). Mutations nogen (no GENERATOR) and nolamp (no LIGHTING) must FAIL.
./build/eden_native --photo-selftest                              # H.16: the in-game photo's PNG encoder (round-trip through zlib; headless); photo mode's fog stands farther back than play's at every Render distance
./build/eden_native --trailer-selftest [--trailer-file=W.eden|W.emod ...] [--world=NAME --docs=DIR] [--trailer-keep] [--trailer-no-dirty-mark]
./build/eden_native --headless --folders-selftest --docs=DIR   # K.0w-2: loose .emod -> Worlds/<id>/ adoption on a fixture (layout, bytes unchanged, every .migrating state, delete/rename/photo, rule-4 guard, Save plain copy); --folders-phase=fixture|adopt|verify are the steps of port/tools/folders-crash-gate.sh <eden_native> <abs scratch> (EDEN_TEST_ADOPT_KILL_AFTER=<n>)
port/tools/folders-crash-gate.sh <eden_native> <abs scratch>   # K.0w-2: 29 adoption kill points (EDEN_TEST_ADOPT_KILL_AFTER); in CI
port/tools/folders-getworlds-gate.sh <eden_native> <abs scratch>   # K.0w-3a: --browser-selftest killed at staging steps 1-6 (EDEN_TEST_STAGE_KILL_AFTER); manual
port/tools/folders-stage-gate.sh <eden_native> <abs scratch> <64z .eden named convert64-xcheck>   # K.0w-3: kills a convert-on-play at every staging step (EDEN_TEST_STAGE_KILL_AFTER=<n>); the same env var kills Get Worlds / Storage import commits
                                                                  # D.3a: the sign/command-block trailer model. Synthetic legs always;
                                                                  # each file must parse -> serialise byte-identical; with --world (a
                                                                  # world with signs already in DIR, either container) edits sign 0,
                                                                  # saves with zero dirty columns, reloads, checks the bytes on disk and
                                                                  # every column, then removes every record. --trailer-no-dirty-mark is
                                                                  # the mutation (must fail). Pair with `emod.py trailer --diff`.
./build/eden_native --creature-selftest --docs=DIR               # LG.7 (headless, CI): the 7 .edm creature models load,
                                                                  # pose (every quarter frame, as DrawModel does) and
                                                                  # CPU-skin; hashes pinned on macOS arm64 to the PowerVR
                                                                  # SDK's own output (structural elsewhere). Checked
                                                                  # failing with one matrix sum regrouped.
./build/eden_native --settings-selftest                           # QA.19: every settings row set; values + what they write equal
                                                                  # ../port/tools/fixtures/settings/dump.txt, and a pre-QA.19 prefs
                                                                  # file reads back to it (port/docs/ui.md). --settings-capture=<dir>
                                                                  # (SIM.6: plus the Developer tools migration from the old dev_console/debug_menu keys)
./build/eden_native --camera-selftest                             # H.12: third-person camera (headless). Centre pick hits the same
                                                                  # block in all three views (13 ahead: only reachable if the ray starts
                                                                  # at the player), a block behind the player neither picks nor blocks,
                                                                  # pull-in at a wall and back out, the frustum is the drawn view's, F5
                                                                  # cycles the camera_view setting, the body slot is never picked or
                                                                  # counted. Checked failing with the ray slide or frustum fix removed.
./build/eden_native --signs-selftest --world=NAME --docs=DIR --at=X,Y,Z [--signs-mutate=bottom|nohook]
                                                                  # D.3b + D.3c: the sign pass's probe (in range / drawn / hidden),
                                                                  # then the SIGN tool on a floating anchor through the real prompt:
                                                                  # 4 sides + top, bottom refused + toast, edit, empty edit deletes,
                                                                  # paint colour, a block in front hides; the picker cell + a real
                                                                  # screen tap; mining / TNT take the signs; mining a command block's
                                                                  # steel takes only its CMB1 record; save + reload. The two mutations
                                                                  # must fail. Pair with `emod.py trailer --diff`.
                                                                  # D.4b: a real right-click (SDL events, wall clock) that opens the
                                                                  # prompt leaves no build pulse / held key behind; the CMD tool:
                                                                  # place, 5-face skin, edit via the 6-line prompt, 511 cap, empty
                                                                  # clears, running = green, sign on its face, 513th refused, picker
                                                                  # cell + screen tap, mining. Needs the adder (it has command blocks).
./build/eden_native --cmds-selftest --world=NAME --docs=DIR --at=X,Y,Z [--cmds-mutate=nodepth] [--cmds-trace]
                                                                  # D.4c: the command-block interpreter. Needs the 3-bit adder
                                                                  # (--world="3 bit adder" --at=65537.2,34.3,65524.2): parser legs,
                                                                  # all 99 scripts parse, Reset 3 + 4 = shows 7 on its display and
                                                                  # eight more sums 0..14 come out right; then set/fill/paint, wait,
                                                                  # if/unless, run 8 deep, 32 at once, the safety rules, say/tp/
                                                                  # gold/heal/hurt/flash/night/spawn/fire/explode, @step/@near/@timer,
                                                                  # a real screen tap, the frame budget, nothing surviving a reload.
                                                                  # Fixed 1/60 s etime. nodepth must fail the depth leg.
                                                                  # Not in CI (the adder is gitignored); its literal-script
                                                                  # parser leg is shared with --console-selftest.
./build/eden_native --console-selftest --docs=DIR [--console-corpus=PATH] [--console-reference=PATH] [--console-mutate=anchor|noreg|flipburst|unbound|noflag|exprguard|slice]
                                                                  # C.1 (docs/console.md): the command-block language as a
                                                                  # console line. World-free: the shared parser table, gate 1
                                                                  # (port/tools/fixtures/cmds/corpus.txt with block and console
                                                                  # options), the kVerbs table vs the parser's errors. Then a
                                                                  # fresh world: gate 2 (21 scripts pressed on a block == typed
                                                                  # standing on it), jobs/stop/`=`/sink/OP_EXT/timeHook.
                                                                  # C.2 adds gates 3-5 (cvars over Settings/keybinds/world,
                                                                  # completion/help/history, gating, world.name save+reload).
                                                                  # Every CI leg; anchor and noreg (bridge off) must FAIL it.
./build/eden_native --console-dump --docs=DIR                     # C.10: the generated tables of docs/console-reference.md
                                                                  # (port/tools/console-reference.py splices them in; --check verifies)
./build/eden_native --sign-shot=PREFIX --world=NAME --docs=DIR --at=X,Y,Z --look=YAW,PITCH [--signs=0] [--mem-trace]
                                                                  # D.3b: a real window; PREFIX-signs.bmp + the probe line.
                                                                  # --signs=0 turns the pass off (the memory A/B).
./build/eden_native --empty-bit-selftest [--height=256]           # R.2: empty bit across a block
                                                                  # placed in / removed from air; OPT.F4: the chunk is lazy
                                                                  # until the block, the shared air plane stays zero, save +
                                                                  # reload keeps the block in its own band only
                                                                  # (--empty-bit-mutate=noalloc must FAIL it)
./build/eden_native --base-selftest --docs=<absolute dir>   # G.2b-0: the de-ObjC replacement layer (Classes/StrUtil, eden_fs/EdenFile, eden_bundle_path, the flat prefs store) vs the Apple vectors
./build/eden_native --horizon-selftest --docs=$PWD/hz   # RD.7b: the horizon grid: the cell rule (made-up columns, and every column of Eden.emod against eden-4.png), the generators, the toroidal grid, the save hook, the reopen's backfill, `.emod` bytes equal with it on and off, off in a session; RD.7c: the patch meshes leave no slit at any pair of LOD steps, the draw's hole is the meshed columns, photo mode's fog starts farther back; RD.7d: the step hysteresis, a 2 km walk and a teleport on a clock that ticks once a unit of work, a rebuild on a palette or atlas change
# --horizon=off|near|far overrides Experiments > Horizon for one run (not stored); --stage1, --scene-shot, --sky-shot and --weather-selftest force off without it
./build/eden_native --horizon-shot[=PREFIX] --docs=DIR --at=65536,110,65536 --look=0,-25 [--radius=N]   # RD.7c: window. The horizon off / near / far, from --at and from the ground there, in play and photo mode: 12 BMPs, PREFIX-<mode>-<high|low>-<play|photo>.bmp, and a line of patches, draws, quads, holes for each
./build/eden_native --smallblocks-selftest --emod-fixtures=../port/tools/fixtures/emod --docs=$PWD/sb   # MB.2: small-block hosts: SmallHost.h functions; every .eden output (all targets, both upload bodies) of f256-small.emod byte-identical to the same world with its hosts cleared, no type byte 80, the report's count, Convert to 64z refused; then on a 256z world the host API (create, upgrade, collapse, refusals, 256-per-chunk cap, setLand choke), save + reload, a count-0 record, an orphan 80 as air (not modified); MB.3: the mesher (exact counts for 1/2 and 1/4 hosts, opaque and see-through, culling against a full block, a host of the other size, six cubes round it and a host across a chunk border, every cell vertex on a full block's tile corner has that corner's uv, count == fill); MB.4: the pick (`SmallPick.h`, then `findWorldCoords` from a real camera at slab walls), `Player::smallEdit` place / upgrade / mine / paint, a size-1 paint and mine of a host, where the Build size applies and its cycle; MB.5: a walker steps onto a 1/2 slab and a 1/4 step, a 3/4 wall stops it, a flier ignores cells, `boxBlocked` per cell; --emod-mutate=dropsmall, --export-mutate=keep80 or --mesh-mutate=hostcount must FAIL it
./build/eden_native --smallblocks-selftest=budget --docs=$PWD/sbb   # MB.3: writes ../TESTERS/mb/budget/A.emod (a street: 2,000 1/2 slabs and stairs + 500 1/4 trims over 12 chunks, plus B: one chunk of 256 1/4 checkerboard hosts) and A-prime.emod (every host its own type as a full block); prints both streets' vertex counts, B's count and its rebuild2 ms (checks B = 294,912 and <= 8 ms); not a CI gate
./build/eden_native --emod-selftest --emod-fixtures=../port/tools/fixtures/emod   # S.3: .emod store + streaming converter gates (byte-identical to emod.py; crash/corrupt/open-time; QA.4 decode ceilings; QA.13 resync budget: a 4 MiB tail of tags opens in < 1 s; K.6-5 MOD_DATA framing; MB.1 SMALL_BLOCKS + flags bit 1; every export target and both upload bodies of 11 version/height/slot-count shapes read the way Eden finds its creature block); --emod-quick strides the crash points; --emod-work=DIR is its scratch directory; --emod-mutate=dropunknown (compaction drops reserved record types again) or =createover (a new world created over an existing one) or =norenameretry (a failed first-save rename closes the store) or =smallnewest (compaction keeps only the newest SMALL_BLOCKS) or =smallnoflag (hosts written without the small-blocks flag compaction), or --export-mutate=sourceshape (a same-height export keeps the source's version and creature slots), must FAIL it
./build/eden_native --emod-selftest --emod-file=<W.eden|W.eden.gz> --emod-ref=<emod.py convert --epoch 0 output>   # S.3: one real world, streamed; time, peak held, peak RSS
./build/eden_native --headless --stage1   # S.8: every world is an .emod (--world-format=… is accepted and ignored); a .eden converts when played (S.5d). --save-roundtrip / --background-selftest take it too
./build/eden_native --bundled-map-selftest --bundled-emod=../Eden.emod   # S.6: all 32,400 bundled columns read back from Eden.emod (0 damaged); the RLE side-by-side went with the RLE reader, `emod.py verify-default` still checks the bake
port/tools/hostile-world-gate.sh <eden_native> <abs scratch> [python with zstandard]   # QA.2: worlds whose header spawn/home/yaw or a creature hold NaN/1e30/inf (made by `emod.py hostile`) load, play and save; CI `sanitize` (UBSan aborts on the unfixed casts)
./build/eden_native --convert-prompt-selftest --docs=DIR --world=NAME --convert-answer=upgrade|keep|cancel   # S.5e: Play a 64z .eden in DIR, answer "Convert world" through its buttons; asserts the .emod's bands + the played height (cancel: nothing written, asks again)
# S.5e: every scripted mode (and --live-cmds) converts at the SOURCE's height unless --upgrade-256z=1 (EDEN_UPGRADE_256Z);
#       a player run follows Settings > World > Saves > "Convert to 256 high" (default on). --import-256z for --import.
./build/eden_native --light-selftest [--height=256]               # R.3: lightbox place/saturate/
                                                                  # repaint/break across the seam,
                                                                  # light hash per step (add
                                                                  # --light-selfcheck: stock dense
                                                                  # array kept as a reference);
                                                                  # B.5b-1c: + a lightbox on the window
                                                                  # edge must not wrap (--light-mutate=wrap fails it)
#   --stage1's `.light` line: the light hash (R.3's gate; take it on a world WITH lightboxes)
#   --read-budget-bands=0: R.2b's A/B lever (stock column-read budget)
./build/eden_native --headless --save-roundtrip --world=rt1       # save -> quit -> reload
./build/eden_native --smoke --frames=300                          # window; draw calls + pixel readback
                                                                  # + `frame ms:` wall time per world frame
                                                                  # (worst, >=100 ms; `settled` skips the first 60)
./build/eden_native --input-selftest                              # Stage 2: synthetic SDL events
./build/eden_native --gamepad-selftest                            # Stage 2: SDL VIRTUAL gamepad (also *Use* on every input, Select mode)
./build/eden_native --audio-selftest                              # Stage 2: decoders (every bundle sound > 0 frames) + mixer; in a
                                                                  # world: the Music volume setting
                                                                  # survives the engine's crossfade,
                                                                  # Music on = an in-game song
SDL_AUDIO_DRIVER=dummy ./build/eden_native --audio-bench --docs=$PWD/b   # AUD.0, measurements, no asserts:
                                                                  # every bundle sound decoded (count, PCM
                                                                  # bytes, ms) and dr_mp3 stream cost per long
                                                                  # mp3 (ms per audio second), the biggest files
                                                                  # and the 40 slowest effects (Apple builds
                                                                  # compile dr_mp3 for it). =session plays a
                                                                  # world in real time for --perf-seconds with
                                                                  # every layer busy (mute with
                                                                  # --set=master_volume=0) and prints the
                                                                  # backend counters + process CPU per minute.
                                                                  # On iOS each step also prints the
                                                                  # AVAudioSession category/options/hint.
./build/eden_native --background-selftest --world=bg              # Stage 4.2: save-on-background,
                                                                  # via the SDL event WATCH; QA.8: a pushed
                                                                  # FOCUS_LOST, 1 s of the real loop: 3..20 passes
./build/eden_native --load-fail-selftest --docs=<scratch dir>     # QA.6: a world with a bad header CRC is refused (reason on the status bar); the next good one reaches PLAY; the menu music plays and no window is held; a version 9 `.eden` shows the converter's reason
./build/eden_native --save-fail-selftest --docs=<scratch dir>     # QA.5: a save under RLIMIT_FSIZE
                                                                  # fails visibly and loses nothing;
                                                                  # --save-fail-mutate=exit|stream FAIL it.
                                                                  # Warp Home with the file unreadable plays on
                                                                  # (=reopen FAILs it); a warp whose load fails
                                                                  # goes to the menu and saves nothing
./build/eden_native --ui-selftest --docs=<scratch dir>            # QA.22: Escape-per-screen legs (--ui-mutate=menuback must FAIL); K.7-2b: the pack settings page (--ui-mutate=settingsinpack must FAIL); 
                                                                    # 5.4 + N.4.5: settings Toggle/
                                                                  # Slider drag/radio page via pointer
                                                                  # events; U.3: 7 tabs hold every
                                                                  # row, Escape steps back Keys ->
                                                                  # Settings -> pause menu; a GLDialog prompt typed
                                                                  # into with pushed SDL text/keys;
                                                                  # a played world renamed on disk
                                                                  # (only the 50 name bytes change);
                                                                  # 5.5: pause menu -> Settings ->
                                                                  # Back -> Resume, by real taps;
                                                                  # C.3: the HUD console button
                                                                  # button, Return/Up/Down/Tab, the
                                                                  # Variables + Help tabs, the strip,
                                                                  # Escape x2, the console key;
                                                                  # C.4: Up/Down/Tab keys, a faked
                                                                  # on-screen keyboard (full layout
                                                                  # above it, auto strip, back);
                                                                  # 5.6: main menu row tap /
                                                                  # drag / wheel / scrollbar /
                                                                  # Delete (Cancel, then Delete,
                                                                  # file gone) / Play -> dialogs;
                                                                  # U.5: New opens New World, Back
                                                                  # makes nothing; typed name + Flat
                                                                  # + Classic 64 + Play -> a flat 64z
                                                                  # world, no dialog, header name =
                                                                  # typed; Escape: field, then screen;
                                                                  # 5.7: block + colour picks;
                                                                  # D.2p: picker page 2 (arrows,
                                                                  # [ ], wheel, 112..127 in order,
                                                                  # SIGN/CMD veiled, TNT 2nd pick)
./build/eden_native --browser-selftest --docs=<scratch dir>       # 5.9: Get Worlds OFFLINE (fixtures
                                                                  # it writes under <docs>/.net-
                                                                  # fixtures): tabs, archive filter,
                                                                  # Featured/Recent/More/Search,
                                                                  # zip / zip-in-zip / gzip imports,
                                                                  # a refused HTML "world", the
                                                                  # unreachable-server state, and a
                                                                  # downloaded world played; S.5:
                                                                  # Share > Export (.eden.gz) and
                                                                  # Share > Upload to a fixture
                                                                  # upload2.php (multipart + gzip).
                                                                  # Also with
                                                                  # (downloads land as .emod). CI gate
                                                                  # NB: give --docs an ABSOLUTE path
                                                                  # (Texture2D resolves relative ones
                                                                  # against the bundle: the preview
                                                                  # check fails otherwise)
python3 -I ../port/tools/http-gate.py ./build/eden_native --http-selftest={url} --docs=<scratch dir>
                                                                  # AND.7: the platform's HTTP backend over a real socket;
                                                                  # --http-mutate=nocancel must FAIL
./build/eden_native --net-live-selftest --docs=<scratch dir>      # 5.9: the same against the REAL
                                                                  # archive + both Eden servers; the
                                                                  # smallest archive world is
                                                                  # downloaded and loaded. Not a gate
#   --net-fixtures=DIR (or EDEN_NET_FIXTURES): answer every fetch from DIR/<host>/<path>@<query>;
#   a POST is answered from DIR/<host>/<path> and its body saved as DIR/<host>/<path>.posted.

# Stage S / S.5-S.5c world tools: no window, no engine, no save directory; the SAME production code
# (2026-10-11: they also work from EDEN_ARGS / the iPad's Documents/eden-args.txt -- before, only a real argv reached them.
#  On iOS the process _Exit()s with the tool's return code, since an app's main returning does not end it.)
# the menu runs (src/seam/WorldTools_native.cpp).
./build/eden_native --export=W.emod|W.eden --export-out=OUT [--export-target=own|Legacy64z|NewDawn256z|NewFormat256z]
                    [--export-signs=keep|prune] [--export-gz] [--export-dry]   # report JSON + the file
./build/eden_native --import=W.eden|W.gz|W.zip --import-out=W.emod [--import-kill-after=BYTES]
                                                                  # ImportJob: pre-flight, layers,
                                                                  # convert; kill-after _exit(137)s
                                                                  # prints an `import-profile` line (X.5): read / inflate /
                                                                  # feed (spill encode+write) / build / sync / verify / rename, ms
./build/eden_native --upload-src=W --upload-png=P.png --upload-body=FILE [--upload-server=current|legacy]
                    [--upload-post | --upload-url=URL] [--net-fixtures=DIR]    # build (+ POST) the body
#   EDEN_TEST_FREE_BYTES=<n> | <pre-flight>,<later> and EDEN_TEST_TEMP_CAP=<n> force the low-disk paths.
./build/eden_native --shot=PREFIX                                 # window: home (I.7), menu (the
                                                                  # world list), kit (a settings-shaped
                                                                  # window, one row of each kind) +
                                                                  # kit-parts (every loose part in
                                                                  # every state), newworld (U.5;
                                                                  # Normal) + newworld-flat,
                                                                  # settings (Gameplay)
                                                                  # + settings-<tab> (U.3: audio,
                                                                  # controls, keys, video,
                                                                  # experiments, world, + the pages
                                                                  # experiments-online, video-
                                                                  # atmosphere, world-weather), hud,
                                                                  # hud-status, picker-blocks,
                                                                  # picker-blocks-p2 + hud-newblock
                                                                  # (D.2p), hud-sign, picker-blocks-
                                                                  # p2-sign, sign-prompt, hud-cmd,
                                                                  # cmd-prompt (D.3c/D.4b),
                                                                  # picker-colors (5.6/5.7),
                                                                  # pausemenu, pausemenu-settings
                                                                  # (5.5), pausemenu-debug, debug,
                                                                  # debug-shot (+ a real Debug-menu
                                                                  # PNG in <docs>/Screenshots), console, console-complete,
                                                                  # console-variables, console-help,
                                                                  # console-strip (C.3), console-keyboard,
                                                                  # console-keyboard-tall (C.4), mod-menu, mod-menu-rail,
                                                                  # mod-menu-tabs (K.7-3a), mod-menu-choice, mod-ask,
                                                                  # mod-input (a mod's dialogs), dialog, menu-world,
                                                                  # rename (the N.4.5 prompt),
                                                                  # browser + browser-current (5.9,
                                                                  # live unless --net-fixtures).
                                                                  # Runs with vsync OFF, so it also
                                                                  # works with the display asleep
#   EDEN_WINDOW_DISPLAY=N (desktop, any windowed mode) opens the window centred on display N
#   (0-based), e.g. to shoot the same window on a 1x and a 2x monitor (X.20).
./build/eden_native --scene-shot[=PREFIX] [--state-trace=FILE] [--render-scale=75] [--window=WxH]
                                                                  # G.5b-0: window. A scratch world with every
                                                                  # object kind, fixed etime, the engine RNG
                                                                  # pinned, user input and focus ignored; 3
                                                                  # poses x day/night, full frame + each pass
                                                                  # alone = 66 BMPs. --state-trace: one line
                                                                  # per draw of the day pose-0 frame. Compare
                                                                  # two builds with port/tools/shot-diff.py
                                                                  # (normalise tex=on:N in traces: GL names
                                                                  # are not stable between builds). The log
                                                                  # prints "models {nNumMesh...}": a binary
                                                                  # run outside its build dir loads no
                                                                  # creatures (set EDEN_BUNDLE).
./build/eden_native --sky-shot[=PREFIX] [--sky-times=T,T,...]    # DN.3: window. Scene-shot world, day/night
                                                                  # cycle on + locked, one frame per clock time
                                                                  # (default 0,0.2,0.26,0.3,0.5,0.7,0.74,0.8)
                                                                  # x 2 poses (level, up): PREFIX-tT-<pose>.bmp
                                                                  # DN.5: + the night flip at dusk and dawn
                                                                  # from the scene pose: flip-<d>-pre / -0 (no
                                                                  # update yet) / -1 / -settled; prints the
                                                                  # baked-chunk split and the flip count (2)
                                                                  # AT.2a: with --weather=KIND (not off/clear)
                                                                  # also nocycle-level / nocycle-up (the cycle-
                                                                  # off sky under that weather)
                                                                  # AT.2b: with --weather=rain and --atmo=low|high
                                                                  # also rain-open / rain-roof (noon; a stone
                                                                  # roof above the eye stops the streaks)
                                                                  # AT.3: with --weather=snow: snow-open
                                                                  # AT.6: any --atmo=low|high shows the cloud
                                                                  # layer in every frame (High: + shadows);
                                                                  # without --atmo the set is unchanged
./build/eden_native --atmo-shot[=PREFIX] [--window=1280x720]       # AT.11: window. The scene-shot site + an annex
                                                                  # (pool, grass, canopy, three lamps); one frame per
                                                                  # atmosphere effect (clouds over the day, overcast,
                                                                  # rain High/Low/splash/night, storm, snow, mist,
                                                                  # water tint, under water, ambient
                                                                  # leaves/embers/fireflies, lamp halos near/far,
                                                                  # AT.11b: a walled-off lamp, green-painted lava),
                                                                  # each forcing its own tier and weather, plus a
                                                                  # base (all off) site/pool/under; a counter line per
                                                                  # frame. Refs TESTERS/atmosphere/at11/
./build/eden_native --render-selftest                             # G.5b-0, headless (CI): the renderer's
                                                                  # invariants over menu, world, its menus;
                                                                  # negative checks; the signs pass contract;
                                                                  # FIX.2 huge-chunk leg (--render-mutate=u16cap
                                                                  # must FAIL it); --render-mutate=clipleak: a 2D
                                                                  # clip never cleared must FAIL the invariants;
                                                                  # RD.7c: --render-mutate=depthleak: a split depth
                                                                  # range never put back must FAIL them (horizon on)
./build/eden_native --render-selftest-gl                          # the same in a window + the GL unit
                                                                  # checks (programs vs ES 1.1 on the CPU; lit
                                                                  # and skinned vs CPU; R3 cache, R8).
                                                                  # port/docs/renderer.md
./build/eden_native --lit-oracle[=DIR]                            # G.5b-4, macOS window: R::drawLit vs real
                                                                  # fixed-function GL (CGL legacy 2.1) on 7 lit
                                                                  # scenes, <= 2/255; DIR gets their BMPs. Exit 2
                                                                  # where no legacy context exists
./build/eden_native --perf-probe --radius=N [--headless|--window=WxH] [--height=256] [--perf-paced] [--at=X,Y,Z] [--mem-trace]
                                                                  # OPT.0: RAM + CPU baseline of one render distance (one process
                                                                  # per radius). Phases menu/load/idle/walk (4 x 192-block square
                                                                  # at 0.25 block/frame)/save/menu2, `[eden-perf] <phase> {json}`:
                                                                  # phys_footprint, the OS lifetime peak, malloc in-use, GL buffer
                                                                  # and live texture bytes (0 headless), frame/mesh/stream/light ms
                                                                  # p50/p95/p99/max. Ticks timed back to back (vsync off, no yield);
                                                                  # --perf-paced sleeps out each 60 fps frame, untimed, which on an
                                                                  # M2 makes the same work ~4-7x slower (the OS clocks the core down).
                                                                  # --at defaults to the map centre. Driver + table:
                                                                  # port/tools/perf-probe.sh OUT_DIR [args] (RADII, MODES, WINDOW).
                                                                  # EDEN_PERF_TEX=1 also prints one [eden-tex] line per live texture (label, size, format, bytes) at each phase.
                                                                  # OPT.1: each line also carries `ledger`, the resident world by
                                                                  # structure (chunk objects, blockarray, light store, all-air and
                                                                  # unpainted chunk counts). EDEN_PERF_HOLD=<phase>[,<s>] parks the
                                                                  # run there (20 s) so `heap <pid>` / `vmmap` snapshot that phase.
                                                                  # Unlike every other scripted mode it leaves the mesh checksum
                                                                  # off (docs/rendering.md), so its meshing ms are a player's.
                                                                  # `rebuilds`/`rebuilds_empty` count rebuild2() calls (all / to no
                                                                  # faces); `rebuild_ms`/`rebuild_empty_ms` time them only in a
                                                                  # -DEDEN_F3_HOOKS=ON build (0 otherwise), and only in a phase
                                                                  # that starts no F3 event (a bulk reload or teleport resets the
                                                                  # counters mid-phase): `load`'s first window mesh is one.
./build/eden_native --perf-scenario=NAME [--perf-seconds=S] [--perf-paced] [--radius=N] [--headless|--window=WxH]
                                                                  # OPT.3: --perf-probe's CPU-per-frame form. After the `load`
                                                                  # phase it sets one play situation up and times S s (10) of it,
                                                                  # `[eden-perf] <name> {json}` with every PassTimers pass as a
                                                                  # per-frame mean (`pass_mean_ms`) and, for edits, the frames
                                                                  # that carried one (`action_frame_ms`). NAME: menu (no world),
                                                                  # still, walk (15 b/s square), fly (90 b/s line), edit (15
                                                                  # builds/breaks a second), lamps (midnight, 49 lamps placed,
                                                                  # then still; placement is `lamps-place`), water (4 sources
                                                                  # flowing), fire (a 10 x 10 wood slab burning), pause (in-game
                                                                  # menu open). `[eden-perf] scenario <name> pid=` marks the start
                                                                  # of the timed window, `[eden-perf] sim` counts liquid cells and
                                                                  # burning blocks before and after. Run it paced: unpaced frames
                                                                  # run at 10-80k fps, where etime-driven work (liquids every
                                                                  # 0.5 s, fire) vanishes per frame and walk/fly overshoot.
                                                                  # Driver: port/tools/perf-cpu.sh OUT_DIR (timing run + a
                                                                  # macOS `sample` run per scenario, ranked by
                                                                  # port/tools/sample-top.py; `sample` needs the task port, so
                                                                  # not from a sandboxed shell).
                                                                  # OPT.4: NAME `load` opens the world three times in one process
                                                                  # (cold = created, then two warm; EDEN_PERF_LOADS=N for more)
                                                                  # with every frame of menu_play -> PLAY -> the window's first
                                                                  # meshing kept and tagged (load-thread / finish / play):
                                                                  # `[eden-perf] loadtimes`, `quit`. NAME `tour` is one session in
                                                                  # tagged segments (play-settle, teleport-centre, still, walk,
                                                                  # teleport-back, fly, teleport-spot, edit, save; one
                                                                  # `[eden-perf] <segment> {json}` each). Both end with
                                                                  # `[eden-perf] worst {...}` (the worst 1 % of frames, 10-60;
                                                                  # EDEN_PERF_WORST=N sets the count) naming each frame's biggest
                                                                  # share (mesh, dynamics, update-other, render, present,
                                                                  # outside-passes) and its costliest pass inside render
                                                                  # (`render_top`), and `worst-causes`. "Settled" and
                                                                  # `mesh_busy_until_frame` mean the last frame that rebuilt a
                                                                  # chunk. EDEN_PERF_ALLOC=1 (macOS:
                                                                  # libmalloc's hook) adds main_allocs_per_frame, main_alloc_kb_
                                                                  # per_frame and alloc_totals (main vs other threads); it slows
                                                                  # every allocation, so run it apart from the timing run.
                                                                  # Tables: port/tools/perf-tour-table.py LOG [--worst=N].
                                                                  # NAME `horizon` (needs --horizon=near|far, and --perf-paced
                                                                  # for real times): the world opens with the horizon off, then
                                                                  # it is turned on and timed until settled (`horizon-open`,
                                                                  # the backfill included), then again after a 1,100-block jump
                                                                  # (`horizon-teleport`); `[eden-perf] horizon-fill` has the
                                                                  # frames and ms. Without --at it measures where the world was
                                                                  # saved. Every phase carries `horizon_ms` and `horizon_mb`.
                                                                  # NAME `busy`: a 64 x 64 platform over --at holding what the
                                                                  # default map has none of (signs, doors and portals in every
                                                                  # paint, golden cubes, flowers, 1/4 blocks, 100 creatures),
                                                                  # timed still (`busy`) and with 15 edits/s (`busy-edit`);
                                                                  # `[eden-perf] busy-site` counts what was built.
                                                                  # EDEN_PERF_BUSY=<kinds> (signs,doors,portals,golden,flowers,
                                                                  # small,creatures, or `none`) builds only those. NAME `peers`:
                                                                  # an offline multiplayer session, alone (`peers-none`) then
                                                                  # with 16 peers walking in view (`peers`). Use a fresh --docs.
                                                                  # NAME `build`: the building tools and the map on a COPY of a world (--world=NAME, it pastes,
                                                                  # undoes and deletes map.cache): `bld-*` frames for 32^3 and 64^3 (`tools_ms`: the tools' CPU in
                                                                  # each frame; `u_tools`, `r_toolbox`, `r_toolbar` its parts), then `map` lines.
./build/eden_native --leak-probe[=N]                              # Stage 3: N load->quit cycles,
                                                                  # live heap must stay FLAT
./build/eden_native [--headless] --rejoin-selftest[=N] --docs=DIR  # X.32: N (8) enter/leave cycles (K.7-3c: the pack-icon atlas is checked too; --rejoin-mutate=packatlas); no stale
                                                                  # texture destroy/use, the UI icon atlas intact
                                                                  # (windowed: its pixels + mips, the bind-cache
                                                                  # leg). --rejoin-mutate=doubledestroy|elide
./build/eden_native --shot=PREFIX --preset-probe [--world=NAME --docs=DIR --at=X,Y,Z]   # B.8-measure: p50/p90 per graphics preset and render distance 9, 4-7 (live cull)
./build/eden_native --set=KEY=VALUE                                # P.2a: repeatable settings write once loaded (graphics_preset 1/2/3, render_radius 0..8 = radius 4,5,6,7,8,9,10,12,16)
./build/eden_native --pass-probe[=N] [--pass-finish] [--pass-vsync] [--world=NAME --docs=DIR] [--at=X,Y,Z --look=YAW,PITCH]
                                                                  # P.1b: per-pass CPU ms + draws/verts/setup at the Stage P
                                                                  # poses (home, forest, water; --at/--look = one pose). Windowed.
                                                                  # Settles --frames, times N (600) frames per pose, prints
                                                                  # `[eden-pass] <pose>.passes {...}`. Vsync OFF unless --pass-vsync,
                                                                  # so `present` = time blocked in the swap (the GPU proxy);
                                                                  # --pass-finish = glFinish per pass (an upper bound per pass).
                                                                  # Pass list and nesting: Classes/PassTimers.h, docs/rendering.md.
#   --pass-timers: `--stage1 --walk=...` also prints `walk.passes` (same shape) over the walk's frames.
./build/eden_native --shot=PREFIX --scale-probe [--touch-profile --window=1024x768]
                                                                  # N.4.11: 3D pass at 100/75/50/125%:
                                                                  # a capture + CPU+GPU frame time each
#   --drawable=1x (PW.4 power probe): window without HIGH_PIXEL_DENSITY, so the drawable is point-sized Since PW.4b the same 1x window is Settings > Experiments > *Force sharp UI* off (stored `sharp_ui`, read before the window exists; default on for every device), and a 1x drawable seeds render scale 100%.
#     (1024x768 for --window=1024x768 on a Retina screen, not 2048x1536); implies --render-scale=100 unless given.
#     The log's `[eden-gl] ... context live (WxH px)` line shows the size.
#   --render-scale=50|75|100|125: set the Render scale setting for this run (this run only: scripted modes are prefs-ephemeral). Put --scale-probe AFTER --shot=PREFIX: --shot= also selects shot mode.
#   --mem-trace: N.4.9's footprint attribution, printed at boot, GL start-up, world construction
#     and every --stage1 phase (`[eden-mem]` lines; see below)
#   --mem-trace=2: also one `[eden-tex]` line per texture upload (footprint / graphics ledger /
#     IOAccelerator deltas after glTexImage2D, after glGenerateMipmap, after a glFinish), running
#     totals at every trace point, and a full trace for each of the first 12 presented frames
#   (125% render scale is not offered on iOS; --scale-probe skips it there.)
#   --diag-clear: FT.16a. In play, clear the window to MAGENTA before the 3D pass (100%) or before the
#     scene composite (<100%), so a composite that does not land shows magenta, and print
#     `[eden-gl] scene-diag` begin/composite/present lines (FBO ids, GL errors, iOS view format) once
#     per scene size. Off: black clear at frame start (FT.15d).
#   --power-log=N: FT.15a. Every N s an `[eden-power]` line on stderr (mode menu/play/wait, mp, fps, frame
#     p50/p90, cpu_pct, thermal, batt, scale, cap, exp). Interactive sessions only; free when off.
#   --power-exp=a,b: FT.15a lever switch, off by default: menu30 (menu/loading at 30 fps). FT.15d
#     shipped `clear` (always on) and deleted pace=vsync, pace=sleep, swap2, audio=off. Meter on the iPad:
#     port/tools/power-leg.sh (runs a leg), power-sampler.sh (device-side watt loop), power-report.py (table).
#     PW.0b bisection switches (each removes one cost; off = identical frames): noupdate (sim frozen), norender
#     (no draw, no present), nochunks (chunk draw loops; culling still runs), nosky, notransparent, nomodels,
#     nosigns, noeffects, nohud, spin (PW.5: restore the old SDL_DelayPrecise pacer; default is a plain SDL_Delay sleep), nodraw (= nochunks +
#     nosky + notransparent + nomodels + nosigns + noeffects), none. Switchable mid-run with the live command
#     `pexp <list|none>` (applied at once, past any `wait`); power-leg.sh takes FT15_LATE_EXP=<list> to apply
#     it after the settle. Not built: noimmediate (door/portal/flower batches), mip/filter modes (PW.0b rest).
#   --power-phases: PW.0a, with --power-log. A second `[eden-power-ph]` line per window: mean ms/frame of each
#     PassTimers pass, the pacer wait, and draws/verts/state-calls per frame (render, chunks, transparent, objects).
```

**`--mem-trace`** (ROADMAP N.4.9) explains `phys_footprint` from inside the process, which is the
part of Instruments' VM Tracker a device driven over SSH can still run. Three lines per point:
the kernel's footprint ledgers (`internal`, `compressed`, `graphics`, `purgeable`, … and `rest`,
the footprint minus every ledger the struct exposes, i.e. IOKit mappings and page tables), the
renderer's GL buffer bytes and cumulative texture-upload bytes, and a VM-region walk summed by tag
(dirty / resident / virtual MB). On the Mac the `graphics` ledger equals the `IOAccelerator` tag
and tracks texture uploads (45 MB at the menu); on macOS it overlaps `internal`, so `rest` goes
negative there, which is expected. The question it was built for is the iPad's ~270 MB of footprint
that is not resident in the process (see ROADMAP N.4.9). On a device: `--stage1 --mem-trace` in
`Documents/eden-args.txt`, then pull `emod-last-run.log`. **What it showed on the iPad Air 2 (2026-10-04):**
GPU memory appears under the **`IOAccelerator`** tag (textures, depth, driver pools) and **`IOSurface`** (the
triple-buffered drawable, 3 × 12 MB). In the ledgers it shows as `rest` (IOKit-mapped) plus `graphics` and
`purgeable`. Textures took ~4.3× their nominal bytes there, against 1.0× on the Mac. Write-up:
**`--mem-trace=2` found why** (same day): the driver
holds each upload's staging and mipmap-generation memory until the work is submitted. The upload path now
flushes after every texture upload, and the 64z footprint on the iPad went 338 → 145 MB

**`--live-cmds=<file>`** (diagnostics builds only) is not a scripted mode: it is an ordinary
interactive session that also tails `<file>` and runs world-edit commands appended to it (`open`,
`set`, `tp`, `rate`, `save`, …) — a native stand-in for the retired web build's dev console, used to build into a
world while someone watches. Since D.4c it can also `press` a command block, print `cells`, `cmdprobe`,
`cmdtrace` and `quit`, and (Q.5) `photo` takes the F2 screenshot, which lands as the world's thumbnail `<world file>.png` in Documents; (EX.1-0) `shot NAME [KBTOP]` writes the next frame **with its UI** (menus, dialogs, a mod pack's `eden.menu`/`ask`/`input`) as `NAME.bmp` (the same not-presented readback as `--shot`; works on the main menu too; the queue waits for it), and `KBTOP` (0..1) fakes an on-screen keyboard covering that fraction of the screen from the bottom for 6 frames first (only screens that lay out from `eden_text_input_keyboard_top()` move: the Console, the server form; an `eden.input` prompt is lifted by the iOS view, so it does not move on a desktop); `key NAME` presses one key (an SDL scancode name: `key escape` picks a dialog's safe button) `prompt TEXT` opens a dialog with a text field (for a phone's on-screen keyboard), `modspage` opens the pause menu's Mods page, and `installzip PATH` installs a pack zip into `Packs/` as Mods › Install from file does; `small X Y Z M CX CY CZ TYPE [COLOR]` sets one small-block cell (block split M = 2 or 4 ways). `port/tools/world-shots.py` drives this mode to take framed pictures inside a saved world (a JSON list of camera, time of day and keys), and `port/tools/site-shots.sh` makes all the website's pictures with it. A line starting with `/` is a Console line
(`/fill 64100 62 64096 64101 62 64096 glass`, anchor `=0 =0 =0` so relative = absolute; output `[live] …`);
`port/tools/live-cmds-gate.sh` is the CI gate (C.5). Protocol and the Python tooling that drives it:
the world-scripting tooling kept in the private working tree.

`--background-selftest` (Phase N Stage 4.2) pushes `SDL_EVENT_WILL_ENTER_BACKGROUND` (and, QA.18, `SDL_EVENT_LOW_MEMORY`: save + empty clip cache, loop keeps running) and asserts a
world really landed on disk. What it is testing is the *wiring*, not the policy: the policy
(`eden_app_will_background()` in `port/src/seam/AppLifecycle.cpp`) is shared code (gated by
`web/tools/headless-save-on-background-test.js` until the web build was retired; this mode now
asserts the policy too — it refuses on the menu and writes in play), while the native-only part is that these events go
through an `SDL_AddEventWatch()` callback rather than the poll loop. `SDL_events.h` says they must
("This event must be handled in a callback set with SDL_AddEventWatch()") because on iOS they are
delivered synchronously from inside UIKit's background callbacks and the main loop may never run
again. That difference is invisible in review and pushing the event is the only way to find out.
Its audio leg (AUD.1; audio on for the leg, run with `SDL_AUDIO_DRIVER=dummy`): with a bed, a looping effect and
music playing while "another app" plays (`eden_native_audio_test_other_audio(1)`), the music channel is at volume 0
and the bed is not; after `WILL_ENTER_BACKGROUND` no voice, no channel and no device remain; after
`DID_ENTER_FOREGROUND` (other app quiet) the same bed plays within 5 frames, the music is audible and an effect
reopens the device. `--background-mutate=audio` skips the suspend and must FAIL. A lost GL context
(`SDL_EVENT_RENDER_DEVICE_RESET`, Android) must keep the loop from drawing again; `--background-mutate=reset` ignores it and must FAIL.
`--lose-context` (Android, interactive) destroys the real context each time the app is left.

Select mode is checked on each input by `--input-selftest`, `--touch-selftest` and `--gamepad-selftest` (`mode_tools.cpp`).

`--input-selftest` pushes real `SDL_Event`s through `SDL_PushEvent` so they come back out of the
same pump a physical key does, then asserts the ENGINE moved — position, yaw, hotbar selection, HUD
mode, and a mined block — through the same `eden_debug_*` probes the web harnesses read. It exists
because "input is wired up" is otherwise only checkable by someone sitting at the keyboard, and
that is not a regression test. What it cannot cover is *feel*, which is a human's job.

`--headless` skips the window entirely and every `R::` call goes to the null backend —
the same contract `node eden.js` had on the retired web build. All of Stage 1's numbers are taken that way, so they
need no display.

`--leak-probe` is the native counterpart of the retired web build's `headless-alloc-leak-probe.js`
and `headless-heap-ceiling-probe.js --torture=same64`. It exists as a MODE rather than a script because
both of those instantiate `eden.js` and call exports through `Module._`, and there is no Module
here. It matters most on Linux and Windows: (historical: it was written when a hand-made Foundation ran there; the shim is gone since G.3, the mode still counts leaks.)

**THE MOVEMENT SELFTESTS DO NOT USE `--at`'s DEFAULT, AND THE REASON IS WORTH KNOWING BEFORE YOU
PASS `--at` YOURSELF.** `Player.cpp` clamps the player into the bundled map's 2880×2880 square on any
default-seed world, and this harness's default origin `1440,40,1440` is *outside* it — the engine
puts it on the south-west corner, where two of the four directions are walls and the player's
displacement is exactly zero. `--input-selftest` and `--gamepad-selftest` therefore start at the map
centre and assert they are clear of the border first; the checksum modes keep the corner origin,
because a fixed reproducible position is all they need. If you pass `--at` explicitly it is honoured
verbatim, corner included.

The web halves of these measurements (`web/tools/headless-mesh-checksum.js`, the `headless-*` suites)
were retired with the web build on 2026-10-13; `docs/web-port-archive.md` maps each one to its native
replacement or gap.


## Timing hooks (Stage F.3 / R.0): measuring a warp or a walk, on the Mac or an iPad

**Opt-in since 2026-10-11 (ROADMAP X.1): build with `-DEDEN_F3_HOOKS=ON`.** The hooks are
`Classes/F3Timing.h` plus a handful of call sites in `Terrain`, `FileManager`, `World` and `Lighting.cpp`;
with the option off (the default, and every shipped build) they compile to no-ops (`f3_now()` is a
constant, the driver is `#if`'d out). It needs no patch and no throwaway worktree any more:
```
cd native && cmake -B build-f3 -DCMAKE_BUILD_TYPE=Release -DEDEN_DIAGNOSTICS=ON -DEDEN_F3_HOOKS=ON && cmake --build build-f3 -j8
```
(`build-f3` is not gitignored: delete it afterwards.) For the iPad, the CI iOS job has to be given the same flag.

**`--save-bench=1,10,50,144`** (diagnostics builds) is the S.0(a) dirty-column save bench: it times one
`saveWorld()` per row of dirtied columns and prints `{"ms","read","written"}` (Mac disk-I/O counters;
zeros on iOS).

The test worlds go in `TESTERS/stage-r/` (gitignored): `src/W256.eden` is
`TESTERS/Diane-NewDawn256z.eden.zip` unzipped, `src/W64.eden` its `eden-convert.js --to-64` copy, both with
the header name rewritten to `F3 W256` / `F3 W64`. Copy them into a fresh `--docs` dir per run (a run saves).
Each event writes one `[F3] E1|E2 #n wall=... | read=... | light=... | mesh=...` line to stderr (on iOS,
`emod-last-run.log` in Documents).

**The driver** opens a world, then 3x { Warp Home (E1), a scripted 160-block walk -x with the player
pinned at y=62 (E2) }, prints `[F3] drive: done`, deletes its marker and exits. It is inert unless enabled,
and no touch input is involved:
- **Mac:** `F3_DRIVE="F3 W64" EDEN_LOG=/tmp/x.log caffeinate -dis ./build/eden_native --docs=<dir holding W64.eden>`
  (`caffeinate` matters: if the display sleeps the app stops animating and never exits).
- **iOS:** put a text file `f3-drive.txt` in the app's Documents (Files app) whose first line is the world's
  *display name* (the name in the world list, e.g. `F3 W64`, not the file name), with the world file in the
  same folder. Turn Auto-Lock off, launch, leave it in the foreground. It exits by itself after about 3-4 minutes
  at 64z (longer at 256z); then pull `emod-last-run.log`. The marker is deleted at the end, so the next launch
  is ordinary. A world name that isn't found exits 2 and also deletes the marker.
- Summarise with a ten-line script over the `[F3] E1/E2` lines (median of the three reps; ignore any line
  marked `TIMEOUT/INTERRUPTED`). Use only E2 events with `dir=144 def=0` for read comparisons.

**What the Mac is and isn't good for** (R.0 calibration, F.3 results doc Part 3): frame counts, call
counts and hashes transfer exactly. Times do not: plain Mac is 0.2-0.4x the iPad Air 2 on CPU splits;
under `taskpolicy -b` it is 1.4-1.8x, and wall time and the worst frame are 3-9x off. **Treat Mac timings as
ordinal and take every timing claim from the device.** Footprint does not transfer either.

