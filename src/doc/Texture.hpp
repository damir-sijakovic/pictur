#pragma once
// Textures, as in Paint Shop Pro 7: a greyscale image tiled from the image's top-left corner. Painting
// through a texture multiplies the paint's coverage by the texel's brightness / 255 (measured on PSP 7:
// exact at opacity 100, within one level at 50). Pictur adds a strength setting on top.

#include "doc/Pattern.hpp"

#include <cstdint>
#include <vector>

namespace pictur::doc {

class TextureMask {
public:
    // Colour images use their luminance. strength (percent, 0..200) scales how much the dark parts hold
    // paint back: 100 is PSP's behaviour, 0 no effect, 200 twice as deep (for light textures).
    explicit TextureMask(const PatternImage& image, int strength = 100);
    float At(int x, int y) const;
    bool Empty() const { return width_ <= 0 || height_ <= 0; }

private:
    int width_ = 0, height_ = 0;
    std::vector<uint8_t> value_;
};

} // namespace pictur::doc
