# The `.emod` World Container (format version 1)

**Normative.** This file is the specification. The reference implementation is
[`port/tools/emod.py`](../port/tools/emod.py). If the two disagree, this file wins and the tool has
a bug. Status: specified and tool-verified (S.1, 2026-10-09); **implemented in the engine as
`Classes/EdenWorldStore.{h,cpp}`** (S.3, 2026-10-09: the store and the forward-only converter,
byte-identical to `emod.py` on every target tested), and **played by the engine since S.4**
(2026-10-09: FileManager loads, streams, saves, renames and deletes `.emod` worlds; new worlds are
`.emod`; since S.8 (2026-10-11) it is the only created/played format — [save-load.md](save-load.md) § *`.emod` worlds*). Design
rationale, rejected alternatives and the roadmap live in
`WORKING/emod-format-implementation-plan-2026-10-03.md`; this file states only what a file must
look like and how to read it.

**Other writers.** Other Eden builds may read and write `.emod` too. The rules that exist for them are the
record-id ranges (96–175 never allocated by Emod, 176–255 joint), extra bytes after PROVENANCE's lists, their files
in a world folder, and the over-cap sign rule. Each sits where it applies below.

`.emod` holds exactly the content of a [`.eden`](eden-file-format.md) world in a different
container:
- **column data** is compressed per column and stores only the occupied 16-block bands;
- **a save appends** records and never overwrites a committed byte; a commit record makes a batch
  live, so a torn save rolls back to the previous commit with no journal;
- every record carries a **CRC-32**.

The 192-byte `.eden` header, the creature block and the sign trailer are kept **verbatim**, so
nothing in them has to be understood to round-trip it.

**Naming.** The extension is `.emod`, never `.eden`: the shipped game lists every `*.eden` and
would run its 1.x in-place conversion on this file, destroying it. Code symbols stay Eden
(`EdenWorldStore`, `eden_*`). The bundled map in this container is `Eden.emod` (S.6, baked by `emod.py bake-default`).

## Conventions

- **Little-endian**, explicit-width fields, at the offsets given. No struct is written by `memcpy`;
  there is no compiler padding anywhere in the format.
- **CRC-32** is zlib's `crc32()` (IEEE 802.3 polynomial, reflected, init and final XOR `0xFFFFFFFF`),
  i.e. what every target already links.
- "Column", `(x, z)`, the band layout and `CC(x,z,y) = x*256 + z*16 + y` mean exactly what they
  mean in [eden-file-format.md](eden-file-format.md). A **band** is one 16×16×16 chunk of a column:
  4,096 type bytes then 4,096 paint bytes, 8,192 bytes.

## File layout

```
File       := FileHeader (64 B) Record*
Record     := RecordHeader (32 B) payload (payload_len B) padding (0–7 zero bytes to an 8-byte boundary)
```

Records start at offset 64 and every record starts on an 8-byte boundary.

### FileHeader (64 bytes, written once, never rewritten)

| offset | type | field | value |
|---|---|---|---|
| 0 | `char[8]` | magic | `"EMODWLD\0"` |
| 8 | u16 | fmt_version | **1** |
| 10 | u16 | bands | **4** (64-block-tall world) or **16** (256z) |
| 12 | u32 | flags | bit 0 = `BLOCK_PALETTE` (K.1-2, below); bit 1 = `SMALL_BLOCKS` (MB.1, below); every other bit 0 |
| 16 | u64 | created_unix | seconds; informational, never read for a decision |
| 24 | `u8[36]` | reserved | 0 |
| 60 | u32 | crc32 | CRC-32 of bytes 0..59 |

A reader **must refuse** the file if the magic, the CRC or `fmt_version` doesn't match, if `bands`
is not 4 or 16, or if `reserved` or any `flags` bit it does not know is non-zero (that means a newer
writer). Changing a world's height (256z → 64z) is done by writing a new file, never by editing this
header.

**`flags` bit 0, `BLOCK_PALETTE` (K.1-2, 2026-10-31):** type bytes 128–255 in this file are defined by
the live `BLOCK_PALETTE` record (below); set ⇔ such a record is live. It is set only by a compaction
(the header is never edited in place) and, since K.1-4, by converting a `.eden` that carries a clean
`BPL1` trailer section ("Conversion from `.eden`"). Every reader before K.1-2 refuses a flagged file as "written by a newer build", which
is the point: it can neither open nor damage a world whose bytes ≥ 128 mean something. *Engine
policy:* `EdenWorldStore::acceptPaletteFlag` gates bit 0; it was off in the game through K.1-2 and is
**on since K.1-3** (2026-10-31), when the runtime (`Classes/BlockRegistry`) began resolving palettes and
`rebuild2()` stopped rewriting bytes ≥ 128. `--emod-selftest` turns it off to stand in for an old reader.

**`flags` bit 1, `SMALL_BLOCKS` (MB.1, 2026-11-29):** a type byte 80 in this file is a small-block host whose
cells are in its column's live `SMALL_BLOCKS` record (below). Like bit 0 it is set only by a compaction (the
small-blocks flag compaction) and never cleared; the bits are independent. A file may have bit 1 and no
host.

### RecordHeader (32 bytes)

| offset | type | field |
|---|---|---|
| 0 | `char[4]` | tag = `"EmR1"` (bytes `45 6D 52 31`) |
| 4 | u8 | type (table below) |
| 5 | u8 | codec: 0 none, 1 zstd frame, 2 zlib stream, 3–255 reserved |
| 6 | u16 | band_mask (COLUMN only; else 0) |
| 8 | i32 | x (COLUMN only; else 0) |
| 12 | i32 | z (COLUMN only; else 0) |
| 16 | u32 | aux: COLUMN → `ord`; every other type → **decoded payload length** |
| 20 | u32 | payload_len (stored bytes, ≤ 16 MiB) |
| 24 | u32 | seq (the batch this record belongs to) |
| 28 | u32 | crc32 over header bytes 0..27 followed by the `payload_len` payload bytes |

Padding is not covered by the CRC. It must be zero; a reader ignores it, `emod.py verify` reports
non-zero padding as damage.

### Codecs

| codec | payload | rules |
|---|---|---|
| 0 | the decoded bytes themselves | `payload_len` = decoded length |
| 1 | exactly **one zstd frame**, no skippable frames, no trailing bytes | the frame **must** have the content-checksum flag and the content-size field set, and content size = decoded length. No dictionary. The level is not stored; one decoder reads every level. |
| 2 | exactly one zlib stream (RFC 1950, with adler-32), no trailing bytes | inflates to exactly the decoded length |

An empty payload (decoded length 0) always uses codec 0. A file may mix codecs freely.
**Writers that must produce byte-identical files** (conversion, compaction and the cross-target
gate) use zstd **1.5.7, level 3**, checksum on, content size on, single-shot compression of the
whole payload. That is what `emod.py` writes (Python `zstandard` 0.25.0 bundles 1.5.7), and it is
the version S.2 vendors. Offline artefacts (the bundled map) may use level 19.

## Record types

| type | name | key | payload (decoded) | codec | notes |
|---|---|---|---|---|---|
| 1 | `COLUMN` | `(x, z)` | for each set bit *b* of `band_mask`, ascending: that band's 8,192 bytes | any | decoded length **must** equal popcount(band_mask) × 8,192 |
| 2 | `WORLD_HEADER` | singleton | the 192-byte `.eden` `WorldFileHeader`, verbatim | **0** | including 2.1.1-era garbage in `reserved[]`. Its `directory_offset` is stale and ignored; export recomputes it. Its `version` is 1–6 and kept verbatim, except that a 6 is stored as 5 (a newer Eden uses 6 for a layout Emod does not read); 5/6 ⇒ `bands` 16, **not the converse** — the 2026 game writes v2 256z worlds (S.3b), so a v1–v4 header may sit in a 4- or 16-band file. |
| 3 | `CREATURES` | singleton | the `.eden` creature block, verbatim: *slots* × 60 bytes | any | 0–400 slots; 0 is legal (the sibling editor writes none), and the engine then loads with 200 slots (400 at 256z), which the next save writes. For a `version` < 3 world the engine ignores it on load, as it does in `.eden`. |
| 4 | `SIGN_TRAILER` | singleton | the opaque gate-failing directory tail, verbatim | any | a multiple of 16 bytes, ≤ 1 MiB. Absent ⇔ no trailer; a later empty one removes it. *Informative:* despite the name it carries every trailer section — command blocks (`CMB1`) as well as signs (`SGN1`); see eden-file-format.md "The trailer model". The name is kept because this spec is frozen; to the store the payload stays opaque. |
| 5 | `PROVENANCE` | singleton | what the world was converted from (below) | any | written once by conversion; never by the engine's saves |
| 6 | `SUMMARY` | singleton | 16 bytes (below) | **0** | |
| 7 | `COMMIT` | — | 24 bytes (below) | **0** | ends a batch |
| 8 | `INDEX` | — | reserved | — | **not written in v1** (decided by S.3: a full scan opens Quarry's 30,299-column log in 15 ms on the Mac, ~45 ms by the ×3 A8X proxy, under the 100 ms threshold). A v1 reader ignores it. |
| 9 | `GENERATOR` | singleton | 28 bytes (below) | **0** | H.4 (2026-10-15): which runtime generator fills the world's unsaved columns; World Properties (H.15) may append a newer one. Taken from the reserved range, so a reader that predates it ignores it, as this table always required. |
| 10 | `BLOCK_PALETTE` | singleton | 8 + count × 68 bytes (below) | **0** | K.1-2 (2026-10-31): what type bytes 128–255 mean. Only in a file with `flags` bit 0. A pre-K.1-2 reader never sees one (it refuses flagged files). |
| 11 | `SKY_CLOCK` | singleton | 16 bytes (below) | **0** | DN.2 (2026-10-31): the day/night cycle's time of day and lock. Taken from the reserved range, so a reader that predates it ignores it. |
| 12 | `WEATHER` | singleton | 32 bytes (below) | **0** | AT.1b (2026-11-05): the weather's state, schedule RNG and lock. Taken from the reserved range, so a reader that predates it ignores it. |
| 13 | `MOD_DATA` | singleton | ≤ 1 MiB (below) | any | K.6-5 (2026-11-15): what mod scripts saved with `eden.store`, per pack. Taken from the reserved range, so a reader that predates it ignores it. |
| 14 | `LIGHTING` | singleton | 8 bytes (below) | **0** | LM.2 (2026-11-18): the world's lamp light mode, Legacy or New Dawn. Taken from the reserved range, so a reader that predates it ignores it. |
| 16 | `SMALL_BLOCKS` | `(x, z)` | 4 + entries (below), ≤ 540,676 bytes | any | MB.1 (2026-11-29): the small-block hosts of the column with the same key. Only in a file with `flags` bit 1. 16, not 15, so the fixtures' example reserved type 15 keeps its meaning. |
| 17 | `PLACES` | singleton | 8 + count × 72 bytes (below), ≤ 4,616 | any | BLD.8 (2026-12-25): the player's saved places. Taken from the reserved range, so a reader that predates it ignores it and keeps it. |
| 15, 18–255 | reserved | — | — | — | **96–175 are never allocated by Emod** (another implementation may use them; they are kept verbatim like any reserved type); new Emod types come from 18–95 or 176–255. A reader treats one as a member of its batch and otherwise ignores it; `verify` reports it. Compaction keeps the newest record of each reserved type verbatim (K.6-5a, below); **builds up to 0.5 drop them when they compact**, so a world a newer build saved loses that build's records if one of those builds compacts it. |

### BLOCK_PALETTE (K.1-2)

The world-local half of the block id space (plan `WORKING/block-registry-plan-2026-10-31.md` §1, §3).
Type bytes **0–127 are the stock ids, fixed forever** and never appear here; bytes **128–255** get a
meaning per world from this record. Codec 0.

| offset | type | field |
|---|---|---|
| 0 | u32 | version = 1 |
| 4 | u32 | count, 0–128 |
| 8 | count × 68 B | entries, ascending `id` |

Entry (68 bytes, no padding):

| offset | type | field |
|---|---|---|
| 0 | u8 | id, 128–255 |
| 1 | u8 | fallback_type: the stock block export/upload/multiplayer write instead, 1–127, not a door or portal half (66–70, 75–79) and not 80 (`TYPE_CUSTOM`) |
| 2 | u8 | fallback_paint, 0–54 |
| 3 | u8 | flags = 0 (reserved) |
| 4 | `char[64]` | name, `namespace:path`, NUL-padded: at least one NUL and nothing but NULs after the first |

**Names** (D15): namespace `[a-z0-9_]{1,24}`, path `[a-z0-9_/]{1,48}`, the whole ≤ 63 bytes. Namespace
`eden` names the stock ids and never appears in a palette; `emod` is Emod's own (test blocks, the
`emod:unknown_<id>` reservations).

**Rules:** ids and names distinct; `flags` bit 0 set ⇔ a live `BLOCK_PALETTE`; **every committed version is
a superset of the one before, with identical bytes for every kept id** (D8: a slot, once named, is never
freed or renamed). Like every singleton the newest committed version counts. A byte ≥ 128 with no entry
is legal and keeps its value: the engine draws it as the "missing" block (K.1-3, `docs/world-and-terrain.md`).

**Writers:** a byte ≥ 128 must never sit in an unflagged file with a meaning (D14), so a world's first
palette arrives by the **flag compaction** (`EdenWorldStore::compact(true, palette)`, `emod.py compact
--set-palette-flag`): the compaction below with `flags` bit 0 in the new file header and a
`BLOCK_PALETTE` holding the supplied entries plus, for every type byte ≥ 128 already present in a live
column with no entry, an entry `emod:unknown_<id>` (fallback 2 stone, paint 0; D13: old garbage is
reserved before anything can be allocated over it). A supplied entry whose id is such a latent byte
is refused with nothing written. The rename of the compacted file is the commit point, so the path
holds either the old unflagged world or the flagged one with its record, never a flagged file without
it. Later palettes are ordinary appended records (`EdenWorldStore::putRecord` refuses one in an
unflagged file, one that breaks a rule, and one that drops or changes a live entry). Conversion writes
one from a `BPL1` trailer section (K.1-4, "Conversion from `.eden`"). *The game (K.1-3)* runs the flag compaction with no supplied entries at the
first allocation in an unflagged world, reloads the palette it wrote (the `emod:unknown_<id>`
reservations included), and only then gives out an id, so the D13 clash refusal cannot arise; later ids
travel in the save's ordinary batch (`FileManager::preparePaletteAllocation`, `saveEmodWorld`).

**`verify`** checks the flag ⇔ record, codec 0, every rule above, and the superset rule between each
pair of consecutive committed versions; it **warns** (not damage) about a byte ≥ 128 in an unflagged
file and about a byte with no entry in a flagged one. The **state digest** appends `"BPL"` + the live
record's bytes when one exists (so every digest of a file without one is unchanged). With `flags` bit 1 it then
appends `"SBK"` once and, for each live `SMALL_BLOCKS` that compaction keeps (a live `COLUMN`, count ≠ 0) in
ascending (x, z), `u32 x`, `u32 z`, `u32` decoded length and the decoded bytes (MB.1); none → nothing. `dump` lists the
entries. **Export** (K.1-4): the own format carries the live record as a `BPL1` trailer section ("Export to
`.eden`"); every other target writes each byte's fallback.

### COLUMN

- **Key** `(x, z)`: absolute chunk-column coordinates, as in `ColumnIndex`.
  `0 ≤ x, z < 32768` and `(x, z) ≠ (0, 0)`: the engine's `twoToOne` key 0 is invalid.
- **band_mask**: bit *b* is set **iff** band *b* has any non-zero byte in its type plane **or its
  paint plane**. Real worlds have bands whose types are all air but whose paint is not (16 in
  SN City, 28 in Quarry), so a types-only test would silently drop paint. Bits ≥ `bands` must be
  clear. A cleared band decodes as 8,192 zero bytes.
  - Writers **must** be canonical (no all-zero band stored). Readers accept a stored all-zero
    band; `verify` warns about it.
  - Mask 0 (an all-air column) has codec 0 and an empty payload.
- **ord** (`aux`): the column's slot in an exported `.eden`, i.e. its rank by file offset in the
  source. A conversion assigns 0, 1, 2, … in offset order. A rewritten column keeps its ord; a new
  column gets `SUMMARY.next_ord`. Live columns have **distinct** ords, which may be sparse.
  - Ord is not the directory row order: the stock engine wrote its directory in hashmap order. That
    order is kept in `PROVENANCE`.

### SUMMARY (16 bytes)

| offset | type | field |
|---|---|---|
| 0 | u32 | live_columns |
| 4 | u32 | next_ord: 1 + the highest live ord, or 0 with no columns |
| 8 | u16 | band_or: OR of every live `band_mask` |
| 10 | u16 | reserved = 0 |
| 12 | u32 | reserved = 0 |

All three values are **exact** for the live state after the batch that carries the SUMMARY is
applied. A batch that writes any `COLUMN` must also write a `SUMMARY`. `band_or` is the
constant-time "highest occupied band" answer that `.eden` cannot give.

### COMMIT (24 bytes)

| offset | type | field |
|---|---|---|
| 0 | u32 | seq; must equal the record header's `seq` |
| 4 | u32 | count: records in the batch, excluding this COMMIT |
| 8 | u32 | crc_of_crcs: CRC-32 over the batch records' `crc32` header fields, each as 4 LE bytes, in file order |
| 12 | u32 | reserved = 0 |
| 16 | u64 | prev_commit: file offset of the previous COMMIT record, 0 for the first |

A COMMIT has `band_mask`, `x` and `z` 0 and `aux` = 24. Anything else is not a COMMIT.

### PROVENANCE

The fields are packed with no padding. All offsets after `name` vary with the name length.

| type | field |
|---|---|
| u32 | prov_version = 1 |
| u32 | flags: the reasons an export cannot be byte-identical to the source (table below); 0 ⇔ it will be, if the source's version and creature block already have the export's shape ("Export to `.eden`" step 4) |
| u64 | source_size |
| i64 | source_mtime (seconds) |
| `u8[32]` | SHA-256 of the source's first 192 bytes followed by its whole directory region (`directory_offset`..EOF) |
| u32 | source `version` |
| u32 | source directory rows (whole 16-byte rows, trailer included) |
| u64 | dead bytes in the source's block region |
| u32 | creature slots derived |
| u32, bytes | name_len, then the source file name (UTF-8, no path) |
| u32, n × (i32 x, i32 z, u32 span) | short column spans |
| u32, n × (i32 x, i32 z) | the live directory rows **in source row order** |
| bytes | *optional:* anything after the last list is another writer's counters. A reader ignores it, `verify` accepts it and compaction keeps the record verbatim. |

| flag | meaning |
|---|---|
| 1 | non-canonical layout: columns not packed from offset 192 at full stride, dead bytes, or `directory_offset` ≠ 192 + n × stride + slots × 60 |
| 2 | short spans (exported at full stride, zero-filled) |
| 4 | interior gate-failing directory rows (dropped, as the engine drops them) |
| 8 | duplicate directory keys (the last row wins, as in the engine) |
| 16 | two rows share an offset |
| 32 | the directory region is not a whole number of rows |
| 64 | the creature gap is not a whole number of slots (the version's default was assumed) |
| 128 | a gate-failing tail over 1 MiB (dropped, as the engine drops it) |
| 256 | S.5e: the converter promoted a 64z source to 256z (below); the `.emod` is the 256z world, not the source's bytes |

Pairing a `.emod` with its source `.eden` (S.5) compares `source_size` and the SHA-256.

### GENERATOR (28 bytes, H.4)

Written by the engine's save: in the first save of a new Classic world, or of a 1.x
random-seed world the first time this build loads it (the legacy profile, with the cave detection's
result). Never by conversion. **Since H.15 (2026-10-15) it may be superseded:** the world list's World
Properties appends a newer `GENERATOR` (same seed and profile, changed settings) in one batch with a
`WORLD_HEADER`; like every singleton, the newest committed version is the one that counts, so this
needed no format change. The save itself still writes it at most once (only while the file has none). Codec 0, like `WORLD_HEADER`.
Its absence means: seed 0 → flat, seed 333333 → the bundled map, any other seed → the legacy
profile, decided again at every load (`FileManager.cpp` `fm_setupGenerator`).

| offset | type | field |
|---|---|---|
| 0 | u16 | generator: 1 = Classic |
| 2 | u16 | revision: 1 |
| 4 | u32 | seed (= the header's `level_seed`) |
| 8 | u8 | scale ×4: 4, 6, 8, 12, 16 (1×–4×; anything but 4 only in a 256z world) |
| 9 | u8 | hilliness 0–4 (Plains, Rolling, Classic, Rugged, Wild) |
| 10 | u8 | caves 0 off, 1 2011, 2 deep |
| 11 | u8 | trees 0–3 (none, sparse, classic, dense) |
| 12 | u8 | flowers 0/1 |
| 13 | u8 | clouds 0/1 |
| 14 | u8 | size 0 extended, 1 the 2880 square (with the bundled map's wall) |
| 15 | u8 | profile 0 new, 1 legacy |
| 16 | u8 | flags: bit 0 = caves were auto-detected (legacy) |
| 17 | `u8[11]` | 0 |

A generator, revision or field value this build does not know (`classic_decode_record` → 0) makes
the engine fill unsaved columns with **void** and say so in a toast, never guess: the saved columns
stay intact, and a newer build fills the rest correctly later. Compaction copies `GENERATOR` raw,
last of the singletons (after `PROVENANCE`), so a fresh conversion — which never has one — still
compacts to itself byte for byte. *Caveat:* a pre-H.4 engine compacting a Classic world drops the
record (builds up to 0.5 drop reserved types when they compact), and the world then loads as the legacy profile.
`emod.py dump` prints it decoded; `verify` checks its length and decodes it. Export writes it into
the `.eden` header's `reserved[]` as the `EMG1` mirror ([eden-file-format.md](eden-file-format.md)).

### SKY_CLOCK (16 bytes, DN.2)

The day/night cycle's clock (`Classes/SkyCycle.{h,cpp}`; plan `WORKING/day-night-cycle-plan-2026-10-31.md`
D3/D7). Written by the engine's save, in any batch, whenever the time or the lock changed since the world
was loaded or the record last committed: the clock runs only while World › *Day/night cycle* is on,
so a world nobody ran the cycle in (or used `timefreeze` in) never gets one. Exit and warp always commit a
batch, so the time is kept with no edits. Like every singleton the newest committed version counts.
Never written by conversion or by a multiplayer session (whose clock is session-local). Codec 0.

| offset | type | field |
|---|---|---|
| 0 | f32 | t, time of day in [0, 1): 0 midnight, 0.25 sunrise, 0.5 noon, 0.75 sunset |
| 4 | u8 | flags: bit 0 = locked (`timefreeze on`, World Properties *Lock time of day*); other bits 0 |
| 5 | `u8[11]` | 0 |

A reader ignores the other flag bits and bytes 5–15. A record that is not 16 bytes, or whose `t` is not
in [0, 1) (NaN included), is ignored: the world starts at **t = 0.30**, unlocked, as one with no record does.
`verify` reports a wrong length or codec. Compaction copies it raw, last of the singletons (after
`GENERATOR`). Not in the state digest (nor is `GENERATOR`). Not exported to `.eden` (v1); a pre-DN build
keeps it live through its own saves but drops it if it compacts (the time then resets to 0.30), and a
pre-DN `emod.py verify` reports it as a reserved type.

### WEATHER (32 bytes, AT.1b)

The weather (`Classes/Weather.{h,cpp}`; plan `WORKING/atmosphere-plan-2026-11-05.md` §10.3). Written by the
engine's save only into a batch that commits anyway (exit, warp, an edit's save): weather never marks the world
dirty or wakes autosave, so it cannot grow the log by itself. Staged only when the kind or the flags changed,
or seconds left moved ≥ 30 s, or the intensity ≥ 0.1, since the load or the last commit. The weather runs only
while Gameplay › *Weather* is on, so a world nobody ran weather in never gets one; a `--weather=KIND` run
never writes it. Never written by conversion or a multiplayer session (session-local weather). Codec 0.

| offset | type | field |
|---|---|---|
| 0 | u8 | kind of the current spell (its target): 0 clear, 1 overcast, 2 rain, 3 storm |
| 1 | u8 | flags: bit 0 locked (the spell never ends), bit 1 snow everywhere until the spell ends; other bits 0 |
| 2 | u16 | 0 |
| 4 | f32 | intensity now, [0, 1]; eases toward the kind's target (0 / 0.4 / 0.7 / 1) at 1/45 per second |
| 8 | f32 | seconds left in the spell (game seconds, finite, > 0) |
| 12 | u32 | spells since the world got weather (debug aid; wraps) |
| 16 | u64 | schedule RNG state (splitmix64) |
| 24 | `u8[8]` | 0 |

A reader ignores the other flag bits and the zero bytes. A record that is not 32 bytes, has kind > 3, an
intensity outside [0, 1] (NaN included) or seconds left that are not finite and > 0 is ignored, as is no
record: the world starts **clear**, intensity 0, the RNG seeded from `LEVEL_SEED ^ 0x57454154` ("WEAT"), the
first spell clear. `verify` reports a wrong length or codec; `dump` decodes it. Compaction copies it raw after
`SKY_CLOCK`. Not in the state digest, not exported to `.eden`. A pre-AT build keeps it live through its own
saves but drops it if it compacts (the weather then starts clear again).

### LIGHTING (8 bytes, LM.2)

The lamp light mode (`Lighting.h` `light_recordDecode`): **Legacy** (stock's radius-5 lamps) or **New Dawn**
(the same falloff at radius 15; `docs/lighting-liquids-effects.md`). Written only when the player picks a mode in
World Properties › World › *Lamp light*, in that screen's Save batch; absent means Legacy. Never written by
conversion, never exported to `.eden`, not in the state digest. Codec 0.

| offset | type | field |
|---|---|---|
| 0 | u16 | version = 1 |
| 2 | u8 | mode: 0 Legacy, 1 New Dawn; any other value draws as Legacy and the record is kept verbatim, never rewritten unless the player picks a mode |
| 3 | u8 | origin: 0 auto-detected, 1 the player chose |
| 4 | u8 | detector revision (1) |
| 5 | `u8[3]` | 0 |

A record that is not 8 bytes or has a version other than 1 is ignored (Legacy). `verify` reports a wrong length or
codec; `dump` decodes it. Compaction copies it verbatim with the reserved types, right after `MOD_DATA`. A build
before LM.2 keeps it through saves and compaction (reserved type, K.6-5a) but ignores it.

### MOD_DATA (≤ 1 MiB, K.6-5)

Per-pack data that mod scripts saved with `eden.store` (`docs/scripting.md` "Saved data"). The format checks
the framing only; each entry's bytes are the scripting runtime's encoding and are opaque here. Written by the
engine's save only when a pack stored something since the load or the last commit, into a batch that commits
anyway (exit, warp, autosave, an edit's save). Never written by conversion or in a multiplayer session (no pack
loads there). Stored with the store's codec (zstd), `band_mask`/`x`/`z` 0, `aux` the decoded length.

| offset | type | field |
|---|---|---|
| 0 | u32 | version, 1 |
| 4 | u32 | count, ≤ 64 |
| 8 | per entry | `char id[24]` (a pack id, `[a-z0-9_]{1,24}`, NUL padded), `u32 len` (≤ 65,536), `len` bytes |

Entries are in strictly ascending id order (byte compare), so ids are distinct, and the payload ends exactly
after the last entry. A record that breaks **any** rule (version, count, an id, the order, a length, trailing
bytes, over 1 MiB) is **ignored whole**: the world loads with no mod data and one console line, the record stays
in the file, and the next save in which a pack stores something supersedes it with a valid one. `verify` names
the first broken rule (`… (the game ignores this MOD_DATA)`); `putRecord` refuses such a record; `dump` lists the
entries. **The game never rewrites an entry it does not use:** the entry of a pack that is not loaded, or that
only read its data, goes out byte for byte on every save, and so does an entry whose bytes the runtime cannot
decode, until that pack stores something. A zero-length entry is valid (an empty store; the engine never
writes one: a pack whose store becomes empty is left out). Compaction copies it verbatim (below), malformed or
not. Not in the state digest. **Not exported to `.eden`** (lossy, like the palette's names). A build up to 0.5
keeps it live through its own saves but drops it if it compacts; a build with K.6-5a but not K.6-5 keeps it
through compaction too.

### PLACES (8 + count × 72 bytes, BLD.8)

The spots a player named on the map (`docs/ui.md` "The map"). Written by the engine's save only when one was added, renamed or
deleted, so a world that never had one has no record; deleting the last one writes count 0. Never written by conversion, and not
exported to `.eden`. Stored with the store's codec, `band_mask`/`x`/`z` 0, `aux` the decoded length.

| offset | type | field |
|---|---|---|
| 0 | u32 | version, 1 |
| 4 | u32 | count, 0–64 |
| 8 | count × 72 B | places, in the order they are listed |

One place:

| offset | type | field |
|---|---|---|
| 0 | f32 × 3 | x, y, z of the player's feet, y up: x and z in [0, 524288), y in [−1024, 1024] |
| 12 | f32 | yaw in degrees, [−360, 360] |
| 16 | f32 | pitch in degrees, [−90, 90], up is positive |
| 20 | u8 | kind: 0 = a place. Any other value is for a later build: a reader shows it as a place and keeps the value |
| 21 | `u8[3]` | 0 |
| 24 | `char[48]` | name: UTF-8, 1–47 bytes, no byte below 32 and no 127, NUL padded. Names may repeat |

The payload ends exactly after the last place. A record that breaks **any** rule is **ignored whole**: the world loads with no
places, the record stays in the file, and the next change to the places supersedes it. A record with a **higher version** is
ignored too, but the engine then changes no place in that world, so a newer build's are never overwritten. `putRecord` refuses a
broken record and `verify` names the first broken rule (`… (the game ignores this PLACES)`); `dump` lists the places. Compaction
copies it verbatim, in the reserved types' pass. Not in the state digest.

### SMALL_BLOCKS (keyed, MB.1)

A column's **small-block hosts**: voxels holding ½ or ¼ blocks (2³ or 4³ cells, one size per voxel). A host is
a voxel whose type byte is **80** (`TYPE_CUSTOM`, a block no Eden world has been seen to use) and whose paint byte is 0, in a file with `flags` bit 1; its
cells are this record's entry at the same position. Keyed by `(x, z)` in the record header, exactly like
`COLUMN` (the only other keyed type): `band_mask` 0, `aux` the decoded length. Codec: the engine stores a
payload of up to 64 bytes with codec 0 and a larger one with the store's codec (zstd); a reader takes any.
Payload, little-endian:

| offset | type | field |
|---|---|---|
| 0 | u16 | version, 1 |
| 2 | u16 | count, 0–4,096 |
| 4 | per entry | `u16 pos` (`lx << 12 \| lz << 8 \| y`: lx, lz 0–15 within the column, y 0–255 absolute), `u8 n` (2 or 4), `u8 flags` (0), *n*³ cell types, *n*³ cell paints (0–54); cell index `(cx·n + cz)·n + cy` (y fastest, like a column's `CC`) |

An entry is 20 bytes for a ½ host and 132 for a ¼ host. **Rules** (a record that breaks one *does not decode*,
and the reader falls back as for any record): version 1; count ≤ 4,096; entries strictly ascending by `pos`;
`y` < `bands` × 16; `n` 2 or 4; `flags` 0; at most **256 entries per 16³ chunk** (`y / 16`, the mesher's vertex
budget); the payload ends exactly after the last entry. **count 0** means "this column has no hosts now": it
reads the same as no record, is not in the state digest, and compaction drops it.

**Cells** (`verify` only; the reader is lenient): each type is 0 (air), a byte ≥ 128 (a palette id, whose meaning
only the pack knows), or a stock plain cube or grass: 1–8, 10–19, 21, 56–58, 74, 112–126 (not TNT, fireworks,
block TNT, vines, algae, objects, the lamp, ramps, sides, liquids or 80); paint ≤ 54; at least one cell is not
air. A **non-canonical** host is a warning: every cell the same (that is a full block), or a ¼ host whose
cells fall in uniform 2×2×2 groups (storable as ½).

**Writing.** `flags` bit 1 comes first (the small-blocks flag compaction, `compact(…, setSmallFlag)`,
`emod.py compact --set-small-flag`); `EdenWorldStore::putSmallBlocks` refuses a file without it and a record
that breaks a rule. A batch that writes `COLUMN (x, z)` whose hosts changed, or that had a live
`SMALL_BLOCKS (x, z)`, also writes `SMALL_BLOCKS (x, z)` before its `COMMIT`, so a column's 80s and their
cells are atomic; when a column's last host goes, the writer writes a count-0 record.

**Reading.** In a file without bit 1 a type-16 record is ignored (no conforming writer makes one; `verify`
reports it and compaction drops it). With bit 1 the latest applied version of a key wins; one that does not
decode or breaks a rule falls back to the newest earlier applied version, or to none: damage either way. A
type-80 voxel with no entry, or an entry whose voxel is not type 80 paint 0, is a `verify` error; a reader
must survive both. The record is not exported to `.eden`.

*Engine policy:* `EdenWorldStore::acceptSmallFlag` gates bit 1 like `acceptPaletteFlag` gates bit 0. It is
**on** in the game since MB.2, which loads and saves hosts (save-load.md "`.emod` worlds");
`--emod-selftest` turns it off for its old-reader case. Every reader before MB.1 refuses bit 1 too, which is the point: a 0.6 compaction
would keep only the newest type-16 record of the whole file (the reserved-type rule) and leave every other
column's hosts as solid, invisible voxels.

## Batches and commits — writing

A **batch** is one save: records that share one `seq`, followed by a `COMMIT` carrying that `seq`.
- The first batch has seq 1, and each later batch has seq = previous + 1.
- **Every record of the batch is written before its COMMIT**, the whole batch is flushed, and then
  the file is `fsync`ed (`FlushFileBuffers` on Windows).
  **On Apple, plain `fsync` does not order writes through the drive's cache** (`fsync(2)`): an app kill
  is safe (the page cache survives), a power loss or panic can tear an earlier batch, which the reader
  then treats as damage. `F_BARRIERFSYNC` would give the ordering this rule assumes; it is not used yet
  (QA.17 left it for an Air 2 `--save-bench` measurement, ROADMAP Stage T). Damage is shown to the player
  once per load (QA.17), never repaired silently.
- **The next batch starts only after that `fsync` returns.** Only the last batch in a file can
  therefore be torn by a crash or power loss; the reading rules below rely on it.

Before appending, a writer truncates the file to the reader's **truncation point** (below), which
drops any uncommitted or torn tail. A writer **never truncates below the end of an applied commit**.
A world's first batch contains at least `WORLD_HEADER`, `CREATURES` and `SUMMARY`.

**Compaction** writes a new file with the same `bands`, and the old `created_unix`, containing one
batch (seq 1) of the live records, then `fsync`s and renames over the old one. Ords are kept as
they are, so they may be sparse.
- `EdenWorldStore` writes them in conversion's order (`WORLD_HEADER`, `CREATURES`, a non-empty
  `SIGN_TRAILER`, `PROVENANCE`, then H.4's `GENERATOR`, DN.2's `SKY_CLOCK`, AT.1b's `WEATHER`, `COLUMN`s by (ord, x, z),
  MB.1's `SMALL_BLOCKS`, K.1-2's `BLOCK_PALETTE`, `SUMMARY`, `COMMIT`). A stray `BLOCK_PALETTE` in an unflagged file is
  dropped, and so is every `SMALL_BLOCKS` in a file without bit 1.
- **`SMALL_BLOCKS` follow the columns** (MB.1): each live column's live record, in the columns' (ord, x, z) order,
  except a count-0 one; a record whose key has no live `COLUMN` is dropped. zstd is copied verbatim after it
  decodes and obeys the rules; anything else is re-encoded by the writer's rule (codec 0 up to 64 bytes, else
  zstd-3). The file header keeps bit 1, or sets it for the small-blocks flag compaction. The fixture pack's
  `smallflag` line (that compaction of the palette fixture) and `f256-small.emod` (`read` + `compact`: hosts over
  two batches, a superseded record, a count-0 record, palette bytes 128 and 200 in cells, a column that holds only
  hosts) prove the engine and `emod.py` agree byte for byte. A compaction that kept only the newest type-16 record
  (the reserved-type rule) loses every other column's hosts: `--emod-mutate=smallnewest` puts that back and must fail.
- **`MOD_DATA` and the reserved types are kept** (K.6-5a, K.6-5): right after `WEATHER` and before the
  `COLUMN`s, the newest `MOD_DATA` (type 13), `LIGHTING` (14, LM.2) and then the newest record of each type 15 and 17–255 (17 is `PLACES`), in ascending
  type order, **verbatim**: its codec, `band_mask`, `x`, `z`,
  `aux` and stored payload bytes are copied as they are (after the payload decodes; one that does not is
  damage, as for any live record), and only `seq` and the CRC are new. So a world a newer build saved
  (a type this build does not know, such as a mod's saved data) keeps that build's newest records through
  this build's compaction. Older versions of such a record are dropped, as for every singleton. Builds up
  to 0.5 dropped all reserved types (and `emod.py` before K.6-5a did too); the fixture pack's `compact`
  line (`f64-reserved.emod`: type 200 superseded once with header fields set, 15 raw, 255 zlib, and a two-pack
  zstd `MOD_DATA`; and `f64-places.emod`, the same with a superseded `PLACES`) proves the
  engine and `emod.py compact` agree byte for byte. The palette comes after the columns so the flag compaction
  learns the latent bytes ≥ 128 in the same decode pass. The file header keeps `flags`, or sets bit 0
  for the flag compaction (above). `emod.py compact` is the byte-for-byte reference (K.1-2's
  `flagcompact` lines in the fixture pack).
  zstd payloads are copied verbatim after they decode, anything else is re-encoded at zstd-3. So
  compacting a fresh conversion reproduces it byte for byte (an S.3 gate).
- Compaction is refused while the session's *damaged* flag is set.
- Every batch `EdenWorldStore` writes carries a `SUMMARY`, whether or not it has a `COLUMN`.
- A new world is created as `<path>.creating` (file header only) and renamed to `<path>` after its
  first batch is durable, so no file without a commit is ever listed under the world's name.
  **That rename never replaces** (FX-3): `create()` refuses a `<path>` that exists, and the first commit
  renames with no-replace semantics (`MoveFileExW` without `REPLACE_EXISTING`, `renamex_np(RENAME_EXCL)`,
  `renameat2(RENAME_NOREPLACE)` or link + unlink), so a caller that failed to see an existing world gets an
  error instead of destroying it. `--emod-selftest`'s create-over section; `--emod-mutate=createover` fails it.
- **A failed first rename keeps the store open** (FX-9; a Windows virus scanner or indexer holding the target is the
  usual cause): the batch is already durable in `<path>.creating`, so `commitBatch` reopens it `r+b`, stays in the
  creating state and returns false; every later commit appends to it and retries the rename (only the first commit
  must carry WORLD_HEADER and CREATURES). A session that ends first leaves a `.creating` with a commit, which
  `FileManager::cleanConversionTemps` adopts at the world list (below). `--emod-selftest`'s rename-retry section;
  `--emod-mutate=norenameretry` (the old behaviour: the store closes and every later save fails) fails it.

## Reading (normative)

1. **File header.** Validate it as above, or refuse the file.
2. **Scan.** From offset 64, *frame* a record at `p`. Framing succeeds when:
   - the tag matches;
   - `payload_len` ≤ 16 MiB;
   - the record plus its padding lies within the file;
   - the CRC matches.

   On success, continue at the record's end. On failure, `[p, q)` is a **damaged span**, where `q`
   is the next 8-aligned offset at which a record frames, or EOF.

   **Resync budget** (QA.13, 2026-11-12). Finding `q` is bounded, so that opening a file costs time
   linear in its size. Each open has a budget of **4 × file size + 64 MiB**. The candidates are the
   8-aligned offsets from `p` + 8, in order. A candidate that passes the first three framing checks
   is charged **32 + `payload_len`** bytes *before* its CRC is computed (in every mode, including
   readers that skip the CRC); framing at `p` itself is never charged. The first candidate whose
   charge exceeds what is left of the budget is not tried: the scan ends, `[p, EOF)` is one damaged
   span, and this is **damage** (records after that point are not read, so the flag keeps compaction
   from destroying them). A file reaches this only when it is already damaged far beyond what a crash
   or bad sector produces: without the rule, a 1 MiB file made of tags that each claim the rest of
   the file took 7.9 s to open, and the time grew with the square of the size. `EdenWorldStore::scan`
   and `emod.py` `Store._scan` implement it identically (`--emod-selftest` "resync budget",
   `emod.py selftest`).
3. **Commits.** The *valid commits* C₁…Cₘ are the framed records that are COMMITs. Let Rₖ be the
   byte range from the end of Cₖ₋₁ (or offset 64) to the start of Cₖ, and Sₖ its seq.
   - **Batch(Cₖ)** = the framed records in Rₖ whose seq = Sₖ.
   - **Orphans** = the other framed records in Rₖ. They belong to a batch whose commit was destroyed.
   - **Batch check:**
     - |Batch| = count;
     - crc_of_crcs matches;
     - `prev_commit` = offset of Cₖ₋₁ (0 for k = 1), or lies inside Rₖ. The second case means the
       commit it names was destroyed (its batch shows up as orphans or damaged spans); that is
       reported as damage.
4. **Apply** in file order. The latest applied record of a key wins.
   - Orphans with seq < Sₖ are applied, and are **damage**.
   - If the batch check passes, Batch(Cₖ) is applied. Damaged spans or orphans in Rₖ are
     **damage**, and so is a seq that is not Sₖ₋₁ + 1.
   - If it fails and k < m, Batch(Cₖ)'s records are still applied. Each of them passed its own CRC,
     and fsync ordering means this batch was complete before Cₖ₊₁ was written, so a failure here is
     media damage, not a tear. This is **damage**.
   - If it fails and k = m, the last batch is **torn**: it is discarded, so the world is the state
     at Cₘ₋₁ (plus any earlier orphans).
5. **Tail.** Bytes after Cₘ are an uncommitted tail: a save that never reached its commit. They are
   ignored.
6. **Truncation point** (for writers):
   - the end of Cₘ if its batch was applied;
   - if Cₘ's batch was torn, the end of the last applied orphan in Rₘ, or else the end of Cₘ₋₁
     (offset 64 if there is none).
7. **No valid commit** means the file holds no world, and the reader must refuse it.

**Damage** sets a per-session *damaged* flag. It **blocks compaction**, so the bad bytes are never
the only copy destroyed, and should offer export. A torn last batch or a tail is a normal crash
outcome and is not damage.

**Decoding a live record** can still fail: a zstd checksum, a wrong decoded length, or a framing
error inside the payload. It also fails, **before any buffer is sized**, when the decoded length the
record declares (a COLUMN's popcount(band_mask) × 8,192, else `aux`) is over its type's ceiling
(QA.4, 2026-11-11): COLUMN 131,072; WORLD_HEADER 192; CREATURES 24,000 (400 × 60); SIGN_TRAILER 1 MiB;
SUMMARY 16; COMMIT 24; GENERATOR 28; BLOCK_PALETTE 8,712 (8 + 128 × 68); SKY_CLOCK 16; WEATHER 32; LIGHTING 8;
MOD_DATA 1 MiB; SMALL_BLOCKS 540,676 (4 + 4,096 × 132); PLACES 4,616 (8 + 64 × 72); PROVENANCE, INDEX and every reserved type 16 MiB. These are the writer's own limits, so no conforming
file is affected; without them a 36 KB file could make a reader allocate 1 GiB. (A new record type
adds its row here, in `record_decoded_max()` (`Classes/EdenWorldStore.h`) and in `emod.py`'s `DECODED_MAX`.) When it does, the reader uses the newest **earlier applied** version of
the same key, which is still in the file until compaction. For a column with no earlier version, it
loads air **without marking the column modified**. It never substitutes the default map or the
generator, because the next save would then overwrite a player's build. Either case is damage.

### Invariants of a live state (`emod.py verify` checks all of them)

- `WORLD_HEADER` and `CREATURES` exist and decode. `WORLD_HEADER` is 192 bytes, its version is 1–6
  (5/6 only with 16 bands), and it uses codec 0.
- `CREATURES` is 0–400 × 60 bytes, and `SIGN_TRAILER` is a multiple of 16 up to 1 MiB.
- `flags` bit 0 ⇔ a live `BLOCK_PALETTE`, which obeys its rules (including the superset rule across
  versions).
- `SMALL_BLOCKS` (MB.1): **S1** none in a file without bit 1. With bit 1, each live record: **S3** decodes and obeys
  its rules, `band_mask` 0; **S2** one with hosts has a live `COLUMN`; **S4** each entry's voxel is type 80
  paint 0, and every type-80 voxel of a live column has an entry; **S5** its cells are legal (a non-canonical
  host is a warning).
- If there are columns, a `SUMMARY` exists and is exact.
- Every live column:
  - has an addressable key and no band bits ≥ `bands`;
  - has a distinct ord;
  - decodes to popcount × 8,192 bytes;
  - has codec 0 and no payload when its mask is 0.

## Conversion from `.eden`

**Upgrading to 256z (S.5e, 2026-10-10) — policy, not format.** The engine's converter can promote a
64z source: `EdenEmodConverter::Options::upgradeTo256z`, which the game sets from Settings' "Upgrade
64z worlds to 256z when converting" (default on) or the convert prompt's per-world answer. Then the
file header says `bands` 16; each `COLUMN` payload and `band_mask` are exactly a 64z conversion's (the
twelve bands above are absent, i.e. air); `WORLD_HEADER` is the source's with `version` < 5 set to 5
(a v3 header first gets the loader's v3 → v4 fields: `goldencubes` 10, sky colours 14);
`CREATURES` is the source's slots followed by empty ones (`type` −1, every other byte 0) to 400;
`PROVENANCE` describes the source and adds flag 256. Nothing else differs, and the rules below are
unchanged. `emod.py` never upgrades, so its byte-identical gates are untouched; with the option off
the engine's output is still `emod.py`'s byte for byte.

A conversion reads the source **exactly as the engine did** (the deleted `FileManager::readDirectory` and
`deriveColumnSpans`, now `EdenWorldStore`'s directory probe):
- **Height (S.3b):** never from `version` alone. Version 5/6 → 16 bands; otherwise the stride whose
  creature gap (`directory_offset − (highest live offset + stride)`) is 0 or a whole number of 60-B
  slots ≤ 24,000, 131,072 tried first; else the minimum distinct-offset gap (≥ 131,072 → 16); else 4.
  Normative copy: [eden-file-format.md](eden-file-format.md) *Height detection*. A streaming converter
  cannot know the stride before EOF, so it spills on a fixed 131,072 B grid and cuts columns at the
  detected stride afterwards (64z columns therefore always take the rebuild path; the output bytes
  are the same either way).
- **Directory:** read to EOF. The last row wins for a duplicate key. Rows failing the
  `twoToOne` gate are dropped, except a contiguous run at the very end, which is the sign trailer
  (kept verbatim, ≤ 1 MiB).
- **Creature slots:** `(directory_offset − (highest offset + stride)) / 60` when that is a whole
  number from 0 to 400, else the height's default (200, or 400 for 256z).
- **Column spans:** each span runs to the next-higher offset, capped at the stride. A short span
  reads as zero-filled.

It writes one batch, seq 1, in this order:
1. `WORLD_HEADER`;
2. `CREATURES`;
3. `SIGN_TRAILER`, if there is one;
4. `PROVENANCE`;
5. one `COLUMN` per live directory key, in file-offset order, with ord = rank;
6. `BLOCK_PALETTE`, if the trailer carries a clean `BPL1` (below);
7. `SUMMARY`;
8. `COMMIT`.

**`BPL1` (K.1-4, 2026-10-31).** When the sign trailer has exactly one well-formed `BPL1` section
([eden-file-format.md](eden-file-format.md) "BPL1") whose record bytes obey every `BLOCK_PALETTE` rule and
name no `emod:unknown_*` but their own id's (`emod:unknown_<that id>`), the file header gets `flags` bit 0
and step 6 writes a `BLOCK_PALETTE`: those entries, plus `emod:unknown_<id>` (fallback 2, paint 0) for
every type byte ≥ 128 in a live column that has no entry (D13, as the flag compaction does; the decision
to flag does not depend on the columns, so a streaming converter writes the file header first). Any other
`BPL1` (malformed, two of them, entries that break a rule) is ignored: no record, no flag, and the bytes
≥ 128 draw as placeholders until the first allocation's flag compaction reserves them. The section stays
in `SIGN_TRAILER` verbatim; the loader never reads it (the record is the palette), and export rebuilds it
from the record. `EdenWorldStore.cpp` `trailer_find_palette` / `converted_palette` and `emod.py`'s
functions of the same names are the two implementations; the fixture pack's `f256-bpl1*` / `f64-bpl1-latent`
lines hold them to the same bytes (256z = the streaming converter's copy path, 64z = its rebuild path).

The output goes to `<stem>.emod.converting`. Every record is re-read and compared with the source,
then the file is `fsync`ed and renamed. The source is only ever read.

**Determinism.** Conversion is a pure function of the source bytes, the source file name and two
timestamps: `created_unix` and `PROVENANCE.source_mtime`, both of which `emod.py` takes from the
source's mtime. `emod.py convert --epoch N` sets both, for fixtures that must be byte-identical
across machines.

### Streaming conversion (forward-only)

Downloads and imports arrive as a byte stream, so the engine's converter
(`EdenEmodConverter`, and `emod.py convert --stream` as its reference) never seeks the source. Its
output must be, and is, **byte-identical** to the random-access conversion above. The method:
1. The first 192 bytes are the header, which gives `directory_offset`.
2. `[192, directory_offset)` is cut into stride-sized **slots** at `192 + k × stride`. Each slot is
   band-split and encoded exactly as a COLUMN payload would be, then appended to
   `<out>.spill`. A small per-slot index records `{spill offset, mask, codec, stored length, slot
   length, checksum of the bytes as fed}`.
3. `[directory_offset, EOF)` is the directory (and any trailer), held in RAM.
4. At EOF the directory is parsed exactly as above.
   - A live column whose offset is a slot boundary, with a full-stride span inside the region, **is**
     that slot: its spilled payload is copied.
   - Anything else is rebuilt byte-exactly from the spill and re-encoded: an off-grid offset, a short
     span, or an offset outside the region. Every slot read back is checked against the checksum of
     the bytes that were fed; without that, the read-back verification would be checking the spill
     against itself.
   - The creature block is read back the same way.
5. Then come the record order, the verification, the `fsync` and the rename of "Conversion" above,
   and the spill is deleted. A failure deletes every temp file.

Real worlds are often off-grid: 23,484 of Quarry's 30,299 columns take the rebuild path, because its
records start 24,000 B past their slot boundaries. RAM is one slot, the directory, about 40 B of
index per column and two decoded slots: Quarry streams from its `.gz` with 1.9 MB held. Disk use is
the spill (about the size of the `.emod`) plus the `.converting` file. Inputs it refuses, with no
temp file left: a 1.x header, `version > 6`, a stream that ends before `directory_offset`, a
directory region over 256 MiB, and an optional temp-bytes cap (S.5's 500 MB).

## Export to `.eden`

1. **Pre-flight, exact:**
   192 + *n* × stride + creature bytes + 16 × *n* + trailer bytes,
   where stride = `bands` × 8,192.
2. **Header:** `WORLD_HEADER` with bytes 32..39 (`directory_offset`) set to
   192 + *n* × stride + creature bytes, and bytes 92..95 (`version`) set to 5 in a 16-band world.
3. **Columns:** in ascending ord, the *i*-th at offset 192 + *i* × stride, full stride, cleared
   bands zero.
4. **Creature block:** `CREATURES`, brought to the slot count Eden assumes: 400 in a 16-band world, 200 in a
   4-band one of `version` ≥ 3; below 3, as it is. Missing slots are written empty (`type` −1, other bytes 0).
   Of slots past the count, each live one moves into the highest-numbered free slot left. Why:
   eden-file-format.md "The creature contract".
5. **Directory:** one row per live column. Rows come in `PROVENANCE`'s source row order (keys still
   live), then any other columns in ord order. Each row is `{i32 x, i32 z, u64 offset}`.
6. **Trailer:** `SIGN_TRAILER`; for a flagged world (K.1-4) with its `BPL1` section set to the live
   `BLOCK_PALETTE` (`BPL1 | 12 + 68n | w3`, `BPL1`, the record): in the first `BPL1`'s slot keeping its
   `w3`, else appended after the last section. The trailer's zero tail is kept when the sections' total
   size is unchanged and re-padded to a whole row otherwise, so a world converted from a `BPL1` source and
   not given a new id exports byte-identical to it. A flagged world whose palette does not decode, or
   whose trailer cannot be walked, is refused.
7. **Generator (H.4):** when the world has a `GENERATOR`, the header's bytes 152..187 are its 36-byte
   `EMG1` mirror (eden-file-format.md, "Header"), except for a 256z → 64z export of a world whose scale
   is not 1× (that terrain cannot continue at 64z, so the cut world takes the legacy fallback).

8. **Small blocks (MB.2):** every type byte 80 in an output column is written as type 0 with paint 0, on
   every target and option, uploads included, and nothing else changes (no `SMALL_BLOCKS` data reaches a
   `.eden`, and there is no Emod trailer section for it). This runs first, before the palette and 112–127
   rules, and covers a stray 80 in an unflagged world too. `emod.py export` does the same byte for byte.

The output goes to `<name>.eden.exporting`, is `fsync`ed and renamed. **When `PROVENANCE.flags` = 0,
the source's version and creature block already have the shape of steps 2 and 4, and the world has not been
saved since conversion, the export is byte-identical to the source.** Otherwise it is *logically* identical: the
same header apart from `directory_offset` and `version`, the same creatures, the same trailer, and the same
engine view of every column.

### Files beside a world (K.0w, 2026-10-31) — not part of the container

An `.emod` is one file; the port keeps it in a folder with Emod-only sidecars: `Worlds/<id>/world.emod`,
`photo.png` (the list thumbnail), `original.<ext>` (the `.eden` it was converted from, if kept), `signs/cmd.eden.dat`
(2026-game command-block trailer, `.adopted` once absorbed) `map.cache` (the map's pictures, safe to delete) and a reserved `world.json`. The folder name is the id
and nothing inside the `.emod` records it, so the format, header and records are unchanged and the file can be
moved out and opened alone. Rules and crash safety: `save-load.md` "World folders".

Another Eden build may use the same folder layout and add files Emod never writes. Emod keeps them all:
- `original-older.<ext>` (a second source kept when the first was older) and `original.eden.pending` (a plain
  source waiting for compression) are source files like `original.<ext>`. The list row's "(+X MB original kept)"
  sums all of them and deleting the original removes all of them.
- A world folder holding **`.adopt`** is mid-move: the list skips it until that file
  is gone.
- `Worlds/.mp/world.emod` (a multiplayer scratch world) and `Caches/` are not
  worlds: an id never starts with `.`, so neither is listed, and Emod never reads or deletes them.
- Any other file in a folder is left alone (`save-load.md` "Other files in a world's folder are kept").

**Sign caps.** A trailer over what a reader holds is never cut: Emod keeps every sign it parses, writes an
untouched trailer back byte for byte, though Eden keeps only 2,048 signs
([eden-file-format.md](eden-file-format.md) "Over-cap rule"). What is shared is cut to that cap: an upload and a
NewFormat256z export write the 2,048 signs nearest the home position (horizontally, in their file order) and the
report counts the rest (`signsCut`); an own-format file keeps every sign and `summary()` says Eden
will not. The source world is never changed.

### Target formats (S.5b, 2026-10-10) — not part of the container

The rules above are the **own-format** export. The engine's exporter (`Classes/EdenWorldExport.cpp`)
adds three targets for other readers; they are policy, so `emod.py` does not implement them, and
none of them changes what an `.emod` holds:

| Target | Height | `version` | Creature block | Ids 112–127 | Bytes 128–255 (K.1-4) | Sign trailer | Byte 80 (MB.2) |
|---|---|---|---|---|---|---|---|
| own format | the source's | 5 at 256z, else the source's | 400 slots at 256z; 200 at 64z (`version` < 3: the source's) | kept | kept, palette as `BPL1` | kept, or pruned | → air |
| Legacy64z | 64 (bands 0–3; `convertWorldTo64`'s cut: lost type bytes counted, doors/portals orphaned at y = 63 cleared) | 4 if the source is 256z, else the source's | 200 slots; y ≥ 64 dropped, survivors relocated | → stone (2), painted the nearest swatch (D.2b) | → fallback | dropped | → air |
| NewDawn256z | 256 (64z padded with air) | 5 | 400 slots, padding type −1 | → painted stone | → fallback | dropped | → air |
| NewFormat256z | 256 | 5 | 400 slots | kept | → fallback, no `BPL1` | kept, or pruned (no `BPL1`) | → air |

**Small blocks (MB.2).** `ExportReport::smallBlocks` is the number of entries in the source's live
`SMALL_BLOCKS` records, counted without decoding a column (a stray 80 in an unflagged world becomes air
uncounted); `summary()` then adds "N small blocks won't be included: Eden can't show them.", `json()` carries
`"smallBlocks":N`, and the export is `lossy()`. Share shows that sentence in the confirm dialog before an upload
or `.eden` export starts; *World copy (.emod)* keeps the hosts and warns instead ("Emod builds before 0.7 can't
open this world."). *Convert to 64z* refuses a world with live hosts ("Remove the small blocks first, or keep
the world 256z.") before writing anything, because its scratch `.eden` would turn them to air. Gate:
`--smallblocks-selftest` (export of the fixture `f256-small.emod` byte-identical to the same world with its
hosts cleared, for every target, both signs policies, the fallbacks and both upload bodies) and `emod.py
selftest`; legs `--export-mutate=keep80`, `--emod-mutate=dropsmall`.

**Bytes 128–255 (K.1-4).** *Fallback* = the palette entry's `fallback_type`, and its `fallback_paint`
when non-zero (0 keeps the voxel's own paint: a red-painted mod block stays red); a byte with no entry →
stone (2), paint kept. The palette is the live `BLOCK_PALETTE` of a flagged `.emod`, or a `.eden` source's
`BPL1`; an unflagged `.emod` has none, so its stray bytes ≥ 128 all become stone. The substitution runs
before the 112–127 rule, so a fallback in 112–127 still reaches a pre-2026 target as painted stone.
`ExportOptions::paletteFallbacks` gives the own format the fallbacks too (**every upload**, D9: Get Worlds
serves the stock game), and `keepPalette` gives any target the raw bytes plus a `BPL1` (*Convert to 64z*,
whose Legacy64z scratch file then carries a `BPL1`-only trailer back through the converter). The report
counts replaced bytes per name (`paletteBlocks` in `json()`, an unassigned id as `#<id>`; the three most
used names in `summary()`) whenever the pre-flight scans: always for Legacy64z / NewDawn256z, and for
NewFormat256z / an upload only when the source has a palette.

`pos.y` / `home.y` are clamped on a 256→64 cut. **Pruning** keeps a trailer record (sign or command
block) only when its column `(floor(x/16), floor(y/16))` is in the world. Pruning and the sign cap rebuild the
trailer only when something is actually dropped, so any other export carries the original bytes. The pre-flight
(`begin()`) scans columns only for Legacy64z / NewDawn (the cut and the substitution need it), or a
source with a block palette going to a fallback target (K.1-4), and
reports the exact output size and every loss — blocks above 63, ids replaced, signs and command
blocks dropped or pruned, creatures dropped — as JSON (`ExportReport::json()`) and as one sentence
for a dialog (`summary()`). D.2b (done): 112–127 → stone painted the colorTable swatch nearest each id's placeholder colour (`kNewBlockPaint` in `EdenWorldExport.cpp`).

**Known gap (found by S.4's damage test):** a COLUMN whose *frame* CRC fails is a damaged span, so
its key is unknowable and the column reads as never saved — the engine then fills it from the default
map or the generator, which the rule above forbids only for records that frame and then fail to
decode. Its bytes are not lost (damage blocks compaction), but nothing yet recovers them. A future
reader could report the header's `x`, `z` as *suspect* keys when the record header parses; not
specified.

## Verified (S.5 / S.5b, 2026-10-10) — export
- The pre-flight size equals the written size on every export (all targets, keep and prune, `.eden` and
  `.emod` sources, native and wasm).
- alpinecraft (v2 256z, 250 signs) → each of the four targets × keep/prune: the outputs from the `.eden` and
  from the `.emod` are identical. Own format is the source apart from its version, 5 for 2. Legacy64z equals
  `convertWorldTo64`'s output except the 1,675 ids 112–127 now stone, and the report's counters match
  that function's (229,854 blocks discarded / 138 columns / 0 doors / 3 creatures). NewDawn has no id > 111
  and no trailer. Prune keeps 158 of 250 signs, all in-region, and the trailer parses. `emod.py`
  converts and verifies every output.
- BlockmapWIP 64z → NewDawn256z → Legacy64z is byte-identical to the source.
- W256 (Diane, 266 MB `.eden`) from its 1 MB `.emod` as a streamed `.eden.gz` (measured in the retired wasm build): 1.13 MB live
  allocation peak, and the inflated output is the original's SHA-256.
- Full record: `WORKING/s5-results-2026-10-10.md`.

## Verified (S.4, 2026-10-09) — the engine
- `--headless --stage1` new world as `.emod` (values before B.5b-1a re-recorded them): `geom c26fa4fd2a5b2660 / full 49b71a4e16afb125` (64z) and
  `b19d3e33a8717c60` (256z), identical to `.eden`. Today's pins are in `.github/scripts/check-stage1.py`.
- Real worlds, the same checksum loaded from the `.eden`, from the engine's own conversion, and from
  the `.emod` reloaded: Diane (256z v5), alpinecraft (v2 256z + signs), CanvasXEN0, BlockmapWIP.
  The engine's conversion is byte-identical to `emod.py convert` (alpinecraft, Diane).
- alpinecraft's 40,032-byte sign trailer survives an `.emod` edit at y = 200 + save + reload, byte
  for byte (checked through `emod.py export`).
- A COLUMN that frames but does not decode loads as air and is not rewritten by the next save.

## Verified (S.3, 2026-10-09)

Results: `WORKING/archive/s3-results-2026-10-09.md`. `eden_native --emod-selftest` (every native target, CI)
runs the gates over the checked-in pack
`port/tools/fixtures/emod/`, which `emod.py fixtures-pack` writes:
- every S.1 fixture is stream-converted to emod.py's exact bytes (SHA-256), and emod.py's
  two-batch, zlib and raw files read back to emod.py's state;
- crash injection at every byte of a batch, killed prefix and zero-filled: always the old or the new
  commit, never a mix;
- the corrupt gate: 29/29 cases reported; with the CRC check off it fails, 10 + 1, the same as emod.py;
- seven real worlds, Quarry's `.gz` included, are byte-identical to `emod.py convert`.

## Verified (S.1, 2026-10-09)

Results: `WORKING/archive/s1-results-2026-10-09.md`.
- **Round trip:** `.eden → .emod → .eden` is byte-identical on W64, the 14 MB W64 cut, W256 (Diane),
  SN City and the two sibling-editor v5 specimens. Quarry is logically identical; its one short
  span is reported.
- **Determinism:** two conversions are byte-identical.
- **Corrupt gate:** `emod.py --corrupt-gate` flips one byte in the header and the payload of every
  record type written (first and last occurrence), flips two bytes of the file header, and
  truncates mid-record in both batches. All 29 cases are reported, with no mixed state. With
  `--no-crc` the same gate **fails** (10 cases undetected, 1 mixed state).
- **Fixtures:** `emod.py fixtures` writes synthetic `.eden` files covering:
  - a paint-only band;
  - an all-air column;
  - a 0-slot creature block, in a 256z v6 and v2 world (they round-trip logically, not byte for byte: they come
    back as version 5 with 400 empty slots) and in a 64z v2 one (byte for byte);
  - a sign trailer;
  - a short span;
  - a dead record, a duplicate key and an interior bad row;
  - both heights.

  `emod.py selftest` round-trips them under zstd, zlib and none, then runs the gate.

## Verified (K.1-2, 2026-10-31) — the block palette
Mac (`TESTERS/k12/`): `emod.py selftest` PASSED (new palette section: every rule's negative case, the D13
clash refusal, idempotent compaction; the corrupt gate's base now carries the flag and a two-version
palette: 34/34 reported). `--emod-selftest` 236/236 against the regenerated pack, whose 12 old lines and
files are byte-identical; its four new lines (`f64-highbytes.emod`: unflagged with latent bytes 131/250;
`f256-palette.2batch.emod`: a palette growing over two batches, byte 200 unassigned) prove the engine's
flag compaction is `emod.py compact --set-palette-flag` byte for byte. Crash injection: the flag
compaction killed at every one of its 9,240 bytes leaves the old world byte for byte and the retry
writes the uncrashed file; the first palette batch killed at 1,200 points × prefix/zero-fill is always
the old or the new commit, always flagged with a record. Old reader: the shipped Beta 0.3 build
(`77ca3e4`) and this build's game (acceptPaletteFlag off) both refuse a flagged world, list it as
absent and leave it byte-identical. Stage1 pins unchanged.

## Verified (K.1-4, 2026-10-31) — interchange
Mac (`TESTERS/k14/`): `emod.py selftest` PASSED (the `f256-bpl1` round trip `.eden` → `.emod` → `.eden` is
byte-identical; `BPL1` put/find/remove; a flagged world's export converts back flagged with the same palette).
The pack gained 7 lines (3 `convert` of `BPL1` sources, 4 `export`), its 15 old lines and 14 old files are
byte-identical; `--emod-selftest` 273/273: the engine converter and the engine's own-format export are
`emod.py`'s byte for byte on all of them, and the interchange section checks every target's bytes and
report, `BPL1` written/dropped, `keepPalette`, `paletteFallbacks` winning, and the upload body (no byte
≥ 128). `--registry-selftest` (64 and 256 high): a game world's own export carries its record as `BPL1`,
NewFormat256z writes fallbacks, Convert to 64z keeps the flag and the palette byte for byte. Both also
clean under ASan + UBSan (`build-san`). Stage1 pins, convert64, browser (upload), round-trip, props,
trailer, newblocks, folders, display unchanged.

### Q.1a notes (2026-10-21)
- **F12 (X.12 note):** header-only opens now also cover the world-name read, the height probe and the provenance pairing check; only `loadEmodWorld` full-CRCs.

## Verified (K.6-5a, 2026-11-15) — compaction keeps reserved types
Mac (`TESTERS/k65a/`): `emod.py selftest` PASSED (new reserved section: the newest type 200 (zlib, header
fields set) and 13 survive compaction verbatim, after the singletons and before the columns, the older 200 is
dropped, state unchanged, idempotent). The regenerated pack's 24 old lines and 16 old files are byte-identical;
it gained `f64-reserved.emod` (`read` + `compact`). `--emod-selftest` 344/344: the engine's compaction of it is
`emod.py compact`'s byte for byte, and the new reserved section compares frames raw (type, codec, band_mask,
x, z, aux, payload) before and after. `--emod-mutate=dropunknown` (C-4 put back) fails 5 checks, the gate's
regex among them.

## Verified (K.6-5, 2026-11-15) — MOD_DATA
Mac (`TESTERS/k65/`): `emod.py selftest` PASSED (new MOD_DATA section: a good record verifies clean; 65 entries,
a 65,537-byte entry, id `Bad-Id`, ids out of order, a trailing byte and version 2 are each named by `verify` in
the engine's words and kept verbatim by `compact`). The pack's `f64-reserved.emod` now carries 14 raw (was 13)
and a two-pack `MOD_DATA`; its two lines changed, every other line and file is byte-identical.
`--emod-selftest` 364/364 (new moddata section: the same six records refused by `putRecord`, opened undamaged,
named by `verify`, compacted verbatim; a good one round trips, is compressed, is not in the digest and
compacts after `WEATHER`, before type 14 and the columns). `--emod-mutate=dropunknown` still fails, MOD_DATA's
compaction legs among them.
