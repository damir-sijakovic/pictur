#pragma once
// The Deform tool's image warp: a layer's content rectangle mapped onto any four-cornered shape
// (scale, rotate, skew, perspective, free distort), as in Paint Shop Pro 7.
// Measured on PSP 7: bilinear resampling with pixel corners mapped (exact for scaling); rotation is close.

#include "doc/Document.hpp"
#include "doc/Selection.hpp"

#include <array>
#include <vector>

namespace pictur::doc {

// Corners in image coordinates: top-left, top-right, bottom-right, bottom-left of the original rectangle.
using Quad = std::array<PointF, 4>;

Quad QuadFromRect(const IRect& r);

// Bounds of the pixels that are not fully transparent (the whole layer when everything is transparent).
IRect ContentBounds(const std::vector<Rgba>& px, int width, int height);

// Draws source rectangle 'from' of 'src' (width x height) onto 'dst' (same size) warped onto 'to'.
// dst should already hold the layer without the moved content. Returns the area written.
IRect WarpInto(const std::vector<Rgba>& src, int width, int height, const IRect& from, const Quad& to, std::vector<Rgba>& dst,
    const IRect& clip);

} // namespace pictur::doc
