#pragma once
// Custom NanoVG painters for elements with a paint="..." attribute.

struct NVGcontext;

namespace pictur {

class NvgRenderer;
struct Rect;

// Registers: hsl-field, checker, ruler-h, ruler-v, ruler-corner, no-color, brush-preview,
// opacity-ramp, layer-raster, swatch.
void RegisterPainters(NvgRenderer& renderer);
// A ruler: white with ticks and labels; offset is where image pixel 0 lies along it, length the image's size.
void DrawRuler(NVGcontext* vg, const Rect& r, bool horizontal, float offset, float length, float zoom);

// Fills a rectangle with the grey/white transparency checkerboard (cell = square size in pixels),
// as one textured quad. The pattern is anchored at (originX, originY).
void FillChecker(NVGcontext* vg, float x, float y, float w, float h, float cell, float originX, float originY);

// Colour of the PSP colour field at (u, v) in [0,1]: hue runs top to bottom, lightness left to right.
void HslFieldColor(float u, float v, unsigned char rgb[3]);

} // namespace pictur
