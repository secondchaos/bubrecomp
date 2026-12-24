// Geometry Transformation Engine (COP2) of the PlayStation.
//
// Complete implementation of the register file, all documented commands,
// saturation flags and the hardware's unsigned Newton-Raphson division used
// by the perspective transformation (RTPS/RTPT).
#pragma once

#include <cstdint>

namespace psx {

class Gte {
public:
    uint32_t read_data(int reg) const;
    void write_data(int reg, uint32_t v);
    uint32_t read_ctrl(int reg) const;
    void write_ctrl(int reg, uint32_t v);
    void command(uint32_t cmd);

    void reset();

private:
    struct Vec3s { int16_t x, y, z; };
    struct Matrix { int16_t m[3][3]; };

    // data registers
    Vec3s v_[3]{};
    uint8_t rgbc_[4]{};
    uint16_t otz_ = 0;
    int16_t ir_[4]{};
    int16_t sx_[3]{}, sy_[3]{};
    uint16_t sz_[4]{};
    uint8_t rgb_fifo_[3][4]{};
    uint32_t res1_ = 0;
    int32_t mac_[4]{};
    uint32_t lzcs_ = 0, lzcr_ = 32;

    // control registers
    Matrix rt_{}, light_{}, color_{};
    int32_t tr_[3]{}, bk_[3]{}, fc_[3]{};
    int32_t ofx_ = 0, ofy_ = 0;
    uint16_t h_ = 0;
    int16_t dqa_ = 0;
    int32_t dqb_ = 0;
    int16_t zsf3_ = 0, zsf4_ = 0;
    uint32_t flag_ = 0;

    // per-command state
    int sf_ = 0;
    bool lm_ = false;

    int64_t check_mac(int idx, int64_t v);
    int32_t set_mac(int idx, int64_t v);
    void set_mac0(int64_t v);
    int16_t sat_ir(int idx, int32_t v, bool lm);
    void set_ir(int idx, int32_t v, bool lm);
    void set_otz(int64_t v);
    void push_sz(int64_t v);
    void push_sxy(int64_t x, int64_t y);
    void push_rgb_from_mac();
    uint32_t divide();

    void mvmva(const Matrix& m, const int32_t* t, const int16_t* v, bool far_color_bug);
    void rtp(int idx, bool last);
    void ncds(int idx);
    void nccs(int idx);
    void ncs(int idx);
    void normal_color(int idx);     // shared light/color part
    void color_depth_cue_tail();
    void dpc_common(int32_t r, int32_t g, int32_t b);

    void op_rtps();
    void op_rtpt();
    void op_nclip();
    void op_op();
    void op_dpcs();
    void op_dpct();
    void op_intpl();
    void op_mvmva(uint32_t cmd);
    void op_ncds();
    void op_ncdt();
    void op_nccs();
    void op_ncct();
    void op_ncs();
    void op_nct();
    void op_cdp();
    void op_cc();
    void op_sqr();
    void op_dcpl();
    void op_avsz3();
    void op_avsz4();
    void op_gpf();
    void op_gpl();
};

}  // namespace psx
