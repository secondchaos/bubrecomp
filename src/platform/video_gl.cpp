#include "platform/video_gl.h"

#include <algorithm>

#include "core/log.h"
#include "platform/font.h"

namespace platform {

Video::Video(const Config& cfg)
    : fullscreen_(cfg.fullscreen), integer_(cfg.integer_scaling), linear_(cfg.linear_filter), vsync_(cfg.vsync) {
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, linear_ ? "1" : "0");
    // 4:3 window from the PAL canvas height (288 lines) times the scale
    const int scale = std::clamp(cfg.window_scale, 1, 8);
    const int h = 288 * scale, w = h * 4 / 3;
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (fullscreen_) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    window_ = SDL_CreateWindow("Bubble Bobble", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags);
    if (!window_) {
        LOG_ERROR("video", "SDL_CreateWindow failed: %s", SDL_GetError());
        return;
    }
    Uint32 rflags = SDL_RENDERER_ACCELERATED;
    if (cfg.vsync) rflags |= SDL_RENDERER_PRESENTVSYNC;
    renderer_ = SDL_CreateRenderer(window_, -1, rflags);
    if (!renderer_) {
        LOG_WARN("video", "accelerated renderer unavailable (%s), using software", SDL_GetError());
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (renderer_) {
        SDL_RendererInfo info;
        SDL_GetRendererInfo(renderer_, &info);
        LOG_INFO("video", "renderer: %s%s", info.name, (info.flags & SDL_RENDERER_PRESENTVSYNC) ? " (vsync)" : "");
    }
    SDL_ShowCursor(fullscreen_ ? SDL_DISABLE : SDL_ENABLE);
}

Video::~Video() {
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
}

void Video::set_title(const std::string& t) {
    if (window_) SDL_SetWindowTitle(window_, t.c_str());
}

void Video::toggle_fullscreen() {
    fullscreen_ = !fullscreen_;
    SDL_SetWindowFullscreen(window_, fullscreen_ ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    SDL_ShowCursor(fullscreen_ ? SDL_DISABLE : SDL_ENABLE);
}

void Video::ensure_texture(int w, int h) {
    if (texture_ && w == tex_w_ && h == tex_h_) return;
    if (texture_) SDL_DestroyTexture(texture_);
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (texture_) SDL_SetTextureScaleMode(texture_, linear_ ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
    tex_w_ = w;
    tex_h_ = h;
}

SDL_Rect Video::target_rect(int w, int h) const {
    int ow = 0, oh = 0;
    SDL_GetRendererOutputSize(renderer_, &ow, &oh);
    (void)w;
    // picture is always shown 4:3
    int th = oh, tw = th * 4 / 3;
    if (tw > ow) {
        tw = ow;
        th = tw * 3 / 4;
    }
    if (integer_ && h > 0) {
        const int k = std::max(1, th / h);
        th = h * k;
        tw = th * 4 / 3;
        if (tw > ow) {
            tw = ow;
            th = tw * 3 / 4;
        }
    }
    return SDL_Rect{(ow - tw) / 2, (oh - th) / 2, tw, th};
}

void Video::set_linear_filter(bool on) {
    linear_ = on;
    if (texture_) SDL_SetTextureScaleMode(texture_, linear_ ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
}

void Video::set_vsync(bool on) {
    if (renderer_ && SDL_RenderSetVSync(renderer_, on ? 1 : 0) == 0) vsync_ = on;
}

void Video::present(const uint32_t* pixels, int w, int h, const Overlay& overlay) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    ensure_texture(w, h);
    SDL_UpdateTexture(texture_, nullptr, pixels, w * 4);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    const SDL_Rect r = target_rect(w, h);
    SDL_RenderCopy(renderer_, texture_, nullptr, &r);
    if (overlay) overlay(*this);
    SDL_RenderPresent(renderer_);
}

void Video::present_black(const Overlay& overlay) {
    if (!renderer_) return;
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    if (overlay) overlay(*this);
    SDL_RenderPresent(renderer_);
}

void Video::output_size(int& w, int& h) const {
    w = h = 0;
    if (renderer_) SDL_GetRendererOutputSize(renderer_, &w, &h);
}

void Video::fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    SDL_SetRenderDrawBlendMode(renderer_, a == 255 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, r, g, b, a);
    const SDL_Rect rc{x, y, w, h};
    SDL_RenderFillRect(renderer_, &rc);
}

int Video::text_width(const std::string& text, int scale) {
    return (int)text.size() * (font::kWidth + 1) * scale;
}

void Video::draw_text(int x, int y, const std::string& text, int scale, uint8_t r, uint8_t g, uint8_t b) {
    rects_.clear();
    int cx = x;
    for (char ch : text) {
        if (const uint8_t* gl = font::glyph(ch)) {
            for (int row = 0; row < font::kHeight; row++)
                for (int col = 0; col < font::kWidth; col++)
                    if (gl[row] & (0x10 >> col)) rects_.push_back(SDL_Rect{cx + col * scale, y + row * scale, scale, scale});
        }
        cx += (font::kWidth + 1) * scale;
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer_, r, g, b, 255);
    if (!rects_.empty()) SDL_RenderFillRects(renderer_, rects_.data(), (int)rects_.size());
}

bool Video::save_output(const std::string& path) {
    int w = 0, h = 0;
    output_size(w, h);
    if (w <= 0 || h <= 0) return false;
    std::vector<uint32_t> px((size_t)w * h);
    if (SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, px.data(), w * 4) != 0) return false;
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(px.data(), w, h, 32, w * 4, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return false;
    const int rc = SDL_SaveBMP(s, path.c_str());
    SDL_FreeSurface(s);
    return rc == 0;
}

}  // namespace platform
