// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Texture Effects, with PSP 7's settings: Blinds, Emboss, Fine Leather, Fur, Mosaic - Antique and - Glass,
// Polished Stone, Rough Leather, Sandstone, Sculpture, Soft Plastic, Straw-wall, Texture, Tiles, Weave. Pictur's own
// methods: height fields lit as reliefs (Lambert and Blinn-Phong), value noise, random strokes and grids. Alpha is
// left as it was. Sizes are in image pixels.

#include "doc/Document.hpp"
#include "doc/Pattern.hpp"

#include <vector>

namespace pictur::doc {

// How a relief is lit (Sculpture, Texture, Tiles), as Inner Bevel's Image and Light groups: smoothness (0..100)
// softens the relief, depth (1..100) steepens it, ambience (-100..100) lightens or darkens all of it, shininess
// (0..100) adds highlights; the light's colour, angle (degrees clockwise from the top), intensity (0..100) and
// elevation (1..90 degrees).
struct ReliefLight {
    int smoothness = 0, depth = 20, ambience = 0, shininess = 0;
    Rgba light{255, 255, 255, 255};
    int angle = 315, intensity = 50, elevation = 30;
};

// Blinds: slats 'slatWidth' pixels wide (rows when horizontal, else columns), each shaded into 'color' away from
// the light, at 'opacity' (0..100).
void Blinds(std::vector<Rgba>& px, int width, int height, int slatWidth, int opacity, Rgba color, bool horizontal, bool lightFromLeftTop);
// Emboss: the picture as grey relief, lit from the top left.
void Emboss(std::vector<Rgba>& px, int width, int height);
// Fine Leather: grain with 'furrows' (0..100) grooves 'length' (1..20) long, softened by 'blur' (0..100), lit from
// 'angle'; the leather's 'color' over the picture, 'transparency' (0..255) letting the picture through.
void FineLeather(std::vector<Rgba>& px, int width, int height, Rgba color, int angle, int blur, int furrows, int length, int transparency);
// Fur: the picture redrawn in hairs 'length' (1..100) long, 'density' (1..100), lying in swirls; 'blur' (0..100)
// softens the coat under them; 'transparency' (0..255) how much of the fur covers the picture.
void Fur(std::vector<Rgba>& px, int width, int height, int blur, int density, int length, int transparency);
// Mosaic - Antique: tiles of cellWidth x cellHeight pixels with uneven grout 'groutWidth' (0..20) pixels wide at
// 'groutOpacity'; each tile its average colour at 'tileOpacity' (0..100) over the picture.
void MosaicAntique(std::vector<Rgba>& px, int width, int height, float cellWidth, float cellHeight, int tileOpacity, int groutWidth, int groutOpacity);
// Mosaic - Glass: glass blocks of cellWidth x cellHeight, each a lens ('curvature' 0..100) with rounded edges
// ('edgeCurvature' 0..100) catching the light, between grout lines.
void MosaicGlass(std::vector<Rgba>& px, int width, int height, float cellWidth, float cellHeight, int curvature, int edgeCurvature, int groutWidth, int groutOpacity);
// Polished Stone, Sandstone and Soft Plastic: the picture smoothed ('blur' 0..100) and lit as a surface 'detail'
// (1..200) deep from 'angle', highlights in 'color'. Polished Stone: 'polishing' (0..100) its shine; Sandstone:
// grainy, 'luminance' (0..100) its brightness; Soft Plastic: moulded in 'density' (1..100) soft ridges.
void PolishedStone(std::vector<Rgba>& px, int width, int height, int blur, int detail, int polishing, int angle, Rgba color);
void Sandstone(std::vector<Rgba>& px, int width, int height, int blur, int detail, int luminance, int angle, Rgba color);
void SoftPlastic(std::vector<Rgba>& px, int width, int height, int blur, int detail, int density, int angle, Rgba color);
// Rough Leather: the picture tooled into leather: embossed after a 'blur' (0..100) with grain of 'sharpness'
// (0..100), 'contrast' (0..100) deeper, outlined in 'leather' colour, 'luminance' (0..255, 128 as is) its brightness,
// lit from 'angle' in 'light'.
void RoughLeather(std::vector<Rgba>& px, int width, int height, Rgba leather, int angle, int luminance, int contrast, int sharpness, int blur, Rgba light);
// Straw-wall: straws 'length' (1..100) long and 'strawWidth' (1..10) wide, 'density' (1..100), lying across and
// down, softened by 'blur' (0..100), lit from 'angle' with shadows in 'color'; 'transparency' (0..255) lets the
// picture's own colours through.
void StrawWall(std::vector<Rgba>& px, int width, int height, Rgba color, int angle, int blur, int density, int length, int strawWidth, int transparency);
// Sculpture: the pattern (tiled, already scaled) carved with the picture's relief. Texture: the picture lit with the
// texture's relief (tiled, already scaled).
void Sculpture(std::vector<Rgba>& px, int width, int height, const PatternImage& pattern, const ReliefLight& light);
void TextureRelief(std::vector<Rgba>& px, int width, int height, const PatternImage& texture, const ReliefLight& light);
// Tiles: the picture on raised tiles of 'shape' (0 square, 1 hexagonal, 2 triangular) 'tileSize' (2..200) pixels,
// bevelled over 'border' (0..50) pixels, 'angularity' (0..100) from rounded to sharp bevels.
void Tiles(std::vector<Rgba>& px, int width, int height, int shape, int angularity, int tileSize, int border, const ReliefLight& light);
// Weave: the picture on woven strands 'strandWidth' (1..200) wide with 'gap' (0..200) between them, the strands'
// edges shaded into 'weaveColor' at 'opacity' (0..100); the gaps 'gapColor' when filled, else the picture.
void Weave(std::vector<Rgba>& px, int width, int height, int gap, int strandWidth, int opacity, Rgba weaveColor, Rgba gapColor, bool fillGaps);

} // namespace pictur::doc
