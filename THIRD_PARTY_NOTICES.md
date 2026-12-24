# Third-party notices

BubRecomp is licensed under the **GNU General Public License v3.0 or later**
(see [LICENSE](LICENSE)). This file lists third-party material that is
contained in, used by, or was consulted for the project.

## Contained in this repository

### Mednafen PSX (via Beetle PSX) – GPL-2.0-or-later

`src/psx/hw_tables.h` contains three hardware constant tables taken from
Mednafen's PlayStation emulation (`mednafen/psx/spu.c`, `cdc.c`;
Copyright the Mednafen authors):

* the SPU 4-tap Gaussian interpolation table,
* the 39-tap half-band FIR of the SPU reverb resampler,
* the XA-ADPCM 37.8/18.9 kHz → 44.1 kHz resampling impulses.

Mednafen is licensed under the GNU GPL version 2 or (at your option) any
later version. Because these tables are included, the project as a whole is
distributed under GPL-3.0-or-later (which is compatible) instead of a
permissive license.

Several timing models were written for this project after studying
Mednafen's source code and are documented as such in the code comments:
the CD-ROM seek model, the GPU rendering-time costs and texture-cache timing,
the R3000A load-latency model used by the recompiler, the I-cache fill costs,
I/O read costs and the controller (SIO) /ACK timing. No other Mednafen
source code is included.

Upstream: <https://mednafen.github.io/>,
Beetle PSX: <https://github.com/libretro/beetle-psx-libretro>

### Project-original assets

* `src/platform/font.cpp` – 5×7 bitmap font designed for this project.
* `packaging/bubblebobble-recomp.svg` – icon drawn for this project.

Both are covered by the project license.

## Used at build or run time (not included)

| Component | License | Use |
|---|---|---|
| [SDL2](https://www.libsdl.org/) | zlib | window, input, audio, OpenGL presentation (system library, linked dynamically) |
| OpenGL (system driver / libGL) | vendor / MIT (Mesa) | presentation |
| [Python 3](https://www.python.org/) standard library | PSF License | code generation (`tools/prepare.py` and the recompiler) |
| C++ standard library (libstdc++ / libc++) | GPL-3.0 with GCC Runtime Library Exception / Apache-2.0 with LLVM exception | runtime |

## Used only by optional development tools (not included)

| Component | License | Use |
|---|---|---|
| [NumPy](https://numpy.org/) | BSD-3-Clause | comparison tools (`tools/refcompare.py`, `framecmp.py`, `audiocmp.py`, `ramcmp.py`) |
| [Pillow](https://python-pillow.org/) | MIT-CMU (HPND) | image tools (`tools/contact.py`, `framecmp.py`) |
| [Beetle PSX](https://github.com/libretro/beetle-psx-libretro) | GPL-2.0-or-later | reference emulator for automated comparison tests (`tools/refhost.py`), built locally by the developer, never distributed |
| [Ghidra](https://github.com/NationalSecurityAgency/ghidra) | Apache-2.0 | optional decompilation for reverse engineering (`tools/decompile.py`, `tools/ghidra/ExportDecomp.java`); its output stays local |

## Documentation consulted

Hardware behaviour was implemented from public documentation, in particular
the *PlayStation Specifications* ("psx-spx", Martin Korth / nocash and
contributors). Only facts (register layouts, algorithms, timings) were used;
no text or code was copied.

## Not included and not licensed

* **The game.** *Bubble Bobble also featuring Rainbow Islands* and all of its
  code, graphics, sound, music and data are copyrighted by their respective
  owners (TAITO and licensees). None of it is part of this repository. The
  program generated from a user's own disc (`generated/`, `extracted/`,
  compiled binaries) contains translated original game code and must not be
  redistributed.
* **The PlayStation BIOS.** The project uses a high-level re-implementation
  of the kernel and needs no BIOS. The optional reference emulator used for
  testing requires the developer's own BIOS dump, which is never included.
* "Bubble Bobble", "Rainbow Islands" and "TAITO" are trademarks of their
  respective owners; "PlayStation" is a trademark of Sony Interactive
  Entertainment. They are used only to describe compatibility.
