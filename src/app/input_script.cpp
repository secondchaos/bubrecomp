#include "app/input_script.h"

#include <cstring>
#include <fstream>
#include <sstream>

namespace app {

uint16_t InputScript::button_from_name(const std::string& n) {
    using namespace psx::pad;
    static const struct { const char* name; uint16_t bit; } kMap[] = {
        {"up", UP}, {"down", DOWN}, {"left", LEFT}, {"right", RIGHT}, {"cross", CROSS},
        {"circle", CIRCLE}, {"square", SQUARE}, {"triangle", TRIANGLE}, {"start", START},
        {"select", SELECT}, {"l1", L1}, {"r1", R1}, {"l2", L2}, {"r2", R2},
    };
    for (const auto& e : kMap)
        if (n == e.name) return e.bit;
    return 0;
}

bool InputScript::load(const std::string& path, std::string* error) {
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "cannot open input script " + path;
        return false;
    }
    phases_.clear();
    phases_.push_back(Phase{});      // power-on phase
    phases_[0].start = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        std::string first;
        if (!(ss >> first)) continue;
        if (first == "sync") {
            Phase p;
            std::string cond;
            if (ss >> cond) {
                const auto eq = cond.find('=');
                p.has_cond = eq != std::string::npos;
                if (p.has_cond) {
                    p.addr = (uint32_t)std::stoul(cond.substr(0, eq), nullptr, 16);
                    p.value = (uint32_t)std::stoul(cond.substr(eq + 1), nullptr, 16);
                }
            } else {
                p.host_sync = true;
            }
            phases_.push_back(p);
            continue;
        }
        Event e{std::stoull(first), {0, 0}};
        std::string b;
        while (ss >> b) {
            if (b == "-") continue;
            int port = 0;
            if (b.rfind("p2:", 0) == 0) {
                port = 1;
                b = b.substr(3);
            }
            e.buttons[port] |= button_from_name(b);
        }
        phases_.back().events.push_back(e);
    }
    return true;
}

void InputScript::update(uint64_t frame, const uint8_t* ram, int64_t host_rel) {
    // phases are triggered in order
    for (size_t i = 1; i < phases_.size(); i++) {
        Phase& p = phases_[i];
        if (p.start >= 0) continue;
        if (phases_[i - 1].start < 0) break;
        bool hit = false;
        if (p.host_sync) hit = host_rel >= 0;
        else if (p.has_cond) {
            uint32_t w;
            std::memcpy(&w, ram + (p.addr & 0x1FFFFC), 4);
            hit = w == p.value;
        }
        if (!hit) break;
        p.start = p.host_sync ? (int64_t)frame - host_rel : (int64_t)frame;
    }
    for (const Phase& p : phases_) {
        if (p.start < 0) break;
        for (const Event& e : p.events) {
            if ((int64_t)e.frame + p.start > (int64_t)frame) break;
            if ((int64_t)e.frame + p.start == (int64_t)frame) {
                current_[0] = e.buttons[0];
                current_[1] = e.buttons[1];
            }
        }
    }
}

void InputScript::state(psx::PadState& p1, psx::PadState& p2) const {
    p1.buttons = current_[0];
    p2.buttons = current_[1];
}

}  // namespace app
