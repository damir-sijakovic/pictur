// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Blend.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

namespace {

using Rgb = std::array<float, 3>;

// Hue/Saturation/Color/Luminance use the non-separable formulas (as in the W3C compositing spec),
// with luminance weights 0.3/0.59/0.11.
float Lum(const Rgb& c)
{
    return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
}

Rgb ClipColor(Rgb c)
{
    const float l = Lum(c);
    const float n = std::min({c[0], c[1], c[2]}), x = std::max({c[0], c[1], c[2]});
    for (float& v : c) {
        if (n < 0)
            v = l + (v - l) * l / (l - n);
        if (x > 1)
            v = l + (v - l) * (1 - l) / (x - l);
    }
    return c;
}

Rgb SetLum(Rgb c, float l)
{
    const float d = l - Lum(c);
    for (float& v : c)
        v += d;
    return ClipColor(c);
}

float Sat(const Rgb& c)
{
    return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]});
}

Rgb SetSat(Rgb c, float s)
{
    int mx = 0, mn = 0;
    for (int i = 1; i < 3; ++i) {
        if (c[i] > c[mx])
            mx = i;
        if (c[i] < c[mn])
            mn = i;
    }
    if (mx == mn)
        return {0, 0, 0};
    const int md = 3 - mx - mn;
    Rgb r{0, 0, 0};
    r[md] = (c[md] - c[mn]) * s / (c[mx] - c[mn]);
    r[mx] = s;
    return r;
}

float SoftLight(float b, float s)
{
    if (s <= 0.5f)
        return b - (1 - 2 * s) * b * (1 - b);
    const float d = b <= 0.25f ? ((16 * b - 12) * b + 4) * b : std::sqrt(b);
    return b + (2 * s - 1) * (d - b);
}

} // namespace

const char* BlendModeName(BlendMode mode)
{
    static const char* names[kBlendModeCount] = {"Normal", "Darken", "Lighten", "Hue", "Saturation", "Color", "Luminance", "Multiply", "Screen",
        "Dissolve", "Overlay", "Hard Light", "Soft Light", "Difference", "Dodge", "Burn", "Exclusion", "Grain Extract"};
    return names[int(mode)];
}

Rgb BlendColor(BlendMode mode, const Rgb& b, const Rgb& s)
{
    auto each = [&](auto f) { return Rgb{f(b[0], s[0]), f(b[1], s[1]), f(b[2], s[2])}; };
    switch (mode) {
    case BlendMode::Normal:
    case BlendMode::Dissolve: return s;
    case BlendMode::Darken: return each([](float x, float y) { return std::min(x, y); });
    case BlendMode::Lighten: return each([](float x, float y) { return std::max(x, y); });
    case BlendMode::Multiply: return each([](float x, float y) { return x * y; });
    case BlendMode::Screen: return each([](float x, float y) { return x + y - x * y; });
    case BlendMode::Overlay: return each([](float x, float y) { return x <= .5f ? 2 * x * y : 1 - 2 * (1 - x) * (1 - y); });
    case BlendMode::HardLight: return each([](float x, float y) { return y <= .5f ? 2 * x * y : 1 - 2 * (1 - x) * (1 - y); });
    case BlendMode::SoftLight: return each(SoftLight);
    case BlendMode::Difference: return each([](float x, float y) { return std::fabs(x - y); });
    case BlendMode::Exclusion: return each([](float x, float y) { return x + y - 2 * x * y; });
    case BlendMode::GrainExtract: return each([](float x, float y) { return std::clamp(x - y + 0.5f, 0.f, 1.f); });
    case BlendMode::Dodge: return each([](float x, float y) { return x <= 0 ? 0.f : (y >= 1 ? 1.f : std::min(1.f, x / (1 - y))); });
    case BlendMode::Burn: return each([](float x, float y) { return x >= 1 ? 1.f : (y <= 0 ? 0.f : 1 - std::min(1.f, (1 - x) / y)); });
    case BlendMode::Hue: return SetLum(SetSat(s, Sat(b)), Lum(b));
    case BlendMode::Saturation: return SetLum(SetSat(b, Sat(s)), Lum(b));
    case BlendMode::Color: return SetLum(s, Lum(b));
    case BlendMode::Luminance: return SetLum(b, Lum(s));
    }
    return s;
}

} // namespace pictur::doc
