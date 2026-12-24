// Motion Decoder (MDEC, 0x1F801820 / 0x1F801824): run-length/DCT
// macroblock decoding to 4/8/15/24-bit pixels, fed by DMA0 and read by DMA1.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

#include "psx/dma.h"

namespace psx {

class Mdec {
public:
    uint32_t read(uint32_t offset);
    void write(uint32_t offset, uint32_t v);

    // DMA0: RAM -> MDEC, DMA1: MDEC -> RAM
    class InPort : public DmaPort {
    public:
        explicit InPort(Mdec& m) : m_(m) {}
        void dma_to_device(const uint32_t* w, uint32_t n) override { for (uint32_t i = 0; i < n; i++) m_.write_param(w[i]); }
    private:
        Mdec& m_;
    };
    class OutPort : public DmaPort {
    public:
        explicit OutPort(Mdec& m) : m_(m) {}
        void dma_from_device(uint32_t* w, uint32_t n) override { for (uint32_t i = 0; i < n; i++) w[i] = m_.read_data(); }
        bool dma_block_ready(bool, uint32_t n) override { return m_.out_.size() >= n; }
        // The MDEC needs ~448 cycles per 8x8 block (6 blocks per colour
        // macroblock); output words therefore arrive at this rate.
        int64_t dma_cycles(uint32_t n, bool) override {
            const int words_per_mb = m_.depth_ == 2 ? 192 : m_.depth_ == 3 ? 128 : 16;
            const int cycles_per_mb = m_.depth_ >= 2 ? 448 * 6 : 448;
            return (int64_t)n * cycles_per_mb / words_per_mb;
        }
    private:
        Mdec& m_;
    };
    // Called when decoded output became available (DMA1 request).
    std::function<void()> on_output;
    std::function<int64_t()> now_;   // current CPU cycle (diagnostics)

    InPort in_port{*this};
    OutPort out_port{*this};

private:
    void write_param(uint32_t v);
    uint32_t read_data();
    void reset();
    void decode_macroblocks();
    bool decode_block(int16_t* blk, const uint8_t* qt);
    void idct(int16_t* blk);
    void yuv_to_rgb(int xx, int yy, const int16_t* cr, const int16_t* cb, const int16_t* y);
    void output_y(const int16_t* y);

    uint32_t command_ = 0;
    int remaining_ = 0;           // parameter words still expected
    enum class State { Idle, Decode, Quant, Scale } state_ = State::Idle;
    std::vector<uint16_t> in_;    // collected halfwords of the current command
    size_t in_pos_ = 0;
    std::deque<uint32_t> out_;
    uint8_t qt_y_[64]{}, qt_c_[64]{};
    int16_t scale_[64]{};
    bool enable_in_ = false, enable_out_ = false;
    int depth_ = 0;               // 0=4bit 1=8bit 2=24bit 3=15bit
    bool signed_ = false, bit15_ = false;
    int current_block_ = 4;
    int mb_count_ = 0;
    uint32_t pix_[256]{};         // 16x16 RGB888 macroblock
};

}  // namespace psx
