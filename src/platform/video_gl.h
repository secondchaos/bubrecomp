// Window and presentation: SDL2 renderer on the OpenGL backend, 4:3 output
// with optional integer scaling and nearest/linear filtering.
#pragma once

#include <SDL.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "platform/config.h"

namespace platform {

class Video {
public:
    explicit Video(const Config& cfg);
    ~Video();
    Video(const Video&) = delete;
    Video& operator=(const Video&) = delete;

    bool ok() const { return renderer_ != nullptr; }
    void toggle_fullscreen();
    bool fullscreen() const { return fullscreen_; }
    void set_title(const std::string& t);

    // Runtime options
    void set_integer_scaling(bool on) { integer_ = on; }
    bool integer_scaling() const { return integer_; }
    void set_linear_filter(bool on);
    bool linear_filter() const { return linear_; }
    void set_vsync(bool on);
    bool vsync() const { return vsync_; }

    // Presents an XRGB8888 image that represents a 4:3 picture; `overlay`
    // draws on top of it (menu, notices) in output pixel coordinates.
    using Overlay = std::function<void(Video&)>;
    void present(const uint32_t* pixels, int w, int h, const Overlay& overlay = {});
    // Presents a black screen (no frame yet).
    void present_black(const Overlay& overlay = {});

    // Overlay drawing (valid inside an overlay callback)
    void output_size(int& w, int& h) const;
    void fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);
    void draw_text(int x, int y, const std::string& text, int scale, uint8_t r, uint8_t g, uint8_t b);
    static int text_width(const std::string& text, int scale);
    // Saves the current render output (call inside an overlay) as BMP.
    bool save_output(const std::string& path);

    SDL_Window* window() const { return window_; }

private:
    void ensure_texture(int w, int h);
    SDL_Rect target_rect(int w, int h) const;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    int tex_w_ = 0, tex_h_ = 0;
    bool fullscreen_ = false;
    bool integer_ = false;
    bool linear_ = false;
    bool vsync_ = true;
    std::vector<SDL_Rect> rects_;
};

}  // namespace platform
