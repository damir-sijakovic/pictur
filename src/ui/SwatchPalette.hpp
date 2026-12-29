// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Color Palette (#pal-swatches): the GIMP palettes (.gpl) of resources/palettes in a dropdown, their colours in slots
// below as in the Color dialog. A left click makes a colour the foreground, a right click the background.
//
// The slots are drawn by one painter (palettes run to many thousands of colours), only the rows in view.

#include "doc/Document.hpp"

#include <RmlUi/Core/Types.h>

#include <map>
#include <string>
#include <vector>

namespace Rml {
class ElementDocument;
class Element;
} // namespace Rml

namespace pictur {
class NvgRenderer;
}

namespace pictur::ui {

class SwatchPalette {
public:
    // The palettes (.gpl) in these folders (an earlier folder's winning over a later one of the same name).
    SwatchPalette(Rml::ElementDocument* doc, std::vector<std::string> dirs) : doc_(doc), dirs_(std::move(dirs)) {}
    void RegisterPainters(NvgRenderer& renderer);

    // Lists the palettes in the dropdown and opens the one last chosen (settings).
    void Load();
    void SaveState() const;
    // A palette chosen in the dropdown; true when the event was the dropdown's.
    bool OnChange(Rml::Element* target);
    // The grid's height follows the palette's width (each frame).
    void Update();
    // The slot under the mouse: its colour, or -1 when there is none.
    int ColorAt(Rml::Element* target, Rml::Vector2f mouse) const;
    // Hover: the slot framed, its name and value for the status bar ("" when not over a slot).
    std::string Hover(Rml::Element* target, Rml::Vector2f mouse);

    struct Swatch {
        doc::Rgba color;
        std::string name;
    };
    // A .gpl file's colours (empty when it is not one).
    static std::vector<Swatch> ReadGpl(const std::string& path);

private:
    void Open(const std::string& name);
    int Columns() const;
    int Index(Rml::Element* target, Rml::Vector2f mouse) const;

    Rml::ElementDocument* doc_;
    std::vector<std::string> dirs_;
    std::map<std::string, std::string> files_; // each palette's file, by name
    std::vector<std::string> names_; // files, without .gpl
    std::string current_;
    std::vector<Swatch> swatches_;
    int hover_ = -1;
    float laidWidth_ = -1;
    size_t laidCount_ = 0;
};

} // namespace pictur::ui
