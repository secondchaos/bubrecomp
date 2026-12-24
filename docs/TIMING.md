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

Recompiled code has no per-instruction timing at run time; instead the
recompiler computes the cost of every basic block statically with the load
pipeline model of the reference emulator (Mednafen's R3000A core,
`block_cycles()` in `tools/recompile.py`):

* 1 cycle per instruction;
* a main RAM load stalls 3 (bus) + 2 cycles, plus 2 more unless the previous
  instruction committed a load;
* up to that latency is absorbed again by the instructions after the load
  delay slot, until one of them reads or writes the loaded register
  (including Mednafen's bookkeeping quirks, so `lbu; nop; bne` costs 9
  cycles, a load followed by independent work much less);
* MFHI/MFLO stall until MULT (7 cycles) / DIV (37) has finished.

Blocks start from an idle pipeline (absorption does not continue across a
branch). Loads that do not hit main RAM are corrected at run time in the bus:
scratchpad loads have no latency, most I/O registers cost 1 bus cycle, the
CD-ROM controller 6 (per byte) and the SPU 16/36 cycles, like the
reference. At run time every block also pays for **instruction cache** misses:
a 4 KiB direct-mapped cache with 16-byte lines is tracked per block (miss =
3 + number of words filled from the fetched word to the end of the line;
uncached KSEG1 code costs 4 extra cycles per instruction). FlushCache and
Exec invalidate it.

**BIOS time.** The HLE kernel runs natively, but the real kernel needs CPU
time that games feel (it was ≈4 % of every frame in Bubble Bobble: the
VBlank handler with pad polling alone takes ≈16 000 cycles). The cost of
every BIOS entry was measured with an instrumented reference (cycles spent
in the kernel per A0/B0/C0 function and per interrupt source) and is charged
by the HLE (`src/bios/bios_timing.h`); memcpy/memset/bzero are charged per
byte from the cost of their ROM loops (uncached ROM code: 5 cycles per
instruction: memcpy 37, memset/bzero 20 cycles per byte).

**BIOS cache footprint.** The real kernel runs cached from kernel RAM and
evicts game code from the I-cache on every entry (a VBlank interrupt touches
≈108 of the 256 lines, a timer/DMA/CD interrupt ≈120, most BIOS calls 3–20).
The measured line sets (`src/bios/bios_cache_lines.h`, addresses only) are
marked as occupied when the HLE kernel runs, so the game pays the same
refills as on hardware.

**DMA halts.** Like the reference, the CPU is halted while a manual-mode
transfer (OTC, CD-ROM) or a GPU block transfer (LoadImage) owns the bus;
linked-list GPU DMA, SPU and MDEC transfers run beside the CPU.

Verification: the game's decompressor (`fn_80041550` bit reader, LZ copy
loops) produces the same number of bytes per frame as the reference within
≈1 %, and the loading pauses before a round / after game over last the same
number of frames (14/14, 7/7, 2/2, 54/55). The old estimate
(`instructions + 3 × loads`, no BIOS time) was 20–30 % too fast there
(11 instead of 14 frames); it can still be selected with
`BB_SIMPLE_TIMING=1 tools/prepare.py` for experiments.

## GPU rendering time

Real hardware needs time to rasterize. Programs wait for it in `DrawSync()`
and, when a frame's CPU + GPU work does not fit into one vertical blank,
the game logic slows down (lag frames). The GPU therefore keeps a "busy
until" time: every command charges setup and per-row costs (Mednafen's
model: triangle setup 64+18 half-cycles, +180/288/450 for textured /
Gouraud / both, per row ×2 for shaded/textured, ×1.5 for semi-transparent,
sprites per row, fills 46 + rows·(w/8+9), CLUT cache loads 16/256,
**texture cache**: 256 lines of 8 bytes tagged like the hardware's cache,
4 per miss, flushed on texture page / mode changes, VRAM transfers and
GP0(01h)). DMA
channel 2 completes and GPUSTAT reports idle only when the work is done.

Verification: libgpu's DrawSync poll counter (0x8005D124 in BUBBLE.EXE) is
≈0xCE per frame here and ≈0xCA in Mednafen, and the game-frame counter of the
recompilation follows the reference frame for frame through a round of play
(see TESTING.md).

## Other devices

* **MDEC**: ≈448 CPU cycles per 8×8 block (2688 per colour macroblock);
  output DMA proceeds as data becomes available.
* **CD-ROM**: 75 / 150 sectors per second; command acknowledge after
  ≈23 000 cycles; seek time proportional to the distance (+300 ms for long
  seeks, resume penalty after Pause, 4-sector penalty for 3–11 sector
  seeks) following Mednafen's measurements, with its random jitter entering
  as the mean value (deterministic runs). Like the reference, sectors pass a
  2-sector pipeline before they are decoded (SeekL completes, and the first
  sector of a read arrives, two sector times after the head got there), a
  drive holding after SeekL hovers near the target (the next ReadN pays the
  short-seek penalty, not the pause penalty), ReadN/ReadS re-seek unless the
  drive is already reading, Pause completes after
  1 124 584 + sector·42596/4500 (+50 000) cycles, Init after ≥ 4.1 M cycles.
  Each queued response is delivered at its own due time (an acknowledge is
  never held back by a later completion). With these rules Rainbow
  Islands' 225 CD commands from boot to the attract demo follow the
  reference within 2–3 frames (they were 48 frames early).
* **Timers**: evaluated lazily from the CPU clock; when an event is serviced
  late (the CPU was halted by a long DMA) the counter wraps modulo its period
  and keeps interrupting.
* **SPU**: one sample every 768 CPU cycles; the SPU catches up before every
  SPU register access, so key-on/off happen at the correct sample.
* **DMA**: transfers move their data immediately; the channel stays busy for
  the bus time and then raises its interrupt (the CPU waits for manual-mode
  and GPU block transfers, see above). Bus time per word like the
  reference: 1 cycle (GPU, OTC), 9 (CD-ROM), 48 (SPU – a 465 KB sound bank
  upload takes ≈8 frames).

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
