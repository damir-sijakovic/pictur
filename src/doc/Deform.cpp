#include "doc/Deform.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

namespace {

// 3x3 projective transform, row major.
using Mat3 = std::array<double, 9>;

// The transform taking the unit square (0,0) (1,0) (1,1) (0,1) to the quad's corners.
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

} // namespace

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
    const IRect& clip)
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
                          .Intersect({0, 0, width, height});
    if (box.Empty())
        return {};
    const Mat3 inv = Inverse(SquareToQuad(to));
    const double fw = from.W(), fh = from.H();

    // Bilinear sample at source position (sx, sy) with pixels at whole numbers, as PSP maps them
    // (measured: scaling 200 -> 300 px matched within one level); outside the source rectangle is
    // transparent. Colours are mixed premultiplied so edges stay clean.
    auto sample = [&](double sx, double sy, Rgba& out) -> bool {
        const double u = sx, v = sy;
        const int i = int(std::floor(u)), j = int(std::floor(v));
        const double fu = u - i, fv = v - j;
        double r = 0, g = 0, b = 0, a = 0;
        for (int k = 0; k < 4; ++k) {
            const int x = i + (k & 1), y = j + (k >> 1);
            const double w = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv);
            if (w <= 0 || x < from.x0 || y < from.y0 || x >= from.x1 || y >= from.y1)
                continue;
            const Rgba& p = src[size_t(y) * width + x];
            const double pa = p.a / 255.0 * w;
            r += p.r * pa;
            g += p.g * pa;
            b += p.b * pa;
            a += pa;
        }
        if (a <= 1e-6)
            return false;
        out = {uint8_t(std::clamp(std::lround(r / a), 0L, 255L)), uint8_t(std::clamp(std::lround(g / a), 0L, 255L)),
            uint8_t(std::clamp(std::lround(b / a), 0L, 255L)), uint8_t(std::clamp(std::lround(a * 255), 0L, 255L))};
        return true;
    };

    IRect changed;
    for (int y = box.y0; y < box.y1; ++y)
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
            if (!sample(from.x0 + s * fw, from.y0 + t * fh, c))
                continue;
            // Over whatever is left of the layer underneath.
            Rgba& d = dst[size_t(y) * width + x];
            const double ca = c.a / 255.0, da = d.a / 255.0, oa = ca + da * (1 - ca);
            if (oa <= 0)
                continue;
            auto ch = [&](uint8_t s1, uint8_t d1) { return uint8_t(std::lround((s1 * ca + d1 * da * (1 - ca)) / oa)); };
            d = {ch(c.r, d.r), ch(c.g, d.g), ch(c.b, d.b), uint8_t(std::lround(oa * 255))};
            changed = changed.Union({x, y, x + 1, y + 1});
        }
    return changed;
}

} // namespace pictur::doc
