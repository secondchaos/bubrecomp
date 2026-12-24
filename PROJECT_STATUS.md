# Project status

_Last update: 2026-12-24_

## Summary

All five programs of the disc (boot loader, two menu programs, Bubble
Bobble, Rainbow Islands) are statically recompiled to C++ and run natively
on the hardware runtime. No code runs in the interpreter fallback. Bubble
Bobble is playable from the title screen; in an automated comparison with
the original game in a reference emulator the complete game state is
identical through a full round of play.

## Completed

* Disc investigation, technical report (docs/TECHNICAL_REPORT.md)
* Tools: BIN/CUE + ISO9660 reader, PS-X EXE parser, MIPS decoder,
  function discovery (jump tables, pointers, setjmp return sites),
  recompiler, build pipeline (`tools/prepare.py`), Ghidra decompilation,
  reference emulator host, comparison tools
* Runtime: dispatcher with program switching, interpreter fallback,
  CPU/COP0, GTE, bus, IRQ, DMA (DREQ, byte lanes, timing), timers,
  GPU (software rasterizer, timing model, PAL/NTSC video timing), CD-ROM
  (register level, XA, CD-DA, seek model), SPU (voices, ADSR, reverb, CD
  input), MDEC
* SIO0 controller port at register level (digital pads), used by Rainbow
  Islands' own pad driver
* HLE kernel incl. exception/interrupt entry, events, pads, Exec,
  behaviour-exact heap allocator
* SDL2 frontend: window/fullscreen, OpenGL presentation (4:3 PAL canvas,
  crop, integer scaling), audio, keyboard + game controllers for two
  players, persistent configuration, pause, fast forward, in-game settings
  menu with key/button remapping, screenshots, on-screen notices
* Unit tests, automated reference comparison (docs/TESTING.md)
* Reverse engineering of the game structure, RNG, tuning parameters,
  player and enemy routines (docs/GAME_LOGIC.md, symbols/)

## Outstanding

* Systematic comparison of the ending with the reference
  (round 100 boss fight and the loading pauses already match, see
  docs/TESTING.md)
* Audio: in-game music/effects and XA match the reference (envelope
  correlation 0.965/0.98; Beetle attenuates its output to 75 %, explaining
  the level difference); reverb is implemented but unused by both games
  (Rainbow Islands sets voice reverb bits, never the master enable/volume)
* High score name entry — verify
* Function database: name the remaining state functions and score/extend
  logic (title codes, debug menu, decompressor, RI pad driver are named)
* Memory card: not needed – no program on the disc references memory card
  files (`bu00:`) or card functions; the card slots are emulated as empty
* Packaging: `cmake --install` with desktop entry exists; binaries can
  never be distributed (they contain translated game code)

## Technical obstacles and decisions

* PSXRecomp exists but is PolyForm Noncommercial – not compatible with an
  open source release; an own recompiler and runtime were written.
* The PS1 BIOS is not part of the game: the kernel is high-level emulated;
  where programs depend on kernel internals (heap layout, rand seed,
  exception handler table) the real behaviour was reproduced exactly.
* Bonus item order depends on the frame on which a new game starts (RNG
  runs on the title screen) – identical behaviour to a real console, but it
  prevents bit-exact comparison without transferring the item table.
* CPU timing follows the reference's load-pipeline model statically per
  block (plus I-cache and measured BIOS costs); remaining approximations:
  no absorption across branches, scratchpad loads charged like RAM,
  interrupts at check points (docs/TIMING.md).

## Next steps

1. Extend `tools/refcompare.py` scenarios: attract demo, ending,
   Rainbow Islands gameplay.
2. Name more functions in `symbols/*.toml`.
