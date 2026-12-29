// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
// Plaid Generator: reimplemented in C++ from the Tartan Plaid Generator by &Toc (https://codepen.io/ol-ivier), MIT
// licence, based on Niall's original (https://codepen.io/niallains/pen/ExEOmdJ).
#include "doc/Plaid.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pictur::doc {

namespace {

constexpr int kHalf = 25;              // the sett: places across half a tile
constexpr int kMirror = (kHalf - 1) * 2; // a place p is repeated at kMirror - p
constexpr int kTile = kHalf * 2;       // places across the whole tile

struct Band {
    bool vertical;
    int place;
    Rgba color;
};

Rgba Mix(Rgba a, Rgba b, float t) // t of a, the rest of b
{
    auto m = [&](uint8_t x, uint8_t y) { return uint8_t(std::lround(x * t + y * (1 - t))); };
    return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255};
}

} // namespace

void GeneratePlaid(std::vector<Rgba>& px, int w, int h, const PlaidSettings& s)
{
    if (w <= 0 || h <= 0 || px.size() != size_t(w) * h)
        return;
    std::vector<Rgba> colors = s.colors;
    if (colors.empty())
        colors.push_back({0, 0, 0, 255});
    for (Rgba& c : colors)
        c.a = 255;
    const int B = std::clamp(s.thread, 1, 200);
    const int density = std::clamp(s.density, 0, 10);
    // The same linear congruential generator as the original (modulus 2^31).
    uint64_t state = s.seed;
    auto randInt = [&](int max) {
        state = (1103515245ull * state + 12345ull) % 0x80000000ull;
        return int((uint64_t(max) * state) / 0x80000000ull);
    };
    auto randColor = [&] { return colors[size_t(randInt(int(colors.size())))]; };
    // The stripes: colour, first place, width in places.
    struct Line {
        Rgba color;
        int place, width;
    };
    std::vector<Line> lines;
    int place = 4 + randInt(6);
    while (place < kHalf) {
        int width = randInt(4);
        width = std::min(width, kHalf - place);
        if (randInt(10) < density)
            lines.push_back({randColor(), place, width});
        place += width;
    }
    const Rgba ground = randColor();
    // The bands, topmost first: each place of a stripe across, then down (a little mixed with the ground), then the
    // same at the mirrored place.
    std::vector<Band> bands;
    for (const Line& l : lines)
        for (int p = l.place; p < l.place + l.width; ++p) {
            bands.push_back({false, p, l.color});
            bands.push_back({true, p, Mix(l.color, ground, 0.75f)});
            bands.push_back({false, kMirror - p, l.color});
            bands.push_back({true, kMirror - p, l.color});
        }
    // The bands at each place, across and down, topmost first.
    std::vector<std::vector<int>> across(kTile), down(kTile);
    for (int i = 0; i < int(bands.size()); ++i)
        (bands[size_t(i)].vertical ? down : across)[size_t(bands[size_t(i)].place)].push_back(i);
    const int tile = B * kTile;
    // The twill: in each B x B cell, a 45 degree band pattern (on, off, on) along the diagonal from the bottom left;
    // where a band is off, the one under it (or the ground) shows.
    std::vector<uint8_t> twill(size_t(B) * B);
    for (int y = 0; y < B; ++y)
        for (int x = 0; x < B; ++x) {
            const float t = ((x + 0.5f) + (B - (y + 0.5f))) / std::sqrt(2.f);
            twill[size_t(y) * B + x] = !s.twill || t < B / 3.f || (t >= B * 2 / 3.f && t < B);
        }
    for (int y = 0; y < h; ++y) {
        const int ty = y % tile, ly = ty % B;
        const std::vector<int>& a = across[size_t(ty / B)];
        for (int x = 0; x < w; ++x) {
            const int tx = x % tile;
            // Across, the cells start half a thread in.
            int best = int(bands.size());
            if (!a.empty()) {
                const int lx = ((tx - B / 2) % B + B) % B;
                if (twill[size_t(ly) * B + lx])
                    best = a.front();
            }
            const int lx = tx % B;
            if (twill[size_t(ly) * B + lx])
                for (int i : down[size_t(tx / B)])
                    if (i < best) {
                        best = i;
                        break;
                    }
            px[size_t(y) * w + x] = best < int(bands.size()) ? bands[size_t(best)].color : ground;
        }
    }
}

} // namespace pictur::doc
