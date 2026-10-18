#pragma once
// Draws image windows' canvases and runs the painting tools on them.

#include "doc/Paint.hpp"
#include "ui/WindowManager.hpp"

#include <RmlUi/Core/Types.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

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
        std::function<void(const std::string&)> status;
        std::function<void()> documentChanged; // pixels, undo state or selection changed
    };

    CanvasController(Rml::ElementDocument* doc, WindowManager& windows, ToolOptions& tools, Host host);

    // Painters (registered by App).
    void DrawCanvas(NVGcontext* vg, Rml::Element* el, const Rect& content);
    void DrawOverview(NVGcontext* vg, const Rect& content);
    void ReleaseTexture(NVGcontext* vg, WindowManager::Image* image);
    void SetVg(NVGcontext* vg) { vg_ = vg; }

    // Mouse input; returns true when the event started a tool action.
    bool OnMouseDown(Rml::Event& event, Rml::Vector2f mouse);
    void OnMouseMove(Rml::Vector2f mouse);
    void OnMouseUp();
    void Update(double now);
    bool Busy() const { return action_ != Action::None; }

    // Colour of the composite under the mouse, if it is over an image.
    std::optional<doc::Rgba> PixelAt(Rml::Vector2f mouse, int* x = nullptr, int* y = nullptr);

    // Commands.
    void Undo();
    void Redo();
    void SelectAll();
    void SelectNone();
    void ZoomBy(int steps);
    void SetZoom(float zoom);

private:
    enum class Action { None, Stroke, Airbrush, Select, Pan, Dropper, OverviewPan };

    doc::BrushSettings ReadBrush() const;
    int ReadNum(const char* id, int fallback) const;
    int ReadSelect(const char* id, int fallback) const;
    bool ReadCheck(const char* id, bool fallback) const;
    void PickColor(Rml::Vector2f mouse, bool background);
    void PanOverview(Rml::Vector2f mouse);

    Rml::ElementDocument* doc_;
    WindowManager& windows_;
    ToolOptions& tools_;
    Host host_;
    NVGcontext* vg_ = nullptr;

    Action action_ = Action::None;
    WindowManager::Image* target_ = nullptr;
    std::unique_ptr<doc::Stroke> stroke_;
    std::string strokeName_;
    bool rightButton_ = false;
    Rml::Vector2f startMouse_{}, lastMouse_{};
    Rml::Vector2f startImage_{};
    Rml::Vector2f startScroll_{};
    double now_ = 0, lastDab_ = 0;
};

} // namespace pictur::ui
