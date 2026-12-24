// Minimal 5x7 bitmap font for the frontend's on-screen menu and notices.
// Upper-case letters, digits and a few symbols; lower case is drawn as upper
// case. Glyph design by this project.
#pragma once

#include <cstdint>

namespace platform::font {

constexpr int kWidth = 5, kHeight = 7;

// Returns 7 rows of 5 bits (bit 4 = leftmost pixel) for `c`, or nullptr.
const uint8_t* glyph(char c);

}  // namespace platform::font
