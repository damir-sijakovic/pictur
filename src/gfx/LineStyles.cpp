// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/LineStyles.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>
#include <cstdlib>

namespace pictur {

namespace {

struct Style {
    const char* name;
    bool start, end;
    float dash[4]; // in steps of the line's width
    int dashes;
};

constexpr Style kStyles[kLineStyles] = {
    {"Solid", false, false, {}, 0},
    {"Arrowhead at Start", true, false, {}, 0},
    {"Arrowhead at End", false, true, {}, 0},
    {"Arrowheads at Both", true, true, {}, 0},
    {"Dashed", false, false, {4, 3}, 2},
    {"Dotted", false, false, {1, 2}, 2},
    {"Dash Dot", false, false, {5, 2, 1, 2}, 4},
    {"Long Dash", false, false, {9, 4}, 2},
};

const Style& At(int style)
{
    return kStyles[std::clamp(style, 0, kLineStyles - 1)];
}

std::string Num(float v)
{
    return std::format("{:.4g}", v);
}

int ArrowSize(float width)
{
    return int(std::lround(std::max(10.f, width * 4)));
}

} // namespace

const char* LineStyleName(int style)
{
    return At(style).name;
}

bool LineStyleHasArrows(int style)
{
    return At(style).start || At(style).end;
}

std::string LineStyleAttributes(int style, float width, bool noArrows)
{
    const Style& s = At(style);
    std::string out;
    if (s.dashes) {
        const float unit = std::max(width, 2.f);
        out += R"( stroke-dasharray=")";
        for (int i = 0; i < s.dashes; ++i)
            out += (i ? " " : "") + Num(s.dash[i] * unit);
        out += R"(")";
    }
    if (!noArrows) {
        const int size = ArrowSize(width);
        if (s.start)
            out += std::format(R"X( marker-start="url(#pictur-arrow-start-{})")X", size);
        if (s.end)
            out += std::format(R"X( marker-end="url(#pictur-arrow-end-{})")X", size);
    }
    return out;
}

std::string LineStyleDefs(int style, float width)
{
    const Style& s = At(style);
    const int size = ArrowSize(width);
    std::string out;
    // A triangle on a 10 x 10 box, its middle on the line's end (half of it reaching past), coloured as the line.
    if (s.start)
        out += std::format(R"(<marker id="pictur-arrow-start-{0}" viewBox="0 0 10 10" refX="5" refY="5" markerWidth="{0}" markerHeight="{0}" )"
                           R"(markerUnits="userSpaceOnUse" orient="auto"><path d="M10 0 L0 5 L10 10 Z" fill="context-stroke"/></marker>)",
            size);
    if (s.end)
        out += std::format(R"(<marker id="pictur-arrow-end-{0}" viewBox="0 0 10 10" refX="5" refY="5" markerWidth="{0}" markerHeight="{0}" )"
                           R"(markerUnits="userSpaceOnUse" orient="auto"><path d="M0 0 L10 5 L0 10 Z" fill="context-stroke"/></marker>)",
            size);
    return out;
}

std::string LineStyleDash(int style, float width)
{
    const Style& s = At(style);
    if (!s.dashes)
        return {};
    const float unit = std::max(width, 2.f);
    std::string out;
    for (int i = 0; i < s.dashes; ++i)
        out += (i ? " " : "") + Num(s.dash[i] * unit);
    return out;
}

std::string LineStyleMarkerStart(int style, float width)
{
    return At(style).start ? std::format("url(#pictur-arrow-start-{})", ArrowSize(width)) : std::string();
}

std::string LineStyleMarkerEnd(int style, float width)
{
    return At(style).end ? std::format("url(#pictur-arrow-end-{})", ArrowSize(width)) : std::string();
}

int LineStyleOf(const std::string& dasharray, bool markerStart, bool markerEnd, float width)
{
    if (markerStart || markerEnd)
        return markerStart && markerEnd ? 3 : markerStart ? 1 : 2;
    std::vector<float> dash;
    for (size_t i = 0; i < dasharray.size();) {
        char* end = nullptr;
        const float v = std::strtof(dasharray.c_str() + i, &end);
        if (end == dasharray.c_str() + i) {
            ++i;
            continue;
        }
        dash.push_back(v);
        i = size_t(end - dasharray.c_str());
    }
    if (dash.empty() || std::all_of(dash.begin(), dash.end(), [](float d) { return d <= 0; }))
        return 0;
    // The dashes against each style's at this width (as made, or in proportion to their first dash).
    for (int i = 0; i < kLineStyles; ++i) {
        const Style& s = kStyles[i];
        if (!s.dashes || int(dash.size()) != s.dashes)
            continue;
        bool same = true;
        for (int k = 0; k < s.dashes && same; ++k)
            same = std::fabs(dash[size_t(k)] / dash[0] - s.dash[k] / s.dash[0]) < 0.05f;
        if (same)
            return i;
    }
    (void)width;
    return 4;
}

std::string LineStyleOptions(int selected)
{
    std::string out;
    for (int i = 0; i < kLineStyles; ++i)
        out += std::format(R"(<option value="{}"{}><div class="ls-opt"><div class="ls-sample" paint="line-style" ls="{}"/>)"
                           R"(<div class="ls-name">#{} {}</div></div></option>)",
            i, i == selected ? R"( selected="")" : "", i, i + 1, LineStyleName(i));
    return out;
}

} // namespace pictur
