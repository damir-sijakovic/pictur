#include "doc/Paint.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

namespace {

// Straight-alpha "source over" of colour c with coverage k onto d.
Rgba Over(Rgba d, Rgba c, float k)
{
    k *= c.a / 255.f;
    const float da = d.a / 255.f;
    const float oa = k + da * (1 - k);
    if (oa <= 0)
        return {d.r, d.g, d.b, 0};
    auto ch = [&](uint8_t s, uint8_t t) { return uint8_t(std::lround((s * k + t * da * (1 - k)) / oa)); };
    return {ch(c.r, d.r), ch(c.g, d.g), ch(c.b, d.b), uint8_t(std::lround(oa * 255))};
}

// Paints colour c with coverage k onto pixel d of a layer, honouring Background and Lock transparency.
Rgba PaintPixel(const Layer& layer, Rgba d, Rgba c, float k)
{
    if (layer.lockAlpha) {
        // Only the colour changes; transparent pixels stay transparent.
        if (d.a == 0)
            return d;
        k *= c.a / 255.f;
        auto ch = [&](uint8_t s, uint8_t t) { return uint8_t(std::lround(t + (s - t) * k)); };
        return {ch(c.r, d.r), ch(c.g, d.g), ch(c.b, d.b), d.a};
    }
    Rgba out = Over(d, c, k);
    if (layer.background)
        out.a = 255;
    return out;
}

void RgbToHsv(Rgba c, float& h, float& s, float& v)
{
    const float r = c.r / 255.f, g = c.g / 255.f, b = c.b / 255.f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 0)
        h = 0;
    else if (mx == r)
        h = std::fmod((g - b) / d + 6.f, 6.f) / 6.f;
    else if (mx == g)
        h = ((b - r) / d + 2.f) / 6.f;
    else
        h = ((r - g) / d + 4.f) / 6.f;
}

} // namespace

Stroke::Stroke(Document& doc, const BrushSettings& brush, BrushMode mode, Rgba color)
    : doc_(doc), brush_(brush), mode_(mode), color_(color), area_(doc.EditArea())
{
    brush_.size = std::clamp(brush_.size, 1, 500);
    if (!brush_.buildUp)
        mask_.assign(size_t(doc.Width()) * doc.Height(), 0.f);
}

float Stroke::Coverage(float dx, float dy) const
{
    const float r = brush_.size / 2.f;
    const float d = (brush_.round ? std::sqrt(dx * dx + dy * dy) : std::max(std::fabs(dx), std::fabs(dy))) / r;
    const float h = brush_.hardness / 100.f;
    if (d <= h)
        return 1.f;
    if (d >= 1.f)
        return 0.f;
    const float t = (d - h) / (1.f - h);
    return 1.f - t * t * (3.f - 2.f * t);
}

void Stroke::Apply(int x, int y, float k)
{
    k *= doc_.SelectionAt(x, y) / 255.f;
    if (k <= 0)
        return;
    const size_t i = size_t(y) * doc_.Width() + x;
    Layer& layer = doc_.Current();
    const float opacity = brush_.opacity / 100.f;

    float amount = k * opacity;
    Rgba base = layer.px[i];
    if (!brush_.buildUp) {
        // The stroke's coverage only grows; the pixel is recomputed from the pre-stroke snapshot.
        if (k <= mask_[i])
            return;
        mask_[i] = k;
        base = doc_.EditSnapshot()[i];
    }

    if (mode_ == BrushMode::Erase && !layer.background) {
        if (!layer.lockAlpha)
            layer.px[i] = {base.r, base.g, base.b, uint8_t(std::lround(base.a * (1.f - amount)))};
    } else {
        layer.px[i] = PaintPixel(layer, base, color_, amount);
    }
}

void Stroke::Dab(float cx, float cy)
{
    const float r = brush_.size / 2.f;
    const IRect box = IRect{int(std::floor(cx - r)), int(std::floor(cy - r)), int(std::ceil(cx + r)) + 1, int(std::ceil(cy + r)) + 1}.Intersect(area_);
    if (box.Empty())
        return;
    std::uniform_int_distribution<int> dist(0, 99);
    for (int y = box.y0; y < box.y1; ++y) {
        for (int x = box.x0; x < box.x1; ++x) {
            const float k = Coverage(float(x) + .5f - cx, float(y) + .5f - cy);
            if (k <= 0)
                continue;
            if (brush_.density < 100 && dist(rng_) >= brush_.density)
                continue;
            Apply(x, y, k);
        }
    }
    changed_ = changed_.Union(box);
    doc_.Invalidate(box);
}

void Stroke::MoveTo(float x, float y)
{
    lastX_ = x;
    lastY_ = y;
    carry_ = 0;
    Dab(x, y);
}

void Stroke::LineTo(float x, float y)
{
    const float spacing = std::max(1.f, brush_.size * brush_.step / 100.f);
    const float dx = x - lastX_, dy = y - lastY_;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0)
        return;
    // Place dabs every 'spacing' pixels along the segment, continuing from the previous segment.
    float t = spacing - carry_;
    while (t <= len) {
        Dab(lastX_ + dx * t / len, lastY_ + dy * t / len);
        t += spacing;
    }
    carry_ = len - (t - spacing);
    lastX_ = x;
    lastY_ = y;
}

IRect FloodFill(Document& doc, int sx, int sy, Rgba color, MatchMode mode, int tolerance, int opacity, bool sampleMerged)
{
    const IRect area = doc.EditArea();
    if (!area.Contains(sx, sy))
        return {};
    const int w = doc.Width();
    Layer& layer = doc.Current();
    const std::vector<Rgba>& sample = sampleMerged ? doc.Composite() : layer.px;
    const Rgba seed = sample[size_t(sy) * w + sx];
    float seedH, seedS, seedV;
    RgbToHsv(seed, seedH, seedS, seedV);
    const float tol = tolerance / 200.f; // PSP tolerance runs 0..200

    auto matches = [&](Rgba c) {
        switch (mode) {
        case MatchMode::None: return true;
        case MatchMode::Rgb: {
            const int d = std::max({std::abs(c.r - seed.r), std::abs(c.g - seed.g), std::abs(c.b - seed.b), std::abs(c.a - seed.a)});
            return d <= int(tol * 255);
        }
        case MatchMode::Hue: {
            float h, s, v;
            RgbToHsv(c, h, s, v);
            float d = std::fabs(h - seedH);
            return std::min(d, 1.f - d) <= tol * .5f;
        }
        case MatchMode::Brightness: {
            float h, s, v;
            RgbToHsv(c, h, s, v);
            return std::fabs(v - seedV) <= tol;
        }
        case MatchMode::Opacity: return std::abs(c.a - seed.a) <= int(tol * 255);
        }
        return false;
    };

    // Scanline fill into a visited mask, then paint the mask.
    std::vector<uint8_t> fill(size_t(w) * doc.Height(), 0);
    std::vector<std::pair<int, int>> stack{{sx, sy}};
    IRect changed;
    while (!stack.empty()) {
        auto [x, y] = stack.back();
        stack.pop_back();
        if (fill[size_t(y) * w + x] || !matches(sample[size_t(y) * w + x]))
            continue;
        int x0 = x, x1 = x;
        while (x0 > area.x0 && !fill[size_t(y) * w + x0 - 1] && matches(sample[size_t(y) * w + x0 - 1]))
            --x0;
        while (x1 + 1 < area.x1 && !fill[size_t(y) * w + x1 + 1] && matches(sample[size_t(y) * w + x1 + 1]))
            ++x1;
        for (int i = x0; i <= x1; ++i) {
            fill[size_t(y) * w + i] = 1;
            if (y > area.y0 && !fill[size_t(y - 1) * w + i])
                stack.push_back({i, y - 1});
            if (y + 1 < area.y1 && !fill[size_t(y + 1) * w + i])
                stack.push_back({i, y + 1});
        }
        changed = changed.Union({x0, y, x1 + 1, y + 1});
    }
    const float k = opacity / 100.f;
    for (int y = changed.y0; y < changed.y1; ++y)
        for (int x = changed.x0; x < changed.x1; ++x)
            if (fill[size_t(y) * w + x])
                layer.px[size_t(y) * w + x] = PaintPixel(layer, layer.px[size_t(y) * w + x], color, k * doc.SelectionAt(x, y) / 255.f);
    doc.Invalidate(changed);
    return changed;
}

IRect ClearArea(Document& doc, Rgba background)
{
    const IRect r = doc.EditArea();
    Layer& layer = doc.Current();
    const Rgba value = layer.background ? background : Rgba{255, 255, 255, 0};
    for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
            Rgba& p = layer.px[size_t(y) * doc.Width() + x];
            const unsigned m = doc.SelectionAt(x, y);
            if (!m)
                continue;
            Rgba v = layer.lockAlpha ? Rgba{value.r, value.g, value.b, p.a} : value;
            if (m < 255) {
                auto mix = [&](uint8_t a, uint8_t b) { return uint8_t((a * m + b * (255 - m)) / 255); };
                v = {mix(v.r, p.r), mix(v.g, p.g), mix(v.b, p.b), mix(v.a, p.a)};
            }
            p = v;
        }
    doc.Invalidate(r);
    return r;
}

IRect FlipArea(Document& doc, bool vertical)
{
    const IRect r = doc.EditArea();
    Layer& layer = doc.Current();
    const int w = doc.Width();
    if (vertical) {
        for (int y = 0; y < r.H() / 2; ++y)
            std::swap_ranges(&layer.px[size_t(r.y0 + y) * w + r.x0], &layer.px[size_t(r.y0 + y) * w + r.x1],
                &layer.px[size_t(r.y1 - 1 - y) * w + r.x0]);
    } else {
        for (int y = r.y0; y < r.y1; ++y)
            std::reverse(&layer.px[size_t(y) * w + r.x0], &layer.px[size_t(y) * w + r.x1]);
    }
    doc.Invalidate(r);
    return r;
}

} // namespace pictur::doc
