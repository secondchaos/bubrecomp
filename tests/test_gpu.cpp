// GPU rasterization rules.
#include "psx/machine.h"
#include "test_framework.h"

using namespace psx;

namespace {

struct Fixture {
    Machine m{nullptr};
    Gpu& g = m.gpu;
    Fixture() {
        g.write_gp0(0xE3000000);                       // draw area 0,0
        g.write_gp0(0xE4000000 | (511u << 10) | 1023);  // to 1023,511
        g.write_gp0(0xE5000000);                       // offset 0,0
    }
    uint16_t px(int x, int y) const { return g.vram()[y * 1024 + x]; }
};

}  // namespace

TEST(gpu_fill_rect) {
    Fixture f;
    f.g.write_gp0(0x020000FF);           // red
    f.g.write_gp0(0x00100010);           // x=16 y=16
    f.g.write_gp0(0x00040010);           // 16x4
    CHECK_EQ(f.px(16, 16), 0x001Fu);
    CHECK_EQ(f.px(31, 19), 0x001Fu);
    CHECK_EQ(f.px(32, 16), 0u);
    CHECK_EQ(f.px(16, 20), 0u);
}

TEST(gpu_flat_rectangle_exclusive_edges) {
    Fixture f;
    f.g.write_gp0(0x6000FF00);           // green, variable size
    f.g.write_gp0(0x00200020);           // 32,32
    f.g.write_gp0(0x00020003);           // 3x2
    CHECK_EQ(f.px(32, 32), 0x03E0u);
    CHECK_EQ(f.px(34, 33), 0x03E0u);
    CHECK_EQ(f.px(35, 32), 0u);
    CHECK_EQ(f.px(32, 34), 0u);
}

TEST(gpu_triangle_top_left_rule) {
    Fixture f;
    // flat triangle covering the square 0..4 x 0..4 (upper-left half)
    f.g.write_gp0(0x200000FF);
    f.g.write_gp0(0x00000000);           // (0,0)
    f.g.write_gp0(0x00000004);           // (4,0)
    f.g.write_gp0(0x00040000);           // (0,4)
    CHECK_EQ(f.px(0, 0), 0x001Fu);
    CHECK_EQ(f.px(3, 0), 0x001Fu);
    CHECK_EQ(f.px(4, 0), 0u);            // right edge excluded
    CHECK_EQ(f.px(0, 3), 0x001Fu);
    CHECK_EQ(f.px(0, 4), 0u);            // bottom edge excluded
}

TEST(gpu_textured_sprite_with_clut_and_transparency) {
    Fixture f;
    // CLUT at (0,256): entry 1 = blue, entry 0 = transparent
    f.g.vram()[256 * 1024 + 1] = 0x7C00;
    // 4-bit texture page at x=64: texel (0,0)=1, (1,0)=0
    f.g.vram()[0 * 1024 + 64] = 0x0001;
    f.g.write_gp0(0xE1000001);           // texpage x=64, 4 bit
    f.g.write_gp0(0x65808080);           // textured raw sprite, variable size
    f.g.write_gp0(0x00500050);           // at 80,80
    f.g.write_gp0((uint32_t)(256 << 6) << 16);   // clut y=256, uv 0,0
    f.g.write_gp0(0x00010002);           // 2x1
    CHECK_EQ(f.px(80, 80), 0x7C00u);
    CHECK_EQ(f.px(81, 80), 0u);          // texel 0 is not drawn
}

TEST(gpu_vram_transfer_roundtrip) {
    Fixture f;
    f.g.write_gp0(0xA0000000);
    f.g.write_gp0(0x00100100);           // 256,16
    f.g.write_gp0(0x00010002);           // 2x1
    f.g.write_gp0(0x22221111);
    CHECK_EQ(f.px(256, 16), 0x1111u);
    CHECK_EQ(f.px(257, 16), 0x2222u);
    f.g.write_gp0(0xC0000000);
    f.g.write_gp0(0x00100100);
    f.g.write_gp0(0x00010002);
    CHECK_EQ(f.g.read_data(), 0x22221111u);
}
