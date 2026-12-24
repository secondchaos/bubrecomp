// GTE behaviour (values derived from the documented algorithms).
#include "psx/gte.h"
#include "test_framework.h"

using psx::Gte;

namespace {
void identity(Gte& g) {
    g.write_ctrl(0, 0x00001000);   // RT11=1.0, RT12=0
    g.write_ctrl(1, 0x00000000);
    g.write_ctrl(2, 0x00001000);
    g.write_ctrl(3, 0x00000000);
    g.write_ctrl(4, 0x00001000);
}
}  // namespace

TEST(gte_rtps_projects_point) {
    Gte g;
    identity(g);
    g.write_ctrl(5, 0);   // TRX
    g.write_ctrl(6, 0);
    g.write_ctrl(7, 0);
    g.write_ctrl(24, 160 << 16);   // OFX
    g.write_ctrl(25, 120 << 16);   // OFY
    g.write_ctrl(26, 256);         // H
    g.write_data(0, (uint32_t)(100 & 0xFFFF) | ((uint32_t)(50 & 0xFFFF) << 16));
    g.write_data(1, 512);          // VZ0
    g.command(0x00080001);         // RTPS sf=1
    const uint32_t sxy = g.read_data(14);
    const int sx = (int16_t)(sxy & 0xFFFF), sy = (int16_t)(sxy >> 16);
    // x' = 160 + 100*256/512 = 210, y' = 120 + 50*256/512 = 145
    CHECK_EQ(sx, 210);
    CHECK_EQ(sy, 145);
    CHECK_EQ(g.read_data(19), 512u);   // SZ3
}

TEST(gte_division_overflow_flag) {
    Gte g;
    identity(g);
    g.write_ctrl(26, 1000);
    g.write_data(0, 0);
    g.write_data(1, 1);            // z tiny -> H/SZ overflow
    g.command(0x00080001);
    CHECK((g.read_ctrl(31) & (1u << 17)) != 0);
    CHECK((g.read_ctrl(31) & 0x80000000u) != 0);
}

TEST(gte_nclip_and_avsz3) {
    Gte g;
    g.write_data(12, 0 | (0u << 16));
    g.write_data(13, 10 | (0u << 16));
    g.write_data(14, 0 | (10u << 16));
    g.command(0x00000006);   // NCLIP
    CHECK_EQ((int32_t)g.read_data(24), 100);
    g.write_data(17, 100);
    g.write_data(18, 200);
    g.write_data(19, 300);
    g.write_ctrl(29, 0x555);   // ZSF3 ~ 1/3 * 4096
    g.command(0x0000002D);    // AVSZ3
    CHECK_EQ(g.read_data(7), (uint32_t)((0x555 * 600) >> 12));
}

TEST(gte_lzcs_lzcr) {
    Gte g;
    g.write_data(30, 0x00010000);
    CHECK_EQ(g.read_data(31), 15u);
    g.write_data(30, 0xFFFF0000);
    CHECK_EQ(g.read_data(31), 16u);
    g.write_data(30, 0);
    CHECK_EQ(g.read_data(31), 32u);
}

TEST(gte_irgb_orgb) {
    Gte g;
    g.write_data(28, 0x7FFF);
    CHECK_EQ(g.read_data(9), 0x1Fu << 7);
    CHECK_EQ(g.read_data(29), 0x7FFFu);
}
