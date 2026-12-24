// Registry of recompiled programs and the run-time dispatcher that maps a
// guest code address to native code, the HLE BIOS or the interpreter.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "recomp/module.h"

namespace psx {

class CodeRegistry {
public:
    void add(const Module& m);
    const std::vector<const Module*>& modules() const { return modules_; }

    // Resolves `addr` against the code currently in guest RAM.
    // Returns nullptr if no recompiled function matches.
    GuestFunction resolve(Cpu& c, uint32_t addr);

    const Module* active() const { return active_; }
    const Module* module_by_id(const std::string& id) const;
    const char* name_of(uint32_t addr) const;

    // Statistics for the debug overlay / logs.
    uint64_t interpreted_calls() const { return interpreted_calls_; }
    void note_interpreted(uint32_t addr);
    const std::map<uint32_t, uint64_t>& interpreted_targets() const { return interpreted_; }

private:
    bool matches(Cpu& c, const FunctionEntry& e) const;

    std::vector<const Module*> modules_;
    const Module* active_ = nullptr;
    std::map<uint32_t, uint64_t> interpreted_;
    uint64_t interpreted_calls_ = 0;
};

// The MIPS interpreter used as a fallback for code that was not found by
// the static analysis. Runs until the guest returns to the address held in
// $ra on entry.
void interpret(Cpu& c, uint32_t pc);

// Prints the hottest basic blocks (only with PSX_TRACE_BLOCKS).
void dump_block_trace(const CodeRegistry& reg);
void reset_block_trace();

}  // namespace psx
