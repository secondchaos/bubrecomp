#include "psx/sio.h"

#include <algorithm>

#include "core/log.h"
#include "psx/machine.h"

namespace psx {

namespace {
constexpr int64_t kAckDelay = 0x40;   // byte end -> /ACK (Mednafen's gamepad)
constexpr int64_t kAckLength = 32;
constexpr int kScaleShift[4] = {0, 0, 4, 6};
}  // namespace

Sio0::Sio0(Machine& m) : m_(m) {
    m_.scheduler.set_handler(EventId::Sio, [this](int64_t) { on_event(); });
}

void Sio0::reset() {
    mode_ = ctrl_ = baud_ = 0;
    tx_pending_ = false;
    done_at_ = ack_at_ = ack_until_ = -1;
    rx_avail_ = false;
    rx_ = 0xFF;
    istat_ = false;
    pad_[0] = pad_[1] = Pad{};
    m_.scheduler.cancel(EventId::Sio);
}

int64_t Sio0::byte_cycles() const {
    const int64_t bit = std::max<int64_t>(0x20, ((int64_t)baud_ << kScaleShift[mode_ & 3]) & ~1LL);
    return 8 * bit;
}

void Sio0::set_irq() {
    if (!istat_) {
        istat_ = true;
        m_.irq.raise(irq::SIO0);
    }
}

void Sio0::deselect(int port) {
    pad_[port] = Pad{};
    ack_at_ = -1;
}

// The selected device receives `tx` and answers with the byte it had queued.
uint8_t Sio0::exchange(uint8_t tx, bool& ack) {
    ack = false;
    if (!(ctrl_ & 0x2)) return 0xFF;
    const int port = (ctrl_ >> 13) & 1;
    if (!pads_[port].connected) return 0xFF;
    Pad& p = pad_[port];
    uint8_t rx = 0xFF;
    if (p.out_count) {
        rx = p.out[p.out_pos++];
        p.out_count--;
    }
    switch (p.phase) {
        case 0:
            if (tx != 0x01) {
                p.phase = -1;   // addressed to the memory card
            } else {
                p.out[0] = 0x41;   // digital pad
                p.out_pos = 0;
                p.out_count = 1;
                p.phase = 1;
            }
            break;
        case 1:
            p.phase = 2;
            if (tx == 0x42) {
                const uint16_t inv = (uint16_t)~pads_[port].buttons;
                p.out[0] = 0x5A;
                p.out[1] = (uint8_t)(inv & 0xFF);
                p.out[2] = (uint8_t)(inv >> 8);
                p.out_pos = 0;
                p.out_count = 3;
            } else {
                p.phase = -1;
                p.out_count = 0;
            }
            break;
        default:
            break;
    }
    ack = p.out_count > 0;
    return rx;
}

void Sio0::finish_byte(int64_t end) {
    done_at_ = -1;
    bool ack = false;
    rx_ = exchange(tx_, ack);
    rx_avail_ = true;
    LOG_TRACE("sio", "@%lld tx %02X rx %02X%s", (long long)end, tx_, rx_, ack ? " ack" : "");
    if (ctrl_ & 0x400) set_irq();   // TX interrupt
    if (ctrl_ & 0x800) set_irq();   // RX interrupt
    if (ack) ack_at_ = end + kAckDelay;
    try_start(end);
}

void Sio0::try_start(int64_t now) {
    if (done_at_ >= 0 || !tx_pending_ || !(ctrl_ & 0x1)) return;
    tx_pending_ = false;
    done_at_ = now + byte_cycles();
}

void Sio0::update(int64_t now) {
    for (;;) {
        int64_t t = -1;
        bool ack_first = false;
        if (done_at_ >= 0 && done_at_ <= now) t = done_at_;
        if (ack_at_ >= 0 && ack_at_ <= now && (t < 0 || ack_at_ <= t)) {
            t = ack_at_;
            ack_first = true;
        }
        if (t < 0) break;
        if (ack_first) {
            ack_until_ = ack_at_ + kAckLength;
            ack_at_ = -1;
            if (ctrl_ & 0x1000) set_irq();   // DSR (/ACK) interrupt
        } else {
            finish_byte(t);
        }
    }
    reschedule();
}

void Sio0::reschedule() {
    int64_t t = Scheduler::kNever;
    if (done_at_ >= 0) t = std::min(t, done_at_);
    if (ack_at_ >= 0) t = std::min(t, ack_at_);
    if (t != Scheduler::kNever) m_.scheduler.schedule(EventId::Sio, t);
    else m_.scheduler.cancel(EventId::Sio);
    if (t != Scheduler::kNever) m_.cpu.next_event = std::min(m_.cpu.next_event, t);
}

void Sio0::on_event() { update(m_.cpu.cycles); }

uint32_t Sio0::read(uint32_t off) {
    const int64_t now = m_.cpu.cycles;
    update(now);
    switch (off & 0xE) {
        case 0x0: {
            const uint32_t v = rx_avail_ ? rx_ : 0xFF;
            rx_avail_ = false;
            return v * 0x01010101u;
        }
        case 0x4: {
            uint32_t s = 0;
            if (!tx_pending_ && done_at_ < 0) s |= 0x5;   // TX ready, TX finished
            if (rx_avail_) s |= 0x2;
            if (now < ack_until_) s |= 0x80;           // /ACK input level
            if (istat_) s |= 0x200;
            return s;
        }
        case 0x8: return mode_;
        case 0xA: return ctrl_;
        case 0xE: return baud_;
        default: return 0;
    }
}

void Sio0::write(uint32_t off, uint32_t v) {
    const int64_t now = m_.cpu.cycles;
    LOG_TRACE("sio", "@%lld write %X <- %04X", (long long)now, off, v);
    update(now);
    switch (off & 0xE) {
        case 0x0:
            tx_ = (uint8_t)v;
            tx_pending_ = true;
            break;
        case 0x8: mode_ = (uint16_t)(v & 0x013F); break;
        case 0xA: {
            const bool sel0 = selected(0), sel1 = selected(1);
            if (v & 0x40) {   // reset
                reset();
                break;
            }
            ctrl_ = (uint16_t)(v & 0x3F2F);
            if (v & 0x10) istat_ = false;   // acknowledge
            if (sel0 && !selected(0)) deselect(0);
            if (sel1 && !selected(1)) deselect(1);
            if (!(ctrl_ & 0x2)) ack_until_ = -1;
            break;
        }
        case 0xE: baud_ = (uint16_t)v; break;
        default: break;
    }
    try_start(now);
    reschedule();
}

}  // namespace psx
