// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/EdgeEffects.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

void ApplyEdgeEffect(std::vector<Rgba>& px, int width, int height, EdgeEffect effect)
{
    if (width < 1 || height < 1)
        return;
    const std::vector<Rgba> src = px;
    auto at = [&](int x, int y, int c) {
        const Rgba& p = src[size_t(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)];
        return float(c == 0 ? p.r : c == 1 ? p.g : p.b);
    };
    auto u8 = [](float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            float out[3];
            for (int c = 0; c < 3; ++c) {
                switch (effect) {
                case EdgeEffect::Dilate:
                case EdgeEffect::Erode: {
                    float v = at(x, y, c);
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                            v = effect == EdgeEffect::Dilate ? std::max(v, at(x + dx, y + dy, c)) : std::min(v, at(x + dx, y + dy, c));
                    out[c] = v;
                    break;
                }
                case EdgeEffect::Enhance:
                case EdgeEffect::EnhanceMore: {
                    // Unsharp masking against the 8 neighbours' mean.
                    float sum = 0;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                            if (dx || dy)
                                sum += at(x + dx, y + dy, c);
                    const float v = at(x, y, c), k = effect == EdgeEffect::Enhance ? 1.f : 2.5f;
                    out[c] = v + (v - sum / 8) * k;
                    break;
                }
                default: {
                    // Sobel: gx across the row (vertical edges), gy down the column (horizontal edges).
                    const float gx = at(x + 1, y - 1, c) + 2 * at(x + 1, y, c) + at(x + 1, y + 1, c) - at(x - 1, y - 1, c) - 2 * at(x - 1, y, c) - at(x - 1, y + 1, c);
                    const float gy = at(x - 1, y + 1, c) + 2 * at(x, y + 1, c) + at(x + 1, y + 1, c) - at(x - 1, y - 1, c) - 2 * at(x, y - 1, c) - at(x + 1, y - 1, c);
                    if (effect == EdgeEffect::FindAll)
                        out[c] = std::sqrt(gx * gx + gy * gy) / 2;
                    else if (effect == EdgeEffect::FindHorizontal)
                        out[c] = std::abs(gy) / 2;
                    else if (effect == EdgeEffect::FindVertical)
                        out[c] = std::abs(gx) / 2;
                    else // Trace Contour: where the channel changes strongly, a line of its own value; else white.
                        out[c] = std::sqrt(gx * gx + gy * gy) > 160 ? std::min(at(x, y, c), 160.f) : 255.f;
                    break;
                }
                }
            }
            Rgba& p = px[size_t(y) * width + x];
            p = {u8(out[0]), u8(out[1]), u8(out[2]), p.a};
        }
}

} // namespace pictur::doc
