// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/GradientEditor.hpp"

#include "gfx/NvgRenderer.hpp"
#include "gfx/Scheme.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <nanovgx.h>

#include <algorithm>
#include <string_view>
#include <iterator>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>

namespace pictur::ui {

namespace {

using Marker = doc::GradientMarker;

// A bar element: the strip between 6 px margins (markers poke out that far), midpoints above, markers below.
constexpr float kMargin = 6, kBarTop = 12, kBarBottom = 27, kMarkerBottom = 46;

struct Geometry {
    float x0, x1, top, bottom;
    float X(float position) const { return x0 + position * (x1 - x0); }
    float Position(float x) const { return std::clamp((x - x0) / std::max(1.f, x1 - x0), 0.f, 1.f); }
};

Geometry GeometryOf(Rml::Element* el)
{
    const Rml::Vector2f p = Pos(el), s = Size(el);
    // Whole pixels, so the strip's columns meet.
    return {std::round(p.x + kMargin), std::round(p.x + s.x - kMargin), std::round(p.y + kBarTop), std::round(p.y + kBarBottom)};
}

NVGcolor Rgb(doc::Rgba c)
{
    return nvgRGB(c.r, c.g, c.b);
}

NVGcolor Scheme(const char* key)
{
    const unsigned c = scheme::Color(key);
    return nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c));
}

void Checker(NVGcontext* vg, float x, float y, float w, float h)
{
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, nvgRGB(255, 255, 255));
    nvgFill(vg);
    nvgBeginPath(vg);
    for (float cy = 0; cy < h; cy += 6)
        for (float cx = (int(cy / 6) % 2) * 6.f; cx < w; cx += 12)
            nvgRect(vg, x + cx, y + cy, std::min(6.f, w - cx), std::min(6.f, h - cy));
    nvgFillColor(vg, nvgRGB(192, 192, 192));
    nvgFill(vg);
}

// The bar's strip, one column at a time. Without antialiasing: scaled interfaces put the columns' edges between
// screen pixels, and their soft edges overlapping showed as stripes; hard-edged, they meet exactly.
template <typename F>
void Strip(NVGcontext* vg, const Geometry& g, F colorAt)
{
    nvgShapeAntiAlias(vg, 0);
    for (float x = g.x0; x < g.x1; x += 1) {
        nvgBeginPath(vg);
        nvgRect(vg, x, g.top, std::min(1.f, g.x1 - x), g.bottom - g.top);
        nvgFillColor(vg, colorAt(g.Position(x + 0.5f)));
        nvgFill(vg);
    }
    nvgShapeAntiAlias(vg, 1);
    nvgBeginPath(vg);
    nvgRect(vg, g.x0 - 0.5f, g.top - 0.5f, g.x1 - g.x0 + 1, g.bottom - g.top + 1);
    nvgStrokeColor(vg, nvgRGB(0, 0, 0));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

// A marker below the bar: a point up to the bar and a body showing its colour; the chosen one's point black.
void MarkerShape(NVGcontext* vg, float x, float top, NVGcolor body, bool chosen)
{
    x = std::round(x) + 0.5f;
    nvgBeginPath(vg);
    nvgMoveTo(vg, x, top);
    nvgLineTo(vg, x + 5, top + 6);
    nvgLineTo(vg, x - 5, top + 6);
    nvgClosePath(vg);
    nvgFillColor(vg, chosen ? nvgRGB(0, 0, 0) : Scheme("face"));
    nvgFill(vg);
    nvgStrokeColor(vg, nvgRGB(0, 0, 0));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
    nvgBeginPath(vg);
    nvgRect(vg, x - 5, top + 6, 10, 11);
    nvgFillColor(vg, body);
    nvgFill(vg);
    nvgStroke(vg);
}

void Diamond(NVGcontext* vg, float x, float y, bool chosen)
{
    x = std::round(x) + 0.5f;
    nvgBeginPath(vg);
    nvgMoveTo(vg, x, y - 4);
    nvgLineTo(vg, x + 4, y);
    nvgLineTo(vg, x, y + 4);
    nvgLineTo(vg, x - 4, y);
    nvgClosePath(vg);
    nvgFillColor(vg, chosen ? nvgRGB(0, 0, 0) : Scheme("face"));
    nvgFill(vg);
    nvgStrokeColor(vg, nvgRGB(0, 0, 0));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

// A Windows button edge: raised, or pressed in.
void Bevel(NVGcontext* vg, const Rect& r, bool raised)
{
    auto line = [vg](float x0, float y0, float x1, float y1, unsigned c) {
        nvgBeginPath(vg);
        nvgMoveTo(vg, x0, y0);
        nvgLineTo(vg, x1, y1);
        nvgStrokeColor(vg, nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    };
    const float x0 = std::round(r.x) + 0.5f, y0 = std::round(r.y) + 0.5f, x1 = x0 + std::round(r.w) - 1, y1 = y0 + std::round(r.h) - 1;
    nvgBeginPath(vg);
    nvgRect(vg, r.x, r.y, r.w, r.h);
    nvgFillColor(vg, Scheme("face"));
    nvgFill(vg);
    const unsigned lit = raised ? NvgRenderer::kHighlight : NvgRenderer::kDarkShadow, dark = raised ? NvgRenderer::kDarkShadow : NvgRenderer::kHighlight;
    line(x0, y0, x1, y0, lit);
    line(x0, y0, x0, y1, lit);
    line(x0, y1, x1, y1, dark);
    line(x1, y0, x1, y1 + 0.5f, dark);
}

float MidpointX(const Geometry& g, const std::vector<Marker>& m, size_t i)
{
    return g.X(m[i].position + (m[i + 1].position - m[i].position) * m[i].midpoint);
}

void SetEnabled(Rml::ElementDocument* doc, const char* id, bool on)
{
    if (Rml::Element* el = doc->GetElementById(id)) {
        if (on)
            el->RemoveAttribute("disabled");
        else
            el->SetAttribute("disabled", "");
    }
}

} // namespace

GradientEditor::GradientEditor(Rml::ElementDocument* doc, std::string dir, Host host) : doc_(doc), dir_(std::move(dir)), host_(std::move(host)) {}

void GradientEditor::Prepare(const std::string& gradient)
{
    entries_.clear();
    Load(gradient);
    colorChoice_ = alphaChoice_ = {};
    alphaFocus_ = false;
    if (Rml::Element* dialog = doc_->GetElementById("dlg-gradedit"))
        ToolOptions::BuildNumEdits(dialog);
    ShowList();
    ShowState();
}

void GradientEditor::Load(const std::string& select)
{
    // Unsaved changes survive a reload (New, Rename... change the presets on disk).
    std::vector<Entry> before = std::move(entries_);
    entries_.clear();
    const std::vector<doc::Gradient> list = host_.gradients();
    auto add = [&](const doc::Gradient& g, bool fixed, bool current) {
        Entry e{g.name, g.file, g.def, fixed, current, false};
        for (const Entry& old : before)
            if (old.changed && old.name == e.name) {
                e.def = old.def;
                e.changed = true;
            }
        entries_.push_back(std::move(e));
    };
    // As PSP: the Current gradient first, then #1-#3, then the presets.
    for (const doc::Gradient& g : list)
        if (g.name == "Current gradient")
            add(g, false, true);
    for (const doc::Gradient& g : list)
        if (g.name.starts_with("#"))
            add(g, true, false);
    for (const doc::Gradient& g : list)
        if (!g.file.empty())
            add(g, false, false);
    selected_ = 0;
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].name == select)
            selected_ = int(i);
}

void GradientEditor::ShowList()
{
    Rml::Element* list = doc_->GetElementById("ge-list");
    if (!list)
        return;
    std::string rml;
    for (size_t i = 0; i < entries_.size(); ++i)
        rml += std::format(R"(<div class="ge-row{}" entry="{}">{}{}</div>)", int(i) == selected_ ? " sel" : "", i, Escape(entries_[i].name),
            entries_[i].changed ? " *" : "");
    list->SetInnerRML(rml);
    scrollToSelected_ = 2; // once the rows are laid out: clicks come before the frame's layout
}

void GradientEditor::ScrollToSelected()
{
    Rml::Element* list = doc_->GetElementById("ge-list");
    Rml::Element* row = list ? list->QuerySelector(".ge-row.sel") : nullptr;
    if (!row)
        return;
    const float top = row->GetOffsetTop(), h = row->GetOffsetHeight(), view = list->GetClientHeight();
    if (top < list->GetScrollTop())
        list->SetScrollTop(top);
    else if (top + h > list->GetScrollTop() + view)
        list->SetScrollTop(top + h - view);
}

void GradientEditor::ShowState()
{
    const Entry& e = Selected();
    const bool file = !e.fixed && !e.current;
    SetEnabled(doc_, "ge-rename", file);
    SetEnabled(doc_, "ge-delete", file);
    const doc::GradientDef& def = e.def;
    colorChoice_.marker = std::clamp(colorChoice_.marker, 0, int(def.colors.size()) - 1);
    alphaChoice_.marker = std::clamp(alphaChoice_.marker, 0, int(def.alphas.size()) - 1);
    if (colorChoice_.midpoint && colorChoice_.marker + 1 >= int(def.colors.size()))
        colorChoice_.midpoint = false;
    if (alphaChoice_.midpoint && alphaChoice_.marker + 1 >= int(def.alphas.size()))
        alphaChoice_.midpoint = false;
    const Marker& c = def.colors[size_t(colorChoice_.marker)];
    const Marker& a = def.alphas[size_t(alphaChoice_.marker)];
    shownLocation_ = int(std::lround((colorChoice_.midpoint ? c.midpoint : c.position) * 100));
    shownAlphaLocation_ = int(std::lround((alphaChoice_.midpoint ? a.midpoint : a.position) * 100));
    shownOpacity_ = a.opacity;
    if (Rml::Element* el = doc_->GetElementById("ge-loc"))
        ToolOptions::SetNumEditValue(el, shownLocation_);
    if (Rml::Element* el = doc_->GetElementById("ge-aloc"))
        ToolOptions::SetNumEditValue(el, shownAlphaLocation_);
    if (Rml::Element* el = doc_->GetElementById("ge-opacity"))
        ToolOptions::SetNumEditValue(el, shownOpacity_);
}

doc::GradientDef& GradientEditor::Editable()
{
    Entry& e = Selected();
    if (e.fixed) {
        // #1-#3 stay as they are: the change goes to a copy in the Current gradient.
        const doc::GradientDef copy = e.def;
        for (size_t i = 0; i < entries_.size(); ++i)
            if (entries_[i].current) {
                selected_ = int(i);
                entries_[i].def = copy;
                break;
            }
        ShowList();
    }
    Entry& target = Selected();
    if (!target.changed) {
        target.changed = true;
        ShowList();
    }
    return target.def;
}

doc::Gradient GradientEditor::Built() const
{
    const auto [fg, bg] = host_.colors();
    return doc::BuildGradient(entries_[size_t(selected_)].name, entries_[size_t(selected_)].def, doc::Rgba::FromRgb(fg), doc::Rgba::FromRgb(bg));
}

void GradientEditor::RegisterPainters(NvgRenderer& renderer)
{
    auto bar = [this](bool alpha) {
        return [this, alpha](NVGcontext* vg, Rml::Element* el, const Rect&) {
            if (entries_.empty())
                return;
            const Geometry g = GeometryOf(el);
            const doc::GradientDef& def = entries_[size_t(selected_)].def;
            const auto [fgRgb, bgRgb] = host_.colors();
            const doc::Rgba fg = doc::Rgba::FromRgb(fgRgb), bg = doc::Rgba::FromRgb(bgRgb);
            // The colours alone, or the opacity as grey (black: clear, white: opaque).
            Strip(vg, g, [&](float p) {
                if (alpha) {
                    const uint8_t v = uint8_t(std::lround(def.OpacityAt(p) * 2.55));
                    return nvgRGB(v, v, v);
                }
                return Rgb(def.ColorAt(p, fg, bg));
            });
            const std::vector<Marker>& m = alpha ? def.alphas : def.colors;
            const Choice& choice = alpha ? alphaChoice_ : colorChoice_;
            for (size_t i = 0; i + 1 < m.size(); ++i)
                Diamond(vg, MidpointX(g, m, i), g.top - 6, choice.midpoint && int(i) == choice.marker);
            for (size_t i = 0; i < m.size(); ++i) {
                const Marker& k = m[i];
                NVGcolor body;
                if (alpha) {
                    const uint8_t v = uint8_t(std::lround(k.opacity * 2.55));
                    body = nvgRGB(v, v, v);
                } else {
                    body = Rgb(k.source == Marker::Source::Foreground ? fg : k.source == Marker::Source::Background ? bg : k.color);
                }
                MarkerShape(vg, g.X(k.position), g.bottom + 1, body, !choice.midpoint && int(i) == choice.marker);
            }
        };
    };
    renderer.SetPainter("ge-cbar", bar(false));
    renderer.SetPainter("ge-abar", bar(true));
    renderer.SetPainter("ge-result", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        if (entries_.empty())
            return;
        const doc::Gradient g = Built();
        Checker(vg, r.x, r.y, r.w, r.h);
        nvgShapeAntiAlias(vg, 0); // columns meeting exactly (see Strip)
        for (float x = 0; x < r.w; x += 1) {
            const doc::Rgba c = g.At(x / std::max(1.f, r.w - 1));
            nvgBeginPath(vg);
            nvgRect(vg, r.x + x, r.y, std::min(1.f, r.w - x), r.h);
            nvgFillColor(vg, nvgRGBA(c.r, c.g, c.b, c.a));
            nvgFill(vg);
        }
        nvgShapeAntiAlias(vg, 1);
        nvgBeginPath(vg);
        nvgRect(vg, r.x - 0.5f, r.y - 0.5f, r.w + 1, r.h + 1);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    });
    // Fore, Back and Custom: the chosen colour marker's source, pressed in; each shows its colour.
    renderer.SetPainter("ge-source", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        if (entries_.empty())
            return;
        const std::string which = Attr(el, "source");
        const doc::GradientDef& def = entries_[size_t(selected_)].def;
        const Marker& m = def.colors[size_t(std::clamp(colorChoice_.marker, 0, int(def.colors.size()) - 1))];
        const auto [fg, bg] = host_.colors();
        const Marker::Source source = which == "fore" ? Marker::Source::Foreground : which == "back" ? Marker::Source::Background : Marker::Source::Custom;
        const bool pressed = m.source == source;
        const doc::Rgba color = which == "fore" ? doc::Rgba::FromRgb(fg) : which == "back" ? doc::Rgba::FromRgb(bg) : m.color;
        Bevel(vg, r, !pressed);
        nvgBeginPath(vg);
        nvgRect(vg, r.x + 4, r.y + 4, r.w - 8, r.h - 8);
        nvgFillColor(vg, Rgb(color));
        nvgFill(vg);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    });
    renderer.SetPainter("ge-swatch", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        if (entries_.empty())
            return;
        const doc::GradientDef& def = entries_[size_t(selected_)].def;
        const Marker& m = def.colors[size_t(std::clamp(colorChoice_.marker, 0, int(def.colors.size()) - 1))];
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, r.w, r.h);
        nvgFillColor(vg, Rgb(m.color));
        nvgFill(vg);
    });
}

bool GradientEditor::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (Rml::Element* row = ClosestClass(target, "ge-row")) {
        selected_ = std::clamp(std::atoi(Attr(row, "entry").c_str()), 0, int(entries_.size()) - 1);
        colorChoice_ = alphaChoice_ = {};
        ShowList();
        ShowState();
        return true;
    }
    if (Rml::Element* button = Closest(target, "source"); button && button->GetId().starts_with("ge-")) {
        if (colorChoice_.midpoint)
            return true;
        const std::string which = Attr(button, "source");
        Marker& m = Markers(false)[size_t(colorChoice_.marker)];
        m.source = which == "fore" ? Marker::Source::Foreground : which == "back" ? Marker::Source::Background : Marker::Source::Custom;
        return true;
    }
    if (target->GetId() == "ge-swatch") {
        if (colorChoice_.midpoint)
            return true;
        const doc::Rgba now = Selected().def.colors[size_t(colorChoice_.marker)].color;
        host_.pickColor(now.Rgb(), [this](unsigned rgb) {
            Marker& m = Markers(false)[size_t(colorChoice_.marker)];
            m.color = doc::Rgba::FromRgb(rgb);
            m.source = Marker::Source::Custom;
        });
        return true;
    }
    Rml::Element* button = Closest(target, "cmd");
    if (button && button->HasAttribute("disabled") && Attr(button, "cmd").starts_with("ge."))
        return true;
    const std::string cmd = Attr(button, "cmd");
    if (cmd == "ge.new")
        NewGradient(false);
    else if (cmd == "ge.copy")
        NewGradient(true);
    else if (cmd == "ge.rename")
        Rename();
    else if (cmd == "ge.delete")
        Delete();
    else if (cmd == "ge.import")
        Import();
    else if (cmd == "ge.export")
        Export();
    else
        return false;
    return true;
}

bool GradientEditor::OnMouseDown(Rml::Event& event, float x, float y)
{
    Rml::Element* target = event.GetTargetElement();
    if (target->GetId() == "ge-cbar")
        return BarHit(false, x, y);
    if (target->GetId() == "ge-abar")
        return BarHit(true, x, y);
    return false;
}

bool GradientEditor::BarHit(bool alpha, float x, float y)
{
    Rml::Element* el = doc_->GetElementById(alpha ? "ge-abar" : "ge-cbar");
    if (!el || entries_.empty())
        return false;
    const Geometry g = GeometryOf(el);
    const std::vector<Marker>& m = Selected().def.*(alpha ? &doc::GradientDef::alphas : &doc::GradientDef::colors);
    Choice& choice = alpha ? alphaChoice_ : colorChoice_;
    alphaFocus_ = alpha;
    // A midpoint diamond above the bar.
    if (y < g.top)
        for (size_t i = 0; i + 1 < m.size(); ++i)
            if (std::abs(x - MidpointX(g, m, i)) <= 5) {
                choice = {int(i), true};
                dragging_ = true;
                dragAlpha_ = alpha;
                ShowState();
                return true;
            }
    // A marker below it: the nearest within reach.
    if (y >= g.bottom - 2) {
        int best = -1;
        float bestDistance = 7;
        for (size_t i = 0; i < m.size(); ++i)
            if (const float d = std::abs(x - g.X(m[i].position)); d < bestDistance)
                best = int(i), bestDistance = d;
        if (best >= 0) {
            choice = {best, false};
            dragging_ = true;
            dragAlpha_ = alpha;
            dragFrom_ = y;
            ShowState();
            return true;
        }
    }
    // Elsewhere on or below the bar: a new marker there, keeping the gradient as it looks.
    if (y >= g.top - 2) {
        const float at = g.Position(x);
        const auto [fg, bg] = host_.colors();
        Marker added;
        added.position = at;
        added.color = Selected().def.ColorAt(at, doc::Rgba::FromRgb(fg), doc::Rgba::FromRgb(bg));
        added.opacity = Selected().def.OpacityAt(at);
        std::vector<Marker>& list = Markers(alpha);
        const auto place = std::upper_bound(list.begin(), list.end(), at, [](float p, const Marker& k) { return p < k.position; });
        const int index = int(place - list.begin());
        list.insert(place, added);
        choice = {index, false};
        dragging_ = true;
        dragAlpha_ = alpha;
        dragFrom_ = y;
        ShowState();
        return true;
    }
    return false;
}

void GradientEditor::OnMouseMove(float x, float y)
{
    if (dragging_)
        DragTo(x, y);
}

void GradientEditor::DragTo(float x, float y)
{
    Rml::Element* el = doc_->GetElementById(dragAlpha_ ? "ge-abar" : "ge-cbar");
    if (!el)
        return;
    const Geometry g = GeometryOf(el);
    Choice& choice = dragAlpha_ ? alphaChoice_ : colorChoice_;
    std::vector<Marker>& m = Markers(dragAlpha_);
    if (choice.midpoint) {
        const Marker &a = m[size_t(choice.marker)], &b = m[size_t(choice.marker) + 1];
        const float span = b.position - a.position;
        m[size_t(choice.marker)].midpoint = span > 0 ? std::clamp((g.Position(x) - a.position) / span, 0.01f, 0.99f) : 0.5f;
        ShowState();
        return;
    }
    // Dragged well below the bar: the marker goes (two always stay).
    const float below = Pos(el).y + Size(el).y + 16;
    if (y > below && m.size() > 2) {
        m.erase(m.begin() + choice.marker);
        choice = {std::max(0, choice.marker - 1), false};
        dragging_ = false;
        ShowState();
        return;
    }
    m[size_t(choice.marker)].position = g.Position(x);
    // Keep the markers in order, the chosen one moving past its neighbours.
    while (choice.marker > 0 && m[size_t(choice.marker) - 1].position > m[size_t(choice.marker)].position) {
        std::swap(m[size_t(choice.marker) - 1], m[size_t(choice.marker)]);
        --choice.marker;
    }
    while (choice.marker + 1 < int(m.size()) && m[size_t(choice.marker) + 1].position < m[size_t(choice.marker)].position) {
        std::swap(m[size_t(choice.marker) + 1], m[size_t(choice.marker)]);
        ++choice.marker;
    }
    ShowState();
}

void GradientEditor::OnMouseUp()
{
    dragging_ = false;
}

void GradientEditor::Update()
{
    if (entries_.empty())
        return;
    if (scrollToSelected_ > 0 && --scrollToSelected_ == 0)
        ScrollToSelected();
    auto read = [this](const char* id) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? ToolOptions::NumEditValue(el) : -1;
    };
    // Typed or spun values: the chosen marker's location (or its midpoint's) and opacity.
    if (const int v = read("ge-loc"); v >= 0 && v != shownLocation_) {
        shownLocation_ = v;
        std::vector<Marker>& m = Markers(false);
        if (colorChoice_.midpoint)
            m[size_t(colorChoice_.marker)].midpoint = std::clamp(v / 100.f, 0.01f, 0.99f);
        else {
            m[size_t(colorChoice_.marker)].position = std::clamp(v / 100.f, 0.f, 1.f);
            std::stable_sort(m.begin(), m.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
        }
    }
    if (const int v = read("ge-aloc"); v >= 0 && v != shownAlphaLocation_) {
        shownAlphaLocation_ = v;
        std::vector<Marker>& m = Markers(true);
        if (alphaChoice_.midpoint)
            m[size_t(alphaChoice_.marker)].midpoint = std::clamp(v / 100.f, 0.01f, 0.99f);
        else {
            m[size_t(alphaChoice_.marker)].position = std::clamp(v / 100.f, 0.f, 1.f);
            std::stable_sort(m.begin(), m.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
        }
    }
    if (const int v = read("ge-opacity"); v >= 0 && v != shownOpacity_) {
        shownOpacity_ = v;
        if (!alphaChoice_.midpoint)
            Markers(true)[size_t(alphaChoice_.marker)].opacity = std::clamp(v, 0, 100);
    }
}

bool GradientEditor::ValidName(const std::string& name)
{
    if (name.empty() || name.find_first_of("/\\:*?\"<>|") != std::string::npos || name.starts_with("#") || name == "Current gradient") {
        host_.error("A gradient name cannot be empty, start with #, or contain / \\ : * ? \" < > |.");
        return false;
    }
    if (std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == name; })) {
        host_.error(std::format("There is already a gradient named \"{}\".", name));
        return false;
    }
    return true;
}

void GradientEditor::SaveToFile(const Entry& e)
{
    const std::filesystem::path path = std::filesystem::path(dir_) / (e.name + ".gradient");
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec); // the user's gradients folder, made when first needed
    std::ofstream out(path);
    out << doc::WriteGradientDef(e.name, e.def);
    if (!out) {
        host_.error(std::format("Could not save {}.", path.string()));
        return;
    }
    // An edited GIMP preset of the user's becomes a Pictur gradient (Pictur's own presets stay: the user's copy wins).
    if (!e.file.empty() && std::filesystem::path(e.file) != path && std::filesystem::path(e.file).parent_path() == std::filesystem::path(dir_))
        std::filesystem::remove(e.file, ec);
}

void GradientEditor::NewGradient(bool copy)
{
    const std::string base = copy ? "Copy of " + Selected().name : std::string();
    host_.askName(copy ? "Copy Gradient" : "New Gradient", base, [this, copy](const std::string& name) {
        if (!ValidName(name))
            return;
        Entry e;
        e.name = name;
        // New: foreground to background, as PSP starts one.
        e.def = copy ? Selected().def : doc::ColorGradient(0, {0, 0, 0, 255}, {255, 255, 255, 255}).def;
        SaveToFile(e);
        host_.reload();
        Load(name);
        colorChoice_ = alphaChoice_ = {};
        ShowList();
        ShowState();
    });
}

void GradientEditor::Rename()
{
    const Entry e = Selected();
    if (e.fixed || e.current)
        return;
    host_.askName("Rename Gradient", e.name, [this, e](const std::string& name) {
        if (name == e.name || !ValidName(name))
            return;
        Entry renamed = e;
        renamed.name = name;
        SaveToFile(renamed);
        std::error_code ec;
        std::filesystem::remove(e.file, ec);
        host_.reload();
        Load(name);
        ShowList();
        ShowState();
    });
}

void GradientEditor::Delete()
{
    const Entry e = Selected();
    if (e.fixed || e.current)
        return;
    host_.confirm(std::format("Delete the gradient \"{}\"?", Escape(e.name)), [this, e] {
        std::error_code ec;
        std::filesystem::remove(e.file, ec);
        host_.reload();
        Load("Current gradient");
        ShowList();
        ShowState();
    });
}

void GradientEditor::Import()
{
    host_.importFile([this](const std::string& path) {
        // A copy in the presets, as it is (a .ggr stays one until it is edited).
        const std::filesystem::path from(path);
        std::string ext = from.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".jgd" || ext == ".grd") {
            ImportJasc(path);
            return;
        }
        if (ext != ".ggr" && ext != ".gradient") {
            host_.error("Only GIMP (.ggr), Paint Shop Pro (.jgd), old Photoshop (.grd) and Pictur (.gradient) gradients can be imported.");
            return;
        }
        std::string stem = from.stem().string(), name = stem;
        auto taken = [&](const std::string& n) {
            return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == n; }) ||
                std::filesystem::exists(std::filesystem::path(dir_) / (n + ext));
        };
        for (int i = 2; taken(name); ++i)
            name = stem + " " + std::to_string(i);
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        std::filesystem::copy_file(from, std::filesystem::path(dir_) / (name + ext), ec);
        if (ec) {
            host_.error(std::format("Could not import {}.", path));
            return;
        }
        host_.reload();
        // The file's own Name line may differ: choose what was added.
        const std::vector<doc::Gradient> list = host_.gradients();
        std::string added = name;
        for (const doc::Gradient& g : list)
            if (std::filesystem::path(g.file).stem() == name)
                added = g.name;
        Load(added);
        ShowList();
        ShowState();
    });
}

void GradientEditor::ImportJasc(const std::string& path)
{
    // Paint Shop Pro 7's gradients (and old Photoshop's, the same format): each one in the file becomes a Pictur
    // gradient (.gradient) in the presets, to be edited like the others.
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto list = doc::ReadJascGradients(bytes);
    if (list.empty()) {
        host_.error(std::format("{} is not a gradient Pictur can read (Paint Shop Pro 7 and Photoshop 5 gradients are).", Escape(path)));
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    std::string first;
    for (const auto& [fileName, def] : list) {
        const std::string stem = fileName.empty() ? std::filesystem::path(path).stem().string() : fileName;
        std::string name = stem;
        auto taken = [&](const std::string& n) {
            if (std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == n; }))
                return true;
            for (const char* ext : {".gradient", ".ggr", ".jgd", ".grd"})
                if (std::filesystem::exists(std::filesystem::path(dir_) / (n + ext)))
                    return true;
            return false;
        };
        for (int i = 2; taken(name); ++i)
            name = stem + " " + std::to_string(i);
        // The file named as the gradient, without what file names cannot have.
        std::string file = name;
        for (char& c : file)
            if (std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos)
                c = '_';
        std::ofstream out(std::filesystem::path(dir_) / (file + ".gradient"), std::ios::binary);
        out << doc::WriteGradientDef(name, def);
        if (!out) {
            host_.error(std::format("Could not save the gradient {}.", Escape(name)));
            return;
        }
        if (first.empty())
            first = name;
    }
    host_.reload();
    Load(first);
    ShowList();
    ShowState();
}

void GradientEditor::Export()
{
    const Entry e = Selected();
    host_.exportFile(e.name, [this, e](const std::string& path) {
        std::string ext = std::filesystem::path(path).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        const auto [fg, bg] = host_.colors();
        std::ofstream out(path);
        out << (ext == ".gradient" ? doc::WriteGradientDef(e.name, e.def)
                                   : doc::WriteGgr(doc::BuildGradient(e.name, e.def, doc::Rgba::FromRgb(fg), doc::Rgba::FromRgb(bg)),
                                         doc::Rgba::FromRgb(fg), doc::Rgba::FromRgb(bg)));
        if (!out)
            host_.error(std::format("Could not save {}.", path));
    });
}

std::string GradientEditor::Accept()
{
    for (Entry& e : entries_) {
        if (!e.changed)
            continue;
        if (e.current)
            host_.setCurrent(e.def);
        else if (!e.fixed)
            SaveToFile(e);
        e.changed = false;
    }
    host_.reload();
    return entries_.empty() ? std::string() : Selected().name;
}

} // namespace pictur::ui
