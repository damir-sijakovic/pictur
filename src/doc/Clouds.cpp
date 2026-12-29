// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Clouds.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace pictur::doc {

void Clouds(std::vector<Rgba>& px, int width, int height, const IRect& area0, const std::vector<uint8_t>& mask, const CloudSettings& s)
{
    const int w = width, h = height;
    const IRect area = area0.Intersect({0, 0, w, h});
    if (area.Empty() || !s.image || s.image->Empty() || px.size() != size_t(w) * h)
        return;
    const PatternImage& img = *s.image;

    // The 512 x 512 world over the area, its middle at the area's middle.
    const float kx = float(area.W()) / 512, ky = float(area.H()) / 512;
    const float cx = float(area.x0 + area.x1) / 2, cy = float(area.y0 + area.y1) / 2;
    const float persp = float(std::max(50, s.perspective));

    // The puffs: each cloud's middle anywhere in the world, its puffs around it.
    struct Puff {
        float x, y, z, angle, scale;
    };
    std::vector<Puff> puffs;
    std::mt19937 rng(s.seed);
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    const int lo = std::max(1, std::min(s.puffsMin, s.puffsMax)), hi = std::max(lo, std::max(s.puffsMin, s.puffsMax));
    const float spread = float(std::clamp(s.spread, 0, 200)) / 100, depth = float(std::max(0, s.depth));
    const float smin = float(std::max(1, std::min(s.scaleMin, s.scaleMax))) / 100, smax = float(std::max(s.scaleMin, s.scaleMax)) / 100;
    for (int c = 0; c < std::max(0, s.clouds); ++c) {
        const float bx = 256 - unit(rng) * 512, by = 256 - unit(rng) * 512, bz = 80;
        const int count = lo + int(std::lround(unit(rng) * float(hi - lo)));
        for (int j = 0; j < count; ++j) {
            const float x = (256 - unit(rng) * 512) * spread, y = (256 - unit(rng) * 512) * spread;
            const float z = depth - unit(rng) * 2 * depth;
            const float a = unit(rng) * 2 * std::numbers::pi_v<float>;
            const float sc = smin + unit(rng) * (smax - smin);
            puffs.push_back({bx + x, by + y, bz + z, a, sc});
        }
    }
    // Back to front.
    std::stable_sort(puffs.begin(), puffs.end(), [](const Puff& a, const Puff& b) { return a.z < b.z; });

    // The clouds drawn into their own (premultiplied) layer, then laid over the picture.
    std::vector<float> layer(size_t(area.W()) * area.H() * 4, 0.f);
    const float puffOpacity = float(std::clamp(s.puffOpacity, 0, 100)) / 100;
    const float base = 256 * float(std::clamp(s.size, 1, 1000)) / 100; // the puff's width in world units
    for (const Puff& p : puffs) {
        if (p.z >= persp - 1)
            continue; // behind the eye
        const float k = persp / (persp - p.z);
        // Where it is and how big, on the picture.
        const float sx = cx + p.x * k * kx, sy = cy + p.y * k * ky;
        const float sizeX = base * p.scale * k * kx, sizeY = base * p.scale * k * ky;
        const float reach = 0.71f * std::max(sizeX, sizeY);
        const IRect box = IRect{int(std::floor(sx - reach)), int(std::floor(sy - reach)), int(std::ceil(sx + reach)) + 1, int(std::ceil(sy + reach)) + 1}.Intersect(area);
        if (box.Empty())
            continue;
        const float ca = std::cos(p.angle), sa = std::sin(p.angle);
        for (int y = box.y0; y < box.y1; ++y)
            for (int x = box.x0; x < box.x1; ++x) {
                // Back into the puff image: undo the turn, then the size.
                const float dx = float(x) + 0.5f - sx, dy = float(y) + 0.5f - sy;
                const float u = (dx * ca + dy * sa) / sizeX + 0.5f, v = (-dx * sa + dy * ca) / sizeY + 0.5f;
                if (u <= 0 || v <= 0 || u >= 1 || v >= 1)
                    continue;
                // Bilinear, premultiplied.
                const float fx = u * float(img.width) - 0.5f, fy = v * float(img.height) - 0.5f;
                const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                const float tx = fx - float(x0), ty = fy - float(y0);
                float r = 0, g = 0, b = 0, a = 0;
                for (int n = 0; n < 4; ++n) {
                    const int xx = std::clamp(x0 + (n & 1), 0, img.width - 1), yy = std::clamp(y0 + (n >> 1), 0, img.height - 1);
                    const float wt = (n & 1 ? tx : 1 - tx) * (n >> 1 ? ty : 1 - ty);
                    const Rgba c = img.px[size_t(yy) * img.width + xx];
                    const float ca2 = c.a / 255.f * wt;
                    r += c.r / 255.f * ca2, g += c.g / 255.f * ca2, b += c.b / 255.f * ca2, a += ca2;
                }
                r *= puffOpacity, g *= puffOpacity, b *= puffOpacity, a *= puffOpacity;
                if (a <= 0)
                    continue;
                float* d = &layer[(size_t(y - area.y0) * area.W() + (x - area.x0)) * 4];
                d[0] = r + d[0] * (1 - a), d[1] = g + d[1] * (1 - a), d[2] = b + d[2] * (1 - a), d[3] = a + d[3] * (1 - a);
            }
    }

    // Over the picture, at the clouds' opacity, inside the selection.
    const float opacity = float(std::clamp(s.opacity, 0, 100)) / 100;
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            const size_t i = size_t(y) * w + x;
            const float* c = &layer[(size_t(y - area.y0) * area.W() + (x - area.x0)) * 4];
            const float m = (mask.empty() ? 1.f : mask[i] / 255.f) * opacity;
            const float a = c[3] * m;
            if (a <= 0)
                continue;
            const Rgba under = px[i];
            const float ua = under.a / 255.f, oa = a + ua * (1 - a);
            auto ch = [&](float premul, uint8_t u) { return uint8_t(std::clamp(std::lround((premul * m * 255 + u * ua * (1 - a)) / oa), 0L, 255L)); };
            px[i] = {ch(c[0], under.r), ch(c[1], under.g), ch(c[2], under.b), uint8_t(std::lround(std::clamp(oa, 0.f, 1.f) * 255))};
        }
}

IRect CloudsLayer(Document& doc, const std::vector<Rgba>& original, const CloudSettings& s)
{
    std::vector<Rgba> result = original;
    const IRect area = doc.HasSelection() ? doc.EditArea() : doc.Bounds();
    Clouds(result, doc.Width(), doc.Height(), area, doc.HasSelection() ? doc.SelectionMask() : std::vector<uint8_t>{}, s);
    Layer& layer = doc.Current();
    if (layer.background)
        for (Rgba& p : result)
            p.a = 255;
    if (layer.lockAlpha)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    doc.Invalidate(area);
    return area;
}

} // namespace pictur::doc
