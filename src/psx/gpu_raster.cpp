// Software rasterizer of the PlayStation GPU.
#include <algorithm>
#include <cstdlib>

#include "psx/gpu.h"

namespace psx {

namespace {

constexpr int kDither[4][4] = {
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
};

inline int sext11(uint32_t v) { return ((int)(v << 21)) >> 21; }

inline uint16_t to15(int r, int g, int b) {
    return (uint16_t)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10));
}

inline int clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

}  // namespace

inline uint16_t Gpu::texel(int u, int v, int tp_x, int tp_y, int depth, int clut_x, int clut_y) const {
    u = (u & ~(tw_mask_x_ * 8)) | ((tw_off_x_ & tw_mask_x_) * 8);
    v = (v & ~(tw_mask_y_ * 8)) | ((tw_off_y_ & tw_mask_y_) * 8);
    u &= 0xFF;
    v &= 0xFF;
    const int y = (tp_y + v) & 511;
    {
        // texture cache timing: one 8-byte line per tag, miss costs 4
        const uint32_t hx = (uint32_t)((tp_x + (u >> (depth >= 2 ? 0 : 2 - depth))) & 1023);
        const uint32_t gro = (uint32_t)y * 1024u + hx, line = gro & ~3u;
        if (line != tc_last_line_) {
            tc_last_line_ = line;
            const uint32_t idx = depth == 0 ? (((gro >> 2) & 0x3) | ((gro >> 8) & 0xFC))
                                            : (((gro >> 2) & 0x7) | ((gro >> 7) & 0xF8));
            if (tc_tag_[idx] != line) {
                tc_tag_[idx] = line;
                tc_cost_ += 4;
            }
        }
    }
    switch (depth) {
        case 0: {
            const uint16_t word = vram_[y * 1024 + ((tp_x + (u >> 2)) & 1023)];
            const int idx = (word >> ((u & 3) * 4)) & 0xF;
            return vram_[clut_y * 1024 + ((clut_x + idx) & 1023)];
        }
        case 1: {
            const uint16_t word = vram_[y * 1024 + ((tp_x + (u >> 1)) & 1023)];
            const int idx = (word >> ((u & 1) * 8)) & 0xFF;
            return vram_[clut_y * 1024 + ((clut_x + idx) & 1023)];
        }
        default:
            return vram_[y * 1024 + ((tp_x + u) & 1023)];
    }
}

inline void Gpu::plot(int x, int y, uint16_t color, bool semi_pixel, int mode) {
    uint16_t& dst = vram_[y * 1024 + x];
    if (check_mask_ && (dst & 0x8000)) return;
    if (semi_pixel) {
        const int br = dst & 0x1F, bg = (dst >> 5) & 0x1F, bb = (dst >> 10) & 0x1F;
        const int fr = color & 0x1F, fg = (color >> 5) & 0x1F, fb = (color >> 10) & 0x1F;
        int r, g, b;
        switch (mode) {
            case 0: r = (br + fr) >> 1; g = (bg + fg) >> 1; b = (bb + fb) >> 1; break;
            case 1: r = std::min(31, br + fr); g = std::min(31, bg + fg); b = std::min(31, bb + fb); break;
            case 2: r = std::max(0, br - fr); g = std::max(0, bg - fg); b = std::max(0, bb - fb); break;
            default: r = std::min(31, br + (fr >> 2)); g = std::min(31, bg + (fg >> 2)); b = std::min(31, bb + (fb >> 2)); break;
        }
        color = (uint16_t)(r | (g << 5) | (b << 10) | (color & 0x8000));
    }
    dst = color | (set_mask_ ? 0x8000 : 0);
}

// ---------------------------------------------------------------- polygons
void Gpu::draw_polygon(const uint32_t* w, uint32_t c) {
    const bool gouraud = c & 0x10, quad = c & 0x08, tex = c & 0x04, semi = c & 0x02, raw = c & 0x01;
    const int n = quad ? 4 : 3;
    Vertex v[4];
    uint16_t clut = 0, tpage = 0;
    int k = 1;
    for (int i = 0; i < n; i++) {
        const uint32_t col = (i == 0 || !gouraud) ? w[0] : w[k++];
        const uint32_t xy = w[k++];
        v[i].r = (int)(col & 0xFF);
        v[i].g = (int)((col >> 8) & 0xFF);
        v[i].b = (int)((col >> 16) & 0xFF);
        v[i].x = sext11(xy) + off_x_;
        v[i].y = sext11(xy >> 16) + off_y_;
        if (tex) {
            const uint32_t uv = w[k++];
            v[i].u = (int)(uv & 0xFF);
            v[i].v = (int)((uv >> 8) & 0xFF);
            if (i == 0) clut = (uint16_t)(uv >> 16);
            if (i == 1) tpage = (uint16_t)(uv >> 16);
        } else {
            v[i].u = v[i].v = 0;
        }
    }
    if (tex) set_texpage((texpage_ & ~0x1FFu) | (tpage & 0x1FF));
    else tpage = (uint16_t)texpage_;
    // setup time (Mednafen's approximate model, half CPU cycles)
    const int64_t extra = (gouraud && tex) ? 150 * 3 : gouraud ? 96 * 3 : tex ? 60 * 3 : 0;
    if (tex) charge_clut(clut, (tpage >> 7) & 3);
    charge(64 + 18 + extra);
    raster_triangle(&v[0], &v[1], &v[2], tex, gouraud, semi, raw, clut, tpage);
    if (quad) {
        charge(28 + 18 + extra);
        raster_triangle(&v[1], &v[2], &v[3], tex, gouraud, semi, raw, clut, tpage);
    }
}

void Gpu::raster_triangle(const Vertex* a, const Vertex* b, const Vertex* c, bool textured, bool shaded,
                          bool semi, bool raw, uint16_t clut, uint16_t tpage) {
    // reject oversized polygons like the hardware
    auto too_big = [](const Vertex* p, const Vertex* q) {
        return std::abs(p->x - q->x) >= 1024 || std::abs(p->y - q->y) >= 512;
    };
    if (too_big(a, b) || too_big(b, c) || too_big(a, c)) return;

    int64_t area = (int64_t)(b->x - a->x) * (c->y - a->y) - (int64_t)(b->y - a->y) * (c->x - a->x);
    if (area == 0) return;
    if (area < 0) {
        std::swap(b, c);
        area = -area;
    }
    const int minx = std::max({std::min({a->x, b->x, c->x}), clip_x1_});
    const int maxx = std::min({std::max({a->x, b->x, c->x}) - 1, clip_x2_});
    const int miny = std::max({std::min({a->y, b->y, c->y}), clip_y1_});
    const int maxy = std::min({std::max({a->y, b->y, c->y}) - 1, clip_y2_});
    if (minx > maxx || miny > maxy) return;

    const int semi_mode = (tpage >> 5) & 3;
    const int tp_x = (tpage & 0xF) * 64, tp_y = ((tpage >> 4) & 1) * 256;
    const int depth = (tpage >> 7) & 3;
    const int clut_x = (clut & 0x3F) * 16, clut_y = (clut >> 6) & 0x1FF;
    const bool dith = dither_ && (shaded || (textured && !raw));

    // Edge functions; the top-left rule includes pixels exactly on top/left
    // edges and excludes right/bottom edges.
    struct Edge {
        int64_t a, b, c;
        bool tl;
        int64_t eval(int x, int y) const { return a * x + b * y + c; }
    };
    auto make_edge = [](const Vertex* p, const Vertex* q) {
        Edge e;
        e.a = (int64_t)(p->y - q->y);
        e.b = (int64_t)(q->x - p->x);
        e.c = (int64_t)p->x * q->y - (int64_t)p->y * q->x;
        e.tl = (e.a > 0) || (e.a == 0 && e.b > 0);   // left edges and horizontal top edges
        return e;
    };
    const Edge e0 = make_edge(b, c), e1 = make_edge(c, a), e2 = make_edge(a, b);

    uint64_t drawn = 0;
    int64_t span_cost = 0;
    const int row_factor2 = (shaded || textured) ? 4 : ((semi || check_mask_) ? 3 : 2);   // x2 for w*1.5
    for (int y = miny; y <= maxy; y++) {
        int64_t w0 = e0.eval(minx, y), w1 = e1.eval(minx, y), w2 = e2.eval(minx, y);
        int row = 0;
        for (int x = minx; x <= maxx; x++, w0 += e0.a, w1 += e1.a, w2 += e2.a) {
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            if ((w0 == 0 && !e0.tl) || (w1 == 0 && !e1.tl) || (w2 == 0 && !e2.tl)) continue;
            row++;
            int r = a->r, g = a->g, bl = a->b;
            if (shaded) {
                r = (int)((w0 * a->r + w1 * b->r + w2 * c->r + area / 2) / area);
                g = (int)((w0 * a->g + w1 * b->g + w2 * c->g + area / 2) / area);
                bl = (int)((w0 * a->b + w1 * b->b + w2 * c->b + area / 2) / area);
            }
            uint16_t out;
            bool semi_px = semi;
            if (textured) {
                const int u = (int)((w0 * a->u + w1 * b->u + w2 * c->u + area / 2) / area);
                const int vv = (int)((w0 * a->v + w1 * b->v + w2 * c->v + area / 2) / area);
                const uint16_t t = texel(u, vv, tp_x, tp_y, depth, clut_x, clut_y);
                if (t == 0) continue;
                semi_px = semi && (t & 0x8000);
                if (raw) {
                    out = t;
                } else {
                    int tr = (t & 0x1F) << 3, tg = ((t >> 5) & 0x1F) << 3, tb = ((t >> 10) & 0x1F) << 3;
                    tr = (tr * r) >> 7;
                    tg = (tg * g) >> 7;
                    tb = (tb * bl) >> 7;
                    if (dith) {
                        const int d = kDither[y & 3][x & 3];
                        tr += d; tg += d; tb += d;
                    }
                    out = (uint16_t)(to15(clamp255(tr), clamp255(tg), clamp255(tb)) | (t & 0x8000));
                }
            } else {
                if (dith) {
                    const int d = kDither[y & 3][x & 3];
                    r += d; g += d; bl += d;
                }
                out = to15(clamp255(r), clamp255(g), clamp255(bl));
            }
            plot(x, y, out, semi_px, semi_mode);
            drawn++;
        }
        span_cost += (int64_t)row * row_factor2 / 2;
    }
    pixels_drawn_ += drawn * (textured ? 2 : 1);
    charge(span_cost + tc_cost_);
    tc_cost_ = 0;
}

// ---------------------------------------------------------------- rectangles
void Gpu::draw_rect(const uint32_t* w, uint32_t c) {
    const bool tex = c & 0x04, semi = c & 0x02, raw = c & 0x01;
    const int size = (c >> 3) & 3;
    const uint32_t col = w[0];
    const int x0 = sext11(w[1]) + off_x_;
    const int y0 = sext11(w[1] >> 16) + off_y_;
    int k = 2;
    int u0 = 0, v0 = 0;
    uint16_t clut = 0;
    if (tex) {
        const uint32_t uv = w[k++];
        u0 = (int)(uv & 0xFF);
        v0 = (int)((uv >> 8) & 0xFF);
        clut = (uint16_t)(uv >> 16);
    }
    int rw, rh;
    switch (size) {
        case 1: rw = rh = 1; break;
        case 2: rw = rh = 8; break;
        case 3: rw = rh = 16; break;
        default:
            rw = (int)(w[k] & 0x3FF);
            rh = (int)((w[k] >> 16) & 0x1FF);
            break;
    }
    const int r = (int)(col & 0xFF), g = (int)((col >> 8) & 0xFF), b = (int)((col >> 16) & 0xFF);
    const int semi_mode = (texpage_ >> 5) & 3;
    const int tp_x = (texpage_ & 0xF) * 64, tp_y = ((texpage_ >> 4) & 1) * 256;
    const int depth = (texpage_ >> 7) & 3;
    const int clut_x = (clut & 0x3F) * 16, clut_y = (clut >> 6) & 0x1FF;
    const uint16_t flat = to15(r, g, b);
    const int xs = std::max(x0, clip_x1_), xe = std::min(x0 + rw - 1, clip_x2_);
    const int ys = std::max(y0, clip_y1_), ye = std::min(y0 + rh - 1, clip_y2_);
    if (tex) charge_clut(clut, depth);
    charge(16);
    if (ye >= ys && xe >= xs) {
        int64_t row = xe - xs + 1;
        if (semi || check_mask_) row += (((xe + 1 + 1) & ~1) - (xs & ~1)) >> 1;
        charge(row * (ye - ys + 1));
    }
    uint64_t drawn = 0;
    for (int y = ys; y <= ye; y++) {
        const int dy = y - y0;
        for (int x = xs; x <= xe; x++) {
            const int dx = x - x0;
            uint16_t out = flat;
            bool semi_px = semi;
            if (tex) {
                const int u = rect_flip_x_ ? (u0 - dx) : (u0 + dx);
                const int vv = rect_flip_y_ ? (v0 - dy) : (v0 + dy);
                const uint16_t t = texel(u, vv, tp_x, tp_y, depth, clut_x, clut_y);
                if (t == 0) continue;
                semi_px = semi && (t & 0x8000);
                if (raw) {
                    out = t;
                } else {
                    const int tr = std::min(255, (((t & 0x1F) << 3) * r) >> 7);
                    const int tg = std::min(255, ((((t >> 5) & 0x1F) << 3) * g) >> 7);
                    const int tb = std::min(255, ((((t >> 10) & 0x1F) << 3) * b) >> 7);
                    out = (uint16_t)(to15(tr, tg, tb) | (t & 0x8000));
                }
            }
            plot(x, y, out, semi_px, semi_mode);
            drawn++;
        }
    }
    pixels_drawn_ += drawn * (tex ? 2 : 1);
    charge(tc_cost_);
    tc_cost_ = 0;
}

// ---------------------------------------------------------------- lines
void Gpu::raster_line(const Vertex& a0, const Vertex& b0, bool shaded, bool semi) {
    Vertex a = a0, b = b0;
    a.x += off_x_; a.y += off_y_;
    b.x += off_x_; b.y += off_y_;
    const int dx = b.x - a.x, dy = b.y - a.y;
    if (std::abs(dx) >= 1024 || std::abs(dy) >= 512) return;
    const int steps = std::max(std::abs(dx), std::abs(dy));
    const int semi_mode = (texpage_ >> 5) & 3;
    const bool dith = dither_ && shaded;
    // 16.16 fixed point DDA including both end points
    int64_t x = ((int64_t)a.x << 16) + 0x8000, y = ((int64_t)a.y << 16) + 0x8000;
    const int64_t sx = steps ? ((int64_t)dx << 16) / steps : 0;
    const int64_t sy = steps ? ((int64_t)dy << 16) / steps : 0;
    for (int i = 0; i <= steps; i++) {
        const int px = (int)(x >> 16), py = (int)(y >> 16);
        if (px >= clip_x1_ && px <= clip_x2_ && py >= clip_y1_ && py <= clip_y2_) {
            int r = a.r, g = a.g, bl = a.b;
            if (shaded && steps) {
                r = a.r + (b.r - a.r) * i / steps;
                g = a.g + (b.g - a.g) * i / steps;
                bl = a.b + (b.b - a.b) * i / steps;
            }
            if (dith) {
                const int d = kDither[py & 3][px & 3];
                r += d; g += d; bl += d;
            }
            plot(px, py, to15(clamp255(r), clamp255(g), clamp255(bl)), semi, semi_mode);
        }
        x += sx;
        y += sy;
    }
    pixels_drawn_ += (uint64_t)steps + 1;
    charge(16 + (int64_t)(steps + 1) * 2);
}

}  // namespace psx
