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
// linearLight false blurs the stored (perceptual) values instead, as the sharpen filters compare them.
void GaussianBlur(std::vector<Rgba>& px, int width, int height, double sizeX, double sizeY, GaussFilter filter, Abyss abyss,
    bool linearLight = true);

// Effects > Sharpen, as GIMP's.
// Unsharp Mask: the difference from a Gaussian blur of 'radius' (standard deviation, pixels) is added back
// 'amount' times where it is at least 'threshold' (0..1 of full level).
void UnsharpMask(std::vector<Rgba>& px, int width, int height, double radius, double amount, double threshold);
// High Pass: what a Gaussian blur of 'stdDev' takes away, on middle grey, scaled by 'contrast' (0..5).
void HighPass(std::vector<Rgba>& px, int width, int height, double stdDev, double contrast);
// NL Filter: each pixel against six neighbours sampled on a hexagon of 'radius' (0.33..1 pixel) round it.
// Alpha trimmed mean: the mean once alpha (0..0.5; 0 the mean, 0.5 the median) of the extremes is dropped,
// smoothing noise. Optimal estimation: smooths where the area varies less than noise of size alpha, keeping
// edges. Edge enhancement: pushes the pixel away from its neighbours' mean by alpha (0.1..0.9).
enum class NlMode { AlphaTrimmedMean, OptimalEstimation, EdgeEnhancement };
void NlFilter(std::vector<Rgba>& px, int width, int height, NlMode mode, double alpha, double radius);

// Effects > Edge Detect, as GIMP's.
// Difference of Gaussians: a blur of radius1 less a blur of radius2 (standard deviations, pixels): the edges and
// details between those two sizes, on black.
void DifferenceOfGaussians(std::vector<Rgba>& px, int width, int height, double radius1, double radius2);
// Edge: each channel's edge strength by a 3 x 3 operator, times amount (1..10). Border: what lies past the edges.
enum class EdgeAlgorithm { Sobel, PrewittCompass, Gradient, Roberts, Differential, Laplace };
enum class EdgeBorder { Clamp, Loop, Black };
void EdgeDetect(std::vector<Rgba>& px, int width, int height, EdgeAlgorithm algorithm, double amount, EdgeBorder border);
// Image Gradient: the brightness gradient (central differences) as its magnitude (grey), its direction (grey,
// angle from 0 to a full turn) or both (direction as hue, magnitude as brightness).
enum class GradientOutput { Magnitude, Direction, Both };
void ImageGradient(std::vector<Rgba>& px, int width, int height, GradientOutput output);

// Effects > Noise, as GIMP's.
// CIE LCh Noise: each pixel's lightness (0..100), chroma (0..100) and hue (degrees) moved by random amounts up to
// those distances, either way. Dulling (1..8) takes the smallest of that many draws, so higher dulling gives
// subtler noise. The noise is fixed by the seed and the pixel position.
void CieLchNoise(std::vector<Rgba>& px, int width, int height, int dulling, double lightness, double chroma, double hue, unsigned seed);

// The current layer becomes 'original' through fn inside the edit area, soft selection edges mixing the two.
// Returns the area written.
IRect FilterLayer(Document& doc, const std::vector<Rgba>& original, const AreaFn& fn);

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

// Effects > Artistic > Apply Canvas, as GIMP's: a woven canvas texture (Pictur's own, tiling every 120 pixels) added
// to the picture, lit from one corner (direction: 0 top-right, 1 top-left, 2 bottom-left, 3 bottom-right) and as
// deep as 'depth' (1..50). Transparency stays.
void ApplyCanvas(std::vector<Rgba>& px, int width, int height, int direction, int depth);

// Effects > Artistic > Oilify, as GIMP's: each pixel the most common colours in a circle of 'radius' (1..25) around
// it, as if painted in oil. Values fall into 'intensities' (8..256) bins; the fuller a bin the more it counts, by its
// count to the power 'exponent' (1..20). Intensity mode bins whole colours by brightness (keeping them true); else each
// channel on its own.
void Oilify(std::vector<Rgba>& px, int width, int height, int radius, int exponent, int intensities, bool intensityMode);

// Effects > Artistic > Photocopy, as GIMP's: the picture in black and white, as a photocopier prints it. The
// lightness blurred a little (less the sharper) is compared with it blurred over 'maskRadius' (0..50): darker than
// around it goes towards black, lighter towards white, 'percentBlack' and 'percentWhite' (0..1) of those reaching it.
void Photocopy(std::vector<Rgba>& px, int width, int height, double maskRadius, double sharpness, double percentBlack, double percentWhite);

// Effects > Artistic > Simple Linear Iterative Clustering, as GIMP's (SLIC superpixels): the picture in regions of
// about 'size' pixels (2..1000) across, each in its average colour. Pixels join the nearest region centre by colour
// (CIE Lab) and distance; 'compactness' (1..40) weighs distance more, for rounder regions; 'iterations' (1..30)
// refines the regions.
void Slic(std::vector<Rgba>& px, int width, int height, int size, int compactness, int iterations);

// Effects > Artistic > Softglow, as GIMP's: the bright parts glow. The lightness through an S curve (steeper the
// sharper, 0..1) and scaled by 'brightness' (0..1) is blurred over 'radius' (1..50) and screened over the picture.
void Softglow(std::vector<Rgba>& px, int width, int height, double radius, double brightness, double sharpness);

// Effects > Artistic > Waterpixels, as GIMP's: superpixels grown by a watershed. The picture's edges (its colour
// gradient after blurring by 'smoothness', 0..1000) plus 'regularization' (0..50) times the distance to the nearest
// cell centre of a 'size' grid (8..1000) are flooded from one seed per cell, the weakest edge near its middle; each
// region is filled with its average colour, or a random one.
void Waterpixels(std::vector<Rgba>& px, int width, int height, int size, double smoothness, int regularization, bool randomColors);

// Effects > Artistic > Glass Tile, as GIMP's: the picture seen through glass blocks of tileWidth x tileHeight pixels
// (10..500). In each block a pixel shows the picture twice as far from the block's centre, so every block holds a
// smaller view of the picture around it.
void GlassTile(std::vector<Rgba>& px, int width, int height, int tileWidth, int tileHeight);

// Effects > Artistic > Cartoon, as GIMP's: dark ink where the picture is darker than its surroundings. The lightness
// blurred a little is compared with it blurred over 'maskRadius'; where it is darker, it is darkened, the darkest
// 'percentBlack' (0..1) of those turning black. Colours keep their hue (only the lightness changes).
void Cartoon(std::vector<Rgba>& px, int width, int height, double maskRadius, double percentBlack);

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
