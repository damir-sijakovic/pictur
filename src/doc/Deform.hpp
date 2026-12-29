// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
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

// 3x3 projective transform, row major.
using Mat3 = std::array<double, 9>;
// The transform taking the unit square (0,0) (1,0) (1,1) (0,1) to the quad's corners (Heckbert, "Fundamentals of
// Texture Mapping and Image Warping", 1989), and the inverse of a transform.
Mat3 SquareToQuad(const Quad& q);
Mat3 Inverse(const Mat3& m);

// Bounds of the pixels that are not fully transparent (the whole layer when everything is transparent).
IRect ContentBounds(const std::vector<Rgba>& px, int width, int height);

// How pixels are taken from the source: Smart (bicubic when enlarging, bilinear when shrinking), bilinear (as PSP),
// bicubic (Keys' a = -0.5), Lanczos (3 lobes, sharpest) or nearest (Pixel, hard edges).
enum class WarpQuality { Smart, Bilinear, Bicubic, Lanczos, Pixel };

// Draws source rectangle 'from' of 'src' (width x height) onto 'dst' (same size) warped onto 'to'.
// dst should already hold the layer without the moved content. Returns the area written.
IRect WarpInto(const std::vector<Rgba>& src, int width, int height, const IRect& from, const Quad& to, std::vector<Rgba>& dst,
    const IRect& clip, WarpQuality quality = WarpQuality::Bilinear);
// The same between buffers that each cover their own part of image space: src (srcW x srcH) has its top-left pixel
// at (srcX, srcY), dst (dstW x dstH) at (dstX, dstY); 'from', 'to' and 'clip' are in image coordinates. A floating
// selection's content reaches outside the image this way.
IRect WarpBuffer(const std::vector<Rgba>& src, int srcW, int srcH, int srcX, int srcY, const IRect& from, const Quad& to,
    std::vector<Rgba>& dst, int dstW, int dstH, int dstX, int dstY, const IRect& clip, WarpQuality quality = WarpQuality::Bilinear);

} // namespace pictur::doc
