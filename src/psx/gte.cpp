#include "psx/gte.h"

#include <algorithm>
#include <array>

namespace psx {

namespace {

// Reciprocal table used by the GTE's unsigned Newton-Raphson division.
constexpr std::array<uint8_t, 257> make_unr_table() {
    std::array<uint8_t, 257> t{};
    for (int i = 0; i < 257; i++) {
        int v = (0x40000 / (i + 0x100) + 1) / 2 - 0x101;
        t[i] = (uint8_t)(v < 0 ? 0 : v);
    }
    return t;
}
constexpr auto kUnrTable = make_unr_table();

int count_leading_zeros16(uint16_t v) {
    int n = 0;
    for (int b = 15; b >= 0 && !(v & (1 << b)); b--) n++;
    return n;
}

int32_t clamp32(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

// FLAG bits
constexpr uint32_t F_SZ_OTZ = 1u << 18;
constexpr uint32_t F_DIV = 1u << 17;
constexpr uint32_t F_MAC0_POS = 1u << 16;
constexpr uint32_t F_MAC0_NEG = 1u << 15;
constexpr uint32_t F_SX2 = 1u << 14;
constexpr uint32_t F_SY2 = 1u << 13;
constexpr uint32_t F_IR0 = 1u << 12;

}  // namespace

void Gte::reset() { *this = Gte{}; }

// ---------------------------------------------------------------- registers
uint32_t Gte::read_data(int reg) const {
    switch (reg) {
        case 0: return (uint16_t)v_[0].x | ((uint32_t)(uint16_t)v_[0].y << 16);
        case 1: return (uint32_t)(int32_t)v_[0].z;
        case 2: return (uint16_t)v_[1].x | ((uint32_t)(uint16_t)v_[1].y << 16);
        case 3: return (uint32_t)(int32_t)v_[1].z;
        case 4: return (uint16_t)v_[2].x | ((uint32_t)(uint16_t)v_[2].y << 16);
        case 5: return (uint32_t)(int32_t)v_[2].z;
        case 6: return rgbc_[0] | (rgbc_[1] << 8) | (rgbc_[2] << 16) | ((uint32_t)rgbc_[3] << 24);
        case 7: return otz_;
        case 8: case 9: case 10: case 11: return (uint32_t)(int32_t)ir_[reg - 8];
        case 12: case 13: case 14:
            return (uint16_t)sx_[reg - 12] | ((uint32_t)(uint16_t)sy_[reg - 12] << 16);
        case 15: return (uint16_t)sx_[2] | ((uint32_t)(uint16_t)sy_[2] << 16);
        case 16: case 17: case 18: case 19: return sz_[reg - 16];
        case 20: case 21: case 22: {
            const uint8_t* c = rgb_fifo_[reg - 20];
            return c[0] | (c[1] << 8) | (c[2] << 16) | ((uint32_t)c[3] << 24);
        }
        case 23: return res1_;
        case 24: case 25: case 26: case 27: return (uint32_t)mac_[reg - 24];
        case 28: case 29: {
            auto c5 = [](int16_t v) { return (uint32_t)clamp32(v >> 7, 0, 0x1F); };
            return c5(ir_[1]) | (c5(ir_[2]) << 5) | (c5(ir_[3]) << 10);
        }
        case 30: return lzcs_;
        case 31: return lzcr_;
    }
    return 0;
}

void Gte::write_data(int reg, uint32_t v) {
    switch (reg) {
        case 0: v_[0].x = (int16_t)v; v_[0].y = (int16_t)(v >> 16); break;
        case 1: v_[0].z = (int16_t)v; break;
        case 2: v_[1].x = (int16_t)v; v_[1].y = (int16_t)(v >> 16); break;
        case 3: v_[1].z = (int16_t)v; break;
        case 4: v_[2].x = (int16_t)v; v_[2].y = (int16_t)(v >> 16); break;
        case 5: v_[2].z = (int16_t)v; break;
        case 6: for (int i = 0; i < 4; i++) rgbc_[i] = (uint8_t)(v >> (8 * i)); break;
        case 7: otz_ = (uint16_t)v; break;
        case 8: case 9: case 10: case 11: ir_[reg - 8] = (int16_t)v; break;
        case 12: case 13: case 14:
            sx_[reg - 12] = (int16_t)v; sy_[reg - 12] = (int16_t)(v >> 16); break;
        case 15:   // SXYP: push onto the screen XY FIFO
            sx_[0] = sx_[1]; sy_[0] = sy_[1];
            sx_[1] = sx_[2]; sy_[1] = sy_[2];
            sx_[2] = (int16_t)v; sy_[2] = (int16_t)(v >> 16);
            break;
        case 16: case 17: case 18: case 19: sz_[reg - 16] = (uint16_t)v; break;
        case 20: case 21: case 22:
            for (int i = 0; i < 4; i++) rgb_fifo_[reg - 20][i] = (uint8_t)(v >> (8 * i));
            break;
        case 23: res1_ = v; break;
        case 24: case 25: case 26: case 27: mac_[reg - 24] = (int32_t)v; break;
        case 28:
            ir_[1] = (int16_t)((v & 0x1F) << 7);
            ir_[2] = (int16_t)(((v >> 5) & 0x1F) << 7);
            ir_[3] = (int16_t)(((v >> 10) & 0x1F) << 7);
            break;
        case 29: break;   // ORGB is read-only
        case 30: {
            lzcs_ = v;
            uint32_t x = (v & 0x80000000u) ? ~v : v;
            int n = 0;
            while (n < 32 && !(x & 0x80000000u)) { x <<= 1; n++; }
            lzcr_ = (uint32_t)n;
            break;
        }
        case 31: break;   // LZCR is read-only
    }
}

uint32_t Gte::read_ctrl(int reg) const {
    auto pack = [](int16_t a, int16_t b) { return (uint32_t)(uint16_t)a | ((uint32_t)(uint16_t)b << 16); };
    auto mat = [&](const Matrix& m, int r) -> uint32_t {
        switch (r) {
            case 0: return pack(m.m[0][0], m.m[0][1]);
            case 1: return pack(m.m[0][2], m.m[1][0]);
            case 2: return pack(m.m[1][1], m.m[1][2]);
            case 3: return pack(m.m[2][0], m.m[2][1]);
            default: return (uint32_t)(int32_t)m.m[2][2];
        }
    };
    switch (reg) {
        case 0: case 1: case 2: case 3: case 4: return mat(rt_, reg);
        case 5: case 6: case 7: return (uint32_t)tr_[reg - 5];
        case 8: case 9: case 10: case 11: case 12: return mat(light_, reg - 8);
        case 13: case 14: case 15: return (uint32_t)bk_[reg - 13];
        case 16: case 17: case 18: case 19: case 20: return mat(color_, reg - 16);
        case 21: case 22: case 23: return (uint32_t)fc_[reg - 21];
        case 24: return (uint32_t)ofx_;
        case 25: return (uint32_t)ofy_;
        case 26: return (uint32_t)(int32_t)(int16_t)h_;   // hardware reads H sign-extended
        case 27: return (uint32_t)(int32_t)dqa_;
        case 28: return (uint32_t)dqb_;
        case 29: return (uint32_t)(int32_t)zsf3_;
        case 30: return (uint32_t)(int32_t)zsf4_;
        case 31: {
            uint32_t f = flag_ & 0x7FFFF000u;
            if (f & 0x7F87E000u) f |= 0x80000000u;
            return f;
        }
    }
    return 0;
}

void Gte::write_ctrl(int reg, uint32_t v) {
    auto lo = (int16_t)v, hi = (int16_t)(v >> 16);
    auto mat = [&](Matrix& m, int r) {
        switch (r) {
            case 0: m.m[0][0] = lo; m.m[0][1] = hi; break;
            case 1: m.m[0][2] = lo; m.m[1][0] = hi; break;
            case 2: m.m[1][1] = lo; m.m[1][2] = hi; break;
            case 3: m.m[2][0] = lo; m.m[2][1] = hi; break;
            default: m.m[2][2] = lo; break;
        }
    };
    switch (reg) {
        case 0: case 1: case 2: case 3: case 4: mat(rt_, reg); break;
        case 5: case 6: case 7: tr_[reg - 5] = (int32_t)v; break;
        case 8: case 9: case 10: case 11: case 12: mat(light_, reg - 8); break;
        case 13: case 14: case 15: bk_[reg - 13] = (int32_t)v; break;
        case 16: case 17: case 18: case 19: case 20: mat(color_, reg - 16); break;
        case 21: case 22: case 23: fc_[reg - 21] = (int32_t)v; break;
        case 24: ofx_ = (int32_t)v; break;
        case 25: ofy_ = (int32_t)v; break;
        case 26: h_ = (uint16_t)v; break;
        case 27: dqa_ = lo; break;
        case 28: dqb_ = (int32_t)v; break;
        case 29: zsf3_ = lo; break;
        case 30: zsf4_ = lo; break;
        case 31: flag_ = v & 0x7FFFF000u; break;
    }
}

// ---------------------------------------------------------------- helpers
int64_t Gte::check_mac(int idx, int64_t v) {
    if (v > 0x7FFFFFFFFFFLL) flag_ |= 1u << (31 - idx);        // 30,29,28
    else if (v < -0x80000000000LL) flag_ |= 1u << (28 - idx);  // 27,26,25
    return (int64_t)((uint64_t)v << 20) >> 20;                 // keep 44 bits
}

int32_t Gte::set_mac(int idx, int64_t v) {
    check_mac(idx, v);
    mac_[idx] = (int32_t)(v >> (sf_ * 12));
    return mac_[idx];
}

void Gte::set_mac0(int64_t v) {
    if (v > 0x7FFFFFFFLL) flag_ |= F_MAC0_POS;
    else if (v < -0x80000000LL) flag_ |= F_MAC0_NEG;
    mac_[0] = (int32_t)v;
}

int16_t Gte::sat_ir(int idx, int32_t v, bool lm) {
    const int32_t lo = lm ? 0 : -0x8000;
    if (v < lo) { flag_ |= 1u << (25 - idx); return (int16_t)lo; }
    if (v > 0x7FFF) { flag_ |= 1u << (25 - idx); return 0x7FFF; }
    return (int16_t)v;
}

void Gte::set_ir(int idx, int32_t v, bool lm) { ir_[idx] = sat_ir(idx, v, lm); }

void Gte::set_otz(int64_t v) {
    int64_t z = v >> 12;
    if (z < 0) { flag_ |= F_SZ_OTZ; z = 0; }
    if (z > 0xFFFF) { flag_ |= F_SZ_OTZ; z = 0xFFFF; }
    otz_ = (uint16_t)z;
}

void Gte::push_sz(int64_t v) {
    if (v < 0) { flag_ |= F_SZ_OTZ; v = 0; }
    if (v > 0xFFFF) { flag_ |= F_SZ_OTZ; v = 0xFFFF; }
    sz_[0] = sz_[1]; sz_[1] = sz_[2]; sz_[2] = sz_[3];
    sz_[3] = (uint16_t)v;
}

void Gte::push_sxy(int64_t x, int64_t y) {
    if (x < -0x400) { flag_ |= F_SX2; x = -0x400; }
    if (x > 0x3FF) { flag_ |= F_SX2; x = 0x3FF; }
    if (y < -0x400) { flag_ |= F_SY2; y = -0x400; }
    if (y > 0x3FF) { flag_ |= F_SY2; y = 0x3FF; }
    sx_[0] = sx_[1]; sy_[0] = sy_[1];
    sx_[1] = sx_[2]; sy_[1] = sy_[2];
    sx_[2] = (int16_t)x; sy_[2] = (int16_t)y;
}

void Gte::push_rgb_from_mac() {
    auto sat = [&](int32_t v, uint32_t fbit) -> uint8_t {
        if (v < 0) { flag_ |= fbit; return 0; }
        if (v > 255) { flag_ |= fbit; return 255; }
        return (uint8_t)v;
    };
    for (int i = 0; i < 4; i++) rgb_fifo_[0][i] = rgb_fifo_[1][i];
    for (int i = 0; i < 4; i++) rgb_fifo_[1][i] = rgb_fifo_[2][i];
    rgb_fifo_[2][0] = sat(mac_[1] >> 4, 1u << 21);
    rgb_fifo_[2][1] = sat(mac_[2] >> 4, 1u << 20);
    rgb_fifo_[2][2] = sat(mac_[3] >> 4, 1u << 19);
    rgb_fifo_[2][3] = rgbc_[3];
}

uint32_t Gte::divide() {
    if (h_ < sz_[3] * 2) {
        const int z = count_leading_zeros16(sz_[3]);
        uint64_t n = (uint64_t)h_ << z;
        uint32_t d = (uint32_t)sz_[3] << z;
        const uint32_t u = kUnrTable[(d - 0x7FC0) >> 7] + 0x101;
        d = (uint32_t)((0x2000080 - (uint64_t)d * u) >> 8);
        d = (uint32_t)((0x0000080 + (uint64_t)d * u) >> 8);
        uint64_t q = (n * d + 0x8000) >> 16;
        return (uint32_t)std::min<uint64_t>(q, 0x1FFFF);
    }
    flag_ |= F_DIV;
    return 0x1FFFF;
}

// ---------------------------------------------------------------- commands
void Gte::command(uint32_t cmd) {
    sf_ = (cmd >> 19) & 1;
    lm_ = (cmd >> 10) & 1;
    flag_ = 0;
    switch (cmd & 0x3F) {
        case 0x01: op_rtps(); break;
        case 0x06: op_nclip(); break;
        case 0x0C: op_op(); break;
        case 0x10: op_dpcs(); break;
        case 0x11: op_intpl(); break;
        case 0x12: op_mvmva(cmd); break;
        case 0x13: op_ncds(); break;
        case 0x14: op_cdp(); break;
        case 0x16: op_ncdt(); break;
        case 0x1B: op_nccs(); break;
        case 0x1C: op_cc(); break;
        case 0x1E: op_ncs(); break;
        case 0x20: op_nct(); break;
        case 0x28: op_sqr(); break;
        case 0x29: op_dcpl(); break;
        case 0x2A: op_dpct(); break;
        case 0x2D: op_avsz3(); break;
        case 0x2E: op_avsz4(); break;
        case 0x30: op_rtpt(); break;
        case 0x3D: op_gpf(); break;
        case 0x3E: op_gpl(); break;
        case 0x3F: op_ncct(); break;
        default: break;   // unknown opcodes do nothing but clear FLAG
    }
}

void Gte::rtp(int idx, bool last) {
    const Vec3s& v = v_[idx];
    int64_t m[3];
    for (int i = 0; i < 3; i++) {
        int64_t acc = check_mac(i + 1, ((int64_t)tr_[i] << 12) + rt_.m[i][0] * v.x);
        acc = check_mac(i + 1, acc + rt_.m[i][1] * v.y);
        acc = check_mac(i + 1, acc + rt_.m[i][2] * v.z);
        m[i] = acc;
        mac_[i + 1] = (int32_t)(acc >> (sf_ * 12));
    }
    set_ir(1, mac_[1], lm_);
    set_ir(2, mac_[2], lm_);
    // IR3: saturation flag is based on MAC3 >> 12 regardless of sf
    {
        const int64_t z12 = m[2] >> 12;
        if (z12 < -0x8000 || z12 > 0x7FFF) flag_ |= 1u << 22;
        const int32_t lo = lm_ ? 0 : -0x8000;
        const int32_t v3 = mac_[3];
        ir_[3] = (int16_t)(v3 < lo ? lo : (v3 > 0x7FFF ? 0x7FFF : v3));
    }
    push_sz(m[2] >> 12);
    const int64_t div = divide();
    const int64_t x = div * ir_[1] + ofx_;
    const int64_t y = div * ir_[2] + ofy_;
    set_mac0(x);
    set_mac0(y);
    push_sxy(x >> 16, y >> 16);
    if (last) {
        const int64_t d = div * dqa_ + dqb_;
        set_mac0(d);
        int64_t i0 = d >> 12;
        if (i0 < 0) { flag_ |= F_IR0; i0 = 0; }
        if (i0 > 0x1000) { flag_ |= F_IR0; i0 = 0x1000; }
        ir_[0] = (int16_t)i0;
    }
}

void Gte::op_rtps() { rtp(0, true); }
void Gte::op_rtpt() { rtp(0, false); rtp(1, false); rtp(2, true); }

void Gte::op_nclip() {
    const int64_t v = (int64_t)sx_[0] * sy_[1] + (int64_t)sx_[1] * sy_[2] + (int64_t)sx_[2] * sy_[0]
                    - (int64_t)sx_[0] * sy_[2] - (int64_t)sx_[1] * sy_[0] - (int64_t)sx_[2] * sy_[1];
    set_mac0(v);
}

void Gte::op_op() {
    const int32_t d1 = rt_.m[0][0], d2 = rt_.m[1][1], d3 = rt_.m[2][2];
    set_mac(1, (int64_t)ir_[3] * d2 - (int64_t)ir_[2] * d3);
    set_mac(2, (int64_t)ir_[1] * d3 - (int64_t)ir_[3] * d1);
    set_mac(3, (int64_t)ir_[2] * d1 - (int64_t)ir_[1] * d2);
    set_ir(1, mac_[1], lm_);
    set_ir(2, mac_[2], lm_);
    set_ir(3, mac_[3], lm_);
}

// Interpolation towards the far color: MAC1..3 must already contain the
// start value (shifted left by 12 relative to the IR scale).
void Gte::dpc_common(int32_t r, int32_t g, int32_t b) {
    const int64_t start[3] = {r, g, b};
    for (int i = 0; i < 3; i++) {
        const int64_t diff = ((int64_t)fc_[i] << 12) - start[i];
        check_mac(i + 1, diff);
        ir_[i + 1] = sat_ir(i + 1, (int32_t)(diff >> (sf_ * 12)), false);
    }
    for (int i = 0; i < 3; i++) set_mac(i + 1, (int64_t)ir_[i + 1] * ir_[0] + start[i]);
    push_rgb_from_mac();
    for (int i = 0; i < 3; i++) set_ir(i + 1, mac_[i + 1], lm_);
}

void Gte::op_dpcs() { dpc_common(rgbc_[0] << 16, rgbc_[1] << 16, rgbc_[2] << 16); }

void Gte::op_dpct() {
    for (int k = 0; k < 3; k++) {
        const uint8_t* c = rgb_fifo_[0];
        dpc_common(c[0] << 16, c[1] << 16, c[2] << 16);
    }
}

void Gte::op_intpl() {
    dpc_common((int32_t)ir_[1] << 12, (int32_t)ir_[2] << 12, (int32_t)ir_[3] << 12);
}

void Gte::op_dcpl() {
    dpc_common((rgbc_[0] * ir_[1]) << 4, (rgbc_[1] * ir_[2]) << 4, (rgbc_[2] * ir_[3]) << 4);
}

void Gte::mvmva(const Matrix& m, const int32_t* t, const int16_t* v, bool far_color_bug) {
    for (int i = 0; i < 3; i++) {
        const int64_t tt = t ? ((int64_t)t[i] << 12) : 0;
        if (far_color_bug) {
            // The first column is computed (affecting flags) but discarded.
            const int64_t first = check_mac(i + 1, tt + m.m[i][0] * v[0]);
            sat_ir(i + 1, (int32_t)(first >> (sf_ * 12)), false);
            int64_t acc = check_mac(i + 1, (int64_t)m.m[i][1] * v[1]);
            acc = check_mac(i + 1, acc + m.m[i][2] * v[2]);
            mac_[i + 1] = (int32_t)(acc >> (sf_ * 12));
        } else {
            int64_t acc = check_mac(i + 1, tt + m.m[i][0] * v[0]);
            acc = check_mac(i + 1, acc + m.m[i][1] * v[1]);
            acc = check_mac(i + 1, acc + m.m[i][2] * v[2]);
            mac_[i + 1] = (int32_t)(acc >> (sf_ * 12));
        }
    }
    for (int i = 1; i <= 3; i++) set_ir(i, mac_[i], lm_);
}

void Gte::op_mvmva(uint32_t cmd) {
    const int mx = (cmd >> 17) & 3, vsel = (cmd >> 15) & 3, cv = (cmd >> 13) & 3;
    Matrix garbage{};
    const Matrix* m = &rt_;
    if (mx == 1) m = &light_;
    else if (mx == 2) m = &color_;
    else if (mx == 3) {
        const int16_t r = (int16_t)(rgbc_[0] << 4);
        garbage.m[0][0] = (int16_t)-r; garbage.m[0][1] = r; garbage.m[0][2] = ir_[0];
        garbage.m[1][0] = garbage.m[1][1] = garbage.m[1][2] = rt_.m[0][2];
        garbage.m[2][0] = garbage.m[2][1] = garbage.m[2][2] = rt_.m[1][1];
        m = &garbage;
    }
    int16_t vec[3];
    if (vsel == 3) { vec[0] = ir_[1]; vec[1] = ir_[2]; vec[2] = ir_[3]; }
    else { vec[0] = v_[vsel].x; vec[1] = v_[vsel].y; vec[2] = v_[vsel].z; }
    const int32_t* t = cv == 0 ? tr_ : cv == 1 ? bk_ : cv == 2 ? fc_ : nullptr;
    mvmva(*m, t, vec, cv == 2);
}

// light matrix * vector -> IR, then background + color matrix * IR -> IR
void Gte::normal_color(int idx) {
    const int16_t v[3] = {v_[idx].x, v_[idx].y, v_[idx].z};
    mvmva(light_, nullptr, v, false);
    const int16_t i3[3] = {ir_[1], ir_[2], ir_[3]};
    mvmva(color_, bk_, i3, false);
}

void Gte::ncds(int idx) {
    normal_color(idx);
    dpc_common((rgbc_[0] * ir_[1]) << 4, (rgbc_[1] * ir_[2]) << 4, (rgbc_[2] * ir_[3]) << 4);
}

void Gte::nccs(int idx) {
    normal_color(idx);
    set_mac(1, (int64_t)(rgbc_[0] * ir_[1]) << 4);
    set_mac(2, (int64_t)(rgbc_[1] * ir_[2]) << 4);
    set_mac(3, (int64_t)(rgbc_[2] * ir_[3]) << 4);
    push_rgb_from_mac();
    for (int i = 1; i <= 3; i++) set_ir(i, mac_[i], lm_);
}

void Gte::ncs(int idx) {
    normal_color(idx);
    push_rgb_from_mac();
}

void Gte::op_ncds() { ncds(0); }
void Gte::op_ncdt() { ncds(0); ncds(1); ncds(2); }
void Gte::op_nccs() { nccs(0); }
void Gte::op_ncct() { nccs(0); nccs(1); nccs(2); }
void Gte::op_ncs() { ncs(0); }
void Gte::op_nct() { ncs(0); ncs(1); ncs(2); }

void Gte::op_cc() {
    const int16_t i3[3] = {ir_[1], ir_[2], ir_[3]};
    mvmva(color_, bk_, i3, false);
    set_mac(1, (int64_t)(rgbc_[0] * ir_[1]) << 4);
    set_mac(2, (int64_t)(rgbc_[1] * ir_[2]) << 4);
    set_mac(3, (int64_t)(rgbc_[2] * ir_[3]) << 4);
    push_rgb_from_mac();
    for (int i = 1; i <= 3; i++) set_ir(i, mac_[i], lm_);
}

void Gte::op_cdp() {
    const int16_t i3[3] = {ir_[1], ir_[2], ir_[3]};
    mvmva(color_, bk_, i3, false);
    dpc_common((rgbc_[0] * ir_[1]) << 4, (rgbc_[1] * ir_[2]) << 4, (rgbc_[2] * ir_[3]) << 4);
}

void Gte::op_sqr() {
    for (int i = 1; i <= 3; i++) set_mac(i, (int64_t)ir_[i] * ir_[i]);
    for (int i = 1; i <= 3; i++) set_ir(i, mac_[i], lm_);
}

void Gte::op_avsz3() {
    const int64_t v = (int64_t)zsf3_ * (sz_[1] + sz_[2] + sz_[3]);
    set_mac0(v);
    set_otz(v);
}

void Gte::op_avsz4() {
    const int64_t v = (int64_t)zsf4_ * (sz_[0] + sz_[1] + sz_[2] + sz_[3]);
    set_mac0(v);
    set_otz(v);
}

void Gte::op_gpf() {
    for (int i = 1; i <= 3; i++) set_mac(i, (int64_t)ir_[i] * ir_[0]);
    push_rgb_from_mac();
    for (int i = 1; i <= 3; i++) set_ir(i, mac_[i], lm_);
}

void Gte::op_gpl() {
    for (int i = 1; i <= 3; i++)
        set_mac(i, ((int64_t)mac_[i] << (sf_ * 12)) + (int64_t)ir_[i] * ir_[0]);
    push_rgb_from_mac();
    for (int i = 1; i <= 3; i++) set_ir(i, mac_[i], lm_);
}

}  // namespace psx
