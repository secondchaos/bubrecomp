// Scripted controller input for repeatable tests.
//
// Same format as tools/refhost.py:  "<frame> <buttons...>" per line, buttons
// up down left right cross circle square triangle start select l1 r1 l2 r2,
// "p2:" prefix for controller 2, "-" for none. Each line holds its buttons
// from that frame on. Lines after a line "sync" count frames from the sync
// point (see --sync) instead of power-on.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "bios/hle_bios.h"

namespace app {

class InputScript {
public:
    bool load(const std::string& path, std::string* error);
    // `frame`: frames since power-on; `rel`: frames since the sync point (-1 before).
    void state_at(uint64_t frame, int64_t rel, psx::PadState& p1, psx::PadState& p2) const;
    bool empty() const { return events_.empty(); }

    static uint16_t button_from_name(const std::string& name);

private:
    struct Event {
        uint64_t frame;
        bool relative;      // after the "sync" line: counted from the sync point
        uint16_t buttons[2];
    };
    std::vector<Event> events_;
};

}  // namespace app
