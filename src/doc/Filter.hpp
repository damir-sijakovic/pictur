#pragma once
// Effects: filters that look at a pixel's neighbours (blurs), run on a whole buffer, then put into the
// current layer inside the selection.

#include "doc/Document.hpp"

#include <functional>
#include <vector>

namespace pictur::doc {

// A filter over a width x height buffer, in place.
using AreaFn = std::function<void(std::vector<Rgba>& px, int width, int height)>;

// Gaussian Blur, as GIMP's: size = standard deviation in pixels along x and y (0 leaves that direction alone).
// IIR is a recursive approximation (Young and van Vliet) whose cost does not grow with the size; FIR a true
// Gaussian kernel. Auto takes IIR above 1.0 pixel, FIR below. Abyss: what lies past the edges, None
// (transparent) or Clamp (the edge pixels repeated). Works in linear light on premultiplied colours, so bright
// and transparent areas blend as they do in GIMP.
enum class GaussFilter { Auto, Iir, Fir };
enum class Abyss { None, Clamp };
void GaussianBlur(std::vector<Rgba>& px, int width, int height, double sizeX, double sizeY, GaussFilter filter, Abyss abyss);

// The current layer becomes 'original' through fn inside the edit area, soft selection edges mixing the two.
// Returns the area written.
IRect FilterLayer(Document& doc, const std::vector<Rgba>& original, const AreaFn& fn);

} // namespace pictur::doc
