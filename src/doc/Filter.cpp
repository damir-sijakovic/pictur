// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#include "doc/Filter.hpp"

#include <algorithm>
#include <numbers>
#include <array>
#include <cmath>
#include <cstdint>
#include <thread>
#include <queue>
#include <random>
#include <deque>
#include <functional>
#include <unordered_map>

namespace pictur::doc {

void ParallelRows(int h, const std::function<void(int, int)>& rows, long long work)
{
    // Small jobs on this thread: starting threads costs more than they save.
    const int threads = work >= 0 && work < 200'000 ? 1 : std::clamp(int(std::thread::hardware_concurrency()), 1, std::max(1, h / 8));
    if (threads == 1) {
        rows(0, h);
        return;
    }
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back(rows, h * t / threads, h * (t + 1) / threads);
    for (std::thread& t : pool)
        t.join();
}

namespace {

// One line of samples blurred in place. 'stride' steps between samples; 'clamp': past the ends the end samples
// repeat, else there is nothing (zero) there.
//  - Small sigma (under 2): a true Gaussian kernel, out to 4 sigma, normalised.
//  - Larger: the recursive (IIR) Gaussian of I. T. Young and L. J. van Vliet, "Recursive implementation of the
//    Gaussian filter", Signal Processing 44 (1995): a third-order filter run forwards then backwards, whose cost does
//    not grow with sigma. Its coefficients come from q, fitted to sigma in the paper (equations 11b and 8c).
void BlurLine(float* data, int count, size_t stride, double sigma, bool clamp, std::vector<double>& work)
{
    auto at = [&](int i) -> float& { return data[size_t(i) * stride]; };
    if (sigma < 2) {
        const int reach = std::max(1, int(std::ceil(4 * sigma)));
        std::vector<double> kernel(size_t(2 * reach + 1));
        for (int k = -reach; k <= reach; ++k)
            kernel[size_t(k + reach)] = std::exp(-double(k) * k / (2 * sigma * sigma));
        work.assign(size_t(count), 0.0);
        for (int i = 0; i < count; ++i) {
            double sum = 0, total = 0;
            for (int k = -reach; k <= reach; ++k) {
                int j = i + k;
                const double w = kernel[size_t(k + reach)];
                total += w;
                if (j < 0 || j >= count) {
                    if (!clamp)
                        continue;
                    j = std::clamp(j, 0, count - 1);
                }
                sum += w * at(j);
            }
            work[size_t(i)] = sum / total;
        }
        for (int i = 0; i < count; ++i)
            at(i) = float(work[size_t(i)]);
        return;
    }
    const double q = sigma >= 2.5 ? 0.98711 * sigma - 0.96330 : 3.97156 - 4.14554 * std::sqrt(1 - 0.26891 * sigma);
    const double q2 = q * q, q3 = q2 * q;
    const double b0 = 1.57825 + 2.44413 * q + 1.4281 * q2 + 0.422205 * q3;
    const double b1 = (2.44413 * q + 2.85619 * q2 + 1.26661 * q3) / b0;
    const double b2 = -(1.4281 * q2 + 1.26661 * q3) / b0;
    const double b3 = 0.422205 * q3 / b0;
    const double B = 1 - (b1 + b2 + b3);
    // Forwards; before the start, the first sample held (or zero). A constant signal passes unchanged, as B + b1
    // + b2 + b3 = 1. It runs on past the end over the last sample held (or zero) far enough for the filter to settle,
    // so the backward pass can start there as if the line went on: otherwise the far end comes out wrong.
    const int pad = int(std::ceil(5 * sigma)) + 3;
    work.resize(size_t(count + pad));
    const double last = clamp ? at(count - 1) : 0;
    double w1 = clamp ? at(0) : 0, w2 = w1, w3 = w1;
    for (int i = 0; i < count + pad; ++i) {
        const double w = B * (i < count ? double(at(i)) : last) + b1 * w1 + b2 * w2 + b3 * w3;
        work[size_t(i)] = w;
        w3 = w2, w2 = w1, w1 = w;
    }
    // Backwards from the end of that, writing only the line itself.
    double o1 = work[size_t(count + pad - 1)], o2 = o1, o3 = o1;
    for (int i = count + pad - 1; i >= 0; --i) {
        const double o = B * work[size_t(i)] + b1 * o1 + b2 * o2 + b3 * o3;
        if (i < count)
            at(i) = float(o);
        o3 = o2, o2 = o1, o1 = o;
    }
}

} // namespace

namespace {
GpuGaussianBlurFn g_gpuGaussianBlur = nullptr;
} // namespace

void SetGpuGaussianBlur(GpuGaussianBlurFn fn)
{
    g_gpuGaussianBlur = fn;
}

void GaussianBlur(std::vector<Rgba>& px, int width, int height, double radius, bool clampEdges)
{
    if (radius <= 0 || width <= 0 || height <= 0)
        return;
    if (g_gpuGaussianBlur && g_gpuGaussianBlur(px, width, height, radius, clampEdges))
        return;
    // Four planes of colours premultiplied by alpha, so transparent pixels lend no colour; blurred across, then down.
    std::array<std::vector<float>, 4> plane;
    for (auto& p : plane)
        p.resize(px.size());
    for (size_t i = 0; i < px.size(); ++i) {
        const float k = px[i].a / 255.f;
        plane[0][i] = px[i].r * k, plane[1][i] = px[i].g * k, plane[2][i] = px[i].b * k, plane[3][i] = px[i].a;
    }
    for (auto& p : plane) {
        ParallelRows(height, [&](int y0, int y1) {
            std::vector<double> work;
            for (int y = y0; y < y1; ++y)
                BlurLine(&p[size_t(y) * width], width, 1, radius, clampEdges, work);
        });
        ParallelRows(width, [&](int x0, int x1) {
            std::vector<double> work;
            for (int x = x0; x < x1; ++x)
                BlurLine(&p[size_t(x)], height, size_t(width), radius, clampEdges, work);
        });
    }
    auto ch = [](float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
    for (size_t i = 0; i < px.size(); ++i) {
        const float alpha = plane[3][i];
        px[i] = alpha > 0.5f ? Rgba{ch(plane[0][i] * 255 / alpha), ch(plane[1][i] * 255 / alpha), ch(plane[2][i] * 255 / alpha), ch(alpha)}
                             : Rgba{0, 0, 0, 0};
    }
}

namespace {
GpuMotionBlurFn g_gpuMotionBlur = nullptr;
} // namespace

void SetGpuMotionBlur(GpuMotionBlurFn fn)
{
    g_gpuMotionBlur = fn;
}

void MotionBlur(std::vector<Rgba>& px, int width, int height, double angle, double length)
{
    if (length < 1 || width <= 0 || height <= 0)
        return;
    if (g_gpuMotionBlur && g_gpuMotionBlur(px, width, height, angle, length))
        return;
    // Samples a pixel apart along the line, centred on the pixel.
    const double a = angle * std::numbers::pi / 180;
    const double dx = std::sin(a), dy = -std::cos(a);
    const int count = std::max(2, int(std::ceil(length)) + 1);
    const double spacing = length / double(count - 1);
    std::vector<std::array<float, 4>> pre(px.size());
    for (size_t i = 0; i < px.size(); ++i) {
        const float k = px[i].a / 255.f;
        pre[i] = {px[i].r * k, px[i].g * k, px[i].b * k, float(px[i].a)};
    }
    // Bilinear, the edge pixels repeated past the edges.
    auto sample = [&](double x, double y, std::array<float, 4>& sum) {
        x = std::clamp(x, 0.0, double(width - 1));
        y = std::clamp(y, 0.0, double(height - 1));
        const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
        const float tx = float(x - x0), ty = float(y - y0);
        const auto &p00 = pre[size_t(y0) * width + x0], &p10 = pre[size_t(y0) * width + x1], &p01 = pre[size_t(y1) * width + x0],
                   &p11 = pre[size_t(y1) * width + x1];
        for (int c = 0; c < 4; ++c)
            sum[c] += (p00[c] * (1 - tx) + p10[c] * tx) * (1 - ty) + (p01[c] * (1 - tx) + p11[c] * tx) * ty;
    };
    std::vector<Rgba> out(px.size());
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                std::array<float, 4> sum{};
                for (int i = 0; i < count; ++i) {
                    const double t = (double(i) - double(count - 1) / 2) * spacing;
                    sample(x + dx * t, y + dy * t, sum);
                }
                const float alpha = sum[3] / float(count);
                auto ch = [](float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
                out[size_t(y) * width + x] = alpha > 0.5f ? Rgba{ch(sum[0] * 255 / sum[3]), ch(sum[1] * 255 / sum[3]), ch(sum[2] * 255 / sum[3]), ch(alpha)}
                                                          : Rgba{0, 0, 0, 0};
            }
    });
    px = std::move(out);
}

namespace {
GpuBoxBlurFn g_gpuBoxBlur = nullptr;
GpuConvolveFn g_gpuConvolve = nullptr;

// Colours premultiplied by alpha, as floats; and back.
std::vector<std::array<float, 4>> Premultiplied(const std::vector<Rgba>& px)
{
    std::vector<std::array<float, 4>> out(px.size());
    for (size_t i = 0; i < px.size(); ++i) {
        const float k = px[i].a / 255.f;
        out[i] = {px[i].r * k, px[i].g * k, px[i].b * k, float(px[i].a)};
    }
    return out;
}

Rgba Straight(const std::array<float, 4>& p)
{
    auto ch = [](float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
    return p[3] > 0.5f ? Rgba{ch(p[0] * 255 / p[3]), ch(p[1] * 255 / p[3]), ch(p[2] * 255 / p[3]), ch(p[3])} : Rgba{0, 0, 0, 0};
}
} // namespace

void SetGpuBoxBlur(GpuBoxBlurFn fn)
{
    g_gpuBoxBlur = fn;
}

void SetGpuConvolve(GpuConvolveFn fn)
{
    g_gpuConvolve = fn;
}

void BoxBlur(std::vector<Rgba>& px, int width, int height, int aperture)
{
    aperture = std::clamp(aperture | 1, 1, 31);
    if (aperture < 3 || width <= 0 || height <= 0)
        return;
    if (g_gpuBoxBlur && g_gpuBoxBlur(px, width, height, aperture))
        return;
    // Across, then down: a running sum over the window (the edge pixels repeated past the edges).
    const int r = aperture / 2;
    std::vector<std::array<float, 4>> a = Premultiplied(px), b(px.size());
    auto pass = [&](const std::vector<std::array<float, 4>>& in, std::vector<std::array<float, 4>>& out, bool rows) {
        const int lines = rows ? height : width, length = rows ? width : height;
        const size_t step = rows ? 1 : size_t(width);
        ParallelRows(lines, [&](int l0, int l1) {
            for (int l = l0; l < l1; ++l) {
                const size_t start = rows ? size_t(l) * width : size_t(l);
                auto at = [&](int i) -> const std::array<float, 4>& { return in[start + size_t(std::clamp(i, 0, length - 1)) * step]; };
                std::array<double, 4> sum{};
                for (int i = -r; i <= r; ++i)
                    for (int c = 0; c < 4; ++c)
                        sum[c] += at(i)[c];
                for (int i = 0; i < length; ++i) {
                    auto& o = out[start + size_t(i) * step];
                    for (int c = 0; c < 4; ++c)
                        o[c] = float(sum[c] / aperture);
                    for (int c = 0; c < 4; ++c)
                        sum[c] += at(i + r + 1)[c] - at(i - r)[c];
                }
            }
        });
    };
    pass(a, b, true);
    pass(b, a, false);
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = Straight(a[i]);
}

void Convolve(std::vector<Rgba>& px, int width, int height, const std::vector<float>& kernel, int size)
{
    if (width <= 0 || height <= 0 || size < 1 || kernel.size() != size_t(size) * size)
        return;
    if (g_gpuConvolve && g_gpuConvolve(px, width, height, kernel, size))
        return;
    const int r = size / 2;
    const std::vector<std::array<float, 4>> pre = Premultiplied(px);
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                std::array<float, 4> sum{};
                for (int ky = -r; ky <= r; ++ky)
                    for (int kx = -r; kx <= r; ++kx) {
                        const float w = kernel[size_t(ky + r) * size + (kx + r)];
                        const auto& p = pre[size_t(std::clamp(y + ky, 0, height - 1)) * width + std::clamp(x + kx, 0, width - 1)];
                        for (int c = 0; c < 4; ++c)
                            sum[c] += p[c] * w;
                    }
                px[size_t(y) * width + x] = Straight(sum);
            }
    });
}

void ApplySmallBlur(std::vector<Rgba>& px, int width, int height, SmallBlur kind)
{
    // Blur: the 3 x 3 binomial (a small Gaussian); Blur More: the 5 x 5 one. Soften and Soften More keep the pixel
    // itself weighted more, so they blur less.
    static const std::vector<float> blur = [] {
        std::vector<float> k;
        for (int y : {1, 2, 1})
            for (int x : {1, 2, 1})
                k.push_back(float(x * y) / 16);
        return k;
    }();
    static const std::vector<float> blurMore = [] {
        std::vector<float> k;
        for (int y : {1, 4, 6, 4, 1})
            for (int x : {1, 4, 6, 4, 1})
                k.push_back(float(x * y) / 256);
        return k;
    }();
    static const std::vector<float> soften{1 / 20.f, 1 / 20.f, 1 / 20.f, 1 / 20.f, 12 / 20.f, 1 / 20.f, 1 / 20.f, 1 / 20.f, 1 / 20.f};
    static const std::vector<float> softenMore{1 / 20.f, 2 / 20.f, 1 / 20.f, 2 / 20.f, 8 / 20.f, 2 / 20.f, 1 / 20.f, 2 / 20.f, 1 / 20.f};
    switch (kind) {
    case SmallBlur::Blur: Convolve(px, width, height, blur, 3); break;
    case SmallBlur::BlurMore: Convolve(px, width, height, blurMore, 5); break;
    case SmallBlur::Soften: Convolve(px, width, height, soften, 3); break;
    case SmallBlur::SoftenMore: Convolve(px, width, height, softenMore, 3); break;
    }
}

void ApplySmallSharpen(std::vector<Rgba>& px, int width, int height, SmallSharpen kind)
{
    // The neighbours taken away and the pixel itself added back as much (and once more): the weights sum to 1.
    const float n = kind == SmallSharpen::Sharpen ? -1 / 8.f : -1.f, c = 1 - 8 * n;
    Convolve(px, width, height, {n, n, n, n, c, n, n, n, n}, 3);
}

void UnsharpMask(std::vector<Rgba>& px, int width, int height, double radius, int strength, int clipping, bool reduceHalos)
{
    if (radius <= 0 || width <= 0 || height <= 0)
        return;
    std::vector<Rgba> blurred = px;
    GaussianBlur(blurred, width, height, radius);
    const float amount = float(std::clamp(strength, 1, 500)) / 100;
    const int threshold = std::clamp(clipping, 0, 100);
    const std::vector<Rgba> original = reduceHalos ? px : std::vector<Rgba>{};
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * width + x;
                Rgba& p = px[i];
                const Rgba b = blurred[i];
                // The neighbourhood's range, per channel, when halos are held back.
                std::array<int, 3> lo{255, 255, 255}, hi{0, 0, 0};
                if (reduceHalos)
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            const Rgba q = original[size_t(std::clamp(y + dy, 0, height - 1)) * width + std::clamp(x + dx, 0, width - 1)];
                            lo = {std::min(lo[0], int(q.r)), std::min(lo[1], int(q.g)), std::min(lo[2], int(q.b))};
                            hi = {std::max(hi[0], int(q.r)), std::max(hi[1], int(q.g)), std::max(hi[2], int(q.b))};
                        }
                auto sharpen = [&](uint8_t& v, uint8_t soft, int c) {
                    const int d = int(v) - int(soft);
                    if (std::abs(d) < threshold || d == 0)
                        return;
                    long out = std::lround(float(v) + float(d) * amount);
                    if (reduceHalos)
                        out = std::clamp(out, long(lo[size_t(c)]), long(hi[size_t(c)]));
                    v = uint8_t(std::clamp(out, 0L, 255L));
                };
                sharpen(p.r, b.r, 0);
                sharpen(p.g, b.g, 1);
                sharpen(p.b, b.b, 2);
            }
    });
}

namespace {
GpuSmartSharpenFn g_gpuSmartSharpen = nullptr;
} // namespace

void SetGpuSmartSharpen(GpuSmartSharpenFn fn)
{
    g_gpuSmartSharpen = fn;
}

void SmartSharpen(std::vector<Rgba>& px, int width, int height, int amount)
{
    if (width <= 0 || height <= 0)
        return;
    if (g_gpuSmartSharpen && g_gpuSmartSharpen(px, width, height, amount))
        return;
    // CAS: the negative lobe from -1/8 (sharpness 0) to -1/5 (sharpness 1).
    const float peak = -1.f / (8.f - 3.f * float(std::clamp(amount, 0, 100)) / 100.f);
    const std::vector<Rgba> in = px;
    auto at = [&](int x, int y) -> const Rgba& { return in[size_t(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)]; };
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                const Rgba &a = at(x - 1, y - 1), &b = at(x, y - 1), &c = at(x + 1, y - 1), &d = at(x - 1, y), &e = at(x, y),
                           &f = at(x + 1, y), &g = at(x - 1, y + 1), &h = at(x, y + 1), &i = at(x + 1, y + 1);
                Rgba& out = px[size_t(y) * width + x];
                for (int ch = 0; ch < 3; ++ch) {
                    auto v = [ch](const Rgba& p) { return (ch == 0 ? p.r : ch == 1 ? p.g : p.b) / 255.f; };
                    // Soft minimum and maximum: the cross's, plus the whole 3 x 3's (so they run 0..2).
                    float mn = std::min({v(b), v(d), v(e), v(f), v(h)}), mx = std::max({v(b), v(d), v(e), v(f), v(h)});
                    mn += std::min({mn, v(a), v(c), v(g), v(i)});
                    mx += std::max({mx, v(a), v(c), v(g), v(i)});
                    // How far from clipping, as a share of the maximum: the sharpening's amount.
                    const float amp = mx > 0 ? std::sqrt(std::clamp(std::min(mn, 2 - mx) / mx, 0.f, 1.f)) : 0.f;
                    const float w = amp * peak;
                    const float r = std::clamp((w * (v(b) + v(d) + v(f) + v(h)) + v(e)) / (1 + 4 * w), 0.f, 1.f);
                    (ch == 0 ? out.r : ch == 1 ? out.g : out.b) = uint8_t(std::lround(r * 255));
                }
            }
    });
}

namespace {
GpuDeblurFn g_gpuDeblur = nullptr;
} // namespace

void SetGpuDeblur(GpuDeblurFn fn)
{
    g_gpuDeblur = fn;
}

void Deblur(std::vector<Rgba>& px, int width, int height, double radius, int iterations)
{
    if (radius <= 0 || width <= 0 || height <= 0)
        return;
    iterations = std::clamp(iterations, 1, 50);
    if (g_gpuDeblur && g_gpuDeblur(px, width, height, radius, iterations))
        return;
    const size_t n = px.size();
    // A plane blurred by the Gaussian, across then down (the edges repeated).
    auto blur = [&](std::vector<float>& plane) {
        ParallelRows(height, [&](int y0, int y1) {
            std::vector<double> work;
            for (int y = y0; y < y1; ++y)
                BlurLine(&plane[size_t(y) * width], width, 1, radius, true, work);
        });
        ParallelRows(width, [&](int x0, int x1) {
            std::vector<double> work;
            for (int x = x0; x < x1; ++x)
                BlurLine(&plane[size_t(x)], height, size_t(width), radius, true, work);
        });
    };
    for (int c = 0; c < 3; ++c) {
        std::vector<float> seen(n), estimate(n), ratio(n);
        for (size_t i = 0; i < n; ++i)
            seen[i] = estimate[i] = (c == 0 ? px[i].r : c == 1 ? px[i].g : px[i].b) / 255.f;
        for (int k = 0; k < iterations; ++k) {
            // The estimate blurred, against the picture; that ratio blurred back, into the estimate.
            ratio = estimate;
            blur(ratio);
            for (size_t i = 0; i < n; ++i)
                ratio[i] = seen[i] / std::max(ratio[i], 1e-3f);
            blur(ratio);
            for (size_t i = 0; i < n; ++i)
                estimate[i] = std::clamp(estimate[i] * ratio[i], 0.f, 2.f);
        }
        for (size_t i = 0; i < n; ++i) {
            const uint8_t v = uint8_t(std::lround(std::clamp(estimate[i], 0.f, 1.f) * 255));
            (c == 0 ? px[i].r : c == 1 ? px[i].g : px[i].b) = v;
        }
    }
}

void AddNoise(std::vector<Rgba>& px, int width, int height, int percent, bool uniform, unsigned seed)
{
    // Gaussian offsets, like film grain: a standard deviation of a quarter of the full range at 100 %.
    const float sigma = 255.f * 0.25f * float(std::clamp(percent, 0, 100)) / 100.f;
    if (sigma <= 0 || width <= 0 || height <= 0)
        return;
    // A well-mixed 32-bit hash of the place, the seed and a stream number, as 0..1 (never 0).
    auto hash01 = [seed](uint32_t x, uint32_t y, uint32_t n) {
        uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ (seed + n * 0x9E3779B9u) * 0xCB1AB31Fu;
        h ^= h >> 16;
        h *= 0x7FEB352Du;
        h ^= h >> 15;
        h *= 0x846CA68Bu;
        h ^= h >> 16;
        return (float(h) + 0.5f) / 4294967296.f;
    };
    // A normal deviate by Box-Muller from two of them.
    auto normal = [&](uint32_t x, uint32_t y, uint32_t c) {
        const float u = hash01(x, y, 2 * c), v = hash01(x, y, 2 * c + 1);
        return std::sqrt(-2.f * std::log(u)) * std::cos(6.2831853f * v);
    };
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                Rgba& p = px[size_t(y) * width + x];
                if (p.a == 0)
                    continue;
                auto moved = [&](uint8_t v, uint32_t c) {
                    return uint8_t(std::clamp(std::lround(float(v) + sigma * normal(uint32_t(x), uint32_t(y), uniform ? 0 : c)), 0L, 255L));
                };
                p = {moved(p.r, 0), moved(p.g, 1), moved(p.b, 2), p.a};
            }
    });
}

void Despeckle(std::vector<Rgba>& px, int width, int height)
{
    if (width <= 0 || height <= 0)
        return;
    const std::vector<Rgba> in = px;
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                std::array<int, 3> lo{255, 255, 255}, hi{0, 0, 0};
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if ((dx == 0 && dy == 0) || nx < 0 || ny < 0 || nx >= width || ny >= height)
                            continue;
                        const Rgba q = in[size_t(ny) * width + nx];
                        lo = {std::min(lo[0], int(q.r)), std::min(lo[1], int(q.g)), std::min(lo[2], int(q.b))};
                        hi = {std::max(hi[0], int(q.r)), std::max(hi[1], int(q.g)), std::max(hi[2], int(q.b))};
                    }
                Rgba& p = px[size_t(y) * width + x];
                p = {uint8_t(std::clamp(int(p.r), lo[0], hi[0])), uint8_t(std::clamp(int(p.g), lo[1], hi[1])), uint8_t(std::clamp(int(p.b), lo[2], hi[2])), p.a};
            }
    });
}

namespace {

// The domain transform's recursive filter (Gastal and Oliveira 2011) over float planes: 'dx' and 'dy' are the steps
// from each pixel to the one before it across and down (1 + sigmaS / sigmaR times their difference in the guide);
// three iterations, each across then down, the reach shrinking as the paper gives.
void DomainTransform(std::vector<std::vector<float>*> planes, const std::vector<float>& dx, const std::vector<float>& dy, double sigmaS, int width,
    int height)
{
    constexpr int kIterations = 3;
    for (int k = 0; k < kIterations; ++k) {
        const double sigmaH = sigmaS * std::sqrt(3.0) * std::pow(2.0, kIterations - (k + 1)) / std::sqrt(std::pow(4.0, kIterations) - 1);
        const float a = float(std::exp(-std::sqrt(2.0) / sigmaH));
        // One line: forwards, then backwards; weight a^step between neighbours.
        auto line = [&](size_t start, size_t step, int count, const std::vector<float>& d) {
            for (std::vector<float>* plane : planes) {
                float* v = plane->data();
                for (int j = 1; j < count; ++j) {
                    const size_t i = start + size_t(j) * step;
                    const float w = std::pow(a, d[i]);
                    v[i] += w * (v[i - step] - v[i]);
                }
                for (int j = count - 2; j >= 0; --j) {
                    const size_t i = start + size_t(j) * step;
                    const float w = std::pow(a, d[i + step]);
                    v[i] += w * (v[i + step] - v[i]);
                }
            }
        };
        ParallelRows(height, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y)
                line(size_t(y) * width, 1, width, dx);
        });
        ParallelRows(width, [&](int x0, int x1) {
            for (int x = x0; x < x1; ++x)
                line(size_t(x), size_t(width), height, dy);
        });
    }
}

// The domain transform's steps across (dx) and down (dy) from the picture, blurred by 'guideBlur' first (so grain
// does not count as edges; 0: as it is): 1 + ratio times the colour difference, over the channels 'weights' says
// (red, green, blue).
void DomainSteps(const std::vector<Rgba>& px, int width, int height, float ratio, std::array<float, 3> weights, double guideBlur,
    std::vector<float>& dx, std::vector<float>& dy)
{
    std::vector<Rgba> guide = px;
    if (guideBlur > 0)
        GaussianBlur(guide, width, height, guideBlur);
    auto g = [&](size_t i, int c) { return (c == 0 ? guide[i].r : c == 1 ? guide[i].g : guide[i].b) / 255.f; };
    dx.assign(px.size(), 1.f);
    dy.assign(px.size(), 1.f);
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * width + x;
                float sx = 0, sy = 0;
                for (int c = 0; c < 3; ++c) {
                    if (x > 0)
                        sx += weights[size_t(c)] * std::abs(g(i, c) - g(i - 1, c));
                    if (y > 0)
                        sy += weights[size_t(c)] * std::abs(g(i, c) - g(i - size_t(width), c));
                }
                dx[i] = 1 + ratio * sx;
                dy[i] = 1 + ratio * sy;
            }
    });
}

} // namespace

void EdgePreservingSmooth(std::vector<Rgba>& px, int width, int height, int amount)
{
    if (width <= 0 || height <= 0)
        return;
    amount = std::clamp(amount, 1, 100);
    // The spatial reach (pixels) and the colour step (0..1) that still counts as smooth.
    const double sigmaS = 1 + 0.25 * amount, sigmaR = 0.1 + 0.006 * amount;
    const size_t n = px.size();
    std::array<std::vector<float>, 3> plane;
    for (int c = 0; c < 3; ++c) {
        plane[c].resize(n);
        for (size_t i = 0; i < n; ++i)
            plane[c][i] = (c == 0 ? px[i].r : c == 1 ? px[i].g : px[i].b) / 255.f;
    }
    std::vector<float> dx, dy;
    DomainSteps(px, width, height, float(sigmaS / sigmaR), {1, 1, 1}, 1.0, dx, dy);
    DomainTransform({&plane[0], &plane[1], &plane[2]}, dx, dy, sigmaS, width, height);
    for (size_t i = 0; i < n; ++i) {
        auto ch = [](float v) { return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
        px[i] = {ch(plane[0][i]), ch(plane[1][i]), ch(plane[2][i]), px[i].a};
    }
}

void ReduceColorNoise(std::vector<Rgba>& px, int width, int height, int amount)
{
    if (width <= 0 || height <= 0)
        return;
    amount = std::clamp(amount, 1, 100);
    // Brightness and colour apart (YCbCr, BT.601): only the colour is smoothed, along the brightness's edges, so
    // detail stays and colour cannot run over an edge.
    const size_t n = px.size();
    std::vector<float> y(n), cb(n), cr(n);
    for (size_t i = 0; i < n; ++i) {
        const float r = px[i].r / 255.f, g = px[i].g / 255.f, b = px[i].b / 255.f;
        y[i] = 0.299f * r + 0.587f * g + 0.114f * b;
        cb[i] = (b - y[i]) * 0.564f;
        cr[i] = (r - y[i]) * 0.713f;
    }
    const double sigmaS = 2 + 0.3 * amount, sigmaR = 0.04 + 0.002 * amount;
    std::vector<float> dx, dy;
    // The brightness guides as it is: colour noise hardly touches it, and fine detail must stop the smoothing.
    DomainSteps(px, width, height, float(sigmaS / sigmaR), {0.299f, 0.587f, 0.114f}, 0.0, dx, dy);
    DomainTransform({&cb, &cr}, dx, dy, sigmaS, width, height);
    auto ch = [](float v) { return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
    for (size_t i = 0; i < n; ++i) {
        const float r = y[i] + cr[i] / 0.713f, b = y[i] + cb[i] / 0.564f, g = (y[i] - 0.299f * r - 0.114f * b) / 0.587f;
        px[i] = {ch(r), ch(g), ch(b), px[i].a};
    }
}

void FilmGrain(std::vector<Rgba>& px, int width, int height, int amount, double size, int roughness, bool monochrome, unsigned seed)
{
    if (width <= 0 || height <= 0 || amount <= 0)
        return;
    size = std::clamp(size, 0.5, 10.0);
    const float rough = float(std::clamp(roughness, 0, 100)) / 100.f;
    const size_t n = px.size();
    // Noise per pixel from a hash of the place (normal, by Box-Muller), for 'plane' (0..5).
    auto hash01 = [seed](uint32_t x, uint32_t y, uint32_t k) {
        uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ (seed + k * 0x9E3779B9u) * 0xCB1AB31Fu;
        h ^= h >> 16;
        h *= 0x7FEB352Du;
        h ^= h >> 15;
        h *= 0x846CA68Bu;
        h ^= h >> 16;
        return (float(h) + 0.5f) / 4294967296.f;
    };
    // A grain field: white noise blurred to the grain size (rescaled to unit spread again), with fine noise mixed in
    // by the roughness.
    auto field = [&](uint32_t plane) {
        std::vector<float> coarse(n), fine(n);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * width + x;
                auto normal = [&](uint32_t k) {
                    return std::sqrt(-2.f * std::log(hash01(uint32_t(x), uint32_t(y), k))) * std::cos(6.2831853f * hash01(uint32_t(x), uint32_t(y), k + 1));
                };
                coarse[i] = normal(plane * 4);
                fine[i] = normal(plane * 4 + 2);
            }
        const double sigma = size / 2;
        ParallelRows(height, [&](int y0, int y1) {
            std::vector<double> work;
            for (int y = y0; y < y1; ++y)
                BlurLine(&coarse[size_t(y) * width], width, 1, sigma, true, work);
        });
        ParallelRows(width, [&](int x0, int x1) {
            std::vector<double> work;
            for (int x = x0; x < x1; ++x)
                BlurLine(&coarse[size_t(x)], height, size_t(width), sigma, true, work);
        });
        // Blurring white noise by a Gaussian of sigma leaves 1 / (2 sqrt(pi) sigma) of its spread.
        const float back = float(2 * std::sqrt(3.14159265) * sigma);
        for (size_t i = 0; i < n; ++i)
            coarse[i] = (coarse[i] * back * (1 - rough) + fine[i] * rough) / std::sqrt((1 - rough) * (1 - rough) + rough * rough);
        return coarse;
    };
    std::array<std::vector<float>, 3> grain;
    grain[0] = field(0);
    if (!monochrome) {
        grain[1] = field(1);
        grain[2] = field(2);
    }
    // As on film: strongest in the mid-tones, fading in the deepest shadows and brightest highlights.
    const float strength = 255.f * 0.2f * float(std::clamp(amount, 0, 100)) / 100.f;
    ParallelRows(height, [&](int y0, int y1) {
        for (size_t i = size_t(y0) * width; i < size_t(y1) * width; ++i) {
            Rgba& p = px[i];
            if (p.a == 0)
                continue;
            const float l = (0.299f * p.r + 0.587f * p.g + 0.114f * p.b) / 255.f;
            const float weight = 0.25f + 3.f * l * (1 - l);
            auto add = [&](uint8_t v, int c) {
                const float g = grain[monochrome ? 0 : size_t(c)][i];
                return uint8_t(std::clamp(std::lround(float(v) + strength * weight * g), 0L, 255L));
            };
            p = {add(p.r, 0), add(p.g, 1), add(p.b, 2), p.a};
        }
    });
}

void MedianFilter(std::vector<Rgba>& px, int width, int height, int aperture)
{
    aperture = std::clamp(aperture | 1, 3, 31);
    if (width <= 0 || height <= 0)
        return;
    const int r = aperture / 2, half = aperture * aperture / 2;
    const std::vector<Rgba> in = px;
    auto at = [&](int x, int y) -> const Rgba& { return in[size_t(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)]; };
    auto channel = [](const Rgba& p, int c) { return c == 0 ? p.r : c == 1 ? p.g : c == 2 ? p.b : p.a; };
    ParallelRows(height, [&](int y0, int y1) {
        // Per channel: the window's histogram, its median and how many values lie below it.
        std::vector<std::array<int, 256>> hist(4);
        for (int y = y0; y < y1; ++y) {
            std::array<int, 4> median{}, below{};
            for (auto& h : hist)
                h.fill(0);
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx)
                    for (int c = 0; c < 4; ++c)
                        ++hist[size_t(c)][channel(at(dx, y + dy), c)];
            for (int x = 0; x < width; ++x) {
                if (x > 0)
                    // The column leaving on the left, the one arriving on the right.
                    for (int dy = -r; dy <= r; ++dy) {
                        const Rgba &out = at(x - r - 1, y + dy), &in2 = at(x + r, y + dy);
                        for (int c = 0; c < 4; ++c) {
                            const int o = channel(out, c), n = channel(in2, c);
                            --hist[size_t(c)][size_t(o)];
                            ++hist[size_t(c)][size_t(n)];
                            below[size_t(c)] += (n < median[size_t(c)]) - (o < median[size_t(c)]);
                        }
                    }
                std::array<uint8_t, 4> v{};
                for (int c = 0; c < 4; ++c) {
                    int& m = median[size_t(c)];
                    int& lt = below[size_t(c)];
                    const auto& h = hist[size_t(c)];
                    // The median: the smallest value with more than half the window at or below it.
                    while (lt > half)
                        lt -= h[size_t(--m)];
                    while (lt + h[size_t(m)] <= half)
                        lt += h[size_t(m++)];
                    v[size_t(c)] = uint8_t(m);
                }
                px[size_t(y) * width + x] = {v[0], v[1], v[2], v[3]};
            }
        }
    });
}

void SaltAndPepper(std::vector<Rgba>& px, int width, int height, int speckSize, int sensitivity, bool allSmaller, bool aggressive)
{
    if (width <= 0 || height <= 0)
        return;
    speckSize = std::clamp(speckSize, 1, 20);
    const float threshold = 128.f / float(std::clamp(sensitivity, 1, 10)) * (aggressive ? 0.5f : 1.f);
    auto bright = [](const Rgba& p) { return (p.r + 2 * p.g + p.b) / 4.f; };
    for (int size = allSmaller ? 1 : speckSize; size <= speckSize; ++size) {
        const std::vector<Rgba> in = px;
        ParallelRows(height, [&](int y0, int y1) {
            std::vector<Rgba> ring;
            std::vector<float> ringBright;
            for (int y = std::max(y0, 1); y < std::min(y1, height - size); ++y)
                for (int x = 1; x + size < width; ++x) {
                    // The block's brightness, and the ring around it.
                    float block = 0;
                    for (int by = 0; by < size; ++by)
                        for (int bx = 0; bx < size; ++bx)
                            block += bright(in[size_t(y + by) * width + (x + bx)]);
                    block /= float(size * size);
                    ring.clear();
                    for (int k = -1; k <= size; ++k) {
                        ring.push_back(in[size_t(y - 1) * width + (x + k)]);
                        ring.push_back(in[size_t(y + size) * width + (x + k)]);
                    }
                    for (int k = 0; k < size; ++k) {
                        ring.push_back(in[size_t(y + k) * width + (x - 1)]);
                        ring.push_back(in[size_t(y + k) * width + (x + size)]);
                    }
                    ringBright.clear();
                    for (const Rgba& p : ring)
                        ringBright.push_back(bright(p));
                    std::vector<float> sorted = ringBright;
                    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
                    const float middle = sorted[sorted.size() / 2];
                    const float difference = std::abs(block - middle);
                    if (difference <= threshold)
                        continue;
                    // An even ring: most of it within half the difference of its middle.
                    if (!aggressive) {
                        int off = 0;
                        for (float b : ringBright)
                            off += std::abs(b - middle) > difference / 2;
                        if (off * 4 > int(ringBright.size()))
                            continue;
                    }
                    // The ring's median colour, channel by channel.
                    Rgba fill{};
                    for (int c = 0; c < 4; ++c) {
                        std::vector<uint8_t> values;
                        for (const Rgba& p : ring)
                            values.push_back(c == 0 ? p.r : c == 1 ? p.g : c == 2 ? p.b : p.a);
                        std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
                        (c == 0 ? fill.r : c == 1 ? fill.g : c == 2 ? fill.b : fill.a) = values[values.size() / 2];
                    }
                    for (int by = 0; by < size; ++by)
                        for (int bx = 0; bx < size; ++bx)
                            px[size_t(y + by) * width + (x + bx)] = fill;
                }
        });
    }
}

namespace {
GpuTextureSmoothFn g_gpuTextureSmooth = nullptr;
} // namespace

void SetGpuTextureSmooth(GpuTextureSmoothFn fn)
{
    g_gpuTextureSmooth = fn;
}

void TexturePreservingSmooth(std::vector<Rgba>& px, int width, int height, int amount)
{
    if (width <= 0 || height <= 0)
        return;
    amount = std::clamp(amount, 1, 100);
    if (g_gpuTextureSmooth && g_gpuTextureSmooth(px, width, height, amount))
        return;
    // How unlike two patches may be (mean squared difference per channel, 0..1 levels) for half the weight.
    const float h = 0.01f + 0.0014f * float(amount), inv = 1.f / (h * h);
    const std::vector<Rgba> in = px;
    auto at = [&](int x, int y) -> const Rgba& { return in[size_t(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)]; };
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                std::array<float, 3> sum{};
                float total = 0;
                for (int sy = -3; sy <= 3; ++sy)
                    for (int sx = -3; sx <= 3; ++sx) {
                        float d = 0;
                        for (int py = -1; py <= 1; ++py)
                            for (int pxo = -1; pxo <= 1; ++pxo) {
                                const Rgba &a = at(x + pxo, y + py), &b = at(x + sx + pxo, y + sy + py);
                                const float dr = (a.r - b.r) / 255.f, dg = (a.g - b.g) / 255.f, db = (a.b - b.b) / 255.f;
                                d += dr * dr + dg * dg + db * db;
                            }
                        const float w = std::exp(-d / 27.f * inv);
                        const Rgba& q = at(x + sx, y + sy);
                        sum[0] += w * q.r, sum[1] += w * q.g, sum[2] += w * q.b;
                        total += w;
                    }
                Rgba& p = px[size_t(y) * width + x];
                p = {uint8_t(std::lround(sum[0] / total)), uint8_t(std::lround(sum[1] / total)), uint8_t(std::lround(sum[2] / total)), p.a};
            }
    });
}

namespace {

// A warp: each output pixel (its centre) takes the picture at map(x, y) (pixel centres at +0.5), interpolated
// between the four pixels around, premultiplied; outside the picture is nothing (transparent).
template <class Map>
void WarpPixels(std::vector<Rgba>& px, int width, int height, Map map)
{
    const std::vector<std::array<float, 4>> pre = Premultiplied(px);
    std::vector<Rgba> out(px.size());
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < width; ++x) {
                const auto [sx, sy] = map(float(x) + 0.5f, float(y) + 0.5f);
                const float fx = sx - 0.5f, fy = sy - 0.5f;
                const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
                const float tx = fx - float(ix), ty = fy - float(iy);
                std::array<float, 4> sum{};
                for (int j = 0; j < 2; ++j)
                    for (int i = 0; i < 2; ++i) {
                        const int qx = ix + i, qy = iy + j;
                        if (qx < 0 || qy < 0 || qx >= width || qy >= height)
                            continue;
                        const float w = (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
                        const auto& p = pre[size_t(qy) * width + qx];
                        for (int c = 0; c < 4; ++c)
                            sum[c] += p[c] * w;
                    }
                out[size_t(y) * width + x] = Straight(sum);
            }
    });
    px = std::move(out);
}

} // namespace

void Cylinder(std::vector<Rgba>& px, int width, int height, int percent, bool vertical)
{
    const float p = float(std::clamp(percent, 0, 100)) / 100.f;
    const float half = float(vertical ? height : width) / 2;
    // A point u (-1..1) across the cylinder's view lies at arcsin(u) around it: the picture there.
    WarpPixels(px, width, height, [&](float x, float y) {
        const float u = std::clamp(((vertical ? y : x) - half) / half, -1.f, 1.f);
        const float around = std::asin(u) * 2 / 3.14159265f;
        const float v = half + half * (u + (around - u) * p);
        return vertical ? std::pair{x, v} : std::pair{v, y};
    });
}

void Perspective(std::vector<Rgba>& px, int width, int height, int percent, bool vertical)
{
    const float d = float(std::clamp(percent, -100, 100)) / 100.f;
    const float length = float(vertical ? height : width), across = float(vertical ? width : height);
    WarpPixels(px, width, height, [&](float x, float y) {
        // How short the picture is at this column (row): full at one side, 1 - |d| at the other.
        const float t = (vertical ? y : x) / length;
        const float scale = 1 - std::abs(d) * (d >= 0 ? t : 1 - t);
        const float c = across / 2, a = vertical ? x : y;
        const float source = c + (a - c) / std::max(scale, 0.01f);
        return vertical ? std::pair{source, y} : std::pair{x, source};
    });
}

void PinchPunch(std::vector<Rgba>& px, int width, int height, int amount)
{
    const float k = float(std::clamp(amount, -100, 100)) / 100.f;
    // Inside the largest circle that fits, the distance from the centre (in its radii, r) is taken from
    // r + a r (1 - r)^2: steeper than r at the middle for a pinch (the middle pressed in, at most 1 + a = 2.5 times
    // smaller), shallower for a punch (bulging out, at most 10 times larger), and meeting the picture outside the
    // circle smoothly (the same slope at its edge).
    const float a = k >= 0 ? 1.5f * k : 0.9f * k;
    const float cx = float(width) / 2, cy = float(height) / 2, radius = std::max(1.f, std::min(cx, cy));
    WarpPixels(px, width, height, [&](float x, float y) {
        const float dx = x - cx, dy = y - cy, r = std::hypot(dx, dy) / radius;
        if (r <= 0 || r >= 1)
            return std::pair{x, y};
        const float scale = 1 + a * (1 - r) * (1 - r);
        return std::pair{cx + dx * scale, cy + dy * scale};
    });
}

void CurlyQs(std::vector<Rgba>& px, int width, int height, int columns, int rows, int size, int strength, bool clockwise)
{
    columns = std::clamp(columns, 1, 100);
    rows = std::clamp(rows, 1, 100);
    const float cellW = float(width) / float(columns), cellH = float(height) / float(rows);
    const float radius = std::min(cellW, cellH) / 2 * float(std::clamp(size, 10, 200)) / 100.f;
    const float turn = 6.2831853f * float(std::clamp(strength, 0, 100)) / 100.f * (clockwise ? 1 : -1);
    WarpPixels(px, width, height, [&](float x, float y) {
        const float cx = (std::floor(x / cellW) + 0.5f) * cellW, cy = (std::floor(y / cellH) + 0.5f) * cellH;
        const float dx = x - cx, dy = y - cy, r = std::hypot(dx, dy);
        if (r >= radius)
            return std::pair{x, y};
        // Most turned at the middle, easing to none at the edge of the curl.
        const float t = 1 - r / radius, a = turn * t * t;
        const float c = std::cos(a), s = std::sin(a);
        return std::pair{cx + dx * c - dy * s, cy + dx * s + dy * c};
    });
}

void Ripple(std::vector<Rgba>& px, int width, int height, int amplitude, int wavelength, int centerX, int centerY)
{
    const float a = float(std::clamp(amplitude, 0, 100)), l = float(std::clamp(wavelength, 1, 200));
    const float cx = float(width) * float(std::clamp(centerX, 0, 100)) / 100, cy = float(height) * float(std::clamp(centerY, 0, 100)) / 100;
    WarpPixels(px, width, height, [&](float x, float y) {
        const float dx = x - cx, dy = y - cy, r = std::hypot(dx, dy);
        if (r <= 0)
            return std::pair{x, y};
        const float moved = r + a * std::sin(6.2831853f * r / l);
        return std::pair{cx + dx * moved / r, cy + dy * moved / r};
    });
}

void Skew(std::vector<Rgba>& px, int width, int height, int horizontal, int vertical)
{
    const float th = std::tan(float(std::clamp(horizontal, -60, 60)) * 3.14159265f / 180);
    const float tv = std::tan(float(std::clamp(vertical, -60, 60)) * 3.14159265f / 180);
    const float cx = float(width) / 2, cy = float(height) / 2;
    WarpPixels(px, width, height, [&](float x, float y) {
        // The shear's inverse: rows shifted across by the height above the middle, columns down by the width.
        const float dx = x - cx, dy = y - cy, det = 1 - th * tv;
        const float sx = (dx + th * dy) / det, sy = (dy + tv * dx) / det;
        return std::pair{cx + sx, cy + sy};
    });
}

void SpikyHalo(std::vector<Rgba>& px, int width, int height, int offsetX, int offsetY, int radius, int amplitude, int frequency)
{
    const float hw = float(width) / 2, hh = float(height) / 2;
    const float cx = hw + hw * float(std::clamp(offsetX, -100, 100)) / 100, cy = hh + hh * float(std::clamp(offsetY, -100, 100)) / 100;
    const float r0 = std::min(hw, hh) * float(std::clamp(radius, 1, 100)) / 100;
    const float a = float(std::clamp(amplitude, 0, 100)) / 100, f = float(std::clamp(frequency, 1, 100));
    WarpPixels(px, width, height, [&](float x, float y) {
        const float dx = x - cx, dy = y - cy, r = std::hypot(dx, dy);
        if (r <= r0)
            return std::pair{x, y};
        // Sharp spikes around the circle: along a spike the picture beyond the circle is drawn outward (taken from
        // nearer the circle), between spikes it stays.
        const float spike = std::pow(0.5f + 0.5f * std::cos(f * std::atan2(dy, dx)), 4.f);
        const float moved = r0 + (r - r0) * (1 - 0.9f * a * spike);
        return std::pair{cx + dx * moved / r, cy + dy * moved / r};
    });
}

void Twirl(std::vector<Rgba>& px, int width, int height, int degrees)
{
    const float turn = float(std::clamp(degrees, -720, 720)) * 3.14159265f / 180;
    const float cx = float(width) / 2, cy = float(height) / 2, radius = std::max(1.f, std::min(cx, cy));
    WarpPixels(px, width, height, [&](float x, float y) {
        const float dx = x - cx, dy = y - cy, r = std::hypot(dx, dy) / radius;
        if (r >= 1)
            return std::pair{x, y};
        const float a = turn * (1 - r) * (1 - r), c = std::cos(a), s = std::sin(a);
        return std::pair{cx + dx * c - dy * s, cy + dx * s + dy * c};
    });
}

void Warp(std::vector<Rgba>& px, int width, int height, int offsetX, int offsetY, int size, int strength)
{
    const float hw = float(width) / 2, hh = float(height) / 2;
    const float cx = hw + hw * float(std::clamp(offsetX, -100, 100)) / 100, cy = hh + hh * float(std::clamp(offsetY, -100, 100)) / 100;
    const float radius = std::max(1.f, std::min(hw, hh) * float(std::clamp(size, 1, 100)) / 100);
    // As Pinch and Punch (r + a r (1 - r)^2 inside the circle), placed and sized: a bulge for positive strength.
    const float k = float(std::clamp(strength, -100, 100)) / 100, a = k >= 0 ? -0.9f * k : -1.5f * k;
    WarpPixels(px, width, height, [&](float x, float y) {
        const float dx = x - cx, dy = y - cy, r = std::hypot(dx, dy) / radius;
        if (r <= 0 || r >= 1)
            return std::pair{x, y};
        const float scale = 1 + a * (1 - r) * (1 - r);
        return std::pair{cx + dx * scale, cy + dy * scale};
    });
}

void Wave(std::vector<Rgba>& px, int width, int height, int amplitudeX, int wavelengthX, int amplitudeY, int wavelengthY)
{
    const float ax = float(std::clamp(amplitudeX, 0, 100)), lx = float(std::clamp(wavelengthX, 1, 200));
    const float ay = float(std::clamp(amplitudeY, 0, 100)), ly = float(std::clamp(wavelengthY, 1, 200));
    WarpPixels(px, width, height, [&](float x, float y) {
        return std::pair{x + ax * std::sin(6.2831853f * y / lx), y + ay * std::sin(6.2831853f * x / ly)};
    });
}

void Wind(std::vector<Rgba>& px, int width, int height, int strength, bool fromLeft)
{
    const float length = float(std::clamp(strength, 1, 100));
    ParallelRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            // Each row's gust: its trails between half and one and a half times the strength.
            uint32_t h = uint32_t(y) * 0x9E3779B9u;
            h ^= h >> 15;
            h *= 0x2C1B3C6Du;
            h ^= h >> 12;
            const float gust = length * (0.5f + float(h & 0xFFFF) / 65535.f);
            const float keep = std::exp(-1 / std::max(gust, 1.f));
            // Along the wind, a trail that fades: each pixel mixed with what blew in from upwind.
            std::array<float, 4> trail{};
            bool started = false;
            for (int i = 0; i < width; ++i) {
                const int x = fromLeft ? i : width - 1 - i;
                Rgba& p = px[size_t(y) * width + x];
                const float a = p.a / 255.f;
                const std::array<float, 4> here{p.r * a, p.g * a, p.b * a, float(p.a)};
                if (!started) {
                    trail = here;
                    started = true;
                }
                for (int c = 0; c < 4; ++c)
                    trail[c] = trail[c] * keep + here[c] * (1 - keep);
                // The trail shows over the picture where it is the lighter (wind carries light streaks), half where not.
                std::array<float, 4> out{};
                const float lighter = (trail[0] + trail[1] + trail[2]) > (here[0] + here[1] + here[2]) ? 0.85f : 0.5f;
                for (int c = 0; c < 4; ++c)
                    out[c] = here[c] + (trail[c] - here[c]) * lighter;
                p = Straight(out);
            }
        }
    });
}

namespace {

// The picture fitted into a shape: 'reach(angle)' is how far the shape's edge is in that direction (1 at its widest),
// in the ellipse that fits the picture. Along each direction from the middle the picture's edge is put on the shape's,
// bulging as on a sphere (the middle larger, the rim smaller).
template <class Reach>
void FitIntoShape(std::vector<Rgba>& px, int width, int height, Reach reach)
{
    const float hw = float(width) / 2, hh = float(height) / 2;
    WarpPixels(px, width, height, [&](float x, float y) {
        const float u = (x - hw) / hw, v = (y - hh) / hh, r = std::hypot(u, v);
        if (r <= 0)
            return std::pair{x, y};
        // The shape's edge counts more the nearer to it (round in the middle, the shape at its rim), so its corners do
        // not crease the picture all the way in.
        const float angle = std::atan2(v, u), edge = reach(angle), t = std::min(1.f, r / edge);
        const float along = r / (1 - (1 - edge) * t * t);
        if (along > 1)
            return std::pair{-1.f, -1.f}; // outside the shape: nothing
        // The point on the unit disc, bulging as on a sphere; then the disc onto the square of the picture by the
        // elliptical grid mapping (C. Fong, "Analytical Methods for Squaring the Disc", 2015), which bends lines
        // smoothly.
        const float sphere = std::asin(along) * 2 / 3.14159265f;
        const float du = std::cos(angle) * sphere, dv = std::sin(angle) * sphere;
        const float k = 2 * std::sqrt(2.f), uu = du * du, vv = dv * dv;
        auto root = [](float t) { return std::sqrt(std::max(0.f, t)); };
        const float sx = 0.5f * root(2 + uu - vv + k * du) - 0.5f * root(2 + uu - vv - k * du);
        const float sy = 0.5f * root(2 - uu + vv + k * dv) - 0.5f * root(2 - uu + vv - k * dv);
        return std::pair{hw + hw * sx, hh + hh * sy};
    });
}

} // namespace

void Circle(std::vector<Rgba>& px, int width, int height)
{
    FitIntoShape(px, width, height, [](float) { return 1.f; });
}

void Pentagon(std::vector<Rgba>& px, int width, int height)
{
    // A regular pentagon in the unit circle, a corner straight up: its edge's distance in each direction.
    constexpr float kPi = 3.14159265f, kSide = 2 * kPi / 5;
    FitIntoShape(px, width, height, [&](float angle) {
        float a = std::fmod(angle + kPi / 2 + 2 * kPi, kSide); // from the corner at the top
        return std::cos(kPi / 5) / std::cos(a - kPi / 5);
    });
}

void Pixelate(std::vector<Rgba>& px, int width, int height, int blockWidth, int blockHeight)
{
    const int bw = std::clamp(blockWidth, 1, 200), bh = std::clamp(blockHeight, 1, 200);
    if (bw == 1 && bh == 1)
        return;
    const int across = (width + bw - 1) / bw, down = (height + bh - 1) / bh;
    ParallelRows(down, [&](int b0, int b1) {
        for (int by = b0; by < b1; ++by)
            for (int bx = 0; bx < across; ++bx) {
                const int x0 = bx * bw, y0 = by * bh, x1 = std::min(width, x0 + bw), y1 = std::min(height, y0 + bh);
                // The block's average, by premultiplied colour.
                std::array<double, 4> sum{};
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        const Rgba p = px[size_t(y) * width + x];
                        const double a = p.a / 255.0;
                        sum[0] += p.r * a, sum[1] += p.g * a, sum[2] += p.b * a, sum[3] += p.a;
                    }
                const double n = double((x1 - x0) * (y1 - y0));
                const Rgba fill = Straight({float(sum[0] / n), float(sum[1] / n), float(sum[2] / n), float(sum[3] / n)});
                for (int y = y0; y < y1; ++y)
                    std::fill(&px[size_t(y) * width + x0], &px[size_t(y) * width + x1], fill);
            }
    });
}

void PageCurl(std::vector<Rgba>& px, int width, int height, int corner, float x, float y, float radius, Rgba back, Rgba color)
{
    const float cx = (corner == 1 || corner == 2) ? float(width) : 0, cy = (corner == 2 || corner == 3) ? float(height) : 0;
    const float vx = x - cx, vy = y - cy, length = std::hypot(vx, vy);
    if (length < 1)
        return;
    // The fold: the line halfway from the corner to the point, across the way between them.
    const float nx = vx / length, ny = vy / length, mx = (cx + x) / 2, my = (cy + y) / 2;
    radius = std::max(radius, 1.f);
    const std::vector<Rgba> in = px;
    ParallelRows(height, [&](int y0, int y1) {
        for (int yy = y0; yy < y1; ++yy)
            for (int xx = 0; xx < width; ++xx) {
                const float qx = float(xx) + 0.5f, qy = float(yy) + 0.5f;
                const float s = (qx - mx) * nx + (qy - my) * ny; // beyond the fold, away from the corner: positive
                Rgba& out = px[size_t(yy) * width + xx];
                if (s < 0) {
                    out = back; // the page has lifted off here
                    continue;
                }
                // Under the flap: what folds over here comes from the reflection across the fold, on the page.
                const float rx = qx - 2 * s * nx, ry = qy - 2 * s * ny;
                if (rx >= 0 && ry >= 0 && rx < float(width) && ry < float(height)) {
                    // The page's back, darker at the fold and brightening as it curls over the radius, with a
                    // highlight where it faces the light.
                    const float t = std::min(1.f, s / radius);
                    const float shade = 0.55f + 0.45f * std::sin(t * 1.5707963f) + 0.15f * std::exp(-(t - 0.35f) * (t - 0.35f) * 40);
                    auto ch = [&](uint8_t c) { return uint8_t(std::clamp(std::lround(float(c) * shade), 0L, 255L)); };
                    out = {ch(color.r), ch(color.g), ch(color.b), 255};
                    continue;
                }
                // A soft shadow the flap casts on the page beside it: where the reflection lands just outside the page.
                const float outX = std::max({0.f, -rx, rx - float(width)}), outY = std::max({0.f, -ry, ry - float(height)});
                const float edge = std::hypot(outX, outY);
                const Rgba p = in[size_t(yy) * width + xx];
                const float dark = edge < radius / 2 ? 0.75f + 0.25f * edge / (radius / 2) : 1.f;
                out = {uint8_t(float(p.r) * dark), uint8_t(float(p.g) * dark), uint8_t(float(p.b) * dark), p.a};
            }
    });
}

IRect FilterLayer(Document& doc, const std::vector<Rgba>& original, const AreaFn& fn, Rgba backdrop)
{
    std::vector<Rgba> result = original;
    fn(result, doc.Width(), doc.Height());
    const IRect area = doc.EditArea();
    Layer& layer = doc.Current();
    const int w = doc.Width();
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            const size_t i = size_t(y) * w + x;
            const int k = doc.SelectionAt(x, y);
            const Rgba o = original[i];
            Rgba n = result[i];
            // The Background layer stays opaque: the backdrop shows through what the filter left transparent.
            if (layer.background && n.a < 255) {
                const int a = n.a;
                auto over = [a](uint8_t c, uint8_t b) { return uint8_t((c * a + b * (255 - a) + 127) / 255); };
                n = {over(n.r, backdrop.r), over(n.g, backdrop.g), over(n.b, backdrop.b), 255};
            }
            const uint8_t na = layer.background ? o.a : n.a;
            if (k == 255) {
                layer.px[i] = {n.r, n.g, n.b, na};
                continue;
            }
            auto mix = [k](uint8_t from, uint8_t to) { return uint8_t((from * (255 - k) + to * k + 127) / 255); };
            layer.px[i] = {mix(o.r, n.r), mix(o.g, n.g), mix(o.b, n.b), mix(o.a, na)};
        }
    doc.Invalidate(area);
    return area;
}

void Buttonize(std::vector<Rgba>& px, int w, int h, const IRect& area, const ButtonizeSettings& s)
{
    const IRect r = area.Intersect({0, 0, w, h});
    if (r.Empty())
        return;
    const int bw = std::clamp(s.width, 0, r.W() / 2), bh = std::clamp(s.height, 0, r.H() / 2);
    // PSP's opacity steps: percent to 0..255.
    const float a = float(std::clamp(s.opacity, 0, 100) * 255 / 100) / 255.f;
    const float color[3] = {float(s.color.r), float(s.color.g), float(s.color.b)};
    // A band's value for one channel: t runs from the outer edge (0) to the inner (1).
    auto light = [&](float c, float p, float t) {
        return s.transparent ? c / 2 * (1 + t) * (1 - t) + p * t : c / 2 * (1 - t) + c * t;
    };
    auto dark = [&](float c, float p, float t) { return s.transparent ? c / 2 * t * (1 - t) + p * t : c / 2 * t; };
    for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
            // Each band's place across it (0 at the outer edge); the nearest band, relative to its size, shades the
            // pixel, and two at the same place share it (the corner diagonals).
            struct Band {
                float t;
                bool light;
            };
            Band bands[4];
            int n = 0;
            const int left = x - r.x0, right = r.x1 - 1 - x, top = y - r.y0, bottom = r.y1 - 1 - y;
            if (left < bw)
                bands[n++] = {float(left) / float(bw), true};
            if (top < bh)
                bands[n++] = {float(top) / float(bh), true};
            if (right < bw)
                bands[n++] = {float(right + 1) / float(bw), false};
            if (bottom < bh)
                bands[n++] = {float(bottom + 1) / float(bh), false};
            if (n == 0)
                continue;
            int best = 0;
            for (int i = 1; i < n; ++i)
                if (bands[i].t < bands[best].t)
                    best = i;
            Rgba& p = px[size_t(y) * w + x];
            float in[3] = {float(p.r), float(p.g), float(p.b)};
            float out[3];
            for (int c = 0; c < 3; ++c) {
                float v = 0;
                int shared = 0;
                for (int i = 0; i < n; ++i)
                    if (std::abs(bands[i].t - bands[best].t) < 1e-4f) {
                        v += bands[i].light ? light(color[c], in[c], bands[i].t) : dark(color[c], in[c], bands[i].t);
                        ++shared;
                    }
                v /= float(shared);
                out[c] = in[c] * (1 - a) + v * a;
            }
            p.r = uint8_t(std::clamp(std::lround(out[0]), 0L, 255L));
            p.g = uint8_t(std::clamp(std::lround(out[1]), 0L, 255L));
            p.b = uint8_t(std::clamp(std::lround(out[2]), 0L, 255L));
        }
}

void Chisel(std::vector<Rgba>& px, int w, int h, const std::vector<uint8_t>& mask, const ChiselSettings& s)
{
    if (w <= 0 || h <= 0 || mask.size() != size_t(w) * h || s.size <= 0)
        return;
    // Heights: 255 in the shape, one step (255 / size) less for each ring of neighbours outward (8-connected), for
    // 'size' rings; 0 beyond.
    const int step = std::max(1, 255 / s.size);
    std::vector<uint8_t> height(size_t(w) * h, 0);
    std::vector<int> ring(size_t(w) * h, -1);
    std::vector<int> frontier, next;
    for (int i = 0; i < w * h; ++i)
        if (mask[size_t(i)]) {
            height[size_t(i)] = 255;
            ring[size_t(i)] = 0;
            frontier.push_back(i);
        }
    for (int r = 1; r <= s.size && !frontier.empty(); ++r) {
        next.clear();
        for (int i : frontier) {
            const int x = i % w, y = i / w;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                        continue;
                    const int j = ny * w + nx;
                    if (ring[size_t(j)] >= 0)
                        continue;
                    ring[size_t(j)] = r;
                    height[size_t(j)] = uint8_t(std::max(0, 255 - r * step));
                    next.push_back(j);
                }
        }
        frontier.swap(next);
    }
    // The ring's shade from its slope (3x3 differences across and down), lit from the top left.
    auto at = [&](int x, int y) { return int(height[size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)]); };
    const std::vector<Rgba> source = px;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int v = height[size_t(y) * w + x];
            if (v == 0 || v == 255)
                continue;
            const int gx = at(x - 1, y - 1) + at(x - 1, y) + at(x - 1, y + 1) - at(x + 1, y - 1) - at(x + 1, y) - at(x + 1, y + 1);
            const int gy = at(x - 1, y - 1) + at(x, y - 1) + at(x + 1, y - 1) - at(x - 1, y + 1) - at(x, y + 1) - at(x + 1, y + 1);
            int shade;
            if (gx == 0 && gy == 0)
                shade = 251;
            else if (8534 - 31 * (gx + gy) < 0)
                shade = 0;
            else
                shade = std::min(255, int((8534 - 31 * (gx + gy)) / std::sqrt(double(gx * gx + gy * gy + 34 * 34))));
            const Rgba o = source[size_t(y) * w + x];
            Rgba& p = px[size_t(y) * w + x];
            if (s.transparent)
                p = {uint8_t(o.r * shade >> 8), uint8_t(o.g * shade >> 8), uint8_t(o.b * shade >> 8), o.a};
            else
                p = {uint8_t(s.color.r * shade >> 8), uint8_t(s.color.g * shade >> 8), uint8_t(s.color.b * shade >> 8), 255};
        }
}

std::vector<uint8_t> ChiselShape(const Document& doc, int size)
{
    const int w = doc.Width(), h = doc.Height();
    std::vector<uint8_t> shape(size_t(w) * h, 0);
    if (doc.HasSelection()) {
        const std::vector<uint8_t>& mask = doc.SelectionMask();
        for (size_t i = 0; i < shape.size(); ++i)
            shape[i] = mask[i] ? 255 : 0;
    } else {
        for (int y = size; y < h - size; ++y)
            std::fill_n(&shape[size_t(y) * w + size], std::max(0, w - 2 * size), uint8_t(255));
    }
    return shape;
}

IRect ChiselLayer(Document& doc, const std::vector<Rgba>& original, const ChiselSettings& s)
{
    std::vector<Rgba> result = original;
    Chisel(result, doc.Width(), doc.Height(), ChiselShape(doc, s.size), s);
    Layer& layer = doc.Current();
    // The Background layer stays opaque.
    if (layer.background)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    const IRect area = doc.HasSelection() ? IRect{doc.SelectionBounds().x0 - s.size, doc.SelectionBounds().y0 - s.size,
                                                  doc.SelectionBounds().x1 + s.size, doc.SelectionBounds().y1 + s.size}
                                                  .Intersect(doc.Bounds())
                                            : doc.Bounds();
    doc.Invalidate(area);
    return area;
}

namespace {

// The nearest of a set of points in three dimensions (colours: red, green, blue; or Lab), fast for large palettes:
// a k-d tree.
class NearestColor {
public:
    explicit NearestColor(const std::vector<Rgba>& colors)
    {
        for (const Rgba& c : colors)
            points_.push_back({float(c.r), float(c.g), float(c.b)});
        Build();
    }
    explicit NearestColor(std::vector<std::array<float, 3>> points) : points_(std::move(points)) { Build(); }
    int Find(float a, float b, float c) const
    {
        int best = 0;
        float bestD = 1e30f;
        const float q[3] = {a, b, c};
        Search(0, int(order_.size()), 0, q, best, bestD);
        return best;
    }
    // The 'k' nearest (closest first; fewer when there are fewer points).
    std::vector<int> FindNearest(float a, float b, float c, int k) const
    {
        std::vector<std::pair<float, int>> found; // a max-heap of the best so far
        const float q[3] = {a, b, c};
        SearchK(0, int(order_.size()), 0, q, size_t(std::max(1, k)), found);
        std::sort_heap(found.begin(), found.end());
        std::vector<int> out;
        for (const auto& f : found)
            out.push_back(f.second);
        return out;
    }

private:
    void Build()
    {
        order_.resize(points_.size());
        for (size_t i = 0; i < order_.size(); ++i)
            order_[i] = int(i);
        Build(0, int(order_.size()), 0);
    }
    void Build(int lo, int hi, int axis)
    {
        if (hi - lo <= 1)
            return;
        const int mid = (lo + hi) / 2;
        std::nth_element(order_.begin() + lo, order_.begin() + mid, order_.begin() + hi,
            [&](int a, int b) { return points_[size_t(a)][size_t(axis)] < points_[size_t(b)][size_t(axis)]; });
        Build(lo, mid, (axis + 1) % 3);
        Build(mid + 1, hi, (axis + 1) % 3);
    }
    void Search(int lo, int hi, int axis, const float* q, int& best, float& bestD) const
    {
        if (lo >= hi)
            return;
        const int mid = (lo + hi) / 2;
        const auto& p = points_[size_t(order_[size_t(mid)])];
        const float d0 = q[0] - p[0], d1 = q[1] - p[1], d2 = q[2] - p[2], d = d0 * d0 + d1 * d1 + d2 * d2;
        if (d < bestD)
            bestD = d, best = order_[size_t(mid)];
        const float diff = q[axis] - p[size_t(axis)];
        const int next = (axis + 1) % 3;
        if (diff < 0) {
            Search(lo, mid, next, q, best, bestD);
            if (diff * diff < bestD)
                Search(mid + 1, hi, next, q, best, bestD);
        } else {
            Search(mid + 1, hi, next, q, best, bestD);
            if (diff * diff < bestD)
                Search(lo, mid, next, q, best, bestD);
        }
    }
    void SearchK(int lo, int hi, int axis, const float* q, size_t k, std::vector<std::pair<float, int>>& found) const
    {
        if (lo >= hi)
            return;
        const int mid = (lo + hi) / 2;
        const auto& p = points_[size_t(order_[size_t(mid)])];
        const float d0 = q[0] - p[0], d1 = q[1] - p[1], d2 = q[2] - p[2], d = d0 * d0 + d1 * d1 + d2 * d2;
        if (found.size() < k) {
            found.push_back({d, order_[size_t(mid)]});
            std::push_heap(found.begin(), found.end());
        } else if (d < found.front().first) {
            std::pop_heap(found.begin(), found.end());
            found.back() = {d, order_[size_t(mid)]};
            std::push_heap(found.begin(), found.end());
        }
        const float diff = q[axis] - p[size_t(axis)];
        const int next = (axis + 1) % 3;
        const bool left = diff < 0;
        SearchK(left ? lo : mid + 1, left ? mid : hi, next, q, k, found);
        if (found.size() < k || diff * diff < found.front().first)
            SearchK(left ? mid + 1 : lo, left ? hi : mid, next, q, k, found);
    }
    std::vector<std::array<float, 3>> points_;
    std::vector<int> order_;
};

} // namespace

void DitherToPalette(std::vector<Rgba>& px, int w, int h, const std::vector<Rgba>& palette, Dither dither, double strength, bool serpentine)
{
    if (w <= 0 || h <= 0 || palette.empty())
        return;
    const NearestColor nearest(palette);
    const float amount = float(std::clamp(strength, 0.0, 100.0) / 100);
    if (dither == Dither::None || dither == Dither::Bayer) {
        // Ordered: a threshold pattern nudges each pixel by up to about the gap between the palette's colours.
        static const int bayer[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},
            {60, 28, 52, 20, 62, 30, 54, 22}, {3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25}, {15, 47, 7, 39, 13, 45, 5, 37},
            {63, 31, 55, 23, 61, 29, 53, 21}};
        const float spread = dither == Dither::Bayer ? 255.f / std::cbrt(float(palette.size())) * amount : 0.f;
        ParallelRows(h, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y)
                for (int x = 0; x < w; ++x) {
                    Rgba& p = px[size_t(y) * w + x];
                    if (p.a == 0)
                        continue;
                    const float t = (bayer[y & 7][x & 7] + 0.5f) / 64.f - 0.5f;
                    const Rgba& c = palette[size_t(nearest.Find(p.r + t * spread, p.g + t * spread, p.b + t * spread))];
                    p = {c.r, c.g, c.b, p.a};
                }
        });
        return;
    }
    // Error diffusion: each pixel's difference from its colour passed on to the pixels not yet done.
    struct Tap {
        int dx, dy;
        float weight;
    };
    std::vector<Tap> taps;
    switch (dither) {
    case Dither::FloydSteinberg: taps = {{1, 0, 7 / 16.f}, {-1, 1, 3 / 16.f}, {0, 1, 5 / 16.f}, {1, 1, 1 / 16.f}}; break;
    case Dither::JarvisJudiceNinke:
        taps = {{1, 0, 7 / 48.f}, {2, 0, 5 / 48.f}, {-2, 1, 3 / 48.f}, {-1, 1, 5 / 48.f}, {0, 1, 7 / 48.f}, {1, 1, 5 / 48.f}, {2, 1, 3 / 48.f},
            {-2, 2, 1 / 48.f}, {-1, 2, 3 / 48.f}, {0, 2, 5 / 48.f}, {1, 2, 3 / 48.f}, {2, 2, 1 / 48.f}};
        break;
    case Dither::Stucki:
        taps = {{1, 0, 8 / 42.f}, {2, 0, 4 / 42.f}, {-2, 1, 2 / 42.f}, {-1, 1, 4 / 42.f}, {0, 1, 8 / 42.f}, {1, 1, 4 / 42.f}, {2, 1, 2 / 42.f},
            {-2, 2, 1 / 42.f}, {-1, 2, 2 / 42.f}, {0, 2, 4 / 42.f}, {1, 2, 2 / 42.f}, {2, 2, 1 / 42.f}};
        break;
    case Dither::Burkes:
        taps = {{1, 0, 8 / 32.f}, {2, 0, 4 / 32.f}, {-2, 1, 2 / 32.f}, {-1, 1, 4 / 32.f}, {0, 1, 8 / 32.f}, {1, 1, 4 / 32.f}, {2, 1, 2 / 32.f}};
        break;
    case Dither::Sierra:
        taps = {{1, 0, 5 / 32.f}, {2, 0, 3 / 32.f}, {-2, 1, 2 / 32.f}, {-1, 1, 4 / 32.f}, {0, 1, 5 / 32.f}, {1, 1, 4 / 32.f}, {2, 1, 2 / 32.f},
            {-1, 2, 2 / 32.f}, {0, 2, 3 / 32.f}, {1, 2, 2 / 32.f}};
        break;
    case Dither::SierraLite: taps = {{1, 0, 2 / 4.f}, {-1, 1, 1 / 4.f}, {0, 1, 1 / 4.f}}; break;
    default: // Atkinson: three quarters of the error passed on, for crisper results
        taps = {{1, 0, 1 / 8.f}, {2, 0, 1 / 8.f}, {-1, 1, 1 / 8.f}, {0, 1, 1 / 8.f}, {1, 1, 1 / 8.f}, {0, 2, 1 / 8.f}};
        break;
    }
    // Three rows of carried error (the kernels reach two rows down).
    std::vector<std::array<float, 3>> carry(size_t(w) * 3, std::array<float, 3>{});
    for (int y = 0; y < h; ++y) {
        const bool back = serpentine && (y & 1);
        auto row = [&](int dy) { return &carry[size_t((y + dy) % 3) * w]; };
        for (int k = 0; k < w; ++k) {
            const int x = back ? w - 1 - k : k;
            Rgba& p = px[size_t(y) * w + x];
            std::array<float, 3>& e = row(0)[x];
            if (p.a != 0) {
                const float r = std::clamp(p.r + e[0], 0.f, 255.f), g = std::clamp(p.g + e[1], 0.f, 255.f), b = std::clamp(p.b + e[2], 0.f, 255.f);
                const Rgba& c = palette[size_t(nearest.Find(r, g, b))];
                const float err[3] = {(r - c.r) * amount, (g - c.g) * amount, (b - c.b) * amount};
                for (const Tap& t : taps) {
                    const int nx = x + (back ? -t.dx : t.dx), ny = y + t.dy;
                    if (nx < 0 || nx >= w || ny >= h)
                        continue;
                    auto& n = row(t.dy)[nx];
                    n[0] += err[0] * t.weight, n[1] += err[1] * t.weight, n[2] += err[2] * t.weight;
                }
                p = {c.r, c.g, c.b, p.a};
            }
            e = {0, 0, 0};
        }
    }
}

void GeneratePattern(std::vector<Rgba>& px, int w, int h, PatternKind kind, int size, double degrees, Rgba first, Rgba second)
{
    const double s = std::clamp(size, 1, 1000);
    const double a = degrees * std::numbers::pi / 180, ca = std::cos(a), sa = std::sin(a);
    const double cx = w / 2.0, cy = h / 2.0;
    // Whether a point (in the turned pattern's own coordinates) is the first colour.
    auto inFirst = [&](double u, double v) {
        switch (kind) {
        case PatternKind::Checkers:
            return ((int64_t(std::floor(u / s)) + int64_t(std::floor(v / s))) & 1) == 0;
        case PatternKind::Stripes:
            return u - std::floor(u / (2 * s)) * 2 * s < s;
        case PatternKind::Waves: {
            // Stripes swaying sideways: three quarters of their width either way, a wave every six widths.
            const double sway = u + 0.75 * s * std::sin(2 * std::numbers::pi * v / (6 * s));
            return sway - std::floor(sway / (2 * s)) * 2 * s < s;
        }
        case PatternKind::Zigzag: {
            // As Waves, in straight lines: a triangle wave instead of the sine.
            const double t = v / (6 * s), tri = 2 * std::abs(2 * (t - std::floor(t + 0.5))) - 1;
            const double sway = u + 0.75 * s * tri;
            return sway - std::floor(sway / (2 * s)) * 2 * s < s;
        }
        case PatternKind::Grid: {
            // Lines a sixth of the spacing thick (at least a pixel).
            const double t = std::max(1.0, s / 6);
            return u - std::floor(u / s) * s < t || v - std::floor(v / s) * s < t;
        }
        case PatternKind::Hexagons: {
            // Pointy-topped hexagons of radius s: the nearest centre (axial coordinates, rounded as cube ones), then
            // how near the outline the point is.
            const double sq3 = std::sqrt(3.0);
            const double q = (sq3 / 3 * u - v / 3) / s, r = (2.0 / 3 * v) / s;
            double rx = std::round(q), rz = std::round(r), ry = std::round(-q - r);
            const double dx = std::abs(rx - q), dz = std::abs(rz - r), dy = std::abs(ry + q + r);
            if (dx > dy && dx > dz)
                rx = -ry - rz;
            else if (dz > dy)
                rz = -rx - ry;
            const double hx = u - s * sq3 * (rx + rz / 2), hy = v - s * 1.5 * rz;
            const double apothem = s * sq3 / 2, edge = std::max(std::abs(hx), 0.5 * std::abs(hx) + sq3 / 2 * std::abs(hy));
            return edge > apothem - std::max(1.0, s / 8);
        }
        case PatternKind::Bricks: {
            // Rows s high of bricks 2s long, every other row moved half a brick; mortar an eighth of s.
            const double t = std::max(1.0, s / 8);
            const double row = std::floor(v / s), along = u + (int64_t(row) & 1 ? s : 0);
            return v - row * s < t || along - std::floor(along / (2 * s)) * 2 * s < t;
        }
        case PatternKind::Rings: {
            const double d = std::sqrt(u * u + v * v);
            return (int64_t(std::floor(d / s)) & 1) == 0;
        }
        case PatternKind::Sunburst: {
            // 'size' rays of each colour around the centre.
            const double turn = (std::atan2(v, u) + std::numbers::pi) / (2 * std::numbers::pi);
            return (int64_t(std::floor(turn * 2 * s)) & 1) == 0;
        }
        case PatternKind::Houndstooth: {
            // Woven, as the cloth is: threads s/4 wide, four of the first colour then four of the second, both ways,
            // in a 2/2 twill (each thread over two, under two, a step along each row). Where the vertical thread is
            // on top its colour shows, else the horizontal one's.
            const int64_t tx = int64_t(std::floor(u * 4 / s)), ty = int64_t(std::floor(v * 4 / s));
            auto mod = [](int64_t a, int64_t m) { return ((a % m) + m) % m; };
            const bool vertical = mod(tx - ty, 4) < 2;
            return vertical ? mod(tx, 8) < 4 : mod(ty, 8) < 4;
        }
        case PatternKind::Dots: {
            const double p = 2 * s, du = u - (std::floor(u / p) + 0.5) * p, dv = v - (std::floor(v / p) + 0.5) * p;
            return du * du + dv * dv < s * s / 4;
        }
        }
        return false;
    };
    // 4 x 4 samples a pixel give the share of the first colour.
    constexpr int kSamples = 4;
    auto mix = [](uint8_t p, uint8_t q, double t) { return uint8_t(std::lround(q + (p - q) * t)); };
    ParallelRows(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                int hits = 0;
                for (int j = 0; j < kSamples; ++j)
                    for (int i = 0; i < kSamples; ++i) {
                        const double dx = x + (i + 0.5) / kSamples - cx, dy = y + (j + 0.5) / kSamples - cy;
                        hits += inFirst(dx * ca + dy * sa, -dx * sa + dy * ca);
                    }
                const double t = double(hits) / (kSamples * kSamples);
                px[size_t(y) * w + x] = {mix(first.r, second.r, t), mix(first.g, second.g, t), mix(first.b, second.b, t), mix(first.a, second.a, t)};
            }
    });
}

double BevelProfile(int shape, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    auto round = [](double f) { return std::sqrt(std::max(0.0, 1 - f * f)); };
    switch (shape) {
    default:
    case 0: return t; // straight
    case 1: return round(1 - t); // rounded
    case 2: // a low step, then a rounded rise
        return t == 0 ? 0 : t < 0.4 ? 0.4 : round(1 - (t - 0.4) / 0.6) * 0.6 + 0.4;
    case 3: // a low step, a rounded rise, a high step
        return t == 0 ? 0 : t < 0.3 ? 0.2 : t > 0.7 ? 1 : round(1 - (t - 0.3) / 0.4) * 0.6 + 0.2;
    case 4: // a soft rise from a low step near the edge
        return t == 0 ? 0 : t > 0.2 ? 1 : 0.2 + 0.8 * (0.5 - 0.5 * std::cos(std::numbers::pi * t / 0.2));
    case 5: // a rounded rise, a ridge, a lower shelf
        return t == 0 ? 0 : t < 0.2 ? 0.2 : t > 0.8 ? 0.6 : t > 0.6 ? 1 : round(1 - (t - 0.2) / 0.4) * 0.4 + 0.2;
    case 6: { // two rounded ridges (bead)
        const double u = std::abs(2 * t - 1);
        return std::sqrt(std::sin(u * std::numbers::pi / 2)) * 0.7 + 0.3;
    }
    case 7: return std::abs(2 * t - 1); // a V groove
    case 8: { // a low step, then a hollow rise
        if (t == 0)
            return 0;
        if (t < 0.2)
            return 0.2;
        if (t > 0.8)
            return 1;
        const double f = (t - 0.2) / 0.6;
        return f * f * 0.8 + 0.2;
    }
    case 9: // high at the edge, rounding down inward
        return t < 0.3 ? 0.2 : round((t - 0.3) / 0.7) * 0.8 + 0.2;
    case 10: // its mirror: rounding up to the inside
        return 1 - t < 0.3 ? 0.2 : round((1 - t - 0.3) / 0.7) * 0.8 + 0.2;
    case 11: // half-height ramps on both sides of a flat top
        return t < 0.3 ? t / 0.3 * 0.5 : 1 - t < 0.3 ? (1 - t) / 0.3 * 0.5 : 1;
    }
}

namespace {

// Squared distance of every pixel to the nearest pixel outside the shape, the image's edges counting as outside;
// or (toShape) to the nearest pixel inside it (Felzenszwalb and Huttenlocher's exact transform, a column pass then
// a row pass).
std::vector<float> DistanceSquared(const std::vector<uint8_t>& mask, int w, int h, bool toShape = false)
{
    constexpr float kFar = 1e20f;
    // Padded by one pixel all round: outside the shape (a target, unless measuring to the shape).
    const int pw = w + 2, ph = h + 2;
    std::vector<float> f(size_t(pw) * ph, toShape ? kFar : 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            f[size_t(y + 1) * pw + x + 1] = (mask[size_t(y) * w + x] != 0) != toShape ? kFar : 0;
    auto pass = [](const float* in, float* out, int n, std::vector<int>& v, std::vector<float>& z) {
        int k = 0;
        v[0] = 0;
        z[0] = -kFar;
        z[1] = kFar;
        for (int q = 1; q < n; ++q) {
            float sq;
            while (true) {
                sq = ((in[q] + float(q) * float(q)) - (in[v[size_t(k)]] + float(v[size_t(k)]) * float(v[size_t(k)]))) / float(2 * q - 2 * v[size_t(k)]);
                if (sq > z[size_t(k)] || k == 0)
                    break;
                --k;
            }
            if (sq <= z[size_t(k)] && k == 0) {
                v[0] = q;
                z[0] = -kFar;
                z[1] = kFar;
                continue;
            }
            ++k;
            v[size_t(k)] = q;
            z[size_t(k)] = sq;
            z[size_t(k) + 1] = kFar;
        }
        k = 0;
        for (int q = 0; q < n; ++q) {
            while (z[size_t(k) + 1] < float(q))
                ++k;
            const float d = float(q - v[size_t(k)]);
            out[q] = d * d + in[v[size_t(k)]];
        }
    };
    const int n = std::max(pw, ph);
    const size_t len = static_cast<size_t>(n);
    std::vector<int> v(len);
    std::vector<float> z(len + 1), in(len), out(len);
    for (int x = 0; x < pw; ++x) {
        for (int y = 0; y < ph; ++y)
            in[size_t(y)] = f[size_t(y) * pw + x];
        pass(in.data(), out.data(), ph, v, z);
        for (int y = 0; y < ph; ++y)
            f[size_t(y) * pw + x] = out[size_t(y)];
    }
    for (int y = 0; y < ph; ++y)
        pass(&f[size_t(y) * pw], out.data(), pw, v, z), std::copy_n(out.data(), pw, &f[size_t(y) * pw]);
    std::vector<float> d(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        std::copy_n(&f[size_t(y + 1) * pw + 1], w, &d[size_t(y) * w]);
    return d;
}

// An 8-bit map blurred (kept in the alpha of a picture, as the blur works on pictures).
void BlurMap(std::vector<uint8_t>& map, int w, int h, double sigma)
{
    if (sigma <= 0)
        return;
    std::vector<Rgba> tmp(map.size());
    for (size_t i = 0; i < map.size(); ++i)
        tmp[i] = {0, 0, 0, map[i]};
    GaussianBlur(tmp, w, h, sigma, true);
    for (size_t i = 0; i < map.size(); ++i)
        map[i] = tmp[i].a;
}

} // namespace

// The bevel's lighting over its heights, mixed with the picture by 'weight' (0: unchanged).
void ShadeBevel(std::vector<Rgba>& px, int w, int h, const std::vector<uint8_t>& height, const std::vector<uint8_t>& weight,
    const BevelSettings& s);

void InnerBevel(std::vector<Rgba>& px, int w, int h, const std::vector<uint8_t>& mask, const BevelSettings& s)
{
    if (w <= 0 || h <= 0 || mask.size() != size_t(w) * h)
        return;
    const int width = std::max(1, s.width);
    // Distance into the shape, 255 at 'width' and beyond, softened a little; then the bevel's heights.
    const std::vector<float> d2 = DistanceSquared(mask, w, h);
    std::vector<uint8_t> height(size_t(w) * h, 0);
    for (size_t i = 0; i < height.size(); ++i)
        if (mask[i])
            height[i] = uint8_t(std::min(255.0, std::sqrt(double(d2[i])) * 255.0 / width));
    BlurMap(height, w, h, 1.0);
    uint8_t profile[256];
    profile[0] = 0;
    for (int v = 1; v < 256; ++v)
        profile[v] = uint8_t(std::clamp(BevelProfile(s.shape, v / 255.0) * 255.9, 0.0, 255.0));
    for (size_t i = 0; i < height.size(); ++i)
        height[i] = mask[i] ? profile[height[i]] : 0;
    BlurMap(height, w, h, std::clamp(s.smoothness, 0, 100) * 0.1);
    ShadeBevel(px, w, h, height, mask, s);
}

void ShadeBevel(std::vector<Rgba>& px, int w, int h, const std::vector<uint8_t>& height, const std::vector<uint8_t>& weight,
    const BevelSettings& s)
{
    // The light: towards it (x right, y up, z out of the picture), its strength and colour.
    const double az = std::clamp(s.angle, 0, 359) * std::numbers::pi / 180, el = std::clamp(s.elevation, 1, 90) * std::numbers::pi / 180;
    const double lx = std::sin(az) * std::cos(el), ly = std::cos(az) * std::cos(el), lz = std::sin(el);
    const double strength = (std::clamp(s.intensity, 1, 100) - 1) / 99.0 * 1.03 * 4;
    const double light[3] = {s.light.r / 255.0 * strength, s.light.g / 255.0 * strength, s.light.b / 255.0 * strength};
    const double ambience = (std::clamp(s.ambience, -100, 100) + 100) / 100.0;
    const double nz = 1530.0 / std::clamp(s.depth, 1, 100);
    // Highlights: towards the half-way direction between the light and the viewer.
    const double hx = lx, hy = ly, hz = lz + 1, hl = std::sqrt(hx * hx + hy * hy + hz * hz);
    const double shine = std::clamp(s.shininess, 0, 100) / 100.0, power = 2 + s.shininess / 2.0;
    auto at = [&](int x, int y) { return int(height[size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)]); };
    auto ch = [](double v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if (!weight[i])
                continue;
            // The slope: across (left minus right) and up (below minus above).
            const int gx = at(x - 1, y - 1) + at(x - 1, y) + at(x - 1, y + 1) - at(x + 1, y - 1) - at(x + 1, y) - at(x + 1, y + 1);
            const int gy = at(x - 1, y + 1) + at(x, y + 1) + at(x + 1, y + 1) - at(x - 1, y - 1) - at(x, y - 1) - at(x + 1, y - 1);
            const double nl = std::sqrt(double(gx) * gx + double(gy) * gy + nz * nz);
            const double dot = (gx * lx + gy * ly + nz * lz) / nl;
            double diffuse = 0, spec = 0;
            if (dot > 0) {
                diffuse = dot;
                if (shine > 0)
                    spec = std::pow(std::max(0.0, (gx * hx + gy * hy + nz * hz) / (nl * hl)), power) * shine * 255;
            }
            const Rgba o = px[i];
            const double c[3] = {double(o.r), double(o.g), double(o.b)};
            double out[3];
            for (int k = 0; k < 3; ++k)
                out[k] = dot > 0 ? c[k] * ambience * diffuse * light[k] + spec * light[k] : 0;
            // Soft edges (of the selection, or of the outer bevel) mix with the picture.
            const double m = weight[i] / 255.0;
            px[i] = {ch(out[0] * m + c[0] * (1 - m)), ch(out[1] * m + c[1] * (1 - m)), ch(out[2] * m + c[2] * (1 - m)), o.a};
        }
}

void OuterBevel(std::vector<Rgba>& px, int w, int h, const std::vector<uint8_t>& mask, const BevelSettings& s)
{
    if (w <= 0 || h <= 0 || mask.size() != size_t(w) * h)
        return;
    const int width = std::max(1, s.width);
    // Nearness to the shape: 255 in it, falling to 0 'width' pixels out. It is also how much of the lit bevel
    // shows over the picture.
    const std::vector<float> d2 = DistanceSquared(mask, w, h, true);
    std::vector<uint8_t> nearness(size_t(w) * h, 0);
    for (size_t i = 0; i < nearness.size(); ++i) {
        if (mask[i]) {
            nearness[i] = 255;
            continue;
        }
        const double d = std::sqrt(double(d2[i]));
        if (d <= width)
            nearness[i] = uint8_t(std::clamp(255.0 - d * 255.0 / width, 0.0, 255.0));
    }
    uint8_t profile[256];
    profile[0] = 0;
    for (int v = 1; v < 256; ++v)
        profile[v] = uint8_t(std::clamp(BevelProfile(s.shape, v / 255.0) * 255.9, 0.0, 255.0));
    std::vector<uint8_t> height(nearness.size());
    for (size_t i = 0; i < height.size(); ++i)
        height[i] = profile[nearness[i]];
    BlurMap(height, w, h, std::clamp(s.smoothness, 0, 100) * 0.1);
    ShadeBevel(px, w, h, height, nearness, s);
}

IRect OuterBevelLayer(Document& doc, const std::vector<Rgba>& original, const BevelSettings& s)
{
    std::vector<Rgba> result = original;
    const std::vector<uint8_t> mask = doc.HasSelection() ? doc.SelectionMask() : std::vector<uint8_t>(size_t(doc.Width()) * doc.Height(), 255);
    OuterBevel(result, doc.Width(), doc.Height(), mask, s);
    doc.Current().px = std::move(result);
    const IRect sel = doc.HasSelection() ? doc.SelectionBounds() : doc.Bounds();
    const IRect area = IRect{sel.x0 - s.width, sel.y0 - s.width, sel.x1 + s.width, sel.y1 + s.width}.Intersect(doc.Bounds());
    doc.Invalidate(area);
    return area;
}

IRect InnerBevelLayer(Document& doc, const std::vector<Rgba>& original, const BevelSettings& s)
{
    std::vector<Rgba> result = original;
    const std::vector<uint8_t> mask = doc.HasSelection() ? doc.SelectionMask() : std::vector<uint8_t>(size_t(doc.Width()) * doc.Height(), 255);
    InnerBevel(result, doc.Width(), doc.Height(), mask, s);
    doc.Current().px = std::move(result);
    const IRect area = doc.EditArea();
    doc.Invalidate(area);
    return area;
}

void Cutout(std::vector<Rgba>& px, int w, int h, const std::vector<uint8_t>& mask, const CutoutSettings& s)
{
    if (w <= 0 || h <= 0 || mask.size() != size_t(w) * h)
        return;
    // The shape moved by the offset (nothing comes in from outside the image), blurred as Drop Shadow's.
    std::vector<Rgba> moved(size_t(w) * h, Rgba{0, 0, 0, 0});
    for (int y = 0; y < h; ++y) {
        const int sy = y - s.vertical;
        if (sy < 0 || sy >= h)
            continue;
        for (int x = 0; x < w; ++x) {
            const int sx = x - s.horizontal;
            if (sx >= 0 && sx < w)
                moved[size_t(y) * w + x].a = mask[size_t(sy) * w + sx];
        }
    }
    // PSP's blur: a standard deviation of a third of the blur.
    if (s.blur > 0)
        GaussianBlur(moved, w, h, s.blur / 3, false);
    const float opacity = float(std::clamp(s.opacity, 0, 100)) / 100.f;
    auto ch = [](float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
    for (size_t i = 0; i < px.size(); ++i) {
        const float inside = float(mask[i]) / 255.f;
        if (inside <= 0)
            continue;
        // Where the moved shape leaves the hole uncovered: the shadow.
        const float shadow = (1 - float(moved[i].a) / 255.f) * opacity;
        Rgba& p = px[i];
        const Rgba base = s.fill ? s.interior : p;
        auto mix = [&](uint8_t b, uint8_t sc, uint8_t o) { return ch((b * (1 - shadow) + sc * shadow) * inside + o * (1 - inside)); };
        // A filled interior is opaque; over a see-through picture the shadow is as opaque as it is strong.
        const float a = s.fill ? 1.f : std::max(p.a / 255.f, shadow);
        p = {mix(base.r, s.shadow.r, p.r), mix(base.g, s.shadow.g, p.g), mix(base.b, s.shadow.b, p.b), ch((a * inside + p.a / 255.f * (1 - inside)) * 255)};
    }
}

IRect CutoutLayer(Document& doc, const std::vector<Rgba>& original, const CutoutSettings& s)
{
    std::vector<Rgba> result = original;
    std::vector<uint8_t> mask = doc.HasSelection() ? doc.SelectionMask() : std::vector<uint8_t>(size_t(doc.Width()) * doc.Height(), 255);
    Cutout(result, doc.Width(), doc.Height(), mask, s);
    Layer& layer = doc.Current();
    // The Background layer stays opaque.
    if (layer.background)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    const IRect area = doc.EditArea();
    doc.Invalidate(area);
    return area;
}

void DropShadow(std::vector<Rgba>& px, int w, int h, const DropShadowSettings& s, const std::vector<uint8_t>* mask)
{
    if (w <= 0 || h <= 0)
        return;
    // The shape, moved by the offset (outside the area: nothing).
    std::vector<Rgba> shadow(size_t(w) * h, Rgba{0, 0, 0, 0});
    for (int y = 0; y < h; ++y) {
        const int sy = y - s.vertical;
        if (sy < 0 || sy >= h)
            continue;
        for (int x = 0; x < w; ++x) {
            const int sx = x - s.horizontal;
            if (sx < 0 || sx >= w)
                continue;
            const size_t from = size_t(sy) * w + sx;
            shadow[size_t(y) * w + x].a = mask ? (*mask)[from] : px[from].a;
        }
    }
    // Blurred: the blur is the width of the soft edge, about two standard deviations.
    if (s.blur > 0)
        GaussianBlur(shadow, w, h, s.blur / 2, false);
    const float opacity = std::clamp(s.opacity, 0, 100) / 100.f;
    for (size_t i = 0; i < px.size(); ++i) {
        const float a = shadow[i].a / 255.f * opacity;
        if (a <= 0)
            continue;
        Rgba& p = px[i];
        const float pa = p.a / 255.f;
        auto ch = [](float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
        if (!mask) {
            // Beneath the pixels.
            const float oa = pa + a * (1 - pa);
            if (oa <= 0)
                continue;
            auto mix = [&](uint8_t pc, uint8_t sc) { return ch((pc * pa + sc * a * (1 - pa)) / oa); };
            p = {mix(p.r, s.color.r), mix(p.g, s.color.g), mix(p.b, s.color.b), ch(oa * 255)};
        } else {
            // Over the pixels around the selection; inside it they stay.
            const float keep = (*mask)[i] / 255.f, k = a * (1 - keep);
            const float oa = k + pa * (1 - k);
            if (oa <= 0)
                continue;
            auto mix = [&](uint8_t pc, uint8_t sc) { return ch((sc * k + pc * pa * (1 - k)) / oa); };
            p = {mix(p.r, s.color.r), mix(p.g, s.color.g), mix(p.b, s.color.b), ch(oa * 255)};
        }
    }
}

IRect DropShadowLayer(Document& doc, const std::vector<Rgba>& original, const DropShadowSettings& s)
{
    Layer& layer = doc.Current();
    std::vector<Rgba> result = original;
    if (doc.HasSelection()) {
        DropShadow(result, doc.Width(), doc.Height(), s, &doc.SelectionMask());
    } else {
        DropShadow(result, doc.Width(), doc.Height(), s);
    }
    // The Background layer stays opaque.
    if (layer.background)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    doc.Invalidate(doc.Bounds());
    return doc.Bounds();
}

} // namespace pictur::doc
