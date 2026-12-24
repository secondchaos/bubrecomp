#include "platform/menu.h"

#include <algorithm>
#include <cstring>

#include "platform/audio_out.h"
#include "platform/font.h"

namespace platform {
namespace {

// Display order of the pad actions on the remapping pages.
constexpr const char* kOrder[16] = {"up",    "down",   "left", "right", "cross", "circle", "square", "triangle",
                                    "start", "select", "l1",   "r1",    "l2",    "r2",     "l3",     "r3"};
constexpr const char* kLabels[16] = {"Up",    "Down",   "Left", "Right", "Cross", "Circle", "Square", "Triangle",
                                     "Start", "Select", "L1",   "R1",    "L2",    "R2",     "L3",     "R3"};

int action_index(const char* name) {
    for (int i = 0; i < 16; i++)
        if (std::strcmp(kPadActions[i], name) == 0) return i;
    return 0;
}

const char* on_off(bool b) { return b ? "ON" : "OFF"; }

constexpr int kMainItems = 11;

}  // namespace

Menu::Menu(Video& video, AudioOut& audio, Input& input, Hooks hooks)
    : video_(video), audio_(audio), input_(input), hooks_(std::move(hooks)) {}

void Menu::toggle() {
    if (open_) {
        close();
        return;
    }
    open_ = true;
    page_ = Page::Main;
    cursor_ = 0;
    waiting_ = false;
    if (hooks_.pause_game) hooks_.pause_game(true);
}

void Menu::close() {
    open_ = false;
    waiting_ = false;
    if (hooks_.pause_game) hooks_.pause_game(false);
}

int Menu::item_count() const { return page_ == Page::Main ? kMainItems : 17; }

std::vector<Menu::Item> Menu::items() const {
    std::vector<Item> v;
    if (page_ == Page::Main) {
        v.push_back({"Resume", ""});
        v.push_back({"Fullscreen", on_off(video_.fullscreen())});
        v.push_back({"Integer scaling", on_off(video_.integer_scaling())});
        v.push_back({"Smooth filter", on_off(video_.linear_filter())});
        v.push_back({"Picture", hooks_.crop && hooks_.crop() ? "CROPPED" : "TV CANVAS"});
        v.push_back({"VSync", on_off(video_.vsync())});
        v.push_back({"Volume", std::to_string(audio_.volume()) + "%"});
        v.push_back({"Keyboard player 1", ">"});
        v.push_back({"Keyboard player 2", ">"});
        v.push_back({"Controller buttons", ">"});
        v.push_back({"Quit", ""});
        return v;
    }
    for (int i = 0; i < 16; i++) {
        const int a = action_index(kOrder[i]);
        std::string val;
        if (page_ == Page::Pad) {
            val = input_.pad_element(a);
        } else {
            const SDL_Scancode sc = input_.key(page_ == Page::Keys1 ? 0 : 1, a);
            if (sc != SDL_SCANCODE_UNKNOWN) val = SDL_GetScancodeName(sc);
        }
        if (val.empty()) val = "-";
        if (waiting_ && cursor_ == i) val = page_ == Page::Pad ? "PRESS BUTTON" : "PRESS KEY";
        v.push_back({kLabels[i], val});
    }
    v.push_back({"Back", ""});
    return v;
}

void Menu::activate(int index, int dir) {
    if (page_ != Page::Main) {
        if (index == 16) {
            if (dir == 0) {
                page_ = Page::Main;
                cursor_ = main_cursor_;
            }
            return;
        }
        if (dir == 0) waiting_ = true;
        return;
    }
    switch (index) {
        case 0: if (dir == 0) close(); break;
        case 1: video_.toggle_fullscreen(); break;
        case 2: video_.set_integer_scaling(!video_.integer_scaling()); break;
        case 3: video_.set_linear_filter(!video_.linear_filter()); break;
        case 4: if (hooks_.set_crop) hooks_.set_crop(!(hooks_.crop && hooks_.crop())); break;
        case 5: video_.set_vsync(!video_.vsync()); break;
        case 6: audio_.set_volume(std::clamp(audio_.volume() + (dir < 0 ? -10 : 10), 0, 200)); break;
        case 7: case 8: case 9:
            if (dir == 0) {
                main_cursor_ = index;
                page_ = index == 7 ? Page::Keys1 : index == 8 ? Page::Keys2 : Page::Pad;
                cursor_ = 0;
            }
            break;
        case 10: if (dir == 0 && hooks_.quit) hooks_.quit(); break;
        default: break;
    }
}

void Menu::command(Cmd c) {
    const int n = item_count();
    switch (c) {
        case Cmd::Up: cursor_ = (cursor_ + n - 1) % n; break;
        case Cmd::Down: cursor_ = (cursor_ + 1) % n; break;
        case Cmd::Left: activate(cursor_, -1); break;
        case Cmd::Right: activate(cursor_, 1); break;
        case Cmd::Enter: activate(cursor_, 0); break;
        case Cmd::Back:
            if (page_ == Page::Main) close();
            else {
                page_ = Page::Main;
                cursor_ = main_cursor_;
            }
            break;
        case Cmd::Clear:
            if (page_ != Page::Main && cursor_ < 16) {
                const int a = action_index(kOrder[cursor_]);
                if (page_ == Page::Pad) input_.clear_pad(a);
                else input_.set_key(page_ == Page::Keys1 ? 0 : 1, a, SDL_SCANCODE_UNKNOWN);
            }
            break;
        case Cmd::None: break;
    }
}

bool Menu::handle_event(const SDL_Event& e) {
    if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_F1) {
        toggle();
        return true;
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) {
        toggle();
        return true;
    }
    if (!open_) return false;

    if (waiting_) {
        const int a = action_index(kOrder[cursor_]);
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (e.key.keysym.sym != SDLK_ESCAPE && page_ != Page::Pad)
                input_.set_key(page_ == Page::Keys1 ? 0 : 1, a, e.key.keysym.scancode);
            waiting_ = false;
        } else if (e.type == SDL_CONTROLLERBUTTONDOWN && page_ == Page::Pad) {
            input_.set_pad_button(a, (SDL_GameControllerButton)e.cbutton.button);
            waiting_ = false;
        } else if (e.type == SDL_CONTROLLERAXISMOTION && page_ == Page::Pad && e.caxis.value > 16000 &&
                   (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
            input_.set_pad_axis(a, (SDL_GameControllerAxis)e.caxis.axis);
            waiting_ = false;
        }
        return e.type == SDL_KEYDOWN || e.type == SDL_KEYUP || e.type == SDL_CONTROLLERBUTTONDOWN ||
               e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_CONTROLLERAXISMOTION;
    }

    Cmd c = Cmd::None;
    if (e.type == SDL_KEYDOWN) {
        switch (e.key.keysym.sym) {
            case SDLK_UP: c = Cmd::Up; break;
            case SDLK_DOWN: c = Cmd::Down; break;
            case SDLK_LEFT: c = Cmd::Left; break;
            case SDLK_RIGHT: c = Cmd::Right; break;
            case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: c = e.key.repeat ? Cmd::None : Cmd::Enter; break;
            case SDLK_ESCAPE: case SDLK_BACKSPACE: c = e.key.repeat ? Cmd::None : Cmd::Back; break;
            case SDLK_DELETE: c = Cmd::Clear; break;
            default: break;
        }
    } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
        switch (e.cbutton.button) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP: c = Cmd::Up; break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN: c = Cmd::Down; break;
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT: c = Cmd::Left; break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: c = Cmd::Right; break;
            case SDL_CONTROLLER_BUTTON_A: c = Cmd::Enter; break;
            case SDL_CONTROLLER_BUTTON_B: case SDL_CONTROLLER_BUTTON_START: c = Cmd::Back; break;
            case SDL_CONTROLLER_BUTTON_Y: c = Cmd::Clear; break;
            default: break;
        }
    } else if (!(e.type == SDL_KEYUP || e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_CONTROLLERAXISMOTION ||
                 e.type == SDL_TEXTINPUT)) {
        return false;
    }
    command(c);
    return true;
}

void Menu::draw(Video& v) {
    if (!open_) return;
    int ow = 0, oh = 0;
    v.output_size(ow, oh);
    const int scale = std::max(1, oh / 270);
    const int line = (font::kHeight + 4) * scale;
    const std::vector<Item> list = items();
    const char* title = page_ == Page::Main    ? "SETTINGS"
                        : page_ == Page::Keys1 ? "KEYBOARD PLAYER 1"
                        : page_ == Page::Keys2 ? "KEYBOARD PLAYER 2"
                                               : "CONTROLLER BUTTONS";
    const char* help = page_ == Page::Main ? "ENTER/A SELECT  LEFT/RIGHT CHANGE  ESC/B BACK"
                                           : "ENTER/A REBIND  DEL/Y CLEAR  ESC/B BACK";
    const int box_w = std::min(ow - 8 * scale, Video::text_width(help, scale) + 16 * scale);
    const int box_h = (int)(list.size() + 3) * line + 8 * scale;
    const int x0 = (ow - box_w) / 2, y0 = std::max(0, (oh - box_h) / 2);
    v.fill_rect(0, 0, ow, oh, 0, 0, 0, 140);
    v.fill_rect(x0, y0, box_w, box_h, 16, 16, 48, 230);
    int y = y0 + 6 * scale;
    v.draw_text(x0 + 8 * scale, y, title, scale, 255, 220, 64);
    y += line * 3 / 2;
    const int value_x = x0 + box_w - 8 * scale;
    for (size_t i = 0; i < list.size(); i++) {
        const bool sel = (int)i == cursor_;
        if (sel) v.fill_rect(x0 + 4 * scale, y - 2 * scale, box_w - 8 * scale, line, 64, 64, 140, 255);
        const uint8_t c = sel ? 255 : 200;
        v.draw_text(x0 + 8 * scale, y, list[i].label, scale, c, c, c);
        if (!list[i].value.empty())
            v.draw_text(value_x - Video::text_width(list[i].value, scale), y, list[i].value, scale, 120, 220, 255);
        y += line;
    }
    y += line / 2;
    v.draw_text(x0 + 8 * scale, y, help, scale, 150, 150, 150);
}

}  // namespace platform
