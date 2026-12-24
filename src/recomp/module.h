// A statically recompiled program (one per PS-X EXE of the disc).
#pragma once

#include <cstddef>
#include <cstdint>

#include "psx/cpu.h"

namespace psx {

using GuestFunction = void (*)(Cpu&);

struct FunctionEntry {
    uint32_t addr;          // guest entry address
    uint32_t first_word;    // first instruction word (fast identity check)
    uint32_t sig;           // FNV-1a of the first sig_words instruction words
    uint32_t sig_words;
    GuestFunction fn;
    const char* name;
};

struct Module {
    const char* id;         // e.g. "BUBBLE"
    const char* file;       // file name on the disc
    const char* sha1;       // of the PS-X EXE the code was generated from
    uint32_t text_addr;
    uint32_t text_size;
    uint32_t entry;
    const FunctionEntry* functions;   // sorted by address
    size_t function_count;

    const FunctionEntry* find(uint32_t addr) const;
    bool contains(uint32_t addr) const { return addr >= text_addr && addr < text_addr + text_size; }
};

}  // namespace psx
