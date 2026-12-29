// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Illumination Effects > Smoke: smoke rising from the shape (the selection, or the layer's own pixels).
// Not a fluid simulation: the shape is carried along the smoke's direction in many steps, each step blurred more,
// spread wider (the column's V), swayed sideways and fainter, and the steps added up as density (Beer-Lambert). The
// density is then churned by noise (domain warping) and textured, stretched along the flow for wisps or puffy for
// billows, lit by the slope of the density and darkened at the thin edges (soot). Pictur's own.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct SmokeSettings {
    int type = 0;           // 0 wispy, 1 billowing
    int direction = 0;      // where it goes, degrees clockwise from the top
    int length = 150;       // pixels
    int puffSize = 30;      // pixels: the wisps' width, the billows' size
    int expansion = 30;     // 0..100: how the column widens
    int waver = 40;         // 0..100: how it meanders
    int roughness = 50;     // 0..100: how turbulent
    int opacity = 85;       // 0..100
    bool layered = false;   // a second, fainter smoke in front of the shape
    bool fromBottom = false; // the smoke covers the whole shape (else it leaves it)
    bool keepShape = true;  // the shape in front of the smoke, which rises from behind it
    unsigned seed = 1;
    Rgba color{225, 225, 225, 255};
    int soot = 30;          // 0..100
    int lightDirection = 315, lightStrength = 50;
    Rgba lightColor{255, 255, 255, 255};
};

// Pictur's ready-made smokes; sizes fitted to 'scale' (the shape's width, about).
constexpr int kSmokePresets = 10;
const char* SmokePresetName(int index);
SmokeSettings SmokePreset(int index, int scale);

// On a buffer: 'shape' (255 inside) smokes.
void Smoke(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const SmokeSettings& s);
// On the current layer: the selection as the shape (else the layer's pixels).
IRect SmokeLayer(Document& doc, const std::vector<Rgba>& original, const SmokeSettings& s);

} // namespace pictur::doc
