#include "app/headless_host.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "core/log.h"

namespace app {

bool write_bmp(const std::string& path, int w, int h, const uint32_t* px) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const int row = w * 3, pad = (4 - row % 4) % 4;
    const uint32_t size = 54 + (uint32_t)(row + pad) * (uint32_t)h;
    uint8_t hdr[54] = {'B', 'M'};
    auto put32 = [&](int off, uint32_t v) { std::memcpy(hdr + off, &v, 4); };
    put32(2, size);
    put32(10, 54);
    put32(14, 40);
    put32(18, (uint32_t)w);
    put32(22, (uint32_t)h);
    hdr[26] = 1;
    hdr[28] = 24;
    std::fwrite(hdr, 1, 54, f);
    std::vector<uint8_t> line((size_t)row + pad, 0);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            const uint32_t p = px[(size_t)y * w + x];
            line[x * 3 + 0] = (uint8_t)p;
            line[x * 3 + 1] = (uint8_t)(p >> 8);
            line[x * 3 + 2] = (uint8_t)(p >> 16);
        }
        std::fwrite(line.data(), 1, line.size(), f);
    }
    std::fclose(f);
    return true;
}

void HeadlessHost::frame(psx::Machine& m) {
    if (trace_from && frame_ == trace_from) psx::reset_block_trace();
    if (t0_ < 0) {
        uint32_t w;
        std::memcpy(&w, m.ram.data() + (sync_addr & 0x1FFFFF), 4);
        if (!sync_enabled || (w == sync_value && script.sync_armed(sync_addr, sync_value))) {
            t0_ = (int64_t)frame_;
            if (sync_enabled) LOG_INFO("host", "sync at frame %llu", (unsigned long long)frame_);
            for (auto [a, v] : pokes) std::memcpy(m.ram.data() + (a & 0x1FFFFC), &v, 4);
            for (const auto& [a, blob] : poke_blobs)
                std::memcpy(m.ram.data() + (a & 0x1FFFFF), blob.data(), std::min<size_t>(blob.size(), 0x200000 - (a & 0x1FFFFF)));
        }
    }
    const int64_t rf = t0_ < 0 ? -1 : (int64_t)frame_ - t0_;
    rel_frame_ = rf;
    for (const TimedPoke& p : timed_pokes)
        if (rf == p.frame) {
            uint32_t w = p.value;
            if (p.or_bits) {
                std::memcpy(&w, m.ram.data() + (p.addr & 0x1FFFFC), 4);
                w |= p.value;
            }
            std::memcpy(m.ram.data() + (p.addr & 0x1FFFFC), &w, 4);
        }
    script.update(frame_, m.ram.data(), rf);
    if (rf >= 0 && !watch.empty()) {
        if (std::getenv("BB_STATS")) {
            std::printf("S %llu %llu\n", (unsigned long long)m.cpu.stat_insns, (unsigned long long)m.cpu.stat_icache);
            m.cpu.stat_insns = m.cpu.stat_icache = 0;
        }
        std::string line = "W " + std::to_string(rf);
        for (uint32_t a : watch) {
            uint32_t w;
            std::memcpy(&w, m.ram.data() + (a & 0x1FFFFC), 4);
            char b[12];
            std::snprintf(b, sizeof b, " %08X", w);
            line += b;
        }
        std::printf("%s\n", line.c_str());
    }
    if (rf >= 0 && (dump_ram.count((uint64_t)rf) || (ram_every && rf % (int64_t)ram_every == 0))) {
        char name[64];
        std::snprintf(name, sizeof name, "/ram_%06lld.bin", (long long)rf);
        if (FILE* f = std::fopen((out_dir + name).c_str(), "wb")) {
            std::fwrite(m.ram.data(), 1, 0x200000, f);
            std::fclose(f);
        }
    }
    if (rf >= 0 && (dump_frames.count((uint64_t)rf) || (dump_every && rf % (int64_t)dump_every == 0))) {
        psx::DisplayFrame df;
        m.gpu.capture_display(df);
        char name[64];
        std::snprintf(name, sizeof name, "/f%06lld.bmp", (long long)rf);
        if (df.width > 0 && df.height > 0) write_bmp(out_dir + name, df.width, df.height, df.pixels.data());
    }
    if (dump_vram.count(frame_)) {
        std::vector<uint32_t> px(1024 * 512);
        const uint16_t* v = m.gpu.vram();
        for (int i = 0; i < 1024 * 512; i++) {
            const uint32_t r = (v[i] & 0x1F) << 3, g = ((v[i] >> 5) & 0x1F) << 3, b = ((v[i] >> 10) & 0x1F) << 3;
            px[i] = (r << 16) | (g << 8) | b;
        }
        char name[64];
        std::snprintf(name, sizeof name, "/vram%06llu.bmp", (unsigned long long)frame_);
        write_bmp(out_dir + name, 1024, 512, px.data());
    }
    frame_++;
}

void HeadlessHost::audio(const int16_t* frames, size_t count) {
    if (audio_from >= 0 && rel_frame_ >= audio_from) {
        for (size_t i = 0; i < count * 2; i++) audio_sum_sq += (double)frames[i] * frames[i];
        audio_samples += count * 2;
    }
    if (wav_path.empty()) return;
    audio_.insert(audio_.end(), frames, frames + count * 2);
}

void HeadlessHost::poll_pads(psx::PadState& p1, psx::PadState& p2) { script.state(p1, p2); }

void HeadlessHost::finish() {
    if (wav_path.empty()) return;
    FILE* f = std::fopen(wav_path.c_str(), "wb");
    if (!f) return;
    const uint32_t data = (uint32_t)(audio_.size() * 2);
    uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0};
    auto put32 = [&](int off, uint32_t v) { std::memcpy(h + off, &v, 4); };
    put32(4, 36 + data);
    put32(24, 44100);
    put32(28, 44100 * 4);
    h[32] = 4;
    h[34] = 16;
    std::memcpy(h + 36, "data", 4);
    put32(40, data);
    std::fwrite(h, 1, 44, f);
    std::fwrite(audio_.data(), 2, audio_.size(), f);
    std::fclose(f);
}

}  // namespace app
