// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// MDI image windows inside the workspace, and the floating roll-up palettes.

#include "app/UiScale.hpp"
#include "doc/Document.hpp"

#include <RmlUi/Core/Types.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur::ui {

class WindowManager {
public:
    struct Image {
        Rml::Element* el = nullptr;
        std::string name;
        std::unique_ptr<doc::Document> doc;
        float zoom = 1.f;
        int texture = -1;       // NanoVG image of the composite (nearest filtering, zoom >= 1), owned by the canvas painter
        int smoothTexture = -1; // linear filtering, created on demand for zoom < 1
        int wrapTexture = -1;   // repeating, for View > Wrap Around Edit (created on demand)
        int texW = 0, texH = 0; // size the textures were made for
        int generation = 0;     // Document::Generation() the window was laid out for
        bool minimized = false, maximized = false;
        float restoreX = 0, restoreY = 0, restoreW = 0, restoreH = 0;
        int Width() const { return doc->Width(); }
        int Height() const { return doc->Height(); }
        std::string Title() const;
    };

    // An image's zoom is in layout units (the interface's, see UiScale): image pixels to interface pixels. As
    // shown, 1 is one image pixel to one screen pixel at any UI scale.
    static float ShownZoom(float zoom) { return zoom * UiScale(); }
    static float LayoutZoom(float shown) { return shown / UiScale(); }
    // "1:1", "3:1", "1:4", as shown.
    static std::string ZoomLabel(float zoom);
    // Next zoom level up (steps > 0) or down, as PSP's zoom tool steps (the levels as shown).
    static float StepZoom(float zoom, int steps);

    // onChanged runs when images are created, closed or activated.
    WindowManager(Rml::ElementDocument* doc, std::function<void()> onChanged);

    Image* CreateImage(std::unique_ptr<doc::Document> document);
    // Zooms keeping the image point under 'anchor' (window coordinates) in place; no anchor keeps the view centre.
    void SetZoom(Image* image, float zoom, const Rml::Vector2f* anchor = nullptr);
    void UpdateTitle(Image* image);
    // Re-lays out the canvas and rulers after the image size changed (crop, undo of a crop).
    void SyncCanvasSize(Image* image);
    // Image coordinates of a window position over the image's canvas.
    Rml::Vector2f ToImage(Image* image, Rml::Vector2f window) const;
    Rml::Element* Viewport(Image* image) const;
    std::function<void(Image*)> onClosing; // release textures etc.
    void Close(Image* image);
    void CloseAll();
    void Activate(Image* image);
    void Cascade();
    void Tile(bool vertical);
    void FitToImage(Image* image);
    void SetRulers(bool visible);
    bool Rulers() const { return rulers_; }

    Image* Active() const { return active_; }
    const std::vector<std::unique_ptr<Image>>& Images() const { return images_; }
    Image* FindByElement(Rml::Element* el) const;
    // Which window edges (1 left, 2 right, 4 top, 8 bottom) are within grabbing distance of the mouse.
    int EdgesAt(Image* image, Rml::Vector2f mouse) const;
    int EdgesAt(Rml::Element* window, Rml::Vector2f mouse) const;
    // Resizable palettes (class "resizable"): edges under the mouse; only sideways while rolled up.
    int PaletteEdgesAt(Rml::Element* palette, Rml::Vector2f mouse) const;
    void UpdateEdgeCursor(Rml::Vector2f mouse);

    // Commands from caption buttons: win.min / win.max / win.close / palette.pin / palette.close.
    bool Command(const std::string& cmd, Rml::Element* source);

    // Palette positions, pin state and visibility, in pictur.db.
    void LoadState();
    void SaveState() const;

    // Palettes.
    // placeAtTop: a palette being reopened goes to the workspace's top-left corner, just below the
    // toolbar, so one dragged off screen can be brought back by closing and reopening it.
    void SetPaletteVisible(const std::string& id, bool visible, bool placeAtTop = false);
    bool IsPaletteVisible(const std::string& id) const;
    std::function<void(const std::string& id, bool visible)> onPaletteVisibility;

    // Mouse; each returns true when handled.
    bool OnMouseDown(Rml::Event& event, Rml::Vector2f mouse);
    bool OnDoubleClick(Rml::Event& event);
    void OnMouseMove(Rml::Vector2f mouse);
    void OnMouseUp();
    bool Dragging() const { return drag_.el != nullptr; }

    void Update(double now, Rml::Vector2f mouse);

private:
    struct Drag {
        Rml::Element* el = nullptr;
        Rml::Vector2f startMouse{}, startPos{}, startSize{};
        int edges = 0; // 0 = move; bit 1 left, 2 right, 4 top, 8 bottom
        Rml::Element* stretch = nullptr; // resizable palettes: the part that takes the height change
        float stretchStart = 0;
    };
    struct PaletteState {
        Rml::Element* el;
        double lastInside = 0;
    };

    Rml::Vector2f WorkspaceSize() const;
    void Restack();
    void UpdateCaptionButtons(Image* image);
    void LayoutMinimized();
    void UpdateRulers(Image* image);
    void SetRect(Rml::Element* el, float x, float y, float w, float h);

    Rml::ElementDocument* doc_;
    Rml::Element* workspace_;
    std::function<void()> onChanged_;
    std::vector<std::unique_ptr<Image>> images_; // stacking order, last is on top
    Image* active_ = nullptr;
    int counter_ = 0;
    bool rulers_ = true;
    Drag drag_;
    Rml::Element* edgeCursorEl_ = nullptr; // image window showing a resize cursor
    Rml::Element* splitDrag_ = nullptr;   // .vsplit divider being dragged
    void SetSplit(Rml::Element* divider, float ratio);
    Rml::Element* lastCaptionEl_ = nullptr;
    double lastCaptionTime_ = 0;
    std::vector<PaletteState> palettes_;
};

} // namespace pictur::ui
