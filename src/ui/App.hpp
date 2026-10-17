#pragma once
// The main window: wires the RmlUi document to the menu, window and tool controllers.

#include "ui/MenuController.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/WindowManager.hpp"

#include <RmlUi/Core/EventListener.h>

#include <memory>
#include <string>

struct GLFWwindow;

namespace Rml {
class Context;
class ElementDocument;
} // namespace Rml

namespace pictur::ui {

class App final : public Rml::EventListener {
public:
    App(GLFWwindow* window, Rml::Context* context);
    ~App() override;

    bool Load(const std::string& resourceDir);
    void Update(double now);

    // Raw keyboard input before RmlUi sees it; returns true when consumed (menu keys, Alt).
    bool OnKey(int glfwKey, int action, int mods);

    // Mouse position and release straight from GLFW, so drags keep working outside elements.
    void OnRawMouseMove(float x, float y);
    void OnRawMouseUp();

    void ProcessEvent(Rml::Event& event) override;

    void Execute(const std::string& cmd, Rml::Element* source = nullptr);
    void SetStatus(const std::string& text);
    void RefreshImageState();
    void ShowDialog(const std::string& id);
    void CloseDialog();

    Rml::ElementDocument* Doc() const { return doc_; }
    Rml::Context* Context() const { return context_; }
    WindowManager& Windows() { return *windows_; }
    ToolOptions& Tools() { return *tools_; }

    unsigned Foreground() const { return fg_; }
    unsigned Background() const { return bg_; }

private:
    void OnMouseDown(Rml::Event& event);
    void OnClick(Rml::Event& event);
    void OnMouseMove(Rml::Event& event);
    void OnMouseOver(Rml::Event& event);
    void OnChange(Rml::Event& event);
    void UpdateTooltip(double now);
    void UpdateColors();
    void UpdateColorReadout(Rml::Element* field, Rml::Vector2f mouse);
    void TogglePalette(const std::string& paletteId, const std::string& buttonId);
    void UpdateNewImageMemory();

    GLFWwindow* window_;
    Rml::Context* context_;
    Rml::ElementDocument* doc_ = nullptr;
    std::unique_ptr<MenuController> menus_;
    std::unique_ptr<WindowManager> windows_;
    std::unique_ptr<ToolOptions> tools_;

    std::string defaultStatus_ = "For Help, press F1";
    unsigned fg_ = 0x0099FF, bg_ = 0x00CC00;

    // Tooltip state.
    Rml::Element* tipTarget_ = nullptr;
    double tipSince_ = 0;
    bool tipShown_ = false;
    Rml::Vector2f mouse_{};
    double now_ = 0;

    std::string openDialog_;
    bool altDown_ = false, altUsed_ = false;
};

} // namespace pictur::ui
