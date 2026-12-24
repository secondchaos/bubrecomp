# BubRecomp

**Native Linux static recompilation of the original PlayStation Bubble Bobble game.**

BubRecomp turns the PlayStation game *Bubble Bobble also featuring Rainbow
Islands* (Europe / PAL, SLES-00448) into a native Linux x86-64 program. The
MIPS R3000A machine code of the game's executables is translated ahead of
time into C++ and compiled with a normal C++ compiler. Game logic, physics,
enemy behaviour, graphics, sound and music are therefore the original
program running natively, while a C++ runtime reproduces the PlayStation
hardware around it (GPU, SPU, CD-ROM, MDEC, GTE, DMA, timers, controller
port) and a high-level re-implementation replaces the BIOS kernel.

This is a reverse-engineering and **static recompilation** project, not a
conventional emulator: there is no instruction interpreter or JIT in the
normal execution path, and it is not a remake or clone.

> **Disclaimer.** This project is an independent fan-made reverse
> engineering and recompilation project. It is not affiliated with, endorsed
> by, or sponsored by TAITO or any other rights holder. Bubble Bobble is a
> trademark of its respective owner. This repository does not contain
> original game assets or copyrighted game data. Users must provide their own
> legally obtained game copy.

## Current development status

The project has been developed and tested with one disc: the European PAL
release, verified by the SHA-1 checksums in `tools/known_disc.json`.

### Implemented

* Recompilation of all five executables on the disc (boot loader, intro
  menu, Bubble Bobble, Rainbow Islands); function discovery reaches a fixpoint
  and no code needs the fallback interpreter during normal play.
* The whole disc runs: legal screens, intro FMVs with XA audio, the 3D game
  selection menu, **Bubble Bobble** (title, attract demo, 1 and 2 player games,
  continue, high-score entry, both endings) and **Rainbow Islands** (title,
  attract, credits, world map, gameplay).
* Register-level hardware emulation of GPU (software rasterizer and
  rendering-time model), SPU, CD-ROM (data, XA-ADPCM, CD-DA), MDEC, GTE, DMA,
  timers, interrupt controller and controller port (digital pads).
* High-level BIOS kernel (events, interrupts, pads, heap, `Exec`, …) with the
  CPU time of the real BIOS charged from measurements.
* PAL timing (49.76 Hz) independent of the monitor refresh rate; CPU, GPU and
  CD timing models calibrated against a reference emulator.
* SDL2 frontend: window/fullscreen, 4:3 output with optional integer scaling
  and filtering, audio, keyboard and game controllers for two players,
  settings menu with key/button remapping, screenshots, pause, fast forward,
  persistent configuration.
* Automated verification: unit tests, a headless mode with scripted input, and
  tools that compare RAM and frames with the original game running in a
  reference emulator. Bubble Bobble's complete game state is identical to the
  reference for whole rounds of play (round 1, 2-player game, round-100 boss
  fight, both endings); see [docs/TESTING.md](docs/TESTING.md).

### Partially implemented

* **Frame-exact timing in every scene.** In the attract demo the reference
  drops one frame (CPU + GPU work slightly over the frame budget) that the
  recompilation does not, after which the demo replay diverges. CPU timing is
  a static per-block model and still has known approximations
  ([docs/TIMING.md](docs/TIMING.md)).
* **Rainbow Islands verification.** It is playable and its title/attract
  sequence follows the reference within a few frames, but its gameplay has
  not been compared systematically.
* **Function naming.** The important game functions and data are named in
  `symbols/*.toml`; most functions still have generated names.

### Planned

* Systematic reference comparison of Rainbow Islands gameplay.
* Closing the remaining timing differences (attract demo).
* More documentation of the game logic.

### Not yet investigated

* Other releases of the game (NTSC-U/J or other PAL versions).
* Analog controllers, multitap, light guns (the game uses digital pads).
* Platforms other than Linux x86-64, compilers other than GCC.

## Features

* Original game code running natively – no emulation loop.
* Faithful 50 Hz PAL behaviour, including lag frames where the original has
  them.
* Shows the full PAL TV picture (or a cropped picture) at 4:3.
* Two players on keyboard and/or SDL game controllers (Xbox, PlayStation,
  generic), with hot-plugging.
* In-game settings menu (F1): video options, volume, remapping of keyboard
  keys and controller buttons.
* Screenshots (F12), pause, fast forward.
* Headless mode for automated testing.

## Requirements

* Linux x86-64
* C++20 compiler (developed with GCC 13), CMake ≥ 3.16, pkg-config
* SDL2 development files, OpenGL
* Python ≥ 3.11 (standard library only; runs the code generator at build time)
* Your own copy of the game disc as BIN/CUE (see below)

Debian/Ubuntu: `sudo apt install build-essential cmake pkg-config libsdl2-dev python3`
Fedora: `sudo dnf install gcc-c++ cmake pkgconf-pkg-config SDL2-devel python3`
Arch: `sudo pacman -S base-devel cmake sdl2 python`

Optional for the comparison tools: `pip install numpy pillow`, a locally built
[Beetle PSX](https://github.com/libretro/beetle-psx-libretro) libretro core and
your own PlayStation BIOS dump (only the reference emulator needs a BIOS).

## Game data

The repository contains no game data. You need a disc image of **Bubble
Bobble also featuring Rainbow Islands (Europe)** that you made from your own
disc, in BIN/CUE format with two tracks (track 1 MODE2/2352 data, track 2
audio), for example a Redump-style dump:

```
Bubble Bobble also featuring Rainbow Islands (Europe).cue
Bubble Bobble also featuring Rainbow Islands (Europe) (Track 1).bin
Bubble Bobble also featuring Rainbow Islands (Europe) (Track 2).bin
```

Put the files in the project directory or in `iso/`, or pass the path to
CMake with `-DBB_DISC=…`. On the first configure, `tools/prepare.py`

1. finds the cue sheet and identifies the disc (SHA-1 of every executable),
2. extracts the five PS-X executables to `extracted/exe/`,
3. analyses and recompiles them to C++ in `generated/`,
4. records the disc path in `generated/disc.txt`.

`extracted/` and `generated/` contain material derived from the game. They
are excluded by `.gitignore`, as are disc images, executables, builds,
screenshots and dumps. The game also reads the disc image at run time (FMV
and audio streaming), so keep the image where it is.

## Building

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
      -DBB_DISC="/path/to/Bubble Bobble also featuring Rainbow Islands (Europe).cue"
cmake --build build -j"$(nproc)"
```

If the disc lies in the project directory or `iso/`, `-DBB_DISC` can be
omitted. After changing the recompiler or `symbols/`, regenerate with
`python3 tools/prepare.py` and build again.

Optional local installation (binary, desktop entry, icon):

```bash
cmake --install build --prefix ~/.local
```

The resulting program contains code translated from your disc. It is for
your own use only – do not redistribute builds, `generated/` or `extracted/`.

## Running

```bash
./build/bubblebobble                  # uses the disc recorded by prepare.py
./build/bubblebobble --disc game.cue  # or an explicit cue sheet
```

Options: `--fullscreen`, `--windowed`, `--config FILE`, `--log FILE`,
`--debug`; `--headless` and the other testing options are listed by `--help`.

The configuration is stored in `~/.config/bubblebobble-recomp/config.ini`
(video, audio, disc path, key and controller bindings).

## Controls

| Keyboard (player 1) | Keyboard (player 2) | PlayStation | Bubble Bobble |
|---|---|---|---|
| Arrow keys | I J K L | D-pad | move |
| X | N | Cross | jump |
| C | M | Circle | jump |
| Z | B | Square | blow bubble |
| S | H | Triangle | |
| Enter | Right Shift | Start | start / join / pause |
| Backspace | Right Ctrl | Select | |
| Q / W, 1 / 2 | – | L1 / R1, L2 / R2 | |

Game controllers are mapped by position (south button = Cross); the first
controller is player 1, the second player 2, and the left stick also works as
the d-pad. In Rainbow Islands, Start also inserts a credit.

| Key | Function |
|---|---|
| F1 / Esc (controller: Guide) | settings menu (pauses the game) |
| F11 / Alt+Enter | fullscreen |
| F2 | full TV canvas / cropped picture |
| F3 / Pause | pause |
| Tab (hold) | fast forward |
| + / − | volume |
| F12 | screenshot (4:3 BMP in `~/Pictures/bubblebobble-recomp/`) |

All keys and buttons can be remapped in the settings menu or in the
configuration file.

## Architecture

* **Recompiler** (`tools/`): `psxdisc.py` reads the BIN/CUE image and its
  ISO 9660 file system, `psxexe.py` the PS-X executables, `mips.py` decodes
  R3000A instructions, `analyze.py` discovers functions, jump tables and
  entry points, and `recompile.py` emits C++ with exact delay-slot semantics,
  native calls/returns, `switch`-based jump tables and a static cycle cost
  per basic block. `prepare.py` drives the whole pipeline.
* **PS1 hardware compatibility layer** (`src/psx/`): the bus, CPU state
  (COP0, I-cache timing), GTE, GPU, SPU, CD-ROM, MDEC, DMA, timers,
  interrupt controller and SIO0 at register level, with an event scheduler
  in CPU cycles.
* **HLE kernel** (`src/bios/`): BIOS functions, events, exception and
  interrupt entry, heap and program loading, reproducing kernel internals
  that the games rely on.
* **Native runtime** (`src/recomp/`, `src/core/`): dispatcher for indirect
  jumps and program switching, interpreter fallback for unexpected code,
  logging.
* **Rendering**: a software rasterizer draws into emulated VRAM; the frontend
  (`src/platform/`) presents the PAL picture with SDL2 on the OpenGL backend.
* **Audio**: the SPU (24 voices, ADSR, reverb, CD/XA input) produces 44.1 kHz
  stereo that is streamed through SDL2 with a pace-correcting buffer.
* **Input**: SDL2 keyboard and game controller input is mapped to two
  digital pads, read through the BIOS pad buffers (Bubble Bobble) or the
  controller port (Rainbow Islands).

More detail: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md),
[docs/TIMING.md](docs/TIMING.md),
[docs/TECHNICAL_REPORT.md](docs/TECHNICAL_REPORT.md) (disc contents),
[docs/GAME_LOGIC.md](docs/GAME_LOGIC.md) (reverse-engineered game logic),
[docs/TESTING.md](docs/TESTING.md) (test scenarios and results),
[PROJECT_STATUS.md](PROJECT_STATUS.md).

## Tests

```bash
cd build && ctest                       # unit tests; boot test needs the disc
./build/bb_tests                        # unit tests only (no game data needed)
```

The reference comparison runs the original game in Beetle PSX and the
recompilation with the same scripted input and compares RAM and frames:

```bash
python3 tools/refcompare.py --core /path/to/mednafen_psx_libretro.so \
        --bios-dir /path/to/your/bios --frames 1000
```

Test scripts are in `tests/input/`; see [docs/TESTING.md](docs/TESTING.md).

## License

The independently written source code, tools and documentation of BubRecomp
are licensed under the **GNU General Public License v3.0 or later**
([LICENSE](LICENSE)). The project includes a few hardware constant tables
from Mednafen (GPL-2.0-or-later), which is why a copyleft license is used
rather than a permissive one; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

The license covers only the project's own work. It grants no rights to
*Bubble Bobble*, *Rainbow Islands* or any other original game code, graphics,
sound or data, which remain the property of their respective owners and are
not part of this repository. Code generated from a disc image by the build
contains translated original game code and must not be distributed.

## Contributing

Contributions are welcome – bug reports, accuracy findings, documentation of
the game logic, and code.

* Open an issue with the scene, the steps to reproduce it and, if possible, a
  headless input script (`tests/input/`) that shows the problem.
* Keep pull requests focused, follow the existing code style
  (`.editorconfig`, C++20), and run `ctest` before submitting.
* Accuracy changes should be checked with `tools/refcompare.py` against the
  reference emulator and the results noted in `docs/TESTING.md`.
* **Never** commit or attach game data: no disc images, executables,
  extracted files, generated code, screenshots or recordings of the game, RAM
  or VRAM dumps.
* By contributing you agree that your contribution is licensed under
  GPL-3.0-or-later.

## Disclaimer

This project is an independent fan-made reverse engineering and
recompilation project. It is not affiliated with, endorsed by, or sponsored
by TAITO or any other rights holder. Bubble Bobble is a trademark of its
respective owner. This repository does not contain original game assets or
copyrighted game data. Users must provide their own legally obtained game
copy.
