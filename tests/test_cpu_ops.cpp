// Semantics of the instruction helpers used by recompiled code.
#include "psx/machine.h"
#include "recomp/generated_api.h"
#include "test_framework.h"

using namespace psx;

namespace {

struct Fixture {
    Machine m{nullptr};
    Cpu& c = m.cpu;
};

}  // namespace

TEST(div_by_zero_and_overflow) {
    Fixture f;
    op_div(f.c, 5, 0);
    CHECK_EQ(f.c.lo, 0xFFFFFFFFu);
    CHECK_EQ(f.c.hi, 5u);
    op_div(f.c, (uint32_t)-5, 0);
    CHECK_EQ(f.c.lo, 1u);
    op_div(f.c, 0x80000000u, 0xFFFFFFFFu);
    CHECK_EQ(f.c.lo, 0x80000000u);
    CHECK_EQ(f.c.hi, 0u);
    op_divu(f.c, 7, 0);
    CHECK_EQ(f.c.lo, 0xFFFFFFFFu);
    CHECK_EQ(f.c.hi, 7u);
    op_div(f.c, (uint32_t)-7, 2);
    CHECK_EQ((int32_t)f.c.lo, -3);
    CHECK_EQ((int32_t)f.c.hi, -1);
}

TEST(mult_signed_unsigned) {
    Fixture f;
    op_mult(f.c, (uint32_t)-2, 3);
    CHECK_EQ(f.c.lo, (uint32_t)-6);
    CHECK_EQ(f.c.hi, 0xFFFFFFFFu);
    op_multu(f.c, 0xFFFFFFFFu, 2);
    CHECK_EQ(f.c.lo, 0xFFFFFFFEu);
    CHECK_EQ(f.c.hi, 1u);
}

TEST(unaligned_lwl_lwr_swl_swr) {
    Fixture f;
    st32(f.c, 0x80001000, 0x44332211);
    st32(f.c, 0x80001004, 0x88776655);
    // lwl/lwr pair loads an unaligned word at 0x80001001
    f.c.r[8] = 0;
    op_lwr(f.c, 8, 0x80001001);
    op_lwl(f.c, 8, 0x80001004);
    CHECK_EQ(f.c.r[8], 0x55443322u);
    // swl/swr pair stores it back at 0x80001002
    op_swr(f.c, 0x80001002, 0xAABBCCDD);
    op_swl(f.c, 0x80001005, 0xAABBCCDD);
    CHECK_EQ(ld32(f.c, 0x80001000), 0xCCDD2211u);
    CHECK_EQ(ld32(f.c, 0x80001004), 0x8877AABBu);
}

TEST(memory_mirrors_and_scratchpad) {
    Fixture f;
    st32(f.c, 0x00001234 & ~3u, 0xCAFEBABE);
    CHECK_EQ(ld32(f.c, 0x80001234 & ~3u), 0xCAFEBABEu);
    CHECK_EQ(ld32(f.c, 0xA0001234 & ~3u), 0xCAFEBABEu);
    CHECK_EQ(ld32(f.c, 0x80201234 & ~3u), 0xCAFEBABEu);   // 2 MiB mirror
    st16(f.c, 0x1F800010, 0xBEEF);
    CHECK_EQ(ld16(f.c, 0x1F800010), 0xBEEFu);
    CHECK_EQ(ld8s(f.c, 0x1F800011), 0xFFFFFFBEu);
}

TEST(cache_isolation_blocks_ram_writes) {
    Fixture f;
    st32(f.c, 0x80002000, 1);
    f.c.sr |= SR_ISC;
    st32(f.c, 0x80002000, 2);
    f.c.sr &= ~SR_ISC;
    CHECK_EQ(ld32(f.c, 0x80002000), 1u);
}

TEST(timer_counts_system_clock) {
    Fixture f;
    f.m.timers.write(0x124, 0x0000);   // timer 2, sysclock, free running
    f.c.cycles += 1000;
    CHECK_EQ(f.m.timers.read(0x120), 1000u);
    f.m.timers.write(0x124, 0x0200);   // sysclock / 8
    f.c.cycles += 800;
    CHECK_EQ(f.m.timers.read(0x120), 100u);
}

TEST(bios_malloc_matches_kernel_layout) {
    Fixture f;
    f.m.bios.reset();
    // InitHeap(0x80100000, 0x1000) then two allocations and a free
    f.c.r[4] = 0x80100000;
    f.c.r[5] = 0x1000;
    f.c.r[9] = 0x39;
    f.m.bios.call_vector(f.c, 0xA0);
    f.c.r[4] = 10;
    f.c.r[9] = 0x33;
    f.m.bios.call_vector(f.c, 0xA0);
    const uint32_t a = f.c.r[2];
    f.c.r[4] = 20;
    f.c.r[9] = 0x33;
    f.m.bios.call_vector(f.c, 0xA0);
    const uint32_t b = f.c.r[2];
    // the first block header replaces the initial end marker at the heap
    // start; sizes are rounded to 4
    CHECK_EQ(a, 0x80100004u);
    CHECK_EQ(b, a + 12 + 4);
    CHECK_EQ(ld32(f.c, a - 4), 12u);           // used block header
    f.c.r[4] = a;
    f.c.r[9] = 0x34;
    f.m.bios.call_vector(f.c, 0xA0);
    CHECK_EQ(ld32(f.c, a - 4), 13u);           // free bit set
}

TEST(bios_rand_lcg) {
    Fixture f;
    f.m.bios.reset();
    f.c.r[4] = 1;
    f.c.r[9] = 0x30;   // srand(1)
    f.m.bios.call_vector(f.c, 0xA0);
    f.c.r[9] = 0x2F;
    f.m.bios.call_vector(f.c, 0xA0);
    CHECK_EQ(f.c.r[2], ((1u * 0x41C64E6Du + 0x3039u) >> 16) & 0x7FFFu);
}

TEST(icache_timing_model) {
    Fixture f;
    Cpu& c = f.c;
    c.icache_flush();
    // cold: two lines, fill from word 1 (3+3) and from word 0 (3+4)
    CHECK_EQ(c.icache_fetch(0x80010004u, 5), 13u);
    CHECK_EQ(c.icache_fetch(0x80010004u, 5), 0u);       // hot
    CHECK_EQ(c.icache_fetch(0x80010000u, 1), 7u);       // word 0 was never filled
    CHECK_EQ(c.icache_fetch(0x80010000u, 8), 0u);
    CHECK_EQ(c.icache_fetch(0x80011000u, 1), 7u);       // same index, other tag: evicts
    CHECK_EQ(c.icache_fetch(0x80010000u, 1), 7u);
    CHECK_EQ(c.icache_fetch(0xA0010000u, 3), 12u);      // KSEG1 is uncached
    c.icache_on = false;
    CHECK_EQ(c.icache_fetch(0x80010000u, 2), 8u);
}

TEST(sio_digital_pad_protocol) {
    Fixture f;
    Sio0& s = f.m.sio;
    PadState p1, p2;
    p1.connected = true;
    p1.buttons = 0x0008;   // Start
    p2.connected = false;
    s.set_pads(p1, p2);
    s.write(0xE, 0x88);
    s.write(0x8, 0x0D);
    s.write(0xA, 0x1003);   // TX enable, select port 1, /ACK interrupt
    const uint8_t tx[5] = {0x01, 0x42, 0x00, 0x00, 0x00};
    const uint8_t expect[5] = {0xFF, 0x41, 0x5A, 0xF7, 0xFF};
    for (int i = 0; i < 5; i++) {
        s.write(0x0, tx[i]);
        CHECK_EQ(s.read(0x4) & 0x2, 0u);    // still shifting
        f.c.cycles += 8 * 0x88;
        CHECK((s.read(0x4) & 0x2) != 0);    // byte received
        CHECK_EQ(s.read(0x0) & 0xFF, (uint32_t)expect[i]);
        f.c.cycles += 0x40;
        const bool ack = (s.read(0x4) & 0x80) != 0;
        CHECK_EQ(ack, i < 4);                // no /ACK after the last byte
        CHECK_EQ((s.read(0x4) & 0x200) != 0, i < 4);
        s.write(0xA, 0x1013);                // acknowledge
        f.c.cycles += 64;
    }
    // port 2 is empty: no answer, no /ACK
    s.write(0xA, 0x3003);
    s.write(0x0, 0x01);
    f.c.cycles += 8 * 0x88 + 0x40;
    CHECK_EQ(s.read(0x0) & 0xFF, 0xFFu);
    CHECK_EQ(s.read(0x4) & 0x80, 0u);
}

TEST(timer_survives_late_event) {
    // A timer event that runs more than a period late (the CPU was halted by
    // a long DMA) must keep the counter periodic: it once stopped timer 2 and
    // with it the music sequencer.
    Fixture f;
    Timers& t = f.m.timers;
    t.write(0x128, 0x89D0);              // timer 2 target
    t.write(0x124, 0x0258);              // sysclk/8, IRQ on target, repeat, reset at target
    f.c.cycles += 0x89D0 * 8 * 3 + 12345; // three periods without servicing
    t.on_event(2);
    CHECK(t.read(0x120) < 0x89D0);
    // the next deadline lies within one period (it used to overflow to "never")
    const int64_t next = f.m.scheduler.deadline(EventId::Timer2);
    CHECK(next > f.c.cycles && next <= f.c.cycles + 0x89D1 * 8);
    f.m.irq.write_stat(0);
    f.c.cycles = next;
    t.on_event(2);
    CHECK((f.m.irq.stat() & irq::TMR2) != 0);
}
