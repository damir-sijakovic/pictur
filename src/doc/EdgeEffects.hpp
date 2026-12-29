// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > Edge (PSP 7 has no dialogs for these: they apply at once). Pictur's own, from the textbook operators:
// grey-level morphology (3 x 3 maximum and minimum), unsharp masking against the 3 x 3 mean, Sobel gradients.
// Alpha is left as it was.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

enum class EdgeEffect { Dilate, Erode, Enhance, EnhanceMore, FindAll, FindHorizontal, FindVertical, TraceContour };

// Dilate: each pixel the brightest of its 3 x 3 (light areas grow); Erode: the darkest (dark areas grow).
// Enhance (More): edges crisper, each pixel pushed away from its neighbours' average.
// Find All / Horizontal / Vertical: the edges (all, those across the rows, those down the columns) bright in their
// own colours on black. Trace Contour: thin outlines in the picture's colours around strong contrast, on white.
void ApplyEdgeEffect(std::vector<Rgba>& px, int width, int height, EdgeEffect effect);

} // namespace pictur::doc
