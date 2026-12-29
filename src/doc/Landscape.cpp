// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#include "doc/Landscape.hpp"

#include "doc/Filter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>

namespace pictur::doc {

namespace {

// The pen's colour: RGBA 0..1 (may leave the range until clamped), with its operations.
struct Col {
    double r = 1, g = 1, b = 1, a = 1;
    Col add(const Col& o) const { return {r + o.r, g + o.g, b + o.b, a + o.a}; }
    Col sub(const Col& o) const { return {r - o.r, g - o.g, b - o.b, a - o.a}; }
    Col scale(double t, double e) const { return {r * t, g * t, b * t, a * e}; }
    Col scale(double t) const { return scale(t, t); }
    Col clamp() const
    {
        auto c = [](double v) { return std::clamp(v, 0.0, 1.0); };
        return {c(r), c(g), c(b), c(a)};
    }
    Col lerp(const Col& o, double e) const { return add(o.sub(*this).scale(std::clamp(e, 0.0, 1.0))); }
    // As the pen's rgba() string: each channel cut to whole levels (and the browser keeping it within 0..255).
    Col css() const
    {
        auto q = [](double v) { return std::clamp(double(int(std::floor(255 * v))), 0.0, 255.0) / 255; };
        return {q(r), q(g), q(b), std::clamp(a, 0.0, 1.0)};
    }
};

Col Hsla(double h, double s, double l, double a = 1)
{
    const double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    auto f = [&](double t) {
        t = std::fmod(std::fmod(t, 1.0) + 1, 1.0);
        return t < 1.0 / 6 ? p + 6 * (q - p) * t : t < 0.5 ? q : t < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - t) * 6 : p;
    };
    return {f(h + 1.0 / 3), f(h), f(h - 1.0 / 3), a};
}

// The pen's seeded random numbers: xorshift on JavaScript's 32-bit integers.
struct Xorshift {
    int32_t r = 1;
    double operator()(double hi = 1, double lo = 0)
    {
        r ^= int32_t(uint32_t(r) << 13);
        r ^= int32_t(uint32_t(r) >> 17);
        r ^= int32_t(uint32_t(r) << 5);
        return lo + (hi - lo) * std::abs(double(r % 1000000000)) / 1e9;
    }
    Col mutate(const Col& c, double t = 0.05, double e = 0)
    {
        const double dr = (*this)(t, -t), dg = (*this)(t, -t), db = (*this)(t, -t), da = (*this)(e, -e);
        return Col{c.r + dr, c.g + dg, c.b + db, c.a + da}.clamp();
    }
};

// A gradient's colour at t (0..1 between stops at the given offsets), interpolated premultiplied as canvases do.
Col Stops(const std::vector<std::pair<double, Col>>& stops, double t)
{
    if (t <= stops.front().first)
        return stops.front().second;
    for (size_t i = 1; i < stops.size(); ++i)
        if (t <= stops[i].first) {
            const auto& [t0, c0] = stops[i - 1];
            const auto& [t1, c1] = stops[i];
            const double f = t1 > t0 ? (t - t0) / (t1 - t0) : 1;
            const double a = c0.a + (c1.a - c0.a) * f;
            if (a <= 0)
                return {0, 0, 0, 0};
            auto ch = [&](double x0, double x1) { return (x0 * c0.a + (x1 * c1.a - x0 * c0.a) * f) / a; };
            return {ch(c0.r, c1.r), ch(c0.g, c1.g), ch(c0.b, c1.b), a};
        }
    return stops.back().second;
}

} // namespace

void Landscape(std::vector<Rgba>& px, int width, int height, const IRect& area0, const std::vector<uint8_t>& mask, const LandscapeSettings& set)
{
    const IRect area = area0.Intersect({0, 0, width, height});
    if (area.Empty() || px.size() != size_t(width) * height)
        return;
    const int W = area.W(), H = area.H();
    constexpr double kW = 1920, kH = 1080; // the pen's canvas
    // The canvas scaled to cover the area, centred.
    const double k = std::max(W / kW, H / kH), offX = W / 2.0 - kW / 2 * k, offY = H / 2.0 - kH / 2 * k;
    auto penX = [&](double x) { return (x + 0.5 - offX) / k; };
    auto penY = [&](double y) { return (y + 0.5 - offY) / k; };
    std::vector<double> img(size_t(W) * H * 3, 0.0);
    auto at = [&](int x, int y) { return &img[(size_t(y) * W + x) * 3]; };

    // The scene, as the pen's w() picks it (its Math.random from the seed here).
    std::mt19937 mt(set.seed);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    auto e = [&](double hi = 1, double lo = 0) { return lo + (hi - lo) * uni(mt); };
    const int32_t seed = int32_t(e(1e9));
    const double hue = e();
    const double nS = e(), nL = e(0.5);
    const Col skyTop = Hsla(hue, nS, nL);
    const double hH = hue + e(0.3, 0.7), hS = e(), hL = e(0.8, 0.2);
    const Col skyBottom = Hsla(hH, hS, hL);
    const double d = e(1e3);
    const double br = e(0.1, 0.9), bg = e(0.1, 0.9), bb = e(0.1, 0.9);
    e(1, 1); // its alpha (always 1), drawn all the same
    const Col base{br, bg, bb, 1};
    const double camera = e(12, 1) * (e() < 0.5 ? 1 : -1);
    const bool rough = e() < 0.5, shower = e() < 0.5;
    int suns = 0;
    if (e() >= 0.03) {
        const double q = e();
        suns = int(1 + q * q * 5);
    }
    const double f = 0; // the animation's first frame: nothing has moved yet

    Xorshift a;
    a.r = seed;
    const double horizon = 600 + a(300);

    // The sky.
    const Col top = skyTop.css(), bottom = skyBottom.css();
    ParallelRows(H, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const Col c = top.lerp(bottom, penY(y) / horizon);
            for (int x = 0; x < W; ++x) {
                double* p = at(x, y);
                p[0] = c.r, p[1] = c.g, p[2] = c.b;
            }
        }
    });

    // Lighter: added. A pen rectangle's light spread over the pixels it covers.
    auto addRect = [&](double x, double y, double w, double h, const Col& c) {
        const double X0 = x * k + offX, Y0 = y * k + offY, X1 = (x + w) * k + offX, Y1 = (y + h) * k + offY;
        for (int py = std::max(0, int(std::floor(Y0))); py < std::min(H, int(std::ceil(Y1))); ++py)
            for (int pxl = std::max(0, int(std::floor(X0))); pxl < std::min(W, int(std::ceil(X1))); ++pxl) {
                const double cov = std::max(0.0, std::min(X1, pxl + 1.0) - std::max(X0, double(pxl))) * std::max(0.0, std::min(Y1, py + 1.0) - std::max(Y0, double(py)));
                double* p = at(pxl, py);
                p[0] += c.r * c.a * cov, p[1] += c.g * c.a * cov, p[2] += c.b * c.a * cov;
            }
    };

    // Stars.
    for (int n = 4000; n--;) {
        const double size = a(2, 1);
        const double sh = a(), ss = std::pow(a(), 3), sl = std::pow(a(), 2);
        const Col c = Hsla(sh, ss, sl).css();
        const double x = std::fmod(a(kW) + a(9) * f, kW + 20) - 10, y = a(horizon);
        if (set.stars)
            addRect(x, y, size, size, c);
    }

    // Suns: their disks, then (the numbers drawn again from the same point) their glows, added.
    if (suns) {
        const int32_t saved = a.r;
        for (int pass = 2; pass--;) {
            a.r = saved;
            for (int i = suns; i--;) {
                const double radius = i ? std::pow(a(), 2) * 5 + 9 : std::pow(a(), 3) * 30 + 20;
                const double ch = a(), cs = a(), cl = a(0.5, 1);
                const Col c = Hsla(ch, cs, cl);
                const double cx = a(kW), cy = a(horizon - 300);
                if (pass) {
                    const Col m1 = a.mutate(c, 0.3), m2 = a.mutate(c, 0.3).scale(1, 0);
                    if (!set.suns)
                        continue;
                    const std::vector<std::pair<double, Col>> stops{{0, c.css()}, {0.8, m1.css()}, {1, m2.css()}};
                    const int x0 = std::max(0, int(std::floor((cx - radius) * k + offX))), x1 = std::min(W, int(std::ceil((cx + radius) * k + offX)) + 1);
                    const int y0 = std::max(0, int(std::floor((cy - radius) * k + offY))), y1 = std::min(H, int(std::ceil((cy + radius) * k + offY)) + 1);
                    for (int y = y0; y < y1; ++y)
                        for (int x = x0; x < x1; ++x) {
                            const double t = std::hypot(penX(x) - cx, penY(y) - cy) / radius;
                            if (t >= 1)
                                continue;
                            const Col g = Stops(stops, t);
                            double* p = at(x, y);
                            p[0] += (g.r - p[0]) * g.a, p[1] += (g.g - p[1]) * g.a, p[2] += (g.b - p[2]) * g.a;
                        }
                } else if (set.suns) {
                    const double R = 400 * radius;
                    const std::vector<std::pair<double, Col>> stops{{0, c.scale(0.3, 1).css()}, {0.1, c.scale(0.1, 1).css()}, {1, c.scale(0, 1).css()}};
                    ParallelRows(H, [&](int r0, int r1) {
                        for (int y = r0; y < r1; ++y)
                            for (int x = 0; x < W; ++x) {
                                const double t = std::hypot(penX(x) - cx, penY(y) - cy) / R;
                                if (t >= 1)
                                    continue;
                                const Col g = Stops(stops, t);
                                double* p = at(x, y);
                                p[0] += g.r * g.a, p[1] += g.g * g.a, p[2] += g.b * g.a;
                            }
                    });
                }
            }
        }
    }

    // Meteors: a tail fading behind (added), a round head.
    const double dir = a() > 0.5 ? -1 : 1;
    for (int n = shower ? 100 : 20; n--;) {
        const double lw = a(4, 1), vy = a(99, shower ? 19 : 9);
        const double lh = a(), ls = std::pow(a(), 7), ll = a(1, 0.5);
        const Col head = Hsla(lh, ls, ll).css();
        const double sw = kW + 1000, sh = horizon + 1000;
        const double vx = !shower || a() < 0.02 ? a(-99, 99) : (vy + a(-10, 10)) * dir;
        const double x = std::fmod(a(sw) + f * vx, sw) - 500, y = std::fmod(a(sh) + f * vy, sh) - 500;
        const double len = a(0.5, 3);
        const double tx = x - len * vx, ty = y - len * vy;
        const double th = a(), ts = std::pow(a(), 9), tl = a(0.1, 0.5);
        const Col tail = Hsla(th, ts, tl).css();
        if (!set.meteors)
            continue;
        // The tail: a line lw wide from the head back, its light fading along it.
        const double dx = tx - x, dy = ty - y, len2 = dx * dx + dy * dy;
        const double reach = lw / 2 + 1;
        const int x0 = std::max(0, int(std::floor((std::min(x, tx) - reach) * k + offX))), x1 = std::min(W, int(std::ceil((std::max(x, tx) + reach) * k + offX)));
        const int y0 = std::max(0, int(std::floor((std::min(y, ty) - reach) * k + offY))), y1 = std::min(H, int(std::ceil((std::max(y, ty) + reach) * k + offY)));
        for (int py = y0; py < y1; ++py)
            for (int pxl = x0; pxl < x1; ++pxl) {
                const double qx = penX(pxl) - x, qy = penY(py) - y;
                const double t = len2 > 0 ? (qx * dx + qy * dy) / len2 : 0;
                if (t < 0 || t > 1)
                    continue; // butt ends, as the canvas draws them
                const double dist = std::hypot(qx - dx * t, qy - dy * t);
                const double cov = std::clamp((lw / 2 - dist) * k + 0.5, 0.0, 1.0);
                if (cov <= 0)
                    continue;
                const double alpha = (1 - t) * cov;
                double* p = at(pxl, py);
                p[0] += tail.r * alpha, p[1] += tail.g * alpha, p[2] += tail.b * alpha;
            }
        // The head, laid over.
        const double rr = lw / 2;
        for (int py = std::max(0, int(std::floor((y - rr - 1) * k + offY))); py < std::min(H, int(std::ceil((y + rr + 1) * k + offY))); ++py)
            for (int pxl = std::max(0, int(std::floor((x - rr - 1) * k + offX))); pxl < std::min(W, int(std::ceil((x + rr + 1) * k + offX))); ++pxl) {
                const double cov = std::clamp((rr - std::hypot(penX(pxl) - x, penY(py) - y)) * k + 0.5, 0.0, 1.0);
                if (cov <= 0)
                    continue;
                double* p = at(pxl, py);
                p[0] += (head.r - p[0]) * cov, p[1] += (head.g - p[1]) * cov, p[2] += (head.b - p[2]) * cov;
            }
    }

    // Mountains: seven layers, near ones lower, bigger and further from the sky's colour.
    Col m = base;
    for (int r = 0; ++r < 8;) {
        const double amp = a(0.3, 1);
        double slope = 0, h = 0;
        const double g = r * r * 1000.0 + f * camera * (r - 1) * (r - 1);
        int64_t p = int64_t(g);
        const double u = std::fmod(g, 1.0) - 1;
        const double baseY = horizon - 250 + r * r * 13;
        // The outline: a slope kicked now and then, pulled back towards level; point t at x = (t + u - 1) * r.
        std::vector<double> ys(3000);
        for (int t = 3000; t--;) {
            const double kick = 10 * std::sin(std::pow(double(++p) + d, 2));
            if (std::abs(kick) < 1)
                slope = kick * (rough ? 3 : 1.5) * amp;
            slope -= h / 2000;
            h += slope;
            ys[size_t(t)] = h * std::pow(double(r), 0.7) / 2 + baseY;
        }
        const Col fill = m.lerp(skyTop, 1 - 0.2 * r);
        const Col deep = a.mutate(fill.sub(Col{1, 1, 1, 0}), 0.4);
        const std::vector<std::pair<double, Col>> stops{{0, fill.clamp().css()}, {1, deep.css()}};
        m = a.mutate(m, std::pow(a(), 2) * 0.3);
        if (!set.mountains)
            continue;
        ParallelRows(W, [&](int c0, int c1) {
            for (int x = c0; x < c1; ++x) {
                // The outline's height here (between its points).
                const double tf = std::clamp(penX(x) / r - u + 1, 0.0, 2999.0);
                const int t0 = int(tf), t1 = std::min(2999, t0 + 1);
                const double edge = ys[size_t(t0)] + (ys[size_t(t1)] - ys[size_t(t0)]) * (tf - t0);
                const int yTop = std::max(0, int(std::floor(edge * k + offY)));
                for (int y = yTop; y < H; ++y) {
                    // Soft at the outline: the part of the pixel below it.
                    const double cov = std::clamp((y + 1 - (edge * k + offY)), 0.0, 1.0);
                    if (cov <= 0)
                        continue;
                    const Col c = Stops(stops, (penY(y) - (baseY - 100)) / 400);
                    double* q = at(x, y);
                    q[0] += (c.r - q[0]) * cov, q[1] += (c.g - q[1]) * cov, q[2] += (c.b - q[2]) * cov;
                }
            }
        });
    }

    // Into the picture (inside the selection).
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(area.y0 + y) * width + area.x0 + x;
            const double kk = mask.empty() ? 1.0 : mask[i] / 255.0;
            if (kk <= 0)
                continue;
            const double* c = at(x, y);
            Rgba& o = px[i];
            auto ch = [&](double v, uint8_t under) { return uint8_t(std::lround(under + (std::clamp(v, 0.0, 1.0) * 255 - under) * kk)); };
            o = {ch(c[0], o.r), ch(c[1], o.g), ch(c[2], o.b), uint8_t(std::lround(o.a + (255 - o.a) * kk))};
        }
}

IRect LandscapeLayer(Document& doc, const std::vector<Rgba>& original, const LandscapeSettings& s)
{
    std::vector<Rgba> result = original;
    const IRect area = doc.HasSelection() ? doc.EditArea() : doc.Bounds();
    Landscape(result, doc.Width(), doc.Height(), area, doc.HasSelection() ? doc.SelectionMask() : std::vector<uint8_t>{}, s);
    Layer& layer = doc.Current();
    if (layer.lockAlpha)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    doc.Invalidate(area);
    return area;
}

} // namespace pictur::doc
