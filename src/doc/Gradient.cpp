#include "doc/Gradient.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

namespace {

// GIMP's segment blending: where a point (0..1 across the segment) falls between its two colours, the
// segment's midpoint m taking the halfway colour.
float Blend(int type, float pos, float m)
{
    auto linear = [&] {
        if (pos <= m)
            return m < 1e-6f ? 0.f : 0.5f * pos / m;
        return 1 - m < 1e-6f ? 1.f : 0.5f + 0.5f * (pos - m) / (1 - m);
    };
    switch (type) {
    case 1: return std::pow(pos, std::log(0.5f) / std::log(std::max(m, 1e-6f))); // curved
    case 2: return (std::sin(-std::numbers::pi_v<float> / 2 + std::numbers::pi_v<float> * linear()) + 1) / 2; // sine
    case 3: { const float t = linear() - 1; return std::sqrt(std::max(0.f, 1 - t * t)); } // sphere increasing
    case 4: { const float t = linear(); return 1 - std::sqrt(std::max(0.f, 1 - t * t)); } // sphere decreasing
    case 5: return pos >= m ? 1.f : 0.f; // step
    default: return linear();
    }
}

void ToHsv(const float* rgb, float* hsv)
{
    const float mx = std::max({rgb[0], rgb[1], rgb[2]}), mn = std::min({rgb[0], rgb[1], rgb[2]}), d = mx - mn;
    float h = 0;
    if (d > 0)
        h = mx == rgb[0] ? std::fmod((rgb[1] - rgb[2]) / d + 6, 6.f) : mx == rgb[1] ? (rgb[2] - rgb[0]) / d + 2 : (rgb[0] - rgb[1]) / d + 4;
    hsv[0] = h / 6;
    hsv[1] = mx > 0 ? d / mx : 0;
    hsv[2] = mx;
}

void FromHsv(const float* hsv, float* rgb)
{
    const float h = std::fmod(hsv[0] + 1, 1.f) * 6, s = hsv[1], v = hsv[2];
    const int i = std::min(5, int(h));
    const float f = h - float(i), p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    const float table[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
    std::copy(table[i], table[i] + 3, rgb);
}

// The stops that follow each segment's curve: straight lines need only the ends and the midpoint; a step,
// the two sides of it; the others, enough points to follow it.
std::vector<GradientStop> SegmentStops(const std::vector<GradientSegment>& segments, Rgba foreground, Rgba background)
{
    using Source = GradientSegment::Source;
    auto byte = [](float v) { return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
    std::vector<GradientStop> out;
    for (const GradientSegment& seg : segments) {
        float c[2][4];
        for (int e = 0; e < 2; ++e) {
            const Source src = seg.sources[e];
            const Rgba from = src == Source::Foreground || src == Source::ForegroundClear ? foreground : background;
            if (src == Source::Fixed)
                std::copy(seg.colors[e], seg.colors[e] + 4, c[e]);
            else {
                c[e][0] = from.r / 255.f;
                c[e][1] = from.g / 255.f;
                c[e][2] = from.b / 255.f;
                c[e][3] = src == Source::ForegroundClear || src == Source::BackgroundClear ? 0.f : 1.f;
            }
        }
        const float width = seg.right - seg.left, m = width > 0 ? (seg.middle - seg.left) / width : 0.5f;
        std::vector<float> at;
        if (seg.blending == 0 && seg.coloring == 0)
            at = {0, m, 1};
        else if (seg.blending == 5)
            at = {0, std::max(0.f, m - 1e-4f), m, 1};
        else
            for (int i = 0; i <= 32; ++i)
                at.push_back(float(i) / 32);
        float h0[3], h1[3];
        ToHsv(c[0], h0);
        ToHsv(c[1], h1);
        for (const float pos : at) {
            const float f = Blend(seg.blending, pos, m);
            float rgb[3];
            if (seg.coloring == 0) {
                for (int k = 0; k < 3; ++k)
                    rgb[k] = c[0][k] + (c[1][k] - c[0][k]) * f;
            } else {
                // HSV, turning the hue counter-clockwise (1) or clockwise (2); equal hues go the whole way round.
                float dh = h1[0] - h0[0];
                if (seg.coloring == 1 && dh <= 0)
                    dh += 1;
                else if (seg.coloring == 2 && dh >= 0)
                    dh -= 1;
                const float hsv[3] = {h0[0] + dh * f, h0[1] + (h1[1] - h0[1]) * f, h0[2] + (h1[2] - h0[2]) * f};
                FromHsv(hsv, rgb);
            }
            out.push_back({std::clamp(seg.left + width * pos, 0.f, 1.f),
                {byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), byte(c[0][3] + (c[1][3] - c[0][3]) * f)}});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const GradientStop& a, const GradientStop& b) { return a.position < b.position; });
    return out;
}

// A GIMP gradient (.ggr): "GIMP Gradient", "Name: ...", the segment count, then per segment
// "left middle right  r g b a  r g b a  blending colouring [left-source right-source]". A source says where
// an end's colour comes from: 0 its own, 1 the foreground, 2 the foreground fully clear, 3 the background,
// 4 the background fully clear.
bool ReadGgr(std::istream& in, Gradient& out)
{
    std::string line;
    if (!std::getline(in, line) || !line.starts_with("GIMP Gradient"))
        return false;
    int count = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.starts_with("Name:")) {
            const size_t a = line.find_first_not_of(" \t", 5);
            out.name = a == std::string::npos ? std::string() : line.substr(a);
        } else if (!line.empty() && line[0] != '#') {
            count = std::atoi(line.c_str());
            break;
        }
    }
    for (int n = 0; n < count && std::getline(in, line); ++n) {
        std::istringstream words(line);
        GradientSegment seg;
        float(&c)[2][4] = seg.colors;
        if (!(words >> seg.left >> seg.middle >> seg.right >> c[0][0] >> c[0][1] >> c[0][2] >> c[0][3] >> c[1][0] >> c[1][1] >> c[1][2] >> c[1][3]))
            return false;
        int sources[2] = {0, 0};
        words >> seg.blending >> seg.coloring >> sources[0] >> sources[1];
        for (int e = 0; e < 2; ++e)
            seg.sources[e] = GradientSegment::Source(std::clamp(sources[e], 0, 4));
        out.segments.push_back(seg);
    }
    // Until there are current colours: the stored ones.
    std::vector<GradientSegment> stored = out.segments;
    for (GradientSegment& seg : stored)
        seg.sources[0] = seg.sources[1] = GradientSegment::Source::Fixed;
    out.stops = SegmentStops(stored, {}, {});
    return out.stops.size() >= 2;
}

} // namespace

bool Gradient::UsesColors() const
{
    return std::any_of(segments.begin(), segments.end(), [](const GradientSegment& s) {
        return s.sources[0] != GradientSegment::Source::Fixed || s.sources[1] != GradientSegment::Source::Fixed;
    });
}

Gradient Gradient::WithColors(Rgba foreground, Rgba background) const
{
    Gradient g = *this;
    if (UsesColors())
        g.stops = SegmentStops(segments, foreground, background);
    return g;
}

std::vector<Gradient> LoadGradients(const std::string& dir)
{
    std::vector<Gradient> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() != ".ggr")
            continue;
        std::ifstream in(entry.path());
        Gradient g;
        if (!ReadGgr(in, g))
            continue;
        if (g.name.empty())
            g.name = entry.path().stem().string();
        out.push_back(std::move(g));
    }
    std::sort(out.begin(), out.end(), [](const Gradient& a, const Gradient& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
            [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
    });
    return out;
}

} // namespace pictur::doc
