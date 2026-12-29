// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// File > Preferences > Color Scheme (#dlg-colorscheme): the colour scheme, as Windows 98's Appearance tab. A preview of
// windows, a menu, a text field, a button and a tooltip in the scheme being edited; the scheme list (built-in ones
// from resources/schemes, saved ones from ~/.config/pictur/schemes) with Save As and Delete; and a row for every
// item with its colour slots. A click in the preview picks the item drawn there.

#include "gfx/Scheme.hpp"

#include <RmlUi/Core/Types.h>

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

class ColorSchemeDialog {
public:
    ColorSchemeDialog(Rml::ElementDocument* doc, std::string builtinDir, std::string userDir)
        : doc_(doc), builtinDir_(std::move(builtinDir)), userDir_(std::move(userDir))
    {
    }
    void RegisterPainters(NvgRenderer& renderer);

    // Opens on the current scheme.
    void Prepare();
    const scheme::Scheme& Edited() const { return edit_; }

    // A colour slot clicked: its key (the caller opens the Color dialog), else "". Rows and the preview pick an item.
    std::string OnClick(Rml::Element* target, Rml::Vector2f mouse);
    bool OnChange(Rml::Element* target);
    void SetColor(const std::string& key, unsigned rgb);

    // Save As: false (and why) when the name cannot be used.
    bool SaveAs(const std::string& name, std::string& error);
    bool CanDelete() const;
    void DeleteCurrent();

private:
    struct Entry {
        std::string name, path;
        bool user = false;
    };
    void ScanSchemes();
    void ShowSchemeList();
    void BuildRows();
    void SelectItem(int item);
    void UpdateDeleteButton();

    Rml::ElementDocument* doc_;
    std::string builtinDir_, userDir_;
    std::vector<Entry> schemes_;
    scheme::Scheme edit_;
    bool modified_ = false;
    bool fillingList_ = false; // the scheme list being rebuilt: its change events are not choices
    int item_ = 0;
    // Where the preview drew each item (relative to the preview), for clicks.
    struct Hit {
        float x, y, w, h;
        int item;
    };
    std::vector<Hit> hits_;
};

} // namespace pictur::ui
