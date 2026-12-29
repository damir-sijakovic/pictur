// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#pragma once
// Effects > Texture Effects > Plaid Generator: a tartan woven of up to six colours.
//
// After the Tartan Plaid Generator by &Toc (https://codepen.io/ol-ivier, MIT licence), itself after Niall's
// (https://codepen.io/niallains/pen/ExEOmdJ): a seeded random sett of stripes across half a tile, mirrored onto the
// other half, each stripe thread-wide bands one way and the other, the horizontal ones in a 45 degree twill and the
// vertical ones a little mixed with the ground colour, so the crossings look woven.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct PlaidSettings {
    std::vector<Rgba> colors; // 1..6; the stripes' and the ground's colours
    int thread = 6;           // one band's width in pixels (the tile is 50 of them)
    int density = 5;          // 3..10: how many of the places get a stripe (in tenths)
    unsigned seed = 1;
    bool twill = true;        // the horizontal bands in diagonal steps (else plain)
};

// Fills px (width x height) with the plaid, its tile starting at the top-left corner.
void GeneratePlaid(std::vector<Rgba>& px, int width, int height, const PlaidSettings& settings);

} // namespace pictur::doc
