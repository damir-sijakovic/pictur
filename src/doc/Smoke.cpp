// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Smoke.hpp"

#include "doc/EffectKit.hpp"
#include "doc/PerspectiveShadow.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

using namespace kit;

const char* SmokePresetName(int index)
{
    static const char* const names[kSmokePresets] = {"Cigarette", "Candle", "Smokestack", "House Fire", "Steam", "Purple Haze", "Rocket Trail",
        "Breeze", "Dark Billow", "Ghostly Tendrils"};
    return names[std::clamp(index, 0, kSmokePresets - 1)];
}

SmokeSettings SmokePreset(int index, int scale)
{
    auto c = [](unsigned rgb) { return Rgba{uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), 255}; };
    const float k = float(std::clamp(scale, 20, 2000));
    auto px = [&](float f) { return std::max(2, int(std::lround(k * f))); };
    SmokeSettings s;
    switch (index) {
    default: // Cigarette: thin wandering wisps
        s.length = px(1.6f), s.puffSize = px(0.12f), s.expansion = 25, s.waver = 70, s.roughness = 45, s.opacity = 75;
        s.color = c(0xD8D8DC), s.soot = 15;
        break;
    case 1: // Candle: a narrow, straight dark curl
        s.length = px(1.3f), s.puffSize = px(0.08f), s.expansion = 10, s.waver = 55, s.roughness = 30, s.opacity = 70;
        s.color = c(0xB0B0B4), s.soot = 40;
        break;
    case 2: // Smokestack: billowing grey, leaning with the wind
        s.type = 1, s.direction = 30, s.length = px(2.f), s.puffSize = px(0.35f), s.expansion = 45, s.waver = 30, s.roughness = 55;
        s.opacity = 90, s.color = c(0x9A9A9A), s.soot = 50;
        break;
    case 3: // House Fire: dense black billows lit orange from below
        s.type = 1, s.length = px(2.2f), s.puffSize = px(0.4f), s.expansion = 60, s.waver = 25, s.roughness = 65, s.opacity = 95;
        s.color = c(0x2A2624), s.soot = 70, s.lightDirection = 180, s.lightStrength = 80, s.lightColor = c(0xFF8030);
        break;
    case 4: // Steam: white, quick to fade, rising straight
        s.length = px(1.f), s.puffSize = px(0.2f), s.expansion = 40, s.waver = 30, s.roughness = 35, s.opacity = 60;
        s.color = c(0xFFFFFF), s.soot = 0, s.lightStrength = 30;
        break;
    case 5: // Purple Haze
        s.type = 1, s.length = px(1.6f), s.puffSize = px(0.3f), s.expansion = 70, s.waver = 45, s.roughness = 50, s.opacity = 75;
        s.color = c(0xA060D0), s.soot = 25, s.lightColor = c(0xFFC8FF);
        break;
    case 6: // Rocket Trail: billowing, pouring downward
        s.type = 1, s.direction = 180, s.length = px(2.4f), s.puffSize = px(0.3f), s.expansion = 55, s.waver = 15, s.roughness = 60;
        s.opacity = 90, s.color = c(0xE8E4DC), s.soot = 30, s.fromBottom = true;
        break;
    case 7: // Breeze: wisps blown off to the right
        s.direction = 70, s.length = px(1.8f), s.puffSize = px(0.15f), s.expansion = 35, s.waver = 50, s.roughness = 50, s.opacity = 70;
        s.color = c(0xE0E0E0), s.soot = 15;
        break;
    case 8: // Dark Billow
        s.type = 1, s.length = px(1.8f), s.puffSize = px(0.45f), s.expansion = 50, s.waver = 20, s.roughness = 70, s.opacity = 95;
        s.color = c(0x3C3C40), s.soot = 80, s.layered = true;
        break;
    case 9: // Ghostly Tendrils: pale, layered, covering the shape
        s.length = px(1.4f), s.puffSize = px(0.1f), s.expansion = 30, s.waver = 80, s.roughness = 60, s.opacity = 65;
        s.color = c(0xE8F0FF), s.soot = 10, s.layered = true, s.fromBottom = true;
        break;
    }
    return s;
}

namespace {

// One smoke's density (0..1) over the image: the shape's copies along the flow, then churned and textured.
Plane SmokeDensity(const Plane& shape, int w, int h, const SmokeSettings& s, uint32_t seed, const IRect& region)
{
    const float rad = float(s.direction) * std::numbers::pi_v<float> / 180;
    const float dx = std::sin(rad), dy = -std::cos(rad); // the flow
    const float nx = -dy, ny = dx;                       // across it
    const float length = float(std::max(4, s.length)), puff = float(std::max(2, s.puffSize));

    // The shape's middle (the column widens about it).
    double cx = 0, cy = 0, cw = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (const float a = shape[size_t(y) * w + x]; a > 0)
                cx += x * a, cy += y * a, cw += a;
    if (cw <= 0)
        return Plane(shape.size(), 0.f);
    const float mx = float(cx / cw), my = float(cy / cw);

    // The shape blurred at a few sizes; a step takes the size it has grown to.
    const float maxSigma = puff * 0.2f + puff * 0.9f;
    std::vector<float> sigmas{0.f};
    for (float sg = 1.5f; sg < maxSigma * 1.5f; sg *= 2)
        sigmas.push_back(sg);
    // Each level brought back to full strength at its core: a thin shape blurred keeps its density as it spreads.
    std::vector<Plane> levels(sigmas.size(), shape);
    for (size_t l = 1; l < levels.size(); ++l) {
        Blur(levels[l], w, h, sigmas[l]);
        const float peak = *std::max_element(levels[l].begin(), levels[l].end());
        if (peak > 1e-4f)
            for (float& v : levels[l])
                v = std::min(1.f, v / peak);
    }
    auto sample = [&](const Plane& p, float x, float y) {
        if (x < 0 || y < 0 || x > float(w - 1) || y > float(h - 1))
            return 0.f;
        const int x0 = std::min(int(x), w - 2 < 0 ? 0 : w - 2), y0 = std::min(int(y), h - 2 < 0 ? 0 : h - 2);
        const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = x - float(x0), fy = y - float(y0);
        return (p[size_t(y0) * w + x0] * (1 - fx) + p[size_t(y0) * w + x1] * fx) * (1 - fy) + (p[size_t(y1) * w + x0] * (1 - fx) + p[size_t(y1) * w + x1] * fx) * fy;
    };

    // The steps: how far along (0..1), where the copy is, how wide, how blurred and how dense.
    const int steps = std::clamp(int(length / 3), 10, 96);
    struct Step {
        float t, ox, oy, spread;
        size_t level;
        float mixLevel, weight;
    };
    std::vector<Step> plan;
    const float expansion = float(std::clamp(s.expansion, 0, 100)) / 100 * 2.5f;
    const float waver = float(std::clamp(s.waver, 0, 100)) / 100 * length * 0.45f;
    for (int k = 0; k < steps; ++k) {
        const float t = (float(k) + 0.5f) / float(steps);
        // Swaying: slow noise across the flow, growing with the distance.
        const float sway = ((ValueNoise(t * 2.5f, 0.5f, seed + 17) - 0.5f) * 2.4f * waver + (ValueNoise(t * 6.f, 2.5f, seed + 29) - 0.5f) * waver * 0.5f) *
                           std::pow(t, 1.2f);
        const float sigma = puff * 0.2f + t * puff * 0.9f;
        size_t l = 0;
        while (l + 1 < sigmas.size() && sigmas[l + 1] <= sigma)
            ++l;
        const float f = l + 1 < sigmas.size() ? (sigma - sigmas[l]) / (sigmas[l + 1] - sigmas[l]) : 0.f;
        plan.push_back({t, dx * t * length + nx * sway, dy * t * length + ny * sway, 1 + expansion * t, l, std::clamp(f, 0.f, 1.f),
            // Wisps thin out from the start; billows stay dense longer.
            s.type == 0 ? std::pow(1 - t, 1.1f) : 1 - Smoothstep(0.25f, 1.f, t)});
    }

    // Density (and how far along it is, for the churning): the strongest of the steps covering the pixel, so it does
    // not depend on how thick the shape is along the flow.
    Plane density(shape.size(), 0.f), along(shape.size(), 0.f);
    for (int y = region.y0; y < region.y1; ++y)
        for (int x = region.x0; x < region.x1; ++x) {
            float best = 0, bestT = 0;
            for (const Step& st : plan) {
                // Back to the shape: undo the move, then the widening across the flow.
                const float px0 = float(x) - st.ox - mx, py0 = float(y) - st.oy - my;
                const float u = px0 * dx + py0 * dy, v = (px0 * nx + py0 * ny) / st.spread;
                const float qx = mx + u * dx + v * nx, qy = my + u * dy + v * ny;
                float a = sample(levels[st.level], qx, qy);
                if (st.mixLevel > 0 && st.level + 1 < levels.size())
                    a += (sample(levels[st.level + 1], qx, qy) - a) * st.mixLevel;
                a *= st.weight / std::sqrt(st.spread);
                if (a > best)
                    best = a, bestT = st.t;
            }
            const size_t i = size_t(y) * w + x;
            density[i] = std::clamp(best * 1.15f, 0.f, 1.f);
            along[i] = bestT;
        }

    // Churned (domain warping, stronger further up) and textured.
    const float rough = float(std::clamp(s.roughness, 0, 100)) / 100;
    auto fbm = [&](float x, float y, uint32_t sd, int octaves) {
        float v = 0, a = 0.5f, f = 1;
        for (int o = 0; o < octaves; ++o, a *= 0.5f, f *= 2.03f)
            v += a * ValueNoise(x * f, y * f, sd + uint32_t(o) * 101);
        return v;
    };
    Plane out(shape.size(), 0.f);
    const float warp = (0.15f + rough) * (puff * 2.5f + length * 0.12f);
    for (int y = region.y0; y < region.y1; ++y)
        for (int x = region.x0; x < region.x1; ++x) {
            const size_t i = size_t(y) * w + x;
            const float t = along[i];
            // Flow coordinates: along (u) and across (v) the column, measured from the shape's middle.
            const float rx = float(x) - mx, ry = float(y) - my;
            const float u = rx * dx + ry * dy, v = rx * nx + ry * ny;
            const float wx = (fbm(u / (puff * 2.2f), v / (puff * 1.3f), seed + 3, 3) - 0.5f) * 2;
            const float wy = (fbm(u / (puff * 2.2f) + 31.7f, v / (puff * 1.3f) - 12.3f, seed + 5, 3) - 0.5f) * 2;
            const float amount = warp * (0.5f + t);
            // Swayed across the flow freely, but only pushed on along it: nothing is drawn back behind the source.
            const float across = wx * amount, back = std::min(0.f, wy * amount * 0.6f);
            const float d = sample(density, float(x) + nx * across + dx * back, float(y) + ny * across + dy * back);
            if (d <= 0.002f)
                continue;
            float tex;
            if (s.type == 0) {
                // Wisps: ridges stretched along the flow.
                // Wisps: soft ridges along the flow, curled by the same churning.
                const float n = fbm(v / (puff * 0.7f) + wx * (1.2f + rough * 1.5f), u / (puff * 2.f) + wy * 0.8f, seed + 7, 4);
                tex = 1 - std::fabs(n - 0.5f) * 2;
                tex = 0.3f + 0.7f * std::pow(std::clamp(tex, 0.f, 1.f), 1.2f + rough);
            } else {
                // Billows: round puffs (the noise folded into cauliflower shapes).
                float n = 0, a = 0.5f, f = 1;
                for (int o = 0; o < 4; ++o, a *= 0.5f, f *= 2.1f)
                    n += a * std::fabs(ValueNoise((v + wx * puff * 0.3f) / puff * f, (u + wy * puff * 0.3f) / puff * f, seed + 11 + uint32_t(o) * 7) * 2 - 1);
                tex = 0.35f + 0.65f * std::clamp(1 - n * (0.6f + rough * 0.6f), 0.f, 1.f);
            }
            // Smooth near the source, more textured as it rises.
            out[i] = std::clamp(d * (1 + (0.45f + 0.9f * tex - 1) * (0.35f + 0.65f * t)), 0.f, 1.f);
        }
    return out;
}

} // namespace

void Smoke(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape8, const SmokeSettings& s)
{
    const int w = width, h = height;
    if (w < 1 || h < 1 || shape8.size() != px.size())
        return;
    Plane shape(px.size());
    for (size_t i = 0; i < shape.size(); ++i)
        shape[i] = shape8[i] / 255.f;
    const IRect box = ShapeBox(shape8, w, h);

    // Where the smoke can reach: the shape's box carried along the flow, widened and swayed.
    const float rad = float(s.direction) * std::numbers::pi_v<float> / 180;
    const float length = float(std::max(4, s.length)), puff = float(std::max(2, s.puffSize));
    const float reach = float(std::max(box.W(), box.H())) * (0.6f + float(std::clamp(s.expansion, 0, 100)) / 100 * 1.5f) +
                        float(std::clamp(s.waver, 0, 100)) / 100 * length * 0.7f + float(std::clamp(s.roughness, 0, 100)) / 100 * (puff * 2 + length * 0.1f) +
                        puff * 4;
    const float ex = std::sin(rad) * length, ey = -std::cos(rad) * length;
    const IRect region = IRect{int(std::floor(std::min(float(box.x0), float(box.x0) + ex) - reach)), int(std::floor(std::min(float(box.y0), float(box.y0) + ey) - reach)),
                             int(std::ceil(std::max(float(box.x1), float(box.x1) + ex) + reach)), int(std::ceil(std::max(float(box.y1), float(box.y1) + ey) + reach))}
                             .Intersect({0, 0, w, h});
    if (region.Empty())
        return;

    // The light: from its direction, 40 degrees up.
    const float la = float(s.lightDirection) * std::numbers::pi_v<float> / 180, el = 40 * std::numbers::pi_v<float> / 180;
    const float lx = std::sin(la) * std::cos(el), ly = -std::cos(la) * std::cos(el), lz = std::sin(el);
    const float strength = float(std::clamp(s.lightStrength, 0, 100)) / 100, soot = float(std::clamp(s.soot, 0, 100)) / 100;
    const float opacity = float(std::clamp(s.opacity, 0, 100)) / 100;
    const Vec3 smokeColor = ToVec(s.color), lightColor = ToVec(s.lightColor);

    // Draws one smoke over px (front: over the shape too, fainter).
    const std::vector<Rgba> src = px;
    auto paint = [&](const Plane& density, float strengthOf, bool overShape) {
        Plane soft = density;
        Blur(soft, w, h, std::max(1.f, puff * 0.15f));
        Plane gx, gy;
        Gradient(soft, w, h, gx, gy);
        for (int y = region.y0; y < region.y1; ++y)
            for (int x = region.x0; x < region.x1; ++x) {
                const size_t i = size_t(y) * w + x;
                float d = density[i];
                if (d <= 0.002f)
                    continue;
                // Leaving the shape (not covering it), unless it starts from the bottom.
                if (!s.fromBottom)
                    d *= 1 - 0.9f * shape[i];
                // Lit by its own slope: the smoke's surface faces up out of the page where it is dense.
                const float sx = -gx[i] * 3, sy = -gy[i] * 3, inv = 1 / std::sqrt(sx * sx + sy * sy + 1);
                const float diffuse = std::max(0.f, (sx * lx + sy * ly + lz) * inv);
                const float lit = 0.85f + strength * 0.7f * (diffuse - 0.5f);
                Vec3 c{smokeColor.r * (lit * (1 - strength * 0.5f) + strength * 0.5f * lit * lightColor.r),
                    smokeColor.g * (lit * (1 - strength * 0.5f) + strength * 0.5f * lit * lightColor.g),
                    smokeColor.b * (lit * (1 - strength * 0.5f) + strength * 0.5f * lit * lightColor.b)};
                // A coloured light also glows through thin smoke.
                c = {c.r + lightColor.r * strength * 0.15f * diffuse, c.g + lightColor.g * strength * 0.15f * diffuse, c.b + lightColor.b * strength * 0.15f * diffuse};
                // Soot: thin edges darker, more contrast.
                const float dark = soot * 0.8f * (1 - d) * (1 - d);
                c = {c.r * (1 - dark), c.g * (1 - dark), c.b * (1 - dark)};
                const float a = std::clamp(d * opacity * strengthOf, 0.f, 1.f);
                const Vec3 under = ToVec(px[i]);
                const float ua = px[i].a / 255.f, oa = a + ua * (1 - a);
                Vec3 out{(c.r * a + under.r * ua * (1 - a)) / oa, (c.g * a + under.g * ua * (1 - a)) / oa, (c.b * a + under.b * ua * (1 - a)) / oa};
                float alpha = oa;
                // The shape in front of the smoke rising behind it.
                if (!overShape && s.keepShape && shape[i] > 0) {
                    const Vec3 o = ToVec(src[i]);
                    const float ka = src[i].a / 255.f * shape[i], na = ka + alpha * (1 - ka);
                    out = {(o.r * ka + out.r * alpha * (1 - ka)) / na, (o.g * ka + out.g * alpha * (1 - ka)) / na, (o.b * ka + out.b * alpha * (1 - ka)) / na};
                    alpha = na;
                }
                px[i] = ToRgba(out, uint8_t(std::lround(std::clamp(alpha, 0.f, 1.f) * 255)));
            }
    };
    paint(SmokeDensity(shape, w, h, s, s.seed, region), 1.f, false);
    if (s.layered) {
        SmokeSettings front = s;
        front.waver = std::min(100, s.waver + 15);
        front.length = int(float(s.length) * 0.8f);
        paint(SmokeDensity(shape, w, h, front, s.seed * 7919u + 13, region), 0.45f, true);
    }
}

IRect SmokeLayer(Document& doc, const std::vector<Rgba>& original, const SmokeSettings& s)
{
    std::vector<Rgba> result = original;
    Smoke(result, doc.Width(), doc.Height(), EffectShape(doc, original), s);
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
