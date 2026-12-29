// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/GradientGlow.hpp"

#include "doc/EffectKit.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

using namespace kit;

Rgba EvaluateGlow(const std::vector<GlowStop>& stops, float t)
{
    if (stops.empty())
        return {255, 255, 255, 0};
    if (t <= stops.front().position)
        return stops.front().color;
    if (t >= stops.back().position)
        return stops.back().color;
    size_t i = 1;
    while (i + 1 < stops.size() && stops[i].position < t)
        ++i;
    const GlowStop &a = stops[i - 1], &b = stops[i];
    const float f = b.position > a.position ? (t - a.position) / (b.position - a.position) : 1;
    auto mix = [f](uint8_t p, uint8_t q) { return uint8_t(std::lround(float(p) + (float(q) - float(p)) * f)); };
    return {mix(a.color.r, b.color.r), mix(a.color.g, b.color.g), mix(a.color.b, b.color.b), mix(a.color.a, b.color.a)};
}

const char* GlowPresetName(int index)
{
    static const char* const names[kGlowPresets] = {"Warm Glow", "Soft White", "Neon Tube", "Pink Neon", "Dark Aura", "Rainbow Halo",
        "Fire Aura", "Ice", "Toxic", "Inner Light", "Inner Shadow", "Ghost"};
    return names[std::clamp(index, 0, kGlowPresets - 1)];
}

GradientGlowSettings GlowPreset(int index)
{
    auto c = [](unsigned rgb, int a = 255) { return Rgba{uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), uint8_t(a)}; };
    GradientGlowSettings s;
    switch (index) {
    default: // Warm Glow: the defaults
        break;
    case 1: // Soft White
        s.radius = 16, s.softenCorners = 40;
        s.stops = {{0, c(0xFFFFFF, 230)}, {1, c(0xFFFFFF, 0)}};
        break;
    case 2: // Neon Tube: a white-hot core on the edge, blue around it
        s.type = 2, s.keepInside = false, s.radius = 12, s.softenCorners = 10, s.blend = 1;
        s.stops = {{0, c(0xFFFFFF)}, {0.25f, c(0x60E0FF)}, {0.6f, c(0x0080FF, 120)}, {1, c(0x0040FF, 0)}};
        break;
    case 3: // Pink Neon
        s.type = 2, s.keepInside = false, s.radius = 12, s.softenCorners = 10, s.blend = 1;
        s.stops = {{0, c(0xFFFFFF)}, {0.25f, c(0xFF60D0)}, {0.6f, c(0xFF0090, 120)}, {1, c(0xFF0060, 0)}};
        break;
    case 4: // Dark Aura
        s.radius = 30, s.softenCorners = 40, s.distortion = 35, s.lumpSize = 60;
        s.stops = {{0, c(0x000000, 230)}, {0.5f, c(0x401050, 150)}, {1, c(0x6020A0, 0)}};
        break;
    case 5: // Rainbow Halo
        s.radius = 30, s.softenCorners = 20;
        s.stops = {{0, c(0xFF0000)}, {0.17f, c(0xFF9000)}, {0.33f, c(0xFFF000)}, {0.5f, c(0x20E020)}, {0.67f, c(0x2080FF)},
            {0.84f, c(0x8020FF, 160)}, {1, c(0x8020FF, 0)}};
        break;
    case 6: // Fire Aura
        s.radius = 28, s.softenCorners = 30, s.distortion = 55, s.lumpSize = 35;
        s.stops = {{0, c(0xFFFFC0)}, {0.2f, c(0xFFE040)}, {0.5f, c(0xFF6000, 200)}, {1, c(0xA00000, 0)}};
        break;
    case 7: // Ice
        s.radius = 18, s.softenCorners = 30, s.distortion = 15, s.lumpSize = 20;
        s.stops = {{0, c(0xFFFFFF)}, {0.3f, c(0xB0F0FF, 220)}, {1, c(0x3070FF, 0)}};
        break;
    case 8: // Toxic
        s.radius = 24, s.softenCorners = 30, s.distortion = 45, s.lumpSize = 50;
        s.stops = {{0, c(0xE0FF60)}, {0.4f, c(0x60E000, 200)}, {1, c(0x006000, 0)}};
        break;
    case 9: // Inner Light
        s.type = 1, s.radius = 14, s.softenCorners = 30;
        s.stops = {{0, c(0xFFFFFF, 220)}, {1, c(0xFFFFFF, 0)}};
        break;
    case 10: // Inner Shadow
        s.type = 1, s.radius = 12, s.softenCorners = 30;
        s.stops = {{0, c(0x000000, 180)}, {1, c(0x000000, 0)}};
        break;
    case 11: // Ghost
        s.type = 2, s.keepInside = false, s.radius = 20, s.softenCorners = 40, s.distortion = 30, s.lumpSize = 70;
        s.stops = {{0, c(0xFFFFFF, 200)}, {0.5f, c(0xC0D0FF, 90)}, {1, c(0xA0B0FF, 0)}};
        break;
    }
    return s;
}

void GradientGlow(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const GradientGlowSettings& s)
{
    const int w = width, h = height;
    if (w < 1 || h < 1 || shape.size() != px.size() || s.stops.empty())
        return;
    const float radius = float(std::max(1, s.radius));

    // Signed distance from the outline: negative inside, positive outside; the edge pixels from their coverage.
    std::vector<uint8_t> in(px.size()), out(px.size());
    bool any = false;
    for (size_t i = 0; i < px.size(); ++i) {
        in[i] = shape[i] >= 128;
        out[i] = !in[i];
        any = any || in[i];
    }
    if (!any)
        return;
    std::vector<float> toIn, toOut;
    std::vector<int> nearest;
    DistanceTransform(in, w, h, toIn, nearest);
    DistanceTransform(out, w, h, toOut, nearest);
    const float far = radius * 2 + 4;
    Plane sd(px.size());
    for (size_t i = 0; i < px.size(); ++i) {
        const uint8_t a = shape[i];
        if (a > 0 && a < 255)
            sd[i] = 0.5f - a / 255.f;
        else
            sd[i] = in[i] ? -std::min(far, toOut[i] - 0.5f) : std::min(far, toIn[i] - 0.5f);
    }
    // Soften corners: the distance blurred, which rounds the outline's corners (both ways).
    if (s.softenCorners > 0)
        Blur(sd, w, h, float(std::clamp(s.softenCorners, 0, 100)) / 100.f * radius * 0.5f);

    // Lumps: the distance looked up a little to the side, by two smooth noise fields (three octaves each).
    const float amount = float(std::clamp(s.distortion, 0, 100)) / 100.f * radius * 0.8f;
    const float lump = 2.f + float(std::clamp(s.lumpSize, 0, 100)) / 100.f * (4.f + radius * 1.5f);
    auto fbm = [&](float x, float y, uint32_t seed) {
        float v = 0, a = 0.5f, f = 1;
        for (int o = 0; o < 3; ++o, a *= 0.5f, f *= 2)
            v += a * (ValueNoise(x * f, y * f, seed + uint32_t(o) * 131) - 0.5f);
        return v * 2.3f; // about -1..1
    };
    auto sample = [&](float x, float y) {
        x = std::clamp(x, 0.f, float(w - 1)), y = std::clamp(y, 0.f, float(h - 1));
        const int x0 = std::min(int(x), w - 1), y0 = std::min(int(y), h - 1);
        const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = x - float(x0), fy = y - float(y0);
        const float a = sd[size_t(y0) * w + x0], b = sd[size_t(y0) * w + x1], c = sd[size_t(y1) * w + x0], d = sd[size_t(y1) * w + x1];
        return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
    };

    const float opacity = float(std::clamp(s.opacity, 0, 100)) / 100.f;
    const std::vector<Rgba> src = px;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            float d = sd[i];
            if (amount > 0) {
                const float nx = float(x) / lump, ny = float(y) / lump;
                d = sample(float(x) + fbm(nx, ny, s.seed) * amount, float(y) + fbm(nx + 17.3f, ny - 9.1f, s.seed + 7919) * amount);
            }
            const float cover = shape[i] / 255.f;
            float t, weight;
            if (s.type == 1) { // inside: from the edge inward, only on the shape
                if (cover <= 0)
                    continue;
                t = std::clamp(-d / radius, 0.f, 1.f);
                weight = cover;
            } else { // outside (the shape filled with the edge colour) or both ways
                if (d >= radius)
                    continue;
                t = s.type == 2 ? std::min(1.f, std::fabs(d) / radius) : std::max(0.f, d) / radius;
                weight = std::clamp(radius - d, 0.f, 1.f); // a clean outer end
            }
            const Rgba g = EvaluateGlow(s.stops, t);
            const float ga = g.a / 255.f * opacity * weight;
            if (ga <= 0)
                continue;
            const Vec3 gc = ToVec(g), dc = ToVec(src[i]);
            const float da = src[i].a / 255.f;
            // Screen and Add light up what is there; over transparent pixels they are plain.
            Vec3 sc = gc;
            if (s.blend == 1)
                sc = Mix(gc, {1 - (1 - dc.r) * (1 - gc.r), 1 - (1 - dc.g) * (1 - gc.g), 1 - (1 - dc.b) * (1 - gc.b)}, da);
            else if (s.blend == 2)
                sc = Mix(gc, {std::min(1.f, dc.r + gc.r), std::min(1.f, dc.g + gc.g), std::min(1.f, dc.b + gc.b)}, da);
            const float oa = ga + da * (1 - ga);
            Vec3 r{(sc.r * ga + dc.r * da * (1 - ga)) / oa, (sc.g * ga + dc.g * da * (1 - ga)) / oa, (sc.b * ga + dc.b * da * (1 - ga)) / oa};
            float ra = oa;
            // Keep inside: the shape's own pixels on top again.
            if (s.keepInside && s.type != 1 && cover > 0) {
                const float ka = cover * da, na = ka + ra * (1 - ka);
                if (na > 0)
                    r = {(dc.r * ka + r.r * ra * (1 - ka)) / na, (dc.g * ka + r.g * ra * (1 - ka)) / na, (dc.b * ka + r.b * ra * (1 - ka)) / na};
                ra = na;
            }
            px[i] = ToRgba(r, uint8_t(std::lround(std::clamp(ra, 0.f, 1.f) * 255)));
        }
}

IRect GradientGlowLayer(Document& doc, const std::vector<Rgba>& original, const GradientGlowSettings& s)
{
    std::vector<uint8_t> shape;
    if (doc.HasSelection()) {
        shape = doc.SelectionMask();
    } else {
        shape.resize(original.size());
        for (size_t i = 0; i < original.size(); ++i)
            shape[i] = original[i].a;
    }
    std::vector<Rgba> result = original;
    GradientGlow(result, doc.Width(), doc.Height(), shape, s);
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
