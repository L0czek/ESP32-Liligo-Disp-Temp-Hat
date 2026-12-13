#include "framebuffer.h"

#include <cstring>

namespace gfx {

void Framebuffer::pixel(int x, int y, bool on) {
    if (x < 0 || y < 0 || x >= kW || y >= kH) return;
    uint8_t& b = buf_[(y >> 3) * kW + x];
    const uint8_t m = static_cast<uint8_t>(1u << (y & 7));
    b = on ? (b | m) : (b & ~m);
}

bool Framebuffer::get(int x, int y) const {
    if (x < 0 || y < 0 || x >= kW || y >= kH) return false;
    return buf_[(y >> 3) * kW + x] & (1u << (y & 7));
}

void Framebuffer::hline(int x, int y, int w, bool on) {
    for (int i = 0; i < w; ++i) pixel(x + i, y, on);
}

void Framebuffer::vline(int x, int y, int h, bool on) {
    for (int i = 0; i < h; ++i) pixel(x, y + i, on);
}

void Framebuffer::rect(int x, int y, int w, int h, bool on) {
    hline(x, y, w, on);
    hline(x, y + h - 1, w, on);
    vline(x, y, h, on);
    vline(x + w - 1, y, h, on);
}

void Framebuffer::fill(int x, int y, int w, int h, bool on) {
    for (int j = 0; j < h; ++j) hline(x, y + j, w, on);
}

void Framebuffer::invert(int x, int y, int w, int h) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) pixel(x + i, y + j, !get(x + i, y + j));
}

const uint8_t* Framebuffer::glyph(const Font& f, char c) const {
    const uint8_t code = static_cast<uint8_t>(c);
    const int per = f.w * ((f.h + 7) / 8);
    for (int i = 0; i < f.count; ++i)
        if (f.codes[i] == code) return f.data + i * per;
    return nullptr;
}

int Framebuffer::text(int x, int y, const char* s, const Font& f, bool on) {
    const int pages = (f.h + 7) / 8;
    for (; *s; ++s) {
        const uint8_t* g = glyph(f, *s);
        if (g) {
            for (int cx = 0; cx < f.w; ++cx)
                for (int p = 0; p < pages; ++p) {
                    const uint8_t col = g[cx * pages + p];
                    for (int bit = 0; bit < 8; ++bit) {
                        const int yy = p * 8 + bit;
                        if (yy < f.h && (col & (1u << bit))) pixel(x + cx, y + yy, on);
                    }
                }
        }
        x += f.w;
    }
    return x;
}

int Framebuffer::text_width(const char* s, const Font& f) {
    return static_cast<int>(std::strlen(s)) * f.w;
}

}  // namespace gfx
