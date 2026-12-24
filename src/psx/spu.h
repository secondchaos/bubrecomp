// Sound Processing Unit: 24 ADPCM voices with ADSR envelopes, volume
// sweeps, pitch modulation, noise, reverb, CD audio input, 512 KiB sound RAM,
// IRQ address and manual/DMA transfers. Produces 44.1 kHz stereo samples.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "psx/dma.h"

namespace psx {

class Machine;

class Spu : public DmaPort {
public:
    explicit Spu(Machine& m);

    uint16_t read(uint32_t offset);
    void write(uint32_t offset, uint16_t v);

    void dma_to_device(const uint32_t* words, uint32_t count) override;
    void dma_from_device(uint32_t* words, uint32_t count) override;
    // bus time per word like the reference (1 + 47 cycles of SPU bus overhead)
    int64_t dma_cycles(uint32_t count, bool) override { return (int64_t)count * 48; }

    // Generates samples up to the current CPU time (EventId::Spu).
    void on_event();
    void catch_up();

    // Output sink: receives interleaved stereo frames.
    std::function<void(const int16_t* frames, size_t count)> sink;

    const uint8_t* ram() const { return ram_.data(); }

private:
    struct Envelope {
        enum Phase { Off, Attack, Decay, Sustain, Release } phase = Off;
        int32_t level = 0;
        int32_t counter = 0;
    };
    struct Sweep {
        uint16_t reg = 0;
        int32_t level = 0;      // current volume (signed 16 bit)
        int32_t counter = 0;
    };
    struct Voice {
        Sweep vol[2];
        uint16_t pitch = 0;
        uint16_t start = 0;     // start address / 8
        uint16_t adsr_lo = 0, adsr_hi = 0;
        uint16_t repeat = 0;    // repeat address / 8
        bool repeat_written = false;
        Envelope env;
        uint32_t cur_addr = 0;  // byte address of the current ADPCM block
        uint32_t counter = 0;   // pitch counter (12.12)
        int16_t buf[28 + 3]{};  // decoded block + 3 history samples for interpolation
        int16_t hist[2]{};      // ADPCM filter history
        bool block_valid = false;
        uint8_t block_flags = 0;
        int32_t out = 0;        // last output (for pitch modulation of the next voice)
        bool key_on_pending = false;
    };

    void tick();                       // one 44.1 kHz sample
    void key_on(int v);
    void key_off(int v);
    void decode_block(Voice& vc);
    int32_t voice_sample(int v);
    void envelope_step(Voice& vc);
    static void sweep_step(Sweep& s);
    void check_irq(uint32_t addr);
    void reverb(int32_t in_l, int32_t in_r, int32_t& out_l, int32_t& out_r);
    int16_t rv_read(uint32_t rel8_or_addr, int32_t offset = 0) const;
    void rv_write(uint32_t addr, int32_t v);
    uint32_t rv_addr(int32_t offset) const;
    void update_noise();
    void write_capture(int buffer, int16_t v);

    Machine& m_;
    std::vector<uint8_t> ram_;
    Voice voices_[24];
    std::array<uint16_t, 0x200> regs_{};   // raw register mirror (byte offset / 2)

    Sweep main_vol_[2];
    int16_t reverb_vol_[2]{};
    uint32_t kon_ = 0, koff_ = 0, pmon_ = 0, non_ = 0, eon_ = 0, endx_ = 0;
    uint16_t reverb_base_ = 0;
    uint32_t reverb_cur_ = 0;
    uint16_t irq_addr_ = 0;
    uint16_t transfer_addr_reg_ = 0;
    uint32_t transfer_addr_ = 0;
    uint16_t spucnt_ = 0;
    uint16_t transfer_ctrl_ = 4;
    bool irq_flag_ = false;
    int16_t cd_vol_[2]{};
    int16_t ext_vol_[2]{};
    int16_t rv_[32]{};                 // reverb configuration registers

    // noise
    int32_t noise_level_ = 1;
    int32_t noise_timer_ = 0;

    // reverb resampling history
    int16_t rv_in_hist_[2][64]{};
    int16_t rv_out_hist_[2][64]{};
    int rv_hist_pos_ = 0;
    int32_t rv_last_out_[2]{};
    bool rv_odd_ = false;

    uint32_t capture_pos_ = 0;
    int64_t last_tick_cycle_ = 0;
    std::vector<int16_t> out_buf_;
};

}  // namespace psx
