// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Transform.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

namespace {

// One output pixel's taps along an axis.
struct Taps {
    int first = 0;
    std::vector<float> weights;
};

enum class Filter { Nearest, Area, Hamming, Cubic };

Filter FilterFor(ResizeType type, bool enlarge)
{
    switch (type) {
    case ResizeType::Pixel: return Filter::Nearest;
    case ResizeType::Bicubic: return Filter::Cubic;
    case ResizeType::Bilinear: return enlarge ? Filter::Hamming : Filter::Area;
    case ResizeType::Smart: break;
    }
    return enlarge ? Filter::Cubic : Filter::Area;
}

double Hamming(double x)
{
    x = std::abs(x);
    if (x == 0)
        return 1;
    if (x >= 1)
        return 0;
    const double px = x * std::numbers::pi;
    return std::sin(px) / px * (0.54 + 0.46 * std::cos(px));
}

double Cubic(double x)
{
    constexpr double a = -0.5;
    x = std::abs(x);
    if (x < 1)
        return ((a + 2) * x - (a + 3)) * x * x + 1;
    if (x < 2)
        return ((a * x - 5 * a) * x + 8 * a) * x - 4 * a;
    return 0;
}

// Taps mapping n source pixels onto m, pixel centres lined up; taps past the edges land on the edge pixel.
std::vector<Taps> MakeTaps(int n, int m, Filter filter)
{
    std::vector<Taps> out(static_cast<size_t>(m));
    const double scale = double(n) / m;
    for (int i = 0; i < m; ++i) {
        Taps& t = out[size_t(i)];
        const double centre = (i + 0.5) * scale; // in source pixels, edges at whole numbers
        std::vector<double> w(size_t(n), 0.0);
        int lo = n, hi = -1;
        auto add = [&](int j, double v) {
            j = std::clamp(j, 0, n - 1);
            w[size_t(j)] += v;
            lo = std::min(lo, j);
            hi = std::max(hi, j);
        };
        switch (filter) {
        case Filter::Nearest: add(int(std::floor(centre)), 1); break;
        case Filter::Area: {
            const double a = i * scale, b = (i + 1) * scale;
            for (int j = int(std::floor(a)); j < int(std::ceil(b)); ++j)
                add(j, std::min(b, j + 1.0) - std::max(a, double(j)));
            break;
        }
        case Filter::Hamming:
        case Filter::Cubic: {
            const double support = filter == Filter::Hamming ? 1 : 2;
            for (int j = int(std::floor(centre - support - 0.5)); j <= int(std::ceil(centre + support - 0.5)); ++j) {
                const double d = j + 0.5 - centre;
                add(j, filter == Filter::Hamming ? Hamming(d) : Cubic(d));
            }
            break;
        }
        }
        double sum = 0;
        for (int j = lo; j <= hi; ++j)
            sum += w[size_t(j)];
        t.first = lo;
        for (int j = lo; j <= hi; ++j)
            t.weights.push_back(float(w[size_t(j)] / (sum != 0 ? sum : 1)));
    }
    return out;
}

// Premultiplied float pixel.
struct PF {
    float r = 0, g = 0, b = 0, a = 0;
};

Rgba FromPremultiplied(const PF& p)
{
    const float a = std::clamp(p.a, 0.f, 255.f);
    if (a < 0.5f)
        return {0, 0, 0, 0};
    auto ch = [a](float v) { return uint8_t(std::clamp(std::lround(v * 255.f / a), 0L, 255L)); };
    return {ch(p.r), ch(p.g), ch(p.b), uint8_t(std::lround(a))};
}

} // namespace

std::vector<Rgba> ResamplePixels(const std::vector<Rgba>& src, int width, int height, int newWidth, int newHeight, ResizeType type)
{
    const std::vector<Taps> tx = MakeTaps(width, newWidth, FilterFor(type, newWidth > width));
    const std::vector<Taps> ty = MakeTaps(height, newHeight, FilterFor(type, newHeight > height));
    // Horizontal pass into premultiplied floats, then vertical.
    std::vector<PF> mid(size_t(newWidth) * height);
    for (int y = 0; y < height; ++y) {
        const Rgba* row = &src[size_t(y) * width];
        for (int x = 0; x < newWidth; ++x) {
            const Taps& t = tx[size_t(x)];
            PF s;
            for (size_t k = 0; k < t.weights.size(); ++k) {
                const Rgba p = row[t.first + int(k)];
                const float w = t.weights[k] * p.a / 255.f;
                s.r += p.r * w;
                s.g += p.g * w;
                s.b += p.b * w;
                s.a += t.weights[k] * p.a;
            }
            mid[size_t(y) * newWidth + x] = s;
        }
    }
    std::vector<Rgba> out(size_t(newWidth) * newHeight);
    for (int y = 0; y < newHeight; ++y) {
        const Taps& t = ty[size_t(y)];
        for (int x = 0; x < newWidth; ++x) {
            PF s;
            for (size_t k = 0; k < t.weights.size(); ++k) {
                const PF& p = mid[size_t(t.first + int(k)) * newWidth + x];
                const float w = t.weights[k];
                s.r += p.r * w;
                s.g += p.g * w;
                s.b += p.b * w;
                s.a += p.a * w;
            }
            out[size_t(y) * newWidth + x] = FromPremultiplied(s);
        }
    }
    return out;
}

void RotatedSize(int width, int height, double degrees, int& newWidth, int& newHeight)
{
    const double r = degrees * std::numbers::pi / 180, c = std::abs(std::cos(r)), s = std::abs(std::sin(r));
    // Measured: 200 x 200 turned 30 degrees becomes 273 x 273 (273.2).
    newWidth = std::max(1, int(std::lround(width * c + height * s - 1e-6)));
    newHeight = std::max(1, int(std::lround(width * s + height * c - 1e-6)));
}

std::vector<Rgba> RotatePixels(const std::vector<Rgba>& src, int width, int height, double degrees, int newWidth, int newHeight, Rgba fill)
{
    std::vector<Rgba> out(size_t(newWidth) * newHeight, fill);
    const double norm = std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0);
    const int quarter = int(std::lround(norm / 90.0)) % 4;
    if (std::abs(norm - std::lround(norm / 90.0) * 90.0) < 1e-9) {
        // Whole quarter turns: an exact move of every pixel.
        const int ox = (newWidth - (quarter % 2 ? height : width)) / 2, oy = (newHeight - (quarter % 2 ? width : height)) / 2;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                int dx = x, dy = y;
                switch (quarter) {
                case 1: dx = height - 1 - y; dy = x; break;
                case 2: dx = width - 1 - x; dy = height - 1 - y; break;
                case 3: dx = y; dy = width - 1 - x; break;
                default: break;
                }
                dx += ox;
                dy += oy;
                if (dx >= 0 && dy >= 0 && dx < newWidth && dy < newHeight)
                    out[size_t(dy) * newWidth + dx] = src[size_t(y) * width + x];
            }
        return out;
    }
    // Bilinear: each destination pixel centre turned back into the source about the centres. Pixels
    // past the source edge count as the fill, so the edges come out smooth.
    const double r = degrees * std::numbers::pi / 180, c = std::cos(r), s = std::sin(r);
    const double scx = width / 2.0, scy = height / 2.0, dcx = newWidth / 2.0, dcy = newHeight / 2.0;
    const PF fillP{fill.r * fill.a / 255.f, fill.g * fill.a / 255.f, fill.b * fill.a / 255.f, float(fill.a)};
    for (int y = 0; y < newHeight; ++y)
        for (int x = 0; x < newWidth; ++x) {
            const double px = x + 0.5 - dcx, py = y + 0.5 - dcy;
            // Clockwise on screen (y down): inverse turn.
            const double u = c * px + s * py + scx - 0.5, v = -s * px + c * py + scy - 0.5;
            const int i = int(std::floor(u)), j = int(std::floor(v));
            if (i < -1 || j < -1 || i >= width || j >= height)
                continue;
            const float fu = float(u - i), fv = float(v - j);
            PF sum;
            for (int k = 0; k < 4; ++k) {
                const int sx = i + (k & 1), sy = j + (k >> 1);
                const float w = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv);
                PF p = fillP;
                if (sx >= 0 && sy >= 0 && sx < width && sy < height) {
                    const Rgba q = src[size_t(sy) * width + sx];
                    p = {q.r * q.a / 255.f, q.g * q.a / 255.f, q.b * q.a / 255.f, float(q.a)};
                }
                sum.r += p.r * w;
                sum.g += p.g * w;
                sum.b += p.b * w;
                sum.a += p.a * w;
            }
            out[size_t(y) * newWidth + x] = FromPremultiplied(sum);
        }
    return out;
}

std::vector<Rgba> PlacePixels(const std::vector<Rgba>& src, int width, int height, int newWidth, int newHeight, int left, int top, Rgba fill)
{
    std::vector<Rgba> out(size_t(newWidth) * newHeight, fill);
    const int x0 = std::max(0, left), x1 = std::min(newWidth, left + width);
    for (int y = std::max(0, top); y < std::min(newHeight, top + height); ++y)
        if (x1 > x0)
            std::copy_n(&src[size_t(y - top) * width + (x0 - left)], x1 - x0, &out[size_t(y) * newWidth + x0]);
    return out;
}

namespace {

// New canvas in a layer mask: white, hiding nothing more.
constexpr Rgba kMaskFill{255, 255, 255, 255};

Rgba FillFor(const Layer& l, Rgba background)
{
    return l.background ? Rgba{background.r, background.g, background.b, 255} : Rgba{0, 0, 0, 0};
}

} // namespace

void ResizeImage(Document& doc, int newWidth, int newHeight, ResizeType type, bool allLayers, Rgba background)
{
    doc.SetEditMask(false);
    const int w = doc.Width(), h = doc.Height();
    if (allLayers || doc.LayerCount() == 1) {
        std::vector<std::vector<Rgba>> pixels, masks;
        for (const Layer& l : doc.Layers()) {
            pixels.push_back(ResamplePixels(l.px, w, h, newWidth, newHeight, type));
            masks.push_back(l.HasMask() ? ResamplePixels(l.mask, w, h, newWidth, newHeight, type) : std::vector<Rgba>{});
        }
        doc.SetCanvas(newWidth, newHeight, std::move(pixels), std::move(masks));
        return;
    }
    // Only the current layer: scaled from the top-left corner, clipped to the canvas.
    Layer& l = doc.Current();
    l.px = PlacePixels(ResamplePixels(l.px, w, h, newWidth, newHeight, type), newWidth, newHeight, w, h, 0, 0, FillFor(l, background));
    if (l.HasMask())
        l.mask = PlacePixels(ResamplePixels(l.mask, w, h, newWidth, newHeight, type), newWidth, newHeight, w, h, 0, 0, kMaskFill);
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

void RotateImage(Document& doc, double degrees, bool allLayers, Rgba background)
{
    doc.SetEditMask(false);
    const int w = doc.Width(), h = doc.Height();
    if (allLayers || doc.LayerCount() == 1) {
        int nw = w, nh = h;
        RotatedSize(w, h, degrees, nw, nh);
        std::vector<std::vector<Rgba>> pixels, masks;
        for (const Layer& l : doc.Layers()) {
            pixels.push_back(RotatePixels(l.px, w, h, degrees, nw, nh, FillFor(l, background)));
            masks.push_back(l.HasMask() ? RotatePixels(l.mask, w, h, degrees, nw, nh, kMaskFill) : std::vector<Rgba>{});
        }
        doc.SetCanvas(nw, nh, std::move(pixels), std::move(masks));
        return;
    }
    // Only the current layer, turned about the canvas centre and clipped to it.
    Layer& l = doc.Current();
    l.px = RotatePixels(l.px, w, h, degrees, w, h, FillFor(l, background));
    if (l.HasMask())
        l.mask = RotatePixels(l.mask, w, h, degrees, w, h, kMaskFill);
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

void ResizeCanvas(Document& doc, int newWidth, int newHeight, int left, int top, Rgba background)
{
    doc.SetEditMask(false);
    std::vector<std::vector<Rgba>> pixels, masks;
    for (const Layer& l : doc.Layers()) {
        pixels.push_back(PlacePixels(l.px, doc.Width(), doc.Height(), newWidth, newHeight, left, top, FillFor(l, background)));
        masks.push_back(l.HasMask() ? PlacePixels(l.mask, doc.Width(), doc.Height(), newWidth, newHeight, left, top, kMaskFill) : std::vector<Rgba>{});
    }
    doc.SetCanvas(newWidth, newHeight, std::move(pixels), std::move(masks));
}

} // namespace pictur::doc
