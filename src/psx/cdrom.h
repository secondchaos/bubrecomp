// CD-ROM controller (0x1F801800..0x1F801803) emulated at register level:
// command/parameter/response FIFOs, interrupt queue, sector buffer with
// data FIFO + DMA channel 3, XA-ADPCM decoding and CD-DA playback.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

#include "psx/disc.h"
#include "psx/dma.h"

namespace psx {

class Machine;

class Cdrom : public DmaPort {
public:
    explicit Cdrom(Machine& m);

    void set_disc(Disc* disc) { disc_ = disc; }

    uint8_t read(uint32_t offset);
    uint8_t read_reg(uint32_t offset);
    void write(uint32_t offset, uint8_t v);

    // DmaPort (channel 3: CD -> RAM)
    void dma_from_device(uint32_t* words, uint32_t count) override;
    // bus time per word like the reference (1 + 8)
    int64_t dma_cycles(uint32_t count, bool) override { return (int64_t)count * 9; }

    void on_command_event();   // EventId::Cdrom
    void on_drive_event();     // EventId::CdromRead

    // Audio output towards the SPU (44.1 kHz stereo, volume matrix applied).
    bool pop_audio(int16_t& l, int16_t& r);
    size_t audio_queued() const { return audio_.size(); }

    // statistics
    uint64_t stat_sectors_ = 0, stat_dropped_ = 0, stat_int1_ = 0, stat_xa_ = 0;

private:
    struct Response {
        uint8_t irq = 0;
        std::vector<uint8_t> bytes;
        int64_t at = 0;   // earliest delivery time
    };

    void execute_command(uint8_t cmd);
    void queue_response(uint8_t irq, std::vector<uint8_t> bytes, int64_t delay);
    void deliver_next_response();
    void raise_if_enabled();
    uint8_t stat() const;
    uint8_t status_reg() const;
    void error_response(uint8_t code);

    void start_read(bool with_seek);
    void start_play(int track);
    void stop_drive(bool motor_off);
    void read_one_sector();
    void play_one_sector();
    void decode_xa(const uint8_t* sector);
    void push_cd_audio(int16_t l, int16_t r);

    int64_t sector_cycles() const;
    int64_t seek_cycles(int from, int to) const;

    Machine& m_;
    Disc* disc_ = nullptr;

    uint8_t index_ = 0;
    std::deque<uint8_t> params_;
    std::deque<uint8_t> response_;
    uint8_t irq_enable_ = 0x1F;   // the BIOS leaves all CD interrupts enabled after boot
    uint8_t irq_flag_ = 0;
    std::deque<Response> pending_;     // responses waiting for delivery
    bool busy_ = false;                // command being processed

    uint8_t mode_ = 0;
    uint8_t file_filter_ = 0, chan_filter_ = 0;
    bool muted_ = false;
    bool adpcm_muted_ = false;
    bool motor_on_ = true;
    bool paused_ = false;   // drive paused (resuming costs extra time)
    bool standby_ = false;  // holding after SeekL, hovering a few sectors around pos_
    bool shell_open_ = false;
    int seek_target_ = 0;              // LBA from Setloc
    bool setloc_pending_ = false;
    int pos_ = 0;                      // current head LBA

    enum class Drive { Idle, Seeking, Reading, Playing } drive_ = Drive::Idle;
    bool seek_then_play_ = false;
    int play_track_end_ = 0;
    int report_counter_ = 0;
    bool read_is_reads_ = false;

    // sector buffer delivered to the host
    std::array<uint8_t, 2352> last_sector_{};
    std::vector<uint8_t> data_fifo_;
    size_t data_pos_ = 0;
    std::deque<std::vector<uint8_t>> ready_sectors_;   // read, not yet requested
    bool data_requested_ = false;
    uint8_t last_header_[8]{};

    // audio
    struct XaState { int32_t prev[2][2]{}; } xa_;
    std::deque<int32_t> xa_ring_[2];    // decoded XA samples awaiting resampling
    int16_t xa_hist_[2][32]{};
    int xa_hist_pos_[2]{};
    int xa_phase_ = 0;      // resampler step (6 = 37.8 kHz, 3 = 18.9 kHz, 0 = idle)
    int xa_res_phase_ = 0;
    std::deque<std::pair<int16_t, int16_t>> audio_;
    uint8_t vol_ll_ = 0x80, vol_lr_ = 0, vol_rl_ = 0, vol_rr_ = 0x80;   // applied
    uint8_t pvol_ll_ = 0x80, pvol_lr_ = 0, pvol_rl_ = 0, pvol_rr_ = 0x80; // pending
};

}  // namespace psx
