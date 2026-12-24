#include "psx/cdrom.h"

#include <algorithm>
#include <cstring>

#include "core/log.h"
#include "psx/hw_tables.h"
#include "psx/machine.h"
#include "psx/timing.h"

namespace psx {

namespace {

// Response timing (CPU cycles). The acknowledge delay and the drive
// behaviour below follow the reference (Mednafen), measured per command.
constexpr int64_t kAckDelay = 23000;           // first response of most commands
constexpr int kSectorPipe = 2;                 // sectors between the head and the decoder
constexpr int64_t kAckDelayInit = 0x13CCE;
constexpr int64_t kGetIdDelay = 0x4A00;
constexpr int64_t kInitDelay = 4100000;
constexpr int64_t kStopDelay = 0x0D38ACA;
constexpr int64_t kNextResponseGap = 2000;

constexpr uint8_t STAT_ERROR = 0x01, STAT_MOTOR = 0x02, STAT_SEEKERR = 0x04, STAT_SHELL = 0x10;
constexpr uint8_t STAT_READ = 0x20, STAT_SEEK = 0x40, STAT_PLAY = 0x80;

constexpr uint8_t MODE_CDDA = 0x01, MODE_AUTOPAUSE = 0x02, MODE_REPORT = 0x04, MODE_XA_FILTER = 0x08;
constexpr uint8_t MODE_SIZE = 0x20, MODE_XA_ADPCM = 0x40, MODE_SPEED = 0x80;

constexpr int kXaFilterK0[4] = {0, 60, 115, 98};
constexpr int kXaFilterK1[4] = {0, 0, -52, -55};

}  // namespace

Cdrom::Cdrom(Machine& m) : m_(m) {}

int64_t Cdrom::sector_cycles() const { return (mode_ & MODE_SPEED) ? kCdSectorCycles2x : kCdSectorCycles1x; }

// Seek time model following Mednafen's measurements (cdc.c CalcSeekTime,
// GPL-2.0-or-later): proportional to the distance (a full 72 minute seek is
// ~1 s), +300 ms for long seeks, resume delay from Pause, short-seek
// penalty. The small random jitter of real drives enters as its mean value
// (runs stay deterministic).
int64_t Cdrom::seek_cycles(int from, int to) const {
    int64_t t = 0;
    if (!motor_on_) {
        from = 0;
        t += kCpuClock;
    }
    const int64_t dist = std::abs(from - to);
    t += std::max<int64_t>(20000, dist * kCpuClock / (72 * 60 * 75));
    if (dist >= 2250) t += kCpuClock * 300 / 1000;
    else if (drive_ == Drive::Idle && paused_) t += (mode_ & MODE_SPEED) ? 1237952 : 1237952 * 2;
    else if (dist >= 3 && dist < 12) t += sector_cycles() * 4;
    return t + 12500;   // mean of the reference's random 0..25000 component
}

uint8_t Cdrom::stat() const {
    uint8_t s = 0;
    if (motor_on_) s |= STAT_MOTOR;
    if (shell_open_) s |= STAT_SHELL;
    switch (drive_) {
        case Drive::Seeking: s |= STAT_SEEK; break;
        case Drive::Reading: s |= STAT_READ; break;
        case Drive::Playing: s |= STAT_PLAY; break;
        default: break;
    }
    return s;
}

uint8_t Cdrom::status_reg() const {
    uint8_t s = index_ & 3;
    s |= 0 << 2;                                   // XA-ADPCM fifo empty
    s |= (params_.empty() ? 1 : 0) << 3;
    s |= (params_.size() < 16 ? 1 : 0) << 4;
    s |= (!response_.empty() ? 1 : 0) << 5;
    s |= (data_pos_ < data_fifo_.size() ? 1 : 0) << 6;
    s |= (busy_ ? 1 : 0) << 7;
    return s;
}

// ---------------------------------------------------------------- registers
uint8_t Cdrom::read(uint32_t off) {
    const uint8_t v = read_reg(off);
    LOG_TRACE("cdrom", "read  %u.%u -> %02X", off, index_, v);
    return v;
}

uint8_t Cdrom::read_reg(uint32_t off) {
    switch (off) {
        case 0: return status_reg();
        case 1: {
            if (response_.empty()) return 0;
            const uint8_t v = response_.front();
            response_.pop_front();
            return v;
        }
        case 2: {
            if (data_pos_ < data_fifo_.size()) return data_fifo_[data_pos_++];
            return 0;
        }
        case 3:
            if (index_ & 1) return (uint8_t)(irq_flag_ | 0xE0);
            return (uint8_t)(irq_enable_ | 0xE0);
    }
    return 0;
}

void Cdrom::write(uint32_t off, uint8_t v) {
    LOG_TRACE("cdrom", "write %u.%u <- %02X", off, index_, v);
    if (off == 0) {
        index_ = v & 3;
        return;
    }
    const int key = (int)off * 4 + index_;
    switch (key) {
        case 1 * 4 + 0:   // command
            busy_ = true;
            execute_command(v);
            params_.clear();
            break;
        case 1 * 4 + 1: break;   // sound map data out
        case 1 * 4 + 2: break;   // sound map coding info
        case 1 * 4 + 3: pvol_rl_ = v; break;
        case 2 * 4 + 0:
            if (params_.size() < 16) params_.push_back(v);
            break;
        case 2 * 4 + 1:
            irq_enable_ = v & 0x1F;
            raise_if_enabled();
            break;
        case 2 * 4 + 2: pvol_ll_ = v; break;
        case 2 * 4 + 3: pvol_rr_ = v; break;
        case 3 * 4 + 0:   // request register
            if (v & 0x80) {
                if (!data_requested_ || data_pos_ >= data_fifo_.size()) {
                    // load the current sector into the data FIFO
                    const bool whole = mode_ & MODE_SIZE;
                    data_fifo_.assign(last_sector_.begin() + (whole ? 12 : 24),
                                      last_sector_.begin() + (whole ? 12 + 0x924 : 24 + 0x800));
                    data_pos_ = 0;
                }
                data_requested_ = true;
            } else {
                data_requested_ = false;
                data_fifo_.clear();
                data_pos_ = 0;
            }
            break;
        case 3 * 4 + 1:   // interrupt flag acknowledge
            irq_flag_ &= (uint8_t)~(v & 0x1F);
            if (v & 0x40) params_.clear();
            if (irq_flag_ == 0 && !pending_.empty())
                m_.scheduler.schedule(EventId::Cdrom, std::max(pending_.front().at, m_.cpu.cycles + kNextResponseGap));
            break;
        case 3 * 4 + 2: pvol_lr_ = v; break;
        case 3 * 4 + 3:   // apply volume changes
            adpcm_muted_ = v & 1;
            if (v & 0x20) {
                vol_ll_ = pvol_ll_;
                vol_lr_ = pvol_lr_;
                vol_rl_ = pvol_rl_;
                vol_rr_ = pvol_rr_;
            }
            break;
    }
}

void Cdrom::dma_from_device(uint32_t* words, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        uint32_t w = 0;
        for (int b = 0; b < 4; b++) {
            const uint8_t byte = data_pos_ < data_fifo_.size() ? data_fifo_[data_pos_++] : 0;
            w |= (uint32_t)byte << (8 * b);
        }
        words[i] = w;
    }
}

// ---------------------------------------------------------------- responses
// Responses are delivered one at a time (the next only after the previous
// interrupt was acknowledged), each not before its own due time; the queue
// is ordered by due time (a command's acknowledge comes before its
// completion, sector interrupts slot in between).
void Cdrom::queue_response(uint8_t irq, std::vector<uint8_t> bytes, int64_t delay) {
    const int64_t at = m_.cpu.cycles + delay;
    auto pos = pending_.end();
    while (pos != pending_.begin() && std::prev(pos)->at > at) --pos;
    pending_.insert(pos, Response{irq, std::move(bytes), at});
    if (irq_flag_ == 0) m_.scheduler.schedule(EventId::Cdrom, pending_.front().at);
}

void Cdrom::on_command_event() { deliver_next_response(); }

void Cdrom::deliver_next_response() {
    if (pending_.empty() || irq_flag_ != 0) return;
    if (pending_.front().at > m_.cpu.cycles) {
        m_.scheduler.schedule(EventId::Cdrom, pending_.front().at);
        return;
    }
    Response r = std::move(pending_.front());
    pending_.pop_front();
    response_.assign(r.bytes.begin(), r.bytes.end());
    irq_flag_ = r.irq;
    if (r.irq == 1) stat_int1_++;
    LOG_DEBUG("cdrom", "INT%d response (%zu bytes) enable=%02X @%lld", r.irq, r.bytes.size(), irq_enable_, (long long)m_.cpu.cycles);
    if (r.irq == 3 || r.irq == 5) busy_ = false;
    raise_if_enabled();
}

void Cdrom::raise_if_enabled() {
    if (irq_flag_ & irq_enable_) m_.irq.raise(irq::CDROM);
}

void Cdrom::error_response(uint8_t code) {
    queue_response(5, {(uint8_t)(stat() | STAT_ERROR), code}, kAckDelay);
}

// ---------------------------------------------------------------- commands
void Cdrom::execute_command(uint8_t cmd) {
    auto param = [&](size_t i) -> uint8_t { return i < params_.size() ? params_[i] : 0; };
    LOG_DEBUG("cdrom", "command %02X (%zu params) @%lld", cmd, params_.size(), (long long)m_.cpu.cycles);
    switch (cmd) {
        case 0x01:   // Getstat
            queue_response(3, {stat()}, kAckDelay);
            break;
        case 0x02: {   // Setloc
            const int mm = Disc::from_bcd(param(0)), ss = Disc::from_bcd(param(1)), ff = Disc::from_bcd(param(2));
            seek_target_ = (mm * 60 + ss) * 75 + ff - 150;
            setloc_pending_ = true;
            queue_response(3, {stat()}, kAckDelay);
            break;
        }
        case 0x03: {   // Play
            const int track = params_.empty() ? 0 : Disc::from_bcd(param(0));
            queue_response(3, {stat()}, kAckDelay);
            start_play(track);
            break;
        }
        case 0x04: case 0x05:   // Forward / Backward
            queue_response(3, {stat()}, kAckDelay);
            break;
        case 0x06: case 0x1B:   // ReadN / ReadS
            read_is_reads_ = cmd == 0x1B;
            queue_response(3, {stat()}, kAckDelay);
            start_read(true);
            break;
        case 0x07:   // MotorOn
            motor_on_ = true;
            queue_response(3, {stat()}, kAckDelay);
            queue_response(2, {stat()}, kAckDelay * 2);
            break;
        case 0x08: {   // Stop
            const uint8_t s = stat();
            stop_drive(true);
            queue_response(3, {s}, kAckDelay);
            queue_response(2, {stat()}, kStopDelay);
            break;
        }
        case 0x09: {   // Pause
            const uint8_t s = stat();
            const bool was_idle = drive_ == Drive::Idle;
            stop_drive(false);
            paused_ = true;
            standby_ = false;
            queue_response(3, {s}, kAckDelay);
            // stopping a read takes longer further out on the disc (Mednafen's
            // formula; its random 0..100000 component enters as its mean)
            const int64_t t = (1124584 + (int64_t)pos_ * 42596 / (75 * 60)) * ((mode_ & MODE_SPEED) ? 1 : 2) + 50000;
            queue_response(2, {stat()}, was_idle ? 5000 : t);
            break;
        }
        case 0x0A: {   // Init: resets the mode and seeks back to the start of the disc
            const int64_t t = seek_cycles(pos_, 0);
            stop_drive(false);
            mode_ = 0x20;
            motor_on_ = true;
            muted_ = false;
            pos_ = 0;
            paused_ = true;
            queue_response(3, {stat()}, kAckDelay);
            // the seek to sector 0 (at single speed after the mode reset) is
            // checked for completion after 4.1 M cycles at the earliest
            // (Mednafen; its random seek floor of 0..3.25 M is below that)
            queue_response(2, {stat()}, kAckDelayInit + std::max<int64_t>(t + kSectorPipe * kCdSectorCycles1x, kInitDelay));
            break;
        }
        case 0x0B: muted_ = true; queue_response(3, {stat()}, kAckDelay); break;
        case 0x0C: muted_ = false; queue_response(3, {stat()}, kAckDelay); break;
        case 0x0D:
            file_filter_ = param(0);
            chan_filter_ = param(1);
            queue_response(3, {stat()}, kAckDelay);
            break;
        case 0x0E:
            mode_ = param(0);
            queue_response(3, {stat()}, kAckDelay);
            break;
        case 0x0F:
            queue_response(3, {stat(), mode_, 0, file_filter_, chan_filter_}, kAckDelay);
            break;
        case 0x10:   // GetlocL
            queue_response(3, std::vector<uint8_t>(last_header_, last_header_ + 8), kAckDelay);
            break;
        case 0x11: {   // GetlocP
            const int ti = disc_ ? disc_->track_for_lba(pos_) : 0;
            const auto& t = disc_->tracks()[std::max(0, ti)];
            const int rel = pos_ - t.start_lba;
            uint8_t am, as, af, rm, rs, rf;
            Disc::lba_to_msf(pos_, am, as, af);
            const int ra = std::abs(rel);
            rm = (uint8_t)(ra / 4500); rs = (uint8_t)((ra / 75) % 60); rf = (uint8_t)(ra % 75);
            queue_response(3, {Disc::to_bcd(t.number), (uint8_t)(rel < 0 ? 0 : 1), Disc::to_bcd(rm), Disc::to_bcd(rs),
                               Disc::to_bcd(rf), Disc::to_bcd(am), Disc::to_bcd(as), Disc::to_bcd(af)},
                           kAckDelay);
            break;
        }
        case 0x12:   // SetSession
            queue_response(3, {stat()}, kAckDelay);
            queue_response(2, {stat()}, kAckDelay * 2);
            break;
        case 0x13: {   // GetTN
            const int last = disc_ ? (int)disc_->tracks().size() : 1;
            queue_response(3, {stat(), 0x01, Disc::to_bcd(last)}, kAckDelay);
            break;
        }
        case 0x14: {   // GetTD
            const int tr = Disc::from_bcd(param(0));
            int lba = 0;
            if (tr == 0) lba = disc_ ? disc_->end_lba() : 0;
            else if (disc_ && tr <= (int)disc_->tracks().size()) lba = disc_->tracks()[tr - 1].start_lba;
            uint8_t mm, ss, ff;
            Disc::lba_to_msf(lba, mm, ss, ff);
            queue_response(3, {stat(), Disc::to_bcd(mm), Disc::to_bcd(ss)}, kAckDelay);
            break;
        }
        case 0x15: case 0x16: {   // SeekL / SeekP
            queue_response(3, {stat()}, kAckDelay);
            const int64_t t = seek_cycles(pos_, seek_target_);
            pos_ = seek_target_;
            setloc_pending_ = false;
            drive_ = Drive::Idle;
            // the drive then holds (standby) around the target
            paused_ = false;
            standby_ = true;
            m_.scheduler.cancel(EventId::CdromRead);
            // the target's header is confirmed after it passed the sector pipeline
            queue_response(2, {stat()}, kAckDelay + t + kSectorPipe * sector_cycles());
            break;
        }
        case 0x19:   // Test
            if (param(0) == 0x20) queue_response(3, {0x94, 0x09, 0x19, 0xC0}, kAckDelay);
            else queue_response(3, {stat()}, kAckDelay);
            break;
        case 0x1A:   // GetID: licensed PAL disc ("SCEE")
            queue_response(3, {stat()}, kAckDelay);
            queue_response(2, {stat(), 0x00, 0x20, 0x00, 'S', 'C', 'E', 'E'}, kAckDelay + kGetIdDelay);
            break;
        case 0x1C:   // Reset
            stop_drive(false);
            queue_response(3, {stat()}, kAckDelay);
            break;
        case 0x1E:   // ReadTOC
            queue_response(3, {stat()}, kAckDelay);
            queue_response(2, {stat()}, kAckDelay * 8);
            break;
        default:
            LOG_WARN("cdrom", "unknown command %02X", cmd);
            error_response(0x40);
            break;
    }
}

// ---------------------------------------------------------------- drive
void Cdrom::stop_drive(bool motor_off) {
    drive_ = Drive::Idle;
    standby_ = false;
    m_.scheduler.cancel(EventId::CdromRead);
    if (motor_off) motor_on_ = false;
}

void Cdrom::start_read(bool with_seek) {
    // Already reading the requested data: the read simply continues.
    if (drive_ == Drive::Reading && !(with_seek && setloc_pending_)) return;
    // Otherwise the drive (re)seeks to the target first - also right after
    // a SeekL, where the target is the current position: restarting from
    // the paused state costs the resume delay (Mednafen's ReadN/ReadS).
    const int target = (with_seek && setloc_pending_) ? seek_target_ : pos_;
    // A drive holding after SeekL hovers a few sectors away from the target
    // and pays the short-seek penalty; the first sector reaches the decoder
    // after the sector pipeline.
    const int64_t seek = (standby_ && target == pos_) ? 20000 + 4 * sector_cycles() : seek_cycles(pos_, target);
    const int64_t delay = sector_cycles() + seek + kSectorPipe * sector_cycles();
    pos_ = target;
    setloc_pending_ = false;
    paused_ = false;
    standby_ = false;
    drive_ = Drive::Reading;
    data_fifo_.clear();
    data_pos_ = 0;
    // drop sector interrupts still waiting from a previous read
    std::deque<Response> keep;
    for (auto& r : pending_)
        if (r.irq != 1) keep.push_back(std::move(r));
    pending_.swap(keep);
    m_.scheduler.schedule(EventId::CdromRead, m_.cpu.cycles + kAckDelay + delay);
}

void Cdrom::start_play(int track) {
    if (!disc_) return;
    if (track > 0 && track <= (int)disc_->tracks().size()) {
        pos_ = disc_->tracks()[track - 1].start_lba;
        setloc_pending_ = false;
    } else if (setloc_pending_) {
        pos_ = seek_target_;
        setloc_pending_ = false;
    }
    const int ti = disc_->track_for_lba(pos_);
    play_track_end_ = ti >= 0 ? disc_->tracks()[ti].start_lba + disc_->tracks()[ti].length : disc_->end_lba();
    drive_ = Drive::Playing;
    report_counter_ = 0;
    m_.scheduler.schedule(EventId::CdromRead, m_.cpu.cycles + kAckDelay + sector_cycles());
}

void Cdrom::on_drive_event() {
    if (drive_ == Drive::Reading) read_one_sector();
    else if (drive_ == Drive::Playing) play_one_sector();
    if (drive_ == Drive::Reading || drive_ == Drive::Playing)
        m_.scheduler.schedule(EventId::CdromRead, m_.cpu.cycles + sector_cycles());
}

void Cdrom::read_one_sector() {
    uint8_t raw[2352];
    if (!disc_ || !disc_->read_sector(pos_, raw)) {
        error_response(0x04);
        drive_ = Drive::Idle;
        return;
    }
    pos_++;
    const uint8_t file = raw[16], chan = raw[17], submode = raw[18];
    // XA-ADPCM audio sectors are routed to the SPU, never to the CPU
    if ((mode_ & MODE_XA_ADPCM) && (submode & 0x04) && (submode & 0x20)) {
        if (!(mode_ & MODE_XA_FILTER) || (file == file_filter_ && chan == chan_filter_)) { decode_xa(raw); stat_xa_++; }
        return;
    }
    if ((mode_ & MODE_XA_FILTER) && (mode_ & MODE_XA_ADPCM) && (submode & 0x04)) return;
    std::memcpy(last_sector_.data(), raw, 2352);
    std::memcpy(last_header_, raw + 12, 4);
    std::memcpy(last_header_ + 4, raw + 16, 4);
    // the newest sector replaces older undelivered ones
    std::deque<Response> keep;
    for (auto& r : pending_)
        if (r.irq != 1) keep.push_back(std::move(r));
        else stat_dropped_++;
    pending_.swap(keep);
    stat_sectors_++;
    queue_response(1, {stat()}, 0);
}

void Cdrom::play_one_sector() {
    if (!disc_) return;
    if (pos_ >= play_track_end_) {
        if (mode_ & MODE_AUTOPAUSE) {
            drive_ = Drive::Idle;
            queue_response(4, {stat()}, 0);
            return;
        }
    }
    uint8_t raw[2352];
    disc_->read_sector(pos_, raw);
    const int lba = pos_;
    pos_++;
    if (mode_ & MODE_CDDA) {
        for (int i = 0; i < 588; i++) {
            const int16_t l = (int16_t)(raw[i * 4] | (raw[i * 4 + 1] << 8));
            const int16_t r = (int16_t)(raw[i * 4 + 2] | (raw[i * 4 + 3] << 8));
            push_cd_audio(l, r);
        }
    }
    if ((mode_ & MODE_REPORT) && ++report_counter_ >= 10) {
        report_counter_ = 0;
        const int ti = disc_->track_for_lba(lba);
        const auto& t = disc_->tracks()[std::max(0, ti)];
        uint8_t am, as, af;
        Disc::lba_to_msf(lba, am, as, af);
        queue_response(1, {stat(), Disc::to_bcd(t.number), 0x01, Disc::to_bcd(am), Disc::to_bcd(as),
                           Disc::to_bcd(af), 0, 0},
                       0);
    }
}

// ---------------------------------------------------------------- audio
void Cdrom::push_cd_audio(int16_t l, int16_t r) {
    if (audio_.size() < 44100) audio_.emplace_back(l, r);
}

void Cdrom::decode_xa(const uint8_t* sector) {
    const uint8_t coding = sector[19];
    const bool stereo = (coding & 3) == 1;
    const bool half_rate = ((coding >> 2) & 3) == 1;
    const bool eight_bit = ((coding >> 4) & 3) == 1;
    xa_phase_ = half_rate ? 3 : 6;   // resampler step: 37.8 kHz -> 6/7, 18.9 kHz -> 3/7
    const uint8_t* data = sector + 24;
    for (int g = 0; g < 18; g++) {
        const uint8_t* grp = data + g * 128;
        const int units = eight_bit ? 4 : 8;
        for (int u = 0; u < units; u++) {
            const uint8_t prm = grp[4 + u];
            const int shift = prm & 0x0F;
            const int filter = (prm >> 4) & 3;
            const int ch = stereo ? (u & 1) : 0;
            int32_t* prev = xa_.prev[ch];
            for (int j = 0; j < 28; j++) {
                int32_t s;
                if (eight_bit) s = (int16_t)(grp[16 + j * 4 + u] << 8);
                else {
                    const uint8_t byte = grp[16 + j * 4 + (u >> 1)];
                    const int nib = (u & 1) ? (byte >> 4) : (byte & 0xF);
                    s = (int16_t)(nib << 12);
                }
                s >>= (shift > 12 ? 9 : shift);
                s += (prev[0] * kXaFilterK0[filter] + prev[1] * kXaFilterK1[filter] + 32) >> 6;
                s = std::clamp(s, -32768, 32767);
                prev[1] = prev[0];
                prev[0] = s;
                xa_ring_[ch].push_back(s);
                if (!stereo) xa_ring_[1].push_back(s);
            }
        }
    }
}

bool Cdrom::pop_audio(int16_t& out_l, int16_t& out_r) {
    int32_t l = 0, r = 0;
    bool any = false;
    if (!audio_.empty()) {
        l = audio_.front().first;
        r = audio_.front().second;
        audio_.pop_front();
        any = true;
    }
    if (xa_phase_ != 0) {
        // 25-tap resampler to 44.1 kHz (see hw_tables.h)
        auto& hist = xa_hist_;
        int& hpos = xa_hist_pos_[0];
        int& phase = xa_res_phase_;
        int32_t s[2];
        for (int ch = 0; ch < 2; ch++) {
            const int16_t* imp = tables::kXaResampleImpulse[phase];
            int32_t acc = 0;
            for (int k = 0; k < 25; k++) acc += imp[k] * hist[ch][(hpos + 32 - 25 + k) & 31];
            s[ch] = std::clamp(acc >> 15, -32768, 32767);
        }
        phase += xa_phase_;
        while (phase >= 7) {
            phase -= 7;
            for (int ch = 0; ch < 2; ch++) {
                int16_t v = 0;
                if (!xa_ring_[ch].empty()) {
                    v = (int16_t)xa_ring_[ch].front();
                    xa_ring_[ch].pop_front();
                }
                hist[ch][hpos] = v;
            }
            hpos = (hpos + 1) & 31;
        }
        if (!adpcm_muted_) {
            l += s[0];
            r += s[1];
        }
        any = any || !xa_ring_[0].empty();
    }
    if (muted_) l = r = 0;
    const int32_t ol = ((l * vol_ll_) >> 7) + ((r * vol_rl_) >> 7);
    const int32_t orr = ((l * vol_lr_) >> 7) + ((r * vol_rr_) >> 7);
    out_l = (int16_t)std::clamp(ol, -32768, 32767);
    out_r = (int16_t)std::clamp(orr, -32768, 32767);
    return any;
}

}  // namespace psx
