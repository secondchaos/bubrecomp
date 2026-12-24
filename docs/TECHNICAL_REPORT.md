# Technical report: the original disc

This report documents the investigation of the original game before and
during the recompilation. All numbers were obtained with the tools in
`tools/` (`psxdisc.py`, `analyze.py`, `decompile.py`, `refhost.py`).

## 1. Identification

| Item | Value |
|---|---|
| Title | *Bubble Bobble also featuring Rainbow Islands* |
| Region / version | Europe (PAL), serial **SLES-00448**, multi-language release |
| Publisher / preparer (PVD) | ACCLAIM_ENTERTAINMENT_INC |
| Developer | Probe Entertainment (Bubble Bobble), Graftgold (Rainbow Islands) |
| Volume id | `BUBBLE_BOBBLE`, created 1996-09-12 |
| Image format | BIN/CUE, track 1 MODE2/2352 (26 839 sectors), track 2 CD-DA (13 675 sectors, ~182 s) |
| Boot | `SYSTEM.CNF`: `BOOT=cdrom:\SLES_004.48;1`, `TCB=4`, `EVENT=10`, `STACK=80017ff0` |

SHA-1 of the executables of the supported release are recorded in
`tools/known_disc.json`; `tools/prepare.py` verifies them.

## 2. Disc structure (ISO9660, Mode 2 Form 1 + XA)

| Path | Size | Content |
|---|---|---|
| `SLES_004.48` | 22 KB | boot loader (PS-X EXE) |
| `MENU1.EXE`, `MENU2.EXE` | 242 KB each | intro FMV player + game selection menu (two variants) |
| `BUBBLE.EXE` | 1.38 MB | Bubble Bobble – code **and all of its data** (graphics, levels, sound) |
| `RAINBOW.EXE` | 468 KB | Rainbow Islands engine |
| `INTRO/ACC_NTSC.STR`, `PROBE.STR`, `INTRO.STR` | 3.9 / 1.7 / 39 MB | MDEC video streams with interleaved XA-ADPCM audio (Form 2) |
| `RAIN/...` | | Rainbow Islands data: TIM images, `.MAP` levels, `.TPC`, VAB/SEP sound (`RAINBOW.VH/VB/SEP`) |
| `ORIGINAL/`, `NEWLOOK/` `FRONTCH.PCG` | 8 KB | Rainbow Islands character sets (original / enhanced look) |
| `LITTLEEN/*.AM`, `*.REC`, `RESIDENT.PC` | small | Rainbow Islands support data |
| `1KHZTONE.WAV` | (27 MB) | directory entry pointing into track 2 (not real data in track 1) |

## 3. Executables

All programs are PS-X EXE files linked with the Sony Psy-Q SDK (library
version strings: `intr.c 1.73 1995/11/10`, `sys.c 1.116 1995/12/01`,
`bios.c 1.71 1995/12/01`).

| File | Load address | Size | Entry | Stack |
|---|---|---|---|---|
| `SLES_004.48` | 0x80010000 | 0x5000 | 0x80014920 | 0x80017FF0 (SYSTEM.CNF) |
| `MENU1.EXE` | 0x80018000 | 0x3C000 | 0x8001CA88 | 0x801FFFF0 |
| `MENU2.EXE` | 0x80018000 | 0x3C000 | 0x8001C668 | 0x801FFFF0 |
| `BUBBLE.EXE` | 0x80018000 | 0x150800 | 0x80041D80 | 0x801FFFF0 |
| `RAINBOW.EXE` | 0x80018000 | 0x74800 | 0x8001A660 | 0x801FFFF0 |

* CPU: MIPS R3000A (MIPS I, little endian) with COP0 and the GTE (COP2).
  `BUBBLE.EXE` and the menus use the GTE (libgte; the 3D menu scroll).
* No symbols or debug information are present. Function boundaries are
  recovered by `tools/analyze.py` (recursive descent from the entry point,
  `jal` targets, code pointers in data, `lui`/`addiu` pairs, jump tables,
  setjmp return sites). Result: SLES 105 functions, MENU1 227, MENU2 164,
  BUBBLE 844, RAINBOW 837; every indirect jump except the BIOS call stubs
  is resolved, the assembler contains no load-delay or branch-in-delay-slot
  hazards.

### Program chaining

`SLES_004.48` stays resident at 0x80010000 for the whole session. It shows
the legal screens, then loads the next program with its **own minimal CD
driver** (it programs the CD-ROM controller registers directly; it does not
use libcd or the BIOS file functions): it reads the 2 KB EXE header, then the
body, clears BSS and calls BIOS `Exec()`. The menu returns the selected game
to the loader which loads `BUBBLE.EXE` or `RAINBOW.EXE` the same way.

### Memory layout (BUBBLE.EXE)

| Range | Use |
|---|---|
| 0x00000000–0x0000FFFF | kernel (BIOS tables, rand seed at 0x9010, heap state at 0x9000/0xB060) |
| 0x80010000–0x80014FFF | resident boot loader |
| 0x80018000–0x8016[8800] | BUBBLE.EXE text + data (code ≈ 214 KB, rest graphics/levels/sound) |
| 0x80168800–... | heap (BIOS `malloc`): object pools, decompressed data, libgpu queue |
| ... –0x801FFFF0 | stack |

## 4. Hardware usage

* **Rendering:** standard Psy-Q libgpu: ordering tables sent with GPU DMA
  linked lists (`DrawOTag`), `LoadImage` transfers, double-buffered
  `PutDrawEnv`/`PutDispEnv`. Bubble Bobble draws textured sprites (4/8-bit
  CLUT textures) and flat/textured polygons, display mode **256×240 PAL**
  (GP1(08h)=0x08, horizontal range 0x274–0xC74, lines 55–295). The menu uses
  320×240 with GTE-transformed textured polygons, the FMVs 320×224 24-bit.
* **Audio:** libspu + libsnd (SEQ/VAB sequences, `This is not SEQ Data`
  strings), XA-ADPCM in the movies. CD-DA track 2 is only a 1 kHz test tone
  (exposed as `1KHZTONE.WAV`) and is never played.
* **CD:** libcd in the menus/games (`CdInit`, `CdRead`, streaming with
  `ReadS`, XA filter), the loader's own driver at boot.
* **MDEC:** FMV decoding (libpress, `DecDCTin/DecDCTout`, 24-bit output,
  slice-wise `LoadImage` from a DecDCTout callback).
* **BIOS services used:** A0h (string/memory functions, `rand/srand`,
  `malloc/free/InitHeap`, `setjmp`, `Exec`, `FlushCache`, `GPU_cw`), B0h
  (events, `InitPAD/StartPAD`, `ReturnFromException`, `HookEntryInt`,
  `GetC0Table`, `ChangeClearPad`), C0h (`SysEnqIntRP`, `ChangeClearRCnt`).
* **Controllers:** digital pads through the BIOS (`InitPAD`), two ports.
* **Memory card:** not used by Bubble Bobble (no card functions linked).

## 5. Data formats

Bubble Bobble keeps everything inside `BUBBLE.EXE`; graphics are uploaded to
VRAM from the executable image (4/8-bit indexed textures + CLUTs), levels are
compact tables, sound banks are VAB data played by libsnd. Because the
program itself is recompiled, these formats do not have to be converted: the
original code decodes them at run time. Rainbow Islands uses separate files
(TIM, MAP, TPC, VH/VB/SEP) read from the disc by its own code.

## 6. Timing (PAL)

* GPU video clock 53.203425 MHz, 3406 clocks per line, 314 lines per frame →
  **49.76 Hz** vertical refresh, 680 819 CPU cycles per frame
  (CPU 33.8688 MHz).
* The game logic runs once per vertical blank (VSync(0) in the main loop),
  i.e. 49.76 updates per second. Lag frames occur when CPU+GPU work does not
  fit into a frame (see docs/TIMING.md).
* The intro FMVs run at 25 frames/s (PAL streams), the boot loader's legal
  screens use NTSC mode briefly, all programs then switch to PAL.

## 7. Evaluation of existing recompilation frameworks

* **PSXRecomp** (RetroPortingToolkit): mature, but licensed under the
  *PolyForm Noncommercial* license (not open source, incompatible with the
  GPL), large C99 code base built around a recompiled retail/OpenBIOS. Not
  used.
* **N64Recomp** and similar projects target other CPUs.
* Emulators (Mednafen/Beetle PSX, DuckStation, PCSX-Redux) are not
  recompilers; Beetle PSX (GPL-2.0-or-later) is used as the **reference
  implementation** for tests (`tools/refhost.py`), and a few measured
  hardware tables are taken from it with attribution (`src/psx/hw_tables.h`).

Decision: an own static recompiler (Python, generates C++20) and an own
C++20 hardware runtime with an HLE kernel, under GPL-3.0-or-later. See
docs/ARCHITECTURE.md.
