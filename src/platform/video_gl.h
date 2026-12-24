// Window and presentation: SDL2 renderer on the OpenGL backend, 4:3 output
// with optional integer scaling and nearest/linear filtering.
#pragma once

#include <SDL.h>

#include <cstdint>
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

    // Presents an XRGB8888 image that represents a 4:3 picture.
    void present(const uint32_t* pixels, int w, int h);
    // Presents a black screen (no frame yet).
    void present_black();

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
};

}  // namespace platform
