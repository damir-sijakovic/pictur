// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Colors > Split Channel, as in Paint Shop Pro 7: the image's colours taken apart into one greyscale image per
// channel (Red, Green, Blue; Hue, Saturation, Lightness; Cyan, Magenta, Yellow, Black).

#include "doc/Document.hpp"

#include <memory>
#include <string>
#include <vector>

namespace pictur::doc {

enum class ChannelSpace { Rgb, Hsl, Cmyk };

struct SplitChannel {
    std::string name; // "Red", "Hue", "Cyan"...
    std::unique_ptr<Document> image; // a Greyscale image of the source's size
};

// The visible layers merged (clear areas count as white), then split. Hue runs 0..255 around the colour wheel
// from red; Cyan, Magenta, Yellow and Black are how much ink (white: full).
std::vector<SplitChannel> SplitChannels(Document& doc, ChannelSpace space);

} // namespace pictur::doc
