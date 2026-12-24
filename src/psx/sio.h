// SIO0: controller / memory card serial port (0x1F801040-0x1F80104F).
//
// Programs with their own pad driver (Psy-Q "PS-X Control PAD Driver",
// used by Rainbow Islands) talk to the controllers through these registers
// instead of the BIOS pad buffers. Emulated at byte level: each byte takes
// 8 bit clocks of the programmed baud rate, the addressed device answers
// with its response byte and, if it has more to send, pulses /ACK (DSR)
// 0x40 cycles after the byte (interrupt 7 when enabled). Connected devices
// are digital pads (ID 0x41); memory card slots are empty.
#pragma once

#include <cstdint>

#include "bios/hle_bios.h"

namespace psx {

class Machine;

class Sio0 {
public:
    explicit Sio0(Machine& m);

    void reset();
    // `off` is the offset from 0x1F801040 (0x0-0xF).
    uint32_t read(uint32_t off);
    void write(uint32_t off, uint32_t v);
    void set_pads(const PadState& p1, const PadState& p2) { pads_[0] = p1; pads_[1] = p2; }
    void on_event();

private:
    struct Pad {
        int phase = 0;          // 0: expects 0x01, 1: command, 2: data, -1: ignoring
        uint8_t out[4]{};
        int out_pos = 0, out_count = 0;
    };

    void update(int64_t now);
    void try_start(int64_t now);
    void finish_byte(int64_t end);
    uint8_t exchange(uint8_t tx, bool& ack);
    void deselect(int port);
    void set_irq();
    void reschedule();
    int64_t byte_cycles() const;
    bool selected(int port) const { return (ctrl_ & 0x2) && (((ctrl_ >> 13) & 1) == port); }

    Machine& m_;
    PadState pads_[2];
    Pad pad_[2];
    uint16_t mode_ = 0, ctrl_ = 0, baud_ = 0;
    uint8_t tx_ = 0;
    bool tx_pending_ = false;
    int64_t done_at_ = -1;       // end of the byte being transferred, -1 = idle
    uint8_t rx_ = 0xFF;
    bool rx_avail_ = false;
    int64_t ack_at_ = -1;        // DSR pulse start (pending)
    int64_t ack_until_ = -1;     // DSR pulse end
    bool istat_ = false;
};

}  // namespace psx
