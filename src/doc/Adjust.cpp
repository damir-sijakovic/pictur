// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Adjust.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace pictur::doc {

Lut IdentityLut()
{
    Lut lut;
    for (int i = 0; i < 256; ++i)
        lut[size_t(i)] = uint8_t(i);
    return lut;
}

Lut BrightnessContrastLut(int brightness, int contrast)
{
    brightness = std::clamp(brightness, -255, 255);
    contrast = std::clamp(contrast, -100, 100);
    // The slope through the middle grey; 100% is kept just short of vertical.
    const double angle = (std::min(contrast, 99) / 100.0 + 1) * std::numbers::pi / 4;
    const double slope = contrast >= 100 ? 1e6 : std::tan(angle);
    Lut lut;
    for (int i = 0; i < 256; ++i) {
        const double v = (i + brightness - 127.5) * slope + 127.5;
        lut[size_t(i)] = uint8_t(std::clamp(std::lround(v), 0L, 255L));
    }
    return lut;
}

PixelOp LutOp(const Lut& r, const Lut& g, const Lut& b)
{
    return [r, g, b](Rgba p) { return Rgba{r[p.r], g[p.g], b[p.b], p.a}; };
}

PixelOp ChannelMixerOp(const std::array<MixerChannel, 3>& outputs, bool monochrome, const MixerChannel& mono)
{
    // Weights per output channel, as fractions; the constant in levels.
    struct W {
        float r, g, b, c;
    };
    std::array<W, 3> w;
    for (size_t i = 0; i < 3; ++i) {
        const MixerChannel& m = monochrome ? mono : outputs[i];
        w[i] = {m.red / 100.f, m.green / 100.f, m.blue / 100.f, m.constant * 2.55f};
    }
    return [w](Rgba p) {
        auto out = [&](const W& k) { return uint8_t(std::clamp(std::lround(p.r * k.r + p.g * k.g + p.b * k.b + k.c), 0L, 255L)); };
        return Rgba{out(w[0]), out(w[1]), out(w[2]), p.a};
    };
}

namespace {

// HSL lightness of r, g, b in 0..1.
float Lightness(float r, float g, float b)
{
    return (std::max({r, g, b}) + std::min({r, g, b})) / 2;
}

// r, g, b (0..1) moved to lightness l keeping hue and saturation.
void SetLightness(float& r, float& g, float& b, float l)
{
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    const float l0 = (mx + mn) / 2, d = mx - mn;
    if (d <= 1e-6f) {
        r = g = b = l;
        return;
    }
    const float s = l0 <= 0.5f ? d / (mx + mn) : d / (2 - mx - mn);
    // Each channel's place between the extremes stays; the extremes follow the new lightness.
    const float hiNew = l <= 0.5f ? l * (1 + s) : l + s - l * s, loNew = 2 * l - hiNew;
    auto map = [&](float v) { return loNew + (v - mn) / d * (hiNew - loNew); };
    r = map(r);
    g = map(g);
    b = map(b);
}

} // namespace

PixelOp ColorBalanceOp(const std::array<BalanceRange, 3>& ranges, bool preserveLuminosity)
{
    // Shift per range and channel as fractions of full level.
    std::array<std::array<float, 3>, 3> shift;
    for (size_t i = 0; i < 3; ++i)
        shift[i] = {ranges[i].cyanRed / 100.f, ranges[i].magentaGreen / 100.f, ranges[i].yellowBlue / 100.f};
    return [shift, preserveLuminosity](Rgba p) {
        float c[3] = {p.r / 255.f, p.g / 255.f, p.b / 255.f};
        const float l = Lightness(c[0], c[1], c[2]);
        // Masks: shadows fade out by mid-dark, highlights fade in from mid-light, midtones in between.
        constexpr float a = 0.25f, b = 0.333f, scale = 0.7f;
        const float ws = std::clamp((l - b) / -a + 0.5f, 0.f, 1.f) * scale;
        const float wm = std::clamp((l - b) / a + 0.5f, 0.f, 1.f) * std::clamp((l + b - 1) / -a + 0.5f, 0.f, 1.f) * scale;
        const float wh = std::clamp((l + b - 1) / a + 0.5f, 0.f, 1.f) * scale;
        for (size_t k = 0; k < 3; ++k)
            c[k] = std::clamp(c[k] + shift[0][k] * ws + shift[1][k] * wm + shift[2][k] * wh, 0.f, 1.f);
        if (preserveLuminosity)
            SetLightness(c[0], c[1], c[2], l);
        auto out = [](float v) { return uint8_t(std::clamp(std::lround(v * 255.f), 0L, 255L)); };
        return Rgba{out(c[0]), out(c[1]), out(c[2]), p.a};
    };
}

namespace {

uint8_t Level(double v)
{
    return uint8_t(std::clamp(std::lround(v), 0L, 255L));
}

uint8_t Unit(float v)
{
    return uint8_t(std::clamp(std::lround(v * 255.f), 0L, 255L));
}

// Lightness change: towards white for a positive amount, towards black for a negative one (fractions).
float Lighten(float l, float amount)
{
    return amount >= 0 ? l + (1 - l) * amount : l * (1 + amount);
}

float Saturate(float s, float amount)
{
    return amount >= 0 ? s + (1 - s) * amount : s * (1 + amount);
}

float WrapHue(float h)
{
    h = std::fmod(h, 360.f);
    return h < 0 ? h + 360.f : h;
}

} // namespace

void RgbToHsl(float r, float g, float b, float& h, float& s, float& l)
{
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    l = (mx + mn) / 2;
    if (d <= 1e-6f) {
        h = s = 0;
        return;
    }
    s = l <= 0.5f ? d / (mx + mn) : d / (2 - mx - mn);
    if (mx == r)
        h = 60 * std::fmod((g - b) / d + 6, 6.f);
    else if (mx == g)
        h = 60 * ((b - r) / d + 2);
    else
        h = 60 * ((r - g) / d + 4);
}

void HslToRgb(float h, float s, float l, float& r, float& g, float& b)
{
    const float c = (1 - std::abs(2 * l - 1)) * s, hp = WrapHue(h) / 60, x = c * (1 - std::abs(std::fmod(hp, 2.f) - 1)), m = l - c / 2;
    float r1 = 0, g1 = 0, b1 = 0;
    switch (int(hp)) {
    case 0: r1 = c, g1 = x; break;
    case 1: r1 = x, g1 = c; break;
    case 2: g1 = c, b1 = x; break;
    case 3: g1 = x, b1 = c; break;
    case 4: r1 = x, b1 = c; break;
    default: r1 = c, b1 = x; break;
    }
    r = r1 + m;
    g = g1 + m;
    b = b1 + m;
}

Lut GammaLut(double gamma)
{
    gamma = std::max(0.01, gamma);
    Lut lut;
    for (int i = 0; i < 256; ++i)
        lut[size_t(i)] = Level(255 * std::pow(i / 255.0, 1 / gamma));
    return lut;
}

Lut PercentLut(int percent)
{
    const double p = std::clamp(percent, -100, 100) / 100.0;
    Lut lut;
    for (int i = 0; i < 256; ++i)
        lut[size_t(i)] = Level(p >= 0 ? i + (255 - i) * p : i * (1 + p));
    return lut;
}

PixelOp ThresholdOp(int level)
{
    return [level](Rgba p) {
        const uint8_t v = 0.299 * p.r + 0.587 * p.g + 0.114 * p.b >= level - 0.5 ? 255 : 0;
        return Rgba{v, v, v, p.a};
    };
}

PixelOp HighlightMidtoneShadowOp(int shadow, int midtone, int highlight, bool dynamic)
{
    // Black at shadow% of full, white at highlight%; the midtone exponent halves or doubles the middle per 25.
    const float lo = std::clamp(shadow, 0, 100) / 100.f, hi = std::max(lo + 0.01f, std::clamp(highlight, 0, 100) / 100.f);
    const float e = std::pow(2.f, (50 - std::clamp(midtone, 0, 100)) / 25.f);
    auto curve = [lo, hi, e](float v) { return std::pow(std::clamp((v - lo) / (hi - lo), 0.f, 1.f), e); };
    if (!dynamic) {
        Lut lut;
        for (int i = 0; i < 256; ++i)
            lut[size_t(i)] = Unit(curve(i / 255.f));
        return LutOp(lut, lut, lut);
    }
    return [curve](Rgba p) {
        float h, s, l, r, g, b;
        RgbToHsl(p.r / 255.f, p.g / 255.f, p.b / 255.f, h, s, l);
        HslToRgb(h, s, curve(l), r, g, b);
        return Rgba{Unit(r), Unit(g), Unit(b), p.a};
    };
}

Lut LevelsLut(const LevelsChannel& v)
{
    const double inLow = std::clamp(v.inLow, 0, 254), inHigh = std::clamp(v.inHigh, int(inLow) + 1, 255);
    const double gamma = std::clamp(v.gamma, 0.1, 9.99);
    Lut lut;
    for (int i = 0; i < 256; ++i) {
        const double t = std::pow(std::clamp((i - inLow) / (inHigh - inLow), 0.0, 1.0), 1 / gamma);
        lut[size_t(i)] = Level(v.outLow + t * (v.outHigh - v.outLow));
    }
    return lut;
}

Lut CurveLut(const CurvePoints& in)
{
    CurvePoints pts = in;
    std::sort(pts.begin(), pts.end());
    pts.erase(std::unique(pts.begin(), pts.end(), [](auto a, auto b) { return a.first == b.first; }), pts.end());
    Lut lut;
    if (pts.empty())
        return IdentityLut();
    if (pts.size() == 1) {
        lut.fill(Level(pts[0].second));
        return lut;
    }
    // Natural cubic spline: second derivatives m with m0 = mn = 0.
    const size_t n = pts.size();
    std::vector<double> x(n), y(n), m(n, 0.0), c(n, 0.0), d(n, 0.0);
    for (size_t i = 0; i < n; ++i)
        x[i] = pts[i].first, y[i] = pts[i].second;
    for (size_t i = 1; i + 1 < n; ++i) {
        const double h0 = x[i] - x[i - 1], h1 = x[i + 1] - x[i];
        const double a = h0 / 6, b = (h0 + h1) / 3, r = (y[i + 1] - y[i]) / h1 - (y[i] - y[i - 1]) / h0;
        // Forward elimination (Thomas).
        const double denom = b - a * c[i - 1];
        c[i] = (h1 / 6) / denom;
        d[i] = (r - a * d[i - 1]) / denom;
    }
    for (size_t i = n - 2; i >= 1; --i) {
        m[i] = d[i] - c[i] * m[i + 1];
        if (i == 1)
            break;
    }
    size_t seg = 0;
    for (int i = 0; i < 256; ++i) {
        if (i <= x[0]) {
            lut[size_t(i)] = Level(y[0]);
            continue;
        }
        if (i >= x[n - 1]) {
            lut[size_t(i)] = Level(y[n - 1]);
            continue;
        }
        while (seg + 2 < n && i > x[seg + 1])
            ++seg;
        const double h = x[seg + 1] - x[seg], a = (x[seg + 1] - i) / h, b = (i - x[seg]) / h;
        const double v = a * y[seg] + b * y[seg + 1] + ((a * a * a - a) * m[seg] + (b * b * b - b) * m[seg + 1]) * h * h / 6;
        lut[size_t(i)] = Level(v);
    }
    return lut;
}

Lut Compose(const Lut& first, const Lut& then)
{
    Lut lut;
    for (size_t i = 0; i < 256; ++i)
        lut[i] = then[first[i]];
    return lut;
}

PixelOp HueSaturationLightnessOp(const std::array<HslEdit, 7>& edits, bool colorize)
{
    if (colorize) {
        const HslEdit e = edits[0];
        return [e](Rgba p) {
            float h, s, l, r, g, b;
            RgbToHsl(p.r / 255.f, p.g / 255.f, p.b / 255.f, h, s, l);
            HslToRgb(float(e.hue + 180), (e.saturation + 100) / 200.f, Lighten(l, e.lightness / 100.f), r, g, b);
            return Rgba{Unit(r), Unit(g), Unit(b), p.a};
        };
    }
    return [edits](Rgba p) {
        float h, s, l, r, g, b;
        RgbToHsl(p.r / 255.f, p.g / 255.f, p.b / 255.f, h, s, l);
        float dh = float(edits[0].hue), ds = edits[0].saturation / 100.f, dl = edits[0].lightness / 100.f;
        // Colour ranges round 0 (reds), 60, 120, 180, 240, 300 degrees; greys belong to none.
        if (s > 0)
            for (size_t i = 1; i < 7; ++i) {
                float dist = std::abs(WrapHue(h - 60.f * float(i - 1) + 180.f) - 180.f);
                const float w = std::clamp((45.f - dist) / 30.f, 0.f, 1.f);
                dh += w * float(edits[i].hue);
                ds += w * edits[i].saturation / 100.f;
                dl += w * edits[i].lightness / 100.f;
            }
        HslToRgb(h + dh, Saturate(s, std::clamp(ds, -1.f, 1.f)), Lighten(l, std::clamp(dl, -1.f, 1.f)), r, g, b);
        return Rgba{Unit(r), Unit(g), Unit(b), p.a};
    };
}

PixelOp HueMapOp(const std::array<int, 10>& targets, int saturation, int lightness)
{
    // Each target as a shift from its own hue, the shortest way round, so neighbours blend smoothly.
    std::array<float, 10> shift;
    for (size_t i = 0; i < 10; ++i)
        shift[i] = WrapHue(float(targets[i]) - 36.f * float(i) + 180.f) - 180.f;
    const float ds = saturation / 100.f, dl = lightness / 100.f;
    return [shift, ds, dl](Rgba p) {
        float h, s, l, r, g, b;
        RgbToHsl(p.r / 255.f, p.g / 255.f, p.b / 255.f, h, s, l);
        const float pos = h / 36.f;
        const size_t i = size_t(pos) % 10, j = (i + 1) % 10;
        const float t = pos - std::floor(pos);
        HslToRgb(h + shift[i] * (1 - t) + shift[j] * t, Saturate(s, ds), Lighten(l, dl), r, g, b);
        return Rgba{Unit(r), Unit(g), Unit(b), p.a};
    };
}

Lut PosterizeLut(int levels)
{
    const int steps = std::clamp(levels, 2, 255) - 1;
    Lut lut;
    for (int i = 0; i < 256; ++i)
        lut[size_t(i)] = Level(std::round(i * steps / 255.0) * 255.0 / steps);
    return lut;
}

Lut SolarizeLut(int threshold)
{
    threshold = std::clamp(threshold, 0, 254);
    Lut lut;
    for (int i = 0; i < 256; ++i)
        lut[size_t(i)] = uint8_t(i > threshold ? 255 - i : i);
    return lut;
}

PixelOp NegativeOp()
{
    return [](Rgba p) { return Rgba{uint8_t(255 - p.r), uint8_t(255 - p.g), uint8_t(255 - p.b), p.a}; };
}

PixelOp ColorizeOp(int hue, int saturation)
{
    const float h = std::clamp(hue, 0, 255) * 360.f / 256.f, s = std::clamp(saturation, 0, 255) / 255.f;
    return [h, s](Rgba p) {
        const float luminance = (0.299f * p.r + 0.587f * p.g + 0.114f * p.b) / 255.f;
        float r, g, b;
        HslToRgb(h, s, luminance, r, g, b);
        return Rgba{Unit(r), Unit(g), Unit(b), p.a};
    };
}

void ApplyOp(std::vector<Rgba>& px, const PixelOp& op)
{
    for (Rgba& p : px) {
        const uint8_t a = p.a;
        p = op(p);
        p.a = a;
    }
}

namespace {

// Calls f for each counted pixel of the current layer: inside the selection, not clear.
template <typename F>
void ForCounted(Document& doc, F f)
{
    const IRect area = doc.EditArea();
    const Layer& layer = doc.Current();
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            const Rgba p = layer.px[size_t(y) * doc.Width() + x];
            if (p.a != 0 && doc.SelectionAt(x, y) != 0)
                f(p);
        }
}

int Brightness(Rgba p)
{
    return (p.r * 299 + p.g * 587 + p.b * 114 + 500) / 1000;
}

} // namespace

PixelOp EqualizeOp(Document& doc)
{
    std::array<uint64_t, 256> histogram{};
    uint64_t total = 0;
    ForCounted(doc, [&](Rgba p) {
        ++histogram[size_t(Brightness(p))];
        ++total;
    });
    // Each brightness to where its share of the pixels below it puts it.
    std::array<int, 256> to{};
    uint64_t below = 0;
    const uint64_t first = [&] {
        for (uint64_t n : histogram)
            if (n)
                return n;
        return uint64_t(0);
    }();
    for (int v = 0; v < 256; ++v) {
        below += histogram[size_t(v)];
        to[size_t(v)] = total > first ? int(std::lround(255.0 * double(below - first) / double(total - first))) : v;
    }
    return [to](Rgba p) {
        const int d = to[size_t(Brightness(p))] - Brightness(p);
        auto ch = [d](uint8_t c) { return uint8_t(std::clamp(c + d, 0, 255)); };
        return Rgba{ch(p.r), ch(p.g), ch(p.b), p.a};
    };
}

PixelOp StretchOp(Document& doc)
{
    int lo = 255, hi = 0;
    ForCounted(doc, [&](Rgba p) {
        lo = std::min({lo, int(p.r), int(p.g), int(p.b)});
        hi = std::max({hi, int(p.r), int(p.g), int(p.b)});
    });
    if (hi <= lo)
        return [](Rgba p) { return p; };
    return [lo, hi](Rgba p) {
        auto ch = [&](uint8_t c) { return uint8_t(std::clamp(int(std::lround((c - lo) * 255.0 / (hi - lo))), 0, 255)); };
        return Rgba{ch(p.r), ch(p.g), ch(p.b), p.a};
    };
}

IRect AdjustLayer(Document& doc, const std::vector<Rgba>& original, const PixelOp& op)
{
    const IRect area = doc.EditArea();
    Layer& layer = doc.Current();
    const int w = doc.Width();
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            const size_t i = size_t(y) * w + x;
            const Rgba o = original[i];
            const int k = doc.SelectionAt(x, y);
            if (k == 0) {
                layer.px[i] = o;
                continue;
            }
            const Rgba n = op(o);
            if (k == 255) {
                layer.px[i] = {n.r, n.g, n.b, o.a};
                continue;
            }
            auto mix = [k](uint8_t from, uint8_t to) { return uint8_t((from * (255 - k) + to * k + 127) / 255); };
            layer.px[i] = {mix(o.r, n.r), mix(o.g, n.g), mix(o.b, n.b), o.a};
        }
    doc.Invalidate(area);
    return area;
}

} // namespace pictur::doc
