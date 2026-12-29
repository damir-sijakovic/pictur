// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#include "doc/OilPaint.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace pictur::doc {

namespace {

constexpr int kTile = 64;
constexpr float kDelta = 1.f / 60; // a fixed step, for the same result at any frame rate (as Fluid Paint)
constexpr int kVertices = 10;

// Gossett and Chen's RYB cube: the colour at each corner, red-yellow-blue (0..1) in, RGB out.
constexpr float kCorners[8][3] = {
    {1, 1, 1},             // no paint: white
    {1, 0, 0},             // red
    {1, 1, 0},             // yellow
    {1, 0.5f, 0},          // red + yellow: orange
    {0.163f, 0.373f, 0.6f}, // blue
    {0.5f, 0, 0.5f},       // red + blue: purple
    {0, 0.66f, 0.2f},      // yellow + blue: green
    {0.2f, 0.094f, 0},     // all three: near black
};

std::array<float, 3> RybToRgb(float r, float y, float b)
{
    r = std::clamp(r, 0.f, 1.f), y = std::clamp(y, 0.f, 1.f), b = std::clamp(b, 0.f, 1.f);
    std::array<float, 3> out{};
    for (int c = 0; c < 3; ++c) {
        auto lerp = [](float a, float b2, float t) { return a + (b2 - a) * t; };
        const float x00 = lerp(kCorners[0][c], kCorners[1][c], r), x10 = lerp(kCorners[2][c], kCorners[3][c], r);
        const float x01 = lerp(kCorners[4][c], kCorners[5][c], r), x11 = lerp(kCorners[6][c], kCorners[7][c], r);
        out[size_t(c)] = lerp(lerp(x00, x10, y), lerp(x01, x11, y), b);
    }
    return out;
}

// RGB to RYB: the cube inverted once on a 33^3 grid (damped Gauss-Newton, held inside the cube), then looked up
// trilinearly. Colours the cube cannot make (pure cyan...) come out as its nearest.
class RybTable {
public:
    RybTable()
    {
        table_.resize(size_t(kN) * kN * kN);
        for (int i = 0; i < kN; ++i)
            for (int j = 0; j < kN; ++j)
                for (int k = 0; k < kN; ++k)
                    table_[Index(i, j, k)] = Solve({float(i) / (kN - 1), float(j) / (kN - 1), float(k) / (kN - 1)});
    }
    std::array<float, 3> Lookup(float r, float g, float b) const
    {
        const float fr = std::clamp(r, 0.f, 1.f) * (kN - 1), fg = std::clamp(g, 0.f, 1.f) * (kN - 1), fb = std::clamp(b, 0.f, 1.f) * (kN - 1);
        const int i = std::min(int(fr), kN - 2), j = std::min(int(fg), kN - 2), k = std::min(int(fb), kN - 2);
        const float u = fr - float(i), v = fg - float(j), w = fb - float(k);
        std::array<float, 3> out{};
        for (int di = 0; di < 2; ++di)
            for (int dj = 0; dj < 2; ++dj)
                for (int dk = 0; dk < 2; ++dk) {
                    const float wt = (di ? u : 1 - u) * (dj ? v : 1 - v) * (dk ? w : 1 - w);
                    const auto& t = table_[Index(i + di, j + dj, k + dk)];
                    for (int c = 0; c < 3; ++c)
                        out[size_t(c)] += t[size_t(c)] * wt;
                }
        return out;
    }

private:
    static constexpr int kN = 33;
    static size_t Index(int i, int j, int k) { return (size_t(i) * kN + j) * kN + k; }
    static std::array<float, 3> Solve(const std::array<float, 3>& target)
    {
        std::array<float, 3> x{1 - target[0], 1 - target[1], 1 - target[2]};
        for (auto& v : x)
            v = std::clamp(v, 0.f, 1.f);
        for (int it = 0; it < 30; ++it) {
            const auto f = RybToRgb(x[0], x[1], x[2]);
            float res[3], jac[3][3];
            for (int c = 0; c < 3; ++c)
                res[c] = f[size_t(c)] - target[size_t(c)];
            for (int p = 0; p < 3; ++p) {
                auto xp = x;
                const float h = xp[size_t(p)] > 0.5f ? -1e-3f : 1e-3f;
                xp[size_t(p)] += h;
                const auto fp = RybToRgb(xp[0], xp[1], xp[2]);
                for (int c = 0; c < 3; ++c)
                    jac[c][p] = (fp[size_t(c)] - f[size_t(c)]) / h;
            }
            // (J^T J + lambda I) d = -J^T r
            double a[3][3], g[3];
            for (int p = 0; p < 3; ++p) {
                g[p] = 0;
                for (int c = 0; c < 3; ++c)
                    g[p] -= double(jac[c][p]) * res[c];
                for (int q = 0; q < 3; ++q) {
                    a[p][q] = p == q ? 1e-4 : 0;
                    for (int c = 0; c < 3; ++c)
                        a[p][q] += double(jac[c][p]) * jac[c][q];
                }
            }
            const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                               a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
            if (std::abs(det) < 1e-12)
                break;
            double d[3];
            for (int p = 0; p < 3; ++p) {
                double m[3][3];
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c)
                        m[r][c] = c == p ? g[r] : a[r][c];
                d[p] = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])) /
                       det;
            }
            for (int p = 0; p < 3; ++p)
                x[size_t(p)] = std::clamp(x[size_t(p)] + float(d[p]), 0.f, 1.f);
        }
        return x;
    }
    std::vector<std::array<float, 3>> table_;
};

const RybTable& Ryb()
{
    static const RybTable table;
    return table;
}

} // namespace

std::array<float, 3> RgbToRyb(float r, float g, float b) { return Ryb().Lookup(r, g, b); }

struct OilStroke::Tile {
    std::array<float, kTile * kTile * 4> paint{}; // colour (RYB or RGB) and thickness
    std::array<float, kTile * kTile * 2> vel{};   // pixels a step
    std::array<uint8_t, kTile * kTile> dirty{};   // the paint here has changed: drawn from it, not the layer
};

OilStroke::OilStroke(Document& doc, const OilBrushSettings& settings) : doc_(doc), s_(settings)
{
    area_ = doc_.EditArea();
    length_ = float(std::clamp(s_.size, 4, 200));
    segment_ = length_ / float(kVertices - 1);
    // Pressing harder holds the brush lower, so its bristles bend and splay (Fluid Paint: height 2 for length 4.5).
    height_ = length_ * (0.75f - 0.5f * float(std::clamp(s_.pressure, 0, 100)) / 100);
    fluidity_ = 0.6f + 0.3f * float(std::clamp(s_.wetness, 0, 100)) / 100;
    const float r = s_.color.r / 255.f, g = s_.color.g / 255.f, b = s_.color.b / 255.f;
    if (s_.natural) {
        const auto ryb = Ryb().Lookup(r, g, b);
        brushPaint_ = {ryb[0], ryb[1], ryb[2], 1};
    } else {
        brushPaint_ = {r, g, b, 1};
    }
}

OilStroke::~OilStroke() = default;

OilStroke::Tile& OilStroke::TileAt(int tx, int ty)
{
    const int64_t key = (int64_t(ty) << 32) | uint32_t(tx);
    auto& slot = tiles_[key];
    if (!slot) {
        // As the layer was when the stroke began, no thickness, still.
        slot = std::make_unique<Tile>();
        const std::vector<Rgba>& snap = doc_.EditSnapshot();
        const std::vector<Rgba>& px = snap.size() == doc_.Current().px.size() ? snap : doc_.Current().px;
        const int w = doc_.Width(), h = doc_.Height();
        for (int y = 0; y < kTile; ++y)
            for (int x = 0; x < kTile; ++x) {
                const int ix = tx * kTile + x, iy = ty * kTile + y;
                float* p = &slot->paint[size_t(y * kTile + x) * 4];
                if (ix < 0 || iy < 0 || ix >= w || iy >= h)
                    continue;
                const Rgba c = px[size_t(iy) * w + ix];
                const float r = c.r / 255.f, g = c.g / 255.f, b = c.b / 255.f;
                if (s_.natural) {
                    const auto ryb = Ryb().Lookup(r, g, b);
                    p[0] = ryb[0], p[1] = ryb[1], p[2] = ryb[2];
                } else {
                    p[0] = r, p[1] = g, p[2] = b;
                }
            }
    }
    return *slot;
}

void OilStroke::PlaceBristles(bool reset)
{
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    const int count = std::clamp(s_.bristles, 10, 100);
    if (reset) {
        bristles_.assign(size_t(count), Bristle{});
        for (Bristle& b : bristles_) {
            // Roots spread over a disc of 0.3 the length; each bristle a little stiffer or softer.
            const float a = unit(rng) * 2 * std::numbers::pi_v<float>, r = std::sqrt(unit(rng)) * length_ * 0.3f;
            b.offsetX = std::cos(a) * r;
            b.offsetY = std::sin(a) * r;
            b.stiffness = 1 + (unit(rng) - 0.5f) * 2 * 0.3f;
            for (int j = 0; j < kVertices; ++j)
                b.p[size_t(j)] = b.prev[size_t(j)] = {brushX_ + b.offsetX, brushY_ + b.offsetY, std::max(0.f, height_ - float(j) * segment_)};
        }
    }
}

void OilStroke::SimulateBristles()
{
    // Verlet steps with damping and gravity, then constraint passes (Fluid Paint: 20 iterations). Gravity is strong
    // enough (in pixels) to keep the bristles on the canvas, as the brush is pressed down onto it.
    const float gravity = 0.3f * segment_;
    for (Bristle& b : bristles_) {
        b.p[0] = b.prev[0] = {brushX_ + b.offsetX, brushY_ + b.offsetY, height_};
        for (int j = 1; j < kVertices; ++j) {
            Vec3& p = b.p[size_t(j)];
            const Vec3 old = p;
            // Points on the canvas drag (friction): they keep little of their sideways motion.
            const float slide = p.z <= 0.01f ? 0.2f : 0.6f;
            p.x += (p.x - b.prev[size_t(j)].x) * slide;
            p.y += (p.y - b.prev[size_t(j)].y) * slide;
            p.z += (p.z - b.prev[size_t(j)].z) * 0.6f - gravity;
            b.prev[size_t(j)] = old;
        }
        for (int it = 0; it < 20; ++it) {
            auto keep = [&](int i, int k, float rest, float strength, bool onlyApart) {
                Vec3 &a = b.p[size_t(i)], &c = b.p[size_t(k)];
                const float dx = c.x - a.x, dy = c.y - a.y, dz = c.z - a.z, d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d < 1e-6f || (onlyApart && d >= rest))
                    return;
                const float k2 = (d - rest) / d * strength;
                if (i == 0) {
                    c.x -= dx * k2, c.y -= dy * k2, c.z -= dz * k2;
                } else {
                    a.x += dx * k2 * 0.5f, a.y += dy * k2 * 0.5f, a.z += dz * k2 * 0.5f;
                    c.x -= dx * k2 * 0.5f, c.y -= dy * k2 * 0.5f, c.z -= dz * k2 * 0.5f;
                }
            };
            for (int j = 0; j + 1 < kVertices; ++j)
                keep(j, j + 1, segment_, 1, false);
            // Bending: neighbours two apart held near straight, the more so the stiffer the bristle.
            for (int j = 0; j + 2 < kVertices; ++j)
                keep(j, j + 2, 2 * segment_, 0.1f * b.stiffness, true);
            for (int j = 1; j < kVertices; ++j)
                b.p[size_t(j)].z = std::max(0.f, b.p[size_t(j)].z);
        }
    }
}

void OilStroke::MoveTo(float x, float y)
{
    brushX_ = fromX_ = toX_ = x;
    brushY_ = fromY_ = toY_ = y;
    PlaceBristles(true);
    // Settle the bristles onto the canvas before painting.
    for (int i = 0; i < 10; ++i)
        SimulateBristles();
    Step(true);
}

void OilStroke::LineTo(float x, float y)
{
    toX_ = x;
    toY_ = y;
}

void OilStroke::Advance(double seconds)
{
    pending_ += seconds;
    const int steps = std::min(6, int(pending_ / kDelta));
    if (steps <= 0)
        return;
    pending_ -= steps * kDelta;
    pending_ = std::min(pending_, double(kDelta));
    fromX_ = brushX_;
    fromY_ = brushY_;
    for (int k = 1; k <= steps; ++k) {
        const float t = float(k) / float(steps);
        brushX_ = fromX_ + (toX_ - fromX_) * t;
        brushY_ = fromY_ + (toY_ - fromY_) * t;
        SimulateBristles();
        Step(true);
    }
}

void OilStroke::Finish()
{
    // The paint flows on for a moment after the brush lifts (Fluid Paint simulates 60 frames after a splat).
    for (int i = 0; i < 40 && !active_.Empty(); ++i)
        Step(false);
}

void OilStroke::Step(bool brushDown)
{
    // The region: where paint still moves, and round the brush.
    IRect box = active_;
    if (brushDown) {
        const float reach = length_ * 1.3f;
        box = box.Union({int(std::floor(brushX_ - reach)), int(std::floor(brushY_ - reach)), int(std::ceil(brushX_ + reach)), int(std::ceil(brushY_ + reach))});
    }
    if (box.Empty())
        return;
    box = IRect{box.x0 - 3, box.y0 - 3, box.x1 + 3, box.y1 + 3}.Intersect(area_);
    if (box.Empty())
        return;
    const int bw = box.W(), bh = box.H();
    const size_t n = size_t(bw) * bh;
    std::vector<float> paint(n * 4), vel(n * 2);
    std::vector<uint8_t> dirty(n);
    auto forTiles = [&](auto&& fn) {
        for (int ty = box.y0 / kTile; ty <= (box.y1 - 1) / kTile; ++ty)
            for (int tx = box.x0 / kTile; tx <= (box.x1 - 1) / kTile; ++tx) {
                Tile& t = TileAt(tx, ty);
                const int x0 = std::max(box.x0, tx * kTile), x1 = std::min(box.x1, (tx + 1) * kTile);
                const int y0 = std::max(box.y0, ty * kTile), y1 = std::min(box.y1, (ty + 1) * kTile);
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x)
                        fn(t, size_t((y - ty * kTile) * kTile + (x - tx * kTile)), size_t(y - box.y0) * bw + (x - box.x0));
            }
    };
    forTiles([&](Tile& t, size_t ti, size_t di) {
        std::copy_n(&t.paint[ti * 4], 4, &paint[di * 4]);
        std::copy_n(&t.vel[ti * 2], 2, &vel[di * 2]);
    });

    // Bristles on the canvas lay paint and drag it along.
    if (brushDown) {
        // A segment paints where it is near the canvas, the more the nearer (its lower end counts).
        const float contact = segment_ * 0.5f + 1.5f, width = std::max(1.2f, length_ * 0.04f), half = width / 2;
        for (const Bristle& b : bristles_)
            for (int j = 0; j + 1 < kVertices; ++j) {
                const Vec3 &a = b.p[size_t(j)], &c = b.p[size_t(j + 1)];
                const float lowest = std::min(a.z, c.z);
                if (lowest >= contact)
                    continue;
                const float press = 1 - lowest / contact;
                const float vx = ((a.x + c.x) - (b.prev[size_t(j)].x + b.prev[size_t(j + 1)].x)) / 2 * 0.6f;
                const float vy = ((a.y + c.y) - (b.prev[size_t(j)].y + b.prev[size_t(j + 1)].y)) / 2 * 0.6f;
                const int x0 = std::max(box.x0, int(std::floor(std::min(a.x, c.x) - half - 1))), x1 = std::min(box.x1, int(std::ceil(std::max(a.x, c.x) + half + 1)));
                const int y0 = std::max(box.y0, int(std::floor(std::min(a.y, c.y) - half - 1))), y1 = std::min(box.y1, int(std::ceil(std::max(a.y, c.y) + half + 1)));
                const float sx = c.x - a.x, sy = c.y - a.y, len2 = sx * sx + sy * sy;
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        const float px = float(x) + 0.5f - a.x, py = float(y) + 0.5f - a.y;
                        const float t = len2 > 0 ? std::clamp((px * sx + py * sy) / len2, 0.f, 1.f) : 0.f;
                        const float cover = std::clamp(half + 0.5f - std::hypot(px - sx * t, py - sy * t), 0.f, 1.f);
                        if (cover <= 0)
                            continue;
                        const size_t i = size_t(y - box.y0) * bw + (x - box.x0);
                        const float k = 0.12f * cover * press;
                        for (int ch = 0; ch < 4; ++ch)
                            paint[i * 4 + size_t(ch)] += (brushPaint_[size_t(ch)] - paint[i * 4 + size_t(ch)]) * k;
                        const float kv = 0.5f * cover * press;
                        vel[i * 2] += (vx - vel[i * 2]) * kv;
                        vel[i * 2 + 1] += (vy - vel[i * 2 + 1]) * kv;
                        dirty[i] = 1;
                    }
            }
    }

    // Incompressible: the velocity's divergence removed (two Jacobi passes, as Fluid Paint).
    auto at = [&](int x, int y) { return size_t(std::clamp(y, 0, bh - 1)) * bw + size_t(std::clamp(x, 0, bw - 1)); };
    std::vector<float> div(n), pressure(n, 0.f), next(n);
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x)
            div[size_t(y) * bw + x] = 0.5f * (vel[at(x + 1, y) * 2] - vel[at(x - 1, y) * 2] + vel[at(x, y + 1) * 2 + 1] - vel[at(x, y - 1) * 2 + 1]);
    for (int it = 0; it < 2; ++it) {
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x)
                next[size_t(y) * bw + x] = (pressure[at(x - 1, y)] + pressure[at(x + 1, y)] + pressure[at(x, y - 1)] + pressure[at(x, y + 1)] - div[size_t(y) * bw + x]) / 4;
        pressure.swap(next);
    }
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const size_t i = size_t(y) * bw + x;
            vel[i * 2] -= 0.5f * (pressure[at(x + 1, y)] - pressure[at(x - 1, y)]);
            vel[i * 2 + 1] -= 0.5f * (pressure[at(x, y + 1)] - pressure[at(x, y - 1)]);
        }

    // Advection: each cell takes what was where its flow came from (paint kept, velocity fading).
    std::vector<float> paint2(n * 4), vel2(n * 2);
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const size_t i = size_t(y) * bw + x;
            const float vx = vel[i * 2], vy = vel[i * 2 + 1];
            if (std::abs(vx) + std::abs(vy) < 1e-3f) {
                std::copy_n(&paint[i * 4], 4, &paint2[i * 4]);
                vel2[i * 2] = vx * fluidity_;
                vel2[i * 2 + 1] = vy * fluidity_;
                continue;
            }
            const float sx = std::clamp(float(x) - vx, 0.f, float(bw - 1)), sy = std::clamp(float(y) - vy, 0.f, float(bh - 1));
            const int ix = std::min(int(sx), bw - 2 < 0 ? 0 : bw - 2), iy = std::min(int(sy), bh - 2 < 0 ? 0 : bh - 2);
            const float fx = sx - float(ix), fy = sy - float(iy);
            const size_t a = at(ix, iy), b = at(ix + 1, iy), c = at(ix, iy + 1), d = at(ix + 1, iy + 1);
            for (int ch = 0; ch < 4; ++ch) {
                auto v = [&](size_t k) { return paint[k * 4 + size_t(ch)]; };
                paint2[i * 4 + size_t(ch)] = (v(a) * (1 - fx) + v(b) * fx) * (1 - fy) + (v(c) * (1 - fx) + v(d) * fx) * fy;
            }
            for (int ch = 0; ch < 2; ++ch) {
                auto v = [&](size_t k) { return vel[k * 2 + size_t(ch)]; };
                vel2[i * 2 + size_t(ch)] = ((v(a) * (1 - fx) + v(b) * fx) * (1 - fy) + (v(c) * (1 - fx) + v(d) * fx) * fy) * fluidity_;
            }
            dirty[i] = 1;
        }

    // Back into the tiles; what still moves stays active.
    IRect moving;
    forTiles([&](Tile& t, size_t ti, size_t di) {
        std::copy_n(&paint2[di * 4], 4, &t.paint[ti * 4]);
        std::copy_n(&vel2[di * 2], 2, &t.vel[ti * 2]);
        if (dirty[di])
            t.dirty[ti] = 1;
        dirty[di] = t.dirty[ti];
        if (std::abs(vel2[di * 2]) + std::abs(vel2[di * 2 + 1]) > 0.02f) {
            const int x = box.x0 + int(di % size_t(bw)), y = box.y0 + int(di / size_t(bw));
            moving = moving.Union({x, y, x + 1, y + 1});
        }
    });
    active_ = moving;
    Render(box, paint2, dirty, bw);
}

void OilStroke::Render(const IRect& box, const std::vector<float>& paint, const std::vector<uint8_t>& dirty, int bw)
{
    const int bh = box.H(), w = doc_.Width();
    Layer& layer = doc_.Current();
    const std::vector<Rgba>& snap = doc_.EditSnapshot();
    const bool haveSnap = snap.size() == layer.px.size();
    // The thickness lit from the top: diffuse light and a glossy (GGX) highlight, both measured against flat paint
    // so unpainted and flat paint keep their colour.
    const float relief = float(std::clamp(s_.relief, 0, 100)) / 50 * 10;
    const float lx = 0, ly = -std::numbers::sqrt2_v<float> / 2, lz = std::numbers::sqrt2_v<float> / 2;
    const float hx = 0, hy = ly / std::sqrt(ly * ly + (lz + 1) * (lz + 1)), hz = (lz + 1) / std::sqrt(ly * ly + (lz + 1) * (lz + 1));
    const float alpha = 0.075f, a2 = alpha * alpha, kGeo = alpha / 2;
    auto specular = [&](float nx, float ny, float nz) {
        const float ndl = std::max(0.f, nx * lx + ny * ly + nz * lz), ndv = std::max(1e-3f, nz), ndh = std::max(0.f, nx * hx + ny * hy + nz * hz);
        if (ndl <= 0)
            return 0.f;
        const float dd = ndh * ndh * (a2 - 1) + 1;
        const float d = a2 / (std::numbers::pi_v<float> * dd * dd);
        const float g = ndl / (ndl * (1 - kGeo) + kGeo) * ndv / (ndv * (1 - kGeo) + kGeo);
        const float vdh = hz;
        const float f = 0.05f + 0.95f * std::pow(1 - vdh, 5.f);
        return d * g * f / (4 * ndl * ndv) * ndl;
    };
    const float flatSpec = specular(0, 0, 1);
    auto h = [&](int x, int y) { return paint[(size_t(std::clamp(y, 0, bh - 1)) * bw + size_t(std::clamp(x, 0, bw - 1))) * 4 + 3]; };
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const size_t i = size_t(y) * bw + x;
            if (!dirty[i])
                continue;
            const int ix = box.x0 + x, iy = box.y0 + y;
            const float* p = &paint[i * 4];
            std::array<float, 3> rgb = s_.natural ? RybToRgb(p[0], p[1], p[2]) : std::array<float, 3>{p[0], p[1], p[2]};
            // Sobel slope of the thickness.
            const float gx = (h(x + 1, y - 1) + 2 * h(x + 1, y) + h(x + 1, y + 1) - h(x - 1, y - 1) - 2 * h(x - 1, y) - h(x - 1, y + 1)) / 8;
            const float gy = (h(x - 1, y + 1) + 2 * h(x, y + 1) + h(x + 1, y + 1) - h(x - 1, y - 1) - 2 * h(x, y - 1) - h(x + 1, y - 1)) / 8;
            float nx = -gx * relief, ny = -gy * relief, nz = 1;
            const float inv = 1 / std::sqrt(nx * nx + ny * ny + 1);
            nx *= inv, ny *= inv, nz *= inv;
            const float diffuse = 1 + 0.5f * ((nx * lx + ny * ly + nz * lz) / lz - 1);
            const float shine = std::max(0.f, specular(nx, ny, nz) - flatSpec) * 0.5f * std::min(1.f, p[3] * 2);
            const Rgba base = haveSnap ? snap[size_t(iy) * w + ix] : layer.px[size_t(iy) * w + ix];
            const float k = doc_.SelectionAt(ix, iy) / 255.f;
            auto u8 = [](float v) { return std::clamp(v * 255, 0.f, 255.f); };
            const float coverage = std::clamp(p[3] * 3, 0.f, 1.f);
            const float outA = layer.background || layer.lockAlpha ? base.a : std::max(float(base.a), coverage * 255);
            auto mix = [&](uint8_t from, float to) { return uint8_t(std::lround(from + (to - from) * k)); };
            Rgba& out = layer.px[size_t(iy) * w + ix];
            if (layer.lockAlpha && base.a == 0)
                continue;
            out = {mix(base.r, u8(rgb[0] * diffuse + shine)), mix(base.g, u8(rgb[1] * diffuse + shine)), mix(base.b, u8(rgb[2] * diffuse + shine)),
                layer.background ? uint8_t(255) : mix(base.a, outA)};
        }
    changed_ = changed_.Union(box);
    doc_.Invalidate(box);
}

} // namespace pictur::doc
