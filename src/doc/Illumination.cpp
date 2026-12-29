// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Illumination.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace pictur::doc {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

uint8_t U8(float v) { return uint8_t(std::clamp(v * 255.f + 0.5f, 0.f, 255.f)); }

// lowbias32 (Chris Wellons, public domain).
float Random(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return float(x >> 8) / 16777216.f;
}

// Smooth value noise around a circle: 'cells' random values joined by cosine steps, t in turns.
float CircleNoise(float t, int cells, uint32_t seed)
{
    const float f = (t - std::floor(t)) * float(cells);
    const int i = int(f) % cells, j = (i + 1) % cells;
    const float u = f - std::floor(f), s = (1 - std::cos(u * kPi)) / 2;
    const float a = Random(uint32_t(i) * 2654435761U + seed), b = Random(uint32_t(j) * 2654435761U + seed);
    return a + (b - a) * s;
}

float Smoothstep(float e0, float e1, float x)
{
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

} // namespace

void Sunburst(std::vector<Rgba>& px, int width, int height, const SunburstSettings& s)
{
    if (width < 1 || height < 1)
        return;
    const float diag = std::hypot(float(width), float(height));
    const float cx = float(std::clamp(s.x, 0, 100)) / 100 * float(width), cy = float(std::clamp(s.y, 0, 100)) / 100 * float(height);
    const float spot = float(std::clamp(s.spot, 0, 100)) / 100, rays = float(std::clamp(s.rayBrightness, 0, 100)) / 100;
    const float circles = float(std::clamp(s.circleBrightness, 0, 100)) / 100;
    const int cells = 4 + std::clamp(s.rayDensity, 1, 100) * 2;
    const float lr = s.color.r / 255.f, lg = s.color.g / 255.f, lb = s.color.b / 255.f;
    // Flare ghosts: discs along the line from the spot through the middle, as a lens reflects them.
    struct Ghost {
        float x, y, radius, strength;
    };
    const float mx = float(width) / 2, my = float(height) / 2;
    const Ghost ghosts[] = {{cx + (mx - cx) * 1.35f, cy + (my - cy) * 1.35f, 0.025f * diag, 0.18f},
        {cx + (mx - cx) * 1.7f, cy + (my - cy) * 1.7f, 0.05f * diag, 0.10f}, {cx + (mx - cx) * 2.2f, cy + (my - cy) * 2.2f, 0.016f * diag, 0.22f}};
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float dx = float(x) + 0.5f - cx, dy = float(y) + 0.5f - cy;
            const float r = std::sqrt(dx * dx + dy * dy) / diag;
            // The spot: a bright core in a wide halo.
            float light = spot * (std::exp(-(r / 0.035f) * (r / 0.035f)) + 0.45f * std::exp(-r / 0.12f));
            // Rays: thin streaks of random strength, fading outwards.
            const float t = std::atan2(dy, dx) / (2 * kPi);
            const float n = CircleNoise(t, cells, 17) * 0.7f + CircleNoise(t, cells * 3, 29) * 0.3f;
            light += rays * std::pow(n, 4.f) * 1.6f * std::exp(-r * 2.5f) * Smoothstep(0, 0.02f, r);
            // A thin ring around the spot, and the ghosts.
            const float ring = (r - 0.3f) / 0.008f;
            light += circles * 0.25f * std::exp(-ring * ring);
            for (const Ghost& g : ghosts) {
                const float d = std::hypot(float(x) + 0.5f - g.x, float(y) + 0.5f - g.y) / g.radius;
                light += circles * g.strength * (1 - Smoothstep(0.85f, 1.f, d)) * (0.6f + 0.4f * d);
            }
            Rgba& p = px[size_t(y) * width + x];
            // Screen: light only brightens.
            auto screen = [&](uint8_t c, float l) { return U8(1 - (1 - c / 255.f) * (1 - std::min(1.f, l))); };
            p = {screen(p.r, light * lr), screen(p.g, light * lg), screen(p.b, light * lb), p.a};
        }
}

void Lights(std::vector<Rgba>& px, int width, int height, int darkness, const LightSet& lights)
{
    if (width < 1 || height < 1)
        return;
    const float base = 1 - float(std::clamp(darkness, 0, 100)) / 100;
    const float halfDiag = std::hypot(float(width), float(height)) / 2;
    struct Beam {
        float x, y, dx, dy, cosOuter, cosInner, reachAlong, reachAcross, strength, r, g, b;
    };
    std::vector<Beam> beams;
    for (const LightSource& l : lights) {
        if (!l.on || l.intensity <= 0)
            continue;
        Beam b;
        b.x = float(width) / 2 * (1 + float(std::clamp(l.x, -100, 100)) / 100);
        b.y = float(height) / 2 * (1 + float(std::clamp(l.y, -100, 100)) / 100);
        const float a = float(l.direction) * kPi / 180;
        b.dx = std::sin(a);
        b.dy = -std::cos(a);
        // The beam's edge: smoothness widens the soft band inside the cone.
        const float cone = float(std::clamp(l.cone, 1, 89)) * kPi / 180;
        const float soft = std::max(0.02f, float(std::clamp(l.smoothness, 0, 100)) / 100) * cone;
        b.cosOuter = std::cos(cone);
        b.cosInner = std::cos(std::max(0.f, cone - soft));
        const float reach = float(std::clamp(l.scale, 1, 100)) / 10 * halfDiag;
        const float stretch = std::exp2(float(std::clamp(l.asymmetry, 0, 1000) - 500) / 250);
        b.reachAlong = reach * std::sqrt(stretch);
        b.reachAcross = reach / std::sqrt(stretch);
        b.strength = float(std::clamp(l.intensity, 0, 100)) / 100 * 3;
        b.r = l.color.r / 255.f;
        b.g = l.color.g / 255.f;
        b.b = l.color.b / 255.f;
        beams.push_back(b);
    }
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            float lr = base, lg = base, lb = base;
            for (const Beam& b : beams) {
                const float vx = float(x) + 0.5f - b.x, vy = float(y) + 0.5f - b.y;
                const float along = vx * b.dx + vy * b.dy, across = vx * b.dy - vy * b.dx;
                const float dist = std::sqrt(vx * vx + vy * vy);
                if (along <= 0 || dist <= 0)
                    continue;
                const float inCone = Smoothstep(b.cosOuter, b.cosInner, along / dist);
                if (inCone <= 0)
                    continue;
                // Inverse-square falloff, softened so the light's own spot does not blow up.
                const float u = along / b.reachAlong, v = across / b.reachAcross;
                const float fall = 1 / (1 + 4 * (u * u + v * v));
                const float k = b.strength * inCone * fall;
                lr += k * b.r;
                lg += k * b.g;
                lb += k * b.b;
            }
            Rgba& p = px[size_t(y) * width + x];
            // Lit colours, and a little of the light itself where it is strong (overexposed white).
            auto lit = [](uint8_t c, float l) {
                const float v = c / 255.f * l;
                return U8(v + std::max(0.f, l - 1) * 0.25f);
            };
            p = {lit(p.r, lr), lit(p.g, lg), lit(p.b, lb), p.a};
        }
}

} // namespace pictur::doc
