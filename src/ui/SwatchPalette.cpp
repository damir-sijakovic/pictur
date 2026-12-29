// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/SwatchPalette.hpp"

#include "app/SettingsDb.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/Scheme.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <nanovgx.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

namespace pictur::ui {

namespace {

constexpr float kCell = 16; // a slot and the space around it, as the Color dialog's

void Line(NVGcontext* vg, float x0, float y0, float x1, float y1, NVGcolor c)
{
    nvgBeginPath(vg);
    nvgMoveTo(vg, x0, y0);
    nvgLineTo(vg, x1, y1);
    nvgStrokeColor(vg, c);
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

} // namespace

std::vector<SwatchPalette::Swatch> SwatchPalette::ReadGpl(const std::string& path)
{
    std::vector<Swatch> out;
    std::ifstream in(path);
    std::string line;
    if (!std::getline(in, line) || !line.starts_with("GIMP Palette"))
        return out;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        // Name:, Columns: and # comments say nothing about the colours.
        const size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line[first] == '#' || std::isalpha(static_cast<unsigned char>(line[first])))
            continue;
        std::istringstream s(line);
        int r, g, b;
        if (!(s >> r >> g >> b))
            continue;
        std::string name;
        std::getline(s, name);
        const size_t a = name.find_first_not_of(" \t"), z = name.find_last_not_of(" \t");
        name = a == std::string::npos ? std::string() : name.substr(a, z - a + 1);
        out.push_back({doc::Rgba{uint8_t(std::clamp(r, 0, 255)), uint8_t(std::clamp(g, 0, 255)), uint8_t(std::clamp(b, 0, 255)), 255},
            std::move(name)});
    }
    return out;
}

void SwatchPalette::RegisterPainters(NvgRenderer& renderer)
{
    renderer.SetPainter("swatch-grid", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const int columns = Columns();
        // Only the rows the scrolling box shows.
        float top = r.y, bottom = r.Bottom();
        if (Rml::Element* box = el->GetParentNode()) {
            top = std::max(top, Pos(box).y);
            bottom = std::min(bottom, Pos(box).y + Size(box).y);
        }
        const int row0 = std::max(0, int((top - r.y) / kCell)), row1 = int(std::ceil((bottom - r.y) / kCell));
        auto rgb = [](unsigned c) { return nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)); };
        const NVGcolor shadow = rgb(NvgRenderer::kShadow), light = rgb(NvgRenderer::kHighlight), frame = rgb(scheme::Color("text"));
        for (int row = row0; row <= row1; ++row)
            for (int col = 0; col < columns; ++col) {
                const size_t i = size_t(row) * columns + col;
                if (i >= swatches_.size())
                    return;
                const float x = std::round(r.x) + float(col) * kCell + 1, y = std::round(r.y) + float(row) * kCell + 1;
                const float s = kCell - 2;
                const doc::Rgba c = swatches_[i].color;
                nvgBeginPath(vg);
                nvgRect(vg, x, y, s, s);
                nvgFillColor(vg, nvgRGB(c.r, c.g, c.b));
                nvgFill(vg);
                if (int(i) == hover_) {
                    // Hover: a black frame, as the Color dialog's slots.
                    nvgBeginPath(vg);
                    nvgRect(vg, x + 0.5f, y + 0.5f, s - 1, s - 1);
                    nvgStrokeColor(vg, frame);
                    nvgStrokeWidth(vg, 1);
                    nvgStroke(vg);
                } else {
                    // Sunken.
                    Line(vg, x, y + 0.5f, x + s - 1, y + 0.5f, shadow);
                    Line(vg, x + 0.5f, y, x + 0.5f, y + s - 1, shadow);
                    Line(vg, x, y + s - 0.5f, x + s, y + s - 0.5f, light);
                    Line(vg, x + s - 0.5f, y, x + s - 0.5f, y + s, light);
                }
            }
    });
}

void SwatchPalette::Load()
{
    names_.clear();
    files_.clear();
    std::error_code ec;
    for (const std::string& dir : dirs_)
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
            if (entry.path().extension() == ".gpl" && !files_.contains(entry.path().stem().string())) {
                names_.push_back(entry.path().stem().string());
                files_[entry.path().stem().string()] = entry.path().string();
            }
    std::sort(names_.begin(), names_.end(), [](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
            [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
    });
    std::string chosen = Db().Get("swatches.palette", "");
    if (std::find(names_.begin(), names_.end(), chosen) == names_.end())
        chosen = names_.empty() ? std::string() : names_.front();
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("sw-list"))) {
        list->RemoveAll();
        for (size_t i = 0; i < names_.size(); ++i)
            list->Add(Escape(names_[i]), names_[i]);
        list->SetValue(chosen);
    }
    Open(chosen);
}

void SwatchPalette::SaveState() const
{
    Db().Set("swatches.palette", current_);
}

void SwatchPalette::Open(const std::string& name)
{
    current_ = name;
    swatches_ = name.empty() ? std::vector<Swatch>{} : ReadGpl(files_.contains(name) ? files_[name] : std::string());
    hover_ = -1;
    laidWidth_ = -1;
    if (Rml::Element* box = doc_->GetElementById("sw-scroll"))
        box->SetScrollTop(0);
}

bool SwatchPalette::OnChange(Rml::Element* target)
{
    if (target->GetId() != "sw-list")
        return false;
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target); list && list->GetValue() != current_)
        Open(list->GetValue());
    return true;
}

int SwatchPalette::Columns() const
{
    Rml::Element* grid = doc_->GetElementById("sw-grid");
    return grid ? std::max(1, int(grid->GetBox().GetSize().x / kCell)) : 1;
}

void SwatchPalette::Update()
{
    Rml::Element* grid = doc_->GetElementById("sw-grid");
    if (!grid || !grid->IsVisible(true))
        return;
    const float width = grid->GetBox().GetSize().x;
    if (width == laidWidth_ && swatches_.size() == laidCount_)
        return;
    laidWidth_ = width;
    laidCount_ = swatches_.size();
    const int columns = Columns();
    SetPx(grid, "height", float((int(swatches_.size()) + columns - 1) / columns) * kCell);
}

int SwatchPalette::Index(Rml::Element* target, Rml::Vector2f mouse) const
{
    if (!target || target->GetId() != "sw-grid")
        return -1;
    const Rml::Vector2f p = target->GetAbsoluteOffset(Rml::BoxArea::Content);
    const int col = int((mouse.x - p.x) / kCell), row = int((mouse.y - p.y) / kCell);
    if (mouse.x < p.x || mouse.y < p.y || col >= Columns())
        return -1;
    const size_t i = size_t(row) * Columns() + col;
    return i < swatches_.size() ? int(i) : -1;
}

int SwatchPalette::ColorAt(Rml::Element* target, Rml::Vector2f mouse) const
{
    const int i = Index(target, mouse);
    return i < 0 ? -1 : int(swatches_[size_t(i)].color.Rgb());
}

std::string SwatchPalette::Hover(Rml::Element* target, Rml::Vector2f mouse)
{
    hover_ = Index(target, mouse);
    if (hover_ < 0)
        return {};
    const Swatch& s = swatches_[size_t(hover_)];
    return std::format("{}{}  R: {}  G: {}  B: {}  - Click: foreground, right-click: background.", s.name.empty() ? "" : s.name + "  ",
        Hex(s.color.Rgb()), s.color.r, s.color.g, s.color.b);
}

} // namespace pictur::ui
