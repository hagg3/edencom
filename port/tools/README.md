# port/tools

Gates run in CI; manual tools are run by hand; generators write a checked-in file.
Finished one-off scripts (`bool-modernise`, `sm2-spelling`, `atlas-d2t`, `atlas-h14`,
`eden-format-measure`) live in `archive/tools/` in the private repo.

| Tool | Purpose | Kind |
|---|---|---|
| `gl-call-gate.py` | no engine file calls GL directly | CI |
| `ui-string-gate.py` | UI string rules | CI |
| `objc-surface.py` | fails on a `.mm`/`.m` outside the three Apple walls or ObjC in a `.cpp`/`.h` | CI |
| `pod2edm.py --check` | the shipped `.edm` models are the `.pod` art's conversion | CI |
| `mp-replay.py` | multiplayer protocol replay | CI |
| `http-gate.py` | serves `--http-selftest`'s routes on loopback and runs the command given, `{url}` replaced; `--adb` forwards the port to a phone or emulator | CI |
| `eden-convert.js`, `eden-convert-test.js`, `convert64-crosscheck.js` | `.eden` converter and cross-check | CI |
| `folders-crash-gate.sh`, `live-cmds-gate.sh`, `hostile-world-gate.sh` | crash/command/hostile-world kill-point gates | CI |
| `emod.py` | `.emod` reference reader/writer, `bake-default`, `bake-horizon`, fixtures | CI + generator |
| `dead-exports.py` (+ `dead-exports-allow.txt`) | dead-export check | gate |
| `engine-sources.txt` | the engine source list CMake compiles | data |
| `console-reference.py` | regenerates/`--check`s `docs/console-reference.md` (needs `--console-dump`) | generator, manual |
| `atlas-k13.py`, `ui-icons.py`, `eden-icons.js`, `wonders-pack-art.py`, `example-pack-art.py`, `funfair-pack-art.py` | draw atlas tiles, icons, pack art (`funfair-pack-art.py SRC PACK_DIR`: the Moof Funfair example pack's tiles and its 64x64 menu icons) | generator |
| `perf-probe.sh` | `--perf-probe` at radius 4/9/16, headless and windowed, plus a markdown table of the phases | manual |
| `perf-cpu.sh` | `--perf-scenario` per play situation, paced: a timing run plus a macOS `sample` run each, ranked into `<scenario>.top.md` | manual |
| `sample-top.py` | ranks a macOS `sample` report: main-thread busy time by function (self, charged to the calling engine function, inclusive) | manual |
| `perf-tour-table.py` | tables from a `--perf-scenario=tour` or `load` log: per-segment frame percentiles (+ malloc counts) and the worst-frame list with causes | manual |
| `shot-diff.py`, `power-{leg,report,sampler}`, `folders-{stage,getworlds}-gate.sh`, `mp-live-gate.sh`, `ui-device-shots.sh` | screenshots, power, device and live-server rounds | manual |
| `vendor-lua.sh`, `vendor-zstd.sh` (+ `vendor-lua-emod.patch`) | refresh vendored libraries | manual |
| `ring-walk-gate.sh`, `ring-light-gate.sh` | B.5b-1 ring-streaming walk/light gates (`EDEN_WINDOW_RADIUS`, `CLASSIC=` from the environment) | manual |

## Notes worth knowing before you edit a tool

- **Fixtures:** `fixtures/emod/` is `--emod-selftest`'s cross-target byte gate; `fixtures/classic/` (H.4, 159 columns
  of a 2011 world) is `--classic-selftest`'s 1.x gate; `fixtures/cmds/corpus.txt` is `--console-selftest`'s
  command-block parser corpus (block vs console options); `fixtures/content/stock-dump.txt` is `--content-dump`'s
  pinned text (`.github/scripts/check-content-dump.py` holds its SHA).
- **Pack fixtures:** `fixtures/content/packs/` (corrupt packs + `expect.txt`) is `--pack-selftest`'s input; `eden_native --check-pack=DIR` is the one pack validator.
- **`fuzz/`** (K.0): five libFuzzer targets (`.emod` reader, `.eden`/`.gz`/`.zip` converter, `Json.cpp`, net framer + SNAPZ, multiplayer session + server list lines). `build.sh [outdir]` then `run.sh [seconds] [outdir]`
  (seeds come from the fixtures; a crash input lands in `native/fuzz-work/crashes`). Linux uses clang's `-fsanitize=fuzzer`; on a Mac set `FUZZER_LIB` to Homebrew LLVM's `libclang_rt.fuzzer_osx.a`.
  CI job `fuzz` runs 4 minutes a target.
- **`check-lua-stubs.py`** (K.8-8): `eden_native --lua-api-dump` must equal `docs/eden-api.lua`.
- **`emod.py`** needs `zstandard` in a venv. Pack-art scripts need Pillow; run them with `python3 -I`.
- **`pod2edm.py`** turns the creature `.pod` art into the shipped `.edm` (format: `docs/entities-and-creatures.md`).
- **Vendored Lua:** `vendor-lua.sh` copies Lua 5.4's core and the sandbox's libraries into `src/shim/vendor/lua/`, then
  applies `vendor-lua-emod.patch` (caps on the C loops a mod script sizes). The vendored `lstrlib.c`/`ltablib.c` are
  **not** upstream's: every hunk says `Emod (QA.3)`. `lua_onefile.cpp` is Emod's, compiling them as one C++ TU.
- **Rehearsing a pack on a real world:** `--live-cmds` on a *copy* of the world under `TESTERS/`, `open <display
  name>` (not the folder id), then `emod.py verify`/`export`.
