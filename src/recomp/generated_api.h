// Interface between statically recompiled guest code and the runtime.
//
// Every generated function has the signature `void f_XXXXXXXX(psx::Cpu&)`.
// It operates directly on the guest register file in psx::Cpu and accesses
// guest memory through the inline helpers below (fast path for main RAM,
// out-of-line slow path for scratchpad, I/O and everything else).
#pragma once

#include <cstdint>
#include <cstring>

#include "psx/cpu.h"

namespace psx {

// ---- slow paths (src/psx/bus.cpp) ------------------------------------------
uint32_t bus_ld32(Cpu& c, uint32_t addr);
uint32_t bus_ld16(Cpu& c, uint32_t addr);
uint32_t bus_ld8(Cpu& c, uint32_t addr);
void bus_st32(Cpu& c, uint32_t addr, uint32_t v);
void bus_st16(Cpu& c, uint32_t addr, uint32_t v);
void bus_st8(Cpu& c, uint32_t addr, uint32_t v);

// ---- control transfer (src/recomp/dispatch.cpp) ----------------------------
// Call / jump to a guest address that is not known at recompile time.
// Returns when the callee returns (i.e. jumps to the return address that the
// caller placed in $ra).
void dispatch_call(Cpu& c, uint32_t target);
inline void dispatch_jump(Cpu& c, uint32_t target) { dispatch_call(c, target); }

// ---- exceptional instructions (src/psx/cpu.cpp) ----------------------------
void op_syscall(Cpu& c, uint32_t pc);
void op_break(Cpu& c, uint32_t pc, uint32_t code);
[[noreturn]] void op_invalid(Cpu& c, uint32_t pc, uint32_t word);

// ---- memory access ---------------------------------------------------------
constexpr uint32_t kRamMask = 0x1FFFFFu;

inline uint32_t ld32(Cpu& c, uint32_t a) {
    const uint32_t p = a & 0x1FFFFFFFu;
    if (p < 0x00800000u) [[likely]] {
        uint32_t v;
        std::memcpy(&v, c.ram + (p & kRamMask), 4);
        return v;
    }
    return bus_ld32(c, a);
}
inline uint32_t ld16(Cpu& c, uint32_t a) {
    const uint32_t p = a & 0x1FFFFFFFu;
    if (p < 0x00800000u) [[likely]] {
        uint16_t v;
        std::memcpy(&v, c.ram + (p & kRamMask), 2);
        return v;
    }
    return bus_ld16(c, a);
}
inline uint32_t ld8(Cpu& c, uint32_t a) {
    const uint32_t p = a & 0x1FFFFFFFu;
    if (p < 0x00800000u) [[likely]] return c.ram[p & kRamMask];
    return bus_ld8(c, a);
}
inline uint32_t ld16s(Cpu& c, uint32_t a) { return (uint32_t)(int32_t)(int16_t)ld16(c, a); }
inline uint32_t ld8s(Cpu& c, uint32_t a) { return (uint32_t)(int32_t)(int8_t)ld8(c, a); }

inline void st32(Cpu& c, uint32_t a, uint32_t v) {
    const uint32_t p = a & 0x1FFFFFFFu;
    if (p < 0x00800000u && !c.cache_isolated()) [[likely]] {
        std::memcpy(c.ram + (p & kRamMask), &v, 4);
        return;
    }
    bus_st32(c, a, v);
}
inline void st16(Cpu& c, uint32_t a, uint32_t v) {
    const uint32_t p = a & 0x1FFFFFFFu;
    if (p < 0x00800000u && !c.cache_isolated()) [[likely]] {
        const uint16_t h = (uint16_t)v;
        std::memcpy(c.ram + (p & kRamMask), &h, 2);
        return;
    }
    bus_st16(c, a, v);
}
inline void st8(Cpu& c, uint32_t a, uint32_t v) {
    const uint32_t p = a & 0x1FFFFFFFu;
    if (p < 0x00800000u && !c.cache_isolated()) [[likely]] {
        c.ram[p & kRamMask] = (uint8_t)v;
        return;
    }
    bus_st8(c, a, v);
}

// Unaligned word access (little endian semantics of the R3000A).
inline void op_lwl(Cpu& c, int rt, uint32_t a) {
    const uint32_t w = ld32(c, a & ~3u);
    const uint32_t cur = c.r[rt];
    uint32_t v;
    switch (a & 3) {
        case 0: v = (cur & 0x00FFFFFFu) | (w << 24); break;
        case 1: v = (cur & 0x0000FFFFu) | (w << 16); break;
        case 2: v = (cur & 0x000000FFu) | (w << 8); break;
        default: v = w; break;
    }
    if (rt) c.r[rt] = v;
}
inline void op_lwr(Cpu& c, int rt, uint32_t a) {
    const uint32_t w = ld32(c, a & ~3u);
    const uint32_t cur = c.r[rt];
    uint32_t v;
    switch (a & 3) {
        case 0: v = w; break;
        case 1: v = (cur & 0xFF000000u) | (w >> 8); break;
        case 2: v = (cur & 0xFFFF0000u) | (w >> 16); break;
        default: v = (cur & 0xFFFFFF00u) | (w >> 24); break;
    }
    if (rt) c.r[rt] = v;
}
inline void op_swl(Cpu& c, uint32_t a, uint32_t v) {
    const uint32_t al = a & ~3u;
    const uint32_t m = ld32(c, al);
    uint32_t w;
    switch (a & 3) {
        case 0: w = (m & 0xFFFFFF00u) | (v >> 24); break;
        case 1: w = (m & 0xFFFF0000u) | (v >> 16); break;
        case 2: w = (m & 0xFF000000u) | (v >> 8); break;
        default: w = v; break;
    }
    st32(c, al, w);
}
inline void op_swr(Cpu& c, uint32_t a, uint32_t v) {
    const uint32_t al = a & ~3u;
    const uint32_t m = ld32(c, al);
    uint32_t w;
    switch (a & 3) {
        case 0: w = v; break;
        case 1: w = (m & 0x000000FFu) | (v << 8); break;
        case 2: w = (m & 0x0000FFFFu) | (v << 16); break;
        default: w = (m & 0x00FFFFFFu) | (v << 24); break;
    }
    st32(c, al, w);
}

// ---- multiply / divide -------------------------------------------------------
inline void op_mult(Cpu& c, uint32_t a, uint32_t b) {
    const int64_t p = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
    c.lo = (uint32_t)p;
    c.hi = (uint32_t)((uint64_t)p >> 32);
}
inline void op_multu(Cpu& c, uint32_t a, uint32_t b) {
    const uint64_t p = (uint64_t)a * (uint64_t)b;
    c.lo = (uint32_t)p;
    c.hi = (uint32_t)(p >> 32);
}
inline void op_div(Cpu& c, uint32_t a, uint32_t b) {
    const int32_t n = (int32_t)a, d = (int32_t)b;
    if (d == 0) {             // R3000A results for division by zero
        c.hi = a;
        c.lo = n >= 0 ? 0xFFFFFFFFu : 1u;
    } else if (a == 0x80000000u && d == -1) {
        c.hi = 0;
        c.lo = 0x80000000u;
    } else {
        c.lo = (uint32_t)(n / d);
        c.hi = (uint32_t)(n % d);
    }
}
inline void op_divu(Cpu& c, uint32_t a, uint32_t b) {
    if (b == 0) {
        c.hi = a;
        c.lo = 0xFFFFFFFFu;
    } else {
        c.lo = a / b;
        c.hi = a % b;
    }
}

}  // namespace psx

// ---- per-block bookkeeping ---------------------------------------------------
#if defined(PSX_TRACE_BLOCKS)
#define PSX_BLOCK(c, addr, cost, n) \
    do { const uint32_t ic_ = (c).icache_fetch(addr, n); (c).cycles += (cost) + ic_; (c).stat_icache += ic_; \
         (c).stat_insns += (n); (c).pc = (addr); psx::trace_block(c, addr); } while (0)
namespace psx { void trace_block(Cpu& c, uint32_t addr); }
#else
#define PSX_BLOCK(c, addr, cost, n) ((c).cycles += (cost) + (c).icache_fetch(addr, n))
#endif

#define PSX_CHECK_EVENTS(c) \
    do { if ((c).cycles >= (c).next_event) [[unlikely]] (c).service_events(); } while (0)

#define PSX_RETURN(c, tgt) return
