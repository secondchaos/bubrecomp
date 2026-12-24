#include "recomp/code_registry.h"

#include <cstdio>
#include <cstdlib>

#include <algorithm>
#include <cstring>

#include "core/log.h"
#include "psx/machine.h"
#include "psx/timing.h"
#include "recomp/generated_api.h"

namespace psx {

const FunctionEntry* Module::find(uint32_t addr) const {
    const FunctionEntry* b = functions;
    const FunctionEntry* e = functions + function_count;
    const FunctionEntry* it = std::lower_bound(b, e, addr, [](const FunctionEntry& f, uint32_t a) { return f.addr < a; });
    if (it != e && it->addr == addr) return it;
    return nullptr;
}

void CodeRegistry::add(const Module& m) {
    modules_.push_back(&m);
    LOG_INFO("recomp", "registered module %s (%s, %zu functions)", m.id, m.file, m.function_count);
}

const Module* CodeRegistry::module_by_id(const std::string& id) const {
    for (const Module* m : modules_)
        if (id == m->id) return m;
    return nullptr;
}

const char* CodeRegistry::name_of(uint32_t addr) const {
    const uint32_t a = (addr & 0x1FFFFFFFu) | 0x80000000u;
    if (active_) {
        if (const FunctionEntry* e = active_->find(a)) return e->name;
    }
    for (const Module* m : modules_)
        if (const FunctionEntry* e = m->find(a)) return e->name;
    return "?";
}

bool CodeRegistry::matches(Cpu& c, const FunctionEntry& e) const {
    uint32_t h = 0x811C9DC5u;
    for (uint32_t k = 0; k < e.sig_words; k++) {
        uint32_t w;
        std::memcpy(&w, c.ram + ((e.addr + k * 4) & kRamMask), 4);
        for (int b = 0; b < 4; b++) h = (h ^ ((w >> (8 * b)) & 0xFF)) * 0x01000193u;
    }
    return h == e.sig;
}

GuestFunction CodeRegistry::resolve(Cpu& c, uint32_t addr) {
    const uint32_t a = (addr & 0x1FFFFFFFu) | 0x80000000u;
    if ((a & 0x1FFFFFFFu) >= 0x00200000u * 4) return nullptr;
    uint32_t word;
    std::memcpy(&word, c.ram + (a & kRamMask), 4);
    // fast path: the active program (or a resident one) owns the address
    if (active_ && active_->contains(a)) {
        if (const FunctionEntry* e = active_->find(a); e && e->first_word == word && matches(c, *e)) return e->fn;
    }
    for (const Module* m : modules_) {
        if (!m->contains(a)) continue;
        const FunctionEntry* e = m->find(a);
        if (!e || e->first_word != word || !matches(c, *e)) continue;
        if (m != active_ && m->text_addr >= 0x80018000u) {
            LOG_INFO("recomp", "switching to program %s (entered at %08X)", m->id, a);
            active_ = m;
        }
        return e->fn;
    }
    return nullptr;
}

void CodeRegistry::note_interpreted(uint32_t addr) {
    interpreted_calls_++;
    if (interpreted_[addr]++ == 0) LOG_WARN("recomp", "no native code for %08X - using interpreter", addr);
}

void dispatch_call(Cpu& c, uint32_t target) {
    Machine& m = *c.m;
    if (m.bios.is_bios_address(target)) {
        m.bios.call_vector(c, target);
        return;
    }
    if (GuestFunction fn = m.code.resolve(c, target)) {
        fn(c);
        return;
    }
    if (target == 0) {
        LOG_ERROR("recomp", "call to address 0 (ra=%08X)", c.r[31]);
        return;
    }
    m.code.note_interpreted(target);
    interpret(c, target);
}

// ---------------------------------------------------------------- interpreter
namespace {

inline int32_t sx(uint32_t v) { return (int32_t)v; }

struct Step {
    bool cti = false;      // control transfer instruction (has a delay slot)
    bool taken = false;
    bool call = false;     // writes a return address
    bool reg_jump = false; // jr / jalr
    uint32_t target = 0;
};

// Executes the instruction at `pc` (except for the control transfer itself).
Step step(Cpu& c, uint32_t pc) {
    const uint32_t w = ld32(c, pc);
    c.pc = pc;
    c.cycles += 1 + c.icache_fetch(pc, 1);
    const uint32_t op = w >> 26, rs = (w >> 21) & 31, rt = (w >> 16) & 31, rd = (w >> 11) & 31;
    const uint32_t sa = (w >> 6) & 31, fn = w & 63;
    const uint32_t imm = w & 0xFFFF;
    const uint32_t simm = (uint32_t)(int32_t)(int16_t)imm;
    uint32_t* r = c.r;
    Step s;
    if (op >= 0x20 && op <= 0x26) c.cycles += kLoadPenalty;
    auto wr = [&](uint32_t reg, uint32_t v) { if (reg) r[reg] = v; };
    auto branch = [&](bool cond) {
        s.cti = true;
        s.taken = cond;
        s.target = pc + 4 + (simm << 2);
    };
    switch (op) {
        case 0x00:
            switch (fn) {
                case 0x00: wr(rd, r[rt] << sa); break;
                case 0x02: wr(rd, r[rt] >> sa); break;
                case 0x03: wr(rd, (uint32_t)(sx(r[rt]) >> sa)); break;
                case 0x04: wr(rd, r[rt] << (r[rs] & 31)); break;
                case 0x06: wr(rd, r[rt] >> (r[rs] & 31)); break;
                case 0x07: wr(rd, (uint32_t)(sx(r[rt]) >> (r[rs] & 31))); break;
                case 0x08: s.cti = s.taken = s.reg_jump = true; s.target = r[rs]; break;
                case 0x09: s.cti = s.taken = s.reg_jump = s.call = true; s.target = r[rs]; wr(rd, pc + 8); break;
                case 0x0C: op_syscall(c, pc); break;
                case 0x0D: op_break(c, pc, (w >> 6) & 0xFFFFF); break;
                case 0x10: wr(rd, c.hi); break;
                case 0x11: c.hi = r[rs]; break;
                case 0x12: wr(rd, c.lo); break;
                case 0x13: c.lo = r[rs]; break;
                case 0x18: op_mult(c, r[rs], r[rt]); break;
                case 0x19: op_multu(c, r[rs], r[rt]); break;
                case 0x1A: op_div(c, r[rs], r[rt]); break;
                case 0x1B: op_divu(c, r[rs], r[rt]); break;
                case 0x20: case 0x21: wr(rd, r[rs] + r[rt]); break;
                case 0x22: case 0x23: wr(rd, r[rs] - r[rt]); break;
                case 0x24: wr(rd, r[rs] & r[rt]); break;
                case 0x25: wr(rd, r[rs] | r[rt]); break;
                case 0x26: wr(rd, r[rs] ^ r[rt]); break;
                case 0x27: wr(rd, ~(r[rs] | r[rt])); break;
                case 0x2A: wr(rd, sx(r[rs]) < sx(r[rt]) ? 1 : 0); break;
                case 0x2B: wr(rd, r[rs] < r[rt] ? 1 : 0); break;
                default: op_invalid(c, pc, w);
            }
            break;
        case 0x01: {
            const bool ge = rt & 1;
            const bool link = (rt & 0x1E) == 0x10;
            const bool cond = ge ? sx(r[rs]) >= 0 : sx(r[rs]) < 0;
            if (link) { r[31] = pc + 8; s.call = true; }
            branch(cond);
            break;
        }
        case 0x02: s.cti = s.taken = true; s.target = ((pc + 4) & 0xF0000000u) | ((w & 0x3FFFFFF) << 2); break;
        case 0x03:
            s.cti = s.taken = s.call = true;
            s.target = ((pc + 4) & 0xF0000000u) | ((w & 0x3FFFFFF) << 2);
            r[31] = pc + 8;
            break;
        case 0x04: branch(r[rs] == r[rt]); break;
        case 0x05: branch(r[rs] != r[rt]); break;
        case 0x06: branch(sx(r[rs]) <= 0); break;
        case 0x07: branch(sx(r[rs]) > 0); break;
        case 0x08: case 0x09: wr(rt, r[rs] + simm); break;
        case 0x0A: wr(rt, sx(r[rs]) < sx(simm) ? 1 : 0); break;
        case 0x0B: wr(rt, r[rs] < simm ? 1 : 0); break;
        case 0x0C: wr(rt, r[rs] & imm); break;
        case 0x0D: wr(rt, r[rs] | imm); break;
        case 0x0E: wr(rt, r[rs] ^ imm); break;
        case 0x0F: wr(rt, imm << 16); break;
        case 0x10:
            if (rs == 0) wr(rt, c.mfc0((int)rd));
            else if (rs == 4) c.mtc0((int)rd, r[rt]);
            else if (rs == 0x10 && fn == 0x10) c.rfe();
            break;
        case 0x12:
            if (rs & 0x10) c.gte.command(w & 0x1FFFFFF);
            else if (rs == 0) wr(rt, c.gte.read_data((int)rd));
            else if (rs == 2) wr(rt, c.gte.read_ctrl((int)rd));
            else if (rs == 4) c.gte.write_data((int)rd, r[rt]);
            else if (rs == 6) c.gte.write_ctrl((int)rd, r[rt]);
            break;
        case 0x20: wr(rt, ld8s(c, r[rs] + simm)); break;
        case 0x21: wr(rt, ld16s(c, r[rs] + simm)); break;
        case 0x22: op_lwl(c, (int)rt, r[rs] + simm); break;
        case 0x23: wr(rt, ld32(c, r[rs] + simm)); break;
        case 0x24: wr(rt, ld8(c, r[rs] + simm)); break;
        case 0x25: wr(rt, ld16(c, r[rs] + simm)); break;
        case 0x26: op_lwr(c, (int)rt, r[rs] + simm); break;
        case 0x28: st8(c, r[rs] + simm, r[rt]); break;
        case 0x29: st16(c, r[rs] + simm, r[rt]); break;
        case 0x2A: op_swl(c, r[rs] + simm, r[rt]); break;
        case 0x2B: st32(c, r[rs] + simm, r[rt]); break;
        case 0x2E: op_swr(c, r[rs] + simm, r[rt]); break;
        case 0x32: c.gte.write_data((int)rt, ld32(c, r[rs] + simm)); break;
        case 0x3A: st32(c, r[rs] + simm, c.gte.read_data((int)rt)); break;
        default: op_invalid(c, pc, w);
    }
    return s;
}

}  // namespace

void interpret(Cpu& c, uint32_t pc) {
    Machine& m = *c.m;
    const uint32_t exit_addr = c.r[31];
    for (int64_t n = 0;; n++) {
        const Step s = step(c, pc);
        if (!s.cti) {
            pc += 4;
            continue;
        }
        const Step ds = step(c, pc + 4);   // delay slot
        (void)ds;
        if (!s.taken) {
            pc += 8;
            continue;
        }
        if (s.call) {
            const uint32_t ret = pc + 8;
            // calls into native code (or the BIOS) run natively
            if (m.bios.is_bios_address(s.target) || m.code.resolve(c, s.target)) {
                dispatch_call(c, s.target);
                PSX_CHECK_EVENTS(c);
                pc = ret;
                continue;
            }
            pc = s.target;   // interpreted callee: keep going in this loop
            continue;
        }
        if (s.reg_jump && s.target == exit_addr) return;
        if (s.reg_jump && (m.bios.is_bios_address(s.target) || m.code.resolve(c, s.target))) {
            // tail jump into native code: it returns to our caller
            dispatch_call(c, s.target);
            return;
        }
        if (s.target <= pc) PSX_CHECK_EVENTS(c);
        pc = s.target;
    }
}

}  // namespace psx

// ---------------------------------------------------------------- tracing
#if defined(PSX_TRACE_BLOCKS)
#include <unordered_map>
#include <vector>
namespace psx {
namespace {
std::unordered_map<uint32_t, uint64_t>& block_hist() {
    static std::unordered_map<uint32_t, uint64_t> h;
    return h;
}
uint32_t g_ring[64];
unsigned g_ring_pos = 0;
}  // namespace
void trace_block(Cpu& c, uint32_t addr) {
    static const std::vector<uint32_t> probes = [] {
        std::vector<uint32_t> v;
        if (const char* e = std::getenv("BB_PROBE_PC"))
            for (const char* p = e; *p;) {
                char* end;
                v.push_back((uint32_t)std::strtoul(p, &end, 16));
                p = *end == ',' ? end + 1 : end;
                if (end == p && *p) break;
            }
        return v;
    }();
    for (uint32_t pr : probes)
        if (addr == pr && c.m) std::printf("P %08X %lld\n", addr, (long long)(c.cycles - c.m->last_vblank_cycles));
    block_hist()[addr]++;
    g_ring[g_ring_pos++ & 63] = addr;
}
void reset_block_trace() { block_hist().clear(); }
void dump_block_trace(const CodeRegistry& reg) {
    std::vector<std::pair<uint32_t, uint64_t>> v(block_hist().begin(), block_hist().end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
    for (size_t i = 0; i < v.size() && i < 25; i++)
        LOG_INFO("trace", "%08X %12llu  %s", v[i].first, (unsigned long long)v[i].second, reg.name_of(v[i].first));
    std::string last;
    for (unsigned i = 0; i < 64; i++) {
        char b[12];
        std::snprintf(b, sizeof b, "%08X ", g_ring[(g_ring_pos + i) & 63]);
        last += b;
    }
    LOG_INFO("trace", "last blocks: %s", last.c_str());
}
}  // namespace psx
#else
namespace psx {
void dump_block_trace(const CodeRegistry&) {}
void reset_block_trace() {}
}  // namespace psx
#endif
