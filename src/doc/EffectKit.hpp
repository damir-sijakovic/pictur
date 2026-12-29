// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Building blocks the image effects share (Artistic, Texture): float planes, Gaussian blurs as three box passes
// (Wells 1986), Sobel gradients, emboss lighting (Lambert and Blinn-Phong) and a hash for repeatable randomness.

#include "doc/Document.hpp"
#include "doc/Filter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

namespace pictur::doc::kit {

using Plane = std::vector<float>;

struct Vec3 {
    float r = 0, g = 0, b = 0;
};

inline Vec3 ToVec(Rgba c) { return {c.r / 255.f, c.g / 255.f, c.b / 255.f}; }

inline Rgba ToRgba(Vec3 v, uint8_t a)
{
    auto u8 = [](float f) { return uint8_t(std::clamp(f * 255.f + 0.5f, 0.f, 255.f)); };
    return {u8(v.r), u8(v.g), u8(v.b), a};
}

inline Vec3 Mix(Vec3 a, Vec3 b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

inline float Luma(Vec3 c) { return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b; }

inline float Smoothstep(float e0, float e1, float x)
{
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

inline Plane Gray(const std::vector<Rgba>& px)
{
    Plane g(px.size());
    for (size_t i = 0; i < px.size(); ++i)
        g[i] = Luma(ToVec(px[i]));
    return g;
}

// A box blur of radius r along the rows, then down the columns; the edges repeat.
inline void BoxPass(Plane& p, int w, int h, int r)
{
    if (r <= 0)
        return;
    const float inv = 1.f / float(2 * r + 1);
    Plane row(static_cast<size_t>(w));
    for (int y = 0; y < h; ++y) {
        float* line = &p[size_t(y) * w];
        std::copy(line, line + w, row.begin());
        float sum = 0;
        for (int k = -r; k <= r; ++k)
            sum += row[size_t(std::clamp(k, 0, w - 1))];
        for (int x = 0; x < w; ++x) {
            line[x] = sum * inv;
            sum += row[size_t(std::min(x + r + 1, w - 1))] - row[size_t(std::max(x - r, 0))];
        }
    }
    const Plane src = p;
    Plane sums(size_t(w), 0.f);
    auto line = [&](int y) { return &src[size_t(std::clamp(y, 0, h - 1)) * w]; };
    for (int k = -r; k <= r; ++k) {
        const float* l = line(k);
        for (int x = 0; x < w; ++x)
            sums[size_t(x)] += l[x];
    }
    for (int y = 0; y < h; ++y) {
        float* out = &p[size_t(y) * w];
        const float *add = line(y + r + 1), *sub = line(y - r);
        for (int x = 0; x < w; ++x) {
            out[x] = sums[size_t(x)] * inv;
            sums[size_t(x)] += add[x] - sub[x];
        }
    }
}

// A Gaussian of standard deviation sigma, as three box blurs (Wells 1986; the box sizes as Kovesi gives them).
inline void Blur(Plane& p, int w, int h, float sigma)
{
    if (sigma < 0.4f)
        return;
    const float ideal = std::sqrt(12 * sigma * sigma / 3 + 1);
    int lower = int(std::floor(ideal));
    if (lower % 2 == 0)
        --lower;
    const int upper = lower + 2;
    const int m = int(std::lround((12 * sigma * sigma - 3.f * lower * lower - 12.f * lower - 9) / (-4.f * lower - 4)));
    for (int i = 0; i < 3; ++i)
        BoxPass(p, w, h, ((i < m ? lower : upper) - 1) / 2);
}

inline std::vector<Rgba> BlurColor(const std::vector<Rgba>& px, int w, int h, float sigma)
{
    std::vector<Rgba> out = px;
    if (sigma >= 0.4f)
        GaussianBlur(out, w, h, sigma);
    return out;
}

// Sobel gradients (per pixel: a step of 1 between two flat areas gives 0.5 next to it).
inline void Gradient(const Plane& p, int w, int h, Plane& gx, Plane& gy)
{
    gx.assign(p.size(), 0.f);
    gy.assign(p.size(), 0.f);
    for (int y = 0; y < h; ++y) {
        const float* a = &p[size_t(std::max(y - 1, 0)) * w];
        const float* b = &p[size_t(y) * w];
        const float* c = &p[size_t(std::min(y + 1, h - 1)) * w];
        for (int x = 0; x < w; ++x) {
            const int l = std::max(x - 1, 0), r = std::min(x + 1, w - 1);
            const size_t i = size_t(y) * w + x;
            gx[i] = (a[r] + 2 * b[r] + c[r] - a[l] - 2 * b[l] - c[l]) / 8;
            gy[i] = (c[l] + 2 * c[x] + c[r] - a[l] - 2 * a[x] - a[r]) / 8;
        }
    }
}

inline Plane EdgeStrength(const Plane& p, int w, int h)
{
    Plane gx, gy;
    Gradient(p, w, h, gx, gy);
    for (size_t i = 0; i < gx.size(); ++i)
        gx[i] = std::sqrt(gx[i] * gx[i] + gy[i] * gy[i]);
    return gx;
}

// Lighting a height field from 'angle' (degrees clockwise from the top), 45 degrees up: Lambert's diffuse light
// (scaled so a flat surface gets 1) and a Blinn-Phong highlight of the given sharpness.
struct Light {
    float lx, ly, lz, hx, hy, hz;
    explicit Light(int angle)
    {
        const float a = float(angle) * std::numbers::pi_v<float> / 180;
        const float c = std::numbers::sqrt2_v<float> / 2;
        lx = std::sin(a) * c;
        ly = -std::cos(a) * c;
        lz = c;
        const float n = std::sqrt(lx * lx + ly * ly + (lz + 1) * (lz + 1));
        hx = lx / n;
        hy = ly / n;
        hz = (lz + 1) / n;
    }
    // gx, gy: the height's slope across and down, already scaled.
    void Shade(float gx, float gy, float shininess, float& diffuse, float& specular) const
    {
        const float n = 1 / std::sqrt(gx * gx + gy * gy + 1);
        const float nx = -gx * n, ny = -gy * n, nz = n;
        diffuse = std::max(0.f, nx * lx + ny * ly + nz * lz) / lz;
        specular = std::pow(std::max(0.f, nx * hx + ny * hy + nz * hz), shininess);
    }
};

// lowbias32 (Chris Wellons, public domain): a well-mixed hash for the random strokes.
inline uint32_t Hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

inline float Random(int a, int b, uint32_t seed)
{
    return float(Hash(uint32_t(a) * 0x9E3779B1U ^ Hash(uint32_t(b) + seed * 0x85EBCA77U)) >> 8) / 16777216.f;
}

// Hatching: strokes of 'length' pixels and 'thickness' rising to the right, each a random strength (0..1).
inline float Hatch(int x, int y, int length, int thickness, uint32_t seed)
{
    const int line = (x + y) / thickness;
    const float along = float(x - y) + Random(line, -1, seed) * float(length);
    return Random(line, int(std::floor(along / float(length))), seed);
}

// One dimension of the squared distance transform (the lower envelope of parabolas), also giving the position each
// value came from.
inline void Edt1D(const float* f, int n, float* d, int* from, std::vector<int>& v, std::vector<float>& z)
{
    constexpr float kInf = std::numeric_limits<float>::max() / 4;
    int k = 0;
    v[0] = 0;
    z[0] = -kInf;
    z[1] = kInf;
    for (int q = 1; q < n; ++q) {
        if (f[q] >= kInf)
            continue;
        if (f[v[size_t(k)]] >= kInf) {
            v[size_t(k)] = q;
            continue;
        }
        float s;
        while (true) {
            const int p = v[size_t(k)];
            s = ((f[q] + float(q) * float(q)) - (f[p] + float(p) * float(p))) / float(2 * q - 2 * p);
            if (s <= z[size_t(k)] && k > 0)
                --k;
            else
                break;
        }
        ++k;
        v[size_t(k)] = q;
        z[size_t(k)] = s;
        z[size_t(k) + 1] = kInf;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[size_t(k) + 1] < float(q))
            ++k;
        const int p = v[size_t(k)];
        d[q] = f[p] >= kInf ? kInf : float(q - p) * float(q - p) + f[p];
        from[q] = p;
    }
}

// Distance transform (Felzenszwalb and Huttenlocher, "Distance Transforms of Sampled Functions", 2004): distance
// from each pixel to the nearest pixel where 'feature' is set, and that pixel's index.
inline void DistanceTransform(const std::vector<uint8_t>& feature, int w, int h, std::vector<float>& dist, std::vector<int>& nearest)
{
    constexpr float kInf = std::numeric_limits<float>::max() / 4;
    const int n = std::max(w, h);
    std::vector<int> v(static_cast<size_t>(n) + 1), from(static_cast<size_t>(n));
    std::vector<float> z(static_cast<size_t>(n) + 2), f(static_cast<size_t>(n)), d(static_cast<size_t>(n));
    std::vector<float> rowDist(size_t(w) * h);
    std::vector<int> rowFrom(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x)
            f[size_t(x)] = feature[size_t(y) * w + x] ? 0 : kInf;
        Edt1D(f.data(), w, d.data(), from.data(), v, z);
        for (int x = 0; x < w; ++x) {
            rowDist[size_t(y) * w + x] = d[size_t(x)];
            rowFrom[size_t(y) * w + x] = from[size_t(x)];
        }
    }
    dist.assign(size_t(w) * h, kInf);
    nearest.assign(size_t(w) * h, -1);
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y)
            f[size_t(y)] = rowDist[size_t(y) * w + x];
        Edt1D(f.data(), h, d.data(), from.data(), v, z);
        for (int y = 0; y < h; ++y) {
            const size_t i = size_t(y) * w + x;
            if (d[size_t(y)] >= kInf)
                continue;
            dist[i] = std::sqrt(d[size_t(y)]);
            const int fy = from[size_t(y)];
            nearest[i] = fy * w + rowFrom[size_t(fy) * w + x];
        }
    }
}

// Smooth value noise (bilinear with an S-curve between random values at whole numbers).
inline float ValueNoise(float x, float y, uint32_t seed)
{
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = int(fx), iy = int(fy);
    const float u = x - fx, v = y - fy, su = u * u * (3 - 2 * u), sv = v * v * (3 - 2 * v);
    const float a = Random(ix, iy, seed), b = Random(ix + 1, iy, seed), c = Random(ix, iy + 1, seed), d = Random(ix + 1, iy + 1, seed);
    return (a + (b - a) * su) + ((c + (d - c) * su) - (a + (b - a) * su)) * sv;
}


} // namespace pictur::doc::kit
