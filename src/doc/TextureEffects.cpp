#include "doc/TextureEffects.hpp"

#include "doc/EffectKit.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

using namespace kit;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kSqrt3 = std::numbers::sqrt3_v<float>;

// Smooth value noise: random values on a unit grid, joined by smoothstep.
float ValueNoise(float x, float y, uint32_t seed)
{
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = int(fx), iy = int(fy);
    const float u = x - fx, v = y - fy;
    const float su = u * u * (3 - 2 * u), sv = v * v * (3 - 2 * v);
    const float a = Random(ix, iy, seed), b = Random(ix + 1, iy, seed), c = Random(ix, iy + 1, seed), d = Random(ix + 1, iy + 1, seed);
    return (a + (b - a) * su) + ((c + (d - c) * su) - (a + (b - a) * su)) * sv;
}

int Mod(int a, int m) { return ((a % m) + m) % m; }

// White noise blurred into grain, stretched back to about 0..1.
Plane Grain(int w, int h, float sigma, uint32_t seed)
{
    Plane g(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            g[size_t(y) * w + x] = Random(x, y, seed);
    Blur(g, w, h, sigma);
    const float gain = 1 + sigma * 1.8f;
    for (float& v : g)
        v = std::clamp(0.5f + (v - 0.5f) * gain, 0.f, 1.f);
    return g;
}

// A straight mark from (x, y) along (dx, dy): across it 'profile' (1 in the middle, falling to 0 at its sides);
// 'keep' max keeps what is higher, else the mark lies on top.
void Mark(Plane& p, int w, int h, float x, float y, float dx, float dy, float length, float thickness, bool keepMax)
{
    const float half = thickness / 2 + 0.5f;
    for (float t = 0; t < length; t += 0.5f)
        for (float k = -half; k <= half; k += 0.5f) {
            const int px = int(std::floor(x + dx * t - dy * k)), py = int(std::floor(y + dy * t + dx * k));
            if (px < 0 || py < 0 || px >= w || py >= h)
                continue;
            const float a = std::abs(k) / half;
            const float v = 1 - a * a;
            float& dst = p[size_t(py) * w + px];
            dst = keepMax ? std::max(dst, v) : v;
        }
}

// Lights the picture (or 'colours' in its place) with the height field, as Inner Bevel lights its bevel.
void LightRelief(std::vector<Rgba>& px, int w, int h, Plane height, const ReliefLight& s, const std::vector<Rgba>* colours = nullptr)
{
    Blur(height, w, h, float(std::clamp(s.smoothness, 0, 100)) * 0.08f);
    Plane gx, gy;
    Gradient(height, w, h, gx, gy);
    const float slope = float(std::clamp(s.depth, 1, 100)) * 0.5f;
    const float a = float(s.angle) * kPi / 180, e = float(std::clamp(s.elevation, 1, 90)) * kPi / 180;
    const float lx = std::sin(a) * std::cos(e), ly = -std::cos(a) * std::cos(e), lz = std::sin(e);
    const float hn = std::sqrt(lx * lx + ly * ly + (lz + 1) * (lz + 1));
    const float hx = lx / hn, hy = ly / hn, hz = (lz + 1) / hn;
    const float k = float(std::clamp(s.intensity, 0, 100)) / 50;
    const float ambience = float(std::clamp(s.ambience, -100, 100)) / 200;
    const float shine = float(std::clamp(s.shininess, 0, 100)) / 100;
    const Vec3 lc = ToVec(s.light);
    const Vec3 tint{0.6f + 0.4f * lc.r, 0.6f + 0.4f * lc.g, 0.6f + 0.4f * lc.b};
    for (size_t i = 0; i < px.size(); ++i) {
        const float nx = -gx[i] * slope, ny = -gy[i] * slope;
        const float inv = 1 / std::sqrt(nx * nx + ny * ny + 1);
        const float d = std::max(0.f, (nx * lx + ny * ly + lz) * inv);
        // Flat stays as it was; facing the light brightens, facing away darkens.
        const float shade = 1 + (d - lz) * k * 1.2f + ambience;
        const float spec = shine > 0 ? shine * std::pow(std::max(0.f, (nx * hx + ny * hy + hz) * inv), 5 + 60 * shine) : 0.f;
        const Vec3 c = ToVec(colours ? (*colours)[i] : px[i]);
        px[i] = ToRgba({c.r * shade * tint.r + lc.r * spec, c.g * shade * tint.g + lc.g * spec, c.b * shade * tint.b + lc.b * spec}, px[i].a);
    }
}

// The distance from (x, y) to the nearest grout line of a grid of cw x ch cells, and the cell.
float CellEdge(float x, float y, float cw, float ch, int& i, int& j, float& fu, float& fv)
{
    const float u = x / cw, v = y / ch;
    i = int(std::floor(u));
    j = int(std::floor(v));
    fu = u - float(i);
    fv = v - float(j);
    return std::min(std::min(fu, 1 - fu) * cw, std::min(fv, 1 - fv) * ch);
}

} // namespace

void Blinds(std::vector<Rgba>& px, int width, int height, int slatWidth, int opacity, Rgba color, bool horizontal, bool lightFromLeftTop)
{
    const int slat = std::max(2, slatWidth);
    const float alpha = float(std::clamp(opacity, 0, 100)) / 100;
    const Vec3 shadow = ToVec(color);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            // Across each slat from its lit side into the shade.
            float t = (float(Mod(horizontal ? y : x, slat)) + 0.5f) / float(slat);
            if (!lightFromLeftTop)
                t = 1 - t;
            Rgba& p = px[size_t(y) * width + x];
            p = ToRgba(Mix(ToVec(p), shadow, t * alpha), p.a);
        }
}

void Emboss(std::vector<Rgba>& px, int width, int height)
{
    const Plane g = Gray(px);
    auto at = [&](int x, int y) { return g[size_t(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)]; };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            // Mid grey, lighter where the picture rises towards the top left.
            const float v = 0.5f + (at(x - 1, y - 1) + 0.5f * (at(x - 1, y) + at(x, y - 1)) - at(x + 1, y + 1) - 0.5f * (at(x + 1, y) + at(x, y + 1))) * 0.75f;
            Rgba& p = px[size_t(y) * width + x];
            p = ToRgba({v, v, v}, p.a);
        }
}

void FineLeather(std::vector<Rgba>& px, int width, int height, Rgba color, int angle, int blur, int furrows, int length, int transparency)
{
    const int w = width, h = height;
    Plane relief = Grain(w, h, 0.5f + float(std::clamp(blur, 0, 100)) * 0.025f, 5);
    // Furrows: short grooves every way.
    Plane groove(relief.size(), 0.f);
    const float len = 2 + float(std::clamp(length, 1, 20)) * 3;
    const size_t count = size_t(double(std::clamp(furrows, 0, 100)) / 100 * double(w) * h / (len * 6));
    for (size_t n = 0; n < count; ++n) {
        const float a = Random(int(n), 3, 31) * 2 * kPi;
        Mark(groove, w, h, Random(int(n), 1, 31) * float(w), Random(int(n), 2, 31) * float(h), std::cos(a), std::sin(a), len, 1, true);
    }
    Blur(groove, w, h, 0.7f);
    for (size_t i = 0; i < relief.size(); ++i)
        relief[i] -= groove[i] * 0.6f;
    // The leather's colour, the picture showing through it.
    const float through = float(std::clamp(transparency, 0, 255)) / 255;
    std::vector<Rgba> base(px.size());
    for (size_t i = 0; i < px.size(); ++i)
        base[i] = ToRgba(Mix(ToVec(color), ToVec(px[i]), through), px[i].a);
    ReliefLight light;
    light.depth = 12;
    light.shininess = 10;
    light.angle = angle;
    light.intensity = 60;
    light.elevation = 40;
    LightRelief(px, w, h, std::move(relief), light, &base);
}

void Fur(std::vector<Rgba>& px, int width, int height, int blur, int density, int length, int transparency)
{
    const int w = width, h = height;
    const std::vector<Rgba> src = px;
    const std::vector<Rgba> soft = BlurColor(src, w, h, 0.5f + float(std::clamp(blur, 0, 100)) * 0.04f);
    std::vector<Vec3> coat(src.size());
    for (size_t i = 0; i < src.size(); ++i)
        coat[i] = ToVec(soft[i]);
    // Hairs lie along a slowly turning flow, darker at the root, lighter at the tip.
    const float len = 2 + float(std::clamp(length, 1, 100)) * 0.3f;
    const size_t count = size_t(double(std::clamp(density, 1, 100)) / 100 * double(w) * h * 2 / len);
    for (size_t n = 0; n < count; ++n) {
        const float x = Random(int(n), 1, 41) * float(w), y = Random(int(n), 2, 41) * float(h);
        const float a = ValueNoise(x / 80, y / 80, 7) * 4 * kPi + (Random(int(n), 3, 41) - 0.5f) * 0.6f;
        const float dx = std::cos(a), dy = std::sin(a);
        const Vec3 root = ToVec(src[size_t(std::min(int(y), h - 1)) * w + std::min(int(x), w - 1)]);
        for (float t = 0; t < len; t += 0.7f) {
            const int hx = int(x + dx * t), hy = int(y + dy * t);
            if (hx < 0 || hy < 0 || hx >= w || hy >= h)
                break;
            const float along = t / len, tone = 0.7f + 0.5f * along;
            Vec3& c = coat[size_t(hy) * w + hx];
            c = Mix(c, {root.r * tone, root.g * tone, root.b * tone}, 0.55f * (1 - along * 0.5f));
        }
    }
    const float cover = float(std::clamp(transparency, 0, 255)) / 255;
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = ToRgba(Mix(ToVec(src[i]), coat[i], cover), src[i].a);
}

void MosaicAntique(std::vector<Rgba>& px, int width, int height, float cellWidth, float cellHeight, int tileOpacity, int groutWidth, int groutOpacity)
{
    const int w = width, h = height;
    const float cw = std::max(2.f, cellWidth), ch = std::max(2.f, cellHeight);
    // Uneven grout: the grid bent a little by smooth noise.
    auto warp = [&](int x, int y, float& wx, float& wy) {
        wx = float(x) + 0.5f + (ValueNoise(float(x) / (cw * 0.7f), float(y) / (ch * 0.7f), 21) - 0.5f) * 0.25f * cw;
        wy = float(y) + 0.5f + (ValueNoise(float(x) / (cw * 0.7f), float(y) / (ch * 0.7f), 22) - 0.5f) * 0.25f * ch;
    };
    const int cols = int(std::ceil(float(w) / cw)) + 3, rows = int(std::ceil(float(h) / ch)) + 3;
    std::vector<double> sum(size_t(cols) * rows * 3, 0.0);
    std::vector<int> count(size_t(cols) * rows, 0);
    std::vector<int> cellOf(px.size());
    std::vector<float> edgeOf(px.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float wx, wy, fu, fv;
            int i, j;
            warp(x, y, wx, wy);
            const float d = CellEdge(wx, wy, cw, ch, i, j, fu, fv);
            const int cell = std::clamp(j + 1, 0, rows - 1) * cols + std::clamp(i + 1, 0, cols - 1);
            const size_t at = size_t(y) * w + x;
            cellOf[at] = cell;
            edgeOf[at] = d;
            sum[size_t(cell) * 3] += px[at].r;
            sum[size_t(cell) * 3 + 1] += px[at].g;
            sum[size_t(cell) * 3 + 2] += px[at].b;
            ++count[size_t(cell)];
        }
    const float tile = float(std::clamp(tileOpacity, 0, 100)) / 100, grout = float(std::clamp(groutOpacity, 0, 100)) / 100;
    const float half = float(std::clamp(groutWidth, 0, 20)) / 2;
    const Vec3 groutColor{0.33f, 0.30f, 0.26f};
    for (size_t at = 0; at < px.size(); ++at) {
        const int cell = cellOf[at];
        const double n = std::max(1, count[size_t(cell)]);
        const Vec3 average{float(sum[size_t(cell) * 3] / n / 255), float(sum[size_t(cell) * 3 + 1] / n / 255), float(sum[size_t(cell) * 3 + 2] / n / 255)};
        Vec3 c = Mix(ToVec(px[at]), average, tile);
        // Tiles darken a little towards their worn edges, then the grout.
        const float d = edgeOf[at];
        const float wear = 0.85f + 0.15f * std::min(1.f, (d - half) / 3);
        c = {c.r * wear, c.g * wear, c.b * wear};
        if (half > 0)
            c = Mix(c, groutColor, grout * (1 - Smoothstep(half - 0.5f, half + 0.5f, d)));
        px[at] = ToRgba(c, px[at].a);
    }
}

void MosaicGlass(std::vector<Rgba>& px, int width, int height, float cellWidth, float cellHeight, int curvature, int edgeCurvature, int groutWidth, int groutOpacity)
{
    const int w = width, h = height;
    const std::vector<Rgba> src = px;
    const float cw = std::max(2.f, cellWidth), ch = std::max(2.f, cellHeight);
    const float curve = float(std::clamp(curvature, 0, 100)) / 100, edge = float(std::clamp(edgeCurvature, 0, 100)) / 100;
    const float zone = std::max(0.06f, edge * 0.5f);
    const float half = float(std::clamp(groutWidth, 0, 20)) / 2, grout = float(std::clamp(groutOpacity, 0, 100)) / 100;
    auto sample = [&](float x, float y) {
        const int sx = std::clamp(int(x), 0, w - 1), sy = std::clamp(int(y), 0, h - 1);
        return ToVec(src[size_t(sy) * w + sx]);
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int i, j;
            float fu, fv;
            const float d = CellEdge(float(x) + 0.5f, float(y) + 0.5f, cw, ch, i, j, fu, fv);
            // Each block a lens: the middle magnified, as through bottle glass.
            const float p = (fu - 0.5f) * 2, q = (fv - 0.5f) * 2;
            const float k = 1 - curve * 0.7f * (1 - (p * p + q * q) / 2);
            Vec3 c = sample((float(i) + 0.5f + p * 0.5f * k) * cw, (float(j) + 0.5f + q * 0.5f * k) * ch);
            // Rounded edges catch the light from the top left; a glint near that corner.
            const float ex = Smoothstep(1 - zone, 1, std::abs(p)), ey = Smoothstep(1 - zone, 1, std::abs(q));
            float shade = 1 + 0.35f * ((p < 0 ? ex : -ex) + (q < 0 ? ey : -ey));
            const float gx = p + 0.45f, gy = q + 0.45f;
            const float glint = curve * 0.3f * std::exp(-(gx * gx + gy * gy) / 0.04f);
            c = {c.r * shade + glint, c.g * shade + glint, c.b * shade + glint};
            if (half > 0)
                c = Mix(c, {0.12f, 0.12f, 0.12f}, grout * (1 - Smoothstep(half - 0.5f, half + 0.5f, d)));
            Rgba& o = px[size_t(y) * w + x];
            o = ToRgba(c, o.a);
        }
}

void PolishedStone(std::vector<Rgba>& px, int width, int height, int blur, int detail, int polishing, int angle, Rgba color)
{
    const std::vector<Rgba> smooth = BlurColor(px, width, height, 0.5f + float(std::clamp(blur, 0, 100)) * 0.1f);
    const Plane g = Gray(smooth);
    Plane gx, gy;
    Gradient(g, width, height, gx, gy);
    const float slope = float(std::clamp(detail, 1, 200)) * 0.08f;
    const float polish = float(std::clamp(polishing, 0, 100)) / 100;
    const Light light(angle);
    const Vec3 shine = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * slope, gy[i] * slope, 10 + polish * 150, diffuse, specular);
        const Vec3 c = ToVec(smooth[i]);
        const float lit = 0.3f + 0.7f * diffuse, s = specular * (0.3f + 0.7f * polish);
        px[i] = ToRgba({c.r * lit + shine.r * s, c.g * lit + shine.g * s, c.b * lit + shine.b * s}, px[i].a);
    }
}

void Sandstone(std::vector<Rgba>& px, int width, int height, int blur, int detail, int luminance, int angle, Rgba color)
{
    const std::vector<Rgba> smooth = BlurColor(px, width, height, 0.5f + float(std::clamp(blur, 0, 100)) * 0.1f);
    Plane g = Gray(smooth);
    const Plane grain = Grain(width, height, 0.6f, 9);
    for (size_t i = 0; i < g.size(); ++i)
        g[i] += (grain[i] - 0.5f) * 0.12f;
    Plane gx, gy;
    Gradient(g, width, height, gx, gy);
    const float slope = float(std::clamp(detail, 1, 200)) * 0.08f;
    const float bright = 0.6f + float(std::clamp(luminance, 0, 100)) / 100 * 0.8f;
    const Light light(angle);
    const Vec3 shine = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * slope, gy[i] * slope, 8, diffuse, specular);
        const Vec3 c = ToVec(smooth[i]);
        const float lit = bright * (0.35f + 0.65f * diffuse), s = specular * 0.4f;
        px[i] = ToRgba({c.r * lit + shine.r * s, c.g * lit + shine.g * s, c.b * lit + shine.b * s}, px[i].a);
    }
}

void SoftPlastic(std::vector<Rgba>& px, int width, int height, int blur, int detail, int density, int angle, Rgba color)
{
    const std::vector<Rgba> smooth = BlurColor(px, width, height, 0.8f + float(std::clamp(blur, 0, 100)) * 0.12f);
    Plane ridges = Gray(smooth);
    const float bands = float(std::clamp(density, 1, 100)) * 0.25f;
    for (float& v : ridges)
        v = 0.5f + 0.5f * std::sin(v * bands * kPi);
    Blur(ridges, width, height, 1.2f);
    Plane gx, gy;
    Gradient(ridges, width, height, gx, gy);
    const float slope = 1 + float(std::clamp(detail, 1, 200)) * 0.2f;
    const Light light(angle);
    const Vec3 shine = ToVec(color);
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        light.Shade(gx[i] * slope, gy[i] * slope, 15, diffuse, specular);
        const Vec3 c = ToVec(smooth[i]);
        const float lit = 0.45f + 0.55f * diffuse, s = specular * 0.7f;
        px[i] = ToRgba({c.r * lit + shine.r * s, c.g * lit + shine.g * s, c.b * lit + shine.b * s}, px[i].a);
    }
}

void RoughLeather(std::vector<Rgba>& px, int width, int height, Rgba leather, int angle, int luminance, int contrast, int sharpness, int blur, Rgba light)
{
    Plane g = Gray(px);
    Blur(g, width, height, 0.5f + float(std::clamp(blur, 0, 100)) * 0.15f);
    const float deep = 1 + float(std::clamp(contrast, 0, 100)) * 0.1f;
    const Plane grain = Grain(width, height, 0.5f + float(100 - std::clamp(sharpness, 0, 100)) * 0.02f, 13);
    Plane relief(g.size());
    for (size_t i = 0; i < g.size(); ++i)
        relief[i] = g[i] * deep + (grain[i] - 0.5f) * 0.15f;
    Plane gx, gy;
    Gradient(relief, width, height, gx, gy);
    const Plane edges = EdgeStrength(g, width, height);
    const Light lamp(angle);
    const Vec3 hide = ToVec(leather), lc = ToVec(light);
    const float bright = float(std::clamp(luminance, 0, 255)) / 128;
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        lamp.Shade(gx[i] * 6, gy[i] * 6, 12, diffuse, specular);
        const Vec3 c = ToVec(px[i]);
        const float lit = bright * (0.4f + 0.6f * diffuse), s = specular * 0.4f;
        // The picture's outlines tooled in the leather's colour.
        const float outline = Smoothstep(0.03f, 0.08f, edges[i] * deep);
        px[i] = ToRgba(Mix({c.r * lit + lc.r * s, c.g * lit + lc.g * s, c.b * lit + lc.b * s}, hide, outline * 0.9f), px[i].a);
    }
}

void StrawWall(std::vector<Rgba>& px, int width, int height, Rgba color, int angle, int blur, int density, int length, int strawWidth, int transparency)
{
    const int w = width, h = height;
    Plane relief(px.size(), 0.f);
    const float len = 2 + float(std::clamp(length, 1, 100)) * 1.5f, thick = float(std::clamp(strawWidth, 1, 10)) + 1;
    const size_t count = size_t(double(std::clamp(density, 1, 100)) / 25 * double(w) * h / (len * thick));
    // Straws across or down, each laid on top of those before.
    for (size_t n = 0; n < count; ++n) {
        const float a = (Random(int(n), 3, 51) < 0.5f ? 0.f : kPi / 2) + (Random(int(n), 4, 51) - 0.5f) * 0.16f;
        Mark(relief, w, h, Random(int(n), 1, 51) * float(w) - len / 2, Random(int(n), 2, 51) * float(h), std::cos(a), std::sin(a), len, thick, false);
    }
    Blur(relief, w, h, float(std::clamp(blur, 0, 100)) * 0.02f);
    Plane gx, gy;
    Gradient(relief, w, h, gx, gy);
    const Light lamp(angle);
    const Vec3 shadow = ToVec(color);
    const float through = float(std::clamp(transparency, 0, 255)) / 255;
    for (size_t i = 0; i < px.size(); ++i) {
        float diffuse, specular;
        lamp.Shade(gx[i] * 4, gy[i] * 4, 12, diffuse, specular);
        const Vec3 c = ToVec(px[i]);
        // Away from the light the straws fall into the shadow colour; the picture's own colours as much as asked.
        const Vec3 straw = Mix(c, shadow, std::clamp(1 - diffuse, 0.f, 1.f) * 0.9f);
        const Vec3 lit{straw.r * std::min(diffuse, 1.3f) + specular * 0.3f, straw.g * std::min(diffuse, 1.3f) + specular * 0.3f,
            straw.b * std::min(diffuse, 1.3f) + specular * 0.3f};
        px[i] = ToRgba(Mix(lit, c, through), px[i].a);
    }
}

void Sculpture(std::vector<Rgba>& px, int width, int height, const PatternImage& pattern, const ReliefLight& light)
{
    if (pattern.Empty())
        return;
    std::vector<Rgba> stone(px.size());
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            stone[size_t(y) * width + x] = pattern.px[size_t(y % pattern.height) * pattern.width + x % pattern.width];
    LightRelief(px, width, height, Gray(px), light, &stone);
}

void TextureRelief(std::vector<Rgba>& px, int width, int height, const PatternImage& texture, const ReliefLight& light)
{
    if (texture.Empty())
        return;
    Plane relief(px.size());
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            relief[size_t(y) * width + x] = Luma(ToVec(texture.px[size_t(y % texture.height) * texture.width + x % texture.width]));
    LightRelief(px, width, height, std::move(relief), light);
}

void Tiles(std::vector<Rgba>& px, int width, int height, int shape, int angularity, int tileSize, int border, const ReliefLight& light)
{
    const float size = float(std::clamp(tileSize, 2, 200)), bevel = float(std::clamp(border, 0, 50));
    const float sharp = float(std::clamp(angularity, 0, 100)) / 100;
    Plane relief(px.size());
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float fx = float(x) + 0.5f, fy = float(y) + 0.5f;
            float d; // to the tile's edge
            if (shape == 1) {
                // Flat-topped hexagons, size across their corners: the nearest centre's.
                const float r = size / 2, step = 1.5f * r, rowH = kSqrt3 * r;
                const int c0 = int(std::floor(fx / step));
                d = -1e9f;
                for (int c = c0 - 1; c <= c0 + 1; ++c) {
                    const float off = Mod(c, 2) ? rowH / 2 : 0;
                    const int r0 = int(std::floor((fy - off) / rowH));
                    for (int row = r0 - 1; row <= r0 + 1; ++row) {
                        const float px0 = std::abs(fx - float(c) * step), py0 = std::abs(fy - (float(row) * rowH + off));
                        d = std::max(d, kSqrt3 / 2 * r - std::max(py0, px0 * kSqrt3 / 2 + py0 / 2));
                    }
                }
            } else if (shape == 2) {
                // Triangles: three families of lines, 60 degrees apart.
                const float spacing = size * kSqrt3 / 2;
                d = 1e9f;
                for (const auto& [nx, ny] : {std::pair{0.f, 1.f}, {kSqrt3 / 2, 0.5f}, {-kSqrt3 / 2, 0.5f}}) {
                    const float t = (fx * nx + fy * ny) / spacing, f = t - std::floor(t);
                    d = std::min(d, std::min(f, 1 - f) * spacing);
                }
            } else {
                int i, j;
                float fu, fv;
                d = CellEdge(fx, fy, size, size, i, j, fu, fv);
            }
            // Up from the joint over the border: rounded, or straight when angular.
            const float t = bevel > 0 ? std::clamp(d / bevel, 0.f, 1.f) : (d > 0.5f ? 1.f : 0.f);
            const float rounded = std::sqrt(std::max(0.f, 1 - (1 - t) * (1 - t)));
            // Every tile rises the same height: a narrow border is a steep joint.
            relief[size_t(y) * width + x] = (rounded + (t - rounded) * sharp) * 10;
        }
    LightRelief(px, width, height, std::move(relief), light);
}

void Weave(std::vector<Rgba>& px, int width, int height, int gap, int strandWidth, int opacity, Rgba weaveColor, Rgba gapColor, bool fillGaps)
{
    const int strand = std::clamp(strandWidth, 1, 200), period = strand + std::clamp(gap, 0, 200);
    const float alpha = float(std::clamp(opacity, 0, 100)) / 100;
    const Vec3 edge = ToVec(weaveColor), hole = ToVec(gapColor);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            Rgba& p = px[size_t(y) * width + x];
            const int mx = Mod(x, period), my = Mod(y, period);
            const bool across = my < strand, down = mx < strand;
            if (!across && !down) {
                if (fillGaps)
                    p = ToRgba(hole, p.a);
                continue;
            }
            // Where they cross, over and under in turn.
            const bool acrossOnTop = across && (!down || Mod(x / period + y / period, 2) == 0);
            const float t = (float(acrossOnTop ? my : mx) + 0.5f) / float(strand);
            // Round strands: their sides shaded into the weave colour.
            const float shade = std::pow(1 - std::sin(kPi * t), 1.5f);
            p = ToRgba(Mix(ToVec(p), edge, shade * alpha), p.a);
        }
}

} // namespace pictur::doc
