// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/SvgDraw.hpp"

#include "gfx/FontLibrary.hpp"

#include <nanovgx.h>
#include <pugixml.hpp>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <numbers>
#include <optional>
#include <format>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pictur {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// ---- small parsing helpers ------------------------------------------------------------

std::string Trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return std::string(s);
}

std::string Lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A length: plain number or px, with pt/pc/mm/cm/in/em; % of 'percentOf'.
float Length(const std::string& v, float percentOf = 0, float fallback = 0)
{
    if (v.empty())
        return fallback;
    char* end = nullptr;
    const float n = std::strtof(v.c_str(), &end);
    if (end == v.c_str())
        return fallback;
    const std::string unit = Lower(Trim(end));
    if (unit == "%")
        return n * percentOf / 100;
    if (unit == "pt")
        return n * 4.f / 3.f;
    if (unit == "pc")
        return n * 16;
    if (unit == "mm")
        return n * 96 / 25.4f;
    if (unit == "cm")
        return n * 96 / 2.54f;
    if (unit == "in")
        return n * 96;
    if (unit == "em")
        return n * 16;
    return n;
}

std::vector<float> Numbers(const std::string& s)
{
    std::vector<float> out;
    const char* p = s.c_str();
    while (*p) {
        while (*p && (std::isspace(static_cast<unsigned char>(*p)) || *p == ','))
            ++p;
        if (!*p)
            break;
        char* end = nullptr;
        const float v = std::strtof(p, &end);
        if (end == p) {
            ++p;
            continue;
        }
        out.push_back(v);
        p = end;
    }
    return out;
}

// 2D affine transform [a c e; b d f].
struct Xf {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Xf operator*(const Xf& o) const
    {
        return {a * o.a + c * o.b, b * o.a + d * o.b, a * o.c + c * o.d, b * o.c + d * o.d, a * o.e + c * o.f + e, b * o.e + d * o.f + f};
    }
};

Xf ParseTransform(const std::string& s)
{
    Xf m;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && !std::isalpha(static_cast<unsigned char>(s[i])))
            ++i;
        const size_t nameStart = i;
        while (i < s.size() && std::isalpha(static_cast<unsigned char>(s[i])))
            ++i;
        const std::string name = s.substr(nameStart, i - nameStart);
        const size_t open = s.find('(', i), close = s.find(')', i);
        if (name.empty() || open == std::string::npos || close == std::string::npos)
            break;
        const std::vector<float> v = Numbers(s.substr(open + 1, close - open - 1));
        i = close + 1;
        Xf t;
        if (name == "matrix" && v.size() >= 6)
            t = {v[0], v[1], v[2], v[3], v[4], v[5]};
        else if (name == "translate" && !v.empty())
            t = {1, 0, 0, 1, v[0], v.size() > 1 ? v[1] : 0};
        else if (name == "scale" && !v.empty())
            t = {v[0], 0, 0, v.size() > 1 ? v[1] : v[0], 0, 0};
        else if (name == "rotate" && !v.empty()) {
            const float r = v[0] * kPi / 180, cs = std::cos(r), sn = std::sin(r);
            t = {cs, sn, -sn, cs, 0, 0};
            if (v.size() >= 3)
                t = Xf{1, 0, 0, 1, v[1], v[2]} * t * Xf{1, 0, 0, 1, -v[1], -v[2]};
        } else if (name == "skewX" && !v.empty())
            t = {1, 0, std::tan(v[0] * kPi / 180), 1, 0, 0};
        else if (name == "skewY" && !v.empty())
            t = {1, std::tan(v[0] * kPi / 180), 0, 1, 0, 0};
        m = m * t;
    }
    return m;
}

// ---- colours -----------------------------------------------------------------------------

std::optional<NVGcolor> ParseColor(std::string v)
{
    v = Lower(Trim(v));
    if (v.empty() || v == "none" || v == "transparent")
        return std::nullopt;
    if (v == "currentcolor")
        return nvgRGB(0, 0, 0);
    if (v[0] == '#') {
        const std::string h = v.substr(1);
        auto hex = [&](size_t at, size_t len) { return int(std::strtol(h.substr(at, len).c_str(), nullptr, 16)); };
        if (h.size() == 3 || h.size() == 4) {
            NVGcolor c = nvgRGB(uint8_t(hex(0, 1) * 17), uint8_t(hex(1, 1) * 17), uint8_t(hex(2, 1) * 17));
            if (h.size() == 4)
                c.a = hex(3, 1) * 17 / 255.f;
            return c;
        }
        if (h.size() == 6 || h.size() == 8) {
            NVGcolor c = nvgRGB(uint8_t(hex(0, 2)), uint8_t(hex(2, 2)), uint8_t(hex(4, 2)));
            if (h.size() == 8)
                c.a = hex(6, 2) / 255.f;
            return c;
        }
        return std::nullopt;
    }
    if (v.rfind("rgb", 0) == 0) {
        const size_t open = v.find('('), close = v.find(')');
        if (open == std::string::npos || close == std::string::npos)
            return std::nullopt;
        std::vector<std::string> parts;
        std::string part;
        for (char c : v.substr(open + 1, close - open - 1)) {
            if (c == ',' || c == '/' || std::isspace(static_cast<unsigned char>(c))) {
                if (!part.empty())
                    parts.push_back(part), part.clear();
            } else
                part += c;
        }
        if (!part.empty())
            parts.push_back(part);
        if (parts.size() < 3)
            return std::nullopt;
        auto channel = [](const std::string& p) {
            const float n = std::strtof(p.c_str(), nullptr);
            return p.back() == '%' ? n * 2.55f : n;
        };
        NVGcolor c = nvgRGBf(channel(parts[0]) / 255.f, channel(parts[1]) / 255.f, channel(parts[2]) / 255.f);
        if (parts.size() >= 4) {
            const float a = std::strtof(parts[3].c_str(), nullptr);
            c.a = std::clamp(parts[3].back() == '%' ? a / 100 : a, 0.f, 1.f);
        }
        return c;
    }
    static const std::map<std::string, unsigned> named{{"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000}, {"lime", 0x00ff00},
        {"green", 0x008000}, {"blue", 0x0000ff}, {"yellow", 0xffff00}, {"cyan", 0x00ffff}, {"aqua", 0x00ffff}, {"magenta", 0xff00ff},
        {"fuchsia", 0xff00ff}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xc0c0c0}, {"maroon", 0x800000}, {"olive", 0x808000},
        {"navy", 0x000080}, {"purple", 0x800080}, {"teal", 0x008080}, {"orange", 0xffa500}, {"pink", 0xffc0cb}, {"brown", 0xa52a2a},
        {"gold", 0xffd700}, {"indigo", 0x4b0082}, {"violet", 0xee82ee}, {"darkgray", 0xa9a9a9}, {"darkgrey", 0xa9a9a9},
        {"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3}, {"darkred", 0x8b0000}, {"darkgreen", 0x006400}, {"darkblue", 0x00008b},
        {"skyblue", 0x87ceeb}, {"steelblue", 0x4682b4}, {"tomato", 0xff6347}, {"coral", 0xff7f50}, {"salmon", 0xfa8072},
        {"khaki", 0xf0e68c}, {"beige", 0xf5f5dc}, {"tan", 0xd2b48c}, {"crimson", 0xdc143c}, {"orchid", 0xda70d6},
        {"turquoise", 0x40e0d0}, {"chocolate", 0xd2691e}, {"forestgreen", 0x228b22}, {"seagreen", 0x2e8b57},
        {"royalblue", 0x4169e1}, {"slategray", 0x708090}, {"whitesmoke", 0xf5f5f5}, {"ivory", 0xfffff0}};
    if (auto it = named.find(v); it != named.end())
        return nvgRGB(uint8_t(it->second >> 16), uint8_t(it->second >> 8), uint8_t(it->second));
    return std::nullopt;
}

// ---- paths -------------------------------------------------------------------------------

// A path as NanoVG commands: moves, lines, cubics and closes, in user units.
struct Path {
    enum Op { OpMove, OpLine, OpCubic, OpClose };
    struct Cmd {
        Op op;
        float p[6];
    };
    std::vector<Cmd> cmds;
    void MoveTo(float x, float y) { cmds.push_back({OpMove, {x, y}}); }
    void LineTo(float x, float y) { cmds.push_back({OpLine, {x, y}}); }
    void CubicTo(float x1, float y1, float x2, float y2, float x, float y) { cmds.push_back({OpCubic, {x1, y1, x2, y2, x, y}}); }
    void Close() { cmds.push_back({OpClose, {}}); }
};

struct Lexer {
    const char* p;
    void Skip()
    {
        while (*p && (std::isspace(static_cast<unsigned char>(*p)) || *p == ','))
            ++p;
    }
    bool AtNumber()
    {
        Skip();
        return *p && (std::isdigit(static_cast<unsigned char>(*p)) || *p == '-' || *p == '+' || *p == '.');
    }
    float Number()
    {
        Skip();
        char* end = nullptr;
        const float v = std::strtof(p, &end);
        if (end == p)
            return 0;
        p = end;
        return v;
    }
    bool Flag()
    {
        Skip();
        const bool v = *p == '1';
        if (*p == '0' || *p == '1')
            ++p;
        return v;
    }
};

// Elliptical arc (SVG endpoint parameterization) as cubic Béziers, a quarter turn at most each. Worked out in double
// precision: in floats the centre's terms (rx²ry² less the others, which cancel for an arc between opposite points)
// leave a small remainder that tilts the arc's ends, and the antialiased edge then shows a notch where arcs meet.
void ArcTo(Path& path, float fx0, float fy0, float frx, float fry, float rotDeg, bool large, bool sweep, float fx, float fy)
{
    if (fx0 == fx && fy0 == fy)
        return;
    double rx = std::fabs(double(frx)), ry = std::fabs(double(fry));
    if (rx < 1e-6 || ry < 1e-6) {
        path.LineTo(fx, fy);
        return;
    }
    const double x0 = fx0, y0 = fy0, x = fx, y = fy;
    const double pi = 3.14159265358979323846;
    const double phi = double(rotDeg) * pi / 180, cphi = std::cos(phi), sphi = std::sin(phi);
    const double dx = (x0 - x) / 2, dy = (y0 - y) / 2;
    const double x1p = cphi * dx + sphi * dy, y1p = -sphi * dx + cphi * dy;
    const double lambda = x1p * x1p / (rx * rx) + y1p * y1p / (ry * ry);
    if (lambda > 1) {
        rx *= std::sqrt(lambda);
        ry *= std::sqrt(lambda);
    }
    double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    const double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    if (num < 1e-9 * rx * rx * ry * ry)
        num = 0; // the ends lie on the ellipse's widest line: the centre is between them
    const double coef = (den > 0 ? std::sqrt(num / den) : 0.0) * (large == sweep ? -1.0 : 1.0);
    const double cxp = coef * rx * y1p / ry, cyp = -coef * ry * x1p / rx;
    const double cx = cphi * cxp - sphi * cyp + (x0 + x) / 2, cy = sphi * cxp + cphi * cyp + (y0 + y) / 2;
    auto angle = [](double ux, double uy, double vx, double vy) { return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy); };
    const double t1 = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
    double dt = angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
    if (!sweep && dt > 0)
        dt -= 2 * pi;
    else if (sweep && dt < 0)
        dt += 2 * pi;
    const int n = std::max(1, int(std::ceil(std::fabs(dt) / (pi / 2) - 1e-6)));
    const double step = dt / n, k = 4.0 / 3.0 * std::tan(step / 4);
    auto point = [&](double t) {
        const double ex = rx * std::cos(t), ey = ry * std::sin(t);
        return std::array<double, 2>{cphi * ex - sphi * ey + cx, sphi * ex + cphi * ey + cy};
    };
    auto deriv = [&](double t) {
        const double ex = -rx * std::sin(t), ey = ry * std::cos(t);
        return std::array<double, 2>{cphi * ex - sphi * ey, sphi * ex + cphi * ey};
    };
    double t = t1;
    for (int i = 0; i < n; ++i) {
        const auto p0 = point(t), d0 = deriv(t), p1 = point(t + step), d1 = deriv(t + step);
        const bool last = i == n - 1;
        path.CubicTo(float(p0[0] + k * d0[0]), float(p0[1] + k * d0[1]), float(p1[0] - k * d1[0]), float(p1[1] - k * d1[1]),
            last ? fx : float(p1[0]), last ? fy : float(p1[1]));
        t += step;
    }
}

// A whole ellipse as the four standard quarter curves (exact ends and tangents), clockwise from its right end.
void EllipsePath(Path& path, float cx, float cy, float rx, float ry)
{
    constexpr float k = 0.5522847498f; // 4/3 (sqrt 2 - 1)
    const float kx = rx * k, ky = ry * k;
    path.MoveTo(cx + rx, cy);
    path.CubicTo(cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    path.CubicTo(cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    path.CubicTo(cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    path.CubicTo(cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    path.Close();
}

Path ParsePathData(const char* d)
{
    Path path;
    Lexer lx{d};
    float cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;
    char prev = 0;
    while (*lx.p) {
        lx.Skip();
        if (!*lx.p)
            break;
        char cmd = *lx.p;
        if (std::isalpha(static_cast<unsigned char>(cmd)))
            ++lx.p;
        else if (prev && lx.AtNumber())
            cmd = prev == 'M' ? 'L' : prev == 'm' ? 'l' : prev; // implicit repeat
        else
            break;
        const bool rel = std::islower(static_cast<unsigned char>(cmd));
        const float ox = rel ? cx : 0, oy = rel ? cy : 0;
        const char up = char(std::toupper(static_cast<unsigned char>(cmd)));
        switch (up) {
        case 'M': {
            const float x = lx.Number() + ox, y = lx.Number() + oy;
            path.MoveTo(x, y);
            cx = sx = lcx = x;
            cy = sy = lcy = y;
            break;
        }
        case 'L': {
            const float x = lx.Number() + ox, y = lx.Number() + oy;
            path.LineTo(x, y);
            cx = lcx = x;
            cy = lcy = y;
            break;
        }
        case 'H': {
            const float x = lx.Number() + ox;
            path.LineTo(x, cy);
            cx = lcx = x;
            lcy = cy;
            break;
        }
        case 'V': {
            const float y = lx.Number() + oy;
            path.LineTo(cx, y);
            cy = lcy = y;
            lcx = cx;
            break;
        }
        case 'C': {
            const float x1 = lx.Number() + ox, y1 = lx.Number() + oy, x2 = lx.Number() + ox, y2 = lx.Number() + oy;
            const float x = lx.Number() + ox, y = lx.Number() + oy;
            path.CubicTo(x1, y1, x2, y2, x, y);
            lcx = x2, lcy = y2, cx = x, cy = y;
            break;
        }
        case 'S': {
            const char p = char(std::toupper(static_cast<unsigned char>(prev)));
            const float x1 = p == 'C' || p == 'S' ? 2 * cx - lcx : cx, y1 = p == 'C' || p == 'S' ? 2 * cy - lcy : cy;
            const float x2 = lx.Number() + ox, y2 = lx.Number() + oy, x = lx.Number() + ox, y = lx.Number() + oy;
            path.CubicTo(x1, y1, x2, y2, x, y);
            lcx = x2, lcy = y2, cx = x, cy = y;
            break;
        }
        case 'Q':
        case 'T': {
            float qx, qy;
            if (up == 'Q') {
                qx = lx.Number() + ox;
                qy = lx.Number() + oy;
            } else {
                const char p = char(std::toupper(static_cast<unsigned char>(prev)));
                qx = p == 'Q' || p == 'T' ? 2 * cx - lcx : cx;
                qy = p == 'Q' || p == 'T' ? 2 * cy - lcy : cy;
            }
            const float x = lx.Number() + ox, y = lx.Number() + oy;
            path.CubicTo(cx + 2.f / 3 * (qx - cx), cy + 2.f / 3 * (qy - cy), x + 2.f / 3 * (qx - x), y + 2.f / 3 * (qy - y), x, y);
            lcx = qx, lcy = qy, cx = x, cy = y;
            break;
        }
        case 'A': {
            const float rx = lx.Number(), ry = lx.Number(), rot = lx.Number();
            const bool large = lx.Flag(), sweep = lx.Flag();
            const float x = lx.Number() + ox, y = lx.Number() + oy;
            ArcTo(path, cx, cy, rx, ry, rot, large, sweep, x, y);
            cx = lcx = x;
            cy = lcy = y;
            break;
        }
        case 'Z':
            path.Close();
            cx = lcx = sx;
            cy = lcy = sy;
            break;
        default: return path;
        }
        prev = up == 'Z' ? 0 : cmd;
    }
    return path;
}

// The path's subpaths flattened (for hole tests and bounding boxes).
std::vector<std::vector<std::array<float, 2>>> Flatten(const Path& path)
{
    std::vector<std::vector<std::array<float, 2>>> out;
    float cx = 0, cy = 0;
    for (const Path::Cmd& c : path.cmds) {
        switch (c.op) {
        case Path::OpMove:
            out.push_back({{c.p[0], c.p[1]}});
            cx = c.p[0], cy = c.p[1];
            break;
        case Path::OpLine:
            if (out.empty())
                out.push_back({{cx, cy}});
            out.back().push_back({c.p[0], c.p[1]});
            cx = c.p[0], cy = c.p[1];
            break;
        case Path::OpCubic:
            if (out.empty())
                out.push_back({{cx, cy}});
            for (int i = 1; i <= 8; ++i) {
                const float t = i / 8.f, u = 1 - t;
                out.back().push_back({u * u * u * cx + 3 * u * u * t * c.p[0] + 3 * u * t * t * c.p[2] + t * t * t * c.p[4],
                    u * u * u * cy + 3 * u * u * t * c.p[1] + 3 * u * t * t * c.p[3] + t * t * t * c.p[5]});
            }
            cx = c.p[4], cy = c.p[5];
            break;
        case Path::OpClose: break;
        }
    }
    return out;
}

// ---- styles ------------------------------------------------------------------------------

struct Style {
    std::string fill = "black", stroke = "none";
    float strokeWidth = 1, opacity = 1, fillOpacity = 1, strokeOpacity = 1, miterLimit = 4;
    std::string fillRule = "nonzero", lineCap = "butt", lineJoin = "miter";
    bool visible = true;
    bool crisp = false; // shape-rendering crispEdges / optimizeSpeed: no antialiasing
    std::vector<float> dash; // stroke-dasharray (empty: solid)
    float dashOffset = 0;
    std::string markerStart, markerEnd; // marker-start / marker-end: the <marker>s' ids
    // Text (inherited, as in SVG).
    std::string fontFamily = "sans-serif";
    float fontSize = 16, letterSpacing = 0;
    bool bold = false, italic = false, underline = false, strike = false;
    int anchor = 0; // start, middle, end
};

// The element's presentation attributes and style="" declarations over the inherited style.
Style StyleFor(const pugi::xml_node& el, Style inherited, float diag)
{
    Style s = inherited;
    s.opacity = 1; // opacity is not inherited (it multiplies down through NanoVG's global alpha)
    std::map<std::string, std::string> props;
    for (const char* name : {"fill", "stroke", "stroke-width", "opacity", "fill-opacity", "stroke-opacity", "fill-rule", "stroke-linecap",
             "stroke-linejoin", "stroke-miterlimit", "visibility", "display", "shape-rendering", "font-family", "font-size", "font-weight",
             "font-style", "text-anchor", "letter-spacing", "text-decoration", "stroke-dasharray", "stroke-dashoffset", "marker", "marker-start",
             "marker-end"})
        if (pugi::xml_attribute a = el.attribute(name))
            props[name] = a.value();
    // style="name: value; ..." wins over the attributes.
    const std::string style = el.attribute("style").value();
    size_t i = 0;
    while (i < style.size()) {
        const size_t semi = std::min(style.find(';', i), style.size());
        const std::string decl = style.substr(i, semi - i);
        if (const size_t colon = decl.find(':'); colon != std::string::npos)
            props[Lower(Trim(decl.substr(0, colon)))] = Trim(decl.substr(colon + 1));
        i = semi + 1;
    }
    for (const auto& [k, v] : props) {
        if (k == "fill")
            s.fill = v;
        else if (k == "stroke")
            s.stroke = v;
        else if (k == "stroke-width")
            s.strokeWidth = Length(v, diag, 1);
        else if (k == "opacity")
            s.opacity = std::clamp(std::strtof(v.c_str(), nullptr), 0.f, 1.f);
        else if (k == "fill-opacity")
            s.fillOpacity = std::clamp(std::strtof(v.c_str(), nullptr), 0.f, 1.f);
        else if (k == "stroke-opacity")
            s.strokeOpacity = std::clamp(std::strtof(v.c_str(), nullptr), 0.f, 1.f);
        else if (k == "fill-rule")
            s.fillRule = Lower(v);
        else if (k == "stroke-linecap")
            s.lineCap = Lower(v);
        else if (k == "stroke-linejoin")
            s.lineJoin = Lower(v);
        else if (k == "stroke-miterlimit")
            s.miterLimit = std::strtof(v.c_str(), nullptr);
        else if (k == "stroke-dasharray") {
            s.dash.clear();
            if (Lower(Trim(v)) != "none")
                for (float d : Numbers(v.c_str()))
                    s.dash.push_back(std::max(0.f, d));
        } else if (k == "stroke-dashoffset")
            s.dashOffset = std::strtof(v.c_str(), nullptr);
        else if (k == "marker" || k == "marker-start" || k == "marker-end") {
            // url(#id), or none.
            std::string id;
            const std::string t = Trim(v);
            if (const size_t h = t.find('#'); t.rfind("url(", 0) == 0 && h != std::string::npos)
                id = t.substr(h + 1, t.find(')', h) == std::string::npos ? std::string::npos : t.find(')', h) - h - 1);
            if (k != "marker-end")
                s.markerStart = id;
            if (k != "marker-start")
                s.markerEnd = id;
        }
        else if (k == "visibility")
            s.visible = Lower(v) == "visible" || Lower(v) == "inherit";
        else if (k == "display" && Lower(v) == "none")
            s.visible = false;
        else if (k == "shape-rendering")
            s.crisp = Lower(v) == "crispedges" || Lower(v) == "optimizespeed";
        else if (k == "font-family")
            s.fontFamily = v;
        else if (k == "font-size")
            s.fontSize = std::max(0.f, Length(v, s.fontSize, s.fontSize));
        else if (k == "font-weight") {
            const std::string w = Lower(v);
            s.bold = w == "bold" || w == "bolder" || std::atoi(w.c_str()) >= 600;
        } else if (k == "font-style")
            s.italic = Lower(v) == "italic" || Lower(v) == "oblique";
        else if (k == "text-anchor")
            s.anchor = Lower(v) == "middle" ? 1 : Lower(v) == "end" ? 2 : 0;
        else if (k == "letter-spacing")
            s.letterSpacing = Lower(v) == "normal" ? 0.f : Length(v, s.fontSize);
        else if (k == "text-decoration") {
            s.underline = Lower(v).find("underline") != std::string::npos;
            s.strike = Lower(v).find("line-through") != std::string::npos;
        }
    }
    return s;
}

// ---- images ----------------------------------------------------------------------------------

std::string DecodeBase64(std::string_view in)
{
    static const auto table = [] {
        std::array<int8_t, 256> t{};
        t.fill(-1);
        const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i)
            t[static_cast<unsigned char>(chars[i])] = int8_t(i);
        t['-'] = 62; // URL-safe alphabet too
        t['_'] = 63;
        return t;
    }();
    std::string out;
    out.reserve(in.size() * 3 / 4);
    unsigned acc = 0;
    int bits = 0;
    for (char ch : in) {
        const int v = table[static_cast<unsigned char>(ch)];
        if (v < 0)
            continue; // padding, white space
        acc = acc << 6 | unsigned(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += char((acc >> bits) & 0xFF);
        }
    }
    return out;
}

// NanoVG textures of the images SVGs embed (data: URIs), repeating, by their href. Kept while used; an image
// unused for many drawings is deleted.
struct ImageCache {
    struct Entry {
        int image = 0, width = 0, height = 0;
        unsigned lastUse = 0;
    };
    NVGcontext* vg = nullptr;
    std::unordered_map<std::string, Entry> entries;
    unsigned drawing = 0;

    void Begin(NVGcontext* context)
    {
        if (vg != context) {
            entries.clear(); // another context: its textures are not ours to delete
            vg = context;
        }
        ++drawing;
        if (entries.size() > 32)
            std::erase_if(entries, [&](const auto& kv) {
                if (drawing - kv.second.lastUse < 64)
                    return false;
                nvgDeleteImage(vg, kv.second.image);
                return true;
            });
    }

    const Entry* Get(const std::string& href)
    {
        if (auto it = entries.find(href); it != entries.end()) {
            it->second.lastUse = drawing;
            return it->second.image ? &it->second : nullptr;
        }
        Entry e;
        e.lastUse = drawing;
        // data:[<type>][;base64],<data>
        if (href.rfind("data:", 0) == 0) {
            const size_t comma = href.find(',');
            if (comma != std::string::npos && href.substr(0, comma).find(";base64") != std::string::npos) {
                const std::string bytes = DecodeBase64(std::string_view(href).substr(comma + 1));
                int n = 0;
                if (unsigned char* px = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()), &e.width,
                        &e.height, &n, 4)) {
                    e.image = nvgCreateImageRGBA(vg, e.width, e.height, NVG_IMAGE_REPEATX | NVG_IMAGE_REPEATY, px);
                    stbi_image_free(px);
                }
            }
        }
        auto& stored = entries[href] = e;
        return stored.image ? &stored : nullptr;
    }
};

ImageCache& Images()
{
    static ImageCache cache;
    return cache;
}

// ---- the drawing ---------------------------------------------------------------------------

class Drawer {
public:
    Drawer(NVGcontext* vg, const pugi::xml_document& doc, float vw, float vh) : vg_(vg), vw_(vw), vh_(vh)
    {
        // Elements by id, for gradients and <use>, wherever they are.
        std::vector<pugi::xml_node> stack{doc.document_element()};
        while (!stack.empty()) {
            pugi::xml_node n = stack.back();
            stack.pop_back();
            if (const char* id = n.attribute("id").value(); *id)
                ids_[id] = n;
            for (pugi::xml_node c : n.children())
                if (c.type() == pugi::node_element)
                    stack.push_back(c);
        }
        diag_ = std::sqrt((vw * vw + vh * vh) / 2);
    }

    void Children(const pugi::xml_node& parent, const Style& style, int depth)
    {
        for (pugi::xml_node c : parent.children())
            if (c.type() == pugi::node_element)
                Element(c, style, depth);
    }

    void Element(const pugi::xml_node& el, const Style& inherited, int depth)
    {
        if (depth > 32)
            return;
        const std::string name = Local(el.name());
        if (name == "defs" || name == "linearGradient" || name == "radialGradient" || name == "symbol" || name == "title" || name == "desc" ||
            name == "metadata" || name == "style" || name == "clipPath" || name == "mask" || name == "pattern" || name == "marker")
            return;
        const Style style = StyleFor(el, inherited, diag_);
        if (!style.visible && (name == "g" || name == "svg"))
            return;
        nvgSave(vg_);
        if (const char* t = el.attribute("transform").value(); *t) {
            const Xf m = ParseTransform(t);
            nvgTransform(vg_, m.a, m.b, m.c, m.d, m.e, m.f);
        }
        // Group opacity multiplies down (an approximation: SVG would composite the group first).
        const float savedAlpha = alpha_;
        alpha_ *= style.opacity;
        nvgGlobalAlpha(vg_, alpha_);
        if (name == "g" || name == "a" || name == "switch") {
            Children(el, style, depth + 1);
        } else if (name == "svg") {
            // A nested <svg>: its own viewport.
            const float x = Length(el.attribute("x").value(), vw_), y = Length(el.attribute("y").value(), vh_);
            nvgTranslate(vg_, x, y);
            Children(el, style, depth + 1);
        } else if (name == "use") {
            std::string ref = el.attribute("href").value();
            if (ref.empty())
                ref = el.attribute("xlink:href").value();
            if (!ref.empty() && ref[0] == '#')
                if (auto it = ids_.find(ref.substr(1)); it != ids_.end()) {
                    nvgTranslate(vg_, Length(el.attribute("x").value(), vw_), Length(el.attribute("y").value(), vh_));
                    if (Local(it->second.name()) == "symbol")
                        Children(it->second, style, depth + 1);
                    else
                        Element(it->second, style, depth + 1);
                }
        } else if (name == "text") {
            if (style.visible)
                Text(el, style);
        } else if (style.visible) {
            Path path;
            if (Shape(el, name, path))
                Paint(path, style, name == "line" || name == "polyline");
        }
        alpha_ = savedAlpha;
        nvgRestore(vg_);
    }

    // SVG <text>: its runs of characters, and <tspan>s (each may start at its own x, y, dx, dy), in the fonts of
    // the FontLibrary. Glyphs are filled (a colour or gradient) by NanoVG, and outlined from the font's glyph shapes.
    void Text(const pugi::xml_node& el, const Style& style)
    {
        float x = FirstNumber(el, "x"), y = FirstNumber(el, "y");
        Run(el, style, x, y, 0);
    }

    static float FirstNumber(const pugi::xml_node& el, const char* name)
    {
        const std::vector<float> v = Numbers(el.attribute(name).value());
        return v.empty() ? 0.f : v[0];
    }

    void Run(const pugi::xml_node& el, const Style& style, float& x, float& y, int depth)
    {
        if (depth > 8)
            return;
        for (pugi::xml_node c : el.children()) {
            if (c.type() == pugi::node_pcdata || c.type() == pugi::node_cdata) {
                std::string text = c.value();
                // Line breaks in the source are spaces, as in SVG.
                std::replace(text.begin(), text.end(), '\n', ' ');
                std::replace(text.begin(), text.end(), '\r', ' ');
                std::replace(text.begin(), text.end(), '\t', ' ');
                x += DrawRun(text, style, x, y);
            } else if (c.type() == pugi::node_element && Local(c.name()) == "tspan") {
                const Style st = StyleFor(c, style, diag_);
                if (!st.visible)
                    continue;
                if (c.attribute("x"))
                    x = FirstNumber(c, "x");
                if (c.attribute("y"))
                    y = FirstNumber(c, "y");
                x += FirstNumber(c, "dx");
                y += FirstNumber(c, "dy");
                Run(c, st, x, y, depth + 1);
            }
        }
    }

    // One run of text at (x, y) (the baseline; x as text-anchor says); returns how far it goes.
    float DrawRun(const std::string& text, const Style& st, float x, float y)
    {
        if (text.empty() || st.fontSize <= 0)
            return 0;
        const FontFace* face = Fonts().Find(st.fontFamily, st.bold, st.italic);
        const int font = face ? Fonts().NvgFont(vg_, *face) : -1;
        if (font < 0)
            return 0;
        nvgFontFaceId(vg_, font);
        nvgFontSize(vg_, st.fontSize);
        nvgTextLetterSpacing(vg_, st.letterSpacing);
        nvgTextAlign(vg_, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
        float bounds[4];
        const float width = nvgTextBounds(vg_, 0, 0, text.c_str(), nullptr, bounds);
        const float left = st.anchor == 1 ? x - width / 2 : st.anchor == 2 ? x - width : x;
        const std::string fill = Trim(st.fill);
        bool drawn = false;
        if (Lower(fill).rfind("url(", 0) == 0) {
            // NanoVG's text takes only a paint's first colour (its glyph texture replaces the paint's image), so a
            // gradient or pattern goes on afterwards: the text white in a layer of its own, then the paint over it
            // only where the text is.
            NVGpaint paint;
            Xf px;
            const std::array<float, 4> box{left, y - st.fontSize * 0.8f, left + width, y + st.fontSize * 0.2f};
            if (GradientPaint(fill, st.fillOpacity, box, paint, px)) {
                nvgBeginLayer(vg_, nullptr);
                nvgFillColor(vg_, nvgRGB(255, 255, 255));
                nvgText(vg_, left, y, text.c_str(), nullptr);
                const float thick = std::max(1.f, st.fontSize / 15);
                for (const auto& [on, at] : {std::pair{st.underline, y + st.fontSize * 0.12f}, std::pair{st.strike, y - st.fontSize * 0.3f}})
                    if (on) {
                        nvgBeginPath(vg_);
                        nvgRect(vg_, left, at - thick / 2, width, thick);
                        nvgFill(vg_);
                    }
                nvgGlobalCompositeOperation(vg_, NVG_SOURCE_IN);
                nvgBeginPath(vg_);
                nvgRect(vg_, left + bounds[0] - st.fontSize, y + bounds[1] - st.fontSize, bounds[2] - bounds[0] + 2 * st.fontSize,
                    bounds[3] - bounds[1] + 2 * st.fontSize);
                nvgFillPaint(vg_, Placed(paint, px));
                nvgFill(vg_);
                nvgEndLayer(vg_);
                StrokeRun(text, st, *face, left, y, width);
                return st.anchor == 0 ? width : 0;
            }
        } else if (auto c = ParseColor(Lower(fill))) {
            c->a *= st.fillOpacity;
            nvgFillColor(vg_, *c);
            drawn = true;
        }
        if (drawn) {
            nvgText(vg_, left, y, text.c_str(), nullptr);
            // Underline and line-through, as bars the glyphs' colour.
            const float thick = std::max(1.f, st.fontSize / 15);
            for (const auto& [on, at] : {std::pair{st.underline, y + st.fontSize * 0.12f}, std::pair{st.strike, y - st.fontSize * 0.3f}})
                if (on) {
                    nvgBeginPath(vg_);
                    nvgRect(vg_, left, at - thick / 2, width, thick);
                    nvgFill(vg_);
                }
        }
        StrokeRun(text, st, *face, left, y, width);
        return st.anchor == 0 ? width : 0;
    }

    // A run's outline (a stroke on text): its glyphs' shapes from the font, stroked with the stroke's paint.
    void StrokeRun(const std::string& text, const Style& st, const FontFace& face, float left, float y, float width)
    {
        const std::string stroke = Trim(st.stroke);
        if (stroke.empty() || Lower(stroke) == "none" || st.strokeWidth <= 0)
            return;
        std::vector<FontLibrary::OutlineCmd> cmds;
        if (!Fonts().TextOutline(face, text, st.fontSize, st.letterSpacing, cmds) || cmds.empty())
            return;
        // The glyphs' contours (each closed) as a path; quadratic curves as cubic ones.
        Path outline;
        float cx = 0, cy = 0;
        bool open = false;
        for (const auto& c : cmds) {
            const float* p = c.p;
            switch (c.op) {
            case 0:
                if (open)
                    outline.Close();
                outline.MoveTo(left + p[0], y + p[1]);
                open = true;
                break;
            case 1: outline.LineTo(left + p[0], y + p[1]); break;
            case 2: {
                const float qx = left + p[0], qy = y + p[1], ex = left + p[2], ey = y + p[3];
                outline.CubicTo(cx + 2.f / 3 * (qx - cx), cy + 2.f / 3 * (qy - cy), ex + 2.f / 3 * (qx - ex), ey + 2.f / 3 * (qy - ey), ex, ey);
                break;
            }
            case 3: outline.CubicTo(left + p[0], y + p[1], left + p[2], y + p[3], left + p[4], y + p[5]); break;
            }
            // The current point (for the next quadratic curve).
            if (c.op == 0 || c.op == 1)
                cx = left + p[0], cy = y + p[1];
            else if (c.op == 2)
                cx = left + p[2], cy = y + p[3];
            else
                cx = left + p[4], cy = y + p[5];
        }
        if (open)
            outline.Close();
        EmitStroke(outline, st);
        nvgStrokeWidth(vg_, st.strokeWidth);
        nvgLineJoin(vg_, st.lineJoin == "round" ? NVG_ROUND : st.lineJoin == "bevel" ? NVG_BEVEL : NVG_MITER);
        nvgMiterLimit(vg_, st.miterLimit);
        if (Lower(stroke).rfind("url(", 0) == 0) {
            NVGpaint paint;
            Xf px;
            const std::array<float, 4> box{left, y - st.fontSize * 0.8f, left + width, y + st.fontSize * 0.2f};
            if (!GradientPaint(stroke, st.strokeOpacity, box, paint, px))
                return;
            nvgStrokePaint(vg_, Placed(paint, px));
        } else if (auto c = ParseColor(Lower(stroke))) {
            c->a *= st.strokeOpacity;
            nvgStrokeColor(vg_, *c);
        } else {
            return;
        }
        nvgStroke(vg_);
    }

    // A shape element as a path in its own user units; false for what is not a shape.
    bool ShapePath(const pugi::xml_node& el, Path& path) { return Shape(el, Local(el.name()), path); }

    // A shape's bounding box in its own user units (before its transform); false for what is not a shape.
    bool LocalBounds(const pugi::xml_node& el, std::array<float, 4>& bbox)
    {
        Path path;
        if (!Shape(el, Local(el.name()), path))
            return false;
        bbox = {1e9f, 1e9f, -1e9f, -1e9f};
        for (const auto& sp : Flatten(path))
            for (const auto& p : sp) {
                bbox[0] = std::min(bbox[0], p[0]);
                bbox[1] = std::min(bbox[1], p[1]);
                bbox[2] = std::max(bbox[2], p[0]);
                bbox[3] = std::max(bbox[3], p[1]);
            }
        return bbox[2] >= bbox[0];
    }

private:
    static std::string Local(const char* n)
    {
        const char* colon = std::strchr(n, ':');
        return colon ? colon + 1 : n;
    }

    float Attr(const pugi::xml_node& el, const char* name, float percentOf, float fallback = 0)
    {
        return Length(el.attribute(name).value(), percentOf, fallback);
    }

    bool Shape(const pugi::xml_node& el, const std::string& name, Path& path)
    {
        if (name == "path") {
            path = ParsePathData(el.attribute("d").value());
        } else if (name == "rect") {
            const float x = Attr(el, "x", vw_), y = Attr(el, "y", vh_), w = Attr(el, "width", vw_), h = Attr(el, "height", vh_);
            if (w <= 0 || h <= 0)
                return false;
            float rx = Attr(el, "rx", vw_, -1), ry = Attr(el, "ry", vh_, -1);
            if (rx < 0)
                rx = ry;
            if (ry < 0)
                ry = rx;
            rx = std::clamp(rx, 0.f, w / 2);
            ry = std::clamp(ry, 0.f, h / 2);
            if (rx <= 0 || ry <= 0) {
                path.MoveTo(x, y), path.LineTo(x + w, y), path.LineTo(x + w, y + h), path.LineTo(x, y + h), path.Close();
            } else {
                path.MoveTo(x + rx, y);
                path.LineTo(x + w - rx, y);
                ArcTo(path, x + w - rx, y, rx, ry, 0, false, true, x + w, y + ry);
                path.LineTo(x + w, y + h - ry);
                ArcTo(path, x + w, y + h - ry, rx, ry, 0, false, true, x + w - rx, y + h);
                path.LineTo(x + rx, y + h);
                ArcTo(path, x + rx, y + h, rx, ry, 0, false, true, x, y + h - ry);
                path.LineTo(x, y + ry);
                ArcTo(path, x, y + ry, rx, ry, 0, false, true, x + rx, y);
                path.Close();
            }
        } else if (name == "circle" || name == "ellipse") {
            const float cx = Attr(el, "cx", vw_), cy = Attr(el, "cy", vh_);
            const float rx = name == "circle" ? Attr(el, "r", diag_) : Attr(el, "rx", vw_);
            const float ry = name == "circle" ? rx : Attr(el, "ry", vh_);
            if (rx <= 0 || ry <= 0)
                return false;
            EllipsePath(path, cx, cy, rx, ry);
        } else if (name == "line") {
            path.MoveTo(Attr(el, "x1", vw_), Attr(el, "y1", vh_));
            path.LineTo(Attr(el, "x2", vw_), Attr(el, "y2", vh_));
        } else if (name == "text") {
            // Text's box (for picking it out and its bounds): each line as wide as its font makes it (about 0.55 em a
            // character when the font cannot be read), its lines from the <tspan>s.
            const float size = Length(el.attribute("font-size").value(), diag_, 16);
            const float spacing = Length(el.attribute("letter-spacing").value(), size, 0);
            const std::string anchor = el.attribute("text-anchor").value();
            const std::string weight = Lower(el.attribute("font-weight").value()), slant = Lower(el.attribute("font-style").value());
            const bool bold = weight == "bold" || weight == "bolder" || std::atoi(weight.c_str()) >= 600;
            const bool italic = slant == "italic" || slant == "oblique";
            const std::string family = el.attribute("font-family") ? el.attribute("font-family").value() : "sans-serif";
            const FontFace* face = Fonts().Find(family, bold, italic);
            float x = Length(el.attribute("x").value(), vw_), y = Length(el.attribute("y").value(), vh_);
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            auto line = [&](const std::string& t, float lx, float ly) {
                size_t chars = 0;
                for (unsigned char ch : t)
                    chars += (ch & 0xC0) != 0x80; // UTF-8 characters
                const float measured = face ? Fonts().TextWidth(*face, t, size, spacing) : -1.f;
                const float w = measured >= 0 ? measured : float(chars) * (size * 0.55f + spacing);
                const float l = anchor == "middle" ? lx - w / 2 : anchor == "end" ? lx - w : lx;
                x0 = std::min(x0, l), x1 = std::max(x1, l + w);
                y0 = std::min(y0, ly - size * 0.8f), y1 = std::max(y1, ly + size * 0.25f);
            };
            bool spans = false;
            for (pugi::xml_node c : el.children()) {
                if (c.type() == pugi::node_element && Local(c.name()) == "tspan") {
                    spans = true;
                    if (c.attribute("x"))
                        x = Length(c.attribute("x").value(), vw_);
                    if (c.attribute("y"))
                        y = Length(c.attribute("y").value(), vh_);
                    y += Length(c.attribute("dy").value(), vh_);
                    line(c.child_value(), x, y);
                }
            }
            if (!spans)
                line(el.child_value(), x, y);
            if (x1 < x0)
                return false;
            path.MoveTo(x0, y0), path.LineTo(x1, y0), path.LineTo(x1, y1), path.LineTo(x0, y1), path.Close();
        } else if (name == "polyline" || name == "polygon") {
            const std::vector<float> v = Numbers(el.attribute("points").value());
            if (v.size() < 4)
                return false;
            path.MoveTo(v[0], v[1]);
            for (size_t i = 2; i + 1 < v.size(); i += 2)
                path.LineTo(v[i], v[i + 1]);
            if (name == "polygon")
                path.Close();
        } else {
            return false;
        }
        return !path.cmds.empty();
    }

    void Emit(const Path& path, const std::vector<int>& winding)
    {
        nvgBeginPath(vg_);
        int sub = -1;
        for (const Path::Cmd& c : path.cmds) {
            switch (c.op) {
            case Path::OpMove:
                nvgMoveTo(vg_, c.p[0], c.p[1]);
                ++sub;
                // Solid or hole, as worked out for the fill (a stroke's direction does not matter).
                nvgPathWinding(vg_, sub < int(winding.size()) ? winding[size_t(sub)] : NVG_SOLID);
                break;
            case Path::OpLine: nvgLineTo(vg_, c.p[0], c.p[1]); break;
            case Path::OpCubic: nvgBezierTo(vg_, c.p[0], c.p[1], c.p[2], c.p[3], c.p[4], c.p[5]); break;
            case Path::OpClose: nvgClosePath(vg_); break;
            }
        }
    }

    // Fill paint for "url(#id)" gradients; bbox is the shape's bounding box in user units.
    bool GradientPaint(const std::string& value, float opacity, const std::array<float, 4>& bbox, NVGpaint& paint, Xf& paintXf)
    {
        const size_t hash = value.find('#'), close = value.find(')');
        if (hash == std::string::npos)
            return false;
        auto it = ids_.find(Trim(value.substr(hash + 1, close == std::string::npos ? std::string::npos : close - hash - 1)));
        if (it == ids_.end())
            return false;
        pugi::xml_node g = it->second;
        const std::string kind = Local(g.name());
        if (kind == "pattern")
            return PatternPaint(g, opacity, bbox, paint, paintXf);
        if (kind != "linearGradient" && kind != "radialGradient")
            return false;
        // Attributes and stops may come from gradients it refers to (href).
        auto attr = [&](const char* name) -> std::string {
            for (pugi::xml_node n = g; n;) {
                if (pugi::xml_attribute a = n.attribute(name))
                    return a.value();
                std::string ref = n.attribute("href").value();
                if (ref.empty())
                    ref = n.attribute("xlink:href").value();
                auto r = ref.size() > 1 ? ids_.find(ref.substr(1)) : ids_.end();
                n = r == ids_.end() ? pugi::xml_node() : r->second;
            }
            return {};
        };
        std::vector<NVGcolorStop> stops;
        for (pugi::xml_node n = g; n && stops.empty();) {
            for (pugi::xml_node s : n.children())
                if (Local(s.name()) == "stop") {
                    Style st;
                    std::string color = s.attribute("stop-color").value(), op = s.attribute("stop-opacity").value();
                    const std::string style = s.attribute("style").value();
                    for (size_t i = 0; i < style.size();) {
                        const size_t semi = std::min(style.find(';', i), style.size());
                        const std::string decl = style.substr(i, semi - i);
                        if (const size_t colon = decl.find(':'); colon != std::string::npos) {
                            const std::string k = Lower(Trim(decl.substr(0, colon))), v = Trim(decl.substr(colon + 1));
                            if (k == "stop-color")
                                color = v;
                            else if (k == "stop-opacity")
                                op = v;
                        }
                        i = semi + 1;
                    }
                    NVGcolor c = ParseColor(color.empty() ? "black" : color).value_or(nvgRGBA(0, 0, 0, 0));
                    c.a *= (op.empty() ? 1.f : std::strtof(op.c_str(), nullptr)) * opacity;
                    float offset = Length(s.attribute("offset").value(), 1);
                    offset = std::clamp(offset, stops.empty() ? 0.f : stops.back().offset, 1.f);
                    stops.push_back({offset, c, 0});
                }
            std::string ref = n.attribute("href").value();
            if (ref.empty())
                ref = n.attribute("xlink:href").value();
            auto r = ref.size() > 1 ? ids_.find(ref.substr(1)) : ids_.end();
            n = r == ids_.end() ? pugi::xml_node() : r->second;
        }
        if (stops.empty())
            return false;
        if (stops.size() == 1)
            stops.push_back(stops[0]);
        // More than NVG_MAX_GRADIENT_STOPS stops go through NanoVGX2's colour ramp texture.
        const bool userSpace = attr("gradientUnits") == "userSpaceOnUse";
        // Gradient coordinates: fractions of the bounding box, or user units.
        paintXf = userSpace ? Xf{} : Xf{bbox[2] - bbox[0], 0, 0, bbox[3] - bbox[1], bbox[0], bbox[1]};
        if (const std::string t = attr("gradientTransform"); !t.empty())
            paintXf = paintXf * ParseTransform(t);
        auto coord = [&](const char* name, float fallback, float percentOf) {
            const std::string v = attr(name);
            if (v.empty())
                return fallback;
            return userSpace ? Length(v, percentOf) : Length(v, 1);
        };
        const int n = int(stops.size());
        if (kind == "linearGradient") {
            const float x1 = coord("x1", 0, vw_), y1 = coord("y1", 0, vh_), x2 = coord("x2", userSpace ? vw_ : 1, vw_), y2 = coord("y2", 0, vh_);
            paint = nvgLinearGradientStops(vg_, x1, y1, x2, y2, stops.data(), n, 0);
        } else {
            const float cx = coord("cx", userSpace ? vw_ / 2 : 0.5f, vw_), cy = coord("cy", userSpace ? vh_ / 2 : 0.5f, vh_);
            const float r = coord("r", userSpace ? diag_ / 2 : 0.5f, diag_);
            paint = nvgRadialGradientStops(vg_, cx, cy, r, r, stops.data(), n, 0);
        }
        return true;
    }

    // Fill paint for a <pattern> whose tile is one <image> (a data: URI): the image repeated with the tile's period.
    bool PatternPaint(const pugi::xml_node& pattern, float opacity, const std::array<float, 4>& bbox, NVGpaint& paint, Xf& paintXf)
    {
        pugi::xml_node image;
        for (pugi::xml_node c : pattern.children())
            if (Local(c.name()) == "image") {
                image = c;
                break;
            }
        if (!image)
            return false;
        std::string href = image.attribute("href").value();
        if (href.empty())
            href = image.attribute("xlink:href").value();
        const ImageCache::Entry* tex = Images().Get(href);
        if (!tex)
            return false;
        const float bw = bbox[2] - bbox[0], bh = bbox[3] - bbox[1];
        const bool tileBox = std::string(pattern.attribute("patternUnits").value()) != "userSpaceOnUse";
        const bool contentBox = std::string(pattern.attribute("patternContentUnits").value()) == "objectBoundingBox";
        float tx = Length(pattern.attribute("x").value(), tileBox ? 1 : vw_), ty = Length(pattern.attribute("y").value(), tileBox ? 1 : vh_);
        if (tileBox) {
            tx = bbox[0] + tx * bw;
            ty = bbox[1] + ty * bh;
        }
        // The image in the tile (content units); its size defaults to its pixels.
        float ix = Length(image.attribute("x").value(), contentBox ? 1 : vw_), iy = Length(image.attribute("y").value(), contentBox ? 1 : vh_);
        float iw = Length(image.attribute("width").value(), contentBox ? 1 : vw_, contentBox ? 1 : float(tex->width));
        float ih = Length(image.attribute("height").value(), contentBox ? 1 : vh_, contentBox ? 1 : float(tex->height));
        if (contentBox) {
            ix *= bw, iy *= bh, iw *= bw, ih *= bh;
        }
        if (iw <= 0 || ih <= 0)
            return false;
        paintXf = ParseTransform(pattern.attribute("patternTransform").value());
        paint = nvgImagePattern(vg_, tx + ix, ty + iy, iw, ih, 0, tex->image, opacity);
        return true;
    }

    // The paint with the paint server's placement (bounding box, gradientTransform) folded into it. The current
    // transform must stay as it is: NanoVG scales stroke widths by it.
    static NVGpaint Placed(NVGpaint paint, const Xf& px)
    {
        const float m[6] = {px.a, px.b, px.c, px.d, px.e, px.f};
        nvgTransformMultiply(paint.xform, m);
        return paint;
    }

    void Paint(const Path& path, const Style& given, bool openShape)
    {
        // Inside a <marker>: context-stroke and context-fill are the paints of the line it is drawn on.
        Style style = given;
        for (std::string* paint : {&style.fill, &style.stroke}) {
            const std::string v = Lower(Trim(*paint));
            if (v == "context-stroke")
                *paint = contextStroke_;
            else if (v == "context-fill")
                *paint = contextFill_;
        }
        nvgShapeAntiAlias(vg_, style.crisp ? 0 : 1);
        PaintShape(path, style, openShape);
        DrawMarkers(path, style);
        nvgShapeAntiAlias(vg_, 1);
    }

    // The path's subpaths as points (closed ones back to their start), curves in short straight pieces.
    static std::vector<std::vector<std::array<float, 2>>> Polylines(const Path& path)
    {
        std::vector<std::vector<std::array<float, 2>>> out;
        float cx = 0, cy = 0, sx = 0, sy = 0;
        for (const Path::Cmd& c : path.cmds) {
            switch (c.op) {
            case Path::OpMove:
                out.push_back({{c.p[0], c.p[1]}});
                cx = sx = c.p[0], cy = sy = c.p[1];
                break;
            case Path::OpLine:
                if (out.empty())
                    out.push_back({{cx, cy}});
                out.back().push_back({c.p[0], c.p[1]});
                cx = c.p[0], cy = c.p[1];
                break;
            case Path::OpCubic: {
                if (out.empty())
                    out.push_back({{cx, cy}});
                // Pieces by the control polygon's length (about two units each).
                const float len = std::hypot(c.p[0] - cx, c.p[1] - cy) + std::hypot(c.p[2] - c.p[0], c.p[3] - c.p[1]) +
                    std::hypot(c.p[4] - c.p[2], c.p[5] - c.p[3]);
                const int n = std::clamp(int(len / 2), 4, 64);
                for (int i = 1; i <= n; ++i) {
                    const float t = float(i) / float(n), u = 1 - t;
                    out.back().push_back({u * u * u * cx + 3 * u * u * t * c.p[0] + 3 * u * t * t * c.p[2] + t * t * t * c.p[4],
                        u * u * u * cy + 3 * u * u * t * c.p[1] + 3 * u * t * t * c.p[3] + t * t * t * c.p[5]});
                }
                cx = c.p[4], cy = c.p[5];
                break;
            }
            case Path::OpClose:
                if (!out.empty() && !out.back().empty() && (out.back().back()[0] != sx || out.back().back()[1] != sy))
                    out.back().push_back({sx, sy});
                cx = sx, cy = sy;
                break;
            }
        }
        return out;
    }

    // The stroke's path: the path itself, or with stroke-dasharray its dashes (each subpath starting the pattern
    // afresh, as SVG does).
    void EmitStroke(const Path& path, const Style& style)
    {
        std::vector<float> dash = style.dash;
        if (dash.size() % 2)
            dash.insert(dash.end(), style.dash.begin(), style.dash.end()); // an odd list is repeated
        float total = 0;
        for (float d : dash)
            total += d;
        if (dash.empty() || total <= 0) {
            Emit(path, {});
            return;
        }
        nvgBeginPath(vg_);
        for (const auto& line : Polylines(path)) {
            if (line.size() < 2)
                continue;
            // Where the pattern starts: the offset into it.
            size_t at = 0;
            float left = std::fmod(style.dashOffset, total);
            if (left < 0)
                left += total;
            while (left >= dash[at]) {
                left -= dash[at];
                at = (at + 1) % dash.size();
            }
            float remaining = dash[at] - left;
            bool on = at % 2 == 0;
            if (on)
                nvgMoveTo(vg_, line[0][0], line[0][1]);
            for (size_t i = 1; i < line.size(); ++i) {
                float x = line[i - 1][0], y = line[i - 1][1];
                const float dx = line[i][0] - x, dy = line[i][1] - y, len = std::hypot(dx, dy);
                float done = 0;
                while (len - done > 1e-6f) {
                    const float step = std::min(remaining, len - done);
                    done += step;
                    x = line[i - 1][0] + dx * done / len, y = line[i - 1][1] + dy * done / len;
                    if (on)
                        nvgLineTo(vg_, x, y);
                    remaining -= step;
                    if (remaining <= 1e-6f) {
                        at = (at + 1) % dash.size();
                        remaining = dash[at];
                        on = at % 2 == 0;
                        if (on)
                            nvgMoveTo(vg_, x, y);
                    }
                }
            }
        }
    }

    // marker-start and marker-end: the <marker>s drawn at the path's first and last points.
    void DrawMarkers(const Path& path, const Style& style)
    {
        if ((style.markerStart.empty() && style.markerEnd.empty()) || markerDepth_ > 1)
            return;
        const auto lines = Polylines(path);
        if (lines.empty() || lines.front().empty())
            return;
        // A direction from a point to the first one apart from it along the line.
        auto direction = [](const std::vector<std::array<float, 2>>& pts, bool fromEnd) {
            const auto& p = fromEnd ? pts.back() : pts.front();
            for (size_t k = 1; k < pts.size(); ++k) {
                const auto& q = fromEnd ? pts[pts.size() - 1 - k] : pts[k];
                if (std::hypot(q[0] - p[0], q[1] - p[1]) > 1e-4f)
                    return fromEnd ? std::atan2(p[1] - q[1], p[0] - q[0]) : std::atan2(q[1] - p[1], q[0] - p[0]);
            }
            return 0.f;
        };
        if (!style.markerStart.empty())
            DrawMarker(style.markerStart, lines.front().front(), direction(lines.front(), false), true, style);
        if (!style.markerEnd.empty() && !lines.back().empty())
            DrawMarker(style.markerEnd, lines.back().back(), direction(lines.back(), true), false, style);
    }

    void DrawMarker(const std::string& id, std::array<float, 2> at, float angle, bool start, const Style& line)
    {
        const auto it = ids_.find(id);
        if (it == ids_.end() || Local(it->second.name()) != "marker")
            return;
        const pugi::xml_node m = it->second;
        const std::string orient = Lower(Trim(m.attribute("orient").value()));
        float turn = 0;
        if (orient == "auto")
            turn = angle;
        else if (orient == "auto-start-reverse")
            turn = start ? angle + kPi : angle;
        else
            turn = std::strtof(orient.c_str(), nullptr) * kPi / 180;
        const bool strokeUnits = Trim(m.attribute("markerUnits").value()) != "userSpaceOnUse";
        const float mw = Length(m.attribute("markerWidth").value(), vw_, 3), mh = Length(m.attribute("markerHeight").value(), vh_, 3);
        const float refX = std::strtof(m.attribute("refX").value(), nullptr), refY = std::strtof(m.attribute("refY").value(), nullptr);
        nvgSave(vg_);
        nvgTranslate(vg_, at[0], at[1]);
        nvgRotate(vg_, turn);
        if (strokeUnits)
            nvgScale(vg_, line.strokeWidth, line.strokeWidth);
        const std::vector<float> box = Numbers(m.attribute("viewBox").value());
        if (box.size() == 4 && box[2] > 0 && box[3] > 0) {
            const float k = std::min(mw / box[2], mh / box[3]);
            nvgScale(vg_, k, k);
        }
        nvgTranslate(vg_, -refX, -refY);
        const std::string savedStroke = contextStroke_, savedFill = contextFill_;
        contextStroke_ = line.stroke, contextFill_ = line.fill;
        ++markerDepth_;
        Children(m, StyleFor(m, Style{}, diag_), 1);
        --markerDepth_;
        contextStroke_ = savedStroke, contextFill_ = savedFill;
        nvgRestore(vg_);
    }

    void PaintShape(const Path& path, const Style& style, bool openShape)
    {
        const auto flat = Flatten(path);
        std::array<float, 4> bbox{1e9f, 1e9f, -1e9f, -1e9f};
        for (const auto& sp : flat)
            for (const auto& p : sp) {
                bbox[0] = std::min(bbox[0], p[0]);
                bbox[1] = std::min(bbox[1], p[1]);
                bbox[2] = std::max(bbox[2], p[0]);
                bbox[3] = std::max(bbox[3], p[1]);
            }
        // Fill: evenodd by nesting depth; nonzero keeps each subpath's direction.
        if (!openShape || style.fill != "none") {
            // Each subpath marked solid or hole (NanoVG then turns it the way its antialiased edge expects; a solid
            // left turning clockwise gets its edge drawn on the wrong side, leaving notches where the edge runs
            // straight up or across). evenodd: by nesting depth. nonzero: a subpath inside another is a hole when
            // it runs against the one round it, else solid; one inside none is solid.
            std::vector<int> winding(flat.size(), NVG_SOLID);
            auto inside = [](const std::vector<std::array<float, 2>>& poly, std::array<float, 2> p) {
                bool in = false;
                for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
                    if (((poly[i][1] > p[1]) != (poly[j][1] > p[1])) &&
                        (p[0] < (poly[j][0] - poly[i][0]) * (p[1] - poly[i][1]) / (poly[j][1] - poly[i][1]) + poly[i][0]))
                        in = !in;
                return in;
            };
            auto area = [](const std::vector<std::array<float, 2>>& poly) {
                double a = 0;
                for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
                    a += double(poly[j][0]) * poly[i][1] - double(poly[i][0]) * poly[j][1];
                return a / 2;
            };
            if (flat.size() > 1) {
                std::vector<double> areas(flat.size());
                for (size_t i = 0; i < flat.size(); ++i)
                    areas[i] = flat[i].size() >= 3 ? area(flat[i]) : 0.0;
                for (size_t i = 0; i < flat.size(); ++i) {
                    int depth = 0;
                    int parent = -1; // the smallest subpath round this one
                    for (size_t j = 0; j < flat.size(); ++j)
                        if (j != i && flat[j].size() >= 3 && !flat[i].empty() && inside(flat[j], flat[i][0])) {
                            ++depth;
                            if (parent < 0 || std::fabs(areas[j]) < std::fabs(areas[size_t(parent)]))
                                parent = int(j);
                        }
                    if (style.fillRule == "evenodd")
                        winding[i] = depth % 2 ? NVG_HOLE : NVG_SOLID;
                    else
                        winding[i] = parent >= 0 && (areas[i] > 0) != (areas[size_t(parent)] > 0) ? NVG_HOLE : NVG_SOLID;
                }
            }
            // Ids in url(#id) keep their case.
            const std::string fill = Lower(Trim(style.fill)).rfind("url(", 0) == 0 ? Trim(style.fill) : Lower(Trim(style.fill));
            if (fill.rfind("url(", 0) == 0) {
                NVGpaint paint;
                Xf px;
                if (GradientPaint(fill, style.fillOpacity, bbox, paint, px)) {
                    Emit(path, winding);
                    nvgFillPaint(vg_, Placed(paint, px));
                    nvgFill(vg_);
                }
            } else if (auto c = ParseColor(fill)) {
                c->a *= style.fillOpacity;
                Emit(path, winding);
                nvgFillColor(vg_, *c);
                nvgFill(vg_);
            }
        }
        // Stroke.
        const std::string stroke = Lower(Trim(style.stroke)).rfind("url(", 0) == 0 ? Trim(style.stroke) : Lower(Trim(style.stroke));
        if (stroke == "none" || style.strokeWidth <= 0)
            return;
        EmitStroke(path, style);
        nvgStrokeWidth(vg_, style.strokeWidth);
        nvgLineCap(vg_, style.lineCap == "round" ? NVG_ROUND : style.lineCap == "square" ? NVG_SQUARE : NVG_BUTT);
        nvgLineJoin(vg_, style.lineJoin == "round" ? NVG_ROUND : style.lineJoin == "bevel" ? NVG_BEVEL : NVG_MITER);
        nvgMiterLimit(vg_, style.miterLimit);
        if (stroke.rfind("url(", 0) == 0) {
            NVGpaint paint;
            Xf px;
            if (GradientPaint(stroke, style.strokeOpacity, bbox, paint, px)) {
                nvgStrokePaint(vg_, Placed(paint, px));
                nvgStroke(vg_);
            }
        } else if (auto c = ParseColor(stroke)) {
            c->a *= style.strokeOpacity;
            nvgStrokeColor(vg_, *c);
            nvgStroke(vg_);
        }
    }

    NVGcontext* vg_;
    float vw_, vh_, diag_ = 1;
    float alpha_ = 1;
    std::map<std::string, pugi::xml_node> ids_;
    std::string contextStroke_ = "none", contextFill_ = "none"; // the line a marker is drawn on: its paints
    int markerDepth_ = 0;                                       // markers inside markers: not drawn
};

} // namespace

namespace {

// The root viewBox placed on the image (preserveAspectRatio); false without a usable viewBox.
bool RootPlacement(const pugi::xml_node& root, float width, float height, float& sx, float& sy, float& tx, float& ty, std::vector<float>& box)
{
    box = Numbers(root.attribute("viewBox").value());
    if (box.size() != 4 || box[2] <= 0 || box[3] <= 0)
        return false;
    const std::string par = Lower(root.attribute("preserveAspectRatio").value());
    sx = width / box[2];
    sy = height / box[3];
    tx = ty = 0;
    if (par.find("none") == std::string::npos) {
        const bool slice = par.find("slice") != std::string::npos;
        const float s = slice ? std::max(sx, sy) : std::min(sx, sy);
        sx = sy = s;
        const std::string align = par.empty() ? "xmidymid" : par.substr(0, par.find(' '));
        const float fx = align.find("xmin") != std::string::npos ? 0.f : align.find("xmax") != std::string::npos ? 1.f : 0.5f;
        const float fy = align.find("ymin") != std::string::npos ? 0.f : align.find("ymax") != std::string::npos ? 1.f : 0.5f;
        tx = (width - box[2] * s) * fx;
        ty = (height - box[3] * s) * fy;
    }
    // Image = s * (unit - box origin) + t.
    tx -= box[0] * sx;
    ty -= box[1] * sy;
    return true;
}

} // namespace

void SvgUnitsOnImage(const std::string& svg, float width, float height, float& scaleX, float& scaleY, float& offsetX, float& offsetY)
{
    scaleX = scaleY = 1;
    offsetX = offsetY = 0;
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str()))
        return;
    std::vector<float> box;
    if (!RootPlacement(doc.document_element(), width, height, scaleX, scaleY, offsetX, offsetY, box)) {
        scaleX = scaleY = 1;
        offsetX = offsetY = 0;
    }
}

bool DrawSvg(NVGcontext* vg, const std::string& svg, float width, float height, std::string& error)
{
    pugi::xml_document doc;
    const pugi::xml_parse_result result = doc.load_string(svg.c_str());
    if (!result) {
        error = std::string("The SVG could not be read: ") + result.description() + ".";
        return false;
    }
    pugi::xml_node root = doc.document_element();
    if (std::string_view(root.name()) != "svg" && !std::string_view(root.name()).ends_with(":svg")) {
        error = "The markup is not an <svg> element.";
        return false;
    }
    Images().Begin(vg);
    nvgSave(vg);
    // The root viewBox scaled into the image (preserveAspectRatio); without one, a unit is a pixel.
    float vw = width, vh = height, sx = 1, sy = 1, tx = 0, ty = 0;
    std::vector<float> box;
    if (RootPlacement(root, width, height, sx, sy, tx, ty, box)) {
        nvgTranslate(vg, tx, ty);
        nvgScale(vg, sx, sy);
        vw = box[2];
        vh = box[3];
    }
    Drawer drawer(vg, doc, vw, vh);
    drawer.Children(root, StyleFor(root, Style{}, std::sqrt((vw * vw + vh * vh) / 2)), 0);
    nvgRestore(vg);
    return true;
}

std::optional<unsigned> SvgColor(const std::string& value)
{
    const std::optional<NVGcolor> c = ParseColor(Lower(Trim(value)));
    if (!c || c->a <= 0)
        return std::nullopt;
    auto ch = [](float v) { return unsigned(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
    return ch(c->r) << 16 | ch(c->g) << 8 | ch(c->b);
}

bool SvgObjectGeometry(const std::string& svg, float width, float height, const std::string& path, std::array<float, 4>& bbox,
    std::array<float, 6>& toImage)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str()))
        return false;
    pugi::xml_node root = doc.document_element();
    float vw = width, vh = height, sx = 1, sy = 1, tx = 0, ty = 0;
    std::vector<float> box;
    Xf m;
    if (RootPlacement(root, width, height, sx, sy, tx, ty, box)) {
        m = {sx, 0, 0, sy, tx, ty};
        vw = box[2];
        vh = box[3];
    }
    // Down the path ("2/0": element children by index), through each element's transform.
    pugi::xml_node node = root;
    size_t i = 0;
    while (i < path.size()) {
        const size_t slash = std::min(path.find('/', i), path.size());
        const int want = std::atoi(path.substr(i, slash - i).c_str());
        i = slash + 1;
        int index = 0;
        pugi::xml_node next;
        for (pugi::xml_node c : node.children())
            if (c.type() == pugi::node_element && index++ == want) {
                next = c;
                break;
            }
        if (!next)
            return false;
        node = next;
        if (const char* t = node.attribute("transform").value(); *t)
            m = m * ParseTransform(t);
        if (std::string_view(node.name()) == "svg")
            m = m * Xf{1, 0, 0, 1, Length(node.attribute("x").value(), vw), Length(node.attribute("y").value(), vh)};
    }
    Drawer drawer(nullptr, doc, vw, vh);
    if (!drawer.LocalBounds(node, bbox))
        return false;
    toImage = {m.a, m.b, m.c, m.d, m.e, m.f};
    return true;
}

// ---- objects on the image (Object Selector) ---------------------------------------------------

namespace {

constexpr unsigned kKeepParse = pugi::parse_default | pugi::parse_comments | pugi::parse_declaration;

Xf Invert(const Xf& m)
{
    const float det = m.a * m.d - m.b * m.c;
    if (std::fabs(det) < 1e-12f)
        return {};
    return {m.d / det, -m.b / det, -m.c / det, m.a / det, (m.c * m.f - m.d * m.e) / det, (m.b * m.e - m.a * m.f) / det};
}

std::array<float, 2> Apply(const Xf& m, float x, float y)
{
    return {m.a * x + m.c * y + m.e, m.b * x + m.d * y + m.f};
}

bool IsHidden(const std::string& name)
{
    return name == "defs" || name == "linearGradient" || name == "radialGradient" || name == "symbol" || name == "title" || name == "desc" ||
           name == "metadata" || name == "style" || name == "clipPath" || name == "mask" || name == "pattern" || name == "marker";
}

std::string LocalName(const char* n)
{
    const char* colon = std::strchr(n, ':');
    return colon ? colon + 1 : n;
}

// A drawn shape with what places it on the image.
struct PlacedShape {
    std::string path;  // object path ("2/0")
    Path data;         // in the shape's own units
    Xf toImage;
    Style style;
    bool open = false; // line, polyline
};

// The root's placement on the image, and its viewport size in its own units.
Xf RootXf(const pugi::xml_node& root, float width, float height, float& vw, float& vh)
{
    float sx = 1, sy = 1, tx = 0, ty = 0;
    std::vector<float> box;
    vw = width;
    vh = height;
    if (!RootPlacement(root, width, height, sx, sy, tx, ty, box))
        return {};
    vw = box[2];
    vh = box[3];
    return {sx, 0, 0, sy, tx, ty};
}

void CollectShapes(Drawer& drawer, const pugi::xml_node& parent, const std::string& prefix, const Xf& m, const Style& inherited, float vw, float vh,
    float diag, int depth, std::vector<PlacedShape>& out)
{
    if (depth > 32)
        return;
    int index = 0;
    for (pugi::xml_node el : parent.children()) {
        if (el.type() != pugi::node_element)
            continue;
        const std::string path = prefix.empty() ? std::to_string(index) : prefix + "/" + std::to_string(index);
        ++index;
        const std::string name = LocalName(el.name());
        if (IsHidden(name))
            continue;
        const Style style = StyleFor(el, inherited, diag);
        if (!style.visible)
            continue;
        Xf em = m;
        if (const char* t = el.attribute("transform").value(); *t)
            em = em * ParseTransform(t);
        if (name == "g" || name == "a" || name == "switch") {
            CollectShapes(drawer, el, path, em, style, vw, vh, diag, depth + 1, out);
        } else if (name == "svg") {
            em = em * Xf{1, 0, 0, 1, Length(el.attribute("x").value(), vw), Length(el.attribute("y").value(), vh)};
            CollectShapes(drawer, el, path, em, style, vw, vh, diag, depth + 1, out);
        } else {
            PlacedShape s;
            if (!drawer.ShapePath(el, s.data))
                continue;
            s.path = path;
            s.toImage = em;
            s.style = style;
            s.open = name == "line" || name == "polyline";
            out.push_back(std::move(s));
        }
    }
}

struct Placed {
    pugi::xml_document doc;
    std::vector<PlacedShape> shapes;
    Xf root;
    float vw = 0, vh = 0;
};

bool PlaceShapes(const std::string& svg, float width, float height, Placed& out)
{
    if (!out.doc.load_string(svg.c_str(), kKeepParse))
        return false;
    pugi::xml_node root = out.doc.document_element();
    out.root = RootXf(root, width, height, out.vw, out.vh);
    const float diag = std::sqrt((out.vw * out.vw + out.vh * out.vh) / 2);
    Drawer drawer(nullptr, out.doc, out.vw, out.vh);
    CollectShapes(drawer, root, "", out.root, StyleFor(root, Style{}, diag), out.vw, out.vh, diag, 0, out.shapes);
    return true;
}

bool Under(const std::string& shapePath, const std::string& objectPath)
{
    return shapePath == objectPath || shapePath.starts_with(objectPath + "/");
}

float SegmentDistance(std::array<float, 2> p, std::array<float, 2> a, std::array<float, 2> b)
{
    const float dx = b[0] - a[0], dy = b[1] - a[1], len2 = dx * dx + dy * dy;
    const float t = len2 > 0 ? std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / len2, 0.f, 1.f) : 0.f;
    return std::hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy);
}

// Whether a shape covers an image point: inside its fill, or within reach of its outline.
bool Hits(const PlacedShape& s, float x, float y, float tolerance)
{
    const auto flat = Flatten(s.data);
    std::vector<std::vector<std::array<float, 2>>> img;
    for (const auto& sp : flat) {
        img.emplace_back();
        for (const auto& p : sp)
            img.back().push_back(Apply(s.toImage, p[0], p[1]));
    }
    const std::array<float, 2> pt{x, y};
    const bool filled = !s.open && Lower(Trim(s.style.fill)) != "none";
    if (filled) {
        bool in = false;
        for (const auto& poly : img)
            for (size_t i = 0, j = poly.empty() ? 0 : poly.size() - 1; i < poly.size(); j = i++)
                if (((poly[i][1] > y) != (poly[j][1] > y)) && (x < (poly[j][0] - poly[i][0]) * (y - poly[i][1]) / (poly[j][1] - poly[i][1]) + poly[i][0]))
                    in = !in;
        if (in)
            return true;
    }
    float reach = tolerance;
    if (Lower(Trim(s.style.stroke)) != "none") {
        const float scale = std::sqrt(std::fabs(s.toImage.a * s.toImage.d - s.toImage.b * s.toImage.c));
        reach = std::max(reach, s.style.strokeWidth * scale / 2);
    }
    for (const auto& poly : img) {
        for (size_t i = 1; i < poly.size(); ++i)
            if (SegmentDistance(pt, poly[i - 1], poly[i]) <= reach)
                return true;
        if (!s.open && poly.size() > 2 && SegmentDistance(pt, poly.back(), poly.front()) <= reach)
            return true;
    }
    return false;
}

} // namespace

std::string SvgObjectAt(const std::string& svg, float width, float height, float x, float y, float tolerance)
{
    Placed placed;
    if (!PlaceShapes(svg, width, height, placed))
        return {};
    // Top first: later shapes are drawn over earlier ones. The object is the root's child holding the shape.
    for (auto it = placed.shapes.rbegin(); it != placed.shapes.rend(); ++it)
        if (Hits(*it, x, y, tolerance))
            return it->path.substr(0, it->path.find('/'));
    return {};
}

std::vector<SvgOutline> SvgObjectOutlines(const std::string& svg, float width, float height, const std::string& path)
{
    std::vector<SvgOutline> out;
    Placed placed;
    if (path.empty() || !PlaceShapes(svg, width, height, placed))
        return out;
    for (const PlacedShape& s : placed.shapes) {
        if (!Under(s.path, path))
            continue;
        SvgOutline o;
        std::array<float, 2> start{0, 0};
        for (const Path::Cmd& c : s.data.cmds) {
            SvgOutline::Segment seg{};
            switch (c.op) {
            case Path::OpMove: {
                seg.op = 'M';
                const auto p = Apply(s.toImage, c.p[0], c.p[1]);
                seg.p[0] = p[0], seg.p[1] = p[1];
                start = p;
                o.nodes.push_back(p);
                break;
            }
            case Path::OpLine: {
                seg.op = 'L';
                const auto p = Apply(s.toImage, c.p[0], c.p[1]);
                seg.p[0] = p[0], seg.p[1] = p[1];
                o.nodes.push_back(p);
                break;
            }
            case Path::OpCubic: {
                seg.op = 'C';
                for (int i = 0; i < 3; ++i) {
                    const auto p = Apply(s.toImage, c.p[i * 2], c.p[i * 2 + 1]);
                    seg.p[i * 2] = p[0], seg.p[i * 2 + 1] = p[1];
                }
                o.nodes.push_back({seg.p[4], seg.p[5]});
                break;
            }
            case Path::OpClose:
                seg.op = 'Z';
                // The node closing the path back onto its start is the start node.
                if (o.nodes.size() > 1 && std::hypot(o.nodes.back()[0] - start[0], o.nodes.back()[1] - start[1]) < 0.01f)
                    o.nodes.pop_back();
                break;
            }
            o.segments.push_back(seg);
        }
        out.push_back(std::move(o));
    }
    return out;
}

bool SvgObjectBox(const std::string& svg, float width, float height, const std::string& path, std::array<float, 4>& box)
{
    Placed placed;
    if (path.empty() || !PlaceShapes(svg, width, height, placed))
        return false;
    box = {1e9f, 1e9f, -1e9f, -1e9f};
    for (const PlacedShape& s : placed.shapes) {
        if (!Under(s.path, path))
            continue;
        for (const auto& sp : Flatten(s.data))
            for (const auto& p : sp) {
                const auto q = Apply(s.toImage, p[0], p[1]);
                box[0] = std::min(box[0], q[0]);
                box[1] = std::min(box[1], q[1]);
                box[2] = std::max(box[2], q[0]);
                box[3] = std::max(box[3], q[1]);
            }
    }
    return box[2] >= box[0];
}

bool TransformSvgObject(std::string& svg, float width, float height, const std::string& path, const std::array<float, 6>& onImage)
{
    pugi::xml_document doc;
    if (path.empty() || !doc.load_string(svg.c_str(), kKeepParse))
        return false;
    pugi::xml_node node = doc.document_element();
    float vw = 0, vh = 0;
    Xf parent = RootXf(node, width, height, vw, vh);
    // Down the path; 'parent' ends as the transform of the object's parent onto the image.
    size_t i = 0;
    while (i < path.size()) {
        if (node != doc.document_element()) {
            if (const char* t = node.attribute("transform").value(); *t)
                parent = parent * ParseTransform(t);
            if (LocalName(node.name()) == "svg")
                parent = parent * Xf{1, 0, 0, 1, Length(node.attribute("x").value(), vw), Length(node.attribute("y").value(), vh)};
        }
        const size_t slash = std::min(path.find('/', i), path.size());
        const int want = std::atoi(path.substr(i, slash - i).c_str());
        i = slash + 1;
        int index = 0;
        pugi::xml_node next;
        for (pugi::xml_node c : node.children())
            if (c.type() == pugi::node_element && index++ == want) {
                next = c;
                break;
            }
        if (!next)
            return false;
        node = next;
    }
    // The object's own transform, then the change on the image expressed in its parent's units.
    const Xf a{onImage[0], onImage[1], onImage[2], onImage[3], onImage[4], onImage[5]};
    const Xf m = Invert(parent) * a * parent * ParseTransform(node.attribute("transform").value());
    const auto num = [](float v) { return std::format("{:.6g}", std::fabs(v) < 1e-6f ? 0.f : v); };
    const std::string value = m.a == 1 && m.b == 0 && m.c == 0 && m.d == 1
        ? std::format("translate({} {})", num(m.e), num(m.f))
        : std::format("matrix({} {} {} {} {} {})", num(m.a), num(m.b), num(m.c), num(m.d), num(m.e), num(m.f));
    (node.attribute("transform") ? node.attribute("transform") : node.append_attribute("transform")).set_value(value.c_str());
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_indent | pugi::format_no_declaration);
    svg = out.str();
    return true;
}

// ---- node editing ---------------------------------------------------------------------------------

namespace {

std::string PathData(const Path& path)
{
    const auto n = [](float v) { return std::format("{:.6g}", std::fabs(v) < 1e-6f ? 0.f : v); };
    std::string d;
    for (const Path::Cmd& c : path.cmds) {
        if (!d.empty())
            d += ' ';
        switch (c.op) {
        case Path::OpMove: d += "M " + n(c.p[0]) + " " + n(c.p[1]); break;
        case Path::OpLine: d += "L " + n(c.p[0]) + " " + n(c.p[1]); break;
        case Path::OpCubic:
            d += "C " + n(c.p[0]) + " " + n(c.p[1]) + " " + n(c.p[2]) + " " + n(c.p[3]) + " " + n(c.p[4]) + " " + n(c.p[5]);
            break;
        case Path::OpClose: d += "Z"; break;
        }
    }
    return d;
}

using P2 = std::array<float, 2>;

P2 Sub(P2 a, P2 b) { return {a[0] - b[0], a[1] - b[1]}; }
P2 Add(P2 a, P2 b) { return {a[0] + b[0], a[1] + b[1]}; }
P2 Mul(P2 a, float k) { return {a[0] * k, a[1] * k}; }
float Len(P2 a) { return std::hypot(a[0], a[1]); }
P2 Unit(P2 a)
{
    const float l = Len(a);
    return l > 1e-9f ? P2{a[0] / l, a[1] / l} : P2{1, 0};
}

// A node of a contour: its point and the curve handles before and after it, in the shape's own units.
struct MNode {
    P2 p{}, in{}, out{};
    bool hasIn = false, hasOut = false;
    char type = 'c'; // c cusp, s symmetric, a asymmetric, t smooth/tangent
};
struct MContour {
    std::vector<MNode> nodes;
    bool closed = false;
};
struct MShape {
    std::string path;
    Xf toImage;
    std::vector<MContour> contours;
    bool changed = false;
};
struct Model {
    Placed placed;
    std::vector<MShape> shapes;
    std::string object;
};
// A node's place in the model.
struct Ref {
    int shape = -1, contour = -1, node = -1;
};

char InferType(const MContour& c, size_t i)
{
    const MNode& n = c.nodes[i];
    const size_t count = c.nodes.size();
    const bool hasPrev = c.closed || i > 0, hasNext = c.closed || i + 1 < count;
    const MNode* prev = hasPrev ? &c.nodes[(i + count - 1) % count] : nullptr;
    const MNode* next = hasNext ? &c.nodes[(i + 1) % count] : nullptr;
    if (n.hasIn && n.hasOut) {
        const P2 a = Sub(n.in, n.p), b = Sub(n.out, n.p);
        const float la = Len(a), lb = Len(b);
        if (la < 1e-6f || lb < 1e-6f)
            return 'c';
        const float cross = (a[0] * b[1] - a[1] * b[0]) / (la * lb), dot = (a[0] * b[0] + a[1] * b[1]) / (la * lb);
        if (std::fabs(cross) < 0.02f && dot < 0)
            return std::fabs(la - lb) / std::max(la, lb) < 0.03f ? 's' : 'a';
        return 'c';
    }
    // A curve meeting a line: tangent when its handle continues the line.
    if (n.hasOut && prev && !prev->hasOut && !n.hasIn) {
        const P2 line = Unit(Sub(n.p, prev->p)), h = Unit(Sub(n.out, n.p));
        if (std::fabs(line[0] * h[1] - line[1] * h[0]) < 0.02f && line[0] * h[0] + line[1] * h[1] > 0)
            return 't';
    }
    if (n.hasIn && next && !n.hasOut && !next->hasIn) {
        const P2 line = Unit(Sub(next->p, n.p)), h = Unit(Sub(n.p, n.in));
        if (std::fabs(line[0] * h[1] - line[1] * h[0]) < 0.02f && line[0] * h[0] + line[1] * h[1] > 0)
            return 't';
    }
    return 'c';
}

std::vector<MContour> ToContours(const Path& path)
{
    std::vector<MContour> out;
    for (const Path::Cmd& c : path.cmds) {
        switch (c.op) {
        case Path::OpMove:
            out.emplace_back();
            out.back().nodes.push_back({{c.p[0], c.p[1]}});
            break;
        case Path::OpLine:
            if (out.empty())
                out.emplace_back();
            out.back().nodes.push_back({{c.p[0], c.p[1]}});
            break;
        case Path::OpCubic: {
            if (out.empty())
                out.emplace_back();
            auto& nodes = out.back().nodes;
            if (!nodes.empty()) {
                nodes.back().out = {c.p[0], c.p[1]};
                nodes.back().hasOut = true;
            }
            MNode n;
            n.p = {c.p[4], c.p[5]};
            n.in = {c.p[2], c.p[3]};
            n.hasIn = true;
            nodes.push_back(n);
            break;
        }
        case Path::OpClose:
            if (out.empty())
                break;
            out.back().closed = true;
            // Back where it began: the last node is the first one.
            if (auto& nodes = out.back().nodes; nodes.size() > 1 && Len(Sub(nodes.back().p, nodes.front().p)) < 1e-3f) {
                nodes.front().in = nodes.back().in;
                nodes.front().hasIn = nodes.back().hasIn;
                nodes.pop_back();
            }
            // The next subpath starts here unless it moves.
            break;
        }
    }
    std::erase_if(out, [](const MContour& c) { return c.nodes.empty(); });
    return out;
}

Path FromContours(const std::vector<MContour>& contours)
{
    Path path;
    auto segment = [&](const MNode& a, const MNode& b) {
        if (a.hasOut || b.hasIn) {
            const P2 c1 = a.hasOut ? a.out : a.p, c2 = b.hasIn ? b.in : b.p;
            path.CubicTo(c1[0], c1[1], c2[0], c2[1], b.p[0], b.p[1]);
        } else {
            path.LineTo(b.p[0], b.p[1]);
        }
    };
    for (const MContour& c : contours) {
        if (c.nodes.empty())
            continue;
        path.MoveTo(c.nodes[0].p[0], c.nodes[0].p[1]);
        for (size_t i = 1; i < c.nodes.size(); ++i)
            segment(c.nodes[i - 1], c.nodes[i]);
        if (c.closed) {
            const MNode &last = c.nodes.back(), &first = c.nodes.front();
            if (c.nodes.size() > 1 && (last.hasOut || first.hasIn))
                segment(last, first); // a curve back to the start; Z then closes on the spot
            path.Close();
        }
    }
    return path;
}

pugi::xml_node ElementAt(pugi::xml_node root, const std::string& path)
{
    pugi::xml_node el = root;
    for (size_t i = 0; i < path.size();) {
        const size_t slash = std::min(path.find('/', i), path.size());
        const int want = std::atoi(path.substr(i, slash - i).c_str());
        i = slash + 1;
        int index = 0;
        pugi::xml_node next;
        for (pugi::xml_node c : el.children())
            if (c.type() == pugi::node_element && index++ == want) {
                next = c;
                break;
            }
        if (!next)
            return {};
        el = next;
    }
    return el;
}

bool LoadModel(const std::string& svg, float width, float height, const std::string& object, Model& m)
{
    if (object.empty() || !PlaceShapes(svg, width, height, m.placed))
        return false;
    m.object = object;
    for (const PlacedShape& s : m.placed.shapes) {
        if (!Under(s.path, object))
            continue;
        // Text has no nodes (its box is only an estimate for picking it).
        if (LocalName(ElementAt(m.placed.doc.document_element(), s.path).name()) == "text")
            continue;
        MShape shape;
        shape.path = s.path;
        shape.toImage = s.toImage;
        shape.contours = ToContours(s.data);
        // Node types as Pictur stored them ("sca t": one letter a node, a space between contours), else from the shapes.
        const pugi::xml_node el = ElementAt(m.placed.doc.document_element(), s.path);
        std::vector<std::string> types;
        std::istringstream in(el.attribute("data-pictur-nodes").value());
        for (std::string t; in >> t;)
            types.push_back(t);
        const bool stored = types.size() == shape.contours.size() &&
            std::equal(types.begin(), types.end(), shape.contours.begin(), [](const std::string& t, const MContour& c) { return t.size() == c.nodes.size(); });
        for (size_t ci = 0; ci < shape.contours.size(); ++ci)
            for (size_t ni = 0; ni < shape.contours[ci].nodes.size(); ++ni)
                shape.contours[ci].nodes[ni].type = stored ? types[ci][ni] : InferType(shape.contours[ci], ni);
        m.shapes.push_back(std::move(shape));
    }
    return !m.shapes.empty();
}

std::vector<Ref> Refs(const Model& m)
{
    std::vector<Ref> out;
    for (int s = 0; s < int(m.shapes.size()); ++s)
        for (int c = 0; c < int(m.shapes[size_t(s)].contours.size()); ++c)
            for (int n = 0; n < int(m.shapes[size_t(s)].contours[size_t(c)].nodes.size()); ++n)
                out.push_back({s, c, n});
    return out;
}

std::string SaveModel(Model& m)
{
    pugi::xml_node root = m.placed.doc.document_element();
    std::vector<pugi::xml_node> remove;
    for (MShape& shape : m.shapes) {
        if (!shape.changed)
            continue;
        pugi::xml_node el = ElementAt(root, shape.path);
        if (!el)
            continue;
        std::erase_if(shape.contours, [](const MContour& c) { return c.nodes.empty(); });
        if (shape.contours.empty()) {
            remove.push_back(el);
            continue;
        }
        // Shapes become paths once their nodes change, as in PSP.
        const std::string name = LocalName(el.name());
        if (name != "path") {
            for (const char* a : {"x", "y", "width", "height", "rx", "ry", "cx", "cy", "r", "x1", "y1", "x2", "y2", "points"})
                el.remove_attribute(a);
            if (name == "line" && !el.attribute("fill"))
                el.append_attribute("fill").set_value("none"); // a line is never filled; a path would be
            el.set_name("path");
        }
        (el.attribute("d") ? el.attribute("d") : el.append_attribute("d")).set_value(PathData(FromContours(shape.contours)).c_str());
        std::string types;
        for (const MContour& c : shape.contours) {
            if (!types.empty())
                types += ' ';
            for (const MNode& n : c.nodes)
                types += n.type;
        }
        (el.attribute("data-pictur-nodes") ? el.attribute("data-pictur-nodes") : el.append_attribute("data-pictur-nodes")).set_value(types.c_str());
    }
    // Shapes left without nodes go (removing in reverse keeps the other paths valid).
    for (auto it = remove.rbegin(); it != remove.rend(); ++it) {
        pugi::xml_node parent = it->parent();
        parent.remove_child(*it);
    }
    std::ostringstream out;
    m.placed.doc.save(out, "  ", pugi::format_indent | pugi::format_no_declaration);
    return out.str();
}

// The node's neighbours in its contour (nullptr at the ends of an open contour).
MNode* Prev(MContour& c, size_t i) { return c.closed || i > 0 ? &c.nodes[(i + c.nodes.size() - 1) % c.nodes.size()] : nullptr; }
MNode* Next(MContour& c, size_t i) { return c.closed || i + 1 < c.nodes.size() ? &c.nodes[(i + 1) % c.nodes.size()] : nullptr; }

void Reverse(MContour& c)
{
    std::reverse(c.nodes.begin(), c.nodes.end());
    for (MNode& n : c.nodes) {
        std::swap(n.in, n.out);
        std::swap(n.hasIn, n.hasOut);
    }
}

// Default handle length on a side: a third of the way to the neighbour.
float Third(const MNode& n, const MNode* other)
{
    return other ? Len(Sub(other->p, n.p)) / 3 : 0;
}

} // namespace

std::vector<SvgNode> SvgObjectNodes(const std::string& svg, float width, float height, const std::string& path)
{
    std::vector<SvgNode> out;
    Model m;
    if (!LoadModel(svg, width, height, path, m))
        return out;
    for (const Ref& r : Refs(m)) {
        MShape& shape = m.shapes[size_t(r.shape)];
        MContour& c = shape.contours[size_t(r.contour)];
        const MNode& n = c.nodes[size_t(r.node)];
        SvgNode node;
        node.shape = shape.path;
        node.contour = r.contour;
        node.index = r.node;
        node.p = Apply(shape.toImage, n.p[0], n.p[1]);
        node.in = Apply(shape.toImage, n.in[0], n.in[1]);
        node.out = Apply(shape.toImage, n.out[0], n.out[1]);
        node.hasIn = n.hasIn;
        node.hasOut = n.hasOut;
        node.type = n.type;
        const MNode* prev = Prev(c, size_t(r.node));
        const MNode* next = Next(c, size_t(r.node));
        node.before = prev != nullptr;
        node.after = next != nullptr;
        node.curveBefore = prev && (prev->hasOut || n.hasIn);
        node.curveAfter = next && (n.hasOut || next->hasIn);
        node.closed = c.closed;
        node.first = r.node == 0;
        node.last = r.node + 1 == int(c.nodes.size());
        out.push_back(node);
    }
    return out;
}

bool MoveSvgNodes(std::string& svg, float width, float height, const std::string& path, const std::vector<int>& nodes, int part, float dx,
    float dy, float x, float y)
{
    Model m;
    if (!LoadModel(svg, width, height, path, m))
        return false;
    const std::vector<Ref> refs = Refs(m);
    for (int index : nodes) {
        if (index < 0 || index >= int(refs.size()))
            continue;
        const Ref r = refs[size_t(index)];
        MShape& shape = m.shapes[size_t(r.shape)];
        MNode& n = shape.contours[size_t(r.contour)].nodes[size_t(r.node)];
        const Xf inv = Invert(shape.toImage);
        shape.changed = true;
        if (part == 0) {
            // The node with its handles, by the image distance moved.
            const P2 o = Apply(inv, 0, 0), d = Sub(Apply(inv, dx, dy), o);
            n.p = Add(n.p, d);
            n.in = Add(n.in, d);
            n.out = Add(n.out, d);
            continue;
        }
        // A handle to the image point; the other follows as the node's type wants.
        const P2 q = Apply(inv, x, y);
        P2& moved = part == 1 ? n.in : n.out;
        P2& other = part == 1 ? n.out : n.in;
        const bool hasOther = part == 1 ? n.hasOut : n.hasIn;
        if (n.type == 't') {
            // Smooth/Tangent: the handle stays on the line's direction.
            const P2 dir = Unit(Sub(moved, n.p));
            const P2 v = Sub(q, n.p);
            moved = Add(n.p, Mul(dir, std::max(0.f, v[0] * dir[0] + v[1] * dir[1])));
            continue;
        }
        moved = q;
        if (hasOther && n.type == 's')
            other = Sub(n.p, Sub(q, n.p));
        else if (hasOther && n.type == 'a')
            other = Sub(n.p, Mul(Unit(Sub(q, n.p)), Len(Sub(other, n.p))));
    }
    svg = SaveModel(m);
    return true;
}

bool EditSvgNodes(std::string& svg, float width, float height, const std::string& path, std::vector<int>& selection, SvgNodeOp op)
{
    Model m;
    if (!LoadModel(svg, width, height, path, m))
        return false;
    const std::vector<Ref> refs = Refs(m);
    std::vector<Ref> sel;
    for (int i : selection)
        if (i >= 0 && i < int(refs.size()))
            sel.push_back(refs[size_t(i)]);
    auto node = [&](const Ref& r) -> MNode& { return m.shapes[size_t(r.shape)].contours[size_t(r.contour)].nodes[size_t(r.node)]; };
    auto contour = [&](const Ref& r) -> MContour& { return m.shapes[size_t(r.shape)].contours[size_t(r.contour)]; };
    auto touch = [&](const Ref& r) { m.shapes[size_t(r.shape)].changed = true; };
    // Each contour once, last first (so removing or splitting keeps the others' places).
    auto contoursOf = [&]() {
        std::vector<std::pair<int, int>> list;
        for (const Ref& r : sel)
            list.push_back({r.shape, r.contour});
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
        std::reverse(list.begin(), list.end());
        return list;
    };
    // The selection again, as flat indices.
    auto select = [&](const std::vector<Ref>& keep) {
        const std::vector<Ref> now = Refs(m);
        selection.clear();
        for (const Ref& k : keep)
            for (int i = 0; i < int(now.size()); ++i)
                if (now[size_t(i)].shape == k.shape && now[size_t(i)].contour == k.contour && now[size_t(i)].node == k.node)
                    selection.push_back(i);
    };

    switch (op) {
    case SvgNodeOp::Delete: {
        std::vector<Ref> order = sel;
        std::sort(order.begin(), order.end(), [](const Ref& a, const Ref& b) {
            return std::tie(a.shape, a.contour, a.node) > std::tie(b.shape, b.contour, b.node);
        });
        for (const Ref& r : order) {
            MContour& c = contour(r);
            c.nodes.erase(c.nodes.begin() + r.node);
            touch(r);
        }
        // A contour needs two nodes.
        for (MShape& s : m.shapes)
            std::erase_if(s.contours, [](const MContour& c) { return c.nodes.size() < 2; });
        selection.clear();
        break;
    }
    case SvgNodeOp::Close:
        for (auto [s, c] : contoursOf())
            if (!m.shapes[size_t(s)].contours[size_t(c)].closed && m.shapes[size_t(s)].contours[size_t(c)].nodes.size() > 1) {
                m.shapes[size_t(s)].contours[size_t(c)].closed = true;
                m.shapes[size_t(s)].changed = true;
            }
        break;
    case SvgNodeOp::ReverseContour:
    case SvgNodeOp::ReversePath: {
        std::vector<std::pair<int, int>> list = contoursOf();
        if (op == SvgNodeOp::ReversePath) {
            // Every contour of the shapes the selection is on (all of the object's with none chosen).
            list.clear();
            for (int s = 0; s < int(m.shapes.size()); ++s)
                if (sel.empty() || std::any_of(sel.begin(), sel.end(), [&](const Ref& r) { return r.shape == s; }))
                    for (int c = 0; c < int(m.shapes[size_t(s)].contours.size()); ++c)
                        list.push_back({s, c});
        }
        std::vector<Ref> keep = sel;
        for (auto [s, c] : list) {
            MContour& con = m.shapes[size_t(s)].contours[size_t(c)];
            const int count = int(con.nodes.size());
            Reverse(con);
            m.shapes[size_t(s)].changed = true;
            for (Ref& k : keep)
                if (k.shape == s && k.contour == c)
                    k.node = count - 1 - k.node;
        }
        select(keep);
        break;
    }
    case SvgNodeOp::Break: {
        // At each chosen node: a closed contour opens there; an open one splits in two.
        std::vector<Ref> order = sel;
        std::sort(order.begin(), order.end(), [](const Ref& a, const Ref& b) {
            return std::tie(a.shape, a.contour, a.node) > std::tie(b.shape, b.contour, b.node);
        });
        for (const Ref& r : order) {
            MShape& s = m.shapes[size_t(r.shape)];
            MContour& c = s.contours[size_t(r.contour)];
            const size_t i = size_t(r.node);
            if (c.closed) {
                std::rotate(c.nodes.begin(), c.nodes.begin() + long(i), c.nodes.end());
                MNode end = c.nodes.front();
                end.hasOut = false;
                c.nodes.front().hasIn = false;
                c.nodes.push_back(end);
                c.closed = false;
            } else if (i > 0 && i + 1 < c.nodes.size()) {
                MContour tail;
                tail.nodes.assign(c.nodes.begin() + long(i), c.nodes.end());
                tail.nodes.front().hasIn = false;
                c.nodes.resize(i + 1);
                c.nodes.back().hasOut = false;
                s.contours.insert(s.contours.begin() + r.contour + 1, tail);
            } else {
                continue;
            }
            s.changed = true;
        }
        selection.clear();
        break;
    }
    case SvgNodeOp::Merge:
    case SvgNodeOp::Join: {
        // Two ends of open contours: welded into one node (Merge), or joined by a line (Join).
        if (sel.size() != 2)
            return false;
        Ref a = sel[0], b = sel[1];
        auto isEnd = [&](const Ref& r) {
            const MContour& c = contour(r);
            return !c.closed && (r.node == 0 || r.node + 1 == int(c.nodes.size()));
        };
        if (!isEnd(a) || !isEnd(b))
            return false;
        MShape& sa = m.shapes[size_t(a.shape)];
        if (a.shape == b.shape && a.contour == b.contour) {
            // Both ends of one contour: it closes.
            MContour& c = contour(a);
            if (c.nodes.size() < 2)
                return false;
            if (op == SvgNodeOp::Merge && c.nodes.size() > 2) {
                MNode& first = c.nodes.front();
                const MNode& last = c.nodes.back();
                first.p = Mul(Add(first.p, last.p), 0.5f);
                first.in = last.in;
                first.hasIn = last.hasIn;
                c.nodes.pop_back();
            }
            c.closed = true;
            sa.changed = true;
            select({{a.shape, a.contour, 0}});
            break;
        }
        // Different contours: a's chosen end last, b's chosen end first, b's nodes into a's shape.
        MContour ca = contour(a), cb = contour(b);
        if (a.node == 0)
            Reverse(ca);
        if (b.node != 0)
            Reverse(cb);
        const Xf map = Invert(sa.toImage) * m.shapes[size_t(b.shape)].toImage;
        for (MNode& n : cb.nodes) {
            n.p = Apply(map, n.p[0], n.p[1]);
            n.in = Apply(map, n.in[0], n.in[1]);
            n.out = Apply(map, n.out[0], n.out[1]);
        }
        size_t joinAt = ca.nodes.size() - 1;
        if (op == SvgNodeOp::Merge) {
            MNode& end = ca.nodes.back();
            end.p = Mul(Add(end.p, cb.nodes.front().p), 0.5f);
            end.out = cb.nodes.front().out;
            end.hasOut = cb.nodes.front().hasOut;
            ca.nodes.insert(ca.nodes.end(), cb.nodes.begin() + 1, cb.nodes.end());
        } else {
            ca.nodes.back().hasOut = false;
            cb.nodes.front().hasIn = false;
            ca.nodes.insert(ca.nodes.end(), cb.nodes.begin(), cb.nodes.end());
        }
        // Remove b's contour, put the joined one in a's place.
        m.shapes[size_t(b.shape)].contours.erase(m.shapes[size_t(b.shape)].contours.begin() + b.contour);
        m.shapes[size_t(b.shape)].changed = true;
        int ia = a.contour - (a.shape == b.shape && b.contour < a.contour ? 1 : 0);
        sa.contours[size_t(ia)] = ca;
        sa.changed = true;
        select({{a.shape, ia, int(joinAt)}});
        break;
    }
    case SvgNodeOp::Symmetric:
    case SvgNodeOp::Asymmetric:
        for (const Ref& r : sel) {
            MContour& c = contour(r);
            MNode& n = node(r);
            MNode* prev = Prev(c, size_t(r.node));
            MNode* next = Next(c, size_t(r.node));
            // The direction: across the handles there are, else from the neighbour before to the one after.
            P2 dir;
            if (n.hasIn && n.hasOut)
                dir = Unit(Sub(n.out, n.in));
            else if (n.hasOut)
                dir = Unit(Sub(n.out, n.p));
            else if (n.hasIn)
                dir = Unit(Sub(n.p, n.in));
            else
                dir = Unit(Sub(next ? next->p : n.p, prev ? prev->p : n.p));
            float lin = n.hasIn ? Len(Sub(n.in, n.p)) : Third(n, prev), lout = n.hasOut ? Len(Sub(n.out, n.p)) : Third(n, next);
            if (op == SvgNodeOp::Symmetric) {
                const float l = prev && next ? (lin + lout) / 2 : std::max(lin, lout);
                lin = lout = l;
            }
            if (prev) {
                n.in = Sub(n.p, Mul(dir, lin));
                n.hasIn = true;
            }
            if (next) {
                n.out = Add(n.p, Mul(dir, lout));
                n.hasOut = true;
            }
            n.type = op == SvgNodeOp::Symmetric ? 's' : 'a';
            touch(r);
        }
        break;
    case SvgNodeOp::Cusp:
        for (const Ref& r : sel) {
            node(r).type = 'c';
            touch(r);
        }
        break;
    case SvgNodeOp::Tangent:
        // The curve's handle continues the line on the node's other side.
        for (const Ref& r : sel) {
            MContour& c = contour(r);
            MNode& n = node(r);
            MNode* prev = Prev(c, size_t(r.node));
            MNode* next = Next(c, size_t(r.node));
            const bool lineBefore = prev && !prev->hasOut && !n.hasIn, lineAfter = next && !n.hasOut && !next->hasIn;
            if (lineBefore && next && !lineAfter) {
                const float l = n.hasOut ? Len(Sub(n.out, n.p)) : Third(n, next);
                n.out = Add(n.p, Mul(Unit(Sub(n.p, prev->p)), l));
                n.hasOut = true;
            } else if (lineAfter && prev && !lineBefore) {
                const float l = n.hasIn ? Len(Sub(n.in, n.p)) : Third(n, prev);
                n.in = Add(n.p, Mul(Unit(Sub(n.p, next->p)), l));
                n.hasIn = true;
            } else {
                continue;
            }
            n.type = 't';
            touch(r);
        }
        break;
    case SvgNodeOp::ToLine:
    case SvgNodeOp::LineBefore:
    case SvgNodeOp::LineAfter:
        for (const Ref& r : sel) {
            MContour& c = contour(r);
            MNode& n = node(r);
            if (op != SvgNodeOp::LineAfter) {
                n.hasIn = false;
                if (MNode* prev = Prev(c, size_t(r.node)))
                    prev->hasOut = false;
            }
            if (op != SvgNodeOp::LineBefore) {
                n.hasOut = false;
                if (MNode* next = Next(c, size_t(r.node)))
                    next->hasIn = false;
            }
            n.type = 'c';
            touch(r);
        }
        break;
    case SvgNodeOp::CurveBefore:
    case SvgNodeOp::CurveAfter:
        // A line becomes a curve, its handles a third of the way along it.
        for (const Ref& r : sel) {
            MContour& c = contour(r);
            MNode& n = node(r);
            if (op == SvgNodeOp::CurveBefore) {
                MNode* prev = Prev(c, size_t(r.node));
                if (!prev || prev->hasOut || n.hasIn)
                    continue;
                prev->out = Add(prev->p, Mul(Sub(n.p, prev->p), 1.f / 3));
                prev->hasOut = true;
                n.in = Add(n.p, Mul(Sub(prev->p, n.p), 1.f / 3));
                n.hasIn = true;
            } else {
                MNode* next = Next(c, size_t(r.node));
                if (!next || n.hasOut || next->hasIn)
                    continue;
                n.out = Add(n.p, Mul(Sub(next->p, n.p), 1.f / 3));
                n.hasOut = true;
                next->in = Add(next->p, Mul(Sub(n.p, next->p), 1.f / 3));
                next->hasIn = true;
            }
            touch(r);
        }
        break;
    }
    svg = SaveModel(m);
    return true;
}

std::string SvgNodesCopy(const std::string& svg, float width, float height, const std::string& path, const std::vector<int>& selection)
{
    Model m;
    if (!LoadModel(svg, width, height, path, m))
        return {};
    // The contours the chosen nodes are on (every contour with none chosen), on the image.
    const std::vector<Ref> refs = Refs(m);
    std::vector<MContour> out;
    std::set<std::pair<int, int>> done;
    for (const Ref& r : refs) {
        const bool chosen = selection.empty() ||
            std::any_of(selection.begin(), selection.end(), [&](int i) { const Ref& s = refs[size_t(i)]; return s.shape == r.shape && s.contour == r.contour; });
        if (!chosen || !done.insert({r.shape, r.contour}).second)
            continue;
        MContour c = m.shapes[size_t(r.shape)].contours[size_t(r.contour)];
        const Xf& t = m.shapes[size_t(r.shape)].toImage;
        for (MNode& n : c.nodes) {
            n.p = Apply(t, n.p[0], n.p[1]);
            n.in = Apply(t, n.in[0], n.in[1]);
            n.out = Apply(t, n.out[0], n.out[1]);
        }
        out.push_back(c);
    }
    return PathData(FromContours(out));
}

bool SvgNodesPaste(std::string& svg, float width, float height, const std::string& path, int target, const std::string& data, float dx, float dy,
    std::vector<int>& selection)
{
    Model m;
    if (!LoadModel(svg, width, height, path, m))
        return false;
    const std::vector<Ref> refs = Refs(m);
    const int shapeIndex = target >= 0 && target < int(refs.size()) ? refs[size_t(target)].shape : 0;
    MShape& shape = m.shapes[size_t(shapeIndex)];
    std::vector<MContour> pasted = ToContours(ParsePathData(data.c_str()));
    const Xf map = Invert(shape.toImage) * Xf{1, 0, 0, 1, dx, dy};
    const int firstContour = int(shape.contours.size());
    for (MContour& c : pasted) {
        for (size_t i = 0; i < c.nodes.size(); ++i) {
            MNode& n = c.nodes[i];
            n.p = Apply(map, n.p[0], n.p[1]);
            n.in = Apply(map, n.in[0], n.in[1]);
            n.out = Apply(map, n.out[0], n.out[1]);
        }
        for (size_t i = 0; i < c.nodes.size(); ++i)
            c.nodes[i].type = InferType(c, i);
        shape.contours.push_back(c);
    }
    shape.changed = true;
    svg = SaveModel(m);
    // The pasted nodes are chosen.
    Model after;
    if (!LoadModel(svg, width, height, path, after))
        return true;
    const std::vector<Ref> now = Refs(after);
    selection.clear();
    for (int i = 0; i < int(now.size()); ++i)
        if (now[size_t(i)].shape == shapeIndex && now[size_t(i)].contour >= firstContour)
            selection.push_back(i);
    return true;
}

int SvgAddNode(std::string& svg, float width, float height, const std::string& path, int after, float x, float y)
{
    Model m;
    if (!LoadModel(svg, width, height, path, m))
        return -1;
    const std::vector<Ref> refs = Refs(m);
    Ref at{0, -1, -1};
    if (after >= 0 && after < int(refs.size()))
        at = refs[size_t(after)];
    MShape& shape = m.shapes[size_t(std::max(0, at.shape))];
    const P2 q = Apply(Invert(shape.toImage), x, y);
    MNode n;
    n.p = q;
    Ref added;
    if (at.contour >= 0 && !shape.contours[size_t(at.contour)].closed &&
        (at.node == 0 || at.node + 1 == int(shape.contours[size_t(at.contour)].nodes.size()))) {
        // At an end of an open contour: the contour goes on from there.
        MContour& c = shape.contours[size_t(at.contour)];
        if (at.node == 0 && c.nodes.size() > 1) {
            c.nodes.insert(c.nodes.begin(), n);
            added = {at.shape, at.contour, 0};
        } else {
            c.nodes.push_back(n);
            added = {at.shape, at.contour, int(c.nodes.size()) - 1};
        }
    } else {
        // Elsewhere: a new contour in the shape.
        MContour c;
        c.nodes.push_back(n);
        shape.contours.push_back(c);
        added = {std::max(0, at.shape), int(shape.contours.size()) - 1, 0};
    }
    shape.changed = true;
    svg = SaveModel(m);
    Model after2;
    if (!LoadModel(svg, width, height, path, after2))
        return -1;
    const std::vector<Ref> now = Refs(after2);
    for (int i = 0; i < int(now.size()); ++i)
        if (now[size_t(i)].shape == added.shape && now[size_t(i)].contour == added.contour && now[size_t(i)].node == added.node)
            return i;
    return -1;
}

} // namespace pictur
