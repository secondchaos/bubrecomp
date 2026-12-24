// CPU time spent inside the real BIOS (SCPH-5502), charged by the HLE kernel.
//
// The HLE BIOS executes its functions natively in zero guest time, but the
// game's timing (lag frames during decompression, loading screens, busy
// waits) includes the time the real kernel needs. These costs were measured
// by instrumenting the reference emulator (Mednafen core, real BIOS): cycles
// between entering the kernel (A0h/B0h/C0h vector or exception vector) and
// leaving it again, averaged over a whole Bubble Bobble session. Size
// dependent functions use the cost of the ROM loops under the same CPU model
// (uncached ROM fetch: 5 cycles per instruction, RAM load +7).
#pragma once

#include <cstdint>

namespace psx::bios_timing {

// Exception entry until the kernel leaves to the custom exit / returns, per
// pending interrupt source (the costs add up; VBlank includes the BIOS pad
// polling of both ports).
inline uint32_t interrupt_cost(uint32_t pending) {
    static constexpr uint32_t kSource[11] = {
        15937,   // VBlank (incl. pad polling)
        1900,    // GPU
        1820,    // CD-ROM
        1884,    // DMA
        2000,    // timer 0
        2000,    // timer 1
        2324,    // timer 2
        1900,    // controller / memory card
        1900,    // SIO
        1900,    // SPU
        1900,    // lightpen / PIO
    };
    uint32_t cost = 0;
    for (int i = 0; i < 11; i++)
        if (pending & (1u << i)) cost += kSource[i];
    return cost ? cost : 536;
}

// Syscall exception (Enter/ExitCriticalSection).
constexpr uint32_t kSyscall = 536;

// BIOS function call `table` (0xA0/0xB0/0xC0) number `fn`; a0-a2 are the
// arguments (sizes of memory functions).
inline uint32_t call_cost(uint32_t table, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2) {
    auto n = [](uint32_t v) { return (int32_t)v > 0 ? v : 0u; };
    if (table == 0xA0) {
        switch (fn) {
            case 0x2A: return a0 ? 80 + 37 * n(a2) : 40;   // memcpy: 6-insn byte loop with a load
            case 0x2B: return a0 ? 80 + 20 * n(a2) : 40;   // memset: 4-insn byte loop
            case 0x28: return a0 ? 80 + 20 * n(a1) : 40;   // bzero: 4-insn byte loop
            case 0x13: return 92;      // setjmp
            case 0x18: return 222;
            case 0x1B: return 1904;
            case 0x2F: return 116;     // rand
            case 0x33: return 501;     // malloc
            case 0x34: return 55;      // free
            case 0x39: return 92;      // InitHeap
            case 0x3F: return 23503;   // printf
            case 0x43: return 180;
            case 0x44: return 7252;    // FlushCache
            case 0x49: return 2136;    // GPU_cw
            case 0x72: return 1511;    // CdRemove
            default: return 100;
        }
    }
    if (table == 0xB0) {
        switch (fn) {
            case 0x07: return 425;     // DeliverEvent
            case 0x08: return 273;     // OpenEvent
            case 0x0B: return 47;      // TestEvent
            case 0x0C: return 56;      // EnableEvent
            case 0x12: return 23174;   // InitPad
            case 0x13: return 2139;    // StartPad
            case 0x14: return 1131;    // StopPad
            case 0x16: return 177;
            case 0x17: return 402;     // ReturnFromException
            case 0x19: return 33;      // SetCustomExitFromException
            case 0x35: return 430;
            case 0x3F: return 7043;    // puts
            case 0x56: return 39;      // GetC0Table
            case 0x5B: return 39;      // ChangeClearPad
            default: return 60;
        }
    }
    switch (fn) {
        case 0x02: return 58;    // SysEnqIntRP
        case 0x03: return 83;    // SysDeqIntRP
        case 0x0A: return 65;    // ChangeClearRCnt
        default: return 60;
    }
}

}  // namespace psx::bios_timing
