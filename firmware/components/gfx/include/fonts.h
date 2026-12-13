#pragma once

#include <cstdint>

namespace gfx {

// Fixed-width bitmap font. Glyph data column by column, each column ceil(h/8) bytes,
// LSB = top pixel. Code 127 = degree sign.
struct Font {
    uint8_t w, h;
    uint8_t count;
    const uint8_t* codes;
    const uint8_t* data;
};

extern const Font font_small;  // 6 x 8 cell (X11 5x7): 21 columns x 8 rows
extern const Font font_big;    // 10 x 20 (X11 10x20): digits, sign, '.', ':', C, F, W, deg

}  // namespace gfx
