// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/AdjustDialogs.hpp"

#include "doc/Plaid.hpp"
#include "doc/QrCode.hpp"
#include "doc/Artistic.hpp"
#include "doc/Reflection.hpp"
#include "doc/PhotoFix.hpp"
#include "doc/ImageFile.hpp"

#include "app/SettingsDb.hpp"

#include "gfx/GpuEffects.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/Painters.hpp"
#include "gfx/Scheme.hpp"
#include "ui/SwatchPalette.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include <nanovgx.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <numbers>
#include <random>
#include <sstream>

namespace pictur::ui {

namespace {

NVGcolor Rgb(unsigned c)
{
    return nvgRGB((c >> 16) & 255, (c >> 8) & 255, c & 255);
}

void Fill(NVGcontext* vg, float x, float y, float w, float h, unsigned c)
{
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, Rgb(c));
    nvgFill(vg);
}

float FloatAttr(Rml::Element* el, const char* name, float fallback)
{
    return el->GetAttribute<float>(name, fallback);
}

// Hue in degrees to RGB at full saturation and half lightness.
NVGcolor HueColor(float hue)
{
    hue = std::fmod(std::fmod(hue, 360.f) + 360.f, 360.f) / 60.f;
    const float x = 1 - std::abs(std::fmod(hue, 2.f) - 1);
    float r = 0, g = 0, b = 0;
    switch (int(hue)) {
    case 0: r = 1, g = x; break;
    case 1: r = x, g = 1; break;
    case 2: g = 1, b = x; break;
    case 3: g = x, b = 1; break;
    case 4: r = x, b = 1; break;
    default: r = 1, b = x; break;
    }
    return nvgRGBf(r, g, b);
}

// Trackbar geometry: the thumb's travel runs between 'margin' from each end.
constexpr float kThumbMargin = 6;

bool Vertical(Rml::Element* el)
{
    return Attr(el, "orient") == "v";
}

// Position (0..1 along the travel) of the trackbar's value; vertical "invert" bars have the maximum on top.
float TrackFraction(Rml::Element* el)
{
    const float min = FloatAttr(el, "min", 0), max = FloatAttr(el, "max", 100), v = FloatAttr(el, "value", 0);
    const float t = max > min ? (v - min) / (max - min) : 0;
    return Attr(el, "invert") == "1" ? 1 - t : t;
}

// Classic trackbar thumb pointing at the ticks: face, white top-left edge, grey and black bottom-right.
void DrawThumb(NVGcontext* vg, float cx, float cy, bool vertical, bool pointBefore)
{
    // Built pointing up (horizontal bar, ticks above), then turned.
    nvgSave(vg);
    nvgTranslate(vg, std::round(cx) + 0.5f, std::round(cy) + 0.5f);
    if (vertical)
        nvgRotate(vg, pointBefore ? -std::numbers::pi_v<float> / 2 : std::numbers::pi_v<float> / 2);
    else if (!pointBefore)
        nvgRotate(vg, std::numbers::pi_v<float>);
    const float w = 5, top = -8, shoulder = -4, bottom = 8;
    nvgBeginPath(vg);
    nvgMoveTo(vg, 0, top);
    nvgLineTo(vg, w, shoulder);
    nvgLineTo(vg, w, bottom);
    nvgLineTo(vg, -w, bottom);
    nvgLineTo(vg, -w, shoulder);
    nvgClosePath(vg);
    nvgFillColor(vg, Rgb(NvgRenderer::kFace));
    nvgFill(vg);
    auto line = [&](float x0, float y0, float x1, float y1, unsigned c) {
        nvgBeginPath(vg);
        nvgMoveTo(vg, x0, y0);
        nvgLineTo(vg, x1, y1);
        nvgStrokeColor(vg, Rgb(c));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    };
    line(-w, bottom, -w, shoulder, NvgRenderer::kHighlight);
    line(-w, shoulder, 0, top, NvgRenderer::kHighlight);
    line(0, top, w, shoulder, NvgRenderer::kDarkShadow);
    line(w, shoulder, w, bottom, NvgRenderer::kDarkShadow);
    line(w, bottom, -w, bottom, NvgRenderer::kDarkShadow);
    line(w - 1, shoulder + 1, w - 1, bottom - 1, NvgRenderer::kShadow);
    line(w - 1, bottom - 1, -w + 1, bottom - 1, NvgRenderer::kShadow);
    nvgRestore(vg);
}

// A sunken channel line along the bar.
void DrawChannel(NVGcontext* vg, float x0, float y0, float x1, float y1)
{
    Fill(vg, x0, y0, x1 - x0, 1, NvgRenderer::kShadow);
    Fill(vg, x0, y0, 1, y1 - y0, NvgRenderer::kShadow);
    Fill(vg, x0 + 1, y0 + 1, x1 - x0 - 2, 1, NvgRenderer::kDarkShadow);
    Fill(vg, x0, y1 - 1, x1 - x0, 1, NvgRenderer::kHighlight);
    Fill(vg, x1 - 1, y0, 1, y1 - y0, NvgRenderer::kHighlight);
}

// Levels marker: a small diamond, filled black, grey or white.
void DrawDiamond(NVGcontext* vg, float cx, float cy, unsigned fill)
{
    cx = std::round(cx) + 0.5f;
    cy = std::round(cy) + 0.5f;
    nvgBeginPath(vg);
    nvgMoveTo(vg, cx, cy - 5);
    nvgLineTo(vg, cx + 5, cy);
    nvgLineTo(vg, cx, cy + 5);
    nvgLineTo(vg, cx - 5, cy);
    nvgClosePath(vg);
    nvgFillColor(vg, Rgb(fill));
    nvgFill(vg);
    nvgStrokeColor(vg, Rgb(0x000000));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

std::vector<float> Numbers(const std::string& s)
{
    std::vector<float> out;
    std::istringstream in(s);
    for (float v; in >> v;) {
        out.push_back(v);
        if (in.peek() == ',')
            in.ignore();
    }
    return out;
}

} // namespace

std::string AdjustDialogs::DialogFor(const std::string& cmd)
{
    static const std::map<std::string, std::string> dialogs{{"adj.brightness", "dlg-adj-brightness"}, {"adj.mixer", "dlg-adj-mixer"},
        {"adj.balance", "dlg-adj-balance"}, {"adj.curves", "dlg-adj-curves"}, {"adj.gamma", "dlg-adj-gamma"}, {"adj.hms", "dlg-adj-hms"},
        {"adj.hsl", "dlg-adj-hsl"}, {"adj.huemap", "dlg-adj-huemap"}, {"adj.levels", "dlg-adj-levels"}, {"adj.rgb", "dlg-adj-rgb"},
        {"adj.threshold", "dlg-adj-threshold"}, {"col.colorize", "dlg-adj-colorize"},
        {"col.posterize", "dlg-adj-posterize"}, {"col.solarize", "dlg-adj-solarize"},
        {"fx.blur.gaussian", "dlg-fx-gaussian"}, {"fx.blur.motion", "dlg-fx-motion"}, {"fx.blur.average", "dlg-fx-average"}, {"fx.noise.add", "dlg-fx-addnoise"}, {"fx.geo.cylh", "dlg-fx-cylh"}, {"fx.geo.cylv", "dlg-fx-cylv"}, {"fx.geo.persph", "dlg-fx-persph"},
        {"fx.geo.perspv", "dlg-fx-perspv"}, {"fx.geo.pinch", "dlg-fx-pinch"}, {"fx.geo.punch", "dlg-fx-punch"}, {"fx.geo.curlyqs", "dlg-fx-curlyqs"},
        {"fx.geo.pixelate", "dlg-fx-pixelate"}, {"fx.geo.ripple", "dlg-fx-ripple"}, {"fx.geo.skew", "dlg-fx-skew"}, {"fx.geo.halo", "dlg-fx-halo"}, {"fx.geo.twirl", "dlg-fx-twirl"}, {"fx.geo.warp", "dlg-fx-warp"}, {"fx.geo.wave", "dlg-fx-wave"}, {"fx.geo.wind", "dlg-fx-wind"}, {"fx.geo.pagecurl", "dlg-fx-pagecurl"}, {"fx.noise.edgesmooth", "dlg-fx-edgesmooth"}, {"fx.noise.median", "dlg-fx-median"}, {"fx.noise.saltpepper", "dlg-fx-saltpepper"}, {"fx.noise.texturesmooth", "dlg-fx-texturesmooth"}, {"fx.noise.colornoise", "dlg-fx-colornoise"}, {"fx.noise.filmgrain", "dlg-fx-filmgrain"}, {"fx.sharpen.unsharp", "dlg-fx-unsharp"}, {"fx.sharpen.smart", "dlg-fx-smart"}, {"fx.sharpen.deblur", "dlg-fx-deblur"}, {"fx.3d.shadow", "dlg-fx-shadow"},
        {"fx.art.aged", "dlg-fx-aged"}, {"fx.art.sepia", "dlg-fx-sepia"}, {"fx.art.blackpencil", "dlg-fx-blackpencil"}, {"fx.art.charcoal", "dlg-fx-charcoal"},
        {"fx.art.chalk", "dlg-fx-chalk"}, {"fx.art.pencil", "dlg-fx-cpencil"}, {"fx.art.neon", "dlg-fx-neon"}, {"fx.art.glowing", "dlg-fx-glowing"},
        {"fx.art.chrome", "dlg-fx-chrome"}, {"fx.art.colorededges", "dlg-fx-colorededges"}, {"fx.art.plainpencil", "dlg-fx-pencil"}, {"fx.art.foil", "dlg-fx-foil"},
        {"fx.art.contours", "dlg-fx-contours"}, {"fx.art.enamel", "dlg-fx-enamel"}, {"fx.art.topography", "dlg-fx-topography"}, {"fx.art.brush", "dlg-fx-brush"},
        {"fx.photo.balance", "dlg-fx-autobalance"}, {"fx.photo.contrast", "dlg-fx-autocontrast"}, {"fx.photo.saturation", "dlg-fx-autosat"},
        {"fx.photo.deinterlace", "dlg-fx-deinterlace"}, {"fx.photo.jpeg", "dlg-fx-jpeg"}, {"fx.photo.moire", "dlg-fx-moire"}, {"fx.photo.scratches", "dlg-fx-scratches"},
        {"fx.photo.clarify", "dlg-fx-clarify"}, {"fx.photo.fade", "dlg-fx-fade"},
        {"fx.tex.blinds", "dlg-fx-blinds"}, {"fx.tex.leather", "dlg-fx-leather"}, {"fx.tex.fur", "dlg-fx-fur"}, {"fx.tex.mosaica", "dlg-fx-mosaica"},
        {"fx.tex.mosaicg", "dlg-fx-mosaicg"}, {"fx.tex.stone", "dlg-fx-stone"}, {"fx.tex.rough", "dlg-fx-rough"}, {"fx.tex.sand", "dlg-fx-sand"},
        {"fx.tex.sculpture", "dlg-fx-sculpture"}, {"fx.tex.plastic", "dlg-fx-plastic"}, {"fx.tex.straw", "dlg-fx-straw"}, {"fx.tex.texture", "dlg-fx-texture"},
        {"fx.tex.tiles", "dlg-fx-tiles"}, {"fx.tex.weave", "dlg-fx-weave"},
        {"fx.refl.feedback", "dlg-fx-feedback"}, {"fx.refl.kaleido", "dlg-fx-kaleido"}, {"fx.refl.pattern", "dlg-fx-reflpattern"}, {"fx.refl.mirror", "dlg-fx-rotmirror"},
        {"fx.illum.sunburst", "dlg-fx-sunburst"}, {"fx.illum.gglow", "dlg-fx-gglow"}, {"fx.illum.smoke", "dlg-fx-smoke"}, {"fx.illum.clouds", "dlg-fx-clouds"}, {"fx.illum.landscape", "dlg-fx-landscape"}, {"fx.tex.wood", "dlg-fx-wood"}, {"fx.illum.lights", "dlg-fx-lights"},
        {"fx.user", "dlg-fx-user"}, {"fx.3d.extrude", "dlg-fx-extrude"}, {"fx.3d.bevadv", "dlg-fx-bevadv"}, {"fx.3d.glass", "dlg-fx-glass"}, {"fx.3d.pshadow", "dlg-fx-pshadow"}, {"fx.3d.buttonize", "dlg-fx-buttonize"}, {"fx.3d.chisel", "dlg-fx-chisel"}, {"fx.3d.cutout", "dlg-fx-cutout"}, {"fx.3d.inner", "dlg-fx-bevel"}, {"fx.3d.outer", "dlg-fx-bevel"}, {"fx.tex.pattern", "dlg-fx-pattern"}, {"fx.tex.plaid", "dlg-fx-plaid"}, {"fx.qr", "dlg-fx-qr"}, {"col.dither", "dlg-adj-dither"}};
    const auto it = dialogs.find(cmd);
    return it == dialogs.end() ? std::string() : it->second;
}

void AdjustDialogs::Prepare(const std::string& dialog, doc::Document& d)
{
    // The current layer alone (what the change is made to), its middle at 1:1, as PSP's previews open.
    const std::vector<doc::Rgba>& px = d.Current().px;
    layer_ = px;
    imageW_ = d.Width();
    imageH_ = d.Height();
    viewX_ = float(imageW_) / 2;
    viewY_ = float(imageH_) / 2;
    viewZoom_ = 1;
    whole_ = false;
    panning_ = false;
    TakeView();
    area_ = d.EditArea();
    previewSelection_.clear();
    if (dialog == "dlg-adj-dither")
        LoadPalettes("dt-palette");
    if (dialog == "dlg-fx-user") {
        // The code as it was left (it is the user's work); the first time, the Template.
        if (UserShaderCode().empty()) {
            LoadUserShaderList("Template");
        } else {
            const std::string shown = userShaderShown_;
            LoadUserShaderList("");
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("us-preset")))
                list->SetValue(shown);
            userShaderShown_ = shown;
        }
    }
    if (dialog == "dlg-fx-bevel") {
        // Opens on the settings last used.
        const std::string last = Db().Get(BevelLastKey(), "");
        LoadBevelPresets(last.empty() ? "" : "@last");
        if (!last.empty()) {
            doc::BevelSettings s;
            std::istringstream in(last);
            for (std::string pair; std::getline(in, pair, ';');)
                if (const size_t eq = pair.find('='); eq != std::string::npos) {
                    const std::string k = pair.substr(0, eq);
                    const int v = std::atoi(pair.c_str() + eq + 1);
                    if (k == "shape") s.shape = v;
                    else if (k == "width") s.width = v;
                    else if (k == "smoothness") s.smoothness = v;
                    else if (k == "depth") s.depth = v;
                    else if (k == "ambience") s.ambience = v;
                    else if (k == "shininess") s.shininess = v;
                    else if (k == "light") s.light = doc::Rgba::FromRgb(unsigned(std::strtoul(pair.c_str() + eq + 1, nullptr, 16)));
                    else if (k == "angle") s.angle = v;
                    else if (k == "intensity") s.intensity = v;
                    else if (k == "elevation") s.elevation = v;
                }
            ShowBevel(s);
        }
        if (Rml::Element* shapes = doc_->GetElementById("ib-shapes"))
            shapes->SetClass("shown", false);
    }
    if (dialog == "dlg-fx-buttonize" || dialog == "dlg-fx-chisel" || dialog == "dlg-fx-cutout" || dialog == "dlg-fx-bevel" || dialog == "dlg-fx-extrude" ||
        dialog == "dlg-fx-bevadv" || dialog == "dlg-fx-gglow" || dialog == "dlg-fx-glass" || dialog == "dlg-fx-pshadow" || dialog == "dlg-fx-smoke" || dialog == "dlg-fx-clouds" || dialog == "dlg-fx-landscape" || dialog == "dlg-fx-wood" || dialog == "dlg-fx-sunburst" ||
        dialog == "dlg-fx-lights" || dialog == "dlg-fx-feedback" || dialog == "dlg-fx-kaleido" || dialog == "dlg-fx-reflpattern" || dialog == "dlg-fx-rotmirror" ||
        dialog == "dlg-fx-autobalance" || dialog == "dlg-fx-autocontrast" || dialog == "dlg-fx-autosat" || dialog == "dlg-fx-fade" || dialog == "dlg-fx-user") {
        whole_ = true;
        // The whole area (Chisel: the whole image, its ring reaching outside the selection), scaled to fit the
        // preview (each preview pixel the average of the pixels it covers).
        if (dialog == "dlg-fx-chisel" || dialog == "dlg-fx-cutout" || dialog == "dlg-fx-bevel" || dialog == "dlg-fx-extrude" || dialog == "dlg-fx-bevadv" ||
            dialog == "dlg-fx-gglow" || dialog == "dlg-fx-glass" || dialog == "dlg-fx-pshadow" || dialog == "dlg-fx-smoke")
            area_ = d.Bounds();
        // Perspective Shadow's previews are big: its box is dragged on the left one.
        const float fitW = dialog == "dlg-fx-pshadow" ? 336.f : 126.f, fitH = dialog == "dlg-fx-pshadow" ? 252.f : 128.f;
        const float scale = std::min(1.f, std::min(fitW / float(area_.W()), fitH / float(area_.H())));
        previewW_ = std::max(1, int(std::lround(float(area_.W()) * scale)));
        previewH_ = std::max(1, int(std::lround(float(area_.H()) * scale)));
        preview_.assign(size_t(previewW_) * previewH_, doc::Rgba{});
        for (int py = 0; py < previewH_; ++py)
            for (int pxl = 0; pxl < previewW_; ++pxl) {
                const int sx0 = area_.x0 + pxl * area_.W() / previewW_, sx1 = std::max(sx0 + 1, area_.x0 + (pxl + 1) * area_.W() / previewW_);
                const int sy0 = area_.y0 + py * area_.H() / previewH_, sy1 = std::max(sy0 + 1, area_.y0 + (py + 1) * area_.H() / previewH_);
                unsigned sum[4] = {};
                for (int y = sy0; y < sy1; ++y)
                    for (int x = sx0; x < sx1; ++x) {
                        const doc::Rgba c = px[size_t(y) * d.Width() + x];
                        sum[0] += c.r, sum[1] += c.g, sum[2] += c.b, sum[3] += c.a;
                    }
                const unsigned n = unsigned((sx1 - sx0) * (sy1 - sy0));
                preview_[size_t(py) * previewW_ + pxl] = {uint8_t(sum[0] / n), uint8_t(sum[1] / n), uint8_t(sum[2] / n), uint8_t(sum[3] / n)};
            }
        if ((dialog == "dlg-fx-chisel" || dialog == "dlg-fx-cutout" || dialog == "dlg-fx-bevel" || dialog == "dlg-fx-extrude" || dialog == "dlg-fx-bevadv" ||
                dialog == "dlg-fx-gglow" || dialog == "dlg-fx-glass" || dialog == "dlg-fx-pshadow" || dialog == "dlg-fx-smoke") &&
            d.HasSelection()) {
            previewSelection_.assign(size_t(previewW_) * previewH_, 0);
            for (int py = 0; py < previewH_; ++py)
                for (int pxl = 0; pxl < previewW_; ++pxl)
                    previewSelection_[size_t(py) * previewW_ + pxl] =
                        d.SelectionAt(pxl * d.Width() / previewW_ + d.Width() / previewW_ / 2, py * d.Height() / previewH_ + d.Height() / previewH_ / 2)
                            ? 255
                            : 0;
        }
        // The bands reach at most half way across.
        if (Rml::Element* t = doc_->GetElementById("bz-h-t"))
            t->SetAttribute("max", std::to_string(std::max(1, area_.H() / 2)));
        if (Rml::Element* t = doc_->GetElementById("bz-w-t"))
            t->SetAttribute("max", std::to_string(std::max(1, area_.W() / 2)));
    }
    if (dialog == "dlg-fx-gglow" && !glowGradientsLoaded_) {
        glowGradientsLoaded_ = true;
        if (!gradientDirs_.empty())
            glowGradients_ = doc::LoadGradients(gradientDirs_);
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gl-gradient")))
            for (size_t i = 0; i < glowGradients_.size(); ++i)
                list->Add(glowGradients_[i].name, std::to_string(i));
    }
    if (dialog == "dlg-fx-smoke") {
        // Presets are sized to the shape: chosen again when its size changed.
        const doc::IRect box = doc::ShapeBox(doc::EffectShape(d, d.Current().px), d.Width(), d.Height());
        if (const int scale = std::max(16, box.W()); scale != smokeScale_) {
            smokeScale_ = scale;
            if (smokePreset_ != "custom")
                ApplySmokePreset(std::atoi(smokePreset_.c_str()));
        }
    }
    if (dialog == "dlg-fx-pshadow") {
        // The box starts where the preset puts it for this shape (kept while the shape stays the same).
        const doc::IRect box = doc::ShapeBox(doc::EffectShape(d, d.Current().px), d.Width(), d.Height());
        if (!(box == psBox_)) {
            psBox_ = box;
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ps-preset")))
                list->SetValue(psPreset_ == "custom" ? "0" : psPreset_);
            psPreset_ = "custom"; // so Update applies it
        }
    }
    if (dialog == "dlg-fx-glass" && !glassMapsLoaded_) {
        // The reflections folder's images after Pictur's own maps.
        glassMapsLoaded_ = true;
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gs-map")))
            for (const auto& f : ImageFiles(reflectionDirs_))
                list->Add(Escape(f.stem().string()), f.string());
    }
    if (dialog == "dlg-fx-gglow") {
        // A stop is always selected, so its boxes have something to edit.
        if (glowSelected_ < 0 || glowSelected_ >= int(glowStops_.size()))
            glowSelected_ = 0;
        ShowGlowStop();
    }
    previewDirty_ = true;
    target_ = &d;
    original_.clear();
    mixerShown_ = -1;
    balanceShown_ = -1;
    levelsShown_ = -1;
    curvesShown_ = -1;
    hslShown_ = -1;
    values_.clear();
    lastTrack_.clear();
    lastText_.clear();
    // Remember each field's starting value for Reset.
    if (Rml::Element* root = doc_->GetElementById(dialog)) {
        Rml::ElementList list;
        root->GetElementsByClassName(list, "numedit");
        for (Rml::Element* el : list)
            if (!el->HasAttribute("default"))
                el->SetAttribute("default", Attr(el, "value", "0"));
        root->GetElementsByClassName(list, "trackbar");
        for (Rml::Element* el : list)
            if (!el->HasAttribute("default"))
                el->SetAttribute("default", Attr(el, "value", "0"));
    }
    if (Rml::Element* eye = doc_->GetElementById(dialog) ? doc_->GetElementById(dialog)->QuerySelector(".adj-eye") : nullptr)
        eye->SetClass("on", autoProof_);
    if (dialog == "dlg-fx-sculpture")
        LoadImageList("sc-image", patternDirs_);
    if (dialog == "dlg-fx-texture")
        LoadImageList("tx-image", textureDirs_);
    if (dialog == "dlg-fx-clouds")
        LoadImageList("cg-image", cloudDirs_);
    if (dialog == "dlg-fx-sunburst" || dialog == "dlg-fx-lights") {
        // Opens on the settings last used; the preset list stays as it was.
        if (dialog == "dlg-fx-lights") {
            static bool first = true;
            if (first) {
                first = false;
                ApplyIllumPreset(dialog, "default");
            }
            ShowLight();
        }
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(dialog == "dlg-fx-lights" ? "li-preset" : "sb-preset")))
            illumPreset_ = list->GetValue();
        illumPresetValues_.clear();
    }
    if (dialog == "dlg-fx-pagecurl") {
        // The whole image in the previews (the curl is placed on it), as PSP's does; the point inside the image.
        static const float kZooms[] = {1 / 8.f, 1 / 6.f, 1 / 5.f, 1 / 4.f, 1 / 3.f, 1 / 2.f, 1};
        for (float z : kZooms)
            if (160.f / z >= float(std::max(imageW_, imageH_)))
                viewZoom_ = z;
        TakeView();
        if (Rml::Element* x = doc_->GetElementById("pc-x"))
            x->SetAttribute("max", std::to_string(imageW_));
        if (Rml::Element* y = doc_->GetElementById("pc-y"))
            y->SetAttribute("max", std::to_string(imageH_));
        SetBoxColor("pc-back", curlBack_);
        SetBoxColor("pc-color", curlColor_);
        SetCurlCorner(curlCorner_);
    }
    // The previews say their zoom; those with a view can be dragged.
    if (Rml::Element* root = doc_->GetElementById(dialog)) {
        Rml::ElementList list;
        root->GetElementsByClassName(list, "adj-zoom");
        for (Rml::Element* label : list)
            label->SetInnerRML(viewZoom_ >= 1 ? "Zoom 1:1" : std::format("Zoom 1:{}", int(std::lround(1 / viewZoom_))));
        list.clear();
        root->GetElementsByClassName(list, "adj-preview");
        for (Rml::Element* preview : list)
            preview->SetClass("pannable", !whole_);
    }
    Update(dialog);
}

void AdjustDialogs::SetCurlCorner(int corner)
{
    curlCorner_ = std::clamp(corner, 0, 3);
    // The point a quarter of the way in from that corner, across and down.
    const bool right = curlCorner_ == 1 || curlCorner_ == 2, bottom = curlCorner_ >= 2;
    if (Rml::Element* x = doc_->GetElementById("pc-x"))
        ToolOptions::SetNumEditValue(x, right ? imageW_ - imageW_ / 4 : imageW_ / 4);
    if (Rml::Element* y = doc_->GetElementById("pc-y"))
        ToolOptions::SetNumEditValue(y, bottom ? imageH_ - imageH_ / 4 : imageH_ / 4);
    Rml::ElementList buttons;
    doc_->GetElementsByClassName(buttons, "pc-corner");
    for (Rml::Element* b : buttons)
        b->SetClass("on", Attr(b, "cmd") == "adj.corner" + std::to_string(curlCorner_));
}

void AdjustDialogs::TakeView()
{
    // The previews are about 160 pixels across.
    constexpr float kBox = 160;
    const int w = std::clamp(int(std::ceil(kBox / viewZoom_)), 1, std::max(1, imageW_));
    const int h = std::clamp(int(std::ceil(kBox / viewZoom_)), 1, std::max(1, imageH_));
    // The centre kept where the view stays inside the layer.
    viewX_ = std::clamp(viewX_, float(w) / 2, float(imageW_) - float(w) / 2);
    viewY_ = std::clamp(viewY_, float(h) / 2, float(imageH_) - float(h) / 2);
    const int x0 = std::clamp(int(std::lround(viewX_ - float(w) / 2)), 0, imageW_ - w);
    const int y0 = std::clamp(int(std::lround(viewY_ - float(h) / 2)), 0, imageH_ - h);
    previewW_ = w;
    previewH_ = h;
    preview_.resize(size_t(w) * h);
    if (layer_.size() == size_t(imageW_) * imageH_)
        for (int y = 0; y < h; ++y)
            std::copy_n(&layer_[size_t(y0 + y) * imageW_ + x0], w, &preview_[size_t(y) * w]);
    previewDirty_ = true;
    viewChanged_ = true;
}

bool AdjustDialogs::ZoomView(int steps)
{
    if (whole_ || preview_.empty() || steps == 0)
        return false;
    // PSP's zoom steps, out to 1:8 and in to 8:1.
    static const float kZooms[] = {1 / 8.f, 1 / 6.f, 1 / 5.f, 1 / 4.f, 1 / 3.f, 1 / 2.f, 1, 2, 3, 4, 5, 6, 8};
    constexpr int kCount = int(std::size(kZooms));
    int at = 0;
    for (int i = 0; i < kCount; ++i)
        if (std::abs(kZooms[i] - viewZoom_) < std::abs(kZooms[at] - viewZoom_))
            at = i;
    viewZoom_ = kZooms[std::clamp(at + steps, 0, kCount - 1)];
    TakeView();
    const std::string label = viewZoom_ >= 1 ? std::format("Zoom {}:1", int(std::lround(viewZoom_)))
                                             : std::format("Zoom 1:{}", int(std::lround(1 / viewZoom_)));
    Rml::ElementList list;
    doc_->GetElementsByClassName(list, "adj-zoom");
    for (Rml::Element* l : list)
        l->SetInnerRML(label);
    return true;
}

// ---- adjustments ------------------------------------------------------------------

bool AdjustDialogs::Op(const std::string& dialog, doc::PixelOp& op) const
{
    auto num = [&](const char* id) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? ToolOptions::NumEditValue(el) : 0;
    };
    if (dialog == "dlg-adj-brightness") {
        const doc::Lut lut = doc::BrightnessContrastLut(num("bc-bright"), num("bc-contrast"));
        op = doc::LutOp(lut, lut, lut);
        return true;
    }
    if (dialog == "dlg-adj-mixer") {
        op = doc::ChannelMixerOp(mixer_, mixerMono_, mono_);
        return true;
    }
    if (dialog == "dlg-adj-balance") {
        op = doc::ColorBalanceOp(balance_, Checked("cb-lum"));
        return true;
    }
    auto text = [&](const char* id, double fallback) {
        auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = box ? box->GetValue() : std::string();
        return v.empty() ? fallback : std::atof(v.c_str());
    };
    auto track = [&](const std::string& id) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::atoi(Attr(el, "value", "0").c_str()) : 0;
    };
    if (dialog == "dlg-adj-gamma") {
        op = doc::LutOp(doc::GammaLut(text("gm-r-v", 1)), doc::GammaLut(text("gm-g-v", 1)), doc::GammaLut(text("gm-b-v", 1)));
        return true;
    }
    if (dialog == "dlg-adj-hms") {
        op = doc::HighlightMidtoneShadowOp(num("hm-shadow"), num("hm-mid"), num("hm-high"), Checked("hm-dynamic"));
        return true;
    }
    if (dialog == "dlg-adj-rgb") {
        op = doc::LutOp(doc::PercentLut(num("rgb-r")), doc::PercentLut(num("rgb-g")), doc::PercentLut(num("rgb-b")));
        return true;
    }
    if (dialog == "dlg-adj-threshold") {
        op = doc::ThresholdOp(num("th-value"));
        return true;
    }
    if (dialog == "dlg-adj-posterize" || dialog == "dlg-adj-solarize") {
        const doc::Lut lut = dialog == "dlg-adj-posterize" ? doc::PosterizeLut(num("po-levels")) : doc::SolarizeLut(num("so-threshold"));
        op = doc::LutOp(lut, lut, lut);
        return true;
    }
    if (dialog == "dlg-adj-colorize") {
        op = doc::ColorizeOp(num("cz-hue"), num("cz-sat"));
        return true;
    }
    if (dialog == "dlg-adj-levels" || dialog == "dlg-adj-curves") {
        // Each channel's own table, then the RGB one.
        const bool levels = dialog == "dlg-adj-levels";
        auto lut = [&](size_t i) { return levels ? doc::LevelsLut(levels_[i]) : doc::CurveLut(curves_[i]); };
        const doc::Lut master = lut(0);
        op = doc::LutOp(doc::Compose(lut(1), master), doc::Compose(lut(2), master), doc::Compose(lut(3), master));
        return true;
    }
    if (dialog == "dlg-adj-hsl") {
        op = doc::HueSaturationLightnessOp(hsl_, Checked("hs-colorize"));
        return true;
    }
    if (dialog == "dlg-adj-huemap") {
        std::array<int, 10> targets;
        for (size_t i = 0; i < 10; ++i)
            targets[i] = track("hm-" + std::to_string(i));
        op = doc::HueMapOp(targets, num("hm-sat"), num("hm-light"));
        return true;
    }
    return false;
}

void AdjustDialogs::ShowLight()
{
    const doc::LightSource& l = lights_[size_t(std::clamp(lightShown_, 0, 4))];
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    set("li-int", l.intensity);
    set("li-x", l.x);
    set("li-y", l.y);
    set("li-scale", l.scale);
    set("li-cone", l.cone);
    set("li-smooth", l.smoothness);
    set("li-asym", l.asymmetry);
    if (auto* dir = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("li-dir")))
        dir->SetValue(std::to_string(l.direction));
    if (Rml::Element* on = doc_->GetElementById("li-on")) {
        if (l.on)
            on->SetAttribute("checked", "");
        else
            on->RemoveAttribute("checked");
    }
    SetBoxColor("li-color", l.color.Rgb());
    Rml::ElementList tabs;
    doc_->GetElementsByClassName(tabs, "li-tab");
    for (Rml::Element* t : tabs)
        t->SetClass("on", Attr(t, "cmd") == "adj.light" + std::to_string(lightShown_));
}

void AdjustDialogs::StoreLight()
{
    doc::LightSource& l = lights_[size_t(std::clamp(lightShown_, 0, 4))];
    auto get = [&](const char* id, int lo, int hi, int& v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            v = std::clamp(ToolOptions::NumEditValue(el), lo, hi);
    };
    get("li-int", 0, 100, l.intensity);
    get("li-x", -100, 100, l.x);
    get("li-y", -100, 100, l.y);
    get("li-scale", 1, 100, l.scale);
    get("li-cone", 1, 89, l.cone);
    get("li-smooth", 0, 100, l.smoothness);
    get("li-asym", 0, 1000, l.asymmetry);
    if (auto* dir = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("li-dir")); dir && !dir->GetValue().empty())
        l.direction = ((std::atoi(dir->GetValue().c_str()) % 360) + 360) % 360;
    l.on = doc_->GetElementById("li-on") && doc_->GetElementById("li-on")->HasAttribute("checked");
    l.color = doc::Rgba::FromRgb(BoxColor("li-color"));
}

void AdjustDialogs::ApplyIllumPreset(const std::string& dialog, const std::string& name)
{
    if (name == "custom")
        return;
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    if (dialog == "dlg-fx-sunburst") {
        // Where the light is; the rest as Default.
        static const std::map<std::string, std::pair<int, int>> places{{"default", {27, 17}}, {"center", {50, 50}}, {"topcenter", {50, 12}},
            {"upperleft", {15, 15}}, {"upperright", {85, 15}}, {"bottomleft", {15, 85}}, {"bottomright", {85, 85}}};
        const auto it = places.find(name);
        if (it == places.end())
            return;
        set("sb-x", it->second.first);
        set("sb-y", it->second.second);
        set("sb-spot", 80);
        set("sb-density", 25);
        set("sb-raybright", 50);
        set("sb-circle", 100);
        SetBoxColor("sb-color", 0xFFFFFF);
    } else {
        int darkness = 85;
        doc::LightSet set5;
        doc::LightSource& first = set5[0];
        first.on = true;
        // A soft light from an edge or corner, aimed at the middle.
        static const std::map<std::string, std::array<int, 3>> soft{{"soft-top", {0, -100, 180}}, {"soft-bottom", {0, 100, 0}},
            {"soft-left", {-100, 0, 90}}, {"soft-right", {100, 0, 270}}, {"soft-upperleft", {-100, -100, 135}}, {"soft-upperright", {100, -100, 225}},
            {"soft-lowerleft", {-100, 100, 45}}, {"soft-lowerright", {100, 100, 315}}};
        if (const auto it = soft.find(name); it != soft.end()) {
            darkness = 60;
            first = {true, {255, 255, 255, 255}, 45, it->second[2], it->second[0], it->second[1], 20, 70, 80, 500};
        } else if (name == "redfill") {
            darkness = 50;
            first = {true, {255, 70, 50, 255}, 50, 180, 0, -100, 30, 85, 100, 500};
        } else if (name == "softblue") {
            darkness = 60;
            first = {true, {100, 150, 255, 255}, 50, 180, 0, -100, 25, 80, 90, 500};
        } else if (name == "rgb") {
            darkness = 70;
            set5[0] = {true, {255, 40, 40, 255}, 60, 90, -90, 0, 15, 35, 60, 500};
            set5[1] = {true, {40, 255, 40, 255}, 60, 180, 0, -100, 15, 35, 60, 500};
            set5[2] = {true, {60, 60, 255, 255}, 60, 270, 90, 0, 15, 35, 60, 500};
        } else if (name != "default") {
            return;
        }
        lights_ = set5;
        lightShown_ = 0;
        set("li-dark", darkness);
        ShowLight();
    }
}

std::vector<std::filesystem::path> AdjustDialogs::ImageFiles(const std::vector<std::string>& dirs)
{
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const std::string& dir : dirs)
        for (const auto& it : std::filesystem::directory_iterator(dir, ec)) {
            std::string ext = it.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (it.is_regular_file(ec) && doc::IsImageFileExtension(ext) &&
                std::none_of(files.begin(), files.end(), [&](const auto& f) { return f.filename() == it.path().filename(); }))
                files.push_back(it.path());
        }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.filename().string() < b.filename().string(); });
    return files;
}

void AdjustDialogs::LoadImageList(const char* selectId, const std::vector<std::string>& dirs)
{
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(selectId));
    if (!list || list->GetNumOptions() > 0)
        return;
    const std::vector<std::filesystem::path> files = ImageFiles(dirs);
    for (const auto& f : files)
        list->Add(Escape(f.stem().string()), f.string());
    if (!files.empty())
        list->SetSelection(0);
}

std::shared_ptr<const doc::PatternImage> AdjustDialogs::Image(const std::string& path) const
{
    if (path.empty())
        return nullptr;
    auto& slot = images_[path];
    if (!slot) {
        auto image = std::make_shared<doc::PatternImage>();
        doc::LoadImageFile(path, *image);
        slot = image;
    }
    return slot;
}

doc::ReliefLight AdjustDialogs::Relief(const std::string& pre) const
{
    auto value = [&](const std::string& id, int lo, int hi, int fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atoi(v.c_str()), lo, hi);
    };
    doc::ReliefLight r;
    r.smoothness = value(pre + "-smooth", 0, 100, 0);
    r.depth = value(pre + "-depth", 1, 100, 20);
    r.ambience = value(pre + "-amb", -100, 100, 0);
    r.shininess = value(pre + "-shine", 0, 100, 0);
    r.light = doc::Rgba::FromRgb(BoxColor(pre + "-color"));
    r.angle = value(pre + "-angle", -100000, 100000, 315);
    r.intensity = value(pre + "-int", 0, 100, 50);
    r.elevation = value(pre + "-elev", 1, 90, 30);
    return r;
}

doc::ExtrudeSettings AdjustDialogs::ExtrudeSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    auto box = [&](const char* id, int fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : ((std::atoi(v.c_str()) % 360) + 360) % 360;
    };
    doc::ExtrudeSettings s;
    s.direction = box("ex-dir", 45);
    s.depth = num("ex-depth", 0, 1000, 40);
    s.taper = num("ex-taper", 0, 100, 10);
    s.smoothness = num("ex-smooth", 0, 100, 50);
    for (int i = 0; i < 3; ++i)
        if (Rml::Element* r = doc_->GetElementById(std::format("ex-sides-{}", i)); r && r->HasAttribute("checked"))
            s.sides = i;
    s.color = doc::Rgba::FromRgb(BoxColor("ex-color"));
    s.light = box("ex-light", 315);
    s.shine = num("ex-shine", 0, 100, 50);
    s.shineColor = doc::Rgba::FromRgb(BoxColor("ex-shine-color"));
    s.shading = num("ex-shading", 0, 100, 50);
    s.depthFade = num("ex-fade", 0, 100, 30);
    return s;
}

void AdjustDialogs::ApplyExtrudePreset(const std::string& name)
{
    struct Preset {
        const char* name;
        int direction, depth, taper, smoothness, sides;
        unsigned color;
        int light, shine, shading, fade;
    };
    // Pictur's own looks.
    static const Preset presets[] = {
        {"classic", 45, 40, 10, 50, 0, 0xB03030, 315, 50, 50, 30},
        {"long", 135, 300, 0, 30, 1, 0x282832, 315, 0, 0, 0},     // the flat-design long shadow
        {"deep", 30, 120, 40, 50, 0, 0xB03030, 315, 50, 50, 50},
        {"vanish", 0, 200, 100, 50, 2, 0xFFD23C, 315, 40, 50, 30}, // the sides run to a point
        {"thin", 135, 8, 0, 50, 1, 0x202020, 315, 30, 40, 0},
        {"candy", 45, 60, 20, 60, 1, 0xC81E28, 315, 90, 50, 30},
        {"retro", 135, 50, 0, 40, 2, 0xFF3CB4, 315, 60, 30, 20},
    };
    for (const Preset& p : presets) {
        if (name != p.name)
            continue;
        auto set = [&](const char* id, int v) {
            if (Rml::Element* el = doc_->GetElementById(id))
                ToolOptions::SetNumEditValue(el, v);
        };
        auto text = [&](const char* id, int v) {
            if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id)))
                b->SetValue(std::to_string(v));
        };
        text("ex-dir", p.direction);
        set("ex-depth", p.depth);
        set("ex-taper", p.taper);
        set("ex-smooth", p.smoothness);
        for (int i = 0; i < 3; ++i)
            if (Rml::Element* r = doc_->GetElementById(std::format("ex-sides-{}", i))) {
                if (i == p.sides)
                    r->SetAttribute("checked", "");
                else
                    r->RemoveAttribute("checked");
            }
        SetBoxColor("ex-color", p.color);
        SetBoxColor("ex-shine-color", 0xFFFFFF);
        text("ex-light", p.light);
        set("ex-shine", p.shine);
        set("ex-shading", p.shading);
        set("ex-fade", p.fade);
    }
}

doc::BevelAdvancedSettings AdjustDialogs::BevelAdvancedSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    doc::BevelAdvancedSettings s;
    s.width = num("ba-width", 1, 200, 20);
    s.height = num("ba-height", 0, 100, 50);
    s.smoothness = num("ba-smooth", 0, 100, 20);
    s.roundCorners = num("ba-round", 0, 100, 0);
    s.outside = checked("ba-place-1");
    s.darkenDeep = num("ba-deep", 0, 100, 30);
    s.shadeInterior = checked("ba-interior");
    if (auto* surface = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ba-surface")))
        s.surface = std::clamp(std::atoi(surface->GetValue().c_str()), 0, 3);
    s.bumpDepth = num("ba-bumpdepth", 0, 100, 50);
    s.bumpSize = num("ba-bumpsize", 0, 100, 30);
    s.seed = bevadvSeed_;
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ba-dir")); b && !b->GetValue().empty())
        s.direction = ((std::atoi(b->GetValue().c_str()) % 360) + 360) % 360;
    s.inclination = num("ba-incl", 1, 90, 45);
    s.highlight = num("ba-hi", 0, 100, 60);
    s.highlightSize = num("ba-hisize", 0, 100, 40);
    s.highlightColor = doc::Rgba::FromRgb(BoxColor("ba-hicolor"));
    s.shadowColor = doc::Rgba::FromRgb(BoxColor("ba-shcolor"));
    s.profile = bevadvProfile_;
    return s;
}

doc::WoodSettings AdjustDialogs::WoodSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    auto text = [&](const char* id) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        return b ? std::string(b->GetValue()) : std::string();
    };
    doc::WoodSettings s;
    s.ringThickness = float(num("wd-rings", 1, 400, 14));
    s.cutOffset = num("wd-cut", 0, 100, 60);
    s.variation = num("wd-var", 0, 100, 30);
    s.roughness = num("wd-rough", 0, 100, 15);
    s.contrast = num("wd-contrast", 0, 100, 25);
    s.pulp = doc::Rgba::FromRgb(BoxColor("wd-pulp"));
    s.bark = doc::Rgba::FromRgb(BoxColor("wd-bark"));
    s.knots = num("wd-knots", 0, 10, 0);
    s.knotSize = float(num("wd-knotsize", 2, 400, 14));
    s.grainSize = num("wd-gsize", 0, 100, 40);
    s.grainAspect = num("wd-gaspect", 1, 20, 6);
    s.grainDensity = num("wd-gdensity", 0, 100, 35);
    s.grainOpacity = num("wd-gopacity", 0, 100, 50);
    if (const std::string d = text("wd-dir"); !d.empty())
        s.orientation = ((std::atoi(d.c_str()) % 360) + 360) % 360;
    s.panels = checked("wd-panels");
    s.boardLength = float(num("wd-blength", 8, 4000, 240));
    s.boardWidth = float(num("wd-bwidth", 4, 1000, 48));
    s.darkenSeams = num("wd-seams", 0, 100, 40);
    s.boardVariation = num("wd-bvar", 0, 100, 40);
    s.tile = checked("wd-tile");
    if (auto* style = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("wd-style")))
        s.style = std::clamp(std::atoi(style->GetValue().c_str()), 0, 1);
    if (const std::string sd = text("wd-seed"); !sd.empty())
        s.seed = unsigned(std::strtoul(sd.c_str(), nullptr, 10));
    return s;
}

void AdjustDialogs::ApplyWoodPreset(int index)
{
    const doc::WoodSettings w = doc::WoodPreset(index);
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    set("wd-rings", int(std::lround(w.ringThickness)));
    set("wd-cut", w.cutOffset);
    set("wd-var", w.variation);
    set("wd-rough", w.roughness);
    set("wd-contrast", w.contrast);
    SetBoxColor("wd-pulp", w.pulp.Rgb());
    SetBoxColor("wd-bark", w.bark.Rgb());
    set("wd-knots", w.knots);
    set("wd-knotsize", int(std::lround(w.knotSize)));
    set("wd-gsize", w.grainSize);
    set("wd-gaspect", w.grainAspect);
    set("wd-gdensity", w.grainDensity);
    set("wd-gopacity", w.grainOpacity);
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("wd-dir")))
        b->SetValue(std::to_string(w.orientation));
    if (Rml::Element* el = doc_->GetElementById("wd-panels"))
        w.panels ? el->SetAttribute("checked", "") : el->RemoveAttribute("checked");
    set("wd-blength", int(std::lround(w.boardLength)));
    set("wd-bwidth", int(std::lround(w.boardWidth)));
    set("wd-seams", w.darkenSeams);
    set("wd-bvar", w.boardVariation);
    if (auto* style = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("wd-style")))
        style->SetValue(std::to_string(w.style));
}

doc::LandscapeSettings AdjustDialogs::LandscapeSettings() const
{
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    doc::LandscapeSettings s;
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ls-seed")); b && !b->GetValue().empty())
        s.seed = unsigned(std::strtoul(b->GetValue().c_str(), nullptr, 10));
    s.stars = checked("ls-stars");
    s.suns = checked("ls-suns");
    s.meteors = checked("ls-meteors");
    s.mountains = checked("ls-mountains");
    return s;
}

doc::CloudSettings AdjustDialogs::CloudSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    doc::CloudSettings s;
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("cg-image")))
        s.image = Image(list->GetValue());
    s.clouds = num("cg-clouds", 0, 100, 5);
    s.puffsMin = num("cg-pmin", 1, 100, 5);
    s.puffsMax = num("cg-pmax", 1, 100, 15);
    s.spread = num("cg-spread", 0, 200, 20);
    s.opacity = num("cg-opacity", 0, 100, 100);
    s.size = num("cg-size", 1, 1000, 100);
    s.scaleMin = num("cg-smin", 1, 500, 25);
    s.scaleMax = num("cg-smax", 1, 500, 125);
    s.depth = num("cg-depth", 0, 1000, 100);
    s.perspective = num("cg-persp", 50, 5000, 400);
    s.puffOpacity = num("cg-popacity", 0, 100, 80);
    s.seed = cloudSeed_;
    return s;
}

doc::SmokeSettings AdjustDialogs::SmokeSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    auto angle = [&](const char* id, int fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        return b && !b->GetValue().empty() ? ((std::atoi(b->GetValue().c_str()) % 360) + 360) % 360 : fallback;
    };
    doc::SmokeSettings s;
    s.type = checked("sk-type-1") ? 1 : 0;
    s.direction = angle("sk-dir", 0);
    s.length = num("sk-length", 4, 2000, 110);
    s.puffSize = num("sk-puff", 2, 500, 9);
    s.expansion = num("sk-expand", 0, 100, 25);
    s.waver = num("sk-waver", 0, 100, 70);
    s.roughness = num("sk-rough", 0, 100, 45);
    s.opacity = num("sk-opacity", 0, 100, 75);
    s.layered = checked("sk-layered");
    s.fromBottom = checked("sk-bottom");
    s.keepShape = checked("sk-keep");
    s.seed = smokeSeed_;
    s.color = doc::Rgba::FromRgb(BoxColor("sk-color"));
    s.soot = num("sk-soot", 0, 100, 15);
    s.lightDirection = angle("sk-ldir", 315);
    s.lightStrength = num("sk-lstr", 0, 100, 50);
    s.lightColor = doc::Rgba::FromRgb(BoxColor("sk-lcolor"));
    return s;
}

void AdjustDialogs::ApplySmokePreset(int index)
{
    const doc::SmokeSettings p = doc::SmokePreset(index, smokeScale_);
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    auto check = [&](const char* id, bool on) {
        if (Rml::Element* el = doc_->GetElementById(id))
            on ? el->SetAttribute("checked", "") : el->RemoveAttribute("checked");
    };
    auto text = [&](const char* id, int v) {
        if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id)))
            b->SetValue(std::to_string(v));
    };
    check("sk-type-0", p.type == 0);
    check("sk-type-1", p.type == 1);
    text("sk-dir", p.direction);
    set("sk-length", p.length);
    set("sk-puff", p.puffSize);
    set("sk-expand", p.expansion);
    set("sk-waver", p.waver);
    set("sk-rough", p.roughness);
    set("sk-opacity", p.opacity);
    check("sk-layered", p.layered);
    check("sk-bottom", p.fromBottom);
    check("sk-keep", p.keepShape);
    SetBoxColor("sk-color", p.color.Rgb());
    set("sk-soot", p.soot);
    text("sk-ldir", p.lightDirection);
    set("sk-lstr", p.lightStrength);
    SetBoxColor("sk-lcolor", p.lightColor.Rgb());
}

doc::PerspectiveShadowSettings AdjustDialogs::ShadowBoxSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    doc::PerspectiveShadowSettings s;
    s.mode = checked("ps-mode-0") ? 0 : 1;
    s.quad = psQuad_;
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ps-dir")); b && !b->GetValue().empty())
        s.direction = ((std::atoi(b->GetValue().c_str()) % 360) + 360) % 360;
    s.distance = num("ps-dist", 0, 500, 0);
    s.opacity = num("ps-opacity", 0, 100, 60);
    s.blur = num("ps-blur", 0, 100, 3);
    s.perspectiveBlur = num("ps-pblur", 0, 100, 12);
    s.fadeOut = num("ps-fade", 0, 100, 60);
    s.color = doc::Rgba::FromRgb(BoxColor("ps-color"));
    s.reflect = checked("ps-reflect");
    s.keepShape = checked("ps-keep");
    return s;
}

void AdjustDialogs::ApplyShadowPreset(int index)
{
    const doc::PerspectiveShadowSettings p = doc::ShadowPreset(index, psBox_);
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    auto check = [&](const char* id, bool on) {
        if (Rml::Element* el = doc_->GetElementById(id))
            on ? el->SetAttribute("checked", "") : el->RemoveAttribute("checked");
    };
    check("ps-mode-0", p.mode == 0);
    check("ps-mode-1", p.mode == 1);
    psMode_ = p.mode;
    psQuad_ = p.quad;
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ps-dir")))
        b->SetValue(std::to_string(p.direction));
    set("ps-dist", p.distance);
    set("ps-opacity", p.opacity);
    set("ps-blur", p.blur);
    set("ps-pblur", p.perspectiveBlur);
    set("ps-fade", p.fadeOut);
    SetBoxColor("ps-color", p.color.Rgb());
    check("ps-reflect", p.reflect);
    check("ps-keep", p.keepShape);
}

doc::PointF AdjustDialogs::ShadowToScreen(doc::PointF p) const
{
    Rml::Element* el = doc_->GetElementById("ps-editor");
    if (!el || imageW_ <= 0 || imageH_ <= 0)
        return {};
    const Rml::Vector2f at = Pos(el), sz = Size(el);
    const float x = std::round(at.x + (sz.x - float(previewW_)) / 2), y = std::round(at.y + (sz.y - float(previewH_)) / 2);
    return {x + p.x * float(previewW_) / float(imageW_), y + p.y * float(previewH_) / float(imageH_)};
}

doc::Quad AdjustDialogs::ShownShadowQuad() const
{
    const doc::PerspectiveShadowSettings s = ShadowBoxSettings();
    const float rad = float(s.direction) * std::numbers::pi_v<float> / 180;
    doc::Quad q = psQuad_;
    for (doc::PointF& p : q)
        p.x += std::sin(rad) * float(s.distance), p.y -= std::cos(rad) * float(s.distance);
    return q;
}

doc::PointF AdjustDialogs::ShadowFromScreen(float sx, float sy) const
{
    Rml::Element* el = doc_->GetElementById("ps-editor");
    if (!el || previewW_ <= 0 || previewH_ <= 0)
        return {};
    const Rml::Vector2f at = Pos(el), sz = Size(el);
    const float x = std::round(at.x + (sz.x - float(previewW_)) / 2), y = std::round(at.y + (sz.y - float(previewH_)) / 2);
    return {(sx - x) * float(imageW_) / float(previewW_), (sy - y) * float(imageH_) / float(previewH_)};
}

// The shadow's box dragged: a drop shadow's stays a rectangle (corners and sides resize it); a perspective one's
// corners go anywhere and its sides move whole. Inside, the box moves.
void AdjustDialogs::DragShadowBox(float x, float y)
{
    if (psHandle_ < 0)
        return;
    const doc::PointF now = ShadowFromScreen(x, y), from = ShadowFromScreen(psStartX_, psStartY_);
    const float dx = now.x - from.x, dy = now.y - from.y;
    doc::Quad q = psStartQuad_;
    const bool drop = psMode_ == 0;
    auto moveX = [&](std::initializer_list<int> ids) { for (int i : ids) q[size_t(i)].x += dx; };
    auto moveY = [&](std::initializer_list<int> ids) { for (int i : ids) q[size_t(i)].y += dy; };
    switch (psHandle_) {
    case 0: drop ? (moveX({0, 3}), moveY({0, 1})) : (moveX({0}), moveY({0})); break;
    case 1: drop ? (moveX({1, 2}), moveY({0, 1})) : (moveX({1}), moveY({1})); break;
    case 2: drop ? (moveX({1, 2}), moveY({2, 3})) : (moveX({2}), moveY({2})); break;
    case 3: drop ? (moveX({0, 3}), moveY({2, 3})) : (moveX({3}), moveY({3})); break;
    case 4: drop ? moveY({0, 1}) : (moveX({0, 1}), moveY({0, 1})); break;
    case 5: drop ? moveX({1, 2}) : (moveX({1, 2}), moveY({1, 2})); break;
    case 6: drop ? moveY({2, 3}) : (moveX({2, 3}), moveY({2, 3})); break;
    case 7: drop ? moveX({0, 3}) : (moveX({0, 3}), moveY({0, 3})); break;
    default: moveX({0, 1, 2, 3}), moveY({0, 1, 2, 3}); break;
    }
    psQuad_ = q;
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ps-preset"))) {
        list->SetValue("custom");
        psPreset_ = "custom";
    }
}

doc::GlassSettings AdjustDialogs::GlassSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    auto select = [&](const char* id) {
        auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id));
        return list ? std::string(list->GetValue()) : std::string();
    };
    doc::GlassSettings s;
    s.width = num("gs-width", 1, 200, 20);
    s.smoothness = num("gs-smooth", 0, 100, 30);
    s.roundCorners = num("gs-round", 0, 100, 0);
    s.outside = checked("gs-place-1");
    s.profile = std::clamp(std::atoi(select("gs-profile").c_str()), 0, doc::kBevelProfiles - 1);
    s.color = doc::Rgba::FromRgb(BoxColor("gs-color"));
    s.opacity = num("gs-opacity", 0, 100, 20);
    s.tinting = num("gs-tint", 0, 100, 50);
    s.refraction = num("gs-refract", 0, 100, 60);
    s.innerShadow = num("gs-inner", 0, 100, 60);
    s.caustic = num("gs-caustic", 0, 100, 40);
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gs-dir")); b && !b->GetValue().empty())
        s.direction = ((std::atoi(b->GetValue().c_str()) % 360) + 360) % 360;
    s.inclination = num("gs-incl", 1, 90, 50);
    s.highlight = num("gs-hi", 0, 100, 75);
    s.highlightSize = num("gs-hisize", 0, 100, 60);
    s.highlightColor = doc::Rgba::FromRgb(BoxColor("gs-hicolor"));
    s.shadowOpacity = num("gs-shop", 0, 100, 60);
    s.shadowOffset = num("gs-shoff", 0, 200, 8);
    s.shadowGlow = num("gs-shglow", 0, 100, 20);
    // The map: one of Pictur's (a number; -1 none) or an image file.
    const std::string map = select("gs-map");
    if (!map.empty() && (std::isdigit(static_cast<unsigned char>(map[0])) || map[0] == '-')) {
        if (const int m = std::atoi(map.c_str()); m >= 0)
            s.reflection = doc::GlassMap(m);
    } else if (!map.empty()) {
        s.reflection = Image(map);
    }
    s.reflectionBlur = num("gs-mapblur", 0, 100, 10);
    s.reflectionStrength = num("gs-mapstr", 0, 100, 30);
    return s;
}

void AdjustDialogs::ApplyGlassPreset(int index)
{
    int map = -1;
    const doc::GlassSettings g = doc::GlassPreset(index, &map);
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    auto choose = [&](const char* id, const std::string& value) {
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id)))
            list->SetValue(value);
    };
    set("gs-width", g.width);
    set("gs-smooth", g.smoothness);
    set("gs-round", g.roundCorners);
    for (int i = 0; i < 2; ++i)
        if (Rml::Element* r = doc_->GetElementById(std::format("gs-place-{}", i)))
            i == int(g.outside) ? r->SetAttribute("checked", "") : r->RemoveAttribute("checked");
    choose("gs-profile", std::to_string(g.profile));
    SetBoxColor("gs-color", g.color.Rgb());
    set("gs-opacity", g.opacity);
    set("gs-tint", g.tinting);
    set("gs-refract", g.refraction);
    set("gs-inner", g.innerShadow);
    set("gs-caustic", g.caustic);
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gs-dir")))
        b->SetValue(std::to_string(g.direction));
    set("gs-incl", g.inclination);
    set("gs-hi", g.highlight);
    set("gs-hisize", g.highlightSize);
    SetBoxColor("gs-hicolor", g.highlightColor.Rgb());
    set("gs-shop", g.shadowOpacity);
    set("gs-shoff", g.shadowOffset);
    set("gs-shglow", g.shadowGlow);
    choose("gs-map", std::to_string(map));
    set("gs-mapblur", g.reflectionBlur);
    set("gs-mapstr", g.reflectionStrength);
}

doc::GradientGlowSettings AdjustDialogs::GlowSettings() const
{
    auto num = [&](const char* id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::clamp(ToolOptions::NumEditValue(el), lo, hi) : fallback;
    };
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    doc::GradientGlowSettings s;
    s.type = checked("gl-type-1") ? 1 : checked("gl-type-2") ? 2 : 0;
    s.keepInside = checked("gl-keep");
    s.radius = num("gl-radius", 1, 300, 20);
    s.softenCorners = num("gl-soften", 0, 100, 30);
    s.opacity = num("gl-opacity", 0, 100, 100);
    if (auto* blend = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gl-blend")))
        s.blend = std::clamp(std::atoi(blend->GetValue().c_str()), 0, 2);
    s.distortion = num("gl-distort", 0, 100, 0);
    s.lumpSize = num("gl-lump", 0, 100, 40);
    s.seed = glowSeed_;
    s.stops = glowStops_;
    return s;
}

void AdjustDialogs::ShowGlowStop()
{
    if (glowSelected_ < 0 || glowSelected_ >= int(glowStops_.size()))
        return;
    const doc::Rgba c = glowStops_[size_t(glowSelected_)].color;
    SetBoxColor("gl-stopcolor", c.Rgb());
    if (Rml::Element* el = doc_->GetElementById("gl-stopop"))
        ToolOptions::SetNumEditValue(el, int(std::lround(c.a * 100.0 / 255)));
}

// The gradient bar: the stop under the mouse moved (kept between its neighbours); dragged well away, it is deleted
// on release (while more than two are left).
void AdjustDialogs::DragGlowStop(float x, float y)
{
    Rml::Element* editor = doc_->GetElementById("gl-editor");
    if (!editor || glowSelected_ < 0 || glowSelected_ >= int(glowStops_.size()))
        return;
    const Rml::Vector2f p = Pos(editor), sz = Size(editor);
    constexpr float kPad = 6;
    const float u = (x - p.x - kPad) / std::max(1.f, sz.x - 2 * kPad);
    glowOut_ = glowStops_.size() > 2 && (y < p.y - 30 || y > p.y + sz.y + 30);
    const size_t i = size_t(glowSelected_);
    const float lo = i > 0 ? glowStops_[i - 1].position + 0.002f : 0.f, hi = i + 1 < glowStops_.size() ? glowStops_[i + 1].position - 0.002f : 1.f;
    glowStops_[i].position = std::clamp(u, lo, std::max(lo, hi));
}

void AdjustDialogs::ApplyGlowPreset(int index)
{
    const doc::GradientGlowSettings g = doc::GlowPreset(index);
    auto set = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    auto check = [&](const char* id, bool on) {
        if (Rml::Element* el = doc_->GetElementById(id))
            on ? el->SetAttribute("checked", "") : el->RemoveAttribute("checked");
    };
    for (int i = 0; i < 3; ++i)
        check(std::format("gl-type-{}", i).c_str(), i == g.type);
    check("gl-keep", g.keepInside);
    set("gl-radius", g.radius);
    set("gl-soften", g.softenCorners);
    set("gl-opacity", g.opacity);
    if (auto* blend = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gl-blend")))
        blend->SetValue(std::to_string(g.blend));
    set("gl-distort", g.distortion);
    set("gl-lump", g.lumpSize);
    glowStops_ = g.stops;
    glowSelected_ = 0;
    ShowGlowStop();
}

void AdjustDialogs::ShowBevadvSelection()
{
    if (Rml::Element* sharp = doc_->GetElementById("ba-sharp")) {
        const bool on = bevadvSelected_ >= 0 && bevadvSelected_ < int(bevadvProfile_.size()) && bevadvProfile_[size_t(bevadvSelected_)].sharp;
        if (on)
            sharp->SetAttribute("checked", "");
        else
            sharp->RemoveAttribute("checked");
    }
}

// The profile editor: a point under the mouse moved (its x kept between its neighbours'; the ends stay at the ends).
void AdjustDialogs::DragProfile(float x, float y)
{
    Rml::Element* editor = doc_->GetElementById("ba-editor");
    if (!editor || bevadvSelected_ < 0 || bevadvSelected_ >= int(bevadvProfile_.size()))
        return;
    const Rml::Vector2f p = Pos(editor), sz = Size(editor);
    constexpr float kPad = 6;
    const float u = (x - p.x - kPad) / std::max(1.f, sz.x - 2 * kPad), v = 1 - (y - p.y - kPad) / std::max(1.f, sz.y - 2 * kPad);
    // Dragged well out of the box: deleted on release (not the ends).
    const bool end = bevadvSelected_ == 0 || bevadvSelected_ == int(bevadvProfile_.size()) - 1;
    bevadvOut_ = !end && (u < -0.15f || u > 1.15f || v < -0.2f || v > 1.2f);
    doc::ProfilePoint& pt = bevadvProfile_[size_t(bevadvSelected_)];
    pt.y = std::clamp(v, 0.f, 1.f);
    if (!end) {
        const float lo = bevadvProfile_[size_t(bevadvSelected_) - 1].x + 0.01f, hi = bevadvProfile_[size_t(bevadvSelected_) + 1].x - 0.01f;
        pt.x = std::clamp(u, lo, std::max(lo, hi));
    }
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ba-profile"))) {
        list->SetValue("custom");
        bevadvProfileShown_ = "custom";
    }
}

const std::map<std::string, unsigned>& AdjustDialogs::ArtColorDefaults()
{
    static const std::map<std::string, unsigned> defaults{{"cr-color", 0xFFFFFF}, {"ce-color", 0x000000}, {"pe-color", 0x0000FF}, {"cf-color", 0xFFFFFF},
        {"ct-color", 0x000000}, {"en-color", 0xFFFFFF}, {"tp-color", 0xFFFFFF}, {"bs-color", 0x505050}, {"sb-color", 0xFFFFFF}, {"li-color", 0xC8C8C8},
        {"bl-color", 0x000000}, {"fl-color", 0xD2D2D2}, {"ps-color", 0xFFFFFF}, {"sd-color", 0xFFFFFF}, {"pl-color", 0xFFFFFF}, {"rl-leather", 0x000000},
        {"rl-light", 0xFFFFFF}, {"sw-color", 0x555555}, {"sc-color", 0xFFFFFF}, {"tx-color", 0xFFFFFF}, {"ti-color", 0xFFFFFF}, {"we-color", 0x000000},
        {"we-gapcolor", 0x000000}, {"ex-color", 0xB03030}, {"ex-shine-color", 0xFFFFFF}, {"ba-hicolor", 0xFFFFFF}, {"ba-shcolor", 0x000000}, {"gl-stopcolor", 0xFFF0A0}, {"gs-color", 0x5EE6F0}, {"gs-hicolor", 0xFFFFFF}, {"ps-color", 0x000000}, {"sk-color", 0xD8D8DC}, {"sk-lcolor", 0xFFFFFF}, {"wd-pulp", 0xF0CD96},
        {"wd-bark", 0xCD874B}, {"pd-c1", 0x000000}, {"pd-c2", 0xD3D3D3}, {"pd-c3", 0x5F9EA0}, {"pd-c4", 0x000080},
        {"pd-c5", 0x008080}, {"pd-c6", 0x6495ED}, {"qr-dark", 0x000000}, {"qr-light", 0xFFFFFF}};
    return defaults;
}

bool AdjustDialogs::ArtEffect(const std::string& dialog, doc::AreaFn& fn) const
{
    // Trackbar boxes and number boxes alike, clamped.
    auto value = [&](const std::string& id, int lo, int hi, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        if (el && el->IsClassSet("numedit"))
            return std::clamp(ToolOptions::NumEditValue(el), lo, hi);
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(el);
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atoi(v.c_str()), lo, hi);
    };
    auto color = [&](const std::string& id) { return doc::Rgba::FromRgb(BoxColor(id)); };
    if (dialog == "dlg-fx-aged" || dialog == "dlg-fx-sepia") {
        const bool aged = dialog == "dlg-fx-aged";
        const int amount = value(aged ? "ag-amount" : "se-amount", 0, 100, 100);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { aged ? doc::AgedNewspaper(px, w, h, amount) : doc::SepiaToning(px, w, h, amount); };
        return true;
    }
    using Sketch = void (*)(std::vector<doc::Rgba>&, int, int, int, int);
    static const std::map<std::string, std::pair<std::string, Sketch>> sketches{{"dlg-fx-blackpencil", {"bp", doc::BlackPencil}},
        {"dlg-fx-charcoal", {"cc", doc::Charcoal}}, {"dlg-fx-chalk", {"ck", doc::ColoredChalk}}, {"dlg-fx-cpencil", {"cp", doc::ColoredPencil}},
        {"dlg-fx-neon", {"ng", doc::NeonGlow}}};
    if (const auto it = sketches.find(dialog); it != sketches.end()) {
        const auto& [pre, effect] = it->second;
        const int detail = value(pre + "-detail", 0, 100, 100), opacity = value(pre + "-opacity", 0, 100, 100);
        const Sketch f = effect;
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { f(px, w, h, detail, opacity); };
        return true;
    }
    if (dialog == "dlg-fx-glowing") {
        const int intensity = value("ge-detail", 0, 10, 10), sharpness = value("ge-opacity", 0, 100, 100);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::GlowingEdges(px, w, h, intensity, sharpness); };
        return true;
    }
    if (dialog == "dlg-fx-chrome") {
        const int flaws = value("cr-flaws", 0, 10, 4), brightness = value("cr-bright", 0, 100, 50);
        const bool original = doc_->GetElementById("cr-orig") && doc_->GetElementById("cr-orig")->HasAttribute("checked");
        const doc::Rgba c = color("cr-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Chrome(px, w, h, flaws, brightness, original, c); };
        return true;
    }
    if (dialog == "dlg-fx-colorededges" || dialog == "dlg-fx-pencil") {
        const bool edges = dialog == "dlg-fx-colorededges";
        const std::string pre = edges ? "ce" : "pe";
        const int lum = value(pre + "-lum", 0, 255, 128), blur = value(pre + "-blur", 0, 100, 7), intensity = value(pre + "-int", 0, 100, 50);
        const doc::Rgba c = color(edges ? "ce-color" : "pe-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) {
            edges ? doc::ColoredEdges(px, w, h, lum, blur, intensity, c) : doc::Pencil(px, w, h, lum, blur, intensity, c);
        };
        return true;
    }
    if (dialog == "dlg-fx-foil") {
        const int blur = value("cf-blur", 0, 100, 20), detail = value("cf-detail", 0, 100, 32), angle = value("cf-angle", -100000, 100000, 44);
        const doc::Rgba c = color("cf-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::ColoredFoil(px, w, h, blur, detail, c, angle); };
        return true;
    }
    if (dialog == "dlg-fx-contours") {
        const int lum = value("ct-lum", 0, 255, 120), blur = value("ct-blur", 0, 100, 35), detail = value("ct-detail", 1, 100, 15),
                  intensity = value("ct-int", 0, 100, 100);
        const doc::Rgba c = color("ct-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Contours(px, w, h, lum, blur, detail, intensity, c); };
        return true;
    }
    if (dialog == "dlg-fx-enamel") {
        const int blur = value("en-blur", 0, 100, 20), detail = value("en-detail", 0, 100, 16), density = value("en-density", 1, 100, 16),
                  angle = value("en-angle", -100000, 100000, 45);
        const doc::Rgba c = color("en-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Enamel(px, w, h, blur, detail, density, angle, c); };
        return true;
    }
    if (dialog == "dlg-fx-topography") {
        const int width = value("tp-width", 1, 100, 20), density = value("tp-density", 1, 100, 8), angle = value("tp-angle", -100000, 100000, 45);
        const doc::Rgba c = color("tp-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Topography(px, w, h, width, density, angle, c); };
        return true;
    }
    auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
    // The radio button of a group (ids name-0, name-1 ...) that is on.
    auto radio = [&](const std::string& name, int count, int fallback) {
        for (int i = 0; i < count; ++i)
            if (checked((name + "-" + std::to_string(i)).c_str()))
                return i;
        return fallback;
    };
    if (dialog == "dlg-fx-autobalance") {
        const int strength = value("ab-strength", 0, 100, 30), temperature = value("ab-temp", 2500, 9300, 6500);
        const bool cast = checked("ab-cast");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::AutoColorBalance(px, w, h, strength, cast, temperature); };
        return true;
    }
    if (dialog == "dlg-fx-autocontrast") {
        const int bias = radio("ac-bias", 3, 1), look = radio("ac-look", 3, 1);
        const bool mild = radio("ac-strength", 2, 0) == 1;
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::AutoContrast(px, w, h, bias, mild, look); };
        return true;
    }
    if (dialog == "dlg-fx-autosat") {
        const int bias = radio("as-bias", 3, 1), strength = radio("as-strength", 3, 1);
        const bool skin = checked("as-skin");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::AutoSaturation(px, w, h, bias, strength, skin); };
        return true;
    }
    if (dialog == "dlg-fx-deinterlace") {
        const bool odd = radio("di-lines", 2, 0) == 0;
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Deinterlace(px, w, h, odd); };
        return true;
    }
    if (dialog == "dlg-fx-jpeg") {
        const int strength = radio("jp-strength", 4, 1), crisp = value("jp-crisp", 0, 100, 50);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::JpegArtifactRemoval(px, w, h, strength, crisp); };
        return true;
    }
    if (dialog == "dlg-fx-moire") {
        const int fine = value("mo-fine", 0, 20, 1), bands = value("mo-bands", 0, 20, 0);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::MoireRemoval(px, w, h, fine, bands); };
        return true;
    }
    if (dialog == "dlg-fx-scratches") {
        const int lower = value("sr-lower", 0, 100, 0), upper = value("sr-upper", 0, 100, 50), strength = radio("sr-strength", 3, 1);
        const bool dark = checked("sr-dark"), light = checked("sr-light");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::ScratchRemoval(px, w, h, lower, upper, strength, dark, light); };
        return true;
    }
    if (dialog == "dlg-fx-clarify") {
        const int strength = value("cl-strength", 1, 5, 2);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Clarify(px, w, h, strength); };
        return true;
    }
    if (dialog == "dlg-fx-fade") {
        const int amount = value("fc-amount", 0, 100, 45);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::FadeCorrection(px, w, h, amount); };
        return true;
    }
    if (dialog == "dlg-fx-blinds") {
        const int slat = value("bl-width", 2, 200, 10), opacity = value("bl-opacity", 0, 100, 100);
        const bool horizontal = checked("bl-horiz"), lightFirst = checked("bl-light");
        const doc::Rgba c = color("bl-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Blinds(px, w, h, slat, opacity, c, horizontal, lightFirst); };
        return true;
    }
    if (dialog == "dlg-fx-leather") {
        const int angle = value("fl-angle", -100000, 100000, 30), blur = value("fl-blur", 0, 100, 40), furrows = value("fl-furrows", 0, 100, 40),
                  length = value("fl-length", 1, 20, 4), transparency = value("fl-trans", 0, 255, 250);
        const doc::Rgba c = color("fl-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::FineLeather(px, w, h, c, angle, blur, furrows, length, transparency); };
        return true;
    }
    if (dialog == "dlg-fx-fur") {
        const int blur = value("fu-blur", 0, 100, 100), density = value("fu-density", 1, 100, 90), length = value("fu-length", 1, 100, 100),
                  transparency = value("fu-trans", 0, 255, 255);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Fur(px, w, h, blur, density, length, transparency); };
        return true;
    }
    if (dialog == "dlg-fx-mosaica" || dialog == "dlg-fx-mosaicg") {
        // Columns and rows across the area the dialog was opened on: tiles keep their size in a zoomed preview.
        const bool antique = dialog == "dlg-fx-mosaica";
        const std::string pre = antique ? "ma" : "mg";
        const float cellW = float(std::max(1, area_.W())) / float(value(pre + "-cols", 1, 1000, 50));
        const float cellH = float(std::max(1, area_.H())) / float(value(pre + "-rows", 1, 1000, 50));
        const int grout = value(pre + "-grout", 0, 20, 2), groutOpacity = value(pre + "-groutop", 0, 100, 50);
        if (antique) {
            const int tile = value("ma-tile", 0, 100, 70);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::MosaicAntique(px, w, h, cellW, cellH, tile, grout, groutOpacity); };
        } else {
            const int curve = value("mg-curve", 0, 100, 50), edge = value("mg-edge", 0, 100, 0);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::MosaicGlass(px, w, h, cellW, cellH, curve, edge, grout, groutOpacity); };
        }
        return true;
    }
    if (dialog == "dlg-fx-stone" || dialog == "dlg-fx-sand" || dialog == "dlg-fx-plastic") {
        const std::string pre = dialog == "dlg-fx-stone" ? "ps" : dialog == "dlg-fx-sand" ? "sd" : "pl";
        const int blur = value(pre + "-blur", 0, 100, 20), detail = value(pre + "-detail", 1, 200, 80), angle = value(pre + "-angle", -100000, 100000, 45);
        const doc::Rgba c = color(pre + "-color");
        if (pre == "ps") {
            const int polish = value("ps-polish", 0, 100, 15);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::PolishedStone(px, w, h, blur, detail, polish, angle, c); };
        } else if (pre == "sd") {
            const int lum = value("sd-lum", 0, 100, 13);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Sandstone(px, w, h, blur, detail, lum, angle, c); };
        } else {
            const int density = value("pl-density", 1, 100, 32);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::SoftPlastic(px, w, h, blur, detail, density, angle, c); };
        }
        return true;
    }
    if (dialog == "dlg-fx-rough") {
        const int angle = value("rl-angle", -100000, 100000, 45), lum = value("rl-lum", 0, 255, 135), contrast = value("rl-contrast", 0, 100, 5),
                  sharp = value("rl-sharp", 0, 100, 14), blur = value("rl-blur", 0, 100, 10);
        const doc::Rgba leather = color("rl-leather"), light = color("rl-light");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::RoughLeather(px, w, h, leather, angle, lum, contrast, sharp, blur, light); };
        return true;
    }
    if (dialog == "dlg-fx-straw") {
        const int angle = value("sw-angle", -100000, 100000, 100), blur = value("sw-blur", 0, 100, 40), density = value("sw-density", 1, 100, 15),
                  length = value("sw-length", 1, 100, 14), width = value("sw-width", 1, 10, 1), transparency = value("sw-trans", 0, 255, 0);
        const doc::Rgba c = color("sw-color");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::StrawWall(px, w, h, c, angle, blur, density, length, width, transparency); };
        return true;
    }
    if (dialog == "dlg-fx-sculpture" || dialog == "dlg-fx-texture") {
        const bool sculpture = dialog == "dlg-fx-sculpture";
        const std::string pre = sculpture ? "sc" : "tx";
        auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(pre + "-image"));
        const auto source = Image(list ? list->GetValue() : std::string());
        if (!source || source->Empty()) {
            fn = [](std::vector<doc::Rgba>&, int, int) {};
            return true;
        }
        const auto image = std::make_shared<const doc::PatternImage>(doc::ScalePattern(*source, value(pre + "-size", 10, 250, 100)));
        const doc::ReliefLight light = Relief(pre);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) {
            sculpture ? doc::Sculpture(px, w, h, *image, light) : doc::TextureRelief(px, w, h, *image, light);
        };
        return true;
    }
    if (dialog == "dlg-fx-tiles") {
        auto* shape = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ti-shape"));
        const int kind = shape ? std::clamp(std::atoi(shape->GetValue().c_str()), 0, 2) : 0;
        const int angularity = value("ti-ang", 0, 100, 0), size = value("ti-size", 2, 200, 10), border = value("ti-border", 0, 50, 1);
        const doc::ReliefLight light = Relief("ti");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Tiles(px, w, h, kind, angularity, size, border, light); };
        return true;
    }
    if (dialog == "dlg-fx-weave") {
        const int gap = value("we-gap", 0, 200, 25), width = value("we-width", 1, 200, 75), opacity = value("we-opacity", 0, 100, 100);
        const bool fill = checked("we-fill");
        const doc::Rgba weave = color("we-color"), gapColor = color("we-gapcolor");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Weave(px, w, h, gap, width, opacity, weave, gapColor, fill); };
        return true;
    }
    if (dialog == "dlg-fx-feedback") {
        const int opacity = value("fb-opacity", 0, 100, 100), intensity = value("fb-int", 0, 100, 30), cx = value("fb-cx", 0, 100, 50),
                  cy = value("fb-cy", 0, 100, 50);
        const bool elliptical = doc_->GetElementById("fb-ell") && doc_->GetElementById("fb-ell")->HasAttribute("checked");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Feedback(px, w, h, opacity, intensity, cx, cy, elliptical); };
        return true;
    }
    if (dialog == "dlg-fx-kaleido" || dialog == "dlg-fx-reflpattern") {
        const bool kaleido = dialog == "dlg-fx-kaleido";
        const std::string pre = kaleido ? "ks" : "pt";
        doc::ReflectionSector sector;
        sector.offsetX = value(pre + "-x", -100, 100, 0);
        sector.offsetY = value(pre + "-y", -100, 100, 0);
        sector.rotation = value(pre + "-rot", -100000, 100000, 0);
        sector.scale = value(pre + "-scale", -100, 100, 0);
        if (kaleido) {
            const int petals = value("ks-petals", 1, 31, 10), orbits = value("ks-orbits", 0, 10, 0), suction = value("ks-suction", 0, 100, 0);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Kaleidoscope(px, w, h, sector, petals, orbits, suction); };
        } else {
            const int cols = value("pt-cols", 1, 32, 3), rows = value("pt-rows", 1, 32, 3), sx = value("pt-sx", 0, 100, 0), sy = value("pt-sy", 0, 100, 0);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::ReflectionPattern(px, w, h, sector, cols, rows, sx, sy); };
        }
        return true;
    }
    if (dialog == "dlg-fx-rotmirror") {
        const int x = value("rm-x", -100, 100, 0), y = value("rm-y", -100, 100, 0), rotation = value("rm-rot", -100000, 100000, 0);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::RotatingMirror(px, w, h, x, y, rotation); };
        return true;
    }
    if (dialog == "dlg-fx-sunburst") {
        doc::SunburstSettings s;
        s.x = value("sb-x", 0, 100, 27);
        s.y = value("sb-y", 0, 100, 17);
        s.spot = value("sb-spot", 0, 100, 80);
        s.rayDensity = value("sb-density", 1, 100, 25);
        s.rayBrightness = value("sb-raybright", 0, 100, 50);
        s.circleBrightness = value("sb-circle", 0, 100, 100);
        s.color = color("sb-color");
        fn = [s](std::vector<doc::Rgba>& px, int w, int h) { doc::Sunburst(px, w, h, s); };
        return true;
    }
    if (dialog == "dlg-fx-lights") {
        const int darkness = value("li-dark", 0, 100, 85);
        const doc::LightSet lights = lights_;
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Lights(px, w, h, darkness, lights); };
        return true;
    }
    if (dialog == "dlg-fx-brush") {
        doc::BrushStrokeSettings s;
        s.length = value("bs-length", 1, 100, 10);
        s.density = value("bs-density", 1, 100, 25);
        s.bristles = value("bs-bristles", 1, 1000, 160);
        s.width = value("bs-width", 1, 100, 5);
        s.opacity = value("bs-opacity", 0, 100, 50);
        s.softness = value("bs-soft", 0, 100, 20);
        s.angle = value("bs-angle", -100000, 100000, 102);
        s.color = color("bs-color");
        fn = [s](std::vector<doc::Rgba>& px, int w, int h) { doc::BrushStrokes(px, w, h, s); };
        return true;
    }
    return false;
}

bool AdjustDialogs::Effect(const std::string& dialog, doc::AreaFn& fn) const
{
    if (ArtEffect(dialog, fn))
        return true;
    if (dialog == "dlg-fx-smart") {
        auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ss-amount"));
        const int amount = box ? std::clamp(std::atoi(box->GetValue().c_str()), 0, 100) : 50;
        fn = [amount](std::vector<doc::Rgba>& px, int w, int h) { doc::SmartSharpen(px, w, h, amount); };
        return true;
    }
    if (dialog == "dlg-fx-deblur") {
        const double radius = std::clamp(ToolOptions::NumEditNumber(doc_->GetElementById("db-radius")), 0.3, 10.0);
        const int iterations = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("db-iter")), 1, 50);
        fn = [radius, iterations](std::vector<doc::Rgba>& px, int w, int h) { doc::Deblur(px, w, h, radius, iterations); };
        return true;
    }
    if (dialog == "dlg-fx-unsharp") {
        const double radius = std::clamp(ToolOptions::NumEditNumber(doc_->GetElementById("um-radius")), 0.01, 100.0);
        const int strength = ToolOptions::NumEditValue(doc_->GetElementById("um-strength"));
        const int clipping = ToolOptions::NumEditValue(doc_->GetElementById("um-clip"));
        const bool halos = doc_->GetElementById("um-halo") && doc_->GetElementById("um-halo")->HasAttribute("checked");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::UnsharpMask(px, w, h, radius, strength, clipping, halos); };
        return true;
    }
    {
        // The geometric effects with one slider (and its box).
        auto value = [&](const char* id, int lo, int hi, int fallback) {
            auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
            const std::string v = b ? b->GetValue() : std::string();
            return v.empty() ? fallback : std::clamp(std::atoi(v.c_str()), lo, hi);
        };
        if (dialog == "dlg-fx-cylh" || dialog == "dlg-fx-cylv") {
            const bool vertical = dialog == "dlg-fx-cylv";
            const int amount = value(vertical ? "cv-amount" : "ch-amount", 0, 100, 50);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Cylinder(px, w, h, amount, vertical); };
            return true;
        }
        if (dialog == "dlg-fx-persph" || dialog == "dlg-fx-perspv") {
            const bool vertical = dialog == "dlg-fx-perspv";
            const int amount = value(vertical ? "pv-amount" : "ph-amount", -100, 100, 20);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Perspective(px, w, h, amount, vertical); };
            return true;
        }
        if (dialog == "dlg-fx-pinch" || dialog == "dlg-fx-punch") {
            const int amount = dialog == "dlg-fx-pinch" ? value("pn-amount", 0, 100, 50) : -value("pu-amount", 0, 100, 50);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::PinchPunch(px, w, h, amount); };
            return true;
        }
        if (dialog == "dlg-fx-ripple") {
            const int amp = value("rp-amp", 0, 100, 10), len = value("rp-len", 1, 200, 40), cx = value("rp-cx", 0, 100, 50), cy = value("rp-cy", 0, 100, 50);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Ripple(px, w, h, amp, len, cx, cy); };
            return true;
        }
        if (dialog == "dlg-fx-skew") {
            const int hx = value("sk-h", -60, 60, 25), vy = value("sk-v", -60, 60, 0);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Skew(px, w, h, hx, vy); };
            return true;
        }
        if (dialog == "dlg-fx-twirl") {
            const int deg = value("tw-deg", -720, 720, 180);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Twirl(px, w, h, deg); };
            return true;
        }
        if (dialog == "dlg-fx-wave") {
            const int ax = value("wv-ax", 0, 100, 20), lx = value("wv-lx", 1, 200, 50), ay = value("wv-ay", 0, 100, 20), ly = value("wv-ly", 1, 200, 50);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Wave(px, w, h, ax, lx, ay, ly); };
            return true;
        }
        if (dialog == "dlg-fx-wind") {
            const int strength = value("wd-str", 1, 100, 10);
            const bool fromLeft = doc_->GetElementById("wd-left") && doc_->GetElementById("wd-left")->HasAttribute("checked");
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Wind(px, w, h, strength, fromLeft); };
            return true;
        }
        if (dialog == "dlg-fx-pixelate") {
            const int bw = value("pxl-w", 1, 100, 10), bh = value("pxl-h", 1, 100, 10);
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Pixelate(px, w, h, bw, bh); };
            return true;
        }
    }
    if (dialog == "dlg-fx-halo" || dialog == "dlg-fx-warp") {
        auto num = [&](const char* id) { return ToolOptions::NumEditValue(doc_->GetElementById(id)); };
        if (dialog == "dlg-fx-halo") {
            const int x = num("sh-x"), y = num("sh-y"), r = num("sh-r"), amp = num("sh-amp"), freq = num("sh-freq");
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::SpikyHalo(px, w, h, x, y, r, amp, freq); };
        } else {
            const int x = num("wp-x"), y = num("wp-y"), size = num("wp-size"), strength = num("wp-str");
            fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Warp(px, w, h, x, y, size, strength); };
        }
        return true;
    }
    if (dialog == "dlg-fx-curlyqs") {
        auto num = [&](const char* id) { return ToolOptions::NumEditValue(doc_->GetElementById(id)); };
        const int cols = num("cq-cols"), rows = num("cq-rows"), size = num("cq-size"), strength = num("cq-str");
        const bool clockwise = !(doc_->GetElementById("cq-ccw") && doc_->GetElementById("cq-ccw")->HasAttribute("checked"));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::CurlyQs(px, w, h, cols, rows, size, strength, clockwise); };
        return true;
    }
    if (dialog == "dlg-fx-pagecurl") {
        // In image pixels; a smaller picture (a preview of part of the image) takes them in proportion.
        const float x = float(ToolOptions::NumEditValue(doc_->GetElementById("pc-x"))), y = float(ToolOptions::NumEditValue(doc_->GetElementById("pc-y")));
        const float radius = float(ToolOptions::NumEditValue(doc_->GetElementById("pc-r")));
        const int corner = curlCorner_, imageW = std::max(1, imageW_);
        const doc::Rgba back = doc::Rgba::FromRgb(curlBack_), color = doc::Rgba::FromRgb(curlColor_);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) {
            const float s = float(w) / float(imageW);
            doc::PageCurl(px, w, h, corner, x * s, y * s, radius * s, back, color);
        };
        return true;
    }
    if (dialog == "dlg-fx-colornoise") {
        const int amount = ToolOptions::NumEditValue(doc_->GetElementById("rc-amount"));
        fn = [amount](std::vector<doc::Rgba>& px, int w, int h) { doc::ReduceColorNoise(px, w, h, amount); };
        return true;
    }
    if (dialog == "dlg-fx-filmgrain") {
        const int amount = ToolOptions::NumEditValue(doc_->GetElementById("fg-amount")), rough = ToolOptions::NumEditValue(doc_->GetElementById("fg-rough"));
        const double size = ToolOptions::NumEditNumber(doc_->GetElementById("fg-size"));
        const bool mono = doc_->GetElementById("fg-mono") && doc_->GetElementById("fg-mono")->HasAttribute("checked");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::FilmGrain(px, w, h, amount, size, rough, mono); };
        return true;
    }
    if (dialog == "dlg-fx-median") {
        const int aperture = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("md-size")) | 1, 3, 31);
        fn = [aperture](std::vector<doc::Rgba>& px, int w, int h) { doc::MedianFilter(px, w, h, aperture); };
        return true;
    }
    if (dialog == "dlg-fx-saltpepper") {
        const int size = ToolOptions::NumEditValue(doc_->GetElementById("sp-size")), sensitivity = ToolOptions::NumEditValue(doc_->GetElementById("sp-sens"));
        auto checked = [&](const char* id) { Rml::Element* el = doc_->GetElementById(id); return el && el->HasAttribute("checked"); };
        const bool all = checked("sp-all"), aggressive = checked("sp-aggr");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::SaltAndPepper(px, w, h, size, sensitivity, all, aggressive); };
        return true;
    }
    if (dialog == "dlg-fx-texturesmooth") {
        const int amount = ToolOptions::NumEditValue(doc_->GetElementById("ts-amount"));
        fn = [amount](std::vector<doc::Rgba>& px, int w, int h) { doc::TexturePreservingSmooth(px, w, h, amount); };
        return true;
    }
    if (dialog == "dlg-fx-edgesmooth") {
        const int amount = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("es-amount")), 1, 100);
        fn = [amount](std::vector<doc::Rgba>& px, int w, int h) { doc::EdgePreservingSmooth(px, w, h, amount); };
        return true;
    }
    if (dialog == "dlg-fx-addnoise") {
        const int amount = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("an-amount")), 0, 100);
        const bool uniform = doc_->GetElementById("an-uniform") && doc_->GetElementById("an-uniform")->HasAttribute("checked");
        fn = [amount, uniform](std::vector<doc::Rgba>& px, int w, int h) { doc::AddNoise(px, w, h, amount, uniform); };
        return true;
    }
    if (dialog == "dlg-fx-average") {
        // Odd sizes only: an even one counts as the next odd size up.
        const int aperture = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("av-size")) | 1, 3, 31);
        fn = [aperture](std::vector<doc::Rgba>& px, int w, int h) { doc::BoxBlur(px, w, h, aperture); };
        return true;
    }
    if (dialog == "dlg-fx-motion") {
        auto value = [&](const char* id, double lo, double hi, double fallback) {
            auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
            const std::string v = b ? b->GetValue() : std::string();
            return v.empty() ? fallback : std::clamp(std::atof(v.c_str()), lo, hi);
        };
        const double angle = value("mb-angle", -100000, 100000, 0), length = value("mb-int", 1, 100, 10);
        fn = [angle, length](std::vector<doc::Rgba>& px, int w, int h) { doc::MotionBlur(px, w, h, angle, length); };
        return true;
    }
    if (dialog == "dlg-fx-gaussian") {
        // As PSP's: one radius (the bell curve's standard deviation).
        auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gb-radius"));
        const double radius = box ? std::clamp(std::atof(box->GetValue().c_str()), 0.0, 100.0) : 1.0;
        fn = [radius](std::vector<doc::Rgba>& px, int w, int h) { doc::GaussianBlur(px, w, h, radius); };
        return true;
    }
    auto box = [&](const char* id, double lo, double hi, double fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atof(v.c_str()), lo, hi);
    };
    if (dialog == "dlg-fx-shadow") {
        // The previews show the shadow of the picture's own shape (the selection's is used on the image).
        const doc::DropShadowSettings s = ShadowSettings();
        fn = [s](std::vector<doc::Rgba>& px, int w, int h) { doc::DropShadow(px, w, h, s); };
        return true;
    }
    if (dialog == "dlg-fx-buttonize") {
        // On the image, the edit area; on the preview (the area scaled down), all of it with the bands scaled too.
        const doc::ButtonizeSettings s = ButtonizeSettings();
        const doc::IRect area = area_;
        const int imageW = imageW_, imageH = imageH_;
        fn = [s, area, imageW, imageH](std::vector<doc::Rgba>& px, int w, int h) {
            if (w == imageW && h == imageH) {
                doc::Buttonize(px, w, h, area, s);
                return;
            }
            doc::ButtonizeSettings scaled = s;
            scaled.width = std::max(s.width > 0 ? 1 : 0, int(std::lround(float(s.width) * float(w) / float(area.W()))));
            scaled.height = std::max(s.height > 0 ? 1 : 0, int(std::lround(float(s.height) * float(h) / float(area.H()))));
            doc::Buttonize(px, w, h, {0, 0, w, h}, scaled);
        };
        return true;
    }
    if (dialog == "dlg-fx-chisel") {
        // The previews (the image scaled down): the selection scaled with it, the size too. The image itself goes
        // through ChiselLayer.
        doc::ChiselSettings s = ChiselSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW](std::vector<doc::Rgba>& px, int w, int h) mutable {
            s.size = std::max(1, int(std::lround(float(s.size) * float(w) / float(std::max(1, imageW)))));
            std::vector<uint8_t> shape = selection;
            if (shape.size() != size_t(w) * h) {
                shape.assign(size_t(w) * h, 0);
                for (int y = s.size; y < h - s.size; ++y)
                    std::fill_n(&shape[size_t(y) * w + s.size], std::max(0, w - 2 * s.size), uint8_t(255));
            }
            doc::Chisel(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-bevel") {
        // The previews (the image scaled down): the selection (or all of it), the bevel's width and smoothness
        // scaled with it. The image itself goes through InnerBevelLayer or OuterBevelLayer.
        doc::BevelSettings s = BevelSettings();
        const bool outer = bevelOuter_;
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW, outer](std::vector<doc::Rgba>& px, int w, int h) mutable {
            const float k = float(w) / float(std::max(1, imageW));
            s.width = std::max(1, int(std::lround(float(s.width) * k)));
            s.smoothness = int(std::lround(float(s.smoothness) * k));
            const std::vector<uint8_t> shape = selection.size() == size_t(w) * h ? selection : std::vector<uint8_t>(size_t(w) * h, 255);
            if (outer)
                doc::OuterBevel(px, w, h, shape, s);
            else
                doc::InnerBevel(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-user") {
        // The user's shader on the GPU. The previews show the area (the selection's box) scaled down: the shader is
        // told where that is, so its positions and offsets stay in image pixels.
        gpu::UserShaderInputs in;
        in.imageWidth = imageW_, in.imageHeight = imageH_;
        const char* ids[] = {"us-p1", "us-p2", "us-p3", "us-p4"};
        for (int i = 0; i < 4; ++i)
            if (Rml::Element* el = doc_->GetElementById(ids[i]))
                in.params[i] = float(ToolOptions::NumEditValue(el)) / 100.f;
        auto rgba = [](unsigned rgb, float* out) {
            out[0] = float((rgb >> 16) & 255) / 255.f, out[1] = float((rgb >> 8) & 255) / 255.f, out[2] = float(rgb & 255) / 255.f, out[3] = 1;
        };
        rgba(foreground_, in.foreground);
        rgba(background_, in.background);
        const doc::IRect area = area_;
        const int iw = imageW_, ih = imageH_;
        fn = [this, code = UserShaderCode(), in, area, iw, ih](std::vector<doc::Rgba>& px, int w, int h) {
            gpu::UserShaderInputs k = in;
            if (w != iw || h != ih) {
                k.scale = float(w) / float(std::max(1, area.W()));
                k.originX = float(area.x0), k.originY = float(area.y0);
            }
            gpu::UserShader(px, w, h, code, k, userError_);
        };
        return true;
    }
    if (dialog == "dlg-fx-wood") {
        // The previews show the area it goes over (the selection's box), scaled down: the sizes with it.
        const doc::WoodSettings s = WoodSettings();
        const int areaW = std::max(1, area_.W());
        fn = [s, areaW](std::vector<doc::Rgba>& px, int w, int h) { doc::Wood(px, w, h, {0, 0, w, h}, {}, s, float(w) / float(areaW)); };
        return true;
    }
    if (dialog == "dlg-fx-landscape") {
        // The previews show the area it goes over (the selection's box), scaled down; the pen's canvas covers it.
        const doc::LandscapeSettings s = LandscapeSettings();
        fn = [s](std::vector<doc::Rgba>& px, int w, int h) { doc::Landscape(px, w, h, {0, 0, w, h}, {}, s); };
        return true;
    }
    if (dialog == "dlg-fx-clouds") {
        // The previews show the area the clouds go over (the selection's box), scaled down: the world is laid over it.
        const doc::CloudSettings s = CloudSettings();
        fn = [s](std::vector<doc::Rgba>& px, int w, int h) { doc::Clouds(px, w, h, {0, 0, w, h}, {}, s); };
        return true;
    }
    if (dialog == "dlg-fx-smoke") {
        // The previews (the image scaled down): the selection (or the pixels' own shape); sizes scaled with it.
        doc::SmokeSettings s = SmokeSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW](std::vector<doc::Rgba>& px, int w, int h) mutable {
            const float k = float(w) / float(std::max(1, imageW));
            s.length = std::max(4, int(std::lround(float(s.length) * k)));
            s.puffSize = std::max(2, int(std::lround(float(s.puffSize) * k)));
            std::vector<uint8_t> shape = selection;
            if (shape.size() != size_t(w) * h) {
                shape.resize(px.size());
                for (size_t i = 0; i < px.size(); ++i)
                    shape[i] = px[i].a;
            }
            doc::Smoke(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-pshadow") {
        // The previews (the image scaled down): the selection (or the pixels' own shape); the box and sizes scaled.
        doc::PerspectiveShadowSettings s = ShadowBoxSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_, imageH = imageH_;
        fn = [s, selection, imageW, imageH](std::vector<doc::Rgba>& px, int w, int h) mutable {
            const float kx = float(w) / float(std::max(1, imageW)), ky = float(h) / float(std::max(1, imageH));
            for (doc::PointF& p : s.quad)
                p.x *= kx, p.y *= ky;
            s.distance = int(std::lround(float(s.distance) * kx));
            s.blur = int(std::lround(float(s.blur) * kx));
            s.perspectiveBlur = int(std::lround(float(s.perspectiveBlur) * kx));
            std::vector<uint8_t> shape = selection;
            if (shape.size() != size_t(w) * h) {
                shape.resize(px.size());
                for (size_t i = 0; i < px.size(); ++i)
                    shape[i] = px[i].a;
            }
            doc::PerspectiveShadow(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-glass") {
        // The previews (the image scaled down): the selection (or the pixels' own shape), sizes scaled with it.
        doc::GlassSettings s = GlassSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW](std::vector<doc::Rgba>& px, int w, int h) mutable {
            const float k = float(w) / float(std::max(1, imageW));
            s.width = std::max(1, int(std::lround(float(s.width) * k)));
            s.shadowOffset = int(std::lround(float(s.shadowOffset) * k));
            std::vector<uint8_t> shape = selection;
            if (shape.size() != size_t(w) * h) {
                shape.resize(px.size());
                for (size_t i = 0; i < px.size(); ++i)
                    shape[i] = px[i].a;
            }
            doc::Glass(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-gglow") {
        // The previews (the image scaled down): the selection (or the pixels' own shape), the radius scaled with it.
        doc::GradientGlowSettings s = GlowSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW](std::vector<doc::Rgba>& px, int w, int h) mutable {
            s.radius = std::max(1, int(std::lround(float(s.radius) * float(w) / float(std::max(1, imageW)))));
            std::vector<uint8_t> shape = selection;
            if (shape.size() != size_t(w) * h) {
                shape.resize(px.size());
                for (size_t i = 0; i < px.size(); ++i)
                    shape[i] = px[i].a;
            }
            doc::GradientGlow(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-bevadv") {
        // The previews (the image scaled down): the selection (or the pixels' own shape), sizes scaled with it.
        doc::BevelAdvancedSettings s = BevelAdvancedSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW](std::vector<doc::Rgba>& px, int w, int h) mutable {
            const float k = float(w) / float(std::max(1, imageW));
            s.width = std::max(1, int(std::lround(float(s.width) * k)));
            s.bumpSize = std::clamp(int(std::lround(float(s.bumpSize) * k)), 0, 100);
            std::vector<uint8_t> shape = selection;
            if (shape.size() != size_t(w) * h) {
                shape.resize(px.size());
                for (size_t i = 0; i < px.size(); ++i)
                    shape[i] = px[i].a;
            }
            doc::BevelAdvanced(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-extrude") {
        // The previews (the image scaled down): the selection (or the pixels' own shape), the depth scaled with it.
        doc::ExtrudeSettings s = ExtrudeSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW](std::vector<doc::Rgba>& px, int w, int h) mutable {
            s.depth = int(std::lround(float(s.depth) * float(w) / float(std::max(1, imageW))));
            std::vector<uint8_t> shape = selection;
            if (shape.size() != size_t(w) * h) {
                shape.resize(px.size());
                for (size_t i = 0; i < px.size(); ++i)
                    shape[i] = px[i].a;
            }
            doc::Extrude(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-fx-cutout") {
        // The previews (the image scaled down): the selection (or all of it), offsets and blur scaled with it.
        doc::CutoutSettings s = CutoutSettings();
        const std::vector<uint8_t> selection = previewSelection_;
        const int imageW = imageW_;
        fn = [s, selection, imageW](std::vector<doc::Rgba>& px, int w, int h) mutable {
            const float k = float(w) / float(std::max(1, imageW));
            s.vertical = int(std::lround(float(s.vertical) * k));
            s.horizontal = int(std::lround(float(s.horizontal) * k));
            s.blur *= k;
            const std::vector<uint8_t> shape = selection.size() == size_t(w) * h ? selection : std::vector<uint8_t>(size_t(w) * h, 255);
            doc::Cutout(px, w, h, shape, s);
        };
        return true;
    }
    if (dialog == "dlg-adj-dither") {
        auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("dt-palette"));
        const int index = list ? std::atoi(list->GetValue().c_str()) : -1;
        if (index < 0 || index >= int(palettes_.size()))
            return false;
        const std::vector<doc::Rgba> palette = palettes_[size_t(index)].second;
        if (Rml::Element* count = doc_->GetElementById("dt-count"))
            count->SetInnerRML(std::format("{} colors", palette.size()));
        const auto dither = doc::Dither(std::clamp(Selected("dt-dither"), 0, 8));
        const double strength = box("dt-strength", 0, 100, 100);
        const bool serpentine = Checked("dt-serpentine");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::DitherToPalette(px, w, h, palette, dither, strength, serpentine); };
        return true;
    }
    if (dialog == "dlg-fx-qr") {
        doc::QrCodeSettings s;
        if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlTextArea*>(doc_->GetElementById("qr-text")))
            s.text = box->GetValue();
        s.ecc = std::clamp(Selected("qr-ecc"), 0, 3);
        s.fit = Checked("qr-fit");
        s.module = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("qr-module")), 1, 200);
        s.border = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("qr-border")), 0, 20);
        s.dark = doc::Rgba::FromRgb(artColors_.at("qr-dark"));
        s.light = doc::Rgba::FromRgb(artColors_.at("qr-light"));
        s.transparentLight = Checked("qr-transparent");
        // Too long or too small: said under the settings, the picture left as it was.
        std::string error;
        std::vector<doc::Rgba> probe(1);
        if (s.text.empty())
            error = "Type the text the code should say.";
        if (Rml::Element* status = doc_->GetElementById("qr-status"))
            status->SetInnerRML(Escape(error));
        fn = [s, this](std::vector<doc::Rgba>& px, int w, int h) {
            std::string why;
            if (!s.text.empty() && !doc::DrawQrCode(px, w, h, s, &why))
                if (Rml::Element* status = doc_->GetElementById("qr-status"))
                    status->SetInnerRML(Escape(why));
        };
        return true;
    }
    if (dialog == "dlg-fx-plaid") {
        doc::PlaidSettings s;
        const int count = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("pd-count")), 1, 6);
        for (int i = 1; i <= count; ++i)
            if (const auto it = artColors_.find(std::format("pd-c{}", i)); it != artColors_.end())
                s.colors.push_back(doc::Rgba::FromRgb(it->second));
        s.thread = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("pd-thread")), 1, 64);
        s.density = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("pd-density")), 1, 10);
        s.twill = Checked("pd-twill");
        if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("pd-seed")))
            s.seed = unsigned(std::strtoul(std::string(b->GetValue()).c_str(), nullptr, 10));
        fn = [s](std::vector<doc::Rgba>& px, int w, int h) { doc::GeneratePlaid(px, w, h, s); };
        return true;
    }
    if (dialog == "dlg-fx-pattern") {
        const int size = int(std::lround(box("pg-size", 1, 1000, 16)));
        const double angle = box("pg-angle", -360, 360, 0);
        const auto kind = doc::PatternKind(std::clamp(Selected("pg-type"), 0, 10));
        const doc::Rgba first = doc::Rgba::FromRgb(foreground_), second = doc::Rgba::FromRgb(background_);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::GeneratePattern(px, w, h, kind, size, angle, first, second); };
        return true;
    }
    doc::PixelOp op;
    if (!Op(dialog, op))
        return false;
    fn = [op](std::vector<doc::Rgba>& px, int, int) { doc::ApplyOp(px, op); };
    return true;
}

bool AdjustDialogs::Checked(const char* id) const
{
    Rml::Element* el = doc_->GetElementById(id);
    return el && el->HasAttribute("checked");
}

int AdjustDialogs::Selected(const char* selectId) const
{
    auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(selectId));
    return select ? std::atoi(select->GetValue().c_str()) : 0;
}

// ---- Levels -----------------------------------------------------------------------

namespace {

void SetText(Rml::ElementDocument* doc, const char* id, const std::string& v)
{
    if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc->GetElementById(id)); box && box->GetValue() != v)
        box->SetValue(v);
}

// A box holding a whole number (or a decimal when 'decimal'); false while it does not.
bool ReadNumber(Rml::ElementDocument* doc, const char* id, double& out, bool decimal = false)
{
    auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc->GetElementById(id));
    if (!box)
        return false;
    const std::string v = box->GetValue();
    char* end = nullptr;
    const double d = std::strtod(v.c_str(), &end);
    if (v.empty() || *end != '\0' || (!decimal && d != std::floor(d)))
        return false;
    out = d;
    return true;
}

} // namespace

void AdjustDialogs::SyncLevels()
{
    const int ch = std::clamp(Selected("lv-channel"), 0, 3);
    doc::LevelsChannel& lv = levels_[size_t(ch)];
    auto show = [&] {
        SetText(doc_, "lv-in-lo", std::to_string(lv.inLow));
        SetText(doc_, "lv-in-gamma", std::format("{:.2f}", lv.gamma));
        SetText(doc_, "lv-in-hi", std::to_string(lv.inHigh));
        SetText(doc_, "lv-out-lo", std::to_string(lv.outLow));
        SetText(doc_, "lv-out-hi", std::to_string(lv.outHigh));
    };
    if (levelsShown_ != ch) {
        levelsShown_ = ch;
        show();
    } else if (!levelsDrag_) {
        // Typed values, when they are numbers in range.
        double v;
        if (ReadNumber(doc_, "lv-in-lo", v) && v >= 0 && v < lv.inHigh)
            lv.inLow = int(v);
        if (ReadNumber(doc_, "lv-in-hi", v) && v > lv.inLow && v <= 255)
            lv.inHigh = int(v);
        if (ReadNumber(doc_, "lv-in-gamma", v, true) && v >= 0.1 && v <= 9.99)
            lv.gamma = v;
        if (ReadNumber(doc_, "lv-out-lo", v) && v >= 0 && v <= 255)
            lv.outLow = int(v);
        if (ReadNumber(doc_, "lv-out-hi", v) && v >= 0 && v <= 255)
            lv.outHigh = int(v);
    }
    // Markers: the gamma marker sits where the output reaches half way.
    const double mid = lv.inLow + (lv.inHigh - lv.inLow) * std::pow(0.5, lv.gamma);
    if (Rml::Element* bar = doc_->GetElementById("lv-in-bar"))
        bar->SetAttribute("markers", std::format("{} {:.1f} {}", lv.inLow, mid, lv.inHigh));
    if (Rml::Element* bar = doc_->GetElementById("lv-out-bar"))
        bar->SetAttribute("markers", std::format("{} {}", lv.outLow, lv.outHigh));
    const doc::Lut master = doc::LevelsLut(levels_[0]);
    levelsRamp_ = ch == 0 ? master : doc::Compose(doc::LevelsLut(lv), master);
}

void AdjustDialogs::DragLevels(float x)
{
    if (!levelsDrag_ || levelsShown_ < 0)
        return;
    const float x0 = Pos(levelsDrag_).x + 5, x1 = Pos(levelsDrag_).x + Size(levelsDrag_).x - 6;
    const int v = std::clamp(int(std::lround((x - x0) / std::max(1.f, x1 - x0) * 255)), 0, 255);
    doc::LevelsChannel& lv = levels_[size_t(levelsShown_)];
    if (levelsDrag_->GetId() == "lv-in-bar") {
        if (levelsMarker_ == 0)
            lv.inLow = std::min(v, lv.inHigh - 2);
        else if (levelsMarker_ == 2)
            lv.inHigh = std::max(v, lv.inLow + 2);
        else {
            const double t = std::clamp(double(v - lv.inLow) / std::max(1, lv.inHigh - lv.inLow), 0.01, 0.99);
            lv.gamma = std::clamp(std::log(t) / std::log(0.5), 0.1, 9.99);
        }
    } else if (levelsMarker_ == 0)
        lv.outLow = v;
    else
        lv.outHigh = v;
    levelsShown_ = -1; // the next sync shows the new values in the boxes
}

// ---- Curves -----------------------------------------------------------------------

void AdjustDialogs::SyncCurves()
{
    for (doc::CurvePoints& c : curves_)
        if (c.size() < 2)
            c = {{0, 0}, {255, 255}};
    const int ch = std::clamp(Selected("cv-channel"), 0, 3);
    doc::CurvePoints& pts = curves_[size_t(ch)];
    Rml::Element* in = doc_->GetElementById("cv-in");
    Rml::Element* out = doc_->GetElementById("cv-outv");
    if (curvesShown_ != ch) {
        curvesShown_ = ch;
        curvePoint_ = 0;
        ShowCurvePoint();
    } else if (curveDrag_) {
        ShowCurvePoint();
    } else if (curvePoint_ >= 0 && curvePoint_ < int(pts.size()) && in && out) {
        // Typed input and output move the chosen point, staying between its neighbours.
        const int lo = curvePoint_ > 0 ? pts[size_t(curvePoint_ - 1)].first + 1 : 0;
        const int hi = curvePoint_ + 1 < int(pts.size()) ? pts[size_t(curvePoint_ + 1)].first - 1 : 255;
        auto& p = pts[size_t(curvePoint_)];
        p = {std::clamp(ToolOptions::NumEditValue(in), lo, hi), std::clamp(ToolOptions::NumEditValue(out), 0, 255)};
        if (ToolOptions::NumEditValue(in) != p.first)
            ToolOptions::SetNumEditValue(in, p.first);
    }
    if (Rml::Element* graph = doc_->GetElementById("cv-graph")) {
        std::string list;
        for (const auto& [x, y] : pts)
            list += std::format("{},{} ", x, y);
        if (Attr(graph, "points") != list)
            graph->SetAttribute("points", list);
        graph->SetAttribute("selected", std::to_string(curvePoint_));
    }
}

void AdjustDialogs::ShowCurvePoint()
{
    if (curvesShown_ < 0)
        return;
    const doc::CurvePoints& pts = curves_[size_t(curvesShown_)];
    Rml::Element* in = doc_->GetElementById("cv-in");
    Rml::Element* out = doc_->GetElementById("cv-outv");
    if (curvePoint_ < 0 || curvePoint_ >= int(pts.size()) || !in || !out)
        return;
    ToolOptions::SetNumEditValue(in, pts[size_t(curvePoint_)].first);
    ToolOptions::SetNumEditValue(out, pts[size_t(curvePoint_)].second);
}

void AdjustDialogs::DragCurve(float x, float y, bool release)
{
    Rml::Element* graph = doc_->GetElementById("cv-graph");
    if (!graph || curvesShown_ < 0 || curvePoint_ < 0)
        return;
    doc::CurvePoints& pts = curves_[size_t(curvesShown_)];
    if (curvePoint_ >= int(pts.size()))
        return;
    const Rml::Vector2f p = Pos(graph), sz = Size(graph);
    // Dragged well off the graph: an inner point goes away.
    const bool outside = x < p.x - 16 || x > p.x + sz.x + 16 || y < p.y - 16 || y > p.y + sz.y + 16;
    const bool inner = curvePoint_ > 0 && curvePoint_ + 1 < int(pts.size());
    if (release) {
        if (outside && inner) {
            pts.erase(pts.begin() + curvePoint_);
            curvePoint_ = std::max(0, curvePoint_ - 1);
        }
        curveDrag_ = false;
        ShowCurvePoint();
        return;
    }
    const int gx = int(std::lround((x - p.x - 1) / std::max(1.f, sz.x - 3) * 255));
    const int gy = int(std::lround((1 - (y - p.y - 1) / std::max(1.f, sz.y - 3)) * 255));
    const int lo = curvePoint_ > 0 ? pts[size_t(curvePoint_ - 1)].first + 1 : 0;
    const int hi = curvePoint_ + 1 < int(pts.size()) ? pts[size_t(curvePoint_ + 1)].first - 1 : 255;
    pts[size_t(curvePoint_)] = {std::clamp(gx, lo, hi), std::clamp(gy, 0, 255)};
    ShowCurvePoint();
}

// ---- Hue/Saturation/Lightness and Hue Map --------------------------------------------

void AdjustDialogs::SyncHsl()
{
    const bool colorize = Checked("hs-colorize");
    // Colorize has one setting (the Master one).
    const int e = colorize ? 0 : std::clamp(Selected("hs-edit"), 0, 6);
    if (Rml::Element* edit = doc_->GetElementById("hs-edit"))
        edit->SetClass("off", colorize);
    if (hslShown_ != e) {
        hslShown_ = e;
        const doc::HslEdit& h = hsl_[size_t(e)];
        ShowTracks({{"hs-hue", h.hue}, {"hs-sat", h.saturation}, {"hs-light", h.lightness}});
        return;
    }
    auto track = [&](const char* id) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::atoi(Attr(el, "value", "0").c_str()) : 0;
    };
    hsl_[size_t(e)] = {track("hs-hue"), track("hs-sat"), track("hs-light")};
}

void AdjustDialogs::SyncHueMap()
{
    // The lower swatches show where each hue goes.
    for (int i = 0; i < 10; ++i) {
        Rml::Element* track = doc_->GetElementById(std::format("hm-{}", i));
        Rml::Element* swatch = doc_->GetElementById(std::format("hm-to-{}", i));
        if (!track || !swatch)
            continue;
        float r, g, b;
        doc::HslToRgb(float(std::atoi(Attr(track, "value", "0").c_str())), 1, 0.5f, r, g, b);
        const std::string color = std::format("#{:02x}{:02x}{:02x}", int(std::lround(r * 255)), int(std::lround(g * 255)), int(std::lround(b * 255)));
        if (Attr(swatch, "shown") != color) {
            swatch->SetProperty("background-color", color);
            swatch->SetAttribute("shown", color);
        }
    }
}

// ---- Color Balance ------------------------------------------------------------------

void AdjustDialogs::SyncBalance()
{
    const int range = Checked("cb-shadows") ? 0 : Checked("cb-highlights") ? 2 : 1;
    auto show = [&] {
        const doc::BalanceRange& b = balance_[size_t(range)];
        ShowTracks({{"cb-0", b.cyanRed}, {"cb-1", b.magentaGreen}, {"cb-2", b.yellowBlue}});
    };
    if (balanceShown_ != range) {
        balanceShown_ = range;
        show();
        return;
    }
    auto track = [&](const char* id) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::atoi(Attr(el, "value", "0").c_str()) : 0;
    };
    balance_[size_t(range)] = {track("cb-0"), track("cb-1"), track("cb-2")};
}

// ---- Channel Mixer ------------------------------------------------------------------

doc::MixerChannel AdjustDialogs::MixerFields() const
{
    auto track = [&](const char* id) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? std::atoi(Attr(el, "value", "0").c_str()) : 0;
    };
    return {track("cm-r"), track("cm-g"), track("cm-b"), track("cm-c")};
}

void AdjustDialogs::ShowTracks(const std::vector<std::pair<const char*, int>>& values)
{
    // Trackbar "id" with its box "id-v".
    for (const auto& [id, value] : values) {
        Rml::Element* track = doc_->GetElementById(id);
        auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById((std::string(id) + "-v").c_str()));
        if (!track || !box)
            continue;
        track->SetAttribute("value", std::to_string(value));
        box->SetValue(std::to_string(value));
        // Seen as unchanged, so the trackbar sync leaves them alone.
        lastTrack_[track] = std::to_string(value);
        lastText_[track] = box->GetValue();
    }
}

void AdjustDialogs::ShowMixerFields(const doc::MixerChannel& m)
{
    ShowTracks({{"cm-r", m.red}, {"cm-g", m.green}, {"cm-b", m.blue}, {"cm-c", m.constant}});
}

void AdjustDialogs::SyncMixer()
{
    auto* out = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("cm-out"));
    Rml::Element* monoBox = doc_->GetElementById("cm-mono");
    if (!out || !monoBox)
        return;
    const int channel = std::clamp(std::atoi(out->GetValue().c_str()), 0, 2);
    const bool mono = monoBox->HasAttribute("checked");
    if (mixerShown_ < 0) {
        // Just opened: show what the settings hold.
        mixerMono_ = mono;
        mixerShown_ = channel;
        ShowMixerFields(mono ? mono_ : mixer_[size_t(channel)]);
    } else if (mono != mixerMono_) {
        // Monochrome starts from the output channel shown; turning it off goes back to the colour settings.
        mixerMono_ = mono;
        if (mono)
            mono_ = mixer_[size_t(mixerShown_)];
        ShowMixerFields(mono ? mono_ : mixer_[size_t(mixerShown_)]);
    } else if (!mono && channel != mixerShown_) {
        mixerShown_ = channel;
        ShowMixerFields(mixer_[size_t(channel)]);
    } else {
        (mono ? mono_ : mixer_[size_t(mixerShown_)]) = MixerFields();
    }
    // Monochrome has one set of settings: no output channel to choose.
    out->SetClass("off", mono);
    if (Rml::Element* label = doc_->GetElementById("cm-out-label"))
        label->SetClass("off", mono);
}

doc::ButtonizeSettings AdjustDialogs::ButtonizeSettings() const
{
    auto box = [&](const char* id, int lo, int hi, int fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atoi(v.c_str()), lo, hi);
    };
    doc::ButtonizeSettings s;
    s.height = box("bz-h", 1, std::max(1, area_.H() / 2), 20);
    s.width = box("bz-w", 1, std::max(1, area_.W() / 2), 20);
    s.opacity = box("bz-op", 1, 100, 75);
    s.transparent = !Checked("bz-solid");
    s.color = doc::Rgba::FromRgb(backgroundColor_);
    return s;
}

doc::ChiselSettings AdjustDialogs::ChiselSettings() const
{
    auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ch-size"));
    const std::string v = b ? b->GetValue() : std::string();
    doc::ChiselSettings s;
    s.size = v.empty() ? 10 : std::clamp(std::atoi(v.c_str()), 1, 100);
    s.transparent = Checked("ch-transparent");
    s.color = doc::Rgba::FromRgb(backgroundColor_);
    return s;
}

doc::CutoutSettings AdjustDialogs::CutoutSettings() const
{
    auto box = [&](const char* id, double lo, double hi, double fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atof(v.c_str()), lo, hi);
    };
    doc::CutoutSettings s;
    s.vertical = int(std::lround(box("co-v", -100, 100, 10)));
    s.horizontal = int(std::lround(box("co-h", -100, 100, 10)));
    s.opacity = int(std::lround(box("co-op", 1, 100, 50)));
    s.blur = box("co-blur", 0, 100, 5);
    s.shadow = doc::Rgba::FromRgb(cutoutShadow_);
    s.fill = Checked("co-fill");
    s.interior = doc::Rgba::FromRgb(cutoutInterior_);
    return s;
}

doc::BevelSettings AdjustDialogs::BevelSettings() const
{
    auto box = [&](const char* id, int lo, int hi, int fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atoi(v.c_str()), lo, hi);
    };
    doc::BevelSettings s;
    s.shape = std::clamp(bevelShape_, 0, doc::kBevelShapes - 1);
    s.width = box("ib-width", 1, 100, 8);
    s.smoothness = box("ib-smooth", 0, 100, 0);
    s.depth = box("ib-depth", 1, 100, 20);
    s.ambience = box("ib-amb", -100, 100, 0);
    s.shininess = box("ib-shine", 0, 100, 0);
    s.light = doc::Rgba::FromRgb(bevelLight_);
    s.angle = ((box("ib-angle", -100000, 100000, 315) % 360) + 360) % 360;
    s.intensity = box("ib-int", 1, 100, 50);
    s.elevation = box("ib-elev", 1, 90, 30);
    return s;
}

void AdjustDialogs::ShowBevel(const doc::BevelSettings& s)
{
    bevelShape_ = std::clamp(s.shape, 0, doc::kBevelShapes - 1);
    if (Rml::Element* shape = doc_->GetElementById("ib-shape"))
        shape->SetAttribute("shape", bevelShape_);
    SetBoxColor("ib-light", s.light.Rgb());
    const std::pair<const char*, int> values[] = {{"ib-width", s.width}, {"ib-smooth", s.smoothness}, {"ib-depth", s.depth},
        {"ib-amb", s.ambience}, {"ib-shine", s.shininess}, {"ib-angle", s.angle}, {"ib-int", s.intensity}, {"ib-elev", s.elevation}};
    for (const auto& [id, v] : values) {
        // The box, and the slider (the slider leads: it is what the box follows).
        if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id)))
            b->SetValue(std::to_string(v));
        if (Rml::Element* t = doc_->GetElementById(std::string(id) + "-t"))
            t->SetAttribute("value", std::to_string(v));
    }
    presetApplied_ = true;
}

namespace {

std::string BevelText(const doc::BevelSettings& s, char sep)
{
    std::string out;
    auto put = [&](const char* k, const std::string& v) { out += std::string(k) + (sep == '\n' ? " = " : "=") + v + sep; };
    put("shape", std::to_string(s.shape));
    put("width", std::to_string(s.width));
    put("smoothness", std::to_string(s.smoothness));
    put("depth", std::to_string(s.depth));
    put("ambience", std::to_string(s.ambience));
    put("shininess", std::to_string(s.shininess));
    put("light", std::format("{}{:06x}", sep == '\n' ? "#" : "", s.light.Rgb()));
    put("angle", std::to_string(s.angle));
    put("intensity", std::to_string(s.intensity));
    put("elevation", std::to_string(s.elevation));
    return out;
}

// A preset file: its name and settings (false when it cannot be read).
bool ReadBevelPreset(const std::string& path, std::string& name, doc::BevelSettings& s)
{
    std::ifstream in(path);
    if (!in)
        return false;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == ';' || eq == std::string::npos)
            continue;
        auto trim = [](std::string t) {
            const size_t a = t.find_first_not_of(" \t"), z = t.find_last_not_of(" \t");
            return a == std::string::npos ? std::string() : t.substr(a, z - a + 1);
        };
        const std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        const int n = std::atoi(v.c_str());
        if (k == "name") name = v;
        else if (k == "shape") s.shape = n;
        else if (k == "width") s.width = n;
        else if (k == "smoothness") s.smoothness = n;
        else if (k == "depth") s.depth = n;
        else if (k == "ambience") s.ambience = n;
        else if (k == "shininess") s.shininess = n;
        else if (k == "light") s.light = doc::Rgba::FromRgb(unsigned(std::strtoul(v.c_str() + (v.starts_with("#") ? 1 : 0), nullptr, 16)));
        else if (k == "angle") s.angle = n;
        else if (k == "intensity") s.intensity = n;
        else if (k == "elevation") s.elevation = n;
    }
    return true;
}

} // namespace

void AdjustDialogs::LoadPalettes(const char* selectId)
{
    // Once: every palette with 16 colours or more, by name.
    if (palettes_.empty()) {
        std::error_code ec;
        for (const std::string& dir : paletteDirs_)
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            // The same name in an earlier folder (the user's) wins.
            if (e.path().extension() != ".gpl" ||
                std::any_of(palettes_.begin(), palettes_.end(), [&](const auto& p) { return p.first == e.path().stem().string(); }))
                continue;
            std::vector<doc::Rgba> colors;
            for (const auto& swatch : SwatchPalette::ReadGpl(e.path().string()))
                colors.push_back(swatch.color);
            if (colors.size() >= 16)
                palettes_.emplace_back(e.path().stem().string(), std::move(colors));
        }
        std::sort(palettes_.begin(), palettes_.end(), [](const auto& a, const auto& b) {
            return std::lexicographical_compare(a.first.begin(), a.first.end(), b.first.begin(), b.first.end(),
                [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
        });
    }
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(selectId));
    if (!list || list->GetNumOptions() == int(palettes_.size()))
        return;
    list->RemoveAll();
    for (size_t i = 0; i < palettes_.size(); ++i)
        list->Add(Escape(palettes_[i].first), std::to_string(i));
    // The last palette chosen.
    const std::string last = Db().Get("dither.palette", "");
    int pick = 0;
    for (size_t i = 0; i < palettes_.size(); ++i)
        if (palettes_[i].first == last)
            pick = int(i);
    if (!palettes_.empty())
        list->SetSelection(pick);
}

void AdjustDialogs::SetBevelOuter(bool outer)
{
    bevelOuter_ = outer;
    if (Rml::Element* title = doc_->GetElementById("ib-title"))
        title->SetInnerRML(outer ? "Outer Bevel" : "Inner Bevel");
}

void AdjustDialogs::LoadBevelPresets(const std::string& select)
{
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ib-preset"));
    if (!list)
        return;
    list->RemoveAll();
    list->Add("Custom", "");
    if (Db().Get(BevelLastKey()))
        list->Add("Last used", "@last");
    // Pictur's, then the user's, each by name.
    for (const std::string& dir : {presetDir_, userPresetDir_}) {
        std::vector<std::pair<std::string, std::string>> found;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            std::string name;
            doc::BevelSettings s;
            if (e.path().extension() == ".conf" && ReadBevelPreset(e.path().string(), name, s))
                found.emplace_back(name.empty() ? e.path().stem().string() : name, e.path().string());
        }
        std::sort(found.begin(), found.end());
        for (const auto& [name, path] : found)
            list->Add(Escape(name), path);
    }
    list->SetValue(select);
    presetShown_ = select;
    if (Rml::Element* del = doc_->GetElementById("ib-delete")) {
        if (CanDeleteBevelPreset())
            del->RemoveAttribute("disabled");
        else
            del->SetAttribute("disabled", "");
    }
}

std::string AdjustDialogs::BevelPresetName() const
{
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ib-preset"));
    if (!list || list->GetSelection() < 0)
        return {};
    const std::string v = list->GetValue();
    if (v.empty() || v == "@last")
        return {};
    std::string name;
    doc::BevelSettings s;
    ReadBevelPreset(v, name, s);
    return name;
}

bool AdjustDialogs::CanDeleteBevelPreset() const
{
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ib-preset"));
    return list && !userPresetDir_.empty() && list->GetValue().starts_with(userPresetDir_);
}

bool AdjustDialogs::SaveBevelPreset(const std::string& name, std::string& error)
{
    if (name.empty()) {
        error = "Please enter a name for the preset.";
        return false;
    }
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(presetDir_, ec)) {
        std::string builtin;
        doc::BevelSettings s;
        if (ReadBevelPreset(e.path().string(), builtin, s) && builtin == name) {
            error = std::format("\"{}\" is one of Pictur's presets. Please choose another name.", name);
            return false;
        }
    }
    std::filesystem::create_directories(userPresetDir_, ec);
    std::string file;
    for (char c : name)
        file += std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : '-';
    const std::string path = (std::filesystem::path(userPresetDir_) / (file + ".conf")).string();
    std::ofstream out(path);
    if (!out) {
        error = std::format("Unable to save the preset in {}.", userPresetDir_);
        return false;
    }
    out << "; Pictur bevel preset (Effects > 3D Effects > Inner Bevel / Outer Bevel)\nname = " << name << "\n" << BevelText(BevelSettings(), '\n');
    out.close();
    LoadBevelPresets(path);
    return true;
}

void AdjustDialogs::DeleteBevelPreset()
{
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ib-preset"));
    if (!list || !CanDeleteBevelPreset())
        return;
    std::error_code ec;
    std::filesystem::remove(list->GetValue(), ec);
    LoadBevelPresets("");
}

void AdjustDialogs::SetDialAngle(float x, float y)
{
    Rml::Element* dial = dialDrag_;
    if (!dial)
        return;
    const Rml::Vector2f p = Pos(dial), s = Size(dial);
    const float dx = x - (p.x + s.x / 2), dy = y - (p.y + s.y / 2);
    if (dx == 0 && dy == 0)
        return;
    // Degrees clockwise from the top.
    const int angle = (int(std::lround(std::atan2(dx, -dy) * 180 / std::numbers::pi)) + 360) % 360;
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(Attr(dial, "for"))))
        b->SetValue(std::to_string(angle));
    // The Extrude pad also sets the depth: how far from the middle, its edge being max-depth.
    if (Rml::Element* depth = doc_->GetElementById(Attr(dial, "depth-for"))) {
        const float radius = std::max(1.f, std::min(s.x, s.y) / 2 - 6);
        const float maxDepth = FloatAttr(dial, "max-depth", 300);
        ToolOptions::SetNumEditValue(depth, int(std::lround(std::min(1.f, std::hypot(dx, dy) / radius) * maxDepth)));
    }
}

void AdjustDialogs::SetBoxColor(const std::string& id, unsigned rgb)
{
    if (const auto it = artColors_.find(id); it != artColors_.end()) {
        it->second = rgb & 0xFFFFFF;
        if (Rml::Element* swatch = doc_->GetElementById(id))
            swatch->SetProperty("background-color", std::format("#{:06x}", it->second));
        return;
    }
    (id == "co-shadow" ? cutoutShadow_ : id == "ib-light" ? bevelLight_ : id == "pc-back" ? curlBack_ : id == "pc-color" ? curlColor_ : cutoutInterior_) =
        rgb & 0xFFFFFF;
    if (Rml::Element* swatch = doc_->GetElementById(id))
        swatch->SetProperty("background-color", std::format("#{:06x}", rgb & 0xFFFFFF));
}

void AdjustDialogs::SetShadowColor(unsigned rgb)
{
    shadowColor_ = rgb & 0xFFFFFF;
    if (Rml::Element* swatch = doc_->GetElementById("sh-color"))
        swatch->SetProperty("background-color", std::format("#{:06x}", shadowColor_));
}

doc::DropShadowSettings AdjustDialogs::ShadowSettings() const
{
    auto box = [&](const char* id, double lo, double hi, double fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atof(v.c_str()), lo, hi);
    };
    doc::DropShadowSettings s;
    s.vertical = int(std::lround(box("sh-v", -100, 100, 10)));
    s.horizontal = int(std::lround(box("sh-h", -100, 100, 10)));
    s.opacity = int(std::lround(box("sh-op", 1, 100, 50)));
    s.blur = box("sh-blur", 0, 100, 5);
    s.color = doc::Rgba::FromRgb(shadowColor_);
    return s;
}

std::string AdjustDialogs::Values(const std::string& dialog) const
{
    // Every field's value in the dialog, in order (and the shadow colour).
    std::string out = dialog == "dlg-fx-shadow"   ? std::format("{:06x};", shadowColor_)
                    : dialog == "dlg-fx-cutout" ? std::format("{:06x};{:06x};", cutoutShadow_, cutoutInterior_)
                    : dialog == "dlg-fx-bevel" ? std::format("{};{:06x};", bevelShape_, bevelLight_)
                    : dialog == "dlg-fx-pagecurl" ? std::format("{};{:06x};{:06x};", curlCorner_, curlBack_, curlColor_)
                                                : std::string();
    for (const auto& [id, rgb] : artColors_)
        out += std::format("{:06x};", rgb);
    if (dialog == "dlg-fx-smoke")
        out += std::format("{};", smokeSeed_);
    if (dialog == "dlg-fx-clouds")
        out += std::format("{};", cloudSeed_);
    if (dialog == "dlg-fx-pshadow")
        for (const doc::PointF& p : psQuad_)
            out += std::format("{:.1f},{:.1f};", p.x, p.y);
    if (dialog == "dlg-fx-gglow") {
        out += std::format("{};", glowSeed_);
        for (const doc::GlowStop& g : glowStops_)
            out += std::format("{:.3f},{:08x};", g.position, (g.color.Rgb() << 8) | g.color.a);
    }
    if (dialog == "dlg-fx-bevadv") {
        out += std::format("{};", bevadvSeed_);
        for (const doc::ProfilePoint& p : bevadvProfile_)
            out += std::format("{:.3f},{:.3f}{};", p.x, p.y, p.sharp ? "s" : "");
    }
    if (dialog == "dlg-fx-user")
        out += UserShaderCode() + "\n;";
    Rml::Element* root = doc_->GetElementById(dialog);
    if (!root)
        return out;
    Rml::ElementList list;
    root->GetElementsByClassName(list, "numedit");
    for (Rml::Element* el : list)
        out += Attr(el, "value") + ";";
    root->GetElementsByTagName(list, "input");
    for (Rml::Element* el : list)
        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(el))
            out += input->GetValue() + (el->HasAttribute("checked") ? "*" : "") + ";";
    // Text boxes (the User Defined code is above).
    root->GetElementsByTagName(list, "textarea");
    for (Rml::Element* el : list)
        if (auto* area = rmlui_dynamic_cast<Rml::ElementFormControlTextArea*>(el); area && el->GetId() != "us-code")
            out += area->GetValue() + "\n;";
    root->GetElementsByTagName(list, "select");
    for (Rml::Element* el : list)
        if (el->GetId() == "ib-preset" || el->GetId() == "sb-preset" || el->GetId() == "li-preset" || el->GetId() == "us-preset") // the preset chooses the values; it is not one
            continue;
        else if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el))
            out += select->GetValue() + ";";
    if (dialog == "dlg-fx-lights") // all five lights, not just the one shown
        for (const doc::LightSource& l : lights_)
            out += std::format("{}{:06x},{},{},{},{},{},{},{},{};", l.on ? "+" : "-", l.color.Rgb(), l.intensity, l.direction, l.x, l.y, l.scale, l.cone,
                l.smoothness, l.asymmetry);
    if (dialog == "dlg-adj-mixer") // all channels' settings, not just the ones shown
        for (const doc::MixerChannel& m : {mixer_[0], mixer_[1], mixer_[2], mono_})
            out += std::format("{},{},{},{};", m.red, m.green, m.blue, m.constant);
    if (dialog == "dlg-adj-balance")
        for (const doc::BalanceRange& b : balance_)
            out += std::format("{},{},{};", b.cyanRed, b.magentaGreen, b.yellowBlue);
    if (dialog == "dlg-adj-levels")
        for (const doc::LevelsChannel& l : levels_)
            out += std::format("{},{},{},{},{};", l.inLow, l.gamma, l.inHigh, l.outLow, l.outHigh);
    if (dialog == "dlg-adj-curves")
        for (const doc::CurvePoints& c : curves_) {
            for (const auto& [x, y] : c)
                out += std::format("{},{} ", x, y);
            out += ";";
        }
    if (dialog == "dlg-adj-hsl")
        for (const doc::HslEdit& h : hsl_)
            out += std::format("{},{},{};", h.hue, h.saturation, h.lightness);
    return out;
}

void AdjustDialogs::ShowProof(const std::string& dialog)
{
    doc::AreaFn fn;
    if (!target_ || !Effect(dialog, fn))
        return;
    if (original_.empty())
        original_ = target_->Current().px;
    if (dialog == "dlg-fx-shadow")
        doc::DropShadowLayer(*target_, original_, ShadowSettings()); // outside the selection too
    else if (dialog == "dlg-fx-chisel")
        doc::ChiselLayer(*target_, original_, ChiselSettings()); // around the selection
    else if (dialog == "dlg-fx-cutout")
        doc::CutoutLayer(*target_, original_, CutoutSettings());
    else if (dialog == "dlg-fx-extrude")
        doc::ExtrudeLayer(*target_, original_, ExtrudeSettings()); // reaches outside the selection
    else if (dialog == "dlg-fx-bevadv")
        doc::BevelAdvancedLayer(*target_, original_, BevelAdvancedSettings());
    else if (dialog == "dlg-fx-gglow")
        doc::GradientGlowLayer(*target_, original_, GlowSettings()); // reaches outside the selection
    else if (dialog == "dlg-fx-glass")
        doc::GlassLayer(*target_, original_, GlassSettings()); // its shadow reaches outside the selection
    else if (dialog == "dlg-fx-pshadow")
        doc::PerspectiveShadowLayer(*target_, original_, ShadowBoxSettings());
    else if (dialog == "dlg-fx-smoke")
        doc::SmokeLayer(*target_, original_, SmokeSettings()); // reaches outside the selection
    else if (dialog == "dlg-fx-clouds")
        doc::CloudsLayer(*target_, original_, CloudSettings());
    else if (dialog == "dlg-fx-landscape")
        doc::LandscapeLayer(*target_, original_, LandscapeSettings());
    else if (dialog == "dlg-fx-wood")
        doc::WoodLayer(*target_, original_, WoodSettings());
    else if (dialog == "dlg-fx-bevel")
        bevelOuter_ ? doc::OuterBevelLayer(*target_, original_, BevelSettings()) : doc::InnerBevelLayer(*target_, original_, BevelSettings());
    else
        doc::FilterLayer(*target_, original_, fn, doc::Rgba::FromRgb(background_));
}

void AdjustDialogs::RestoreImage()
{
    if (!target_ || original_.empty())
        return;
    target_->Current().px = original_;
    target_->Invalidate(target_->EditArea());
    original_.clear();
}

void AdjustDialogs::Command(const std::string& dialog, const std::string& cmd)
{
    Rml::Element* root = doc_->GetElementById(dialog);
    if (!root)
        return;
    if (cmd == "adj.proof") {
        ShowProof(dialog);
    } else if (cmd == "adj.autoproof") {
        autoProof_ = !autoProof_;
        if (Rml::Element* eye = root->QuerySelector(".adj-eye"))
            eye->SetClass("on", autoProof_);
        if (autoProof_)
            ShowProof(dialog);
        else
            RestoreImage();
    } else if (cmd == "adj.wdseed") {
        if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("wd-seed")))
            b->SetValue(std::to_string(std::random_device{}() % 1000000u));
    } else if (cmd == "adj.pdcolors") {
        // Six different colours from the tartan palette (the original generator's).
        std::vector<unsigned> palette{0x000000, 0xD3D3D3, 0x5F9EA0, 0x000080, 0x008080, 0x6495ED, 0x40E0D0, 0x808000, 0xFFD700, 0x800000,
            0xFF8C00, 0xDC143C, 0xA52A2A, 0x006400, 0x228B22, 0x20B2AA, 0x800080, 0xC71585, 0xD8BFD8};
        std::shuffle(palette.begin(), palette.end(), std::mt19937(std::random_device{}()));
        for (int i = 0; i < 6; ++i)
            SetBoxColor(std::format("pd-c{}", i + 1), palette[size_t(i)]);
    } else if (cmd == "adj.pdseed") {
        if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("pd-seed")))
            b->SetValue(std::to_string(std::random_device{}() % 1000000u));
    } else if (cmd == "adj.lsseed") {
        if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ls-seed")))
            b->SetValue(std::to_string(std::random_device{}() % 1000000000u));
    } else if (cmd == "adj.cgseed") {
        cloudSeed_ = std::random_device{}() % 1000000u + 1;
    } else if (cmd == "adj.skseed") {
        smokeSeed_ = std::random_device{}() % 1000000u + 1;
    } else if (cmd == "adj.psbox") {
        psQuad_ = doc::DefaultShadowQuad(psBox_, psMode_);
    } else if (cmd == "adj.glseed") {
        glowSeed_ = std::random_device{}() % 1000000u + 1;
    } else if (cmd == "adj.gldelete") {
        if (glowSelected_ >= 0 && glowSelected_ < int(glowStops_.size()) && glowStops_.size() > 2) {
            glowStops_.erase(glowStops_.begin() + glowSelected_);
            glowSelected_ = std::min(glowSelected_, int(glowStops_.size()) - 1);
            ShowGlowStop();
        }
    } else if (cmd == "adj.glreverse") {
        std::reverse(glowStops_.begin(), glowStops_.end());
        for (doc::GlowStop& g : glowStops_)
            g.position = 1 - g.position;
        if (glowSelected_ >= 0)
            glowSelected_ = int(glowStops_.size()) - 1 - glowSelected_;
    } else if (cmd == "adj.bvseed") {
        bevadvSeed_ = std::random_device{}() % 1000000u + 1;
    } else if (cmd == "adj.bvdelete") {
        // The selected point, not the ends.
        if (bevadvSelected_ > 0 && bevadvSelected_ < int(bevadvProfile_.size()) - 1) {
            bevadvProfile_.erase(bevadvProfile_.begin() + bevadvSelected_);
            bevadvSelected_ = -1;
            ShowBevadvSelection();
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ba-profile"))) {
                list->SetValue("custom");
                bevadvProfileShown_ = "custom";
            }
        }
    } else if (cmd == "adj.newseed") {
        // A fresh random seed for the noise.
        if (auto* seed = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("cn-seed")))
            seed->SetValue(std::to_string(std::random_device{}() % 1000000000u));
    } else if (cmd.starts_with("adj.light") && dialog == "dlg-fx-lights") {
        StoreLight();
        lightShown_ = std::clamp(std::atoi(cmd.c_str() + 9), 0, 4);
        ShowLight();
    } else if (cmd.starts_with("adj.corner") && dialog == "dlg-fx-pagecurl") {
        SetCurlCorner(std::atoi(cmd.c_str() + 10));
    } else if (cmd == "adj.reset") {
        Rml::ElementList list;
        root->GetElementsByClassName(list, "numedit");
        for (Rml::Element* el : list)
            ToolOptions::SetNumEditNumber(el, std::atof(Attr(el, "default", "0").c_str()));
        if (dialog == "dlg-adj-mixer") {
            mixer_ = {doc::MixerChannel{100, 0, 0, 0}, {0, 100, 0, 0}, {0, 0, 100, 0}};
            mono_ = {100, 0, 0, 0};
            mixerMono_ = false;
            if (Rml::Element* mono = doc_->GetElementById("cm-mono"))
                mono->RemoveAttribute("checked");
            ShowMixerFields(mixer_[size_t(std::max(0, mixerShown_))]);
        }
        root->GetElementsByClassName(list, "trackbar");
        for (Rml::Element* el : list)
            if (el->HasAttribute("default"))
                el->SetAttribute("value", Attr(el, "default"));
        auto first = [&](const char* id) {
            if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id)))
                select->SetSelection(0);
        };
        auto check = [&](const char* id, bool on) {
            if (Rml::Element* el = doc_->GetElementById(id)) {
                if (on)
                    el->SetAttribute("checked", "");
                else
                    el->RemoveAttribute("checked");
            }
        };
        if (dialog == "dlg-adj-gamma")
            check("gm-link", true);
        if (dialog == "dlg-fx-plaid")
            check("pd-twill", true);
        if (dialog == "dlg-fx-qr") {
            check("qr-fit", true);
            check("qr-transparent", false);
            if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("qr-ecc")))
                select->SetSelection(1);
        }
        // Boxes that say their default (angles beside a dial), and the Artistic colours in this dialog.
        root->GetElementsByTagName(list, "input");
        for (Rml::Element* el : list)
            if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(el); box && el->HasAttribute("default"))
                box->SetValue(Attr(el, "default"));
        for (const auto& [id, rgb] : ArtColorDefaults())
            for (Rml::Element* el = doc_->GetElementById(id); el; el = el->GetParentNode())
                if (el == root) {
                    SetBoxColor(id, rgb);
                    break;
                }
        if (dialog == "dlg-fx-chrome")
            check("cr-orig", false);
        if (dialog == "dlg-fx-feedback")
            check("fb-ell", false);
        if (dialog == "dlg-fx-blinds") {
            check("bl-horiz", true);
            check("bl-light", true);
        }
        check("ma-sym", true);
        check("mg-sym", true);
        if (dialog == "dlg-fx-weave")
            check("we-fill", true);
        if (dialog == "dlg-fx-tiles")
            first("ti-shape");
        // Radio groups back to their first-checked button (as the markup has it), and the Enhance Photo boxes.
        auto radioReset = [&](const std::string& name, int count, int on) {
            for (int i = 0; i < count; ++i)
                check((name + "-" + std::to_string(i)).c_str(), i == on);
        };
        if (dialog == "dlg-fx-user")
            LoadUserShaderList("Template");
        if (dialog == "dlg-fx-wood") {
            check("wd-tile", false);
            ApplyWoodPreset(0);
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("wd-preset")))
                list->SetValue("0");
            woodPreset_ = "0";
        }
        if (dialog == "dlg-fx-landscape")
            for (const char* id : {"ls-stars", "ls-suns", "ls-meteors", "ls-mountains"})
                check(id, true);
        if (dialog == "dlg-fx-smoke") {
            ApplySmokePreset(0);
            smokeSeed_ = 1;
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("sk-preset")))
                list->SetValue("0");
            smokePreset_ = "0";
        }
        if (dialog == "dlg-fx-pshadow") {
            ApplyShadowPreset(0);
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ps-preset")))
                list->SetValue("0");
            psPreset_ = "0";
        }
        if (dialog == "dlg-fx-glass") {
            ApplyGlassPreset(0); // Aqua is the default
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gs-preset")))
                list->SetValue("0");
            glassPreset_ = "0";
        }
        if (dialog == "dlg-fx-gglow") {
            radioReset("gl-type", 3, 0);
            check("gl-keep", true);
            first("gl-blend");
            glowStops_ = doc::GradientGlowSettings{}.stops;
            glowSeed_ = 1;
            glowSelected_ = 0;
            ShowGlowStop();
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gl-preset")))
                list->SetValue("0");
            glowPreset_ = "0";
        }
        if (dialog == "dlg-fx-bevadv") {
            radioReset("ba-place", 2, 0);
            check("ba-interior", false);
            first("ba-surface");
            bevadvProfile_ = doc::BevelProfile(0);
            bevadvSelected_ = -1;
            bevadvSeed_ = 1;
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ba-profile")))
                list->SetValue("0");
            bevadvProfileShown_ = "0";
            ShowBevadvSelection();
        }
        if (dialog == "dlg-fx-extrude") {
            radioReset("ex-sides", 3, 0);
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ex-preset")))
                list->SetValue("custom");
            extrudePreset_ = "custom";
        }
        if (dialog == "dlg-fx-autobalance")
            check("ab-cast", false);
        if (dialog == "dlg-fx-autocontrast") {
            radioReset("ac-bias", 3, 1);
            radioReset("ac-strength", 2, 0);
            radioReset("ac-look", 3, 1);
        }
        if (dialog == "dlg-fx-autosat") {
            radioReset("as-bias", 3, 1);
            radioReset("as-strength", 3, 1);
            check("as-skin", false);
        }
        if (dialog == "dlg-fx-deinterlace")
            radioReset("di-lines", 2, 0);
        if (dialog == "dlg-fx-jpeg")
            radioReset("jp-strength", 4, 1);
        if (dialog == "dlg-fx-scratches") {
            radioReset("sr-strength", 3, 1);
            check("sr-dark", true);
            check("sr-light", false);
        }
        if (dialog == "dlg-fx-sunburst" || dialog == "dlg-fx-lights") {
            ApplyIllumPreset(dialog, "default");
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(dialog == "dlg-fx-lights" ? "li-preset" : "sb-preset")))
                list->SetValue("default");
            illumPreset_ = "default";
            illumPresetValues_.clear();
        }
        if (dialog == "dlg-fx-shadow" || dialog == "dlg-fx-pattern") {
            static const std::pair<const char*, const char*> defaults[] = {{"sh-v", "10"}, {"sh-h", "10"}, {"sh-op", "50"}, {"sh-blur", "5.0"}, {"pg-size", "16"}, {"pg-angle", "0"}, {"mb-angle", "0"}, {"mb-int", "10"}, {"ch-amount", "50"}, {"cv-amount", "50"}, {"ph-amount", "20"}, {"pv-amount", "20"}, {"pn-amount", "50"}, {"pu-amount", "50"}, {"pxl-w", "10"}, {"pxl-h", "10"}, {"rp-amp", "10"}, {"rp-len", "40"}, {"rp-cx", "50"}, {"rp-cy", "50"}, {"sk-h", "25"}, {"sk-v", "0"}, {"tw-deg", "180"}, {"wv-ax", "20"}, {"wv-lx", "50"}, {"wv-ay", "20"}, {"wv-ly", "50"}, {"wd-str", "10"}, {"ss-amount", "50"}};
            if (dialog == "dlg-fx-shadow")
                SetShadowColor(0x000000);
            for (const char* id : {"pg-type"})
                if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id)))
                    select->SetSelection(0);
            for (const auto& [id, value] : defaults)
                if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id)))
                    b->SetValue(value);
        }
        if (dialog == "dlg-fx-gaussian")
            if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gb-radius")))
                box->SetValue("1.00");
        if (dialog == "dlg-fx-bevel") {
            ShowBevel(doc::BevelSettings{});
            presetApplied_ = false;
        }
        if (dialog == "dlg-adj-dither") {
            if (auto* d = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("dt-dither")))
                d->SetSelection(1);
            if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("dt-strength")))
                b->SetValue("100");
            check("dt-serpentine", true);
        }
        if (dialog == "dlg-fx-cutout") {
            SetBoxColor("co-shadow", 0x000000);
            SetBoxColor("co-interior", 0xFFFFFF);
            check("co-fill", true);
            for (const auto& [id, value] : {std::pair{"co-v", "10"}, {"co-h", "10"}, {"co-op", "50"}, {"co-blur", "5.0"}})
                if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id)))
                    b->SetValue(value);
        }
        if (dialog == "dlg-fx-chisel") {
            check("ch-transparent", false);
            check("ch-background", true);
        }
        if (dialog == "dlg-fx-buttonize") {
            check("bz-solid", false);
            check("bz-transparent", true);
        }
        if (dialog == "dlg-adj-hms") {
            check("hm-linear", true);
            check("hm-dynamic", false);
        }
        if (dialog == "dlg-adj-levels") {
            levels_ = {};
            first("lv-channel");
            levelsShown_ = -1;
        }
        if (dialog == "dlg-adj-curves") {
            curves_ = {};
            first("cv-channel");
            curvesShown_ = -1;
        }
        if (dialog == "dlg-adj-hsl") {
            hsl_ = {};
            first("hs-edit");
            check("hs-colorize", false);
            hslShown_ = -1;
        }
        if (dialog == "dlg-adj-balance") {
            balance_ = {};
            for (const char* id : {"cb-shadows", "cb-highlights"})
                if (Rml::Element* el = doc_->GetElementById(id))
                    el->RemoveAttribute("checked");
            if (Rml::Element* el = doc_->GetElementById("cb-midtones"))
                el->SetAttribute("checked", "");
            if (Rml::Element* el = doc_->GetElementById("cb-lum"))
                el->SetAttribute("checked", "");
            balanceShown_ = -1;
            SyncBalance();
        }
    }
}

std::string AdjustDialogs::Apply(const std::string& dialog)
{
    doc::AreaFn fn;
    // User Defined with code that does not compile: nothing to do.
    if (!target_ || !Effect(dialog, fn) || (dialog == "dlg-fx-user" && !userError_.empty())) {
        RestoreImage();
        return {};
    }
    // From the image as it was, so the undo step holds the real before.
    RestoreImage();
    const std::vector<doc::Rgba> before = target_->Current().px;
    target_->BeginEdit();
    const doc::IRect changed = dialog == "dlg-fx-shadow" ? doc::DropShadowLayer(*target_, before, ShadowSettings())
                             : dialog == "dlg-fx-chisel" ? doc::ChiselLayer(*target_, before, ChiselSettings())
                             : dialog == "dlg-fx-cutout" ? doc::CutoutLayer(*target_, before, CutoutSettings())
                             : dialog == "dlg-fx-extrude" ? doc::ExtrudeLayer(*target_, before, ExtrudeSettings())
                             : dialog == "dlg-fx-bevadv" ? doc::BevelAdvancedLayer(*target_, before, BevelAdvancedSettings())
                             : dialog == "dlg-fx-gglow" ? doc::GradientGlowLayer(*target_, before, GlowSettings())
                             : dialog == "dlg-fx-glass" ? doc::GlassLayer(*target_, before, GlassSettings())
                             : dialog == "dlg-fx-pshadow" ? doc::PerspectiveShadowLayer(*target_, before, ShadowBoxSettings())
                             : dialog == "dlg-fx-smoke" ? doc::SmokeLayer(*target_, before, SmokeSettings())
                             : dialog == "dlg-fx-clouds" ? doc::CloudsLayer(*target_, before, CloudSettings())
                             : dialog == "dlg-fx-landscape" ? doc::LandscapeLayer(*target_, before, LandscapeSettings())
                             : dialog == "dlg-fx-wood" ? doc::WoodLayer(*target_, before, WoodSettings())
                             : dialog == "dlg-fx-bevel" ? (bevelOuter_ ? doc::OuterBevelLayer(*target_, before, BevelSettings())
                                                                       : doc::InnerBevelLayer(*target_, before, BevelSettings()))
                                                         : doc::FilterLayer(*target_, before, fn, doc::Rgba::FromRgb(background_));
    static const std::map<std::string, std::string> names{{"dlg-adj-brightness", "Brightness/Contrast"},
        {"dlg-adj-mixer", "Channel Mixer"}, {"dlg-adj-balance", "Color Balance"}, {"dlg-adj-curves", "Curves"}, {"dlg-adj-gamma", "Gamma Correction"},
        {"dlg-adj-hms", "Highlight/Midtone/Shadow"}, {"dlg-adj-hsl", "Hue/Saturation/Lightness"}, {"dlg-adj-huemap", "Hue Map"},
        {"dlg-adj-levels", "Levels"}, {"dlg-adj-rgb", "Red/Green/Blue"}, {"dlg-adj-threshold", "Threshold"},
        {"dlg-adj-colorize", "Colorize"}, {"dlg-adj-posterize", "Posterize"}, {"dlg-adj-solarize", "Solarize"},
        {"dlg-fx-gaussian", "Gaussian Blur"}, {"dlg-fx-motion", "Motion Blur"}, {"dlg-fx-average", "Average"}, {"dlg-fx-addnoise", "Add Noise"}, {"dlg-fx-cylh", "Cylinder - Horizontal"}, {"dlg-fx-cylv", "Cylinder - Vertical"}, {"dlg-fx-persph", "Perspective - Horizontal"}, {"dlg-fx-perspv", "Perspective - Vertical"}, {"dlg-fx-pinch", "Pinch"}, {"dlg-fx-punch", "Punch"}, {"dlg-fx-curlyqs", "CurlyQs"}, {"dlg-fx-pixelate", "Pixelate"}, {"dlg-fx-ripple", "Ripple"}, {"dlg-fx-skew", "Skew"}, {"dlg-fx-halo", "Spiky Halo"}, {"dlg-fx-twirl", "Twirl"}, {"dlg-fx-warp", "Warp"}, {"dlg-fx-wave", "Wave"}, {"dlg-fx-wind", "Wind"},  {"dlg-fx-pagecurl", "Page Curl"},  {"dlg-fx-edgesmooth", "Edge Preserving Smooth"}, {"dlg-fx-median", "Median Filter"}, {"dlg-fx-colornoise", "Reduce Color Noise"}, {"dlg-fx-filmgrain", "Film Grain"}, {"dlg-fx-saltpepper", "Salt and Pepper Filter"}, {"dlg-fx-texturesmooth", "Texture Preserving Smooth"}, {"dlg-fx-unsharp", "Unsharp Mask"}, {"dlg-fx-smart", "Smart Sharpen"}, {"dlg-fx-deblur", "Deblur"}, {"dlg-fx-aged", "Aged Newspaper"}, {"dlg-fx-sepia", "Sepia Toning"}, {"dlg-fx-blackpencil", "Black Pencil"}, {"dlg-fx-charcoal", "Charcoal"}, {"dlg-fx-chalk", "Colored Chalk"}, {"dlg-fx-cpencil", "Colored Pencil"}, {"dlg-fx-neon", "Neon Glow"}, {"dlg-fx-glowing", "Glowing Edges"}, {"dlg-fx-chrome", "Chrome"}, {"dlg-fx-colorededges", "Colored Edges"}, {"dlg-fx-pencil", "Pencil"}, {"dlg-fx-foil", "Colored Foil"}, {"dlg-fx-contours", "Contours"}, {"dlg-fx-enamel", "Enamel"}, {"dlg-fx-topography", "Topography"}, {"dlg-fx-brush", "Brush Strokes"}, {"dlg-fx-autobalance", "Automatic Color Balance"}, {"dlg-fx-autocontrast", "Automatic Contrast Enhancement"}, {"dlg-fx-autosat", "Automatic Saturation Enhancement"}, {"dlg-fx-deinterlace", "Deinterlace"}, {"dlg-fx-jpeg", "JPEG Artifact Removal"}, {"dlg-fx-moire", "Moire Pattern Removal"}, {"dlg-fx-scratches", "Automatic Small Scratch Removal"}, {"dlg-fx-clarify", "Clarify"}, {"dlg-fx-fade", "Fade Correction"}, {"dlg-fx-blinds", "Blinds"}, {"dlg-fx-leather", "Fine Leather"}, {"dlg-fx-fur", "Fur"}, {"dlg-fx-mosaica", "Mosaic - Antique"}, {"dlg-fx-mosaicg", "Mosaic - Glass"}, {"dlg-fx-stone", "Polished Stone"}, {"dlg-fx-rough", "Rough Leather"}, {"dlg-fx-sand", "Sandstone"}, {"dlg-fx-sculpture", "Sculpture"}, {"dlg-fx-plastic", "Soft Plastic"}, {"dlg-fx-straw", "Straw-wall"}, {"dlg-fx-texture", "Texture"}, {"dlg-fx-tiles", "Tiles"}, {"dlg-fx-weave", "Weave"}, {"dlg-fx-feedback", "Feedback"}, {"dlg-fx-kaleido", "Kaleidoscope"}, {"dlg-fx-reflpattern", "Pattern"}, {"dlg-fx-rotmirror", "Rotating Mirror"}, {"dlg-fx-sunburst", "Sunburst"}, {"dlg-fx-lights", "Lights"}, {"dlg-fx-shadow", "Drop Shadow"}, {"dlg-fx-extrude", "Extrude"}, {"dlg-fx-bevadv", "Bevel Advanced"}, {"dlg-fx-gglow", "Gradient Glow"}, {"dlg-fx-glass", "Glass"}, {"dlg-fx-pshadow", "Perspective Shadow"}, {"dlg-fx-smoke", "Smoke"}, {"dlg-fx-clouds", "Cloud Generator"}, {"dlg-fx-landscape", "Landscape Generator"}, {"dlg-fx-wood", "Wood"}, {"dlg-fx-buttonize", "Buttonize"}, {"dlg-fx-chisel", "Chisel"}, {"dlg-fx-cutout", "Cutout"}, {"dlg-fx-bevel", "Inner Bevel"}, {"dlg-fx-pattern", "Pattern Generator"}, {"dlg-fx-plaid", "Plaid Generator"}, {"dlg-fx-qr", "QR Code"}, {"dlg-adj-dither", "Dither to Palette"}};
    const auto it = names.find(dialog);
    const std::string name = dialog == "dlg-fx-bevel" && bevelOuter_ ? "Outer Bevel" : it == names.end() ? "Adjust" : it->second;
    target_->EndEdit(name, changed);
    if (dialog == "dlg-fx-bevel")
        Db().Set(BevelLastKey(), BevelText(BevelSettings(), ';'));
    if (dialog == "dlg-adj-dither")
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(dialog == "dlg-adj-dither" ? "dt-palette" : "rc-palette")))
            if (const int i = std::atoi(list->GetValue().c_str()); i >= 0 && i < int(palettes_.size()))
                Db().Set("dither.palette", palettes_[size_t(i)].first);
    target_ = nullptr;
    return name;
}

void AdjustDialogs::Cancel()
{
    RestoreImage();
    target_ = nullptr;
}

void AdjustDialogs::DrawPreview(NVGcontext* vg, Rml::Element* el, const Rect& r)
{
    FillChecker(vg, r.x, r.y, r.w, r.h, 8, r.x, r.y);
    if (preview_.empty())
        return;
    // The right preview shows the adjusted pixels once there are some.
    const bool result = Attr(el, "side") == "result" && !result_.empty();
    int& image = result ? resultImage_ : previewImage_;
    bool& dirty = result ? resultDirty_ : previewDirty_;
    if (dirty || !image) {
        if (image)
            nvgDeleteImage(vg, image);
        // Crisp pixels zoomed in, smooth zoomed out.
        image = nvgCreateImageRGBA(vg, previewW_, previewH_, viewZoom_ >= 1 ? NVG_IMAGE_NEAREST : 0,
            reinterpret_cast<const unsigned char*>((result ? result_ : preview_).data()));
        dirty = false;
    }
    const int previewImage = image;
    // Centred at the view's zoom, clipped to the box.
    const float zoom = whole_ ? 1.f : viewZoom_, w = float(previewW_) * zoom, h = float(previewH_) * zoom;
    const float x = std::round(r.x + (r.w - w) / 2), y = std::round(r.y + (r.h - h) / 2);
    nvgSave(vg);
    nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, x, y, w, h, 0, previewImage, 1));
    nvgFill(vg);
    nvgRestore(vg);
}

void AdjustDialogs::RegisterPainters(NvgRenderer& renderer)
{
    renderer.SetPainter("adj-preview", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) { DrawPreview(vg, el, r); });
    // A bevel shape: its profile in black on white, the edge at the left and the inside to the right.
    renderer.SetPainter("bevel-shape", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const int shape = el->GetAttribute<int>("shape", 0);
        const float m = std::round(r.w * 0.12f), x0 = std::round(r.x) + m, y0 = std::round(r.y) + m;
        const float w = std::round(r.w) - 2 * m, h = std::round(r.h) - 2 * m;
        nvgBeginPath(vg);
        nvgMoveTo(vg, x0, y0 + h);
        for (int i = 0; i <= 64; ++i) {
            const double t = i / 64.0;
            nvgLineTo(vg, x0 + float(t) * w, y0 + h - float(doc::BevelProfile(shape, t)) * h);
        }
        nvgLineTo(vg, x0 + w, y0 + h);
        nvgClosePath(vg);
        nvgFillColor(vg, nvgRGB(0, 0, 0));
        nvgFill(vg);
    });
    // The light's angle: a sunken dial with a hand towards the light (degrees clockwise from the top).
    renderer.SetPainter("bevel-dial", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const float cx = std::round(r.x + r.w / 2) + 0.5f, cy = std::round(r.y + r.h / 2) + 0.5f, rad = std::min(r.w, r.h) / 2 - 2;
        auto rgb = [](unsigned c) { return nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)); };
        nvgBeginPath(vg);
        nvgArc(vg, cx, cy, rad, std::numbers::pi_v<float> * 0.75f, std::numbers::pi_v<float> * 1.75f, NVG_CW);
        nvgStrokeColor(vg, rgb(NvgRenderer::kShadow));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgArc(vg, cx, cy, rad, std::numbers::pi_v<float> * 1.75f, std::numbers::pi_v<float> * 2.75f, NVG_CW);
        nvgStrokeColor(vg, rgb(NvgRenderer::kHighlight));
        nvgStroke(vg);
        const float a = float(std::atof(el->GetAttribute<Rml::String>("angle", "315").c_str())) * std::numbers::pi_v<float> / 180;
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx, cy);
        nvgLineTo(vg, cx + std::sin(a) * (rad - 4), cy - std::cos(a) * (rad - 4));
        nvgStrokeColor(vg, rgb(scheme::Color("text")));
        nvgStrokeWidth(vg, 2);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx + std::sin(a) * (rad - 4), cy - std::cos(a) * (rad - 4), 3);
        nvgFillColor(vg, rgb(scheme::Color("text")));
        nvgFill(vg);
    });

    // Perspective Shadow: the left preview with the shadow's box over it: its outline (the base, where the shape's
    // bottom goes, thicker) and handles at the corners and the sides' middles.
    renderer.SetPainter("pshadow-editor", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        DrawPreview(vg, el, r);
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
        doc::PointF p[4];
        const doc::Quad shown = ShownShadowQuad();
        for (int i = 0; i < 4; ++i)
            p[i] = ShadowToScreen(shown[size_t(i)]);
        auto outline = [&](NVGcolor color, float width) {
            nvgBeginPath(vg);
            for (int i = 0; i < 4; ++i)
                i == 0 ? nvgMoveTo(vg, p[i].x, p[i].y) : nvgLineTo(vg, p[i].x, p[i].y);
            nvgClosePath(vg);
            nvgStrokeColor(vg, color);
            nvgStrokeWidth(vg, width);
            nvgStroke(vg);
        };
        outline(nvgRGBA(255, 255, 255, 200), 3);
        outline(nvgRGB(0, 0, 0), 1);
        nvgBeginPath(vg);
        nvgMoveTo(vg, p[3].x, p[3].y);
        nvgLineTo(vg, p[2].x, p[2].y);
        nvgStrokeColor(vg, nvgRGB(0xD0, 0x20, 0x20));
        nvgStrokeWidth(vg, 2);
        nvgStroke(vg);
        nvgBeginPath(vg);
        auto handle = [&](doc::PointF c) { nvgRect(vg, std::floor(c.x) - 2.5f, std::floor(c.y) - 2.5f, 6, 6); };
        for (int i = 0; i < 4; ++i) {
            handle(p[i]);
            handle({(p[i].x + p[(i + 1) % 4].x) / 2, (p[i].y + p[(i + 1) % 4].y) / 2});
        }
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        nvgRestore(vg);
    });

    // Gradient Glow bar: the gradient over a checkerboard, its stops as small pointers under it (the selected one red,
    // dragged away: hollow, as it will be deleted).
    renderer.SetPainter("glow-gradient", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        auto rgb = [](unsigned c) { return nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)); };
        constexpr float kPad = 6, kBar = 24;
        const float x0 = std::round(r.x) + kPad, y0 = std::round(r.y) + 1, iw = std::round(r.w) - 2 * kPad;
        for (int cy = 0; cy < 3; ++cy)
            for (int cx = 0; cx * 8 < int(iw); ++cx) {
                nvgBeginPath(vg);
                nvgRect(vg, x0 + float(cx * 8), y0 + float(cy * 8), std::min(8.f, iw - float(cx * 8)), 8);
                nvgFillColor(vg, (cx + cy) % 2 ? nvgRGB(0xC0, 0xC0, 0xC0) : nvgRGB(0xFF, 0xFF, 0xFF));
                nvgFill(vg);
            }
        for (int i = 0; i < int(iw); ++i) {
            const doc::Rgba c = doc::EvaluateGlow(glowStops_, float(i) / std::max(1.f, iw - 1));
            nvgBeginPath(vg);
            nvgRect(vg, x0 + float(i), y0, 1, kBar);
            nvgFillColor(vg, nvgRGBA(c.r, c.g, c.b, c.a));
            nvgFill(vg);
        }
        nvgBeginPath(vg);
        nvgRect(vg, x0 - 0.5f, y0 - 0.5f, iw + 1, kBar + 1);
        nvgStrokeColor(vg, rgb(NvgRenderer::kShadow));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        for (size_t i = 0; i < glowStops_.size(); ++i) {
            const doc::GlowStop& g = glowStops_[i];
            const bool sel = int(i) == glowSelected_;
            const float px = std::round(x0 + g.position * (iw - 1)) + 0.5f, py = y0 + kBar + 2;
            nvgBeginPath(vg);
            nvgMoveTo(vg, px, py);
            nvgLineTo(vg, px + 6, py + 9);
            nvgLineTo(vg, px + 6, py + 20);
            nvgLineTo(vg, px - 6, py + 20);
            nvgLineTo(vg, px - 6, py + 9);
            nvgClosePath(vg);
            nvgFillColor(vg, sel && glowOut_ ? nvgRGB(0xFF, 0xFF, 0xFF) : nvgRGB(g.color.r, g.color.g, g.color.b));
            nvgFill(vg);
            nvgStrokeColor(vg, sel ? nvgRGB(0xD0, 0x20, 0x20) : nvgRGB(0, 0, 0));
            nvgStrokeWidth(vg, sel ? 2.f : 1.f);
            nvgStroke(vg);
        }
    });

    // Bevel Advanced profile editor: the cross-section's curve and its points (the selected one filled).
    renderer.SetPainter("bevel-profile", [this](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        auto rgb = [](unsigned c) { return nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)); };
        const float x0 = std::round(r.x) + 0.5f, y0 = std::round(r.y) + 0.5f, w = std::round(r.w) - 1, h = std::round(r.h) - 1;
        nvgBeginPath(vg);
        nvgRect(vg, x0, y0, w, h);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        nvgStrokeColor(vg, rgb(NvgRenderer::kShadow));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        constexpr float kPad = 6;
        const float iw = w - 2 * kPad, ih = h - 2 * kPad;
        nvgBeginPath(vg);
        for (int i = 1; i < 4; ++i) {
            nvgMoveTo(vg, x0 + kPad, y0 + kPad + ih * float(i) / 4);
            nvgLineTo(vg, x0 + kPad + iw, y0 + kPad + ih * float(i) / 4);
        }
        nvgStrokeColor(vg, nvgRGB(0xE4, 0xE4, 0xE4));
        nvgStroke(vg);
        nvgBeginPath(vg);
        for (int i = 0; i <= int(iw); ++i) {
            const float u = float(i) / iw, v = doc::EvaluateProfile(bevadvProfile_, u);
            const float px = x0 + kPad + float(i), py = y0 + kPad + (1 - v) * ih;
            i == 0 ? nvgMoveTo(vg, px, py) : nvgLineTo(vg, px, py);
        }
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1.5f);
        nvgStroke(vg);
        for (size_t i = 0; i < bevadvProfile_.size(); ++i) {
            const doc::ProfilePoint& q = bevadvProfile_[i];
            const float px = x0 + kPad + q.x * iw, py = y0 + kPad + (1 - q.y) * ih, half = int(i) == bevadvSelected_ ? 4.f : 2.5f;
            nvgBeginPath(vg);
            nvgRect(vg, px - half, py - half, half * 2, half * 2);
            nvgFillColor(vg, int(i) == bevadvSelected_ ? nvgRGB(0xB0, 0x30, 0x30) : nvgRGB(0, 0, 0));
            nvgFill(vg);
        }
    });

    // Extrude pad: a sunken square with a ring at max-depth; an arrow from the middle to where the extrusion reaches,
    // a little square for the shape at its start.
    renderer.SetPainter("extrude-pad", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        auto rgb = [](unsigned c) { return nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)); };
        const float x0 = std::round(r.x) + 0.5f, y0 = std::round(r.y) + 0.5f, w = std::round(r.w) - 1, h = std::round(r.h) - 1;
        nvgBeginPath(vg);
        nvgRect(vg, x0, y0, w, h);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        nvgStrokeColor(vg, rgb(NvgRenderer::kShadow));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        const float cx = x0 + w / 2, cy = y0 + h / 2, radius = std::min(w, h) / 2 - 6;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, radius);
        nvgMoveTo(vg, cx - radius, cy);
        nvgLineTo(vg, cx + radius, cy);
        nvgMoveTo(vg, cx, cy - radius);
        nvgLineTo(vg, cx, cy + radius);
        nvgStrokeColor(vg, nvgRGB(0xC8, 0xC8, 0xC8));
        nvgStroke(vg);
        const float a = float(el->GetAttribute<int>("angle", 45)) * std::numbers::pi_v<float> / 180;
        const float k = std::min(1.f, float(el->GetAttribute<int>("depth", 40)) / std::max(1.f, FloatAttr(el, "max-depth", 300)));
        const float ex = cx + std::sin(a) * radius * k, ey = cy - std::cos(a) * radius * k;
        nvgBeginPath(vg);
        nvgRect(vg, cx - 6, cy - 6, 12, 12);
        nvgFillColor(vg, rgb(scheme::Color("text")));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx, cy);
        nvgLineTo(vg, ex, ey);
        nvgStrokeColor(vg, nvgRGB(0xB0, 0x30, 0x30));
        nvgStrokeWidth(vg, 2);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, ex, ey, 4);
        nvgFillColor(vg, nvgRGB(0xB0, 0x30, 0x30));
        nvgFill(vg);
    });

    // Trackbar: ticks on one side (attr ticks = how many, side = "before"/"after"), the channel and the thumb.
    renderer.SetPainter("trackbar", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const bool vertical = Vertical(el), before = Attr(el, "side", "before") == "before";
        const int ticks = std::max(0, int(FloatAttr(el, "ticks", 0)));
        const float len = vertical ? r.h : r.w, start = (vertical ? r.y : r.x) + kThumbMargin, travel = len - 2 * kThumbMargin;
        const float across = vertical ? r.w : r.h, a0 = vertical ? r.x : r.y;
        // Ticks sit in the outer 4 pixels on their side; the channel through the middle of the rest.
        for (int i = 0; i < ticks; ++i) {
            const float p = std::round(start + travel * (ticks > 1 ? float(i) / float(ticks - 1) : 0.5f));
            const float t = before ? a0 + 1 : a0 + across - 4;
            if (vertical)
                Fill(vg, t, p, 3, 1, 0x000000);
            else
                Fill(vg, p, t, 1, 3, 0x000000);
        }
        const float mid = std::round(a0 + (before ? across / 2 + 4 : across / 2 - 4));
        if (vertical)
            DrawChannel(vg, mid - 2, r.y + 2, mid + 2, r.Bottom() - 2);
        else
            DrawChannel(vg, r.x + 2, mid - 2, r.Right() - 2, mid + 2);
        const float pos = start + travel * TrackFraction(el);
        if (vertical)
            DrawThumb(vg, mid, pos, true, before);
        else
            DrawThumb(vg, pos, mid, false, before);
    });

    // Curves graph: white, a 4 x 4 grid and the curve through its points (attr points = "x,y x,y ..." in 0..255;
    // attr selected = the chosen point, drawn filled).
    renderer.SetPainter("curve-graph", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        Fill(vg, r.x, r.y, r.w, r.h, 0xFFFFFF);
        for (int i = 1; i < 4; ++i) {
            Fill(vg, std::round(r.x + r.w * i / 4), r.y, 1, r.h, 0x000000);
            Fill(vg, r.x, std::round(r.y + r.h * i / 4), r.w, 1, 0x000000);
        }
        const std::vector<float> n = Numbers(Attr(el, "points", "0,0 255,255"));
        doc::CurvePoints pts;
        for (size_t i = 0; i + 1 < n.size(); i += 2)
            pts.push_back({int(n[i]), int(n[i + 1])});
        auto at = [&](float x, float y) { return std::pair{r.x + x / 255.f * (r.w - 1), r.Bottom() - 1 - y / 255.f * (r.h - 1)}; };
        // The curve dotted in red: every other step along it.
        const doc::Lut lut = doc::CurveLut(pts);
        auto prev = at(0, lut[0]);
        float travelled = 0;
        for (int i = 1; i < 256; ++i) {
            const auto next = at(float(i), lut[size_t(i)]);
            const float len = std::hypot(next.first - prev.first, next.second - prev.second);
            for (float t = 0; t < len; t += 1) {
                if (int(travelled + t) % 2 == 0)
                    Fill(vg, std::round(prev.first + (next.first - prev.first) * t / len), std::round(prev.second + (next.second - prev.second) * t / len),
                        1, 1, 0xFF0000);
            }
            travelled += len;
            prev = next;
        }
        const int selected = int(FloatAttr(el, "selected", -1));
        for (size_t i = 0; i < pts.size(); ++i) {
            const auto [x, y] = at(float(pts[i].first), float(pts[i].second));
            nvgBeginPath(vg);
            nvgRect(vg, std::round(x) - 2.5f, std::round(y) - 2.5f, 5, 5);
            nvgFillColor(vg, Rgb(int(i) == selected ? 0x000000 : 0xFFFFFF));
            nvgFill(vg);
            nvgStrokeColor(vg, Rgb(0x000000));
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
        }
    });

    // Levels "Result": the grey ramp through the levels being set.
    renderer.SetPainter("lut-ramp", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        for (int x = 0; x < int(r.w); ++x) {
            const int level = levelsRamp_[size_t(std::clamp(int(x * 255 / std::max(1.f, r.w - 1)), 0, 255))];
            Fill(vg, r.x + float(x), r.y, 1, r.h, unsigned(level) * 0x010101u);
        }
    });

    // Gamma graph: black, the response curve in white (attr gamma).
    renderer.SetPainter("gamma-graph", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        Fill(vg, r.x, r.y, r.w, r.h, 0x000000);
        const float gamma = std::max(0.01f, FloatAttr(el, "gamma", 1));
        nvgBeginPath(vg);
        for (int i = 0; i <= 64; ++i) {
            const float t = i / 64.f, v = std::pow(t, 1 / gamma);
            const float x = r.x + 1 + t * (r.w - 2), y = r.Bottom() - 1 - v * (r.h - 2);
            if (i == 0)
                nvgMoveTo(vg, x, y);
            else
                nvgLineTo(vg, x, y);
        }
        nvgStrokeColor(vg, Rgb(0xFFFFFF));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    });

    // Levels slider: a line with quarter ticks and diamond markers (attr markers = values 0..255;
    // the first is black, the last white, any between grey).
    renderer.SetPainter("levels-bar", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const float x0 = r.x + 5, x1 = r.Right() - 6, cy = std::round(r.y + r.h / 2);
        Fill(vg, x0, cy, x1 - x0, 1, 0x000000);
        for (int i = 1; i < 4; ++i)
            Fill(vg, std::round(x0 + (x1 - x0) * i / 4), cy - 3, 1, 3, 0x000000);
        const std::vector<float> m = Numbers(Attr(el, "markers", "0 255"));
        for (size_t i = 0; i < m.size(); ++i)
            DrawDiamond(vg, x0 + m[i] / 255.f * (x1 - x0), cy, i == 0 ? 0x000000 : i + 1 == m.size() ? 0xFFFFFF : 0x808080);
    });

    // Black to white ramp: left to right, or white on top for ramp="v".
    renderer.SetPainter("ramp", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const bool v = Attr(el, "ramp") == "v";
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, r.w, r.h);
        nvgFillPaint(vg, v ? nvgLinearGradient(vg, r.x, r.y, r.x, r.Bottom(), Rgb(0xFFFFFF), Rgb(0x000000))
                           : nvgLinearGradient(vg, r.x, r.y, r.Right(), r.y, Rgb(0x000000), Rgb(0xFFFFFF)));
        nvgFill(vg);
    });

    // Hue/Saturation/Lightness wheel: three hue rings round a white centre.
    renderer.SetPainter("hsl-rings", [](NVGcontext* vg, Rml::Element*, const Rect& r) {
        const float cx = r.x + r.w / 2, cy = r.y + r.h / 2, R = std::min(r.w, r.h) / 2;
        const float bands[3][2] = {{R * 0.80f, R}, {R * 0.58f, R * 0.77f}, {R * 0.36f, R * 0.55f}};
        constexpr int steps = 120;
        for (const auto& band : bands)
            for (int i = 0; i < steps; ++i) {
                // Red on the left, hues going round anticlockwise on screen.
                const float a0 = std::numbers::pi_v<float> * (1 - 2.f * i / steps), a1 = std::numbers::pi_v<float> * (1 - 2.f * (i + 1.2f) / steps);
                nvgBeginPath(vg);
                nvgArc(vg, cx, cy, band[1], a0, a1, NVG_CCW);
                nvgArc(vg, cx, cy, band[0], a1, a0, NVG_CW);
                nvgClosePath(vg);
                nvgFillColor(vg, HueColor(360.f * i / steps));
                nvgFill(vg);
            }
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, R * 0.34f);
        nvgFillColor(vg, Rgb(0xFFFFFF));
        nvgFill(vg);
    });
}

// ---- trackbars -------------------------------------------------------------------

void AdjustDialogs::SetTrackFromMouse(Rml::Element* track, float x, float y)
{
    const Rml::Vector2f p = Pos(track), s = Size(track);
    const bool vertical = Vertical(track);
    const float len = vertical ? s.y : s.x, at = vertical ? y - p.y : x - p.x;
    float t = std::clamp((at - kThumbMargin) / std::max(1.f, len - 2 * kThumbMargin), 0.f, 1.f);
    if (Attr(track, "invert") == "1")
        t = 1 - t;
    const float min = FloatAttr(track, "min", 0), max = FloatAttr(track, "max", 100);
    track->SetAttribute("value", std::to_string(int(std::lround(min + t * (max - min)))));
}

bool AdjustDialogs::OnMouseDown(Rml::Event& event, float x, float y)
{
    mouseX_ = x;
    mouseY_ = y;
    Rml::Element* target = event.GetTargetElement();
    // A dial (paint="bevel-dial", its angle box named by for=""): clicking or dragging aims it.
    // The Bevel Advanced profile editor: a point picked (or one added on the curve) and dragged.
    // The Perspective Shadow box: a corner, a side's middle, or inside it (moves it all).
    if (target->GetId() == "ps-editor") {
        psHandle_ = -1;
        const doc::Quad q = ShownShadowQuad();
        auto near = [&](doc::PointF p) { const doc::PointF s = ShadowToScreen(p); return std::fabs(s.x - x) <= 6 && std::fabs(s.y - y) <= 6; };
        for (int i = 0; i < 4 && psHandle_ < 0; ++i)
            if (near(q[size_t(i)]))
                psHandle_ = i;
        for (int i = 0; i < 4 && psHandle_ < 0; ++i) {
            const doc::PointF a = q[size_t(i)], b = q[size_t((i + 1) % 4)];
            if (near({(a.x + b.x) / 2, (a.y + b.y) / 2}))
                psHandle_ = 4 + i;
        }
        if (psHandle_ < 0) {
            // Inside: the point on the same side of every edge.
            const doc::PointF p = ShadowFromScreen(x, y);
            int sign = 0;
            bool inside = true;
            for (int i = 0; i < 4; ++i) {
                const doc::PointF a = q[size_t(i)], b = q[size_t((i + 1) % 4)];
                const float c = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
                const int sg = c > 0 ? 1 : c < 0 ? -1 : 0;
                if (sg != 0 && sign != 0 && sg != sign)
                    inside = false;
                if (sg != 0)
                    sign = sg;
            }
            if (inside)
                psHandle_ = 8;
        }
        psStartQuad_ = psQuad_;
        psStartX_ = x, psStartY_ = y;
        return true;
    }
    // The Gradient Glow bar: a stop picked (or one added where the bar was clicked) and dragged.
    if (target->GetId() == "gl-editor") {
        const Rml::Vector2f p = Pos(target), sz = Size(target);
        constexpr float kPad = 6;
        const float iw = std::max(1.f, sz.x - 2 * kPad);
        const float u = std::clamp((x - p.x - kPad) / iw, 0.f, 1.f);
        glowSelected_ = -1;
        float best = 7;
        for (size_t i = 0; i < glowStops_.size(); ++i)
            if (const float dx = std::fabs(p.x + kPad + glowStops_[i].position * iw - x); dx <= best && y >= p.y + 26)
                best = dx, glowSelected_ = int(i);
        if (glowSelected_ < 0) {
            size_t at = 0;
            while (at < glowStops_.size() && glowStops_[at].position < u)
                ++at;
            glowStops_.insert(glowStops_.begin() + long(at), doc::GlowStop{u, doc::EvaluateGlow(glowStops_, u)});
            glowSelected_ = int(at);
        }
        glowDrag_ = true;
        glowOut_ = false;
        ShowGlowStop();
        return true;
    }
    if (target->GetId() == "ba-editor") {
        const Rml::Vector2f p = Pos(target), sz = Size(target);
        constexpr float kPad = 6;
        const float iw = std::max(1.f, sz.x - 2 * kPad), ih = std::max(1.f, sz.y - 2 * kPad);
        auto screen = [&](const doc::ProfilePoint& q) { return Rml::Vector2f{p.x + kPad + q.x * iw, p.y + kPad + (1 - q.y) * ih}; };
        bevadvSelected_ = -1;
        for (size_t i = 0; i < bevadvProfile_.size(); ++i) {
            const Rml::Vector2f q = screen(bevadvProfile_[i]);
            if (std::fabs(q.x - x) <= 6 && std::fabs(q.y - y) <= 6)
                bevadvSelected_ = int(i);
        }
        if (bevadvSelected_ < 0) {
            const float u = std::clamp((x - p.x - kPad) / iw, 0.f, 1.f);
            const float cy = p.y + kPad + (1 - doc::EvaluateProfile(bevadvProfile_, u)) * ih;
            if (std::fabs(cy - y) <= 7 && u > 0.01f && u < 0.99f) {
                size_t at = 1;
                while (at < bevadvProfile_.size() && bevadvProfile_[at].x < u)
                    ++at;
                bevadvProfile_.insert(bevadvProfile_.begin() + long(at), doc::ProfilePoint{u, doc::EvaluateProfile(bevadvProfile_, u), false});
                bevadvSelected_ = int(at);
            }
        }
        bevadvDrag_ = bevadvSelected_ >= 0;
        bevadvOut_ = false;
        ShowBevadvSelection();
        if (bevadvDrag_)
            DragProfile(x, y);
        return true;
    }
    if (Attr(target, "paint") == "bevel-dial" || Attr(target, "paint") == "extrude-pad") {
        dialDrag_ = target;
        SetDialAngle(x, y);
        return true;
    }
    // A preview: dragging it moves the view.
    if (!whole_ && target->IsClassSet("adj-preview") && !preview_.empty()) {
        panning_ = true;
        panFromX_ = x, panFromY_ = y;
        panViewX_ = viewX_, panViewY_ = viewY_;
        return true;
    }
    // Inner Bevel: the shape picker, its cells, the light's dial.
    if (Rml::Element* shapes = doc_->GetElementById("ib-shapes"); shapes && IsInside(target, doc_->GetElementById("dlg-fx-bevel"))) {
        if (target->GetId() == "ib-shape" || target->GetId() == "ib-shape-drop") {
            shapes->SetClass("shown", !shapes->IsClassSet("shown"));
            Rml::ElementList cells;
            shapes->GetElementsByClassName(cells, "bevel-cell");
            for (Rml::Element* c : cells)
                c->SetClass("sel", c->GetAttribute<int>("shape", -1) == bevelShape_);
            return true;
        }
        if (target->IsClassSet("bevel-cell") && IsInside(target, shapes)) {
            bevelShape_ = target->GetAttribute<int>("shape", 0);
            if (Rml::Element* shape = doc_->GetElementById("ib-shape"))
                shape->SetAttribute("shape", bevelShape_);
            shapes->SetClass("shown", false);
            return true;
        }
        shapes->SetClass("shown", false);

    }
    // Levels markers: the nearest one follows the mouse.
    if (target->GetAttribute<Rml::String>("paint", "") == "levels-bar" && levelsShown_ >= 0) {
        const float x0 = Pos(target).x + 5, x1 = Pos(target).x + Size(target).x - 6;
        const std::vector<float> m = Numbers(Attr(target, "markers"));
        int best = 0;
        float bestDist = 1e9f;
        for (size_t i = 0; i < m.size(); ++i) {
            const float dist = std::abs(x0 + m[i] / 255.f * (x1 - x0) - x);
            if (dist < bestDist)
                bestDist = dist, best = int(i);
        }
        levelsDrag_ = target;
        levelsMarker_ = m.size() == 2 && best == 1 ? 2 : best;
        DragLevels(x);
        return true;
    }
    // Curves: press a point to move it, or anywhere else to add one there.
    if (target->GetId() == "cv-graph" && curvesShown_ >= 0) {
        doc::CurvePoints& pts = curves_[size_t(curvesShown_)];
        const Rml::Vector2f p = Pos(target), sz = Size(target);
        auto screen = [&](const std::pair<int, int>& q) {
            return Rml::Vector2f{p.x + 1 + q.first / 255.f * (sz.x - 3), p.y + 1 + (1 - q.second / 255.f) * (sz.y - 3)};
        };
        curvePoint_ = -1;
        for (size_t i = 0; i < pts.size(); ++i) {
            const Rml::Vector2f q = screen(pts[i]);
            if (std::abs(q.x - x) <= 5 && std::abs(q.y - y) <= 5)
                curvePoint_ = int(i);
        }
        if (curvePoint_ < 0) {
            const int gx = std::clamp(int(std::lround((x - p.x - 1) / std::max(1.f, sz.x - 3) * 255)), 0, 255);
            if (std::any_of(pts.begin(), pts.end(), [gx](const auto& q) { return q.first == gx; }))
                return true;
            const auto at = std::lower_bound(pts.begin(), pts.end(), std::pair{gx, 0});
            curvePoint_ = int(std::distance(pts.begin(), pts.insert(at, std::pair<int, int>{gx, 0})));
        }
        curveDrag_ = true;
        DragCurve(x, y, false);
        return true;
    }
    Rml::Element* track = ClosestClass(target, "trackbar");
    if (!track)
        return false;
    drag_ = track;
    SetTrackFromMouse(track, x, y);
    return true;
}

void AdjustDialogs::OnMouseMove(float x, float y)
{
    if (panning_) {
        // The picture follows the mouse.
        viewX_ = panViewX_ - (x - panFromX_) / viewZoom_;
        viewY_ = panViewY_ - (y - panFromY_) / viewZoom_;
        TakeView();
    }
    if (dialDrag_)
        SetDialAngle(x, y);
    if (bevadvDrag_)
        DragProfile(x, y);
    if (glowDrag_)
        DragGlowStop(x, y);
    if (psHandle_ >= 0)
        DragShadowBox(x, y);
    mouseX_ = x;
    mouseY_ = y;
    if (drag_)
        SetTrackFromMouse(drag_, x, y);
    if (levelsDrag_)
        DragLevels(x);
    if (curveDrag_)
        DragCurve(x, y, false);
}

void AdjustDialogs::OnMouseUp()
{
    // A profile point let go outside the editor is deleted.
    if (bevadvDrag_ && bevadvOut_ && bevadvSelected_ > 0 && bevadvSelected_ < int(bevadvProfile_.size()) - 1) {
        bevadvProfile_.erase(bevadvProfile_.begin() + bevadvSelected_);
        bevadvSelected_ = -1;
        ShowBevadvSelection();
    }
    bevadvDrag_ = bevadvOut_ = false;
    // A gradient stop let go well away from the bar is deleted.
    if (glowDrag_ && glowOut_ && glowSelected_ >= 0 && glowSelected_ < int(glowStops_.size()) && glowStops_.size() > 2) {
        glowStops_.erase(glowStops_.begin() + glowSelected_);
        glowSelected_ = std::min(glowSelected_, int(glowStops_.size()) - 1);
        ShowGlowStop();
    }
    glowDrag_ = glowOut_ = false;
    psHandle_ = -1;
    panning_ = false;
    dialDrag_ = nullptr;
    drag_ = nullptr;
    levelsDrag_ = nullptr;
    if (curveDrag_)
        DragCurve(mouseX_, mouseY_, true);
}

void AdjustDialogs::Update(const std::string& dialog)
{
    Rml::Element* root = doc_->GetElementById(dialog);
    if (!root)
        return;
    Rml::ElementList tracks;
    root->GetElementsByClassName(tracks, "trackbar");
    // Trackbars with for="id" show their value in that box: gamma="1" boxes hold 5^(value/100) (0.20 .. 5.00).
    const bool link = dialog == "dlg-adj-gamma" && doc_->GetElementById("gm-link") && doc_->GetElementById("gm-link")->HasAttribute("checked");
    std::string linkedValue;
    for (Rml::Element* t : tracks) {
        auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(Attr(t, "for")));
        if (!box)
            continue;
        // gamma="1": the box holds 5^(value/100); squared="1": the box holds 100 * (value/1000)^2 (fine steps at
        // the small end, for blur sizes), and the box leads when the dialog opens.
        // div="N": the box holds value / N with 'decimals' places (decimal settings on a whole-number slider).
        const bool gamma = Attr(t, "gamma") == "1", squared = Attr(t, "squared") == "1";
        const double div = FloatAttr(t, "div", 0);
        const int decimals = int(FloatAttr(t, "decimals", 2));
        const std::string value = Attr(t, "value", "0"), text = box->GetValue();
        auto shown = [&](const std::string& v) {
            const double d = std::atof(v.c_str());
            return gamma ? std::format("{:.2f}", std::pow(5.0, d / 100.0))
                : squared ? std::format("{:.2f}", 100 * (d / 1000) * (d / 1000))
                : div > 0 ? std::format("{:.{}f}", d / div, decimals)
                          : v;
        };
        if ((squared || div > 0) && lastText_[t].empty()) {
            lastTrack_[t] = value; // the box leads: the slider follows it
            lastText_[t] = "\x01";
        }
        if (lastTrack_[t] != value || lastText_[t].empty()) {
            box->SetValue(shown(value));
            if (lastTrack_[t] != value && !lastTrack_[t].empty())
                linkedValue = value;
        } else if (lastText_[t] != text && !text.empty()) {
            const double v = std::atof(text.c_str());
            const double track = gamma ? std::log(std::max(0.01, v)) / std::log(5.0) * 100.0
                : squared              ? std::sqrt(std::max(0.0, v) / 100) * 1000
                : div > 0              ? v * div
                                       : v;
            const float min = FloatAttr(t, "min", 0), max = FloatAttr(t, "max", 100);
            t->SetAttribute("value", std::to_string(int(std::lround(std::clamp(track, double(min), double(max))))));
            linkedValue = Attr(t, "value");
        }
        lastTrack_[t] = Attr(t, "value", "0");
        lastText_[t] = box->GetValue();
    }
    // Gamma with Link: one channel moves all three.
    if (link && !linkedValue.empty())
        for (Rml::Element* t : tracks)
            if (Attr(t, "value") != linkedValue) {
                t->SetAttribute("value", linkedValue);
                if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(Attr(t, "for"))))
                    box->SetValue(std::format("{:.2f}", std::pow(5.0, std::atof(linkedValue.c_str()) / 100.0)));
                lastTrack_[t] = linkedValue;
                if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(Attr(t, "for"))))
                    lastText_[t] = box->GetValue();
            }
    if (dialog == "dlg-adj-mixer")
        SyncMixer();
    if (dialog == "dlg-adj-balance")
        SyncBalance();
    if (dialog == "dlg-adj-levels")
        SyncLevels();
    if (dialog == "dlg-adj-curves")
        SyncCurves();
    if (dialog == "dlg-adj-hsl")
        SyncHsl();
    if (dialog == "dlg-adj-huemap")
        SyncHueMap();
    if (dialog == "dlg-fx-bevel") {
        // A preset chosen: its settings.
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ib-preset"));
            list && list->GetValue() != presetShown_) {
            presetShown_ = list->GetValue();
            if (presetShown_ == "@last") {
                const std::string keep = presetShown_;
                Prepare(dialog, *target_); // reloads the last used settings
                presetShown_ = keep;
            } else if (!presetShown_.empty()) {
                std::string name;
                doc::BevelSettings s;
                if (ReadBevelPreset(presetShown_, name, s))
                    ShowBevel(s);
            }
            if (Rml::Element* del = doc_->GetElementById("ib-delete")) {
                if (CanDeleteBevelPreset())
                    del->RemoveAttribute("disabled");
                else
                    del->SetAttribute("disabled", "");
            }
        }

    }
    // Symmetric: the mosaics' rows follow their columns.
    if (dialog == "dlg-fx-mosaica" || dialog == "dlg-fx-mosaicg") {
        const std::string pre = dialog == "dlg-fx-mosaica" ? "ma" : "mg";
        if (Rml::Element* sym = doc_->GetElementById(pre + "-sym"); sym && sym->HasAttribute("checked"))
            if (Rml::Element *cols = doc_->GetElementById(pre + "-cols"), *rows = doc_->GetElementById(pre + "-rows");
                cols && rows && ToolOptions::NumEditValue(rows) != ToolOptions::NumEditValue(cols))
                ToolOptions::SetNumEditValue(rows, ToolOptions::NumEditValue(cols));
    }
    // Symmetric: CurlyQs' rows follow its columns, Pixelate's block height its width.
    if (dialog == "dlg-fx-curlyqs")
        if (Rml::Element* sym = doc_->GetElementById("cq-sym"); sym && sym->HasAttribute("checked"))
            if (Rml::Element *cols = doc_->GetElementById("cq-cols"), *rows = doc_->GetElementById("cq-rows");
                cols && rows && ToolOptions::NumEditValue(rows) != ToolOptions::NumEditValue(cols))
                ToolOptions::SetNumEditValue(rows, ToolOptions::NumEditValue(cols));
    if (dialog == "dlg-fx-pixelate")
        if (Rml::Element* sym = doc_->GetElementById("pxl-sym"); sym && sym->HasAttribute("checked"))
            if (auto *w = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("pxl-w")),
                *h = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("pxl-h"));
                w && h && h->GetValue() != w->GetValue()) {
                h->SetValue(w->GetValue());
                if (Rml::Element* t = doc_->GetElementById("pxl-h-t"))
                    t->SetAttribute("value", w->GetValue());
            }
    // Lights: the controls into the light they show. Both: a preset chosen sets the values; values changed by
    // hand make the preset Custom.
    if (dialog == "dlg-fx-lights")
        StoreLight();
    if (dialog == "dlg-fx-sunburst" || dialog == "dlg-fx-lights")
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(dialog == "dlg-fx-lights" ? "li-preset" : "sb-preset"))) {
            if (list->GetValue() != illumPreset_) {
                illumPreset_ = list->GetValue();
                ApplyIllumPreset(dialog, illumPreset_);
                illumPresetValues_ = Values(dialog);
            } else if (!illumPresetValues_.empty() && illumPreset_ != "custom" && Values(dialog) != illumPresetValues_) {
                list->SetValue("custom");
                illumPreset_ = "custom";
                illumPresetValues_.clear();
            }
        }
    // Bevel Advanced: a profile chosen from the list replaces the curve; the Sharp box sets the selected point.
    if (dialog == "dlg-fx-bevadv") {
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ba-profile"));
            list && list->GetValue() != bevadvProfileShown_) {
            bevadvProfileShown_ = list->GetValue();
            if (bevadvProfileShown_ != "custom") {
                bevadvProfile_ = doc::BevelProfile(std::atoi(bevadvProfileShown_.c_str()));
                bevadvSelected_ = -1;
                ShowBevadvSelection();
            }
        }
        if (Rml::Element* sharp = doc_->GetElementById("ba-sharp"); sharp && bevadvSelected_ >= 0 && bevadvSelected_ < int(bevadvProfile_.size())) {
            const bool on = sharp->HasAttribute("checked");
            if (bevadvProfile_[size_t(bevadvSelected_)].sharp != on) {
                bevadvProfile_[size_t(bevadvSelected_)].sharp = on;
                if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ba-profile"))) {
                    list->SetValue("custom");
                    bevadvProfileShown_ = "custom";
                }
            }
        }
    }
    // User Defined: a shader chosen in the list replaces the code; the code changed makes the choice Custom.
    if (dialog == "dlg-fx-user")
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("us-preset"))) {
            if (list->GetValue() != userShaderShown_) {
                userShaderShown_ = list->GetValue();
                if (userShaderShown_ != "custom")
                    LoadUserShader(userShaderShown_);
            } else if (userShaderShown_ != "custom" && UserShaderCode() != userShaderLoaded_) {
                list->SetValue("custom");
                userShaderShown_ = "custom";
            }
        }
    // Wood: a preset chosen sets every value.
    if (dialog == "dlg-fx-wood")
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("wd-preset")); list && list->GetValue() != woodPreset_) {
            woodPreset_ = list->GetValue();
            if (woodPreset_ != "custom")
                ApplyWoodPreset(std::atoi(woodPreset_.c_str()));
        }
    // Smoke: a preset chosen sets every value.
    if (dialog == "dlg-fx-smoke")
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("sk-preset")); list && list->GetValue() != smokePreset_) {
            smokePreset_ = list->GetValue();
            if (smokePreset_ != "custom")
                ApplySmokePreset(std::atoi(smokePreset_.c_str()));
        }
    // Perspective Shadow: a preset chosen sets the box and every value; a new mode starts its own box.
    if (dialog == "dlg-fx-pshadow") {
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ps-preset")); list && list->GetValue() != psPreset_) {
            psPreset_ = list->GetValue();
            if (psPreset_ != "custom")
                ApplyShadowPreset(std::atoi(psPreset_.c_str()));
        }
        Rml::Element* drop = doc_->GetElementById("ps-mode-0");
        if (const int mode = drop && drop->HasAttribute("checked") ? 0 : 1; mode != psMode_) {
            psMode_ = mode;
            psQuad_ = doc::DefaultShadowQuad(psBox_, mode);
            // A drop shadow is seen by being moved off the shape; a cast one starts at its feet.
            if (Rml::Element* dist = doc_->GetElementById("ps-dist"))
                ToolOptions::SetNumEditValue(dist, mode == 0 ? std::max(4, std::max(psBox_.W(), psBox_.H()) / 20) : 0);
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ps-preset"))) {
                list->SetValue("custom");
                psPreset_ = "custom";
            }
        }
    }
    // Glass: a preset chosen sets every value.
    if (dialog == "dlg-fx-glass")
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gs-preset")); list && list->GetValue() != glassPreset_) {
            glassPreset_ = list->GetValue();
            if (glassPreset_ != "custom")
                ApplyGlassPreset(std::atoi(glassPreset_.c_str()));
        }
    // Gradient Glow: a preset or a gradient chosen from the lists; the stop boxes edit the selected stop.
    if (dialog == "dlg-fx-gglow") {
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gl-preset")); list && list->GetValue() != glowPreset_) {
            glowPreset_ = list->GetValue();
            if (glowPreset_ != "custom")
                ApplyGlowPreset(std::atoi(glowPreset_.c_str()));
        }
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gl-gradient")); list && !list->GetValue().empty()) {
            const size_t at = size_t(std::atoi(list->GetValue().c_str()));
            list->SetValue(""); // back to "From a gradient...", so the same one can be taken again
            if (at < glowGradients_.size()) {
                // Its colours with the current foreground and background; long ones (sampled curves) as nine stops.
                const doc::Gradient g = glowGradients_[at].WithColors(doc::Rgba::FromRgb(foreground_), doc::Rgba::FromRgb(background_));
                glowStops_.clear();
                if (!g.stops.empty() && g.stops.size() <= 12)
                    for (const doc::GradientStop& st : g.stops)
                        glowStops_.push_back({st.position, st.color});
                else
                    for (int i = 0; i <= 8; ++i)
                        glowStops_.push_back({float(i) / 8, g.At(float(i) / 8)});
                // A gradient with no transparency would end in a hard edge: it fades out at the radius instead.
                if (std::all_of(glowStops_.begin(), glowStops_.end(), [](const doc::GlowStop& st) { return st.color.a == 255; }))
                    glowStops_.back().color.a = 0;
                glowSelected_ = 0;
                ShowGlowStop();
            }
        }
        if (glowSelected_ >= 0 && glowSelected_ < int(glowStops_.size())) {
            doc::Rgba& c = glowStops_[size_t(glowSelected_)].color;
            const unsigned rgb = BoxColor("gl-stopcolor");
            if (rgb != c.Rgb()) {
                const doc::Rgba n = doc::Rgba::FromRgb(rgb);
                c = {n.r, n.g, n.b, c.a};
            }
            if (Rml::Element* el = doc_->GetElementById("gl-stopop")) {
                const int op = std::clamp(ToolOptions::NumEditValue(el), 0, 100);
                if (op != int(std::lround(c.a * 100.0 / 255)))
                    c.a = uint8_t(std::lround(op * 255.0 / 100));
            }
        }
    }
    // Extrude: a preset chosen sets the values; the pad shows the direction and depth.
    if (dialog == "dlg-fx-extrude") {
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ex-preset")); list && list->GetValue() != extrudePreset_) {
            extrudePreset_ = list->GetValue();
            ApplyExtrudePreset(extrudePreset_);
        }
        if (Rml::Element* pad = doc_->GetElementById("ex-pad")) {
            const doc::ExtrudeSettings e = ExtrudeSettings();
            if (pad->GetAttribute<int>("angle", -1) != e.direction || pad->GetAttribute<int>("depth", -1) != e.depth) {
                pad->SetAttribute("angle", e.direction);
                pad->SetAttribute("depth", e.depth);
            }
        }
    }
    // Dials show their angle box's angle.
    {
        Rml::ElementList all;
        root->QuerySelectorAll(all, "[paint=bevel-dial]");
        for (Rml::Element* dial : all)
            if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(Attr(dial, "for"))))
                if (dial->GetAttribute<Rml::String>("angle", "") != b->GetValue())
                    dial->SetAttribute("angle", b->GetValue());
    }
    // The result preview (and the image, with auto proof) follow the values.
    const std::string values = Values(dialog);
    const bool settingsChanged = values != values_;
    if (settingsChanged || viewChanged_) {
        // Settings changed by hand make the preset Custom.
        if (settingsChanged && dialog == "dlg-fx-bevel" && !values_.empty() && !presetApplied_)
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ib-preset"));
                list && !list->GetValue().empty()) {
                list->SetValue("");
                presetShown_.clear();
                if (Rml::Element* del = doc_->GetElementById("ib-delete"))
                    del->SetAttribute("disabled", "");
            }
        if (settingsChanged)
            presetApplied_ = false;
        values_ = values;
        viewChanged_ = false;
        doc::AreaFn fn;
        if (Effect(dialog, fn)) {
            result_ = preview_;
            userError_.clear();
            fn(result_, previewW_, previewH_);
            resultDirty_ = true;
            if (dialog == "dlg-fx-user")
                if (Rml::Element* status = doc_->GetElementById("us-status")) {
                    status->SetClass("error", !userError_.empty());
                    status->SetInnerRML(Escape(userError_.empty() ? std::string("Compiled.") : userError_));
                }
            // The image itself only when the settings changed (moving the preview's view does not change it).
            if (autoProof_ && settingsChanged)
                ShowProof(dialog);
        } else
            result_.clear();
    }
    if (dialog == "dlg-adj-gamma")
        if (Rml::Element* graph = doc_->GetElementById("gm-graph"))
            if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gm-r-v")))
                graph->SetAttribute("gamma", box->GetValue());
}

// ---- Effects > User Defined -------------------------------------------------------

namespace {

// "Chromatic_Shift.glsl" -> "Chromatic Shift"
std::string ShaderLabel(const std::filesystem::path& p)
{
    std::string s = p.stem().string();
    std::replace(s.begin(), s.end(), '_', ' ');
    return s;
}

} // namespace

std::string AdjustDialogs::UserShaderCode() const
{
    auto* box = rmlui_dynamic_cast<Rml::ElementFormControlTextArea*>(doc_->GetElementById("us-code"));
    return box ? box->GetValue() : std::string();
}

void AdjustDialogs::SetUserShaderCode(const std::string& code)
{
    if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlTextArea*>(doc_->GetElementById("us-code")))
        box->SetValue(code);
}

void AdjustDialogs::LoadUserShaderList(const std::string& choose)
{
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("us-preset"));
    if (!list)
        return;
    // Each name once: the user's (first folder) wins.
    std::map<std::string, std::string> byLabel;
    for (const std::string& dir : userShaderDirs_) {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec))
            if (e.is_regular_file(ec) && e.path().extension() == ".glsl")
                byLabel.emplace(ShaderLabel(e.path()), e.path().string());
    }
    list->RemoveAll();
    list->Add("Custom", "custom");
    std::string chosen;
    for (const auto& [label, path] : byLabel) {
        list->Add(Escape(label), path);
        if (label == choose)
            chosen = path;
    }
    if (choose.empty())
        return;
    if (chosen.empty() && !byLabel.empty())
        chosen = byLabel.begin()->second;
    if (!chosen.empty()) {
        list->SetValue(chosen);
        userShaderShown_ = chosen;
        LoadUserShader(chosen);
    }
}

void AdjustDialogs::LoadUserShader(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return;
    std::string code{std::istreambuf_iterator<char>(in), {}};
    code.erase(std::remove(code.begin(), code.end(), '\r'), code.end());
    userShaderLoaded_ = code;
    SetUserShaderCode(code);
    // "// uParam1: Strength" names a slider (and "= 30" after it sets its value); the others are Parameter N.
    for (int i = 1; i <= 4; ++i) {
        std::string label = std::format("Parameter {}:", i);
        int value = 50;
        const std::string key = std::format("uParam{}:", i);
        std::istringstream lines(code);
        for (std::string line; std::getline(lines, line);) {
            // Only a comment line that starts with it.
            const size_t c = line.find_first_not_of(" \t");
            if (c == std::string::npos || line.compare(c, 2, "//") != 0)
                continue;
            const size_t k = line.find_first_not_of(" \t", c + 2);
            if (k == std::string::npos || line.compare(k, key.size(), key) != 0)
                continue;
            std::string rest = line.substr(k + key.size());
            if (const size_t eq = rest.find('='); eq != std::string::npos) {
                value = std::clamp(std::atoi(rest.c_str() + eq + 1), 0, 100);
                rest = rest.substr(0, eq);
            }
            const size_t a = rest.find_first_not_of(" \t"), z = rest.find_last_not_of(" \t");
            if (a != std::string::npos)
                label = rest.substr(a, z - a + 1) + ":";
            break;
        }
        if (Rml::Element* l = doc_->GetElementById(std::format("us-l{}", i)))
            l->SetInnerRML(Escape(label));
        if (Rml::Element* n = doc_->GetElementById(std::format("us-p{}", i))) {
            ToolOptions::SetNumEditValue(n, value);
            n->SetAttribute("default", std::to_string(value));
        }
    }
}

std::string AdjustDialogs::UserShaderName() const
{
    return userShaderShown_ == "custom" || userShaderShown_.empty() ? std::string() : ShaderLabel(userShaderShown_);
}

bool AdjustDialogs::SaveUserShader(const std::string& name, std::string& error)
{
    if (name.empty() || name.find_first_of("/\\:*?\"<>|") != std::string::npos) {
        error = "A name may not be empty or have any of / \\ : * ? \" < > |.";
        return false;
    }
    std::string file = name;
    std::replace(file.begin(), file.end(), ' ', '_');
    std::error_code ec;
    std::filesystem::create_directories(userShaderSaveDir_, ec);
    const std::filesystem::path path = std::filesystem::path(userShaderSaveDir_) / (file + ".glsl");
    std::ofstream out(path, std::ios::binary);
    const std::string code = UserShaderCode();
    if (!out || !out.write(code.data(), std::streamsize(code.size()))) {
        error = "Could not write " + path.string();
        return false;
    }
    out.close();
    LoadUserShaderList(ShaderLabel(path));
    return true;
}

} // namespace pictur::ui
