#include "bios/hle_bios.h"
#include "bios/bios_cache_lines.h"
#include "bios/bios_timing.h"

#include <cstdio>
#include <algorithm>
#include <cstring>

#include "core/log.h"
#include "psx/machine.h"
#include "recomp/generated_api.h"

namespace psx {

namespace {

// Kernel RAM layout used by the HLE kernel (physical addresses).
constexpr uint32_t kA0Table = 0x0200;
constexpr uint32_t kC0Table = 0x0674;
constexpr uint32_t kB0Table = 0x0874;
constexpr uint32_t kExcHandlerArea = 0x0C80;   // C0 entry 6 points here (patched by libgte)
constexpr uint32_t kPcb = 0x0E00;
constexpr uint32_t kTcb = 0x0E10;
constexpr uint32_t kExceptionStack = 0x8000F000;
// Fake ROM addresses stored in the vector tables: 0xBFC10000 + table*0x1000 + fn*4
constexpr uint32_t kFakeVectorBase = 0x1FC10000;
constexpr uint32_t kReturnMagic = 0xBFC0FF00;
// rand() seed: same kernel RAM location and post-boot value as the PAL BIOS
constexpr uint32_t kRandSeed = 0xA0009010;
constexpr uint32_t kRandSeedBoot = 0x00002021;

constexpr uint32_t EV_STATUS_FREE = 0x0000, EV_DISABLED = 0x1000, EV_ENABLED = 0x2000, EV_READY = 0x4000;
constexpr uint32_t EV_MODE_INTR = 0x1000, EV_MODE_NOINTR = 0x2000;

}  // namespace

HleBios::HleBios(Machine& m) : m_(m) {}

void HleBios::reset() {
    uint8_t* ram = m_.ram.data();
    auto w32 = [&](uint32_t a, uint32_t v) { std::memcpy(ram + (a & 0x1FFFFF), &v, 4); };
    std::memset(ram, 0, 0x10000);
    for (uint32_t i = 0; i < 0xC0; i++) w32(kA0Table + i * 4, 0xA0000000u | (kFakeVectorBase + 0x0000 + i * 4));
    for (uint32_t i = 0; i < 0x60; i++) w32(kB0Table + i * 4, 0xA0000000u | (kFakeVectorBase + 0x1000 + i * 4));
    for (uint32_t i = 0; i < 0x20; i++) w32(kC0Table + i * 4, 0xA0000000u | (kFakeVectorBase + 0x2000 + i * 4));
    w32(kC0Table + 6 * 4, 0x80000000u | kExcHandlerArea);   // ExceptionHandler entry
    // table of tables at 0x100
    w32(0x108, 0x80000000u | kPcb);
    w32(0x10C, 4);
    w32(kPcb, 0x80000000u | kTcb);
    w32(0x110, 0x80000000u | kTcb);
    w32(0x114, 0xC0);
    w32(kRandSeed, kRandSeedBoot);
    for (auto& e : events_) e = Event{};
    custom_exit_ = 0;
    for (auto& ch : irq_chains_) ch.clear();
    clear_pad_ = true;
    clear_rcnt_ = {true, true, true, true};
    pad_started_ = false;
    in_exception_ = false;
}

bool HleBios::is_bios_address(uint32_t addr) const {
    const uint32_t p = addr & 0x1FFFFFFFu;
    return p == 0xA0 || p == 0xB0 || p == 0xC0 || (p >= kFakeVectorBase && p < kFakeVectorBase + 0x3000);
}

void HleBios::call_vector(Cpu& c, uint32_t vector) {
    const uint32_t p = vector & 0x1FFFFFFFu;
    uint32_t table, fn;
    if (p == 0xA0 || p == 0xB0 || p == 0xC0) {
        table = p;
        fn = c.r[9] & 0xFF;
    } else {
        const uint32_t off = p - kFakeVectorBase;
        table = 0xA0 + (off >> 12) * 0x10;
        fn = (off & 0xFFF) >> 2;
    }
    // time the real kernel needs (charged first: some calls do not return)
    c.cycles += bios_timing::call_cost(table, fn, c.r[4], c.r[5], c.r[6]);
    if (const auto* ls = bios_cache::find((table << 8) | fn)) c.icache_occupy(ls->lines, ls->count);
    if (table == 0xA0) return a0(c, fn);
    if (table == 0xB0) return b0(c, fn);
    return c0(c, fn);
}

void HleBios::guest_putchar(char ch) {
    if (ch == '\n' || ch == '\r') {
        if (!tty_line_.empty()) LOG_INFO("guest", "%s", tty_line_.c_str());
        tty_line_.clear();
        return;
    }
    tty_line_ += ch;
    if (tty_line_.size() > 200) guest_putchar('\n');
}

void HleBios::unimplemented(char table, uint32_t fn) {
    const uint32_t key = ((uint32_t)table << 16) | fn;
    if (warned_.insert(key).second) LOG_WARN("bios", "unimplemented BIOS function %c0:%02X", table, fn);
}

uint32_t HleBios::guest_arg(Cpu& c, int index) const {
    if (index < 4) return c.r[4 + index];
    return ld32(c, c.r[29] + 16 + (uint32_t)(index - 4) * 4);
}

std::string HleBios::guest_string(uint32_t addr, size_t max) const {
    std::string s;
    for (size_t i = 0; i < max; i++) {
        const char ch = (char)m_.ram[(addr + i) & 0x1FFFFF];
        if (!ch) break;
        s += ch;
    }
    return s;
}

std::string HleBios::format_printf(Cpu& c, uint32_t fmt_addr, int first_arg) {
    const std::string fmt = guest_string(fmt_addr);
    std::string out;
    int arg = first_arg;
    for (size_t i = 0; i < fmt.size(); i++) {
        if (fmt[i] != '%') {
            out += fmt[i];
            continue;
        }
        std::string spec = "%";
        i++;
        while (i < fmt.size() && std::strchr("-+ #0123456789.lh", fmt[i])) {
            if (fmt[i] != 'l' && fmt[i] != 'h') spec += fmt[i];
            i++;
        }
        if (i >= fmt.size()) break;
        const char conv = fmt[i];
        char buf[256];
        if (conv == '%') {
            out += '%';
            continue;
        }
        const uint32_t v = guest_arg(c, arg++);
        if (conv == 's') {
            spec += 's';
            std::snprintf(buf, sizeof buf, spec.c_str(), guest_string(v).c_str());
        } else if (conv == 'c') {
            spec += 'c';
            std::snprintf(buf, sizeof buf, spec.c_str(), (int)(v & 0xFF));
        } else if (conv == 'd' || conv == 'i') {
            spec += 'd';
            std::snprintf(buf, sizeof buf, spec.c_str(), (int)v);
        } else if (conv == 'p') {
            std::snprintf(buf, sizeof buf, "%08X", v);
        } else {
            spec += conv;
            std::snprintf(buf, sizeof buf, spec.c_str(), v);
        }
        out += buf;
    }
    return out;
}

// ---------------------------------------------------------------- A0
void HleBios::a0(Cpu& c, uint32_t fn) {
    uint32_t& v0 = c.r[2];
    const uint32_t a0r = c.r[4], a1r = c.r[5], a2r = c.r[6];
    if (trace) LOG_DEBUG("bios", "A0:%02X(%08X, %08X, %08X) ra=%08X", fn, a0r, a1r, a2r, c.r[31]);
    switch (fn) {
        case 0x0A: {   // todigit
            const int ch = (int)(a0r & 0xFF);
            if (ch >= '0' && ch <= '9') v0 = (uint32_t)(ch - '0');
            else if (ch >= 'a' && ch <= 'z') v0 = (uint32_t)(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'Z') v0 = (uint32_t)(ch - 'A' + 10);
            else v0 = 9999999;
            break;
        }
        case 0x13: {   // setjmp
            st32(c, a0r + 0, c.r[31]);
            st32(c, a0r + 4, c.r[29]);
            st32(c, a0r + 8, c.r[30]);
            for (int i = 0; i < 8; i++) st32(c, a0r + 12 + i * 4, c.r[16 + i]);
            st32(c, a0r + 44, c.r[28]);
            v0 = 0;
            break;
        }
        case 0x14:   // longjmp
            throw GuestLongJmp{a0r, a1r ? a1r : 1};
        case 0x15: {   // strcat
            uint32_t d = a0r;
            while (ld8(c, d)) d++;
            uint32_t s = a1r;
            uint8_t ch;
            do { ch = (uint8_t)ld8(c, s++); st8(c, d++, ch); } while (ch);
            v0 = a0r;
            break;
        }
        case 0x16: {   // strncat
            uint32_t d = a0r;
            while (ld8(c, d)) d++;
            uint32_t s = a1r;
            for (uint32_t i = 0; i < a2r; i++) {
                const uint8_t ch = (uint8_t)ld8(c, s++);
                if (!ch) break;
                st8(c, d++, ch);
            }
            st8(c, d, 0);
            v0 = a0r;
            break;
        }
        case 0x17: case 0x18: {   // strcmp / strncmp
            const uint32_t n = fn == 0x18 ? a2r : 0xFFFFFFFFu;
            int r = 0;
            for (uint32_t i = 0; i < n; i++) {
                const int x = (int)ld8(c, a0r + i), y = (int)ld8(c, a1r + i);
                if (x != y) { r = x - y; break; }
                if (!x) break;
            }
            v0 = (uint32_t)r;
            break;
        }
        case 0x19: {   // strcpy
            uint32_t i = 0;
            uint8_t ch;
            do { ch = (uint8_t)ld8(c, a1r + i); st8(c, a0r + i, ch); i++; } while (ch);
            v0 = a0r;
            break;
        }
        case 0x1A: {   // strncpy
            bool end = false;
            for (uint32_t i = 0; i < a2r; i++) {
                uint8_t ch = end ? 0 : (uint8_t)ld8(c, a1r + i);
                if (!ch) end = true;
                st8(c, a0r + i, ch);
            }
            v0 = a0r;
            break;
        }
        case 0x1B: {   // strlen
            uint32_t n = 0;
            while (ld8(c, a0r + n)) n++;
            v0 = n;
            break;
        }
        case 0x25: v0 = (a0r >= 'a' && a0r <= 'z') ? a0r - 32 : a0r; break;   // toupper
        case 0x26: v0 = (a0r >= 'A' && a0r <= 'Z') ? a0r + 32 : a0r; break;   // tolower
        case 0x27:   // bcopy(src, dst, len)
            for (uint32_t i = 0; i < a2r; i++) st8(c, a1r + i, ld8(c, a0r + i));
            break;
        case 0x28:   // bzero
            for (uint32_t i = 0; i < a1r; i++) st8(c, a0r + i, 0);
            break;
        case 0x2A:   // memcpy
            for (uint32_t i = 0; i < a2r; i++) st8(c, a0r + i, ld8(c, a1r + i));
            v0 = a0r;
            break;
        case 0x2B:   // memset
            for (uint32_t i = 0; i < a2r; i++) st8(c, a0r + i, a1r);
            v0 = a0r;
            break;
        case 0x2C:   // memmove
            if (a0r < a1r) for (uint32_t i = 0; i < a2r; i++) st8(c, a0r + i, ld8(c, a1r + i));
            else for (uint32_t i = a2r; i-- > 0;) st8(c, a0r + i, ld8(c, a1r + i));
            v0 = a0r;
            break;
        case 0x2D: {   // memcmp
            int r = 0;
            for (uint32_t i = 0; i < a2r; i++) {
                const int x = (int)ld8(c, a0r + i), y = (int)ld8(c, a1r + i);
                if (x != y) { r = x - y; break; }
            }
            v0 = (uint32_t)r;
            break;
        }
        case 0x2F: {   // rand: the kernel's LCG, seed kept in kernel RAM like the real BIOS
            const uint32_t seed = ld32(c, kRandSeed) * 0x41C64E6Du + 0x3039u;
            LOG_DEBUG("bios", "rand() frame %llu ra=%08X", (unsigned long long)m_.vblank_count, c.r[31]);
            st32(c, kRandSeed, seed);
            v0 = (seed >> 16) & 0x7FFF;
            break;
        }
        case 0x30: st32(c, kRandSeed, a0r); break;   // srand
        case 0x33: v0 = malloc(a0r); break;
        case 0x34: free(a0r); break;
        case 0x37: {   // calloc
            const uint32_t n = a0r * a1r;
            v0 = malloc(n);
            if (v0) for (uint32_t i = 0; i < n; i++) st8(c, v0 + i, 0);
            break;
        }
        case 0x38: {   // realloc
            if (!a0r) { v0 = malloc(a1r); break; }
            const uint32_t nb = malloc(a1r);
            if (nb) {
                const uint32_t old = ld32(c, a0r - 4) & ~3u;
                for (uint32_t i = 0; i < std::min(old, a1r); i++) st8(c, nb + i, ld8(c, a0r + i));
                free(a0r);
            }
            v0 = nb;
            break;
        }
        case 0x39: init_heap(a0r, a1r); break;
        case 0x3F: {   // printf
            const std::string s = format_printf(c, a0r, 1);
            for (char ch : s) guest_putchar(ch);
            v0 = (uint32_t)s.size();
            break;
        }
        case 0x3E: LOG_INFO("guest", "%s", guest_string(a0r).c_str()); break;   // puts
        case 0x3C: guest_putchar((char)a0r); break;   // putchar
        case 0x43: exec(c, a0r, a1r, a2r); break;
        case 0x44: c.icache_flush(); break;   // FlushCache
        case 0x49: m_.gpu.write_gp0(a0r); v0 = 1; break;   // GPU_cw
        case 0x4A: break;   // GPU_cwp
        case 0x4D: v0 = m_.gpu.read_status(); break;
        case 0x54: case 0x71: case 0x56: case 0x72: v0 = 1; break;   // CdInit / _96_init / _96_remove
        case 0x9F: break;   // SetMemSize
        default: unimplemented('A', fn); v0 = 0; break;
    }
}

// ---------------------------------------------------------------- B0
void HleBios::b0(Cpu& c, uint32_t fn) {
    uint32_t& v0 = c.r[2];
    const uint32_t a0r = c.r[4], a1r = c.r[5], a2r = c.r[6], a3r = c.r[7];
    if (trace) LOG_DEBUG("bios", "B0:%02X(%08X, %08X, %08X, %08X) ra=%08X", fn, a0r, a1r, a2r, a3r, c.r[31]);
    switch (fn) {
        case 0x07: deliver_event(c, a0r, a1r); v0 = 1; break;
        case 0x08: v0 = open_event(a0r, a1r, a2r, a3r); break;
        case 0x09: if (Event* e = event(a0r)) { e->status = EV_STATUS_FREE; v0 = 1; } else v0 = 0; break;
        case 0x0A: {   // WaitEvent
            Event* e = event(a0r);
            v0 = 0;
            if (!e || e->status == EV_DISABLED || e->status == EV_STATUS_FREE) break;
            int guard = 0;
            while (e->status != EV_READY && guard++ < 200000) {
                c.cycles += 256;
                c.service_events();
            }
            if (e->status == EV_READY) { e->status = EV_ENABLED; v0 = 1; }
            break;
        }
        case 0x0B: {   // TestEvent
            Event* e = event(a0r);
            v0 = 0;
            if (e && e->status == EV_READY) { e->status = EV_ENABLED; v0 = 1; }
            break;
        }
        case 0x0C: if (Event* e = event(a0r)) { if (e->status != EV_STATUS_FREE) e->status = EV_ENABLED; v0 = 1; } else v0 = 0; break;
        case 0x0D: if (Event* e = event(a0r)) { if (e->status != EV_STATUS_FREE) e->status = EV_DISABLED; v0 = 1; } else v0 = 0; break;
        case 0x12:   // InitPAD(buf1, siz1, buf2, siz2)
            pad_buf_[0] = a0r; pad_size_[0] = a1r;
            pad_buf_[1] = a2r; pad_size_[1] = a3r;
            v0 = 2;
            break;
        case 0x13: pad_started_ = true; v0 = 1; break;   // StartPAD
        case 0x14: pad_started_ = false; break;          // StopPAD
        case 0x15:   // OutdatedPadInitAndStart(type, dest, ...)
            outdated_pad_dest_ = a1r;
            pad_started_ = true;
            v0 = 2;
            break;
        case 0x16:   // OutdatedPadGetButtons
            v0 = outdated_pad_dest_ ? ld32(c, outdated_pad_dest_) : 0xFFFFFFFFu;
            break;
        case 0x17:   // ReturnFromException
            if (in_exception_) throw ExceptionReturn{};
            LOG_WARN("bios", "ReturnFromException outside of an exception");
            break;
        case 0x18: custom_exit_ = 0; break;      // SetDefaultExitFromException
        case 0x19: custom_exit_ = a0r; break;    // SetCustomExitFromException (HookEntryInt)
        case 0x20: {   // UnDeliverEvent
            for (auto& e : events_)
                if (e.status == EV_READY && e.cls == a0r && e.spec == a1r && e.mode == EV_MODE_NOINTR) e.status = EV_ENABLED;
            break;
        }
        case 0x35: {   // FileWrite(fd, src, len): stdout only
            if (a0r == 1)
                for (uint32_t i = 0; i < a2r; i++) guest_putchar((char)ld8(c, a1r + i));
            v0 = a2r;
            break;
        }
        case 0x3D: guest_putchar((char)a0r); v0 = 1; break;   // std_out_putchar
        case 0x3F: LOG_INFO("guest", "%s", guest_string(a0r).c_str()); break;   // std_out_puts
        case 0x56: v0 = 0x80000000u | kC0Table; break;   // GetC0Table
        case 0x57: v0 = 0x80000000u | kB0Table; break;   // GetB0Table
        case 0x5B: v0 = clear_pad_; clear_pad_ = a0r != 0; break;   // ChangeClearPad
        default: unimplemented('B', fn); v0 = 0; break;
    }
}

// ---------------------------------------------------------------- C0
void HleBios::c0(Cpu& c, uint32_t fn) {
    uint32_t& v0 = c.r[2];
    const uint32_t a0r = c.r[4], a1r = c.r[5];
    if (trace) LOG_DEBUG("bios", "C0:%02X(%08X, %08X) ra=%08X", fn, a0r, a1r, c.r[31]);
    switch (fn) {
        case 0x02: {   // SysEnqIntRP(priority, struct)
            auto& ch = irq_chains_[a0r & 3];
            ch.insert(ch.begin(), a1r);
            v0 = 0;
            break;
        }
        case 0x03: {   // SysDeqIntRP
            auto& ch = irq_chains_[a0r & 3];
            for (auto it = ch.begin(); it != ch.end(); ++it)
                if (*it == a1r) { ch.erase(it); break; }
            v0 = 0;
            break;
        }
        case 0x0A: {   // ChangeClearRCnt(t, flag)
            const uint32_t t = a0r & 3;
            v0 = clear_rcnt_[t];
            clear_rcnt_[t] = a1r != 0;
            break;
        }
        default: unimplemented('C', fn); v0 = 0; break;
    }
}

// ---------------------------------------------------------------- syscalls
void HleBios::syscall(Cpu& c) {
    c.cycles += bios_timing::kSyscall;
    if (const auto* ls = bios_cache::find(0x80)) c.icache_occupy(ls->lines, ls->count);
    switch (c.r[4]) {
        case 0: break;   // NoFunction
        case 1:          // EnterCriticalSection
            c.r[2] = ((c.sr & (SR_IEC | SR_IM2)) == (SR_IEC | SR_IM2)) ? 1 : 0;
            c.sr &= ~(SR_IEC | SR_IM2);
            break;
        case 2:          // ExitCriticalSection
            c.sr |= SR_IEC | SR_IM2;
            c.request_service();
            break;
        case 3: c.r[2] = 0; break;   // ChangeThreadSubFunction
        default:
            deliver_event(c, 0xF0000010, 0x4000);
            break;
    }
}

void HleBios::break_instruction(Cpu& c, uint32_t pc, uint32_t code) {
    (void)c;
    const uint32_t key = 0xBB000000u | (pc & 0xFFFFFF);
    if (warned_.insert(key).second) LOG_WARN("bios", "break %u at %08X (ignored)", code, pc);
}

// ---------------------------------------------------------------- events
HleBios::Event* HleBios::event(uint32_t id) {
    if ((id & 0xFFFF0000u) != 0xF1000000u) return nullptr;
    const uint32_t i = id & 0xFFFF;
    return i < events_.size() ? &events_[i] : nullptr;
}

uint32_t HleBios::open_event(uint32_t cls, uint32_t spec, uint32_t mode, uint32_t handler) {
    for (uint32_t i = 0; i < events_.size(); i++) {
        if (events_[i].status == EV_STATUS_FREE) {
            events_[i] = Event{cls, spec, mode, EV_DISABLED, handler};
            LOG_DEBUG("bios", "OpenEvent(%08X, %04X, %04X, %08X) -> %u", cls, spec, mode, handler, i);
            return 0xF1000000u | i;
        }
    }
    return 0xFFFFFFFFu;
}

void HleBios::deliver_event(Cpu& c, uint32_t cls, uint32_t spec) {
    for (auto& e : events_) {
        if (e.status != EV_ENABLED || e.cls != cls || e.spec != spec) continue;
        if (e.mode == EV_MODE_INTR) {
            if (e.handler) call_guest(c, e.handler);
        } else if (e.mode == EV_MODE_NOINTR) {
            e.status = EV_READY;
        }
    }
}

// ---------------------------------------------------------------- heap
// Behaviour-exact reimplementation of the kernel's memory allocator (A0:33
// malloc, A0:34 free, A0:39 InitHeap): a first-fit list with a roving
// pointer, a free bit in each block header, splitting, coalescing during the
// scan and an "sbrk" extension. Its variables live at the same kernel RAM
// addresses as in the PAL BIOS, so heap layouts match the original machine.
namespace {
constexpr uint32_t kHeapBrk = 0xA0009000, kHeapSize = 0xA0009004, kHeapEnd = 0xA0009008, kHeapInit = 0xA000900C;
constexpr uint32_t kHeapList = 0xA000B060, kHeapRover = 0xA000B064;
constexpr uint32_t kHeapEndMarker = 0xFFFFFFFEu;
}  // namespace

void HleBios::init_heap(uint32_t addr, uint32_t size) {
    Cpu& c = m_.cpu;
    st32(c, kHeapBrk, addr);
    st32(c, kHeapEnd, addr + (size & ~3u) + 4);
    st32(c, addr, 0);
    st32(c, kHeapSize, size);
    st32(c, kHeapInit, 0);
}

// Extends the heap by max(heap size, n) bytes (or min if that does not fit);
// returns 0 on success, -1 if the heap is exhausted.
int32_t HleBios::heap_sbrk(uint32_t n) {
    Cpu& c = m_.cpu;
    const uint32_t brk = ld32(c, kHeapBrk), end = ld32(c, kHeapEnd);
    uint32_t grow;
    if (n == 0) {
        if (!(brk < end)) return -1;
        grow = 0;
    } else {
        const uint32_t hs = ld32(c, kHeapSize);
        const uint32_t big = hs < n ? n : hs, small = hs < n ? hs : n;
        const uint32_t avail = (uint32_t)(((int32_t)(end - brk) >> 2) << 2) - 4;
        if (big <= avail) grow = big;
        else if (small <= avail) grow = small;
        else return -1;
    }
    st32(c, brk + (grow & ~3u), kHeapEndMarker);   // new end marker
    st32(c, brk - 4, grow | 1);                       // old end marker becomes a free block
    st32(c, kHeapBrk, brk + ((grow + 4) & ~3u));
    return 0;
}

uint32_t HleBios::malloc(uint32_t size) {
    Cpu& c = m_.cpu;
    const uint32_t want = (size + 3) & ~3u;
    int retries = 2;
    if (ld32(c, kHeapInit) == 0) {
        const uint32_t start = ld32(c, kHeapBrk);
        if (!(start < ld32(c, kHeapEnd))) return 0;
        st32(c, start, kHeapEndMarker);
        st32(c, kHeapRover, start);
        st32(c, kHeapBrk, start + 4);
        if (heap_sbrk(want) != 0) return 0;
        st32(c, kHeapList, ld32(c, kHeapRover));
        st32(c, kHeapInit, 1);
    }
    for (int guard = 0; guard < 1000000; guard++) {
        const uint32_t rover = ld32(c, kHeapRover);
        const uint32_t hdr = ld32(c, rover);
        if (hdr & 1) {   // free block
            if ((want | 1) == hdr) {
                st32(c, rover, hdr & ~1u);
                return rover + 4;
            }
            if ((want | 1) < hdr) {   // split
                st32(c, rover + want + 4, hdr - want - 4);
                st32(c, rover, want);
                return rover + 4;
            }
            // too small: merge with a following free block or move on
            const uint32_t next_addr = rover + (hdr & ~3u) + 4;
            const uint32_t next = ld32(c, next_addr);
            if (next == kHeapEndMarker) {
                if (--retries > 0) st32(c, kHeapRover, ld32(c, kHeapList));
                else if (heap_sbrk(want) != 0) return 0;
            } else if (next & 1) {
                st32(c, rover, hdr + (next & ~1u) + 4);
            } else {
                st32(c, kHeapRover, next_addr);
            }
        } else if (hdr == kHeapEndMarker) {
            if (--retries > 0) st32(c, kHeapRover, ld32(c, kHeapList));
            else if (heap_sbrk(want) != 0) return 0xFFFFFFFFu;   // as the BIOS does
        } else {
            st32(c, kHeapRover, rover + (hdr & ~3u) + 4);
        }
    }
    LOG_WARN("bios", "malloc(%u): heap corrupted", size);
    return 0;
}

void HleBios::free(uint32_t addr) {
    Cpu& c = m_.cpu;
    st32(c, addr - 4, ld32(c, addr - 4) | 1u);
}

// ---------------------------------------------------------------- Exec
void HleBios::exec(Cpu& c, uint32_t header, uint32_t argc, uint32_t argv) {
    const uint32_t pc0 = ld32(c, header + 0x00), gp0 = ld32(c, header + 0x04);
    const uint32_t t_addr = ld32(c, header + 0x08), t_size = ld32(c, header + 0x0C);
    const uint32_t b_addr = ld32(c, header + 0x18), b_size = ld32(c, header + 0x1C);
    const uint32_t s_addr = ld32(c, header + 0x20), s_size = ld32(c, header + 0x24);
    exec_count_++;
    c.icache_flush();
    char buf[128];
    std::snprintf(buf, sizeof buf, "pc0=%08X text=%08X+%X", pc0, t_addr, t_size);
    last_exec_ = buf;
    LOG_INFO("bios", "Exec %s bss=%08X+%X stack=%08X+%X", buf, b_addr, b_size, s_addr, s_size);
    for (uint32_t i = 0; i < b_size; i += 4) st32(c, b_addr + i, 0);
    // save registers in the header like the kernel does
    st32(c, header + 0x28, c.r[29]);
    st32(c, header + 0x2C, c.r[30]);
    st32(c, header + 0x30, c.r[28]);
    st32(c, header + 0x34, c.r[31]);
    st32(c, header + 0x38, c.r[16]);
    const uint32_t saved_ra = c.r[31];
    if (s_addr) c.r[29] = c.r[30] = s_addr + s_size;
    c.r[28] = gp0;
    c.r[4] = argc;
    c.r[5] = argv;
    c.r[31] = kReturnMagic;
    dispatch_call(c, pc0);
    c.r[29] = ld32(c, header + 0x28);
    c.r[30] = ld32(c, header + 0x2C);
    c.r[28] = ld32(c, header + 0x30);
    c.r[31] = saved_ra;
    c.r[16] = ld32(c, header + 0x38);
    c.r[2] = 1;
}

// ---------------------------------------------------------------- interrupts
void HleBios::call_guest(Cpu& c, uint32_t addr, uint32_t a0r, uint32_t a1r) {
    const uint32_t saved_ra = c.r[31];
    c.r[4] = a0r;
    c.r[5] = a1r;
    c.r[31] = kReturnMagic;
    dispatch_call(c, addr);
    c.r[31] = saved_ra;
}

void HleBios::run_irq_chains(Cpu& c) {
    InterruptController& ic = m_.irq;
    auto run_guest_chain = [&](int prio) {
        // copy: handlers may modify the chain
        const auto chain = irq_chains_[prio];
        for (uint32_t s : chain) {
            const uint32_t first = ld32(c, s + 8), second = ld32(c, s + 4);
            if (!first) continue;
            call_guest(c, first);
            const uint32_t r = c.r[2];
            if (r && second) call_guest(c, second, r);
        }
    };
    run_guest_chain(0);
    // priority 1: root counters and vblank (kernel's timer handlers)
    {
        static const uint32_t bits[4] = {irq::TMR0, irq::TMR1, irq::TMR2, irq::VBLANK};
        for (int n = 0; n < 4; n++) {
            if ((ic.stat() & ic.mask() & bits[n]) == 0) continue;
            deliver_event(c, 0xF2000000u + (uint32_t)n, 0x0002);
            if (clear_rcnt_[n]) ic.write_stat(~bits[n]);
        }
    }
    run_guest_chain(1);
    // priority 2: pads (buffers are updated at vblank time); acknowledge
    if (pad_started_ && clear_pad_ && (ic.stat() & ic.mask() & irq::VBLANK)) ic.write_stat(~irq::VBLANK);
    run_guest_chain(2);
    run_guest_chain(3);
}

void HleBios::take_interrupt(Cpu& c) {
    if (in_exception_) return;
    in_exception_ = true;
    LOG_TRACE("irq", "@%lld take interrupt stat=%03X mask=%03X", (long long)c.cycles, m_.irq.stat(), m_.irq.mask());
    c.cycles += bios_timing::interrupt_cost(m_.irq.stat() & m_.irq.mask());
    for (uint32_t bit = 1; bit < 0x800; bit <<= 1)
        if (m_.irq.stat() & m_.irq.mask() & bit)
            if (const auto* ls = bios_cache::find((bit << 16) | 0x80)) c.icache_occupy(ls->lines, ls->count);
    uint32_t saved_r[32];
    std::memcpy(saved_r, c.r, sizeof saved_r);
    const uint32_t saved_hi = c.hi, saved_lo = c.lo, saved_sr = c.sr, saved_pc = c.pc;
    // exception entry: push the interrupt-enable/kernel-mode stack
    c.epc = c.pc;
    c.cause = (c.cause & ~0x7Cu);
    c.sr = (c.sr & ~0x3Fu) | ((c.sr << 2) & 0x3Cu);
    c.r[29] = kExceptionStack;
    try {
        run_irq_chains(c);
        if (custom_exit_) {
            // longjmp into the custom exit buffer (Psy-Q interrupt dispatcher)
            const uint32_t b = custom_exit_;
            const uint32_t ra = ld32(c, b + 0);
            c.r[29] = ld32(c, b + 4);
            c.r[30] = ld32(c, b + 8);
            for (int i = 0; i < 8; i++) c.r[16 + i] = ld32(c, b + 12 + (uint32_t)i * 4);
            c.r[28] = ld32(c, b + 44);
            c.r[2] = 1;
            c.r[31] = kReturnMagic;
            dispatch_call(c, ra);
        }
    } catch (const ExceptionReturn&) {
    }
    std::memcpy(c.r, saved_r, sizeof saved_r);
    c.hi = saved_hi;
    c.lo = saved_lo;
    c.sr = saved_sr;
    c.pc = saved_pc;
    in_exception_ = false;
    c.next_event = m_.scheduler.next();
    if (m_.irq.pending()) c.request_service();
}

void HleBios::write_pad_buffers() {
    Cpu& c = m_.cpu;
    for (int p = 0; p < 2; p++) {
        if (!pad_buf_[p]) continue;
        const uint32_t b = pad_buf_[p];
        if (pads_[p].connected) {
            const uint16_t inv = (uint16_t)~pads_[p].buttons;
            st8(c, b + 0, 0x00);
            st8(c, b + 1, 0x41);
            st8(c, b + 2, inv & 0xFF);
            st8(c, b + 3, inv >> 8);
        } else {
            st8(c, b + 0, 0xFF);
            st8(c, b + 1, 0xFF);
            st8(c, b + 2, 0xFF);
            st8(c, b + 3, 0xFF);
        }
    }
    if (outdated_pad_dest_) {
        const uint32_t v = ((uint32_t)(uint16_t)~pads_[1].buttons << 16) | (uint16_t)~pads_[0].buttons;
        st32(c, outdated_pad_dest_, ~v);
    }
}

void HleBios::on_vblank() {
    if (pad_started_) write_pad_buffers();
}

}  // namespace psx
