#pragma once

#include <cstdint>

namespace zectrix::ui {

struct Glyph {
    uint8_t width;
    uint8_t height;
    int8_t x_offset;
    int8_t y_offset;
    uint8_t x_advance;
    uint16_t bitmap_offset;
};

struct BitmapFont {
    uint8_t first_code;
    uint8_t last_code;
    uint8_t line_height;
    uint8_t baseline;
    const Glyph* glyphs;      // indexed by (code - first_code), 0 width if absent
    const uint8_t* bitmaps;   // tightly packed row-major MSB-first, 1 = ink
};

}  // namespace zectrix::ui
