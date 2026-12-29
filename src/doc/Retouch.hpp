// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Retouch tool: brush strokes that adjust the pixels under the brush instead of painting a colour.
// The effects were measured on Paint Shop Pro 7 (one dab at opacity 100 and 50 on known test images).

#include "doc/Paint.hpp"

#include <vector>

namespace pictur::doc {

// Retouch modes, in PSP's order.
enum class RetouchMode {
    LightenRgb,
    DarkenRgb,
    Soften,
    Sharpen,
    Emboss,
    Smudge,
    Push,
    Dodge,
    Burn,
    SaturationUp,
    SaturationDown,
    LightnessUp,
    LightnessDown,
    HueUp,
    HueDown,
    SaturationToTarget,
    LightnessToTarget,
    HueToTarget,
    ColorToTarget,
    OpacityUp, // the layer's own transparency: more or less opaque (not on fully transparent pixels)
    OpacityDown,
};
constexpr int kRetouchModeCount = 21;
const char* RetouchModeName(RetouchMode mode);

class RetouchStroke {
public:
    // target: the foreground colour, used by the "to target" modes. sampleMerged reads the visible
    // image (all layers) instead of the current layer; the result is always written to the current layer.
    RetouchStroke(Document& doc, const BrushSettings& brush, RetouchMode mode, Rgba target, bool sampleMerged);

    void MoveTo(float x, float y);
    void LineTo(float x, float y);

    IRect Changed() const { return changed_; }

private:
    void Dab(float x, float y);
    void DabAt(float x, float y, size_t copy); // one dab, where it is; copy: which of the Mirror/Wrap copies
    Rgba Source(int x, int y);
    // Copies the tip-sized area at the dab's top-left corner into a copy's carried pixels (Smudge and Push carry
    // them along).
    void Pick(int left, int top, size_t copy);

    Document& doc_;
    BrushSettings brush_;
    RetouchMode mode_;
    Rgba target_;
    bool sampleMerged_;
    BrushTip tip_;
    IRect area_;
    IRect changed_;
    float lastX_ = 0, lastY_ = 0;
    float carry_ = 0;
    bool first_ = true;
    std::vector<std::vector<Rgba>> carried_; // Smudge/Push: pixels carried by the brush, each Mirror/Wrap copy its own
    std::vector<Rgba> source_;  // filter modes: the dab area (plus a 1 pixel border) before the dab
};

} // namespace pictur::doc
