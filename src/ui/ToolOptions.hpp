#pragma once
// The tool palette (left strip) and the Tool Options palette contents for each tool.

#include <map>
#include <string>
#include <vector>

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur::ui {

enum class ToolKind { Arrow, Zoom, Deform, Crop, Mover, Selection, Freehand, MagicWand, Dropper, Brush, Retouch, Eraser, Tube, Fill, Text, Draw, Shapes, Object };

struct Tool {
    const char* id;
    const char* name;
    const char* icon;
    const char* status;
    ToolKind kind;
    const char* color; // icon colour, to echo PSP's coloured tool glyphs
};

class ToolOptions {
public:
    explicit ToolOptions(Rml::ElementDocument* doc);

    void BuildToolStrip();
    void Select(const std::string& toolId);
    const Tool& Current() const { return *current_; }

    // Each tool keeps its own option values (while switching tools, and in pictur.db between sessions).
    void Capture(); // remember the values shown for the current tool
    void LoadState();
    void SaveState();
    static const std::vector<Tool>& Tools();

    // Numeric edits (.numedit): spin buttons, value bar and typing. Returns true when handled.
    bool OnClick(Rml::Event& event);
    bool OnMouseDown(Rml::Event& event);
    bool OnChange(Rml::Event& event);
    void OnMouseMove(float x);
    void OnMouseUp();

    // Fills an empty <div class="numedit" value=".." min=".." max=".."> with its parts.
    static void BuildNumEdits(Rml::Element* root);
    static int NumEditValue(Rml::Element* numedit);
    static void SetNumEditValue(Rml::Element* numedit, int value);

private:
    std::string OptionsRml(const Tool& tool) const;
    void SyncPreview();
    void Restore(); // apply remembered values to the options just built

    Rml::ElementDocument* doc_;
    const Tool* current_ = nullptr;
    std::map<std::string, std::map<std::string, std::string>> values_; // tool id -> option id -> value
    Rml::Element* barDrag_ = nullptr;
};

} // namespace pictur::ui
