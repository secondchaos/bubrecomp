# Bubble Bobble (PS1, PAL) – native Linux recompilation

A **static recompilation** of the PlayStation game *Bubble Bobble also
featuring Rainbow Islands* (Europe, SLES-00448) for Linux x86-64.

The MIPS machine code of the original executables is translated ahead of
time into C++ and compiled into a native program. The game logic, physics,
enemy behaviour, graphics, sound and music are therefore the **original
code and data**, running natively; the PlayStation hardware around the
program (GPU, SPU, CD-ROM, MDEC, timers, DMA, GTE) is reproduced by a C++
runtime and a high-level emulation of the BIOS kernel. This is neither a
remake nor an emulator with an interpreter loop.

**This repository contains no game data and no code derived from the game.**
You need your own copy of the disc. The recompiled code is generated on your
machine from your disc image and never leaves it.

> Not affiliated with or endorsed by Taito, Acclaim, Probe or Sony.
> "Bubble Bobble" and "Rainbow Islands" are trademarks of Taito Corporation.

## Status

The complete disc runs: boot screens, the intro FMVs with XA audio, the 3D
game selection menu, **Bubble Bobble** (title, attract demo, 1 and 2 player
games) and Rainbow Islands. In automated tests the game state of the
recompilation is identical to the original game running in an accurate
reference emulator for a full round of play. See
[PROJECT_STATUS.md](PROJECT_STATUS.md) for details and known differences.

## Requirements

* Linux x86-64, a C++20 compiler (GCC ≥ 11 or Clang ≥ 14), CMake ≥ 3.16,
  pkg-config, SDL2 development files, OpenGL
* Python 3.10+ (code generation at build time)
* Your disc image: *Bubble Bobble also featuring Rainbow Islands (Europe)*
  as BIN/CUE (track 1 MODE2/2352 + track 2 audio), e.g. a Redump dump

Debian/Ubuntu: `sudo apt install build-essential cmake pkg-config libsdl2-dev python3`
Fedora: `sudo dnf install gcc-c++ cmake pkgconf-pkg-config SDL2-devel python3`
Arch: `sudo pacman -S base-devel cmake sdl2 python`

## Building

1. Put the `.cue` and `.bin` files of your disc into the project directory
   (or a subdirectory `iso/`), or remember their path.
2. Configure and build:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBB_DISC="/path/to/Bubble Bobble also featuring Rainbow Islands (Europe).cue"
cmake --build build -j"$(nproc)"
```

On the first configure CMake runs `tools/prepare.py`, which

* identifies the disc (SHA-1 of all executables, see `tools/known_disc.json`),
* extracts the five PS-X executables to `extracted/exe/`,
* recompiles them to C++ in `generated/` (a few seconds),

and then compiles everything. `extracted/` and `generated/` are ignored by
git. You can run the step manually: `python3 tools/prepare.py --disc …`.

## Running

```bash
./build/bubblebobble                  # uses the disc found by prepare.py
./build/bubblebobble --disc game.cue  # or an explicit cue sheet
```

The game reads the disc image at run time like a CD-ROM drive (FMV streaming,
CD audio), so keep the `.cue/.bin` files where they are, or set
`[game] disc=` in the configuration.

Options: `--fullscreen`, `--windowed`, `--config FILE`, `--log FILE`,
`--debug`, `--headless` (testing, see `--help`).

### Installing (optional)

```bash
cmake --install build --prefix ~/.local
```

installs `bubblebobble` to `~/.local/bin` plus a desktop entry and an icon,
so the game appears in the application menu. The installed binary uses the
disc image it was built from (or `[game] disc=` / `--disc`).

The binary contains code translated from your disc. It is for your own use
only – do not redistribute builds, `generated/` or `extracted/`.

## Controls

| Keyboard (player 1) | Keyboard (player 2) | PlayStation | Function in Bubble Bobble |
|---|---|---|---|
| Arrow keys | I J K L | D-pad | move |
| X | N | Cross | jump |
| Z | B | Square | blow bubble |
| C | M | Circle | jump |
| S | H | Triangle | |
| Enter | Right Shift | Start | start / pause |
| Backspace | Right Ctrl | Select | |

Game controllers (Xbox, PlayStation, generic SDL controllers) are mapped to
the PlayStation layout by position (south button = Cross); the first
controller is player 1, the second player 2. The left stick works as d-pad.

Frontend keys: **F1** or **Esc** (controller: **Guide**) settings menu,
**F11** or **Alt+Enter** fullscreen, **F2** TV canvas / crop, **F3** or
**Pause** pause, **Tab** (hold) fast forward, **+ / -** volume, **F12**
screenshot (4:3 BMP in `~/Pictures/bubblebobble-recomp/`, or `screenshots/`
next to the configuration file).

The settings menu (game paused while open) switches fullscreen, integer
scaling, smooth filtering, TV canvas / cropped picture, vsync and volume,
and remaps the keyboard keys of both players and the controller buttons
(Enter/A: rebind, then press the new key or button; Del/Y: clear). Quit the
program from the menu or by closing the window. Everything is saved to the
configuration file.

## Configuration

`~/.config/bubblebobble-recomp/config.ini` is created on the first start:

```ini
[video]
fullscreen=0
window_scale=3        ; window height = 288 lines x scale, 4:3
vsync=1
integer_scaling=0
linear_filter=0
crop_overscan=0       ; 1 = show only the picture instead of the PAL TV canvas
[audio]
volume=100
latency_ms=60
[game]
disc=/path/to/game.cue
[keyboard.p1]          ; SDL key names
up=Up
...
[controller]           ; SDL GameController element names
cross=a
...
```

## How it works

* `tools/analyze.py` finds all functions of each executable, `tools/recompile.py`
  translates them to C++ (exact delay slot semantics, jump tables, native
  calls), see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).
* `src/psx/` reproduces the hardware at register level, `src/bios/` the BIOS
  kernel, `src/platform/` is the SDL2/OpenGL frontend.
* PAL timing (49.76 Hz) is preserved exactly; game speed does not depend on
  the monitor refresh rate ([docs/TIMING.md](docs/TIMING.md)).
* The disc investigation is documented in
  [docs/TECHNICAL_REPORT.md](docs/TECHNICAL_REPORT.md), the game's logic in
  [docs/GAME_LOGIC.md](docs/GAME_LOGIC.md), testing in
  [docs/TESTING.md](docs/TESTING.md).

## Tests

```bash
./build/bb_tests                                  # unit tests (no game data needed)
python3 tools/refcompare.py --core <mednafen_psx_libretro.so> --bios-dir <dir with scph5502.bin>
```

`refcompare.py` runs the original game in a reference emulator (Beetle PSX,
not included) and the recompilation with the same scripted input and
compares RAM and frames (needs your own PS1 BIOS for the emulator).

## License

GPL-3.0-or-later (see [LICENSE](LICENSE)). A few measured hardware constant
tables come from Mednafen (GPL-2.0-or-later), see `src/psx/hw_tables.h`.
