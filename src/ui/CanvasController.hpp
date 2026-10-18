#pragma once
// Draws image windows' canvases and runs the painting and selection tools on them.

#include "doc/Paint.hpp"
#include "doc/Retouch.hpp"
#include "doc/Selection.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/WindowManager.hpp"

#include <RmlUi/Core/Types.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
struct Rect;
}

namespace pictur::ui {

class ToolOptions;

class CanvasController {
public:
    struct Host {
        std::function<unsigned()> foreground, background;
        std::function<void(unsigned rgb, bool background)> setColor;
        // What the foreground (false) or background (true) style paints on a document: a pattern or
        // gradient, or null for a solid colour.
        std::function<std::shared_ptr<const doc::PaintSource>(bool background, doc::Document& doc)> paint;
        std::function<bool(bool background)> nullStyle; // the null style paints nothing
        // Texture the foreground (false) or background (true) paints through, or null.
        std::function<std::shared_ptr<const doc::TextureMask>(bool background)> texture;
        std::function<void(const std::string&)> status;
        std::function<void()> documentChanged; // pixels, undo state, layers or selection changed
    };

    CanvasController(Rml::ElementDocument* doc, WindowManager& windows, ToolOptions& tools, Host host);

    // Painters (registered by App).
    void DrawCanvas(NVGcontext* vg, Rml::Element* el, const Rect& content);
    void DrawOverview(NVGcontext* vg, const Rect& content);
    void ReleaseTexture(NVGcontext* vg, WindowManager::Image* image);

    // Mouse input; returns true when the event started a tool action.
    bool OnMouseDown(Rml::Event& event, Rml::Vector2f mouse);
    bool OnDoubleClick(Rml::Event& event, Rml::Vector2f mouse);
    void OnMouseMove(Rml::Vector2f mouse);
    void OnMouseUp();
    void Update(double now);
    bool Busy() const { return action_ != Action::None || !points_.empty(); }
    // Esc: cancels a point-to-point selection in progress. Returns true when something was cancelled.
    bool Cancel();
    void ToolChanged();

    // Colour of the composite under the mouse, if it is over an image.
    std::optional<doc::Rgba> PixelAt(Rml::Vector2f mouse, int* x = nullptr, int* y = nullptr);

    // Commands.
    void Undo();
    void Redo();
    void ZoomBy(int steps);
    void SetZoom(float zoom);
    void ApplyCrop(); // Crop tool: crop to the crop rectangle

private:
    enum class Action { None, Stroke, Airbrush, Select, Freehand, Pan, Dropper, OverviewPan, Move, CropDraw, CropMove };

    doc::BrushSettings ReadBrush() const;
    int ReadNum(const char* id, int fallback) const;
    int ReadSelect(const char* id, int fallback) const;
    bool ReadCheck(const char* id, bool fallback) const;
    void PickColor(Rml::Vector2f mouse, bool background);
    void PanOverview(Rml::Vector2f mouse);
    // Finishes a selection outline: rasterize, feather, combine with the current selection.
    void CommitSelection(const std::vector<doc::PointF>& polygon, bool antialias, int feather);
    void CommitMask(doc::Mask mask, int feather, const char* undoName);
    void DrawAnts(NVGcontext* vg, const Rect& r, float zoom, const std::vector<doc::OutlineRun>& runs, const Rect& visible);
    void DrawAntsPolygon(NVGcontext* vg, const Rect& r, float zoom, const std::vector<doc::PointF>& pts, bool closed);
    void UpdateCropOptions();
    // Starts dragging a layer (or, with floatSelection, the selected pixels lifted into a floating layer).
    bool StartMove(doc::Document& d, bool floatSelection, const char* undoName);
    bool OverSelection(WindowManager::Image* image, Rml::Vector2f window) const;
    void UpdateHoverCursor(Rml::Vector2f mouse);
    // Brush outline and precise crosshair under the mouse, drawn by inverting the screen.
    void DrawCursor(NVGcontext* vg, WindowManager::Image* image, const Rect& r);

    Rml::ElementDocument* doc_;
    WindowManager& windows_;
    ToolOptions& tools_;
    Host host_;

    Action action_ = Action::None;
    WindowManager::Image* target_ = nullptr;
    std::unique_ptr<doc::Stroke> stroke_;
    std::unique_ptr<doc::RetouchStroke> retouch_;
    std::string strokeName_;
    // Where the last brush stroke ended: Shift+click paints a straight line from there.
    WindowManager::Image* strokeEndImage_ = nullptr;
    Rml::Vector2f strokeEnd_{};
    bool rightButton_ = false;
    doc::Combine combine_ = doc::Combine::Replace;
    Rml::Vector2f startMouse_{}, lastMouse_{};
    Rml::Vector2f startImage_{}, lastImage_{};
    Rml::Vector2f startScroll_{};
    double now_ = 0, lastDab_ = 0;

    // Selection outline being drawn (image coordinates): drag shape, freehand path or point-to-point points.
    std::vector<doc::PointF> points_;
    WindowManager::Image* pointsImage_ = nullptr;

    // Mover.
    int moveLayer_ = -1;
    std::vector<doc::Rgba> moveFrom_;
    std::vector<uint8_t> moveMaskFrom_;

    // Crop tool rectangle (image coordinates) for one image.
    doc::IRect crop_;
    WindowManager::Image* cropImage_ = nullptr;
    doc::IRect cropFrom_;

    Rml::Element* cursorCanvas_ = nullptr; // canvas whose cursor is changed: "move" over the selection, "none" for precise cursors
    std::string cursorName_;
    Rml::Vector2f mouse_{};                 // last mouse position (window coordinates)
};

} // namespace pictur::ui
