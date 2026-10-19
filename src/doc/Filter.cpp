#include "doc/Filter.hpp"

#include <algorithm>
#include <array>
#include <cmath>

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

void GaussianBlur(std::vector<Rgba>& px, int width, int height, double sizeX, double sizeY, GaussFilter filter, Abyss abyss)
{
    if (width <= 0 || height <= 0 || (sizeX <= 0 && sizeY <= 0))
        return;
    // Premultiplied linear light.
    const auto& lin = LinearTable();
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
        px[i] = {ToSrgb(p.r / p.a), ToSrgb(p.g / p.a), ToSrgb(p.b / p.a), uint8_t(std::clamp(std::lround(p.a * 255), 0L, 255L))};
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

} // namespace pictur::doc
