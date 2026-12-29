// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Layer blend modes, in Paint Shop Pro's order.

#include <array>
#include <cstdint>

namespace pictur::doc {

enum class BlendMode : uint8_t {
    Normal,
    Darken,
    Lighten,
    Hue,
    Saturation,
    Color,
    Luminance,
    Multiply,
    Screen,
    Dissolve,
    Overlay,
    HardLight,
    SoftLight,
    Difference,
    Dodge,
    Burn,
    Exclusion,
    GrainExtract, // GIMP's: below - layer + 0.5 (the layer's texture taken out of what lies below)
};

constexpr int kBlendModeCount = 18;

const char* BlendModeName(BlendMode mode);

// Blends source colour s over backdrop b (0..1 per channel) and returns the mixed colour B(b, s),
// before alpha compositing.
std::array<float, 3> BlendColor(BlendMode mode, const std::array<float, 3>& b, const std::array<float, 3>& s);

} // namespace pictur::doc
