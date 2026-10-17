#pragma once
// MDI image windows inside the workspace, and the floating roll-up palettes.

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
        std::string layer;
        int width = 0, height = 0;
        bool transparent = true;
        unsigned background = 0xFFFFFF;
        bool minimized = false, maximized = false;
        float restoreX = 0, restoreY = 0, restoreW = 0, restoreH = 0;
        std::string Title() const;
    };

    // onChanged runs when images are created, closed or activated.
    WindowManager(Rml::ElementDocument* doc, std::function<void()> onChanged);

    Image* CreateImage(int width, int height, bool transparent, unsigned background);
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

    // Commands from caption buttons: win.min / win.max / win.close / palette.pin / palette.close.
    bool Command(const std::string& cmd, Rml::Element* source);

    // Palettes.
    void SetPaletteVisible(const std::string& id, bool visible);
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
    Rml::Element* lastCaptionEl_ = nullptr;
    double lastCaptionTime_ = 0;
    std::vector<PaletteState> palettes_;
};

} // namespace pictur::ui
