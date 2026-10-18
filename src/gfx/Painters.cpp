#include "gfx/Painters.hpp"

#include "gfx/NvgRenderer.hpp"

#include <nanovgx.h>
#include <RmlUi/Core.h>

#include <algorithm>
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
    nvgFillColor(vg, Hex(0x000000));
    nvgText(vg, std::round(x), std::round(y), text, nullptr);
}

// Ruler in image pixels: 'offset' is where image x/y = 0 falls (relative to the ruler), 'length' the image
// size and 'zoom' the view scale. Tick spacing adapts to the zoom; numbers at the long ticks.
void DrawRuler(NVGcontext* vg, const Rect& r, bool horizontal, float offset, float length, float zoom)
{
    FillRect(vg, r.x, r.y, r.w, r.h, Hex(0xFFFFFF));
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
            FillRect(vg, r.x + p, r.Bottom() - t, 1, t, Hex(0x000000));
        else
            FillRect(vg, r.Right() - t, r.y + p, t, 1, Hex(0x000000));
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
        FillRect(vg, r.x, r.Bottom() - 1, r.w, 1, Hex(0x000000));
    else
        FillRect(vg, r.Right() - 1, r.y, 1, r.h, Hex(0x000000));
}

} // namespace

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
        const float cell = Attr(el, "cell", 8.f);
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(0xFFFFFF));
        nvgBeginPath(vg);
        for (int j = 0; j * cell < r.h; ++j)
            for (int i = (j & 1); i * cell < r.w; i += 2)
                nvgRect(vg, r.x + i * cell, r.y + j * cell, std::min(cell, r.w - i * cell), std::min(cell, r.h - j * cell));
        nvgFillColor(vg, Hex(0xC0C0C0));
        nvgFill(vg);
    });

    renderer.SetPainter("ruler-h", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        DrawRuler(vg, r, true, Attr(el, "offset", 0.f), Attr(el, "length", 1e9f), Attr(el, "zoom", 1.f));
    });
    renderer.SetPainter("ruler-v", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        DrawRuler(vg, r, false, Attr(el, "offset", 0.f), Attr(el, "length", 1e9f), Attr(el, "zoom", 1.f));
    });
    renderer.SetPainter("ruler-corner", [](NVGcontext* vg, Rml::Element*, const Rect& r) {
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(0xFFFFFF));
        FillRect(vg, r.x, r.Bottom() - 1, r.w, 1, Hex(0x000000));
        FillRect(vg, r.Right() - 1, r.y, 1, r.h, Hex(0x000000));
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
    renderer.SetPainter("brush-preview", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(0xFFFFFF));
        const float size = std::clamp(Attr(el, "size", 11.f), 1.f, std::min(r.w, r.h) - 4);
        const float hardness = std::clamp(Attr(el, "hardness", 0.f), 0.f, 100.f) / 100.f;
        const std::string shape = el->GetAttribute<Rml::String>("shape", "square");
        const float cx = std::round(r.x + r.w / 2), cy = std::round(r.y + r.h / 2);
        const float half = size / 2;
        nvgBeginPath(vg);
        if (shape == "round")
            nvgCircle(vg, cx, cy, half);
        else
            nvgRect(vg, cx - half, cy - half, size, size);
        const float inner = std::max(0.f, half * (0.25f + hardness * 0.75f));
        nvgFillPaint(vg, nvgBoxGradient(vg, cx - inner, cy - inner, inner * 2, inner * 2, shape == "round" ? inner : 0,
                             std::max(0.5f, half - inner), nvgRGB(0, 0, 0), nvgRGBA(0, 0, 0, 60)));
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
        // Small marker for the value.
        const float mx = std::round(r.x + r.w * value / 100.f) - 1;
        FillRect(vg, mx, r.y, 1, r.h, Hex(0x000000));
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

    // Solid colour from the "color" attribute (#rrggbb).
    renderer.SetPainter("swatch", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const std::string c = el->GetAttribute<Rml::String>("color", "#000000");
        unsigned v = c.size() == 7 ? unsigned(std::stoul(c.substr(1), nullptr, 16)) : 0u;
        FillRect(vg, r.x, r.y, r.w, r.h, Hex(v));
    });
}

} // namespace pictur
