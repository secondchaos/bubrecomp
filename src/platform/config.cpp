#include "platform/config.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace platform {

const char* const kPadActions[16] = {"select", "l3",  "r3", "start", "up",       "right",  "down",  "left",
                                     "l2",     "r2",  "l1", "r1",    "triangle", "circle", "cross", "square"};

std::string Config::default_path() {
    namespace fs = std::filesystem;
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    fs::path base = xdg && *xdg ? fs::path(xdg) : fs::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".config";
    return (base / "bubblebobble-recomp" / "config.ini").string();
}

void Config::set_defaults() {
    *this = Config{};
    keys_p1 = {{"up", "Up"},          {"down", "Down"},   {"left", "Left"},   {"right", "Right"},
               {"cross", "X"},        {"circle", "C"},    {"square", "Z"},    {"triangle", "S"},
               {"start", "Return"},   {"select", "Backspace"},                {"l1", "Q"},
               {"r1", "W"},           {"l2", "1"},        {"r2", "2"}};
    keys_p2 = {{"up", "I"},           {"down", "K"},      {"left", "J"},      {"right", "L"},
               {"cross", "N"},        {"circle", "M"},    {"square", "B"},    {"triangle", "H"},
               {"start", "Right Shift"}, {"select", "Right Ctrl"}};
    pad = {{"cross", "a"},       {"circle", "b"},         {"square", "x"},        {"triangle", "y"},
           {"start", "start"},   {"select", "back"},      {"l1", "leftshoulder"}, {"r1", "rightshoulder"},
           {"l2", "lefttrigger"}, {"r2", "righttrigger"}, {"l3", "leftstick"},    {"r3", "rightstick"},
           {"up", "dpup"},       {"down", "dpdown"},      {"left", "dpleft"},     {"right", "dpright"}};
}

static std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    return s.substr(i);
}

bool Config::load(const std::string& path) {
    set_defaults();
    std::ifstream in(path);
    if (!in) return false;
    std::string section, line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        auto b = [&] { return v == "1" || v == "true" || v == "yes" || v == "on"; };
        auto i = [&](int def) { try { return std::stoi(v); } catch (...) { return def; } };
        if (section == "video") {
            if (k == "fullscreen") fullscreen = b();
            else if (k == "window_scale") window_scale = i(window_scale);
            else if (k == "vsync") vsync = b();
            else if (k == "integer_scaling") integer_scaling = b();
            else if (k == "linear_filter") linear_filter = b();
            else if (k == "crop_overscan") crop_overscan = b();
        } else if (section == "audio") {
            if (k == "volume") volume = i(volume);
            else if (k == "latency_ms") audio_latency_ms = i(audio_latency_ms);
        } else if (section == "game") {
            if (k == "disc") disc_path = v;
        } else if (section == "keyboard.p1") {
            keys_p1[k] = v;
        } else if (section == "keyboard.p2") {
            keys_p2[k] = v;
        } else if (section == "controller") {
            if (k == "deadzone") pad_deadzone = v;
            else pad[k] = v;
        }
    }
    return true;
}

bool Config::save(const std::string& path) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(path);
    if (!out) return false;
    out << "# Bubble Bobble (PS1) native recompilation - configuration\n"
           "# Key names are SDL key names (e.g. Up, Return, Left Shift, X).\n"
           "# Controller elements are SDL GameController names (a, b, x, y, back, start,\n"
           "# leftshoulder, rightshoulder, lefttrigger, righttrigger, dpup, ...).\n\n";
    out << "[video]\nfullscreen=" << fullscreen << "\nwindow_scale=" << window_scale << "\nvsync=" << vsync
        << "\ninteger_scaling=" << integer_scaling << "\nlinear_filter=" << linear_filter
        << "\ncrop_overscan=" << crop_overscan << "\n\n";
    out << "[audio]\nvolume=" << volume << "\nlatency_ms=" << audio_latency_ms << "\n\n";
    out << "[game]\ndisc=" << disc_path << "\n\n";
    out << "[keyboard.p1]\n";
    for (const char* a : kPadActions)
        if (auto it = keys_p1.find(a); it != keys_p1.end()) out << a << "=" << it->second << "\n";
    out << "\n[keyboard.p2]\n";
    for (const char* a : kPadActions)
        if (auto it = keys_p2.find(a); it != keys_p2.end()) out << a << "=" << it->second << "\n";
    out << "\n[controller]\ndeadzone=" << pad_deadzone << "\n";
    for (const char* a : kPadActions)
        if (auto it = pad.find(a); it != pad.end()) out << a << "=" << it->second << "\n";
    return true;
}

}  // namespace platform
