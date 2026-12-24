#include "psx/iso9660.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace psx {

namespace {

bool read_user(const Disc& d, int lba, uint8_t* out2048) {
    uint8_t raw[2352];
    if (!d.read_sector(lba, raw)) return false;
    std::memcpy(out2048, raw + 24, 2048);
    return true;
}

uint32_t le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

std::string upper_noversion(std::string s) {
    auto semi = s.find(';');
    if (semi != std::string::npos) s.resize(semi);
    if (!s.empty() && s.back() == '.') s.pop_back();
    for (auto& ch : s) ch = (char)std::toupper((unsigned char)ch);
    return s;
}

}  // namespace

std::optional<IsoFile> iso_find(const Disc& disc, const std::string& path) {
    uint8_t sec[2048];
    if (!read_user(disc, 16, sec) || std::memcmp(sec + 1, "CD001", 5) != 0) return std::nullopt;
    IsoFile cur{(int)le32(sec + 156 + 2), le32(sec + 156 + 10), true};
    // split path
    std::vector<std::string> parts;
    std::string tok;
    for (char ch : path) {
        if (ch == '\\' || ch == '/') {
            if (!tok.empty()) parts.push_back(tok);
            tok.clear();
        } else if (ch == ':' ) {
            tok.clear();   // drop device prefix like "cdrom:"
        } else {
            tok += ch;
        }
    }
    if (!tok.empty()) parts.push_back(tok);
    for (const auto& want_raw : parts) {
        const std::string want = upper_noversion(want_raw);
        bool found = false;
        const int nsec = (int)((cur.size + 2047) / 2048);
        for (int s = 0; s < nsec && !found; s++) {
            if (!read_user(disc, cur.lba + s, sec)) return std::nullopt;
            int pos = 0;
            while (pos < 2048) {
                const int len = sec[pos];
                if (len == 0) break;
                const int nlen = sec[pos + 32];
                std::string name(reinterpret_cast<const char*>(sec + pos + 33), nlen);
                if (nlen == 1 && (name[0] == 0 || name[0] == 1)) { pos += len; continue; }
                if (upper_noversion(name) == want) {
                    cur.lba = (int)le32(sec + pos + 2);
                    cur.size = le32(sec + pos + 10);
                    cur.dir = (sec[pos + 25] & 2) != 0;
                    found = true;
                    break;
                }
                pos += len;
            }
        }
        if (!found) return std::nullopt;
    }
    return cur;
}

std::vector<uint8_t> iso_read(const Disc& disc, const IsoFile& f) {
    std::vector<uint8_t> out((f.size + 2047) / 2048 * 2048);
    for (size_t i = 0; i < out.size() / 2048; i++) read_user(disc, f.lba + (int)i, out.data() + i * 2048);
    out.resize(f.size);
    return out;
}

}  // namespace psx
