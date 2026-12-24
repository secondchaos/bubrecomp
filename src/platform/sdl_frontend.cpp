// SDL2 frontend: window, audio, input and the emulation thread.
//
// The recompiled game runs on its own thread and is paced by the emulated
// video timing (PAL: 314 lines x 3406 GPU clocks @ 53.203425 MHz = 49.76 Hz),
// independent of the monitor refresh rate. The main thread handles events and
// presents the most recent frame with vsync.
#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "core/log.h"
#include "platform/audio_out.h"
#include "platform/config.h"
#include "platform/input.h"
#include "platform/video_gl.h"
#include "psx/machine.h"
#include "psx/timing.h"

void register_generated_modules(psx::Machine& m);

namespace platform {
namespace {

using Clock = std::chrono::steady_clock;

class SdlHost : public psx::Host {
public:
    SdlHost(AudioOut& audio, bool crop) : audio_(audio), crop_(crop) {}

    // ---- emulation thread side
    void frame(psx::Machine& m) override {
        {
            std::lock_guard lock(mutex_);
            m.gpu.capture_display(df_);
            if (crop_.load()) {
                image_ = df_.pixels;
                img_w_ = df_.width;
                img_h_ = df_.height;
            } else {
                df_.compose_canvas(image_);
                img_w_ = df_.canvas_w;
                img_h_ = df_.canvas_h;
            }
            new_frame_ = true;
        }
        frames_++;
        pace(m.gpu.pal());
        while (paused_.load() && !quit_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    void audio(const int16_t* frames, size_t count) override {
        if (!fast_forward_.load()) audio_.push(frames, count);
    }
    void poll_pads(psx::PadState& p1, psx::PadState& p2) override {
        const uint32_t v = pads_.load();
        p1.connected = p2.connected = true;
        p1.buttons = (uint16_t)v;
        p2.buttons = (uint16_t)(v >> 16);
    }
    bool quit_requested() override { return quit_.load(); }

    // ---- main thread side
    bool take_frame(std::vector<uint32_t>& out, int& w, int& h) {
        std::lock_guard lock(mutex_);
        if (!new_frame_) return false;
        out = image_;
        w = img_w_;
        h = img_h_;
        new_frame_ = false;
        return true;
    }
    void set_pads(const psx::PadState& a, const psx::PadState& b) { pads_.store(a.buttons | ((uint32_t)b.buttons << 16)); }
    void request_quit() { quit_.store(true); }
    void set_fast_forward(bool on) { fast_forward_.store(on); }
    void toggle_pause() { paused_.store(!paused_.load()); }
    bool paused() const { return paused_.load(); }
    void toggle_crop() { crop_.store(!crop_.load()); }
    bool crop() const { return crop_.load(); }
    uint64_t frames() const { return frames_.load(); }

private:
    void pace(bool pal) {
        const double period = pal ? (double)psx::kLinesPerFramePal * psx::kGpuClocksPerLinePal / psx::kGpuClockPal
                                  : (double)psx::kLinesPerFrameNtsc * psx::kGpuClocksPerLineNtsc / psx::kGpuClockNtsc;
        // Keep the audio buffer near its target: the sound card clock and the
        // system clock drift apart slightly, so the frame period is adjusted
        // by at most +-0.5 % (inaudible, the game logic stays frame-locked).
        double adjust = 1.0;
        if (audio_.ok()) {
            const double fill = (double)audio_.buffered() / (double)audio_.target();
            adjust = 1.0 + std::clamp((fill - 1.0) * 0.01, -0.005, 0.005);
        }
        const auto step = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(period * adjust));
        const auto now = Clock::now();
        if (fast_forward_.load()) {
            deadline_ = now;
            return;
        }
        if (deadline_.time_since_epoch().count() == 0 || now - deadline_ > std::chrono::milliseconds(200)) deadline_ = now;
        deadline_ += step;
        std::this_thread::sleep_until(deadline_);
    }

    AudioOut& audio_;
    std::mutex mutex_;
    psx::DisplayFrame df_;
    std::vector<uint32_t> image_;
    int img_w_ = 0, img_h_ = 0;
    bool new_frame_ = false;
    std::atomic<uint32_t> pads_{0};
    std::atomic<bool> quit_{false}, fast_forward_{false}, paused_{false}, crop_{false};
    std::atomic<uint64_t> frames_{0};
    Clock::time_point deadline_{};
};

std::string find_disc(const std::string& configured) {
    namespace fs = std::filesystem;
    if (!configured.empty() && fs::exists(configured)) return configured;
    const fs::path exe_dir = fs::path("/proc/self/exe").has_filename() ? fs::read_symlink("/proc/self/exe").parent_path() : fs::path(".");
    for (const fs::path& p : {fs::path("generated/disc.txt"), exe_dir / "../generated/disc.txt", exe_dir / "generated/disc.txt"}) {
        std::ifstream in(p);
        std::string line;
        if (in && std::getline(in, line) && fs::exists(line)) return line;
    }
    for (const fs::path& d : {fs::path("."), fs::path("iso"), exe_dir, exe_dir / "..", exe_dir / "../iso"}) {
        std::error_code ec;
        for (auto& e : fs::directory_iterator(d, ec))
            if (e.path().extension() == ".cue") return e.path().string();
    }
    return {};
}

}  // namespace
}  // namespace platform

int run_sdl_frontend(int argc, char** argv) {
    using namespace platform;
    std::string config_path = Config::default_path();
    std::string disc_arg, log_file;
    int force_fullscreen = -1;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--disc") disc_arg = next();
        else if (a == "--config") config_path = next();
        else if (a == "--fullscreen") force_fullscreen = 1;
        else if (a == "--windowed") force_fullscreen = 0;
        else if (a == "--log") log_file = next();
        else if (a == "--debug") logx::set_level(logx::Level::Debug);
    }
    if (!log_file.empty()) logx::set_file(log_file);

    Config cfg;
    if (!cfg.load(config_path)) {
        cfg.set_defaults();
        if (cfg.save(config_path)) LOG_INFO("main", "wrote default configuration to %s", config_path.c_str());
    }
    if (force_fullscreen >= 0) cfg.fullscreen = force_fullscreen == 1;
    const std::string disc = find_disc(disc_arg.empty() ? cfg.disc_path : disc_arg);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    int rc = 0;
    {
        Video video(cfg);
        if (!video.ok()) {
            SDL_Quit();
            return 1;
        }
        if (disc.empty()) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Bubble Bobble",
                                     "No game disc found.\nStart with --disc /path/to/game.cue or set [game] disc= in\n"
                                     "~/.config/bubblebobble-recomp/config.ini",
                                     video.window());
            SDL_Quit();
            return 1;
        }
        AudioOut audio(cfg.audio_latency_ms, cfg.volume);
        Input input(cfg);
        SdlHost host(audio, cfg.crop_overscan);
        video.set_title("Bubble Bobble (PAL) - native recompilation");

        std::string error;
        std::atomic<bool> emu_done{false};
        std::thread emu([&] {
            try {
                auto machine = std::make_unique<psx::Machine>(&host);
                register_generated_modules(*machine);
                if (!machine->load_disc(disc, &error) || !machine->run(&error)) LOG_ERROR("main", "%s", error.c_str());
            } catch (const std::exception& e) {
                error = e.what();
                LOG_ERROR("main", "emulation stopped: %s", e.what());
            }
            emu_done.store(true);
        });

        std::vector<uint32_t> img;
        int w = 0, h = 0;
        bool have_frame = false;
        bool running = true;
        while (running) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                input.handle_event(e);
                if (e.type == SDL_QUIT) running = false;
                if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                    const SDL_Keycode k = e.key.keysym.sym;
                    const bool alt = e.key.keysym.mod & KMOD_ALT;
                    if (k == SDLK_ESCAPE) running = false;
                    else if (k == SDLK_F11 || (k == SDLK_RETURN && alt)) video.toggle_fullscreen();
                    else if (k == SDLK_F2) host.toggle_crop();
                    else if (k == SDLK_PAUSE || k == SDLK_F3) host.toggle_pause();
                    else if (k == SDLK_PLUS || k == SDLK_KP_PLUS) audio.set_volume(std::min(200, audio.volume() + 10));
                    else if (k == SDLK_MINUS || k == SDLK_KP_MINUS) audio.set_volume(std::max(0, audio.volume() - 10));
                    else if (k == SDLK_TAB) host.set_fast_forward(true);
                }
                if (e.type == SDL_KEYUP && e.key.keysym.sym == SDLK_TAB) host.set_fast_forward(false);
            }
            psx::PadState p1, p2;
            input.state(p1, p2);
            host.set_pads(p1, p2);
            if (emu_done.load()) running = false;
            if (host.take_frame(img, w, h)) have_frame = true;
            if (have_frame) video.present(img.data(), w, h);
            else video.present_black();
            if (!cfg.vsync) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        host.request_quit();
        emu.join();
        if (!error.empty()) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Bubble Bobble", error.c_str(), video.window());
            rc = 1;
        }
        cfg.fullscreen = video.fullscreen();
        cfg.crop_overscan = host.crop();
        cfg.volume = audio.volume();
        cfg.save(config_path);
    }
    SDL_Quit();
    return rc;
}
