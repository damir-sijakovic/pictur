#pragma once
// Gradient styles, as in Paint Shop Pro 7. Measured on PSP 7 (flood fills of a 300x300 image):
//  - Linear: the gradient spans the area's bounding box along the angle (0 puts the first colour at the
//    bottom, angles turn clockwise), so opposite corners get the two ends exactly;
//  - Rectangular: square distance from the centre, scaled per axis to the farthest edge;
//  - Sunburst: distance from the centre, scaled to the farthest corner;
//  - Radial: sweeps clockwise from straight up around the centre;
//  - Repeats n bounces n + 1 times, keeping the first colour at the same end; Invert swaps the ends.
// Colours come from a 256-entry table; the result matches PSP within one level.

#include "doc/PaintSource.hpp"

#include <array>
#include <string>
#include <vector>

namespace pictur::doc {

struct GradientStop {
    float position = 0; // 0..1 from the gradient's first colour to its last
    Rgba color;
};

struct Gradient {
    std::string name;
    std::vector<GradientStop> stops; // sorted by position
    Rgba At(float position) const;
};

enum class GradientStyle { Linear, Rectangular, Sunburst, Radial };

struct GradientSettings {
    GradientStyle style = GradientStyle::Linear;
    int angle = 0;     // Linear only, degrees clockwise
    int repeats = 0;   // 0..999
    int centerX = 50;  // percent of the area (not Linear)
    int centerY = 50;
    bool invert = false;
};

class GradientFill final : public PaintSource {
public:
    // area: the region the gradient spans (the selection's bounds, or the whole image).
    GradientFill(const Gradient& gradient, const GradientSettings& settings, const IRect& area);
    Rgba At(int x, int y) const override;

    // Position along the gradient (0 = first colour) at a point, before the colour lookup.
    float PositionAt(float x, float y) const;

private:
    GradientSettings settings_;
    std::array<Rgba, 256> table_;
    float cx_ = 0, cy_ = 0;            // centre (image pixels)
    float dirX_ = 0, dirY_ = 1, halfLength_ = 1; // Linear
    float halfW_ = 1, halfH_ = 1;      // Rectangular
    float radius_ = 1;                 // Sunburst
};

// The gradients built from the current colours, as in PSP: "Foreground-Background", "Fading Foreground",
// "Fading Background".
Gradient ColorGradient(int which, Rgba foreground, Rgba background);

// Reads gradient definitions: one per line, "Name | position:#rrggbb[aa] position:#rrggbb[aa] ...".
std::vector<Gradient> ParseGradients(const std::string& text);

} // namespace pictur::doc
