// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// The Skin Object tool: nine-slice objects on Skin Layers (see doc/Skin.hpp), part of CanvasController.
#include "ui/CanvasController.hpp"

#include "doc/Skin.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/Painters.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <nanovgx.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <algorithm>
#include <cmath>

namespace pictur::ui {

doc::Layer* CanvasController::ChosenSkinLayer(WindowManager::Image* image) const
{
    if (!image)
        image = windows_.Active();
    if (!image || std::none_of(windows_.Images().begin(), windows_.Images().end(), [&](const auto& im) { return im.get() == image; }))
        return nullptr; // its window was closed
    doc::Layer& layer = image->doc->Current();
    if (layer.kind != doc::LayerKind::Skin || layer.selectedSkin < 0 || layer.selectedSkin >= int(layer.skins.size()))
        return nullptr;
    return &layer;
}

void CanvasController::SkinShowChosen()
{
    if (doc::Layer* layer = ChosenSkinLayer())
        ShowSkinInPanel(layer->skins[size_t(layer->selectedSkin)]);
}

doc::SkinObject CanvasController::SkinFromPanel() const
{
    doc::SkinObject o;
    o.source = skinSource_;
    o.top = ReadNum("opt-skint", 0), o.right = ReadNum("opt-skinr", 0), o.bottom = ReadNum("opt-skinb", 0), o.left = ReadNum("opt-skinl", 0);
    o.edges = std::clamp(ReadSelect("opt-skinedges", 0), 0, 2);
    o.centre = std::clamp(ReadSelect("opt-skincentre", 1), 0, 2);
    doc::ClampSkinMargins(o);
    return o;
}

void CanvasController::ShowSkinInPanel(const doc::SkinObject& o)
{
    skinSource_ = o.source;
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    set("opt-skint", o.top), set("opt-skinr", o.right), set("opt-skinb", o.bottom), set("opt-skinl", o.left);
    auto choose = [&](const char* id, int v) {
        if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id)))
            sel->SetValue(std::to_string(v));
    };
    choose("opt-skinedges", o.edges), choose("opt-skincentre", o.centre);
}

void CanvasController::SkinSetSource(std::shared_ptr<const doc::SkinImage> source)
{
    if (!source)
        return;
    // A new picture starts with a quarter of its smaller side as each border.
    doc::SkinObject o = SkinFromPanel();
    o.source = std::move(source);
    const int border = std::max(1, std::min(o.source->width, o.source->height) / 4);
    o.top = o.right = o.bottom = o.left = border;
    doc::ClampSkinMargins(o);
    ShowSkinInPanel(o);
    host_.status(std::format("A {} x {} picture: set its guides, then Apply.", o.source->width, o.source->height));
}

void CanvasController::SkinApply(bool add)
{
    WindowManager::Image* image = windows_.Active();
    if (!image)
        return;
    doc::Document& d = *image->doc;
    doc::SkinObject o = SkinFromPanel();
    doc::Layer* chosen = ChosenSkinLayer(image);
    if (!o.source && chosen)
        o.source = chosen->skins[size_t(chosen->selectedSkin)].source;
    if (add)
        chosen = nullptr;
    if (!o.source) {
        host_.status("Paste a picture (or take one from a selection, or load a skin) first.");
        return;
    }
    doc::ClampSkinMargins(o);
    if (chosen) {
        // The chosen object changed, in its place (grown if its border no longer fits).
        d.PushStructureUndo("Change Skin Object");
        chosen = ChosenSkinLayer(image); // the layer was copied for undo
        doc::SkinObject& old = chosen->skins[size_t(chosen->selectedSkin)];
        o.box = {old.box.x0, old.box.y0, old.box.x0 + std::max(old.box.W(), doc::SkinMinWidth(o)), old.box.y0 + std::max(old.box.H(), doc::SkinMinHeight(o))};
        o.name = old.name, o.visible = old.visible;
        old = o;
    } else {
        // A new object at the picture's own size in the middle of the image, on a skin layer (a new one if needed).
        if (d.Current().kind != doc::LayerKind::Skin) {
            d.PushStructureUndo("New Skin Layer");
            int n = 1;
            while (std::any_of(d.Layers().begin(), d.Layers().end(), [&](const doc::Layer& l) { return l.name == "Skin" + std::to_string(n); }))
                ++n;
            d.AddLayer("Skin" + std::to_string(n));
            d.Current().kind = doc::LayerKind::Skin;
        } else {
            d.PushStructureUndo("New Skin Object");
        }
        // In the middle, each further one a little lower and to the right, so they do not hide each other.
        const int step = 16 * (int(d.Current().skins.size()) % 8);
        const int x = (d.Width() - o.source->width) / 2 + step, y = (d.Height() - o.source->height) / 2 + step;
        o.box = {x, y, x + o.source->width, y + o.source->height};
        o.name = doc::NewSkinObjectName(d.Current());
        d.Current().skins.push_back(o);
        d.Current().selectedSkin = int(d.Current().skins.size()) - 1;
    }
    doc::RenderSkinLayer(d, d.CurrentIndex());
    host_.documentChanged();
}

void CanvasController::SkinDelete()
{
    doc::Layer* layer = ChosenSkinLayer();
    if (!layer) {
        host_.status("Click a skin object first.");
        return;
    }
    doc::Document& d = *windows_.Active()->doc;
    d.PushStructureUndo("Delete Skin Object");
    layer = &d.Current();
    layer->skins.erase(layer->skins.begin() + layer->selectedSkin);
    layer->selectedSkin = -1;
    doc::RenderSkinLayer(d, d.CurrentIndex());
    host_.documentChanged();
}

bool CanvasController::SkinSave(const std::string& path, std::string& error)
{
    doc::SkinObject o = SkinFromPanel();
    if (!o.source)
        if (doc::Layer* layer = ChosenSkinLayer())
            o.source = layer->skins[size_t(layer->selectedSkin)].source;
    return doc::SaveSkinFile(path, o, error);
}

bool CanvasController::SkinLoad(const std::string& path, std::string& error)
{
    doc::SkinObject o;
    if (!doc::LoadSkinFile(path, o, error))
        return false;
    // Ready to Apply: as a new object (nothing chosen), with its guides and modes.
    if (WindowManager::Image* image = windows_.Active(); image && image->doc->Current().kind == doc::LayerKind::Skin) {
        image->doc->Current().selectedSkin = -1;
        host_.documentChanged();
    }
    ShowSkinInPanel(o);
    return true;
}

bool CanvasController::SkinPress(WindowManager::Image* image, Rml::Vector2f mouse)
{
    doc::Document& d = *image->doc;
    doc::Layer& layer = d.Current();
    if (layer.kind != doc::LayerKind::Skin) {
        host_.status("Choose a skin layer (Layers > New Skin Layer), or set up a picture in Tool Options and Apply.");
        return true;
    }
    const Rml::Vector2f ip = windows_.ToImage(image, mouse);
    skinImage_ = image;
    int handle = ChosenSkinLayer(image) ? SkinHandleAt(ip, image->zoom) : -1;
    if (handle < 0) {
        // Another object (the topmost under the mouse), or none.
        const int picked = doc::SkinObjectAt(layer, int(std::floor(ip.x)), int(std::floor(ip.y)));
        if (picked != layer.selectedSkin) {
            layer.selectedSkin = picked;
            host_.documentChanged(); // the Layer palette marks it
        }
        if (picked < 0)
            return true;
        ShowSkinInPanel(layer.skins[size_t(picked)]);
        handle = 8;
    }
    skinHandle_ = handle;
    skinStartBox_ = layer.skins[size_t(layer.selectedSkin)].box;
    startImage_ = ip;
    skinUndo_ = false;
    action_ = Action::Skin;
    return true;
}

int CanvasController::SkinHandleAt(Rml::Vector2f ip, float zoom) const
{
    doc::Layer* layer = ChosenSkinLayer(skinImage_);
    if (!layer)
        return -1;
    const doc::IRect& b = layer->skins[size_t(layer->selectedSkin)].box;
    const float tol = 5.f / zoom;
    const float xs[] = {float(b.x0), float(b.x1), float(b.x1), float(b.x0)}, ys[] = {float(b.y0), float(b.y0), float(b.y1), float(b.y1)};
    auto near = [&](float x, float y) { return std::abs(ip.x - x) <= tol && std::abs(ip.y - y) <= tol; };
    for (int i = 0; i < 4; ++i)
        if (near(xs[i], ys[i]))
            return i;
    const float mx = (float(b.x0) + float(b.x1)) / 2, my = (float(b.y0) + float(b.y1)) / 2;
    if (near(mx, float(b.y0)))
        return 4;
    if (near(float(b.x1), my))
        return 5;
    if (near(mx, float(b.y1)))
        return 6;
    if (near(float(b.x0), my))
        return 7;
    return b.Contains(int(std::floor(ip.x)), int(std::floor(ip.y))) ? 8 : -1;
}

void CanvasController::DragSkin(Rml::Vector2f ip)
{
    doc::Layer* layer = ChosenSkinLayer(skinImage_);
    if (!layer || skinHandle_ < 0)
        return;
    doc::SkinObject& o = layer->skins[size_t(layer->selectedSkin)];
    const int dx = int(std::lround(ip.x - startImage_.x)), dy = int(std::lround(ip.y - startImage_.y));
    doc::IRect b = skinStartBox_;
    const int minW = doc::SkinMinWidth(o), minH = doc::SkinMinHeight(o);
    // Corners and sides move their edges (never closer than the border); inside moves it all.
    const bool left = skinHandle_ == 0 || skinHandle_ == 3 || skinHandle_ == 7, right = skinHandle_ == 1 || skinHandle_ == 2 || skinHandle_ == 5;
    const bool top = skinHandle_ == 0 || skinHandle_ == 1 || skinHandle_ == 4, bottom = skinHandle_ == 2 || skinHandle_ == 3 || skinHandle_ == 6;
    if (skinHandle_ == 8) {
        b = {b.x0 + dx, b.y0 + dy, b.x1 + dx, b.y1 + dy};
    } else {
        if (left)
            b.x0 = std::min(b.x0 + dx, b.x1 - minW);
        if (right)
            b.x1 = std::max(b.x1 + dx, b.x0 + minW);
        if (top)
            b.y0 = std::min(b.y0 + dy, b.y1 - minH);
        if (bottom)
            b.y1 = std::max(b.y1 + dy, b.y0 + minH);
    }
    if (b == o.box)
        return;
    doc::Document& d = *skinImage_->doc;
    if (!skinUndo_) {
        // One undo step a drag; the object found again after it (the layer's objects were copied).
        d.PushStructureUndo(skinHandle_ == 8 ? "Move Skin Object" : "Resize Skin Object");
        skinUndo_ = true;
        layer = ChosenSkinLayer(skinImage_);
        if (!layer)
            return;
    }
    layer->skins[size_t(layer->selectedSkin)].box = b;
    doc::RenderSkinLayer(d, d.CurrentIndex());
}

void CanvasController::DrawSkinBox(NVGcontext* vg, const Rect& r, WindowManager::Image* image)
{
    doc::Layer* layer = ChosenSkinLayer(image);
    if (!layer)
        return;
    const float zoom = image->zoom;
    const doc::SkinObject& o = layer->skins[size_t(layer->selectedSkin)];
    auto sx = [&](float x) { return std::floor(r.x + x * zoom) + 0.5f; };
    auto sy = [&](float y) { return std::floor(r.y + y * zoom) + 0.5f; };
    const float x0 = sx(float(o.box.x0)), y0 = sy(float(o.box.y0)), x1 = sx(float(o.box.x1)), y1 = sy(float(o.box.y1));
    // Its guides: where the corners end and the edges begin (light green, as the slices are usually drawn).
    nvgBeginPath(vg);
    const float gl = sx(float(o.box.x0 + std::min(o.left, o.box.W()))), gr = sx(float(o.box.x1 - std::min(o.right, o.box.W())));
    const float gt = sy(float(o.box.y0 + std::min(o.top, o.box.H()))), gb = sy(float(o.box.y1 - std::min(o.bottom, o.box.H())));
    nvgMoveTo(vg, gl, y0), nvgLineTo(vg, gl, y1), nvgMoveTo(vg, gr, y0), nvgLineTo(vg, gr, y1);
    nvgMoveTo(vg, x0, gt), nvgLineTo(vg, x1, gt), nvgMoveTo(vg, x0, gb), nvgLineTo(vg, x1, gb);
    nvgStrokeColor(vg, nvgRGBA(80, 220, 80, 200));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
    // The box and its handles, as the Deform tool's.
    nvgBeginPath(vg);
    nvgRect(vg, x0, y0, x1 - x0, y1 - y0);
    nvgStrokeColor(vg, nvgRGB(0, 0, 0));
    nvgStroke(vg);
    nvgBeginPath(vg);
    auto handle = [&](float x, float y) { nvgRect(vg, std::floor(x) - 2.5f, std::floor(y) - 2.5f, 6, 6); };
    const float mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
    handle(x0, y0), handle(x1, y0), handle(x1, y1), handle(x0, y1), handle(mx, y0), handle(x1, my), handle(mx, y1), handle(x0, my);
    nvgFillColor(vg, nvgRGB(255, 255, 255));
    nvgFill(vg);
    nvgStroke(vg);
}

void CanvasController::DrawSkinPreview(NVGcontext* vg, const Rect& r)
{
    nvgBeginPath(vg);
    nvgRect(vg, r.x, r.y, r.w, r.h);
    nvgFillColor(vg, nvgRGB(255, 255, 255));
    nvgFill(vg);
    if (!skinSource_ || skinSource_->width <= 0) {
        if (skinTexture_ >= 0)
            nvgDeleteImage(vg, skinTexture_), skinTexture_ = -1, skinTextureFor_ = nullptr;
        return;
    }
    const doc::SkinImage& img = *skinSource_;
    if (skinTextureFor_ != &img) {
        if (skinTexture_ >= 0)
            nvgDeleteImage(vg, skinTexture_);
        skinTexture_ = nvgCreateImageRGBA(vg, img.width, img.height, NVG_IMAGE_NEAREST, reinterpret_cast<const unsigned char*>(img.px.data()));
        skinTextureFor_ = &img;
    }
    // The picture fitted in, with room round it for the guides' handles.
    const float pad = 8;
    const float scale = std::min((r.w - 2 * pad) / float(img.width), (r.h - 2 * pad) / float(img.height));
    const float w = float(img.width) * scale, h = float(img.height) * scale;
    const float x = std::round(r.x + (r.w - w) / 2), y = std::round(r.y + (r.h - h) / 2);
    skinPreviewX_ = x, skinPreviewY_ = y, skinPreviewScale_ = scale;
    FillChecker(vg, x, y, w, h, 6, x, y);
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, x, y, w, h, 0, skinTexture_, 1));
    nvgFill(vg);
    // The four guides across the whole preview, in green.
    const doc::SkinObject o = SkinFromPanel();
    const float gl = std::floor(x + float(o.left) * scale) + 0.5f, gr = std::floor(x + float(img.width - o.right) * scale) + 0.5f;
    const float gt = std::floor(y + float(o.top) * scale) + 0.5f, gb = std::floor(y + float(img.height - o.bottom) * scale) + 0.5f;
    nvgBeginPath(vg);
    nvgMoveTo(vg, gl, r.y), nvgLineTo(vg, gl, r.y + r.h), nvgMoveTo(vg, gr, r.y), nvgLineTo(vg, gr, r.y + r.h);
    nvgMoveTo(vg, r.x, gt), nvgLineTo(vg, r.x + r.w, gt), nvgMoveTo(vg, r.x, gb), nvgLineTo(vg, r.x + r.w, gb);
    nvgStrokeColor(vg, nvgRGB(40, 200, 40));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

bool CanvasController::SkinPreviewPress(Rml::Element* target, Rml::Vector2f mouse)
{
    if (!target || target->GetId() != "opt-skinpreview" || !skinSource_)
        return false;
    // The nearest guide (within a few pixels) is dragged.
    const doc::SkinObject o = SkinFromPanel();
    const float s = skinPreviewScale_;
    const float d[] = {std::abs(mouse.y - (skinPreviewY_ + float(o.top) * s)), std::abs(mouse.x - (skinPreviewX_ + float(skinSource_->width - o.right) * s)),
        std::abs(mouse.y - (skinPreviewY_ + float(skinSource_->height - o.bottom) * s)), std::abs(mouse.x - (skinPreviewX_ + float(o.left) * s))};
    skinGuide_ = -1;
    float best = 7;
    for (int i = 0; i < 4; ++i)
        if (d[i] < best)
            best = d[i], skinGuide_ = i;
    return true;
}

void CanvasController::DragSkinGuide(Rml::Vector2f mouse)
{
    if (skinGuide_ < 0 || !skinSource_ || skinPreviewScale_ <= 0)
        return;
    const doc::SkinImage& img = *skinSource_;
    const int sx = int(std::lround((mouse.x - skinPreviewX_) / skinPreviewScale_)), sy = int(std::lround((mouse.y - skinPreviewY_) / skinPreviewScale_));
    const doc::SkinObject o = SkinFromPanel();
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    // Each guide stays on its own side of the opposite one.
    switch (skinGuide_) {
    case 0: set("opt-skint", std::clamp(sy, 0, img.height - o.bottom)); break;
    case 1: set("opt-skinr", std::clamp(img.width - sx, 0, img.width - o.left)); break;
    case 2: set("opt-skinb", std::clamp(img.height - sy, 0, img.height - o.top)); break;
    case 3: set("opt-skinl", std::clamp(sx, 0, img.width - o.right)); break;
    }
}

} // namespace pictur::ui
