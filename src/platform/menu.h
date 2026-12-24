// In-game settings menu (F1 / controller Guide button): video and audio
// options, keyboard and controller remapping. The game is paused while the
// menu is open; all changes are written to the configuration file on exit.
#pragma once

#include <SDL.h>

#include <functional>
#include <string>
#include <vector>

#include "platform/input.h"
#include "platform/video_gl.h"

namespace platform {

class AudioOut;

class Menu {
public:
    struct Hooks {
        std::function<bool()> crop;            // "show only the picture"
        std::function<void(bool)> set_crop;
        std::function<void()> quit;
        std::function<void(bool)> pause_game;  // menu opened / closed
    };

    Menu(Video& video, AudioOut& audio, Input& input, Hooks hooks);

    bool is_open() const { return open_; }
    void toggle();
    // Returns true when the event was consumed by the menu.
    bool handle_event(const SDL_Event& e);
    void draw(Video& v);

private:
    enum class Page { Main, Keys1, Keys2, Pad };
    enum class Cmd { None, Up, Down, Left, Right, Enter, Back, Clear };
    struct Item {
        std::string label, value;
    };

    void close();
    void command(Cmd c);
    std::vector<Item> items() const;
    void activate(int index, int dir);
    int item_count() const;

    Video& video_;
    AudioOut& audio_;
    Input& input_;
    Hooks hooks_;
    bool open_ = false;
    Page page_ = Page::Main;
    int cursor_ = 0;
    int main_cursor_ = 0;
    bool waiting_ = false;   // waiting for a key / button to bind
};

}  // namespace platform
