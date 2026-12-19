// A software RGBA picture for panels (no GPU work), with the small 5x7 pixel font.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/font5x7.h"

namespace peek {

struct Rgba {
    uint8_t r, g, b, a;
};

class Canvas {
public:
    Canvas(int w, int h) : w_(w), h_(h), px_(static_cast<size_t>(w) * h * 4, 0) {}
    int width() const { return w_; }
    int height() const { return h_; }
    const uint8_t* data() const { return px_.data(); }
    uint8_t* pixels() { return px_.data(); }

    void fill(int x, int y, int w, int h, Rgba c) {
        for (int j = std::max(0, y); j < std::min(h_, y + h); ++j)
            for (int i = std::max(0, x); i < std::min(w_, x + w); ++i) {
                uint8_t* p = &px_[(static_cast<size_t>(j) * w_ + i) * 4];
                p[0] = c.r, p[1] = c.g, p[2] = c.b, p[3] = c.a;
            }
    }
    void frame(int x, int y, int w, int h, int t, Rgba c) {
        fill(x, y, w, t, c), fill(x, y + h - t, w, t, c), fill(x, y, t, h, c), fill(x + w - t, y, t, h, c);
    }
    // Text in the 5x7 font, `s` pixels per font pixel. UTF-8 accents (e acute...) are drawn without the accent.
    int text_width(const std::string& t, int s) const { return static_cast<int>(glyph_count(t)) * 6 * s - s; }
    void text(int x, int y, const std::string& t, int s, Rgba c) {
        for (size_t k = 0; k < t.size(); ++k) {
            unsigned char ch = static_cast<unsigned char>(t[k]);
            if (ch == 0xC3 && k + 1 < t.size()) {  // UTF-8 Latin-1 supplement: e/E with accents -> E, others -> ?
                unsigned char n = static_cast<unsigned char>(t[++k]);
                ch = (n >= 0x88 && n <= 0x8B) || (n >= 0xA8 && n <= 0xAB) ? 'E' : (n == 0xA0 || n == 0xA2) ? 'A' : '?';
            }
            if (const font::Glyph* g = font::find(static_cast<char>(ch)))
                for (int r = 0; r < 7; ++r)
                    for (int col = 0; col < 5; ++col)
                        if (g->rows[r][col] == '#') fill(x + col * s, y + r * s, s, s, c);
            x += 6 * s;
        }
    }

private:
    static size_t glyph_count(const std::string& t) {
        size_t n = 0;
        for (size_t k = 0; k < t.size(); ++k, ++n)
            if (static_cast<unsigned char>(t[k]) == 0xC3) ++k;
        return n;
    }
    int w_, h_;
    std::vector<uint8_t> px_;
};

}  // namespace peek
