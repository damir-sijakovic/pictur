// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/PhotoFix.hpp"

#include "doc/EffectKit.hpp"
#include "doc/Filter.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace pictur::doc {

using namespace kit;

namespace {

float ToLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float ToSrgb(float v)
{
    v = std::clamp(v, 0.f, 1.f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f;
}

const std::array<float, 256>& LinearTable()
{
    static const std::array<float, 256> table = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i)
            t[size_t(i)] = ToLinear(float(i) / 255);
        return t;
    }();
    return table;
}

// A black body's colour at 'kelvin' (sRGB 0..1), from Tanner Helland's curve fit of the CIE data.
Vec3 BlackBody(float kelvin)
{
    const float t = std::clamp(kelvin, 1000.f, 40000.f) / 100;
    const float r = t <= 66 ? 255 : 329.698727446f * std::pow(t - 60, -0.1332047592f);
    const float g = t <= 66 ? 99.4708025861f * std::log(t) - 161.1195681661f : 288.1221695283f * std::pow(t - 60, -0.0755148492f);
    const float b = t >= 66 ? 255 : t <= 19 ? 0 : 138.5177312231f * std::log(t - 10) - 305.0447927307f;
    return {std::clamp(r, 0.f, 255.f) / 255, std::clamp(g, 0.f, 255.f) / 255, std::clamp(b, 0.f, 255.f) / 255};
}

// The level (0..255) below which 'fraction' of the counted pixels lie.
int Percentile(const std::array<double, 256>& histogram, double fraction)
{
    double total = 0;
    for (double n : histogram)
        total += n;
    double seen = 0;
    for (int i = 0; i < 256; ++i) {
        seen += histogram[size_t(i)];
        if (seen >= total * fraction)
            return i;
    }
    return 255;
}

void ApplyTable(std::vector<Rgba>& px, const std::array<uint8_t, 256>& table)
{
    for (Rgba& p : px)
        p = {table[p.r], table[p.g], table[p.b], p.a};
}

} // namespace

void AutoColorBalance(std::vector<Rgba>& px, int width, int height, int strength, bool removeCast, int temperature)
{
    const auto& lin = LinearTable();
    // The cast: the average of the mid-tones (grey world), in linear light.
    double sum[3] = {};
    double n = 0;
    for (const Rgba& p : px) {
        if (p.a == 0)
            continue;
        const float y = Luma(ToVec(p));
        if (y < 0.05f || y > 0.95f)
            continue;
        sum[0] += lin[p.r];
        sum[1] += lin[p.g];
        sum[2] += lin[p.b];
        n += 1;
    }
    float gain[3] = {1, 1, 1};
    if (n > 0 && sum[0] > 0 && sum[1] > 0 && sum[2] > 0) {
        const double grey = (sum[0] + sum[1] + sum[2]) / 3;
        for (int c = 0; c < 3; ++c) {
            const float full = float(grey / sum[c]);
            gain[c] = removeCast ? full : 1 + (full - 1) * 0.5f;
        }
    }
    // The light's colour against daylight, lower temperatures warmer: a filter of a third of its strength, as a
    // photographer's warming or cooling filter (the full black-body colour would be far too strong).
    const Vec3 warm = BlackBody(float(std::clamp(temperature, 2500, 9300))), day = BlackBody(6500);
    auto ratio = [](float a, float b) { return std::pow(ToLinear(a) / std::max(1e-3f, ToLinear(b)), 0.33f); };
    const float tint[3] = {ratio(warm.r, day.r), ratio(warm.g, day.g), ratio(warm.b, day.b)};
    const float t = float(std::clamp(strength, 0, 100)) / 100;
    for (int c = 0; c < 3; ++c)
        gain[c] = 1 + (gain[c] * tint[c] - 1) * t;
    // As bright as before.
    const float y = 0.2126f * gain[0] + 0.7152f * gain[1] + 0.0722f * gain[2];
    std::array<uint8_t, 256> table[3];
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 256; ++i)
            table[c][size_t(i)] = uint8_t(std::lround(ToSrgb(lin[size_t(i)] * gain[c] / y) * 255));
    for (Rgba& p : px)
        p = {table[0][p.r], table[1][p.g], table[2][p.b], p.a};
}

void AutoContrast(std::vector<Rgba>& px, int width, int height, int bias, bool mild, int appearance)
{
    std::array<double, 256> histogram{};
    for (const Rgba& p : px)
        if (p.a > 0)
            histogram[size_t(std::clamp(int(Luma(ToVec(p)) * 255 + 0.5f), 0, 255))] += 1;
    int lo = Percentile(histogram, 0.005), hi = Percentile(histogram, 0.995);
    if (hi - lo < 10) {
        lo = 0;
        hi = 255;
    }
    static const float kGamma[] = {0.8f, 1.f, 1.25f};
    static const float kCurve[] = {-0.35f, 0.2f, 0.6f}; // flat lowers contrast, bold an S curve
    const float gamma = kGamma[std::clamp(bias, 0, 2)], curve = kCurve[std::clamp(appearance, 0, 2)];
    std::array<uint8_t, 256> table{};
    for (int i = 0; i < 256; ++i) {
        float v = std::clamp(float(i - lo) / float(hi - lo), 0.f, 1.f);
        v = std::pow(v, gamma);
        const float s = v * v * (3 - 2 * v);
        v = v + (s - v) * curve;
        if (mild)
            v = (v + float(i) / 255) / 2;
        table[size_t(i)] = uint8_t(std::clamp(int(std::lround(v * 255)), 0, 255));
    }
    ApplyTable(px, table);
}

void AutoSaturation(std::vector<Rgba>& px, int width, int height, int bias, int strength, bool skinTones)
{
    auto saturation = [](const Vec3& c) {
        const float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b});
        return mx > 0 ? (mx - mn) / mx : 0.f;
    };
    double total = 0, n = 0;
    for (const Rgba& p : px) {
        const Vec3 c = ToVec(p);
        if (p.a == 0 || std::max({c.r, c.g, c.b}) < 0.05f)
            continue;
        total += saturation(c);
        n += 1;
    }
    const float mean = n > 0 ? float(total / n) : 0.4f;
    static const float kTarget[] = {0.25f, 0.4f, 0.55f}, kPower[] = {0.4f, 0.7f, 1.f};
    const float factor = std::pow(std::clamp(kTarget[std::clamp(bias, 0, 2)] / std::max(mean, 0.02f), 0.5f, 2.5f), kPower[std::clamp(strength, 0, 2)]);
    for (Rgba& p : px) {
        const Vec3 c = ToVec(p);
        const float s = saturation(c);
        // Dull colours gain most (vibrance); skin tones (orange hues, moderate saturation) little.
        float k = factor > 1 ? 1 + (factor - 1) * (1 - s) : factor;
        if (skinTones) {
            const float mx = std::max({c.r, c.g, c.b});
            const bool skin = mx == c.r && c.g >= c.b && s > 0.12f && s < 0.65f && (c.g - c.b) / std::max(1e-3f, mx - c.b) < 0.75f;
            if (skin)
                k = 1 + (k - 1) * 0.3f;
        }
        const float y = Luma(c);
        p = ToRgba({y + (c.r - y) * k, y + (c.g - y) * k, y + (c.b - y) * k}, p.a);
    }
}

void Deinterlace(std::vector<Rgba>& px, int width, int height, bool keepOdd)
{
    // Lines counted from 1: the odd ones are rows 0, 2, 4 ...
    const int drop = keepOdd ? 1 : 0;
    const std::vector<Rgba> src = px;
    for (int y = drop; y < height; y += 2) {
        const int above = y - 1 >= 0 ? y - 1 : y + 1, below = y + 1 < height ? y + 1 : above;
        if (above < 0 || above >= height)
            continue;
        for (int x = 0; x < width; ++x) {
            const Rgba a = src[size_t(above) * width + x], b = src[size_t(below) * width + x];
            px[size_t(y) * width + x] = {uint8_t((a.r + b.r + 1) / 2), uint8_t((a.g + b.g + 1) / 2), uint8_t((a.b + b.b + 1) / 2), src[size_t(y) * width + x].a};
        }
    }
}

void JpegArtifactRemoval(std::vector<Rgba>& px, int width, int height, int strength, int crispness)
{
    const int level = std::clamp(strength, 0, 3);
    // Block edges: small steps across the 8 x 8 grid smoothed (large ones are real edges).
    const int threshold = 8 + level * 6;
    auto soften = [&](Rgba& a, Rgba& b) {
        auto step = [&](uint8_t& u, uint8_t& v) {
            if (std::abs(int(u) - int(v)) >= threshold)
                return;
            const int p = u, q = v;
            u = uint8_t((3 * p + q + 2) / 4);
            v = uint8_t((p + 3 * q + 2) / 4);
        };
        step(a.r, b.r);
        step(a.g, b.g);
        step(a.b, b.b);
    };
    for (int y = 0; y < height; ++y)
        for (int x = 8; x < width; x += 8)
            soften(px[size_t(y) * width + x - 1], px[size_t(y) * width + x]);
    for (int y = 8; y < height; y += 8)
        for (int x = 0; x < width; ++x)
            soften(px[size_t(y - 1) * width + x], px[size_t(y) * width + x]);
    // Ringing and mosquito noise: an edge-preserving smooth.
    static const int kAmount[] = {12, 25, 45, 70};
    EdgePreservingSmooth(px, width, height, kAmount[level]);
    // Crispness: an unsharp mask on the cleaned picture.
    const float crisp = float(std::clamp(crispness, 0, 100)) / 100;
    if (crisp > 0) {
        const std::vector<Rgba> soft = BlurColor(px, width, height, 1);
        for (size_t i = 0; i < px.size(); ++i) {
            const Vec3 c = ToVec(px[i]), s = ToVec(soft[i]);
            px[i] = ToRgba({c.r + (c.r - s.r) * crisp, c.g + (c.g - s.g) * crisp, c.b + (c.b - s.b) * crisp}, px[i].a);
        }
    }
}

void MoireRemoval(std::vector<Rgba>& px, int width, int height, int fineDetails, int bands)
{
    // Brightness and colour apart (YCbCr): fine patterns softened in both, bands in the colour only.
    Plane y(px.size()), cb(px.size()), cr(px.size());
    for (size_t i = 0; i < px.size(); ++i) {
        const Vec3 c = ToVec(px[i]);
        y[i] = Luma(c);
        cb[i] = c.b - y[i];
        cr[i] = c.r - y[i];
    }
    const float fine = float(std::clamp(fineDetails, 0, 20)), band = float(std::clamp(bands, 0, 20));
    Blur(y, width, height, fine * 0.35f);
    Blur(cb, width, height, fine * 0.6f + band * 1.5f);
    Blur(cr, width, height, fine * 0.6f + band * 1.5f);
    for (size_t i = 0; i < px.size(); ++i) {
        const float r = cr[i] + y[i], b = cb[i] + y[i];
        const float g = (y[i] - 0.299f * r - 0.114f * b) / 0.587f;
        px[i] = ToRgba({r, g, b}, px[i].a);
    }
}

void ScratchRemoval(std::vector<Rgba>& px, int width, int height, int lower, int upper, int strength, bool dark, bool light)
{
    if (!dark && !light)
        return;
    static const int kSize[] = {3, 5, 7};
    std::vector<Rgba> median = px;
    MedianFilter(median, width, height, kSize[std::clamp(strength, 0, 2)]);
    const float lo = float(std::clamp(lower, 0, 100)) / 255, hi = float(std::clamp(std::max(lower, upper), 0, 100)) / 255;
    for (size_t i = 0; i < px.size(); ++i) {
        const float d = Luma(ToVec(px[i])) - Luma(ToVec(median[i]));
        if ((d < 0 && !dark) || (d > 0 && !light))
            continue;
        // How much it stands out: inside the limits it is a scratch, filled from around it.
        const float a = std::abs(d);
        const float w = Smoothstep(lo - 0.004f, lo + 0.004f, a) * (1 - Smoothstep(hi - 0.004f, hi + 0.004f, a));
        if (w <= 0)
            continue;
        px[i] = ToRgba(Mix(ToVec(px[i]), ToVec(median[i]), w), px[i].a);
    }
}

void Clarify(std::vector<Rgba>& px, int width, int height, int strength)
{
    // A wide unsharp mask on the brightness: local contrast without hard halos.
    Plane y = Gray(px);
    Plane wide = y;
    Blur(wide, width, height, 25);
    const float amount = float(std::clamp(strength, 1, 5)) * 0.2f;
    for (size_t i = 0; i < px.size(); ++i) {
        const float lift = (y[i] - wide[i]) * amount;
        const Vec3 c = ToVec(px[i]);
        px[i] = ToRgba({c.r + lift, c.g + lift, c.b + lift}, px[i].a);
    }
}

void FadeCorrection(std::vector<Rgba>& px, int width, int height, int amount)
{
    // Fading shifts and flattens each dye on its own: each channel stretched to its own range, then the colour
    // strengthened.
    std::array<double, 256> histogram[3]{};
    for (const Rgba& p : px)
        if (p.a > 0) {
            histogram[0][p.r] += 1;
            histogram[1][p.g] += 1;
            histogram[2][p.b] += 1;
        }
    std::array<uint8_t, 256> table[3];
    for (int c = 0; c < 3; ++c) {
        int lo = Percentile(histogram[c], 0.005), hi = Percentile(histogram[c], 0.995);
        if (hi - lo < 10) {
            lo = 0;
            hi = 255;
        }
        for (int i = 0; i < 256; ++i)
            table[c][size_t(i)] = uint8_t(std::clamp(int(std::lround(float(i - lo) / float(hi - lo) * 255)), 0, 255));
    }
    const float t = float(std::clamp(amount, 0, 100)) / 100;
    for (Rgba& p : px) {
        Vec3 c{table[0][p.r] / 255.f, table[1][p.g] / 255.f, table[2][p.b] / 255.f};
        const float y = Luma(c);
        c = {y + (c.r - y) * 1.3f, y + (c.g - y) * 1.3f, y + (c.b - y) * 1.3f};
        p = ToRgba(Mix(ToVec(p), c, t), p.a);
    }
}

} // namespace pictur::doc
