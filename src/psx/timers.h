// Root counters (timers 0..2, 0x1F801100..0x1F80112F).
//
// Counters are evaluated lazily from the CPU cycle count; IRQs are
// scheduled at the exact cycle the counter reaches its target / 0xFFFF.
#pragma once

#include <cstdint>

namespace psx {

class Machine;

class Timers {
public:
    explicit Timers(Machine& m) : m_(m) {}

    uint32_t read(uint32_t offset);
    void write(uint32_t offset, uint32_t v);

    void on_event(int n);
    // Called by the GPU at the start/end of hblank/vblank for sync modes and
    // the hblank clock source of timer 1.
    void on_vblank(bool start);

    void set_dotclock_divider(int gpu_clocks_per_dot) { dot_div_ = gpu_clocks_per_dot; }

private:
    struct Counter {
        uint32_t mode = 0x400;
        uint32_t target = 0;
        // counter value at `base` (in source ticks with fractional part)
        uint64_t value_fp = 0;   // 16.16 fixed point ticks
        int64_t base = 0;
        bool paused = false;
        bool target_done = false;   // target already reached in this period
        bool irq_fired = false;     // for one-shot IRQ mode
    };
    uint64_t ticks_fp_per_cycle(int n) const;   // 16.16 ticks per CPU cycle
    void sync(int n);                           // bring value_fp up to now
    uint32_t value(int n);
    void schedule(int n);
    void fire(int n, bool target_hit);

    Machine& m_;
    Counter c_[3];
    int dot_div_ = 8;
};

}  // namespace psx
