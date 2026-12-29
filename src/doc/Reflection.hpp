// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Reflection Effects (Feedback, Kaleidoscope, Pattern, Rotating Mirror), with PSP 7's settings. Each maps
// every output pixel back to a point of the picture (inverse mapping) and samples it bilinearly, the edges repeating.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

// Feedback: the picture inside itself, again and again, shrinking towards (centerX, centerY) (percent of the size);
// 'intensity' (0..100) more copies, each laid over the last at 'opacity' (0..100); elliptical copies or rectangles.
void Feedback(std::vector<Rgba>& px, int width, int height, int opacity, int intensity, int centerX, int centerY, bool elliptical);

// The part of the picture Kaleidoscope and Pattern use: its middle moved by offsetX, offsetY (percent of the half
// size, -100..100), turned 'rotation' degrees, and 'scale' (-100..100, 0 as is) making it bigger (more) or smaller.
struct ReflectionSector {
    int offsetX = 0, offsetY = 0, rotation = 0, scale = 0;
};
// Kaleidoscope: a wedge of the sector mirrored round into 'petals' (1..31); 'orbits' (0..10) more rings mirrored
// outwards; 'suction' (0..100) draws the picture towards the middle.
void Kaleidoscope(std::vector<Rgba>& px, int width, int height, const ReflectionSector& sector, int petals, int orbits, int suction);
// Pattern: the sector tiled 'columns' x 'rows' (1..32), neighbours mirrored; every other row shifted across by
// 'shiftX', every other column down by 'shiftY' (percent of a tile, 0..100).
void ReflectionPattern(std::vector<Rgba>& px, int width, int height, const ReflectionSector& sector, int columns, int rows, int shiftX, int shiftY);
// Rotating Mirror: the picture mirrored across a line through the middle moved by offsetX, offsetY (percent of the
// half size), turned 'rotation' degrees (0: upright, the left half mirrored onto the right).
void RotatingMirror(std::vector<Rgba>& px, int width, int height, int offsetX, int offsetY, int rotation);

} // namespace pictur::doc
