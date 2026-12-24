#include "app/input_script.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace app {

uint16_t InputScript::button_from_name(const std::string& n) {
    using namespace psx::pad;
    if (n == "up") return UP;
    if (n == "down") return DOWN;
    if (n == "left") return LEFT;
    if (n == "right") return RIGHT;
    if (n == "cross") return CROSS;
    if (n == "circle") return CIRCLE;
    if (n == "square") return SQUARE;
    if (n == "triangle") return TRIANGLE;
    if (n == "start") return START;
    if (n == "select") return SELECT;
    if (n == "l1") return L1;
    if (n == "r1") return R1;
    if (n == "l2") return L2;
    if (n == "r2") return R2;
    return 0;
}

bool InputScript::load(const std::string& path, std::string* error) {
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "cannot open input script " + path;
        return false;
    }
    std::string line;
    bool relative = false;
    while (std::getline(in, line)) {
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        std::string first;
        if (!(ss >> first)) continue;
        if (first == "sync") {
            relative = true;
            continue;
        }
        uint64_t f = std::stoull(first);
        Event e{f, relative, {0, 0}};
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
        events_.push_back(e);
    }
    return true;
}

void InputScript::state_at(uint64_t frame, int64_t rel, psx::PadState& p1, psx::PadState& p2) const {
    uint16_t b[2] = {0, 0};
    for (const auto& e : events_) {
        if (e.relative ? (rel < 0 || (int64_t)e.frame > rel) : e.frame > frame) break;
        b[0] = e.buttons[0];
        b[1] = e.buttons[1];
    }
    p1.buttons = b[0];
    p2.buttons = b[1];
}

}  // namespace app
