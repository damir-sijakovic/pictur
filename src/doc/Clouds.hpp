// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Illumination Effects > Cloud Generator: the "CSS 3-D clouds" look, as a still picture. Clouds are clusters
// of a cloud-puff image placed in 3-D: each cloud somewhere in a 512 x 512 world laid over the area, its puffs scattered
// around it, each turned and sized at random, seen in perspective and drawn back to front. The puff image is any image
// in the clouds folder.

#include "doc/Document.hpp"
#include "doc/Pattern.hpp"

#include <memory>
#include <vector>

namespace pictur::doc {

struct CloudSettings {
    std::shared_ptr<const PatternImage> image; // the puff
    int clouds = 5;
    int puffsMin = 5, puffsMax = 15; // puffs in a cloud
    int size = 100;        // percent: a puff's size (100: 256 of the 512 world)
    int spread = 20;       // percent: how far a cloud's puffs lie from its middle (of half the world)
    int scaleMin = 25, scaleMax = 125; // percent: each puff's random size
    int depth = 100;       // world units: puffs lie this far in front of and behind their cloud
    int perspective = 400; // world units: the eye's distance (smaller: stronger perspective)
    int puffOpacity = 80;  // percent
    int opacity = 100;     // percent: all the clouds together
    unsigned seed = 1;
};

// On a buffer: clouds over 'area' (only where 'mask' is set, when it is not empty).
void Clouds(std::vector<Rgba>& px, int width, int height, const IRect& area, const std::vector<uint8_t>& mask, const CloudSettings& s);
// On the current layer: over the selection's box (only inside the selection), else the whole layer.
IRect CloudsLayer(Document& doc, const std::vector<Rgba>& original, const CloudSettings& s);

} // namespace pictur::doc
