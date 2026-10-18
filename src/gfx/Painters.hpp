#pragma once
// Custom NanoVG painters for elements with a paint="..." attribute.

struct NVGcontext;

namespace pictur {

class NvgRenderer;

// Registers: hsl-field, checker, ruler-h, ruler-v, ruler-corner, no-color, brush-preview,
// opacity-ramp, layer-raster, swatch.
void RegisterPainters(NvgRenderer& renderer);

// Fills a rectangle with the grey/white transparency checkerboard (cell = square size in pixels),
// as one textured quad. The pattern is anchored at (originX, originY).
void FillChecker(NVGcontext* vg, float x, float y, float w, float h, float cell, float originX, float originY);

// Colour of the PSP colour field at (u, v) in [0,1]: hue runs top to bottom, lightness left to right.
void HslFieldColor(float u, float v, unsigned char rgb[3]);

} // namespace pictur
