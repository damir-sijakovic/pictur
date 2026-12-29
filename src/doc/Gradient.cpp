// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Gradient.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <format>
#include <iterator>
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
    using Source = GradientMarker::Source;
    auto marker = [](float at, Source source, int opacity = 100) {
        GradientMarker m;
        m.position = at;
        m.source = source;
        m.opacity = opacity;
        return m;
    };
    Gradient g;
    switch (which) {
    case 1:
        g.name = "#2 Fading Foreground";
        g.stops = {{0, foreground}, {1, clearFg}};
        g.def = {{marker(0, Source::Foreground), marker(1, Source::Foreground)}, {marker(0, Source::Custom, 100), marker(1, Source::Custom, 0)}};
        break;
    case 2:
        g.name = "#3 Fading Background";
        g.stops = {{0, background}, {1, clearBg}};
        g.def = {{marker(0, Source::Background), marker(1, Source::Background)}, {marker(0, Source::Custom, 100), marker(1, Source::Custom, 0)}};
        break;
    default:
        g.name = "#1 Foreground-Background";
        g.stops = {{0, foreground}, {1, background}};
        g.def = {{marker(0, Source::Foreground), marker(1, Source::Background)}, {marker(0, Source::Custom, 100), marker(1, Source::Custom, 100)}};
        break;
    }
    return g;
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
    if (!segments.empty()) {
        if (UsesColors())
            g.stops = SegmentStops(segments, foreground, background);
    } else if (def.UsesColors()) {
        g.stops = BuildGradient(name, def, foreground, background).stops;
    }
    return g;
}

bool GradientDef::UsesColors() const
{
    return std::any_of(colors.begin(), colors.end(), [](const GradientMarker& m) { return m.source != GradientMarker::Source::Custom; });
}

namespace {

// Between markers a and b, how far (0..1) position p has gone, the midpoint taking the half way.
float MarkerMix(const GradientMarker& a, const GradientMarker& b, float p)
{
    const float u = b.position > a.position ? std::clamp((p - a.position) / (b.position - a.position), 0.f, 1.f) : 1.f;
    const float m = std::clamp(a.midpoint, 0.01f, 0.99f);
    return u <= m ? 0.5f * u / m : 0.5f + 0.5f * (u - m) / (1 - m);
}

// The markers around p: the index of the one at or before it (the last when past the end).
size_t MarkerBefore(const std::vector<GradientMarker>& m, float p)
{
    size_t i = 0;
    while (i + 1 < m.size() && m[i + 1].position <= p)
        ++i;
    return i;
}

} // namespace

Rgba GradientDef::ColorAt(float p, Rgba foreground, Rgba background) const
{
    if (colors.empty())
        return {0, 0, 0, 255};
    auto colorOf = [&](const GradientMarker& m) {
        return m.source == GradientMarker::Source::Foreground ? foreground : m.source == GradientMarker::Source::Background ? background : m.color;
    };
    if (p <= colors.front().position)
        return colorOf(colors.front());
    const size_t i = MarkerBefore(colors, p);
    if (i + 1 >= colors.size())
        return colorOf(colors.back());
    const Rgba a = colorOf(colors[i]), b = colorOf(colors[i + 1]);
    const float f = MarkerMix(colors[i], colors[i + 1], p);
    auto ch = [f](uint8_t x, uint8_t y) { return uint8_t(std::lround(x + (y - x) * f)); };
    return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), 255};
}

int GradientDef::OpacityAt(float p) const
{
    if (alphas.empty())
        return 100;
    if (p <= alphas.front().position)
        return alphas.front().opacity;
    const size_t i = MarkerBefore(alphas, p);
    if (i + 1 >= alphas.size())
        return alphas.back().opacity;
    const float f = MarkerMix(alphas[i], alphas[i + 1], p);
    return int(std::lround(alphas[i].opacity + (alphas[i + 1].opacity - alphas[i].opacity) * f));
}

Gradient BuildGradient(const std::string& name, const GradientDef& def, Rgba foreground, Rgba background)
{
    // Every marker, and enough points between markers to follow the midpoints' bends.
    std::vector<float> at{0, 1};
    for (const auto* list : {&def.colors, &def.alphas})
        for (size_t i = 0; i < list->size(); ++i) {
            const GradientMarker& m = (*list)[i];
            at.push_back(m.position);
            if (i + 1 < list->size())
                for (int k = 1; k < 16; ++k)
                    at.push_back(m.position + ((*list)[i + 1].position - m.position) * float(k) / 16);
        }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](float a, float b) { return std::abs(a - b) < 1e-5f; }), at.end());
    Gradient g;
    g.name = name;
    g.def = def;
    for (const float p : at) {
        Rgba c = def.ColorAt(p, foreground, background);
        c.a = uint8_t(std::lround(std::clamp(def.OpacityAt(p), 0, 100) * 2.55));
        g.stops.push_back({std::clamp(p, 0.f, 1.f), c});
    }
    return g;
}

GradientDef DefFromGradient(const Gradient& g)
{
    using Seg = GradientSegment;
    GradientDef def;
    // RGB segments as markers (a curved segment's bend as its midpoint: close, not exact); hue-turning ones as stops.
    const bool straight = !g.segments.empty() && std::all_of(g.segments.begin(), g.segments.end(), [](const Seg& s) { return s.coloring == 0; });
    if (straight) {
        // One marker at each segment end (two where the colour jumps), the segment's middle as the midpoint.
        auto colorMarker = [](const Seg& s, int end, float at, float midpoint) {
            GradientMarker m;
            m.position = at;
            m.midpoint = midpoint;
            const Seg::Source src = s.sources[end];
            m.source = src == Seg::Source::Foreground || src == Seg::Source::ForegroundClear ? GradientMarker::Source::Foreground
                : src == Seg::Source::Background || src == Seg::Source::BackgroundClear  ? GradientMarker::Source::Background
                                                                                          : GradientMarker::Source::Custom;
            auto byte = [](float v) { return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
            m.color = {byte(s.colors[end][0]), byte(s.colors[end][1]), byte(s.colors[end][2]), 255};
            m.opacity = src == Seg::Source::ForegroundClear || src == Seg::Source::BackgroundClear ? 0
                : src == Seg::Source::Fixed                                                        ? int(std::lround(s.colors[end][3] * 100))
                                                                                                   : 100;
            return m;
        };
        for (size_t i = 0; i < g.segments.size(); ++i) {
            const Seg& s = g.segments[i];
            const float width = s.right - s.left, mid = width > 0 ? (s.middle - s.left) / width : 0.5f;
            const GradientMarker start = colorMarker(s, 0, s.left, mid);
            const bool joins = i > 0 && [&] {
                const GradientMarker prev = colorMarker(g.segments[i - 1], 1, s.left, mid);
                return prev.source == start.source && prev.color.Rgb() == start.color.Rgb() && prev.opacity == start.opacity;
            }();
            if (i > 0 && !joins) {
                def.colors.push_back(colorMarker(g.segments[i - 1], 1, s.left, 0.5f));
                def.alphas.push_back(def.colors.back());
            }
            def.colors.push_back(start);
            def.alphas.push_back(start);
        }
        const Seg& last = g.segments.back();
        def.colors.push_back(colorMarker(last, 1, last.right, 0.5f));
        def.alphas.push_back(def.colors.back());
    } else {
        for (const GradientStop& st : g.stops) {
            GradientMarker m;
            m.position = st.position;
            m.color = {st.color.r, st.color.g, st.color.b, 255};
            m.opacity = int(std::lround(st.color.a / 2.55));
            def.colors.push_back(m);
            def.alphas.push_back(m);
        }
    }
    for (GradientMarker& m : def.alphas) {
        m.source = GradientMarker::Source::Custom;
        m.color = {0, 0, 0, 255};
    }
    // All opaque: just the two ends.
    if (std::all_of(def.alphas.begin(), def.alphas.end(), [](const GradientMarker& m) { return m.opacity == 100; }) && def.alphas.size() > 2) {
        GradientMarker a, b;
        b.position = 1;
        def.alphas = {a, b};
    }
    if (def.colors.empty())
        def.colors = {GradientMarker{}, GradientMarker{1, 0.5f, GradientMarker::Source::Custom, {255, 255, 255, 255}, 100}};
    if (def.alphas.empty())
        def.alphas = {GradientMarker{}, GradientMarker{1}};
    return def;
}

std::string WriteGradientDef(const std::string& name, const GradientDef& def)
{
    std::string out = "# Pictur gradient (Gradient Editor): positions and midpoints in percent.\n";
    out += "name " + name + "\n";
    auto pct = [](float v) { return std::format("{:g}", std::round(v * 1000) / 10); };
    for (const GradientMarker& m : def.colors) {
        const std::string color = m.source == GradientMarker::Source::Foreground ? "foreground"
            : m.source == GradientMarker::Source::Background                     ? "background"
                                                                                 : std::format("#{:06x}", m.color.Rgb());
        out += std::format("color {} {} {}\n", pct(m.position), pct(m.midpoint), color);
    }
    for (const GradientMarker& m : def.alphas)
        out += std::format("alpha {} {} {}\n", pct(m.position), pct(m.midpoint), m.opacity);
    return out;
}

bool ReadGradientDef(const std::string& text, std::string& name, GradientDef& def)
{
    def = {};
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        std::istringstream words(line);
        std::string key;
        words >> key;
        if (key == "name") {
            std::getline(words >> std::ws, name);
            continue;
        }
        if (key != "color" && key != "alpha")
            continue;
        GradientMarker m;
        std::string value;
        if (!(words >> m.position >> m.midpoint >> value))
            continue;
        m.position = std::clamp(m.position / 100, 0.f, 1.f);
        m.midpoint = std::clamp(m.midpoint / 100, 0.01f, 0.99f);
        if (key == "alpha") {
            m.opacity = std::clamp(std::atoi(value.c_str()), 0, 100);
            def.alphas.push_back(m);
            continue;
        }
        if (value == "foreground")
            m.source = GradientMarker::Source::Foreground;
        else if (value == "background")
            m.source = GradientMarker::Source::Background;
        else if (value.size() == 7 && value[0] == '#')
            m.color = Rgba::FromRgb(unsigned(std::strtoul(value.c_str() + 1, nullptr, 16)));
        else
            continue;
        def.colors.push_back(m);
    }
    auto byPosition = [](const GradientMarker& a, const GradientMarker& b) { return a.position < b.position; };
    std::stable_sort(def.colors.begin(), def.colors.end(), byPosition);
    std::stable_sort(def.alphas.begin(), def.alphas.end(), byPosition);
    if (def.alphas.empty())
        def.alphas = {GradientMarker{}, GradientMarker{1}};
    return !def.colors.empty();
}

std::string WriteGgr(const Gradient& gradient, Rgba foreground, Rgba background)
{
    // Straight segments between the stops at these colours.
    const Gradient g = gradient.WithColors(foreground, background);
    std::string out = "GIMP Gradient\nName: " + gradient.name + "\n";
    std::vector<GradientStop> stops = g.stops;
    if (stops.size() < 2)
        stops = {{0, g.At(0)}, {1, g.At(1)}};
    out += std::to_string(stops.size() - 1) + "\n";
    for (size_t i = 0; i + 1 < stops.size(); ++i) {
        const GradientStop &a = stops[i], &b = stops[i + 1];
        out += std::format("{:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} 0 0\n", a.position, (a.position + b.position) / 2,
            b.position, a.color.r / 255.0, a.color.g / 255.0, a.color.b / 255.0, a.color.a / 255.0, b.color.r / 255.0, b.color.g / 255.0,
            b.color.b / 255.0, b.color.a / 255.0);
    }
    return out;
}

std::vector<std::pair<std::string, GradientDef>> ReadJascGradients(const std::string& bytes)
{
    std::vector<std::pair<std::string, GradientDef>> out;
    size_t pos = 0;
    bool ok = true;
    auto u8 = [&]() -> unsigned {
        if (pos + 1 > bytes.size()) { ok = false; return 0; }
        return static_cast<unsigned char>(bytes[pos++]);
    };
    auto u16 = [&]() { const unsigned a = u8(), b = u8(); return a << 8 | b; };
    auto u32 = [&]() { const unsigned a = u16(), b = u16(); return a << 16 | b; };
    if (bytes.size() < 8 || bytes.compare(0, 4, "8BGR") != 0)
        return out;
    pos = 4;
    const unsigned version = u16(), count = u16();
    if (version != 3 || count == 0 || count > 10000)
        return out;
    // A colour as the file keeps it (as Photoshop's swatches: 16-bit components).
    auto color = [](unsigned model, const unsigned c[4]) {
        auto to8 = [](double v) { return uint8_t(std::clamp(std::lround(v * 255), 0L, 255L)); };
        double r = 0, g = 0, b = 0;
        switch (model) {
        case 1: { // HSB: hue 0..65535 as 0..360 degrees
            const double h = c[0] / 65535.0 * 6, s = c[1] / 65535.0, v = c[2] / 65535.0;
            const int i = int(std::floor(h)) % 6;
            const double f = h - std::floor(h), p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
            const double rgb[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
            r = rgb[i][0], g = rgb[i][1], b = rgb[i][2];
            break;
        }
        case 2: // CMYK: 0 is full ink
            r = c[0] / 65535.0 * (c[3] / 65535.0), g = c[1] / 65535.0 * (c[3] / 65535.0), b = c[2] / 65535.0 * (c[3] / 65535.0);
            break;
        case 8: // greyscale: 0..10000, 10000 black
            r = g = b = 1 - std::min(c[0], 10000u) / 10000.0;
            break;
        default: // RGB (and anything else read as it)
            r = c[0] / 65535.0, g = c[1] / 65535.0, b = c[2] / 65535.0;
            break;
        }
        return Rgba{to8(r), to8(g), to8(b), 255};
    };
    for (unsigned n = 0; n < count && ok; ++n) {
        const unsigned len = u8();
        if (pos + len > bytes.size())
            break;
        std::string name = bytes.substr(pos, len);
        pos += len;
        GradientDef def;
        std::vector<float> midpoints;
        const unsigned colors = u16();
        if (!ok || colors > 1000)
            break;
        for (unsigned i = 0; i < colors && ok; ++i) {
            GradientMarker m;
            m.position = std::clamp(float(u32()) / 4096.f, 0.f, 1.f);
            midpoints.push_back(std::clamp(float(u32()) / 100.f, 0.f, 1.f));
            const unsigned model = u16();
            unsigned c[4];
            for (unsigned& v : c)
                v = u16();
            const unsigned type = u16();
            m.color = color(model, c);
            m.source = type == 1 ? GradientMarker::Source::Foreground : type == 2 ? GradientMarker::Source::Background : GradientMarker::Source::Custom;
            def.colors.push_back(m);
        }
        // The midpoint between a stop and the next is the next one's.
        for (size_t i = 0; i < def.colors.size(); ++i)
            def.colors[i].midpoint = i + 1 < midpoints.size() ? midpoints[i + 1] : 0.5f;
        const unsigned alphas = u16();
        if (!ok || alphas > 1000)
            break;
        std::vector<float> alphaMid;
        for (unsigned i = 0; i < alphas && ok; ++i) {
            GradientMarker m;
            m.position = std::clamp(float(u32()) / 4096.f, 0.f, 1.f);
            alphaMid.push_back(std::clamp(float(u32()) / 100.f, 0.f, 1.f));
            m.opacity = int(std::lround(std::min(u16(), 255u) / 255.0 * 100));
            def.alphas.push_back(m);
        }
        for (size_t i = 0; i < def.alphas.size(); ++i)
            def.alphas[i].midpoint = i + 1 < alphaMid.size() ? alphaMid[i + 1] : 0.5f;
        if (!ok)
            break;
        auto byPosition = [](const GradientMarker& a, const GradientMarker& b) { return a.position < b.position; };
        std::stable_sort(def.colors.begin(), def.colors.end(), byPosition);
        std::stable_sort(def.alphas.begin(), def.alphas.end(), byPosition);
        if (def.colors.empty())
            def.colors.push_back({});
        if (def.alphas.empty())
            def.alphas.push_back({0, 0.5f, GradientMarker::Source::Custom, {}, 100});
        out.push_back({name, std::move(def)});
        // Between gradients a few bytes the format leaves unused: on to the next name that reads as one.
        if (n + 1 < count) {
            size_t next = pos;
            for (; next < std::min(bytes.size(), pos + 8); ++next) {
                const size_t l = static_cast<unsigned char>(bytes[next]);
                if (l > 0 && next + 1 + l + 2 <= bytes.size() &&
                    std::all_of(bytes.begin() + long(next + 1), bytes.begin() + long(next + 1 + l), [](char ch) { return ch >= 32 || ch < 0; }))
                    break;
            }
            pos = next;
        }
    }
    return out;
}

std::vector<Gradient> LoadGradients(const std::string& dir)
{
    std::vector<Gradient> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::filesystem::path& path = entry.path();
        Gradient g;
        if (path.extension() == ".gradient") {
            std::ifstream in(path);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::string name;
            GradientDef def;
            if (!ReadGradientDef(text, name, def))
                continue;
            g = BuildGradient(name.empty() ? path.stem().string() : name, def, {0, 0, 0, 255}, {255, 255, 255, 255});
        } else if (path.extension() == ".jgd" || path.extension() == ".grd") {
            // Paint Shop Pro 7's (and old Photoshop's): each gradient in the file, by its own name.
            std::ifstream in(path, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const auto list = ReadJascGradients(bytes);
            for (const auto& [name, def] : list) {
                Gradient one = BuildGradient(name.empty() ? path.stem().string() : name, def, {0, 0, 0, 255}, {255, 255, 255, 255});
                one.file = path.string();
                out.push_back(std::move(one));
            }
            continue;
        } else if (path.extension() == ".ggr") {
            std::filesystem::path own = path;
            own.replace_extension(".gradient");
            if (std::filesystem::exists(own, ec))
                continue;
            std::ifstream in(path);
            if (!ReadGgr(in, g))
                continue;
            if (g.name.empty())
                g.name = path.stem().string();
            g.def = DefFromGradient(g);
        } else {
            continue;
        }
        g.file = path.string();
        out.push_back(std::move(g));
    }
    std::sort(out.begin(), out.end(), [](const Gradient& a, const Gradient& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
            [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
    });
    return out;
}

std::vector<Gradient> LoadGradients(const std::vector<std::string>& dirs)
{
    std::vector<Gradient> all;
    for (const std::string& dir : dirs)
        for (Gradient& g : LoadGradients(dir))
            if (std::none_of(all.begin(), all.end(), [&](const Gradient& h) { return h.name == g.name; }))
                all.push_back(std::move(g));
    std::sort(all.begin(), all.end(), [](const Gradient& a, const Gradient& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
            [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
    });
    return all;
}

} // namespace pictur::doc
