#include "gfx/SvgDraw.hpp"

#include <nanovgx.h>
#include <pugixml.hpp>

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
#include <string_view>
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

// Elliptical arc (SVG endpoint parameterization) as cubic Béziers, a quarter turn at most each.
void ArcTo(Path& path, float x0, float y0, float rx, float ry, float rotDeg, bool large, bool sweep, float x, float y)
{
    if (x0 == x && y0 == y)
        return;
    rx = std::fabs(rx);
    ry = std::fabs(ry);
    if (rx < 1e-6f || ry < 1e-6f) {
        path.LineTo(x, y);
        return;
    }
    const float phi = rotDeg * kPi / 180, cphi = std::cos(phi), sphi = std::sin(phi);
    const float dx = (x0 - x) / 2, dy = (y0 - y) / 2;
    const float x1p = cphi * dx + sphi * dy, y1p = -sphi * dx + cphi * dy;
    const float lambda = x1p * x1p / (rx * rx) + y1p * y1p / (ry * ry);
    if (lambda > 1) {
        rx *= std::sqrt(lambda);
        ry *= std::sqrt(lambda);
    }
    const float num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p, den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    const float coef = std::sqrt(std::max(0.f, num / den)) * (large == sweep ? -1.f : 1.f);
    const float cxp = coef * rx * y1p / ry, cyp = -coef * ry * x1p / rx;
    const float cx = cphi * cxp - sphi * cyp + (x0 + x) / 2, cy = sphi * cxp + cphi * cyp + (y0 + y) / 2;
    auto angle = [](float ux, float uy, float vx, float vy) { return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy); };
    const float t1 = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
    float dt = angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
    if (!sweep && dt > 0)
        dt -= 2 * kPi;
    else if (sweep && dt < 0)
        dt += 2 * kPi;
    const int n = std::max(1, int(std::ceil(std::fabs(dt) / (kPi / 2) - 1e-4f)));
    const float step = dt / n, k = 4.f / 3.f * std::tan(step / 4);
    auto point = [&](float t) {
        const float ex = rx * std::cos(t), ey = ry * std::sin(t);
        return std::array<float, 2>{cphi * ex - sphi * ey + cx, sphi * ex + cphi * ey + cy};
    };
    auto deriv = [&](float t) {
        const float ex = -rx * std::sin(t), ey = ry * std::cos(t);
        return std::array<float, 2>{cphi * ex - sphi * ey, sphi * ex + cphi * ey};
    };
    float t = t1;
    for (int i = 0; i < n; ++i) {
        const auto p0 = point(t), d0 = deriv(t), p1 = point(t + step), d1 = deriv(t + step);
        const bool last = i == n - 1;
        path.CubicTo(p0[0] + k * d0[0], p0[1] + k * d0[1], p1[0] - k * d1[0], p1[1] - k * d1[1], last ? x : p1[0], last ? y : p1[1]);
        t += step;
    }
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
};

// The element's presentation attributes and style="" declarations over the inherited style.
Style StyleFor(const pugi::xml_node& el, Style inherited, float diag)
{
    Style s = inherited;
    s.opacity = 1; // opacity is not inherited (it multiplies down through NanoVG's global alpha)
    std::map<std::string, std::string> props;
    for (const char* name : {"fill", "stroke", "stroke-width", "opacity", "fill-opacity", "stroke-opacity", "fill-rule", "stroke-linecap",
             "stroke-linejoin", "stroke-miterlimit", "visibility", "display", "shape-rendering"})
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
        else if (k == "visibility")
            s.visible = Lower(v) == "visible" || Lower(v) == "inherit";
        else if (k == "display" && Lower(v) == "none")
            s.visible = false;
        else if (k == "shape-rendering")
            s.crisp = Lower(v) == "crispedges" || Lower(v) == "optimizespeed";
    }
    return s;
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
            name == "metadata" || name == "style" || name == "clipPath" || name == "mask" || name == "pattern")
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
        } else if (style.visible) {
            Path path;
            if (Shape(el, name, path))
                Paint(path, style, name == "line" || name == "polyline");
        }
        alpha_ = savedAlpha;
        nvgRestore(vg_);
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
            path.MoveTo(cx + rx, cy);
            ArcTo(path, cx + rx, cy, rx, ry, 0, false, true, cx - rx, cy);
            ArcTo(path, cx - rx, cy, rx, ry, 0, false, true, cx + rx, cy);
            path.Close();
        } else if (name == "line") {
            path.MoveTo(Attr(el, "x1", vw_), Attr(el, "y1", vh_));
            path.LineTo(Attr(el, "x2", vw_), Attr(el, "y2", vh_));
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
                // nonzero: keep the drawn direction (winding 3 is neither solid nor hole); evenodd: holes by nesting.
                nvgPathWinding(vg_, sub < int(winding.size()) ? winding[size_t(sub)] : 3);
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
        if (stops.size() > NVG_MAX_GRADIENT_STOPS)
            stops.resize(NVG_MAX_GRADIENT_STOPS);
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

    void Paint(const Path& path, const Style& style, bool openShape)
    {
        nvgShapeAntiAlias(vg_, style.crisp ? 0 : 1);
        PaintShape(path, style, openShape);
        nvgShapeAntiAlias(vg_, 1);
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
            std::vector<int> winding(flat.size(), 3);
            if (style.fillRule == "evenodd") {
                auto inside = [](const std::vector<std::array<float, 2>>& poly, std::array<float, 2> p) {
                    bool in = false;
                    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
                        if (((poly[i][1] > p[1]) != (poly[j][1] > p[1])) &&
                            (p[0] < (poly[j][0] - poly[i][0]) * (p[1] - poly[i][1]) / (poly[j][1] - poly[i][1]) + poly[i][0]))
                            in = !in;
                    return in;
                };
                for (size_t i = 0; i < flat.size(); ++i) {
                    int depth = 0;
                    for (size_t j = 0; j < flat.size(); ++j)
                        if (j != i && flat[j].size() >= 3 && !flat[i].empty() && inside(flat[j], flat[i][0]))
                            ++depth;
                    winding[i] = depth % 2 ? NVG_HOLE : NVG_SOLID;
                }
            }
            const std::string fill = Lower(Trim(style.fill));
            if (fill.rfind("url(", 0) == 0) {
                NVGpaint paint;
                Xf px;
                if (GradientPaint(fill, style.fillOpacity, bbox, paint, px)) {
                    Emit(path, winding);
                    nvgSave(vg_);
                    nvgTransform(vg_, px.a, px.b, px.c, px.d, px.e, px.f);
                    nvgFillPaint(vg_, paint);
                    nvgFill(vg_);
                    nvgRestore(vg_);
                }
            } else if (auto c = ParseColor(fill)) {
                c->a *= style.fillOpacity;
                Emit(path, winding);
                nvgFillColor(vg_, *c);
                nvgFill(vg_);
            }
        }
        // Stroke.
        const std::string stroke = Lower(Trim(style.stroke));
        if (stroke == "none" || style.strokeWidth <= 0)
            return;
        Emit(path, {});
        nvgStrokeWidth(vg_, style.strokeWidth);
        nvgLineCap(vg_, style.lineCap == "round" ? NVG_ROUND : style.lineCap == "square" ? NVG_SQUARE : NVG_BUTT);
        nvgLineJoin(vg_, style.lineJoin == "round" ? NVG_ROUND : style.lineJoin == "bevel" ? NVG_BEVEL : NVG_MITER);
        nvgMiterLimit(vg_, style.miterLimit);
        if (stroke.rfind("url(", 0) == 0) {
            NVGpaint paint;
            Xf px;
            if (GradientPaint(stroke, style.strokeOpacity, bbox, paint, px)) {
                nvgSave(vg_);
                nvgTransform(vg_, px.a, px.b, px.c, px.d, px.e, px.f);
                nvgStrokePaint(vg_, paint);
                nvgStroke(vg_);
                nvgRestore(vg_);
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

} // namespace pictur
