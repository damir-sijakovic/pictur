// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Wood.hpp"

#include "doc/EffectKit.hpp"
#include "doc/Filter.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

using namespace kit;

const char* WoodPresetName(int index)
{
    static const char* const names[kWoodPresets] = {"Pine", "Knotty Pine", "Oak", "Maple", "Cherry", "Walnut", "Mahogany", "Ebony", "Cedar",
        "Floor Boards", "Deck Boards", "Driftwood", "Oak Laminate", "Light Oak", "Grey Laminate", "Smoked Oak", "Dark Walnut", "Weathered Grey"};
    return names[std::clamp(index, 0, kWoodPresets - 1)];
}

WoodSettings WoodPreset(int index)
{
    auto c = [](unsigned rgb) { return Rgba{uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), 255}; };
    WoodSettings s;
    // The natural laminates: long boards lying across, calm rings, fine pores, each board its own.
    auto laminate = [&](unsigned pulp, unsigned bark, int variation) {
        s.style = 1, s.pulp = c(pulp), s.bark = c(bark), s.orientation = 0;
        s.ringThickness = 8, s.cutOffset = 22, s.variation = 18, s.roughness = 35, s.contrast = 8;
        s.grainSize = 30, s.grainAspect = 14, s.grainDensity = 70, s.grainOpacity = 45;
        s.knots = 1, s.knotSize = 6;
        s.panels = true, s.boardLength = 720, s.boardWidth = 120, s.darkenSeams = 30, s.boardVariation = variation + 10;
    };
    switch (index) {
    default: // Pine: the defaults
        break;
    case 1: // Knotty Pine
        s.ringThickness = 12, s.cutOffset = 80, s.variation = 40, s.knots = 3, s.knotSize = 24, s.grainOpacity = 55;
        break;
    case 2: // Oak: open, coarse grain
        s.pulp = c(0xD9B07A), s.bark = c(0xA8763F), s.ringThickness = 18, s.cutOffset = 55, s.variation = 25, s.roughness = 30;
        s.contrast = 15, s.grainSize = 60, s.grainAspect = 10, s.grainDensity = 60, s.grainOpacity = 60;
        break;
    case 3: // Maple: pale and fine
        s.pulp = c(0xF3E2C2), s.bark = c(0xDDBE8E), s.ringThickness = 10, s.cutOffset = 40, s.variation = 35, s.contrast = 35;
        s.grainSize = 25, s.grainOpacity = 30;
        break;
    case 4: // Cherry
        s.pulp = c(0xD98A4A), s.bark = c(0x8C3A1E), s.ringThickness = 12, s.cutOffset = 70, s.variation = 55, s.roughness = 30;
        s.contrast = 10, s.grainSize = 35, s.grainAspect = 8, s.grainDensity = 55, s.grainOpacity = 30;
        break;
    case 5: // Walnut
        s.pulp = c(0x9C6A45), s.bark = c(0x4E2F1E), s.ringThickness = 14, s.cutOffset = 75, s.variation = 20, s.roughness = 30;
        s.contrast = 20, s.grainSize = 60, s.grainAspect = 8, s.grainDensity = 50, s.grainOpacity = 45;
        break;
    case 6: // Mahogany
        s.pulp = c(0xB5573A), s.bark = c(0x6B2516), s.ringThickness = 9, s.cutOffset = 30, s.variation = 15, s.roughness = 20;
        s.contrast = 30, s.grainSize = 30, s.grainAspect = 14, s.grainDensity = 70, s.grainOpacity = 40;
        break;
    case 7: // Ebony: nearly black
        s.pulp = c(0x3A2E28), s.bark = c(0x120D0B), s.ringThickness = 7, s.cutOffset = 25, s.variation = 40, s.contrast = 20;
        s.grainSize = 20, s.grainOpacity = 35;
        break;
    case 8: // Cedar: reddish with pale streaks
        s.pulp = c(0xE0A27A), s.bark = c(0xA2512F), s.ringThickness = 11, s.cutOffset = 65, s.variation = 45, s.roughness = 25;
        s.contrast = 30, s.grainOpacity = 40;
        break;
    case 9: // Floor Boards
        s.pulp = c(0xE2B57E), s.bark = c(0xB07A42), s.ringThickness = 10, s.cutOffset = 70, s.variation = 35, s.panels = true;
        s.boardLength = 360, s.boardWidth = 60, s.darkenSeams = 55, s.boardVariation = 50;
        break;
    case 10: // Deck Boards: weathered grey
        s.pulp = c(0xBDB3AA), s.bark = c(0x7C736B), s.ringThickness = 16, s.cutOffset = 50, s.variation = 40, s.roughness = 80;
        s.grainAspect = 12, s.grainDensity = 60, s.grainOpacity = 55, s.panels = true, s.boardLength = 520, s.boardWidth = 90;
        s.darkenSeams = 80, s.boardVariation = 35;
        break;
    case 11: // Driftwood: bleached, deeply grained
        s.pulp = c(0xD6CEC2), s.bark = c(0x8F877C), s.ringThickness = 15, s.cutOffset = 35, s.variation = 60, s.roughness = 60;
        s.contrast = 10, s.grainSize = 70, s.grainAspect = 14, s.grainDensity = 65, s.grainOpacity = 70;
        break;
    case 12: // Oak Laminate: warm honey oak
        laminate(0xC8A070, 0x9C7448, 25);
        break;
    case 13: // Light Oak
        laminate(0xD8BB94, 0xB0906A, 30);
        break;
    case 14: // Grey Laminate
        laminate(0xA9A6A2, 0x6E6A66, 35);
        break;
    case 15: // Smoked Oak: brown with a red cast
        laminate(0x8A6352, 0x5A3C30, 30);
        break;
    case 16: // Dark Walnut
        laminate(0x5C4842, 0x2E2421, 35);
        break;
    case 17: // Weathered Grey: pale, streaky
        laminate(0xB9B2A8, 0x837A70, 40);
        s.grainOpacity = 60, s.roughness = 55;
        break;
    }
    return s;
}

void Wood(std::vector<Rgba>& px, int width, int height, const IRect& area0, const std::vector<uint8_t>& mask, const WoodSettings& s, float scale)
{
    const IRect area = area0.Intersect({0, 0, width, height});
    if (area.Empty() || px.size() != size_t(width) * height)
        return;
    const float k = std::max(1e-3f, scale);
    const float T = std::max(1.f, s.ringThickness * k);
    const float cx = float(area.x0 + area.x1) / 2, cy = float(area.y0 + area.y1) / 2;
    // The grain's direction (90: up and down) and across it; a seamless tile keeps to right angles.
    int orientation = ((s.orientation % 360) + 360) % 360;
    if (s.tile)
        orientation = (int(std::lround(orientation / 90.0)) * 90) % 360;
    const float th = float(orientation) * std::numbers::pi_v<float> / 180;
    float ax = std::cos(th), ay = -std::sin(th), nx = std::sin(th), ny = std::cos(th);
    if (s.tile) {
        ax = std::round(ax), ay = std::round(ay), nx = std::round(nx), ny = std::round(ny);
    }
    // The area measured across and along the grain.
    const float spanU = std::abs(float(area.W()) * nx) + std::abs(float(area.H()) * ny), spanV = std::abs(float(area.W()) * ax) + std::abs(float(area.H()) * ay);
    // The trunk tilts against the cut: 0 along it (stripes), a little (long arches), 100 steeply (ellipses).
    const float cut = float(std::clamp(s.cutOffset, 0, 100)) / 100;
    const float phi = cut * cut * 40 * std::numbers::pi_v<float> / 180;
    const float tc = std::cos(phi), ts = std::sin(phi);
    const float variation = float(std::clamp(s.variation, 0, 100)) / 100, rough = float(std::clamp(s.roughness, 0, 100)) / 100;
    const float contrast = float(std::clamp(s.contrast, 0, 100)) / 100;
    const float grainSize = 1 + float(std::clamp(s.grainSize, 0, 100)) / 100 * 8 * k;
    const float grainAspect = float(std::clamp(s.grainAspect, 1, 20));
    const float grainThreshold = 0.82f - 0.42f * float(std::clamp(s.grainDensity, 0, 100)) / 100;
    const float grainOpacity = float(std::clamp(s.grainOpacity, 0, 100)) / 100;
    const float seams = float(std::clamp(s.darkenSeams, 0, 100)) / 100, boardVar = float(std::clamp(s.boardVariation, 0, 100)) / 100;
    const bool natural = s.style == 1;
    const Vec3 pulp = ToVec(s.pulp), bark = ToVec(s.bark);
    const uint32_t seed = s.seed * 2654435761u;
    const float knotChance = float(std::clamp(s.knots, 0, 10));

    // The boards: one over the whole area without panels; tiled, a whole number of them across and along.
    float bw = spanU, bl = spanV;
    int rowsN = 0, colsN = 0;
    if (s.panels) {
        bw = std::max(4.f, s.boardWidth * k), bl = std::max(8.f, s.boardLength * k);
        if (s.tile) {
            rowsN = std::max(1, int(std::lround(spanU / bw))), colsN = std::max(1, int(std::lround(spanV / bl)));
            bw = spanU / float(rowsN), bl = spanV / float(colsN);
        }
    }
    auto wrap = [](int i, int n) { return n > 0 ? ((i % n) + n) % n : i; };

    // Smooth noise in octaves; rougher keeps more of the fine ones.
    auto fbm = [&](float x, float y, uint32_t sd, int octaves, float persistence) {
        float v = 0, a = 1, f = 1, total = 0;
        for (int o = 0; o < octaves; ++o, a *= persistence, f *= 2.03f) {
            v += a * ValueNoise(x * f, y * f, sd + uint32_t(o) * 97);
            total += a;
        }
        return v / total;
    };
    const float persistence = 0.3f + 0.45f * rough;

    // One board's wood at (lu, lv): across from its edge and along from its start, in its own coordinates.
    auto board = [&](float lu, float lv, int row, int col) {
        const uint32_t bs = seed + uint32_t(row * 7919 + col * 104729);
        // The trunk's middle: near the board's middle line, a few rings below its face; its own stretch of the log.
        const float across = lu - bw / 2 - (Random(row, col, bs + 11) - 0.5f) * std::min(bw, T * 8);
        const float along = lv - bl / 2 + (Random(row, col, bs + 17) - 0.5f) * T * 40;
        const float depth = T * (2 + 6 * Random(row, col, bs + 13));
        // Distance from the trunk's middle line (tilted by the cut) to this point of the board's face.
        const float axial = along * tc + depth * ts;
        const float pv = along - axial * tc, pz = depth - axial * ts;
        float r = std::sqrt(across * across + pv * pv + pz * pz);
        // Wavy rings: noise stretched along the grain.
        const float warp = variation * T * 3 * (fbm(along / (T * 14), across / (T * 3.5f), bs + 23, 2 + int(rough * 3), persistence) - 0.5f) * 2;
        r += warp;
        // Knots: as many as asked over the whole wood; with boards, half that many in a board on average.
        float knot = 0, knotRing = 0;
        for (int i = 0; i < 10; ++i) {
            if (s.panels ? Random(i, row * 131 + col, bs + 50) * 20 >= knotChance : float(i) >= knotChance)
                continue;
            const float size = std::max(2.f, s.knotSize * k) * (0.7f + 0.6f * Random(i, row, bs + 53));
            const float ku = (lu - Random(i, col, bs + 51) * bw) / size, kv = (lv - Random(i, row, bs + 52) * bl) / (size * 1.35f);
            const float d2 = ku * ku + kv * kv;
            r += size * 1.6f * std::exp(-d2 / 4);
            if (d2 < 1.6f) {
                const float d = std::sqrt(d2);
                const float core = 1 - Smoothstep(0.6f, 1.0f, d);
                if (core > knot) {
                    knot = core;
                    knotRing = std::fmod(d * size / std::max(1.5f, T * 0.3f), 1.f);
                }
            }
        }
        const float t = r / T - std::floor(r / T);
        Vec3 c;
        if (natural) {
            // Natural: the wood darkens a little through each year, then a narrow latewood line.
            const Vec3 early = Mix(pulp, Mix(pulp, bark, 0.35f), t * 0.6f);
            const float late = Smoothstep(0.62f, 0.9f, t) * (1 - Smoothstep(0.95f, 1.f, t));
            c = Mix(early, bark, late * 0.55f);
            // Fine pores: thin lines along the wood, bending with the rings.
            const float pw = std::max(0.7f, 1.1f * k), pl = 30 * k * grainAspect / 6;
            const float pore = Smoothstep(0.62f, 0.86f, ValueNoise((across + warp * 0.6f) / pw, along / pl, bs + 71));
            c = Mix(c, {bark.r * 0.6f, bark.g * 0.6f, bark.b * 0.6f}, pore * grainOpacity * 0.45f);
            // Long streaky bands along the wood, and soft mottling over the board.
            const float band = (fbm(across / (T * 1.5f), along / (T * 80), bs + 81, 3, 0.55f) - 0.5f) * 0.35f;
            const float mottle = (fbm(across / (T * 10), along / (T * 120), bs + 61, 3, 0.5f) - 0.5f) * 0.25f;
            c = {c.r * (1 + band + mottle), c.g * (1 + band + mottle), c.b * (1 + band + mottle)};
        } else {
            // Classic: light pulp darkening to the bark colour, a soft edge.
            const float dark = std::pow(t, 2.4f) * (1 - Smoothstep(0.92f, 1.f, t));
            c = Mix(pulp, bark, dark);
        }
        // A bright start to each ring (contrast).
        c = Mix(c, {1, 1, 1}, contrast * std::pow(1 - t, 7.f) * 0.45f);
        // Grain streaks along the wood: thin and long.
        const float g = fbm(across / (grainSize * 0.45f), along / (grainSize * grainAspect * 2), bs + 31, 3, 0.5f);
        const float streak = Smoothstep(grainThreshold, grainThreshold + 0.06f, g);
        c = Mix(c, {bark.r * 0.55f, bark.g * 0.55f, bark.b * 0.55f}, streak * grainOpacity * (natural ? 0.5f : 0.75f));
        // Knots: dark, with rings of their own.
        if (knot > 0)
            c = Mix(c, {bark.r * (0.45f + 0.25f * knotRing), bark.g * (0.4f + 0.2f * knotRing), bark.b * (0.38f + 0.2f * knotRing)}, knot * 0.9f);
        // The board's own tint.
        if (s.panels) {
            const float lift = 1 + (Random(row, col, bs + 41) - 0.5f) * boardVar * 0.5f;
            const float warm = (Random(row, col, bs + 43) - 0.5f) * boardVar * 0.12f;
            c = {c.r * lift * (1 + warm), c.g * lift, c.b * lift * (1 - warm)};
        }
        return c;
    };

    // Where a point lies: its board, and its place in it (u0 across and v0 along, from the area's corner).
    auto at = [&](float u0, float v0, float& seam) {
        if (!s.panels) {
            seam = 1e9f;
            return board(u0, v0, 0, 0);
        }
        const int bi = int(std::floor(u0 / bw));
        const int row = wrap(bi, rowsN);
        const float lu = u0 - float(bi) * bw;
        // The rows' ends staggered (hashed twice: neighbouring rows must not line up into steps).
        const float vs = v0 + float(Hash(Hash(uint32_t(row) + 0x9E3779B9u) ^ seed) >> 8) / 16777216.f * bl;
        const int bj = int(std::floor(vs / bl));
        const int col = wrap(bj, colsN);
        const float lv = vs - float(bj) * bl;
        seam = std::min(std::min(lu, bw - lu), std::min(lv, bl - lv));
        return board(lu, lv, row, col);
    };
    // Without boards a tile fades its far edges into the near ones (the picture just past them).
    const float bandU = spanU * 0.15f, bandV = spanV * 0.15f;

    ParallelRows(area.H(), [&](int r0, int r1) {
        for (int y = area.y0 + r0; y < area.y0 + r1; ++y)
            for (int x = area.x0; x < area.x1; ++x) {
                const size_t i = size_t(y) * width + x;
                const float m = mask.empty() ? 1.f : mask[i] / 255.f;
                if (m <= 0)
                    continue;
                const float px0 = float(x) + 0.5f - cx, py0 = float(y) + 0.5f - cy;
                const float u0 = px0 * nx + py0 * ny + spanU / 2, v0 = px0 * ax + py0 * ay + spanV / 2;
                float seam;
                Vec3 c = at(u0, v0, seam);
                if (s.tile && !s.panels) {
                    const float a = Smoothstep(spanU - bandU, spanU, u0), b = Smoothstep(spanV - bandV, spanV, v0);
                    float unused;
                    if (a > 0)
                        c = Mix(c, at(u0 - spanU, v0, unused), a);
                    if (b > 0) {
                        Vec3 c2 = at(u0, v0 - spanV, unused);
                        if (a > 0)
                            c2 = Mix(c2, at(u0 - spanU, v0 - spanV, unused), a);
                        c = Mix(c, c2, b);
                    }
                }
                // The seams between boards.
                if (s.panels) {
                    const float edge = 1 - Smoothstep(0.f, (natural ? 1.1f : 1.6f) * std::max(1.f, k), seam);
                    const float dk = 1 - (natural ? 0.6f : 0.75f) * seams * edge;
                    c = {c.r * dk, c.g * dk, c.b * dk};
                }
                const Vec3 under = ToVec(px[i]);
                px[i] = ToRgba(Mix(under, c, m), uint8_t(std::lround(px[i].a + (255 - px[i].a) * m)));
            }
    });
}

IRect WoodLayer(Document& doc, const std::vector<Rgba>& original, const WoodSettings& s)
{
    std::vector<Rgba> result = original;
    const IRect area = doc.HasSelection() ? doc.EditArea() : doc.Bounds();
    Wood(result, doc.Width(), doc.Height(), area, doc.HasSelection() ? doc.SelectionMask() : std::vector<uint8_t>{}, s);
    Layer& layer = doc.Current();
    if (layer.lockAlpha)
        for (size_t i = 0; i < result.size(); ++i)
            result[i].a = original[i].a;
    layer.px = std::move(result);
    doc.Invalidate(area);
    return area;
}

} // namespace pictur::doc
