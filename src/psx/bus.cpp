// Slow path of the guest memory map: everything except plain main RAM.
#include <cstring>
#include <set>

#include "core/log.h"
#include "psx/machine.h"
#include "recomp/generated_api.h"

namespace psx {

namespace {

enum class Width { B8 = 1, B16 = 2, B32 = 4 };

void warn_once(uint32_t addr, const char* what) {
    static std::set<uint32_t> seen;
    if (seen.insert(addr).second) LOG_WARN("bus", "%s at %08X", what, addr);
}

constexpr int kRamLoadBusCycles = 3;

// Bus cycles of an I/O read (Mednafen's PSX_MemRead / PSX_ReadCost).
int io_read_cycles(uint32_t p, int bytes) {
    if (p >= 0x1F801C00u && p <= 0x1F801FFFu) return bytes == 4 ? 36 : 16;   // SPU
    if (p >= 0x1F801800u && p <= 0x1F80180Fu) return bytes == 1 ? 6 : bytes == 2 ? 12 : 24;   // CD-ROM
    return 1;
}

uint32_t io_read(Machine& m, uint32_t p, Width w) {
    const uint32_t off = p - 0x1F801000;
    if (off < 0x24) return m.mem_ctrl[off / 4];
    if (off == 0x60) return m.ram_size_reg;
    if (off >= 0x40 && off < 0x50) {
        const uint32_t v = m.sio.read(off - 0x40);
        return (p & 1) ? (v >> 8) : v;
    }
    if (off >= 0x50 && off < 0x60) return off == 0x54 ? 0x00000005 : 0;   // SIO1: idle
    if (off == 0x70) return m.irq.stat();
    if (off == 0x74) return m.irq.mask();
    if (off >= 0x80 && off < 0x100) {
        const uint32_t v = m.dma.read(off & ~3u);
        return v >> ((p & 3) * 8);
    }
    if (off >= 0x100 && off < 0x130) return m.timers.read(off & ~3u);
    if (off >= 0x800 && off < 0x804) {
        if (w == Width::B8) return m.cdrom.read(off - 0x800);
        if (w == Width::B16) return m.cdrom.read(off - 0x800) | (m.cdrom.read(off - 0x800) << 8);
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= (uint32_t)m.cdrom.read(off - 0x800) << (8 * i);
        return v;
    }
    if (off == 0x810) return m.gpu.read_data();
    if (off == 0x814) return m.gpu.read_status();
    if (off == 0x820 || off == 0x824) return m.mdec.read(off - 0x820);
    if (off >= 0xC00 && off < 0x1000) {
        if (w == Width::B32) return m.spu.read(off - 0xC00) | ((uint32_t)m.spu.read(off - 0xC00 + 2) << 16);
        const uint32_t v = m.spu.read((off - 0xC00) & ~1u);
        return (p & 1) ? (v >> 8) : v;
    }
    if (off >= 0x1000 && off < 0x1100) return 0;   // expansion 2 / DTL debug
    warn_once(p, "unhandled I/O read");
    return 0;
}

void io_write(Machine& m, uint32_t p, uint32_t v, Width w) {
    const uint32_t off = p - 0x1F801000;
    if (off < 0x24) { m.mem_ctrl[off / 4] = v; return; }
    if (off == 0x60) { m.ram_size_reg = v; return; }
    if (off == 0x70) { m.irq.write_stat(v); return; }
    if (off == 0x74) { m.irq.write_mask(v); return; }
    if (off >= 0x80 && off < 0x100) {
        // sub-word writes only affect their own byte lanes
        const uint32_t reg = off & ~3u;
        const uint32_t shift = (p & 3) * 8;
        const uint32_t mask = w == Width::B32 ? 0xFFFFFFFFu : ((w == Width::B8 ? 0xFFu : 0xFFFFu) << shift);
        m.dma.write(reg, (v << shift) & mask, mask);
        return;
    }
    if (off >= 0x100 && off < 0x130) { m.timers.write(off & ~3u, v); return; }
    if (off >= 0x800 && off < 0x804) {
        m.cdrom.write(off - 0x800, (uint8_t)v);
        return;
    }
    if (off == 0x810) { m.gpu.write_gp0(v); return; }
    if (off == 0x814) { m.gpu.write_gp1(v); return; }
    if (off == 0x820 || off == 0x824) { m.mdec.write(off - 0x820, v); return; }
    if (off >= 0xC00 && off < 0x1000) {
        if (w == Width::B32) {
            m.spu.write(off - 0xC00, (uint16_t)v);
            m.spu.write(off - 0xC00 + 2, (uint16_t)(v >> 16));
        } else {
            m.spu.write((off - 0xC00) & ~1u, (uint16_t)v);
        }
        return;
    }
    if (off >= 0x40 && off < 0x50) {
        m.sio.write((off - 0x40) & ~1u, (p & 1) ? (v << 8) : v);
        return;
    }
    if (off >= 0x50 && off < 0x60) return;   // SIO1 (serial cable): not connected
    if (off >= 0x1000 && off < 0x1100) return;   // POST / expansion 2
    warn_once(p, "unhandled I/O write");
}

template <Width W>
uint32_t read_slow(Cpu& c, uint32_t a) {
    Machine& m = *c.m;
    if (a >= 0xFFFE0000u) return a == 0xFFFE0130u ? m.cache_ctrl : 0;
    const uint32_t p = a & 0x1FFFFFFFu;
    const int n = (int)W;
    if (p < 0x00800000u) {
        uint32_t v = 0;
        std::memcpy(&v, c.ram + (p & kRamMask), n);
        return v;
    }
    // The recompiler charged every load as a main RAM load (3 bus cycles,
    // timing.h); correct the bus part for the other regions like the
    // reference (scratchpad: no latency, most I/O 1 cycle, CD 6, SPU 16).
    if ((p & 0xFFFFFC00u) == 0x1F800000u) {
        c.cycles -= kRamLoadBusCycles + 2;
        uint32_t v = 0;
        std::memcpy(&v, c.scratch + (p & 0x3FF), n);
        return v;
    }
    if (p >= 0x1F801000u && p < 0x1F803000u) {
        c.cycles += io_read_cycles(p, n) - kRamLoadBusCycles;
        if (p >= 0x1F801C00u) m.spu.catch_up();
        uint32_t v = io_read(m, p, W);
        if (W == Width::B8) v &= 0xFF;
        if (W == Width::B16) v &= 0xFFFF;
        return v;
    }
    if (p >= 0x1FC00000u && p < 0x1FC80000u) {
        uint32_t v = 0;
        std::memcpy(&v, m.bios_rom.data() + (p - 0x1FC00000u), n);
        return v;
    }
    if (p >= 0x1F000000u && p < 0x1F800000u) return W == Width::B32 ? 0xFFFFFFFFu : (W == Width::B16 ? 0xFFFF : 0xFF);
    warn_once(a, "read from unmapped address");
    return 0;
}

template <Width W>
void write_slow(Cpu& c, uint32_t a, uint32_t v) {
    Machine& m = *c.m;
    if (a >= 0xFFFE0000u) {
        if (a == 0xFFFE0130u) {
            m.cache_ctrl = v;
            c.icache_on = (v & 0x800) != 0;
        }
        return;
    }
    const uint32_t p = a & 0x1FFFFFFFu;
    const int n = (int)W;
    if (p < 0x00800000u) {
        if (c.cache_isolated()) return;   // writes go to the (unemulated) cache
        std::memcpy(c.ram + (p & kRamMask), &v, n);
        return;
    }
    if ((p & 0xFFFFFC00u) == 0x1F800000u) {
        std::memcpy(c.scratch + (p & 0x3FF), &v, n);
        return;
    }
    if (p >= 0x1F801000u && p < 0x1F803000u) {
        if (p >= 0x1F801C00u) m.spu.catch_up();
        io_write(m, p, v, W);
        return;
    }
    if (p >= 0x1FC00000u && p < 0x1FC80000u) return;
    warn_once(a, "write to unmapped address");
}

}  // namespace

uint32_t bus_ld32(Cpu& c, uint32_t a) { return read_slow<Width::B32>(c, a); }
uint32_t bus_ld16(Cpu& c, uint32_t a) { return read_slow<Width::B16>(c, a); }
uint32_t bus_ld8(Cpu& c, uint32_t a) { return read_slow<Width::B8>(c, a); }
void bus_st32(Cpu& c, uint32_t a, uint32_t v) { write_slow<Width::B32>(c, a, v); }
void bus_st16(Cpu& c, uint32_t a, uint32_t v) { write_slow<Width::B16>(c, a, v & 0xFFFF); }
void bus_st8(Cpu& c, uint32_t a, uint32_t v) { write_slow<Width::B8>(c, a, v & 0xFF); }

}  // namespace psx
