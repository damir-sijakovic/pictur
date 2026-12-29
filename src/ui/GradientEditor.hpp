// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Gradient Editor (the Gradient dialog's Edit button), as in Paint Shop Pro 7: the list of gradients with New,
// Copy, Rename, Delete, Import and Export, and the chosen one's markers: colour markers below the Gradient bar (each
// the foreground, the background or a colour of its own), transparency markers below the Transparency bar, and a
// midpoint diamond above each pair. Click below a bar to add a marker, drag one to move it or off the bar to delete
// it. The presets are .gradient files in resources/gradients (a .ggr preset that is edited becomes one); #1-#3 are
// fixed, so editing them edits a copy in the Current gradient.

#include "doc/Gradient.hpp"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
class NvgRenderer;
} // namespace pictur

namespace pictur::ui {

class GradientEditor {
public:
    struct Host {
        std::function<std::pair<unsigned, unsigned>()> colors;      // foreground, background (0xRRGGBB)
        std::function<std::vector<doc::Gradient>()> gradients;      // the Styles' list (colour gradients, current, presets)
        std::function<void()> reload;                               // the presets changed on disk
        std::function<void(const doc::GradientDef&)> setCurrent;    // the Current gradient changed
        std::function<void(const std::string& title, const std::string& value, std::function<void(const std::string&)>)> askName;
        std::function<void(const std::string& text, std::function<void()>)> confirm; // Yes runs the action
        std::function<void(const std::string& text)> error;
        std::function<void(unsigned rgb, std::function<void(unsigned)>)> pickColor;
        std::function<void(std::function<void(const std::string& path)>)> importFile;
        std::function<void(const std::string& name, std::function<void(const std::string& path)>)> exportFile;
    };

    GradientEditor(Rml::ElementDocument* doc, std::string dir, Host host);

    void RegisterPainters(NvgRenderer& renderer);
    // Opens on a gradient (by name).
    void Prepare(const std::string& gradient);
    // OK: the changed gradients saved; returns the chosen one's name.
    std::string Accept();

    bool OnClick(Rml::Event& event);
    bool OnMouseDown(Rml::Event& event, float x, float y);
    void OnMouseMove(float x, float y);
    void OnMouseUp();
    void Update(); // follows the Location and Opacity fields

private:
    struct Entry {
        std::string name, file;
        doc::GradientDef def;
        bool fixed = false;   // #1-#3
        bool current = false; // the Current gradient
        bool changed = false;
    };
    // A bar's chosen marker, or the midpoint after it.
    struct Choice {
        int marker = 0;
        bool midpoint = false;
    };

    void Load(const std::string& select); // the list from the Styles' gradients, keeping unsaved changes
    void ShowList();
    void ScrollToSelected();
    void ShowState(); // fields and buttons for the chosen gradient and markers
    Entry& Selected() { return entries_[size_t(selected_)]; }
    // The gradient being changed: a fixed one is copied into the Current gradient first.
    doc::GradientDef& Editable();
    std::vector<doc::GradientMarker>& Markers(bool alpha) { return alpha ? Editable().alphas : Editable().colors; }
    doc::Gradient Built() const;
    bool BarHit(bool alpha, float x, float y);
    void DragTo(float x, float y);
    void SaveToFile(const Entry& entry);
    bool ValidName(const std::string& name);
    void NewGradient(bool copy);
    void Rename();
    void Delete();
    void Import();
    void ImportJasc(const std::string& path); // a .jgd or .grd file: each gradient in it as a .gradient
    void Export();

    Rml::ElementDocument* doc_;
    std::string dir_;
    Host host_;
    std::vector<Entry> entries_;
    int selected_ = 0;
    Choice colorChoice_, alphaChoice_;
    bool alphaFocus_ = false; // which bar the Location field last followed
    int scrollToSelected_ = 0; // frames until the chosen row is scrolled into view
    bool dragging_ = false, dragAlpha_ = false;
    float dragFrom_ = 0;
    int shownLocation_ = -1, shownAlphaLocation_ = -1, shownOpacity_ = -1;
};

} // namespace pictur::ui
