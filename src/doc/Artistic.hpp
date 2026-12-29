// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Artistic Effects, with PSP 7's settings and the look of its results. The methods are Pictur's own, built
// from textbook pieces: Sobel gradients, Gaussian blurs (three box passes, Wells 1986), Lambert/Blinn-Phong emboss
// lighting, hatching, and painterly strokes that follow the picture's edges (Hertzmann, "Painterly Rendering with
// Curved Brush Strokes of Multiple Sizes", SIGGRAPH 1998). Alpha is left as it was.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

// Aged Newspaper and Sepia Toning: 'amount' (0..100) of the way to brown-toned grey; the newspaper also yellows,
// loses contrast and gets a little paper grain.
void AgedNewspaper(std::vector<Rgba>& px, int width, int height, int amount);
void SepiaToning(std::vector<Rgba>& px, int width, int height, int amount);

// The drawn looks. 'detail' (0..100) makes the edges and strokes finer, 'opacity' (0..100) mixes the result over
// the picture. Black Pencil: grey pencil outlines and hatching; Charcoal: bold black strokes on white; Colored
// Pencil and Colored Chalk: the picture's colours hatched on white paper (chalk bolder); Neon Glow: bright edges
// over the picture's negative.
void BlackPencil(std::vector<Rgba>& px, int width, int height, int detail, int opacity);
void Charcoal(std::vector<Rgba>& px, int width, int height, int detail, int opacity);
void ColoredPencil(std::vector<Rgba>& px, int width, int height, int detail, int opacity);
void ColoredChalk(std::vector<Rgba>& px, int width, int height, int detail, int opacity);
void NeonGlow(std::vector<Rgba>& px, int width, int height, int detail, int opacity);
// Glowing Edges: the edges in their own colours, glowing, on black. 'intensity' 0..10, 'sharpness' 0..100.
void GlowingEdges(std::vector<Rgba>& px, int width, int height, int intensity, int sharpness);

// Chrome: brightness folded into metallic bands, 'flaws' (0..10) more of them; 'brightness' 0..100 (50 even);
// tinted with 'color', or with the picture's own colours.
void Chrome(std::vector<Rgba>& px, int width, int height, int flaws, int brightness, bool originalColor, Rgba color);
// Colored Edges and Pencil: lines where the picture changes, found after a blur of 'blur' (0..100); 'luminance'
// (0..255) brings out fainter edges, 'intensity' (0..100) makes the lines stronger. Colored Edges draws them in
// 'color' over the picture; Pencil draws them light on a sheet of 'color'.
void ColoredEdges(std::vector<Rgba>& px, int width, int height, int luminance, int blur, int intensity, Rgba color);
void Pencil(std::vector<Rgba>& px, int width, int height, int luminance, int blur, int intensity, Rgba color);
// Colored Foil: the picture embossed (blur 0..100, detail 0..100) as iridescent foil, lit from 'angle' (degrees
// clockwise from the top) with highlights in 'color'.
void ColoredFoil(std::vector<Rgba>& px, int width, int height, int blur, int detail, Rgba color, int angle);
// Contours: lines in 'color' along 'detail' (1..100) levels of the brightness after a blur (0..100); 'luminance'
// (0..255, 128 unchanged) lightens or darkens the picture under them, 'intensity' (0..100) is their strength.
void Contours(std::vector<Rgba>& px, int width, int height, int luminance, int blur, int detail, int intensity, Rgba color);
// Enamel: the picture smoothed (blur 0..100) and glazed in 'density' (1..100) shiny ridges, 'detail' (0..100)
// their depth, lit from 'angle' with highlights in 'color'.
void Enamel(std::vector<Rgba>& px, int width, int height, int blur, int detail, int density, int angle, Rgba color);
// Topography: the picture as 'density' (1..100) terraces, each step 'stepWidth' (1..100) wide, lit from 'angle'
// with highlights in 'color'.
void Topography(std::vector<Rgba>& px, int width, int height, int stepWidth, int density, int angle, Rgba color);
// Hot Wax Coating: the picture smoothed and coated in shiny wax of 'color' (the foreground colour).
void HotWaxCoating(std::vector<Rgba>& px, int width, int height, Rgba color);

// Brush Strokes: the picture repainted in strokes that follow its edges. Strokes: 'length' (1..100 pixels),
// 'density' (1..100, how often they overlap). Brush: 'bristles' (1..1000, finer streaks), 'width' (1..100
// pixels), 'opacity' (0..100). 'softness' (0..100) feathers their edges; the paint's thickness is lit from 'angle'
// in 'color'.
struct BrushStrokeSettings {
    int length = 10, density = 25;
    int bristles = 160, width = 5, opacity = 50;
    int softness = 20, angle = 102;
    Rgba color{80, 80, 80, 255};
};
void BrushStrokes(std::vector<Rgba>& px, int width, int height, const BrushStrokeSettings& s);

} // namespace pictur::doc
