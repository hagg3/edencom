# Conventions & Pitfalls (Port Layer)

> Written for the web build (retired 2026-10-13) and cut to what still applies to the native targets;
> the web-only rules (headless node driving, browser GL introspection, `EM_JS` macro commas, IDBFS) are
> at tag `web-port-final` ([web-port-archive](../../docs/web-port-archive.md)).

Read [`../../docs/conventions-and-pitfalls.md`](../../docs/conventions-and-pitfalls.md)
first (the engine conventions) — the
`(x, z, y)` argument order, storage layout, singleton pattern, typos-as-API, and on-disk
struct rules all apply unchanged. They now apply to *you* as well as to the engine:
since the never-edit-`Classes/` rule was retired (2026-07-25) you can be the one violating
them. This file only adds the port's *own* traps, learned the hard way across many passes
and recorded in full in `../../WORKING/archive/PORT-STATUS-2026-08-13.md`'s "distilled hard-won knowledge"
section — this is the durable summary of that.

## Editing engine code
Permitted since 2026-07-25; three rules replaced the blanket prohibition. In short: the **format/compat freeze is still absolute**
(no renumbering block types, no regenerating `colorTable`, no reordering or resizing the
raw-memcpy'd on-disk structs, no touching `CHUNK_SIZE` or the save-format height rules —
`T_SIZE` reaches no save file since B.5b-2); **platform
differences still belong in `seam`/`shim`**, not in `Classes/`; and the untouched import is
tagged `pristine-engine`, so `git diff pristine-engine -- Classes/` always shows the
divergence. Keep engine edits in their own commits, and update the matching `../../docs/`
topic file when you change the behaviour it describes.

Two engine hazards the root doc flags that now bite directly, because you can reach them:
the mesher `rebuild2()`'s counting pass and fill pass must agree exactly or you get heap
overruns (modify both or neither), and `Terrain::update`/`World::update` step order is
load-bearing (save-before-stream, edit-before-mesh, mesh-before-upload).

## Rules specific to this port

- **Prefer the smallest lever that fits, but don't contort to avoid `Classes/`.** A seam file standing in for a
  one-line engine edit is the *worse* option: the indirection hides intent. Seam/shim remain correct for anything
  platform-shaped.
- A seam replacement owes its side effects, any `hud->` input flag is re-derived from touches every frame, and
  measure the behaviour rather than reason about it: all in the port notes (`port/CLAUDE.md`, "Fast facts" and "The one method that has mattered most").
- **Settings and keybinds** each live in exactly one C table (`kSettings[]`, `kKeybinds[]`); see [ui.md](ui.md).

## Where a root-doc rule needs a port amendment
- **Threading**: [`../../docs/execution-flow.md`](../../docs/execution-flow.md) "Threading model" is the full list.
- **On-disk structs**: still raw-memcpy'd, still must never be reordered/resized — and a world is
  now an `.emod` whose records carry them ([emod-file-format.md](../../docs/emod-file-format.md)).
