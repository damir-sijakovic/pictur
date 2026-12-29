// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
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

// Colors > Decrease Color Depth > 2 Colors, as in Paint Shop Pro 7: every layer to black and white by one
// component of its pixels (alpha kept); the image becomes a Palette image of black and white.
//  - Nearest color and error diffusion split at the middle of the values the image has; Weighted first
//    stretches the values with a curve (more contrast, dark and light ends clipped).
//  - Ordered dither: an 8x8 Bayer matrix over the plain values (PSP ignores the weight there too).
// Push canvas undo first.
enum class TwoColorComponent { Grey, Red, Green, Blue };
enum class TwoColorMethod { Nearest, Ordered, ErrorDiffusion };
enum class TwoColorDiffusion { FloydSteinberg, Burkes, Stucki };
void DecreaseTo2Colors(Document& doc, TwoColorComponent component, TwoColorMethod method, TwoColorDiffusion diffusion, bool weighted);

// Colors > Decrease Color Depth > 16 Colors and 256 Colors, as in Paint Shop Pro 7: every layer to a palette
// of 'colors' (16 or 256) colours, which the image becomes a Palette image of.
//  - Palettes: Optimized Median Cut and Optimized Octree are made from the image's colours; Standard is the
//    fixed one for the depth (16: the Windows colours; 256: the web-safe colours and greys).
//  - Include Windows' colors: an optimized palette keeps the Windows colours (16, or the 20 system colours
//    at 256) and makes the rest.
//  - Boost marked colors: pixels inside 'selection' (one byte per pixel, or empty) count 'boost' times
//    (1..10) when the palette is made.
//  - Reduce color bleeding: error diffusion runs in alternate directions on alternate rows.
// Push canvas undo first.
enum class DepthPalette { MedianCut, Octree, Standard };
enum class DepthMethod { Nearest, Ordered, ErrorDiffusion };
struct DepthOptions {
    int colors = 256;
    DepthPalette palette = DepthPalette::MedianCut;
    DepthMethod method = DepthMethod::Nearest;
    bool windowsColors = false;
    bool reduceBleeding = false;
    int boost = 1;
    const std::vector<uint8_t>* selection = nullptr;
};
void DecreaseColors(Document& doc, const DepthOptions& options);
// The palette DecreaseColors would use (exposed for tests).
std::vector<Rgba> DepthPaletteFor(Document& doc, const DepthOptions& options);

// Colors > Decrease Color Depth > 32K Colors and 64K Colors, as in Paint Shop Pro 7: every layer's channels to
// 5 bits each (32K) or 5, 6 and 5 bits (64K), by the nearest level or with Floyd-Steinberg error diffusion. The
// image stays an RGB image. Push canvas undo first.
void DecreaseToHighColor(Document& doc, bool sixtyFourK, bool errorDiffusion);

// An optimized palette of up to 'colors' (1..256) colours made from pixels (those with alpha 0 left out), by
// Median Cut or Octree as Decrease Color Depth makes them.
std::vector<Rgba> OptimizedPalette(const std::vector<const std::vector<Rgba>*>& images, int colors, bool octree);

// Palette files: GIMP palettes (.gpl, as in resources/palettes), Jasc palettes (.pal, "JASC-PAL") and
// Microsoft RIFF palettes (.pal). Up to 256 colours are read. False with error when the file is not one.
bool ReadPaletteFile(const std::string& path, std::vector<Rgba>& out, std::string& error);
// Writes a GIMP palette, or a Jasc palette when the path ends in .pal. name: the GIMP palette's Name line.
bool WritePaletteFile(const std::string& path, const std::vector<Rgba>& palette, const std::string& name, std::string& error);

// Colors > Load Palette, as in Paint Shop Pro 7: the image becomes a Palette image of 'palette'.
//  - Nearest: every pixel the nearest colour; ErrorDiffusion: Floyd-Steinberg dithered;
//  - MaintainIndexes (Palette and Greyscale images): every pixel keeps its palette entry's number and takes the
//    new colour there (entries past the new palette's end take the nearest new colour).
// Push canvas undo first.
enum class ApplyPaletteMode { Nearest, ErrorDiffusion, MaintainIndexes };
void ApplyPalette(Document& doc, const std::vector<Rgba>& palette, ApplyPaletteMode mode);

// Colors > Increase Color Depth > 16 Colors and 256 Colors: a Palette image's palette grows to 'colors' entries
// (the new ones black); no pixel changes. Push canvas undo first.
void IncreasePalette(Document& doc, int colors);

// Edit Palette: a new palette with the same number of entries; pixels of each changed entry's old colour take
// the new one, on every layer. A Greyscale image whose palette is no longer the greys becomes a Palette image.
void ReplacePalette(Document& doc, const std::vector<Rgba>& palette);

// Display orders for the palette dialogs' Sort order.
enum class PaletteSort { Palette, Luminance, Hue };
std::vector<int> SortedOrder(const std::vector<Rgba>& palette, PaletteSort sort);

} // namespace pictur::doc
