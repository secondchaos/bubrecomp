#include "psx/dma.h"

#include <algorithm>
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

void Dma::sync_channel(int ch) {
    if (ch_[ch].done_at >= 0 && ch_[ch].done_at <= m_.cpu.cycles) complete(ch);
}

uint32_t Dma::read(uint32_t off) {
    if (off >= 0x80 && off < 0xF0) {
        const int ch = (int)((off - 0x80) >> 4);
        sync_channel(ch);
        switch (off & 0xF) {
            case 0x0: return ch_[ch].madr;
            case 0x4: return ch_[ch].bcr;
            case 0x8: return ch_[ch].chcr;
            default: return 0;
        }
    }
    if (off == 0xF0) return dpcr_;
    if (off == 0xF4) {
        for (int ch = 0; ch < 7; ch++) sync_channel(ch);
        LOG_TRACE("dma", "@%lld DICR read %08X", (long long)m_.cpu.cycles, dicr_);
        return dicr_;
    }
    return 0;
}

void Dma::write(uint32_t off, uint32_t v, uint32_t mask) {
    if (mask != 0xFFFFFFFFu && off != 0xF4) v = (read(off) & ~mask) | (v & mask);
    if (off >= 0x80 && off < 0xF0) {
        const int ch = (int)((off - 0x80) >> 4);
        switch (off & 0xF) {
            case 0x0: ch_[ch].madr = v & 0xFFFFFF; break;
            case 0x4: ch_[ch].bcr = v; break;
            case 0x8:
                if (ch == Otc) v = (v & 0x51000000u) | CHCR_STEP_BACK;
                ch_[ch].chcr = v;
                if (!(v & CHCR_START)) {
                    // stopping a channel cancels a paused or still running transfer
                    ch_[ch].waiting = false;
                    if (ch_[ch].done_at >= 0) {
                        ch_[ch].done_at = -1;
                        reschedule();
                    }
                }
                LOG_TRACE("dma", "@%lld ch%d CHCR=%08X MADR=%08X BCR=%08X DPCR=%08X", (long long)m_.cpu.cycles, ch, v, ch_[ch].madr, ch_[ch].bcr, dpcr_);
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
        LOG_TRACE("dma", "@%lld DICR write %08X (was %08X)", (long long)m_.cpu.cycles, v, dicr_);
        // bits 24..30 are acknowledged by writing 1 (only if that byte is written)
        const uint32_t ack = v & mask & 0x7F000000u;
        const uint32_t ctrl_mask = mask & 0x00FF803Fu;
        dicr_ = (dicr_ & 0x7F000000u & ~ack) | (dicr_ & 0x00FF803Fu & ~ctrl_mask) | (v & ctrl_mask);
        update_master_irq(false);
        return;
    }
}

void Dma::try_start(int ch) {
    sync_channel(ch);
    Regs& r = ch_[ch];
    if (!(r.chcr & CHCR_START)) return;
    if (!((dpcr_ >> (ch * 4 + 3)) & 1)) return;   // channel not enabled
    const uint32_t sync = (r.chcr >> 9) & 3;
    if (sync == 0 && !(r.chcr & CHCR_TRIGGER) && ch != Otc) return;   // manual mode waits for trigger
    if (r.done_at >= 0 || r.waiting) return;   // already running
    r.cost = 0;
    run(ch);
}

void Dma::kick(int ch) {
    if (ch_[ch].waiting) {
        ch_[ch].waiting = false;
        run(ch);
    }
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
    } else if (sync == 1 && ch != Otc) {
        // block mode: one block per device request
        uint32_t bs = r.bcr & 0xFFFF;
        if (bs == 0) bs = 0x10000;
        std::vector<uint32_t> buf(bs);
        uint32_t addr = r.madr & 0x1FFFFC;
        while ((r.bcr >> 16) != 0) {
            if (!port->dma_block_ready(to_dev, bs)) {
                r.waiting = true;
                r.madr = addr;
                return;
            }
            if (to_dev) {
                for (uint32_t i = 0; i < bs; i++) {
                    std::memcpy(&buf[i], ram + addr, 4);
                    addr = (addr + step) & 0x1FFFFC;
                }
                port->dma_to_device(buf.data(), bs);
            } else {
                port->dma_from_device(buf.data(), bs);
                for (uint32_t i = 0; i < bs; i++) {
                    std::memcpy(ram + addr, &buf[i], 4);
                    addr = (addr + step) & 0x1FFFFC;
                }
            }
            r.cost += port->dma_cycles(bs, to_dev);
            r.bcr = (r.bcr & 0xFFFF) | (((r.bcr >> 16) - 1) << 16);
            r.madr = addr;
        }
        cost = r.cost;
    } else {
        uint32_t count = r.bcr & 0xFFFF;
        if (count == 0) count = 0x10000;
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
            } else {
                port->dma_from_device(buf.data(), count);
                uint32_t a = addr;
                for (uint32_t i = 0; i < count; i++) {
                    std::memcpy(ram + a, &buf[i], 4);
                    a = (a + step) & 0x1FFFFC;
                }
            }
            cost = port->dma_cycles(count, to_dev);
        }
    }
    // The transfer has moved its data; the channel stays busy for the time
    // the bus would have been occupied, then signals completion.
    r.done_at = m_.cpu.cycles + (cost > 0 ? cost : 1);
    if (to_dev) r.done_at = std::max(r.done_at, port->dma_busy_until());
    // The DMA controller owns the bus: the CPU is halted until manual-mode
    // transfers (OTC, CD-ROM) and GPU block transfers have finished, like the
    // reference (a GPU block transfer that waits mid-block for the GPU to
    // accept data keeps the CPU halted); linked lists and the SPU/MDEC run
    // beside the CPU.
    if (sync == 0 || (ch == Gpu && sync == 1)) m_.cpu.cycles = std::max(m_.cpu.cycles, r.done_at);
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
    LOG_TRACE("dma", "@%lld ch%d complete (due %lld)", (long long)m_.cpu.cycles, ch, (long long)r.done_at);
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
