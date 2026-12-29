// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Channels.hpp"

#include "doc/Palette.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

std::vector<SplitChannel> SplitChannels(Document& doc, ChannelSpace space)
{
    static const char* const names[3][4] = {{"Red", "Green", "Blue", nullptr}, {"Hue", "Saturation", "Lightness", nullptr},
        {"Cyan", "Magenta", "Yellow", "Black"}};
    const int w = doc.Width(), h = doc.Height();
    const int count = space == ChannelSpace::Cmyk ? 4 : 3;
    std::vector<std::vector<uint8_t>> planes(size_t(count), std::vector<uint8_t>(size_t(w) * h));
    const std::vector<Rgba>& merged = doc.Composite();
    for (size_t i = 0; i < merged.size() && i < planes[0].size(); ++i) {
        // Over white.
        const Rgba p = merged[i];
        auto over = [&](uint8_t c) { return (c * p.a + 255 * (255 - p.a) + 127) / 255; };
        const int r = over(p.r), g = over(p.g), b = over(p.b);
        int v[4] = {r, g, b, 0};
        if (space == ChannelSpace::Hsl) {
            const int mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
            const float l = (mx + mn) / 510.f;
            float hue = 0, sat = 0;
            if (d > 0) {
                sat = d / 255.f / (1 - std::abs(2 * l - 1));
                hue = mx == r ? std::fmod(float(g - b) / d + 6, 6.f) : mx == g ? float(b - r) / d + 2 : float(r - g) / d + 4;
            }
            v[0] = int(std::lround(hue / 6 * 255)) % 256;
            v[1] = int(std::lround(std::clamp(sat, 0.f, 1.f) * 255));
            v[2] = int(std::lround(l * 255));
        } else if (space == ChannelSpace::Cmyk) {
            const int k = 255 - std::max({r, g, b});
            for (int c = 0; c < 3; ++c)
                v[c] = k == 255 ? 0 : int(std::lround(255.0 * (255 - (c == 0 ? r : c == 1 ? g : b) - k) / (255 - k)));
            v[3] = k;
        }
        for (int c = 0; c < count; ++c)
            planes[size_t(c)][i] = uint8_t(std::clamp(v[c], 0, 255));
    }
    std::vector<SplitChannel> out;
    for (int c = 0; c < count; ++c) {
        auto image = std::make_unique<Document>(w, h, false, 0xFFFFFF);
        std::vector<Rgba>& px = image->Layers()[0].px;
        for (size_t i = 0; i < px.size(); ++i) {
            const uint8_t g = planes[size_t(c)][i];
            px[i] = {g, g, g, 255};
        }
        image->colorMode = ColorMode::Greyscale;
        image->palette = GreyPalette();
        image->Invalidate(image->Bounds());
        out.push_back({names[int(space)][c], std::move(image)});
    }
    return out;
}

} // namespace pictur::doc
