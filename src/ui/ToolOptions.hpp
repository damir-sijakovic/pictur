// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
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

enum class ToolKind { Arrow, Zoom, Deform, Crop, Mover, Selection, Freehand, MagicWand, Dropper, Brush, Retouch, Eraser, Tube, Fill, Text, Draw, Shapes, Object,
    ScratchRemover, ArtBrush, OilBrush, InkBrush, Skin };

struct Tool {
    const char* id;
    const char* name;
    const char* icon;
    const char* status;
    ToolKind kind;
};

// The Cursor and Tablet tab. Shared by all tools, as in PSP.
struct CursorOptions {
    bool precise = false;  // crosshair instead of the tool cursor
    bool outline = false;  // brush outline around the mouse on the image
    bool varyOpacity = false, varyColor = false, varyWidth = false; // pressure sensitive tablet (not used yet)
};

// A picture tube offered in the Tube list, with the settings it starts with.
struct TubeChoice {
    std::string name;
    int step = 100;
    int placement = 0; // index in the Placement mode list (Random, Continuous)
    int selection = 0; // index in the Selection mode list (Random, Incremental, Angular, Pressure, Velocity)
};

class ToolOptions {
public:
    explicit ToolOptions(Rml::ElementDocument* doc);

    void BuildToolStrip();
    void Select(const std::string& toolId);
    // Toolbar groups: one button for several tools, showing the one last chosen; the triangle in its corner opens a
    // row of the others beside it.
    static const std::vector<std::vector<std::string>>& ToolGroups();
    void OpenToolFlyout(Rml::Element* button);
    void CloseToolFlyout();
    bool ToolFlyoutOpen() const { return toolFlyout_; }
    const Tool& Current() const { return *current_; }
    const CursorOptions& Cursor() const { return cursor_; }
    // The tubes in resources/tubes (set by App before the options are built).
    void SetTubes(std::vector<TubeChoice> tubes) { tubes_ = std::move(tubes); }
    // Preset Shapes: the shape names (resources/shapes), and the picker beside the shape preview.
    void SetShapes(std::vector<std::string> shapes) { shapes_ = std::move(shapes); }
    void OpenShapePicker();
    void CloseShapePicker();
    const std::vector<TubeChoice>& Tubes() const { return tubes_; }
    // Tube picker (a popup beside the Tool Options preview).
    void OpenTubePicker();
    void CloseTubePicker();
    void ChooseTube(const std::string& name);

    // Each tool keeps its own option values (while switching tools, and in pictur.db between sessions).
    void Capture(); // remember the values shown for the current tool
    void LoadState();
    void SaveState();
    static const std::vector<Tool>& Tools();

    // For the remote control: the current tool's options as shown (numbers with their range, drop-downs with
    // their choices, checkboxes), and setting them by id. SetOptions returns the ids the tool has no option for.
    struct OptionInfo {
        std::string id, kind, label, value; // kind: "number", "choice" or "check"
        int min = 0, max = 0;
        std::vector<std::string> choices;
    };
    std::vector<OptionInfo> DescribeOptions() const;
    std::vector<std::string> SetOptions(const std::map<std::string, std::string>& values);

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
    // The same with decimals: a numedit with decimals="N" holds and shows N places (its spin buttons step by step=""
    // , else 1 for whole numbers and 0.1 with decimals).
    static double NumEditNumber(Rml::Element* numedit);
    static void SetNumEditNumber(Rml::Element* numedit, double value);

private:
    static int GroupOf(const std::string& toolId); // -1: not in a group
    void ShowGroupButton(int group);
    std::map<int, std::string> groupTool_; // each group's tool shown on its button
    bool toolFlyout_ = false;

    std::string OptionsRml(const Tool& tool) const;
    void ShowTab(const std::string& tab);
    void SwitchRetouchMode();
    void SyncPreview();
    void Restore(); // apply remembered values to the options just built

    Rml::ElementDocument* doc_;
    const Tool* current_ = nullptr;
    std::map<std::string, std::map<std::string, std::string>> values_; // tool id -> option id -> value
    Rml::Element* barDrag_ = nullptr;
    bool dropDrag_ = false;
    float dragFromX_ = 0;
    double dragFromValue_ = 0;
    CursorOptions cursor_;
    std::vector<TubeChoice> tubes_;
    std::vector<std::string> shapes_;
    std::string retouchMode_ = "0"; // retouch mode whose brush the options show
    std::string tab_ = "main"; // shown Tool Options page ("main", "extra", "cursor"), kept when switching tools
};

} // namespace pictur::ui
