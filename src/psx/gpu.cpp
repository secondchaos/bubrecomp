#include "psx/gpu.h"

#include <algorithm>
#include <cstring>

#include "core/log.h"
#include "psx/machine.h"
#include "psx/timing.h"

namespace psx {

Gpu::Gpu(Machine& m) : m_(m), vram_(1024 * 512, 0) {
    tc_invalidate();
    next_line_at_ = cycles_per_line_fp() >> 16;
    m_.scheduler.schedule(EventId::VideoLine, next_line_at_);
}

int64_t Gpu::cycles_per_line_fp() const {
    // GPU clocks per line converted to CPU cycles (16.16 fixed point).
    if (pal_) return ((int64_t)kGpuClocksPerLinePal << 16) * kCpuClock / kGpuClockPal;
    return ((int64_t)kGpuClocksPerLineNtsc << 16) * kCpuClock / kGpuClockNtsc;
}

// ---------------------------------------------------------------- timing
void Gpu::on_line_event() {
    const int lines = pal_ ? kLinesPerFramePal : kLinesPerFrameNtsc;
    line_++;
    if (line_ >= lines) {
        line_ = 0;
        frames_++;
        if (disp_mode_ & 0x20) field_odd_ = !field_odd_;
    }
    if (line_ == vrange_y2_ || (vrange_y2_ >= lines && line_ == lines - 1)) {
        m_.irq.raise(irq::VBLANK);
        m_.timers.on_vblank(true);
        m_.on_vblank();
    } else if (line_ == vrange_y1_) {
        m_.timers.on_vblank(false);
    }
    // schedule the next line with exact fractional timing
    line_fp_acc_ += cycles_per_line_fp();
    const int64_t whole = line_fp_acc_ >> 16;
    line_fp_acc_ &= 0xFFFF;
    next_line_at_ += whole;
    m_.scheduler.schedule(EventId::VideoLine, next_line_at_);
}

// ---------------------------------------------------------------- timing model
void Gpu::charge(int64_t half_cycles) {
    const int64_t now2 = m_.cpu.cycles * 2;
    if (busy_until2_ < now2) busy_until2_ = now2;
    busy_until2_ += half_cycles;
}

void Gpu::charge_clut(uint16_t clut, int depth) {
    if (depth >= 2) return;
    const uint32_t key = (uint32_t)(clut & 0x7FFF) | ((uint32_t)depth << 16);
    if (key == clut_cache_key_) return;
    clut_cache_key_ = key;
    charge(depth ? 256 : 16);
}

bool Gpu::busy() const { return busy_until2_ > m_.cpu.cycles * 2; }

// ---------------------------------------------------------------- registers
uint32_t Gpu::read_status() {
    uint32_t s = texpage_ & 0x7FF;
    s |= (uint32_t)set_mask_ << 11;
    s |= (uint32_t)check_mask_ << 12;
    const bool interlace = disp_mode_ & 0x20;
    s |= (uint32_t)(interlace ? field_odd_ : true) << 13;
    s |= (uint32_t)((disp_mode_ >> 7) & 1) << 14;
    s |= (uint32_t)tex_disable_ << 15;
    s |= (uint32_t)((disp_mode_ >> 6) & 1) << 16;
    s |= (uint32_t)(disp_mode_ & 3) << 17;
    s |= (uint32_t)((disp_mode_ >> 2) & 1) << 19;
    s |= (uint32_t)pal_ << 20;
    s |= (uint32_t)((disp_mode_ >> 4) & 1) << 21;
    s |= (uint32_t)interlace << 22;
    s |= (uint32_t)display_disabled_ << 23;
    s |= (uint32_t)irq1_ << 24;
    const bool ready_cmd = !busy() && xfer_ == Xfer::None && cmd_len_ == 0;
    const bool ready_send = xfer_ == Xfer::FromVram;
    const bool ready_dma = true;
    s |= (uint32_t)ready_cmd << 26;
    s |= (uint32_t)ready_send << 27;
    s |= (uint32_t)ready_dma << 28;
    s |= (dma_dir_ & 3) << 29;
    bool dreq = false;
    switch (dma_dir_) {
        case 1: dreq = true; break;
        case 2: dreq = ready_dma; break;
        case 3: dreq = ready_send; break;
        default: break;
    }
    s |= (uint32_t)dreq << 25;
    // bit 31: even/odd line being drawn (0 during vblank)
    const bool in_vblank = line_ < vrange_y1_ || line_ >= vrange_y2_;
    bool odd = interlace ? field_odd_ : (line_ & 1);
    if (in_vblank) odd = false;
    s |= (uint32_t)odd << 31;
    return s;
}

uint32_t Gpu::read_data() {
    if (xfer_ == Xfer::FromVram) {
        uint32_t v = 0;
        for (int k = 0; k < 2; k++) {
            const int x = (xfer_x_ + (xfer_i_ % xfer_w_)) & 1023;
            const int y = (xfer_y_ + (xfer_i_ / xfer_w_)) & 511;
            v |= (uint32_t)vram_[y * 1024 + x] << (16 * k);
            xfer_i_++;
            if (xfer_i_ >= xfer_w_ * xfer_h_) {
                xfer_ = Xfer::None;
                break;
            }
        }
        gpuread_ = v;
    }
    return gpuread_;
}

void Gpu::write_gp1(uint32_t v) {
    const uint32_t cmd = (v >> 24) & 0x3F;
    switch (cmd) {
        case 0x00:   // reset
            if (busy_until2_ > m_.cpu.cycles * 2) busy_until2_ = m_.cpu.cycles * 2;
            cmd_len_ = 0;
            xfer_ = Xfer::None;
            irq1_ = false;
            display_disabled_ = true;
            dma_dir_ = 0;
            disp_x_ = disp_y_ = 0;
            hrange_x1_ = 0x200;
            hrange_x2_ = 0x200 + 256 * 10;
            vrange_y1_ = 0x10;
            vrange_y2_ = 0x10 + 240;
            disp_mode_ = 0;
            set_draw_mode(0);
            tex_window_ = 0;
            tw_mask_x_ = tw_mask_y_ = tw_off_x_ = tw_off_y_ = 0;
            clip_x1_ = clip_y1_ = clip_x2_ = clip_y2_ = 0;
            off_x_ = off_y_ = 0;
            set_mask_ = check_mask_ = false;
            break;
        case 0x01:
            if (busy_until2_ > m_.cpu.cycles * 2) busy_until2_ = m_.cpu.cycles * 2;
            cmd_len_ = 0;
            polyline_ = false;
            if (xfer_ == Xfer::ToVram) xfer_ = Xfer::None;
            break;
        case 0x02: irq1_ = false; break;
        case 0x03: display_disabled_ = v & 1; break;
        case 0x04: dma_dir_ = v & 3; break;
        case 0x05:
            disp_x_ = v & 0x3FE;
            disp_y_ = (v >> 10) & 0x1FF;
            break;
        case 0x06:
            hrange_x1_ = v & 0xFFF;
            hrange_x2_ = (v >> 12) & 0xFFF;
            LOG_DEBUG("gpu", "horizontal range %X..%X", hrange_x1_, hrange_x2_);
            break;
        case 0x07:
            vrange_y1_ = v & 0x3FF;
            vrange_y2_ = (v >> 10) & 0x3FF;
            LOG_DEBUG("gpu", "vertical range %d..%d", vrange_y1_, vrange_y2_);
            break;
        case 0x08: {
            const bool was_pal = pal_;
            disp_mode_ = v & 0xFF;
            pal_ = (v >> 3) & 1;
            LOG_DEBUG("gpu", "display mode %02X", disp_mode_);
            if (was_pal != pal_) LOG_INFO("gpu", "video mode %s", pal_ ? "PAL" : "NTSC");
            static const int divs[4] = {10, 8, 5, 4};
            m_.timers.set_dotclock_divider((disp_mode_ & 0x40) ? 7 : divs[disp_mode_ & 3]);
            break;
        }
        case 0x09: break;
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
        case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
            switch (v & 7) {
                case 2: gpuread_ = tex_window_; break;
                case 3: gpuread_ = (uint32_t)(clip_x1_ | (clip_y1_ << 10)); break;
                case 4: gpuread_ = (uint32_t)(clip_x2_ | (clip_y2_ << 10)); break;
                case 5: gpuread_ = (uint32_t)((off_x_ & 0x7FF) | ((off_y_ & 0x7FF) << 11)); break;
                case 7: gpuread_ = 2; break;   // GPU version
                default: break;
            }
            break;
        default: break;
    }
}

// ---------------------------------------------------------------- GP0
int Gpu::gp0_length(uint32_t c) const {
    if (c >= 0x20 && c < 0x40) {
        const bool gouraud = c & 0x10, quad = c & 0x08, tex = c & 0x04;
        const int n = quad ? 4 : 3;
        return 1 + n * (1 + (tex ? 1 : 0)) + (gouraud ? n - 1 : 0);
    }
    if (c >= 0x40 && c < 0x60) {
        const bool gouraud = c & 0x10;
        return gouraud ? 4 : 3;   // polylines continue until the terminator
    }
    if (c >= 0x60 && c < 0x80) {
        const bool tex = c & 0x04;
        const int size = (c >> 3) & 3;
        return 2 + (tex ? 1 : 0) + (size == 0 ? 1 : 0);
    }
    if (c >= 0x80 && c < 0xA0) return 4;
    if (c >= 0xA0 && c < 0xC0) return 3;
    if (c >= 0xC0 && c < 0xE0) return 3;
    if (c == 0x02) return 3;
    return 1;
}

void Gpu::write_gp0(uint32_t v) {
    if (xfer_ == Xfer::ToVram) {
        for (int k = 0; k < 2; k++) {
            const int x = (xfer_x_ + (xfer_i_ % xfer_w_)) & 1023;
            const int y = (xfer_y_ + (xfer_i_ / xfer_w_)) & 511;
            const uint16_t px = (uint16_t)(v >> (16 * k));
            uint16_t& dst = vram_[y * 1024 + x];
            if (!(check_mask_ && (dst & 0x8000))) dst = px | (set_mask_ ? 0x8000 : 0);
            xfer_i_++;
            if (xfer_i_ >= xfer_w_ * xfer_h_) {
                xfer_ = Xfer::None;
                break;
            }
        }
        return;
    }
    if (polyline_) {
        polyline_word(v);
        return;
    }
    if (cmd_len_ == 0) {
        const uint32_t c = v >> 24;
        cmd_need_ = gp0_length(c);
    }
    cmd_buf_[cmd_len_++] = v;
    if (cmd_len_ < cmd_need_) return;
    cmd_len_ = 0;
    gp0_command(cmd_buf_);
}

void Gpu::gp0_command(const uint32_t* w) {
    const uint32_t c = w[0] >> 24;
    if (c >= 0x20 && c < 0x40) { draw_polygon(w, c); return; }
    if (c >= 0x40 && c < 0x60) {
        const bool shaded = c & 0x10, semi = c & 0x02;
        Vertex v0{}, v1{};
        v0.r = (int)(w[0] & 0xFF); v0.g = (int)((w[0] >> 8) & 0xFF); v0.b = (int)((w[0] >> 16) & 0xFF);
        v0.x = ((int)(w[1] << 21) >> 21); v0.y = ((int)(w[1] << 5) >> 21);
        int k = 2;
        if (shaded) {
            v1.r = (int)(w[2] & 0xFF); v1.g = (int)((w[2] >> 8) & 0xFF); v1.b = (int)((w[2] >> 16) & 0xFF);
            k = 3;
        } else {
            v1.r = v0.r; v1.g = v0.g; v1.b = v0.b;
        }
        v1.x = ((int)(w[k] << 21) >> 21); v1.y = ((int)(w[k] << 5) >> 21);
        raster_line(v0, v1, shaded, semi);
        if (c & 0x08) {
            polyline_ = true;
            poly_shaded_ = shaded;
            poly_semi_ = semi;
            poly_prev_ = v1;
            poly_color_ = (uint32_t)(v1.r | (v1.g << 8) | (v1.b << 16));
            poly_expect_color_ = shaded;
        }
        return;
    }
    if (c >= 0x60 && c < 0x80) { draw_rect(w, c); return; }
    if (c >= 0x80 && c < 0xA0) { tc_invalidate(); vram_copy(w); return; }
    if (c >= 0xA0 && c < 0xC0) { tc_invalidate(); begin_vram_write(w); return; }
    if (c >= 0xC0 && c < 0xE0) { tc_invalidate(); begin_vram_read(w); return; }
    switch (c) {
        case 0x00: break;
        case 0x01: tc_invalidate(); clut_cache_key_ = 0xFFFFFFFFu; break;   // clear cache
        case 0x02: fill_rect(w); break;
        case 0x1F: irq1_ = true; m_.irq.raise(irq::GPU); break;
        case 0xE1: set_draw_mode(w[0]); break;
        case 0xE2:
            tex_window_ = w[0] & 0xFFFFF;
            tw_mask_x_ = (int)(w[0] & 0x1F);
            tw_mask_y_ = (int)((w[0] >> 5) & 0x1F);
            tw_off_x_ = (int)((w[0] >> 10) & 0x1F);
            tw_off_y_ = (int)((w[0] >> 15) & 0x1F);
            break;
        case 0xE3:
            clip_x1_ = (int)(w[0] & 0x3FF);
            clip_y1_ = (int)((w[0] >> 10) & 0x1FF);
            break;
        case 0xE4:
            clip_x2_ = (int)(w[0] & 0x3FF);
            clip_y2_ = (int)((w[0] >> 10) & 0x1FF);
            break;
        case 0xE5:
            off_x_ = ((int)(w[0] << 21)) >> 21;
            off_y_ = ((int)(w[0] << 10)) >> 21;
            break;
        case 0xE6:
            set_mask_ = w[0] & 1;
            check_mask_ = (w[0] >> 1) & 1;
            break;
        default: break;
    }
}

void Gpu::set_texpage(uint32_t tp) {
    // like the reference: a different page, or a change between 4-bit and
    // the other modes, flushes the texture cache
    const uint32_t old = texpage_;
    const bool old_mode = ((old >> 7) & 3) != 0, new_mode = ((tp >> 7) & 3) != 0;
    if ((old & 0x1F) != (tp & 0x1F) || old_mode != new_mode) tc_invalidate();
    texpage_ = tp;
}

void Gpu::set_draw_mode(uint32_t v) {
    set_texpage(v & 0x7FF);
    dither_ = (v >> 9) & 1;
    if (((v >> 11) & 1) != (uint32_t)tex_disable_) tc_invalidate();
    tex_disable_ = (v >> 11) & 1;
    rect_flip_x_ = (v >> 12) & 1;
    rect_flip_y_ = (v >> 13) & 1;
}

void Gpu::begin_vram_write(const uint32_t* w) {
    xfer_x_ = (int)(w[1] & 0x3FF);
    xfer_y_ = (int)((w[1] >> 16) & 0x1FF);
    xfer_w_ = (int)(((w[2] & 0xFFFF) - 1) & 0x3FF) + 1;
    xfer_h_ = (int)((((w[2] >> 16) & 0xFFFF) - 1) & 0x1FF) + 1;
    xfer_i_ = 0;
    xfer_ = Xfer::ToVram;
    LOG_TRACE("gpu", "@%lld vram write %d,%d %dx%d", (long long)m_.cpu.cycles, xfer_x_, xfer_y_, xfer_w_, xfer_h_);
}

void Gpu::begin_vram_read(const uint32_t* w) {
    xfer_x_ = (int)(w[1] & 0x3FF);
    xfer_y_ = (int)((w[1] >> 16) & 0x1FF);
    xfer_w_ = (int)(((w[2] & 0xFFFF) - 1) & 0x3FF) + 1;
    xfer_h_ = (int)((((w[2] >> 16) & 0xFFFF) - 1) & 0x1FF) + 1;
    xfer_i_ = 0;
    xfer_ = Xfer::FromVram;
}

void Gpu::vram_copy(const uint32_t* w) {
    const int sx = (int)(w[1] & 0x3FF), sy = (int)((w[1] >> 16) & 0x1FF);
    const int dx = (int)(w[2] & 0x3FF), dy = (int)((w[2] >> 16) & 0x1FF);
    const int cw = (int)(((w[3] & 0xFFFF) - 1) & 0x3FF) + 1;
    const int ch = (int)((((w[3] >> 16) & 0xFFFF) - 1) & 0x1FF) + 1;
    std::vector<uint16_t> tmp((size_t)cw);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) tmp[x] = vram_[((sy + y) & 511) * 1024 + ((sx + x) & 1023)];
        for (int x = 0; x < cw; x++) {
            uint16_t& dst = vram_[((dy + y) & 511) * 1024 + ((dx + x) & 1023)];
            if (check_mask_ && (dst & 0x8000)) continue;
            dst = tmp[x] | (set_mask_ ? 0x8000 : 0);
        }
    }
    pixels_drawn_ += (uint64_t)cw * ch * 2;
    charge((int64_t)cw * ch * 2);
}

void Gpu::fill_rect(const uint32_t* w) {
    const uint32_t c = w[0];
    const uint16_t px = (uint16_t)(((c >> 3) & 0x1F) | (((c >> 11) & 0x1F) << 5) | (((c >> 19) & 0x1F) << 10));
    const int x0 = (int)(w[1] & 0x3F0), y0 = (int)((w[1] >> 16) & 0x1FF);
    const int fw = (int)(((w[2] & 0x3FF) + 0xF) & ~0xF), fh = (int)((w[2] >> 16) & 0x1FF);
    for (int y = 0; y < fh; y++)
        for (int x = 0; x < fw; x++) vram_[((y0 + y) & 511) * 1024 + ((x0 + x) & 1023)] = px;
    pixels_drawn_ += (uint64_t)fw * fh / 2;
    charge(46 + (int64_t)fh * ((fw >> 3) + 9));
}

void Gpu::polyline_word(uint32_t v) {
    if ((v & 0xF000F000u) == 0x50005000u) {
        polyline_ = false;
        return;
    }
    if (poly_expect_color_) {
        poly_color_ = v & 0xFFFFFF;
        poly_expect_color_ = false;
        return;
    }
    Vertex nv{};
    nv.x = ((int)(v << 21) >> 21);
    nv.y = ((int)(v << 5) >> 21);
    nv.r = (int)(poly_color_ & 0xFF);
    nv.g = (int)((poly_color_ >> 8) & 0xFF);
    nv.b = (int)((poly_color_ >> 16) & 0xFF);
    raster_line(poly_prev_, nv, poly_shaded_, poly_semi_);
    poly_prev_ = nv;
    poly_expect_color_ = poly_shaded_;
}

// ---------------------------------------------------------------- DMA
void Gpu::dma_to_device(const uint32_t* words, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) write_gp0(words[i]);
}

void Gpu::dma_from_device(uint32_t* words, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) words[i] = read_data();
}

// ---------------------------------------------------------------- display
void DisplayFrame::compose_canvas(std::vector<uint32_t>& out) const {
    out.assign((size_t)canvas_w * canvas_h, 0xFF000000u);
    for (int y = 0; y < height; y++) {
        const int cy = canvas_y + y;
        if (cy < 0 || cy >= canvas_h) continue;
        for (int x = 0; x < width; x++) {
            const int cx = canvas_x + x;
            if (cx < 0 || cx >= canvas_w) continue;
            out[(size_t)cy * canvas_w + cx] = pixels[(size_t)y * width + x];
        }
    }
}

void Gpu::capture_display(DisplayFrame& out) const {
    static const int widths[4] = {256, 320, 512, 640};
    static const int divs[4] = {10, 8, 5, 4};
    const bool hr2 = disp_mode_ & 0x40;
    const int div = hr2 ? 7 : divs[disp_mode_ & 3];
    const int full_w = hr2 ? 368 : widths[disp_mode_ & 3];
    const bool interlace480 = (disp_mode_ & 0x24) == 0x24;
    int w = (hrange_x2_ - hrange_x1_) / div;
    w = std::clamp((w + 2) & ~3, 0, full_w);
    if (w <= 0) w = full_w;
    int h = vrange_y2_ - vrange_y1_;
    h = std::clamp(h, 0, pal_ ? 288 : 240);
    if (interlace480) h *= 2;
    out.width = w;
    out.height = h;
    out.rgb24 = disp_mode_ & 0x10;
    out.enabled = !display_disabled_;
    out.interlaced = disp_mode_ & 0x20;
    out.pal = pal_;
    // position on the PAL/NTSC TV canvas (see DisplayFrame)
    const int lines = pal_ ? 288 : 240;
    const int first_line = pal_ ? 24 : 16;
    out.canvas_w = 2560 / div;
    out.canvas_h = interlace480 ? lines * 2 : lines;
    out.canvas_x = (hrange_x1_ - 0x260) / div;
    out.canvas_y = (vrange_y1_ - first_line) * (interlace480 ? 2 : 1);
    out.pixels.assign((size_t)w * h, 0);
    if (display_disabled_) return;
    for (int y = 0; y < h; y++) {
        const int vy = (disp_y_ + y) & 511;
        uint32_t* row = out.pixels.data() + (size_t)y * w;
        if (out.rgb24) {
            const uint8_t* line = reinterpret_cast<const uint8_t*>(vram_.data() + vy * 1024);
            for (int x = 0; x < w; x++) {
                const int bx = (disp_x_ * 2 + x * 3) % 2048;
                const uint8_t r = line[bx], g = line[(bx + 1) % 2048], b = line[(bx + 2) % 2048];
                row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        } else {
            for (int x = 0; x < w; x++) {
                const uint16_t p = vram_[vy * 1024 + ((disp_x_ + x) & 1023)];
                const uint32_t r = (p & 0x1F) << 3, g = ((p >> 5) & 0x1F) << 3, b = ((p >> 10) & 0x1F) << 3;
                row[x] = 0xFF000000u | ((r | r >> 5) << 16) | ((g | g >> 5) << 8) | (b | b >> 5);
            }
        }
    }
}

}  // namespace psx
