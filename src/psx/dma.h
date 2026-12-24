// DMA controller (7 channels, 0x1F801080..0x1F8010FF).
#pragma once

#include <cstdint>

namespace psx {

class Machine;

// Device side of a DMA channel.
class DmaPort {
public:
    virtual ~DmaPort() = default;
    virtual void dma_to_device(const uint32_t* words, uint32_t count) { (void)words; (void)count; }
    virtual void dma_from_device(uint32_t* words, uint32_t count) {
        for (uint32_t i = 0; i < count; i++) words[i] = 0;
    }
    // Block (sync mode 1) transfers only move a block when the device asserts
    // its DMA request; a channel waits otherwise and resumes on Dma::kick().
    virtual bool dma_block_ready(bool to_device, uint32_t words) { (void)to_device; (void)words; return true; }
    // Absolute CPU cycle until which the device is still busy processing
    // data it received (e.g. the GPU rasterizing); a transfer to the device
    // does not complete before that.
    virtual int64_t dma_busy_until() const { return 0; }
    // Estimated CPU cycles the transfer of `count` words occupies the bus.
    virtual int64_t dma_cycles(uint32_t count, bool to_device) { (void)to_device; return count; }
};

class Dma {
public:
    enum Channel { MdecIn = 0, MdecOut = 1, Gpu = 2, Cdrom = 3, Spu = 4, Pio = 5, Otc = 6 };

    explicit Dma(Machine& m) : m_(m) {}

    void attach(int channel, DmaPort* port) { ports_[channel] = port; }

    uint32_t read(uint32_t offset);
    // `mask` selects the byte lanes written (sub-word stores).
    void write(uint32_t offset, uint32_t v, uint32_t mask = 0xFFFFFFFFu);

    // A device signals that its DMA request line may have become active.
    void kick(int channel);

    // Completion of a running transfer (scheduled event).
    void complete(int channel);
    void complete_due(int64_t now);

    uint32_t madr(int ch) const { return ch_[ch].madr; }

private:
    struct Regs {
        uint32_t madr = 0, bcr = 0, chcr = 0;
        int64_t done_at = -1;   // cycle at which a running transfer completes
        bool waiting = false;   // block transfer paused until the device requests data
        int64_t cost = 0;       // accumulated bus time of the running transfer
    };
    void try_start(int ch);
    void sync_channel(int ch);   // completes a transfer whose time has passed
    void run(int ch);
    void update_master_irq(bool edge_from_channel);
    void reschedule();

    Machine& m_;
    Regs ch_[7]{};
    DmaPort* ports_[7]{};
    DmaPort null_port_;
    uint32_t dpcr_ = 0x07654321;
    uint32_t dicr_ = 0;
};

}  // namespace psx
