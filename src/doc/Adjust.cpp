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
