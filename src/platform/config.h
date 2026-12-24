// Persistent user configuration (INI file).
#pragma once

#include <map>
#include <string>

namespace platform {

struct Config {
    // video
    bool fullscreen = false;
    int window_scale = 3;          // window size = canvas * scale (4:3 corrected)
    bool vsync = true;
    bool integer_scaling = false;
    bool linear_filter = false;
    bool crop_overscan = false;    // show only the display area instead of the TV canvas
    // audio
    int volume = 100;              // percent
    int audio_latency_ms = 60;
    // game
    std::string disc_path;
    // input: action name -> SDL key / controller element name
    std::map<std::string, std::string> keys_p1, keys_p2, pad;
    std::string pad_deadzone = "8000";

    static std::string default_path();
    bool load(const std::string& path);
    bool save(const std::string& path) const;
    void set_defaults();
};

// Names of the PlayStation buttons used as action keys in the config.
extern const char* const kPadActions[16];

}  // namespace platform
