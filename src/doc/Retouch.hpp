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
};
constexpr int kRetouchModeCount = 19;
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
    void DabAt(float x, float y); // one dab, where it is
    Rgba Source(int x, int y);
    // Copies the tip-sized area at the dab's top-left corner (Smudge and Push carry it along).
    void Pick(int left, int top);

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
    std::vector<Rgba> carried_; // Smudge/Push: pixels carried by the brush
    std::vector<Rgba> source_;  // filter modes: the dab area (plus a 1 pixel border) before the dab
};

} // namespace pictur::doc
