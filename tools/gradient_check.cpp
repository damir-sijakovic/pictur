// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Renders a Foreground-Background gradient fill to a PNG, to compare with Paint Shop Pro 7.
// usage: gradient_check out.png width height style(0-3) angle repeats cx cy invert
#include "doc/Gradient.hpp"

#include <stb_image_write.h>

#include <cstdlib>
#include <vector>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 10)
        return 1;
    const int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
    GradientSettings s;
    s.style = GradientStyle(std::atoi(argv[4]));
    s.angle = std::atoi(argv[5]);
    s.repeats = std::atoi(argv[6]);
    s.centerX = std::atoi(argv[7]);
    s.centerY = std::atoi(argv[8]);
    s.invert = std::atoi(argv[9]) != 0;
    const GradientFill fill(ColorGradient(0, {226, 32, 0, 255}, {248, 191, 36, 255}), s, {0, 0, w, h});
    std::vector<Rgba> px(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            px[size_t(y) * w + x] = fill.At(x, y);
    return stbi_write_png(argv[1], w, h, 4, px.data(), w * 4) ? 0 : 1;
}
