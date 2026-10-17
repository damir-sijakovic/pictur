#pragma once
// Custom NanoVG painters for elements with a paint="..." attribute.

namespace pictur {

class NvgRenderer;

// Registers: hsl-field, checker, ruler-h, ruler-v, ruler-corner, no-color, brush-preview,
// opacity-ramp, layer-raster, swatch.
void RegisterPainters(NvgRenderer& renderer);

// Colour of the PSP colour field at (u, v) in [0,1]: hue runs top to bottom, lightness left to right.
void HslFieldColor(float u, float v, unsigned char rgb[3]);

} // namespace pictur
