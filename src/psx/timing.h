// PlayStation clock constants (PAL machine).
#pragma once

#include <cstdint>

namespace psx {

// CPU / system clock: 44100 Hz * 768.
constexpr int64_t kCpuClock = 33868800;
// PAL GPU video clock: 53.203425 MHz. CPU cycles are derived from it with
// the exact ratio 33868800 / 53203425, kept as a rational number.
constexpr int64_t kGpuClockPal = 53203425;
constexpr int64_t kGpuClockNtsc = 53693175;
// GPU clocks per scanline and scanlines per frame.
constexpr int kGpuClocksPerLinePal = 3406;
constexpr int kGpuClocksPerLineNtsc = 3413;
constexpr int kLinesPerFramePal = 314;
constexpr int kLinesPerFrameNtsc = 263;

// SPU output: one sample every 768 CPU cycles (44.1 kHz).
constexpr int kCyclesPerSample = 768;

// CD-ROM: 75 sectors/s at single speed.
constexpr int64_t kCdSectorCycles1x = kCpuClock / 75;
constexpr int64_t kCdSectorCycles2x = kCpuClock / 150;

// Approximate extra cost of a load instruction (data RAM access) used by
// the recompiler's per-block cycle estimate (see docs/TIMING.md).
constexpr int kLoadPenalty = 3;   // must match LOAD_PENALTY in tools/recompile.py

}  // namespace psx
