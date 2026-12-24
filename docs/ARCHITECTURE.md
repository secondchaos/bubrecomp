# Architecture

```
 user's disc (.cue/.bin)
        │
        ▼
 tools/prepare.py ──► extracted/exe/*.EXE ──► tools/analyze.py ──► tools/recompile.py
                                                                        │
                                                         generated/<PROGRAM>/*.cpp (C++20)
                                                                        │
 src/recomp  (dispatcher, interpreter fallback) ◄──────────── linked ───┘
 src/psx     (hardware: GPU, SPU, CD-ROM, MDEC, DMA, timers, IRQ, GTE, bus)
 src/bios    (HLE kernel)
 src/platform(SDL2 window/OpenGL, audio, input, config)  src/app (headless host)
```

The **original program code is the source of truth**: every instruction of
the five executables is translated to C++ ahead of time and runs natively.
Nothing of the game logic is re-implemented by hand. The hardware around the
program is emulated at register level (the Psy-Q libraries linked into the
game run unchanged), only the BIOS kernel is high-level emulated because the
PS1 BIOS ROM is not part of the game.

## 1. Static recompiler (`tools/`)

* `psxdisc.py` – BIN/CUE + ISO9660 reader, `psxexe.py` – PS-X EXE parser.
* `mips.py` – R3000A decoder (MIPS I, COP0, GTE), cross-checked against
  capstone on all executables.
* `analyze.py` – function discovery to a fixpoint: entry point, `jal`
  targets, data words and `lui`/`addiu` pairs that point to plausible
  function starts, setjmp return sites (the kernel enters Psy-Q's interrupt
  dispatcher by `longjmp`), GCC switch tables (backward constant evaluation
  of the table address, bound from `sltiu`), BIOS call stubs. Names come from
  `symbols/*.toml`.
* `recompile.py` – emits one C++ function per guest function:
  * all guest registers live in `psx::Cpu::r[]`, HI/LO in `hi/lo`; no
    register caching, so the guest state is exact at every instruction;
  * delay slots: the branch condition / jump target is evaluated first, then
    the delay slot is executed, then control is transferred (exact R3000A
    semantics, also when the delay slot modifies the condition register);
  * `jal` → native call, `jr ra` → `return`, recovered jump tables → `switch`
    with `goto`, any other indirect transfer → `psx::dispatch_call`;
  * every basic block adds its cycle count to `c.cycles` (statically
    computed load-pipeline model plus a run-time instruction cache check,
    see TIMING.md); loop heads (targets of
    backward branches) poll the event scheduler (`PSX_CHECK_EVENTS`), so busy
    loops see time pass and interrupts are delivered;
  * memory access through inline helpers with a fast path for main RAM;
  * `lwl/lwr/swl/swr`, division by zero, cache isolation and the GTE are
    implemented exactly.
* `prepare.py` – identifies the disc (SHA-1 of every executable), runs the
  pipeline and writes `generated/modules.cmake`.

The generated code is a translation of the original program and is never
committed (`.gitignore`).

## 2. Run-time dispatch (`src/recomp/`)

`CodeRegistry` knows all recompiled programs. Because `MENU1`, `MENU2`,
`BUBBLE` and `RAINBOW` all load at 0x80018000, a call through a pointer is
resolved against the code that is **currently in RAM**: each function entry
stores its first instruction word and an FNV-1a hash of its first eight
words; the active program is switched when another program's function
matches (this happens right after the boot loader's `Exec()`).
Addresses 0xA0/0xB0/0xC0 and the fake ROM vector area go to the HLE BIOS.
Code that was not found by the static analysis falls back to a MIPS
interpreter (`interpret()`, with native calls for known functions); with the
current analysis no code of the five programs needs it.

## 3. Hardware (`src/psx/`)

| Unit | Implementation |
|---|---|
| CPU state | `Cpu`: registers, COP0 (SR/Cause/EPC), GTE, cycle counter |
| Bus | `bus.cpp`: RAM mirrors, scratchpad, I/O dispatch with byte-lane semantics, cache control |
| Scheduler | fixed event slots in CPU cycles (video lines, timers, CD, SPU, DMA) |
| IRQ | I_STAT/I_MASK, Cause.IP2 |
| DMA | 7 channels, burst/block/linked-list, DREQ-driven block mode (MDEC/CD), completion timing, DICR with per-byte writes |
| Timers | 3 root counters, lazy evaluation, target/overflow IRQs, sysclock/8, hblank, dotclock |
| GPU | GP0/GP1, software rasterizer (flat/Gouraud/textured triangles with top-left rule, sprites, lines, fill, VRAM copy/transfers, 4/8/15-bit textures, CLUT, texture window, semi-transparency, dithering, mask bit, draw area/offset), GPUSTAT, PAL/NTSC line timing, vblank, **rendering-time model** (Mednafen's costs) |
| CD-ROM | register-level controller: command/parameter/response FIFOs, INT1–INT5 queue with delivery rules, sector buffer + data FIFO + DMA3, Setloc/ReadN/ReadS/Play/Pause/Init/Seek/GetID/GetTN/GetTD/GetlocL/P/Test, XA-ADPCM decoding with filter, CD-DA playback, volume matrix, Mednafen-like seek timing |
| SPU | 24 voices, ADPCM, Gaussian interpolation, ADSR, sweeps, pitch modulation, noise, reverb (half-band resampled, 22.05 kHz), CD input, capture buffers, IRQ, manual and DMA transfers |
| MDEC | RLE decoding, dequantisation, IDCT, YUV→RGB 15/24-bit, monochrome, DMA0/DMA1 with realistic throughput |
| GTE | complete command set incl. UNR division and all flags (`gte.cpp`) |
| SIO0 | controller port registers (DATA/STAT/MODE/CTRL/BAUD), byte timing from the baud rate, /ACK pulse and IRQ 7, digital pads on both ports, empty memory card slots (`sio.cpp`) |

## 4. HLE kernel (`src/bios/`)

Implements the services used by the five programs: string/memory
functions, `rand/srand` (seed in kernel RAM), `malloc/free/InitHeap`
(**behaviour-exact** port of the kernel allocator so heap layouts are
identical to a real PS1), `setjmp/longjmp`, `Exec`, events
(Open/Close/Enable/Disable/Test/Wait/Deliver), `InitPAD/StartPAD` (pad
buffers written at vblank), `SysEnqIntRP`, `ChangeClearPad/RCnt`,
`GetC0Table/GetB0Table` (kernel tables live at the real addresses so the
libgte exception-handler patch is harmless), `HookEntryInt` and
`ReturnFromException`.

**Interrupts**: when an enabled interrupt is pending at a check point, the
kernel's exception entry is reproduced: registers are saved, the IE/KU stack
in SR is pushed, the priority chains run (root counter events, pad
acknowledge), then the custom exit hook — Psy-Q's dispatcher — is entered by
"longjmp" (registers from its jmp_buf, v0=1). `ReturnFromException` unwinds
the native call stack with a C++ exception back to the check point, where the
saved registers are restored.

## 5. Frontend (`src/platform/`)

* The emulation runs on its own thread; it is paced by the emulated video
  timing (PAL 49.76 Hz) with a steady clock, independent of the monitor.
* The main thread polls SDL events, maps keyboard and SDL game controllers
  (Xbox, PlayStation, generic) to two PlayStation pads and presents the most
  recent frame with the SDL2 renderer on its OpenGL backend (vsync).
* Presentation: the PAL "TV canvas" (2560 GPU clocks × 288 lines) shown at
  4:3, the picture at the position programmed by GP1(06h/07h); optional
  crop to the display area, integer scaling, linear filtering, fullscreen.
* Audio: 44.1 kHz stereo SPU output through a lock-free ring buffer into an
  SDL audio device.
* Configuration: `~/.config/bubblebobble-recomp/config.ini` (created on first
  start).

## 6. Code layout

| Directory | Content |
|---|---|
| `tools/` | recompiler, analysis, disc tools, test/reference tools |
| `symbols/` | address/function database (TOML) |
| `src/recomp/` | interface for generated code, dispatcher, interpreter |
| `src/psx/` | hardware |
| `src/bios/` | HLE kernel |
| `src/platform/` | SDL2 frontend |
| `src/app/` | headless host, input scripts |
| `tests/` | unit tests, input scripts for reference comparisons |
| `docs/` | documentation |
