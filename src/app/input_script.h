// Scripted controller input for repeatable tests.
//
// Format (same as tools/refhost.py), one entry per line, '#' comments:
//   <frame> <buttons...>   hold the buttons from that frame on ("-" = none)
//   sync ADDR=VALUE        start a new phase: following frame numbers count
//                          from the first frame at which the 32-bit RAM word
//                          at ADDR (hex) equals VALUE (hex)
//   sync                   (no condition) phase relative to the --sync point
// Buttons: up down left right cross circle square triangle start select
// l1 r1 l2 r2, prefix "p2:" for controller 2. Frames before the first sync
// line count from power-on.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "bios/hle_bios.h"

namespace app {

class InputScript {
public:
    bool load(const std::string& path, std::string* error);
    bool empty() const { return phases_.empty(); }

    // Called once per frame (before state()): evaluates pending sync
    // conditions against guest RAM. `host_rel` is the frame relative to the
    // host's --sync point (-1 before).
    void update(uint64_t frame, const uint8_t* ram, int64_t host_rel);
    void state(psx::PadState& p1, psx::PadState& p2) const;
    // The host's --sync point is armed once the script phase with the same
    // condition is the next one to begin (or when no phase uses it): an
    // earlier occurrence of the same RAM value, e.g. in the attract demo,
    // cannot match.
    bool sync_armed(uint32_t addr, uint32_t value) const {
        for (size_t i = phases_.size(); i-- > 1;)
            if (phases_[i].has_cond && (phases_[i].addr & 0x1FFFFC) == (addr & 0x1FFFFC) && phases_[i].value == value)
                return phases_[i - 1].start >= 0;
        return true;
    }

    static uint16_t button_from_name(const std::string& name);

private:
    struct Event {
        uint64_t frame;
        uint16_t buttons[2];
    };
    struct Phase {
        bool has_cond = false;
        bool host_sync = false;
        uint32_t addr = 0, value = 0;
        int64_t start = -1;   // frame at which the phase began
        std::vector<Event> events;
    };
    std::vector<Phase> phases_;
    uint16_t current_[2] = {0, 0};
};

}  // namespace app
