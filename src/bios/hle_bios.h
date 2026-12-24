// High-level emulation of the PlayStation BIOS kernel.
//
// The games call the BIOS through the A0h/B0h/C0h vectors and `syscall`.
// Only the services these programs need are implemented; everything else is
// logged. The interrupt entry reproduces the kernel's exception handler:
// register save, priority-chain handlers (root counter events, pads),
// optional custom exit hook (Psy-Q's interrupt dispatcher) and
// ReturnFromException.
#pragma once

#include <array>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "psx/cpu.h"

namespace psx {

class Machine;

// Thrown by B0:17 ReturnFromException to unwind the native call stack of an
// interrupt handler back to the point where the interrupt was taken.
struct ExceptionReturn {};

// Thrown by A0:14 longjmp; carries the jmp_buf guest address.
struct GuestLongJmp {
    uint32_t buf;
    uint32_t value;
};

// Controller state as seen by the PlayStation (active-high button bits in
// the PlayStation's order: Select L3 R3 Start Up Right Down Left L2 R2 L1 R1
// Triangle Circle Cross Square).
struct PadState {
    bool connected = true;
    uint16_t buttons = 0;
};

namespace pad {
constexpr uint16_t SELECT = 1u << 0, L3 = 1u << 1, R3 = 1u << 2, START = 1u << 3;
constexpr uint16_t UP = 1u << 4, RIGHT = 1u << 5, DOWN = 1u << 6, LEFT = 1u << 7;
constexpr uint16_t L2 = 1u << 8, R2 = 1u << 9, L1 = 1u << 10, R1 = 1u << 11;
constexpr uint16_t TRIANGLE = 1u << 12, CIRCLE = 1u << 13, CROSS = 1u << 14, SQUARE = 1u << 15;
}  // namespace pad

class HleBios {
public:
    explicit HleBios(Machine& m);

    // Initialise kernel RAM structures (vector tables etc.).
    void reset();

    // Guest code jumped to address `vector` (A0h/B0h/C0h or a table entry).
    void call_vector(Cpu& c, uint32_t vector);
    bool is_bios_address(uint32_t addr) const;
    void syscall(Cpu& c);
    void break_instruction(Cpu& c, uint32_t pc, uint32_t code);

    // Deliver a hardware interrupt (IRQ exception) now.
    void take_interrupt(Cpu& c);

    // Vertical blank hook (pad polling for InitPAD/StartPAD).
    void on_vblank();

    void set_pads(const PadState& p1, const PadState& p2) { pads_[0] = p1; pads_[1] = p2; }

    // Calls a guest function as a subroutine from the BIOS (handlers).
    void call_guest(Cpu& c, uint32_t addr, uint32_t a0 = 0, uint32_t a1 = 0);

    uint64_t exec_count() const { return exec_count_; }
    std::string last_exec() const { return last_exec_; }

    // Optional log of BIOS calls (debug builds / --trace-bios).
    bool trace = false;

private:
    void a0(Cpu& c, uint32_t fn);
    void b0(Cpu& c, uint32_t fn);
    void c0(Cpu& c, uint32_t fn);
    void unimplemented(char table, uint32_t fn);
    void guest_putchar(char ch);

    // events
    struct Event {
        uint32_t cls = 0, spec = 0, mode = 0, status = 0, handler = 0;
    };
    uint32_t open_event(uint32_t cls, uint32_t spec, uint32_t mode, uint32_t handler);
    void deliver_event(Cpu& c, uint32_t cls, uint32_t spec);
    Event* event(uint32_t id);

    // heap
    void init_heap(uint32_t addr, uint32_t size);
    uint32_t malloc(uint32_t size);
    void free(uint32_t addr);

    // misc helpers
    std::string guest_string(uint32_t addr, size_t max = 1024) const;
    std::string format_printf(Cpu& c, uint32_t fmt_addr, int first_arg_reg);
    uint32_t guest_arg(Cpu& c, int index) const;
    void exec(Cpu& c, uint32_t header, uint32_t argc, uint32_t argv);
    void run_irq_chains(Cpu& c);
    void write_pad_buffers();

    Machine& m_;
    std::array<Event, 32> events_{};
    uint32_t custom_exit_ = 0;      // jmp_buf for SetCustomExitFromException
    std::array<std::vector<uint32_t>, 4> irq_chains_{};   // SysEnqIntRP per priority
    bool clear_pad_ = true;
    std::array<bool, 4> clear_rcnt_{true, true, true, true};
    bool in_exception_ = false;

    uint32_t heap_start_ = 0, heap_end_ = 0;

    // pads
    PadState pads_[2];
    uint32_t pad_buf_[2]{}, pad_size_[2]{};
    bool pad_started_ = false;
    uint32_t outdated_pad_dest_ = 0;

    uint32_t rand_seed_ = 0x24040001;   // A0:2F/30 state
    uint64_t exec_count_ = 0;
    std::string last_exec_;
    std::set<uint32_t> warned_;
    std::string tty_line_;
};

}  // namespace psx
