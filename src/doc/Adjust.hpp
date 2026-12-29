// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Colors > Adjust: colour changes as a function of one pixel (most through per-channel lookup tables, one
// output level for each input level), applied to the current layer inside the selection. Alpha is never changed.

#include "doc/Document.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace pictur::doc {

using Lut = std::array<uint8_t, 256>;
using PixelOp = std::function<Rgba(Rgba)>; // the colour a pixel becomes (alpha is put back afterwards)

Lut IdentityLut();

// Brightness: -255..255 added to every level. Contrast: -100..100 percent, stretching the levels round
// the middle grey (128) along tan((c + 1) * pi / 4): -100 is flat grey, 0 unchanged, 100 a hard threshold.
// Brightness goes first, so a brightened image is then stretched round the same grey.
Lut BrightnessContrastLut(int brightness, int contrast);

// r, g and b each through their own table.
PixelOp LutOp(const Lut& r, const Lut& g, const Lut& b);

// Channel Mixer: each output channel is a mix of the source channels in percent (-200..200) plus a
// constant (-200..200 percent of full level). Monochrome: every output channel uses 'mono', giving grey.
struct MixerChannel {
    int red = 0, green = 0, blue = 0, constant = 0;
    bool operator==(const MixerChannel&) const = default;
};
PixelOp ChannelMixerOp(const std::array<MixerChannel, 3>& outputs, bool monochrome, const MixerChannel& mono);

// Color Balance: for shadows, midtones and highlights, shifts from -100 (cyan, magenta, yellow) to 100 (red,
// green, blue). Each range's shift is weighted by the pixel's lightness through smooth overlapping masks, so
// shadows mostly move dark pixels and highlights bright ones. Preserve luminosity keeps every pixel's lightness.
struct BalanceRange {
    int cyanRed = 0, magentaGreen = 0, yellowBlue = 0;
    bool operator==(const BalanceRange&) const = default;
};
enum class Tone { Shadows, Midtones, Highlights };
PixelOp ColorBalanceOp(const std::array<BalanceRange, 3>& ranges, bool preserveLuminosity);

// Gamma Correction: out = in^(1/gamma) (gamma above 1 brightens the middle levels).
Lut GammaLut(double gamma);

// Red/Green/Blue: -100..100 percent; a positive amount moves the level that far towards full, a negative one
// that far towards none, so no level is clipped.
Lut PercentLut(int percent);

// Threshold: pixels whose luminance is at least 'level' (1..255) become white, the rest black.
PixelOp ThresholdOp(int level);

// Highlight/Midtone/Shadow (0..100 each): shadow and highlight set where black and white fall (0 and 100 change
// nothing), midtone bends the levels between (50 changes nothing, higher is lighter). Linear works on each
// channel; Dynamic on the lightness, keeping each pixel's colour.
PixelOp HighlightMidtoneShadowOp(int shadow, int midtone, int highlight, bool dynamic);

// Levels: input levels inLow..inHigh stretched to outLow..outHigh, with gamma bending the middle.
struct LevelsChannel {
    int inLow = 0;
    double gamma = 1;
    int inHigh = 255, outLow = 0, outHigh = 255;
    bool operator==(const LevelsChannel&) const = default;
};
Lut LevelsLut(const LevelsChannel& levels);

// Curves: a smooth curve (natural cubic spline) through points (input, output) in 0..255, sorted by input;
// flat beyond the first and last point.
using CurvePoints = std::vector<std::pair<int, int>>;
Lut CurveLut(const CurvePoints& points);

// 'first' then 'then'.
Lut Compose(const Lut& first, const Lut& then);

// Hue/Saturation/Lightness: edits for Master and the six colour ranges (Reds, Yellows, Greens, Cyans, Blues,
// Magentas). Hue -180..180 degrees, saturation and lightness -100..100. A range edit acts fully within 15
// degrees of its colour and fades out over the next 30. Colorize: every pixel takes the Master hue
// (0..360 counted from -180) and saturation ((value + 100) / 2 percent), keeping its lightness.
struct HslEdit {
    int hue = 0, saturation = 0, lightness = 0;
    bool operator==(const HslEdit&) const = default;
};
PixelOp HueSaturationLightnessOp(const std::array<HslEdit, 7>& edits, bool colorize);

// Hue Map: hues 0, 36, ... 324 move to targets[i] (degrees), the hues between following smoothly;
// then saturation and lightness shifts (-100..100).
PixelOp HueMapOp(const std::array<int, 10>& targets, int saturation, int lightness);

// Posterize: each channel cut to 'levels' (2..255) evenly spaced levels, black and white included.
Lut PosterizeLut(int levels);
// Solarize: levels above 'threshold' (0..254) inverted, the rest kept.
Lut SolarizeLut(int threshold);

// Negative Image: every channel inverted (255 - level).
PixelOp NegativeOp();

// Colorize: every pixel takes one hue and saturation (0..255 each, as PSP counts them), keeping its luminance,
// so saturation 0 gives the grey picture.
PixelOp ColorizeOp(int hue, int saturation);

// HSL of r, g, b (0..1): hue in degrees, saturation and lightness 0..1; and back.
void RgbToHsl(float r, float g, float b, float& h, float& s, float& l);
void HslToRgb(float h, float s, float l, float& r, float& g, float& b);

// Colors > Histogram Functions, made from the current layer's pixels inside the selection (all of them when
// there is none; clear pixels not counted):
//  - Equalize: the brightness spread evenly over 0..255 (each pixel's channels all move by the same amount);
//  - Stretch: the darkest channel level to 0 and the lightest to 255, every channel alike.
PixelOp EqualizeOp(Document& doc);
PixelOp StretchOp(Document& doc);

void ApplyOp(std::vector<Rgba>& px, const PixelOp& op);

// The current layer becomes 'original' (the layer as it was) through the operation inside the edit area,
// soft selection edges mixing the two. Returns the area written.
IRect AdjustLayer(Document& doc, const std::vector<Rgba>& original, const PixelOp& op);

} // namespace pictur::doc
