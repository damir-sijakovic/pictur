// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Selection.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <numbers>

namespace pictur::doc {

namespace {

constexpr int kSubScanlines = 4;

void RgbToHsv(Rgba c, float& h, float& s, float& v)
{
    const float r = c.r / 255.f, g = c.g / 255.f, b = c.b / 255.f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 0)
        h = 0;
    else if (mx == r)
        h = std::fmod((g - b) / d + 6.f, 6.f) / 6.f;
    else if (mx == g)
        h = ((b - r) / d + 2.f) / 6.f;
    else
        h = ((r - g) / d + 4.f) / 6.f;
}

// One horizontal box blur pass of radius r over each row (or column via stride).
void BoxBlur1D(Mask& m, int count, int length, int step, int lineStep, int r)
{
    std::vector<int> line(size_t(length) + 1);
    for (int i = 0; i < count; ++i) {
        uint8_t* base = &m[size_t(i) * lineStep];
        // Prefix sums make each output pixel O(1).
        line[0] = 0;
        for (int k = 0; k < length; ++k)
            line[size_t(k) + 1] = line[size_t(k)] + base[size_t(k) * step];
        for (int k = 0; k < length; ++k) {
            const int a = std::max(0, k - r), b = std::min(length, k + r + 1);
            base[size_t(k) * step] = uint8_t((line[size_t(b)] - line[size_t(a)] + (b - a) / 2) / (b - a));
        }
    }
}

// Sliding max (dilate) or min (erode) of radius r along rows or columns, O(1) per pixel.
void MaxMin1D(Mask& m, int count, int length, int step, int lineStep, int r, bool max)
{
    std::vector<uint8_t> out(static_cast<size_t>(length));
    std::deque<int> q;
    for (int i = 0; i < count; ++i) {
        uint8_t* base = &m[size_t(i) * lineStep];
        q.clear();
        auto better = [&](uint8_t a, uint8_t b) { return max ? a >= b : a <= b; };
        int next = 0;
        for (int k = 0; k < length; ++k) {
            while (next < length && next <= k + r) {
                while (!q.empty() && better(base[size_t(next) * step], base[size_t(q.back()) * step]))
                    q.pop_back();
                q.push_back(next++);
            }
            while (q.front() < k - r)
                q.pop_front();
            out[size_t(k)] = base[size_t(q.front()) * step];
        }
        for (int k = 0; k < length; ++k)
            base[size_t(k) * step] = out[size_t(k)];
    }
}

} // namespace

Mask RasterizePolygon(int width, int height, const std::vector<PointF>& pts, bool antialias)
{
    Mask mask(size_t(width) * height, 0);
    if (pts.size() < 3)
        return mask;
    float minY = pts[0].y, maxY = pts[0].y;
    for (const PointF& p : pts) {
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    const int y0 = std::max(0, int(std::floor(minY))), y1 = std::min(height, int(std::ceil(maxY)) + 1);
    std::vector<float> row(size_t(width) + 1);
    std::vector<float> xs;
    const int subs = antialias ? kSubScanlines : 1;
    for (int y = y0; y < y1; ++y) {
        std::fill(row.begin(), row.end(), 0.f);
        for (int s = 0; s < subs; ++s) {
            const float sy = float(y) + (float(s) + 0.5f) / float(subs);
            xs.clear();
            for (size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++) {
                const PointF a = pts[j], b = pts[i];
                if ((a.y > sy) != (b.y > sy))
                    xs.push_back(a.x + (sy - a.y) * (b.x - a.x) / (b.y - a.y));
            }
            std::sort(xs.begin(), xs.end());
            for (size_t k = 0; k + 1 < xs.size(); k += 2) {
                float xa = std::clamp(xs[k], 0.f, float(width)), xb = std::clamp(xs[k + 1], 0.f, float(width));
                if (!antialias) {
                    // Pixel centres inside the span.
                    xa = std::ceil(xa - 0.5f);
                    xb = std::ceil(xb - 0.5f);
                }
                if (xb <= xa)
                    continue;
                // Exact horizontal coverage: partial first and last pixels, full ones between.
                const int ia = int(xa), ib = int(xb);
                if (ia == ib) {
                    row[size_t(ia)] += xb - xa;
                    continue;
                }
                row[size_t(ia)] += float(ia + 1) - xa;
                for (int x = ia + 1; x < ib; ++x)
                    row[size_t(x)] += 1.f;
                if (ib < width)
                    row[size_t(ib)] += xb - float(ib);
            }
        }
        for (int x = 0; x < width; ++x)
            mask[size_t(y) * width + x] = uint8_t(std::clamp(row[size_t(x)] / float(subs), 0.f, 1.f) * 255.f + .5f);
    }
    return mask;
}

std::vector<PointF> ShapeOutline(SelectionShape shape, PointF a, PointF b)
{
    float x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y), x1 = std::max(a.x, b.x), y1 = std::max(a.y, b.y);
    const bool square = shape == SelectionShape::Square || shape == SelectionShape::RoundedSquare || shape == SelectionShape::Circle;
    if (square) {
        // Equal sides, growing from the corner where the drag started.
        const float side = std::max(x1 - x0, y1 - y0);
        x0 = b.x >= a.x ? a.x : a.x - side;
        y0 = b.y >= a.y ? a.y : a.y - side;
        x1 = x0 + side;
        y1 = y0 + side;
    }
    std::vector<PointF> pts;
    constexpr float kPi = std::numbers::pi_v<float>;
    switch (shape) {
    case SelectionShape::Rectangle:
    case SelectionShape::Square:
        pts = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
        break;
    case SelectionShape::Ellipse:
    case SelectionShape::Circle: {
        const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = (x1 - x0) / 2, ry = (y1 - y0) / 2;
        const int n = std::clamp(int((rx + ry) * 1.5f), 16, 720);
        for (int i = 0; i < n; ++i) {
            const float t = 2 * kPi * float(i) / float(n);
            pts.push_back({cx + rx * std::cos(t), cy + ry * std::sin(t)});
        }
        break;
    }
    case SelectionShape::RoundedRectangle:
    case SelectionShape::RoundedSquare: {
        // Corner radius a fifth of the smaller side.
        const float r = std::min(x1 - x0, y1 - y0) / 5;
        const int n = std::max(4, int(r));
        auto corner = [&](float cx, float cy, float start) {
            for (int i = 0; i <= n; ++i) {
                const float t = start + kPi / 2 * float(i) / float(n);
                pts.push_back({cx + r * std::cos(t), cy + r * std::sin(t)});
            }
        };
        corner(x1 - r, y0 + r, -kPi / 2);
        corner(x1 - r, y1 - r, 0);
        corner(x0 + r, y1 - r, kPi / 2);
        corner(x0 + r, y0 + r, kPi);
        break;
    }
    }
    return pts;
}

void Feather(Mask& mask, int width, int height, int radius)
{
    if (radius <= 0)
        return;
    // Three box blurs of radius r/2 approximate a Gaussian reaching about r pixels.
    const int r = std::max(1, radius / 2);
    for (int pass = 0; pass < 3; ++pass) {
        BoxBlur1D(mask, height, width, 1, width, r);
        BoxBlur1D(mask, width, height, width, 1, r);
    }
}

void ExpandContract(Mask& mask, int width, int height, int n)
{
    if (n == 0)
        return;
    const int r = std::abs(n);
    MaxMin1D(mask, height, width, 1, width, r, n > 0);
    MaxMin1D(mask, width, height, width, 1, r, n > 0);
}

void CombineMasks(Mask& dst, const Mask& src, Combine mode)
{
    if (mode == Combine::Replace || dst.size() != src.size()) {
        dst = src;
        return;
    }
    for (size_t i = 0; i < dst.size(); ++i)
        dst[i] = mode == Combine::Add ? std::max(dst[i], src[i]) : uint8_t(dst[i] * (255 - src[i]) / 255);
}

IRect MaskBounds(const Mask& mask, int width, int height)
{
    IRect r{width, height, 0, 0};
    for (int y = 0; y < height; ++y) {
        const uint8_t* row = &mask[size_t(y) * width];
        int first = -1, last = -1;
        for (int x = 0; x < width; ++x)
            if (row[x]) {
                if (first < 0)
                    first = x;
                last = x;
            }
        if (first < 0)
            continue;
        r.x0 = std::min(r.x0, first);
        r.x1 = std::max(r.x1, last + 1);
        r.y0 = std::min(r.y0, y);
        r.y1 = y + 1;
    }
    return r.Empty() ? IRect{} : r;
}

Mask ColorRegion(const std::vector<Rgba>& px, int width, int height, int sx, int sy, int mode, int tolerance, bool contiguous)
{
    Mask mask(size_t(width) * height, 0);
    if (sx < 0 || sy < 0 || sx >= width || sy >= height)
        return mask;
    const Rgba seed = px[size_t(sy) * width + sx];
    float sh, ss, sv;
    RgbToHsv(seed, sh, ss, sv);
    const float tol = float(tolerance) / 200.f;
    auto matches = [&](Rgba c) {
        switch (mode) {
        case 0: return true; // None
        case 1: return std::max({std::abs(c.r - seed.r), std::abs(c.g - seed.g), std::abs(c.b - seed.b), std::abs(c.a - seed.a)}) <=
                       int(tol * 255);
        case 2: {
            float h, s, v;
            RgbToHsv(c, h, s, v);
            const float d = std::fabs(h - sh);
            return std::min(d, 1.f - d) <= tol * .5f;
        }
        case 3: {
            float h, s, v;
            RgbToHsv(c, h, s, v);
            return std::fabs(v - sv) <= tol;
        }
        default: return std::abs(c.a - seed.a) <= int(tol * 255);
        }
    };
    if (!contiguous) {
        for (size_t i = 0; i < px.size(); ++i)
            mask[i] = matches(px[i]) ? 255 : 0;
        return mask;
    }
    std::vector<std::pair<int, int>> stack{{sx, sy}};
    while (!stack.empty()) {
        auto [x, y] = stack.back();
        stack.pop_back();
        if (mask[size_t(y) * width + x] || !matches(px[size_t(y) * width + x]))
            continue;
        int x0 = x, x1 = x;
        while (x0 > 0 && !mask[size_t(y) * width + x0 - 1] && matches(px[size_t(y) * width + x0 - 1]))
            --x0;
        while (x1 + 1 < width && !mask[size_t(y) * width + x1 + 1] && matches(px[size_t(y) * width + x1 + 1]))
            ++x1;
        for (int i = x0; i <= x1; ++i) {
            mask[size_t(y) * width + i] = 255;
            if (y > 0 && !mask[size_t(y - 1) * width + i])
                stack.push_back({i, y - 1});
            if (y + 1 < height && !mask[size_t(y + 1) * width + i])
                stack.push_back({i, y + 1});
        }
    }
    return mask;
}

std::vector<OutlineRun> MaskOutline(const Mask& mask, int width, int height, const IRect& bounds)
{
    std::vector<OutlineRun> runs;
    if (bounds.Empty())
        return runs;
    auto in = [&](int x, int y) { return x >= 0 && y >= 0 && x < width && y < height && mask[size_t(y) * width + x] >= 128; };
    // Horizontal edges: between rows y-1 and y.
    for (int y = bounds.y0; y <= bounds.y1; ++y) {
        int start = -1;
        bool startTop = false;
        for (int x = bounds.x0; x <= bounds.x1; ++x) {
            const bool a = x < bounds.x1 && in(x, y - 1), b = x < bounds.x1 && in(x, y);
            const bool edge = a != b;
            if (edge && start >= 0 && a != startTop) { // edge changes side: end the run
                runs.push_back({start, y, x, y});
                start = -1;
            }
            if (edge && start < 0) {
                start = x;
                startTop = a;
            } else if (!edge && start >= 0) {
                runs.push_back({start, y, x, y});
                start = -1;
            }
        }
    }
    // Vertical edges: between columns x-1 and x.
    for (int x = bounds.x0; x <= bounds.x1; ++x) {
        int start = -1;
        bool startLeft = false;
        for (int y = bounds.y0; y <= bounds.y1; ++y) {
            const bool a = y < bounds.y1 && in(x - 1, y), b = y < bounds.y1 && in(x, y);
            const bool edge = a != b;
            if (edge && start >= 0 && a != startLeft) {
                runs.push_back({x, start, x, y});
                start = -1;
            }
            if (edge && start < 0) {
                start = y;
                startLeft = a;
            } else if (!edge && start >= 0) {
                runs.push_back({x, start, x, y});
                start = -1;
            }
        }
    }
    return runs;
}

} // namespace pictur::doc
