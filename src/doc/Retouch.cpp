// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Retouch.hpp"

#include "doc/Blend.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace pictur::doc {

namespace {

uint8_t Clamp8(float v)
{
    return uint8_t(std::clamp(std::lround(v), 0L, 255L));
}

// HSL with all components 0..1.
void RgbToHsl(float r, float g, float b, float& h, float& s, float& l)
{
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    l = (mx + mn) / 2;
    if (d <= 0) {
        h = s = 0;
        return;
    }
    s = l < 0.5f ? d / (mx + mn) : d / (2 - mx - mn);
    if (mx == r)
        h = std::fmod((g - b) / d + 6.f, 6.f) / 6.f;
    else if (mx == g)
        h = ((b - r) / d + 2.f) / 6.f;
    else
        h = ((r - g) / d + 4.f) / 6.f;
}

float HueChannel(float p, float q, float t)
{
    t -= std::floor(t);
    if (t < 1.f / 6)
        return p + (q - p) * 6 * t;
    if (t < 0.5f)
        return q;
    if (t < 2.f / 3)
        return p + (q - p) * (2.f / 3 - t) * 6;
    return p;
}

void HslToRgb(float h, float s, float l, float& r, float& g, float& b)
{
    if (s <= 0) {
        r = g = b = l;
        return;
    }
    const float q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    r = HueChannel(p, q, h + 1.f / 3);
    g = HueChannel(p, q, h);
    b = HueChannel(p, q, h - 1.f / 3);
}

// Saturation/Lightness/Hue Up and Down: moves one HSL component by 30/255 at full strength.
Rgba AdjustHsl(Rgba c, int component, float amount)
{
    float h, s, l;
    RgbToHsl(c.r / 255.f, c.g / 255.f, c.b / 255.f, h, s, l);
    if (component == 0)
        h = std::clamp(h + amount, 0.f, 1.f); // PSP stops at red instead of going round the colour wheel
    else if (component == 1)
        s = std::clamp(s + amount, 0.f, 1.f);
    else
        l = std::clamp(l + amount, 0.f, 1.f);
    float r, g, b;
    HslToRgb(h, s, l, r, g, b);
    return {Clamp8(r * 255), Clamp8(g * 255), Clamp8(b * 255), c.a};
}

Rgba Mix(Rgba a, Rgba b, float k)
{
    auto ch = [k](uint8_t x, uint8_t y) { return Clamp8(x + (y - x) * k); };
    return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a)};
}

// Colour adjustments are computed at full strength, then mixed in by the brush strength, rounding down.
Rgba MixDown(Rgba a, Rgba b, float k)
{
    auto ch = [k](uint8_t x, uint8_t y) { return uint8_t(std::clamp(int(std::floor(x + (y - x) * k + 1e-4f)), 0, 255)); };
    return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), a.a};
}

} // namespace

const char* RetouchModeName(RetouchMode mode)
{
    static const char* names[kRetouchModeCount] = {"Lighten RGB", "Darken RGB", "Soften", "Sharpen", "Emboss", "Smudge", "Push", "Dodge",
        "Burn", "Saturation Up", "Saturation Down", "Lightness Up", "Lightness Down", "Hue Up", "Hue Down", "Saturation To Target",
        "Lightness To Target", "Hue To Target", "Color To Target", "Opacity Up", "Opacity Down"};
    return names[std::clamp(int(mode), 0, kRetouchModeCount - 1)];
}

RetouchStroke::RetouchStroke(Document& doc, const BrushSettings& brush, RetouchMode mode, Rgba target, bool sampleMerged)
    : doc_(doc), brush_(brush), mode_(mode), target_(target), sampleMerged_(sampleMerged), tip_(MakeBrushTip(brush)),
      area_(doc.EditArea())
{
    brush_.size = std::clamp(brush_.size, 1, 500);
}

Rgba RetouchStroke::Source(int x, int y)
{
    x = std::clamp(x, 0, doc_.Width() - 1);
    y = std::clamp(y, 0, doc_.Height() - 1);
    return sampleMerged_ ? doc_.CompositeAt(x, y) : doc_.Current().px[size_t(y) * doc_.Width() + x];
}

void RetouchStroke::Pick(int left, int top, size_t copy)
{
    if (carried_.size() <= copy)
        carried_.resize(copy + 1);
    std::vector<Rgba>& carried = carried_[copy];
    carried.resize(size_t(tip_.width) * tip_.height);
    for (int y = 0; y < tip_.height; ++y)
        for (int x = 0; x < tip_.width; ++x)
            carried[size_t(y) * tip_.width + x] = Source(left + x, top + y);
}

void RetouchStroke::Dab(float cx, float cy)
{
    // Every copy (Mirror and Wrap Around Edit) dabs; Smudge and Push copies each carry their own pixels, picked up
    // where that copy goes.
    const std::vector<DabCopy> copies = DabCopies(cx, cy, doc_.Width(), doc_.Height());
    for (size_t i = 0; i < copies.size(); ++i)
        DabAt(copies[i].X(cx, doc_.Width()), copies[i].Y(cy), i);
    first_ = false;
}

void RetouchStroke::DabAt(float cx, float cy, size_t copy)
{
    // Same placement as the paint brush: the tip sits on whole pixels.
    const int left = int(std::floor(cx)) + tip_.offsetX, top = int(std::floor(cy)) + tip_.offsetY;
    const bool carries = mode_ == RetouchMode::Smudge || mode_ == RetouchMode::Push;
    if (carries && (first_ || copy >= carried_.size() || carried_[copy].empty())) {
        // The first dab only picks up the pixels under the brush.
        Pick(left, top, copy);
        return;
    }
    const IRect box = IRect{left, top, left + tip_.width, top + tip_.height}.Intersect(area_);
    if (box.Empty())
        return;

    // Filters read the area as it was before this dab.
    const bool filter = mode_ == RetouchMode::Soften || mode_ == RetouchMode::Sharpen || mode_ == RetouchMode::Emboss;
    const int sw = box.W() + 2;
    if (filter) {
        source_.resize(size_t(sw) * (box.H() + 2));
        for (int y = 0; y < box.H() + 2; ++y)
            for (int x = 0; x < sw; ++x)
            {
                // Outside the image, Emboss sees black; Soften and Sharpen repeat the edge pixels (as in PSP).
                const int ix = box.x0 - 1 + x, iy = box.y0 - 1 + y;
                const bool inside = ix >= 0 && iy >= 0 && ix < doc_.Width() && iy < doc_.Height();
                source_[size_t(y) * sw + x] = inside || mode_ != RetouchMode::Emboss ? Source(ix, iy) : Rgba{0, 0, 0, 255};
            }
    }
    auto src = [&](int x, int y) { return source_[size_t(y - box.y0 + 1) * sw + (x - box.x0 + 1)]; };

    std::array<float, 3> fg{target_.r / 255.f, target_.g / 255.f, target_.b / 255.f};
    const float opacity = brush_.opacity / 100.f;
    Layer& layer = doc_.Current();
    std::minstd_rand rng(unsigned(left * 7919 + top));
    std::uniform_int_distribution<int> dist(0, 99);

    for (int y = box.y0; y < box.y1; ++y)
        for (int x = box.x0; x < box.x1; ++x) {
            const int tx = x - left, ty = y - top;
            float k = tip_.coverage[size_t(ty) * tip_.width + tx] * opacity * (doc_.SelectionAt(x, y) / 255.f);
            if (k <= 0 || (brush_.density < 100 && dist(rng) >= brush_.density))
                continue;
            Rgba& out = layer.px[size_t(y) * doc_.Width() + x];
            const Rgba c = filter ? src(x, y) : Source(x, y);
            if (out.a == 0 && !carries && !sampleMerged_)
                continue; // nothing to adjust on transparent pixels
            if (mode_ == RetouchMode::OpacityUp || mode_ == RetouchMode::OpacityDown) {
                // Up to 30 levels a dab, as the other Up and Down modes; a layer without transparency is left alone.
                if (out.a == 0 || layer.background || layer.lockAlpha)
                    continue;
                const int d = int(std::lround(30 * k));
                out.a = uint8_t(std::clamp(int(out.a) + (mode_ == RetouchMode::OpacityUp ? d : -d), mode_ == RetouchMode::OpacityDown ? 1 : 0, 255));
                continue;
            }
            Rgba r = c;
            switch (mode_) {
            case RetouchMode::LightenRgb:
            case RetouchMode::DarkenRgb: {
                const float d = mode_ == RetouchMode::LightenRgb ? 10.f : -10.f;
                r = MixDown(c, {Clamp8(c.r + d), Clamp8(c.g + d), Clamp8(c.b + d), c.a}, k);
                break;
            }
            case RetouchMode::Soften:
            case RetouchMode::Sharpen:
            case RetouchMode::Emboss: {
                std::array<float, 3> v{};
                for (int i = 0; i < 3; ++i) {
                    auto at = [&](int dx, int dy) {
                        const Rgba p = src(x + dx, y + dy);
                        return float(i == 0 ? p.r : i == 1 ? p.g : p.b);
                    };
                    if (mode_ == RetouchMode::Soften) {
                        // 1 2 1 / 2 4 2 / 1 2 1, leaving out (and renormalising for) pixels outside the image.
                        float sum = 0, weight = 0;
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx) {
                                if (x + dx < 0 || y + dy < 0 || x + dx >= doc_.Width() || y + dy >= doc_.Height())
                                    continue;
                                const float w = float((2 - std::abs(dx)) * (2 - std::abs(dy)));
                                sum += w * at(dx, dy);
                                weight += w;
                            }
                        v[i] = sum / weight;
                    } else if (mode_ == RetouchMode::Sharpen)
                        v[i] = (40 * at(0, 0) - at(0, -1) - at(-1, 0) - at(1, 0) - at(0, 1)) / 36;
                    else
                        v[i] = 128 + at(-1, -1) - at(1, 1);
                }
                r = Mix(c, {Clamp8(v[0]), Clamp8(v[1]), Clamp8(v[2]), c.a}, k);
                break;
            }
            case RetouchMode::Smudge:
            case RetouchMode::Push:
                r = Mix(out, carried_[copy][size_t(ty) * tip_.width + tx], k);
                break;
            case RetouchMode::Dodge:
            case RetouchMode::Burn: {
                // Dodge with white / burn with black, the opacity setting the colour's value.
                const int v = int(255 * k);
                auto dodge = [v](uint8_t b) { return b == 0 ? uint8_t(0) : v >= 255 ? uint8_t(255) : uint8_t(std::min(255, b * 255 / (255 - v))); };
                auto burn = [v](uint8_t b) {
                    const int s = 255 - v;
                    return b == 255 ? uint8_t(255) : s <= 0 ? uint8_t(0) : uint8_t(std::max(0, 255 - (255 - b) * 255 / s));
                };
                r = mode_ == RetouchMode::Dodge ? Rgba{dodge(c.r), dodge(c.g), dodge(c.b), c.a} : Rgba{burn(c.r), burn(c.g), burn(c.b), c.a};
                break;
            }
            case RetouchMode::SaturationUp: r = MixDown(c, AdjustHsl(c, 1, 30.f / 255), k); break;
            case RetouchMode::SaturationDown: r = MixDown(c, AdjustHsl(c, 1, -30.f / 255), k); break;
            case RetouchMode::LightnessUp: r = MixDown(c, AdjustHsl(c, 2, 30.f / 255), k); break;
            case RetouchMode::LightnessDown: r = MixDown(c, AdjustHsl(c, 2, -30.f / 255), k); break;
            case RetouchMode::HueUp: r = MixDown(c, AdjustHsl(c, 0, 30.f / 255), k); break;
            case RetouchMode::HueDown: r = MixDown(c, AdjustHsl(c, 0, -30.f / 255), k); break;
            case RetouchMode::SaturationToTarget:
            case RetouchMode::LightnessToTarget:
            case RetouchMode::HueToTarget:
            case RetouchMode::ColorToTarget: {
                // The foreground colour in a non-separable blend mode. PSP applies it twice per click
                // (0.75 at opacity 50), which the squared strength reproduces.
                static const BlendMode blend[] = {BlendMode::Saturation, BlendMode::Luminance, BlendMode::Hue, BlendMode::Color};
                const auto t = BlendColor(blend[int(mode_) - int(RetouchMode::SaturationToTarget)], {c.r / 255.f, c.g / 255.f, c.b / 255.f}, fg);
                const float a = 1 - (1 - k) * (1 - k);
                r = Mix(c, {Clamp8(t[0] * 255), Clamp8(t[1] * 255), Clamp8(t[2] * 255), c.a}, a);
                break;
            }
            case RetouchMode::OpacityUp:
            case RetouchMode::OpacityDown: break; // above
            }
            out = carries ? r : Rgba{r.r, r.g, r.b, out.a == 0 ? c.a : out.a};
        }
    if (mode_ == RetouchMode::Smudge)
        Pick(left, top, copy); // Smudge picks up what it just smeared; Push keeps carrying the first pixels
    changed_ = changed_.Union(box);
    doc_.Invalidate(box);
}

void RetouchStroke::MoveTo(float x, float y)
{
    lastX_ = x;
    lastY_ = y;
    carry_ = 0;
    Dab(x, y);
}

void RetouchStroke::LineTo(float x, float y)
{
    const float spacing = std::max(1.f, brush_.size * brush_.step / 100.f);
    const float dx = x - lastX_, dy = y - lastY_;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0)
        return;
    float t = spacing - carry_;
    while (t <= len) {
        Dab(lastX_ + dx * t / len, lastY_ + dy * t / len);
        t += spacing;
    }
    carry_ = len - (t - spacing);
    lastX_ = x;
    lastY_ = y;
}

} // namespace pictur::doc
