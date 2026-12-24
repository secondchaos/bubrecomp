# Timing model

## PAL video timing

| Quantity | Value |
|---|---|
| CPU clock | 33.8688 MHz (44100 × 768) |
| GPU clock (PAL) | 53.203425 MHz |
| Clocks per line | 3406 GPU clocks = 2168.2 CPU cycles |
| Lines per frame | 314 |
| Frame rate | 53 203 425 / (3406 × 314) = **49.7646 Hz** |
| Vertical blank IRQ | at the end of the programmed vertical display range (BUBBLE: line 295) |

The GPU schedules one event per scanline with an exact fractional
accumulator; the vblank interrupt, timer 1 hblank counting and the frame
hand-off to the frontend derive from it. NTSC timing (263 lines, 3413 clocks,
59.83 Hz) is supported because the boot loader uses NTSC briefly.

The frontend paces the emulation thread to this frame rate with a steady
clock. The monitor refresh only affects which emulated frame is presented;
game speed never depends on it.

## CPU time

Recompiled code has no cycle-exact pipeline model. Each basic block adds
`instructions + 3 × loads` cycles (main RAM latency; the R3000A has no data
cache). The estimate is used only for *relative* timing: busy-wait loops,
VSync timeouts, the amount of work that fits into a frame.

## GPU rendering time

Real hardware needs time to rasterize. Programs wait for it in `DrawSync()`
and, when a frame's CPU + GPU work does not fit into one vertical blank,
the game logic slows down (lag frames). The GPU therefore keeps a "busy
until" time: every command charges setup and per-row costs (Mednafen's
model: triangle setup 64+18 half-cycles, +180/288/450 for textured /
Gouraud / both, per row ×2 for shaded/textured, ×1.5 for semi-transparent,
sprites per row, fills 46 + rows·(w/8+9), CLUT cache loads 16/256). DMA
channel 2 completes and GPUSTAT reports idle only when the work is done.

Verification: libgpu's DrawSync poll counter (0x8005D124 in BUBBLE.EXE) is
≈0xCE per frame here and ≈0xCA in Mednafen, and the game-frame counter of the
recompilation follows the reference frame for frame through a round of play
(see TESTING.md).

## Other devices

* **MDEC**: ≈448 CPU cycles per 8×8 block (2688 per colour macroblock);
  output DMA proceeds as data becomes available.
* **CD-ROM**: 75 / 150 sectors per second, acknowledge ≈0xC4E1 cycles,
  seek time proportional to the distance (+300 ms for long seeks, resume
  penalty after Pause, short-seek penalty) following Mednafen's measurements,
  without random jitter (deterministic runs).
* **SPU**: one sample every 768 CPU cycles; the SPU catches up before every
  SPU register access, so key-on/off happen at the correct sample.
* **DMA**: transfers move their data immediately; the channel stays busy for
  the bus time (words, or device throughput) and then raises its interrupt.

## Known differences

* Loading times can differ from a real console by a few frames (CD timing is
  modelled, not measured on this disc). Because the game's free-running RNG
  advances once per frame on the title screen, the bonus item order of a new
  game depends on such timing — on a real PS1 it is equally unpredictable.
  Inside a round the game re-seeds its RNG (`srand(0xBC6147)`), so rounds are
  deterministic.
* Interrupts are delivered at loop heads and other check points instead of
  between arbitrary instructions (the program cannot observe the
  difference except through timing).
