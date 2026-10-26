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

// One segment of a GIMP gradient (.ggr), kept so the stops can be made again when an end follows the
// foreground or background colour.
struct GradientSegment {
    // Where an end's colour comes from (GIMP's numbers): its own, or the current colours, solid or clear.
    enum class Source { Fixed, Foreground, ForegroundClear, Background, BackgroundClear };
    float left = 0, middle = 0.5f, right = 1;
    float colors[2][4] = {}; // RGBA 0..1 of each end
    int blending = 0;        // linear, curved, sine, sphere increasing, sphere decreasing, step
    int coloring = 0;        // RGB, HSV counter-clockwise, HSV clockwise
    Source sources[2] = {Source::Fixed, Source::Fixed};
};

struct Gradient {
    std::string name;
    std::vector<GradientStop> stops; // sorted by position
    std::vector<GradientSegment> segments; // a .ggr preset's; empty for the others
    Rgba At(float position) const;
    // True when a segment end follows the foreground or background colour.
    bool UsesColors() const;
    // The gradient with its stops made from these colours (unchanged when it does not use them).
    Gradient WithColors(Rgba foreground, Rgba background) const;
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

// The gradient presets: every GIMP gradient (.ggr) in a folder, by name. Segment ends that follow the
// foreground or background colour start out in their stored colours (see Gradient::WithColors).
std::vector<Gradient> LoadGradients(const std::string& dir);

} // namespace pictur::doc
