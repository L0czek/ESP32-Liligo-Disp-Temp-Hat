// 128 x 64 monochrome framebuffer in SH1106 page layout (byte = 8 vertical pixels).
// No hardware dependency: the same code runs in the host simulator.
#pragma once

#include <cstdint>

#include "fonts.h"

namespace gfx {

class Framebuffer {
public:
    static constexpr int kW = 128, kH = 64, kPages = kH / 8;

    void clear() {
        for (auto& b : buf_) b = 0;
    }
    void pixel(int x, int y, bool on = true);
    bool get(int x, int y) const;
    void hline(int x, int y, int w, bool on = true);
    void vline(int x, int y, int h, bool on = true);
    void rect(int x, int y, int w, int h, bool on = true);
    void fill(int x, int y, int w, int h, bool on = true);
    void invert(int x, int y, int w, int h);
    // Draws text with its top-left corner at (x, y). Returns the x after the text.
    int text(int x, int y, const char* s, const Font& f = font_small, bool on = true);
    static int text_width(const char* s, const Font& f = font_small);

    const uint8_t* page(int p) const { return buf_ + p * kW; }

private:
    const uint8_t* glyph(const Font& f, char c) const;
    uint8_t buf_[kW * kPages] = {};
};

}  // namespace gfx
