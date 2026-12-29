// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Reflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

struct Color4 {
    float r = 0, g = 0, b = 0, a = 0;
};

// Bilinear sample at (x, y) (pixel centres at +0.5), the edges repeating; premultiplied so transparent pixels do not
// darken their neighbours.
Color4 Sample(const std::vector<Rgba>& src, int w, int h, float x, float y)
{
    x = std::clamp(x - 0.5f, 0.f, float(w - 1));
    y = std::clamp(y - 0.5f, 0.f, float(h - 1));
    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    const float fx = x - float(x0), fy = y - float(y0);
    Color4 c;
    auto add = [&](int sx, int sy, float wgt) {
        const Rgba p = src[size_t(sy) * w + sx];
        const float a = p.a / 255.f * wgt;
        c.r += p.r * a;
        c.g += p.g * a;
        c.b += p.b * a;
        c.a += a;
    };
    add(x0, y0, (1 - fx) * (1 - fy));
    add(x1, y0, fx * (1 - fy));
    add(x0, y1, (1 - fx) * fy);
    add(x1, y1, fx * fy);
    return c; // r, g, b premultiplied (0..255 * alpha), a 0..1
}

Rgba ToRgba(const Color4& c)
{
    if (c.a <= 1e-6f)
        return {0, 0, 0, 0};
    auto u8 = [](float v) { return uint8_t(std::clamp(v + 0.5f, 0.f, 255.f)); };
    return {u8(c.r / c.a), u8(c.g / c.a), u8(c.b / c.a), u8(c.a * 255)};
}

// A point of the unit sector (u, v: -0.5..0.5 across the picture's size) to a picture point.
struct SectorMap {
    float cx, cy, cs, sn, w, h, zoom;
    SectorMap(const ReflectionSector& s, int width, int height)
    {
        w = float(width);
        h = float(height);
        cx = w / 2 * (1 + float(std::clamp(s.offsetX, -100, 100)) / 100);
        cy = h / 2 * (1 + float(std::clamp(s.offsetY, -100, 100)) / 100);
        const float a = float(s.rotation) * kPi / 180;
        cs = std::cos(a);
        sn = std::sin(a);
        // Scale 100 shows the picture four times as big, -100 a quarter; turned, it is made small enough to fit.
        const float fit = std::min({1.f, w / (std::abs(cs) * w + std::abs(sn) * h), h / (std::abs(sn) * w + std::abs(cs) * h)});
        zoom = std::exp2(-float(std::clamp(s.scale, -100, 100)) / 50) * fit;
    }
    void Map(float u, float v, float& x, float& y) const
    {
        const float dx = u * w * zoom, dy = v * h * zoom;
        x = cx + dx * cs - dy * sn;
        y = cy + dx * sn + dy * cs;
    }
};

// Folds t into 0..1, back and forth (a triangle wave): mirrored repeats.
float Fold(float t)
{
    t = std::fmod(std::abs(t), 2.f);
    return t > 1 ? 2 - t : t;
}

} // namespace

void Feedback(std::vector<Rgba>& px, int width, int height, int opacity, int intensity, int centerX, int centerY, bool elliptical)
{
    if (width < 1 || height < 1)
        return;
    const std::vector<Rgba> src = px;
    const float w = float(width), h = float(height);
    const float cx = w * float(std::clamp(centerX, 0, 100)) / 100, cy = h * float(std::clamp(centerY, 0, 100)) / 100;
    const int copies = 1 + std::clamp(intensity, 0, 100) / 8;
    const float shrink = 0.7f, alpha = float(std::clamp(opacity, 0, 100)) / 100;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float px0 = float(x) + 0.5f, py0 = float(y) + 0.5f;
            Color4 c = Sample(src, width, height, px0, py0);
            float scale = 1;
            for (int k = 1; k <= copies; ++k) {
                scale *= shrink;
                // The point in the copy's own picture.
                const float sx = cx + (px0 - cx) / scale, sy = cy + (py0 - cy) / scale;
                const float u = sx / w * 2 - 1, v = sy / h * 2 - 1;
                const bool inside = elliptical ? u * u + v * v <= 1 : std::abs(u) <= 1 && std::abs(v) <= 1;
                if (!inside)
                    break; // the smaller copies lie inside this one
                const Color4 s = Sample(src, width, height, sx, sy);
                c = {c.r + (s.r - c.r) * alpha, c.g + (s.g - c.g) * alpha, c.b + (s.b - c.b) * alpha, c.a + (s.a - c.a) * alpha};
            }
            px[size_t(y) * width + x] = ToRgba(c);
        }
}

void Kaleidoscope(std::vector<Rgba>& px, int width, int height, const ReflectionSector& sector, int petals, int orbits, int suction)
{
    if (width < 1 || height < 1)
        return;
    const std::vector<Rgba> src = px;
    const SectorMap map(sector, width, height);
    const float wedge = 2 * kPi / float(std::clamp(petals, 1, 31));
    const float rings = float(std::clamp(orbits, 0, 10) + 1);
    const float pull = 1 + float(std::clamp(suction, 0, 100)) / 25;
    const float radius = std::min(width, height) / 2.f;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float dx = float(x) + 0.5f - float(width) / 2, dy = float(y) + 0.5f - float(height) / 2;
            // The angle folded into half a petal, mirrored either side.
            float a = std::atan2(dx, -dy);
            a = Fold(a / (wedge / 2)) * (wedge / 2);
            // The distance folded into rings, and drawn inwards.
            float r = std::sqrt(dx * dx + dy * dy) / radius;
            r = Fold(r * rings);
            r = std::pow(r, pull);
            const float u = std::sin(a) * r / 2, v = -std::cos(a) * r / 2;
            float sx, sy;
            map.Map(u * float(height) / float(width), v, sx, sy);
            px[size_t(y) * width + x] = ToRgba(Sample(src, width, height, sx, sy));
        }
}

void ReflectionPattern(std::vector<Rgba>& px, int width, int height, const ReflectionSector& sector, int columns, int rows, int shiftX, int shiftY)
{
    if (width < 1 || height < 1)
        return;
    const std::vector<Rgba> src = px;
    const SectorMap map(sector, width, height);
    const float cols = float(std::clamp(columns, 1, 32)), rws = float(std::clamp(rows, 1, 32));
    const float sx = float(std::clamp(shiftX, 0, 100)) / 100, sy = float(std::clamp(shiftY, 0, 100)) / 100;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            float tu = (float(x) + 0.5f) / float(width) * cols, tv = (float(y) + 0.5f) / float(height) * rws;
            // Every other row across, every other column down, by the shifts.
            if (int(std::floor(tv)) % 2)
                tu += sx;
            if (int(std::floor(tu)) % 2)
                tv += sy;
            // Within the tile, neighbours mirrored: tiles meet without seams.
            const float u = Fold(tu) - 0.5f, v = Fold(tv) - 0.5f;
            float mx, my;
            map.Map(u, v, mx, my);
            px[size_t(y) * width + x] = ToRgba(Sample(src, width, height, mx, my));
        }
}

void RotatingMirror(std::vector<Rgba>& px, int width, int height, int offsetX, int offsetY, int rotation)
{
    if (width < 1 || height < 1)
        return;
    const std::vector<Rgba> src = px;
    const float cx = float(width) / 2 * (1 + float(std::clamp(offsetX, -100, 100)) / 100);
    const float cy = float(height) / 2 * (1 + float(std::clamp(offsetY, -100, 100)) / 100);
    // The line's direction (0 degrees: up and down) and its normal, which points to the side that gets mirrored.
    const float a = float(rotation) * kPi / 180;
    const float nx = std::cos(a), ny = std::sin(a);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float dx = float(x) + 0.5f - cx, dy = float(y) + 0.5f - cy;
            const float d = dx * nx + dy * ny;
            if (d <= 0)
                continue;
            px[size_t(y) * width + x] = ToRgba(Sample(src, width, height, float(x) + 0.5f - 2 * d * nx, float(y) + 0.5f - 2 * d * ny));
        }
}

} // namespace pictur::doc
