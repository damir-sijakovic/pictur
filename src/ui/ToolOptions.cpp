// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/ToolOptions.hpp"

#include "gfx/LineStyles.hpp"
#include "doc/ArtBrush.hpp"
#include "doc/Retouch.hpp"

#include "ui/UiUtil.hpp"
#include "app/SettingsDb.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

// RML snippets for the option controls.
std::string Num(const char* id, const char* label, int value, int min, int max)
{
    return std::format(R"(<div class="optcell"><div class="optlabel">{}</div><div class="numedit" id="{}" value="{}" min="{}" max="{}"/></div>)",
        label, id, value, min, max);
}

std::string Combo(const char* id, const char* label, std::initializer_list<const char*> options, size_t selected = 0, int width = 0)
{
    std::string s = std::format(R"(<div class="optcell wide"{}><div class="optlabel">{}</div><select id="{}">)",
        width ? std::format(R"( style="width: {}px;")", width) : "", label, id);
    size_t i = 0;
    for (const char* o : options)
        s += std::format(R"(<option value="{}"{}>{}</option>)", i, i == selected ? R"( selected="")" : "", o), ++i;
    return s + "</select></div>";
}

std::string Check(const char* id, const char* label, bool checked, bool enabled = true)
{
    return std::format(R"(<div class="checkrow{}"><input type="checkbox" class="checkbox" id="{}"{}{}/><span>{}</span></div>)",
        enabled ? "" : " disabled", id, checked ? R"( checked="")" : "", enabled ? "" : R"( disabled="")", label);
}

std::string Row(const std::string& content)
{
    return R"(<div class="optrow">)" + content + "</div>";
}

// Width, Line style (Custom..., not yet) and the line style list, as PSP's Draw and Text tools have them: each style
// drawn ("line-style" painter) with its number and name.
std::string LineStyleRows(int width)
{
    const std::string list =
        R"(<div class="optcell wide" style="width: 166px;"><select id="opt-linestyle" class="ls-select">)" + LineStyleOptions(0) + "</select></div>";
    return Row(Num("opt-width", "Width:", width, 1, 255)) +
        Row(R"(<div class="optcell wide" style="width: 166px;"><div class="optlabel">Line style:</div>)"
            R"(<div class="button" disabled="" style="width: 70px;" tip="Custom line styles are not available yet">Custom...</div></div>)") +
        Row(list);
}

// Tab strip: one tab per page (id, icon, tooltip); 'selected' is the shown page's id. 'reset': a button that puts
// the tool's options back to their defaults, beside Help.
std::string Tabs(const std::vector<std::array<const char*, 3>>& pages, const std::string& selected, bool reset)
{
    std::string rml = R"(<div class="tabs">)";
    for (const auto& [id, icon, tip] : pages)
        rml += std::format(R"(<tab class="{}" tab="{}" icon="{}" tip="{}"/>)", selected == id ? "sel" : "", id, icon, tip);
    rml += R"(<div class="fill"/>)";
    if (reset)
        rml += R"(<div class="reset" tip="Reset" status="Reset this tool's options to their defaults."/>)";
    return rml + R"(<div class="help" tip="Help" status="Show help for this tool."/></div>)";
}

int ParseInt(const std::string& s, int fallback)
{
    int v = fallback;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

} // namespace

const std::vector<Tool>& ToolOptions::Tools()
{
    static const std::vector<Tool> tools = {
        {"arrow", "Arrow", "pointer", "Click and drag to scroll the image. Select an image by clicking on it.", ToolKind::Arrow},
        {"zoom", "Zoom", "zoom", "Left click to zoom in, right click to zoom out.", ToolKind::Zoom},
        {"deform", "Deform", "shape", "Rotate, resize, skew or distort the layer or selection.", ToolKind::Deform},
        {"crop", "Crop", "crop", "Click and drag to define the crop area. Double click inside it to crop.", ToolKind::Crop},
        {"mover", "Mover", "arrows-move", "Move the selected area or layer.", ToolKind::Mover},
        {"selection", "Selection", "marquee-2", "Click and drag to make a selection.", ToolKind::Selection},
        {"freehand", "Freehand", "lasso", "Click and drag to make a freehand selection.", ToolKind::Freehand},
        {"magicwand", "Magic Wand", "wand", "Click to select an area of similar color.", ToolKind::MagicWand},
        {"dropper", "Dropper", "color-picker", "Left click to pick the foreground color, right click for the background color.", ToolKind::Dropper},
        {"paintbrush", "Paint Brush", "brush", "Paint with the foreground (left) or background (right) color.", ToolKind::Brush},
        {"clone", "Clone Brush", "rubber-stamp", "Right click to set the source, then paint with the left button.", ToolKind::Brush},
        {"replacer", "Color Replacer", "replace", "Replace the background color with the foreground color.", ToolKind::Brush},
        {"retouch", "Retouch", "hand-finger", "Retouch the image: lighten, darken, soften, sharpen, smudge...", ToolKind::Retouch},
        // PSP's Scratch Remover: a box dragged along a flaw, filled from the picture around it.
        {"scratch", "Scratch Remover", "bandage", "Remove scratches and other flaws: drag a box along one.", ToolKind::ScratchRemover},
        {"eraser", "Eraser", "eraser", "Erase an area on the image.", ToolKind::Eraser},
        {"tube", "Picture Tube", "cylinder", "Paint with picture tube images.", ToolKind::Tube},
        {"airbrush", "Airbrush", "spray", "Spray paint with the foreground or background color.", ToolKind::Brush},
        {"oilbrush", "Oil Brush", "palette", "Paint with wet oil paint: the bristles lay it and push it around, colours mix as paint does.", ToolKind::OilBrush},
        {"artbrush", "Art Brush", "boom", "Paint with generative brushes: sketchy, shaded, fur, web, ribbon, crayon, ink, marker...", ToolKind::ArtBrush},
        // After Atrament (Jakub Fiala, MIT): a smoothed pen whose line swells with speed.
        {"inkbrush", "Ink Brush", "ink-pen", "Draw with a smooth ink pen: the line swells as you move faster. Right button: the background color.", ToolKind::InkBrush},
        {"fill", "Flood Fill", "bucket-droplet", "Fill an area with the current style.", ToolKind::Fill},
        {"text", "Text", "letter-a", "Click on the image to add text.", ToolKind::Text},
        {"draw", "Draw", "line", "Draw lines and curves.", ToolKind::Draw},
        {"shapes", "Preset Shapes", "triangle-square-circle", "Draw rectangles, ellipses, stars and other shapes.", ToolKind::Shapes},
        // Nine-slice pictures on Skin Layers (buttons, panels, frames whose border keeps its size).
        {"skin", "Skin Object", "slice", "Click a skin object to choose it; drag it or its handles. Set up a picture in Tool Options and Apply.", ToolKind::Skin},
        {"object", "Object Selector", "vector-triangle", "Select and edit vector objects.", ToolKind::Object},
    };
    return tools;
}

ToolOptions::ToolOptions(Rml::ElementDocument* doc) : doc_(doc) {}

const std::vector<std::vector<std::string>>& ToolOptions::ToolGroups()
{
    // The selection tools, the brushes that paint colour, and the tools that add text, lines and shapes.
    static const std::vector<std::vector<std::string>> groups = {
        {"selection", "freehand", "magicwand"},
        {"paintbrush", "airbrush", "oilbrush", "artbrush", "inkbrush"},
        {"text", "draw", "shapes", "skin"},
    };
    return groups;
}

int ToolOptions::GroupOf(const std::string& toolId)
{
    const auto& groups = ToolGroups();
    for (size_t g = 0; g < groups.size(); ++g)
        if (std::find(groups[g].begin(), groups[g].end(), toolId) != groups[g].end())
            return int(g);
    return -1;
}

void ToolOptions::BuildToolStrip()
{
    Rml::Element* strip = doc_->GetElementById("toolstrip");
    if (!strip)
        return;
    // A group's button stands where its first tool is listed, showing the tool last chosen from it.
    const auto& groups = ToolGroups();
    for (size_t g = 0; g < groups.size(); ++g) {
        const std::string saved = Db().Get("toolgroup." + std::to_string(g), groups[g].front());
        groupTool_[int(g)] = GroupOf(saved) == int(g) ? saved : groups[g].front();
    }
    std::string rml = R"(<div class="grip"/>)";
    std::vector<bool> placed(groups.size(), false);
    for (const Tool& t : Tools()) {
        const int g = GroupOf(t.id);
        if (g < 0) {
            rml += std::format(R"(<btn class="tool" tool="{}" icon="{}" tip="{}" status="{}"/>)", t.id, t.icon, t.name, Escape(t.status));
            continue;
        }
        if (placed[size_t(g)])
            continue;
        placed[size_t(g)] = true;
        rml += std::format(R"(<btn class="tool" group="{}"><div class="tool-arrow" paint="corner-arrow" tip="More tools"/></btn>)", g);
    }
    strip->SetInnerRML(rml);
    for (size_t g = 0; g < groups.size(); ++g)
        ShowGroupButton(int(g));
}

void ToolOptions::ShowGroupButton(int group)
{
    Rml::ElementList buttons;
    doc_->GetElementsByClassName(buttons, "tool");
    for (Rml::Element* b : buttons) {
        if (!b->HasAttribute("group") || b->GetAttribute<int>("group", -1) != group)
            continue;
        for (const Tool& t : Tools())
            if (t.id == groupTool_[group]) {
                b->SetAttribute("tool", std::string(t.id));
                b->SetAttribute("icon", std::string(t.icon));
                b->SetAttribute("tip", std::string(t.name));
                b->SetAttribute("status", std::string(t.status));
            }
    }
}

void ToolOptions::OpenToolFlyout(Rml::Element* button)
{
    Rml::Element* flyout = doc_->GetElementById("tool-flyout");
    if (!flyout || !button || !button->HasAttribute("group"))
        return;
    const int group = button->GetAttribute<int>("group", -1);
    if (group < 0 || group >= int(ToolGroups().size()))
        return;
    // The group's tools in a row beside the button, the one shown marked.
    std::string rml;
    for (const std::string& id : ToolGroups()[size_t(group)])
        for (const Tool& t : Tools())
            if (t.id == id)
                rml += std::format(R"(<div class="tool-fly{}" tool="{}" icon="{}" tip="{}" status="{}"/>)", id == groupTool_[group] ? " sel" : "", t.id,
                    t.icon, t.name, Escape(t.status));
    flyout->SetInnerRML(rml);
    const Rml::Vector2f p = Pos(button), s = Size(button);
    SetPx(flyout, "left", p.x + s.x + 3);
    SetPx(flyout, "top", p.y - 2);
    flyout->SetClass("shown", true);
    toolFlyout_ = true;
}

void ToolOptions::CloseToolFlyout()
{
    toolFlyout_ = false;
    if (Rml::Element* flyout = doc_->GetElementById("tool-flyout"))
        flyout->SetClass("shown", false);
}

void ToolOptions::Select(const std::string& toolId)
{
    const Tool* tool = nullptr;
    for (const Tool& t : Tools())
        if (toolId == t.id)
            tool = &t;
    if (!tool)
        return;
    if (current_)
        Capture();
    current_ = tool;
    // A grouped tool becomes its group's button's (remembered for next time).
    if (const int g = GroupOf(toolId); g >= 0 && groupTool_[g] != toolId) {
        groupTool_[g] = toolId;
        Db().Set("toolgroup." + std::to_string(g), toolId);
        ShowGroupButton(g);
    }

    Rml::ElementList buttons;
    doc_->GetElementsByClassName(buttons, "tool");
    for (Rml::Element* b : buttons)
        b->SetClass("checked", Attr(b, "tool") == toolId);

    if (Rml::Element* title = doc_->GetElementById("tooloptions-title"))
        title->SetInnerRML(std::string("Tool Options - ") + tool->name);
    if (Rml::Element* body = doc_->GetElementById("tooloptions-body")) {
        body->SetInnerRML(OptionsRml(*tool));
        BuildNumEdits(body);
        // The retouch mode being restored is the one whose brush is shown (Restore sends change events).
        const auto saved = values_[tool->id].find("opt-retouch");
        retouchMode_ = saved != values_[tool->id].end() ? saved->second : "0";
        Restore();
        if (Rml::Element* tube = doc_->GetElementById("opt-tube"))
            if (Rml::Element* name = doc_->GetElementById("opt-tube-name"))
                name->SetInnerRML(Escape(Attr(tube, "value")));
    }
    SyncPreview();
}

void ToolOptions::SwitchRetouchMode()
{
    // As in PSP, each retouch mode keeps its own brush (stored as tool "retouch-<mode>").
    auto* mode = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("opt-retouch"));
    // Restoring remembered values also sends a change event, for the mode already shown.
    if (!mode || mode->GetValue() == retouchMode_)
        return;
    static const std::pair<const char*, const char*> brush[] = {
        {"opt-shape", "1"}, {"opt-size", "32"}, {"opt-hardness", "0"}, {"opt-opacity", "100"}, {"opt-step", "25"}, {"opt-density", "100"}};
    auto& before = values_["retouch-" + retouchMode_];
    for (const auto& [id, fallback] : brush)
        if (Rml::Element* el = doc_->GetElementById(id))
            before[id] = el->IsClassSet("numedit") ? Attr(el, "value") : el->GetAttribute<Rml::String>("value", fallback);
    retouchMode_ = mode->GetValue();
    const auto& after = values_["retouch-" + retouchMode_];
    for (const auto& [id, fallback] : brush) {
        const auto it = after.find(id);
        const std::string value = it != after.end() ? it->second : fallback;
        if (Rml::Element* el = doc_->GetElementById(id)) {
            if (el->IsClassSet("numedit"))
                SetNumEditValue(el, ParseInt(value, ParseInt(fallback, 0)));
            else if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el))
                sel->SetValue(value);
        }
    }
    SyncPreview();
}

void ToolOptions::Capture()
{
    Rml::Element* body = doc_->GetElementById("tooloptions-body");
    if (!body || !current_)
        return;
    auto& saved = values_[current_->id];
    Rml::ElementList list;
    body->QuerySelectorAll(list, "[id]");
    for (Rml::Element* el : list) {
        const std::string id = el->GetId();
        if (!id.starts_with("opt-") || id == "opt-preview")
            continue;
        if (el->IsClassSet("numedit"))
            saved[id] = Attr(el, "value");
        else if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el))
            saved[id] = sel->GetValue();
        else if (el->IsClassSet("checkbox"))
            saved[id] = el->HasAttribute("checked") ? "1" : "0";
        else if (el->IsClassSet("valuebox"))
            saved[id] = Attr(el, "value");
    }
}

std::vector<ToolOptions::OptionInfo> ToolOptions::DescribeOptions() const
{
    std::vector<OptionInfo> out;
    Rml::Element* body = doc_->GetElementById("tooloptions-body");
    if (!body)
        return out;
    // A label as plain text: "Line width:" -> "Line width".
    auto plain = [](std::string rml) {
        for (size_t at; (at = rml.find('<')) != std::string::npos;) {
            const size_t end = rml.find('>', at);
            rml.replace(at, end == std::string::npos ? std::string::npos : end - at + 1, " ");
        }
        while (!rml.empty() && (rml.back() == ':' || rml.back() == ' '))
            rml.pop_back();
        while (!rml.empty() && rml.front() == ' ')
            rml.erase(0, 1);
        for (size_t at; (at = rml.find("  ")) != std::string::npos;)
            rml.erase(at, 1);
        return rml;
    };
    Rml::ElementList list;
    for (const char* page : {"tabpage-main", "tabpage-extra"})
        if (Rml::Element* p = doc_->GetElementById(page)) {
            Rml::ElementList found;
            p->QuerySelectorAll(found, "[id]");
            list.insert(list.end(), found.begin(), found.end());
        }
    for (Rml::Element* el : list) {
        const std::string id = el->GetId();
        if (!id.starts_with("opt-") || id == "opt-preview" || el->HasAttribute("disabled"))
            continue;
        OptionInfo info;
        info.id = id;
        Rml::Element* cell = el->GetParentNode();
        if (Rml::Element* label = cell ? cell->QuerySelector(".optlabel") : nullptr)
            info.label = plain(label->GetInnerRML());
        if (el->IsClassSet("numedit")) {
            info.kind = "number";
            info.value = Attr(el, "value");
            info.min = el->GetAttribute<int>("min", 0);
            info.max = el->GetAttribute<int>("max", 0);
        } else if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el)) {
            info.kind = "choice";
            info.value = sel->GetValue();
            for (int i = 0; i < sel->GetNumOptions(); ++i)
                info.choices.push_back(plain(sel->GetOption(i)->GetInnerRML()));
        } else if (el->IsClassSet("checkbox")) {
            info.kind = "check";
            info.value = el->HasAttribute("checked") ? "1" : "0";
            if (Rml::Element* span = cell ? cell->QuerySelector("span") : nullptr)
                info.label = plain(span->GetInnerRML());
        } else {
            continue;
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::vector<std::string> ToolOptions::SetOptions(const std::map<std::string, std::string>& values)
{
    std::vector<std::string> unknown;
    for (const auto& [id, value] : values) {
        Rml::Element* el = doc_->GetElementById(id);
        if (!el || !id.starts_with("opt-") || el->HasAttribute("disabled")) {
            unknown.push_back(id);
            continue;
        }
        if (el->IsClassSet("numedit")) {
            SetNumEditValue(el, ParseInt(value, NumEditValue(el)));
        } else if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el)) {
            sel->SetValue(value);
        } else if (el->IsClassSet("checkbox")) {
            if (value == "1" || value == "true")
                el->SetAttribute("checked", "");
            else
                el->RemoveAttribute("checked");
        } else {
            unknown.push_back(id);
        }
    }
    SyncPreview();
    Capture();
    return unknown;
}

void ToolOptions::Restore()
{
    auto it = values_.find(current_->id);
    if (it == values_.end())
        return;
    for (const auto& [id, value] : it->second) {
        Rml::Element* el = doc_->GetElementById(id);
        if (!el)
            continue;
        if (el->IsClassSet("numedit"))
            SetNumEditValue(el, ParseInt(value, NumEditValue(el)));
        else if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el))
            sel->SetValue(value);
        else if (el->IsClassSet("valuebox"))
            el->SetAttribute("value", value);
        else if (el->IsClassSet("checkbox")) {
            if (value == "1")
                el->SetAttribute("checked", "");
            else
                el->RemoveAttribute("checked");
        }
    }
}

void ToolOptions::LoadState()
{
    // Keys "tool.<tool id>.<option id>".
    for (const auto& [key, value] : Db().Prefixed("tool.")) {
        const auto dot = key.find('.', 5);
        if (dot != std::string::npos)
            values_[key.substr(5, dot - 5)][key.substr(dot + 1)] = value;
    }
    cursor_.precise = Db().Get("cursor.precise", "0") == "1";
    cursor_.outline = Db().Get("cursor.outline", "0") == "1";
    cursor_.varyOpacity = Db().Get("tablet.opacity", "0") == "1";
    cursor_.varyColor = Db().Get("tablet.color", "0") == "1";
    cursor_.varyWidth = Db().Get("tablet.width", "0") == "1";
    const std::string current = Db().Get("tools.current", "arrow");
    current_ = nullptr;
    Select(current);
    if (!current_)
        Select("arrow");
}

void ToolOptions::SaveState()
{
    Capture();
    for (const auto& [tool, options] : values_)
        for (const auto& [id, value] : options)
            Db().Set("tool." + tool + "." + id, value);
    if (current_)
        Db().Set("tools.current", current_->id);
    Db().Set("cursor.precise", cursor_.precise ? "1" : "0");
    Db().Set("cursor.outline", cursor_.outline ? "1" : "0");
    Db().Set("tablet.opacity", cursor_.varyOpacity ? "1" : "0");
    Db().Set("tablet.color", cursor_.varyColor ? "1" : "0");
    Db().Set("tablet.width", cursor_.varyWidth ? "1" : "0");
}

std::string ToolOptions::OptionsRml(const Tool& t) const
{
    std::string page;
    auto brushTop = [&](const char* shapeLabel, size_t shape = 0) {
        return Row(std::format(R"(<div style="width: 50px;"><div class="brushprev" id="opt-preview" paint="brush-preview" size="11" hardness="0" shape="square"/><div id="opt-preview-scale" style="text-align: center; margin-top: 2px;">1:1</div></div>)") +
            Combo("opt-shape", shapeLabel, {"Square", "Round", "Left Slash", "Right Slash", "Horizontal", "Vertical"}, shape, 80) +
            R"(<div class="custom-brush" icon="brush" tip="Custom brushes" style="color: #800000;"/>)");
    };
    std::string extra; // a middle tab between the options and the cursor tab
    std::string import; // a tab for bringing in files the tool uses (the Picture Tube's .tub files)
    const char* extraIcon = "stack-2";
    const char* extraTip = "Sample merged";

    switch (t.kind) {
    case ToolKind::Arrow:
    case ToolKind::Zoom:
        page = R"(<div style="height: 60px;"/><div style="text-align: center;">Zoom:</div>)"
               R"(<div style="text-align: center; margin-top: 4px;"><select id="opt-zoom" style="width: 48px;">)"
               R"(<option value="0.2">1:5</option><option value="0.5">1:2</option><option value="1" selected="">1:1</option>)"
               R"(<option value="2">2:1</option><option value="5">5:1</option><option value="10">10:1</option></select></div>)"
               R"(<div style="height: 56px;"/>)";
        break;
    case ToolKind::Deform:
        // As in PSP: the deformation is kept with Apply (or by switching tools) and dropped with Cancel (or Esc).
        // Resize type: how the pixels are resampled (bilinear while a handle is dragged, this one once let go).
        page = Row(Combo("opt-deformtype", "Resize type:", {"Smart size", "Bilinear resample", "Bicubic resample", "Lanczos resample", "Pixel resize"}, 1, 166)) +
               R"(<div style="height: 14px;"/>)"
               R"(<div class="optrow" style="justify-content: center;"><div class="button" cmd="deform.apply" style="width: 75px;">Apply</div></div>)"
               R"(<div class="optrow" style="justify-content: center; margin-top: 12px;"><div class="button" cmd="deform.cancel" style="width: 75px;">Cancel</div></div>)"
               R"(<div style="height: 36px;"/>)";
        break;
    case ToolKind::Crop:
        page = Row(Num("opt-left", "Left:", 0, 0, 9999) + Num("opt-top", "Top:", 0, 0, 9999)) +
            Row(Num("opt-right", "Right:", 0, 0, 9999) + Num("opt-bottom", "Bottom:", 0, 0, 9999)) +
            Row(Combo("opt-snap", "Snap crop rectangle to:", {"Current selection", "Opaque area - layer", "Opaque area - merged"}, 0, 166)) +
            R"(<div class="optrow" style="justify-content: center;"><div class="button" cmd="tool.crop">Crop Image</div></div>)";
        break;
    case ToolKind::Object:
        // As in PSP: Node Edit (the object's path and nodes), Properties (Vector Properties), Edit Text.
        page = R"(<div style="height: 34px;"/>)"
               R"(<div class="optrow" style="justify-content: center;"><div class="button" id="opt-nodeedit" cmd="obj.nodeedit" style="width: 92px;" )"
               R"(status="Show the selected object's path and nodes.">Node Edit</div></div>)"
               R"(<div class="optrow" style="justify-content: center; margin-top: 10px;"><div class="button" cmd="obj.properties" style="width: 92px;" )"
               R"(status="Change the selected object's name, styles and line.">Properties</div></div>)"
               R"(<div class="optrow" style="justify-content: center; margin-top: 10px;"><div class="button" id="opt-edittext" cmd="obj.edittext" disabled="" style="width: 92px;" )"
               R"(status="Change the selected text object's text and font.">Edit Text</div></div>)"
               R"(<div style="height: 30px;"/>)";
        break;
    case ToolKind::Mover:
        page = R"(<div style="height: 60px;"/><div style="text-align: center; color: #808080;">This tool has no options.</div><div style="height: 70px;"/>)";
        break;
    case ToolKind::Selection:
        page = Row(Combo("opt-seltype", "Selection type:", {"Rectangle", "Square", "Rounded Rectangle", "Rounded Square", "Ellipse", "Circle"}, 0, 166)) +
            Row(Num("opt-feather", "Feather:", 0, 0, 200) + R"(<div class="optcell"/>)") + Row(Check("opt-aa", "Antialias", false)) +
            R"(<div style="height: 40px;"/>)";
        break;
    case ToolKind::Freehand:
        page = Row(Combo("opt-seltype", "Selection type:", {"Freehand", "Point to point", "Smart edge"}, 0, 166)) +
            Row(Num("opt-feather", "Feather:", 0, 0, 200) + Num("opt-smooth", "Smoothing:", 0, 0, 40)) + Row(Check("opt-aa", "Antialias", false)) +
            Row(Check("opt-merged", "Sample merged", false)) + R"(<div style="height: 18px;"/>)";
        break;
    case ToolKind::MagicWand:
        page = Row(Combo("opt-match", "Match mode:", {"None", "RGB Value", "Hue", "Brightness"}, 1, 166)) +
            Row(Num("opt-tolerance", "Tolerance:", 10, 0, 200) + Num("opt-feather", "Feather:", 0, 0, 200)) +
            Row(Check("opt-merged", "Sample merged", false)) + R"(<div style="height: 36px;"/>)";
        break;
    case ToolKind::Dropper:
        page = Row(Combo("opt-sample", "Sample size:", {"1x1 Pixel", "3x3 Pixels", "5x5 Pixels", "7x7 Pixels", "9x9 Pixels", "11x11 Pixels"}, 0, 166)) +
            Row(Check("opt-merged", "Sample merged", false)) + R"(<div style="height: 76px;"/>)";
        break;
    case ToolKind::Brush:
    case ToolKind::Eraser: {
        // Greyed-out fields, as PSP shows for the Color Replacer (a hard, full-strength swap).
        auto off = [](std::string html) {
            const auto at = html.find("class=\"numedit\"");
            if (at != std::string::npos)
                html.replace(at, 15, "class=\"numedit off\"");
            return html;
        };
        const bool clone = std::string(t.id) == "clone", replacer = std::string(t.id) == "replacer", airbrush = std::string(t.id) == "airbrush";
        // PSP's Clone Brush and Color Replacer start as Round 32, step 25.
        const bool psp32 = clone || replacer;
        const std::string hardness = Num("opt-hardness", "Hardness:", replacer ? 100 : 0, 0, 100);
        const std::string opacity = Num("opt-opacity", "Opacity:", 100, 1, 100);
        page = brushTop("Shape:", psp32 ? 1 : 0) + Row(R"(<div class="optcell"/>)" + Num("opt-size", "Size:", psp32 ? 32 : 11, 1, 200) + (replacer ? off(hardness) : hardness)) +
            // The airbrush sprays over time: Rate (paint per second) instead of Step.
            Row((replacer ? off(opacity) : opacity) + (airbrush ? Num("opt-rate", "Rate:", 30, 1, 100) : Num("opt-step", "Step:", psp32 ? 25 : 1, 1, 100)) +
                Num("opt-density", "Density:", 100, 1, 100)) +
            Row(Check("opt-buildup", "Build<br/>up", !clone && !replacer, !replacer));
        if (clone)
            extra = R"(<div style="height: 18px;"/>)" +
                std::string(R"(<div class="optrow" style="justify-content: center;">)") + Combo("opt-clonemode", "Clone mode:", {"Aligned", "Non-Aligned"}, 0, 90) + "</div>" +
                R"(<div style="padding: 14px 0 0 40px;">)" + Check("opt-merged", "Sample merged", false) + "</div>";
        if (replacer)
            extra = R"(<div style="height: 30px;"/><div class="optrow" style="justify-content: center;">)" + Num("opt-tolerance", "Tolerance:", 20, 0, 200) + "</div>";
        break;
    }
    case ToolKind::OilBrush:
        // After Fluid Paint: how the colours mix, the brush, and the paint.
        // Simple: Pictur's own, on the CPU; Advanced: Fluid Paint itself, on the GPU (Size there is its brush size, 5..75,
        // and Pressure is not used).
        page = Row(Combo("opt-oilengine", "Engine:", {"Simple", "Advanced (Fluid Paint, GPU)"}, 0, 166)) +
            Row(Combo("opt-oilmix", "Mixing:", {"Natural (as paint)", "Digital (RGB)"}, 0, 166)) +
            Row(Num("opt-size", "Size:", 30, 4, 200) + Num("opt-bristles", "Bristles:", 50, 10, 100)) +
            Row(Num("opt-pressure", "Pressure:", 50, 0, 100) + Num("opt-wetness", "Wetness:", 60, 0, 100)) +
            Row(Num("opt-relief", "Relief:", 50, 0, 100) + Num("opt-oilopacity", "Opacity:", 80, 0, 100)) + R"(<div style="height: 8px;"/>)";
        break;
    case ToolKind::Skin:
        // The picture (pasted, from a selection or a .skin file, or the chosen object's) and its guides, shown in the
        // preview (drag them there too); how the edges and the middle fill; Apply makes or changes an object.
        page = R"(<div class="optrow" style="justify-content: center; gap: 6px;">)"
               R"(<div class="button" cmd="skin.paste" style="width: 70px;" status="Take the picture from the clipboard.">Paste</div>)"
               R"(<div class="button" cmd="skin.fromsel" style="width: 96px;" status="Take the picture from the selection (all layers).">From selection</div></div>)"
               R"(<div class="optrow" style="justify-content: center;"><div id="opt-skinpreview" paint="skin-preview" style="width: 200px; height: 110px; bevel: sunken;" )"
               R"(status="The picture and its guides: drag a guide to move it."/></div>)" +
            Row(Num("opt-skint", "Top:", 8, 0, 4000) + Num("opt-skinb", "Bottom:", 8, 0, 4000)) +
            Row(Num("opt-skinl", "Left:", 8, 0, 4000) + Num("opt-skinr", "Right:", 8, 0, 4000)) +
            Row(Combo("opt-skinedges", "Edges:", {"Tile", "Stretch", "Round"}, 0, 80) + Combo("opt-skincentre", "Centre:", {"Tile", "Stretch", "Hidden"}, 1, 80)) +
            R"(<div class="optrow" style="justify-content: center; gap: 4px;">)"
            R"(<div class="button" cmd="skin.add" style="width: 56px;" status="Add a new skin object of the picture.">Add</div>)"
            R"(<div class="button" cmd="skin.apply" style="width: 56px;" status="Change the chosen skin object (or add one when none is chosen).">Apply</div>)"
            R"(<div class="button" cmd="skin.delete" style="width: 56px;" status="Delete the chosen skin object.">Delete</div></div>)"
            R"(<div class="optrow" style="justify-content: center; gap: 6px;">)"
            R"(<div class="button" cmd="skin.save" style="width: 84px;" status="Save the picture with its guides as a .skin file.">Save Skin...</div>)"
            R"(<div class="button" cmd="skin.load" style="width: 84px;" status="Load a .skin file (or any picture) to Apply.">Load Skin...</div></div>)";
        break;
    case ToolKind::InkBrush:
        // Atrament's settings: thickness, smoothing (0.10..2.00, shown in hundredths) and adaptive stroke; and Pictur's.
        page = Row(Num("opt-inkweight", "Thickness:", 2, 1, 200) + Num("opt-inksmooth", "Smoothing:", 85, 10, 200)) +
            Row(Num("opt-opacity", "Opacity:", 100, 1, 100) + Combo("opt-inkmode", "Mode:", {"Draw", "Erase"}, 0, 80)) +
            Row(Check("opt-inkadaptive", "Adaptive stroke (swells with speed)", true)) + R"(<div style="height: 40px;"/>)";
        break;
    case ToolKind::ArtBrush: {
        // The brush type, its size (how far its marks reach and how wide) and opacity.
        std::string kinds = R"(<div class="optcell wide" style="width: 166px;"><div class="optlabel">Brush:</div><select id="opt-artkind">)";
        for (int i = 0; i < doc::kArtBrushKinds; ++i)
            kinds += std::format(R"(<option value="{}"{}>{}</option>)", i, i == 0 ? R"( selected="")" : "", doc::ArtBrushName(doc::ArtBrushKind(i)));
        page = Row(kinds + "</select></div>") + Row(Num("opt-size", "Size:", 10, 1, 100) + Num("opt-opacity", "Opacity:", 100, 1, 100)) +
            R"(<div style="height: 58px;"/>)";
        break;
    }
    case ToolKind::ScratchRemover:
        // As PSP's: the box's width, and its ends (square or pointed).
        page = R"(<div style="height: 16px;"/><div class="optrow" style="justify-content: center;">)" + Num("opt-width", "Width:", 20, 1, 200) + "</div>" +
            R"(<div style="height: 14px;"/><div style="text-align: center;">Selection boxes:</div>)"
            R"(<div id="opt-scratchbox" class="valuebox" value="0" style="display: none;"/>)"
            R"(<div class="optrow" style="justify-content: center; margin-top: 6px;"><div class="button scratch-box" box="0" paint="scratch-box" )"
            R"(style="width: 64px; height: 24px;" tip="Square ends" status="A box with square ends."/></div>)"
            R"(<div class="optrow" style="justify-content: center; margin-top: 6px;"><div class="button scratch-box" box="1" paint="scratch-box" )"
            R"(style="width: 64px; height: 24px;" tip="Pointed ends" status="A box with pointed ends, for scratches in corners."/></div>)"
            R"(<div style="height: 14px;"/>)";
        break;
    case ToolKind::Retouch: {
        // As in PSP: the brush, then Build up (always off for retouching) beside the retouch mode.
        std::string modes = R"(<div class="optcell wide" style="width: 120px;"><select id="opt-retouch">)";
        for (int i = 0; i < doc::kRetouchModeCount; ++i)
            modes += std::format(R"(<option value="{}"{}>{}</option>)", i, i == 0 ? R"( selected="")" : "", doc::RetouchModeName(doc::RetouchMode(i)));
        modes += "</select></div>";
        page = brushTop("Shape:", 1) + Row(R"(<div class="optcell"/>)" + Num("opt-size", "Size:", 32, 1, 200) + Num("opt-hardness", "Hardness:", 0, 0, 100)) +
            Row(Num("opt-opacity", "Opacity:", 100, 1, 100) + Num("opt-step", "Step:", 25, 1, 100) + Num("opt-density", "Density:", 100, 1, 100)) +
            Row(Check("opt-buildup-off", "Build<br/>up", false, false) + modes);
        extra = R"(<div style="padding: 14px 0 0 30px;">)" + Check("opt-merged", "Sample merged", false) + R"(</div><div style="height: 120px;"/>)";
        break;
    }
    case ToolKind::Tube: {
        // As in PSP: the tube (preview with a picker, name below) beside Scale and Step; the placement
        // and selection modes and the Options dialog on the second tab.
        const TubeChoice first = tubes_.empty() ? TubeChoice{} : tubes_.front();
        page = Row(std::format(R"(<div style="width: 92px;"><div class="tube-box"><div id="opt-tube" class="valuebox tube-preview" paint="tube-preview" value="{}" tip="Click to choose a picture tube"/>)"
                               R"(<div id="opt-tube-drop" icon="filled/caret-down" tip="Choose a picture tube"/></div><div id="opt-tube-name" class="tube-name">{}</div></div>)",
                       Escape(first.name), Escape(first.name.empty() ? std::string("(no tubes)") : first.name)) +
                   R"(<div style="display: flex; flex-direction: column;">)" + Num("opt-scale", "Scale:", 100, 10, 250) +
                   R"(<div style="height: 8px;"/>)" + Num("opt-step", "Step:", first.step, 1, 500) + "</div>");
        extra = Row(Combo("opt-place", "Placement mode:", {"Random", "Continuous"}, size_t(first.placement), 110)) +
            Row(Combo("opt-selmode", "Selection mode:", {"Random", "Incremental", "Angular", "Pressure", "Velocity"}, size_t(first.selection), 110)) +
            R"(<div class="optrow" style="justify-content: center; margin-top: 12px;"><div class="button" cmd="tube.options" style="width: 80px;">Options...</div></div>)";
        import = R"(<div style="height: 30px;"/><div class="optrow" style="justify-content: center;"><div class="button" cmd="tube.import" style="width: 120px;" )"
                 R"(status="Add a Paint Shop Pro picture tube (.tub) to the picture tubes.">Import .tub file...</div></div>)"
                 R"(<div style="margin: 14px 12px 0 12px; text-align: center;">Paint Shop Pro 6 and 7 picture tubes are added to resources/tubes.</div>)";
        break;
    }
    case ToolKind::Fill:
        page = Row(Combo("opt-match", "Match mode:", {"None", "RGB Value", "Hue", "Brightness", "Opacity"}, 1, 166)) +
            Row(Num("opt-tolerance", "Tolerance:", 10, 0, 200) + Num("opt-opacity", "Opacity:", 100, 1, 100) + R"(<div class="optcell"/>)") +
            Row(Combo("opt-blend", "Blend mode:", {"Normal", "Darken", "Lighten", "Hue", "Saturation", "Color", "Luminance", "Multiply", "Screen", "Dissolve", "Overlay", "Hard Light", "Soft Light", "Difference", "Dodge", "Burn", "Exclusion"}, 0, 166)) +
            Row(Check("opt-merged", "Sample merged", false));
        break;
    case ToolKind::Text:
        page = Row(Combo("opt-createas", "Create as:", {"Vector", "Selection", "Floating"}, 0, 166)) + Row(Check("opt-aa", "Antialias", true)) +
            R"(<div style="height: 76px;"/>)";
        // As in PSP: the outline's width and line style on the second tab (dashes; arrowheads have no place on text).
        extra = std::string(R"(<div style="height: 8px;"/>)") + LineStyleRows(1);
        extraIcon = "line";
        extraTip = "Outline width and line style";
        break;
    case ToolKind::Draw:
        // As in PSP: the line type, width and style, then Join, Miter limit and Curve tracking on the second tab.
        page = Row(Combo("opt-linetype", "Type:", {"Single Line", "Bezier Curve", "Freehand Line", "Point to Point Line"}, 0, 166)) +
            LineStyleRows(1) +
            Row(Check("opt-aa", "Antialias", true) + Check("opt-vector", "Create as vector", true)) + Row(Check("opt-close", "Close path", false));
        extra = std::string(R"(<div style="height: 8px;"/>)") +
            R"(<div class="optrow" style="justify-content: center;">)" + Combo("opt-join", "Join:", {"Miter", "Round", "Bevel"}, 0, 80) + "</div>" +
            R"(<div class="optrow" style="justify-content: center;">)" + Num("opt-miter", "Miter limit:", 10, 1, 100) + "</div>" +
            R"(<div class="optrow" style="justify-content: center;">)" + Num("opt-tracking", "Curve tracking:", 10, 1, 100) + "</div>";
        extraIcon = "route";
        extraTip = "Join, miter limit and curve tracking";
        break;
    case ToolKind::Shapes: {
        // As in PSP: the shape (preview with a picker) beside Retain style, Antialias and Create as vector; the line
        // width below. Shapes are the SVG files in resources/shapes.
        const std::string first = shapes_.empty() ? std::string() : shapes_.front();
        page = Row(std::format(R"(<div class="shape-box"><div id="opt-shape" class="valuebox shape-preview" paint="shape-thumb" value="{}" tip="Click to choose a shape"/>)"
                               R"(<div id="opt-shape-drop" icon="filled/caret-down" tip="Choose a shape"/></div>)",
                       Escape(first)) +
                   R"(<div style="display: flex; flex-direction: column; margin-left: 8px;">)" + Check("opt-retain", "Retain style", true) +
                   Check("opt-aa", "Antialias", true) + Check("opt-vector", "Create as vector", true) +
                   Check("opt-stroke", "Enable stroke", true) + "</div>") +
            Row(Num("opt-width", "Line width:", 1, 1, 255));
        break;
    }
    }
    // Second tab: cursor and tablet options, shared by all tools; the tablet only affects painting tools.
    const bool painting = t.kind == ToolKind::Brush || t.kind == ToolKind::Eraser || t.kind == ToolKind::Retouch ||
        t.kind == ToolKind::Tube;
    const std::string cursorPage = R"(<fieldset style="margin-top: 6px;"><div class="legend">Cursors</div>)" +
        Check("cur-precise", "Use precise cursors", cursor_.precise) + Check("cur-outline", "Show brush outlines", cursor_.outline) +
        R"(</fieldset><fieldset style="margin-top: 12px;"><div class="legend">Pressure sensitive tablet</div>)" +
        Check("tab-opacity", "Vary opacity", cursor_.varyOpacity, painting) + Check("tab-color", "Vary color", cursor_.varyColor, painting) +
        Check("tab-width", "Vary width", cursor_.varyWidth, painting) + "</fieldset>";
    std::vector<std::array<const char*, 3>> tabs{{"main", t.icon, "Tool options"}};
    if (!extra.empty())
        tabs.push_back({"extra", extraIcon, extraTip});
    if (!import.empty())
        tabs.push_back({"import", "file-import", "Import"});
    tabs.push_back({"cursor", "settings", "Cursor and tablet options"});
    // A tool without the remembered page shows its first page.
    const std::string shown = (tab_ == "extra" && extra.empty()) || (tab_ == "import" && import.empty()) ? "main" : tab_;
    auto pageRml = [&](const char* id, const std::string& content) {
        return std::format(R"(<div class="tabpage" id="tabpage-{}"{}>)", id, shown == id ? "" : R"( style="display: none;")") + content + "</div>";
    };
    // Reset for the tools with settings (not those with only buttons or the crop rectangle's live values).
    const bool reset = t.kind != ToolKind::Arrow && t.kind != ToolKind::Zoom && t.kind != ToolKind::Deform && t.kind != ToolKind::Mover &&
        t.kind != ToolKind::Object && t.kind != ToolKind::Crop;
    return Tabs(tabs, shown, reset) + pageRml("main", page) + (extra.empty() ? "" : pageRml("extra", extra)) +
        (import.empty() ? "" : pageRml("import", import)) + pageRml("cursor", cursorPage);
}

namespace {

// A numedit's places after the point (decimals="N"), its range, and a value as it shows.
int Decimals(Rml::Element* ne)
{
    return std::clamp(ParseInt(Attr(ne, "decimals", "0"), 0), 0, 6);
}

double AttrNumber(Rml::Element* ne, const char* name, double fallback)
{
    const std::string v = Attr(ne, name);
    return v.empty() ? fallback : std::atof(v.c_str());
}

std::string NumberText(Rml::Element* ne, double value)
{
    return std::format("{:.{}f}", value, Decimals(ne));
}

} // namespace

void ToolOptions::BuildNumEdits(Rml::Element* root)
{
    Rml::ElementList list;
    root->GetElementsByClassName(list, "numedit");
    for (Rml::Element* ne : list) {
        if (ne->HasAttribute("built"))
            continue;
        const double value = AttrNumber(ne, "value", 0);
        ne->SetInnerRML(std::format(R"(<div class="box"><input type="text" value="{}"/><div class="spin"><div class="up"/><div class="dn"/></div>)"
                                    R"(<div class="drop" tip="Drag to change the value"/></div><div class="bar"><div class="fill"/></div>)",
            NumberText(ne, value)));
        ne->SetAttribute("built", "1");
        SetNumEditNumber(ne, value);
    }
}

int ToolOptions::NumEditValue(Rml::Element* ne)
{
    return int(std::lround(NumEditNumber(ne)));
}

void ToolOptions::SetNumEditValue(Rml::Element* ne, int value)
{
    SetNumEditNumber(ne, double(value));
}

double ToolOptions::NumEditNumber(Rml::Element* ne)
{
    return AttrNumber(ne, "value", 0);
}

void ToolOptions::SetNumEditNumber(Rml::Element* ne, double value)
{
    const double min = AttrNumber(ne, "min", 0), max = AttrNumber(ne, "max", 100);
    // Rounded to the places shown, inside the range.
    const double scale = std::pow(10.0, Decimals(ne));
    value = std::clamp(std::round(value * scale) / scale, min, max);
    const std::string text = NumberText(ne, value);
    ne->SetAttribute("value", text);
    if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(ne->QuerySelector("input"))) {
        if (input->GetValue() != text)
            input->SetValue(text);
    }
    if (Rml::Element* fill = ne->QuerySelector(".bar .fill")) {
        const double pct = max > min ? 100.0 * (value - min) / (max - min) : 0.0;
        fill->SetProperty("width", std::format("{:.1f}%", pct));
    }
}

void ToolOptions::SyncPreview()
{
    // Scratch Remover: the box button chosen shows pressed.
    if (Rml::Element* box = doc_->GetElementById("opt-scratchbox")) {
        Rml::ElementList buttons;
        doc_->GetElementsByClassName(buttons, "scratch-box");
        for (Rml::Element* b : buttons)
            b->SetClass("on", Attr(b, "box") == Attr(box, "value", "0"));
    }
    Rml::Element* preview = doc_->GetElementById("opt-preview");
    if (!preview)
        return;
    if (Rml::Element* size = doc_->GetElementById("opt-size"))
        preview->SetAttribute("size", std::to_string(NumEditValue(size)));
    if (Rml::Element* hardness = doc_->GetElementById("opt-hardness"))
        preview->SetAttribute("hardness", std::to_string(NumEditValue(hardness)));
    if (auto* shape = doc_->GetElementById("opt-shape")) {
        preview->SetAttribute("shape", shape->GetAttribute<Rml::String>("value", "0"));
    }
    // Tips larger than the box (inner size less a 2px margin) are drawn at 1:N.
    // Before the first layout the box has no size yet; assume the stylesheet's.
    const float box = std::min(preview->GetClientWidth(), preview->GetClientHeight());
    const int room = (box > 8 ? int(box) : 48) - 4;
    const int size = std::max(1, preview->GetAttribute<int>("size", 11));
    const int n = (size + room - 1) / room;
    preview->SetAttribute("scale", n);
    if (Rml::Element* scale = doc_->GetElementById("opt-preview-scale")) {
        const std::string text = "1:" + std::to_string(n);
        if (scale->GetInnerRML() != text)
            scale->SetInnerRML(text);
    }
}

void ToolOptions::ShowTab(const std::string& tab)
{
    tab_ = tab;
    Rml::ElementList tabs;
    if (Rml::Element* body = doc_->GetElementById("tooloptions-body"))
        body->QuerySelectorAll(tabs, ".tabs tab");
    for (Rml::Element* t : tabs)
        t->SetClass("sel", Attr(t, "tab") == tab);
    for (const char* id : {"main", "extra", "import", "cursor"})
        if (Rml::Element* page = doc_->GetElementById(std::string("tabpage-") + id)) {
            if (tab == id)
                page->RemoveProperty("display");
            else
                page->SetProperty("display", "none");
        }
}

void ToolOptions::OpenTubePicker()
{
    Rml::Element* picker = doc_->GetElementById("tube-picker");
    Rml::Element* box = doc_->GetElementById("opt-tube");
    if (!picker || !box)
        return;
    const std::string current = Attr(box, "value");
    std::string rml;
    for (const TubeChoice& t : tubes_)
        rml += std::format(R"(<div class="pp-item tube-item{}" tube="{}" tip="{}"><div class="pp-thumb" paint="tube-thumb" tube="{}"/><div class="pp-name">{}</div></div>)",
            t.name == current ? " sel" : "", Escape(t.name), Escape(t.name), Escape(t.name), Escape(t.name));
    picker->SetInnerRML(rml);
    // Beside the preview, as in PSP.
    const Rml::Vector2f p = Pos(box);
    const float h = 4 * 84 + 4, w = 245;
    const Rml::Vector2i dim = doc_->GetContext()->GetDimensions();
    SetPx(picker, "left", std::clamp(p.x - 140, 0.f, float(dim.x) - w));
    SetPx(picker, "top", std::clamp(p.y + Size(box).y, 0.f, float(dim.y) - h));
    picker->SetClass("shown", true);
}

void ToolOptions::OpenShapePicker()
{
    Rml::Element* picker = doc_->GetElementById("shape-picker");
    Rml::Element* box = doc_->GetElementById("opt-shape");
    if (!picker || !box)
        return;
    const std::string current = Attr(box, "value");
    std::string rml;
    for (const std::string& name : shapes_)
        rml += std::format(R"(<div class="shape-item{}" shape="{}" tip="{}"><div class="shape-thumb" paint="shape-thumb" shape="{}"/><div class="pp-name">{}</div></div>)",
            name == current ? " sel" : "", Escape(name), Escape(name), Escape(name), Escape(name));
    picker->SetInnerRML(rml);
    // Below the preview, as in PSP.
    const Rml::Vector2f p = Pos(box);
    const Rml::Vector2i dim = doc_->GetContext()->GetDimensions();
    SetPx(picker, "left", std::clamp(p.x - 10, 0.f, float(dim.x) - 175));
    SetPx(picker, "top", std::clamp(p.y + Size(box).y, 0.f, float(dim.y) - 300));
    picker->SetClass("shown", true);
}

void ToolOptions::CloseShapePicker()
{
    if (Rml::Element* picker = doc_->GetElementById("shape-picker")) {
        picker->SetClass("shown", false);
        picker->SetInnerRML("");
    }
}

void ToolOptions::CloseTubePicker()
{
    if (Rml::Element* picker = doc_->GetElementById("tube-picker")) {
        picker->SetClass("shown", false);
        picker->SetInnerRML("");
    }
}

void ToolOptions::ChooseTube(const std::string& name)
{
    // As in PSP, a tube comes with its own step, placement and selection mode.
    for (const TubeChoice& t : tubes_)
        if (t.name == name) {
            if (Rml::Element* box = doc_->GetElementById("opt-tube"))
                box->SetAttribute("value", name);
            if (Rml::Element* label = doc_->GetElementById("opt-tube-name"))
                label->SetInnerRML(Escape(name));
            if (Rml::Element* step = doc_->GetElementById("opt-step"))
                SetNumEditValue(step, t.step);
            if (auto* place = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("opt-place")))
                place->SetValue(std::to_string(t.placement));
            if (auto* mode = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("opt-selmode")))
                mode->SetValue(std::to_string(t.selection));
        }
}

bool ToolOptions::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (target->IsClassSet("reset") && target->GetParentNode() && target->GetParentNode()->IsClassSet("tabs") && current_) {
        // The page built afresh, with nothing remembered to restore.
        const std::string id = current_->id;
        values_.erase(id);
        // Retouch keeps a brush for each mode: they go too. What pictur.db remembers goes with them (saving only
        // writes the values there are).
        const bool retouch = current_->kind == ToolKind::Retouch;
        if (retouch)
            std::erase_if(values_, [](const auto& entry) { return entry.first.starts_with("retouch-"); });
        for (const auto& [key, value] : Db().Prefixed("tool."))
            if (key.starts_with("tool." + id + ".") || (retouch && key.starts_with("tool.retouch-")))
                Db().Remove(key);
        current_ = nullptr;
        Select(id);
        return true;
    }
    if (Rml::Element* button = ClosestClass(target, "scratch-box")) {
        if (Rml::Element* box = doc_->GetElementById("opt-scratchbox"))
            box->SetAttribute("value", Attr(button, "box", "0"));
        SyncPreview();
        Capture();
        return true;
    }
    if (target->GetId() == "opt-tube" || target->GetId() == "opt-tube-drop") {
        Rml::Element* picker = doc_->GetElementById("tube-picker");
        if (picker && picker->IsClassSet("shown"))
            CloseTubePicker();
        else
            OpenTubePicker();
        return true;
    }
    if (target->GetId() == "opt-shape" || target->GetId() == "opt-shape-drop") {
        Rml::Element* picker = doc_->GetElementById("shape-picker");
        if (picker && picker->IsClassSet("shown"))
            CloseShapePicker();
        else
            OpenShapePicker();
        return true;
    }
    if (Rml::Element* item = ClosestClass(target, "shape-item")) {
        if (Rml::Element* box = doc_->GetElementById("opt-shape"))
            box->SetAttribute("value", Attr(item, "shape"));
        CloseShapePicker();
        return true;
    }
    if (Rml::Element* item = ClosestClass(target, "tube-item")) {
        ChooseTube(Attr(item, "tube"));
        CloseTubePicker();
        return true;
    }
    Rml::Element* body = doc_->GetElementById("tooloptions-body");
    if (target->GetTagName() == "tab" && target->HasAttribute("tab") && body && body->Contains(target)) {
        ShowTab(Attr(target, "tab"));
        return true;
    }
    Rml::Element* ne = ClosestClass(target, "numedit");
    if (!ne)
        return false;
    // Whole steps, or tenths with decimals (step="" says otherwise).
    const double unit = AttrNumber(ne, "step", Decimals(ne) > 0 ? 0.1 : 1);
    double step = 0;
    if (target->IsClassSet("up"))
        step = unit;
    else if (target->IsClassSet("dn"))
        step = -unit;
    if (step != 0) {
        SetNumEditNumber(ne, NumEditNumber(ne) + step);
        SyncPreview();
        return true;
    }
    return false;
}

bool ToolOptions::OnMouseDown(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (Rml::Element* picker = doc_->GetElementById("shape-picker"); picker && picker->IsClassSet("shown") && !IsInside(target, picker) &&
        target->GetId() != "opt-shape" && target->GetId() != "opt-shape-drop")
        CloseShapePicker();
    if (Rml::Element* picker = doc_->GetElementById("tube-picker"); picker && picker->IsClassSet("shown") && !IsInside(target, picker) &&
        target->GetId() != "opt-tube" && target->GetId() != "opt-tube-drop")
        CloseTubePicker();
    Rml::Element* ne = ClosestClass(target, "numedit");
    if (!ne || !(ClosestClass(target, "bar") || target->IsClassSet("drop")))
        return false;
    barDrag_ = ne;
    // The bar: the value where it is pressed. The drop button: the value moves with the mouse from where it was.
    dropDrag_ = target->IsClassSet("drop");
    dragFromX_ = event.GetParameter<float>("mouse_x", 0);
    dragFromValue_ = NumEditNumber(ne);
    if (!dropDrag_)
        OnMouseMove(dragFromX_);
    return true;
}

void ToolOptions::OnMouseMove(float x)
{
    if (!barDrag_)
        return;
    Rml::Element* bar = barDrag_->QuerySelector(".bar");
    if (!bar)
        return;
    const float bx = Pos(bar).x, bw = Size(bar).x;
    const double min = AttrNumber(barDrag_, "min", 0), max = AttrNumber(barDrag_, "max", 100);
    // Whole numbers move by whole steps; with decimals the value moves smoothly (rounded to its places).
    const bool whole = Decimals(barDrag_) == 0;
    if (dropDrag_) {
        const double range = (max - min) * double(x - dragFromX_) / std::max(1.0, double(bw));
        SetNumEditNumber(barDrag_, std::clamp(dragFromValue_ + (whole ? std::round(range) : range), min, max));
        SyncPreview();
        return;
    }
    const double t = std::clamp(double(x - bx) / std::max(1.0, double(bw)), 0.0, 1.0);
    SetNumEditNumber(barDrag_, min + (whole ? std::round(t * (max - min)) : t * (max - min)));
    SyncPreview();
}

void ToolOptions::OnMouseUp()
{
    barDrag_ = nullptr;
}

bool ToolOptions::OnChange(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (Rml::Element* ne = ClosestClass(target, "numedit")) {
        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target)) {
            const std::string v = input->GetValue();
            if (!v.empty()) {
                // As typed (the box keeps the text; the value is rounded and kept in range).
                const double min = AttrNumber(ne, "min", 0), max = AttrNumber(ne, "max", 100);
                char* end = nullptr;
                double value = std::strtod(v.c_str(), &end);
                if (end == v.c_str())
                    value = NumEditNumber(ne);
                const double scale = std::pow(10.0, Decimals(ne));
                value = std::clamp(std::round(value * scale) / scale, min, max);
                ne->SetAttribute("value", NumberText(ne, value));
                if (Rml::Element* fill = ne->QuerySelector(".bar .fill"))
                    fill->SetProperty("width", std::format("{:.1f}%", max > min ? 100.0 * (value - min) / (max - min) : 0.0));
            }
            SyncPreview();
            return true;
        }
    }
    if (target->GetId() == "opt-shape") {
        SyncPreview();
        return true;
    }
    if (target->GetId() == "opt-retouch") {
        SwitchRetouchMode();
        return true;
    }
    const std::string id = target->GetId();
    if (bool* flag = id == "cur-precise" ? &cursor_.precise : id == "cur-outline" ? &cursor_.outline : id == "tab-opacity" ? &cursor_.varyOpacity
                     : id == "tab-color"                    ? &cursor_.varyColor
                     : id == "tab-width"                    ? &cursor_.varyWidth
                                                            : nullptr) {
        *flag = target->HasAttribute("checked");
        return true;
    }
    return false;
}

} // namespace pictur::ui
