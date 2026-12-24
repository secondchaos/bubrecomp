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

    uint32_t mfc0(int reg) const;
    void mtc0(int reg, uint32_t v);
    void rfe();

    // Run due hardware events and deliver pending interrupts.
    void service_events();
    // Force service_events() to run at the next check point.
    void request_service() { next_event = cycles; }
};

}  // namespace psx
