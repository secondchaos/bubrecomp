// Interrupt controller (I_STAT / I_MASK at 0x1F801070 / 0x1F801074).
#pragma once

#include <cstdint>
#include <functional>

namespace psx {

namespace irq {
constexpr uint32_t VBLANK = 1u << 0;
constexpr uint32_t GPU = 1u << 1;
constexpr uint32_t CDROM = 1u << 2;
constexpr uint32_t DMA = 1u << 3;
constexpr uint32_t TMR0 = 1u << 4;
constexpr uint32_t TMR1 = 1u << 5;
constexpr uint32_t TMR2 = 1u << 6;
constexpr uint32_t SIO0 = 1u << 7;
constexpr uint32_t SIO = 1u << 8;
constexpr uint32_t SPU = 1u << 9;
constexpr uint32_t PIO = 1u << 10;
}  // namespace irq

class InterruptController {
public:
    // Called whenever the pending state may have changed.
    std::function<void()> on_change;
    std::function<void(uint32_t)> trace;   // optional diagnostics hook

    void raise(uint32_t bits) {
        if (trace) trace(bits);
        stat_ |= bits;
        if (on_change) on_change();
    }
    bool pending() const { return (stat_ & mask_) != 0; }

    uint32_t stat() const { return stat_; }
    uint32_t mask() const { return mask_; }
    // Writing I_STAT acknowledges: bits written as 0 are cleared.
    void write_stat(uint32_t v) { stat_ &= v & 0x7FF; if (on_change) on_change(); }
    void write_mask(uint32_t v) { mask_ = v & 0x7FF; if (on_change) on_change(); }

private:
    uint32_t stat_ = 0;
    uint32_t mask_ = 0;
};

}  // namespace psx
