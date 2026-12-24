// Guest CPU state (R3000A register file + COP0 + GTE) shared by recompiled
// code, the interpreter fallback and the HLE BIOS.
#pragma once

#include <cstdint>

#include "psx/gte.h"

namespace psx {

class Machine;

// COP0 status register bits
constexpr uint32_t SR_IEC = 1u << 0;    // current interrupt enable
constexpr uint32_t SR_ISC = 1u << 16;   // isolate cache
constexpr uint32_t SR_IM2 = 1u << 10;   // hardware interrupt mask (IP2)

struct Cpu {
    uint32_t r[32]{};
    uint32_t hi = 0, lo = 0;
    uint32_t pc = 0;          // last known guest PC (debugging / EPC)

    // Time in CPU cycles (33.8688 MHz) since power-on.
    int64_t cycles = 0;
    // Earliest cycle at which the scheduler has to run (events, IRQs).
    int64_t next_event = 0;

    uint8_t* ram = nullptr;       // 2 MiB main RAM (+ padding)
    uint8_t* scratch = nullptr;   // 1 KiB scratchpad
    Machine* m = nullptr;

    // COP0
    uint32_t sr = 0;
    uint32_t cause = 0;
    uint32_t epc = 0;
    uint32_t badvaddr = 0;
    uint32_t cop0_misc[16]{};     // debug registers (BPC, BDA, DCIC, ...)

    Gte gte;

    bool cache_isolated() const { return (sr & SR_ISC) != 0; }

    // Instruction cache timing model (4 KiB direct mapped, 16-byte lines,
    // Mednafen's fill costs). Only the timing is modelled; code is always
    // read from RAM. `icache_from` is the first valid word of a line (a fill
    // starts at the fetched word, earlier words stay invalid).
    uint32_t icache_tag[256];
    uint8_t icache_from[256];
    bool icache_on = true;        // cache control register bit 11
    uint64_t stat_insns = 0, stat_icache = 0;   // trace builds: executed instructions, I-cache miss cycles
    void icache_flush() {
        for (auto& t : icache_tag) t = 1;   // never equals a line address
    }
    // Extra cycles for fetching the `n` instructions starting at `addr`.
    uint32_t icache_fetch(uint32_t addr, uint32_t n) {
        if (addr >= 0xA0000000u || !icache_on) return 4 * n;   // uncached
        uint32_t cost = 0;
        const uint32_t end = addr + 4 * n;
        while (addr < end) {
            const uint32_t line = (addr >> 4) & 0xFF, word = (addr >> 2) & 3, tag = addr & ~0xFu;
            if (icache_tag[line] != tag || word < icache_from[line]) [[unlikely]] {
                cost += 3 + (4 - word);
                icache_tag[line] = tag;
                icache_from[line] = (uint8_t)word;
            }
            addr = tag + 16;
        }
        return cost;
    }
    // Marks code lines as cached by code that is not recompiled (the BIOS
    // kernel), evicting whatever the game had there.
    void icache_occupy(const uint32_t* lines, int n) {
        for (int i = 0; i < n; i++) {
            const uint32_t idx = (lines[i] >> 4) & 0xFF;
            icache_tag[idx] = lines[i] & ~0xFu;
            icache_from[idx] = 0;
        }
    }
    Cpu() { icache_flush(); }

    uint32_t mfc0(int reg) const;
    void mtc0(int reg, uint32_t v);
    void rfe();

    // Run due hardware events and deliver pending interrupts.
    void service_events();
    // Force service_events() to run at the next check point.
    void request_service() { next_event = cycles; }
};

}  // namespace psx
