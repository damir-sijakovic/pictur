// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Filling a hole from the rest of the picture (the Scratch Remover): exemplar-based image completion. The hole is
// filled coarse to fine on an image pyramid (Wexler, Shechtman, Irani, "Space-Time Completion of Video", 2007); at each
// size every patch touching the hole is matched to a patch of the known picture with PatchMatch (Barnes, Shechtman,
// Finkelstein, Goldman, 2009), and each hole pixel becomes the weighted vote of the patches over it. Texture and
// lines run on through the hole instead of being blurred across it.

#include "doc/Document.hpp"

#include <cstdint>
#include <vector>

namespace pictur::doc {

// Fills the pixels where 'mask' (width x height) is above 0 from the picture around them, mixing by mask / 255 so
// soft edges blend. Only a neighbourhood of the hole is searched (fast for scratches).
void Inpaint(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& mask);

// The Scratch Remover's box from (x0, y0) to (x1, y1), 'boxWidth' pixels wide: square ends, or pointed ends (each
// tapering over half the width). 255 inside, antialiased at the edges.
std::vector<uint8_t> ScratchBox(int width, int height, float x0, float y0, float x1, float y1, float boxWidth, bool pointed);

} // namespace pictur::doc
