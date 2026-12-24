// Raw disc image access (BIN/CUE with 2352-byte sectors).
#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace psx {

class Disc {
public:
    struct Track {
        int number = 0;
        bool audio = false;
        int start_lba = 0;       // absolute LBA of INDEX 01
        int pregap_lba = 0;      // absolute LBA of INDEX 00 (== start if none)
        int length = 0;          // sectors from INDEX 01 to end of file
        int file = 0;            // index into files_
        int64_t file_offset = 0; // byte offset of INDEX 00 within the file
    };

    static std::unique_ptr<Disc> open_cue(const std::string& cue_path, std::string* error);

    // Reads one raw 2352-byte sector at absolute LBA (LBA 0 = MSF 00:02:00).
    bool read_sector(int lba, uint8_t* out2352) const;

    const std::vector<Track>& tracks() const { return tracks_; }
    int track_for_lba(int lba) const;   // track index, -1 if out of range
    int end_lba() const { return end_lba_; }

    static void lba_to_msf(int lba, uint8_t& m, uint8_t& s, uint8_t& f);
    static int msf_to_lba(uint8_t m, uint8_t s, uint8_t f);
    static uint8_t to_bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
    static int from_bcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }

    ~Disc();

private:
    struct File {
        FILE* fp = nullptr;
        int64_t size = 0;
        int first_lba = 0;   // absolute LBA of the first sector in the file
    };
    std::vector<File> files_;
    std::vector<Track> tracks_;
    int end_lba_ = 0;
};

}  // namespace psx
