// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Enhance Photo, with PSP 7's settings. Pictur's own methods from the textbook tools: grey-world white
// balance in linear light with a black-body tint, percentile levels with tone curves, vibrance-style saturation, line
// interpolation, block-edge smoothing, luma/chroma blurs, median-based scratch filling and wide unsharp masking.
// Alpha is left as it was.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

// Automatic Color Balance: a colour cast taken out (all of it with removeCast, else half) and the picture toned as
// if lit at 'temperature' kelvin (2500 warm .. 9300 cool, 6500 daylight as is), 'strength' (0..100) of the way.
void AutoColorBalance(std::vector<Rgba>& px, int width, int height, int strength, bool removeCast, int temperature);
// Automatic Contrast Enhancement: levels stretched to the picture's own darkest and lightest. bias 0 lighter, 1
// neutral, 2 darker; mild: half as strong; appearance 0 flat, 1 natural, 2 bold.
void AutoContrast(std::vector<Rgba>& px, int width, int height, int bias, bool mild, int appearance);
// Automatic Saturation Enhancement: colours brought towards a natural strength, dull ones most. bias 0 less
// colourful, 1 normal, 2 more; strength 0 weak, 1 normal, 2 strong; skin tones changed less when present.
void AutoSaturation(std::vector<Rgba>& px, int width, int height, int bias, int strength, bool skinTones);
// Deinterlace: the odd lines kept (the first, third ...) or the even ones, the others made from their neighbours.
void Deinterlace(std::vector<Rgba>& px, int width, int height, bool keepOdd);
// JPEG Artifact Removal: blockiness and ringing smoothed away, strength 0 low .. 3 maximum; 'crispness' (0..100)
// sharpens the result again.
void JpegArtifactRemoval(std::vector<Rgba>& px, int width, int height, int strength, int crispness);
// Moiré Pattern Removal: 'fineDetails' (0..20) softens fine patterns, 'bands' (0..20) smooths away colour bands.
void MoireRemoval(std::vector<Rgba>& px, int width, int height, int fineDetails, int bands);
// Automatic Small Scratch Removal: thin lines darker (dark) or lighter (light) than around them, by between 'lower'
// and 'upper' levels (0..100), filled in; strength 0 mild, 1 normal, 2 aggressive (wider scratches).
void ScratchRemoval(std::vector<Rgba>& px, int width, int height, int lower, int upper, int strength, bool dark, bool light);
// Clarify: local contrast brought up, 'strength' (1..5).
void Clarify(std::vector<Rgba>& px, int width, int height, int strength);
// Fade Correction: the colours of a faded photo restored, 'amount' (0..100).
void FadeCorrection(std::vector<Rgba>& px, int width, int height, int amount);

} // namespace pictur::doc
