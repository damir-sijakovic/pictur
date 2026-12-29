// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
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
    // scale: percent (10..250), as patterns; angle: degrees clockwise, turned about the image's top-left corner (the
    // texture repeats, so where it turns about does not show).
    explicit TextureMask(const PatternImage& image, int strength = 100, int scale = 100, int angle = 0);
    float At(int x, int y) const;
    bool Empty() const { return width_ <= 0 || height_ <= 0; }

private:
    float TileAt(int x, int y) const;
    int width_ = 0, height_ = 0;
    std::vector<uint8_t> value_;
    bool rotated_ = false;
    float cos_ = 1, sin_ = 0;
};

} // namespace pictur::doc
