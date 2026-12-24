// Bubble Bobble (PS1, Europe) - native Linux recompilation: entry point.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "app/headless_host.h"
#include "core/log.h"
#include "psx/machine.h"

void register_generated_modules(psx::Machine& m);
int run_sdl_frontend(int argc, char** argv);

namespace {

void usage() {
    std::printf(
        "usage: bubblebobble [options]\n"
        "  --disc PATH        cue sheet of the game disc\n"
        "  --headless         run without window/audio (testing)\n"
        "  --frames N         headless: number of frames to run (default 600)\n"
        "  --dump LIST        headless: comma separated frame numbers to save as BMP\n"
        "  --dump-every N     headless: save every N-th frame\n"
        "  --out DIR          headless: output directory\n"
        "  --wav FILE         headless: record audio\n"
        "  --input FILE       headless: input script\n"
        "  --trace-bios       log BIOS calls\n"
        "  --expect-program P headless: exit 1 unless program P is running at the end\n"
        "                     and no code needed the interpreter\n"
        "  --log-level L      trace|debug|info|warn|error\n");
}

std::string default_disc() {
    namespace fs = std::filesystem;
    // the path recorded by tools/prepare.py, then common locations
    for (const char* p : {"generated/disc.txt", "../generated/disc.txt"}) {
        std::ifstream in(p);
        std::string line;
        if (in && std::getline(in, line) && fs::exists(line)) return line;
    }
#ifdef BB_DEFAULT_DISC
    if (fs::exists(BB_DEFAULT_DISC)) return BB_DEFAULT_DISC;   // disc used when building
#endif
    for (const char* d : {".", "iso", ".."}) {
        std::error_code ec;
        for (auto& e : fs::directory_iterator(d, ec))
            if (e.path().extension() == ".cue") return e.path().string();
    }
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    bool headless = false;
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--headless")) headless = true;
        else if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) { usage(); return 0; }
    if (!headless) return run_sdl_frontend(argc, argv);

    app::HeadlessHost host;
    std::string disc_path;
    bool trace_bios = false;
    std::string expect_program;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--disc") disc_path = next();
        else if (a == "--frames") host.max_frames = std::stoull(next());
        else if (a == "--dump") {
            std::string l = next();
            size_t p = 0;
            while (p < l.size()) {
                size_t q = l.find(',', p);
                host.dump_frames.insert(std::stoull(l.substr(p, q - p)));
                p = q == std::string::npos ? l.size() : q + 1;
            }
        } else if (a == "--dump-vram") {
            std::string l = next();
            size_t p = 0;
            while (p < l.size()) {
                size_t q = l.find(',', p);
                host.dump_vram.insert(std::stoull(l.substr(p, q - p)));
                p = q == std::string::npos ? l.size() : q + 1;
            }
        } else if (a == "--dump-every") host.dump_every = std::stoull(next());
        else if (a == "--trace-from") host.trace_from = std::stoull(next());
        else if (a == "--sync") {
            const std::string v = next();
            const auto eq = v.find('=');
            host.sync_enabled = true;
            host.sync_addr = (uint32_t)std::stoul(v.substr(0, eq), nullptr, 16);
            host.sync_value = (uint32_t)std::stoul(v.substr(eq + 1), nullptr, 16);
        } else if (a == "--ram-every") host.ram_every = std::stoull(next());
        else if (a == "--poke") {
            const std::string v = next();
            const auto eq = v.find('=');
            host.pokes.emplace_back((uint32_t)std::stoul(v.substr(0, eq), nullptr, 16),
                                    (uint32_t)std::stoul(v.substr(eq + 1), nullptr, 16));
        } else if (a == "--poke-blob") {
            const std::string v = next();
            const auto eq = v.find('=');
            std::ifstream f(v.substr(eq + 1), std::ios::binary);
            std::vector<uint8_t> blob((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            host.poke_blobs.emplace_back((uint32_t)std::stoul(v.substr(0, eq), nullptr, 16), std::move(blob));
        } else if (a == "--watch") {
            std::string l = next();
            size_t p = 0;
            while (p < l.size()) {
                size_t q = l.find(',', p);
                host.watch.push_back((uint32_t)std::stoul(l.substr(p, q - p), nullptr, 16));
                p = q == std::string::npos ? l.size() : q + 1;
            }
        }
        else if (a == "--dump-ram") {
            std::string l = next();
            size_t p = 0;
            while (p < l.size()) {
                size_t q = l.find(',', p);
                host.dump_ram.insert(std::stoull(l.substr(p, q - p)));
                p = q == std::string::npos ? l.size() : q + 1;
            }
        }
        else if (a == "--out") host.out_dir = next();
        else if (a == "--wav") host.wav_path = next();
        else if (a == "--input") {
            std::string err;
            if (!host.script.load(next(), &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        } else if (a == "--trace-bios") trace_bios = true;
        else if (a == "--expect-program") expect_program = next();
        else if (a == "--log-level") {
            const std::string l = next();
            if (l == "trace") logx::set_level(logx::Level::Trace);
            else if (l == "debug") logx::set_level(logx::Level::Debug);
            else if (l == "warn") logx::set_level(logx::Level::Warn);
            else if (l == "error") logx::set_level(logx::Level::Error);
        }
    }
    if (disc_path.empty()) disc_path = default_disc();
    std::filesystem::create_directories(host.out_dir);
    auto machine = std::make_unique<psx::Machine>(&host);
    machine->bios.trace = trace_bios;
    register_generated_modules(*machine);
    std::string err;
    if (!machine->load_disc(disc_path, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (!machine->run(&err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    host.finish();
    psx::dump_block_trace(machine->code);
    LOG_INFO("main", "ran %llu frames, %llu interpreted calls", (unsigned long long)host.frames(),
             (unsigned long long)machine->code.interpreted_calls());
    if (!expect_program.empty()) {
        const psx::Module* active = machine->code.active();
        const bool ok = active && expect_program == active->id && machine->code.interpreted_calls() == 0;
        std::printf("expect-program %s: %s (active %s)\n", expect_program.c_str(), ok ? "PASS" : "FAIL",
                    active ? active->id : "none");
        return ok ? 0 : 1;
    }
    return 0;
}
