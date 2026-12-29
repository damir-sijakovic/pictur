// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Illumination Effects (Sunburst, Lights), with PSP 7's settings. Pictur's own methods: light added with a
// screen blend (Sunburst) or multiplied in (Lights), from Gaussian and inverse-square falloffs, value-noise rays and
// spotlight cones (as in OpenGL's fixed-function spotlights). Alpha is left as it was.

#include "doc/Document.hpp"

#include <array>
#include <vector>

namespace pictur::doc {

// Sunburst: a light spot at (x, y) percent of the size (0..100), 'spot' (0..100) bright, with rays of 'rayDensity'
// (1..100) and 'rayBrightness' (0..100), and lens-flare circles of 'circleBrightness' (0..100), in 'color'.
struct SunburstSettings {
    int x = 27, y = 17;
    int spot = 80, rayDensity = 25, rayBrightness = 50, circleBrightness = 100;
    Rgba color{255, 255, 255, 255};
};
void Sunburst(std::vector<Rgba>& px, int width, int height, const SunburstSettings& s);

// Lights: the picture darkened by 'darkness' (0..100), lit again by up to five spotlights. Each stands at (x, y)
// percent of the half size from the middle (-100..100), points 'direction' degrees (clockwise from the top), its
// beam 'cone' degrees either side (1..89) with edges 'smoothness' (0..100) soft, reaching 'scale' (1..100) tenths of
// half the image's diagonal; 'asymmetry' (0..1000, 500 even) makes it reach further (more) or less far along its
// direction than across. 'intensity' 0..100.
struct LightSource {
    bool on = false;
    Rgba color{200, 200, 200, 255};
    int intensity = 40, direction = 155, x = -70, y = -70;
    int scale = 10, cone = 45, smoothness = 28, asymmetry = 500;
};
using LightSet = std::array<LightSource, 5>;
void Lights(std::vector<Rgba>& px, int width, int height, int darkness, const LightSet& lights);

} // namespace pictur::doc
