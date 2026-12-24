// Host implementation without window/audio device: used for automated
// tests and frame dumps (frames are written as BMP files).
#pragma once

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
    std::string out_dir = ".";
    std::string wav_path;
    InputScript script;

    void frame(psx::Machine& m) override;
    void audio(const int16_t* frames, size_t count) override;
    void poll_pads(psx::PadState& p1, psx::PadState& p2) override;
    bool quit_requested() override { return frame_ >= max_frames; }

    void finish();
    uint64_t frames() const { return frame_; }

private:
    uint64_t frame_ = 0;
    std::vector<int16_t> audio_;
};

bool write_bmp(const std::string& path, int w, int h, const uint32_t* xrgb);

}  // namespace app
