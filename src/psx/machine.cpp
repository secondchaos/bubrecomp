#include "psx/machine.h"

#include <cstring>

#include "core/log.h"
#include "psx/iso9660.h"
#include "recomp/generated_api.h"

namespace psx {

Machine::Machine(Host* h)
    : ram(0x200000 + 16, 0),
      scratch(0x400 + 16, 0),
      bios_rom(0x80000, 0),
      dma(*this),
      timers(*this),
      gpu(*this),
      cdrom(*this),
      spu(*this),
      sio(*this),
      bios(*this),
      host(h) {
    cpu.ram = ram.data();
    cpu.scratch = scratch.data();
    cpu.m = this;
    cpu.sr = 0x10900000;   // COP0/COP2 usable, BEV
    cpu.r[29] = 0x801FFF00;

    irq.on_change = [this] { update_irq_line(); };
    if (logx::level() <= logx::Level::Trace)
        irq.trace = [this](uint32_t b) { LOG_TRACE("irq", "@%lld raise %03X (sr=%08X)", (long long)cpu.cycles, b, cpu.sr); };

    scheduler.set_handler(EventId::VideoLine, [this](int64_t) { gpu.on_line_event(); });
    scheduler.set_handler(EventId::Timer0, [this](int64_t) { timers.on_event(0); });
    scheduler.set_handler(EventId::Timer1, [this](int64_t) { timers.on_event(1); });
    scheduler.set_handler(EventId::Timer2, [this](int64_t) { timers.on_event(2); });
    scheduler.set_handler(EventId::Cdrom, [this](int64_t) { cdrom.on_command_event(); });
    scheduler.set_handler(EventId::CdromRead, [this](int64_t) { cdrom.on_drive_event(); });
    scheduler.set_handler(EventId::Spu, [this](int64_t) { spu.on_event(); });
    scheduler.set_handler(EventId::DmaGpu, [this](int64_t) { dma.complete_due(cpu.cycles); });
    scheduler.set_handler(EventId::DmaOther, [this](int64_t) { dma.complete_due(cpu.cycles); });

    dma.attach(Dma::MdecIn, &mdec.in_port);
    dma.attach(Dma::MdecOut, &mdec.out_port);
    dma.attach(Dma::Gpu, &gpu);
    dma.attach(Dma::Cdrom, &cdrom);
    dma.attach(Dma::Spu, &spu);

    mdec.on_output = [this] { dma.kick(Dma::MdecOut); };
    mdec.now_ = [this] { return cpu.cycles; };
    spu.sink = [this](const int16_t* f, size_t n) { if (host) host->audio(f, n); };

    cpu.next_event = scheduler.next();
}

Machine::~Machine() = default;

void Machine::update_irq_line() {
    // Cause.IP2 mirrors the interrupt controller output; make the CPU check
    // for a pending interrupt at its next check point.
    if (irq.pending()) cpu.cause |= 0x400;
    else cpu.cause &= ~0x400u;
    cpu.request_service();
}

void Machine::on_vblank() {
    vblank_count++;
    last_vblank_cycles = cpu.cycles;
    if (logx::level() <= logx::Level::Debug && vblank_count % 50 == 0)
        LOG_DEBUG("stats", "frame %llu: cd sectors=%llu int1=%llu dropped=%llu xa=%llu",
                  (unsigned long long)vblank_count, (unsigned long long)cdrom.stat_sectors_,
                  (unsigned long long)cdrom.stat_int1_, (unsigned long long)cdrom.stat_dropped_,
                  (unsigned long long)cdrom.stat_xa_);
    if (host) {
        // frame first (the host may advance its notion of time), then the
        // controller state that the BIOS reads during this vertical blank
        host->frame(*this);
        PadState p1, p2;
        host->poll_pads(p1, p2);
        bios.set_pads(p1, p2);
        sio.set_pads(p1, p2);
        if (host->quit_requested()) throw QuitRequest{};
    }
    bios.on_vblank();
}

bool Machine::load_disc(const std::string& cue_path, std::string* error) {
    disc = Disc::open_cue(cue_path, error);
    if (!disc) return false;
    cdrom.set_disc(disc.get());
    return true;
}

bool Machine::load_exe_from_disc(const std::string& path, uint32_t* pc0, uint32_t* gp0, uint32_t* sp,
                                 std::string* error) {
    auto f = iso_find(*disc, path);
    if (!f) {
        if (error) *error = "file not found on disc: " + path;
        return false;
    }
    auto data = iso_read(*disc, *f);
    if (data.size() < 0x800 || std::memcmp(data.data(), "PS-X EXE", 8) != 0) {
        if (error) *error = path + " is not a PS-X EXE";
        return false;
    }
    auto rd = [&](int off) { uint32_t v; std::memcpy(&v, data.data() + off, 4); return v; };
    *pc0 = rd(0x10);
    *gp0 = rd(0x14);
    const uint32_t t_addr = rd(0x18), t_size = rd(0x1C);
    const uint32_t b_addr = rd(0x28), b_size = rd(0x2C);
    const uint32_t s_addr = rd(0x30), s_size = rd(0x34);
    std::memcpy(ram.data() + (t_addr & 0x1FFFFF), data.data() + 0x800,
                std::min<size_t>(t_size, data.size() - 0x800));
    if (b_size) std::memset(ram.data() + (b_addr & 0x1FFFFF), 0, b_size);
    *sp = s_addr ? s_addr + s_size : 0;
    LOG_INFO("boot", "loaded %s: text %08X+%X entry %08X", path.c_str(), t_addr, t_size, *pc0);
    return true;
}

bool Machine::run(std::string* error) {
    if (!disc) {
        if (error) *error = "no disc loaded";
        return false;
    }
    bios.reset();
    // SYSTEM.CNF names the boot executable and its stack.
    std::string boot = "SLES_004.48;1";
    uint32_t stack = 0x801FFF00;
    if (auto cnf = iso_find(*disc, "SYSTEM.CNF")) {
        auto txt = iso_read(*disc, *cnf);
        std::string s(txt.begin(), txt.end());
        size_t pos = 0;
        while (pos < s.size()) {
            size_t eol = s.find_first_of("\r\n", pos);
            std::string line = s.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
            pos = eol == std::string::npos ? s.size() : eol + 1;
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string key = line.substr(0, eq), val = line.substr(eq + 1);
            auto trim = [](std::string& x) {
                while (!x.empty() && (x.back() == ' ' || x.back() == '\t')) x.pop_back();
                while (!x.empty() && (x.front() == ' ' || x.front() == '\t')) x.erase(x.begin());
            };
            trim(key);
            trim(val);
            if (key == "BOOT") boot = val;
            if (key == "STACK") stack = (uint32_t)std::stoul(val, nullptr, 16);
        }
    }
    uint32_t pc0 = 0, gp0 = 0, sp = 0;
    if (!load_exe_from_disc(boot, &pc0, &gp0, &sp, error)) return false;
    cpu.r[28] = gp0;
    cpu.r[29] = cpu.r[30] = sp ? sp : stack;
    cpu.r[31] = 0xBFC00000;   // returning from the boot program ends emulation
    cpu.sr = 0x40000000 | 0x0400 | 0x1;   // COP2 usable, IM2, interrupts enabled
    cpu.next_event = scheduler.next();
    try {
        dispatch_call(cpu, pc0);
        LOG_WARN("boot", "boot program returned");
    } catch (const QuitRequest&) {
        LOG_INFO("boot", "quit requested");
    }
    return true;
}

// ---------------------------------------------------------------- CPU / COP0
uint32_t Cpu::mfc0(int reg) const {
    switch (reg) {
        case 12: return sr;
        case 13: return cause;
        case 14: return epc;
        case 8: return badvaddr;
        case 15: return 0x00000002;   // PRId: R3000A
        default: return cop0_misc[reg & 15];
    }
}

void Cpu::mtc0(int reg, uint32_t v) {
    switch (reg) {
        case 12:
            sr = v;
            request_service();
            break;
        case 13:
            cause = (cause & ~0x300u) | (v & 0x300u);   // software interrupt bits
            request_service();
            break;
        case 14: epc = v; break;
        default: cop0_misc[reg & 15] = v; break;
    }
}

void Cpu::rfe() {
    sr = (sr & ~0xFu) | ((sr >> 2) & 0xFu);
    request_service();
}

void Cpu::service_events() {
    m->scheduler.run_until(cycles);
    next_event = m->scheduler.next();
    if (m->irq.pending() && (sr & SR_IEC) && (sr & SR_IM2)) m->bios.take_interrupt(*this);
}

void op_syscall(Cpu& c, uint32_t pc) {
    c.pc = pc;
    c.m->bios.syscall(c);
}

void op_break(Cpu& c, uint32_t pc, uint32_t code) { c.m->bios.break_instruction(c, pc, code); }

void op_invalid(Cpu& c, uint32_t pc, uint32_t word) {
    (void)c;
    LOG_ERROR("cpu", "reserved instruction %08X at %08X", word, pc);
    throw QuitRequest{};
}

}  // namespace psx
