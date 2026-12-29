// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Deform.hpp"

#include "doc/Filter.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numbers>

namespace pictur::doc {

Mat3 SquareToQuad(const Quad& q)
{
    const double x0 = q[0].x, y0 = q[0].y, x1 = q[1].x, y1 = q[1].y, x2 = q[2].x, y2 = q[2].y, x3 = q[3].x, y3 = q[3].y;
    const double sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3;
    if (std::abs(sx) < 1e-9 && std::abs(sy) < 1e-9) // parallelogram: affine
        return {x1 - x0, x3 - x0, x0, y1 - y0, y3 - y0, y0, 0, 0, 1};
    const double dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2;
    const double den = dx1 * dy2 - dx2 * dy1;
    const double g = (sx * dy2 - dx2 * sy) / den, h = (dx1 * sy - sx * dy1) / den;
    return {x1 - x0 + g * x1, x3 - x0 + h * x3, x0, y1 - y0 + g * y1, y3 - y0 + h * y3, y0, g, h, 1};
}

Mat3 Inverse(const Mat3& m)
{
    const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
    const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    double det = a * A + b * B + c * C;
    if (std::abs(det) < 1e-12)
        det = 1e-12;
    return {A / det, -(b * i - c * h) / det, (b * f - c * e) / det, B / det, (a * i - c * g) / det, -(a * f - c * d) / det, C / det,
        -(a * h - b * g) / det, (a * e - b * d) / det};
}

Quad QuadFromRect(const IRect& r)
{
    return {PointF{float(r.x0), float(r.y0)}, PointF{float(r.x1), float(r.y0)}, PointF{float(r.x1), float(r.y1)}, PointF{float(r.x0), float(r.y1)}};
}

IRect ContentBounds(const std::vector<Rgba>& px, int width, int height)
{
    int x0 = width, y0 = height, x1 = -1, y1 = -1;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (px[size_t(y) * width + x].a) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
    if (x1 < 0)
        return {0, 0, width, height};
    return {x0, y0, x1 + 1, y1 + 1};
}

IRect WarpInto(const std::vector<Rgba>& src, int width, int height, const IRect& from, const Quad& to, std::vector<Rgba>& dst,
    const IRect& clip, WarpQuality quality)
{
    return WarpBuffer(src, width, height, 0, 0, from, to, dst, width, height, 0, 0, clip, quality);
}

IRect WarpBuffer(const std::vector<Rgba>& src, int srcW, int srcH, int srcX, int srcY, const IRect& from, const Quad& to,
    std::vector<Rgba>& dst, int dstW, int dstH, int dstX, int dstY, const IRect& clip, WarpQuality quality)
{
    if (from.Empty())
        return {};
    float minX = to[0].x, maxX = to[0].x, minY = to[0].y, maxY = to[0].y;
    for (const PointF& p : to) {
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    const IRect box = IRect{int(std::floor(minX)) - 1, int(std::floor(minY)) - 1, int(std::ceil(maxX)) + 1, int(std::ceil(maxY)) + 1}
                          .Intersect(clip)
                          .Intersect({dstX, dstY, dstX + dstW, dstY + dstH});
    if (box.Empty())
        return {};
    const Mat3 inv = Inverse(SquareToQuad(to));
    const double fw = from.W(), fh = from.H();
    // The source rectangle, within what the source buffer holds.
    const IRect inside = from.Intersect({srcX, srcY, srcX + srcW, srcY + srcH});

    // Smart: bicubic when the content grows, bilinear when it shrinks (the quad's area against the rectangle's).
    if (quality == WarpQuality::Smart) {
        const double area = 0.5 * std::abs((to[0].x * to[1].y - to[1].x * to[0].y) + (to[1].x * to[2].y - to[2].x * to[1].y) +
                                           (to[2].x * to[3].y - to[3].x * to[2].y) + (to[3].x * to[0].y - to[0].x * to[3].y));
        quality = area >= fw * fh ? WarpQuality::Bicubic : WarpQuality::Bilinear;
    }
    auto cubic = [](double x) { // Keys, a = -0.5
        x = std::abs(x);
        return x < 1 ? (1.5 * x - 2.5) * x * x + 1 : x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0.0;
    };
    auto lanczos = [](double x) {
        x = std::abs(x);
        if (x < 1e-9)
            return 1.0;
        if (x >= 3)
            return 0.0;
        const double px = std::numbers::pi * x;
        return 3 * std::sin(px) * std::sin(px / 3) / (px * px);
    };
    const int taps = quality == WarpQuality::Lanczos ? 3 : quality == WarpQuality::Bicubic ? 2 : 1;

    // A sample at source position (sx, sy), pixels at whole numbers (as PSP maps them: scaling 200 -> 300 px matched
    // within one level); outside the source rectangle is transparent. Colours mixed premultiplied, so edges stay clean.
    auto sample = [&](double sx, double sy, Rgba& out) -> bool {
        double r = 0, g = 0, b = 0, a = 0;
        auto add = [&](int x, int y, double w) {
            if (w == 0 || x < inside.x0 || y < inside.y0 || x >= inside.x1 || y >= inside.y1)
                return;
            const Rgba& p = src[size_t(y - srcY) * srcW + (x - srcX)];
            const double pa = p.a / 255.0 * w;
            r += p.r * pa;
            g += p.g * pa;
            b += p.b * pa;
            a += pa;
        };
        if (quality == WarpQuality::Pixel) {
            add(int(std::floor(sx)), int(std::floor(sy)), 1); // whole blocks, the last row and column included
        } else {
            const int i = int(std::floor(sx)), j = int(std::floor(sy));
            const double fu = sx - i, fv = sy - j;
            for (int ky = 1 - taps; ky <= taps; ++ky)
                for (int kx = 1 - taps; kx <= taps; ++kx) {
                    double w;
                    if (taps == 1)
                        w = (kx ? fu : 1 - fu) * (ky ? fv : 1 - fv);
                    else if (taps == 2)
                        w = cubic(kx - fu) * cubic(ky - fv);
                    else
                        w = lanczos(kx - fu) * lanczos(ky - fv);
                    add(i + kx, j + ky, w);
                }
        }
        if (a <= 1e-6)
            return false;
        out = {uint8_t(std::clamp(std::lround(r / a), 0L, 255L)), uint8_t(std::clamp(std::lround(g / a), 0L, 255L)),
            uint8_t(std::clamp(std::lround(b / a), 0L, 255L)), uint8_t(std::clamp(std::lround(std::min(a, 1.0) * 255), 0L, 255L))};
        return true;
    };

    // Bilinear (the Deform tool's preview while dragging) without the general kernel loop, in floats.
    auto bilinear = [&](float sx, float sy, Rgba& out) -> bool {
        const int i = int(std::floor(sx)), j = int(std::floor(sy));
        const float fu = sx - float(i), fv = sy - float(j);
        float r = 0, g = 0, b = 0, a = 0;
        const float wt[4] = {(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv};
        for (int k = 0; k < 4; ++k) {
            const int x = i + (k & 1), y = j + (k >> 1);
            if (x < inside.x0 || y < inside.y0 || x >= inside.x1 || y >= inside.y1)
                continue;
            const Rgba& p = src[size_t(y - srcY) * srcW + (x - srcX)];
            const float pa = float(p.a) * (1.f / 255) * wt[k];
            r += float(p.r) * pa, g += float(p.g) * pa, b += float(p.b) * pa, a += pa;
        }
        if (a <= 1e-6f)
            return false;
        const float inv = 1 / a;
        out = {uint8_t(std::min(255.f, r * inv + 0.5f)), uint8_t(std::min(255.f, g * inv + 0.5f)), uint8_t(std::min(255.f, b * inv + 0.5f)),
            uint8_t(std::min(a, 1.f) * 255 + 0.5f)};
        return true;
    };

    // Rows in bands across the cores; each band notes what it changed, row by row.
    std::mutex merge;
    IRect changed;
    ParallelRows(box.H(), [&](int b0, int b1) {
    IRect band;
    for (int y = box.y0 + b0; y < box.y0 + b1; ++y) {
        int first = box.x1, last = box.x0 - 1;
        for (int x = box.x0; x < box.x1; ++x) {
            // The pixel in destination space, mapped back into the unit square, then the source.
            const double px = x, py = y;
            const double w = inv[6] * px + inv[7] * py + inv[8];
            if (std::abs(w) < 1e-12)
                continue;
            const double s = (inv[0] * px + inv[1] * py + inv[2]) / w, t = (inv[3] * px + inv[4] * py + inv[5]) / w;
            if (s < -0.01 || t < -0.01 || s > 1.01 || t > 1.01)
                continue;
            Rgba c;
            if (!(quality == WarpQuality::Bilinear ? bilinear(float(from.x0 + s * fw), float(from.y0 + t * fh), c) : sample(from.x0 + s * fw, from.y0 + t * fh, c)) ||
                c.a == 0)
                continue;
            // Over whatever is left of the layer underneath (onto nothing, or opaque: the sample itself).
            Rgba& d = dst[size_t(y - dstY) * dstW + (x - dstX)];
            if (c.a == 255 || d.a == 0) {
                d = c;
                first = std::min(first, x), last = std::max(last, x);
                continue;
            }
            const double ca = c.a / 255.0, da = d.a / 255.0, oa = ca + da * (1 - ca);
            if (oa <= 0)
                continue;
            auto ch = [&](uint8_t s1, uint8_t d1) { return uint8_t(std::lround((s1 * ca + d1 * da * (1 - ca)) / oa)); };
            d = {ch(c.r, d.r), ch(c.g, d.g), ch(c.b, d.b), uint8_t(std::lround(oa * 255))};
            first = std::min(first, x), last = std::max(last, x);
        }
        if (last >= first)
            band = band.Union({first, y, last + 1, y + 1});
    }
    const std::lock_guard<std::mutex> lock(merge);
    changed = changed.Union(band);
    }, (long long)box.W() * box.H());
    return changed;
}

} // namespace pictur::doc
