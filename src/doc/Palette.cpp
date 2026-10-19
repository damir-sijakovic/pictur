#include "doc/Palette.hpp"

#include "doc/Adjust.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace pictur::doc {

namespace {

uint8_t Luminance(Rgba c)
{
    return uint8_t(std::clamp(std::lround(0.299 * c.r + 0.587 * c.g + 0.114 * c.b), 0L, 255L));
}

} // namespace

std::vector<Rgba> GreyPalette()
{
    std::vector<Rgba> p(256);
    for (int i = 0; i < 256; ++i)
        p[size_t(i)] = {uint8_t(i), uint8_t(i), uint8_t(i), 255};
    return p;
}

int NearestIndex(const std::vector<Rgba>& palette, Rgba c)
{
    int best = 0, bestDist = 1 << 30;
    for (size_t i = 0; i < palette.size(); ++i) {
        const int dr = c.r - palette[i].r, dg = c.g - palette[i].g, db = c.b - palette[i].b;
        const int dist = dr * dr + dg * dg + db * db;
        if (dist < bestDist) {
            bestDist = dist;
            best = int(i);
            if (dist == 0)
                break;
        }
    }
    return best;
}

Rgba SnapColor(ColorMode mode, const std::vector<Rgba>& palette, Rgba c)
{
    switch (mode) {
    case ColorMode::Rgb: return c;
    case ColorMode::Greyscale: {
        const uint8_t v = Luminance(c);
        return {v, v, v, c.a};
    }
    case ColorMode::Palette: break;
    }
    if (palette.empty())
        return c;
    const Rgba p = palette[size_t(NearestIndex(palette, c))];
    return {p.r, p.g, p.b, c.a};
}

void ConvertToGreyscale(Document& doc)
{
    for (Layer& l : doc.Layers())
        for (Rgba& p : l.px) {
            const uint8_t v = Luminance(p);
            p = {v, v, v, p.a};
        }
    doc.colorMode = ColorMode::Greyscale;
    doc.palette = GreyPalette();
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

void ConvertToRgb(Document& doc)
{
    doc.colorMode = ColorMode::Rgb;
    doc.palette.clear();
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

void ReplacePalette(Document& doc, const std::vector<Rgba>& palette)
{
    const std::vector<Rgba> old = doc.palette;
    // Old colour -> new colour for the entries that changed (an exact pixel match takes the new colour).
    std::vector<std::pair<Rgba, Rgba>> changes;
    for (size_t i = 0; i < old.size() && i < palette.size(); ++i)
        if (old[i].r != palette[i].r || old[i].g != palette[i].g || old[i].b != palette[i].b)
            changes.push_back({old[i], palette[i]});
    for (Layer& l : doc.Layers())
        for (Rgba& p : l.px)
            for (const auto& [from, to] : changes)
                if (p.r == from.r && p.g == from.g && p.b == from.b) {
                    p = {to.r, to.g, to.b, p.a};
                    break;
                }
    doc.palette = palette;
    if (doc.colorMode == ColorMode::Greyscale && !changes.empty())
        doc.colorMode = ColorMode::Palette;
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

std::vector<int> SortedOrder(const std::vector<Rgba>& palette, PaletteSort sort)
{
    std::vector<int> order(palette.size());
    std::iota(order.begin(), order.end(), 0);
    if (sort == PaletteSort::Palette)
        return order;
    auto key = [&](int i) {
        const Rgba c = palette[size_t(i)];
        if (sort == PaletteSort::Luminance)
            return -double(Luminance(c)); // light first, as PSP lists them
        float h, s, l;
        RgbToHsl(c.r / 255.f, c.g / 255.f, c.b / 255.f, h, s, l);
        return double(s < 0.001f ? -1 : h) * 1000 + (1 - l);
    };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return key(a) < key(b); });
    return order;
}

} // namespace pictur::doc
