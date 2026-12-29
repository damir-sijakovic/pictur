// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/ArtBrush.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pictur::doc {

const char* ArtBrushName(ArtBrushKind kind)
{
    static const char* const kNames[kArtBrushKinds] = {"Sketchy", "Shaded", "Fur", "Long Fur", "Web", "Ribbon", "Squares", "Crayon", "Ink", "Marker", "Spray"};
    return kNames[std::clamp(int(kind), 0, kArtBrushKinds - 1)];
}

ArtStroke::ArtStroke(Document& doc, const ArtBrushSettings& settings) : doc_(doc), s_(settings)
{
    s_.size = std::clamp(s_.size, 1, 100);
    scale_ = float(s_.size) / 10;
    alpha_ = float(std::clamp(s_.opacity, 1, 100)) / 100;
    area_ = doc_.EditArea();
}

void ArtStroke::Blend(int x, int y, float alpha, Rgba c, bool fill)
{
    if (x < area_.x0 || y < area_.y0 || x >= area_.x1 || y >= area_.y1 || (fill && noFill_))
        return;
    alpha *= doc_.SelectionAt(x, y) / 255.f;
    if (texture_)
        alpha *= texture_->At(x, y);
    // A gradient or pattern: its colour here (its own transparency too).
    if (const auto& source = fill ? fillSource_ : source_) {
        c = source->At(x, y);
        alpha *= c.a / 255.f;
    }
    if (alpha <= 0)
        return;
    Layer& layer = doc_.Current();
    const size_t i = size_t(y) * doc_.Width() + x;
    Rgba& p = layer.px[i];
    if (!cover_.empty()) {
        // Marker: only more cover than the stroke has given this pixel yet, over the pixel as it was.
        const uint8_t level = uint8_t(std::lround(alpha * 255));
        if (level <= cover_[i])
            return;
        cover_[i] = level;
        if (doc_.EditSnapshot().size() == layer.px.size())
            p = doc_.EditSnapshot()[i];
    }
    auto mix = [](uint8_t dst, uint8_t src, float k) { return uint8_t(std::lround(dst + (src - dst) * k)); };
    if (layer.lockAlpha) {
        // Lock transparency: only what is there takes the colour.
        if (p.a == 0)
            return;
        p = {mix(p.r, c.r, alpha), mix(p.g, c.g, alpha), mix(p.b, c.b, alpha), p.a};
    } else {
        // Over what is there (the Background layer stays opaque).
        const float da = p.a / 255.f, oa = alpha + da * (1 - alpha);
        auto over = [&](uint8_t dst, uint8_t src) { return uint8_t(std::clamp(std::lround((src * alpha + dst * da * (1 - alpha)) / oa), 0L, 255L)); };
        p = {over(p.r, c.r), over(p.g, c.g), over(p.b, c.b), layer.background ? uint8_t(255) : uint8_t(std::lround(oa * 255))};
    }
    changed_ = changed_.Union({x, y, x + 1, y + 1});
    dirty_ = dirty_.Union({x, y, x + 1, y + 1});
}

void ArtStroke::Flush()
{
    if (!dirty_.Empty())
        doc_.Invalidate(dirty_);
    dirty_ = {};
}

void ArtStroke::LineOnce(float x0, float y0, float x1, float y1, float width, float alpha, Rgba c)
{
    // Antialiased: each pixel covered by how far its centre lies inside the line's half width.
    const float half = std::max(0.5f, width / 2);
    const float strength = alpha * std::min(1.f, width); // hairlines fainter
    const int bx0 = std::max(area_.x0, int(std::floor(std::min(x0, x1) - half - 1))), bx1 = std::min(area_.x1, int(std::ceil(std::max(x0, x1) + half + 1)));
    const int by0 = std::max(area_.y0, int(std::floor(std::min(y0, y1) - half - 1))), by1 = std::min(area_.y1, int(std::ceil(std::max(y0, y1) + half + 1)));
    const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    for (int y = by0; y < by1; ++y)
        for (int x = bx0; x < bx1; ++x) {
            const float px = float(x) + 0.5f - x0, py = float(y) + 0.5f - y0;
            const float t = len2 > 0 ? std::clamp((px * dx + py * dy) / len2, 0.f, 1.f) : 0.f;
            const float ex = px - dx * t, ey = py - dy * t;
            const float cover = std::clamp(half + 0.5f - std::sqrt(ex * ex + ey * ey), 0.f, 1.f);
            if (cover > 0)
                Blend(x, y, cover * strength, c);
        }
}

void ArtStroke::Line(float x0, float y0, float x1, float y1, float width, float alpha, Rgba c)
{
    // Mirror Edit and Wrap Around Edit copies, as the paint brush's dabs.
    for (const DabCopy& copy : DabCopies((x0 + x1) / 2, (y0 + y1) / 2, doc_.Width(), doc_.Height()))
        LineOnce(copy.X(x0, doc_.Width()), copy.Y(y0), copy.X(x1, doc_.Width()), copy.Y(y1), width, alpha, c);
}

void ArtStroke::Dot(float cx, float cy, float radius, float alpha, Rgba c)
{
    for (const DabCopy& copy : DabCopies(cx, cy, doc_.Width(), doc_.Height())) {
        const float x0 = copy.X(cx, doc_.Width()), y0 = copy.Y(cy);
        const int bx0 = std::max(area_.x0, int(std::floor(x0 - radius - 1))), bx1 = std::min(area_.x1, int(std::ceil(x0 + radius + 1)));
        const int by0 = std::max(area_.y0, int(std::floor(y0 - radius - 1))), by1 = std::min(area_.y1, int(std::ceil(y0 + radius + 1)));
        for (int y = by0; y < by1; ++y)
            for (int x = bx0; x < bx1; ++x) {
                const float cover = std::clamp(radius + 0.5f - std::hypot(float(x) + 0.5f - x0, float(y) + 0.5f - y0), 0.f, 1.f);
                if (cover > 0)
                    Blend(x, y, cover * alpha, c);
            }
    }
}

void ArtStroke::Quad(const std::array<PointF, 4>& q, Rgba fill, Rgba edge, float alpha)
{
    for (const DabCopy& copy : DabCopies((q[0].x + q[2].x) / 2, (q[0].y + q[2].y) / 2, doc_.Width(), doc_.Height())) {
        std::array<PointF, 4> c;
        for (size_t i = 0; i < 4; ++i)
            c[i] = {copy.X(q[i].x, doc_.Width()), copy.Y(q[i].y)};
        float minX = c[0].x, maxX = c[0].x, minY = c[0].y, maxY = c[0].y;
        for (const PointF& p : c) {
            minX = std::min(minX, p.x), maxX = std::max(maxX, p.x), minY = std::min(minY, p.y), maxY = std::max(maxY, p.y);
        }
        // Inside: on the same side of every edge (the quad is convex).
        for (int y = std::max(area_.y0, int(std::floor(minY))); y < std::min(area_.y1, int(std::ceil(maxY)) + 1); ++y)
            for (int x = std::max(area_.x0, int(std::floor(minX))); x < std::min(area_.x1, int(std::ceil(maxX)) + 1); ++x) {
                const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                int sign = 0;
                bool inside = true;
                for (size_t i = 0; i < 4 && inside; ++i) {
                    const PointF a = c[i], b = c[(i + 1) % 4];
                    const float cross = (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
                    const int s = cross > 0 ? 1 : cross < 0 ? -1 : 0;
                    if (s != 0) {
                        if (sign == 0)
                            sign = s;
                        else if (s != sign)
                            inside = false;
                    }
                }
                if (inside)
                    Blend(x, y, alpha, fill, true);
            }
        for (size_t i = 0; i < 4; ++i)
            LineOnce(c[i].x, c[i].y, c[(i + 1) % 4].x, c[(i + 1) % 4].y, 1, alpha, edge);
    }
}

void ArtStroke::MoveTo(float x, float y)
{
    last_ = target_ = {x, y};
    points_.assign(1, last_);
    const float size = float(s_.size);
    switch (s_.kind) {
    case ArtBrushKind::Ribbon:
        // 50 followers on springs, each a little looser than the next.
        ribbon_.clear();
        for (int i = 0; i < 50; ++i)
            ribbon_.push_back({x, y, 0, 0, 0.6f + Rand() * 0.2f});
        break;
    case ArtBrushKind::Ink: {
        // A bundle of tips within half the size of the pointer.
        inkTips_.clear();
        const int tips = s_.size / 5 + 12;
        for (int i = 0; i < tips; ++i) {
            const float a = Rand() * 2 * std::numbers::pi_v<float>, r = std::sqrt(Rand()) * size / 2;
            inkTips_.push_back({std::cos(a) * r, std::sin(a) * r});
        }
        break;
    }
    case ArtBrushKind::Marker:
        cover_.assign(size_t(doc_.Width()) * doc_.Height(), 0);
        LineTo(x, y);
        break;
    case ArtBrushKind::Crayon:
    case ArtBrushKind::Spray:
        LineTo(x, y);
        break;
    default:
        break;
    }
    Flush();
}

void ArtStroke::LineTo(float x, float y)
{
    const PointF p{x, y};
    const float a = alpha_, s2 = scale_ * scale_, size = float(s_.size);
    const Rgba c = s_.color;
    // Lines to the earlier points within 'reach2' (squared), kept by chance the nearer they are.
    auto neighbours = [&](float reach2, auto&& draw) {
        for (const PointF& q : points_) {
            const float dx = q.x - p.x, dy = q.y - p.y, d2 = dx * dx + dy * dy;
            if (d2 < reach2)
                draw(q, dx, dy, d2);
        }
    };
    switch (s_.kind) {
    case ArtBrushKind::Sketchy:
        Line(last_.x, last_.y, x, y, 1, 0.12f * a, c);
        neighbours(4000 * s2, [&](PointF q, float dx, float dy, float d2) {
            if (Rand() > d2 / (4000 * s2))
                Line(p.x + dx * 0.3f, p.y + dy * 0.3f, q.x - dx * 0.3f, q.y - dy * 0.3f, 1, 0.08f * a, c);
        });
        break;
    case ArtBrushKind::Shaded:
        neighbours(1000 * s2, [&](PointF q, float, float, float d2) { Line(p.x, p.y, q.x, q.y, 1, (1 - d2 / (1000 * s2)) * 0.12f * a, c); });
        break;
    case ArtBrushKind::Fur:
        Line(last_.x, last_.y, x, y, 1, 0.1f * a, c);
        neighbours(2000 * s2, [&](PointF, float dx, float dy, float d2) {
            if (Rand() > d2 / (2000 * s2))
                Line(p.x + dx * 0.5f, p.y + dy * 0.5f, p.x - dx * 0.5f, p.y - dy * 0.5f, 1, 0.1f * a, c);
        });
        break;
    case ArtBrushKind::LongFur:
        neighbours(4000 * s2, [&](PointF q, float dx, float dy, float d2) {
            if (Rand() > d2 / (4000 * s2)) {
                const float k = -Rand();
                Line(q.x + dx * k, q.y + dy * k, q.x - dx * k + Rand() * 2, q.y - dy * k + Rand() * 2, 1, 0.08f * a, c);
            }
        });
        break;
    case ArtBrushKind::Web:
        Line(last_.x, last_.y, x, y, 1, 0.5f * a, c);
        neighbours(2500 * s2, [&](PointF q, float, float, float) {
            if (Rand() > 0.9f)
                Line(p.x, p.y, q.x, q.y, 1, 0.12f * a, c);
        });
        break;
    case ArtBrushKind::Ribbon:
        target_ = p;
        Tick(1.0 / 60);
        break;
    case ArtBrushKind::Squares: {
        // A square across the way the pointer moved, as big as the move (times the size).
        const float dx = (x - last_.x) * scale_, dy = (y - last_.y) * scale_;
        const float px = -dy, py = dx; // turned a quarter
        Quad({PointF{last_.x - px, last_.y - py}, PointF{last_.x + px, last_.y + py}, PointF{x + px, y + py}, PointF{x - px, y - py}}, s_.fill, c, a);
        break;
    }
    case ArtBrushKind::Crayon: {
        // Waxy grains scattered across the width, every few pixels along the way.
        const float len = std::hypot(x - last_.x, y - last_.y), step = std::max(1.f, size / 4);
        for (float t = 0; t <= len; t += step) {
            const float k = len > 0 ? t / len : 0, cx = last_.x + (x - last_.x) * k, cy = last_.y + (y - last_.y) * k;
            const int grains = int(size * 1.2f) + 2;
            for (int i = 0; i < grains; ++i) {
                const float ang = Rand() * 2 * std::numbers::pi_v<float>, r = std::sqrt(Rand()) * size / 2;
                Dot(cx + std::cos(ang) * r, cy + std::sin(ang) * r, 0.5f + Rand() * 0.7f, (0.25f + Rand() * 0.25f) * a, c);
            }
        }
        break;
    }
    case ArtBrushKind::Ink: {
        // Thinner the faster the pen moves; a fast flick throws a few splashes.
        const float speed = std::hypot(x - last_.x, y - last_.y);
        const float per = std::clamp(8 / (speed + 2), 0.15f, 1.f);
        for (const PointF& tip : inkTips_)
            Line(last_.x + tip.x, last_.y + tip.y, x + tip.x, y + tip.y, std::max(0.6f, scale_ * 1.4f * per * (0.6f + Rand() * 0.8f)), 0.9f * a, c);
        if (speed > 30 * std::max(1.f, scale_ / 2) && Rand() < 0.5f)
            for (int i = int(Rand() * 6); i >= 0; --i) {
                const float ang = Rand() * 2 * std::numbers::pi_v<float>, r = Rand() * size * 3;
                Dot(x + std::cos(ang) * r, y + std::sin(ang) * r, Rand() * size * 0.3f + 0.5f, a, c);
            }
        break;
    }
    case ArtBrushKind::Marker: {
        // A flat felt nib at 45 degrees: parallel lines across it, translucent, darker where they overlap.
        const int n = std::max(1, s_.size / 4);
        for (int i = -n; i <= n; ++i) {
            const float o = float(i) * 0.5f;
            Line(last_.x + o, last_.y - o, x + o, y - o, 2.2f, 0.65f * a, c);
        }
        break;
    }
    case ArtBrushKind::Spray: {
        const float len = std::hypot(x - last_.x, y - last_.y), step = std::max(1.f, size / 2);
        for (float t = 0; t <= len; t += step) {
            const float k = len > 0 ? t / len : 0;
            target_ = {last_.x + (x - last_.x) * k, last_.y + (y - last_.y) * k};
            sprayTime_ += 1.0 / 30;
            Tick(0);
        }
        break;
    }
    }
    last_ = p;
    target_ = p;
    points_.push_back(p);
    Flush();
}

void ArtStroke::Tick(double seconds)
{
    const float a = alpha_;
    if (s_.kind == ArtBrushKind::Ribbon) {
        // Each follower pulled towards the pointer, overshooting and settling, at 60 steps a second.
        sprayTime_ += seconds;
        for (; sprayTime_ >= 1.0 / 60; sprayTime_ -= 1.0 / 60)
            for (Follower& f : ribbon_) {
                f.vx = (f.vx + (f.x - target_.x) * 0.1f) * f.ease;
                f.vy = (f.vy + (f.y - target_.y) * 0.1f) * f.ease;
                const float nx = f.x - f.vx, ny = f.y - f.vy;
                Line(f.x, f.y, nx, ny, std::max(1.f, scale_ * 0.5f), 0.08f * a, s_.color);
                f.x = nx;
                f.y = ny;
            }
    } else if (s_.kind == ArtBrushKind::Spray) {
        // Fine droplets on a bell curve round the nozzle, 30 bursts a second.
        sprayTime_ += seconds;
        const float sigma = float(s_.size) / 2;
        std::normal_distribution<float> spread(0.f, sigma);
        for (; sprayTime_ >= 1.0 / 30; sprayTime_ -= 1.0 / 30)
            for (int i = 0, n = int(float(s_.size) * 1.5f) + 4; i < n; ++i)
                Dot(target_.x + spread(rng_), target_.y + spread(rng_), 0.4f + Rand() * 0.6f, 0.5f * a, s_.color);
    }
    Flush();
}

} // namespace pictur::doc
