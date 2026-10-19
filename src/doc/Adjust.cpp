#include "doc/Adjust.hpp"

#include <algorithm>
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

void ApplyOp(std::vector<Rgba>& px, const PixelOp& op)
{
    for (Rgba& p : px) {
        const uint8_t a = p.a;
        p = op(p);
        p.a = a;
    }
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
