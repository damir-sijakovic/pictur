// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Illumination Effects > Gradient Glow: a glow coloured by a gradient around the shape (the selection, or
// the layer's own pixels): outward from its edge, inward, or both ways across it. The gradient runs from the edge (0)
// to the glow's radius (1), each stop a colour and an opacity. The distance from the edge comes from an exact
// Euclidean distance transform (Felzenszwalb and Huttenlocher, 2004) on both sides of the outline; blurring it
// rounds the corners, and displacing it by value noise makes the glow lumpy. Pictur's own.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct GlowStop {
    float position = 0;               // 0 at the edge .. 1 at the radius
    Rgba color{255, 255, 255, 255};   // its alpha is the stop's opacity
};

// The gradient's colour (and opacity) at t (0..1): straight between the stops, the ends held beyond them.
Rgba EvaluateGlow(const std::vector<GlowStop>& stops, float t);

struct GradientGlowSettings {
    int type = 0;            // 0 outside the shape, 1 inside it, 2 both ways
    bool keepInside = true;  // the shape's own pixels stay on top (Outside and Both)
    int radius = 20;         // pixels
    int softenCorners = 30;  // 0..100
    int opacity = 100;       // 0..100
    int blend = 0;           // 0 normal, 1 screen, 2 add: how the glow goes onto what is there
    int distortion = 0;      // 0..100: lumps in the glow
    int lumpSize = 40;       // 0..100
    unsigned seed = 1;
    std::vector<GlowStop> stops{{0, {255, 240, 160, 255}}, {0.35f, {255, 176, 48, 200}}, {1, {255, 64, 0, 0}}};
};

// Pictur's ready-made glows.
constexpr int kGlowPresets = 12;
const char* GlowPresetName(int index);
GradientGlowSettings GlowPreset(int index);

// On a buffer: 'shape' (255 inside) glows.
void GradientGlow(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const GradientGlowSettings& s);
// On the current layer: the selection as the shape (else the layer's pixels); the glow reaches outside it.
IRect GradientGlowLayer(Document& doc, const std::vector<Rgba>& original, const GradientGlowSettings& s);

} // namespace pictur::doc
