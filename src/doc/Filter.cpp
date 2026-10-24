#include "doc/Filter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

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
