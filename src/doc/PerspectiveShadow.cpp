// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/PerspectiveShadow.hpp"

#include "doc/EffectKit.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

using namespace kit;

IRect ShapeBox(const std::vector<uint8_t>& shape, int width, int height)
{
    int x0 = width, y0 = height, x1 = 0, y1 = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (shape[size_t(y) * width + x])
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
    return x1 > x0 ? IRect{x0, y0, x1, y1} : IRect{0, 0, width, height};
}

Quad DefaultShadowQuad(const IRect& box, int mode)
{
    if (mode == 0)
        return QuadFromRect(box);
    // On the floor behind it: the base stays at the shape's feet, the top lies back and to the right, half as tall.
    const float h = float(box.H()), lean = h * 0.45f, rise = h * 0.5f;
    return {PointF{float(box.x0) + lean, float(box.y1) - rise}, PointF{float(box.x1) + lean, float(box.y1) - rise},
        PointF{float(box.x1), float(box.y1)}, PointF{float(box.x0), float(box.y1)}};
}

const char* ShadowPresetName(int index)
{
    static const char* const names[kShadowPresets] = {"Floor, Behind Right", "Floor, Behind Left", "Floor, In Front", "Long Evening Shadow",
        "Drop Shadow", "Soft Drop Shadow", "Wall Shadow", "Reflection", "Glossy Floor"};
    return names[std::clamp(index, 0, kShadowPresets - 1)];
}

PerspectiveShadowSettings ShadowPreset(int index, const IRect& box)
{
    PerspectiveShadowSettings s;
    const float x0 = float(box.x0), x1 = float(box.x1), y0 = float(box.y0), y1 = float(box.y1), h = float(box.H()), w = float(box.W());
    auto floor = [&](float lean, float rise) {
        return Quad{PointF{x0 + lean, y1 - rise}, PointF{x1 + lean, y1 - rise}, PointF{x1, y1}, PointF{x0, y1}};
    };
    switch (index) {
    default: // Floor, Behind Right
        s.quad = DefaultShadowQuad(box, 1);
        break;
    case 1: // Floor, Behind Left
        s.quad = floor(-h * 0.45f, h * 0.5f);
        break;
    case 2: // Floor, In Front: the light behind the object, the shadow coming towards us
        s.quad = floor(h * 0.15f, -h * 0.35f);
        s.fadeOut = 40, s.perspectiveBlur = 8;
        break;
    case 3: // Long Evening Shadow: low sun, long and faint at the end
        s.quad = floor(h * 1.6f, h * 0.35f);
        s.opacity = 50, s.fadeOut = 85, s.perspectiveBlur = 20;
        break;
    case 4: // Drop Shadow
        s.mode = 0, s.quad = QuadFromRect(box), s.distance = std::max(4, int(std::lround(std::max(w, h) * 0.05f)));
        s.blur = 5, s.opacity = 60, s.perspectiveBlur = 0, s.fadeOut = 0;
        break;
    case 5: // Soft Drop Shadow: hovering higher, larger and softer
        s.mode = 0, s.distance = std::max(8, int(std::lround(std::max(w, h) * 0.1f)));
        s.quad = {PointF{x0 - w * 0.04f, y0 - h * 0.04f}, PointF{x1 + w * 0.04f, y0 - h * 0.04f}, PointF{x1 + w * 0.04f, y1 + h * 0.04f},
            PointF{x0 - w * 0.04f, y1 + h * 0.04f}};
        s.blur = 14, s.opacity = 45, s.perspectiveBlur = 0, s.fadeOut = 0;
        break;
    case 6: // Wall Shadow: upright on a wall behind, skewed by a light from the left
        s.quad = {PointF{x0 + w * 0.25f, y0 + h * 0.05f}, PointF{x1 + w * 0.25f, y0 + h * 0.05f}, PointF{x1 + w * 0.1f, y1 + h * 0.03f},
            PointF{x0 + w * 0.1f, y1 + h * 0.03f}};
        s.blur = 6, s.opacity = 50, s.perspectiveBlur = 6, s.fadeOut = 20;
        break;
    case 7: // Reflection: the shape mirrored below its base, fading out
        s.quad = {PointF{x0, y1 + h}, PointF{x1, y1 + h}, PointF{x1, y1}, PointF{x0, y1}};
        s.reflect = true, s.opacity = 55, s.blur = 0, s.perspectiveBlur = 4, s.fadeOut = 100;
        break;
    case 8: // Glossy Floor: a short, soft reflection
        s.quad = {PointF{x0, y1 + h * 0.6f}, PointF{x1, y1 + h * 0.6f}, PointF{x1, y1}, PointF{x0, y1}};
        s.reflect = true, s.opacity = 35, s.blur = 1, s.perspectiveBlur = 10, s.fadeOut = 100;
        break;
    }
    return s;
}

void PerspectiveShadow(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const PerspectiveShadowSettings& s)
{
    const int w = width, h = height;
    if (w < 1 || h < 1 || shape.size() != px.size())
        return;
    const IRect box = ShapeBox(shape, w, h);
    const std::vector<Rgba> src = px;

    // The box's place, moved as a whole.
    Quad q = s.quad;
    const float rad = float(s.direction) * std::numbers::pi_v<float> / 180;
    const float ox = std::sin(rad) * float(s.distance), oy = -std::cos(rad) * float(s.distance);
    for (PointF& p : q)
        p.x += ox, p.y += oy;
    const Mat3 inv = Inverse(SquareToQuad(q));
    const bool perspective = s.mode == 1;

    // The shadow, sharp: its coverage (and the shape's colours, premultiplied) at each pixel, and how far along it
    // the pixel is (0 at the base, 1 at the far end).
    Plane a(px.size(), 0.f), far(px.size(), 0.f), r, g, b;
    if (s.reflect)
        r.assign(px.size(), 0.f), g.assign(px.size(), 0.f), b.assign(px.size(), 0.f);
    const float bw = float(box.W()), bh = float(box.H());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double fx = x + 0.5, fy = y + 0.5;
            const double d = inv[6] * fx + inv[7] * fy + inv[8];
            if (std::abs(d) < 1e-12)
                continue;
            const float u = float((inv[0] * fx + inv[1] * fy + inv[2]) / d), v = float((inv[3] * fx + inv[4] * fy + inv[5]) / d);
            const size_t i = size_t(y) * w + x;
            far[i] = std::clamp(1 - v, 0.f, 1.f);
            if (u < -0.01f || v < -0.01f || u > 1.01f || v > 1.01f)
                continue;
            // The shape's pixel there (bilinear).
            const float sx = float(box.x0) + u * bw - 0.5f, sy = float(box.y0) + v * bh - 0.5f;
            const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
            const float tx = sx - float(x0), ty = sy - float(y0);
            float cover = 0, cr = 0, cg = 0, cb = 0;
            for (int k = 0; k < 4; ++k) {
                const int xx = x0 + (k & 1), yy = y0 + (k >> 1);
                if (xx < box.x0 || yy < box.y0 || xx >= box.x1 || yy >= box.y1)
                    continue;
                const float wt = (k & 1 ? tx : 1 - tx) * (k >> 1 ? ty : 1 - ty);
                const size_t j = size_t(yy) * w + xx;
                const float sa = shape[j] / 255.f * wt;
                cover += sa;
                if (s.reflect) {
                    const float pa = src[j].a / 255.f * sa;
                    cr += src[j].r / 255.f * pa, cg += src[j].g / 255.f * pa, cb += src[j].b / 255.f * pa;
                }
            }
            a[i] = cover;
            if (s.reflect)
                r[i] = cr, g[i] = cg, b[i] = cb;
        }

    // Blurred everywhere, and more towards the far end (two blurs mixed by the distance).
    const float sharpSigma = float(std::max(0, s.blur)) * 0.5f, farSigma = sharpSigma + (perspective ? float(std::max(0, s.perspectiveBlur)) * 0.5f : 0.f);
    auto blurred = [&](Plane p, float sigma) {
        if (sigma > 0.05f)
            Blur(p, w, h, sigma);
        return p;
    };
    auto spread = [&](Plane& p) {
        Plane nearP = blurred(p, sharpSigma);
        if (farSigma > sharpSigma + 0.05f) {
            const Plane farP = blurred(p, farSigma);
            for (size_t i = 0; i < p.size(); ++i)
                nearP[i] += (farP[i] - nearP[i]) * far[i];
        }
        p = std::move(nearP);
    };
    spread(a);
    if (s.reflect)
        spread(r), spread(g), spread(b);

    const float opacity = float(std::clamp(s.opacity, 0, 100)) / 100, fade = perspective ? float(std::clamp(s.fadeOut, 0, 100)) / 100 : 0.f;
    const Vec3 color = ToVec(s.color);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            float sa = std::clamp(a[i], 0.f, 1.f) * opacity * (1 - fade * far[i]);
            if (sa <= 1e-3f)
                continue;
            Vec3 c = color;
            if (s.reflect) {
                if (a[i] <= 1e-4f)
                    continue;
                c = {std::min(1.f, r[i] / a[i]), std::min(1.f, g[i] / a[i]), std::min(1.f, b[i] / a[i])};
            }
            // Over what is there; then the shape's own pixels back on top, unless it is to be shadowed too.
            const Vec3 d = ToVec(src[i]);
            const float da = src[i].a / 255.f, oa = sa + da * (1 - sa);
            Vec3 out{(c.r * sa + d.r * da * (1 - sa)) / oa, (c.g * sa + d.g * da * (1 - sa)) / oa, (c.b * sa + d.b * da * (1 - sa)) / oa};
            float alpha = oa;
            if (s.keepShape && shape[i]) {
                const float ka = da * shape[i] / 255.f, na = ka + oa * (1 - ka);
                out = {(d.r * ka + out.r * oa * (1 - ka)) / na, (d.g * ka + out.g * oa * (1 - ka)) / na, (d.b * ka + out.b * oa * (1 - ka)) / na};
                alpha = na;
            }
            px[i] = ToRgba(out, uint8_t(std::lround(std::clamp(alpha, 0.f, 1.f) * 255)));
        }
}

std::vector<uint8_t> EffectShape(const Document& doc, const std::vector<Rgba>& px)
{
    if (doc.HasSelection())
        return doc.SelectionMask();
    std::vector<uint8_t> shape(px.size());
    for (size_t i = 0; i < px.size(); ++i)
        shape[i] = px[i].a;
    return shape;
}

IRect PerspectiveShadowLayer(Document& doc, const std::vector<Rgba>& original, const PerspectiveShadowSettings& s)
{
    std::vector<Rgba> result = original;
    PerspectiveShadow(result, doc.Width(), doc.Height(), EffectShape(doc, original), s);
    Layer& layer = doc.Current();
    if (layer.background)
        for (Rgba& p : result)
            p.a = 255;
    if (layer.lockAlpha)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    doc.Invalidate(doc.Bounds());
    return doc.Bounds();
}

} // namespace pictur::doc
