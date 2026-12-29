// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Layer palette: one row per layer (top layer first) with name, visibility, opacity bar,
// blend mode and transparency lock, as in Paint Shop Pro 7. A vector layer folds open to a tree of its SVG objects,
// as PSP's vector layers show their objects.

#include "doc/Document.hpp"

#include <RmlUi/Core/Types.h>

#include <functional>
#include <map>
#include <set>
#include <string>

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur::ui {

class LayerPalette {
public:
    struct Host {
        std::function<doc::Document*()> document;              // the active image, or null
        std::function<void()> changed;                         // layers changed: refresh everything
        std::function<void(const std::string&, float, float)> popup; // open a popup menu at a window position
        std::function<void(int layer)> properties;             // open Layer Properties for a layer
        std::function<void(int layer, const std::string& path)> objectProperties; // open Vector Properties for an object
        std::function<void()> skinChosen; // a skin object chosen in the palette: its tool and settings shown
    };

    LayerPalette(Rml::ElementDocument* doc, Host host);

    // Rebuilds the rows when the layers differ from what is shown.
    void Refresh();
    void Update();

    bool OnMouseDown(Rml::Event& event, Rml::Vector2f mouse);
    bool OnDoubleClick(Rml::Event& event);
    void OnMouseMove(Rml::Vector2f mouse);
    void OnMouseUp();
    bool Busy() const { return drag_ != Drag::None; }
    // Renaming the current layer's chosen vector object in its row, as PSP: its name becomes a text box; Enter (or
    // clicking elsewhere) keeps the new name, Esc does not.
    void StartRename();
    bool Renaming() const { return renameLayer_ >= 0; }
    void RenameKey(bool keep); // Enter: true, Esc: false

    // Layer index (bottom = 0) the blend popup was opened for.
    int PopupLayer() const { return popupLayer_; }

private:
    enum class Drag { None, Opacity, Reorder, SkinReorder };

    int RowIndex(Rml::Element* el) const; // layer index of a row element, or -1
    void EndRename(bool keep);
    int renameLayer_ = -1;   // the object being renamed: its layer and path
    std::string renamePath_;
    bool renameFocused_ = false; // its box had the focus (losing it keeps the name)
    void SetOpacityFromMouse(float x);
    void ShowDropTarget(int target);
    void ShowSkinDropTarget(int target); // a skin object being dragged: where it would go (its new index)

    Rml::ElementDocument* doc_;
    Host host_;
    std::string shown_; // signature of the rows currently built
    // Unfolded vector layers and groups, per image: "layer index#object path" ("" path for the layer itself).
    std::map<const doc::Document*, std::set<std::string>> unfolded_;
    bool Unfolded(const doc::Document* d, int layer, const std::string& path) const;
    std::string Shown(doc::Document* d) const; // what the rows show: layers, objects and folds
    std::string ShownKey(doc::Document* d) const; // what Refresh compares: Shown and the tab
    Drag drag_ = Drag::None;
    int dragLayer_ = -1;
    int dropTarget_ = -1;
    int dragSkin_ = -1; // the skin object being dragged (in dragLayer_)
    bool dragStarted_ = false;
    Rml::Vector2f dragStart_{};
    Rml::Element* opacityBar_ = nullptr;
    int popupLayer_ = -1;
    int tab_ = 0; // the properties tab shown: layer, mask, group links
};

} // namespace pictur::ui
