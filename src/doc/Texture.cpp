#include "doc/Texture.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

TextureMask::TextureMask(const PatternImage& image, int strength) : width_(image.width), height_(image.height)
{
    const double k = std::clamp(strength, 0, 200) / 100.0;
    value_.resize(image.px.size());
    for (size_t i = 0; i < image.px.size(); ++i) {
        const Rgba& p = image.px[i];
        const double lum = 0.299 * p.r + 0.587 * p.g + 0.114 * p.b;
        value_[i] = uint8_t(std::clamp(std::lround(255 - k * (255 - lum)), 0L, 255L));
    }
}

float TextureMask::At(int x, int y) const
{
    if (Empty())
        return 1.f;
    x %= width_;
    y %= height_;
    if (x < 0)
        x += width_;
    if (y < 0)
        y += height_;
    return value_[size_t(y) * width_ + x] / 255.f;
}

} // namespace pictur::doc
