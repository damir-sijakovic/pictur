// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Glass.hpp"

#include "doc/BevelAdvanced.hpp"
#include "doc/EffectKit.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

using namespace kit;

const char* GlassMapName(int index)
{
    static const char* const names[kGlassMaps] = {"Sky", "Studio", "Sunset", "Window"};
    return names[std::clamp(index, 0, kGlassMaps - 1)];
}

std::shared_ptr<const PatternImage> GlassMap(int index)
{
    static std::shared_ptr<const PatternImage> maps[kGlassMaps];
    index = std::clamp(index, 0, kGlassMaps - 1);
    if (maps[index])
        return maps[index];
    constexpr int n = 256;
    auto image = std::make_shared<PatternImage>();
    image->width = image->height = n;
    image->px.resize(size_t(n) * n);
    auto mix = [](Vec3 a, Vec3 b, float t) { return Mix(a, b, std::clamp(t, 0.f, 1.f)); };
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float u = (float(x) + 0.5f) / n, v = (float(y) + 0.5f) / n;
            Vec3 c;
            switch (index) {
            default: { // Sky: blue above, a bright horizon, dark ground; soft clouds
                const float cloud = Smoothstep(0.55f, 0.8f, ValueNoise(u * 6, v * 14, 11) * 0.6f + ValueNoise(u * 13, v * 29, 12) * 0.4f);
                c = v < 0.55f ? mix(Vec3{0.25f, 0.45f, 0.85f}, Vec3{0.85f, 0.92f, 1.f}, v / 0.55f) : mix(Vec3{0.45f, 0.4f, 0.3f}, Vec3{0.12f, 0.1f, 0.08f}, (v - 0.55f) / 0.45f);
                if (v < 0.5f)
                    c = mix(c, Vec3{1, 1, 1}, cloud * 0.8f);
                break;
            }
            case 1: { // Studio: dark, two soft boxes and a floor glow
                c = {0.12f, 0.12f, 0.13f};
                auto box = [&](float x0, float y0, float x1, float y1) {
                    const float dx = std::max({x0 - u, 0.f, u - x1}), dy = std::max({y0 - v, 0.f, v - y1});
                    return std::exp(-(dx * dx + dy * dy) / 0.0015f);
                };
                c = mix(c, Vec3{1, 1, 1}, box(0.1f, 0.08f, 0.38f, 0.3f) + box(0.68f, 0.12f, 0.9f, 0.45f) * 0.8f);
                c = mix(c, Vec3{0.5f, 0.5f, 0.55f}, Smoothstep(0.7f, 1.f, v) * 0.6f);
                break;
            }
            case 2: { // Sunset: purple to orange, a low sun, dark sea
                c = v < 0.6f ? mix(Vec3{0.3f, 0.15f, 0.45f}, Vec3{1.f, 0.55f, 0.2f}, v / 0.6f) : mix(Vec3{0.25f, 0.12f, 0.15f}, Vec3{0.05f, 0.03f, 0.08f}, (v - 0.6f) / 0.4f);
                const float sun = std::hypot(u - 0.62f, (v - 0.52f) * 1.2f);
                c = mix(c, Vec3{1.f, 0.95f, 0.7f}, Smoothstep(0.09f, 0.06f, sun) + 0.4f * std::exp(-sun * sun / 0.02f));
                break;
            }
            case 3: { // Window: a bright window of four panes in a dim room
                c = {0.2f, 0.18f, 0.16f};
                const bool glass = u > 0.2f && u < 0.8f && v > 0.12f && v < 0.7f && std::fabs(u - 0.5f) > 0.02f && std::fabs(v - 0.41f) > 0.02f;
                if (glass)
                    c = mix(Vec3{0.8f, 0.9f, 1.f}, Vec3{1, 1, 1}, 1 - v);
                break;
            }
            }
            image->px[size_t(y) * n + x] = ToRgba(c, 255);
        }
    maps[index] = image;
    return image;
}

const char* GlassPresetName(int index)
{
    static const char* const names[kGlassPresets] = {"Aqua", "Clear", "Ruby", "Emerald", "Amber", "Smoky", "Ice", "Water Drop", "Black Onyx",
        "Frosted"};
    return names[std::clamp(index, 0, kGlassPresets - 1)];
}

GlassSettings GlassPreset(int index, int* map)
{
    auto c = [](unsigned rgb) { return Rgba{uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), 255}; };
    GlassSettings s;
    int m = -1;
    switch (index) {
    default: // Aqua: the defaults
        break;
    case 1: // Clear
        s.color = c(0xC8C8C8), s.opacity = 0, s.tinting = 0, s.refraction = 50, s.caustic = 30, s.shadowGlow = 10;
        m = 0, s.reflectionStrength = 25;
        break;
    case 2: // Ruby
        s.color = c(0xE00010), s.opacity = 45, s.tinting = 100, s.refraction = 50, s.innerShadow = 80, s.caustic = 60, s.shadowGlow = 45;
        break;
    case 3: // Emerald
        s.color = c(0x10B050), s.opacity = 40, s.tinting = 90, s.refraction = 50, s.innerShadow = 75, s.caustic = 55, s.shadowGlow = 40;
        break;
    case 4: // Amber
        s.color = c(0xE09020), s.opacity = 35, s.tinting = 85, s.refraction = 40, s.caustic = 60, s.shadowGlow = 50;
        m = 2, s.reflectionStrength = 15;
        break;
    case 5: // Smoky
        s.color = c(0x404048), s.opacity = 45, s.tinting = 70, s.refraction = 40, s.innerShadow = 70, s.caustic = 15, s.shadowGlow = 0;
        m = 1, s.reflectionStrength = 30;
        break;
    case 6: // Ice
        s.color = c(0xD8F0FF), s.opacity = 35, s.tinting = 30, s.refraction = 70, s.smoothness = 15, s.highlightSize = 80;
        m = 0, s.reflectionStrength = 20, s.reflectionBlur = 30;
        break;
    case 7: // Water Drop: thin and very clear, strongly bent, lit from the top
        s.color = c(0xA4CDE3), s.opacity = 10, s.tinting = 40, s.refraction = 100, s.width = 30, s.innerShadow = 50, s.caustic = 50;
        s.direction = 0, s.inclination = 40, s.shadowOffset = 5;
        break;
    case 8: // Black Onyx: opaque, mirror-like
        s.color = c(0x101012), s.opacity = 100, s.tinting = 100, s.refraction = 0, s.innerShadow = 40, s.caustic = 0, s.shadowGlow = 0;
        s.highlight = 90, s.highlightSize = 70, m = 1, s.reflectionStrength = 45, s.reflectionBlur = 5;
        break;
    case 9: // Frosted: milky, soft
        s.color = c(0xF0F4F8), s.opacity = 55, s.tinting = 20, s.refraction = 30, s.smoothness = 60, s.highlight = 40, s.highlightSize = 20;
        s.caustic = 20, s.shadowOpacity = 40;
        break;
    }
    if (map)
        *map = m;
    return s;
}

void Glass(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const GlassSettings& s)
{
    const int w = width, h = height;
    if (w < 1 || h < 1 || shape.size() != px.size())
        return;
    const std::vector<Rgba> src = px;

    // The shape, its corners rounded (blurred, then cut at half).
    Plane m(px.size());
    for (size_t i = 0; i < m.size(); ++i)
        m[i] = shape[i] / 255.f;
    Blur(m, w, h, float(std::clamp(s.roundCorners, 0, 100)) * 0.15f);

    // Distances to the edge inside (the image's border counts as outside) and outside the shape.
    const int pw = w + 2, ph = h + 2;
    std::vector<uint8_t> outsideFeature(size_t(pw) * ph, 1), insideFeature(size_t(pw) * ph, 0);
    bool any = false;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool in = m[size_t(y) * w + x] >= 0.5f;
            any = any || in;
            outsideFeature[size_t(y + 1) * pw + x + 1] = in ? 0 : 1;
            insideFeature[size_t(y + 1) * pw + x + 1] = in ? 1 : 0;
        }
    if (!any)
        return;
    std::vector<float> dIn, dOut;
    std::vector<int> nearIn, nearOut;
    DistanceTransform(outsideFeature, pw, ph, dIn, nearIn);
    DistanceTransform(insideFeature, pw, ph, dOut, nearOut);
    auto at = [&](const std::vector<float>& d, int x, int y) { return d[size_t(y + 1) * pw + x + 1]; };

    // The glass's surface: the profile across the bevel, flat on top inside it.
    const float bw = float(std::max(1, s.width));
    const float lift = bw * 0.7f;
    const std::vector<ProfilePoint> profile = BevelProfile(s.profile);
    std::vector<float> lut(257);
    for (int i = 0; i <= 256; ++i)
        lut[size_t(i)] = EvaluateProfile(profile, float(i) / 256);
    auto shapeAt = [&](float u) { return lut[size_t(std::clamp(int(std::lround(u * 256)), 0, 256))]; };
    Plane relief(px.size(), 0.f);
    std::vector<uint8_t> glass(px.size(), 0);
    Plane cover(px.size(), 0.f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            const bool in = m[i] >= 0.5f;
            float u;
            if (!s.outside) {
                u = in ? 1 - std::clamp((at(dIn, x, y) - 0.5f) / bw, 0.f, 1.f) : 1.f;
                glass[i] = in || shape[i] > 0;
                cover[i] = in ? 1.f : std::clamp(m[i] * 2, 0.f, 1.f);
            } else {
                u = in ? 0.f : std::clamp((at(dOut, x, y) - 0.5f) / bw, 0.f, 1.f);
                glass[i] = in || shape[i] > 0 || at(dOut, x, y) <= bw + 1;
                cover[i] = in ? 1.f : std::clamp(bw + 0.5f - at(dOut, x, y), 0.f, 1.f);
            }
            relief[i] = shapeAt(u) * lift;
        }
    Blur(relief, w, h, 0.6f + float(std::clamp(s.smoothness, 0, 100)) * 0.06f);
    Plane gx, gy;
    Gradient(relief, w, h, gx, gy);

    // The glass's own box (the reflection map is laid over it).
    int bx0 = w, by0 = h, bx1 = 0, by1 = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (glass[size_t(y) * w + x])
                bx0 = std::min(bx0, x), by0 = std::min(by0, y), bx1 = std::max(bx1, x + 1), by1 = std::max(by1, y + 1);
    const float boxW = float(std::max(1, bx1 - bx0)), boxH = float(std::max(1, by1 - by0));

    // The light: towards it (lx, ly, lz); the half vector for highlights.
    const float da = float(s.direction) * std::numbers::pi_v<float> / 180, ia = float(std::clamp(s.inclination, 1, 90)) * std::numbers::pi_v<float> / 180;
    const float lx = std::sin(da) * std::cos(ia), ly = -std::cos(da) * std::cos(ia), lz = std::sin(ia);
    const float hn = std::sqrt(lx * lx + ly * ly + (lz + 1) * (lz + 1));
    const float hx = lx / hn, hy = ly / hn, hz = (lz + 1) / hn;
    const float shine = float(std::clamp(s.highlight, 0, 100)) / 100 * 1.6f;
    const float power = 8 + float(100 - std::clamp(s.highlightSize, 0, 100)) * 1.5f;
    const Vec3 hiColor = ToVec(s.highlightColor), tint = ToVec(s.color);
    const float opacity = float(std::clamp(s.opacity, 0, 100)) / 100, tinting = float(std::clamp(s.tinting, 0, 100)) / 100;
    const float refract = float(std::clamp(s.refraction, 0, 100)) / 100 * bw * 0.9f;
    const float innerShadow = float(std::clamp(s.innerShadow, 0, 100)) / 100, caustic = float(std::clamp(s.caustic, 0, 100)) / 100;

    // Inner shadow: the shape's soft edge, shifted towards the light; where it is missing, the glass is darker.
    Plane inner = m;
    Blur(inner, w, h, bw * 0.25f + 1);
    const float shift = bw * 0.35f, planar = std::max(1e-3f, std::hypot(lx, ly));
    const float sdx = lx / planar * shift, sdy = ly / planar * shift;
    auto sample = [&](const Plane& p, float x, float y) {
        x = std::clamp(x, 0.f, float(w - 1)), y = std::clamp(y, 0.f, float(h - 1));
        const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = x - float(x0), fy = y - float(y0);
        return (p[size_t(y0) * w + x0] * (1 - fx) + p[size_t(y0) * w + x1] * fx) * (1 - fy) + (p[size_t(y1) * w + x0] * (1 - fx) + p[size_t(y1) * w + x1] * fx) * fy;
    };
    // What lies under the glass at a point (premultiplied bilinear; transparent spots give nothing).
    auto under = [&](float x, float y, Vec3& c) {
        x = std::clamp(x, 0.f, float(w - 1)), y = std::clamp(y, 0.f, float(h - 1));
        const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = x - float(x0), fy = y - float(y0);
        float r = 0, g = 0, b = 0, a = 0;
        for (const auto& [xx, yy, k] : {std::tuple{x0, y0, (1 - fx) * (1 - fy)}, {x1, y0, fx * (1 - fy)}, {x0, y1, (1 - fx) * fy}, {x1, y1, fx * fy}}) {
            const Rgba p = src[size_t(yy) * w + xx];
            const float pa = p.a / 255.f * k;
            r += p.r * pa, g += p.g * pa, b += p.b * pa, a += pa;
        }
        if (a < 1e-3f)
            return false;
        c = {r / a / 255, g / a / 255, b / a / 255};
        return true;
    };

    // The reflection map, blurred as asked (at its own size).
    std::vector<Rgba> map;
    int mw = 0, mh = 0;
    const float reflect = s.reflection && !s.reflection->Empty() ? float(std::clamp(s.reflectionStrength, 0, 100)) / 100 : 0.f;
    if (reflect > 0) {
        mw = s.reflection->width, mh = s.reflection->height;
        map = s.reflection->px;
        if (s.reflectionBlur > 0)
            map = BlurColor(map, mw, mh, float(std::clamp(s.reflectionBlur, 0, 100)) / 100 * float(std::max(mw, mh)) * 0.06f);
    }
    auto mapAt = [&](float u, float v) {
        const int x = std::clamp(int(u * float(mw)), 0, mw - 1), y = std::clamp(int(v * float(mh)), 0, mh - 1);
        return ToVec(map[size_t(y) * mw + x]);
    };

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if (!glass[i])
                continue;
            const float nx = -gx[i], ny = -gy[i], inv = 1 / std::sqrt(nx * nx + ny * ny + 1);
            const float ux = nx * inv, uy = ny * inv, uz = inv; // the surface's normal
            const bool in = m[i] >= 0.5f;

            // What is seen through it: bent by the slope (an outside bevel shows the nearest edge's colour).
            Vec3 c = ToVec(src[i]);
            float sx = float(x) - ux * refract, sy = float(y) - uy * refract;
            if (!in && s.outside) {
                const int ni = nearOut[size_t(y + 1) * pw + x + 1];
                if (ni >= 0) {
                    const int ex = ni % pw - 1, ey = ni / pw - 1;
                    sx += float(ex - x), sy += float(ey - y);
                }
            }
            if (!under(sx, sy, c) && src[i].a == 0)
                c = tint;
            // Tinted (multiplied by the glass colour), then the glass's own colour over it.
            c = Mix(c, Vec3{c.r * tint.r, c.g * tint.g, c.b * tint.b}, tinting);
            c = Mix(c, tint, opacity);
            // Soft lighting of the glass body, the inner shadow, and the light gathered on the far side.
            const float diffuse = std::max(0.f, ux * lx + uy * ly + uz * lz);
            c = Mix(c, Vec3{c.r * diffuse / std::max(0.2f, lz), c.g * diffuse / std::max(0.2f, lz), c.b * diffuse / std::max(0.2f, lz)}, 0.35f);
            const float shade = innerShadow * 0.75f * (1 - std::clamp(sample(inner, float(x) + sdx, float(y) + sdy), 0.f, 1.f));
            c = {c.r * (1 - shade), c.g * (1 - shade), c.b * (1 - shade)};
            const float away = std::max(0.f, -(ux * lx + uy * ly)) / planar;
            const Vec3 glow = Mix(tint, Vec3{1, 1, 1}, 0.45f);
            c = {c.r + glow.r * caustic * away * 0.6f, c.g + glow.g * caustic * away * 0.6f, c.b + glow.b * caustic * away * 0.6f};
            // Reflections and highlights, stronger where the surface is seen at a slant (Schlick).
            const float fresnel = 0.04f + 0.96f * std::pow(1 - uz, 5.f);
            if (reflect > 0) {
                const Vec3 r = mapAt((float(x) - float(bx0)) / boxW * 0.6f + 0.2f + ux * 0.35f, (float(y) - float(by0)) / boxH * 0.6f + 0.2f + uy * 0.35f);
                c = Mix(c, r, std::clamp(reflect * (0.6f + 0.8f * fresnel), 0.f, 1.f));
            }
            const float spec = shine * std::pow(std::max(0.f, ux * hx + uy * hy + uz * hz), power) + fresnel * 0.5f * shine;
            c = {c.r + hiColor.r * spec, c.g + hiColor.g * spec, c.b + hiColor.b * spec};

            const float oa = src[i].a / 255.f;
            const float k = cover[i];
            const Vec3 out = Mix(oa > 0 ? ToVec(src[i]) : c, c, k);
            const float alpha = s.outside ? std::max(oa, k) : std::max(oa * (in ? 1.f : k), 0.f);
            px[i] = ToRgba(out, uint8_t(std::lround(std::clamp(alpha, 0.f, 1.f) * 255)));
        }

    // The drop shadow behind it, away from the light, lighter and coloured where the glass lets light through.
    const float shadowOpacity = float(std::clamp(s.shadowOpacity, 0, 100)) / 100;
    if (shadowOpacity > 0) {
        Plane sh(px.size());
        for (size_t i = 0; i < sh.size(); ++i)
            sh[i] = glass[i] ? std::max(cover[i], m[i]) : 0.f;
        const float off = float(std::max(0, s.shadowOffset));
        Blur(sh, w, h, 1 + off * 0.5f + bw * 0.1f);
        const float ox = -lx / planar * off, oy = -ly / planar * off;
        const float through = 0.55f + 0.45f * opacity, glowAmount = float(std::clamp(s.shadowGlow, 0, 100)) / 100;
        const Vec3 shadowColor = Mix(Vec3{0, 0, 0}, Vec3{tint.r * 0.7f, tint.g * 0.7f, tint.b * 0.7f}, glowAmount);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                const float a = shadowOpacity * through * sample(sh, float(x) - ox, float(y) - oy);
                if (a <= 1e-3f)
                    continue;
                // Under what is there.
                const Vec3 top = ToVec(px[i]);
                const float ta = px[i].a / 255.f, na = ta + a * (1 - ta);
                const Vec3 out{(top.r * ta + shadowColor.r * a * (1 - ta)) / na, (top.g * ta + shadowColor.g * a * (1 - ta)) / na,
                    (top.b * ta + shadowColor.b * a * (1 - ta)) / na};
                px[i] = ToRgba(out, uint8_t(std::lround(std::clamp(na, 0.f, 1.f) * 255)));
            }
    }
}

IRect GlassLayer(Document& doc, const std::vector<Rgba>& original, const GlassSettings& s)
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
    Glass(result, doc.Width(), doc.Height(), shape, s);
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
