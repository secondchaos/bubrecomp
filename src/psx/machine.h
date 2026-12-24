// The emulated PlayStation hardware around the recompiled program.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "bios/hle_bios.h"
#include "psx/cdrom.h"
#include "psx/cpu.h"
#include "psx/disc.h"
#include "psx/dma.h"
#include "psx/gpu.h"
#include "psx/irq.h"
#include "psx/mdec.h"
#include "psx/scheduler.h"
#include "psx/sio.h"
#include "psx/spu.h"
#include "psx/timers.h"
#include "recomp/code_registry.h"

namespace psx {

// Thrown at a frame boundary when the host requests shutdown; unwinds the
// guest call stack back to Machine::run().
struct QuitRequest {};

// Callbacks from the emulation thread to the host (frontend).
class Host {
public:
    virtual ~Host() = default;
    // Start of vertical blank: a frame has been completed.
    virtual void frame(Machine& m) = 0;
    // Interleaved 44.1 kHz stereo samples.
    virtual void audio(const int16_t* frames, size_t count) = 0;
    // Current controller state for ports 1 and 2.
    virtual void poll_pads(PadState& p1, PadState& p2) = 0;
    virtual bool quit_requested() = 0;
};

class Machine {
public:
    explicit Machine(Host* host);
    ~Machine();
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    bool load_disc(const std::string& cue_path, std::string* error);
    void register_module(const Module& m) { code.add(m); }

    // Boots the disc: loads the boot executable named in SYSTEM.CNF and runs
    // it until the host quits. Returns false on boot failure.
    bool run(std::string* error);

    // Loads a PS-X EXE from the disc's ISO9660 filesystem into RAM.
    bool load_exe_from_disc(const std::string& path, uint32_t* pc0, uint32_t* gp0,
                            uint32_t* sp, std::string* error);

    void on_vblank();
    void update_irq_line();

    // ---- state -------------------------------------------------------------
    Cpu cpu;
    int64_t last_vblank_cycles = 0;   // CPU time of the last vblank (diagnostics)
    std::vector<uint8_t> ram;       // 2 MiB + padding
    std::vector<uint8_t> scratch;   // 1 KiB + padding
    std::vector<uint8_t> bios_rom;  // fake ROM contents (zeros + vectors)
    uint32_t mem_ctrl[9]{};
    uint32_t ram_size_reg = 0x00000B88;
    uint32_t cache_ctrl = 0x0001E988;   // value left by the BIOS (I-cache on)

    Scheduler scheduler;
    InterruptController irq;
    Dma dma;
    Timers timers;
    Gpu gpu;
    Cdrom cdrom;
    Spu spu;
    Mdec mdec;
    Sio0 sio;
    HleBios bios;
    CodeRegistry code;
    std::unique_ptr<Disc> disc;
    Host* host;

    uint64_t vblank_count = 0;
    bool log_io = false;
};

}  // namespace psx
