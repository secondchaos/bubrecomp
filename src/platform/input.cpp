#include "platform/input.h"

#include <algorithm>

#include "core/log.h"

namespace platform {

Input::Input(const Config& cfg) {
    for (int p = 0; p < 2; p++) {
        const auto& map = p == 0 ? cfg.keys_p1 : cfg.keys_p2;
        for (int b = 0; b < 16; b++) {
            keys_[p][b] = SDL_SCANCODE_UNKNOWN;
            if (auto it = map.find(kPadActions[b]); it != map.end()) {
                SDL_Scancode sc = SDL_GetScancodeFromName(it->second.c_str());
                if (sc == SDL_SCANCODE_UNKNOWN) LOG_WARN("input", "unknown key name '%s'", it->second.c_str());
                keys_[p][b] = sc;
            }
        }
    }
    for (int b = 0; b < 16; b++) {
        pad_buttons_[b] = SDL_CONTROLLER_BUTTON_INVALID;
        pad_axes_[b] = SDL_CONTROLLER_AXIS_INVALID;
        if (auto it = cfg.pad.find(kPadActions[b]); it != cfg.pad.end()) {
            pad_buttons_[b] = SDL_GameControllerGetButtonFromString(it->second.c_str());
            if (pad_buttons_[b] == SDL_CONTROLLER_BUTTON_INVALID)
                pad_axes_[b] = SDL_GameControllerGetAxisFromString(it->second.c_str());
        }
    }
    try { deadzone_ = std::stoi(cfg.pad_deadzone); } catch (...) {}
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i)) open_controller(i);
}

Input::~Input() {
    for (auto* gc : controllers_) SDL_GameControllerClose(gc);
}

void Input::open_controller(int index) {
    SDL_GameController* gc = SDL_GameControllerOpen(index);
    if (!gc) return;
    for (auto* c : controllers_)
        if (c == gc) return;
    controllers_.push_back(gc);
    LOG_INFO("input", "controller connected: %s (port %zu)", SDL_GameControllerName(gc), controllers_.size());
}

void Input::handle_event(const SDL_Event& e) {
    if (e.type == SDL_CONTROLLERDEVICEADDED) {
        open_controller(e.cdevice.which);
    } else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
        SDL_GameController* gc = SDL_GameControllerFromInstanceID(e.cdevice.which);
        auto it = std::find(controllers_.begin(), controllers_.end(), gc);
        if (it != controllers_.end()) {
            LOG_INFO("input", "controller disconnected: %s", SDL_GameControllerName(gc));
            SDL_GameControllerClose(gc);
            controllers_.erase(it);
        }
    }
}

uint16_t Input::controller_buttons(SDL_GameController* gc) const {
    uint16_t b = 0;
    for (int i = 0; i < 16; i++) {
        if (pad_buttons_[i] != SDL_CONTROLLER_BUTTON_INVALID && SDL_GameControllerGetButton(gc, pad_buttons_[i]))
            b |= (uint16_t)(1u << i);
        else if (pad_axes_[i] != SDL_CONTROLLER_AXIS_INVALID && SDL_GameControllerGetAxis(gc, pad_axes_[i]) > 16000)
            b |= (uint16_t)(1u << i);
    }
    // left stick acts as the d-pad
    const int lx = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
    const int ly = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
    if (lx < -deadzone_) b |= psx::pad::LEFT;
    if (lx > deadzone_) b |= psx::pad::RIGHT;
    if (ly < -deadzone_) b |= psx::pad::UP;
    if (ly > deadzone_) b |= psx::pad::DOWN;
    return b;
}

void Input::state(psx::PadState& p1, psx::PadState& p2) const {
    const Uint8* ks = SDL_GetKeyboardState(nullptr);
    uint16_t b[2] = {0, 0};
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < 16; i++)
            if (keys_[p][i] != SDL_SCANCODE_UNKNOWN && ks[keys_[p][i]]) b[p] |= (uint16_t)(1u << i);
    for (size_t c = 0; c < controllers_.size() && c < 2; c++) b[c] |= controller_buttons(controllers_[c]);
    p1.connected = true;
    p2.connected = true;
    p1.buttons = b[0];
    p2.buttons = b[1];
}

}  // namespace platform
