// Scripted controller input for repeatable tests.
//
// Same format as tools/refhost.py:  "<frame> <buttons...>" per line, buttons
// up down left right cross circle square triangle start select l1 r1 l2 r2,
// "p2:" prefix for controller 2, "-" for none. Each line holds its buttons
// from that frame on.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "bios/hle_bios.h"

namespace app {

class InputScript {
public:
    bool load(const std::string& path, std::string* error);
    void state_at(uint64_t frame, psx::PadState& p1, psx::PadState& p2) const;
    bool empty() const { return events_.empty(); }

    static uint16_t button_from_name(const std::string& name);

private:
    struct Event {
        uint64_t frame;
        uint16_t buttons[2];
    };
    std::vector<Event> events_;
};

}  // namespace app
