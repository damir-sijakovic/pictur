// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#pragma once
// Effects > Illumination Effects > Landscape Generator: an alien landscape: a sky, stars, suns with glows, meteors and
// seven layers of mountains fading into the sky. A port of Frank Force's parallax alien landscape generator (2021,
// https://www.fxhash.xyz/generative/1431), from its public CodePen (CodePen's public pens are MIT licensed). The
// drawing follows his code step by step (its random numbers too, so a seed is a scene); his animation's first frame,
// as a still. Drawn at the image's own size, the pen's 1920 x 1080 canvas scaled to cover it.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct LandscapeSettings {
    unsigned seed = 1;
    bool stars = true, suns = true, meteors = true, mountains = true;
};

// On a buffer: the landscape over 'area' (only where 'mask' is set, when it is not empty).
void Landscape(std::vector<Rgba>& px, int width, int height, const IRect& area, const std::vector<uint8_t>& mask, const LandscapeSettings& s);
// On the current layer: over the selection's box (only inside the selection), else the whole layer.
IRect LandscapeLayer(Document& doc, const std::vector<Rgba>& original, const LandscapeSettings& s);

} // namespace pictur::doc
