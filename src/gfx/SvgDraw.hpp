#pragma once
// SVG drawn with NanoVG, for vector layers. A static subset of SVG 1.1:
//   elements   svg, g, path, rect, circle, ellipse, line, polyline, polygon, use, defs,
//              linearGradient, radialGradient (with stops, href inheritance, gradientTransform)
//   painting   fill, stroke (colour, none, url(#gradient)), fill-rule, opacity, fill-/stroke-opacity,
//              stroke-width, stroke-linecap, stroke-linejoin, stroke-miterlimit, display, visibility
//   other      shape-rendering="crispEdges" (no antialiasing), transform (matrix, translate, scale, rotate, skewX, skewY), style="..." declarations
// Not yet: text, CSS <style> blocks and classes, filters, masks, clip paths, patterns, dashes, images.
// A root viewBox is scaled to fit the image (preserveAspectRatio, default xMidYMid meet); without one,
// one SVG unit is one pixel.

#include <string>

struct NVGcontext;

namespace pictur {

// Draws the SVG into the current NanoVG frame over width x height. False (and error set) when it cannot be read.
bool DrawSvg(NVGcontext* vg, const std::string& svg, float width, float height, std::string& error);

// How the SVG's own units sit on a width x height image: image = scale * unit + offset (per axis), from the root
// viewBox as DrawSvg places it; scale 1 and offset 0 without one.
void SvgUnitsOnImage(const std::string& svg, float width, float height, float& scaleX, float& scaleY, float& offsetX, float& offsetY);

} // namespace pictur
