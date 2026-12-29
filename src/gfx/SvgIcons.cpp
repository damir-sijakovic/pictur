// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/SvgIcons.hpp"

#include <nanovgx.h>
#include <pugixml.hpp>
#include <RmlUi/Core/Log.h>

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <numbers>

namespace pictur {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// Tokenizer for SVG path data: commands, numbers ("1.5.5" is 1.5 and .5) and arc flags.
struct PathLexer {
    const char* p;

    void SkipSeparators()
    {
        while (*p && (std::isspace(static_cast<unsigned char>(*p)) || *p == ','))
            ++p;
    }
    bool AtNumber()
    {
        SkipSeparators();
        return *p && (std::isdigit(static_cast<unsigned char>(*p)) || *p == '-' || *p == '+' || *p == '.');
    }
    float Number()
    {
        SkipSeparators();
        const char* s = p;
        if (*p == '-' || *p == '+')
            ++p;
        bool dot = false;
        while (std::isdigit(static_cast<unsigned char>(*p)) || (*p == '.' && !dot)) {
            if (*p == '.')
                dot = true;
            ++p;
        }
        if (*p == 'e' || *p == 'E') {
            ++p;
            if (*p == '-' || *p == '+')
                ++p;
            while (std::isdigit(static_cast<unsigned char>(*p)))
                ++p;
        }
        return std::strtof(std::string(s, p).c_str(), nullptr);
    }
    bool Flag()
    {
        SkipSeparators();
        bool f = *p == '1';
        if (*p)
            ++p;
        return f;
    }
};

} // namespace

SvgIcons::SvgIcons(std::string iconDir) : dir_(std::move(iconDir)) {}

void SvgIcons::ParsePath(const char* d, std::vector<SubPath>& out)
{
    PathLexer lx{d};
    float cx = 0, cy = 0;     // current point
    float sx = 0, sy = 0;     // subpath start
    float lcx = 0, lcy = 0;   // last control point (for S/T)
    char prev = 0;
    SubPath* cur = nullptr;

    auto lineTo = [&](float x, float y) {
        if (!cur) {
            out.push_back({});
            cur = &out.back();
            cur->pts.push_back({cx, cy});
        }
        cur->pts.push_back({x, y});
        cx = x;
        cy = y;
    };
    auto cubic = [&](float x1, float y1, float x2, float y2, float x, float y) {
        const float x0 = cx, y0 = cy;
        const float len = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) + std::hypot(x - x2, y - y2);
        const int n = std::max(2, std::min(24, int(len * 1.5f)));
        for (int i = 1; i <= n; ++i) {
            float t = float(i) / n, u = 1 - t;
            lineTo(u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x,
                u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y);
        }
    };
    auto quad = [&](float x1, float y1, float x, float y) {
        cubic(cx + 2.f / 3.f * (x1 - cx), cy + 2.f / 3.f * (y1 - cy), x + 2.f / 3.f * (x1 - x), y + 2.f / 3.f * (y1 - y), x, y);
    };
    // SVG elliptical arc, endpoint parameterization (SVG spec F.6.5).
    auto arc = [&](float rx, float ry, float rotDeg, bool large, bool sweep, float x, float y) {
        const float x0 = cx, y0 = cy;
        if ((x0 == x && y0 == y))
            return;
        rx = std::fabs(rx);
        ry = std::fabs(ry);
        if (rx < 1e-6f || ry < 1e-6f) {
            lineTo(x, y);
            return;
        }
        const float phi = rotDeg * kPi / 180.f, cphi = std::cos(phi), sphi = std::sin(phi);
        const float dx = (x0 - x) / 2, dy = (y0 - y) / 2;
        const float x1p = cphi * dx + sphi * dy, y1p = -sphi * dx + cphi * dy;
        float lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
        if (lambda > 1) {
            float s = std::sqrt(lambda);
            rx *= s;
            ry *= s;
        }
        float num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
        float den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
        float coef = std::sqrt(std::max(0.f, num / den)) * (large == sweep ? -1.f : 1.f);
        const float cxp = coef * rx * y1p / ry, cyp = -coef * ry * x1p / rx;
        const float ccx = cphi * cxp - sphi * cyp + (x0 + x) / 2, ccy = sphi * cxp + cphi * cyp + (y0 + y) / 2;
        auto ang = [](float ux, float uy, float vx, float vy) {
            return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        };
        const float t1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
        float dt = ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
        if (!sweep && dt > 0)
            dt -= 2 * kPi;
        else if (sweep && dt < 0)
            dt += 2 * kPi;
        const int n = std::max(2, int(std::ceil(std::fabs(dt) / (kPi / 16)) * std::max(1.f, std::min(rx, ry) / 4)));
        for (int i = 1; i <= n; ++i) {
            float t = t1 + dt * float(i) / n;
            float ex = rx * std::cos(t), ey = ry * std::sin(t);
            if (i == n)
                lineTo(x, y);
            else
                lineTo(cphi * ex - sphi * ey + ccx, sphi * ex + cphi * ey + ccy);
        }
    };

    while (*lx.p) {
        lx.SkipSeparators();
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
        switch (std::toupper(static_cast<unsigned char>(cmd))) {
        case 'M': {
            float x = lx.Number() + ox, y = lx.Number() + oy;
            out.push_back({});
            cur = &out.back();
            cur->pts.push_back({x, y});
            cx = sx = x;
            cy = sy = y;
            lcx = cx;
            lcy = cy;
            break;
        }
        case 'L': {
            float x = lx.Number() + ox, y = lx.Number() + oy;
            lineTo(x, y);
            lcx = cx;
            lcy = cy;
            break;
        }
        case 'H':
            lineTo(lx.Number() + ox, cy);
            lcx = cx;
            lcy = cy;
            break;
        case 'V':
            lineTo(cx, lx.Number() + oy);
            lcx = cx;
            lcy = cy;
            break;
        case 'C': {
            float x1 = lx.Number() + ox, y1 = lx.Number() + oy;
            float x2 = lx.Number() + ox, y2 = lx.Number() + oy;
            float x = lx.Number() + ox, y = lx.Number() + oy;
            cubic(x1, y1, x2, y2, x, y);
            lcx = x2;
            lcy = y2;
            break;
        }
        case 'S': {
            char p = std::toupper(static_cast<unsigned char>(prev));
            float x1 = (p == 'C' || p == 'S') ? 2 * cx - lcx : cx;
            float y1 = (p == 'C' || p == 'S') ? 2 * cy - lcy : cy;
            float x2 = lx.Number() + ox, y2 = lx.Number() + oy;
            float x = lx.Number() + ox, y = lx.Number() + oy;
            cubic(x1, y1, x2, y2, x, y);
            lcx = x2;
            lcy = y2;
            break;
        }
        case 'Q': {
            float x1 = lx.Number() + ox, y1 = lx.Number() + oy;
            float x = lx.Number() + ox, y = lx.Number() + oy;
            quad(x1, y1, x, y);
            lcx = x1;
            lcy = y1;
            break;
        }
        case 'T': {
            char p = std::toupper(static_cast<unsigned char>(prev));
            float x1 = (p == 'Q' || p == 'T') ? 2 * cx - lcx : cx;
            float y1 = (p == 'Q' || p == 'T') ? 2 * cy - lcy : cy;
            float x = lx.Number() + ox, y = lx.Number() + oy;
            quad(x1, y1, x, y);
            lcx = x1;
            lcy = y1;
            break;
        }
        case 'A': {
            float rx = lx.Number(), ry = lx.Number(), rot = lx.Number();
            bool large = lx.Flag(), sweep = lx.Flag();
            float x = lx.Number() + ox, y = lx.Number() + oy;
            arc(rx, ry, rot, large, sweep, x, y);
            lcx = cx;
            lcy = cy;
            break;
        }
        case 'Z':
            if (cur) {
                cur->closed = true;
                cur = nullptr;
            }
            cx = lcx = sx;
            cy = lcy = sy;
            break;
        default:
            return;
        }
        prev = cmd;
        // A command letter followed by more numbers repeats; 'Z' never does.
        if (std::toupper(static_cast<unsigned char>(cmd)) == 'Z')
            prev = 0;
    }
}

void SvgIcons::MarkHoles(std::vector<SubPath>& paths)
{
    // A subpath is a hole when it lies inside an odd number of other subpaths (even-odd nesting).
    auto inside = [](const std::vector<Pt>& poly, Pt p) {
        bool in = false;
        for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
            if (((poly[i].y > p.y) != (poly[j].y > p.y)) &&
                (p.x < (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x))
                in = !in;
        }
        return in;
    };
    for (size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].pts.size() < 3)
            continue;
        // Test the centroid of the first few points to avoid testing a point exactly on a shared edge.
        Pt probe{0, 0};
        size_t n = std::min<size_t>(paths[i].pts.size(), 3);
        for (size_t k = 0; k < n; ++k) {
            probe.x += paths[i].pts[k].x / n;
            probe.y += paths[i].pts[k].y / n;
        }
        int depth = 0;
        for (size_t j = 0; j < paths.size(); ++j)
            if (j != i && paths[j].pts.size() >= 3 && inside(paths[j].pts, paths[i].pts[0]) && inside(paths[j].pts, probe))
                ++depth;
        paths[i].hole = depth % 2 == 1;
    }
}

const SvgIcons::Icon* SvgIcons::Get(std::string_view name)
{
    std::string key(name);
    if (auto it = cache_.find(key); it != cache_.end())
        return it->second.get();

    std::string file = dir_ + "/" + (key.starts_with("filled/") ? key : "outline/" + key) + ".svg";
    pugi::xml_document doc;
    std::unique_ptr<Icon> icon;
    if (doc.load_file(file.c_str())) {
        icon = std::make_unique<Icon>();
        auto svg = doc.child("svg");
        icon->filled = std::string_view(svg.attribute("fill").as_string("none")) != "none";
        icon->strokeWidth = svg.attribute("stroke-width").as_float(2.f);
        for (auto path : svg.children("path"))
            ParsePath(path.attribute("d").as_string(), icon->paths);
        if (icon->filled)
            MarkHoles(icon->paths);
    } else {
        Rml::Log::Message(Rml::Log::LT_WARNING, "Icon not found: %s", file.c_str());
    }
    auto* ptr = icon.get();
    cache_.emplace(std::move(key), std::move(icon));
    return ptr;
}

bool SvgIcons::Draw(NVGcontext* vg, std::string_view name, float x, float y, float size, const NVGcolor& color, float weight)
{
    const Icon* icon = Get(name);
    if (!icon)
        return false;
    const float s = size / 24.f;
    nvgSave(vg);
    nvgTranslate(vg, x, y);
    nvgBeginPath(vg);
    for (const auto& sp : icon->paths) {
        if (sp.pts.empty())
            continue;
        nvgMoveTo(vg, sp.pts[0].x * s, sp.pts[0].y * s);
        for (size_t i = 1; i < sp.pts.size(); ++i)
            nvgLineTo(vg, sp.pts[i].x * s, sp.pts[i].y * s);
        if (sp.closed)
            nvgClosePath(vg);
        if (icon->filled)
            nvgPathWinding(vg, sp.hole ? NVG_HOLE : NVG_SOLID);
    }
    if (icon->filled) {
        nvgFillColor(vg, color);
        nvgFill(vg);
    } else {
        nvgStrokeColor(vg, color);
        nvgStrokeWidth(vg, icon->strokeWidth * s * weight);
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgStroke(vg);
    }
    nvgRestore(vg);
    return true;
}

} // namespace pictur
