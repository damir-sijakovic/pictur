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

BrushTip MakeBrushTip(const BrushSettings& brush)
{
    const int size = std::clamp(brush.size, 1, 500);
    const float h = std::clamp(brush.hardness, 0, 100) / 100.f;
    const int half = size / 2;
    BrushTip tip;
    tip.width = tip.height = size;
    tip.offsetX = tip.offsetY = -half;

    // Linear falloff: 1 inside, 0 at 'zero', over 'ramp' pixels. Hard tips (and 1-pixel tips) are aliased.
    auto falloff = [&](float d, float zero, float ramp, float hardLimit) {
        if (h >= 1.f || ramp <= 0)
            return d <= hardLimit ? 1.f : 0.f;
        return std::clamp((zero - d) / ramp, 0.f, 1.f);
    };

    const BrushShape shape = brush.shape;
    if (shape == BrushShape::Horizontal || shape == BrushShape::Vertical) {
        // A bar: full length along, 2k+1 thick across, centred on the dab's pixel row/column.
        const int k = std::max(0, int(std::floor(0.2275f * float(size) - 0.55f)));
        const int across = 2 * k + 1 + (h < 1.f ? 2 : 0); // soft bars spill one pixel each side
        const int reach = (across - 1) / 2;
        if (shape == BrushShape::Horizontal) {
            tip.height = across;
            tip.offsetY = -reach;
        } else {
            tip.width = across;
            tip.offsetX = -reach;
        }
        tip.coverage.resize(size_t(tip.width) * tip.height);
        for (int y = 0; y < tip.height; ++y)
            for (int x = 0; x < tip.width; ++x) {
                const int o = std::abs(shape == BrushShape::Horizontal ? y - reach : x - reach);
                tip.coverage[size_t(y) * tip.width + x] = falloff(float(o), float(k) + 1.5f, float(k + 1) * (1 - h), float(k));
            }
        return tip;
    }

    tip.coverage.resize(size_t(size) * size);
    const float c = float(size) / 2;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            float v = 0;
            if (shape == BrushShape::Round || shape == BrushShape::Square) {
                const float dx = float(x) + .5f - c, dy = float(y) + .5f - c;
                const float d = shape == BrushShape::Round ? std::sqrt(dx * dx + dy * dy) : std::max(std::fabs(dx), std::fabs(dy));
                v = falloff(d, c + .5f, float(half) * (1 - h), c);
            } else {
                // Diagonal bands across the box: "\" for the left slash, "/" for the right one.
                const int k = std::max(0, int(std::floor(0.2275f * float(size) - 0.55f)));
                const int o = shape == BrushShape::LeftSlash ? x - y : x + y - (size - 1);
                v = falloff(float(std::abs(o)), float(k) + 1.5f, float(k + 1) * (1 - h), float(k));
            }
            tip.coverage[size_t(y) * size + x] = v;
        }
    return tip;
}

Stroke::Stroke(Document& doc, const BrushSettings& brush, BrushMode mode, Rgba color)
    : doc_(doc), brush_(brush), mode_(mode), color_(color), tip_(MakeBrushTip(brush)), area_(doc.EditArea())
{
    brush_.size = std::clamp(brush_.size, 1, 500);
    if (!brush_.buildUp)
        mask_.assign(size_t(doc.Width()) * doc.Height(), 0.f);
}

Rgba CloneSource::At(int x, int y) const
{
    const int sx = x + offsetX_, sy = y + offsetY_;
    if (sx < 0 || sy < 0 || sx >= source_.Width() || sy >= source_.Height())
        return {0, 0, 0, 0};
    return merged_ ? source_.CompositeAt(sx, sy) : source_.Current().px[size_t(sy) * source_.Width() + sx];
}

void Stroke::Apply(int x, int y, float k)
{
    if (mode_ == BrushMode::Replace) {
        // Measured on PSP 7: a hard, full-strength swap of each matching pixel (largest channel
        // difference at most tolerance * 255 / 200), keeping the pixel's alpha.
        if (k <= 0 || doc_.SelectionAt(x, y) == 0)
            return;
        Rgba& p = doc_.Current().px[size_t(y) * doc_.Width() + x];
        const int d = std::max({std::abs(p.r - replaceTarget_.r), std::abs(p.g - replaceTarget_.g), std::abs(p.b - replaceTarget_.b)});
        if (p.a > 0 && d <= replaceLimit_)
            p = {color_.r, color_.g, color_.b, p.a};
        return;
    }
    k *= doc_.SelectionAt(x, y) / 255.f;
    if (texture_)
        k *= texture_->At(x, y);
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
        layer.px[i] = PaintPixel(layer, base, source_ ? source_->At(x, y) : color_, amount);
    }
}

void Stroke::ApplyFromSnapshot(int x, int y, float alpha)
{
    alpha *= doc_.SelectionAt(x, y) / 255.f;
    if (texture_)
        alpha *= texture_->At(x, y);
    if (alpha <= 0)
        return;
    const size_t i = size_t(y) * doc_.Width() + x;
    Layer& layer = doc_.Current();
    const Rgba base = doc_.EditSnapshot()[i];
    if (mode_ == BrushMode::Erase && !layer.background) {
        if (!layer.lockAlpha)
            layer.px[i] = {base.r, base.g, base.b, uint8_t(std::lround(base.a * (1.f - alpha)))};
    } else {
        layer.px[i] = PaintPixel(layer, base, source_ ? source_->At(x, y) : color_, alpha);
    }
}

void Stroke::Dab(float cx, float cy)
{
    // The dab and its mirrored and wrapped copies.
    for (const DabCopy& c : DabCopies(cx, cy, doc_.Width(), doc_.Height()))
        DabAt(c.X(cx, doc_.Width()), c.Y(cy));
}

void Stroke::DabAt(float cx, float cy)
{
    // Dabs sit on whole pixels, as in PSP: hard edges stay crisp.
    const int px = int(std::floor(cx)), py = int(std::floor(cy));
    const IRect box = IRect{px + tip_.offsetX, py + tip_.offsetY, px + tip_.offsetX + tip_.width, py + tip_.offsetY + tip_.height}.Intersect(area_);
    if (box.Empty())
        return;
    std::uniform_int_distribution<int> dist(0, 99);
    for (int y = box.y0; y < box.y1; ++y) {
        const float* row = &tip_.coverage[size_t(y - py - tip_.offsetY) * tip_.width];
        for (int x = box.x0; x < box.x1; ++x) {
            const float k = row[x - px - tip_.offsetX];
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

void Stroke::Spray(float x0, float y0, float x1, float y1, double seconds, int rate)
{
    // Each copy sprays as much as the stroke itself (the droplets left over from the last step counting for each).
    const float carry = dropletCarry_;
    float left = carry;
    bool first = true;
    for (const DabCopy& c : DabCopies(x0, y0, doc_.Width(), doc_.Height())) {
        dropletCarry_ = carry;
        SprayAt(c.X(x0, doc_.Width()), c.Y(y0), c.X(x1, doc_.Width()), c.Y(y1), seconds, rate);
        if (first)
            left = dropletCarry_, first = false;
    }
    dropletCarry_ = left;
    lastX_ = x1;
    lastY_ = y1;
}

void Stroke::SprayAt(float x0, float y0, float x1, float y1, double seconds, int rate)
{
    if (seconds <= 0)
        return;
    const float radius = std::max(0.5f, brush_.size / 2.f);
    const float hard = brush_.hardness / 100.f;
    const float mist = brush_.density / 100.f; // share of the paint as smooth mist; the rest as droplets
    // Paint per second at the centre; building up, the opacity thins the paint instead of capping it.
    const float flow = std::clamp(rate, 1, 100) / 10.f * (brush_.buildUp ? brush_.opacity / 100.f : 1.f);
    const float cap = brush_.buildUp ? 1.f : brush_.opacity / 100.f;
    const float sigma = radius / 2;
    // The cone: Gaussian (hardness 0) blended with an even disc (hardness 100). The Gaussian's tail is eased to
    // nothing at twice the radius, so long sprays build up without a ring where it stops.
    const float reach = radius * (hard >= 1 ? 1.f : 2.f) + 1;
    auto profile = [&](float d) {
        const float t = std::min(1.f, d / reach), window = (1 - t * t) * (1 - t * t);
        const float gauss = std::exp(-d * d / (2 * sigma * sigma)) * window;
        const float disc = std::clamp(radius + 0.5f - d, 0.f, 1.f);
        return gauss * (1 - hard) + disc * hard;
    };
    if (spray_.empty())
        spray_.assign(size_t(doc_.Width()) * doc_.Height(), 0.f);
    // Paint k (0..1 more coverage) onto pixel (x, y). Coverage is kept in floating point and the pixel redrawn
    // from the image before the stroke, so many thin layers of paint do not drift in colour through rounding.
    auto deposit = [&](int x, int y, float k) {
        if (k <= 0 || x < area_.x0 || y < area_.y0 || x >= area_.x1 || y >= area_.y1)
            return;
        float& c = spray_[size_t(y) * doc_.Width() + x];
        c += (1 - c) * k;
        ApplyFromSnapshot(x, y, c * cap);
    };
    // Steps no longer than a quarter of the radius along the path, each spraying its share of the time.
    const float len = std::hypot(x1 - x0, y1 - y0);
    const int steps = std::max(1, int(std::ceil(len / std::max(1.f, radius / 4))));
    const float dt = float(seconds) / float(steps);
    // Droplets: sizes vary (half to one and a half times the typical size, which grows as density falls); enough
    // of them to carry the droplet share of the paint.
    const float dropRadius = 0.5f + (1 - mist) * radius * 0.07f;
    constexpr float kMeanArea = 1.0833f; // mean of (0.5 + u)^2 for u uniform in 0..1
    std::normal_distribution<float> normal(0.f, sigma);
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    IRect touched;
    for (int s = 1; s <= steps; ++s) {
        const float cx = x0 + (x1 - x0) * float(s) / float(steps), cy = y0 + (y1 - y0) * float(s) / float(steps);
        const IRect box = IRect{int(std::floor(cx - reach)), int(std::floor(cy - reach)), int(std::ceil(cx + reach)) + 1, int(std::ceil(cy + reach)) + 1}
                              .Intersect(area_);
        touched = touched.Union(box);
        if (mist > 0)
            for (int y = box.y0; y < box.y1; ++y)
                for (int x = box.x0; x < box.x1; ++x) {
                    const float d = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
                    deposit(x, y, 1 - std::exp(-flow * dt * mist * profile(d)));
                }
        if (mist < 1) {
            // Paint in the cone (integral of the profile) shared out between droplets of this size.
            const float conePaint = (1 - hard) * 2 * 3.14159265f * sigma * sigma + hard * 3.14159265f * radius * radius;
            dropletCarry_ += (1 - mist) * flow * dt * conePaint / (3.14159265f * dropRadius * dropRadius * kMeanArea);
            for (; dropletCarry_ >= 1; dropletCarry_ -= 1) {
                // Where the droplet lands: from the same cone.
                float dx, dy;
                if (unit(rng_) < hard) {
                    const float r = radius * std::sqrt(unit(rng_)), a = 6.2831853f * unit(rng_);
                    dx = r * std::cos(a), dy = r * std::sin(a);
                } else {
                    dx = normal(rng_), dy = normal(rng_);
                }
                const float px = cx + dx, py = cy + dy, dr = dropRadius * (0.5f + unit(rng_));
                for (int y = int(std::floor(py - dr)); y <= int(std::ceil(py + dr)); ++y)
                    for (int x = int(std::floor(px - dr)); x <= int(std::ceil(px + dr)); ++x)
                        deposit(x, y, std::clamp(dr + 0.5f - std::hypot(x + 0.5f - px, y + 0.5f - py), 0.f, 1.f));
                touched = touched.Union(IRect{int(std::floor(px - dr)), int(std::floor(py - dr)), int(std::ceil(px + dr)) + 1, int(std::ceil(py + dr)) + 1}
                        .Intersect(area_));
            }
        }
    }
    lastX_ = x1;
    lastY_ = y1;
    changed_ = changed_.Union(touched);
    doc_.Invalidate(touched);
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

IRect FloodFill(Document& doc, int sx, int sy, Rgba color, MatchMode mode, int tolerance, int opacity, bool sampleMerged,
    const PaintSource* source, const TextureMask* texture)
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
                layer.px[size_t(y) * w + x] = PaintPixel(layer, layer.px[size_t(y) * w + x], source ? source->At(x, y) : color,
                    k * doc.SelectionAt(x, y) / 255.f * (texture ? texture->At(x, y) : 1.f));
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
