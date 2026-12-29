// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > 3D Effects > Glass: the shape (the selection, or the layer's own pixels) under a shiny, translucent glass
// coating. The glass's surface is a bevel (an exact Euclidean distance transform, Felzenszwalb and Huttenlocher 2004,
// shaped by a bevel profile); what lies under it is seen refracted by the surface's slope, tinted and coloured by the
// glass, darkened along the edge away from the light (inner shadow) and brightened on the far side by the light that
// passes through (caustic). Highlights are Blinn-Phong, stronger at grazing angles (Schlick's Fresnel); an optional
// reflection map is mirrored in the surface, and a drop shadow coloured by the glass falls behind it. Pictur's own.

#include "doc/Document.hpp"
#include "doc/Pattern.hpp"

#include <memory>
#include <vector>

namespace pictur::doc {

struct GlassSettings {
    // Bevel
    int width = 20;        // pixels
    int smoothness = 30;   // 0..100
    int roundCorners = 0;  // 0..100
    bool outside = false;  // the bevel outside the shape (else inside it)
    int profile = 0;       // a BevelProfile
    // Glass
    Rgba color{94, 230, 240, 255};
    int opacity = 20;      // 0..100: the glass colour over what is under it
    int tinting = 50;      // 0..100: what is under it multiplied by the glass colour
    int refraction = 60;   // 0..100: what is under it bent by the surface
    int innerShadow = 60;  // 0..100
    int caustic = 40;      // 0..100: light through the glass gathering on the far side
    // Lighting
    int direction = 315, inclination = 50; // degrees clockwise from the top; up from the page
    int highlight = 75, highlightSize = 60;
    Rgba highlightColor{255, 255, 255, 255};
    // Drop shadow
    int shadowOpacity = 60; // 0..100
    int shadowOffset = 8;   // pixels, away from the light
    int shadowGlow = 20;    // 0..100: the shadow coloured by the light through the glass
    // Reflection
    std::shared_ptr<const PatternImage> reflection; // none when null
    int reflectionBlur = 10;     // 0..100
    int reflectionStrength = 30; // 0..100
};

// Pictur's built-in reflection maps (drawn, not images): Sky, Studio, Sunset, Window.
constexpr int kGlassMaps = 4;
const char* GlassMapName(int index);
std::shared_ptr<const PatternImage> GlassMap(int index);

// Pictur's ready-made glasses (the reflection map is one of the built-in ones, or none: -1).
constexpr int kGlassPresets = 10;
const char* GlassPresetName(int index);
GlassSettings GlassPreset(int index, int* map = nullptr);

// On a buffer: 'shape' (255 inside) becomes glass.
void Glass(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const GlassSettings& s);
// On the current layer: the selection as the shape (else the layer's pixels); the shadow reaches outside it.
IRect GlassLayer(Document& doc, const std::vector<Rgba>& original, const GlassSettings& s);

} // namespace pictur::doc
