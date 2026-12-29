// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Palette.hpp"

#include "doc/Adjust.hpp"
#include "doc/Filter.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_map>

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

namespace {

// Weighted: values below about 38 go black, above about 213 white, the rest spread with more contrast
// towards the light end.
int Weigh(int v)
{
    const float t = std::clamp((float(v) - 38.f) / 175.f, 0.f, 1.f);
    return 1 + int(std::lround(253 * std::pow(t, 1.6f)));
}

} // namespace

void DecreaseTo2Colors(Document& doc, TwoColorComponent component, TwoColorMethod method, TwoColorDiffusion diffusion, bool weighted)
{
    const int w = doc.Width(), h = doc.Height();
    auto value = [&](Rgba p) {
        int v = component == TwoColorComponent::Red ? p.r
            : component == TwoColorComponent::Green ? p.g
            : component == TwoColorComponent::Blue  ? p.b
                                                    : std::min(255, (p.r * 30 + p.g * 59 + p.b * 11) / 100);
        return weighted && method != TwoColorMethod::Ordered ? Weigh(v) : v;
    };
    // The values the image has: the split is halfway between the darkest and the lightest.
    int lo = 255, hi = 0;
    for (const Layer& l : doc.Layers())
        for (const Rgba& p : l.px)
            if (p.a > 0) {
                const int v = value(p);
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
    if (lo > hi)
        lo = 0, hi = 255;
    const int split = (lo + hi) / 2;

    // Error diffusion kernels: (dx, dy, weight) over a divisor.
    struct Tap {
        int dx, dy, weight;
    };
    static const std::vector<Tap> floyd{{1, 0, 7}, {-1, 1, 3}, {0, 1, 5}, {1, 1, 1}};
    static const std::vector<Tap> burkes{{1, 0, 8}, {2, 0, 4}, {-2, 1, 2}, {-1, 1, 4}, {0, 1, 8}, {1, 1, 4}, {2, 1, 2}};
    static const std::vector<Tap> stucki{{1, 0, 8}, {2, 0, 4}, {-2, 1, 2}, {-1, 1, 4}, {0, 1, 8}, {1, 1, 4}, {2, 1, 2},
        {-2, 2, 1}, {-1, 2, 2}, {0, 2, 4}, {1, 2, 2}, {2, 2, 1}};
    const std::vector<Tap>& taps = diffusion == TwoColorDiffusion::Burkes ? burkes : diffusion == TwoColorDiffusion::Stucki ? stucki : floyd;
    const int divisor = diffusion == TwoColorDiffusion::Burkes ? 32 : diffusion == TwoColorDiffusion::Stucki ? 42 : 16;

    for (Layer& l : doc.Layers()) {
        if (l.px.size() != size_t(w) * h)
            continue;
        std::vector<int> v(l.px.size());
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = value(l.px[i]);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                Rgba& p = l.px[i];
                bool white;
                if (method == TwoColorMethod::Ordered) {
                    // Bayer index of (x, y) in the 8x8 matrix: the bits of x ^ y and y interleaved, lowest first.
                    int index = 0;
                    for (int bit = 0; bit < 3; ++bit)
                        index = index << 2 | ((x ^ y) >> bit & 1) << 1 | (y >> bit & 1);
                    white = v[i] * 64 > (index * 2 + 1) * 128;
                } else {
                    white = v[i] > split;
                    if (method == TwoColorMethod::ErrorDiffusion && p.a > 0) {
                        const int error = v[i] - (white ? hi : lo);
                        for (const Tap& t : taps) {
                            const int nx = x + t.dx, ny = y + t.dy;
                            if (nx >= 0 && nx < w && ny < h) {
                                int& n = v[size_t(ny) * w + nx];
                                n = std::clamp(n + error * t.weight / divisor, lo, hi);
                            }
                        }
                    }
                }
                const uint8_t c = white ? 255 : 0;
                p = {c, c, c, p.a};
            }
    }
    doc.colorMode = ColorMode::Palette;
    doc.palette = {{0, 0, 0, 255}, {255, 255, 255, 255}};
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

namespace {

// The 16 Windows colours, and the 20 static colours of the Windows 256-colour system palette.
const std::vector<Rgba>& Windows16()
{
    static const std::vector<Rgba> c{{0, 0, 0, 255}, {128, 0, 0, 255}, {0, 128, 0, 255}, {128, 128, 0, 255}, {0, 0, 128, 255},
        {128, 0, 128, 255}, {0, 128, 128, 255}, {192, 192, 192, 255}, {128, 128, 128, 255}, {255, 0, 0, 255}, {0, 255, 0, 255},
        {255, 255, 0, 255}, {0, 0, 255, 255}, {255, 0, 255, 255}, {0, 255, 255, 255}, {255, 255, 255, 255}};
    return c;
}

std::vector<Rgba> Windows20()
{
    std::vector<Rgba> c = Windows16();
    c.insert(c.end(), {{192, 220, 192, 255}, {166, 202, 240, 255}, {255, 251, 240, 255}, {160, 160, 164, 255}});
    return c;
}

// 256 colours: the 216 web-safe colours, then greys between them.
std::vector<Rgba> WebSafe256()
{
    std::vector<Rgba> c;
    for (int r = 0; r < 6; ++r)
        for (int g = 0; g < 6; ++g)
            for (int b = 0; b < 6; ++b)
                c.push_back({uint8_t(r * 51), uint8_t(g * 51), uint8_t(b * 51), 255});
    for (int i = 1; c.size() < 256; ++i) {
        const uint8_t v = uint8_t(std::lround(i * 255.0 / 41));
        if (v % 51 != 0)
            c.push_back({v, v, v, 255});
    }
    c.resize(256, Rgba{0, 0, 0, 255});
    return c;
}

// X Colors' Standard palette for other counts: the largest even grid of colours (k levels a channel, k^3
// colours) that fits, then greys between them.
std::vector<Rgba> EvenPalette(int n)
{
    int k = 1;
    while ((k + 1) * (k + 1) * (k + 1) <= n)
        ++k;
    std::vector<Rgba> c;
    if (k >= 2)
        for (int r = 0; r < k; ++r)
            for (int g = 0; g < k; ++g)
                for (int b = 0; b < k; ++b)
                    c.push_back({uint8_t(r * 255 / (k - 1)), uint8_t(g * 255 / (k - 1)), uint8_t(b * 255 / (k - 1)), 255});
    // Greys: black to white when there is no grid, else between its black and white.
    const int greys = n - int(c.size());
    for (int i = 0; i < greys; ++i) {
        const uint8_t g = uint8_t(c.empty() ? std::lround(255.0 * i / std::max(1, greys - 1)) : std::lround(255.0 * (i + 1) / (greys + 1)));
        c.push_back({g, g, g, 255});
    }
    c.resize(size_t(n), Rgba{0, 0, 0, 255});
    return c;
}

// The image's distinct colours with their (weighted) pixel counts.
struct ColorCount {
    Rgba color;
    uint64_t count;
};

std::vector<ColorCount> Collect(Document& doc, const DepthOptions& o)
{
    std::unordered_map<uint32_t, uint64_t> counts;
    const size_t pixels = size_t(doc.Width()) * doc.Height();
    const bool marked = o.selection && o.selection->size() == pixels && o.boost > 1;
    for (const Layer& l : doc.Layers()) {
        if (l.px.size() != pixels)
            continue;
        for (size_t i = 0; i < pixels; ++i)
            if (l.px[i].a != 0)
                counts[l.px[i].Rgb()] += marked && (*o.selection)[i] ? uint64_t(o.boost) : 1;
    }
    std::vector<ColorCount> out;
    out.reserve(counts.size());
    for (const auto& [rgb, n] : counts)
        out.push_back({Rgba::FromRgb(rgb), n});
    return out;
}

uint8_t Channel(Rgba c, int axis)
{
    return axis == 0 ? c.r : axis == 1 ? c.g : c.b;
}

Rgba MeanOf(const std::vector<ColorCount>& colors)
{
    uint64_t n = 0, s[3] = {};
    for (const ColorCount& c : colors) {
        n += c.count;
        for (int k = 0; k < 3; ++k)
            s[k] += Channel(c.color, k) * c.count;
    }
    if (n == 0)
        return {0, 0, 0, 255};
    return {uint8_t((s[0] + n / 2) / n), uint8_t((s[1] + n / 2) / n), uint8_t((s[2] + n / 2) / n), 255};
}

// Heckbert's median cut: the box of colours with the most pixels times its longest side is split at the
// median pixel along that side, until there are n boxes; each gives its pixels' mean colour.
std::vector<Rgba> MedianCut(std::vector<ColorCount> colors, int n)
{
    if (colors.empty())
        return {};
    std::vector<std::vector<ColorCount>> boxes;
    boxes.push_back(std::move(colors));
    while (int(boxes.size()) < n) {
        int best = -1, bestAxis = 0;
        double bestScore = 0;
        for (size_t i = 0; i < boxes.size(); ++i) {
            if (boxes[i].size() < 2)
                continue;
            int lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0};
            uint64_t pixels = 0;
            for (const ColorCount& c : boxes[i]) {
                for (int k = 0; k < 3; ++k) {
                    lo[k] = std::min<int>(lo[k], Channel(c.color, k));
                    hi[k] = std::max<int>(hi[k], Channel(c.color, k));
                }
                pixels += c.count;
            }
            int axis = 0;
            for (int k = 1; k < 3; ++k)
                if (hi[k] - lo[k] > hi[axis] - lo[axis])
                    axis = k;
            const double score = double(pixels) * (hi[axis] - lo[axis] + 1);
            if (hi[axis] > lo[axis] && score > bestScore)
                best = int(i), bestAxis = axis, bestScore = score;
        }
        if (best < 0)
            break;
        std::vector<ColorCount>& box = boxes[size_t(best)];
        std::sort(box.begin(), box.end(), [&](const ColorCount& a, const ColorCount& b) { return Channel(a.color, bestAxis) < Channel(b.color, bestAxis); });
        uint64_t total = 0, run = 0;
        for (const ColorCount& c : box)
            total += c.count;
        size_t cut = 1;
        for (size_t i = 0; i + 1 < box.size(); ++i) {
            run += box[i].count;
            cut = i + 1;
            if (run * 2 >= total)
                break;
        }
        // Never split inside one value of the axis: both halves keep whole slices.
        auto value = [&](size_t i) { return Channel(box[i].color, bestAxis); };
        while (cut < box.size() && value(cut) == value(cut - 1))
            ++cut;
        if (cut >= box.size()) {
            cut = 1;
            while (cut < box.size() && value(cut) == value(0))
                ++cut;
        }
        std::vector<ColorCount> upper(box.begin() + std::ptrdiff_t(cut), box.end());
        box.resize(cut);
        boxes.push_back(std::move(upper));
    }
    std::vector<Rgba> out;
    for (const auto& box : boxes)
        out.push_back(MeanOf(box));
    return out;
}

// Octree quantization (Gervautz and Purgathofer): the colours in a tree of eight-way splits on the bits of
// R, G and B; the deepest nodes are merged into their parents, those with the fewest pixels first, until
// at most n leaves are left; each leaf gives its pixels' mean colour.
std::vector<Rgba> Octree(const std::vector<ColorCount>& colors, int n)
{
    struct Node {
        uint64_t count = 0, sum[3] = {};
        int children[8];
        int childCount = 0;
        bool leaf = false;
        Node() { std::fill(children, children + 8, -1); }
    };
    std::vector<Node> nodes(1);
    constexpr int kDepth = 8;
    for (const ColorCount& cc : colors) {
        const Rgba c = cc.color;
        int at = 0;
        for (int level = 0; level < kDepth; ++level) {
            const int shift = 7 - level;
            const int k = (c.r >> shift & 1) << 2 | (c.g >> shift & 1) << 1 | (c.b >> shift & 1);
            if (nodes[size_t(at)].children[k] < 0) {
                nodes[size_t(at)].children[k] = int(nodes.size());
                ++nodes[size_t(at)].childCount;
                nodes.emplace_back();
            }
            at = nodes[size_t(at)].children[k];
        }
        Node& leaf = nodes[size_t(at)];
        leaf.leaf = true;
        leaf.count += cc.count;
        for (int k = 0; k < 3; ++k)
            leaf.sum[k] += Channel(c, k) * cc.count;
    }
    // Totals up the tree, and each node's depth.
    std::vector<int> depth(nodes.size(), 0);
    std::function<void(int, int)> total = [&](int i, int d) {
        depth[size_t(i)] = d;
        for (int c : nodes[size_t(i)].children)
            if (c >= 0) {
                total(c, d + 1);
                nodes[size_t(i)].count += nodes[size_t(c)].count;
                for (int k = 0; k < 3; ++k)
                    nodes[size_t(i)].sum[k] += nodes[size_t(c)].sum[k];
            }
    };
    total(0, 0);
    int leaves = 0;
    for (const Node& node : nodes)
        leaves += node.leaf;
    // Merge: deepest level first, the parents with the fewest pixels first.
    for (int level = kDepth - 1; level >= 0 && leaves > n; --level) {
        std::vector<int> parents;
        for (size_t i = 0; i < nodes.size(); ++i)
            if (depth[i] == level && !nodes[i].leaf && nodes[i].childCount > 0)
                parents.push_back(int(i));
        std::sort(parents.begin(), parents.end(), [&](int a, int b) { return nodes[size_t(a)].count < nodes[size_t(b)].count; });
        for (int p : parents) {
            if (leaves <= n)
                break;
            Node& node = nodes[size_t(p)];
            int merged = 0;
            for (int& c : node.children)
                if (c >= 0) {
                    ++merged;
                    nodes[size_t(c)].leaf = false;
                    c = -1;
                }
            node.childCount = 0;
            node.leaf = true;
            leaves -= merged - 1;
        }
    }
    std::vector<Rgba> out;
    std::function<void(int)> gather = [&](int i) {
        const Node& node = nodes[size_t(i)];
        if (node.leaf) {
            if (node.count)
                out.push_back({uint8_t((node.sum[0] + node.count / 2) / node.count), uint8_t((node.sum[1] + node.count / 2) / node.count),
                    uint8_t((node.sum[2] + node.count / 2) / node.count), 255});
            return;
        }
        for (int c : node.children)
            if (c >= 0)
                gather(c);
    };
    gather(0);
    return out;
}

} // namespace

std::vector<Rgba> DepthPaletteFor(Document& doc, const DepthOptions& o)
{
    const int colors = std::clamp(o.colors, 2, 256);
    if (o.palette == DepthPalette::Standard)
        return colors == 16 ? Windows16() : colors == 256 ? WebSafe256() : EvenPalette(colors);
    std::vector<Rgba> fixed;
    if (o.windowsColors)
        fixed = colors <= 16 ? Windows16() : Windows20();
    if (int(fixed.size()) > colors)
        fixed.resize(size_t(colors));
    const int made = std::max(0, colors - int(fixed.size()));
    std::vector<ColorCount> found = Collect(doc, o);
    std::vector<Rgba> palette = made == 0 ? std::vector<Rgba>{}
        : o.palette == DepthPalette::Octree ? Octree(found, made)
                                            : MedianCut(std::move(found), made);
    palette.insert(palette.begin(), fixed.begin(), fixed.end());
    if (palette.empty())
        palette.push_back({0, 0, 0, 255});
    return palette;
}

std::vector<Rgba> OptimizedPalette(const std::vector<const std::vector<Rgba>*>& images, int colors, bool octree)
{
    std::unordered_map<uint32_t, uint64_t> counts;
    for (const std::vector<Rgba>* px : images)
        for (const Rgba& c : *px)
            if (c.a != 0)
                ++counts[c.Rgb()];
    std::vector<ColorCount> found;
    found.reserve(counts.size());
    for (const auto& [rgb, n] : counts)
        found.push_back({Rgba::FromRgb(rgb), n});
    colors = std::clamp(colors, 1, 256);
    std::vector<Rgba> palette;
    if (int(found.size()) <= colors) {
        for (const ColorCount& c : found)
            palette.push_back(c.color);
    } else {
        palette = octree ? Octree(found, colors) : MedianCut(std::move(found), colors);
    }
    if (palette.empty())
        palette.push_back({0, 0, 0, 255});
    return palette;
}

void DecreaseColors(Document& doc, const DepthOptions& o)
{
    const std::vector<Rgba> palette = DepthPaletteFor(doc, o);
    // PSP: Ordered dither only with the fixed palettes (optimized ones are not spread evenly enough for it).
    const Dither dither = o.method == DepthMethod::ErrorDiffusion                                  ? Dither::FloydSteinberg
        : o.method == DepthMethod::Ordered && o.palette == DepthPalette::Standard ? Dither::Bayer
                                                                                   : Dither::None;
    for (Layer& l : doc.Layers())
        if (l.px.size() == size_t(doc.Width()) * doc.Height())
            DitherToPalette(l.px, doc.Width(), doc.Height(), palette, dither, 100, o.reduceBleeding);
    doc.colorMode = ColorMode::Palette;
    doc.palette = palette;
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

void DecreaseToHighColor(Document& doc, bool sixtyFourK, bool errorDiffusion)
{
    const int w = doc.Width(), h = doc.Height();
    // Levels per channel, and a value's nearest level (spread over 0..255 as the 16-bit display shows them).
    const int levels[3] = {32, sixtyFourK ? 64 : 32, 32};
    auto snap = [](float v, int n) {
        const int step = int(std::lround(std::clamp(v, 0.f, 255.f) * (n - 1) / 255.f));
        return uint8_t(std::lround(step * 255.0 / (n - 1)));
    };
    for (Layer& l : doc.Layers()) {
        if (l.px.size() != size_t(w) * h)
            continue;
        // Floyd-Steinberg: this row's and the next row's carried error.
        std::vector<std::array<float, 3>> row(size_t(w) + 2), next(size_t(w) + 2);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                Rgba& p = l.px[size_t(y) * w + x];
                if (p.a == 0)
                    continue;
                uint8_t* channel[3] = {&p.r, &p.g, &p.b};
                for (int c = 0; c < 3; ++c) {
                    const float want = *channel[c] + (errorDiffusion ? row[size_t(x) + 1][size_t(c)] : 0.f);
                    const uint8_t got = snap(want, levels[c]);
                    if (errorDiffusion) {
                        const float e = std::clamp(want, 0.f, 255.f) - got;
                        row[size_t(x) + 2][size_t(c)] += e * 7 / 16;
                        next[size_t(x)][size_t(c)] += e * 3 / 16;
                        next[size_t(x) + 1][size_t(c)] += e * 5 / 16;
                        next[size_t(x) + 2][size_t(c)] += e * 1 / 16;
                    }
                    *channel[c] = got;
                }
            }
            row.swap(next);
            std::fill(next.begin(), next.end(), std::array<float, 3>{});
        }
    }
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

bool ReadPaletteFile(const std::string& path, std::vector<Rgba>& out, std::string& error)
{
    out.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "The file cannot be opened.";
        return false;
    }
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto clampByte = [](int v) { return uint8_t(std::clamp(v, 0, 255)); };
    if (data.starts_with("RIFF") && data.size() >= 24 && data.compare(8, 8, "PAL data") == 0) {
        // Microsoft: "RIFF" size "PAL data" size, then version, count and r g b flags per entry.
        const size_t count = uint8_t(data[22]) | size_t(uint8_t(data[23])) << 8;
        for (size_t i = 0; i < count && 24 + i * 4 + 3 <= data.size(); ++i)
            out.push_back({uint8_t(data[24 + i * 4]), uint8_t(data[25 + i * 4]), uint8_t(data[26 + i * 4]), 255});
    } else {
        std::istringstream text(data);
        std::string line;
        std::getline(text, line);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const bool gimp = line.starts_with("GIMP Palette"), jasc = line.starts_with("JASC-PAL");
        if (!gimp && !jasc) {
            error = "This is not a palette file.";
            return false;
        }
        if (jasc) {
            std::getline(text, line); // version
            std::getline(text, line); // count
        }
        while (std::getline(text, line)) {
            // GIMP's Name:, Columns: and # comments say nothing about the colours.
            const size_t first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos || line[first] == '#' || std::isalpha(static_cast<unsigned char>(line[first])))
                continue;
            std::istringstream words(line);
            int r, g, b;
            if (words >> r >> g >> b)
                out.push_back({clampByte(r), clampByte(g), clampByte(b), 255});
        }
    }
    if (out.size() > 256)
        out.resize(256);
    if (out.empty()) {
        error = "The palette has no colors.";
        return false;
    }
    return true;
}

bool WritePaletteFile(const std::string& path, const std::vector<Rgba>& palette, const std::string& name, std::string& error)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        error = "The file cannot be written.";
        return false;
    }
    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext == ".pal") {
        out << "JASC-PAL\r\n0100\r\n" << palette.size() << "\r\n";
        for (const Rgba& c : palette)
            out << int(c.r) << ' ' << int(c.g) << ' ' << int(c.b) << "\r\n";
    } else {
        out << "GIMP Palette\nName: " << name << "\nColumns: 16\n#\n";
        for (const Rgba& c : palette) {
            char line[64];
            std::snprintf(line, sizeof line, "%3d %3d %3d\t#%02x%02x%02x\n", c.r, c.g, c.b, c.r, c.g, c.b);
            out << line;
        }
    }
    if (!out) {
        error = "The file cannot be written.";
        return false;
    }
    return true;
}

void ApplyPalette(Document& doc, const std::vector<Rgba>& palette, ApplyPaletteMode mode)
{
    if (palette.empty())
        return;
    const int w = doc.Width(), h = doc.Height();
    const std::vector<Rgba> old = doc.palette;
    for (Layer& l : doc.Layers()) {
        if (l.px.size() != size_t(w) * h)
            continue;
        if (mode == ApplyPaletteMode::MaintainIndexes && doc.Paletted() && !old.empty()) {
            for (Rgba& p : l.px) {
                if (p.a == 0)
                    continue;
                const size_t i = size_t(NearestIndex(old, p));
                const Rgba c = i < palette.size() ? palette[i] : palette[size_t(NearestIndex(palette, p))];
                p = {c.r, c.g, c.b, p.a};
            }
        } else {
            DitherToPalette(l.px, w, h, palette, mode == ApplyPaletteMode::ErrorDiffusion ? Dither::FloydSteinberg : Dither::None, 100, false);
        }
    }
    doc.colorMode = ColorMode::Palette;
    doc.palette = palette;
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

void IncreasePalette(Document& doc, int colors)
{
    if (doc.colorMode != ColorMode::Palette || int(doc.palette.size()) >= colors)
        return;
    doc.palette.resize(size_t(colors), Rgba{0, 0, 0, 255});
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
