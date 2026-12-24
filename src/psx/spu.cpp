#include "psx/spu.h"

#include <algorithm>
#include <cstring>

#include "core/log.h"
#include "psx/hw_tables.h"
#include "psx/machine.h"
#include "psx/timing.h"

namespace psx {

namespace {

constexpr int kFilterK0[16] = {0, 60, 115, 98, 122};
constexpr int kFilterK1[16] = {0, 0, -52, -55, -60};

inline int32_t sat16(int32_t v) { return v < -32768 ? -32768 : (v > 32767 ? 32767 : v); }

// Envelope step used by ADSR and volume sweeps (psx-spx "SPU ADSR").
struct Rate {
    bool exp;
    bool decrease;
    int shift;
    int step;
};

inline void env_tick(int32_t& level, int32_t& counter, const Rate& r, bool sweep_negative_phase = false) {
    (void)sweep_negative_phase;
    int cycles = 1 << std::max(0, r.shift - 11);
    int32_t step = r.step << std::max(0, 11 - r.shift);
    if (r.exp && !r.decrease && level > 0x6000) cycles *= 4;
    if (r.exp && r.decrease) step = (step * level) >> 15;
    if (++counter < cycles) return;
    counter = 0;
    level += step;
    if (level < 0) level = 0;
    if (level > 0x7FFF) level = 0x7FFF;
}

}  // namespace

Spu::Spu(Machine& m) : m_(m), ram_(512 * 1024, 0) {
    out_buf_.reserve(2048);
    m_.scheduler.schedule(EventId::Spu, kCyclesPerSample * 64);
}

// ---------------------------------------------------------------- timing
void Spu::catch_up() {
    const int64_t now = m_.cpu.cycles;
    while (last_tick_cycle_ + kCyclesPerSample <= now) {
        last_tick_cycle_ += kCyclesPerSample;
        tick();
    }
    if (!out_buf_.empty()) {
        if (sink) sink(out_buf_.data(), out_buf_.size() / 2);
        out_buf_.clear();
    }
}

void Spu::on_event() {
    catch_up();
    m_.scheduler.schedule(EventId::Spu, last_tick_cycle_ + kCyclesPerSample * 64);
}

// ---------------------------------------------------------------- registers
uint16_t Spu::read(uint32_t off) {
    off &= 0x3FE;
    if (off < 0x180) {
        const int v = (int)(off >> 4);
        Voice& vc = voices_[v];
        switch (off & 0xF) {
            case 0xC: return (uint16_t)vc.env.level;
            case 0xE: return vc.repeat;
            default: return regs_[off / 2];
        }
    }
    switch (off) {
        case 0x188: return (uint16_t)kon_;
        case 0x18A: return (uint16_t)(kon_ >> 16);
        case 0x18C: return (uint16_t)koff_;
        case 0x18E: return (uint16_t)(koff_ >> 16);
        case 0x19C: return (uint16_t)endx_;
        case 0x19E: return (uint16_t)(endx_ >> 16);
        case 0x1A6: return transfer_addr_reg_;
        case 0x1AA: return spucnt_;
        case 0x1AC: return transfer_ctrl_;
        case 0x1AE: {
            uint16_t s = spucnt_ & 0x3F;
            if (irq_flag_) s |= 0x40;
            const int mode = (spucnt_ >> 4) & 3;
            if (spucnt_ & 0x20) s |= 0x80;
            if (mode == 2) s |= 0x100;
            if (mode == 3) s |= 0x200;
            if (capture_pos_ >= 0x100) s |= 0x800;
            return s;
        }
        case 0x1B8: return (uint16_t)main_vol_[0].level;
        case 0x1BA: return (uint16_t)main_vol_[1].level;
        default: break;
    }
    if (off >= 0x200 && off < 0x260) {
        const int v = (int)((off - 0x200) >> 2);
        return (uint16_t)voices_[v].vol[(off >> 1) & 1].level;
    }
    return regs_[(off / 2) & 0x1FF];
}

void Spu::write(uint32_t off, uint16_t v) {
    off &= 0x3FE;
    regs_[(off / 2) & 0x1FF] = v;
    if (off < 0x180) {
        Voice& vc = voices_[off >> 4];
        switch (off & 0xF) {
            case 0x0: vc.vol[0].reg = v; if (!(v & 0x8000)) vc.vol[0].level = (int16_t)(v << 1); break;
            case 0x2: vc.vol[1].reg = v; if (!(v & 0x8000)) vc.vol[1].level = (int16_t)(v << 1); break;
            case 0x4: vc.pitch = v; break;
            case 0x6: vc.start = v; break;
            case 0x8: vc.adsr_lo = v; break;
            case 0xA: vc.adsr_hi = v; break;
            case 0xC: vc.env.level = (int16_t)v; break;
            case 0xE: vc.repeat = v; vc.repeat_written = true; break;
        }
        return;
    }
    switch (off) {
        case 0x180: main_vol_[0].reg = v; if (!(v & 0x8000)) main_vol_[0].level = (int16_t)(v << 1); break;
        case 0x182: main_vol_[1].reg = v; if (!(v & 0x8000)) main_vol_[1].level = (int16_t)(v << 1); break;
        case 0x184:
            if ((int16_t)v != reverb_vol_[0]) LOG_DEBUG("spu", "reverb volume L %d", (int16_t)v);
            reverb_vol_[0] = (int16_t)v;
            break;
        case 0x186: reverb_vol_[1] = (int16_t)v; break;
        case 0x188: kon_ = (kon_ & 0xFFFF0000u) | v; for (int i = 0; i < 16; i++) if (v & (1 << i)) key_on(i); break;
        case 0x18A: kon_ = (kon_ & 0xFFFFu) | ((uint32_t)v << 16); for (int i = 0; i < 8; i++) if (v & (1 << i)) key_on(16 + i); break;
        case 0x18C: koff_ = (koff_ & 0xFFFF0000u) | v; for (int i = 0; i < 16; i++) if (v & (1 << i)) key_off(i); break;
        case 0x18E: koff_ = (koff_ & 0xFFFFu) | ((uint32_t)v << 16); for (int i = 0; i < 8; i++) if (v & (1 << i)) key_off(16 + i); break;
        case 0x190: pmon_ = (pmon_ & 0xFFFF0000u) | (v & 0xFFFE); break;
        case 0x192: pmon_ = (pmon_ & 0xFFFFu) | ((uint32_t)(v & 0xFF) << 16); break;
        case 0x194: non_ = (non_ & 0xFFFF0000u) | v; break;
        case 0x196: non_ = (non_ & 0xFFFFu) | ((uint32_t)(v & 0xFF) << 16); break;
        case 0x198:
            if ((uint16_t)eon_ != v) LOG_DEBUG("spu", "reverb voices (0-15) %04X", v);
            eon_ = (eon_ & 0xFFFF0000u) | v;
            break;
        case 0x19A: eon_ = (eon_ & 0xFFFFu) | ((uint32_t)(v & 0xFF) << 16); break;
        case 0x19C: case 0x19E: break;   // ENDX is read-only
        case 0x1A2:
            reverb_base_ = v;
            reverb_cur_ = (uint32_t)v << 2;   // in halfwords
            break;
        case 0x1A4: irq_addr_ = v; break;
        case 0x1A6:
            transfer_addr_reg_ = v;
            transfer_addr_ = (uint32_t)v << 3;
            break;
        case 0x1A8:   // manual transfer FIFO (written immediately)
            check_irq(transfer_addr_);
            ram_[transfer_addr_ & 0x7FFFF] = (uint8_t)v;
            ram_[(transfer_addr_ + 1) & 0x7FFFF] = (uint8_t)(v >> 8);
            transfer_addr_ = (transfer_addr_ + 2) & 0x7FFFF;
            break;
        case 0x1AA:
            if ((v ^ spucnt_) & 0x80) LOG_DEBUG("spu", "reverb master %s", (v & 0x80) ? "on" : "off");
            spucnt_ = v;
            if (!(v & 0x40)) irq_flag_ = false;   // acknowledge IRQ9
            break;
        case 0x1AC: transfer_ctrl_ = v; break;
        case 0x1B0: cd_vol_[0] = (int16_t)v; break;
        case 0x1B2: cd_vol_[1] = (int16_t)v; break;
        case 0x1B4: ext_vol_[0] = (int16_t)v; break;
        case 0x1B6: ext_vol_[1] = (int16_t)v; break;
        default:
            if (off >= 0x1C0 && off < 0x200) rv_[(off - 0x1C0) / 2] = (int16_t)v;
            break;
    }
}

// ---------------------------------------------------------------- transfers
void Spu::dma_to_device(const uint32_t* words, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        for (int k = 0; k < 4; k++) {
            if (k % 2 == 0) check_irq(transfer_addr_);
            ram_[transfer_addr_] = (uint8_t)(words[i] >> (8 * k));
            transfer_addr_ = (transfer_addr_ + 1) & 0x7FFFF;
        }
    }
}

void Spu::dma_from_device(uint32_t* words, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        uint32_t w = 0;
        for (int k = 0; k < 4; k++) {
            if (k % 2 == 0) check_irq(transfer_addr_);
            w |= (uint32_t)ram_[transfer_addr_] << (8 * k);
            transfer_addr_ = (transfer_addr_ + 1) & 0x7FFFF;
        }
        words[i] = w;
    }
}

void Spu::check_irq(uint32_t addr) {
    if ((spucnt_ & 0x40) && !irq_flag_ && ((addr >> 3) & 0xFFFF) == irq_addr_) {
        irq_flag_ = true;
        m_.irq.raise(irq::SPU);
    }
}

// ---------------------------------------------------------------- voices
void Spu::key_on(int v) {
    Voice& vc = voices_[v];
    vc.cur_addr = (uint32_t)vc.start << 3;
    vc.counter = 0;
    vc.env.phase = Envelope::Attack;
    vc.env.level = 0;
    vc.env.counter = 0;
    vc.hist[0] = vc.hist[1] = 0;
    std::memset(vc.buf, 0, sizeof vc.buf);
    vc.block_valid = false;
    vc.repeat_written = false;
    endx_ &= ~(1u << v);
}

void Spu::key_off(int v) {
    Voice& vc = voices_[v];
    if (vc.env.phase != Envelope::Off) vc.env.phase = Envelope::Release;
    vc.env.counter = 0;
}

void Spu::decode_block(Voice& vc) {
    const uint32_t a = vc.cur_addr & 0x7FFF0;
    check_irq(a);
    const uint8_t* blk = &ram_[a];
    int shift = blk[0] & 0xF;
    if (shift > 12) shift = 9;
    const int filter = (blk[0] >> 4) & 7;
    vc.block_flags = blk[1];
    // keep the last three samples for the 4-tap interpolation
    vc.buf[0] = vc.buf[28];
    vc.buf[1] = vc.buf[29];
    vc.buf[2] = vc.buf[30];
    for (int i = 0; i < 28; i++) {
        const uint8_t byte = blk[2 + i / 2];
        const int nib = (i & 1) ? (byte >> 4) : (byte & 0xF);
        int32_t s = (int16_t)(nib << 12);
        s >>= shift;
        s += (vc.hist[0] * kFilterK0[filter] + vc.hist[1] * kFilterK1[filter] + 32) >> 6;
        s = sat16(s);
        vc.hist[1] = vc.hist[0];
        vc.hist[0] = (int16_t)s;
        vc.buf[3 + i] = (int16_t)s;
    }
    if ((vc.block_flags & 0x04) && !vc.repeat_written) vc.repeat = (uint16_t)(a >> 3);
    vc.block_valid = true;
}

void Spu::envelope_step(Voice& vc) {
    Envelope& e = vc.env;
    const uint16_t lo = vc.adsr_lo, hi = vc.adsr_hi;
    switch (e.phase) {
        case Envelope::Off: e.level = 0; return;
        case Envelope::Attack: {
            const Rate r{(lo >> 15) != 0, false, (lo >> 10) & 0x1F, 7 - ((lo >> 8) & 3)};
            env_tick(e.level, e.counter, r);
            if (e.level >= 0x7FFF) { e.phase = Envelope::Decay; e.counter = 0; }
            break;
        }
        case Envelope::Decay: {
            const Rate r{true, true, (lo >> 4) & 0xF, -8};
            env_tick(e.level, e.counter, r);
            const int32_t sustain = ((lo & 0xF) + 1) * 0x800;
            if (e.level <= sustain) { e.phase = Envelope::Sustain; e.counter = 0; }
            break;
        }
        case Envelope::Sustain: {
            const bool dec = (hi >> 14) & 1;
            const int st = (hi >> 6) & 3;
            const Rate r{(hi >> 15) != 0, dec, (hi >> 8) & 0x1F, dec ? (-8 + st) : (7 - st)};
            env_tick(e.level, e.counter, r);
            break;
        }
        case Envelope::Release: {
            const Rate r{((hi >> 5) & 1) != 0, true, hi & 0x1F, -8};
            env_tick(e.level, e.counter, r);
            if (e.level <= 0) { e.level = 0; e.phase = Envelope::Off; }
            break;
        }
    }
}

void Spu::sweep_step(Sweep& s) {
    if (!(s.reg & 0x8000)) return;
    const bool exp = (s.reg >> 14) & 1, dec = (s.reg >> 13) & 1, neg = (s.reg >> 12) & 1;
    const int shift = (s.reg >> 2) & 0x1F, st = s.reg & 3;
    int32_t mag = neg ? -s.level : s.level;
    if (mag < 0) mag = 0;
    const Rate r{exp, dec, shift, dec ? (-8 + st) : (7 - st)};
    env_tick(mag, s.counter, r);
    s.level = neg ? -mag : mag;
}

int32_t Spu::voice_sample(int v) {
    Voice& vc = voices_[v];
    if (!vc.block_valid) decode_block(vc);
    const int idx = (int)(vc.counter >> 12);
    const int pi = (int)((vc.counter >> 4) & 0xFF);
    int32_t s;
    if (non_ & (1u << v)) {
        s = (int16_t)noise_level_;
    } else {
        const auto& t = tables::kSpuGaussTable[pi];
        s = (vc.buf[idx] * t[0] + vc.buf[idx + 1] * t[1] + vc.buf[idx + 2] * t[2] + vc.buf[idx + 3] * t[3]) >> 15;
    }
    // advance the pitch counter
    int32_t step = vc.pitch;
    if ((pmon_ & (1u << v)) && v > 0) {
        const int32_t factor = voices_[v - 1].out + 0x8000;
        step = (int32_t)(int16_t)vc.pitch;
        step = (step * factor) >> 15;
        step &= 0xFFFF;
    }
    if (step > 0x3FFF) step = 0x4000;
    vc.counter += (uint32_t)step;
    while ((vc.counter >> 12) >= 28) {
        vc.counter -= 28u << 12;
        // end of block: process loop flags
        const uint8_t flags = vc.block_flags;
        if (flags & 0x01) {
            endx_ |= 1u << v;
            vc.cur_addr = (uint32_t)vc.repeat << 3;
            if (!(flags & 0x02)) {
                vc.env.phase = Envelope::Off;
                vc.env.level = 0;
            }
        } else {
            vc.cur_addr = (vc.cur_addr + 16) & 0x7FFFF;
        }
        decode_block(vc);
    }
    return s;
}

void Spu::update_noise() {
    const int shift = (spucnt_ >> 10) & 0xF;
    const int step = ((spucnt_ >> 8) & 3) + 4;
    noise_timer_ -= step;
    const int parity = ((noise_level_ >> 15) ^ (noise_level_ >> 12) ^ (noise_level_ >> 11) ^ (noise_level_ >> 10) ^ 1) & 1;
    if (noise_timer_ < 0) noise_level_ = ((noise_level_ << 1) | parity) & 0xFFFF;
    if (noise_timer_ < 0) noise_timer_ += 0x20000 >> shift;
    if (noise_timer_ < 0) noise_timer_ += 0x20000 >> shift;
}

void Spu::write_capture(int buffer, int16_t v) {
    const uint32_t addr = (uint32_t)buffer * 0x400 + capture_pos_ * 2;
    check_irq(addr);
    ram_[addr] = (uint8_t)v;
    ram_[addr + 1] = (uint8_t)(v >> 8);
}

// ---------------------------------------------------------------- reverb
uint32_t Spu::rv_addr(int32_t offset) const {
    // offsets in halfwords relative to the current position, wrapped to
    // the work area [base*4 .. 0x3FFFF]
    const uint32_t base = (uint32_t)reverb_base_ << 2;
    const uint32_t size = 0x40000 - base;
    if (size == 0) return 0;
    uint32_t a = reverb_cur_ + (uint32_t)offset;
    a = base + ((a - base) % size + size) % size;
    return a & 0x3FFFF;
}

int16_t Spu::rv_read(uint32_t reg_val, int32_t extra) const {
    const uint32_t a = rv_addr((int32_t)((reg_val & 0xFFFF) << 2) + extra);
    return (int16_t)(ram_[a * 2] | (ram_[a * 2 + 1] << 8));
}

void Spu::rv_write(uint32_t reg_val, int32_t v) {
    if (!(spucnt_ & 0x80)) return;   // reverb master enable gates writes
    const uint32_t a = rv_addr((int32_t)((reg_val & 0xFFFF) << 2));
    const int16_t s = (int16_t)sat16(v);
    ram_[a * 2] = (uint8_t)s;
    ram_[a * 2 + 1] = (uint8_t)(s >> 8);
}

void Spu::reverb(int32_t in_l, int32_t in_r, int32_t& out_l, int32_t& out_r) {
    // 64-entry histories for the 39-tap half-band resampling filters
    rv_in_hist_[0][rv_hist_pos_] = (int16_t)sat16(in_l);
    rv_in_hist_[1][rv_hist_pos_] = (int16_t)sat16(in_r);
    rv_odd_ = !rv_odd_;
    if (rv_odd_) {
        // 22.05 kHz reverb step
        int32_t down[2];
        for (int ch = 0; ch < 2; ch++) {
            int32_t acc = 0;
            for (int k = 0; k < 20; k++)
                acc += tables::kReverbResample[k] * rv_in_hist_[ch][(rv_hist_pos_ + 64 - 38 + k * 2) & 63];
            acc += 0x4000 * rv_in_hist_[ch][(rv_hist_pos_ + 64 - 19) & 63];
            down[ch] = sat16(acc >> 15);
        }
        const int16_t* r = rv_;
        // register names (psx-spx): 0 dAPF1 1 dAPF2 2 vIIR 3 vCOMB1 4 vCOMB2 5 vCOMB3 6 vCOMB4 7 vWALL
        // 8 vAPF1 9 vAPF2 10 mLSAME 11 mRSAME 12 mLCOMB1 13 mRCOMB1 14 mLCOMB2 15 mRCOMB2 16 dLSAME
        // 17 dRSAME 18 mLDIFF 19 mRDIFF 20 mLCOMB3 21 mRCOMB3 22 mLCOMB4 23 mRCOMB4 24 dLDIFF 25 dRDIFF
        // 26 mLAPF1 27 mRAPF1 28 mLAPF2 29 mRAPF2 30 vLIN 31 vRIN
        auto U = [&](int i) { return (uint32_t)(uint16_t)r[i]; };
        auto mul = [](int32_t a, int32_t b) { return (a * b) >> 15; };
        int32_t outs[2];
        for (int lr = 0; lr < 2; lr++) {
            const int32_t in = mul(down[lr], r[30 + lr]);
            const uint32_t m_same = U(10 + lr), d_same = U(16 + lr);
            const uint32_t m_diff = U(18 + lr), d_diff = U(25 - lr);
            const int32_t vIIR = r[2], vWALL = r[7];
            const int32_t same = mul(in + mul(rv_read(d_same), vWALL) - rv_read(m_same, -1), vIIR) + rv_read(m_same, -1);
            rv_write(m_same, same);
            const int32_t diff = mul(in + mul(rv_read(d_diff), vWALL) - rv_read(m_diff, -1), vIIR) + rv_read(m_diff, -1);
            rv_write(m_diff, diff);
            int32_t o = mul(r[3], rv_read(U(12 + lr))) + mul(r[4], rv_read(U(14 + lr))) +
                        mul(r[5], rv_read(U(20 + lr))) + mul(r[6], rv_read(U(22 + lr)));
            const uint32_t apf1 = U(26 + lr), apf2 = U(28 + lr);
            const int32_t d1 = (int32_t)(U(0) << 2), d2 = (int32_t)(U(1) << 2);
            o = sat16(o - mul(r[8], rv_read(apf1, -d1)));
            rv_write(apf1, o);
            o = sat16(mul(o, r[8]) + rv_read(apf1, -d1));
            o = sat16(o - mul(r[9], rv_read(apf2, -d2)));
            rv_write(apf2, o);
            o = sat16(mul(o, r[9]) + rv_read(apf2, -d2));
            outs[lr] = o;
        }
        // advance the work area position
        const uint32_t base = (uint32_t)reverb_base_ << 2;
        reverb_cur_ = (reverb_cur_ + 1) & 0x3FFFF;
        if (reverb_cur_ < base || reverb_cur_ == 0) reverb_cur_ = base;
        rv_last_out_[0] = outs[0];
        rv_last_out_[1] = outs[1];
    }
    // upsample: zero-stuffed output through the same half-band filter
    for (int ch = 0; ch < 2; ch++) rv_out_hist_[ch][rv_hist_pos_] = rv_odd_ ? (int16_t)rv_last_out_[ch] : 0;
    int32_t up[2];
    for (int ch = 0; ch < 2; ch++) {
        int32_t acc = 0;
        for (int k = 0; k < 20; k++)
            acc += tables::kReverbResample[k] * rv_out_hist_[ch][(rv_hist_pos_ + 64 - 38 + k * 2) & 63];
        acc += 0x4000 * rv_out_hist_[ch][(rv_hist_pos_ + 64 - 19) & 63];
        up[ch] = sat16(acc >> 14);
    }
    rv_hist_pos_ = (rv_hist_pos_ + 1) & 63;
    out_l = (up[0] * reverb_vol_[0]) >> 15;
    out_r = (up[1] * reverb_vol_[1]) >> 15;
}

// ---------------------------------------------------------------- mixing
void Spu::tick() {
    int32_t sum_l = 0, sum_r = 0, rev_l = 0, rev_r = 0;
    update_noise();
    for (int v = 0; v < 24; v++) {
        Voice& vc = voices_[v];
        if (vc.env.phase == Envelope::Off && vc.env.level == 0) {
            vc.out = 0;
            // the decoder keeps running on real hardware; keep the counter moving
            voice_sample(v);
            continue;
        }
        int32_t s = voice_sample(v);
        envelope_step(vc);
        s = (s * vc.env.level) >> 15;
        vc.out = s;
        const int32_t l = (s * vc.vol[0].level) >> 15;
        const int32_t r = (s * vc.vol[1].level) >> 15;
        sweep_step(vc.vol[0]);
        sweep_step(vc.vol[1]);
        if (v == 1) write_capture(2, (int16_t)sat16(s));
        if (v == 3) write_capture(3, (int16_t)sat16(s));
        sum_l += l;
        sum_r += r;
        if (eon_ & (1u << v)) {
            rev_l += l;
            rev_r += r;
        }
    }
    // CD audio input
    int16_t cdl = 0, cdr = 0;
    m_.cdrom.pop_audio(cdl, cdr);
    write_capture(0, cdl);
    write_capture(1, cdr);
    if (spucnt_ & 0x01) {
        const int32_t l = (cdl * cd_vol_[0]) >> 15, r = (cdr * cd_vol_[1]) >> 15;
        sum_l += l;
        sum_r += r;
        if (spucnt_ & 0x04) {
            rev_l += l;
            rev_r += r;
        }
    }
    capture_pos_ = (capture_pos_ + 1) & 0x1FF;
    int32_t rvo_l = 0, rvo_r = 0;
    reverb(rev_l, rev_r, rvo_l, rvo_r);
    if (spucnt_ & 0x80) {
        sum_l += rvo_l;
        sum_r += rvo_r;
    }
    sweep_step(main_vol_[0]);
    sweep_step(main_vol_[1]);
    int32_t out_l = (sat16(sum_l) * main_vol_[0].level) >> 15;
    int32_t out_r = (sat16(sum_r) * main_vol_[1].level) >> 15;
    if (!(spucnt_ & 0x4000) || !(spucnt_ & 0x8000)) out_l = out_r = 0;
    out_buf_.push_back((int16_t)sat16(out_l));
    out_buf_.push_back((int16_t)sat16(out_r));
}

}  // namespace psx
