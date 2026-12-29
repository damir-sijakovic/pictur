// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/InkBrush.hpp"

#include <algorithm>
#include <cmath>

namespace pictur::doc {

namespace {
// Atrament's constants (its units are screen pixels).
constexpr float kMinLineThickness = 2, kLineThicknessRange = 98;
constexpr float kThicknessIncrement = 0.25f;
constexpr float kMinSmoothingFactor = 0.87f;
constexpr float kWeightSpread = 30;
} // namespace

InkStroke::InkStroke(Document& doc, const InkSettings& s) : doc_(doc), s_(s), before_(doc.EditSnapshot())
{
    s_.weight = std::max(0.5f, s_.weight);
    s_.zoom = std::max(0.01f, s_.zoom);
    if (before_.size() != doc.Current().px.size())
        before_ = doc.Current().px;
    cover_.assign(before_.size(), 0);
    thickness_ = s_.weight;
}

void InkStroke::MoveTo(float x, float y)
{
    mouseX_ = prevX_ = x;
    mouseY_ = prevY_ = y;
    thickness_ = s_.weight;
    moved_ = false;
}

void InkStroke::LineTo(float x, float y)
{
    mouseX_ = x;
    mouseY_ = y;
    // The pen moves only part of the way to the mouse: the further the mouse went, the more it lags (smoother).
    const float z = s_.zoom;
    const float dist = std::hypot(x - prevX_, y - prevY_) * z;
    const float smoothing = std::min(kMinSmoothingFactor, s_.smoothing + (dist - 60) / 3000);
    const float px = x - (x - prevX_) * smoothing, py = y - (y - prevY_) * smoothing;
    // Adaptive stroke: the thickness creeps towards one set by how far the pen moved (more ink when faster).
    if (s_.adaptive) {
        const float moved = std::hypot(px - prevX_, py - prevY_) * z;
        const float ratio = (moved - kMinLineThickness) / kLineThicknessRange;
        const float target = ratio * (kWeightSpread / z) + s_.weight;
        if (thickness_ > target)
            thickness_ -= kThicknessIncrement / z;
        else if (thickness_ < target)
            thickness_ += kThicknessIncrement / z;
        thickness_ = std::max(0.5f, thickness_);
    } else {
        thickness_ = s_.weight;
    }
    Segment(prevX_, prevY_, px, py, thickness_);
    prevX_ = px;
    prevY_ = py;
    moved_ = true;
}

void InkStroke::Finish()
{
    // As Atrament on release: one more step towards the mouse (a click without moving leaves a dot).
    if (!moved_)
        Segment(prevX_, prevY_, prevX_, prevY_, thickness_);
    else
        LineTo(mouseX_, mouseY_);
}

void InkStroke::Segment(float x0, float y0, float x1, float y1, float thickness)
{
    // A round-ended line (a capsule) with soft edges: each pixel's coverage from its distance to the segment.
    const float r = thickness / 2;
    const IRect box = IRect{int(std::floor(std::min(x0, x1) - r - 1)), int(std::floor(std::min(y0, y1) - r - 1)), int(std::ceil(std::max(x0, x1) + r + 1)),
        int(std::ceil(std::max(y0, y1) + r + 1))}
                          .Intersect(doc_.EditArea());
    if (box.Empty())
        return;
    const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    const float thin = std::min(1.f, thickness); // a line thinner than a pixel is fainter instead
    Layer& layer = doc_.Current();
    const int w = doc_.Width();
    const bool selection = doc_.HasSelection();
    const float opacity = float(std::clamp(s_.opacity, 0, 100)) / 100;
    const Rgba c = s_.color;
    for (int y = box.y0; y < box.y1; ++y)
        for (int x = box.x0; x < box.x1; ++x) {
            const float cx = float(x) + 0.5f, cy = float(y) + 0.5f;
            const float t = len2 > 0 ? std::clamp(((cx - x0) * dx + (cy - y0) * dy) / len2, 0.f, 1.f) : 0.f;
            const float d = std::hypot(cx - (x0 + dx * t), cy - (y0 + dy * t));
            const float cov = std::clamp(r + 0.5f - d, 0.f, 1.f) * thin;
            const size_t i = size_t(y) * w + x;
            const uint8_t c8 = uint8_t(std::lround(cov * 255));
            // Each pixel as the strongest the stroke gave it, from the layer as it was: no beads where segments overlap.
            if (c8 <= cover_[i])
                continue;
            cover_[i] = c8;
            const float k = c8 / 255.f * opacity * (selection ? doc_.SelectionAt(x, y) / 255.f : 1.f);
            const Rgba b = before_[i];
            Rgba& out = layer.px[i];
            if (s_.erase) {
                out = {b.r, b.g, b.b, uint8_t(std::lround(b.a * (1 - k)))};
                continue;
            }
            if (layer.lockAlpha) {
                if (b.a == 0)
                    continue;
                auto ch = [k](uint8_t s, uint8_t d0) { return uint8_t(std::lround(d0 + (s - d0) * k)); };
                out = {ch(c.r, b.r), ch(c.g, b.g), ch(c.b, b.b), b.a};
                continue;
            }
            const float ba = b.a / 255.f, oa = k + ba * (1 - k);
            if (oa <= 0)
                continue;
            auto ch = [&](uint8_t s, uint8_t d0) { return uint8_t(std::lround((s * k + d0 * ba * (1 - k)) / oa)); };
            out = {ch(c.r, b.r), ch(c.g, b.g), ch(c.b, b.b), layer.background ? uint8_t(255) : uint8_t(std::lround(oa * 255))};
        }
    changed_ = changed_.Union(box);
    doc_.Invalidate(box);
}

} // namespace pictur::doc
