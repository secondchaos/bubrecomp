#include "platform/audio_out.h"

#include <algorithm>
#include <cstring>

#include "core/log.h"

namespace platform {

AudioOut::AudioOut(int latency_ms, int volume_percent) {
    volume_.store(volume_percent);
    cap_frames_ = 44100;   // one second
    ring_.assign(cap_frames_ * 2, 0);
    target_frames_ = (size_t)std::clamp(latency_ms, 20, 500) * 44100 / 1000;
    SDL_AudioSpec want{}, have{};
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = &AudioOut::callback;
    want.userdata = this;
    dev_ = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!dev_) {
        LOG_WARN("audio", "cannot open audio device: %s (continuing without sound)", SDL_GetError());
        return;
    }
    LOG_INFO("audio", "audio device: %d Hz, %d channels, buffer %d", have.freq, have.channels, have.samples);
    SDL_PauseAudioDevice(dev_, 0);
}

AudioOut::~AudioOut() {
    if (dev_) SDL_CloseAudioDevice(dev_);
}

size_t AudioOut::buffered() const {
    return write_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire);
}

void AudioOut::clear() { read_.store(write_.load()); }

void AudioOut::push(const int16_t* frames, size_t count) {
    if (!dev_) return;
    size_t w = write_.load(std::memory_order_relaxed);
    const size_t r = read_.load(std::memory_order_acquire);
    for (size_t i = 0; i < count; i++) {
        if (w - r >= cap_frames_) break;   // overflow: drop
        const size_t idx = (w % cap_frames_) * 2;
        ring_[idx] = frames[i * 2];
        ring_[idx + 1] = frames[i * 2 + 1];
        w++;
    }
    write_.store(w, std::memory_order_release);
}

void AudioOut::fill(int16_t* out, size_t frames) {
    size_t r = read_.load(std::memory_order_relaxed);
    const size_t w = write_.load(std::memory_order_acquire);
    size_t avail = w - r;
    // Keep latency bounded: if far too much is queued (e.g. after a stall of
    // the video output), skip ahead.
    if (avail > target_frames_ * 3) {
        r = w - target_frames_;
        avail = target_frames_;
    }
    const int vol = volume_.load();
    for (size_t i = 0; i < frames; i++) {
        if (avail > 0) {
            const size_t idx = (r % cap_frames_) * 2;
            last_[0] = ring_[idx];
            last_[1] = ring_[idx + 1];
            r++;
            avail--;
        } else {
            // underrun: decay the last sample to avoid clicks
            last_[0] = (int16_t)(last_[0] * 31 / 32);
            last_[1] = (int16_t)(last_[1] * 31 / 32);
        }
        out[i * 2] = (int16_t)(last_[0] * vol / 100);
        out[i * 2 + 1] = (int16_t)(last_[1] * vol / 100);
    }
    read_.store(r, std::memory_order_release);
}

void AudioOut::callback(void* user, Uint8* stream, int len) {
    static_cast<AudioOut*>(user)->fill(reinterpret_cast<int16_t*>(stream), (size_t)len / 4);
}

}  // namespace platform
