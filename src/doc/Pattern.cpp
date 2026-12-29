// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Pattern.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

PatternImage ScalePattern(const PatternImage& src, int scale)
{
    if (src.Empty() || scale == 100)
        return src;
    PatternImage out;
    out.width = std::max(1, int(std::lround(src.width * scale / 100.0)));
    out.height = std::max(1, int(std::lround(src.height * scale / 100.0)));
    out.px.resize(size_t(out.width) * out.height);
    if (out.width >= src.width && out.height >= src.height) {
        // Enlarging: nearest neighbour (at 200% every pixel becomes a 2x2 block).
        for (int y = 0; y < out.height; ++y)
            for (int x = 0; x < out.width; ++x)
                out.px[size_t(y) * out.width + x] = src.px[size_t(y * src.height / out.height) * src.width + x * src.width / out.width];
        return out;
    }
    // Shrinking: each pixel averages the source area it covers (rounded down; exact 2x2 means at 50%).
    const double fx = double(src.width) / out.width, fy = double(src.height) / out.height;
    for (int y = 0; y < out.height; ++y) {
        const double y0 = y * fy, y1 = (y + 1) * fy;
        for (int x = 0; x < out.width; ++x) {
            const double x0 = x * fx, x1 = (x + 1) * fx;
            double sum[4] = {}, area = 0;
            for (int sy = int(y0); sy < std::min(src.height, int(std::ceil(y1))); ++sy) {
                const double wy = std::min(y1, sy + 1.0) - std::max(y0, double(sy));
                for (int sx = int(x0); sx < std::min(src.width, int(std::ceil(x1))); ++sx) {
                    const double w = wy * (std::min(x1, sx + 1.0) - std::max(x0, double(sx)));
                    const Rgba p = src.px[size_t(sy) * src.width + sx];
                    sum[0] += w * p.r;
                    sum[1] += w * p.g;
                    sum[2] += w * p.b;
                    sum[3] += w * p.a;
                    area += w;
                }
            }
            auto ch = [&](int i) { return uint8_t(std::clamp(int(sum[i] / area + 1e-6), 0, 255)); };
            out.px[size_t(y) * out.width + x] = {ch(0), ch(1), ch(2), ch(3)};
        }
    }
    return out;
}

PatternFill::PatternFill(const PatternImage& source, int scale, int angle, int docWidth, int docHeight)
    : tile_(ScalePattern(source, std::clamp(scale, 10, 250)))
{
    angle = ((angle % 360) + 360) % 360;
    if (angle != 0) {
        rotated_ = true;
        const double a = angle * std::numbers::pi / 180;
        cos_ = float(std::cos(a));
        sin_ = float(std::sin(a));
        cx_ = docWidth / 2.f;
        cy_ = docHeight / 2.f;
    }
}

Rgba PatternFill::TileAt(int x, int y) const
{
    x %= tile_.width;
    y %= tile_.height;
    if (x < 0)
        x += tile_.width;
    if (y < 0)
        y += tile_.height;
    return tile_.px[size_t(y) * tile_.width + x];
}

Rgba PatternFill::At(int x, int y) const
{
    if (tile_.Empty())
        return {};
    if (!rotated_)
        return TileAt(x, y);
    // Rotated: sample the turned pattern between pixels (bilinear), as PSP does.
    const float vx = x + 0.5f - cx_, vy = y + 0.5f - cy_;
    const float px = cos_ * vx + sin_ * vy + cx_ - 0.5f, py = -sin_ * vx + cos_ * vy + cy_ - 0.5f;
    const int x0 = int(std::floor(px)), y0 = int(std::floor(py));
    const float fx = px - x0, fy = py - y0;
    const Rgba a = TileAt(x0, y0), b = TileAt(x0 + 1, y0), c = TileAt(x0, y0 + 1), d = TileAt(x0 + 1, y0 + 1);
    auto mix = [&](uint8_t p, uint8_t q, uint8_t r, uint8_t s) {
        return uint8_t(std::lround((p * (1 - fx) + q * fx) * (1 - fy) + (r * (1 - fx) + s * fx) * fy));
    };
    return {mix(a.r, b.r, c.r, d.r), mix(a.g, b.g, c.g, d.g), mix(a.b, b.b, c.b, d.b), mix(a.a, b.a, c.a, d.a)};
}

} // namespace pictur::doc
