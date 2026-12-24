// GPU: GP0/GP1 command processing, 1 MiB VRAM, software rasterizer,
// display configuration and video timing (scanlines, vblank).
#pragma once

#include <cstdint>
#include <vector>

#include "psx/dma.h"

namespace psx {

class Machine;

// Snapshot of what the video DAC outputs for one frame.
//
// `pixels` holds the display area (width x height). The picture is placed on
// a fixed "TV canvas" (canvas_w x canvas_h, same horizontal pixel size as the
// display area) at canvas_x/canvas_y as programmed by GP1(06h)/GP1(07h); the
// canvas covers 2560 GPU clocks x 288 (PAL) or 240 (NTSC) lines and is shown
// with a 4:3 aspect ratio.
struct DisplayFrame {
    int width = 0, height = 0;           // visible pixels of the display area
    bool rgb24 = false;
    bool enabled = false;
    bool interlaced = false;
    bool pal = true;
    int canvas_w = 0, canvas_h = 0;
    int canvas_x = 0, canvas_y = 0;
    std::vector<uint32_t> pixels;        // XRGB8888, width*height

    // Renders the full TV canvas (black borders) into `out`.
    void compose_canvas(std::vector<uint32_t>& out) const;
};

class Gpu : public DmaPort {
public:
    explicit Gpu(Machine& m);

    uint32_t read_data();     // GPUREAD
    uint32_t read_status();   // GPUSTAT
    void write_gp0(uint32_t v);
    void write_gp1(uint32_t v);

    // DmaPort
    void dma_to_device(const uint32_t* words, uint32_t count) override;
    void dma_from_device(uint32_t* words, uint32_t count) override;
    int64_t dma_busy_until() const override { return (busy_until2_ + 1) / 2; }

    void on_line_event();

    const uint16_t* vram() const { return vram_.data(); }
    uint16_t* vram() { return vram_.data(); }

    // Builds the picture currently being displayed.
    void capture_display(DisplayFrame& out) const;

    bool pal() const { return pal_; }
    int64_t cycles_per_line_fp() const;    // CPU cycles per line, 16.16
    uint64_t frame_count() const { return frames_; }

    // statistics for debugging / timing estimation
    uint64_t pixels_drawn() const { return pixels_drawn_; }

private:
    // ---- GP0 command state machine
    void gp0_command(const uint32_t* w);
    int gp0_length(uint32_t cmd) const;
    void begin_vram_write(const uint32_t* w);
    void begin_vram_read(const uint32_t* w);
    void vram_copy(const uint32_t* w);
    void fill_rect(const uint32_t* w);
    void set_draw_mode(uint32_t v);

    // ---- drawing (gpu_raster.cpp)
    struct Vertex { int x, y; int r, g, b; int u, v; };
    void draw_polygon(const uint32_t* w, uint32_t cmd);
    void draw_rect(const uint32_t* w, uint32_t cmd);
    void polyline_word(uint32_t v);
    void raster_triangle(const Vertex* v0, const Vertex* v1, const Vertex* v2,
                         bool textured, bool shaded, bool semi, bool raw, uint16_t clut, uint16_t tpage);
    void raster_line(const Vertex& a, const Vertex& b, bool shaded, bool semi);
    inline void plot(int x, int y, uint16_t color, bool semi_pixel, int semi_mode);
    inline uint16_t texel(int u, int v, int tp_x, int tp_y, int depth, int clut_x, int clut_y) const;

    Machine& m_;
    std::vector<uint16_t> vram_;

    // FIFO / command assembly
    uint32_t cmd_buf_[64]{};
    int cmd_len_ = 0;
    int cmd_need_ = 0;
    bool polyline_ = false;
    bool poly_shaded_ = false, poly_semi_ = false, poly_expect_color_ = false;
    uint32_t poly_color_ = 0;

    enum class Xfer { None, ToVram, FromVram } xfer_ = Xfer::None;
    int xfer_x_ = 0, xfer_y_ = 0, xfer_w_ = 0, xfer_h_ = 0, xfer_i_ = 0;
    uint32_t gpuread_ = 0;

    // draw state (GP0 E1..E6)
    uint32_t texpage_ = 0;          // E1 bits 0..13
    bool tex_disable_ = false;
    bool rect_flip_x_ = false, rect_flip_y_ = false;
    uint32_t tex_window_ = 0;       // E2
    int tw_mask_x_ = 0, tw_mask_y_ = 0, tw_off_x_ = 0, tw_off_y_ = 0;
    int clip_x1_ = 0, clip_y1_ = 0, clip_x2_ = 0, clip_y2_ = 0;   // E3/E4 (inclusive)
    int off_x_ = 0, off_y_ = 0;     // E5
    bool set_mask_ = false, check_mask_ = false;   // E6
    bool dither_ = false;

    // display state (GP1)
    bool display_disabled_ = true;
    uint32_t dma_dir_ = 0;
    int disp_x_ = 0, disp_y_ = 0;
    int hrange_x1_ = 0x200, hrange_x2_ = 0xC00;
    int vrange_y1_ = 0x10, vrange_y2_ = 0x100;
    uint32_t disp_mode_ = 0;        // GP1(08)
    bool pal_ = true;
    bool irq1_ = false;

    // video timing
    int line_ = 0;
    uint64_t frames_ = 0;
    bool field_odd_ = false;
    int64_t line_fp_acc_ = 0;       // fractional cycle accumulator (16.16)
    int64_t next_line_at_ = 0;

    Vertex poly_prev_{};
    uint64_t pixels_drawn_ = 0;

    // Rendering time model (see docs/TIMING.md): the GPU is busy until
    // busy_until2_ (in half CPU cycles); costs follow Mednafen's model.
    int64_t busy_until2_ = 0;
    uint32_t clut_cache_key_ = 0xFFFFFFFFu;
    // texture cache timing (256 lines of 8 bytes, Mednafen's GetTexel tags)
    mutable uint32_t tc_tag_[256];
    mutable uint32_t tc_last_line_ = ~0u;
    mutable int64_t tc_cost_ = 0;   // accumulated miss cost of the current primitive
    void tc_invalidate() {
        for (auto& t : tc_tag_) t = ~0u;
        tc_last_line_ = ~0u;
    }
    void set_texpage(uint32_t tp);   // updates the page bits, invalidating the cache when needed
    void charge(int64_t half_cycles);
    void charge_clut(uint16_t clut, int depth);
    bool busy() const;
};

}  // namespace psx
