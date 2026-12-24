#include "psx/timers.h"

#include "core/log.h"

#include "psx/machine.h"
#include "psx/timing.h"

namespace psx {

namespace {
constexpr uint32_t M_SYNC_EN = 1u << 0;
constexpr uint32_t M_RESET_AT_TARGET = 1u << 3;
constexpr uint32_t M_IRQ_TARGET = 1u << 4;
constexpr uint32_t M_IRQ_FFFF = 1u << 5;
constexpr uint32_t M_IRQ_REPEAT = 1u << 6;
constexpr uint32_t M_IRQ_TOGGLE = 1u << 7;
constexpr uint32_t M_IRQ_N = 1u << 10;     // 0 = IRQ requested
constexpr uint32_t M_HIT_TARGET = 1u << 11;
constexpr uint32_t M_HIT_FFFF = 1u << 12;
constexpr uint32_t kIrqBits[3] = {irq::TMR0, irq::TMR1, irq::TMR2};
constexpr EventId kEvents[3] = {EventId::Timer0, EventId::Timer1, EventId::Timer2};
}  // namespace

uint64_t Timers::ticks_fp_per_cycle(int n) const {
    const uint32_t src = (c_[n].mode >> 8) & 3;
    switch (n) {
        case 0:
            if (src & 1) return (uint64_t)65536 * kGpuClockPal / ((uint64_t)dot_div_ * kCpuClock);
            return 65536;
        case 1:
            if (src & 1) return ((uint64_t)65536 << 16) / (uint64_t)m_.gpu.cycles_per_line_fp();
            return 65536;
        default:
            return (src & 2) ? 8192 : 65536;
    }
}

void Timers::sync(int n) {
    Counter& c = c_[n];
    const int64_t now = m_.cpu.cycles;
    if (now > c.base) {
        if (!c.paused) c.value_fp += (uint64_t)(now - c.base) * ticks_fp_per_cycle(n);
        c.base = now;
    }
}

uint32_t Timers::value(int n) {
    sync(n);
    return (uint32_t)(c_[n].value_fp >> 16) & 0xFFFF;
}

void Timers::schedule(int n) {
    Counter& c = c_[n];
    if (c.paused) {
        m_.scheduler.cancel(kEvents[n]);
        return;
    }
    const uint64_t cur = c.value_fp >> 16;
    // Next boundary: the target (reached when the counter becomes == target)
    // unless it has already been passed in this period, else the overflow.
    uint64_t at_tick = 0x10000;
    if (c.target != 0 && !c.target_done && cur < c.target + ((c.mode & M_RESET_AT_TARGET) ? 1u : 0u)) {
        at_tick = (c.mode & M_RESET_AT_TARGET) ? (uint64_t)c.target + 1 : (uint64_t)c.target;
        if (at_tick <= cur) at_tick = cur + 1;
    }
    const uint64_t need_fp = (at_tick << 16) - c.value_fp;
    const uint64_t rate = ticks_fp_per_cycle(n);
    const int64_t cycles = (int64_t)((need_fp + rate - 1) / rate);
    m_.scheduler.schedule(kEvents[n], c.base + (cycles > 0 ? cycles : 1));
}

void Timers::fire(int n, bool target_hit) {
    Counter& c = c_[n];
    const bool want = target_hit ? (c.mode & M_IRQ_TARGET) : (c.mode & M_IRQ_FFFF);
    if (!want) return;
    if (c.irq_fired && !(c.mode & M_IRQ_REPEAT)) return;   // one-shot mode
    c.irq_fired = true;
    if (c.mode & M_IRQ_TOGGLE) {
        c.mode ^= M_IRQ_N;
        if (!(c.mode & M_IRQ_N)) m_.irq.raise(kIrqBits[n]);
    } else {
        m_.irq.raise(kIrqBits[n]);   // short pulse: bit 10 reads back as 1
    }
}

void Timers::on_event(int n) {
    Counter& c = c_[n];
    sync(n);
    const uint64_t v = c.value_fp >> 16;
    if (c.target != 0 && !c.target_done && v >= c.target) {
        c.mode |= M_HIT_TARGET;
        fire(n, true);
        if (c.mode & M_RESET_AT_TARGET) {
            // counter wraps to 0 on the tick after reaching the target (also
            // when the event runs more than a period late)
            const uint64_t period_fp = ((uint64_t)c.target + 1) << 16;
            if (c.value_fp >= period_fp) c.value_fp %= period_fp;
        } else {
            c.target_done = true;
        }
    }
    if ((c.value_fp >> 16) >= 0x10000) {
        c.mode |= M_HIT_FFFF;
        fire(n, false);
        c.value_fp %= (uint64_t)0x10000 << 16;
        c.target_done = false;
    }
    schedule(n);
}

uint32_t Timers::read(uint32_t off) {
    const int n = (int)((off - 0x100) >> 4);
    if (n > 2) return 0;
    switch (off & 0xF) {
        case 0x0: return value(n);
        case 0x4: {
            sync(n);
            const uint32_t v = c_[n].mode;
            c_[n].mode &= ~(M_HIT_TARGET | M_HIT_FFFF);
            return v;
        }
        case 0x8: return c_[n].target;
    }
    return 0;
}

void Timers::write(uint32_t off, uint32_t v) {
    const int n = (int)((off - 0x100) >> 4);
    if (n > 2) return;
    Counter& c = c_[n];
    sync(n);
    LOG_TRACE("timers", "@%lld timer%d write %X <- %04X (value %04X mode %04X target %04X)", (long long)m_.cpu.cycles, n,
              off & 0xF, v, (unsigned)((c.value_fp >> 16) & 0xFFFF), c.mode, c.target);
    switch (off & 0xF) {
        case 0x0:
            c.value_fp = (uint64_t)(v & 0xFFFF) << 16;
            c.target_done = (v & 0xFFFF) >= c.target && c.target != 0;
            break;
        case 0x4:
            c.mode = (v & 0x3FF) | M_IRQ_N;
            c.value_fp = 0;
            c.target_done = false;
            c.irq_fired = false;
            // timer 2 sync modes 0 and 3 stop the counter
            c.paused = (n == 2 && (c.mode & M_SYNC_EN) && (((c.mode >> 1) & 3) == 0 || ((c.mode >> 1) & 3) == 3));
            break;
        case 0x8:
            c.target = v & 0xFFFF;
            c.target_done = (c.value_fp >> 16) >= c.target;
            break;
    }
    c.base = m_.cpu.cycles;
    schedule(n);
}

void Timers::on_vblank(bool start) {
    // Timer 1 synchronisation to vertical blank (sync modes 1 and 2 reset).
    Counter& c = c_[1];
    if (!start || !(c.mode & M_SYNC_EN)) return;
    const uint32_t sm = (c.mode >> 1) & 3;
    if (sm == 1 || sm == 2) {
        sync(1);
        c.value_fp = 0;
        c.target_done = false;
        schedule(1);
    }
}

}  // namespace psx
