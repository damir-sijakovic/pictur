#include "ui/LayerPalette.hpp"

#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

constexpr float kDragThreshold = 4;

// What the rows show; they are rebuilt only when this changes.
std::string Signature(doc::Document* d)
{
    std::string sig;
    if (d)
        for (int i = 0; i < d->LayerCount(); ++i) {
            const doc::Layer& l = d->Layers()[size_t(i)];
            sig += std::format("{}|{}|{}|{}|{}|{}|{};", l.name, l.visible, int(std::lround(l.opacity * 100)), int(l.blend), l.lockAlpha,
                i == d->CurrentIndex(), int(l.kind));
        }
    return sig;
}

} // namespace

LayerPalette::LayerPalette(Rml::ElementDocument* doc, Host host) : doc_(doc), host_(std::move(host)) {}

int LayerPalette::RowIndex(Rml::Element* el) const
{
    for (; el; el = el->GetParentNode())
        if (el->HasAttribute("layer"))
            return el->GetAttribute<int>("layer", -1);
    return -1;
}

void LayerPalette::Refresh()
{
    doc::Document* d = host_.document();
    Rml::Element* list = doc_->GetElementById("layer-list");
    Rml::Element* props = doc_->GetElementById("layer-props");
    if (!list || !props)
        return;

    const std::string sig = Signature(d);
    if (sig == shown_)
        return;
    shown_ = sig;

    std::string left, right;
    if (d) {
        for (int i = d->LayerCount() - 1; i >= 0; --i) {
            const doc::Layer& l = d->Layers()[size_t(i)];
            const bool current = i == d->CurrentIndex();
            // The layer type: raster dots, </> for an HTML layer, a vector mark for a vector (SVG) layer.
            left += std::format(R"(<div class="layer-row{}" layer="{}"><div class="ltree{}"/>{})"
                                R"(<div class="lname" status="Click to select the layer, drag to change the layer order, double click for properties.">{}</div>)"
                                R"(<div class="leye{}" icon="eyeglass" tip="Layer Visibility Toggle" status="Show or hide this layer."><div class="lx" icon="x"/></div></div>)",
                current ? " sel" : "", i, i == 0 ? " last" : "",
                l.kind == doc::LayerKind::Html     ? R"(<div class="ldots" icon="code" style="icon-size: 14; color: #0060c0;"/>)"
                : l.kind == doc::LayerKind::Vector ? R"(<div class="ldots" icon="vector" style="icon-size: 14; color: #b04000;"/>)"
                                                   : R"(<div class="ldots" paint="layer-raster"/>)",
                Escape(l.name), l.visible ? "" : " hidden");
            right += std::format(R"x(<div class="lprop-row" layer="{}"><div class="lopacity" paint="opacity-ramp" value="{}" tip="Layer Opacity (0 - 100%)" status="Drag to change the opacity of this layer."/>)x"
                                 R"(<div class="lblend" tip="Layer Blend Mode" status="Choose how this layer blends with the layers below.">{}</div><div class="lblend-arrow"/>)"
                                 R"(<div class="llock{}" icon="{}" tip="Lock Transparency" status="Lock the transparency of this layer."/></div>)",
                i, int(std::lround(l.opacity * 100)), doc::BlendModeName(l.blend), l.lockAlpha ? " on" : "", l.lockAlpha ? "lock" : "lock-open-off");
        }
    }
    list->SetInnerRML(left);
    props->SetInnerRML(right);
}

void LayerPalette::Update()
{
    // The two halves scroll together.
    Rml::Element* list = doc_->GetElementById("layer-list");
    Rml::Element* props = doc_->GetElementById("layer-props");
    if (list && props && props->GetScrollTop() != list->GetScrollTop())
        props->SetScrollTop(list->GetScrollTop());
}

void LayerPalette::SetOpacityFromMouse(float x)
{
    doc::Document* d = host_.document();
    if (!d || !opacityBar_ || dragLayer_ < 0 || dragLayer_ >= d->LayerCount())
        return;
    const float bx = Pos(opacityBar_).x, bw = Size(opacityBar_).x;
    const int value = std::clamp(int(std::lround((x - bx) / std::max(1.f, bw) * 100)), 0, 100);
    doc::Layer& l = d->Layers()[size_t(dragLayer_)];
    if (int(std::lround(l.opacity * 100)) == value)
        return;
    l.opacity = float(value) / 100.f;
    d->LayersChanged();
    d->modified = true;
    // Update just the bar while dragging; keeping the signature in step stops a rebuild under the mouse.
    opacityBar_->SetAttribute("value", value);
    shown_ = Signature(d);
    host_.changed();
}

bool LayerPalette::OnMouseDown(Rml::Event& event, Rml::Vector2f mouse)
{
    Rml::Element* target = event.GetTargetElement();
    if (!IsInside(target, doc_->GetElementById("pal-layers")))
        return false;
    doc::Document* d = host_.document();
    const int layer = RowIndex(target);
    if (!d || layer < 0 || layer >= d->LayerCount())
        return false;
    const int button = event.GetParameter<int>("button", 0);
    doc::Layer& l = d->Layers()[size_t(layer)];

    if (ClosestClass(target, "leye")) {
        d->PushPropertiesUndo("Layer View");
        l.visible = !l.visible;
        d->LayersChanged();
        host_.changed();
        return true;
    }
    if (ClosestClass(target, "llock")) {
        d->PushPropertiesUndo("Lock Transparency");
        l.lockAlpha = !l.lockAlpha;
        host_.changed();
        return true;
    }
    if (target->IsClassSet("lopacity") && button == 0) {
        d->PushPropertiesUndo("Layer Opacity");
        drag_ = Drag::Opacity;
        dragLayer_ = layer;
        opacityBar_ = target;
        SetOpacityFromMouse(mouse.x);
        return true;
    }
    if (ClosestClass(target, "lblend") || ClosestClass(target, "lblend-arrow")) {
        popupLayer_ = layer;
        Rml::Element* blend = ClosestClass(target, "lprop-row")->QuerySelector(".lblend");
        const Rml::Vector2f p = Pos(blend), s = Size(blend);
        // Mark the layer's current mode in the popup.
        Rml::ElementList items;
        doc_->QuerySelectorAll(items, "#m-blend mi");
        for (Rml::Element* it : items)
            it->SetClass("current", it->GetAttribute<int>("mode", -1) == int(l.blend));
        host_.popup("m-blend", p.x + s.x, p.y + s.y);
        return true;
    }
    if (ClosestClass(target, "layer-row")) {
        if (d->CurrentIndex() != layer) {
            d->SetCurrent(layer);
            host_.changed();
        }
        if (button == 1) {
            host_.popup("m-layer-context", mouse.x, mouse.y);
            return true;
        }
        drag_ = Drag::Reorder;
        dragLayer_ = layer;
        dragStart_ = mouse;
        dragStarted_ = false;
        dropTarget_ = -1;
        return true;
    }
    return false;
}

bool LayerPalette::OnDoubleClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (!ClosestClass(target, "lname"))
        return false;
    const int layer = RowIndex(target);
    if (layer >= 0)
        host_.properties(layer);
    return layer >= 0;
}

void LayerPalette::ShowDropTarget(int target)
{
    if (target == dropTarget_)
        return;
    dropTarget_ = target;
    Rml::ElementList rows;
    doc_->QuerySelectorAll(rows, "#layer-list .layer-row");
    for (Rml::Element* r : rows) {
        const int i = r->GetAttribute<int>("layer", -1);
        // Moving up drops above the target row, moving down below it.
        r->SetClass("drop-above", i == target && target > dragLayer_);
        r->SetClass("drop-below", i == target && target < dragLayer_);
    }
}

void LayerPalette::OnMouseMove(Rml::Vector2f mouse)
{
    if (drag_ == Drag::Opacity) {
        SetOpacityFromMouse(mouse.x);
        return;
    }
    if (drag_ != Drag::Reorder)
        return;
    if (!dragStarted_ && std::fabs(mouse.y - dragStart_.y) < kDragThreshold)
        return;
    dragStarted_ = true;
    Rml::ElementList rows;
    doc_->QuerySelectorAll(rows, "#layer-list .layer-row");
    int target = -1;
    for (Rml::Element* r : rows) {
        const Rml::Vector2f p = Pos(r), s = Size(r);
        if (mouse.y >= p.y && mouse.y < p.y + s.y)
            target = r->GetAttribute<int>("layer", -1);
    }
    if (target < 0 && !rows.empty())
        target = mouse.y < Pos(rows.front()).y ? rows.front()->GetAttribute<int>("layer", -1) : rows.back()->GetAttribute<int>("layer", -1);
    ShowDropTarget(target == dragLayer_ ? -1 : target);
}

void LayerPalette::OnMouseUp()
{
    if (drag_ == Drag::Reorder && dragStarted_ && dropTarget_ >= 0) {
        if (doc::Document* d = host_.document()) {
            d->PushStructureUndo("Change Layer Order");
            d->MoveLayer(dragLayer_, dropTarget_);
            host_.changed();
        }
    }
    if (drag_ == Drag::Reorder)
        ShowDropTarget(-1);
    drag_ = Drag::None;
    dragLayer_ = -1;
    opacityBar_ = nullptr;
}

} // namespace pictur::ui
