#include "doc/Filter.hpp"

#include <algorithm>
#include <numbers>
#include <array>
#include <cmath>
#include <cstdint>
#include <thread>
#include <queue>

namespace pictur::doc {

namespace {

// sRGB level to linear light, and back.
const std::array<float, 256>& LinearTable()
{
    static const std::array<float, 256> table = [] {
        std::array<float, 256> t;
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.0;
            t[size_t(i)] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        return t;
    }();
    return table;
}

uint8_t ToSrgb(float v)
{
    v = std::clamp(v, 0.f, 1.f);
    const double s = v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(double(v), 1 / 2.4) - 0.055;
    return uint8_t(std::clamp(std::lround(s * 255), 0L, 255L));
}

struct Px {
    float r = 0, g = 0, b = 0, a = 0;
};

Px operator*(const Px& p, float k) { return {p.r * k, p.g * k, p.b * k, p.a * k}; }
Px operator+(const Px& p, const Px& q) { return {p.r + q.r, p.g + q.g, p.b + q.b, p.a + q.a}; }

// One line (count samples 'stride' apart) blurred with standard deviation sigma.
void BlurLine(Px* line, int count, int stride, double sigma, bool iir, Abyss abyss, std::vector<Px>& work)
{
    // Pad both ends with what lies past them, long enough for the blur to settle.
    const int pad = int(std::ceil(sigma * 4)) + 3;
    work.assign(size_t(count + 2 * pad), Px{});
    for (int i = 0; i < count; ++i)
        work[size_t(pad + i)] = line[size_t(i) * size_t(stride)];
    if (abyss == Abyss::Clamp)
        for (int i = 0; i < pad; ++i) {
            work[size_t(i)] = line[0];
            work[size_t(pad + count + i)] = line[size_t(count - 1) * size_t(stride)];
        }
    const int n = int(work.size());
    if (iir) {
        // Young and van Vliet recursive Gaussian: forward then backward third-order filters.
        const double s = std::max(0.5, sigma);
        const double q = s >= 2.5 ? 0.98711 * s - 0.96330 : 3.97156 - 4.14554 * std::sqrt(1 - 0.26891 * s);
        const double b0 = 1.57825 + 2.44413 * q + 1.4281 * q * q + 0.422205 * q * q * q;
        const double b1 = 2.44413 * q + 2.85619 * q * q + 1.26661 * q * q * q;
        const double b2 = -(1.4281 * q * q + 1.26661 * q * q * q);
        const double b3 = 0.422205 * q * q * q;
        const float B = float(1 - (b1 + b2 + b3) / b0), c1 = float(b1 / b0), c2 = float(b2 / b0), c3 = float(b3 / b0);
        std::vector<Px> f(work.size());
        for (int i = 0; i < n; ++i) {
            const Px w1 = f[size_t(std::max(0, i - 1))], w2 = f[size_t(std::max(0, i - 2))], w3 = f[size_t(std::max(0, i - 3))];
            f[size_t(i)] = i < 3 ? work[size_t(i)] : work[size_t(i)] * B + w1 * c1 + w2 * c2 + w3 * c3;
        }
        for (int i = n - 1; i >= 0; --i) {
            const Px w1 = work[size_t(std::min(n - 1, i + 1))], w2 = work[size_t(std::min(n - 1, i + 2))], w3 = work[size_t(std::min(n - 1, i + 3))];
            work[size_t(i)] = i > n - 4 ? f[size_t(i)] : f[size_t(i)] * B + w1 * c1 + w2 * c2 + w3 * c3;
        }
    } else {
        // A sampled Gaussian out to 3 standard deviations, normalised.
        const int radius = std::max(1, int(std::ceil(sigma * 3)));
        std::vector<float> k(size_t(2 * radius + 1));
        float sum = 0;
        for (int i = -radius; i <= radius; ++i)
            sum += k[size_t(i + radius)] = float(std::exp(-0.5 * i * i / (sigma * sigma)));
        for (float& v : k)
            v /= sum;
        std::vector<Px> out(work.size());
        for (int i = radius; i < n - radius; ++i) {
            Px acc;
            for (int j = -radius; j <= radius; ++j)
                acc = acc + work[size_t(i + j)] * k[size_t(j + radius)];
            out[size_t(i)] = acc;
        }
        work.swap(out);
    }
    for (int i = 0; i < count; ++i)
        line[size_t(i) * size_t(stride)] = work[size_t(pad + i)];
}

} // namespace

void GaussianBlur(std::vector<Rgba>& px, int width, int height, double sizeX, double sizeY, GaussFilter filter, Abyss abyss, bool linearLight)
{
    if (width <= 0 || height <= 0 || (sizeX <= 0 && sizeY <= 0))
        return;
    // Premultiplied, in linear light (or the stored values).
    static const std::array<float, 256> plain = [] {
        std::array<float, 256> t;
        for (int i = 0; i < 256; ++i)
            t[size_t(i)] = i / 255.f;
        return t;
    }();
    const auto& lin = linearLight ? LinearTable() : plain;
    std::vector<Px> buf(px.size());
    for (size_t i = 0; i < px.size(); ++i) {
        const float a = px[i].a / 255.f;
        buf[i] = {lin[px[i].r] * a, lin[px[i].g] * a, lin[px[i].b] * a, a};
    }
    auto iirFor = [filter](double sigma) { return filter == GaussFilter::Iir || (filter == GaussFilter::Auto && sigma > 1.0); };
    std::vector<Px> work;
    if (sizeX > 0)
        for (int y = 0; y < height; ++y)
            BlurLine(&buf[size_t(y) * width], width, 1, sizeX, iirFor(sizeX), abyss, work);
    if (sizeY > 0)
        for (int x = 0; x < width; ++x)
            BlurLine(&buf[size_t(x)], height, width, sizeY, iirFor(sizeY), abyss, work);
    for (size_t i = 0; i < px.size(); ++i) {
        const Px& p = buf[i];
        if (p.a <= 1e-5f) {
            px[i] = {0, 0, 0, 0};
            continue;
        }
        auto out = [linearLight](float v) { return linearLight ? ToSrgb(v) : uint8_t(std::clamp(std::lround(v * 255), 0L, 255L)); };
        px[i] = {out(p.r / p.a), out(p.g / p.a), out(p.b / p.a), uint8_t(std::clamp(std::lround(p.a * 255), 0L, 255L))};
    }
}

void UnsharpMask(std::vector<Rgba>& px, int width, int height, double radius, double amount, double threshold)
{
    if (radius <= 0 || amount == 0)
        return;
    std::vector<Rgba> blurred = px;
    GaussianBlur(blurred, width, height, radius, radius, GaussFilter::Auto, Abyss::Clamp, false);
    const double limit = threshold * 255;
    for (size_t i = 0; i < px.size(); ++i) {
        auto sharpen = [&](uint8_t o, uint8_t b) {
            const double diff = double(o) - double(b);
            if (std::abs(diff) < limit)
                return o;
            return uint8_t(std::clamp(std::lround(o + amount * diff), 0L, 255L));
        };
        px[i] = {sharpen(px[i].r, blurred[i].r), sharpen(px[i].g, blurred[i].g), sharpen(px[i].b, blurred[i].b), px[i].a};
    }
}

void HighPass(std::vector<Rgba>& px, int width, int height, double stdDev, double contrast)
{
    std::vector<Rgba> blurred = px;
    GaussianBlur(blurred, width, height, stdDev, stdDev, GaussFilter::Auto, Abyss::Clamp, false);
    for (size_t i = 0; i < px.size(); ++i) {
        // The image over its inverted blur at half strength (127.5 + difference / 2), the contrast stretched round grey.
        auto pass = [&](uint8_t o, uint8_t b) { return uint8_t(std::clamp(std::lround(127.5 + contrast * (double(o) - double(b)) / 2), 0L, 255L)); };
        px[i] = {pass(px[i].r, blurred[i].r), pass(px[i].g, blurred[i].g), pass(px[i].b, blurred[i].b), px[i].a};
    }
}

void NlFilter(std::vector<Rgba>& px, int width, int height, NlMode mode, double alpha, double radius)
{
    if (width <= 0 || height <= 0)
        return;
    const std::vector<Rgba> src = px;
    radius = std::clamp(radius, 0.33, 1.0);
    // The six neighbours: hexagon centres round the pixel, as far apart as hexagons of this radius are.
    const double reach = radius * std::sqrt(3.0);
    std::array<std::array<double, 2>, 6> offsets;
    for (int k = 0; k < 6; ++k)
        offsets[size_t(k)] = {reach * std::cos(k * 3.14159265358979 / 3), reach * std::sin(k * 3.14159265358979 / 3)};
    // Bilinear sample of one channel, edges repeated.
    auto at = [&](int x, int y, int c) {
        const Rgba& p = src[size_t(std::clamp(y, 0, height - 1)) * width + size_t(std::clamp(x, 0, width - 1))];
        return double(c == 0 ? p.r : c == 1 ? p.g : p.b);
    };
    auto sample = [&](double x, double y, int c) {
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const double fx = x - x0, fy = y - y0;
        return (at(x0, y0, c) * (1 - fx) + at(x0 + 1, y0, c) * fx) * (1 - fy) + (at(x0, y0 + 1, c) * (1 - fx) + at(x0 + 1, y0 + 1, c) * fx) * fy;
    };
    const int trim = int(std::lround(std::clamp(alpha, 0.0, 0.5) * 6)); // values dropped from each end of seven
    const double noise = std::clamp(alpha, 0.0, 1.0) * 0.15 * 255;    // optimal estimation: noise size in levels
    const double edge = std::clamp(alpha, 0.1, 0.9);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            uint8_t out[3];
            for (int c = 0; c < 3; ++c) {
                std::array<double, 7> v;
                v[0] = at(x, y, c);
                for (int k = 0; k < 6; ++k)
                    v[size_t(k + 1)] = sample(x + offsets[size_t(k)][0], y + offsets[size_t(k)][1], c);
                double r = v[0];
                if (mode == NlMode::AlphaTrimmedMean) {
                    std::array<double, 7> sorted = v;
                    std::sort(sorted.begin(), sorted.end());
                    double sum = 0;
                    for (int i = trim; i < 7 - trim; ++i)
                        sum += sorted[size_t(i)];
                    r = sum / (7 - 2 * trim);
                } else {
                    double mean = 0;
                    for (double e : v)
                        mean += e;
                    mean /= 7;
                    if (mode == NlMode::OptimalEstimation) {
                        double var = 0;
                        for (double e : v)
                            var += (e - mean) * (e - mean);
                        var /= 7;
                        const double n2 = noise * noise;
                        r = var <= n2 ? mean : mean + (v[0] - mean) * (1 - n2 / var);
                    } else {
                        r = (v[0] - edge * mean) / (1 - edge);
                    }
                }
                out[c] = uint8_t(std::clamp(std::lround(r), 0L, 255L));
            }
            px[size_t(y) * width + x] = {out[0], out[1], out[2], src[size_t(y) * width + x].a};
        }
}

void DifferenceOfGaussians(std::vector<Rgba>& px, int width, int height, double radius1, double radius2)
{
    std::vector<Rgba> a = px, b = px;
    GaussianBlur(a, width, height, radius1, radius1, GaussFilter::Auto, Abyss::Clamp, false);
    GaussianBlur(b, width, height, radius2, radius2, GaussFilter::Auto, Abyss::Clamp, false);
    for (size_t i = 0; i < px.size(); ++i) {
        auto diff = [](uint8_t p, uint8_t q) { return uint8_t(std::clamp(int(p) - int(q), 0, 255)); };
        px[i] = {diff(a[i].r, b[i].r), diff(a[i].g, b[i].g), diff(a[i].b, b[i].b), px[i].a};
    }
}

void EdgeDetect(std::vector<Rgba>& px, int width, int height, EdgeAlgorithm algorithm, double amount, EdgeBorder border)
{
    if (width <= 0 || height <= 0)
        return;
    const std::vector<Rgba> src = px;
    // One channel at (x, y), with the border behaviour past the edges.
    auto at = [&](int x, int y, int c) -> double {
        if (x < 0 || y < 0 || x >= width || y >= height) {
            if (border == EdgeBorder::Black)
                return 0;
            if (border == EdgeBorder::Loop) {
                x = (x % width + width) % width;
                y = (y % height + height) % height;
            } else {
                x = std::clamp(x, 0, width - 1);
                y = std::clamp(y, 0, height - 1);
            }
        }
        const Rgba& p = src[size_t(y) * width + x];
        return c == 0 ? p.r : c == 1 ? p.g : p.b;
    };
    // The eight Prewitt compass kernels (each rotated a step of 45 degrees).
    static const int compass[8][9] = {{1, 1, 1, 1, -2, 1, -1, -1, -1}, {1, 1, 1, -1, -2, 1, -1, -1, 1}, {-1, 1, 1, -1, -2, 1, -1, 1, 1},
        {-1, -1, 1, -1, -2, 1, 1, 1, 1}, {-1, -1, -1, 1, -2, 1, 1, 1, 1}, {1, -1, -1, 1, -2, -1, 1, 1, 1}, {1, 1, -1, 1, -2, -1, 1, 1, -1},
        {1, 1, 1, 1, -2, -1, 1, -1, -1}};
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            uint8_t out[3];
            for (int c = 0; c < 3; ++c) {
                auto p = [&](int dx, int dy) { return at(x + dx, y + dy, c); };
                double v = 0;
                switch (algorithm) {
                case EdgeAlgorithm::Sobel: {
                    const double gx = -p(-1, -1) - 2 * p(-1, 0) - p(-1, 1) + p(1, -1) + 2 * p(1, 0) + p(1, 1);
                    const double gy = -p(-1, -1) - 2 * p(0, -1) - p(1, -1) + p(-1, 1) + 2 * p(0, 1) + p(1, 1);
                    v = std::hypot(gx, gy) / 4;
                    break;
                }
                case EdgeAlgorithm::PrewittCompass: {
                    double best = 0;
                    for (const auto& k : compass) {
                        double sum = 0;
                        for (int j = 0; j < 9; ++j)
                            sum += k[j] * p(j % 3 - 1, j / 3 - 1);
                        best = std::max(best, sum);
                    }
                    v = best / 5;
                    break;
                }
                case EdgeAlgorithm::Gradient: v = std::hypot(p(1, 0) - p(-1, 0), p(0, 1) - p(0, -1)) / 2; break;
                case EdgeAlgorithm::Roberts: v = std::abs(p(0, 0) - p(1, 1)) + std::abs(p(1, 0) - p(0, 1)); break;
                case EdgeAlgorithm::Differential: v = std::abs(p(1, 0) - p(0, 0)) + std::abs(p(0, 1) - p(0, 0)); break;
                case EdgeAlgorithm::Laplace:
                    v = std::abs(8 * p(0, 0) - p(-1, -1) - p(0, -1) - p(1, -1) - p(-1, 0) - p(1, 0) - p(-1, 1) - p(0, 1) - p(1, 1)) / 8;
                    break;
                }
                out[c] = uint8_t(std::clamp(std::lround(v * amount), 0L, 255L));
            }
            px[size_t(y) * width + x] = {out[0], out[1], out[2], src[size_t(y) * width + x].a};
        }
}

void ImageGradient(std::vector<Rgba>& px, int width, int height, GradientOutput output)
{
    if (width <= 0 || height <= 0)
        return;
    // Brightness (luminance) per pixel, edges repeated.
    std::vector<double> l(px.size());
    for (size_t i = 0; i < px.size(); ++i)
        l[i] = (0.299 * px[i].r + 0.587 * px[i].g + 0.114 * px[i].b) / 255;
    auto at = [&](int x, int y) { return l[size_t(std::clamp(y, 0, height - 1)) * width + size_t(std::clamp(x, 0, width - 1))]; };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const double gx = (at(x + 1, y) - at(x - 1, y)) / 2, gy = (at(x, y + 1) - at(x, y - 1)) / 2;
            const double magnitude = std::min(1.0, std::hypot(gx, gy) * 2);
            double direction = std::atan2(gy, gx) / (2 * 3.14159265358979);
            if (direction < 0)
                direction += 1;
            Rgba& p = px[size_t(y) * width + x];
            auto level = [](double v) { return uint8_t(std::clamp(std::lround(v * 255), 0L, 255L)); };
            if (output == GradientOutput::Magnitude) {
                const uint8_t v = level(magnitude);
                p = {v, v, v, p.a};
            } else if (output == GradientOutput::Direction) {
                const uint8_t v = level(magnitude > 0 ? direction : 0);
                p = {v, v, v, p.a};
            } else {
                // Hue from the direction, brightness from the magnitude.
                const double h = direction * 6;
                const double f = h - std::floor(h);
                double r = 0, g = 0, b = 0;
                switch (int(h) % 6) {
                case 0: r = 1, g = f; break;
                case 1: r = 1 - f, g = 1; break;
                case 2: g = 1, b = f; break;
                case 3: g = 1 - f, b = 1; break;
                case 4: r = f, b = 1; break;
                default: r = 1, b = 1 - f; break;
                }
                p = {level(r * magnitude), level(g * magnitude), level(b * magnitude), p.a};
            }
        }
}

namespace {

// A random number in 0..1 from a pixel position, a seed and a draw number (the same inputs give the same number).
double Hash01(unsigned x, unsigned y, unsigned seed, unsigned n)
{
    uint64_t h = (uint64_t(x) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(y) * 0xC2B2AE3D27D4EB4Full) ^ (uint64_t(seed) * 0x165667B19E3779F9ull) ^
        (uint64_t(n) * 0xD6E8FEB86659FD93ull);
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ull;
    h ^= h >> 33;
    return double(h >> 11) / double(1ull << 53);
}

// sRGB to CIE Lab (D65) and back.
void RgbToLab(double r, double g, double b, double& L, double& A, double& B)
{
    auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    r = lin(r), g = lin(g), b = lin(b);
    const double x = (0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.95047, y = 0.2126 * r + 0.7152 * g + 0.0722 * b,
                 z = (0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.08883;
    auto f = [](double t) { return t > 216.0 / 24389 ? std::cbrt(t) : (24389.0 / 27 * t + 16) / 116; };
    const double fx = f(x), fy = f(y), fz = f(z);
    L = 116 * fy - 16;
    A = 500 * (fx - fy);
    B = 200 * (fy - fz);
}

void LabToRgb(double L, double A, double B, double& r, double& g, double& b)
{
    const double fy = (L + 16) / 116, fx = fy + A / 500, fz = fy - B / 200;
    auto inv = [](double t) { return t * t * t > 216.0 / 24389 ? t * t * t : (116 * t - 16) * 27 / 24389; };
    const double x = inv(fx) * 0.95047, y = inv(fy), z = inv(fz) * 1.08883;
    auto gam = [](double v) {
        v = std::clamp(v, 0.0, 1.0);
        return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055;
    };
    r = gam(3.2406 * x - 1.5372 * y - 0.4986 * z);
    g = gam(-0.9689 * x + 1.8758 * y + 0.0415 * z);
    b = gam(0.0557 * x - 0.2040 * y + 1.0570 * z);
}

} // namespace

void CieLchNoise(std::vector<Rgba>& px, int width, int height, int dulling, double lightness, double chroma, double hue, unsigned seed)
{
    dulling = std::clamp(dulling, 1, 8);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            Rgba& p = px[size_t(y) * width + x];
            double L, A, B;
            RgbToLab(p.r / 255.0, p.g / 255.0, p.b / 255.0, L, A, B);
            double C = std::hypot(A, B), H = std::atan2(B, A) * 180 / 3.14159265358979;
            unsigned n = 0;
            // A random change up to 'distance', smaller the more draws dulling takes, either way.
            auto change = [&](double distance) {
                double r = Hash01(unsigned(x), unsigned(y), seed, n++);
                for (int i = 1; i < dulling; ++i)
                    r = std::min(r, Hash01(unsigned(x), unsigned(y), seed, n++));
                return (Hash01(unsigned(x), unsigned(y), seed, n++) < 0.5 ? -1 : 1) * distance * r;
            };
            if (lightness > 0)
                L = std::clamp(L + change(lightness), 0.0, 100.0);
            if (chroma > 0)
                C = std::clamp(C + change(chroma), 0.0, 100.0);
            if (hue > 0 && C > 0)
                H += change(hue); // wraps round the circle
            const double a = C * std::cos(H * 3.14159265358979 / 180), b = C * std::sin(H * 3.14159265358979 / 180);
            double r, g, bl;
            LabToRgb(L, a, b, r, g, bl);
            p = {uint8_t(std::lround(r * 255)), uint8_t(std::lround(g * 255)), uint8_t(std::lround(bl * 255)), p.a};
        }
}

IRect FilterLayer(Document& doc, const std::vector<Rgba>& original, const AreaFn& fn)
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
            const Rgba o = original[i], n = result[i];
            // The Background layer stays opaque.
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

constexpr int kCanvasTile = 120;

// The canvas: a tile of 120 x 120 relief shades (about -1..1, averaging 0) of a plain weave, threads 6 pixels apart
// going over and under each other, uneven in thickness and along the fibres. Lit from the top right.
const std::vector<float>& CanvasTile()
{
    static const std::vector<float> tile = [] {
        constexpr int n = kCanvasTile, pitch = 6; // 20 threads each way: the weave wraps round seamlessly
        auto hash = [](uint32_t v) {
            v ^= v >> 16;
            v *= 0x7feb352dU;
            v ^= v >> 15;
            v *= 0x846ca68bU;
            v ^= v >> 16;
            return float(v & 0xffff) / 65535.f;
        };
        // Heights: in each cell the thread on top (horizontal and vertical by turns), rounded across its width and
        // flat along it, dipping only at the ends where it goes under; threads differ in thickness, fibres in height.
        std::vector<float> height(size_t(n) * n);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const int cx = x / pitch, cy = y / pitch;
                const float u = float(x % pitch) + 0.5f, v = float(y % pitch) + 0.5f;
                const bool horizontal = ((cx + cy) & 1) == 0;
                const float across = std::sin(std::numbers::pi_v<float> * (horizontal ? v : u) / pitch);
                const float along = horizontal ? u : v;
                const float end = std::clamp(std::min(along, float(pitch) - along) / 1.6f, 0.f, 1.f);
                const float thread = 0.8f + 0.4f * hash(uint32_t(horizontal ? cy * 131 + 7 : cx * 977 + 3 + n));
                const float fibre = 0.85f + 0.3f * hash(uint32_t(y * n + x) * 2654435761U);
                height[size_t(y) * n + x] = std::pow(across, 0.6f) * std::sqrt(end) * thread * fibre;
            }
        // The slope towards the top-right light, wrapping round so the tile repeats seamlessly.
        std::vector<float> shade(size_t(n) * n);
        auto at = [&](int x, int y) { return height[size_t((y + n) % n) * n + (x + n) % n]; };
        double sum = 0;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float s = at(x + 1, y - 1) - at(x - 1, y + 1);
                shade[size_t(y) * n + x] = s;
                sum += s;
            }
        const float mean = float(sum / shade.size());
        float peak = 0;
        for (float& s : shade) {
            s -= mean;
            peak = std::max(peak, std::abs(s));
        }
        for (float& s : shade)
            s /= std::max(peak, 1e-6f);
        return shade;
    }();
    return tile;
}

} // namespace

void ApplyCanvas(std::vector<Rgba>& px, int w, int h, int direction, int depth)
{
    const std::vector<float>& tile = CanvasTile();
    constexpr int n = kCanvasTile;
    // About 24 levels at depth 4 (GIMP's default), stronger as it deepens.
    const float amount = float(std::clamp(depth, 1, 50)) * 0.25f * 24.f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // The tile turned for the light's corner.
            const int tx = x % n, ty = y % n;
            const int sx = direction == 1 || direction == 2 ? n - 1 - tx : tx;
            const int sy = direction == 2 || direction == 3 ? n - 1 - ty : ty;
            const float d = tile[size_t(sy) * n + sx] * amount;
            Rgba& p = px[size_t(y) * w + x];
            auto ch = [&](uint8_t c) { return uint8_t(std::clamp(std::lround(float(c) + d), 0L, 255L)); };
            p = {ch(p.r), ch(p.g), ch(p.b), p.a};
        }
}

namespace {

// A separable Gaussian over a float map (edges repeated).
void BlurFloat(std::vector<float>& map, int w, int h, double sigma)
{
    if (sigma <= 0)
        return;
    const int r = std::max(1, int(std::ceil(sigma * 3)));
    std::vector<float> k(size_t(2 * r + 1));
    float sum = 0;
    for (int i = -r; i <= r; ++i)
        sum += k[size_t(i + r)] = float(std::exp(-i * i / (2 * sigma * sigma)));
    for (float& v : k)
        v /= sum;
    std::vector<float> tmp(map.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float acc = 0;
            for (int i = -r; i <= r; ++i)
                acc += k[size_t(i + r)] * map[size_t(y) * w + std::clamp(x + i, 0, w - 1)];
            tmp[size_t(y) * w + x] = acc;
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float acc = 0;
            for (int i = -r; i <= r; ++i)
                acc += k[size_t(i + r)] * tmp[size_t(std::clamp(y + i, 0, h - 1)) * w + x];
            map[size_t(y) * w + x] = acc;
        }
}

} // namespace

void Oilify(std::vector<Rgba>& px, int w, int h, int radius, int exponent, int intensities, bool intensityMode)
{
    if (w <= 0 || h <= 0)
        return;
    const int r = std::clamp(radius, 1, 25), bins = std::clamp(intensities, 8, 256);
    // The circle's half-width on each row of it.
    std::vector<int> half(size_t(2 * r + 1));
    for (int dy = -r; dy <= r; ++dy)
        half[size_t(dy + r)] = int(std::floor(std::sqrt(double(r * r - dy * dy))));
    // A bin's weight: its count to the exponent (the fullest bin's share cancels out in the average).
    const int most = (2 * r + 1) * (2 * r + 1);
    std::vector<double> weight(size_t(most) + 1);
    for (int c = 0; c <= most; ++c)
        weight[size_t(c)] = std::pow(double(c), std::clamp(exponent, 1, 20));
    const std::vector<Rgba> src = px;
    auto bin = [&](int v) { return v * (bins - 1) / 255; };
    auto intensity = [](const Rgba& p) { return (p.r * 77 + p.g * 150 + p.b * 29) >> 8; };
    // Rows in bands, one band a thread; along each row the circle slides, its edges coming in and going out.
    auto rows = [&](int y0, int y1) {
        std::vector<int> count(size_t(bins) * 4);
        std::vector<double> sum(size_t(bins) * 4);
        for (int y = y0; y < y1; ++y) {
            std::fill(count.begin(), count.end(), 0);
            std::fill(sum.begin(), sum.end(), 0.0);
            auto take = [&](int x, int yy, int sign) {
                if (x < 0 || x >= w || yy < 0 || yy >= h)
                    return;
                const Rgba& p = src[size_t(yy) * w + x];
                if (intensityMode) {
                    const size_t b = size_t(bin(intensity(p)));
                    count[b] += sign;
                    sum[b * 4] += sign * p.r;
                    sum[b * 4 + 1] += sign * p.g;
                    sum[b * 4 + 2] += sign * p.b;
                    sum[b * 4 + 3] += sign * p.a;
                } else {
                    const uint8_t v[4] = {p.r, p.g, p.b, p.a};
                    for (int c = 0; c < 4; ++c)
                        count[size_t(bin(v[c])) * 4 + c] += sign;
                }
            };
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -half[size_t(dy + r)]; dx <= half[size_t(dy + r)]; ++dx)
                    take(dx, y + dy, 1);
            for (int x = 0; x < w; ++x) {
                if (x > 0)
                    for (int dy = -r; dy <= r; ++dy) {
                        const int hw = half[size_t(dy + r)];
                        take(x - 1 - hw, y + dy, -1);
                        take(x + hw, y + dy, 1);
                    }
                Rgba& out = px[size_t(y) * w + x];
                if (intensityMode) {
                    double total = 0, acc[4] = {};
                    for (int b = 0; b < bins; ++b) {
                        const int c = count[size_t(b)];
                        if (c <= 0)
                            continue;
                        const double wgt = weight[size_t(c)];
                        total += wgt;
                        for (int k = 0; k < 4; ++k)
                            acc[k] += wgt * sum[size_t(b) * 4 + k] / c;
                    }
                    if (total > 0)
                        out = {uint8_t(std::lround(acc[0] / total)), uint8_t(std::lround(acc[1] / total)), uint8_t(std::lround(acc[2] / total)),
                            uint8_t(std::lround(acc[3] / total))};
                } else {
                    uint8_t v[4];
                    for (int k = 0; k < 4; ++k) {
                        double total = 0, acc = 0;
                        for (int b = 0; b < bins; ++b)
                            if (const int c = count[size_t(b) * 4 + k]; c > 0) {
                                const double wgt = weight[size_t(c)];
                                total += wgt;
                                acc += wgt * (b * 255.0 / (bins - 1));
                            }
                        v[k] = uint8_t(std::clamp(std::lround(total > 0 ? acc / total : 0), 0L, 255L));
                    }
                    out = {v[0], v[1], v[2], v[3]};
                }
            }
        }
    };
    const int threads = std::clamp(int(std::thread::hardware_concurrency()), 1, std::max(1, h / 16));
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back(rows, h * t / threads, h * (t + 1) / threads);
    for (std::thread& t : pool)
        t.join();
}

void GlassTile(std::vector<Rgba>& px, int w, int h, int tileWidth, int tileHeight)
{
    if (w <= 0 || h <= 0)
        return;
    const int tw = std::clamp(tileWidth, 1, 500), th = std::clamp(tileHeight, 1, 500);
    const std::vector<Rgba> src = px;
    for (int y = 0; y < h; ++y) {
        // The block's centre row, and the row twice as far from it (inside the picture).
        const int cy = y - y % th + th / 2;
        const int sy = std::clamp(cy + 2 * (y - cy), 0, h - 1);
        for (int x = 0; x < w; ++x) {
            const int cx = x - x % tw + tw / 2;
            const int sx = std::clamp(cx + 2 * (x - cx), 0, w - 1);
            px[size_t(y) * w + x] = src[size_t(sy) * w + sx];
        }
    }
}

void Waterpixels(std::vector<Rgba>& px, int w, int h, int size, double smoothness, int regularization, bool randomColors)
{
    if (w <= 0 || h <= 0)
        return;
    const int cell = std::clamp(size, 8, 1000);
    // The picture blurred, then its colour gradient (Sobel, over red, green and blue).
    std::vector<float> ch[3];
    for (int c = 0; c < 3; ++c) {
        ch[c].resize(size_t(w) * h);
        for (size_t i = 0; i < px.size(); ++i)
            ch[c][i] = float(c == 0 ? px[i].r : c == 1 ? px[i].g : px[i].b);
        BlurFloat(ch[c], w, h, std::clamp(smoothness, 0.0, 1000.0));
    }
    std::vector<float> grad(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double sum = 0;
            for (int c = 0; c < 3; ++c) {
                auto at = [&](int xx, int yy) { return ch[c][size_t(std::clamp(yy, 0, h - 1)) * w + std::clamp(xx, 0, w - 1)]; };
                const double gx = at(x + 1, y - 1) + 2 * at(x + 1, y) + at(x + 1, y + 1) - at(x - 1, y - 1) - 2 * at(x - 1, y) - at(x - 1, y + 1);
                const double gy = at(x - 1, y + 1) + 2 * at(x, y + 1) + at(x + 1, y + 1) - at(x - 1, y - 1) - 2 * at(x, y - 1) - at(x + 1, y - 1);
                sum += gx * gx + gy * gy;
            }
            grad[size_t(y) * w + x] = float(std::sqrt(sum) / 8);
        }
    // Pulled towards the grid: the distance to the cell's centre, relative to half a cell.
    if (regularization > 0)
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double dx = (x % cell) + 0.5 - cell / 2.0, dy = (y % cell) + 0.5 - cell / 2.0;
                grad[size_t(y) * w + x] += float(std::clamp(regularization, 0, 50) * std::sqrt(dx * dx + dy * dy) / (cell / 2.0));
            }
    // Seeds: in the middle third of every cell, its weakest edge.
    std::vector<int> label(size_t(w) * h, -1);
    // Queued by edge strength, then first come first served (so flat ground floods evenly from every seed).
    struct Item {
        float strength;
        uint64_t order;
        int pixel;
        bool operator>(const Item& o) const { return strength != o.strength ? strength > o.strength : order > o.order; }
    };
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
    uint64_t order = 0;
    int regions = 0;
    for (int cy = 0; cy < h; cy += cell)
        for (int cx = 0; cx < w; cx += cell) {
            const int x0 = cx + cell / 3, x1 = std::min(w, cx + cell - cell / 3), y0 = cy + cell / 3, y1 = std::min(h, cy + cell - cell / 3);
            int seed = -1;
            for (int y = std::min(y0, h - 1); y < std::max(y1, std::min(y0, h - 1) + 1); ++y)
                for (int x = std::min(x0, w - 1); x < std::max(x1, std::min(x0, w - 1) + 1); ++x)
                    if (seed < 0 || grad[size_t(y) * w + x] < grad[size_t(seed)])
                        seed = y * w + x;
            if (seed >= 0 && label[size_t(seed)] < 0) {
                label[size_t(seed)] = regions++;
                queue.push({grad[size_t(seed)], order++, seed});
            }
        }
    // The flood: the lowest edge next, each pixel joining the region that reached it.
    while (!queue.empty()) {
        const int i = queue.top().pixel;
        queue.pop();
        const int x = i % w, y = i / w;
        const int n[4] = {x > 0 ? i - 1 : -1, x + 1 < w ? i + 1 : -1, y > 0 ? i - w : -1, y + 1 < h ? i + w : -1};
        for (int j : n)
            if (j >= 0 && label[size_t(j)] < 0) {
                label[size_t(j)] = label[size_t(i)];
                queue.push({std::max(grad[size_t(j)], grad[size_t(i)]), order++, j});
            }
    }
    // Each region's colour: the average of its pixels, or a random one (the same each time).
    std::vector<std::array<double, 4>> mean(size_t(std::max(regions, 1)), std::array<double, 4>{});
    for (size_t i = 0; i < px.size(); ++i) {
        auto& m = mean[size_t(std::max(label[i], 0))];
        m[0] += px[i].r, m[1] += px[i].g, m[2] += px[i].b, m[3] += 1;
    }
    for (size_t i = 0; i < px.size(); ++i) {
        const int k = std::max(label[i], 0);
        if (randomColors) {
            uint32_t v = uint32_t(k) * 2654435761U + 12345;
            v ^= v >> 15;
            v *= 0x2c1b3c6dU;
            v ^= v >> 12;
            px[i] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), px[i].a};
        } else {
            const auto& m = mean[size_t(k)];
            px[i] = {uint8_t(std::lround(m[0] / m[3])), uint8_t(std::lround(m[1] / m[3])), uint8_t(std::lround(m[2] / m[3])), px[i].a};
        }
    }
}

void Softglow(std::vector<Rgba>& px, int w, int h, double radius, double brightness, double sharpness)
{
    if (w <= 0 || h <= 0)
        return;
    // The glow: lightness through an S curve about the middle grey, steeper the sharper, then dimmed.
    const double steep = 20 * std::clamp(sharpness, 0.0, 1.0), bright = std::clamp(brightness, 0.0, 1.0);
    std::vector<float> glow(size_t(w) * h);
    for (size_t i = 0; i < glow.size(); ++i) {
        const double l = (0.299 * px[i].r + 0.587 * px[i].g + 0.114 * px[i].b) / 255.0;
        glow[i] = float(std::clamp(bright / (1 + std::exp(-steep * (l - 0.5))), 0.0, 1.0));
    }
    // Spread over the radius (as GIMP: reaching where the Gaussian falls to 1/255).
    BlurFloat(glow, w, h, std::clamp(radius, 1.0, 50.0) / std::sqrt(2 * std::log(255.0)));
    // Screened over the picture: it can only brighten.
    for (size_t i = 0; i < glow.size(); ++i) {
        const double g = glow[i];
        Rgba& p = px[i];
        auto screen = [&](uint8_t c) { return uint8_t(std::lround(255 - (255 - c) * (1 - g))); };
        p = {screen(p.r), screen(p.g), screen(p.b), p.a};
    }
}

void Slic(std::vector<Rgba>& px, int w, int h, int size, int compactness, int iterations)
{
    if (w <= 0 || h <= 0)
        return;
    const int step = std::clamp(size, 2, 1000);
    // CIE Lab of every pixel (sRGB, D65).
    auto lin = [](double c) {
        c /= 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    auto f = [](double t) { return t > 216.0 / 24389 ? std::cbrt(t) : (24389.0 / 27 * t + 16) / 116; };
    std::vector<std::array<float, 3>> lab(size_t(w) * h);
    for (size_t i = 0; i < lab.size(); ++i) {
        const double r = lin(px[i].r), g = lin(px[i].g), b = lin(px[i].b);
        const double fx = f((0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.95047), fy = f(0.2126 * r + 0.7152 * g + 0.0722 * b),
                     fz = f((0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.08883);
        lab[i] = {float(116 * fy - 16), float(500 * (fx - fy)), float(200 * (fy - fz))};
    }
    // Region centres on a grid, each a place and a colour.
    struct Centre {
        double x, y, l, a, b;
    };
    std::vector<Centre> centres;
    for (int y = step / 2; y < h; y += step)
        for (int x = step / 2; x < w; x += step) {
            const auto& c = lab[size_t(y) * w + x];
            centres.push_back({double(x), double(y), c[0], c[1], c[2]});
        }
    if (centres.empty())
        centres.push_back({w / 2.0, h / 2.0, 50, 0, 0});
    // Distance: colour, plus place weighed by the compactness over the region size.
    const double weight = double(std::clamp(compactness, 1, 40)) * std::clamp(compactness, 1, 40) / (double(step) * step);
    std::vector<int> label(size_t(w) * h, 0);
    std::vector<double> best(size_t(w) * h);
    for (int it = 0; it < std::clamp(iterations, 1, 30); ++it) {
        std::fill(best.begin(), best.end(), 1e300);
        for (size_t k = 0; k < centres.size(); ++k) {
            const Centre& c = centres[k];
            const int x0 = std::max(0, int(c.x) - step), x1 = std::min(w, int(c.x) + step + 1);
            const int y0 = std::max(0, int(c.y) - step), y1 = std::min(h, int(c.y) + step + 1);
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const size_t i = size_t(y) * w + x;
                    const double dl = lab[i][0] - c.l, da = lab[i][1] - c.a, db = lab[i][2] - c.b;
                    const double dx = x - c.x, dy = y - c.y;
                    const double d = dl * dl + da * da + db * db + (dx * dx + dy * dy) * weight;
                    if (d < best[i]) {
                        best[i] = d;
                        label[i] = int(k);
                    }
                }
        }
        // Each centre moves to the middle of its pixels, its colour their mean.
        std::vector<std::array<double, 6>> acc(centres.size(), std::array<double, 6>{});
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                auto& a = acc[size_t(label[i])];
                a[0] += x, a[1] += y, a[2] += lab[i][0], a[3] += lab[i][1], a[4] += lab[i][2], a[5] += 1;
            }
        for (size_t k = 0; k < centres.size(); ++k)
            if (const auto& a = acc[k]; a[5] > 0)
                centres[k] = {a[0] / a[5], a[1] / a[5], a[2] / a[5], a[3] / a[5], a[4] / a[5]};
    }
    // Every region in its average colour (transparency stays).
    std::vector<std::array<double, 4>> mean(centres.size(), std::array<double, 4>{});
    for (size_t i = 0; i < px.size(); ++i) {
        auto& m = mean[size_t(label[i])];
        m[0] += px[i].r, m[1] += px[i].g, m[2] += px[i].b, m[3] += 1;
    }
    for (size_t i = 0; i < px.size(); ++i) {
        const auto& m = mean[size_t(label[i])];
        px[i] = {uint8_t(std::lround(m[0] / m[3])), uint8_t(std::lround(m[1] / m[3])), uint8_t(std::lround(m[2] / m[3])), px[i].a};
    }
}

void Photocopy(std::vector<Rgba>& px, int w, int h, double maskRadius, double sharpness, double percentBlack, double percentWhite)
{
    if (w <= 0 || h <= 0)
        return;
    // Radii as GIMP's: one more than given, reaching where the Gaussian falls to 1/255.
    const double toSigma = 1.0 / std::sqrt(2 * std::log(255.0));
    const double nearRadius = std::max(1.0, 10 * (1 - std::clamp(sharpness, 0.0, 1.0))) + 1;
    const double wideRadius = std::max(0.0, maskRadius) + 1;
    std::vector<float> y(size_t(w) * h);
    for (size_t i = 0; i < y.size(); ++i)
        y[i] = (0.299f * px[i].r + 0.587f * px[i].g + 0.114f * px[i].b) / 255.f;
    std::vector<float> near = y, wide = y;
    BlurFloat(near, w, h, nearRadius * toSigma);
    BlurFloat(wide, w, h, wideRadius * toSigma);
    constexpr double threshold = 0.75;
    auto ratio = [&](size_t i) { return wide[i] != 0 ? double(near[i]) / wide[i] : 1.0; };
    // Where the ramps end: below the threshold, so 'percentBlack' of those pixels turn black; above it, so all but
    // 'percentWhite' of those stay short of white.
    auto ramp = [&](double pct, bool under) {
        int hist[100] = {};
        long count = 0;
        for (size_t i = 0; i < y.size(); ++i) {
            const double d = ratio(i);
            if (under && d >= 0 && d < threshold) {
                ++hist[std::min(99, int(d * 100))];
                ++count;
            } else if (!under && d >= threshold && d < 2) {
                ++hist[std::min(99, int((d - threshold) * 100))];
                ++count;
            }
        }
        if (pct == 0 || count == 0)
            return under ? 1.0 : 0.0;
        long sum = 0;
        for (int i = 0; i < 100; ++i) {
            sum += hist[i];
            if (double(sum) / double(count) > pct)
                return under ? threshold - i / 100.0 : i / 100.0;
        }
        return 0.0;
    };
    const double down = ramp(std::clamp(percentBlack, 0.0, 1.0), true), up = ramp(1 - std::clamp(percentWhite, 0.0, 1.0), false);
    for (size_t i = 0; i < y.size(); ++i) {
        const double d = ratio(i);
        double mult;
        if (d < threshold)
            mult = down == 0 ? 0 : (down - std::min(down, threshold - d)) / down;
        else
            mult = up == 0 ? 1 : std::min(up, d - threshold) / up;
        const uint8_t v = uint8_t(std::lround(std::clamp(mult, 0.0, 1.0) * 255));
        px[i] = {v, v, v, px[i].a};
    }
}

void Cartoon(std::vector<Rgba>& px, int w, int h, double maskRadius, double percentBlack)
{
    if (w <= 0 || h <= 0)
        return;
    // Lightness (Y', 0..1), blurred a little and over the mask radius. A radius reaches where the Gaussian falls
    // to 1/255: its standard deviation is the radius over sqrt(2 ln 255), as GIMP takes it.
    const double toSigma = 1.0 / std::sqrt(2 * std::log(255.0));
    std::vector<float> y(size_t(w) * h);
    for (size_t i = 0; i < y.size(); ++i)
        y[i] = (0.299f * px[i].r + 0.587f * px[i].g + 0.114f * px[i].b) / 255.f;
    std::vector<float> near = y, wide = y;
    BlurFloat(near, w, h, 1.0 * toSigma);
    BlurFloat(wide, w, h, std::max(0.0, maskRadius) * toSigma);
    // How dark to go: of the pixels darker than around them, the darkest 'percentBlack' turn black.
    auto ratio = [&](size_t i) { return wide[i] != 0 ? near[i] / wide[i] : 1.f; };
    double ramp = 1.0;
    if (percentBlack > 0) {
        int hist[100] = {};
        long count = 0;
        for (size_t i = 0; i < y.size(); ++i)
            if (const float d = ratio(i); d >= 0 && d < 1) {
                ++hist[std::min(99, int(d * 100))];
                ++count;
            }
        if (count > 0) {
            ramp = 0;
            long sum = 0;
            for (int i = 0; i < 100; ++i) {
                sum += hist[i];
                if (double(sum) / double(count) > percentBlack) {
                    ramp = 1.0 - i / 100.0;
                    break;
                }
            }
        }
    }
    for (size_t i = 0; i < y.size(); ++i) {
        const float d = ratio(i);
        double mult = 1;
        if (d < 1)
            mult = ramp == 0 ? 0 : (ramp - std::min(ramp, 1.0 - d)) / ramp;
        const double lightness = std::clamp(near[i] * mult, 0.0, 1.0);
        // Same colour, new lightness: R, G and B move together.
        const double shift = (lightness - y[i]) * 255;
        Rgba& p = px[i];
        auto ch = [&](uint8_t c) { return uint8_t(std::clamp(std::lround(c + shift), 0L, 255L)); };
        p = {ch(p.r), ch(p.g), ch(p.b), p.a};
    }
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
    GaussianBlur(tmp, w, h, sigma, sigma, GaussFilter::Auto, Abyss::Clamp, false);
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
        GaussianBlur(moved, w, h, s.blur / 3, s.blur / 3, GaussFilter::Auto, Abyss::None, false);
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
        GaussianBlur(shadow, w, h, s.blur / 2, s.blur / 2, GaussFilter::Auto, Abyss::None, false);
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
