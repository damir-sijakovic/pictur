#include "doc/BevelAdvanced.hpp"

#include "doc/EffectKit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace pictur::doc {

using namespace kit;

namespace {

// One dimension of the squared distance transform (the lower envelope of parabolas), also giving the position each
// value came from.
void Edt1D(const float* f, int n, float* d, int* from, std::vector<int>& v, std::vector<float>& z)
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

// Distance from each pixel to the nearest pixel where 'feature' is set, and that pixel's index.
void DistanceTransform(const std::vector<uint8_t>& feature, int w, int h, std::vector<float>& dist, std::vector<int>& nearest)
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

// Smooth value noise and cells for the surfaces.
float ValueNoise(float x, float y, uint32_t seed)
{
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = int(fx), iy = int(fy);
    const float u = x - fx, v = y - fy, su = u * u * (3 - 2 * u), sv = v * v * (3 - 2 * v);
    const float a = Random(ix, iy, seed), b = Random(ix + 1, iy, seed), c = Random(ix, iy + 1, seed), d = Random(ix + 1, iy + 1, seed);
    return (a + (b - a) * su) + ((c + (d - c) * su) - (a + (b - a) * su)) * sv;
}

float Cells(float x, float y, uint32_t seed) // distance to the nearest random point, one per unit cell (Worley)
{
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    float best = 9;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const int cx = ix + dx, cy = iy + dy;
            const float px = float(cx) + Random(cx, cy, seed), py = float(cy) + Random(cx, cy, seed + 77);
            best = std::min(best, std::hypot(x - px, y - py));
        }
    return best;
}

} // namespace

const char* BevelProfileName(int index)
{
    static const char* const kNames[kBevelProfiles] = {"Rounded", "Flat", "Concave", "Chamfer Carve", "Round Carve", "Ridge",
        "Groove", "Sharp Ridge", "Sharp Groove", "Double Round", "Slope"};
    return kNames[std::clamp(index, 0, kBevelProfiles - 1)];
}

std::vector<ProfilePoint> BevelProfile(int index)
{
    switch (std::clamp(index, 0, kBevelProfiles - 1)) {
    case 1: return {{0, 1, true}, {1, 0, true}};
    case 2: return {{0, 1}, {0.3f, 0.55f}, {0.6f, 0.22f}, {1, 0}};
    case 3: return {{0, 0, true}, {1, 1, true}};
    case 4: return {{0, 0}, {0.4f, 0.08f}, {0.7f, 0.28f}, {1, 1}};
    case 5: return {{0, 0}, {0.5f, 1}, {1, 0}};
    case 6: return {{0, 1}, {0.5f, 0}, {1, 1}};
    case 7: return {{0, 0, true}, {0.5f, 1, true}, {1, 0, true}};
    case 8: return {{0, 1, true}, {0.5f, 0, true}, {1, 1, true}};
    case 9: return {{0, 0.6f}, {0.25f, 1}, {0.5f, 0.6f}, {0.75f, 1}, {1, 0}};
    case 10: return {{0, 1}, {0.3f, 0.92f}, {0.5f, 0.5f}, {0.7f, 0.08f}, {1, 0}};
    default: return {{0, 1}, {0.4f, 0.93f}, {0.7f, 0.74f}, {0.9f, 0.42f}, {1, 0}};
    }
}

float EvaluateProfile(const std::vector<ProfilePoint>& profile, float x)
{
    if (profile.empty())
        return 0;
    if (profile.size() == 1 || x <= profile.front().x)
        return std::clamp(profile.front().y, 0.f, 1.f);
    if (x >= profile.back().x)
        return std::clamp(profile.back().y, 0.f, 1.f);
    size_t i = 0;
    while (i + 2 < profile.size() && x > profile[i + 1].x)
        ++i;
    const ProfilePoint &p1 = profile[i], &p2 = profile[i + 1];
    const float span = std::max(1e-5f, p2.x - p1.x), t = (x - p1.x) / span;
    if (p1.sharp && p2.sharp)
        return std::clamp(p1.y + (p2.y - p1.y) * t, 0.f, 1.f);
    // Catmull-Rom between the two points (slopes from the neighbours; a sharp point has a straight one).
    auto slope = [&](size_t k) {
        if (profile[k].sharp)
            return k + 1 < profile.size() && k == i ? (p2.y - p1.y) / span : (p2.y - p1.y) / span;
        const ProfilePoint& a = profile[k == 0 ? 0 : k - 1];
        const ProfilePoint& b = profile[std::min(k + 1, profile.size() - 1)];
        return (b.y - a.y) / std::max(1e-5f, b.x - a.x);
    };
    const float m1 = slope(i) * span, m2 = slope(i + 1) * span;
    const float t2 = t * t, t3 = t2 * t;
    const float y = (2 * t3 - 3 * t2 + 1) * p1.y + (t3 - 2 * t2 + t) * m1 + (-2 * t3 + 3 * t2) * p2.y + (t3 - t2) * m2;
    return std::clamp(y, 0.f, 1.f);
}

void BevelAdvanced(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const BevelAdvancedSettings& s)
{
    const int w = width, h = height;
    if (w < 1 || h < 1 || shape.size() != px.size())
        return;
    const std::vector<Rgba> src = px;

    // The shape, its corners rounded (blurred, then cut at half).
    Plane m(px.size());
    for (size_t i = 0; i < m.size(); ++i)
        m[i] = shape[i] / 255.f;
    Blur(m, w, h, float(std::clamp(s.roundCorners, 0, 100)) * 0.15f);

    // Distances to the edge, inside (the image's border counts as outside) and outside the shape. A padded canvas
    // makes the border an edge.
    const int pw = w + 2, ph = h + 2;
    std::vector<uint8_t> outsideFeature(size_t(pw) * ph, 1), insideFeature(size_t(pw) * ph, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool in = m[size_t(y) * w + x] >= 0.5f;
            outsideFeature[size_t(y + 1) * pw + x + 1] = in ? 0 : 1;
            insideFeature[size_t(y + 1) * pw + x + 1] = in ? 1 : 0;
        }
    std::vector<float> dIn, dOut;
    std::vector<int> nearIn, nearOut;
    DistanceTransform(outsideFeature, pw, ph, dIn, nearIn);
    DistanceTransform(insideFeature, pw, ph, dOut, nearOut);
    auto at = [&](const std::vector<float>& d, int x, int y) { return d[size_t(y + 1) * pw + x + 1]; };

    // Height from the profile: x runs from the bevel's inner end (0) to its outer edge (1).
    const float bw = float(std::max(1, s.width));
    const float lift = float(std::clamp(s.height, 0, 100)) / 100 * bw * 0.6f;
    std::vector<float> lut(257);
    for (int i = 0; i <= 256; ++i)
        lut[size_t(i)] = EvaluateProfile(s.profile, float(i) / 256);
    auto profile = [&](float x) { return lut[size_t(std::clamp(int(std::lround(x * 256)), 0, 256))]; };
    Plane relief(px.size());
    std::vector<uint8_t> drawn(px.size(), 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            const bool in = m[i] >= 0.5f;
            float u;
            if (!s.outside) {
                // Inside: the outer edge at the shape's edge, the inner end 'width' in.
                u = in ? 1 - std::clamp((at(dIn, x, y) - 0.5f) / bw, 0.f, 1.f) : 1.f;
                drawn[i] = in || shape[i] > 0;
            } else {
                // Outside: the inner end at the shape's edge, the outer edge 'width' out.
                u = in ? 0.f : std::clamp((at(dOut, x, y) - 0.5f) / bw, 0.f, 1.f);
                drawn[i] = in || shape[i] > 0 || at(dOut, x, y) <= bw + 1;
            }
            relief[i] = profile(u) * lift;
        }

    // The surface's bumps.
    const int surface = std::clamp(s.surface, 0, 3);
    if (surface > 0) {
        const float cell = 3 + float(std::clamp(s.bumpSize, 0, 100)) * 0.35f;
        const float amp = float(std::clamp(s.bumpDepth, 0, 100)) / 100 * std::max(2.f, lift * 0.35f);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                if (!drawn[i])
                    continue;
                const float fx = float(x) / cell, fy = float(y) / cell;
                float bump;
                if (surface == 1) {
                    const float c = Cells(fx, fy, s.seed);
                    bump = -std::exp(-(c * c) / 0.08f); // pits at the cells' middles
                } else if (surface == 2) {
                    const float n = ValueNoise(fx, fy, s.seed);
                    bump = n * n; // rounded lumps
                } else {
                    bump = 0;
                    float a = 1, f = 1;
                    for (int o = 0; o < 4; ++o, a *= 0.5f, f *= 2)
                        bump += (ValueNoise(fx * f, fy * f, s.seed + uint32_t(o) * 31) - 0.5f) * a;
                }
                relief[i] += bump * amp;
            }
    }
    Blur(relief, w, h, 0.5f + float(std::clamp(s.smoothness, 0, 100)) * 0.06f);
    Plane gx, gy;
    Gradient(relief, w, h, gx, gy);

    // The light.
    const float da = float(s.direction) * std::numbers::pi_v<float> / 180, ia = float(std::clamp(s.inclination, 1, 90)) * std::numbers::pi_v<float> / 180;
    const float lx = std::sin(da) * std::cos(ia), ly = -std::cos(da) * std::cos(ia), lz = std::sin(ia);
    const float hn = std::sqrt(lx * lx + ly * ly + (lz + 1) * (lz + 1));
    const float hx = lx / hn, hy = ly / hn, hz = (lz + 1) / hn;
    const float shine = float(std::clamp(s.highlight, 0, 100)) / 100 * 1.4f;
    const float power = 6 + float(100 - std::clamp(s.highlightSize, 0, 100)) * 1.2f;
    const float deep = float(std::clamp(s.darkenDeep, 0, 100)) / 100;
    const Vec3 hiColor = ToVec(s.highlightColor), shColor = ToVec(s.shadowColor);

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if (!drawn[i])
                continue;
            const float nx = -gx[i], ny = -gy[i], inv = 1 / std::sqrt(nx * nx + ny * ny + 1);
            const float diffuse = std::max(0.f, (nx * lx + ny * ly + lz) * inv);
            float shade = diffuse / std::max(0.05f, lz);
            // Low parts of the bevel darker (high values make it look carved).
            const float level = lift > 0 ? std::clamp(relief[i] / lift, 0.f, 1.f) : 1.f;
            shade *= 1 - deep * (1 - level);
            const bool in = m[i] >= 0.5f;
            if (s.shadeInterior && in && (s.outside || at(dIn, x, y) > bw))
                shade *= 0.8f;
            const float spec = shine * std::pow(std::max(0.f, (nx * hx + ny * hy + hz) * inv), power);
            // Its colour: the pixel's own; outside the shape (outside bevels) that of the nearest edge pixel.
            Rgba base = src[i];
            float cover = 1;
            if (!in) {
                if (s.outside) {
                    if (base.a < 255) {
                        const int ni = nearOut[size_t(y + 1) * pw + x + 1];
                        if (ni >= 0) {
                            const int nx2 = ni % pw - 1, ny2 = ni / pw - 1;
                            if (nx2 >= 0 && ny2 >= 0 && nx2 < w && ny2 < h)
                                base = src[size_t(ny2) * w + nx2];
                        }
                    }
                    cover = std::clamp(bw + 0.5f - at(dOut, x, y), 0.f, 1.f);
                } else {
                    cover = m[i] * 2; // the soft edge of an inside bevel
                }
            }
            const Vec3 c = ToVec(base);
            Vec3 lit = shade <= 1 ? Mix(c, Vec3{c.r * shColor.r, c.g * shColor.g, c.b * shColor.b}, 1 - shade) : Vec3{c.r * shade, c.g * shade, c.b * shade};
            if (shade <= 1 && shColor.r + shColor.g + shColor.b < 0.01f)
                lit = {c.r * shade, c.g * shade, c.b * shade};
            lit = {lit.r + hiColor.r * spec, lit.g + hiColor.g * spec, lit.b + hiColor.b * spec};
            const Vec3 orig = ToVec(src[i]);
            const float oa = src[i].a / 255.f;
            const Vec3 out = in ? lit : Mix(oa > 0 ? orig : lit, lit, cover);
            // An outside bevel surrounds the shape, so its soft edge pixels become solid.
            const float alpha = s.outside ? std::max(oa, in ? 1.f : cover) : oa;
            px[i] = ToRgba(out, uint8_t(std::lround(std::clamp(alpha, 0.f, 1.f) * 255)));
        }
}

IRect BevelAdvancedLayer(Document& doc, const std::vector<Rgba>& original, const BevelAdvancedSettings& s)
{
    std::vector<uint8_t> shape;
    if (doc.HasSelection()) {
        shape = doc.SelectionMask();
    } else {
        shape.resize(original.size());
        for (size_t i = 0; i < original.size(); ++i)
            shape[i] = original[i].a;
    }
    std::vector<Rgba> result = original;
    BevelAdvanced(result, doc.Width(), doc.Height(), shape, s);
    Layer& layer = doc.Current();
    if (layer.background || layer.lockAlpha)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = layer.background ? 255 : original[i].a;
    layer.px = std::move(result);
    doc.Invalidate(doc.Bounds());
    return doc.Bounds();
}

} // namespace pictur::doc
