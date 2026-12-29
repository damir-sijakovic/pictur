// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Extrude.hpp"

#include "doc/EffectKit.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

using namespace kit;

void Extrude(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const ExtrudeSettings& s)
{
    const int w = width, h = height;
    if (w < 1 || h < 1 || shape.size() != px.size())
        return;
    const std::vector<Rgba> src = px;

    // The shape's middle and box.
    double sx = 0, sy = 0, sw = 0;
    int bx0 = w, by0 = h, bx1 = -1, by1 = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (const uint8_t a = shape[size_t(y) * w + x]) {
                sx += double(x) * a, sy += double(y) * a, sw += a;
                bx0 = std::min(bx0, x), by0 = std::min(by0, y), bx1 = std::max(bx1, x), by1 = std::max(by1, y);
            }
    if (sw <= 0)
        return;
    const float cx = float(sx / sw) + 0.5f, cy = float(sy / sw) + 0.5f;

    // The shape softened (ridges smoothed); its slope gives the side faces' facing.
    Plane soft(px.size());
    for (size_t i = 0; i < soft.size(); ++i)
        soft[i] = shape[i] / 255.f;
    Blur(soft, w, h, 0.5f + float(std::clamp(s.smoothness, 0, 100)) * 0.06f);
    Plane gx, gy;
    Gradient(soft, w, h, gx, gy);
    auto sample = [&](const Plane& p, float x, float y) {
        x -= 0.5f, y -= 0.5f;
        if (x < 0 || y < 0 || x > float(w - 1) || y > float(h - 1))
            return 0.f;
        const int x0 = std::min(int(x), w - 2 < 0 ? 0 : w - 2), y0 = std::min(int(y), h - 2 < 0 ? 0 : h - 2);
        const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = x - float(x0), fy = y - float(y0);
        const float a = p[size_t(y0) * w + x0], b = p[size_t(y0) * w + x1], c = p[size_t(y1) * w + x0], d = p[size_t(y1) * w + x1];
        return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
    };

    // Copy t (0 front .. 1 back): moved by t times the offset, scaled about the middle by 1 - taper * t.
    const float rad = float(s.direction) * std::numbers::pi_v<float> / 180;
    const float ox = std::sin(rad) * float(std::max(0, s.depth)), oy = -std::cos(rad) * float(std::max(0, s.depth));
    const float taper = float(std::clamp(s.taper, 0, 100)) / 100;
    const float extent = std::max(bx1 - bx0, by1 - by0) * 0.5f * taper;
    const int steps = std::max(1, int(std::ceil((std::hypot(ox, oy) + extent) * 1.5f)));

    // Where any copy can reach.
    int rx0 = bx0, ry0 = by0, rx1 = bx1 + 1, ry1 = by1 + 1;
    for (const float t : {0.f, 1.f}) {
        const float k = 1 - taper * t;
        for (const auto& [px0, py0] : {std::pair{float(bx0), float(by0)}, {float(bx1 + 1), float(by0)}, {float(bx0), float(by1 + 1)}, {float(bx1 + 1), float(by1 + 1)}}) {
            const float x = cx + (px0 - cx) * k + ox * t, y = cy + (py0 - cy) * k + oy * t;
            rx0 = std::min(rx0, int(std::floor(x)) - 2), ry0 = std::min(ry0, int(std::floor(y)) - 2);
            rx1 = std::max(rx1, int(std::ceil(x)) + 2), ry1 = std::max(ry1, int(std::ceil(y)) + 2);
        }
    }
    rx0 = std::max(rx0, 0), ry0 = std::max(ry0, 0), rx1 = std::min(rx1, w), ry1 = std::min(ry1, h);

    // Light from 'light' degrees, 35 degrees up; the half vector for highlights.
    const float la = float(s.light) * std::numbers::pi_v<float> / 180, el = 35 * std::numbers::pi_v<float> / 180;
    const float lx = std::sin(la) * std::cos(el), ly = -std::cos(la) * std::cos(el), lz = std::sin(el);
    const float hn = std::sqrt(lx * lx + ly * ly + (lz + 1) * (lz + 1));
    const float hx = lx / hn, hy = ly / hn, hz = (lz + 1) / hn;
    const float shine = float(std::clamp(s.shine, 0, 100)) / 100, shading = float(std::clamp(s.shading, 0, 100)) / 100;
    const float fade = float(std::clamp(s.depthFade, 0, 100)) / 100;
    const Vec3 solid = ToVec(s.color), highlight = ToVec(s.shineColor);

    for (int y = ry0; y < ry1; ++y)
        for (int x = rx0; x < rx1; ++x) {
            const size_t i = size_t(y) * w + x;
            const float front = shape[i] / 255.f;
            if (front >= 1)
                continue;
            // The frontmost copy covering this pixel (and how well, for a soft outer edge).
            float best = 0, bestT = 0, qx = 0, qy = 0;
            bool hit = false;
            for (int k = 1; k <= steps; ++k) {
                const float t = float(k) / float(steps), scale = 1 - taper * t;
                if (scale <= 1e-3f)
                    break;
                const float px0 = cx + (float(x) + 0.5f - cx - ox * t) / scale, py0 = cy + (float(y) + 0.5f - cy - oy * t) / scale;
                const float v = sample(soft, px0, py0);
                if (v > best) {
                    best = v, bestT = t, qx = px0, qy = py0;
                    if (v >= 0.5f) {
                        hit = true;
                        break;
                    }
                }
            }
            const float cover = hit ? Smoothstep(0.3f, 0.5f, best) : Smoothstep(0.3f, 0.5f, best);
            if (cover <= 0)
                continue;
            // The side face's facing: outward from the shape where it was pressed out.
            float nx = -sample(gx, qx, qy), ny = -sample(gy, qx, qy);
            const float len = std::hypot(nx, ny);
            if (len > 1e-5f)
                nx /= len, ny /= len;
            else
                nx = -ox, ny = -oy, nx /= std::max(1e-3f, std::hypot(ox, oy)), ny /= std::max(1e-3f, std::hypot(ox, oy));
            const float nz = 0.35f, nn = std::sqrt(nx * nx + ny * ny + nz * nz);
            const float dx = nx / nn, dy = ny / nn, dz = nz / nn;
            const float diffuse = std::max(0.f, dx * lx + dy * ly + dz * lz);
            const float spec = shine * 1.2f * std::pow(std::max(0.f, dx * hx + dy * hy + dz * hz), 24.f);
            // The colour at the edge it came from (a little inside, past the edge's soft pixels).
            const int ex = std::clamp(int(qx - nx * 1.5f), 0, w - 1), ey = std::clamp(int(qy - ny * 1.5f), 0, h - 1);
            const Vec3 edge = ToVec(src[size_t(ey) * w + ex]);
            const Vec3 base = s.sides == 1 ? solid : s.sides == 2 ? Mix(edge, solid, bestT) : edge;
            const float light = (1 - shading * (1 - diffuse)) * (1 - fade * 0.6f * bestT);
            const Vec3 side{base.r * light + highlight.r * spec, base.g * light + highlight.g * spec, base.b * light + highlight.b * spec};
            // Behind the front face: what of the front is there stays on top.
            const Vec3 orig = ToVec(src[i]);
            const float oa = src[i].a / 255.f;
            const float under = cover * (1 - front);
            const Vec3 mixed = Mix(Mix(orig, side, oa > 0 ? cover : 1.f), orig, front);
            px[i] = ToRgba(mixed, uint8_t(std::lround(std::clamp(std::max(oa, front + under), 0.f, 1.f) * 255)));
        }
}

IRect ExtrudeLayer(Document& doc, const std::vector<Rgba>& original, const ExtrudeSettings& s)
{
    const int w = doc.Width(), h = doc.Height();
    std::vector<uint8_t> shape;
    if (doc.HasSelection()) {
        shape = doc.SelectionMask();
    } else {
        shape.resize(original.size());
        for (size_t i = 0; i < original.size(); ++i)
            shape[i] = original[i].a;
    }
    std::vector<Rgba> result = original;
    Extrude(result, w, h, shape, s);
    Layer& layer = doc.Current();
    if (layer.background)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = 255;
    if (layer.lockAlpha)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    doc.Invalidate(doc.Bounds());
    return doc.Bounds();
}

} // namespace pictur::doc
