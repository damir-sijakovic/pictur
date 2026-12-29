// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Texture.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

TextureMask::TextureMask(const PatternImage& source, int strength, int scale, int angle)
{
    // Scaled as patterns are (nearest neighbour up, averaging down).
    const PatternImage image = std::clamp(scale, 10, 250) == 100 ? source : ScalePattern(source, std::clamp(scale, 10, 250));
    width_ = image.width;
    height_ = image.height;
    const double k = std::clamp(strength, 0, 200) / 100.0;
    value_.resize(image.px.size());
    for (size_t i = 0; i < image.px.size(); ++i) {
        const Rgba& p = image.px[i];
        const double lum = 0.299 * p.r + 0.587 * p.g + 0.114 * p.b;
        value_[i] = uint8_t(std::clamp(std::lround(255 - k * (255 - lum)), 0L, 255L));
    }
    angle = ((angle % 360) + 360) % 360;
    if (angle != 0) {
        rotated_ = true;
        const double a = angle * std::numbers::pi / 180;
        cos_ = float(std::cos(a));
        sin_ = float(std::sin(a));
    }
}

float TextureMask::TileAt(int x, int y) const
{
    x %= width_;
    y %= height_;
    if (x < 0)
        x += width_;
    if (y < 0)
        y += height_;
    return value_[size_t(y) * width_ + x] / 255.f;
}

float TextureMask::At(int x, int y) const
{
    if (Empty())
        return 1.f;
    if (!rotated_)
        return TileAt(x, y);
    // Turned: the texture sampled between its pixels (bilinear), as rotated patterns are.
    const float vx = float(x) + 0.5f, vy = float(y) + 0.5f;
    const float px = cos_ * vx + sin_ * vy - 0.5f, py = -sin_ * vx + cos_ * vy - 0.5f;
    const int x0 = int(std::floor(px)), y0 = int(std::floor(py));
    const float fx = px - float(x0), fy = py - float(y0);
    return (TileAt(x0, y0) * (1 - fx) + TileAt(x0 + 1, y0) * fx) * (1 - fy) + (TileAt(x0, y0 + 1) * (1 - fx) + TileAt(x0 + 1, y0 + 1) * fx) * fy;
}

} // namespace pictur::doc
