// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/Painters.hpp"
#include "app/Config.hpp"
#include "doc/Paint.hpp"

#include "gfx/NvgRenderer.hpp"
#include "gfx/Scheme.hpp"

#include <nanovgx.h>
#include <RmlUi/Core.h>

#include <algorithm>
#include <map>
#include <cmath>
#include <string>
#include <vector>

namespace pictur {

namespace {

NVGcolor Hex(unsigned rgb)
{
    return nvgRGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

void FillRect(NVGcontext* vg, float x, float y, float w, float h, NVGcolor c)
{
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, c);
    nvgFill(vg);
}

float Attr(Rml::Element* el, const char* name, float fallback)
{
    return el->GetAttribute<float>(name, fallback);
}

void SmallText(NVGcontext* vg, float x, float y, const char* text, int align)
{
    nvgFontFace(vg, "roboto-400");
    nvgFontSize(vg, 10);
    nvgTextAlign(vg, align);
    nvgFillColor(vg, Hex(scheme::Color("rulermarks")));
    nvgText(vg, std::round(x), std::round(y), text, nullptr);
}

// Ruler in image pixels: 'offset' is where image x/y = 0 falls (relative to the ruler), 'length' the image
// size and 'zoom' the view scale. Tick spacing adapts to the zoom; numbers at the long ticks.
void RulerImpl(NVGcontext* vg, const Rect& r, bool horizontal, float offset, float length, float zoom)
{
    // In the colour scheme's ruler colours.
    const NVGcolor back = Hex(scheme::Color("ruler")), marks = Hex(scheme::Color("rulermarks"));
    FillRect(vg, r.x, r.y, r.w, r.h, back);
    static const int steps[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000, 10000, 20000, 50000};
    int minor = steps[std::size(steps) - 1], label = minor;
    for (int s : steps)
        if (float(s) * zoom >= 4.f) {
            minor = s;
            break;
        }
    for (int s : steps)
        if (s % minor == 0 && float(s) * zoom >= 48.f) {
            label = s;
            break;
        }
    const int medium = (label / 2) % minor == 0 ? label / 2 : label;
    const float extent = horizontal ? r.w : r.h;
    const int first = std::max(0, int(std::floor(-offset / zoom / float(minor))) * minor);
    for (int i = first; float(i) <= length; i += minor) {
        const float p = std::floor(offset + float(i) * zoom);
        if (p > extent)
            break;
        if (p < 0)
            continue;
        float t = i % label == 0 ? (horizontal ? r.h : r.w) : (i % medium == 0 ? 7.f : 3.f);
        if (horizontal)
            FillRect(vg, r.x + p, r.Bottom() - t, 1, t, marks);
        else
            FillRect(vg, r.Right() - t, r.y + p, t, 1, marks);
        if (i % label == 0) {
            std::string s = std::to_string(i);
            if (horizontal) {
                SmallText(vg, r.x + p + 2, r.y + 8, s.c_str(), NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
            } else {
                // Vertical rulers stack the digits.
                for (size_t k = 0; k < s.size(); ++k) {
                    char d[2] = {s[k], 0};
                    SmallText(vg, r.x + 3, r.y + p + 10 + float(k) * 9, d, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
                }
            }
        }
    }
    // Bottom/right edge line.
    if (horizontal)
        FillRect(vg, r.x, r.Bottom() - 1, r.w, 1, marks);
    else
        FillRect(vg, r.Right() - 1, r.y, 1, r.h, marks);
}

} // namespace

CheckerSettings& Checker()
{
    static CheckerSettings settings = [] {
        CheckerSettings s;
        s.size = std::max(1, Conf().Int("canvas.checker_size", 8));
        s.light = Conf().Color("canvas.checker_light", 0xFFFFFF);
        s.dark = Conf().Color("canvas.checker_dark", 0xC0C0C0);
        return s;
    }();
    return settings;
}

void CheckerChanged()
{
    // FillChecker reads Checker() each time; textures are kept a colour pair, so nothing to drop.
}

void FillChecker(NVGcontext* vg, float x, float y, float w, float h, float cell, float originX, float originY)
{
    FillCheckerColors(vg, x, y, w, h, cell, originX, originY, Checker().light, Checker().dark);
}

void FillCheckerColors(NVGcontext* vg, float x, float y, float w, float h, float cell, float originX, float originY, unsigned l, unsigned d)
{
    // A 2x2 texel checker, repeated and scaled with nearest filtering: any size costs one quad. One texture a colour
    // pair (the image windows' and a preview's).
    static NVGcontext* owner = nullptr;
    static std::map<std::pair<unsigned, unsigned>, int> textures;
    if (owner != vg) {
        textures.clear();
        owner = vg;
    }
    int& texture = textures.try_emplace({l & 0xFFFFFF, d & 0xFFFFFF}, -1).first->second;
    if (texture < 0) {
        auto rgb = [](unsigned c, int i) { return (unsigned char)((c >> (16 - 8 * i)) & 255); };
        const unsigned char px[16] = {rgb(l, 0), rgb(l, 1), rgb(l, 2), 255, rgb(d, 0), rgb(d, 1), rgb(d, 2), 255,
            rgb(d, 0), rgb(d, 1), rgb(d, 2), 255, rgb(l, 0), rgb(l, 1), rgb(l, 2), 255};
        texture = nvgCreateImageRGBA(vg, 2, 2, NVG_IMAGE_REPEATX | NVG_IMAGE_REPEATY | NVG_IMAGE_NEAREST, px);
    }
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, originX, originY, cell * 2, cell * 2, 0, texture, 1));
    nvgFill(vg);
}

void FillStripes(NVGcontext* vg, float x, float y, float w, float h, float originX, float originY, unsigned c1, unsigned c2, float width,
    float degrees)
{
    auto color = [](unsigned c) { return nvgRGB((c >> 16) & 255, (c >> 8) & 255, c & 255); };
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, color(c2));
    nvgFill(vg);
    // The first colour's bands, drawn turned: along the turned x axis they repeat every two widths.
    nvgSave(vg);
    nvgIntersectScissor(vg, x, y, w, h);
    nvgTranslate(vg, originX, originY);
    const float a = degrees * 3.14159265f / 180.f;
    nvgRotate(vg, a);
    // How far along the turned axis the corners of the box are.
    float lo = 1e9f, hi = -1e9f, reach = 0;
    for (const auto [cx, cy] : {std::pair{x, y}, {x + w, y}, {x, y + h}, {x + w, y + h}}) {
        const float dx = cx - originX, dy = cy - originY;
        const float along = dx * std::cos(a) + dy * std::sin(a);
        lo = std::min(lo, along), hi = std::max(hi, along);
        reach = std::max(reach, std::abs(-dx * std::sin(a) + dy * std::cos(a)));
    }
    const float period = 2 * width;
    nvgBeginPath(vg);
    for (float band = std::floor(lo / period) * period; band < hi; band += period)
        nvgRect(vg, band, -reach - 1, width, 2 * reach + 2);
    nvgFillColor(vg, color(c1));
    nvgFill(vg);
    nvgRestore(vg);
}

void HslFieldColor(float u, float v, unsigned char rgb[3])
{
    const float h = std::clamp(v, 0.f, 1.f) * 6.f;
    const float l = std::clamp(u, 0.f, 1.f);
    // Fully saturated hue, then mixed toward black (l < .5) or white (l > .5).
    float r = std::clamp(std::fabs(h - 3.f) - 1.f, 0.f, 1.f);
    float g = std::clamp(2.f - std::fabs(h - 2.f), 0.f, 1.f);
    float b = std::clamp(2.f - std::fabs(h - 4.f), 0.f, 1.f);
    auto mix = [&](float c) { return l < .5f ? c * (l * 2.f) : c + (1.f - c) * (l * 2.f - 1.f); };
    rgb[0] = (unsigned char)std::lround(mix(r) * 255);
    rgb[1] = (unsigned char)std::lround(mix(g) * 255);
    rgb[2] = (unsigned char)std::lround(mix(b) * 255);
}

void RegisterPainters(NvgRenderer& renderer)
{
    renderer.SetPainter("hsl-field", [](NVGcontext* vg, Rml::Element*, const Rect& r) {
        static int image = -1;
        static int iw = 0, ih = 0;
        const int w = std::max(1, int(r.w)), h = std::max(1, int(r.h));
        if (image < 0 || iw != w || ih != h) {
            if (image >= 0)
                nvgDeleteImage(vg, image);
            std::vector<unsigned char> px(size_t(w) * h * 4);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    unsigned char* p = &px[(size_t(y) * w + x) * 4];
                    HslFieldColor(float(x) / float(w - 1), float(y) / float(h), p);
                    p[3] = 255;
                }
            image = nvgCreateImageRGBA(vg, w, h, NVG_IMAGE_NEAREST, px.data());
            iw = w;
            ih = h;
        }
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, float(w), float(h));
        nvgFillPaint(vg, nvgImagePattern(vg, r.x, r.y, float(w), float(h), 0, image, 1));
        nvgFill(vg);
    });

    renderer.SetPainter("checker", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        FillChecker(vg, r.x, r.y, r.w, r.h, Attr(el, "cell", 8.f), r.x, r.y);
    });

    renderer.SetPainter("ruler-h", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        DrawRuler(vg, r, true, Attr(el, "offset", 0.f), Attr(el, "length", 1e9f), Attr(el, "zoom", 1.f));
    });
    renderer.SetPainter("ruler-v", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        DrawRuler(vg, r, false, Attr(el, "offset", 0.f), Attr(el, "length", 1e9f), Attr(el, "zoom", 1.f));
    });
    renderer.SetPainter("ruler-corner", [](NVGcontext* vg, Rml::Element*, const Rect& r) {
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(scheme::Color("ruler")));
        FillRect(vg, r.x, r.Bottom() - 1, r.w, 1, Hex(scheme::Color("rulermarks")));
        FillRect(vg, r.Right() - 1, r.y, 1, r.h, Hex(scheme::Color("rulermarks")));
    });

    // Grey box with a black X: "no colour" / nothing under the cursor.
    renderer.SetPainter("no-color", [](NVGcontext* vg, Rml::Element*, const Rect& r) {
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(0x808080));
        nvgBeginPath(vg);
        nvgMoveTo(vg, r.x, r.y);
        nvgLineTo(vg, r.Right(), r.Bottom());
        nvgMoveTo(vg, r.Right(), r.y);
        nvgLineTo(vg, r.x, r.Bottom());
        nvgStrokeColor(vg, Hex(0x000000));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    });

    // Brush preview: white well with the brush tip, hardness shown as a soft edge.
    // Tool Options brush preview: the real brush tip, black on white, shrunk when it does not fit.
    // Styles swatch corner: a black right triangle filling the top-right half of the box, outlined in white
    // so it shows on dark colours.
    // Scratch Remover's box buttons: a box with square ends (box="0") or pointed ends.
    renderer.SetPainter("scratch-box", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const bool pointed = el->GetAttribute<Rml::String>("box", "0") == "1";
        const float cx = std::round(r.x + r.w / 2), cy = std::round(r.y + r.h / 2), hw = 20, hh = 5;
        nvgBeginPath(vg);
        if (pointed) {
            nvgMoveTo(vg, cx - hw - hh, cy + 0.5f);
            nvgLineTo(vg, cx - hw + 0.5f, cy - hh + 0.5f);
            nvgLineTo(vg, cx + hw + 0.5f, cy - hh + 0.5f);
            nvgLineTo(vg, cx + hw + hh + 1, cy + 0.5f);
            nvgLineTo(vg, cx + hw + 0.5f, cy + hh + 0.5f);
            nvgLineTo(vg, cx - hw + 0.5f, cy + hh + 0.5f);
            nvgClosePath(vg);
        } else {
            nvgRect(vg, cx - hw + 0.5f, cy - hh + 0.5f, 2 * hw, 2 * hh);
        }
        nvgFillColor(vg, nvgRGB(192, 192, 192));
        nvgFill(vg);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    });

    renderer.SetPainter("corner-arrow", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const float x0 = std::round(r.x), y0 = std::round(r.y), x1 = std::round(r.Right()), y1 = std::round(r.Bottom());
        nvgBeginPath(vg);
        nvgMoveTo(vg, x0, y0);
        nvgLineTo(vg, x1, y0);
        nvgLineTo(vg, x1, y1);
        nvgClosePath(vg);
        nvgFillColor(vg, nvgRGB(0, 0, 0));
        nvgFill(vg);
        nvgStrokeColor(vg, nvgRGB(255, 255, 255));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    });

    // Tree lines before a Layer palette row, dotted as in PSP. Columns of 14 px, one per level: "pipes" says (1/0)
    // whether an ancestor's line goes on past the row in each column but the last; the last has the row's branch: down
    // from the top to the middle and across to the right (├), stopping at the middle when "last" is 1 (└). Vertical
    // lines reach a pixel past the row each way, over the rows' borders, so they join up.
    renderer.SetPainter("tree-lines", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const std::string pipes = el->GetAttribute<Rml::String>("pipes", "");
        const bool last = el->GetAttribute<int>("last", 0) != 0;
        const float x0 = std::round(r.x), y0 = std::round(r.y), h = std::round(r.h), mid = y0 + std::floor(h / 2);
        nvgBeginPath(vg);
        auto vertical = [&](float x, float from, float to) {
            for (float y = from; y < to; y += 2)
                nvgRect(vg, x, y, 1, 1);
        };
        for (size_t c = 0; c < pipes.size(); ++c)
            if (pipes[c] == '1')
                vertical(x0 + float(c) * 14 + 7, y0 - 1, y0 + h + 1);
        const float bx = x0 + float(pipes.size()) * 14 + 7;
        vertical(bx, y0 - 1, last ? mid + 1 : y0 + h + 1);
        for (float x = bx; x < std::round(r.x + r.w); x += 2)
            nvgRect(vg, x, mid, 1, 1);
        const unsigned c = NvgRenderer::kShadow;
        nvgFillColor(vg, nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)));
        nvgFill(vg);
    });

    // Classic radio button: a sunken ring (grey and dark grey top-left, white and face colour bottom-right),
    // white inside (face colour when disabled) and a black dot when checked.
    renderer.SetPainter("radio", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const float cx = std::round(r.x) + 6, cy = std::round(r.y) + 6;
        auto arc = [&](float radius, float a0, float a1, unsigned color) {
            nvgBeginPath(vg);
            nvgArc(vg, cx, cy, radius, a0, a1, NVG_CW);
            nvgStrokeColor(vg, Hex(color));
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
        };
        constexpr float pi = 3.14159265f;
        const bool disabled = el->HasAttribute("disabled") || el->IsClassSet("off");
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 4.5f);
        nvgFillColor(vg, Hex(disabled ? NvgRenderer::kFace : scheme::Color("window")));
        nvgFill(vg);
        arc(5.5f, pi * 0.75f, pi * 1.75f, NvgRenderer::kShadow);
        arc(5.5f, pi * 1.75f, pi * 2.75f, NvgRenderer::kHighlight);
        arc(4.5f, pi * 0.75f, pi * 1.75f, NvgRenderer::kDarkShadow);
        arc(4.5f, pi * 1.75f, pi * 2.75f, NvgRenderer::kLight);
        if (el->HasAttribute("checked")) {
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, 2);
            nvgFillColor(vg, Hex(disabled ? NvgRenderer::kDisabled : scheme::Color("windowtext")));
            nvgFill(vg);
        }
    });

    renderer.SetPainter("brush-preview", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(0xFFFFFF));
        doc::BrushSettings brush;
        brush.size = std::clamp(int(Attr(el, "size", 11.f)), 1, 500);
        brush.hardness = std::clamp(int(Attr(el, "hardness", 0.f)), 0, 100);
        brush.shape = doc::BrushShape(std::clamp(int(Attr(el, "shape", 0.f)), 0, 5));
        static int image = 0, imageW = 0, imageH = 0;
        static doc::BrushSettings made{0};
        if (!image || made.size != brush.size || made.hardness != brush.hardness || made.shape != brush.shape) {
            const doc::BrushTip tip = doc::MakeBrushTip(brush);
            std::vector<unsigned char> px(tip.coverage.size() * 4);
            for (size_t i = 0; i < tip.coverage.size(); ++i) {
                px[i * 4 + 3] = (unsigned char)std::lround(tip.coverage[i] * 255);
            }
            if (image)
                nvgDeleteImage(vg, image);
            imageW = tip.width;
            imageH = tip.height;
            image = nvgCreateImageRGBA(vg, imageW, imageH, NVG_IMAGE_NEAREST, px.data());
            made = brush;
        }
        // Whole pixels at 1:1; larger tips shrink by the whole factor ToolOptions puts in "scale".
        const float fit = 1.f / std::max(1, int(Attr(el, "scale", 1.f)));
        const float w = imageW * fit, h = imageH * fit;
        const float x = std::round(r.x + (r.w - w) / 2), y = std::round(r.y + (r.h - h) / 2);
        nvgBeginPath(vg);
        nvgRect(vg, x, y, w, h);
        nvgFillPaint(vg, nvgImagePattern(vg, x, y, w, h, 0, image, 1));
        nvgFill(vg);
    });

    // Layer palette opacity bar: black to white ramp with the value printed on it.
    renderer.SetPainter("opacity-ramp", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, r.w, r.h);
        nvgFillPaint(vg, nvgLinearGradient(vg, r.x, r.y, r.Right(), r.y, nvgRGB(0, 0, 0), nvgRGB(255, 255, 255)));
        nvgFill(vg);
        const float value = Attr(el, "value", 100.f);
        nvgFontFace(vg, "roboto-400");
        nvgFontSize(vg, 12);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgText(vg, std::round(r.x + 8), std::round(r.y + r.h / 2), std::to_string(int(value)).c_str(), nullptr);
        // Value marker: small triangles on the top and bottom edges, as in PSP.
        const float mx = std::round(r.x + (r.w - 1) * value / 100.f) + .5f;
        auto tri = [&](float y, float dir) {
            nvgBeginPath(vg);
            nvgMoveTo(vg, mx - 3.5f, y);
            nvgLineTo(vg, mx + 3.5f, y);
            nvgLineTo(vg, mx, y + dir * 4);
            nvgClosePath(vg);
            nvgFillColor(vg, nvgRGB(255, 255, 255));
            nvgFill(vg);
            nvgStrokeColor(vg, nvgRGB(0, 0, 0));
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
        };
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x - 4, r.y, r.w + 8, r.h);
        tri(r.y + .5f, 1);
        tri(r.Bottom() - .5f, -1);
        nvgRestore(vg);
    });

    // Raster layer icon: red, green and blue dots.
    renderer.SetPainter("layer-raster", [](NVGcontext* vg, Rml::Element*, const Rect& r) {
        const float s = std::min(r.w, r.h) / 16.f;
        auto dot = [&](float x, float y, unsigned c) {
            nvgBeginPath(vg);
            nvgCircle(vg, r.x + x * s, r.y + y * s, 4.2f * s);
            nvgFillColor(vg, Hex(c));
            nvgFill(vg);
        };
        dot(8, 5, 0xFF0000);
        dot(4.6f, 11, 0x0000FF);
        dot(11.4f, 11, 0x00C000);
    });

    // Vector layer objects in the Layer palette: a small glyph per kind (attr kind), in PSP's red with a green node.
    renderer.SetPainter("svg-object", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const std::string kind = el->GetAttribute<Rml::String>("kind", "path");
        const float s = std::min(r.w, r.h) / 16.f, x = std::round(r.x), y = std::round(r.y);
        auto P = [&](float px, float py) { return std::pair{x + px * s, y + py * s}; };
        nvgBeginPath(vg);
        if (kind == "ellipse") {
            nvgEllipse(vg, x + 8 * s, y + 8 * s, 6 * s, 5 * s);
        } else if (kind == "rect") {
            nvgRect(vg, x + 2.5f * s, y + 3.5f * s, 11 * s, 9 * s);
        } else if (kind == "line") {
            auto [ax, ay] = P(2, 13);
            auto [bx, by] = P(14, 3);
            nvgMoveTo(vg, ax, ay);
            nvgLineTo(vg, bx, by);
        } else if (kind == "polygon") {
            auto [ax, ay] = P(8, 2);
            auto [bx, by] = P(14, 13);
            auto [cx, cy] = P(2, 13);
            nvgMoveTo(vg, ax, ay);
            nvgLineTo(vg, bx, by);
            nvgLineTo(vg, cx, cy);
            nvgClosePath(vg);
        } else if (kind == "group" || kind == "use") {
            nvgRect(vg, x + 2.5f * s, y + 2.5f * s, 8 * s, 7 * s);
            nvgRect(vg, x + 5.5f * s, y + 6.5f * s, 8 * s, 7 * s);
        } else if (kind == "text") {
            auto [ax, ay] = P(3, 3);
            auto [bx, by] = P(13, 3);
            auto [cx, cy] = P(8, 3);
            auto [dx, dy] = P(8, 14);
            nvgMoveTo(vg, ax, ay);
            nvgLineTo(vg, bx, by);
            nvgMoveTo(vg, cx, cy);
            nvgLineTo(vg, dx, dy);
        } else {
            // A path: an S curve with a node.
            auto [ax, ay] = P(2, 13);
            auto [bx, by] = P(14, 3);
            nvgMoveTo(vg, ax, ay);
            nvgBezierTo(vg, x + 10 * s, y + 14 * s, x + 4 * s, y + 2 * s, bx, by);
        }
        nvgStrokeColor(vg, nvgRGB(200, 0, 0));
        nvgStrokeWidth(vg, 1.4f);
        nvgStroke(vg);
        if (kind == "path" || kind == "line") {
            nvgBeginPath(vg);
            nvgCircle(vg, x + 13 * s, y + 4 * s, 2 * s);
            nvgFillColor(vg, nvgRGB(0, 170, 0));
            nvgFill(vg);
        }
    });

    // Solid colour from the "color" attribute (#rrggbb).
    renderer.SetPainter("swatch", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const std::string c = el->GetAttribute<Rml::String>("color", "#000000");
        unsigned v = c.size() == 7 ? unsigned(std::stoul(c.substr(1), nullptr, 16)) : 0u;
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(v));
    });
}

void DrawRuler(NVGcontext* vg, const Rect& r, bool horizontal, float offset, float length, float zoom)
{
    RulerImpl(vg, r, horizontal, offset, length, zoom);
}

} // namespace pictur
