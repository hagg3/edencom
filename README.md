# Eden: Community Edition (Eden CE)
This project is a community-maintained fork of Eden: World Builder. Eden is a voxel sandbox for iPhone and iPad, created by Ari Ronen (Kingly Games) and released in 2010 on the App Store. It was the first mainstream voxel sandbox of its kind for iOS, and predated Minecraft: Pocket Edition for about a year.

**Website, downloads and docs: [hagg3.github.io/edencom](https://hagg3.github.io/edencom/)** · free and open source Eden World Builder for Mac, Windows, Linux and iPad.

For support, queries and updates, join the official Eden Discord server, which is owned by Ari Ronen and managed by community members: [Discord](https://discord.gg/rjYXwBC).

## Rationale

Despite sometimes being lumped in with the litany of 'Minecraft clones' on the App Store, Eden maintained a position in the top charts on iOS for years, and still sustains an active community today. The game's unique features set it apart from clones, including an in-game 'Shared Worlds' list allowing users to search and browse user-created worlds and upload their own. The game also features unique bouncy physics, ice slides, and touch first controls that make building straightforward on a phone or tablet.

The source code for version 2.1 (released in 2015) was made available in 2018, and it is that code that this game is forked from. The game has received closed source updates since then - namely a new texture pack and 4x greater world height limit in 2021, and the addition of multiplayer as well as new block types; signs which can be painted; command blocks; and a space exploration themed adventure mode in 2026. Whilst we welcome the new additions to the game, especially given that they constitute an attempt at further carving out a niche for the game, we felt motivated to preserve and update a version of the game that is more faithful to the classic sandbox gameplay and art style. 

Community Edition therefore implements a range of bug fixes and quality-of-life changes to the 2015 era code, as well as back-porting multiplayer and the new block types. At present, it currently contains the foundations for community add-on and modding support - i.e. a developer console. We have also made wide ranging improvements to the code, further optimizing what was already quite an efficient codebase in 2.1. 

## Platform support

As well as iOS, the code at present can be compiled and run on the following:

- **macOS, Linux and Windows** (SDL3 + OpenGL)
- **iOS / iPadOS** (unsigned builds you sideload; see Releases)
- Android support is planned.

The original 2.1 engine has been iterated on, rather than remade. The engine is plain C++ (C++20) and draws through its own small renderer; the only Objective-C left is three thin Apple platform files (networking, audio, the iOS keyboard).


## Playing

Cross-platform beta test builds are posted under [Releases](https://github.com/hagg3/edencom/releases) as unsigned `.ipa` files.

Default controls on desktop (rebindable in Settings):

| | |
|---|---|
| Move | WASD / arrow keys |
| Look | Mouse |
| Mine / build / pick block | Left / right / middle click |
| Jump / fly up | Space |
| Crouch / fly down | Ctrl |
| Sprint / walk | Shift / Alt |
| Hotbar | Mouse wheel, or 1–9 |
| Block / colour picker | Q / C |
| Fire | F |
| Fly mode | V |
| Menu | Esc |

Gamepads work too (sticks to move and look, triggers to mine and build, Start for the menu). On
iPhone and iPad you get the original touch controls.

Your worlds are saved here, and are never shared with the old Eden app's data:

- macOS: `~/Library/Application Support/Emod`
- Linux: `~/.local/share/emod/Documents` (or `$XDG_DATA_HOME/emod/Documents`)
- Windows: `%APPDATA%\Emod\Documents`

## What's different from the original

- **A new world format, `.emod`.** Saves are append-only and checksummed, so a crash mid-save can't
  corrupt a world. Old `.eden` worlds still import and export.
- **The default world ships as `Eden.emod`**, baked from the original `Eden.eden` map.
- **Extras behind settings:** adjustable render distance and a fly mode (Settings › Video › *Render distance*, Settings › Gameplay › *Allow fly*).
- The engine draws through its own renderer (`R::`) on desktop GL 3.3+ / OpenGL ES 3.0; the old ES 1.1 calls and the translator that replayed them are gone.

## Building

You need a C++20 compiler, CMake and SDL3 (plus Xcode on Apple platforms).

```
cd native
cmake -B build -DCMAKE_BUILD_TYPE=Release -DEDEN_DIAGNOSTICS=ON
cmake --build build -j8
./build/eden_native
```

On macOS, `brew install sdl3` first. On Linux you also need the usual X11/Wayland, audio and GL
dev packages, and SDL3 itself (Ubuntu only packages it from 25.04). Windows builds with MSYS2's
CLANG64 toolchain. iOS needs Xcode and a static SDL3; the minimum is iOS 15.

Don't take the exact package lists from this README: [`.github/workflows/native.yml`](.github/workflows/native.yml)
is the recipe that actually builds all four platforms on every push, and it's the one that's kept
working.

## Hacking on it

Where things live:

| Path | What's there |
|---|---|
| `Classes/`, `Lighting.cpp` | The Eden engine, now plain C++. Editable; the stock 2.1.1 source is [BarrelDevelopment/EdenWorldBuilder](https://github.com/BarrelDevelopment/EdenWorldBuilder). |
| `port/` | The shared port layer: the renderer backends (`R::` over GL), platform seams (app/boot, input, audio, networking), small portable helpers, the test harness, and build and format tools. |
| `native/` | The SDL3 app: window, input, audio, file I/O, networking, and the CMake build. |
| `docs/` | Engine reference. Voxel storage, meshing, lighting, save formats, worldgen and so on. |
| `media/` | Textures, models, sounds and music. |

Start with [`docs/architecture-overview.md`](docs/architecture-overview.md), then
[`docs/conventions-and-pitfalls.md`](docs/conventions-and-pitfalls.md) before you change anything.
The engine has sharp edges: terrain calls take `(x, z, y)` with y vertical, chunk data lives in
toroidal arrays, block ids are full at 127 and can't be renumbered, and several structs are written
to disk byte-for-byte. The pitfalls doc covers all of it.

The docs were written for the original iOS target. The engine internals in them are accurate; the
build and platform framing is out of date. Diff `Classes/` against
[BarrelDevelopment/EdenWorldBuilder](https://github.com/BarrelDevelopment/EdenWorldBuilder) to see what this fork has changed in the engine.

There's no test framework. The binary tests itself: run it with one of the `--*-selftest` flags
(`--emod-selftest`, `--touch-selftest`, and so on; `eden_native --help` lists them all, and
`.github/scripts/run-gate.sh` plus the Linux job in `.github/workflows/native.yml` is the full gate) and CI runs the lot on every platform. Linux, Windows and
iOS builds only exist in CI, so for those the workflow is your test run.

## Licence

Emod is a fork of Eden: World Builder's source code, which Ari Ronen reportedly released in 2018 under
the **GNU General Public License v3** (taken from community records; not yet confirmed in writing by Ari,
ROADMAP LG.1). Emod as a whole is therefore distributed under the [GPL v3](COPYING), with its source here.
Emod's own files (`port/`, `native/`, CI, tools, our changes in `Classes/`) are also available
on their own under the [MIT licence](LICENSE), which is GPL-compatible. The Eden assets (textures, sounds,
models, the default map) are (c) Ari Ronen / Kingly Games, and whether the GPL grant covers them is
unconfirmed. Music credit: Kevin MacLeod ([incompetech.com](https://incompetech.com), CC BY 4.0).
[`NOTICE`](NOTICE) has the split, the credits and the third-party notices; the same text is in the game's
**About** screen (home screen, bottom left).

## Contributing

For now, please open an **issue** on this repository (bugs, ideas, feedback). Pull requests are not
being accepted yet; a contribution route will be announced here once it exists.

## Policy

- Emod is a fan project, not affiliated with or endorsed by Kingly Games.
- The app calls itself Eden CE (Community Edition). Its data folder and app identifier are still `Emod`, so it
  never shares files with the official game.
- It is free and non-commercial: no ads, sales, donations-for-access or other monetisation.
- If the rights holder asks for any part of this project to be changed or removed, we will do so
  promptly. Open an issue on this repository or contact the repo owner on GitHub.
- Please be polite to Ari's servers (`edengame.net`): no scraping, no load testing.

## Credits

- **Ari Ronen / Kingly Games**, who made Eden: World Builder and open-sourced it.
  [Eden on the App Store](https://apps.apple.com/us/app/eden-world-builder/id405743220).
- [BarrelDevelopment/EdenWorldBuilder](https://github.com/BarrelDevelopment/EdenWorldBuilder), the
  fork of the 2018 source release this one started from.
- Third-party code is listed in [`docs/third-party.md`](docs/third-party.md).

Emod is a fan project, not affiliated with Kingly Games.
