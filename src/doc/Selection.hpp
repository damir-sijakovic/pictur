// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Selection masks: one byte per pixel, 0 = not selected, 255 = fully selected.

#include "doc/Document.hpp"

#include <cstdint>
#include <vector>

namespace pictur::doc {

using Mask = std::vector<uint8_t>;

struct PointF {
    float x, y;
};

enum class Combine { Replace, Add, Subtract };

// Shapes of the Selection tool, in PSP's order.
enum class SelectionShape { Rectangle, Square, RoundedRectangle, RoundedSquare, Ellipse, Circle };

// Fills a closed polygon (even-odd) into a new mask. With antialias, edge pixels get partial coverage.
Mask RasterizePolygon(int width, int height, const std::vector<PointF>& points, bool antialias);

// Outline polygon of a Selection tool shape dragged from a to b (image coordinates).
std::vector<PointF> ShapeOutline(SelectionShape shape, PointF a, PointF b);

// Softens the mask edge over 'radius' pixels (approximate Gaussian: three box blurs).
void Feather(Mask& mask, int width, int height, int radius);

// Grows (n > 0) or shrinks (n < 0) the selected area by |n| pixels.
void ExpandContract(Mask& mask, int width, int height, int n);

// Combines src into dst.
void CombineMasks(Mask& dst, const Mask& src, Combine mode);

// Bounding box of the non-zero pixels; empty when nothing is selected.
IRect MaskBounds(const Mask& mask, int width, int height);

// Region of similar colour around (x, y) (contiguous) or anywhere in the image (contiguous = false).
// mode/tolerance as for the Magic Wand; tolerance 0..200.
Mask ColorRegion(const std::vector<Rgba>& pixels, int width, int height, int x, int y, int mode, int tolerance, bool contiguous);

// Marching-ants outline: unit edges between selected and unselected pixels (threshold 50%),
// merged into horizontal and vertical runs in image coordinates.
std::vector<OutlineRun> MaskOutline(const Mask& mask, int width, int height, const IRect& bounds);

} // namespace pictur::doc
