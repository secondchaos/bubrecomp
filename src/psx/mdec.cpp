#include "psx/mdec.h"

#include <algorithm>
#include <cstring>

#include "core/log.h"

namespace psx {

namespace {

constexpr uint8_t kZigZag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

inline int sext10(int v) { return (v << 22) >> 22; }

}  // namespace

void Mdec::reset() {
    state_ = State::Idle;
    remaining_ = 0;
    in_.clear();
    in_pos_ = 0;
    out_.clear();
    current_block_ = 4;
}

uint32_t Mdec::read(uint32_t off) {
    if (off == 0) return read_data();
    uint32_t s = 0;
    if (out_.empty()) s |= 1u << 31;
    if (state_ != State::Idle) s |= 1u << 29;
    if (enable_in_ && state_ != State::Idle) s |= 1u << 28;
    if (enable_out_ && !out_.empty()) s |= 1u << 27;
    s |= (uint32_t)depth_ << 25;
    s |= (uint32_t)signed_ << 24;
    s |= (uint32_t)bit15_ << 23;
    s |= (uint32_t)(current_block_ & 7) << 16;
    s |= (uint32_t)((remaining_ - 1) & 0xFFFF);
    return s;
}

void Mdec::write(uint32_t off, uint32_t v) {
    if (off == 0) {
        write_param(v);
        return;
    }
    if (v & 0x80000000u) reset();
    enable_in_ = (v >> 30) & 1;
    enable_out_ = (v >> 29) & 1;
}

uint32_t Mdec::read_data() {
    if (out_.empty()) return 0;
    const uint32_t v = out_.front();
    out_.pop_front();
    return v;
}

void Mdec::write_param(uint32_t v) {
    if (state_ == State::Idle) {
        command_ = v;
        LOG_DEBUG("mdec", "command %08X (out fifo %zu words) @%lld", v, out_.size(), (long long)(now_ ? now_() : 0));
        switch (v >> 29) {
            case 1:
                state_ = State::Decode;
                depth_ = (int)((v >> 27) & 3);
                signed_ = (v >> 26) & 1;
                bit15_ = (v >> 25) & 1;
                remaining_ = (int)(v & 0xFFFF);
                mb_count_ = 0;
                in_.clear();
                in_pos_ = 0;
                break;
            case 2:
                state_ = State::Quant;
                remaining_ = (v & 1) ? 32 : 16;
                in_.clear();
                break;
            case 3:
                state_ = State::Scale;
                remaining_ = 32;
                in_.clear();
                break;
            default:
                remaining_ = 0;
                break;
        }
        if (remaining_ == 0) state_ = State::Idle;
        return;
    }
    in_.push_back((uint16_t)v);
    in_.push_back((uint16_t)(v >> 16));
    remaining_--;
    if (state_ == State::Decode) {
        const size_t before = out_.size();
        decode_macroblocks();
        if (out_.size() != before && on_output) on_output();
        if (remaining_ <= 0) {
            LOG_DEBUG("mdec", "decode done: %d macroblocks, %zu halfwords left, out=%zu", mb_count_, in_.size() - in_pos_, out_.size());
            state_ = State::Idle;
        }
        return;
    }
    if (remaining_ > 0) return;
    if (state_ == State::Quant) {
        for (int i = 0; i < 64; i++) qt_y_[i] = (uint8_t)(in_[i / 2] >> ((i & 1) * 8));
        if (in_.size() >= 64) {
            for (int i = 0; i < 64; i++) qt_c_[i] = (uint8_t)(in_[32 + i / 2] >> ((i & 1) * 8));
        }
        // the halfword vector holds bytes little endian; rebuild properly
        std::vector<uint8_t> bytes;
        for (auto h : in_) { bytes.push_back((uint8_t)h); bytes.push_back((uint8_t)(h >> 8)); }
        for (int i = 0; i < 64; i++) qt_y_[i] = bytes[i];
        if (bytes.size() >= 128)
            for (int i = 0; i < 64; i++) qt_c_[i] = bytes[64 + i];
    } else if (state_ == State::Scale) {
        for (int i = 0; i < 64; i++) scale_[i] = (int16_t)in_[i];
    }
    state_ = State::Idle;
}

// Decodes one 8x8 block starting at in_[in_pos_]; returns false if the
// input does not yet contain the complete block.
bool Mdec::decode_block(int16_t* blk, const uint8_t* qt) {
    size_t p = in_pos_;
    // skip padding
    while (p < in_.size() && in_[p] == 0xFE00) p++;
    if (p >= in_.size()) return false;
    // find the end of block first
    size_t e = p + 1;
    while (e < in_.size() && in_[e] != 0xFE00) e++;
    if (e >= in_.size()) return false;
    std::memset(blk, 0, 64 * sizeof(int16_t));
    uint16_t n = in_[p++];
    const int q_scale = (n >> 10) & 0x3F;
    int k = 0;
    int val = sext10(n & 0x3FF) * qt[0];
    while (true) {
        if (q_scale == 0) val = sext10(n & 0x3FF) * 2;
        val = std::clamp(val, -0x400, 0x3FF);
        if (q_scale > 0) blk[kZigZag[k]] = (int16_t)val;
        else blk[k] = (int16_t)val;
        if (p >= in_.size()) break;
        n = in_[p++];
        if (n == 0xFE00) break;
        k += ((n >> 10) & 0x3F) + 1;
        if (k > 63) {
            // malformed: skip to end of block
            while (p < in_.size() && in_[p] != 0xFE00) p++;
            if (p < in_.size()) p++;
            break;
        }
        val = (sext10(n & 0x3FF) * qt[k] * q_scale + 4) / 8;
    }
    in_pos_ = p;
    idct(blk);
    return true;
}

void Mdec::idct(int16_t* blk) {
    int64_t tmp[64];
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            int64_t sum = 0;
            for (int z = 0; z < 8; z++) sum += (int64_t)blk[y + z * 8] * (scale_[x + z * 8] / 8);
            tmp[x + y * 8] = (sum + 0xFFF) / 0x2000;
        }
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            int64_t sum = 0;
            for (int z = 0; z < 8; z++) sum += tmp[y + z * 8] * (scale_[x + z * 8] / 8);
            blk[x + y * 8] = (int16_t)std::clamp<int64_t>((sum + 0xFFF) / 0x2000, -32768, 32767);
        }
}

void Mdec::yuv_to_rgb(int xx, int yy, const int16_t* cr, const int16_t* cb, const int16_t* y) {
    for (int py = 0; py < 8; py++)
        for (int px = 0; px < 8; px++) {
            const int c_idx = ((px + xx) >> 1) + ((py + yy) >> 1) * 8;
            const int R = (1402 * cr[c_idx]) / 1000;
            const int G = (-344 * cb[c_idx] - 714 * cr[c_idx]) / 1000;
            const int B = (1772 * cb[c_idx]) / 1000;
            const int Y = y[px + py * 8];
            int r = std::clamp(Y + R, -128, 127), g = std::clamp(Y + G, -128, 127), b = std::clamp(Y + B, -128, 127);
            if (!signed_) { r ^= 0x80; g ^= 0x80; b ^= 0x80; }
            pix_[(px + xx) + (py + yy) * 16] = (uint32_t)((r & 0xFF) | ((g & 0xFF) << 8) | ((b & 0xFF) << 16));
        }
}

void Mdec::output_y(const int16_t* y) {
    // monochrome 8x8 block
    uint8_t px[64];
    for (int i = 0; i < 64; i++) {
        int v = std::clamp((int)y[i], -128, 127);
        if (!signed_) v ^= 0x80;
        px[i] = (uint8_t)v;
    }
    if (depth_ == 1) {
        for (int i = 0; i < 64; i += 4)
            out_.push_back(px[i] | (px[i + 1] << 8) | (px[i + 2] << 16) | ((uint32_t)px[i + 3] << 24));
    } else {
        for (int i = 0; i < 64; i += 8) {
            uint32_t w = 0;
            for (int k = 0; k < 8; k++) w |= (uint32_t)(px[i + k] >> 4) << (4 * k);
            out_.push_back(w);
        }
    }
}

void Mdec::decode_macroblocks() {
    while (true) {
        if (depth_ <= 1) {
            int16_t yb[64];
            if (!decode_block(yb, qt_y_)) break;
            output_y(yb);
            continue;
        }
        // colour macroblock: Cr, Cb, Y1..Y4 - only decode when complete
        const size_t save = in_pos_;
        int16_t cr[64], cb[64], yb[4][64];
        bool ok = decode_block(cr, qt_c_) && decode_block(cb, qt_c_);
        for (int i = 0; ok && i < 4; i++) ok = decode_block(yb[i], qt_y_);
        if (!ok) {
            in_pos_ = save;
            break;
        }
        mb_count_++;
        yuv_to_rgb(0, 0, cr, cb, yb[0]);
        yuv_to_rgb(8, 0, cr, cb, yb[1]);
        yuv_to_rgb(0, 8, cr, cb, yb[2]);
        yuv_to_rgb(8, 8, cr, cb, yb[3]);
        if (depth_ == 2) {
            // 24 bit: 16x16x3 bytes
            std::vector<uint8_t> bytes;
            bytes.reserve(768);
            for (int i = 0; i < 256; i++) {
                bytes.push_back((uint8_t)pix_[i]);
                bytes.push_back((uint8_t)(pix_[i] >> 8));
                bytes.push_back((uint8_t)(pix_[i] >> 16));
            }
            for (size_t i = 0; i < bytes.size(); i += 4)
                out_.push_back(bytes[i] | (bytes[i + 1] << 8) | (bytes[i + 2] << 16) | ((uint32_t)bytes[i + 3] << 24));
        } else {
            for (int i = 0; i < 256; i += 2) {
                uint32_t w = 0;
                for (int k = 0; k < 2; k++) {
                    const uint32_t p = pix_[i + k];
                    uint16_t h = (uint16_t)(((p & 0xFF) >> 3) | (((p >> 8) & 0xFF) >> 3) << 5 | (((p >> 16) & 0xFF) >> 3) << 10);
                    if (bit15_) h |= 0x8000;
                    w |= (uint32_t)h << (16 * k);
                }
                out_.push_back(w);
            }
        }
    }
    // drop consumed input
    if (in_pos_ > 0 && in_pos_ == in_.size()) {
        in_.clear();
        in_pos_ = 0;
    } else if (in_pos_ > 4096) {
        in_.erase(in_.begin(), in_.begin() + (long)in_pos_);
        in_pos_ = 0;
    }
}

}  // namespace psx
