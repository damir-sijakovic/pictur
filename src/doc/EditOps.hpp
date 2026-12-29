// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Clipboard and selection operations on a document (Edit and Selections menus).
// Callers push undo steps; these only change the document.

#include "doc/Document.hpp"
#include "doc/Selection.hpp"

#include <memory>
#include <vector>

namespace pictur::doc {

struct ClipImage {
    int width = 0, height = 0;
    std::vector<Rgba> px;
    // Where it was copied from (image pixels), for pasting back in the same place.
    int x = 0, y = 0;
    bool hasOrigin = false;
    // A vector object copied: its SVG content in image pixels, its box's top left at (0, 0) (px is it drawn, for
    // pasting where pixels are wanted).
    std::string svg;
    bool Empty() const { return px.empty(); }
};

// The selection (or the whole layer) of the current layer, or of the composite when merged.
// Pixels outside a soft selection fade out through alpha.
ClipImage CopySelection(Document& doc, bool merged);

std::unique_ptr<Document> DocumentFromClip(const ClipImage& clip);

// A new layer with the clip centred on the canvas.
// The clip in a new layer, where it was copied from (else centred).
void PasteAsLayer(Document& doc, const ClipImage& clip, const std::string& name);

// A floating selection with the clip centred on the canvas (or scaled into the current selection).
// transparent: pixels of the background colour become transparent.
// The clip as a floating selection centred on 'at' (image pixels), or on the image's centre when 'at' is null.
void PasteAsSelection(Document& doc, const ClipImage& clip, bool transparent, Rgba background, const PointF* at = nullptr);
void PasteIntoSelection(Document& doc, const ClipImage& clip);

// Layers > Matting and Selections > Matting: pixels blended with black or white at their edges (antialiased against
// that background) get their own colour back, c = (seen - (1 - a) x matte) / a, a being how much of the pixel is
// there: its alpha, times the selection (inSelection; not for a floating selection, whose alpha is the selection).
// Returns the changed area.
IRect RemoveMatte(Document& doc, bool white, bool inSelection);
// Selections > Matting > Defringe: selected pixels within 'width' (1..100) of the selection's edge take their colour
// from those further in, a step at a time (the fringe of an old background goes); alpha stays.
IRect Defringe(Document& doc, int width);

void InvertSelection(Document& doc);
// Adds neighbouring pixels of similar colour (Magic Wand tolerance) to the selection.
void GrowSelection(Document& doc, const std::vector<Rgba>& pixels, int tolerance);
// Selects every pixel in the image whose colour is close to a colour inside the selection.
void SelectSimilar(Document& doc, const std::vector<Rgba>& pixels, int tolerance);

} // namespace pictur::doc
