// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Greyscale and Palette images (Paint Shop Pro 7): the colour panel shows the image's palette instead of the
// colour field, the colour swatches open Select Color From Palette instead of the Color dialog, and
// Colors > Edit Palette changes the palette (double-click an entry to edit it in the Color dialog).

#include "doc/Palette.hpp"

#include <functional>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
class NvgRenderer;
struct Rect;
} // namespace pictur

namespace pictur::ui {

class PaletteDialogs {
public:
    using DocumentFn = std::function<doc::Document*()>;

    PaletteDialogs(Rml::ElementDocument* doc, DocumentFn active) : doc_(doc), active_(std::move(active)) {}

    void RegisterPainters(NvgRenderer& renderer);

    // Select Color From Palette, starting at the entry nearest 'current'.
    void PreparePick(const std::vector<doc::Rgba>& palette, unsigned current);
    unsigned Picked() const; // the chosen colour as 0xRRGGBB
    // Edit Palette for the image.
    void PrepareEdit(const doc::Document& d);
    int SelectedIndex() const { return selected_; }
    unsigned Entry(int index) const;
    void SetEntry(int index, unsigned rgb);
    void Revert();
    // OK in Edit Palette: the new palette into the image, with an undo step.
    void AcceptEdit(doc::Document& d);

    // A click in a palette grid chooses the entry. Returns true when it took the click.
    bool OnClick(Rml::Event& event, float x, float y);
    // Entry under (x, y) in a dialog grid, -1 for none.
    int GridCell(Rml::Element* grid, float x, float y) const;
    // Entry under (x, y) in the colour panel's palette field, -1 for none.
    int FieldCell(Rml::Element* field, float x, float y) const;
    void Update(const std::string& dialog); // follows the Sort order

private:
    void ShowInfo();
    const char* Prefix() const { return editing_ ? "pe" : "pp"; }

    Rml::ElementDocument* doc_;
    DocumentFn active_;
    std::vector<doc::Rgba> palette_, original_; // shown and as opened (for Revert)
    std::vector<int> order_;                    // display position -> entry
    int selected_ = 0;
    int sort_ = -1;
    bool editing_ = false;
};

} // namespace pictur::ui
