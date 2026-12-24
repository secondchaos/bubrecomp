#include "psx/dma.h"

#include <cstring>
#include <vector>

#include "core/log.h"
#include "psx/machine.h"

namespace psx {

namespace {
constexpr uint32_t CHCR_TO_DEVICE = 1u << 0;
constexpr uint32_t CHCR_STEP_BACK = 1u << 1;
constexpr uint32_t CHCR_START = 1u << 24;
constexpr uint32_t CHCR_TRIGGER = 1u << 28;
}  // namespace

uint32_t Dma::read(uint32_t off) {
    if (off >= 0x80 && off < 0xF0) {
        const int ch = (int)((off - 0x80) >> 4);
        switch (off & 0xF) {
            case 0x0: return ch_[ch].madr;
            case 0x4: return ch_[ch].bcr;
            case 0x8: return ch_[ch].chcr;
            default: return 0;
        }
    }
    if (off == 0xF0) return dpcr_;
    if (off == 0xF4) return dicr_;
    return 0;
}

void Dma::write(uint32_t off, uint32_t v) {
    if (off >= 0x80 && off < 0xF0) {
        const int ch = (int)((off - 0x80) >> 4);
        switch (off & 0xF) {
            case 0x0: ch_[ch].madr = v & 0xFFFFFF; break;
            case 0x4: ch_[ch].bcr = v; break;
            case 0x8:
                if (ch == Otc) v = (v & 0x51000000u) | CHCR_STEP_BACK;
                ch_[ch].chcr = v;
                try_start(ch);
                break;
        }
        return;
    }
    if (off == 0xF0) {
        dpcr_ = v;
        for (int ch = 0; ch < 7; ch++) try_start(ch);
        return;
    }
    if (off == 0xF4) {
        // bits 24..30 are acknowledged by writing 1
        const uint32_t ack = v & 0x7F000000u;
        dicr_ = (dicr_ & 0x7F000000u & ~ack) | (v & 0x00FF803Fu);
        update_master_irq(false);
        return;
    }
}

void Dma::try_start(int ch) {
    Regs& r = ch_[ch];
    if (!(r.chcr & CHCR_START)) return;
    if (!((dpcr_ >> (ch * 4 + 3)) & 1)) return;   // channel not enabled
    const uint32_t sync = (r.chcr >> 9) & 3;
    if (sync == 0 && !(r.chcr & CHCR_TRIGGER) && ch != Otc) return;   // manual mode waits for trigger
    if (r.done_at >= 0) return;   // already running
    run(ch);
}

void Dma::run(int ch) {
    Regs& r = ch_[ch];
    DmaPort* port = ports_[ch] ? ports_[ch] : &null_port_;
    uint8_t* ram = m_.ram.data();
    const bool to_dev = r.chcr & CHCR_TO_DEVICE;
    const int32_t step = (r.chcr & CHCR_STEP_BACK) ? -4 : 4;
    const uint32_t sync = (r.chcr >> 9) & 3;
    int64_t cost = 0;
    r.chcr &= ~CHCR_TRIGGER;

    if (sync == 2) {
        // linked list (GPU): each node = header word (count << 24 | next) + words
        uint32_t addr = r.madr & 0x1FFFFC;
        int guard = 0;
        std::vector<uint32_t> words;
        while (true) {
            uint32_t hdr;
            std::memcpy(&hdr, ram + addr, 4);
            const uint32_t n = hdr >> 24;
            words.resize(n);
            for (uint32_t i = 0; i < n; i++) std::memcpy(&words[i], ram + ((addr + 4 + i * 4) & 0x1FFFFC), 4);
            if (n) port->dma_to_device(words.data(), n);
            cost += 1 + (n ? port->dma_cycles(n, true) : 0);
            if (hdr & 0x800000u) break;   // end marker (0xFFFFFF)
            addr = hdr & 0x1FFFFC;
            if (++guard > 200000) {
                LOG_WARN("dma", "linked list does not terminate");
                break;
            }
        }
        r.madr = 0x00FFFFFF;
    } else {
        uint32_t count;
        if (sync == 0) {
            count = r.bcr & 0xFFFF;
            if (count == 0) count = 0x10000;
        } else {
            uint32_t bs = r.bcr & 0xFFFF, ba = r.bcr >> 16;
            if (bs == 0) bs = 0x10000;
            count = bs * ba;
        }
        uint32_t addr = r.madr & 0x1FFFFC;
        if (ch == Otc) {
            for (uint32_t i = 0; i < count; i++) {
                const uint32_t v = (i == count - 1) ? 0x00FFFFFFu : ((addr - 4) & 0x1FFFFC);
                std::memcpy(ram + addr, &v, 4);
                addr = (addr - 4) & 0x1FFFFC;
            }
            cost = count;
        } else {
            std::vector<uint32_t> buf(count);
            if (to_dev) {
                uint32_t a = addr;
                for (uint32_t i = 0; i < count; i++) {
                    std::memcpy(&buf[i], ram + a, 4);
                    a = (a + step) & 0x1FFFFC;
                }
                port->dma_to_device(buf.data(), count);
                addr = a;
            } else {
                port->dma_from_device(buf.data(), count);
                uint32_t a = addr;
                for (uint32_t i = 0; i < count; i++) {
                    std::memcpy(ram + a, &buf[i], 4);
                    a = (a + step) & 0x1FFFFC;
                }
                addr = a;
            }
            cost = port->dma_cycles(count, to_dev);
        }
        if (sync == 1) {
            r.madr = addr;
            r.bcr &= 0xFFFF;   // block count reaches zero
        }
    }
    // The transfer has moved its data; the channel stays busy for the time
    // the bus would have been occupied, then signals completion.
    r.done_at = m_.cpu.cycles + (cost > 0 ? cost : 1);
    reschedule();
}

void Dma::reschedule() {
    int64_t t = Scheduler::kNever;
    for (const auto& r : ch_)
        if (r.done_at >= 0 && r.done_at < t) t = r.done_at;
    if (t != Scheduler::kNever) m_.scheduler.schedule(EventId::DmaOther, t);
    else m_.scheduler.cancel(EventId::DmaOther);
}

void Dma::complete_due(int64_t now) {
    for (int ch = 0; ch < 7; ch++)
        if (ch_[ch].done_at >= 0 && ch_[ch].done_at <= now) complete(ch);
    reschedule();
}

void Dma::complete(int ch) {
    Regs& r = ch_[ch];
    r.done_at = -1;
    r.chcr &= ~(CHCR_START | CHCR_TRIGGER);
    if (dicr_ & (1u << (16 + ch))) {
        dicr_ |= 1u << (24 + ch);
        update_master_irq(true);
    }
}

void Dma::update_master_irq(bool edge) {
    const bool force = dicr_ & (1u << 15);
    const bool master_en = dicr_ & (1u << 23);
    const bool any = ((dicr_ >> 24) & (dicr_ >> 16) & 0x7F) != 0;
    const bool was = dicr_ & 0x80000000u;
    const bool now = force || (master_en && any);
    if (now) dicr_ |= 0x80000000u;
    else dicr_ &= 0x7FFFFFFFu;
    if (now && (!was || edge)) m_.irq.raise(irq::DMA);
}

}  // namespace psx
