// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Inpaint.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>

namespace pictur::doc {

namespace {

using Pixel = std::array<float, 4>; // r, g, b, a (0..1)
constexpr int kRadius = 3;          // patches of 7 x 7
constexpr int kArea = (2 * kRadius + 1) * (2 * kRadius + 1);

struct Level {
    int w = 0, h = 0;
    std::vector<Pixel> c;
    std::vector<uint8_t> hole; // 1: to fill
    Pixel& At(int x, int y) { return c[size_t(y) * w + x]; }
    const Pixel& At(int x, int y) const { return c[size_t(y) * w + x]; }
};

// Half the size: each pixel the average of the four below; a hole wherever any of them is.
Level Halve(const Level& f)
{
    Level h;
    h.w = std::max(1, (f.w + 1) / 2);
    h.h = std::max(1, (f.h + 1) / 2);
    h.c.assign(size_t(h.w) * h.h, Pixel{});
    h.hole.assign(h.c.size(), 0);
    for (int y = 0; y < h.h; ++y)
        for (int x = 0; x < h.w; ++x) {
            Pixel sum{};
            int n = 0;
            bool hole = false;
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) {
                    const int sx = std::min(2 * x + dx, f.w - 1), sy = std::min(2 * y + dy, f.h - 1);
                    const size_t i = size_t(sy) * f.w + sx;
                    hole |= f.hole[i] != 0;
                    for (int k = 0; k < 4; ++k)
                        sum[size_t(k)] += f.c[i][size_t(k)];
                    ++n;
                }
            for (float& v : sum)
                v /= float(n);
            h.At(x, y) = sum;
            h.hole[size_t(y) * h.w + x] = hole ? 1 : 0;
        }
    return h;
}

// A first guess for the coarsest hole: filled from its rim inwards, each pixel the average of its known neighbours.
void FillFromRim(Level& l)
{
    std::vector<uint8_t> known(l.hole.size());
    for (size_t i = 0; i < known.size(); ++i)
        known[i] = l.hole[i] ? 0 : 1;
    for (bool progress = true; progress;) {
        progress = false;
        std::vector<std::pair<size_t, Pixel>> ring;
        for (int y = 0; y < l.h; ++y)
            for (int x = 0; x < l.w; ++x) {
                const size_t i = size_t(y) * l.w + x;
                if (known[i])
                    continue;
                Pixel sum{};
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= l.w || ny >= l.h || !known[size_t(ny) * l.w + nx])
                            continue;
                        for (int k = 0; k < 4; ++k)
                            sum[size_t(k)] += l.At(nx, ny)[size_t(k)];
                        ++n;
                    }
                if (n > 0) {
                    for (float& v : sum)
                        v /= float(n);
                    ring.push_back({i, sum});
                }
            }
        for (const auto& [i, c] : ring) {
            l.c[i] = c;
            known[i] = 1;
            progress = true;
        }
    }
}

struct Completion {
    Level& l;
    std::vector<uint8_t> valid; // patch centres whose whole patch is known
    std::vector<int> sources;   // their indices
    std::vector<int> targets;   // patch centres whose patch touches the hole
    std::vector<int> nnf;       // target pixel index -> source centre index
    std::vector<float> cost;
    std::mt19937 rng{12345};

    explicit Completion(Level& level) : l(level)
    {
        const int w = l.w, h = l.h;
        // Holes in each patch, by a summed-area table.
        std::vector<int> sum(size_t(w + 1) * (h + 1), 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                sum[size_t(y + 1) * (w + 1) + x + 1] = l.hole[size_t(y) * w + x] + sum[size_t(y) * (w + 1) + x + 1] + sum[size_t(y + 1) * (w + 1) + x] -
                                                       sum[size_t(y) * (w + 1) + x];
        auto holes = [&](int x0, int y0, int x1, int y1) { // inclusive-exclusive, clamped
            x0 = std::clamp(x0, 0, w), x1 = std::clamp(x1, 0, w), y0 = std::clamp(y0, 0, h), y1 = std::clamp(y1, 0, h);
            return sum[size_t(y1) * (w + 1) + x1] - sum[size_t(y0) * (w + 1) + x1] - sum[size_t(y1) * (w + 1) + x0] + sum[size_t(y0) * (w + 1) + x0];
        };
        valid.assign(size_t(w) * h, 0);
        for (int y = kRadius; y < h - kRadius; ++y)
            for (int x = kRadius; x < w - kRadius; ++x)
                if (holes(x - kRadius, y - kRadius, x + kRadius + 1, y + kRadius + 1) == 0) {
                    valid[size_t(y) * w + x] = 1;
                    sources.push_back(y * w + x);
                }
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (holes(x - kRadius, y - kRadius, x + kRadius + 1, y + kRadius + 1) > 0)
                    targets.push_back(y * w + x);
        nnf.assign(size_t(w) * h, -1);
        cost.assign(size_t(w) * h, std::numeric_limits<float>::max());
    }

    float Distance(int p, int q, float best) const
    {
        const int px = p % l.w, py = p / l.w, qx = q % l.w, qy = q / l.w;
        float d = 0;
        for (int dy = -kRadius; dy <= kRadius; ++dy) {
            const int y = py + dy;
            if (y < 0 || y >= l.h)
                continue;
            for (int dx = -kRadius; dx <= kRadius; ++dx) {
                const int x = px + dx;
                if (x < 0 || x >= l.w)
                    continue;
                const Pixel& a = l.At(x, y);
                const Pixel& b = l.At(qx + dx, qy + dy);
                for (int k = 0; k < 4; ++k) {
                    const float e = a[size_t(k)] - b[size_t(k)];
                    d += e * e;
                }
            }
            if (d >= best)
                return d;
        }
        return d;
    }

    int RandomSource() { return sources[std::uniform_int_distribution<size_t>(0, sources.size() - 1)(rng)]; }

    void Try(int p, int q)
    {
        if (q < 0 || !valid[size_t(q)] || q == nnf[size_t(p)])
            return;
        const float d = Distance(p, q, cost[size_t(p)]);
        if (d < cost[size_t(p)]) {
            cost[size_t(p)] = d;
            nnf[size_t(p)] = q;
        }
    }

    void Rescore()
    {
        for (int p : targets) {
            if (nnf[size_t(p)] < 0 || !valid[size_t(nnf[size_t(p)])])
                nnf[size_t(p)] = RandomSource();
            cost[size_t(p)] = Distance(p, nnf[size_t(p)], std::numeric_limits<float>::max());
        }
    }

    // PatchMatch: good matches spread to neighbours, then a random search round each, ever closer.
    void Match(int passes)
    {
        const int w = l.w, h = l.h;
        for (int pass = 0; pass < passes; ++pass) {
            const bool forward = pass % 2 == 0;
            const int step = forward ? 1 : -1;
            for (size_t n = 0; n < targets.size(); ++n) {
                const int p = targets[forward ? n : targets.size() - 1 - n];
                const int x = p % w, y = p / w;
                for (const auto& [nx, ny] : {std::pair{x - step, y}, {x, y - step}}) {
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                        continue;
                    const int q = nnf[size_t(ny) * w + nx];
                    if (q < 0)
                        continue;
                    const int sx = q % w + (x - nx), sy = q / w + (y - ny);
                    if (sx >= 0 && sy >= 0 && sx < w && sy < h)
                        Try(p, sy * w + sx);
                }
                const int q = nnf[size_t(p)];
                for (int radius = std::max(w, h); radius >= 1; radius /= 2) {
                    std::uniform_int_distribution<int> off(-radius, radius);
                    const int sx = std::clamp(q % w + off(rng), 0, w - 1), sy = std::clamp(q / w + off(rng), 0, h - 1);
                    Try(p, sy * w + sx);
                }
            }
        }
    }

    // Each hole pixel the vote of the patches over it, closer matches counting more.
    void Vote()
    {
        const int w = l.w, h = l.h;
        std::vector<float> spread;
        spread.reserve(targets.size());
        for (int p : targets)
            spread.push_back(cost[size_t(p)] / kArea);
        std::nth_element(spread.begin(), spread.begin() + spread.size() * 3 / 4, spread.end());
        const float sigma2 = std::max(spread.empty() ? 1e-4f : spread[spread.size() * 3 / 4], 1e-5f);
        std::vector<Pixel> acc(l.c.size(), Pixel{});
        std::vector<float> weight(l.c.size(), 0.f);
        for (int p : targets) {
            const int q = nnf[size_t(p)];
            const float wgt = std::exp(-cost[size_t(p)] / kArea / (2 * sigma2));
            const int px = p % w, py = p / w, qx = q % w, qy = q / w;
            for (int dy = -kRadius; dy <= kRadius; ++dy)
                for (int dx = -kRadius; dx <= kRadius; ++dx) {
                    const int x = px + dx, y = py + dy;
                    if (x < 0 || y < 0 || x >= w || y >= h || !l.hole[size_t(y) * w + x])
                        continue;
                    const size_t i = size_t(y) * w + x;
                    const Pixel& s = l.At(qx + dx, qy + dy);
                    for (int k = 0; k < 4; ++k)
                        acc[i][size_t(k)] += s[size_t(k)] * wgt;
                    weight[i] += wgt;
                }
        }
        for (size_t i = 0; i < l.c.size(); ++i)
            if (l.hole[i] && weight[i] > 0)
                for (int k = 0; k < 4; ++k)
                    l.c[i][size_t(k)] = acc[i][size_t(k)] / weight[i];
    }
};

// How thick the hole is: twice the number of erosions that empty it.
int HoleThickness(const Level& l)
{
    std::vector<uint8_t> m = l.hole;
    int k = 0;
    for (bool any = true; any; ++k) {
        any = false;
        std::vector<uint8_t> next(m.size(), 0);
        for (int y = 0; y < l.h; ++y)
            for (int x = 0; x < l.w; ++x) {
                if (!m[size_t(y) * l.w + x])
                    continue;
                bool inner = true;
                for (const auto& [dx, dy] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= l.w || ny >= l.h || !m[size_t(ny) * l.w + nx])
                        inner = false;
                }
                if (inner) {
                    next[size_t(y) * l.w + x] = 1;
                    any = true;
                }
            }
        m.swap(next);
    }
    return 2 * k;
}

} // namespace

void Inpaint(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& mask)
{
    // The hole's box, with a margin to take patches from.
    int x0 = width, y0 = height, x1 = -1, y1 = -1;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (mask[size_t(y) * width + x]) {
                x0 = std::min(x0, x);
                y0 = std::min(y0, y);
                x1 = std::max(x1, x);
                y1 = std::max(y1, y);
            }
    if (x1 < 0)
        return;
    const int margin = std::max(48, std::max(x1 - x0, y1 - y0) / 2);
    const int bx0 = std::max(0, x0 - margin), by0 = std::max(0, y0 - margin);
    const int bx1 = std::min(width, x1 + 1 + margin), by1 = std::min(height, y1 + 1 + margin);

    Level fine;
    fine.w = bx1 - bx0;
    fine.h = by1 - by0;
    fine.c.resize(size_t(fine.w) * fine.h);
    fine.hole.resize(fine.c.size());
    for (int y = 0; y < fine.h; ++y)
        for (int x = 0; x < fine.w; ++x) {
            const size_t s = size_t(y + by0) * width + x + bx0, i = size_t(y) * fine.w + x;
            const Rgba p = px[s];
            fine.c[i] = {p.r / 255.f, p.g / 255.f, p.b / 255.f, p.a / 255.f};
            fine.hole[i] = mask[s] ? 1 : 0;
        }

    // The pyramid: down until the hole is a couple of patches thick.
    std::vector<Level> levels{fine};
    for (int thick = HoleThickness(fine); thick > 2 * kRadius + 2 && levels.back().w > 8 * kRadius && levels.back().h > 8 * kRadius && levels.size() < 6;
         thick /= 2)
        levels.push_back(Halve(levels.back()));

    FillFromRim(levels.back());
    std::vector<int> nnf;
    for (int li = int(levels.size()) - 1; li >= 0; --li) {
        Level& l = levels[size_t(li)];
        if (li < int(levels.size()) - 1) {
            // The hole as the coarser level filled it, and its matches twice as far.
            const Level& coarse = levels[size_t(li + 1)];
            for (int y = 0; y < l.h; ++y)
                for (int x = 0; x < l.w; ++x)
                    if (l.hole[size_t(y) * l.w + x])
                        l.At(x, y) = coarse.At(std::min(x / 2, coarse.w - 1), std::min(y / 2, coarse.h - 1));
        }
        Completion c(l);
        if (c.sources.empty() || c.targets.empty())
            continue;
        if (!nnf.empty()) {
            const Level& coarse = levels[size_t(li + 1)];
            for (int p : c.targets) {
                const int x = p % l.w, y = p / l.w;
                const int cq = nnf[size_t(std::min(y / 2, coarse.h - 1)) * coarse.w + std::min(x / 2, coarse.w - 1)];
                if (cq >= 0) {
                    const int sx = (cq % coarse.w) * 2 + x % 2, sy = (cq / coarse.w) * 2 + y % 2;
                    if (sx < l.w && sy < l.h)
                        c.nnf[size_t(p)] = sy * l.w + sx;
                }
            }
        }
        c.Rescore();
        const int rounds = li == int(levels.size()) - 1 ? 15 : 6;
        for (int r = 0; r < rounds; ++r) {
            c.Match(2);
            c.Vote();
            c.Rescore();
        }
        if (li == 0) {
            // Last, sharp: each hole pixel the middle of its own best patch (votes average away fine texture).
            c.Match(2);
            std::vector<Pixel> sharp = l.c;
            for (int p : c.targets)
                if (l.hole[size_t(p)] && c.nnf[size_t(p)] >= 0)
                    sharp[size_t(p)] = l.c[size_t(c.nnf[size_t(p)])];
            l.c.swap(sharp);
        }
        nnf = c.nnf;
    }

    // Back into the picture, the soft edges of the mask blending.
    const Level& done = levels.front();
    for (int y = 0; y < done.h; ++y)
        for (int x = 0; x < done.w; ++x) {
            const size_t s = size_t(y + by0) * width + x + bx0;
            const float k = mask[s] / 255.f;
            if (k <= 0)
                continue;
            const Pixel& c = done.At(x, y);
            Rgba& p = px[s];
            auto mix = [k](uint8_t o, float n) { return uint8_t(std::clamp(std::lround(o + (n * 255 - o) * k), 0L, 255L)); };
            p = {mix(p.r, c[0]), mix(p.g, c[1]), mix(p.b, c[2]), mix(p.a, c[3])};
        }
}

std::vector<uint8_t> ScratchBox(int width, int height, float x0, float y0, float x1, float y1, float boxWidth, bool pointed)
{
    std::vector<uint8_t> mask(size_t(std::max(0, width)) * std::max(0, height), 0);
    const float dx = x1 - x0, dy = y1 - y0, len = std::hypot(dx, dy);
    const float ux = len > 0 ? dx / len : 1, uy = len > 0 ? dy / len : 0;
    const float half = std::max(0.5f, boxWidth / 2);
    // Pointed ends reach half the width beyond the ends, as PSP's.
    const float reach = pointed ? half : 0;
    const int bx0 = std::max(0, int(std::floor(std::min(x0, x1) - half - reach - 1))), bx1 = std::min(width, int(std::ceil(std::max(x0, x1) + half + reach + 1)));
    const int by0 = std::max(0, int(std::floor(std::min(y0, y1) - half - reach - 1))), by1 = std::min(height, int(std::ceil(std::max(y0, y1) + half + reach + 1)));
    for (int y = by0; y < by1; ++y)
        for (int x = bx0; x < bx1; ++x) {
            const float px = float(x) + 0.5f - x0, py = float(y) + 0.5f - y0;
            const float along = px * ux + py * uy, across = std::abs(-px * uy + py * ux);
            // Signed distance outside the shape (negative inside).
            float outside;
            if (pointed) {
                const float beyond = along < 0 ? -along : along > len ? along - len : 0;
                outside = std::max(across - half, (across + beyond) * 0.7071f - half * 0.7071f);
                if (beyond == 0)
                    outside = across - half;
            } else {
                outside = std::max(across - half, std::max(-along, along - len));
            }
            const float k = std::clamp(0.5f - outside, 0.f, 1.f);
            mask[size_t(y) * width + x] = uint8_t(std::lround(k * 255));
        }
    return mask;
}

} // namespace pictur::doc
