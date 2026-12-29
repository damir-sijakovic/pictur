// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/PaletteDialogs.hpp"

#include "gfx/NvgRenderer.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <nanovgx.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

constexpr int kColumns = 16;      // dialog grids
constexpr int kFieldColumns = 8;  // the colour panel

void Fill(NVGcontext* vg, float x, float y, float w, float h, doc::Rgba c)
{
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, nvgRGB(c.r, c.g, c.b));
    nvgFill(vg);
}

void Outline(NVGcontext* vg, float x, float y, float w, float h, NVGcolor c)
{
    nvgBeginPath(vg);
    nvgRect(vg, x + 0.5f, y + 0.5f, w - 1, h - 1);
    nvgStrokeColor(vg, c);
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

} // namespace

void PaletteDialogs::RegisterPainters(NvgRenderer& renderer)
{
    // Dialog grid: 16 entries a row in the chosen order, the chosen entry framed in black.
    renderer.SetPainter("palette-grid", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        const float cell = std::floor(r.w / kColumns);
        for (size_t pos = 0; pos < order_.size(); ++pos) {
            const int entry = order_[pos];
            const float x = std::round(r.x) + float(pos % kColumns) * cell, y = std::round(r.y) + float(pos / kColumns) * cell;
            Fill(vg, x + 2, y + 2, cell - 4, cell - 4, palette_[size_t(entry)]);
            if (entry == selected_)
                Outline(vg, x, y, cell, cell, nvgRGB(0, 0, 0));
        }
    });

    // Colour panel for Greyscale and Palette images: the image's palette, 8 entries a row.
    renderer.SetPainter("palette-field", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        doc::Document* d = active_ ? active_() : nullptr;
        Fill(vg, r.x, r.y, r.w, r.h, {255, 255, 255, 255});
        if (!d || d->palette.empty())
            return;
        const int rows = int((d->palette.size() + kFieldColumns - 1) / kFieldColumns);
        const float cw = r.w / kFieldColumns, ch = r.h / float(rows);
        for (size_t i = 0; i < d->palette.size(); ++i) {
            const float x = r.x + float(i % kFieldColumns) * cw, y = r.y + float(i / kFieldColumns) * ch;
            Fill(vg, std::floor(x), std::floor(y), std::ceil(cw), std::ceil(ch), d->palette[i]);
        }
    });
}

void PaletteDialogs::PreparePick(const std::vector<doc::Rgba>& palette, unsigned current)
{
    editing_ = false;
    palette_ = original_ = palette;
    selected_ = palette_.empty() ? 0 : doc::NearestIndex(palette_, doc::Rgba::FromRgb(current));
    sort_ = -1;
    Update("dlg-palpick");
}

unsigned PaletteDialogs::Picked() const
{
    return selected_ >= 0 && selected_ < int(palette_.size()) ? palette_[size_t(selected_)].Rgb() : 0;
}

void PaletteDialogs::PrepareEdit(const doc::Document& d)
{
    editing_ = true;
    palette_ = original_ = d.palette;
    selected_ = 0;
    sort_ = -1;
    Update("dlg-paledit");
}

unsigned PaletteDialogs::Entry(int index) const
{
    return index >= 0 && index < int(palette_.size()) ? palette_[size_t(index)].Rgb() : 0;
}

void PaletteDialogs::SetEntry(int index, unsigned rgb)
{
    if (index < 0 || index >= int(palette_.size()))
        return;
    palette_[size_t(index)] = doc::Rgba::FromRgb(rgb);
    sort_ = -1; // re-sort: the colour may have moved
    Update("dlg-paledit");
}

void PaletteDialogs::Revert()
{
    palette_ = original_;
    sort_ = -1;
    Update("dlg-paledit");
}

void PaletteDialogs::AcceptEdit(doc::Document& d)
{
    if (palette_ == original_)
        return;
    d.PushCanvasUndo("Edit Palette");
    doc::ReplacePalette(d, palette_);
}

int PaletteDialogs::GridCell(Rml::Element* grid, float x, float y) const
{
    const Rml::Vector2f p = grid->GetAbsoluteOffset(Rml::BoxArea::Content), s = grid->GetBox().GetSize(Rml::BoxArea::Content);
    const float cell = std::floor(s.x / kColumns);
    if (x < p.x || y < p.y || cell <= 0)
        return -1;
    const int col = int((x - std::round(p.x)) / cell), row = int((y - std::round(p.y)) / cell);
    const int pos = row * kColumns + col;
    return col < kColumns && pos < int(order_.size()) ? order_[size_t(pos)] : -1;
}

int PaletteDialogs::FieldCell(Rml::Element* field, float x, float y) const
{
    doc::Document* d = active_ ? active_() : nullptr;
    if (!d || d->palette.empty())
        return -1;
    const Rml::Vector2f p = field->GetAbsoluteOffset(Rml::BoxArea::Content), s = field->GetBox().GetSize(Rml::BoxArea::Content);
    const int rows = int((d->palette.size() + kFieldColumns - 1) / kFieldColumns);
    const int col = std::clamp(int((x - p.x) / (s.x / kFieldColumns)), 0, kFieldColumns - 1);
    const int row = std::clamp(int((y - p.y) / (s.y / float(rows))), 0, rows - 1);
    const int i = row * kFieldColumns + col;
    return i < int(d->palette.size()) ? i : -1;
}

bool PaletteDialogs::OnClick(Rml::Event& event, float x, float y)
{
    Rml::Element* target = event.GetTargetElement();
    if (target->GetId() != std::string(Prefix()) + "-grid")
        return false;
    if (const int cell = GridCell(target, x, y); cell >= 0) {
        selected_ = cell;
        ShowInfo();
    }
    return true;
}

void PaletteDialogs::ShowInfo()
{
    const std::string p = Prefix();
    auto set = [&](const char* suffix, const std::string& v) {
        if (Rml::Element* el = doc_->GetElementById(p + suffix); el && el->GetInnerRML() != v)
            el->SetInnerRML(v);
    };
    if (selected_ < 0 || selected_ >= int(palette_.size()))
        return;
    const doc::Rgba c = palette_[size_t(selected_)];
    set("-index", std::to_string(selected_));
    set("-color", std::format("R:{}, G:{}, B:{}", c.r, c.g, c.b));
    set("-html", std::format("#{:02X}{:02X}{:02X}", c.r, c.g, c.b));
    if (Rml::Element* revert = doc_->GetElementById("pe-revert")) {
        if (palette_ == original_)
            revert->SetAttribute("disabled", "");
        else
            revert->RemoveAttribute("disabled");
    }
}

void PaletteDialogs::Update(const std::string& dialog)
{
    auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(std::string(Prefix()) + "-sort"));
    const int sort = select ? std::clamp(std::atoi(select->GetValue().c_str()), 0, 2) : 0;
    if (sort != sort_) {
        sort_ = sort;
        order_ = doc::SortedOrder(palette_, doc::PaletteSort(sort));
        ShowInfo();
    }
    (void)dialog;
}

} // namespace pictur::ui
