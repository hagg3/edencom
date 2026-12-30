# Prefab files (`.epfab`)

A box of blocks as a file: what the building tools' *Prefabs* list saves and places ([player-input-camera.md](player-input-camera.md) "Prefabs"),
and what the world editor VuencEdit saves and opens. The format is VuencEdit's; `Classes/Prefab` reads and writes it. Files live in
`Prefabs/` in the documents folder, beside `Worlds/`, one prefab a file, named by the file.

## Layout
Little-endian. The whole file is usually gzipped (`1f 8b` first); a bare one is read too.

| Bytes | What |
|---|---|
| 5 | `EPFAB` |
| 1 | version: 1, or 2 = with a shape |
| 4 × 4 | i32 width (world x), height (world z), depth (up), and the height its lowest layer was at |
| n | block types, n = width × height × depth, at `(up * height + z) * width + x` |
| n | paints, same order |
| 1 + ⌈width × height / 8⌉ | version 2 only: 1, then a bit per column at `z * width + x`, lowest bit first; clear = not part of the prefab. Or a single 0 = no shape. Anything else: the prefab is the whole box, and nothing after it is read |
| ... | sections: tag (4), u32 length, payload |

An unknown section is skipped, and one cut short ends the reading; the blocks before it are good. The first of a kind counts.

- **`ORGN`** (21 bytes): i32 x, z, height of the lowest corner where it was copied; u8 source and u64 id, VuencEdit's round-trip mark (Emod writes 0, 0).
- **`SMLB`**, small blocks: u32 count, then per host u32 index (as above, strictly rising), u8 n (2 or 4), n³ types, n³ paints, height fastest
  (`sh_index`). The block arrays hold air there. A damaged or cut `SMLB` refuses the file: a building with holes is worse than none.
- **`RECS`**, signs and command blocks, at most 1 MiB: a `CMB1` section, then an `SGN1` section, each `magic (4), u32 version = 1, u32 count` and its records
  (528 and 120 bytes, [eden-file-format.md](eden-file-format.md)), left out when empty. A record's x, y, z count from the box's lowest corner, z up; they run
  by y, then x, then z. If any of it is wrong all of it is left out, and the player is told: the blocks are good without it. A record on air is dropped.

Emod writes version 1, or 2 for a box with a shape (its blocks outside the shape are air), with `ORGN`, `SMLB` if there are small blocks, and `RECS` if there are signs or command blocks. Since old readers stop at `ORGN`, it comes first.

## What Emod does with a file from outside
- The sizes are checked before anything is allocated: over `Region::maxCells()` (64³ on phones and tablets with little memory, 128³ elsewhere), or with a side over 512 (`T_SIZE_MAX`, the largest loaded area), it is refused. No more
  is unpacked than those sizes and 34 MB of sections can need, so a small file can't fill the memory.
- Blocks 128 and up belong to one world's palette, so they become stone, as do small cells of a type that can't be small; the status line counts them.
  A paint over 54 comes off. An 80 without cells and half a door or portal become air.
- Saving turns a mod block into the stand-in its definition names ([content-packs.md](content-packs.md)).
- A file that can't be used stays in the list with its reason.

**Gate:** `--region-selftest` holds VuencEdit's two golden files and its `RECS` section byte for byte, read and written, and a 3 × 2 × 2 one with a shape, half and quarter blocks;
`--region-mutate=prefabaxes` must fail it.
