// Keyboard and game controller input mapped to two PlayStation pads.
#pragma once

#include <SDL.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "bios/hle_bios.h"
#include "platform/config.h"

namespace platform {

class Input {
public:
    explicit Input(const Config& cfg);
    ~Input();

    void handle_event(const SDL_Event& e);
    // Current state of both pads (controllers: first -> port 1, second -> port 2).
    void state(psx::PadState& p1, psx::PadState& p2) const;

    // Remapping (action = bit index into kPadActions)
    SDL_Scancode key(int port, int action) const { return keys_[port][action]; }
    void set_key(int port, int action, SDL_Scancode sc);
    // Controller element name ("a", "lefttrigger", ...) or "" if unbound.
    std::string pad_element(int action) const;
    void set_pad_button(int action, SDL_GameControllerButton b);
    void set_pad_axis(int action, SDL_GameControllerAxis a);
    void clear_pad(int action);
    // Writes the current bindings back into the configuration maps.
    void store(Config& cfg) const;
    size_t controller_count() const { return controllers_.size(); }

private:
    void open_controller(int device_index);
    uint16_t controller_buttons(SDL_GameController* gc) const;

    std::array<std::array<SDL_Scancode, 16>, 2> keys_{};
    std::array<SDL_GameControllerButton, 16> pad_buttons_{};
    std::array<SDL_GameControllerAxis, 16> pad_axes_{};   // for triggers mapped to buttons
    int deadzone_ = 8000;
    std::vector<SDL_GameController*> controllers_;
};

}  // namespace platform
