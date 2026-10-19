#pragma once
// Colors > Adjust: colour changes as a function of one pixel (most through per-channel lookup tables, one
// output level for each input level), applied to the current layer inside the selection. Alpha is never changed.

#include "doc/Document.hpp"

#include <array>
#include <cstdint>
#include <functional>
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

void ApplyOp(std::vector<Rgba>& px, const PixelOp& op);

// The current layer becomes 'original' (the layer as it was) through the operation inside the edit area,
// soft selection edges mixing the two. Returns the area written.
IRect AdjustLayer(Document& doc, const std::vector<Rgba>& original, const PixelOp& op);

} // namespace pictur::doc
