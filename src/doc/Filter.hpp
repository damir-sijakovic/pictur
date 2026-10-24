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
