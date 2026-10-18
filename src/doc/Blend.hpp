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
};

constexpr int kBlendModeCount = 17;

const char* BlendModeName(BlendMode mode);

// Blends source colour s over backdrop b (0..1 per channel) and returns the mixed colour B(b, s),
// before alpha compositing.
std::array<float, 3> BlendColor(BlendMode mode, const std::array<float, 3>& b, const std::array<float, 3>& s);

} // namespace pictur::doc
