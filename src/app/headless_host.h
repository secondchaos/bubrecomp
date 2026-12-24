// Host implementation without window/audio device: used for automated
// tests and frame dumps (frames are written as BMP files).
#pragma once

#include <cmath>

#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "app/input_script.h"
#include "psx/machine.h"

namespace app {

class HeadlessHost : public psx::Host {
public:
    uint64_t max_frames = 600;
    std::set<uint64_t> dump_frames;
    std::set<uint64_t> dump_vram;
    uint64_t dump_every = 0;
    uint64_t trace_from = 0;
    // frame numbers count from the first frame where RAM[sync_addr] == sync_value
    bool sync_enabled = false;
    uint32_t sync_addr = 0, sync_value = 0;
    std::set<uint64_t> dump_ram;
    std::vector<uint32_t> watch;
    // test aid: RAM words written once at the sync point
    std::vector<std::pair<uint32_t, uint32_t>> pokes;
    // {frame after the sync, address, value, or-mask instead of store}
    struct TimedPoke {
        int64_t frame;
        uint32_t addr, value;
        bool or_bits;
    };
    std::vector<TimedPoke> timed_pokes;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> poke_blobs;
    uint64_t ram_every = 0;
    std::string out_dir = ".";
    std::string wav_path;
    // audio level measured from this relative frame on (--expect-audio-from)
    int64_t audio_from = -1;
    double audio_sum_sq = 0;
    uint64_t audio_samples = 0;
    double audio_rms() const { return audio_samples ? std::sqrt(audio_sum_sq / (double)audio_samples) : 0.0; }
    InputScript script;

    void frame(psx::Machine& m) override;
    void audio(const int16_t* frames, size_t count) override;
    void poll_pads(psx::PadState& p1, psx::PadState& p2) override;
    bool quit_requested() override { return frame_ >= max_frames; }

    void finish();
    uint64_t frames() const { return frame_; }

private:
    uint64_t frame_ = 0;      // frames since start
    int64_t t0_ = -1;         // sync frame
    int64_t rel_frame_ = -1;
    std::vector<int16_t> audio_;
};

bool write_bmp(const std::string& path, int w, int h, const uint32_t* xrgb);

}  // namespace app
