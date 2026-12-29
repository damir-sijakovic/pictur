// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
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

// The Gradient Editor's description of a gradient, as Paint Shop Pro's: colour markers, each its own colour or
// the foreground or background colour, and transparency markers, each an opacity. Between a marker and the next
// is a midpoint (0..1 of the way) where the two mix half and half.
struct GradientMarker {
    enum class Source { Custom, Foreground, Background };
    float position = 0;    // 0..1
    float midpoint = 0.5f; // towards the next marker
    Source source = Source::Custom;
    Rgba color{0, 0, 0, 255}; // a Custom colour marker's colour
    int opacity = 100;        // a transparency marker's, percent
};

struct GradientDef {
    std::vector<GradientMarker> colors, alphas; // each sorted by position, at least one
    bool UsesColors() const;
    Rgba ColorAt(float position, Rgba foreground, Rgba background) const;
    int OpacityAt(float position) const; // percent
};

struct Gradient {
    std::string name;
    std::vector<GradientStop> stops; // sorted by position
    std::vector<GradientSegment> segments; // a .ggr preset's; empty for the others
    GradientDef def;  // for the Gradient Editor (a .ggr preset's: its segments as markers)
    std::string file; // the preset's file; empty for the colour gradients and the current gradient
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

// The stops of a Gradient Editor gradient with these colours.
Gradient BuildGradient(const std::string& name, const GradientDef& def, Rgba foreground, Rgba background);
// The Gradient Editor's markers for a gradient: a .ggr's RGB segments as markers at their ends (those following the
// colours too; a curved segment's bend only approximately); hue-turning ones, and gradients of plain stops, as one
// colour marker per stop.
GradientDef DefFromGradient(const Gradient& gradient);

// Pictur's gradient files (.gradient), the Gradient Editor's markers as text:
//   name NAME
//   color POSITION MIDPOINT foreground|background|#rrggbb   (positions and midpoints in percent)
//   alpha POSITION MIDPOINT OPACITY
std::string WriteGradientDef(const std::string& name, const GradientDef& def);
bool ReadGradientDef(const std::string& text, std::string& name, GradientDef& def);
// Paint Shop Pro 7 gradients (.jgd) and Photoshop's of the same age (.grd, version 3): "8BGR", a version, the
// gradient count, then per gradient its name (a length byte and the bytes), its colour stops (each a location
// 0..4096, a midpoint in percent, a colour model with four 16-bit components, and whether it is its own colour or
// the foreground or background colour) and its transparency stops (location, midpoint, opacity 0..255). The
// midpoint stored with a stop is the one between it and the stop before. Empty when the bytes are not one.
std::vector<std::pair<std::string, GradientDef>> ReadJascGradients(const std::string& bytes);
// A gradient as a GIMP gradient (.ggr) with these colours: the Gradient Editor's Export.
std::string WriteGgr(const Gradient& gradient, Rgba foreground, Rgba background);

// The gradient presets: every Pictur gradient (.gradient) and GIMP gradient (.ggr; skipped when a .gradient
// of the same name is there) in a folder, by name. Segment ends that follow the
// foreground or background colour start out in their stored colours (see Gradient::WithColors).
std::vector<Gradient> LoadGradients(const std::string& dir);
// From several folders, the first's gradients winning over later ones of the same name.
std::vector<Gradient> LoadGradients(const std::vector<std::string>& dirs);

} // namespace pictur::doc
