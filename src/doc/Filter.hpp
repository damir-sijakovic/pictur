// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#pragma once
// Effects: filters that look at a pixel's neighbours (blurs), run on a whole buffer, then put into the
// current layer inside the selection.

#include "doc/Document.hpp"

#include <functional>
#include <vector>

namespace pictur::doc {

// Rows [0, h) in bands, one band to a thread (as many as there are cores). 'work' (pixels, about): under 200,000 it
// all runs on this thread; -1 always splits.
void ParallelRows(int h, const std::function<void(int, int)>& rows, long long work = -1);

// A filter over a width x height buffer, in place.
using AreaFn = std::function<void(std::vector<Rgba>& px, int width, int height)>;

// Effects > Blur > Gaussian Blur: 'radius' is the bell curve's standard deviation in pixels (as PSP's Radius). A true
// kernel for small radii, Young and van Vliet's recursive Gaussian for larger ones; across and then down, on colours
// premultiplied by alpha. clampEdges: past the edges the edge pixels repeat; else there is nothing (transparent).
void GaussianBlur(std::vector<Rgba>& px, int width, int height, double radius, bool clampEdges = true);
// The GPU's Gaussian Blur, when the program has one (gfx/GpuEffects sets it): GaussianBlur tries it first; it returns
// false when it could not, and the CPU does it.
using GpuGaussianBlurFn = bool (*)(std::vector<Rgba>& px, int width, int height, double radius, bool clampEdges);
void SetGpuGaussianBlur(GpuGaussianBlurFn fn);

// Effects > Blur > Motion Blur: each pixel the average of the picture along a straight line through it, 'length'
// pixels long (1..100, half each way), at 'angle' degrees clockwise from straight up: the streak a camera moving that
// way leaves. Samples between pixels are interpolated (so any angle is smooth), on colours premultiplied by alpha;
// past the edges the edge pixels repeat.
void MotionBlur(std::vector<Rgba>& px, int width, int height, double angle, double length);
// The GPU's Motion Blur, as for Gaussian Blur.
using GpuMotionBlurFn = bool (*)(std::vector<Rgba>& px, int width, int height, double angle, double length);
void SetGpuMotionBlur(GpuMotionBlurFn fn);

// Effects > Blur > Average: each pixel the plain average of the square of 'aperture' pixels (odd, 3..31) around it
// (a box blur), on colours premultiplied by alpha; past the edges the edge pixels repeat.
void BoxBlur(std::vector<Rgba>& px, int width, int height, int aperture);
// Effects > Blur > Blur, Blur More, Soften, Soften More: a small fixed kernel (3 x 3 or 5 x 5).
enum class SmallBlur { Blur, BlurMore, Soften, SoftenMore };
void ApplySmallBlur(std::vector<Rgba>& px, int width, int height, SmallBlur kind);
// A size x size kernel (odd, up to 5; weights row by row, summing to 1) over the picture, premultiplied, edges
// repeated.
void Convolve(std::vector<Rgba>& px, int width, int height, const std::vector<float>& kernel, int size);
// The GPU's versions, as for Gaussian Blur.
using GpuBoxBlurFn = bool (*)(std::vector<Rgba>& px, int width, int height, int aperture);
using GpuConvolveFn = bool (*)(std::vector<Rgba>& px, int width, int height, const std::vector<float>& kernel, int size);
void SetGpuBoxBlur(GpuBoxBlurFn fn);
void SetGpuConvolve(GpuConvolveFn fn);

// Effects > Sharpen > Sharpen, Sharpen More: a 3 x 3 kernel pushing each pixel away from its neighbours (gently, and
// more strongly); flat areas stay as they are.
enum class SmallSharpen { Sharpen, SharpenMore };
void ApplySmallSharpen(std::vector<Rgba>& px, int width, int height, SmallSharpen kind);
// Effects > Sharpen > Unsharp Mask: each pixel pushed away from a Gaussian blur of 'radius' (its standard deviation)
// by 'strength' percent (1..500) of their difference, in each colour channel where that difference is at least
// 'clipping' levels (0..100; smaller differences, such as noise, stay as they are). Alpha stays. reduceHalos: each
// channel kept between the darkest and lightest of its 3 x 3 neighbourhood as it was, so edges sharpen without the
// bright and dark rims (overshoot) beside them.
void UnsharpMask(std::vector<Rgba>& px, int width, int height, double radius, int strength, int clipping, bool reduceHalos = false);

// Effects > Sharpen > Smart Sharpen: AMD FidelityFX Contrast Adaptive Sharpening (CAS; MIT licence, Copyright (c)
// Advanced Micro Devices, Inc.). Each pixel sharpened against its four neighbours by as much as its 3 x 3
// neighbourhood leaves room for before clipping: soft areas more, already strong edges less, so there are no halos.
// 'amount' 0..100 (CAS's sharpness 0..1). Alpha stays.
void SmartSharpen(std::vector<Rgba>& px, int width, int height, int amount);
using GpuSmartSharpenFn = bool (*)(std::vector<Rgba>& px, int width, int height, int amount);
void SetGpuSmartSharpen(GpuSmartSharpenFn fn);

// Effects > Sharpen > Deblur: Richardson-Lucy deconvolution (W. H. Richardson 1972, L. B. Lucy 1974) of a Gaussian
// blur of 'radius' (its standard deviation, 0.3..10): the picture taken as that blur of a sharper one, which is
// estimated over 'iterations' rounds (1..50; each brings back more detail, and more noise). Alpha stays.
void Deblur(std::vector<Rgba>& px, int width, int height, double radius, int iterations);
using GpuDeblurFn = bool (*)(std::vector<Rgba>& px, int width, int height, double radius, int iterations);
void SetGpuDeblur(GpuDeblurFn fn);

// Effects > Noise > Add: each pixel moved by a random amount, spread as film grain is (normally, a standard deviation
// of a quarter of the full range at 'percent' 100, 0..100). Random: each colour channel by its own amount (coloured speckle); uniform: all three by the same
// amount (grain that keeps the colour). The noise is fixed by the pixel's place and the seed. Alpha stays.
void AddNoise(std::vector<Rgba>& px, int width, int height, int percent, bool uniform, unsigned seed = 0);

// Effects > Noise > Despeckle: each colour channel kept within the range of its 8 neighbours, so a lone speck (lighter
// or darker than everything around it) is pulled into line, and anything with a like neighbour stays exactly.
void Despeckle(std::vector<Rgba>& px, int width, int height);
// Effects > Noise > Edge Preserving Smooth: the domain transform recursive filter (E. S. L. Gastal and M. M. Oliveira,
// "Domain Transform for Edge-Aware Image and Video Processing", SIGGRAPH 2011): smoothing that stops at edges, as
// distance along the picture counts colour differences too. 'amount' (1..100) sets how far it smooths and how large
// a colour step still counts as smooth. Alpha stays.
void EdgePreservingSmooth(std::vector<Rgba>& px, int width, int height, int amount);

// Effects > Noise > Reduce Color Noise: the colour (Cb and Cr of YCbCr) smoothed and the brightness left alone, the
// smoothing stopping at the brightness's edges (the domain transform, as Edge Preserving Smooth), so colour
// blotches go and detail stays. 'amount' 1..100. Alpha stays.
void ReduceColorNoise(std::vector<Rgba>& px, int width, int height, int amount);
// Effects > Noise > Film Grain: noise that clumps to grains of 'size' pixels (0.5..10), with fine noise mixed in by
// 'roughness' (0..100), strongest in the mid-tones as film's is; 'amount' 0..100; monochrome: the same grain in
// every channel, else each its own. Fixed by the seed. Alpha stays.
void FilmGrain(std::vector<Rgba>& px, int width, int height, int amount, double size, int roughness, bool monochrome, unsigned seed = 0);
// Effects > Noise > Median Filter: each channel the median of the square of 'aperture' pixels (odd, 3..31) around
// the pixel (T. S. Huang's running histogram, 1979); the edge pixels repeat past the edges.
void MedianFilter(std::vector<Rgba>& px, int width, int height, int aperture);
// Effects > Noise > Salt and Pepper Filter: a block of 'speckSize' pixels (1..20) whose brightness differs from the
// ring of pixels around it by more than 128 / 'sensitivity' (1..10) levels, while that ring is even, is a speck: it
// takes the ring's median colour. allSmaller: specks of every size up to speckSize; aggressive: half the
// threshold, and the ring need not be even.
void SaltAndPepper(std::vector<Rgba>& px, int width, int height, int speckSize, int sensitivity, bool allSmaller, bool aggressive);
// Effects > Noise > Texture Preserving Smooth: non-local means (A. Buades, B. Coll and J.-M. Morel, 2005). Each
// pixel the weighted average of the pixels up to 3 away, each weighted by how alike the 3 x 3 patches around them
// are, so noise averages away while texture and edges (which only match their like) stay. 'amount' (1..100) is how
// unlike a patch may be and still count. Alpha stays.
void TexturePreservingSmooth(std::vector<Rgba>& px, int width, int height, int amount);
using GpuTextureSmoothFn = bool (*)(std::vector<Rgba>& px, int width, int height, int amount);
void SetGpuTextureSmooth(GpuTextureSmoothFn fn);

// Effects > Geometric: warps. Each output pixel takes the picture at another place (between pixels: interpolated);
// what would come from outside the picture is transparent.
// Cylinder: as if wrapped on a cylinder upright (horizontal: the picture's width bends) or lying (vertical), its
// middle widened and its edges squeezed; 'percent' 0..100 of the full effect.
void Cylinder(std::vector<Rgba>& px, int width, int height, int percent, bool vertical);
// Perspective: one side shortened by 'percent' (-100..100; horizontal: the right side, negative the left; vertical:
// the bottom, negative the top), as if the picture were turned away.
void Perspective(std::vector<Rgba>& px, int width, int height, int percent, bool vertical);
// Pinch (amount > 0) and Punch (amount < 0, -100..100): the middle of the largest circle that fits pushed in or
// bulging out, easing to nothing at the circle's edge.
void PinchPunch(std::vector<Rgba>& px, int width, int height, int amount);
// CurlyQs: a grid of 'columns' x 'rows' (1..100) little twirls, each cell turning around its centre within 'size'
// percent (10..200) of its half width, up to 'strength' (0..100, a turn at 100) in its middle.
void CurlyQs(std::vector<Rgba>& px, int width, int height, int columns, int rows, int size, int strength, bool clockwise);
// Ripple: rings from (centerX, centerY) (percent of the size, 0..100): the distance from there moved by a sine of
// 'amplitude' pixels (0..100) every 'wavelength' pixels (1..200).
void Ripple(std::vector<Rgba>& px, int width, int height, int amplitude, int wavelength, int centerX, int centerY);
// Skew: slanted by 'horizontal' degrees (-60..60; rows shifted, the top to the right for positive) and 'vertical'
// degrees (columns shifted, the right side down for positive), about the middle.
void Skew(std::vector<Rgba>& px, int width, int height, int horizontal, int vertical);
// Spiky Halo: outside a circle of 'radius' percent of the half size (1..100), centred 'offsetX', 'offsetY' percent
// of the half size from the middle (-100..100), the picture drawn into 'frequency' spikes (1..100) around it,
// 'amplitude' (0..100) the spikes' strength.
void SpikyHalo(std::vector<Rgba>& px, int width, int height, int offsetX, int offsetY, int radius, int amplitude, int frequency);
// Twirl: turned by 'degrees' (-720..720) at the middle, easing to none at the edge of the largest circle that fits.
void Twirl(std::vector<Rgba>& px, int width, int height, int degrees);
// Warp: a bulge (strength > 0) or pinch (strength < 0, -100..100) of 'size' percent of the half size (1..100),
// centred 'offsetX', 'offsetY' percent of the half size from the middle.
void Warp(std::vector<Rgba>& px, int width, int height, int offsetX, int offsetY, int size, int strength);
// Wave: rows moved across by a sine of 'amplitudeX' pixels every 'wavelengthX' pixels down, columns moved down by
// one of 'amplitudeY' every 'wavelengthY' across (amplitudes 0..100, wavelengths 1..200).
void Wave(std::vector<Rgba>& px, int width, int height, int amplitudeX, int wavelengthX, int amplitudeY, int wavelengthY);
// Wind: colours blown along the rows (from the left or the right) into trails up to 'strength' pixels (1..100),
// each row's gust a little different.
void Wind(std::vector<Rgba>& px, int width, int height, int strength, bool fromLeft);
// Circle and Pentagon: the whole picture fitted into the largest ellipse (or regular pentagon, a point at the top)
// that fits, bulging as on a sphere; outside it is transparent.
void Circle(std::vector<Rgba>& px, int width, int height);
void Pentagon(std::vector<Rgba>& px, int width, int height);
// Pixelate: blocks of blockWidth x blockHeight pixels (1..200) from the top-left corner, each its average colour.
void Pixelate(std::vector<Rgba>& px, int width, int height, int blockWidth, int blockHeight);
// Page Curl: the corner (0 top left, 1 top right, 2 bottom right, 3 bottom left) folded over to the point (x, y):
// along the line halfway between them. Where the page lifted, 'back' (what lies behind); where the flap lies, the
// page's back in 'color', shaded as it curls over 'radius' pixels from the fold.
void PageCurl(std::vector<Rgba>& px, int width, int height, int corner, float x, float y, float radius, Rgba back, Rgba color);

// The current layer becomes 'original' through fn inside the edit area, soft selection edges mixing the two.
// Returns the area written.
// On the Background layer (which stays opaque), what fn leaves (partly) transparent shows 'backdrop' (the background
// colour) through it.
IRect FilterLayer(Document& doc, const std::vector<Rgba>& original, const AreaFn& fn, Rgba backdrop = {255, 255, 255, 255});

// Effects > 3D Effects > Buttonize, as in PSP: the edges of the area shaded as a raised button, lit from the top left.
// Width is the left and right bands', height the top and bottom bands' (each at most half the area). The edge colour
// (the background colour) at half strength meets the outer edge; the light bands (left, top) rise to the full colour
// inside, the dark ones (right, bottom) fall to black outside. Transparent Edge fades the bands into the picture
// instead of filling them. Opacity mixes the bands over the picture. Corners split along the diagonal.
struct ButtonizeSettings {
    int height = 20, width = 20; // pixels
    int opacity = 75;            // percent
    bool transparent = true;     // Transparent Edge (else Solid Edge)
    Rgba color{255, 255, 255, 255};
};
void Buttonize(std::vector<Rgba>& px, int width, int height, const IRect& area, const ButtonizeSettings& s);

// Effects > 3D Effects > Chisel, as in PSP: a chiselled ring of 'size' pixels around the shape (mask 255 inside),
// lit from the top left. Heights fall from the shape outward in 'size' steps; their slope shades the ring, filled
// with the colour (the background colour) or, transparent, darkening the picture under it.
struct ChiselSettings {
    int size = 10;           // pixels
    bool transparent = false; // Transparent (else Background color)
    Rgba color{255, 255, 255, 255};
};
void Chisel(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& mask, const ChiselSettings& s);
// The chisel on the current layer around the selection (around the image's inside edge when there is none);
// returns the area changed.
IRect ChiselLayer(Document& doc, const std::vector<Rgba>& original, const ChiselSettings& s);
// The shape Chisel goes around: the selection, or the image less 'size' pixels on each side.
std::vector<uint8_t> ChiselShape(const Document& doc, int size);

// Colors > Dither to Palette: every pixel one of the palette's colours (the nearest), the difference spread so the
// picture still looks right from a distance. Dithers: 0 none, error diffusion 1 Floyd-Steinberg, 2 Jarvis-Judice-
// Ninke, 3 Stucki, 4 Burkes, 5 Sierra, 6 Sierra Lite, 7 Atkinson; 8 ordered (Bayer 8 x 8). 'strength' (0..100 %)
// scales the dither; 'serpentine' runs error diffusion back and forth along the rows. Transparent pixels stay.
enum class Dither { None, FloydSteinberg, JarvisJudiceNinke, Stucki, Burkes, Sierra, SierraLite, Atkinson, Bayer };
void DitherToPalette(std::vector<Rgba>& px, int width, int height, const std::vector<Rgba>& palette, Dither dither, double strength,
    bool serpentine);

// Effects > Texture Effects > Pattern Generator: the picture becomes a pattern in two colours, turned 'degrees'
// clockwise about its centre, its edges smoothed. 'size' (1..1000 pixels) is the checker squares' side, the
// stripes', waves' and zigzags' width (each colour), the dots' diameter (on a grid twice that apart), the grid's
// spacing, the hexagons' radius, the bricks' height (twice that long), the rings' width, the number of sunburst
// rays of each colour, or the houndstooth checks' side. Lines (grid, hexagon outlines, mortar) are the first colour.
enum class PatternKind { Checkers, Stripes, Waves, Dots, Zigzag, Grid, Hexagons, Bricks, Rings, Sunburst, Houndstooth };
void GeneratePattern(std::vector<Rgba>& px, int width, int height, PatternKind kind, int size, double degrees, Rgba first, Rgba second);

// Effects > 3D Effects > Inner Bevel, as in PSP: the shape's edge raised as a bevel 'width' pixels deep, lit.
// Heights come from each pixel's distance to the edge through one of 12 bevel shapes (profiles), softened by the
// smoothness. A light at an angle (degrees clockwise from the top) and elevation (degrees above the picture), of a
// colour and intensity, shades the picture by the slope; depth is how steep the slopes look, ambience brightens or
// darkens the whole, shininess adds highlights. Only the inside of the shape (mask) changes.
struct BevelSettings {
    int shape = 0;      // 0..11, as the Bevel picker
    int width = 8;      // pixels
    int smoothness = 0; // 0..100
    int depth = 20;     // 1..100
    int ambience = 0;   // -100..100
    int shininess = 0;  // 0..100
    Rgba light{255, 255, 255, 255};
    int angle = 315;    // 0..359
    int intensity = 50; // 1..100
    int elevation = 30; // 1..90
};
constexpr int kBevelShapes = 12;
// A bevel shape's height (0..1) at t, the way across the bevel from the edge (0) inward (1).
double BevelProfile(int shape, double t);
void InnerBevel(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& mask, const BevelSettings& s);
// The inner bevel on the current layer, inside the selection (the whole image when there is none).
IRect InnerBevelLayer(Document& doc, const std::vector<Rgba>& original, const BevelSettings& s);
// Effects > 3D Effects > Outer Bevel, as in PSP: the bevel outside the shape, rising over 'width' pixels from the
// picture around it up to the shape, fading out towards its outer edge; the shape itself lit flat.
void OuterBevel(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& mask, const BevelSettings& s);
IRect OuterBevelLayer(Document& doc, const std::vector<Rgba>& original, const BevelSettings& s);

// Effects > 3D Effects > Cutout, as in PSP: the selection as a hole, its rim's shadow falling inside. The shape
// (mask) is moved by the offset and blurred; inside the shape, where the moved shape does not cover, the shadow
// colour lies over the picture, or over the interior colour when the interior is filled.
struct CutoutSettings {
    int vertical = 10, horizontal = 10; // pixels, down and right
    int opacity = 50;                   // percent
    double blur = 5;                    // the soft edge's width, pixels
    Rgba shadow{0, 0, 0, 255};
    bool fill = true;
    Rgba interior{255, 255, 255, 255};
};
void Cutout(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& mask, const CutoutSettings& s);
// The cutout of the selection (the whole image when there is none) on the current layer; returns the area changed.
IRect CutoutLayer(Document& doc, const std::vector<Rgba>& original, const CutoutSettings& s);

// Effects > 3D Effects > Drop Shadow, as in PSP: a shape moved by the offset, blurred and coloured. Without a mask the
// shape is the pixels' own (their alpha) and the shadow goes beneath them; with a mask (the selection) the shape is
// the mask's, and the shadow falls on the pixels around it.
struct DropShadowSettings {
    int vertical = 10, horizontal = 10; // pixels, down and right
    int opacity = 50;                   // percent
    double blur = 5;                    // the soft edge's width, pixels
    Rgba color{0, 0, 0, 255};
};
void DropShadow(std::vector<Rgba>& px, int width, int height, const DropShadowSettings& s, const std::vector<uint8_t>* mask = nullptr);
// The drop shadow on the current layer (from the original pixels), through the selection's shape when there is
// one; returns the area changed.
IRect DropShadowLayer(Document& doc, const std::vector<Rgba>& original, const DropShadowSettings& s);

} // namespace pictur::doc
