#pragma once
// Palette images, as in Paint Shop Pro 7: a Greyscale image holds 256 greys, a Palette image up to 256 colours
// of its own. Pixels stay RGBA; every edit is snapped to the nearest palette colour (Document::SnapToPalette).

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

// The 256 greys, black to white.
std::vector<Rgba> GreyPalette();

// Index of the palette colour nearest to rgb (squared RGB distance).
int NearestIndex(const std::vector<Rgba>& palette, Rgba c);
// The colour a pixel takes in an image of this mode (alpha kept); unchanged for RGB images.
Rgba SnapColor(ColorMode mode, const std::vector<Rgba>& palette, Rgba c);

// Colors > Grey Scale: every layer to greys by luminance (0.299 R + 0.587 G + 0.114 B); the image becomes
// Greyscale. Push canvas undo first.
void ConvertToGreyscale(Document& doc);
// Colors > Increase Color Depth > 16 Million Colors: the image becomes RGB (pixels unchanged).
void ConvertToRgb(Document& doc);

// Edit Palette: a new palette with the same number of entries; pixels of each changed entry's old colour take
// the new one, on every layer. A Greyscale image whose palette is no longer the greys becomes a Palette image.
void ReplacePalette(Document& doc, const std::vector<Rgba>& palette);

// Display orders for the palette dialogs' Sort order.
enum class PaletteSort { Palette, Luminance, Hue };
std::vector<int> SortedOrder(const std::vector<Rgba>& palette, PaletteSort sort);

} // namespace pictur::doc
