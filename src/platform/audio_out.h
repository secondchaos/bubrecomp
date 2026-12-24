// SDL audio output fed from the emulation thread via a lock-free ring buffer.
#pragma once

#include <SDL.h>

#include <atomic>
#include <cstdint>
#include <vector>

namespace platform {

class AudioOut {
public:
    AudioOut(int latency_ms, int volume_percent);
    ~AudioOut();
    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    bool ok() const { return dev_ != 0; }
    // Called from the emulation thread: interleaved stereo frames at 44.1 kHz.
    void push(const int16_t* frames, size_t count);
    void set_volume(int percent) { volume_.store(percent); }
    int volume() const { return volume_.load(); }
    size_t buffered() const;
    size_t target() const { return target_frames_; }
    void clear();

private:
    static void callback(void* user, Uint8* stream, int len);
    void fill(int16_t* out, size_t frames);

    SDL_AudioDeviceID dev_ = 0;
    std::vector<int16_t> ring_;         // stereo frames * 2
    size_t cap_frames_ = 0;
    std::atomic<size_t> read_{0}, write_{0};
    std::atomic<int> volume_{100};
    size_t target_frames_ = 0;
    int16_t last_[2]{};
};

}  // namespace platform
