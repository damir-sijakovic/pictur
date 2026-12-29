// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/ModelDialog.hpp"

#include "gfx/ModelRenderer.hpp"
#include "gfx/NvgRenderer.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <nanovgx.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>

namespace pictur::ui {

namespace {

// "Block_WoodPlanks.obj" -> "Block WoodPlanks"
std::string Label(const std::filesystem::path& p)
{
    std::string s = p.stem().string();
    std::replace(s.begin(), s.end(), '_', ' ');
    return s;
}

int Wrap180(int a)
{
    a %= 360;
    return a > 180 ? a - 360 : a < -180 ? a + 360 : a;
}

} // namespace

void ModelDialog::Open(doc::Document* target)
{
    target_ = target;
    original_.clear();
    proofKey_.clear();
    proofWanted_ = autoProof_; // shown at once with Auto proof on
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("m3-file"));
    if (!list)
        return;
    // Each name once: the first folder's (the user's) wins.
    std::map<std::string, std::string> byName; // lower-case file name -> path
    for (const std::string& dir : dirs_) {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            if (!e.is_regular_file(ec))
                continue;
            std::string ext = e.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (ext != ".obj")
                continue;
            std::string key = e.path().filename().string();
            std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            byName.emplace(key, e.path().string());
        }
    }
    std::vector<std::pair<std::string, std::string>> items; // label, path
    for (const auto& [key, path] : byName)
        items.push_back({Label(path), path});
    // One chosen with Browse... stays listed.
    if (!chosen_.empty() && std::none_of(items.begin(), items.end(), [&](const auto& i) { return i.second == chosen_; }) &&
        std::filesystem::exists(chosen_))
        items.push_back({Label(chosen_), chosen_});
    std::sort(items.begin(), items.end());
    list->RemoveAll();
    int selected = -1;
    for (size_t i = 0; i < items.size(); ++i) {
        list->Add(Escape(items[i].first), items[i].second);
        if (items[i].second == chosen_)
            selected = int(i);
    }
    if (items.empty()) {
        chosen_.clear();
        SetInfo("No models: put .obj files in an objs folder, or Browse...");
    } else {
        if (selected < 0)
            selected = 0, chosen_ = items[0].second;
        list->SetSelection(selected);
    }
    loaded_.clear(); // read again (the file may have changed)
    ShowView(view_);
    previewKey_.clear();
}

void ModelDialog::Choose(const std::string& path)
{
    chosen_ = path;
    doc::Document* target = target_;
    std::vector<doc::Rgba> original = std::move(original_);
    Open(target);
    original_ = std::move(original); // a proof still shown stays undoable
}

void ModelDialog::Command(const std::string& cmd)
{
    if (cmd == "m3.proof") {
        proofWanted_ = true;
    } else if (cmd == "m3.reset") {
        // The view and light as at first; the model stays chosen.
        view_ = doc::ModelView{};
        ShowView(view_);
    } else if (cmd == "m3.autoproof") {
        autoProof_ = !autoProof_;
        if (Rml::Element* eye = doc_->GetElementById("m3-autoproof"))
            eye->SetClass("on", autoProof_);
        if (autoProof_)
            proofWanted_ = true;
        else
            RestoreImage();
    }
}

doc::ModelView ModelDialog::ImageView() const
{
    doc::ModelView v = view_;
    if (target_ && target_->HasSelection()) {
        // Fitted into the selection's box, centred on it.
        const doc::IRect b = target_->EditArea();
        const int w = target_->Width(), h = target_->Height();
        v.zoom = std::max(1, int(std::lround(v.zoom * double(std::min(b.W(), b.H())) / std::min(w, h))));
        v.panX = (b.x0 + b.x1) / 2 - w / 2;
        v.panY = (b.y0 + b.y1) / 2 - h / 2;
    }
    return v;
}

bool ModelDialog::RenderImage(ModelRenderer& renderer, std::vector<doc::Rgba>& out, std::string& error)
{
    if (!target_ || !model_) {
        error = "Choose a model first.";
        return false;
    }
    return renderer.Render(model_, ImageView(), target_->Width(), target_->Height(), false, out, error);
}

void ModelDialog::RestoreImage()
{
    if (!target_ || original_.empty())
        return;
    target_->Current().px = original_;
    target_->Invalidate(target_->Bounds());
    original_.clear();
    proofKey_.clear();
}

bool ModelDialog::Apply(ModelRenderer& renderer, std::string& error)
{
    view_ = ReadView();
    std::vector<doc::Rgba> drawn;
    if (!RenderImage(renderer, drawn, error)) {
        RestoreImage();
        return false;
    }
    // From the layer as it was, so the undo step holds the real before.
    RestoreImage();
    const std::vector<doc::Rgba> before = target_->Current().px;
    target_->BeginEdit();
    const doc::IRect changed = doc::PaintModelLayer(*target_, before, drawn);
    target_->EndEdit("Load 3D Object", changed);
    target_->modified = true;
    target_ = nullptr;
    return true;
}

void ModelDialog::Cancel()
{
    RestoreImage();
    target_ = nullptr;
    dragging_ = false;
}

doc::ModelView ModelDialog::ReadView() const
{
    doc::ModelView v = view_;
    auto num = [&](const char* id, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? ToolOptions::NumEditValue(el) : fallback;
    };
    v.yaw = num("m3-yaw", v.yaw), v.pitch = num("m3-pitch", v.pitch), v.roll = num("m3-roll", v.roll), v.zoom = num("m3-zoom", v.zoom);
    v.lightAngle = num("m3-langle", v.lightAngle), v.lightHeight = num("m3-lheight", v.lightHeight), v.outline = num("m3-outline", v.outline);
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("m3-shading")); sel && !sel->GetValue().empty())
        v.shading = std::clamp(std::atoi(sel->GetValue().c_str()), 0, doc::kModelShadings - 1);
    return v;
}

void ModelDialog::ShowView(const doc::ModelView& v)
{
    auto set = [&](const char* id, int value) {
        if (Rml::Element* el = doc_->GetElementById(id); el && ToolOptions::NumEditValue(el) != value)
            ToolOptions::SetNumEditValue(el, value);
    };
    set("m3-yaw", v.yaw), set("m3-pitch", v.pitch), set("m3-roll", v.roll), set("m3-zoom", v.zoom);
    set("m3-langle", v.lightAngle), set("m3-lheight", v.lightHeight), set("m3-outline", v.outline);
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("m3-shading")))
        if (sel->GetValue() != std::to_string(v.shading))
            sel->SetValue(std::to_string(v.shading));
}

void ModelDialog::SetInfo(const std::string& text)
{
    if (Rml::Element* el = doc_->GetElementById("m3-info"); el && el->GetInnerRML() != Escape(text))
        el->SetInnerRML(Escape(text));
}

void ModelDialog::Update(ModelRenderer& renderer)
{
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("m3-file")))
        if (!list->GetValue().empty())
            chosen_ = list->GetValue();
    if (chosen_ != loaded_) {
        loaded_ = chosen_;
        std::string error;
        model_ = chosen_.empty() ? nullptr : doc::LoadModel3D(chosen_, error);
        if (!model_) {
            SetInfo(chosen_.empty() ? "No model chosen." : error);
        } else {
            std::string info = std::format("{} triangles", model_->Triangles());
            if (!model_->missing.empty()) {
                info += " - not found:";
                for (const std::string& f : model_->missing)
                    info += " " + f;
            }
            SetInfo(info);
        }
        previewKey_.clear();
    }
    if (!dragging_)
        view_ = ReadView();
    // Proof: the model on the image as it is set (with Auto proof, again whenever that changes; not while dragging).
    if (model_ && target_ && !dragging_) {
        const std::string proof = std::format("{} {}", static_cast<const void*>(model_.get()), doc::ModelViewKey(ImageView()));
        if (proofWanted_ || (autoProof_ && proof != proofKey_)) {
            proofWanted_ = false;
            std::vector<doc::Rgba> drawn;
            std::string error;
            if (RenderImage(renderer, drawn, error)) {
                if (original_.empty())
                    original_ = target_->Current().px;
                doc::PaintModelLayer(*target_, original_, drawn);
                proofKey_ = proof;
            } else {
                SetInfo(error);
            }
        }
    }
    if (!model_ || previewW_ <= 0 || previewH_ <= 0)
        return;
    const std::string key = std::format("{} {}x{} {}{}", static_cast<const void*>(model_.get()), previewW_, previewH_, doc::ModelViewKey(view_),
        dragging_ ? " draft" : "");
    if (key == previewKey_)
        return;
    previewKey_ = key;
    std::string error;
    if (renderer.Render(model_, view_, previewW_, previewH_, dragging_, previewPx_, error))
        previewNew_ = true, pxW_ = previewW_, pxH_ = previewH_;
    else
        SetInfo(error);
}

void ModelDialog::DrawPreview(NVGcontext* vg, const Rect& r)
{
    vg_ = vg;
    previewW_ = std::max(1, int(r.w)), previewH_ = std::max(1, int(r.h));
    // A light checkerboard where the model is transparent.
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg);
    nvgRect(vg, r.x, r.y, r.w, r.h);
    nvgFillColor(vg, nvgRGB(255, 255, 255));
    nvgFill(vg);
    nvgBeginPath(vg);
    for (float y = r.y; y < r.Bottom(); y += 8)
        for (float x = r.x + (int((y - r.y) / 8) % 2) * 8; x < r.Right(); x += 16)
            nvgRect(vg, x, y, 8, 8);
    nvgFillColor(vg, nvgRGB(224, 224, 224));
    nvgFill(vg);
    if (previewNew_ && !previewPx_.empty()) {
        const int w = pxW_, h = pxH_;
        if (w > 0 && h > 0 && int(previewPx_.size()) == w * h) {
            if (image_ >= 0 && (imageW_ != w || imageH_ != h))
                nvgDeleteImage(vg, image_), image_ = -1;
            if (image_ < 0)
                image_ = nvgCreateImageRGBA(vg, w, h, 0, reinterpret_cast<const unsigned char*>(previewPx_.data())), imageW_ = w, imageH_ = h;
            else
                nvgUpdateImage(vg, image_, reinterpret_cast<const unsigned char*>(previewPx_.data()));
        }
        previewNew_ = false;
    }
    if (image_ >= 0 && model_) {
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, float(imageW_), float(imageH_));
        nvgFillPaint(vg, nvgImagePattern(vg, r.x, r.y, float(imageW_), float(imageH_), 0, image_, 1));
        nvgFill(vg);
    }
    nvgRestore(vg);
}

bool ModelDialog::OnMouseDown(Rml::Element* target, float x, float y, bool right)
{
    if (!target || target->GetId() != "m3-preview")
        return false;
    dragging_ = true;
    dragRight_ = right;
    dragX_ = x, dragY_ = y;
    dragStart_ = ReadView();
    return true;
}

void ModelDialog::OnMouseMove(float x, float y)
{
    if (!dragging_)
        return;
    const float dx = x - dragX_, dy = y - dragY_;
    doc::ModelView v = dragStart_;
    if (dragRight_) {
        v.lightAngle = Wrap180(dragStart_.lightAngle + int(std::lround(dx * 0.5f)));
        v.lightHeight = std::clamp(dragStart_.lightHeight - int(std::lround(dy * 0.5f)), -90, 90);
    } else {
        v.yaw = Wrap180(dragStart_.yaw + int(std::lround(dx * 0.5f)));
        v.pitch = std::clamp(dragStart_.pitch + int(std::lround(dy * 0.5f)), -90, 90);
    }
    view_ = v;
    ShowView(v);
}

void ModelDialog::OnMouseUp()
{
    dragging_ = false; // drawn properly again
}

} // namespace pictur::ui
