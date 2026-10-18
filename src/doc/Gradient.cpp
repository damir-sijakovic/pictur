#include "doc/Gradient.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>

namespace pictur::doc {

Rgba Gradient::At(float p) const
{
    if (stops.empty())
        return {0, 0, 0, 255};
    if (p <= stops.front().position)
        return stops.front().color;
    if (p >= stops.back().position)
        return stops.back().color;
    for (size_t i = 1; i < stops.size(); ++i) {
        const GradientStop& a = stops[i - 1];
        const GradientStop& b = stops[i];
        if (p > b.position)
            continue;
        const float k = b.position > a.position ? (p - a.position) / (b.position - a.position) : 1.f;
        auto ch = [k](uint8_t x, uint8_t y) { return uint8_t(std::lround(x + (y - x) * k)); };
        return {ch(a.color.r, b.color.r), ch(a.color.g, b.color.g), ch(a.color.b, b.color.b), ch(a.color.a, b.color.a)};
    }
    return stops.back().color;
}

GradientFill::GradientFill(const Gradient& gradient, const GradientSettings& settings, const IRect& area) : settings_(settings)
{
    // The table runs from the gradient's last colour (index 0) to its first (255), PSP's "t".
    for (int i = 0; i < 256; ++i)
        table_[size_t(i)] = gradient.At(1 - i / 255.f);

    const float x0 = float(area.x0), y0 = float(area.y0);
    const float w = float(std::max(1, area.W() - 1)), h = float(std::max(1, area.H() - 1));
    if (settings_.style == GradientStyle::Linear) {
        cx_ = x0 + w / 2;
        cy_ = y0 + h / 2;
        const double a = settings_.angle * std::numbers::pi / 180;
        dirX_ = float(-std::sin(a));
        dirY_ = float(std::cos(a));
        halfLength_ = std::max(0.5f, (w * std::abs(dirX_) + h * std::abs(dirY_)) / 2);
    } else {
        cx_ = x0 + w * std::clamp(settings_.centerX, 0, 100) / 100.f;
        cy_ = y0 + h * std::clamp(settings_.centerY, 0, 100) / 100.f;
        halfW_ = std::max(0.5f, std::max(cx_ - x0, x0 + w - cx_));
        halfH_ = std::max(0.5f, std::max(cy_ - y0, y0 + h - cy_));
        radius_ = std::max(0.5f, std::hypot(halfW_, halfH_));
    }
}

float GradientFill::PositionAt(float x, float y) const
{
    const float dx = x - cx_, dy = y - cy_;
    float t = 0; // weight of the first colour: 1 at its end
    switch (settings_.style) {
    case GradientStyle::Linear: t = 0.5f + (dx * dirX_ + dy * dirY_) / (2 * halfLength_); break;
    case GradientStyle::Rectangular: t = 1 - std::max(std::abs(dx) / halfW_, std::abs(dy) / halfH_); break;
    case GradientStyle::Sunburst: t = 1 - std::hypot(dx, dy) / radius_; break;
    case GradientStyle::Radial: {
        // PSP centres the sweep half a pixel right, and straight up is the end of the sweep.
        float deg = float(std::atan2(dx - 0.5f, -dy) * 180 / std::numbers::pi);
        if (deg <= 0)
            deg += 360;
        t = 1 - deg / 360;
        break;
    }
    }
    t = std::clamp(t, 0.f, 1.f);
    if (settings_.repeats > 0) {
        // Bounce back and forth, keeping the first colour's end in place.
        const float u = (1 - t) * float(settings_.repeats + 1);
        const float m = std::fmod(u, 2.f);
        t = 1 - (m <= 1 ? m : 2 - m);
    }
    if (settings_.invert)
        t = 1 - t;
    return 1 - t;
}

Rgba GradientFill::At(int x, int y) const
{
    const float t = 1 - PositionAt(float(x), float(y));
    return table_[size_t(std::clamp(int(t * 255 + 1e-4f), 0, 255))];
}

Gradient ColorGradient(int which, Rgba foreground, Rgba background)
{
    foreground.a = background.a = 255;
    Rgba clearFg = foreground, clearBg = background;
    clearFg.a = clearBg.a = 0;
    switch (which) {
    case 1: return {"#2 Fading Foreground", {{0, foreground}, {1, clearFg}}};
    case 2: return {"#3 Fading Background", {{0, background}, {1, clearBg}}};
    default: return {"#1 Foreground-Background", {{0, foreground}, {1, background}}};
    }
}

std::vector<Gradient> ParseGradients(const std::string& text)
{
    std::vector<Gradient> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto bar = line.find('|');
        if (line.empty() || line[0] == '#' || bar == std::string::npos)
            continue;
        Gradient g;
        g.name = line.substr(0, bar);
        while (!g.name.empty() && g.name.back() == ' ')
            g.name.pop_back();
        std::istringstream stops(line.substr(bar + 1));
        std::string stop;
        while (stops >> stop) {
            const auto colon = stop.find(':');
            if (colon == std::string::npos || stop.size() < colon + 8 || stop[colon + 1] != '#')
                continue;
            GradientStop s;
            s.position = std::clamp(std::stof(stop.substr(0, colon)), 0.f, 1.f);
            const std::string hex = stop.substr(colon + 2);
            const unsigned long v = std::stoul(hex, nullptr, 16);
            if (hex.size() >= 8)
                s.color = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
            else
                s.color = {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v), 255};
            g.stops.push_back(s);
        }
        std::sort(g.stops.begin(), g.stops.end(), [](const GradientStop& a, const GradientStop& b) { return a.position < b.position; });
        if (g.stops.size() >= 2)
            out.push_back(std::move(g));
    }
    return out;
}

} // namespace pictur::doc
