// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Histogram Window (#pal-histogram), as in Paint Shop Pro 7: how many pixels have each value 0..255 of the red,
// green, blue, greyscale, hue, saturation and lightness channels, drawn for the checked channels. Values of the
// display channel are picked in the graph (pointing at one, or dragging over a range) and its statistics shown:
// the share of pixels in, below and above the range, the mean and the median.
//
// The pixels are the current layer's (or with Sample merged, the image as shown), only those selected with Selection
// only; fully transparent pixels are not counted. Counted again when the image changes, at most a few times a second.

#include <RmlUi/Core/Types.h>

#include <array>
#include <cstdint>
#include <string>

namespace Rml {
class ElementDocument;
class Element;
} // namespace Rml

namespace pictur {
class NvgRenderer;
}

namespace pictur::doc {
class Document;
}

namespace pictur::ui {

class HistogramPalette {
public:
    enum Channel { Red, Green, Blue, Grey, Hue, Saturation, Lightness, kChannels };

    explicit HistogramPalette(Rml::ElementDocument* doc) : doc_(doc) {}
    void RegisterPainters(NvgRenderer& renderer);
    void LoadState();
    void SaveState() const;

    // Each frame: counts again when the image or the settings changed.
    void Update(doc::Document* d, double now);
    // The graph: press and drag to pick a range of values; true when the press was the graph's.
    bool OnMouseDown(Rml::Element* target, Rml::Vector2f mouse);
    void OnMouseMove(Rml::Vector2f mouse);
    void OnMouseUp();

private:
    int ValueAt(Rml::Vector2f mouse) const; // 0..255 at the mouse's x in the graph, or -1 outside it
    void Count(doc::Document& d);
    void ShowStats();
    bool Shown(Channel c) const;

    Rml::ElementDocument* doc_;
    std::array<std::array<uint32_t, 256>, kChannels> counts_{};
    uint64_t total_ = 0;
    // What was counted, to know when to count again.
    const doc::Document* counted_ = nullptr;
    unsigned changes_ = 0;
    int layer_ = -1, layers_ = 0;
    bool merged_ = false, selectionOnly_ = false;
    double countedAt_ = -1;
    bool dirty_ = true;
    // Picked values: a range (from <= to), or -1; the value pointed at, or -1.
    int from_ = -1, to_ = -1, hover_ = -1;
    bool dragging_ = false;
    int dragStart_ = -1;
    std::string shownStats_;
};

} // namespace pictur::ui
