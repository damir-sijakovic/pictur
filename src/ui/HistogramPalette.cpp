// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/HistogramPalette.hpp"

#include "app/SettingsDb.hpp"
#include "doc/Document.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/Scheme.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <nanovgx.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

// The check boxes of the channels, in Channel order, and the colours their curves are drawn in.
constexpr const char* kCheckIds[] = {"hg-red", "hg-green", "hg-blue", "hg-grey", "hg-hue", "hg-sat", "hg-light"};
constexpr unsigned kCurveColors[] = {0xff0000, 0x00a000, 0x0000ff, 0x000000, 0xe08000, 0xc000c0, 0x00a0a0};

// The graph's plot area inside its content box: room for the axes on the left and below.
constexpr float kLeft = 8, kBottom = 6, kTop = 4, kRight = 4;

bool CheckedEl(Rml::ElementDocument* doc, const char* id)
{
    Rml::Element* el = doc->GetElementById(id);
    return el && el->HasAttribute("checked");
}

void SetCheckedEl(Rml::ElementDocument* doc, const char* id, bool on)
{
    if (Rml::Element* el = doc->GetElementById(id)) {
        if (on)
            el->SetAttribute("checked", "");
        else
            el->RemoveAttribute("checked");
    }
}

int DisplayChannel(Rml::ElementDocument* doc)
{
    auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById("hg-channel"));
    return sel ? std::clamp(std::atoi(sel->GetValue().c_str()), 0, int(HistogramPalette::kChannels) - 1) : 0;
}

// Hue, saturation and lightness, each 0..255 (HSL, as the Colors dialog).
void Hsl(int r, int g, int b, int& h, int& s, int& l)
{
    const int mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    l = (mx + mn + 1) / 2;
    if (d == 0) {
        h = s = 0;
        return;
    }
    s = (mx + mn) <= 255 ? d * 255 / (mx + mn) : d * 255 / (510 - mx - mn);
    float hf;
    if (mx == r)
        hf = float(g - b) / float(d);
    else if (mx == g)
        hf = 2 + float(b - r) / float(d);
    else
        hf = 4 + float(r - g) / float(d);
    if (hf < 0)
        hf += 6;
    h = std::min(255, int(hf * 256 / 6));
}

} // namespace

void HistogramPalette::RegisterPainters(NvgRenderer& renderer)
{
    renderer.SetPainter("histogram-graph", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        const float x0 = std::round(r.x + kLeft), y0 = std::round(r.y + kTop);
        const float w = std::floor(r.w - kLeft - kRight), h = std::floor(r.h - kTop - kBottom);
        if (w <= 0 || h <= 0)
            return;
        auto line = [&](float ax, float ay, float bx, float by, NVGcolor c) {
            nvgBeginPath(vg);
            nvgMoveTo(vg, ax, ay);
            nvgLineTo(vg, bx, by);
            nvgStrokeColor(vg, c);
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
        };
        const float bottom = y0 + h;
        // The picked range, shaded.
        const int a = from_ >= 0 ? from_ : hover_, b = from_ >= 0 ? to_ : hover_;
        if (a >= 0) {
            nvgBeginPath(vg);
            nvgRect(vg, x0 + float(a) * w / 256, y0, std::max(1.f, float(b - a + 1) * w / 256), h);
            nvgFillColor(vg, from_ >= 0 ? nvgRGB(0xc0, 0xd0, 0xff) : nvgRGB(0xe0, 0xe0, 0xe0));
            nvgFill(vg);
        }
        // Axes, with ticks: ten up the side, one each 32 values along the bottom.
        const unsigned text = scheme::Color("text");
        const NVGcolor axis = nvgRGB(uint8_t(text >> 16), uint8_t(text >> 8), uint8_t(text));
        line(x0 - 0.5f, y0, x0 - 0.5f, bottom + 0.5f, axis);
        line(x0 - 0.5f, bottom + 0.5f, x0 + w, bottom + 0.5f, axis);
        for (int i = 0; i <= 10; ++i) {
            const float y = std::round(bottom - float(i) * h / 10) + 0.5f;
            line(x0 - 4, y, x0 - 0.5f, y, axis);
        }
        for (int v = 0; v <= 256; v += 32) {
            const float x = std::round(x0 + float(v) * w / 256) - 0.5f;
            line(x, bottom + 0.5f, x, bottom + 4, axis);
        }
        if (total_ == 0)
            return;
        // The checked channels, scaled together to the highest count.
        uint32_t top = 1;
        for (int c = 0; c < kChannels; ++c)
            if (Shown(Channel(c)))
                top = std::max(top, *std::max_element(counts_[size_t(c)].begin(), counts_[size_t(c)].end()));
        nvgSave(vg);
        nvgIntersectScissor(vg, x0, y0 - 1, w, h + 1);
        for (int c = 0; c < kChannels; ++c) {
            if (!Shown(Channel(c)))
                continue;
            nvgBeginPath(vg);
            for (int v = 0; v < 256; ++v) {
                const float x = x0 + (float(v) + 0.5f) * w / 256;
                const float y = bottom - float(counts_[size_t(c)][size_t(v)]) * h / float(top);
                if (v == 0)
                    nvgMoveTo(vg, x, y);
                else
                    nvgLineTo(vg, x, y);
            }
            // Greyscale in the text's colour, so it shows on dark schemes.
            const unsigned rgb = c == Grey ? text : kCurveColors[c];
            nvgStrokeColor(vg, nvgRGB(uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb)));
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
        }
        nvgRestore(vg);
    });
}

void HistogramPalette::LoadState()
{
    const std::string shown = Db().Get("histogram.channels", "1111000");
    for (int c = 0; c < kChannels; ++c)
        SetCheckedEl(doc_, kCheckIds[c], size_t(c) < shown.size() && shown[size_t(c)] == '1');
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("hg-channel")))
        sel->SetValue(Db().Get("histogram.display", "3"));
    SetCheckedEl(doc_, "hg-merged", Db().Get("histogram.merged", "0") == "1");
    SetCheckedEl(doc_, "hg-selonly", Db().Get("histogram.selection", "0") == "1");
}

void HistogramPalette::SaveState() const
{
    std::string shown;
    for (int c = 0; c < kChannels; ++c)
        shown += CheckedEl(doc_, kCheckIds[c]) ? '1' : '0';
    Db().Set("histogram.channels", shown);
    Db().Set("histogram.display", std::to_string(DisplayChannel(doc_)));
    Db().Set("histogram.merged", CheckedEl(doc_, "hg-merged") ? "1" : "0");
    Db().Set("histogram.selection", CheckedEl(doc_, "hg-selonly") ? "1" : "0");
}

bool HistogramPalette::Shown(Channel c) const
{
    return CheckedEl(doc_, kCheckIds[c]);
}

void HistogramPalette::Count(doc::Document& d)
{
    for (auto& channel : counts_)
        channel.fill(0);
    total_ = 0;
    const std::vector<doc::Rgba>& px = merged_ ? d.Composite() : d.Current().px;
    const std::vector<uint8_t>& mask = d.SelectionMask();
    const bool masked = selectionOnly_ && d.HasSelection() && mask.size() == px.size();
    const doc::IRect area = masked ? d.SelectionBounds() : d.Bounds();
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            const size_t i = size_t(y) * d.Width() + x;
            const doc::Rgba p = px[i];
            if (p.a == 0 || (masked && mask[i] < 128))
                continue;
            ++counts_[Red][p.r];
            ++counts_[Green][p.g];
            ++counts_[Blue][p.b];
            ++counts_[Grey][(p.r * 77 + p.g * 150 + p.b * 29) >> 8];
            int h, s, l;
            Hsl(p.r, p.g, p.b, h, s, l);
            // Greys have no hue.
            if (s > 0)
                ++counts_[Hue][size_t(h)];
            ++counts_[Saturation][size_t(s)];
            ++counts_[Lightness][size_t(l)];
            ++total_;
        }
}

void HistogramPalette::Update(doc::Document* d, double now)
{
    Rml::Element* graph = doc_->GetElementById("hg-graph");
    if (!graph || !graph->IsVisible(true))
        return;
    const bool merged = CheckedEl(doc_, "hg-merged"), selectionOnly = CheckedEl(doc_, "hg-selonly");
    const bool changed = d != counted_ || merged != merged_ || selectionOnly != selectionOnly_ ||
                         (d && (d->Changes() != changes_ || d->CurrentIndex() != layer_ || d->LayerCount() != layers_));
    dirty_ |= changed;
    // While the image keeps changing (painting, dragging), counted again a few times a second.
    if (dirty_ && (d != counted_ || merged != merged_ || selectionOnly != selectionOnly_ || now - countedAt_ >= 0.2)) {
        counted_ = d;
        merged_ = merged;
        selectionOnly_ = selectionOnly;
        if (d) {
            changes_ = d->Changes();
            layer_ = d->CurrentIndex();
            layers_ = d->LayerCount();
            Count(*d);
        } else {
            for (auto& channel : counts_)
                channel.fill(0);
            total_ = 0;
        }
        countedAt_ = now;
        dirty_ = false;
    }
    ShowStats();
}

void HistogramPalette::ShowStats()
{
    const auto& h = counts_[size_t(DisplayChannel(doc_))];
    const int a = from_ >= 0 ? from_ : hover_, b = from_ >= 0 ? to_ : hover_;
    std::string values, in, below, above, mean, median;
    if (total_ > 0) {
        uint64_t sum = 0, half = 0;
        int med = 0;
        for (int v = 0; v < 256; ++v)
            sum += uint64_t(v) * h[size_t(v)];
        for (int v = 0; v < 256; ++v) {
            half += h[size_t(v)];
            if (half * 2 >= total_) {
                med = v;
                break;
            }
        }
        mean = std::format("{:.1f}", double(sum) / double(total_));
        median = std::to_string(med);
        if (a >= 0) {
            uint64_t inside = 0, under = 0, over = 0;
            for (int v = 0; v < 256; ++v)
                (v < a ? under : v > b ? over : inside) += h[size_t(v)];
            auto pct = [&](uint64_t n) { return std::format("{:.1f}", 100.0 * double(n) / double(total_)); };
            values = a == b ? std::to_string(a) : std::format("{} - {}", a, b);
            in = pct(inside);
            below = pct(under);
            above = pct(over);
        }
    }
    const std::string all = values + '|' + in + '|' + below + '|' + above + '|' + mean + '|' + median;
    if (all == shownStats_)
        return;
    shownStats_ = all;
    auto set = [&](const char* id, const std::string& text) {
        if (Rml::Element* el = doc_->GetElementById(id))
            el->SetInnerRML(text);
    };
    set("hg-values", values);
    set("hg-in", in);
    set("hg-below", below);
    set("hg-above", above);
    set("hg-mean", mean);
    set("hg-median", median);
}

int HistogramPalette::ValueAt(Rml::Vector2f mouse) const
{
    Rml::Element* graph = doc_->GetElementById("hg-graph");
    if (!graph || !graph->IsVisible(true))
        return -1;
    const Rml::Vector2f p = graph->GetAbsoluteOffset(Rml::BoxArea::Content), s = graph->GetBox().GetSize();
    const float w = std::floor(s.x - kLeft - kRight);
    const float x = mouse.x - std::round(p.x + kLeft);
    if (mouse.y < p.y || mouse.y >= p.y + s.y || x < 0 || x >= w || w <= 0)
        return -1;
    return std::clamp(int(x * 256 / w), 0, 255);
}

bool HistogramPalette::OnMouseDown(Rml::Element* target, Rml::Vector2f mouse)
{
    if (!target || target->GetId() != "hg-graph")
        return false;
    const int v = ValueAt(mouse);
    // A press outside the plot clears the range.
    from_ = to_ = dragStart_ = v;
    dragging_ = v >= 0;
    return true;
}

void HistogramPalette::OnMouseMove(Rml::Vector2f mouse)
{
    if (dragging_) {
        Rml::Element* graph = doc_->GetElementById("hg-graph");
        const Rml::Vector2f p = graph->GetAbsoluteOffset(Rml::BoxArea::Content), s = graph->GetBox().GetSize();
        const float w = std::floor(s.x - kLeft - kRight);
        const int v = std::clamp(int((mouse.x - std::round(p.x + kLeft)) * 256 / std::max(1.f, w)), 0, 255);
        from_ = std::min(dragStart_, v);
        to_ = std::max(dragStart_, v);
        return;
    }
    hover_ = ValueAt(mouse);
}

void HistogramPalette::OnMouseUp()
{
    dragging_ = false;
}

} // namespace pictur::ui
