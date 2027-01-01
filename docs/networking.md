# Networking & World Sharing

## Purpose
The only networking in the game is the world-sharing service: upload a world + its
preview screenshot, browse/search/download shared worlds, report abuse. Plus
analytics (Flurry) and the long-dead TestFlight SDK.

## Architecture (stock client — not compiled on the port)

```mermaid
sequenceDiagram
    participant UI as SharedList / ShareMenu
    participant SU as ShareUtil (ObjC)
    participant FD as FileDownload / FileUpload
    participant S as edengame.net (Jetty/Java servlets)
    UI->>SU: getSharedWorldList / loadShared / shareWorld / reportWorld
    SU->>FD: initWithURL:...delegate:selectors
    FD->>S: HTTP GET/POST (NSURLConnection, async)
    S-->>FD: data / file stream
    FD-->>SU: doneSelector / errorSelector / progressSelector
    SU-->>UI: sets finished_* flags, statusbar text
```

## The port's client (Stage 5.9, 2026-10-07)
None of the files below is compiled by the live port targets (they are NSURLConnection + UIKit and
seam-excluded). The port's browser is `Classes/WorldBrowser.{h,mm}` (docs/ui.md) over a tiny
non-blocking seam, `eden_net_fetch/poll/body/error/release` — implemented natively in
`port/src/seam/Net_native.cpp` over a backend chosen at build time: `AppleNet_native.mm`
(NSURLSession, macOS/iOS), `NetWinHttp_native.cpp` (Windows), `NetCurl_native.cpp` (libcurl, Linux),
`NetAndroid_native.cpp` (`HttpURLConnection` through JNI, Android),
or `NetNone_native.cpp` ("no network" — a Linux build without libcurl; Get Worlds is then not offered). A body kept in
memory (no `destPath`: the list and preview fetches) is capped at 32 MB (Q.6, `kMaxMemoryBody`); a download goes
to a file. **Download ceilings (QA.15, A3-07):** `eden_net_fetch(url, dest, maxBytes)`; `Net_native.cpp`'s `on_data` (shared by every backend and the fixture path) aborts a job past `maxBytes` (Get Worlds 4 GB, Get Mods 32 MB; 0 = none for a file, 32 MB for a memory body), on a body longer than its own Content-Length, and when the destination volume drops under 32 MB free (rechecked every 8 MB; `EDEN_TEST_FREE_BYTES` overrides). The `.part` is removed and the job's error says why. Gate: `--net-selftest` `legDownloadCeilings`. **A preview PNG is sized from its IHDR before anything else (QA.4, A3-04):** a side over
2048 px (`PREVIEW_MAX_SIDE`, `WorldBrowser::previewTooBig`) is refused unwritten and undecoded and the pane says
"preview missing" (a 200 KB 8192×8192 PNG of zeros would otherwise decode to 268 MB, and plain-`http://` hosts let
anyone on the network serve one). Behind it, `STBI_MAX_DIMENSIONS 8192` in `port/src/seam/Texture2D.cpp` refuses any image
wider or taller than 8192 px (the bundled art tops out at 4096). Gate: `--browser-selftest`.
It speaks the stock protocol to BOTH official services and adds the
community archive:

| Source | List | World | Preview |
|---|---|---|---|
| Current | `http://app2.edengame.net/list2.php?start=N&sort=2` (Recent), `?search=` (Search); `http://files2.edengame.net/popularlist.txt` (Featured) | `files2/<id>.eden` (gzip) | `files2/<id>.eden.png` |
| Legacy | the same paths on `app.` / `files.edengame.net` | `files/<id>.eden` | `files/<id>.eden.png` |
| Archive | `https://hagg3.github.io/edenarchive/assets/data/worlds.json` (JSON array) | `…/assets/worldfiles/<id>/<id>.eden.zip` (zip, sometimes zip-in-zip) | `…/<id>/<id>.eden.png` (often 404) |

**The list format, now traced (was "confidence medium" below):** plain text, `<id>.eden` and
`<name>.name` on alternating lines, no counts and no page size (Recent returned 150 per page and
Featured 100 on 2026-10-07; `popularlist.txt` repeats an id under two names). Parse by adjacency,
not by stride — a stray blank line would desync every later pair. `sort=2` is what the stock client
sends for Recent. From the 2015 server source (`edenweb/src/List2.java`; the live `app2` host may differ):
`sort=0` is alphabetical, `sort=1` is the same as 0 (a "Popular" sort was planned and never built;
Featured is the hand-curated `popularlist.txt`), `sort=2` is newest. A list is capped at **150** results
and `start=` is **ignored**, so there is no paging. Search is an OR word-index match, ranked by number
of words matched, then by date. Only the `files*`
hosts answer HTTPS (CloudFront); `app*` refuse TLS, so the client stays plain HTTP and iOS needs an
ATS exception for `edengame.net` (`NSAppTransportSecurity` in native/ios/Info.plist.in). Neither service
sends CORS headers, which is why the retired web build could not use them. Worlds can be large: the current server's first Featured world inflated to 1.88 GB
(2026-10-07). Report is not implemented on the port. **Upload is, since S.5c (2026-10-10)** — below.

### Upload: the pinned `upload2.php` contract (S.5c)
Pinned from stock 2.1.1 (`Classes/FileUpload.mm` + `zpipe.c`'s `compressFile`) and a capture of the
2026 client (VuencEdit); the same on both hosts:
- `POST http://app2.edengame.net/upload2.php?uuid=<UUID>` (**Current**) or
  `http://app.edengame.net/upload2.php?uuid=<UUID>` (**Legacy**). Plain HTTP, as for the lists.
- `Content-Type: multipart/form-data; boundary=0xasdfasdfasdfasdfasdf`, a real `Content-Length` (no
  chunking, no `Expect: 100-continue`).
- Part `uploaded`, `filename="file.bin"`: the world **gzipped** (`deflateInit2(…, 15+16, …)`,
  `Z_DEFAULT_COMPRESSION`). Stock gzips too — `FileUpload.mm` calls `compressFile` before the
  POST (the "uploads uncompressed" note under `FileArchive.mm` below is about that file only).
- Part `uploaded2`, `filename="image.bin"`: the preview PNG. Neither part has a Content-Type.
- The world's header `hash` (offset 96) carries the **MD5 hex of that PNG**, so the server can pair
  them (stock `ShareUtil`). The reply is the body `YES`.
- The **Legacy server takes Legacy64z only** (very old devices): the client forces that target there.
- **Small blocks are not uploaded (MB.2):** every type byte 80 (a small-block host) goes up as air, as in every
  `.eden` output (emod-file-format.md "Export to `.eden`"), and the confirm dialog says how many.

The port's side: `Classes/WorldShare.{h,mm}` (the menu's Share > Upload: server, format picker
defaulting to the world's own format, the pre-flight loss report as the confirm), the body built a
slice per frame by `emod::begin_upload_body` (`Classes/EdenWorldExport.cpp`) into
`<world>.upload-body` beside the world — the exporter streamed through gzip between the multipart
prefix and suffix, never a raw `.eden` on disk — then `eden_net_post_file(url, contentType,
bodyPath)` (`WorldBrowser.h`; native `Net_native.cpp` over the backend's `post_file`: NSURLSession
upload-from-file, libcurl `READFUNCTION` + `POSTFIELDSIZE_LARGE`, WinHTTP `WinHttpWriteData`), and
the temp is deleted. An upload needs `<world file>.png` (camera mode, 3:2 PNG ≤ 1440 long side, H.16; uploaded as-is, and its MD5 is the header hash); without it the action says
so. Fixture mode (`--net-fixtures`) answers a POST from `<root>/<host>/<path>` and saves the body
beside it as `<path>.posted`, which is how `--browser-selftest` and the `--upload-*` CLI
(`port/docs/harness-modes.md`) check the bytes offline. **No live upload has been made by a harness**: one per
host is the user's to do. `--net-live-selftest` exercises the real servers' read side.

**Get Worlds converts (S.5).** A download is staged in `Worlds/.<id>.partial/` and committed by one no-replace rename to `Worlds/<id>/` (K.0w-3; a repeat gets `-xxxx`, a cancel leaves no `.partial`; downloads keep the server id). A finished download is never unpacked to a `.eden`: `WorldBrowser`'s `DL_CONVERT` runs `emod::ImportJob` on it (layers unpacked still
compressed, the innermost stream converted), lands `world.emod` in the staged folder, and deletes the
download (`Worlds/.<id>.partial/download-N`; previews go to `.emod-preview.png`). The S.5 pre-flight free-space
check applies (docs/save-load.md "Converting, importing, pairing").

## Multiplayer transport and session (Stage MP, MP.1/MP.2)
Plain C++ in `port/src/net/` (no `Classes/` includes; compiled into `eden_native` via `EDEN_SHARED_OTHER`,
`ws2_32` on Windows). Wire spec: `ewb-server/docs/protocol.md`; plan: `WORKING/multiplayer-engine-plan-2026-10-17.md` §4.
- `NetSock` — non-blocking TCP (POSIX + Winsock): `tcpConnect` with a deadline and `CONN_DNS/REFUSED/TIMEOUT/OTHER`,
  `sendSome`/`recvSome` (`IO_WOULDBLOCK`, `IO_ERROR`, 0 = closed), loopback listen/accept for the selftests.
- `LineFramer` — `\n` framer. Cap 8192 bytes per line, 4 MB for a line starting `SNAPZ:` (the probe and the matchmaker
  fetch take no such line, so 8192 for all). A `\r` is kept (protocol).
  Once a line past 1 MB (`kShrinkAbove`) is consumed its buffer is freed (Q.6), as is the session's line string.
- `Snapz` — `SNAPZ:<count>:<b64>`: unpadded base64, raw DEFLATE, exactly `count*20` bytes of five LE int32
  (`x y z flag type`). Rejects more than 131,072 records (real frames hold ≤ 3,000), a count the
  payload cannot hold (deflate caps at ~1032:1), short/long/trailing data.
  Records come out in wire order; merging a cell's flag 0 / flag 3 and bucketing by column is `MpWorld::mergeSnapz` (below).
- **Everything from the wire is a stranger's** (`WireText.h`): chat, `[Server]` lines and names pass `cleanText` (no control
  bytes, no broken UTF-8; text ≤ 2048 bytes, names ≤ 31), and a `SPAWN` / `POS` / `VEL` number that is not finite or is beyond
  ±2e7 drops the line. The network thread reads at most 1 MB before it looks at its stop flag, timers and outgoing lines, so a
  server that never pauses can't hold a Cancel or our `PING`. A new verb with text or places goes through the same two.
- **The link is plaintext, both ways and to the matchmaker.** Anyone on the path can read and change it: the server password,
  a `/login` PIN, chat, names and positions. A matchmaker's listing proves nothing about who runs the address, so a password
  typed for one goes to whoever listed it.
- `MpSession` — one connection. `start()` runs a thread: connect (3 s) -> `JOIN:name:type:password:zr` (+ `SIGNQ`,
  `REGION` back to back, as retail) -> welcome (10 s) -> `PING` every 10 s, `PONG` silence > 30 s is `Lost`.
  If the thread itself stood still for more than 5 s (a suspended app, a closed lid) the silence was its own: it pings at
  once and gives the server 10 s. A failed send still reads what is waiting, so the server's last line is not lost. Output is
  `MpSideEvent` (stage, welcome, rename, chat, spawn, caps, extras, peer movement, pong RTT, the one terminal `Error`) and
  `MpWorldEvent` (`ACTION`, `SIGNP`, `SNAPZ`, in server order) queues drained by the main thread. Any other verb is
  ignored without an event or an error, including what newer servers relay for command blocks (`CMDP`, `CMDA`, `CMDQ`)
  and PvP (`PVPMODE`, `PVPHP`, `PVPKO`); `--mp-selftest` sends each. This client neither runs nor relays command
  blocks in a session. `MpError` carries the
  UI plan §7 causes (`ServerFull`, `WrongPassword`, `InvalidName`+reason, `NoWelcome`, `ServerClosed`+last `[Server]` line,
  `Lost`, ...). Name/password with `:` are refused locally; `characterType` is clamped to 0..10; `zr` is sent verbatim.
- **Memory cap (Q.6, F21).** Every world event (`SNAPZ` records, and `ACTION`/`SIGNP` too) counts
  `MpSession::eventBytes` against `worldQueueCapBytes` (256 MB), together with what the consumer reports it still holds
  (`setHeldBytes`; the join flow passes `MpWorld::heldBytes()` = `MpWorld`'s queued events + the burst/reconcile cell sets
  every pump). So the cap spans drains, including while the load pthread runs and `MpWorld` cannot drain. The network thread
  also checks the held bytes each round, because applied cells can take more room than queued ones. Past the cap: `TooMuchData`. **The side queue is capped too (QA.8, A3-08):** chat, peer movement, pongs count `sizeof(MpSideEvent)` +
  text + name against `sideQueueCapBytes` (4 MB) until drained; past it, `TooMuchData` (Stage and the terminal Error are
  exempt). An unfocused desktop window keeps draining it: the host loop's idle branch calls `eden_mp_idle_pump`
  (`MpLink_native.cpp`; docs/execution-flow.md). Gates: `--mp-selftest` flood leg (consumer paused vs draining),
  `--mp-join=… --mp-unfocus=60` against a local edenserver.
- **Stopping (Q.6, F20).** `stop()` joins the thread. `detach()` (a session owned by a `std::shared_ptr`, as
  `MpLink_native.cpp`'s is) signals and lets go: the thread holds its own reference, finishes a connect or DNS lookup
  alone (`getaddrinfo` has no timeout), closes the socket and frees the session. So the Connecting window's Cancel never
  blocks the UI. A connect that completes after the stop does not send its `JOIN`. A stack session's `detach()` joins.
- Gates: `--net-selftest`, `--mp-selftest` (offline against an in-process mock, every CI leg) and `port/tools/mp-live-gate.sh`
  (both with `--server=` against a local `edenserver`). `feedLine()` runs one recorded line through the same parser with no
  socket (`--mp-replay`). The join flow that starts one is `port/src/seam/MpLink_native.cpp` (MP.3b, below); it runs
  `MpSession` with `joinBurst` off, so `SIGNQ` and `REGION` go out after `SPAWN`, at its lattice point.

## The session world (Stage MP, MP.3a)
`Classes/MpWorld.{h,mm}`; plan `WORKING/multiplayer-engine-plan-2026-10-17.md` §2, §3, §11. A multiplayer session has
**no file**. `FileManager::sessionWorld` is set by `MpWorld::beginSession(host, port, name)` and cleared by `endSession()`
(`World::exitToMenu`). The world's name is `mp:<host>:<port>`, which is never a path: every site that would open
`<docs>/<world_name>` checks `sessionWorld` first (`prepareAndLoadGeometry`'s two file handles, `takeScreenshot`).
- **The world** is the flat recipe (`TerrainGenerator::generateColumn`'s `LEVEL_SEED==0` branch: bedrock 0, stone 1-15,
  dirt 16-31, grass 32 — `ewb-server`'s base profile) at **256z** (`World::loadWorld` skips the height probe), seed 0,
  unbounded, Render distance **capped at 9** (one 128-block `REGION` lattice point covers that window, §6.1).
  `FileManager::loadSessionWorld` is the `.emod` loader's shape with nothing read: pos/home/yaw from `MpWorld::header()`
  (synthesised: `SPAWN` via `setSpawn`, else `(65536.5, 34, 65536.5)`), default region skies, no creatures, 0 golden cubes.
- **The overlay**: per chunk column (`cx<<15|cz`), a sorted `std::vector<uint32_t>` of `idx16<<16 | type8<<8 | colour8`,
  `idx = x*4096 + z*256 + y` (CC order at 256z). A cell equal to flat (recipe type, colour 0) is never stored. Cap
  `MpWorld::overlayCapBytes` (48 MB, `--mp-overlay-mb`): past it the non-resident columns farthest from the player go whole
  (the next `REGION` refills them).
- **Merging** (main thread): `mergeSnapz` takes one frame, buckets it by column and does one sorted merge a column. A *burst*
  is the frames up to and including the first with < 3000 records; the first record of a cell in a burst replaces what the
  overlay held, later ones (its flag 0 / flag 3 partner, possibly in the next frame) refine it. Flag 3 alone = the recipe's
  block, painted. Out-of-range cells (x or z outside 0..524,287, y outside 0..255) and bad values are dropped and counted.
  `applyAction` (overlay half of §8.2: a peer's build only into air or liquid, a mine makes air, a paint needs a block,
  a burn does nothing; `server` restores are raw) and `applySign` (SIGNP → the session trailer, text cut to 95) are the
  other two inputs. These are the offline path (`--mp-replay` legs 1, 2, 5); a live session queues (MP.3b, below).
- **Landing**: the flat branch calls `MpWorld::applyDelta(column, cx, cz)` after the recipe and **before** the `GBLOCK` copy
  and `addChunk`, so `blockarray`, R.2's `typesEmpty`, light, shadows and portals all see final voxels. `resetForReuse` zeroes
  both planes (or leaves the chunk on the shared air plane), so a recycled slot never leaks paint. During the initial load this runs on the load pthread against a frozen
  overlay (nothing merges while `doneLoading==1`).
- **Commit to RAM**: `saveWorld()`/`saveWorld(warp)` (bulk reload, warp, Save, exit) and `saveWorldKeepDynamics()` (the ring's
  evict-save, autosave) call `FileManager::commitSession`: the header follows the player, then `MpWorld::commitModified()` diffs
  every resident column with a `modified` chunk against flat into its delta and clears `modified`. So local results nobody
  sent (fire, liquids, blasts) survive a walk out and back, as in singleplayer. Nothing reaches disk; the session trailer is
  kept across warps (`loadWorld` only clears it outside a session).
- **Off in a session (E11)**: creatures (`MpWorld::gateCreatures` under `SettingsMenu`'s write; the player's choice comes back
  on exit), command-block triggers and presses, console lines with a world verb (`tp set fill paint explode fire spawn time gold
  run if unless`: refused whole; `time` / `timefreeze` are allowed while the Day/night cycle is on, because the clock is session-local and never saved) and `world.*` writes, sky paint, Warp Home / Save Game (which sets home) / Take Photo (hidden in
  the pause menu; death still respawns at the session's home = `SPAWN`), golden-cube pick-up (a streamed one is walked through)
  and placement (purse 0).
- **Gate**: `--mp-replay=port/tools/fixtures/mp/replay-1.lines` (every CI leg, iOS-sim included). The fixture is a real
  `edenserver` stream recorded by `port/tools/mp-replay.py record` (a builder edits near the spawn and a far point, a recorder
  joins, asks two `REGION`s and sees five live `ACTION` relays; the spawn reply is three frames with a flag 0/3 pair across a
  boundary). Its `.expect` is `mp-replay.py expect`'s own decode over flat (`--check` in CI). Legs: 1 the joined window's hash
  equals it; 2 local edits survive a walk out of the window and back (`--mp-mutate=noevictcommit` fails); 5 a teleport's bulk
  reload equals the expected window there and a fresh join at it (`--mp-mutate=nolandhook` fails 1 and 5); plus the gates above
  and "nothing written to the save directory".

## The live world (Stage MP, MP.3b)
Plan §5-§7; code `Classes/MpWorld.cpp` (second half), `Terrain::setCellState`, `port/src/seam/MpLink_native.cpp`.
- **The link.** `MpWorld::Link` (`pump`, `sendLine`, `release`) is the host's half; MpWorld owns it from `setLink` and calls
  `pump()` once a frame from `MpWorld::tick()`, which `World::update` calls first in **every** mode (menu, play, under a
  `GLDialog` or Settings): so no host loop needs a hook. `release()` comes from `dropLink()`/`endSession()` (deferred to the
  end of the tick when called inside `pump`). The native link drains `MpSession`'s queues into `enqueueSnapz/Action/Sign`.
- **The queue.** The world stream is applied in server order, FIFO: an event the budget defers holds back everything behind
  it. A SNAPZ frame merges its columns that are not resident at once (`mergeRecs`, cheap) and walks its resident cells one
  at a time (a cell's adjacent flag 0/3 records coalesce). A cell this player changed after the oldest open `REGION` went out
  (3 s ago if none is open) is skipped, because the snapshot may predate the edit (`editedSince`); a refused edit comes back
  as the server's own `ACTION`, and the next reply settles the rest. An `ACTION` on a resident cell is §8.2's rule on the chunk's state;
  `SIGNP` upserts the trailer (`SignRenderer` reads it each frame). Bursts end explicitly: the pacer queues an `EndBurst`
  behind a frame of < 3000 records. A pause ends nothing: after 3 s without a frame the burst is *stalled*, the pacer moves
  on, and the rest of the reply still completes it. Only a frame that doesn't continue the reply's chunk order after a stall
  ends it early (a reply of exactly 3000 × n records has no short frame), and then as "not whole".
- **Step 5c** (`MpWorld::update`, after `CmdScript::update`, before `prepareAndLoadGeometry`; also in the two modal
  early-outs): play only, never while `doneLoading`. Budget **2 ms or 24 dirtied chunks** (the clock is read after a write, or every 64 cells that change nothing; a write counts its chunk and the
  6 neighbours `updateChunks` queues; one write may overshoot by 6). A backlog older than 2 s shows "Syncing..." in the HUD
  status bar. Before the window loads, `tick()` drains into the overlay at **8 ms** a frame (the join's Syncing step).
- **Resident writes** go through `Terrain::setCellState(x,z,y,type,colour)` (factored out of `CmdScript`'s `setCell`, which
  keeps its refusals): liquid source out/in, lightbox light out/in, `updateChunks` (air drops signs and `CMB1`), the paint,
  `refreshChunksInRadius` for lights; a door or portal half overwritten by another family takes its partner half (and the
  portal entry) with it (FIX.1: a server restore mining a portal bottom used to leave a lone top). No particles or sounds.
  Type 80 (`TYPE_CUSTOM`) is refused on the wire (`recValid`, `actionRule`; counted in `droppedRecords`). That is how restores and a peer's builds land; a peer's mine,
  burn and paint use the engine's primitives since MP.4 (next section).
  The chunk goes `modified`; the overlay of a resident column is only made exact by a commit.
- **The pacer** (VuencLink `region.rs`'s rules): the point is `128·floor(p/128+½)` on each axis, switched when the player is
  more than 72 blocks from it; re-asked every time it becomes current (never deduplicated); one request in flight; 750 ms
  after a reply ends; no frame within 3 s = *unanswered* (not empty), re-asked after the gap, 3 times, then left until the
  point changes; points outside 0..0xFFFFFF never sent. `serverSpawn` (a mid-session `SPAWN`: `/tp`, `/home`) warps, sets the point and holds the player on the exact spot until
  the `REGION` for it is settled (answered and applied, or 3 s without a frame; 10 s at most), then frees them if a block is
  there. Without the hold they fell to the flat ground and the land buried them. A `SPAWN` that arrives while the world loads
  is obeyed once in play, one during Syncing before the load. QA.2: `parseNum` rejects non-finite numbers (a `SPAWN:nan:…`, `POS`, `VEL`, `POSVEL` line is dropped as malformed) and `serverSpawn` ignores a spawn beyond ±10,000,000 (the console's `=N` ceiling).
- **What it costs** (`--mp-replay=… --mp-legs=bench` prints it). Coming back to a lattice point brings the whole reply again:
  614k records that change nothing take about 25 frames of the 2 ms budget on an M2 Mac, and a town costs about 1 MB per 128
  blocks walked. The cells a reply names are kept as a bitmap per chunk (`CellSet`), not a hash node per cell. About a
  quarter of a walk's bytes are the server's strips, sized for the official client's window; a server that speaks `EMOD` leaves
  them out (`nostrips`, "Extras" below).
- **Which burst is our answer** (`answerOf`). A reply carries no id, and the server also pushes strips of columns between
  requests (its protocol's "Unsolicited `SNAPZ`"), so a burst that arrives while a `REGION` is in flight may be a strip or a
  late reply to an earlier point. Mistaking one for the answer used to erase the whole area until the real reply came. A burst
  may erase only if it is *sure*: it ended with a short frame, its blocks fit the box (±224, or the server's larger radius as
  the first reply shows it) of an ask still open (60 s), and it is empty, or the session's first burst, or names a block within 64 of
  the last sure answer's point while the player has stayed within 128 of it (a strip holds only columns the server thinks we
  lack; a jump suspends this for 10 s). If several open asks fit, only the area all their boxes share is judged. An *unsure* burst
  merges, and if the world here has more than it names, the point is asked again: two answers naming the same columns are sure
  (at most 3 such asks a point; a server may serve only 256 `REGION`s a session).
- **Reconcile** (§6.3) when a sure answer is applied: every cell of the columns within ±208 of the point
  that the burst didn't name (nor an `ACTION` relayed inside it) goes back to flat — resident columns are committed first,
  then written cell by cell under the budget; non-resident ones lose the entries in one pass. Spared: cells
  `noteLocalEdit` (MP.4's intent sites) stamped at or after that `REGION` went out; stamps older than it are pruned.
  Q.6: a session that never completes a reconcile would grow the stamps forever, so past 65,536 `noteLocalEdit` also drops
  stamps older than 60 s (the next sweep waits for twice what survived, so a big fill stays linear).
  `--mp-reconcile=0` turns it off; an unsolicited burst (legacy push, a strip) merges without reconcile.
- **The join** (`MpLink_native.cpp`, §7): Connecting → welcome → `CAPS:region` then ≤ 500 ms for `SPAWN` (no CAPS in 1 s =
  the legacy push: no `REGION`, until a late `CAPS:region` starts the requests) → `beginSession`, `setSpawn`, `SIGNQ`, `startRegions` → Syncing until `joinReady()` (the
  first reply applied or stalled half way, or its point unanswered 3 times) → `openSession` (Loading) → Play (`setPlaying`; an `[mp] mp.join`
  line with the phase times). A failure before Loading puts "Couldn't join: ..." on the menu status bar; in play (or once a
  load that failed lands) the "Disconnected" dialog offers **Reconnect** (a fresh join after `exitToMenu`) and **Exit**.
  Entry: `eden_mp_join(host, port, name, type, password)`; `--mp-join=HOST[:PORT]` (interactive, or `--headless` as a gate).
- **Gates**: `--mp-replay` leg 3 (a `server` restore and peer edits land in the frame they drain; a refused local mine and a
  re-`REGION` → grass again; a cell edited after the `REGION` is spared, and reconciled by the next reply; walking 80 blocks
  asks the next point, 3 unanswered asks, then quiet; walking back re-asks; `--mp-mutate=noreconcile` fails) and leg 4
  (614,400 records through the whole join flow, an `mp.join` line; a 2,000-cell relay storm, an `mp.storm` line; ≤ 24
  chunks a frame). Leg 9, a session answered by hand: a reply that pauses 0.6 s or 5 s half way, a strip in front of the
  answer, an answer later than the 3 s limit, and one after a warp erase nothing they shouldn't, and refused edits still go
  (`--mp-mutate=quietend` / `stripanswer` fail). Live: `port/tools/mp-replay.py live --edenserver PATH` (Emod's joined window hash = the tool's decode of
  a recorder client's reply). Leg 10a: an edit made while a reply is on its way stays (`--mp-mutate=staleedit` fails); 10b: a
  teleport lands exactly, and an unanswered one lets go. Leg 11 runs the real join against a scripted loopback server. Mac numbers 2026-10-17: 614k records decode 23 ms, sync 25 ms over 3 frames (worst 12.7 ms),
  playable 100 ms; storm 32 frames, worst 1.7 ms; live join to a local server 101 ms.

**Noclip in a session (FM.2).** Allowed: noclip is purely client-side (`Player::noclipUpdate`, `docs/player-input-camera.md`), and a vanilla server only sees the positions we send, including ones inside blocks, with no way to object. Golden cubes are scenery in a session anyway, and noclip fires no portals.

## Extras: what Emod and `ewb-server` add (MPR.8)

The two ends can agree on things the official protocol lacks. Neither ever sends a stranger anything new. The wire contract is
`ewb-server/docs/protocol.md` § `EMOD`; code `port/src/net/MpExtras.h`, `MpSession::sendHello`, `NativeLink::pump`.
- **Finding out.** At the welcome the link asks the same address for `INFO` on a second, short connection (the server list's probe,
  on a `ServerProber` of its own). Only if the reply's `flags` hold `x` does `EMOD:hello:rev=1:app=<version>:can=nostrips,kinds,menu` go out in the
  session, once; the server answers `EMOD:hello:rev=1:use=…` with what both ends support (`MpSideEvent::Extras`, an `[mp] extras:` line).
- **The rule: no `EMOD` byte to a server that didn't show `x`.** What the official server does with an unknown line is not known. It
  gets the one `INFO` and, as it says nothing, no second. Only a server that was full or refused the connection is asked again, after
  10 s and 60 s. Without extras nothing changes and nothing is said to the player.
- After the welcome, not before: `ewb-server` allows one address two sockets that haven't joined, so asking first could keep a second
  player in the same house out, and the join would be slower.
- An `EMOD` line that arrives before we said hello is ignored, as is one that is malformed, over 512 bytes or a second answer. A
  feature may be used only once `use=` names it. The server treats the hello as a claim: it never gives a right.
- **`nostrips`**: the server stops pushing strips, since our `REGION` replies cover the window (at most 72 + 144 of ±224). They come back
  by themselves while it refuses our `REGION`s. A walk through a dense town costs 28% fewer bytes. `answerOf` still judges every
  burst: strips can be on their way when the hello lands, and other servers send them.
- **`kinds`**: the server wraps the lines it can name as `EMOD:say:<kind>:<line>` (`bot`, `whisper`, `told`, `reply`, `staff`).
  `MpSession` reads it only after the server agreed, and only as chat (the inner line starts with `[`); an unknown kind is the
  plain line. Each kind has a colour in the HUD feed and the Chat tab and its own words: `Name (bot):`, `[Kim whispers]`,
  `->` before a command's answer, `[Alert]`. A reply, and `told` (our own whisper), don't mark the chat unseen; `told` makes no
  blip. An official server's lines look as they always did.
- **`menu`**: the server describes a menu of its commands ("The server menu" below).
- **Adding a feature:** a word in `can=` and in the server's `use=`; more lines are `EMOD:<kind>:…`, sent only after the hellos.
- Gates: `--mp-selftest` `legExtras` (when to ask, what counts as an answer), `--mp-replay` leg 11f (the real join against a server that is
  silent, one without `x` and one with it; `--mp-mutate=blindhello` fails).

### The server menu (MPR.10a)

A server that agreed on `menu` answers the chat command `/emod` with a menu made of data: tabs, lines of text, and commands with a
label and maybe fields. Emod draws it (`Classes/ServerMenu`, [ui.md](ui.md) "The server menu") and sends what is tapped as an
ordinary `MSG:/...`, so **the menu can do nothing the player could not type**; the server checks every command as always.
- **Reading it** (`port/src/net/MpMenu.h`, on the network thread, plain data): `EMOD:menu:begin`, then `tab`, `text` and `item` lines, then
  `end`; tab-separated `key=value`. It is shown only when whole. A new `begin` starts over, unknown kinds and keys are skipped, control
  bytes are stripped. Caps: 8 tabs, 48 rows a tab, 160 in all, labels 40 bytes, texts 200, commands 256, lines 1024, 32 KB together. Over a
  cap the whole menu is dropped; an item whose command doesn't start with `/` or whose fields don't parse is left out.
- **Fields**: `{Label:type}`, a `?` after the type = optional, last ones only. Types `player`, `block`, `color`, `number`, `word`, `text` (to the end of the
  command, may hold spaces), `pin`, or choices `90|180|270`; an unknown type is a text field. `parseMenuRun` reads them, `fillMenuRun` builds the
  command or says which field is wrong. `player`, `block`, `color` and choices are picked on the screen (block and colour send the id).
- **Asking**: the button, the key (`serverMenu`, O) and a typed `/emod` all open the screen, which sends `/emod` without a chat echo, one
  question at a time. After 3 s without an answer it says so and keeps the last menu; a late answer still counts. After a `/login` it asks
  again, because the menu depends on who is asking. `MpWorld::Link::offersMenu()` is the one gate: without `menu` there is no button and
  no key, and a typed `/emod` is the chat command it always was.
- **Answers**: lines of the kind `reply` go to the chat as always, and to the screen while it is open. A PIN is masked and kept nowhere.
- Gates: `--mp-selftest` `legMenu` (caps, half a menu, unknown words, fields, what a form sends), `--mp-replay` leg 11g (a server with and without
  `menu`; `--mp-mutate=blindmenu` fails), pages `session-menu-*`.

## Edits out and in (Stage MP, MP.4)
Plan §8-§10; code `MpWorld::intent*` (end of `Classes/MpWorld.cpp`), `applyActionLive`, `Terrain::update`'s burn list,
`SignTool::answer`.
- **Out, at the intent sites.** `Player::processInput`'s build (tap, jump-and-build),
  mine, burn and paint, and the portal exit's two clearing mines, call `MpWorld::intentBuild/Mine/Burn/Paint(x, z, y)` (Terrain
  order) in place of the `Terrain` call. Outside a session that is the plain call. In one, the target and y ± 1 are read
  before and after, and each cell that changed sends one line: became air → `ACTION:x:y:z:1`; another type → `…:0:<type>`
  then `…:3:<colour>` if painted; same type, another colour → `…:3:<colour>`. Paint left on air (`destroyBlock` keeps it for
  TNT colour) is not an edit. So a door or portal goes out as both halves (U1: retail unknown), a ramp as its oriented id.
  Each sent cell is stamped `noteLocalEdit` (reconcile's exemption).
- **Block ids stay 0–127 on the wire (K.1-3, plan D7).** Type bytes 128–255 are a local world's palette ids
  (`docs/world-and-terrain.md`) and mean nothing to a server (whose 254/255 are cell sentinels). A session has
  no palette (`loadWorld` calls `BlockRegistry::resetWorld()` before a join); `intentBuild` refuses a HUD block
  above `STOCK_BLOCK_MAX` before the edit, the send loop skips (and logs) any changed cell above it, and region
  decode and incoming `ACTION` keep rejecting ids above it (`MpWorld.cpp`). The console and command blocks
  refuse mod block names in a session. Mod blocks in multiplayer wait for K.3.
  **Small blocks (MB.2):** the send loop also skips a changed cell of type 80 (a small-block host, whose cells no
  server can store); `Terrain::setCell` refuses in a session, so nothing there makes one.
- **Burns (E10).** `intentBurn` sends `…:2` only for an `IS_FLAMMABLE` target (the server deletes whatever it is told to
  burn) and sets the cell's `BurnNode::mpLit`. In `Terrain::update`, a node with `mpLit` whose fuse runs out on time
  (`time <= 0` with the cell still solid) calls `MpWorld::burnFuseOut` → `…:1`, before the blast. A node ended by its cell
  going air first (a restore's or a peer's mine) sends nothing, so a refused burn is never mined again by our echo. Spread,
  blasts, fills and the 300-fire valve are never sent: the server simulates them, reconcile settles the difference.
- **Signs in** (fixed 2026-10-17): `applySign` adds a server's sign with `addSign(…, asIs)`, keeping `a/b/c` as sent (server sidecars
  carry `b = 0`, which the editor's range check refused, so those signs never appeared), and cleans the text to SGN1's 95
  printable ASCII (a UTF-8 sequence → one `?`; the server allows 256 bytes of any non-control text). Empty text
  (also after cleaning) removes the sign on that face and adds none: newer clients relay a removal as a `SIGNP` with empty text.
- **How many.** A session's trailer is never written, so it isn't held to the 1 MB (6,553 signs) of a world file:
  `setMaxBytes` gives it 8 MB, and a server keeps up to 20,000 (`--mp-replay` leg 10d).
- **Signs follow their block.** The server sends its signs once, at the join, so a block that goes air in a session keeps
  its signs waiting (`parkSigns`, from `SignTool::anchorBecameAir`). They return when a snapshot or a `server` restore puts a
  block back there. A block a player or peer builds on the cell, or an empty `SIGNP`, drops them. `--mp-replay` leg 9e;
  `--mp-mutate=signslost` fails it.
- **Signs.** `SignTool::answer`, after a successful place or edit, sends `SIGNP:x:y:z:a:b:c:text` (the sign as stored: the
  wire's y is the trailer's z, §10). An emptied sign (removed) sends nothing, as retail.
- **In.** A `server` restore and a peer's build stay state-level (`setCellState`). A peer's mine is `destroyBlock` (break
  particles, door/portal pairs, light, liquid source; a mine on air is nothing), a burn `burnBlock(FALSE)` on a flammable
  resident cell (the fire, blast, firework or fill runs here, as on every retail client; nothing is sent, `mpLit` stays 0),
  a paint `paintBlock` on a non-air cell (doors in pairs; colour 0 strips). Non-resident cells keep the overlay rules.
  These are engine primitives, never `intent*`, so a relayed edit cannot be sent again.
- **A peer's liquid flow.** Newer clients relay every cell their flow writes as an `ACTION` build of that level (types
  20/23 full, 59–64 levels) plus a paint when the liquid is coloured, and every cell a drain clears as a mine. Those land
  by the rules above: a full cell becomes a local source (`setCellState` → `addSource`), a level cell stays as sent, a
  mine clears it. This client still sends only the source it places; its own flow is not relayed.
- **Gates.** `--mp-replay` leg 6 (the lines each intent sends, E10's three cases, the sign line, a peer's paint/mine/burn
  through the engine, nothing sent while applying them; an empty `SIGNP` removes only that face's sign;
  `--mp-mutate=echo` fails it; an `mp.edits` line). Leg 6i: a 25-cell relayed water flow (source, three levels, painted)
  on a stone floor lands as sent and stays so through three liquid ticks, within the play budget; the relayed drain leaves
  no liquid; nothing is sent. Leg 6h (FIX.1):
  a peer's and a server's type 80 are dropped, an 80 from world bytes meshes with count and fill agreeing, a server mine of a
  portal bottom takes the top and its portal, a lone portal top registers no portal (`--mp-mutate=allow80` / `count80` /
  `nopair` / `loneportal` each fail it). Live:
  `port/tools/mp-replay.py edits --edenserver PATH` runs a watcher and a builder Emod plus a recorder socket: the watcher's
  window from the relays alone, and both after a closing reconcile, equal the tool's decode of a fresh `REGION`; every
  `ACTION` the builder sent is relayed exactly once and the watcher sends none (`--mutate echo` fails); the sign reaches the
  watcher, the relay and `eden_signs.txt` unchanged.

## Remote players (Stage MP, MP.5)

Other players arrive as `POS` / `VEL` / `POSVEL:name:type:…` lines (the server never echoes a sender's own), become side events
(`MpSideEvent::Peer`), and `MpLink_native` hands them to `MpWorld::peerSeen` (skipping our own name, which is the welcome's: `Sam-2` if a `Sam` was there already). Engine order (y up), blocks/second.
- **Peers** (`Classes/MpPeers.cpp`, up to `MAX_PEERS` = 64; `MAX_REMOTE_BODIES` = 16 wear an avatar, the rest have a tag only, and a freed body goes to one of them), made by a first `POS` or `POSVEL`, never by a `VEL`, which has no place: last report (`target`, `vel`) and a shown `pos`.
  Each frame (`update()`, play only) `pos` glides (rate 10/s) to `target + vel × age` (age capped at 0.6 s); farther than 12 blocks = snap.
  Yaw follows the horizontal velocity heading (the player's yaw convention), motion = jump if |vy| > 2, walk if h-speed² > 0.25.
  A peer is dropped by the server's `<name> has left.` (a `[Server]` chat line → `peerLeft`) or after 30 s without any line.
- **Avatars**: `Model.cpp` `REMOTE_BODY(i)` slots after the H.12 `PLAYER_BODY`, same rules (outside every `i<nguys` loop, never saved, never
  picked, `PoseBody` shared with `UpdatePlayerBody`). `characterType` 0..10 → one of the 7 shipped models (`MpWorld::avatarModel`:
  Green, Moof, Batty, Nergle, Stumpy, Charger, Stalker, then Green, Moof, Batty, Nergle; the meaning of vanilla's types is unsettled).
  **A session now loads the creature models** (`World.cpp`: `CREATURES_ON || MpWorld::active()` at load, unload and `RenderModels`) although
  creatures stay off (E11); `PlayerBodyAvailable` accepts the same.
- **Name tags**: `MpWorld::renderPeerTags` from `Hud::render` (before the status toast; not in camera mode or with the UI hidden): the head
  point is projected by hand from `Camera::viewPoints`, `eden_fov_degrees` and `P_ASPECT_RATIO` into the HUD point space; a `GLW::Label` in a
  dark pill, 64 blocks range. **Tags are not occluded** by terrain. The hand projection must use `gluLookAt`'s basis (side = forward × up,
  up' = side × forward): MP.12 used up × forward, which negated both axes and mirrored every tag through the screen centre, so a tag
  looked right only on a peer dead ahead (FT.11). The tag's centre is then passed to the GLW kit in **point space**: `GLW::fill`, `Label`
  and `Texture2D::drawText` multiply by the 2×-UI factor themselves (`IS_IPAD` is true on every port target), and MP.12 pre-multiplied, which
  drew tags at twice their distance from the bottom-left corner, usually off screen (FT.11's second bug). `--mp-replay` leg 7 checks the
  projection against `gluProject` through project.c's matrices, and with `--windowed` also the drawn pill's pixels (median of the pixels
  a tags-on frame adds over a tags-off one), in first and third person.
- **POSVEL out**: `update()` sends the player's `pos` + `vel` at ≤ 4 Hz while either moved (> 0.01), else 1 Hz (which keeps the server's saved
  position fresh and peers' 30 s timer from firing). `--mp-replay` leg 7 pins the rates, the format, the glide, the snap and leaving.
- **Left for later:** no avatar for the vanilla-only models; peers show no hit/burn/edit animation; tags ignore terrain (they show at any distance by default: *Player names*, `nameplates` Off / Nearby / Any distance; past `NameTags::RANGE` = 64 blocks of ground distance a tag is smaller and carries the distance, rounded to 5; `Hud::render` draws them before the controls); who is online is
  "seen" only (MP.7's list).

## Server list and join screens (Stage MP, MP.6)

The home **Multiplayer** tile opens `Classes/ServerListMenu` (list, Connecting window, error dialogs) and
`Classes/ServerFormMenu` (Add/Edit server, Profile). They reach the network side only through the C seam
`Classes/MpServers.h` (implemented by `port/src/seam/MpServers_native.cpp` over `port/src/net/ServerList`, and by
`MpLink_native.cpp` for the join's progress), so `Classes/` still never includes `port/src/net`.
- **`servers.txt`** sits in the documents root (`eden_platform_documents_root()`, so `--docs` isolates harness runs):
  header `emod-servers 1`, then `label<TAB>host<TAB>port<TAB>password<TAB>cache`; `cache` is `k=v;…` (keys `name`, `motd`,
  `flags`, `players`, `max`, `locked`, `seen`), values percent-escaped (`% ; = TAB CR LF`). Unknown keys and unparsable lines
  are kept and written back. ≤ 100 rows; written tmp + rename (Windows removes first). A password containing `:` is
  refused (the JOIN line is `:`-separated). A remembered password is stored as plain text.
- **Probe** (`probeServer`, `ServerProber`): TCP connect (ping = connect time, 3 s), send `INFO\n`, read one line for 1.5 s.
  `INFO:` → Online (name, motd, players/max, locked, flags, and since K.3 `mods=<64 hex>`, the server's mod-list hash
  (`ServerInfo::mods`, `"?"` when malformed, cached in servers.txt; `modsCompatible()`: a client that loads no packs in a
  session may join only servers without it; server side not built yet, `WORKING/mod-manager-plan-2026-11-01.md` M8; remote text is capped and cleaned), `[Server] Server full.` →
  Full, anything else or silence → "Online, no details" (a vanilla server). Never sends JOIN. ≤ 8 probes in flight on
  lazily started worker threads that only turn sockets into plain results (drained on the main thread by
  `eden_mp_servers_poll`); a generation counter drops results after a cancel. Probes run on open and on Refresh only, no
  polling. A good INFO overwrites the row's cache (`seen` = now); a blank label takes the INFO name.
- **Profile**: `mp_name` / `mp_character` (0..6) in the prefs store (`eden_prefs`, G.2b-1; NSUserDefaults before); the first join asks for a name first.
- **Join**: `eden_mp_join` → `MpLink_native`, whose stages (`EDEN_MP_JOIN_*`: Connecting, Joining, Receiving world,
  Loading world + %, Playing, Failed + `EDEN_MP_ERR_*` + sentence) drive the Connecting window. A locked row without a
  remembered password prompts first (secure field, "Join and remember"); a wrong password marks the row locked and prompts
  again. Cancel works until Loading. The list opens on the server last joined.
- **Why it ended** (`errorText`, `MpLink_native.cpp`): a ban is told at once (`MpSession` knows the line: the server then holds the
  socket open and silent); a join that times out quotes the last `[Server]` line; a session the server closes quotes a `[Server]` line
  of the last 3 s, except joins and leaves. Lost in play, the Disconnected dialog closes the Console screen first, or a
  phone's keyboard would cover its buttons.
- **Several addresses:** `tcpConnect` tries a name's addresses in turn, each for its share of the 3 s (at least 1 s), so a dead IPv6
  address leaves time for the IPv4 one.
- Escape/Back goes form → cancel join → home (`Menu::back()`).
- **Harness**: `--mp-mock` / `eden_mp_servers_mock(1)` is a 7-row fixture with canned probe results (no sockets, nothing
  written; 2 = empty list). `--shot` captures `mp-*`; `--ui-selftest` drives add/validate/save, profile-first join,
  Connecting + Cancel against a silent listener, delete, the secure prompt and the keyboard rule; `--mp-selftest` covers
  the file format, address/name rules and the probe against mock sockets.
- **Left for later:** the `INFO` verb on the server side (MP.9; until then every server reads "Online, no details"); the
  pause menu still says "Exit" in a session. The text raster is ASCII-only, so non-ASCII remote names/MOTDs degrade.

## Matchmakers (Stage MP, MP.8)

- **Setting**: Experiments › Matchmakers, `mp_matchmakers` (K.3-8: defaults to `45.79.193.87`, port 27020; a stored empty string turns it off; `Settings.cpp textDefault`, mirrored in `MpServers_native.cpp mmSetting`), the port's first **`KIND_TEXT`** row (`Settings.cpp`: value in
  `g_text[]`, persisted as an NSString under the key, `eden_settings_text` / `eden_settings_set_text`; not a Console cvar, and
  `eden_settings_set` ignores it). Comma-separated `host[:port]`, default port **27020**, ≤ 8 addresses, ≤ 512 bytes, empty = off.
  `SettingsMenu` shows a button ("None, Add" / "2 addresses, Edit") that opens `GLDialog::prompt`; Save validates the whole list
  with `parseMatchmakers` (the server form's address rule) and a bad entry rejects it with a dialog naming it. The stored text is
  the cleaned `host:port, host:port` form.
- **Fetch** (`port/src/net/ServerList`): `fetchMatchList` = connect (3 s), `LIST\n`, read `SERVER:<name>:<ip>:<port>:<locked>[:<players>[:<flag6>]]`
  lines (the 4-, 6- and 7-field forms) to `END` (5 s), close. `MatchFetcher` runs one short-lived thread per address (≤ 8), results
  are plain data on a locked queue drained by `eden_mp_matchmakers_poll`; a generation counter drops results after a cancel. It runs
  when the screen leaves Custom (or opens off it) and on refresh, never polled. Rows from all matchmakers merge, de-duplicated by `ip:port`, players
  descending then name; a matchmaker that fails adds to "n of m matchmakers did not answer" (the empty state).
- **Screen**: with at least one address the list screen has the tabs **Suggested · Show all · Custom**. A listing is a row with
  no ping (name; players, or `host:port` if the matchmaker sends none; lock). Its → button opens the server form pre-filled
  (Save adds it to `servers.txt` with its lock state and a probe, then shows Custom with it selected). Join is a direct
  connect: a locked listing prompts for the password, a failure offers "Save server". A listing you have saved joins as the saved
  server, with its password.
- Seam: `Classes/MpServers.h` `eden_mp_matchmaker*`; `--mp-mock` gives two addresses and four canned listings.
  Gates: `--ui-selftest` (setting cleaned / rejected / capped, tabs, sort, Save), `--shot` `mp-list-matchmakers`.

## Chat (Stage MP, MP.7)

- **`Classes/ChatFeed`** owns the chat: a 200-line scrollback (`Console::Line` kinds `K_CHAT` / `K_SERVER` / `K_SELF` / `K_CMD` / `K_NOTICE`, and `K_BOT` / `K_WHISPER` / `K_REPLY` / `K_STAFF` from `kinds`),
  the HUD feed, sending and the touch button. `MpLink_native.cpp` feeds it (`addWire`: relayed chat as `name: text`, `[Server]` lines
  with the welcome and MOTD kept in the scrollback); `MpWorld::beginSession` resets it.
- **Sound** (`ChatFeed::chirp`, `S_CHAT`): for another player's line or whisper in play, at most one a second; Settings › Audio › *Chat sound*.
  Never for `[Server]` lines (the welcome, MOTD, joins and command replies look alike) or our own.
- **Sending**: `send()` strips control bytes, trims, cuts at 256 bytes (UTF-8-safe), and sends `MSG:text` through `MpWorld::link()`. Plain
  text is echoed at once as `You: text` and passes a client bucket (0.5/s, burst 5, the server's defaults); a refused line (`TOO_FAST`)
  stays in the field with a red notice line. A line starting `/` is a server command: exempt from the bucket, echoed as `> /cmd`,
  and `/login …` is echoed `> /login ****` and never kept in the Up/Down history (50 lines). `ChatFeed::holdsPin` decides, in any
  case and without the slash too; the Console tab asks it as well, because its history is saved to a file. `login` and digits
  *without* the slash is not sent (`PIN_NO_SLASH`: everyone would read it); the panel puts the slash in front and says so.
- **HUD feed** (`ChatFeed::renderHud`, from `Hud::render` after the peer tags, so Hide HUD hides it): top-left of the safe rect under the
  pause gear, ≤ 45% of the safe width / 420 pt, the newest 5 lines (3 on a screen under 360 pt high), each on a dark 85% backing, at least 12 pt text on every device, fading
  after 10 s; a line is cut at 280 bytes there, and shorter still if wrapped it would push the feed into the bottom quarter of the screen (the scrollback has all of it), and a word wider than the box is broken; `[Server]` amber, own lines lime. It claims no touches. It is not drawn while the Console screen is open.
- **Panel**: the Console screen. In a session the rail has five tiles, **Chat · Players · Console · Variables · Help**, and `T`
  (keybind `chat`), `/` (`chatCommand`; opens with `/` typed) and the touch chat button (right of the pause gear; `ART_CHAT` art since 2026-10-27, dimmed while held; lime dot when
  another player spoke since you last looked, not for `[Server]` or own lines) open it on Chat via `eden_chat_open`; the `` ` `` key and the pause menu's Console button still open it on the Console tile. The
  Chat tab is the Console tab's scrollback + field with `ChatFeed`'s lines; Chat and Console keep separate drafts in the one field.
  Desktop closes the panel after a send (and on Enter in an empty field); touch keeps it open. On touch the field is prose (autocorrect
  on) until the text starts with `/`; desktop stays in code mode so Tab (complete a player name) and Up/Down (history) reach it.
- **Players tile**: you (by the name the server gave you, `eden_mp_session_name`), then the players `MpWorld` currently tracks (joined, moved or spoke; dropped on `has left.` or 30 s of silence),
  with the distance in blocks. A tap puts `/msg name ` in the chat field. The protocol has no who-is-on query, so this is "seen",
  not "online".
- Not built (plan §8.4): the hold-Tab player overlay, "server reports n" in the Players header (needs MP.9's `INFO`), the model name per
  player.
- Pictures: `--shot` pages `session-hud`, `-chat-bar`, `-chat`, `-chat-keyboard`, `-players`, `-pause`, `-lost`, `-menu-*` (an offline session; also
  walked by `--fit-selftest`).
- Gates: `--mp-replay` leg 8 (lines in, `MSG:` out, `:` safe, the bucket, `/login`, the panel, Players, the feed's cap and fade);
  leg 12b (7,000-byte lines and terminal escapes from a hostile server).

## Port-side files and gates

Moved from `port/CLAUDE.md` (2026-10-20). `port/src/net/`: `NetSock` (TCP, POSIX + Winsock), `NetFramer.h`,
  `Snapz`, `MpSession` (network thread + queues). Plain C++, no engine includes; gates `--net-selftest`/`--mp-selftest`
  (Q.6's `legRobustness`: framer shrink, `ACTION` counted, held bytes across drains, `detach()` mid-connect; `--mp-replay`
  leg 4 checks `MpWorld::heldBytes()` counts the 614k-record burst and returns to 0),
  `tools/mp-live-gate.sh`. See `../docs/networking.md` "Multiplayer transport and session". MP.3a's session
  world/overlay is engine code (`Classes/MpWorld.*`); `MpSession::feedLine` drives the parser socket-free for
  `--mp-replay`, whose fixture `tools/fixtures/mp/replay-1.{lines,expect}` is recorded and independently
  checked by `tools/mp-replay.py` (`record` against a local edenserver, `expect --check` in Linux CI). MP.3b: the
  join flow is `../port/src/seam/MpLink_native.cpp` (an `MpWorld::Link`: MpWorld pumps it each frame from
  `World::update`, so no host-loop hook; `--mp-join=HOST[:PORT]`, `eden_mp_join()`); `tools/mp-replay.py live` joins a
  local edenserver headless and checks the window hash; MP.4's `tools/mp-replay.py edits` runs two Emods (`--mp-edits`
  builder, `--mp-hold=FILE` watcher) and a recorder socket against one (converge, relayed once, no echo, the sign round-trips).
  MP.6: `ServerList` (servers.txt format, address/name rules, `INFO` probe, `ServerProber` worker pool), reached from
  the screens via the C seam `Classes/MpServers.h` = `../port/src/seam/MpServers_native.cpp`; Escape on the list is
  `Menu::back()`'s `servers` row (Menu.cpp); `--mp-mock` is the canned fixture. MP.8: `fetchMatchList`/`MatchFetcher`/`parseMatchmakers` in the same file, `eden_mp_matchmaker*` in the seam, and `Settings.cpp`'s first `KIND_TEXT` row (`mp_matchmakers`; not a cvar). MP.7: `Classes/ChatFeed` + the Console screen's Chat/Players tiles; keybinds `chat` (T) and `chatCommand` (/) dispatch `eden_chat_open` (Menu.cpp); the UI atlas grew to 512x512 (`ui-icons.py`).

## Client files (stock; seam-excluded on the port)
- `Classes/ShareUtil.mm` — endpoint knowledge and orchestration. Current endpoints
  (the `static NSString*` URLs near the top; note this community fork repointed them, and the file
  preserves the historical endpoints in comments — a little archaeology of the
  service's hosting history):
  - `UPLOAD_URL  = http://app.edengame.net/upload2.php?uuid=<identifierForVendor>`
  - `LIST_URL    = http://app2.edengame.net/list2.php?start=N&sort=N` (also `?search=`)
  - `REPORT_URL  = http://app2.edengame.net/report.php?map=<file>&uuid=<...>`
  - `MAPS_URL    = http://files2.edengame.net/<file>` (worlds and `<file>.png` previews)
  - `POPULAR_URL = http://files2.edengame.net/popularlist.txt`
  - "php" names notwithstanding, the server implementation upstream (`edenweb/`) is Java.
  - `gzipInflate` exists for gzip-compressed downloads.
- `Classes/FileDownload.mm` — thin async NSURLConnection wrapper: streams to a file
  (`NSOutputStream`) or accumulates `result` NSData when `filePath` is nil;
  delegate + `doneSelector/errorSelector/progressSelector` pattern; cancellable
  (used when the user backs out of a download).
- `Classes/FileUpload.mm` — multipart/form-data POST of the world file **and** its
  `.png` preview in one request; same delegate pattern.
- `Classes/md5.c` — hashes the preview screenshot; the hash is stored in the world
  header so the server can pair/verify world↔preview. (Seam-excluded on the port; `port/src/shim/foundation/md5.cpp` replaces it.)
- `Classes/FileArchive.mm` — zlib world compression; **fully commented out** in this
  version. Uploads are still gzipped: `FileUpload.mm` calls `compressFile` itself (S.5c).

## Data formats
- The world list response is a text blob parsed by `SharedList` into
  `SharedListNode{value(downloads), name, file_name, date}` rows. (The format is traced in
  "The list format" above.)
- Stock: downloads land directly in Documents under the shared file name, then appear as
  normal local worlds (stock 2.1.1 reads only 64z, so later 256z worlds were height-truncated;
  the port reads 256z).
  Previews download to `Documents/temp`.
- **Port (`Classes/WorldBrowser.cpp`):** converts while inflating to `<id>.emod` (above);
  the plan was `WORKING/emod-format-implementation-plan-2026-10-03.md` §4 *Downloads and imports*.

## Server side (not in this repo)
The upstream source tree carries the Java servlets (`List2.java`, `UploadMap2.java`, `Report.java`,
`Moderate.java` under `edenweb/src`, deployed on a bundled Jetty, plus `jetty9/` and the old
website); this repo does not. Here only `List2.java` and `UploadMap2.java` (with an `Archive.zip`) survive, in
`archive/stock-unbuilt/tools/eden2/src/` (moved from the root 2026-11-10; not in the public mirror). Useful as the ground truth for request/response formats if you rebuild
the service; the community keeps a compatible service alive (this fork's modified
download path targets it).

## Identity & moderation
No accounts. The device's `identifierForVendor` UUID accompanies uploads and reports
(pre-iOS6 devices send a placeholder string). `report.php` + `Moderate.java` implement
the flag-and-review loop (upstream); the client's flag picture is now the building tools' button. Report is not
implemented on the port.

## Common pitfalls
- (Stock client.) All completion happens via selectors on the main run loop; the UI polls
  `finished_*` BOOLs each frame rather than using callbacks end-to-end — set the
  flags *and* the data before returning from a done-selector.
- (Stock client.) `ShareUtil` reuses a single `dlmanager`; starting a new request cancels the old
  one — don't fire two concurrent downloads.
- Plain HTTP; modern iOS requires an ATS exception — `native/ios/Info.plist.in` carries one for
  `edengame.net`.
- Stock: the upload sends both files even if the preview is missing; sharing without ever
  entering camera mode uploads a stale/absent png. The port's Upload refuses without a `.png`.

## Safe vs. risky to modify
- **Safe:** endpoint URLs, list parsing, UI feedback.
- **Caution:** the multipart body construction (`FileUpload`; on the port `emod::begin_upload_body`,
  pinned above — the server is picky),
  the delegate/selector lifetimes (manual retain/release; over-releasing the
  manager after cancel is an easy crash).

### Q.1a notes (2026-10-21)
- **Q.1a:** F22 `MpWorld::enforceCap` keeps a running byte count instead of rescanning the overlay per erase. F23 (Get Worlds) the download temp is per job (K.0w-3a: `Worlds/.<id>.partial/download-N`, N a serial, because a cancelled job's staging dir id is reused); the browser sweeps leftover pre-K.0w `.emod-download*` files when it opens idle.
