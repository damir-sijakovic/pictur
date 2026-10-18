#pragma once
// Clipboard and selection operations on a document (Edit and Selections menus).
// Callers push undo steps; these only change the document.

#include "doc/Document.hpp"

#include <memory>
#include <vector>

namespace pictur::doc {

struct ClipImage {
    int width = 0, height = 0;
    std::vector<Rgba> px;
    bool Empty() const { return px.empty(); }
};

// The selection (or the whole layer) of the current layer, or of the composite when merged.
// Pixels outside a soft selection fade out through alpha.
ClipImage CopySelection(Document& doc, bool merged);

std::unique_ptr<Document> DocumentFromClip(const ClipImage& clip);

// A new layer with the clip centred on the canvas.
void PasteAsLayer(Document& doc, const ClipImage& clip, const std::string& name);

// A floating selection with the clip centred on the canvas (or scaled into the current selection).
// transparent: pixels of the background colour become transparent.
void PasteAsSelection(Document& doc, const ClipImage& clip, bool transparent, Rgba background);
void PasteIntoSelection(Document& doc, const ClipImage& clip);

void InvertSelection(Document& doc);
// Adds neighbouring pixels of similar colour (Magic Wand tolerance) to the selection.
void GrowSelection(Document& doc, const std::vector<Rgba>& pixels, int tolerance);
// Selects every pixel in the image whose colour is close to a colour inside the selection.
void SelectSimilar(Document& doc, const std::vector<Rgba>& pixels, int tolerance);

} // namespace pictur::doc
