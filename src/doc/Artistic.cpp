#include "doc/Artistic.hpp"

#include "doc/Filter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace pictur::doc {

namespace {

using Plane = std::vector<float>;

struct Vec3 {
    float r = 0, g = 0, b = 0;
};

Vec3 ToVec(Rgba c) { return {c.r / 255.f, c.g / 255.f, c.b / 255.f}; }

Rgba ToRgba(Vec3 v, uint8_t a)
{
    auto u8 = [](float f) { return uint8_t(std::clamp(f * 255.f + 0.5f, 0.f, 255.f)); };
    return {u8(v.r), u8(v.g), u8(v.b), a};
}

Vec3 Mix(Vec3 a, Vec3 b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

float Luma(Vec3 c) { return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b; }

float Smoothstep(float e0, float e1, float x)
{
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

Plane Gray(const std::vector<Rgba>& px)
{
    Plane g(px.size());
    for (size_t i = 0; i < px.size(); ++i)
        g[i] = Luma(ToVec(px[i]));
    return g;
}

// A box blur of radius r along the rows, then down the columns; the edges repeat.
void BoxPass(Plane& p, int w, int h, int r)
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
void Blur(Plane& p, int w, int h, float sigma)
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

std::vector<Rgba> BlurColor(const std::vector<Rgba>& px, int w, int h, float sigma)
{
    std::vector<Rgba> out = px;
    if (sigma >= 0.4f)
        GaussianBlur(out, w, h, sigma);
    return out;
}

// Sobel gradients (per pixel: a step of 1 between two flat areas gives 0.5 next to it).
void Gradient(const Plane& p, int w, int h, Plane& gx, Plane& gy)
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

Plane EdgeStrength(const Plane& p, int w, int h)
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
uint32_t Hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

float Random(int a, int b, uint32_t seed)
{
    return float(Hash(uint32_t(a) * 0x9E3779B1U ^ Hash(uint32_t(b) + seed * 0x85EBCA77U)) >> 8) / 16777216.f;
}

// Hatching: strokes of 'length' pixels and 'thickness' rising to the right, each a random strength (0..1).
float Hatch(int x, int y, int length, int thickness, uint32_t seed)
{
    const int line = (x + y) / thickness;
    const float along = float(x - y) + Random(line, -1, seed) * float(length);
    return Random(line, int(std::floor(along / float(length))), seed);
}

// The drawn looks share this: how dark the strokes are at each pixel.
struct Sketch {
    Plane gray, edges; // the picture's brightness (softened), its edges (0..1)
};

Sketch MakeSketch(const std::vector<Rgba>& px, int w, int h, int detail, float coarse)
{
    Sketch s;
    s.gray = Gray(px);
    Blur(s.gray, w, h, (0.6f + float(100 - std::clamp(detail, 0, 100)) * 0.025f) * coarse);
    s.edges = EdgeStrength(s.gray, w, h);
    const float gain = 4.f + float(detail) * 0.04f;
    for (float& e : s.edges)
        e = std::clamp(e * gain, 0.f, 1.f);
    return s;
}

void MixOver(std::vector<Rgba>& px, const std::vector<Rgba>& original, int opacity)
{
    const float t = float(std::clamp(opacity, 0, 100)) / 100;
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = ToRgba(Mix(ToVec(original[i]), ToVec(px[i]), t), original[i].a);
}

Vec3 Hsv(float hue, float sat, float val)
{
    hue = (hue - std::floor(hue)) * 6;
    const int i = int(hue) % 6;
    const float f = hue - std::floor(hue);
    const float p = val * (1 - sat), q = val * (1 - sat * f), t = val * (1 - sat * (1 - f));
    switch (i) {
    case 0: return {val, t, p};
    case 1: return {q, val, p};
    case 2: return {p, val, t};
    case 3: return {p, q, val};
    case 4: return {t, p, val};
    default: return {val, p, q};
    }
}

void Toning(std::vector<Rgba>& px, int w, int h, int amount, bool newspaper)
{
    const float t = float(std::clamp(amount, 0, 100)) / 100;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            Rgba& p = px[size_t(y) * w + x];
            const Vec3 c = ToVec(p);
            float v = Luma(c);
            // Strongest in the mid-tones: brown-red up, blue down.
            Vec3 tone;
            if (newspaper) {
                // Faded ink on yellowed paper, with a little grain.
                v = 0.1f + v * 0.78f + (Random(x, y, 7) - 0.5f) * 0.03f;
                const float m = 4 * v * (1 - v);
                tone = {v + 0.06f * m + 0.02f, v + 0.025f * m + 0.01f, v - 0.07f * m - 0.03f};
            } else {
                const float m = 4 * v * (1 - v);
                tone = {v + 0.08f * m, v + 0.01f * m, v - 0.08f * m};
            }
            p = ToRgba(Mix(c, tone, t), p.a);
        }
}

} // namespace

void AgedNewspaper(std::vector<Rgba>& px, int width, int height, int amount) { Toning(px, width, height, amount, true); }

void SepiaToning(std::vector<Rgba>& px, int width, int height, int amount) { Toning(px, width, height, amount, false); }

void BlackPencil(std::vector<Rgba>& px, int width, int height, int detail, int opacity)
{
    const std::vector<Rgba> original = px;
    const Sketch s = MakeSketch(px, width, height, detail, 1);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const size_t i = size_t(y) * width + x;
            // Darker areas take more of the hatching strokes; the edges are drawn over them.
            const float shade = (1 - s.gray[i]) * 1.2f, hatch = Hatch(x, y, 9, 1, 1);
            const float tone = Smoothstep(hatch - 0.25f, hatch + 0.25f, shade) * 0.65f;
            const float v = 1 - std::max(s.edges[i] * 0.9f, tone);
            px[i] = ToRgba({v, v, v}, px[i].a);
        }
    MixOver(px, original, opacity);
}

void Charcoal(std::vector<Rgba>& px, int width, int height, int detail, int opacity)
{
    const std::vector<Rgba> original = px;
    const Sketch s = MakeSketch(px, width, height, detail, 1.6f);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const size_t i = size_t(y) * width + x;
            // Broad strokes, pressed hard: black or the white of the paper.
            const float stroke = Hatch(x, y, 16, 3, 2) - 0.5f;
            const float dark = s.edges[i] * 1.3f + (1 - s.gray[i]) * 0.85f + stroke * 0.35f;
            const float v = 1 - Smoothstep(0.42f, 0.56f, dark);
            px[i] = ToRgba({v, v, v}, px[i].a);
        }
    MixOver(px, original, opacity);
}

void ColoredPencil(std::vector<Rgba>& px, int width, int height, int detail, int opacity)
{
    const std::vector<Rgba> original = px;
    const Sketch s = MakeSketch(px, width, height, detail, 1);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const size_t i = size_t(y) * width + x;
            const Vec3 c = ToVec(original[i]);
            // Stroke colour where the picture is coloured or dark: its distance from the white of the paper.
            const float ink = std::max({1 - c.r, 1 - c.g, 1 - c.b});
            const float hatch = Hatch(x, y, 10, 1, 3);
            const float tone = Smoothstep(hatch - 0.2f, hatch + 0.2f, ink * 1.25f);
            const float edge = s.edges[i] * 0.7f;
            const Vec3 paper{1, 1, 1};
            const Vec3 pencil = Mix(paper, {c.r * 0.85f, c.g * 0.85f, c.b * 0.85f}, tone);
            px[i] = ToRgba({pencil.r * (1 - edge), pencil.g * (1 - edge), pencil.b * (1 - edge)}, original[i].a);
        }
    MixOver(px, original, opacity);
}

void ColoredChalk(std::vector<Rgba>& px, int width, int height, int detail, int opacity)
{
    const std::vector<Rgba> original = px;
    const Sketch s = MakeSketch(px, width, height, detail, 1.3f);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const size_t i = size_t(y) * width + x;
            Vec3 c = ToVec(original[i]);
            // Chalk is bright: the colour pushed away from its grey.
            const float l = Luma(c);
            c = {std::clamp(l + (c.r - l) * 1.8f, 0.f, 1.f), std::clamp(l + (c.g - l) * 1.8f, 0.f, 1.f), std::clamp(l + (c.b - l) * 1.8f, 0.f, 1.f)};
            const float ink = std::max({1 - c.r, 1 - c.g, 1 - c.b});
            const float hatch = Hatch(x, y, 14, 2, 4);
            const float tone = Smoothstep(hatch * 0.8f - 0.3f, hatch * 0.8f, ink * 1.4f);
            const float edge = Smoothstep(0.35f, 0.7f, s.edges[i]);
            const Vec3 chalk = Mix({1, 1, 1}, c, tone);
            px[i] = ToRgba({chalk.r * (1 - edge), chalk.g * (1 - edge), chalk.b * (1 - edge)}, original[i].a);
        }
    MixOver(px, original, opacity);
}

void NeonGlow(std::vector<Rgba>& px, int width, int height, int detail, int opacity)
{
    const std::vector<Rgba> original = px;
    const Sketch s = MakeSketch(px, width, height, detail, 1);
    Plane glow = s.edges;
    Blur(glow, width, height, 2.5f);
    for (size_t i = 0; i < px.size(); ++i) {
        const Vec3 c = ToVec(original[i]);
        // The negative, deepened, with the edges and their glow lit up over it.
        const Vec3 neg{std::pow(1 - c.r, 1.6f), std::pow(1 - c.g, 1.6f), std::pow(1 - c.b, 1.6f)};
        const float e = std::min(1.f, s.edges[i] * 1.4f + glow[i] * 1.2f);
        const Vec3 lit{1 - c.r * 0.3f, 1 - c.g * 0.2f, 0.4f + c.b * 0.6f};
        px[i] = ToRgba(Mix(neg, lit, e), original[i].a);
    }
    MixOver(px, original, opacity);
}

void GlowingEdges(std::vector<Rgba>& px, int width, int height, int intensity, int sharpness)
{
    const float sigma = 0.5f + float(100 - std::clamp(sharpness, 0, 100)) * 0.03f;
    const float gain = 1.f + float(std::clamp(intensity, 0, 10)) * 0.9f;
    Plane channel[3];
    for (int k = 0; k < 3; ++k) {
        Plane p(px.size());
        for (size_t i = 0; i < px.size(); ++i)
            p[i] = (k == 0 ? px[i].r : k == 1 ? px[i].g : px[i].b) / 255.f;
        Blur(p, width, height, sigma);
        channel[k] = EdgeStrength(p, width, height);
        for (float& e : channel[k])
            e *= gain;
        Plane glow = channel[k];
        Blur(glow, width, height, 2);
        for (size_t i = 0; i < glow.size(); ++i)
            channel[k][i] += glow[i] * 0.6f;
    }
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = ToRgba({channel[0][i], channel[1][i], channel[2][i]}, px[i].a);
}

void Chrome(std::vector<Rgba>& px, int width, int height, int flaws, int brightness, bool originalColor, Rgba color)
{
    Plane g = Gray(px);
    Blur(g, width, height, 1);
    const float cycles = 1 + float(std::clamp(flaws, 0, 10)) * 0.5f;
    const float lift = float(std::clamp(brightness, 0, 100) - 50) / 100;
    const Vec3 tint = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        // Brightness folded back and forth: light and dark bands as a polished surface reflects.
        // An odd number of half turns, so white stays white.
        float v = 0.5f - 0.5f * std::cos(g[i] * (2 * cycles - 1) * std::numbers::pi_v<float>);
        v = std::clamp(v * 0.85f + 0.1f + lift, 0.f, 1.f);
        Vec3 t = tint;
        if (originalColor) {
            const Vec3 c = ToVec(px[i]);
            const float m = std::max({c.r, c.g, c.b, 1e-3f});
            t = {c.r / m, c.g / m, c.b / m};
        }
        px[i] = ToRgba({v * t.r, v * t.g, v * t.b}, px[i].a);
    }
}

namespace {

// Colored Edges' and Pencil's lines (0..1).
Plane EdgeLines(const std::vector<Rgba>& px, int w, int h, int luminance, int blur, int intensity)
{
    Plane g = Gray(px);
    Blur(g, w, h, 0.3f + float(std::clamp(blur, 0, 100)) * 0.15f);
    Plane e = EdgeStrength(g, w, h);
    const float gain = 2 + float(std::clamp(intensity, 0, 100)) * 0.2f;
    const float threshold = float(255 - std::clamp(luminance, 0, 255)) / 255 * 0.5f;
    for (float& v : e)
        v = Smoothstep(threshold, threshold + 0.15f, v * gain);
    return e;
}

} // namespace

void ColoredEdges(std::vector<Rgba>& px, int width, int height, int luminance, int blur, int intensity, Rgba color)
{
    const Plane line = EdgeLines(px, width, height, luminance, blur, intensity);
    const Vec3 ink = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = ToRgba(Mix(ToVec(px[i]), ink, line[i]), px[i].a);
}

void Pencil(std::vector<Rgba>& px, int width, int height, int luminance, int blur, int intensity, Rgba color)
{
    const Plane line = EdgeLines(px, width, height, luminance, blur, intensity);
    const Vec3 sheet = ToVec(color);
    const Vec3 light = Mix(sheet, {1, 1, 1}, 0.85f);
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = ToRgba(Mix(sheet, light, line[i]), px[i].a);
}

void ColoredFoil(std::vector<Rgba>& px, int width, int height, int blur, int detail, Rgba color, int angle)
{
    Plane g = Gray(px);
    Blur(g, width, height, 0.5f + float(std::clamp(blur, 0, 100)) * 0.15f);
    Plane gx, gy;
    Gradient(g, width, height, gx, gy);
    const float slope = 2 + float(std::clamp(detail, 0, 100)) * 0.5f;
    const Light light(angle);
    const Vec3 shine = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * slope, gy[i] * slope, 30, diffuse, specular);
        // Iridescent: the hue turns with the height and with how the foil faces the light; flat foil is pale.
        const float tilt = std::min(1.f, std::sqrt(gx[i] * gx[i] + gy[i] * gy[i]) * slope * 2);
        const Vec3 foil = Hsv(g[i] * 1.5f + diffuse * 0.45f, 0.15f + 0.65f * tilt, std::clamp(0.35f + 0.5f * diffuse, 0.f, 1.f));
        px[i] = ToRgba({foil.r + shine.r * specular, foil.g + shine.g * specular, foil.b + shine.b * specular}, px[i].a);
    }
}

void Contours(std::vector<Rgba>& px, int width, int height, int luminance, int blur, int detail, int intensity, Rgba color)
{
    Plane g = Gray(px);
    Blur(g, width, height, 0.5f + float(std::clamp(blur, 0, 100)) * 0.1f);
    const float levels = float(std::clamp(detail, 1, 100));
    Plane gx, gy;
    Gradient(g, width, height, gx, gy);
    const float bright = float(std::clamp(luminance, 0, 255)) / 128;
    const float strength = float(std::clamp(intensity, 0, 100)) / 100;
    const Vec3 ink = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        // Distance to the nearest level, in pixels: lines about a pixel and a half wide whatever the slope.
        const float f = g[i] * levels;
        const float step = std::sqrt(gx[i] * gx[i] + gy[i] * gy[i]) * levels;
        const float d = std::abs(f - std::round(f)) / std::max(step, 1e-4f);
        const float line = (1 - Smoothstep(0.5f, 1.3f, d)) * strength;
        // Under the lines: the picture, a little muted, lightened or darkened.
        Vec3 c = ToVec(px[i]);
        const float l = Luma(c);
        c = Mix({l, l, l}, c, 0.7f);
        c = {c.r * bright, c.g * bright, c.b * bright};
        px[i] = ToRgba(Mix(c, ink, line), px[i].a);
    }
}

void Enamel(std::vector<Rgba>& px, int width, int height, int blur, int detail, int density, int angle, Rgba color)
{
    const std::vector<Rgba> smooth = BlurColor(px, width, height, 0.5f + float(std::clamp(blur, 0, 100)) * 0.1f);
    Plane ridges = Gray(smooth);
    const float bands = float(std::clamp(density, 1, 100)) * 0.5f;
    for (float& v : ridges)
        v = 0.5f + 0.5f * std::sin(v * bands * std::numbers::pi_v<float>);
    Plane gx, gy;
    Gradient(ridges, width, height, gx, gy);
    const float slope = 1 + float(std::clamp(detail, 0, 100)) * 0.25f;
    const Light light(angle);
    const Vec3 shine = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * slope, gy[i] * slope, 40, diffuse, specular);
        const Vec3 c = ToVec(smooth[i]);
        const float lit = 0.3f + 0.7f * diffuse;
        px[i] = ToRgba({c.r * lit + shine.r * specular * 0.9f, c.g * lit + shine.g * specular * 0.9f, c.b * lit + shine.b * specular * 0.9f}, px[i].a);
    }
}

void Topography(std::vector<Rgba>& px, int width, int height, int stepWidth, int density, int angle, Rgba color)
{
    const float levels = float(std::clamp(density, 1, 100));
    Plane g = Gray(px);
    Blur(g, width, height, 1);
    // Terraces, their steps bevelled over about 'stepWidth' / 4 pixels.
    for (float& v : g)
        v = std::floor(v * levels) / levels;
    const float bevel = 0.5f + float(std::clamp(stepWidth, 1, 100)) * 0.1f;
    Blur(g, width, height, bevel);
    Plane gx, gy;
    Gradient(g, width, height, gx, gy);
    const float slope = levels * bevel * 2;
    const Light light(angle);
    const Vec3 shine = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * slope, gy[i] * slope, 20, diffuse, specular);
        const Vec3 c = ToVec(px[i]);
        const float lit = 0.35f + 0.65f * diffuse;
        px[i] = ToRgba({c.r * lit + shine.r * specular * 0.6f, c.g * lit + shine.g * specular * 0.6f, c.b * lit + shine.b * specular * 0.6f}, px[i].a);
    }
}

void HotWaxCoating(std::vector<Rgba>& px, int width, int height, Rgba color)
{
    const std::vector<Rgba> smooth = BlurColor(px, width, height, 1.5f);
    Plane g = Gray(smooth);
    Blur(g, width, height, 1);
    Plane gx, gy;
    Gradient(g, width, height, gx, gy);
    const Light light(315);
    const Vec3 wax = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * 8, gy[i] * 8, 25, diffuse, specular);
        const Vec3 c = ToVec(smooth[i]);
        // The picture through a layer of the wax's colour, its bumps shining.
        const Vec3 coated = Mix(c, {c.r * wax.r, c.g * wax.g, c.b * wax.b}, 0.5f);
        const Vec3 tinted = Mix(coated, wax, 0.15f);
        const float lit = 0.4f + 0.6f * diffuse;
        px[i] = ToRgba({tinted.r * lit + specular * 0.6f, tinted.g * lit + specular * 0.6f, tinted.b * lit + specular * 0.6f}, px[i].a);
    }
}

void BrushStrokes(std::vector<Rgba>& px, int width, int height, const BrushStrokeSettings& s)
{
    const int w = width, h = height;
    if (w < 1 || h < 1)
        return;
    const int length = std::clamp(s.length, 1, 100), brushWidth = std::clamp(s.width, 1, 100);
    const float opacity = float(std::clamp(s.opacity, 0, 100)) / 100;
    const float soft = std::max(0.05f, float(std::clamp(s.softness, 0, 100)) / 100);
    const int strands = std::clamp(s.bristles / 20, 2, 48);

    // Strokes run along the edges (across the brightness gradient), as Hertzmann's do.
    Plane g = Gray(px);
    Blur(g, w, h, 2);
    Plane gx, gy;
    Gradient(g, w, h, gx, gy);

    // The canvas starts as the picture softened, so what no stroke covers keeps its colours.
    const std::vector<Rgba> base = BlurColor(px, w, h, float(brushWidth) * 0.5f);
    std::vector<Vec3> canvas(px.size());
    for (size_t i = 0; i < px.size(); ++i)
        canvas[i] = ToVec(base[i]);
    Plane thick(px.size(), 0.f);

    const double coverage = 1.5 * std::clamp(s.density, 1, 100) / 25.0;
    const size_t count = size_t(std::min(double(w) * h, coverage * double(w) * h / (double(length) * brushWidth)));
    const float half = float(brushWidth) / 2;
    std::vector<float> strand(static_cast<size_t>(strands));
    for (size_t n = 0; n < count; ++n) {
        const int sx = int(Random(int(n), 1, 11) * float(w)), sy = int(Random(int(n), 2, 11) * float(h));
        const Vec3 paint = ToVec(px[size_t(std::min(sy, h - 1)) * w + std::min(sx, w - 1)]);
        const float jitter = 1 + (Random(int(n), 3, 11) - 0.5f) * 0.06f;
        for (int k = 0; k < strands; ++k)
            strand[size_t(k)] = 0.4f + 0.6f * Random(int(n), 10 + k, 13);
        float x = float(sx) + 0.5f, y = float(sy) + 0.5f, dx = 0, dy = 0;
        const int steps = std::max(1, int(float(length) / 0.7f));
        for (int step = 0; step < steps; ++step) {
            const int ix = std::clamp(int(x), 0, w - 1), iy = std::clamp(int(y), 0, h - 1);
            const size_t at = size_t(iy) * w + ix;
            float tx = -gy[at], ty = gx[at];
            const float m = std::sqrt(tx * tx + ty * ty);
            if (m < 1e-4f) {
                if (step == 0) {
                    tx = std::numbers::sqrt2_v<float> / 2;
                    ty = -tx;
                } else {
                    tx = dx;
                    ty = dy;
                }
            } else {
                tx /= m;
                ty /= m;
                if (step > 0 && tx * dx + ty * dy < 0) {
                    tx = -tx;
                    ty = -ty;
                }
            }
            dx = tx;
            dy = ty;
            // Across the stroke: its bristles, feathered at the sides and at both ends.
            const float t = (float(step) + 0.5f) / float(steps);
            const float ends = Smoothstep(0, soft * 0.5f, t) * Smoothstep(0, soft * 0.5f, 1 - t);
            for (float k = -half; k <= half; k += 0.7f) {
                const float u = half > 0 ? k / half : 0;
                const int bristle = std::clamp(int((u + 1) / 2 * float(strands)), 0, strands - 1);
                const float side = Smoothstep(0, soft, 1 - std::abs(u));
                const float a = opacity * strand[size_t(bristle)] * side * ends;
                const int px2 = int(x - ty * k), py2 = int(y + tx * k);
                if (a <= 0 || px2 < 0 || py2 < 0 || px2 >= w || py2 >= h)
                    continue;
                const size_t i = size_t(py2) * w + px2;
                // Each bristle carries a little more or less paint: streaks in the colour and in the relief.
                const float tone = jitter * (0.92f + 0.16f * strand[size_t(bristle)]);
                canvas[i] = Mix(canvas[i], {paint.r * tone, paint.g * tone, paint.b * tone}, a);
                thick[i] += (strand[size_t(bristle)] - thick[i]) * a;
            }
            x += tx * 0.7f;
            y += ty * 0.7f;
        }
    }

    // The paint's thickness, lit: ridges catch the light colour, furrows lose it.
    Blur(thick, w, h, 0.7f);
    Gradient(thick, w, h, gx, gy);
    const Light light(s.angle);
    const Vec3 lc = ToVec(s.color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * 3, gy[i] * 3, 20, diffuse, specular);
        const float shade = (diffuse - 1) * 1.2f + specular * 0.8f;
        const Vec3 c = canvas[i];
        px[i] = ToRgba({c.r + lc.r * shade, c.g + lc.g * shade, c.b + lc.b * shade}, px[i].a);
    }
}

} // namespace pictur::doc
