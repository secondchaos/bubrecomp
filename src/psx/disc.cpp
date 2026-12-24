#include "psx/disc.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

namespace psx {

namespace fs = std::filesystem;

Disc::~Disc() {
    for (auto& f : files_)
        if (f.fp) std::fclose(f.fp);
}

void Disc::lba_to_msf(int lba, uint8_t& m, uint8_t& s, uint8_t& f) {
    const int a = lba + 150;
    m = (uint8_t)(a / (75 * 60));
    s = (uint8_t)((a / 75) % 60);
    f = (uint8_t)(a % 75);
}

int Disc::msf_to_lba(uint8_t m, uint8_t s, uint8_t f) { return (m * 60 + s) * 75 + f - 150; }

static int parse_msf(const std::string& t) {
    int m = 0, s = 0, f = 0;
    std::sscanf(t.c_str(), "%d:%d:%d", &m, &s, &f);
    return (m * 60 + s) * 75 + f;
}

std::unique_ptr<Disc> Disc::open_cue(const std::string& cue_path, std::string* error) {
    std::ifstream in(cue_path);
    if (!in) {
        if (error) *error = "cannot open cue sheet: " + cue_path;
        return nullptr;
    }
    auto disc = std::unique_ptr<Disc>(new Disc());
    const fs::path base = fs::path(cue_path).parent_path();
    std::string line;
    const std::regex re_file(R"(^\s*FILE\s+\"(.+)\"\s+\S+)", std::regex::icase);
    const std::regex re_track(R"(^\s*TRACK\s+(\d+)\s+(\S+))", std::regex::icase);
    const std::regex re_index(R"(^\s*INDEX\s+(\d+)\s+(\d+:\d+:\d+))", std::regex::icase);
    struct Pending { int number; bool audio; int file; int idx0 = -1; int idx1 = -1; };
    std::vector<Pending> pend;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch m;
        if (std::regex_search(line, m, re_file)) {
            File f;
            const fs::path p = base / m[1].str();
            f.fp = std::fopen(p.string().c_str(), "rb");
            if (!f.fp) {
                if (error) *error = "cannot open track file: " + p.string();
                return nullptr;
            }
            std::fseek(f.fp, 0, SEEK_END);
            f.size = std::ftell(f.fp);
            disc->files_.push_back(f);
        } else if (std::regex_search(line, m, re_track)) {
            if (disc->files_.empty()) {
                if (error) *error = "TRACK before FILE in cue sheet";
                return nullptr;
            }
            pend.push_back({std::stoi(m[1].str()), m[2].str() == "AUDIO", (int)disc->files_.size() - 1});
        } else if (std::regex_search(line, m, re_index) && !pend.empty()) {
            const int idx = std::stoi(m[1].str());
            if (idx == 0) pend.back().idx0 = parse_msf(m[2].str());
            if (idx == 1) pend.back().idx1 = parse_msf(m[2].str());
        }
    }
    // Lay out files consecutively: the first sector of file 0 is LBA 0.
    int lba = 0;
    for (size_t fi = 0; fi < disc->files_.size(); fi++) {
        disc->files_[fi].first_lba = lba;
        lba += (int)(disc->files_[fi].size / 2352);
    }
    disc->end_lba_ = lba;
    for (const auto& p : pend) {
        Track t;
        t.number = p.number;
        t.audio = p.audio;
        t.file = p.file;
        const int i1 = p.idx1 >= 0 ? p.idx1 : 0;
        const int i0 = p.idx0 >= 0 ? p.idx0 : i1;
        const auto& f = disc->files_[p.file];
        t.start_lba = f.first_lba + i1;
        t.pregap_lba = f.first_lba + i0;
        t.file_offset = (int64_t)i0 * 2352;
        disc->tracks_.push_back(t);
    }
    for (size_t i = 0; i < disc->tracks_.size(); i++) {
        const int next = i + 1 < disc->tracks_.size() ? disc->tracks_[i + 1].pregap_lba : disc->end_lba_;
        disc->tracks_[i].length = next - disc->tracks_[i].start_lba;
    }
    if (disc->tracks_.empty() || disc->tracks_[0].audio) {
        if (error) *error = "no data track in cue sheet";
        return nullptr;
    }
    return disc;
}

int Disc::track_for_lba(int lba) const {
    for (int i = (int)tracks_.size() - 1; i >= 0; i--)
        if (lba >= tracks_[i].pregap_lba) return lba < end_lba_ ? i : -1;
    return lba >= 0 && lba < end_lba_ ? 0 : -1;
}

bool Disc::read_sector(int lba, uint8_t* out) const {
    for (const auto& f : files_) {
        const int n = (int)(f.size / 2352);
        if (lba >= f.first_lba && lba < f.first_lba + n) {
            std::fseek(f.fp, (long)((int64_t)(lba - f.first_lba) * 2352), SEEK_SET);
            return std::fread(out, 1, 2352, f.fp) == 2352;
        }
    }
    std::memset(out, 0, 2352);
    return false;
}

}  // namespace psx
