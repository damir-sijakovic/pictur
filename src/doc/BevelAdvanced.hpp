// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > 3D Effects > Bevel Advanced: a bevel shaped by an editable cross-section (profile), inside or outside the
// shape, with rounded corners, a bumpy surface (pits, lumps, rough), darkened deep areas and coloured light. The
// distance from the shape's edge comes from an exact Euclidean distance transform (Felzenszwalb and Huttenlocher,
// "Distance Transforms of Sampled Functions", 2004); the profile turns it into height, which is smoothed and lit
// (Lambert diffuse, Blinn-Phong highlight). Pictur's own.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

// A point of the profile: x from the bevel's inner end (0) to its outer edge (1), y its height (0..1). A sharp point
// meets its neighbours in straight lines; the others are joined by a smooth curve.
struct ProfilePoint {
    float x = 0, y = 0;
    bool sharp = false;
};

constexpr int kBevelProfiles = 11;
const char* BevelProfileName(int index);
std::vector<ProfilePoint> BevelProfile(int index);
// The profile's height (0..1) at x (0..1).
float EvaluateProfile(const std::vector<ProfilePoint>& profile, float x);

struct BevelAdvancedSettings {
    int width = 20;       // pixels
    int height = 50;      // 0..100
    int smoothness = 20;  // 0..100
    int roundCorners = 0; // 0..100
    bool outside = false; // the bevel outside the shape (else inside it)
    int darkenDeep = 30;  // 0..100
    bool shadeInterior = false;
    int surface = 0;      // 0 none, 1 pits, 2 lumps, 3 rough
    int bumpDepth = 50, bumpSize = 30;
    unsigned seed = 1;
    int direction = 315, inclination = 45; // degrees clockwise from the top; up from the page
    int highlight = 60, highlightSize = 40;
    Rgba highlightColor{255, 255, 255, 255}, shadowColor{0, 0, 0, 255};
    std::vector<ProfilePoint> profile = BevelProfile(0);
};

// On a buffer: 'shape' (255 inside) is bevelled.
void BevelAdvanced(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const BevelAdvancedSettings& s);
// On the current layer: the selection as the shape (else the layer's pixels).
IRect BevelAdvancedLayer(Document& doc, const std::vector<Rgba>& original, const BevelAdvancedSettings& s);

} // namespace pictur::doc
