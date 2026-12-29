// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Texture Effects > Wood: sawn wood painted onto the layer (inside the selection, if there is one). The
// board is a flat cut through a log: a pixel's growth ring comes from its distance to the trunk's middle line, which
// tilts against the cut (Cut offset: from straight stripes to arches and long ellipses). Noise stretched along the
// grain makes the rings wavy; each ring darkens from the pulp colour to the bark colour. Knots push the rings round
// themselves and have small rings of their own; fine pores and longer streaks run along the wood, and soft mottling
// varies its colour. Panels cut it into boards, each its own piece of wood (from its own place in the log, worked out
// in the board's own coordinates), with darkened seams. Seamless Tile makes the picture repeat: with boards exactly (the
// boards sized to fit a whole number across and along), without them by fading each edge into the opposite one; the
// grain's direction then keeps to the nearest right angle. Pictur's own.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct WoodSettings {
    float ringThickness = 14;  // pixels between growth rings
    int cutOffset = 60;        // 0..100: sawn along the trunk (stripes) .. across it (arches, ellipses)
    Rgba pulp{240, 205, 150, 255}, bark{205, 135, 75, 255};
    int variation = 30;        // 0..100: how wavy the rings are
    int roughness = 15;        // 0..100: how jagged the waves
    int contrast = 25;         // 0..100: bright edges at the start of each ring
    int orientation = 90;      // degrees: the grain's direction (0 across, 90 up and down)
    int knots = 0;             // 0..10
    float knotSize = 14;       // pixels
    int grainSize = 40, grainAspect = 6, grainDensity = 35, grainOpacity = 50; // 0..100, aspect 1..20
    bool panels = false;
    float boardLength = 240, boardWidth = 48; // pixels
    int darkenSeams = 40;      // 0..100
    int boardVariation = 40;   // 0..100: how much the boards' colours differ
    bool tile = false;         // seamless: repeats across and down
    int style = 0;             // 0 classic (bold rings), 1 natural (calm rings, fine pores, mottling: laminate-like)
    unsigned seed = 1;
};

// Pictur's ready-made woods.
constexpr int kWoodPresets = 18;
const char* WoodPresetName(int index);
WoodSettings WoodPreset(int index);

// On a buffer: wood over 'area' (only where 'mask' is set, when it is not empty). 'scale' sizes the pixel settings
// (the previews show the area smaller).
void Wood(std::vector<Rgba>& px, int width, int height, const IRect& area, const std::vector<uint8_t>& mask, const WoodSettings& s, float scale = 1);
// On the current layer: over the selection's box (only inside the selection), else the whole layer.
IRect WoodLayer(Document& doc, const std::vector<Rgba>& original, const WoodSettings& s);

} // namespace pictur::doc
