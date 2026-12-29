// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > 3D Effects > Extrude: the shape (the selection, or the layer's own pixels) pushed out into a solid behind
// itself, as if pressed through a mould: copies of the shape stepped along a direction, shrinking toward the back
// with the taper, the frontmost covering each pixel giving its side face. The side faces are lit from a direction
// (Lambert diffuse and a Blinn-Phong highlight), the outline's ridges smoothed by blurring the shape first. The front
// face is left as it was.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct ExtrudeSettings {
    int direction = 45;  // degrees clockwise from the top: where the extrusion goes
    int depth = 40;      // pixels
    int taper = 10;      // 0..100: how much the back is smaller (100: to a point)
    int smoothness = 50; // 0..100: ridges in the outline smoothed away
    int sides = 0;       // 0: the colours at the shape's edge, 1: a solid colour, 2: edge colours fading into it
    Rgba color{176, 48, 48, 255};
    int light = 315;     // degrees clockwise from the top: where the light comes from
    int shine = 50;      // 0..100: highlights
    Rgba shineColor{255, 255, 255, 255};
    int shading = 50;    // 0..100: how dark the sides away from the light are
    int depthFade = 30;  // 0..100: how much darker the back is than the front
};

// On a buffer: 'shape' (255 inside) is what is extruded; the extrusion is drawn behind it.
void Extrude(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const ExtrudeSettings& s);
// On the current layer: the selection as the shape (else the layer's pixels); the extrusion may reach outside it.
IRect ExtrudeLayer(Document& doc, const std::vector<Rgba>& original, const ExtrudeSettings& s);

} // namespace pictur::doc
