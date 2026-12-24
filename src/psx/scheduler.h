// Event scheduler for hardware timing.
//
// Time is measured in CPU cycles (33.8688 MHz). Each hardware unit owns a
// fixed event slot; scheduling replaces the previous deadline of the slot.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <limits>

namespace psx {

enum class EventId : int {
    VideoLine,   // GPU scanline / vblank timing
    Timer0,
    Timer1,
    Timer2,
    Cdrom,       // CD controller command responses
    CdromRead,   // CD sector delivery / audio playback
    Spu,         // SPU sample generation
    DmaGpu,
    DmaOther,
    Sio,
    Mdec,
    Count
};

class Scheduler {
public:
    static constexpr int64_t kNever = std::numeric_limits<int64_t>::max();

    using Handler = std::function<void(int64_t late_cycles)>;

    void set_handler(EventId id, Handler h) { slots_[idx(id)].handler = std::move(h); }

    void schedule(EventId id, int64_t at) {
        slots_[idx(id)].at = at;
        if (at < next_) next_ = at;
    }
    void cancel(EventId id) { slots_[idx(id)].at = kNever; recompute(); }
    bool pending(EventId id) const { return slots_[idx(id)].at != kNever; }
    int64_t deadline(EventId id) const { return slots_[idx(id)].at; }

    int64_t next() const { return next_; }

    // Run all events due at or before `now`, in deadline order.
    void run_until(int64_t now) {
        while (next_ <= now) {
            int best = -1;
            int64_t t = kNever;
            for (int i = 0; i < (int)slots_.size(); i++) {
                if (slots_[i].at < t) { t = slots_[i].at; best = i; }
            }
            if (best < 0) break;
            slots_[best].at = kNever;
            recompute();
            if (slots_[best].handler) slots_[best].handler(now - t);
        }
    }

private:
    struct Slot {
        int64_t at = kNever;
        Handler handler;
    };
    static constexpr int idx(EventId id) { return static_cast<int>(id); }
    void recompute() {
        next_ = kNever;
        for (const auto& s : slots_)
            if (s.at < next_) next_ = s.at;
    }
    std::array<Slot, static_cast<size_t>(EventId::Count)> slots_{};
    int64_t next_ = kNever;
};

}  // namespace psx
