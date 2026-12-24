// Minimal ISO9660 reader on top of psx::Disc (Mode 2 Form 1 user data).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "psx/disc.h"

namespace psx {

struct IsoFile {
    int lba = 0;
    uint32_t size = 0;
    bool dir = false;
};

// Looks up a path like "\\SLES_004.48;1" or "INTRO/INTRO.STR" (case-insensitive,
// version suffix optional).
std::optional<IsoFile> iso_find(const Disc& disc, const std::string& path);
std::vector<uint8_t> iso_read(const Disc& disc, const IsoFile& f);

}  // namespace psx
