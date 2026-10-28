#include "ui/AdjustDialogs.hpp"

#include "app/SettingsDb.hpp"

#include "gfx/NvgRenderer.hpp"
#include "gfx/Painters.hpp"
#include "gfx/Scheme.hpp"
#include "ui/SwatchPalette.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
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
        {"fx.blur.gaussian", "dlg-fx-gaussian"}, {"fx.sharpen.unsharp", "dlg-fx-unsharp"}, {"fx.sharpen.highpass", "dlg-fx-highpass"},
        {"fx.sharpen.nl", "dlg-fx-nl"}, {"fx.edge.dog", "dlg-fx-dog"}, {"fx.edge.edge", "dlg-fx-edge"}, {"fx.edge.gradient", "dlg-fx-gradient"},
        {"fx.noise.cielch", "dlg-fx-cielch"}, {"fx.3d.shadow", "dlg-fx-shadow"},
        {"fx.3d.buttonize", "dlg-fx-buttonize"}, {"fx.3d.chisel", "dlg-fx-chisel"}, {"fx.3d.cutout", "dlg-fx-cutout"}, {"fx.3d.inner", "dlg-fx-bevel"}, {"fx.3d.outer", "dlg-fx-bevel"}, {"fx.art.canvas", "dlg-fx-canvas"}, {"fx.art.cartoon", "dlg-fx-cartoon"}, {"fx.art.glasstile", "dlg-fx-glasstile"}, {"fx.art.oilify", "dlg-fx-oilify"}, {"fx.art.photocopy", "dlg-fx-photocopy"}, {"fx.art.slic", "dlg-fx-slic"}, {"fx.art.softglow", "dlg-fx-softglow"}, {"fx.art.waterpixels", "dlg-fx-waterpixels"}, {"fx.blur.pixelize", "dlg-fx-pixelize"}, {"fx.tex.pattern", "dlg-fx-pattern"}, {"fx.art.raindrops", "dlg-fx-raindrops"}, {"fx.art.blockism", "dlg-fx-blockism"}, {"fx.art.kuwahara", "dlg-fx-kuwahara"},
        {"fx.art.posterize", "dlg-fx-posterize"}, {"col.dither", "dlg-adj-dither"}, {"col.recolor", "dlg-adj-recolor"}};
    const auto it = dialogs.find(cmd);
    return it == dialogs.end() ? std::string() : it->second;
}

void AdjustDialogs::Prepare(const std::string& dialog, doc::Document& d)
{
    // The middle of the image at 1:1, as PSP's previews open (large enough for the biggest preview).
    const std::vector<doc::Rgba>& px = d.Composite();
    previewW_ = std::min(d.Width(), 160);
    previewH_ = std::min(d.Height(), 160);
    const int x0 = (d.Width() - previewW_) / 2, y0 = (d.Height() - previewH_) / 2;
    preview_.resize(size_t(previewW_) * previewH_);
    for (int y = 0; y < previewH_; ++y)
        std::copy_n(&px[size_t(y0 + y) * d.Width() + x0], previewW_, &preview_[size_t(y) * previewW_]);
    imageW_ = d.Width();
    imageH_ = d.Height();
    area_ = d.EditArea();
    previewSelection_.clear();
    if (dialog == "dlg-adj-dither")
        LoadPalettes("dt-palette");
    if (dialog == "dlg-adj-recolor")
        LoadPalettes("rc-palette");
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
    if (dialog == "dlg-fx-buttonize" || dialog == "dlg-fx-chisel" || dialog == "dlg-fx-cutout" || dialog == "dlg-fx-bevel" ||
        dialog == "dlg-fx-blockism") {
        // The whole area (Chisel: the whole image, its ring reaching outside the selection), scaled to fit the
        // preview (each preview pixel the average of the pixels it covers).
        if (dialog == "dlg-fx-chisel" || dialog == "dlg-fx-cutout" || dialog == "dlg-fx-bevel" || dialog == "dlg-fx-blockism")
            area_ = d.Bounds();
        const float scale = std::min(1.f, std::min(126.f / float(area_.W()), 128.f / float(area_.H())));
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
        if ((dialog == "dlg-fx-chisel" || dialog == "dlg-fx-cutout" || dialog == "dlg-fx-bevel") && d.HasSelection()) {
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
    previewDirty_ = true;
    target_ = &d;
    original_.clear();
    mixerShown_ = -1;
    gaussX_.clear();
    tileX_.clear();
    pixelX_.clear();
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
    Update(dialog);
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

bool AdjustDialogs::Effect(const std::string& dialog, doc::AreaFn& fn) const
{
    if (dialog == "dlg-fx-gaussian") {
        auto size = [&](const char* id) {
            auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
            return box ? std::clamp(std::atof(box->GetValue().c_str()), 0.0, 1500.0) : 0.0;
        };
        const double sx = size("gb-x"), sy = size("gb-y");
        const auto filter = doc::GaussFilter(std::clamp(Selected("gb-filter"), 0, 2));
        const auto abyss = Selected("gb-abyss") == 0 ? doc::Abyss::None : doc::Abyss::Clamp;
        fn = [sx, sy, filter, abyss](std::vector<doc::Rgba>& px, int w, int h) { doc::GaussianBlur(px, w, h, sx, sy, filter, abyss); };
        return true;
    }
    auto box = [&](const char* id, double lo, double hi, double fallback) {
        auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id));
        const std::string v = b ? b->GetValue() : std::string();
        return v.empty() ? fallback : std::clamp(std::atof(v.c_str()), lo, hi);
    };
    if (dialog == "dlg-fx-unsharp") {
        const double radius = box("um-radius", 0, 1500, 3), amount = box("um-amount", 0, 300, 0.5), threshold = box("um-threshold", 0, 1, 0);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::UnsharpMask(px, w, h, radius, amount, threshold); };
        return true;
    }
    if (dialog == "dlg-fx-highpass") {
        const double stdDev = box("hp-stddev", 0, 1500, 4), contrast = box("hp-contrast", 0, 5, 1);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::HighPass(px, w, h, stdDev, contrast); };
        return true;
    }
    if (dialog == "dlg-fx-cielch") {
        const int dulling = int(std::lround(box("cn-dull", 1, 8, 2)));
        const double lightness = box("cn-light", 0, 100, 40), chroma = box("cn-chroma", 0, 100, 40), hue = box("cn-hue", 0, 180, 3);
        const unsigned seed = unsigned(box("cn-seed", 0, 4294967295.0, 0));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::CieLchNoise(px, w, h, dulling, lightness, chroma, hue, seed); };
        return true;
    }
    if (dialog == "dlg-fx-dog") {
        const double r1 = box("dog-r1", 0, 1500, 1), r2 = box("dog-r2", 0, 1500, 2);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::DifferenceOfGaussians(px, w, h, r1, r2); };
        return true;
    }
    if (dialog == "dlg-fx-edge") {
        const auto algorithm = doc::EdgeAlgorithm(std::clamp(Selected("ed-alg"), 0, 5));
        const auto border = doc::EdgeBorder(std::clamp(Selected("ed-border"), 0, 2));
        const double amount = box("ed-amount", 1, 10, 2);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::EdgeDetect(px, w, h, algorithm, amount, border); };
        return true;
    }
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
    if (dialog == "dlg-adj-recolor") {
        auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("rc-palette"));
        const int index = list ? std::atoi(list->GetValue().c_str()) : -1;
        if (index < 0 || index >= int(palettes_.size()))
            return false;
        const std::vector<doc::Rgba> palette = palettes_[size_t(index)].second;
        if (Rml::Element* count = doc_->GetElementById("rc-count"))
            count->SetInnerRML(std::format("{} colors", palette.size()));
        const auto method = doc::Recolor(std::clamp(Selected("rc-method"), 0, 7));
        const double amount = box("rc-amount", 0, 100, 100);
        const int clean = int(std::lround(box("rc-clean", 0, 64, 0)));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::RecolorToPalette(px, w, h, palette, method, amount, clean); };
        return true;
    }
    if (dialog == "dlg-fx-kuwahara") {
        const int iterations = int(std::lround(box("ku-iter", 1, 20, 2))), radius = int(std::lround(box("ku-radius", 1, 30, 5)));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Kuwahara(px, w, h, iterations, radius); };
        return true;
    }
    if (dialog == "dlg-fx-posterize") {
        const double smooth = box("po-smooth", 0, 800, 150), edges = box("po-edges", 0, 100, 30), paint = box("po-paint", 0, 10, 1);
        const int colors = int(std::lround(box("po-colors", 2, 256, 12))), area = int(std::lround(box("po-area", 0, 64, 0)));
        const double outline = box("po-outline", 0, 100, 0);
        const bool normalize = Checked("po-normalize");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Posterize(px, w, h, smooth, edges, paint, colors, area, outline, normalize); };
        return true;
    }
    if (dialog == "dlg-fx-blockism") {
        // Sizes and count are relative to the picture, so the scaled-down previews show the same blocks, smaller.
        const double size = box("bk-size", 0, 20, 3), ratio = box("bk-ratio", 1, 10, 1.6), variance = box("bk-var", 0, 10, 0.5);
        const int count = int(std::lround(box("bk-count", 0, 500, 50))), flip = int(std::lround(box("bk-flip", 0, 255, 64)));
        const double opacity = box("bk-op", 0, 1, 0.5);
        const bool reverse = Checked("bk-reverse"), lab = Selected("bk-space") == 0;
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Blockism(px, w, h, size, ratio, variance, count, opacity, flip, reverse, lab); };
        return true;
    }
    if (dialog == "dlg-fx-raindrops") {
        const int size = int(std::lround(box("rd-size", 1, 200, 80))), count = int(std::lround(box("rd-count", 1, 500, 80)));
        const int fish = int(std::lround(box("rd-fish", 1, 100, 30)));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Raindrops(px, w, h, size, count, fish); };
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
    if (dialog == "dlg-fx-pixelize") {
        const int bw = int(std::lround(box("px-w", 1, 1000, 16))), bh = int(std::lround(box("px-h", 1, 1000, 16)));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Pixelize(px, w, h, bw, bh); };
        return true;
    }
    if (dialog == "dlg-fx-waterpixels") {
        const int size = int(std::lround(box("wp-size", 8, 1000, 32))), reg = int(std::lround(box("wp-reg", 0, 50, 0)));
        const double smooth = box("wp-smooth", 0, 1000, 1);
        const bool random = Selected("wp-color") == 1;
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Waterpixels(px, w, h, size, smooth, reg, random); };
        return true;
    }
    if (dialog == "dlg-fx-softglow") {
        const double radius = box("sg-radius", 1, 50, 10), bright = box("sg-bright", 0, 1, 0.3), sharp = box("sg-sharp", 0, 1, 0.85);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Softglow(px, w, h, radius, bright, sharp); };
        return true;
    }
    if (dialog == "dlg-fx-slic") {
        const int size = int(std::lround(box("sl-size", 2, 1000, 32))), comp = int(std::lround(box("sl-comp", 1, 40, 20)));
        const int iter = int(std::lround(box("sl-iter", 1, 30, 1)));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Slic(px, w, h, size, comp, iter); };
        return true;
    }
    if (dialog == "dlg-fx-photocopy") {
        const double radius = box("pc-radius", 0, 50, 10), sharp = box("pc-sharp", 0, 1, 0.5);
        const double black = box("pc-black", 0, 1, 0.2), white = box("pc-white", 0, 1, 0.2);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Photocopy(px, w, h, radius, sharp, black, white); };
        return true;
    }
    if (dialog == "dlg-fx-oilify") {
        const int radius = int(std::lround(box("oi-radius", 1, 25, 4))), exponent = int(std::lround(box("oi-exp", 1, 20, 8)));
        const int bins = int(std::lround(box("oi-bins", 8, 256, 128)));
        const bool intensity = Checked("oi-intensity");
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Oilify(px, w, h, radius, exponent, bins, intensity); };
        return true;
    }
    if (dialog == "dlg-fx-glasstile") {
        const int tw = int(std::lround(box("gt-w", 10, 500, 25))), th = int(std::lround(box("gt-h", 10, 500, 25)));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::GlassTile(px, w, h, tw, th); };
        return true;
    }
    if (dialog == "dlg-fx-cartoon") {
        const double radius = box("ct-radius", 0, 50, 7), black = box("ct-black", 0, 1, 0.2);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::Cartoon(px, w, h, radius, black); };
        return true;
    }
    if (dialog == "dlg-fx-canvas") {
        const int direction = std::clamp(Selected("cv-dir"), 0, 3);
        const int depth = int(std::lround(box("cv-depth", 1, 50, 4)));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::ApplyCanvas(px, w, h, direction, depth); };
        return true;
    }
    if (dialog == "dlg-fx-gradient") {
        const auto output = doc::GradientOutput(std::clamp(Selected("ig-mode"), 0, 2));
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::ImageGradient(px, w, h, output); };
        return true;
    }
    if (dialog == "dlg-fx-nl") {
        const auto mode = Checked("nl-opt") ? doc::NlMode::OptimalEstimation : Checked("nl-edge") ? doc::NlMode::EdgeEnhancement : doc::NlMode::AlphaTrimmedMean;
        const double alpha = box("nl-alpha", 0, 1, 0.3), radius = box("nl-radius", 0.33, 1, 0.33);
        fn = [=](std::vector<doc::Rgba>& px, int w, int h) { doc::NlFilter(px, w, h, mode, alpha, radius); };
        return true;
    }
    doc::PixelOp op;
    if (!Op(dialog, op))
        return false;
    fn = [op](std::vector<doc::Rgba>& px, int, int) { doc::ApplyOp(px, op); };
    return true;
}

void AdjustDialogs::SyncLinked(const char* xId, const char* yId, const char* linkId, std::string& lastX, std::string& lastY)
{
    auto* x = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(xId));
    auto* y = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(yId));
    if (!x || !y)
        return;
    if (Checked(linkId) && !lastX.empty()) {
        if (x->GetValue() != lastX && x->GetValue() != y->GetValue())
            y->SetValue(x->GetValue());
        else if (y->GetValue() != lastY && y->GetValue() != x->GetValue())
            x->SetValue(y->GetValue());
    }
    lastX = x->GetValue();
    lastY = y->GetValue();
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
        for (const auto& e : std::filesystem::directory_iterator(paletteDir_, ec)) {
            if (e.path().extension() != ".gpl")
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
    Rml::Element* dial = doc_->GetElementById("ib-dial");
    if (!dial)
        return;
    const Rml::Vector2f p = Pos(dial), s = Size(dial);
    const float dx = x - (p.x + s.x / 2), dy = y - (p.y + s.y / 2);
    if (dx == 0 && dy == 0)
        return;
    // Degrees clockwise from the top.
    const int angle = (int(std::lround(std::atan2(dx, -dy) * 180 / std::numbers::pi)) + 360) % 360;
    if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ib-angle")))
        b->SetValue(std::to_string(angle));
}

void AdjustDialogs::SetBoxColor(const std::string& id, unsigned rgb)
{
    (id == "co-shadow" ? cutoutShadow_ : id == "ib-light" ? bevelLight_ : cutoutInterior_) = rgb & 0xFFFFFF;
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
                                                : std::string();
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
    root->GetElementsByTagName(list, "select");
    for (Rml::Element* el : list)
        if (el->GetId() == "ib-preset") // the preset chooses the values; it is not one
            continue;
        else if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el))
            out += select->GetValue() + ";";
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
    else if (dialog == "dlg-fx-bevel")
        bevelOuter_ ? doc::OuterBevelLayer(*target_, original_, BevelSettings()) : doc::InnerBevelLayer(*target_, original_, BevelSettings());
    else
        doc::FilterLayer(*target_, original_, fn);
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
    } else if (cmd == "adj.newseed") {
        // A fresh random seed for the noise.
        if (auto* seed = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("cn-seed")))
            seed->SetValue(std::to_string(std::random_device{}() % 1000000000u));
    } else if (cmd == "adj.reset") {
        Rml::ElementList list;
        root->GetElementsByClassName(list, "numedit");
        for (Rml::Element* el : list)
            ToolOptions::SetNumEditValue(el, std::atoi(Attr(el, "default", "0").c_str()));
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
        if (dialog == "dlg-fx-unsharp" || dialog == "dlg-fx-highpass" || dialog == "dlg-fx-nl" || dialog == "dlg-fx-dog" || dialog == "dlg-fx-edge" ||
            dialog == "dlg-fx-gradient" || dialog == "dlg-fx-cielch" || dialog == "dlg-fx-shadow" || dialog == "dlg-fx-cartoon" ||
            dialog == "dlg-fx-glasstile" || dialog == "dlg-fx-oilify" || dialog == "dlg-fx-photocopy" ||
            dialog == "dlg-fx-slic" || dialog == "dlg-fx-softglow" ||
            dialog == "dlg-fx-waterpixels" || dialog == "dlg-fx-pixelize" || dialog == "dlg-fx-pattern" ||
            dialog == "dlg-fx-raindrops" || dialog == "dlg-fx-blockism" || dialog == "dlg-fx-kuwahara" || dialog == "dlg-fx-posterize" ||
            dialog == "dlg-adj-recolor") {
            static const std::pair<const char*, const char*> defaults[] = {{"um-radius", "3.00"}, {"um-amount", "0.500"},
                {"um-threshold", "0.000"}, {"hp-stddev", "4.00"}, {"hp-contrast", "1.000"}, {"nl-alpha", "0.30"}, {"nl-radius", "0.33"},
                {"dog-r1", "1.00"}, {"dog-r2", "2.00"}, {"ed-amount", "2.000"}, {"cn-dull", "2"}, {"cn-light", "40.00"},
                {"cn-chroma", "40.00"}, {"cn-hue", "3.00"}, {"cn-seed", "0"}, {"sh-v", "10"}, {"sh-h", "10"}, {"sh-op", "50"}, {"sh-blur", "5.0"}, {"ct-radius", "7.000"}, {"ct-black", "0.200"}, {"gt-w", "25"}, {"gt-h", "25"}, {"oi-radius", "4"}, {"oi-exp", "8"}, {"oi-bins", "128"}, {"pc-radius", "10.000"}, {"pc-sharp", "0.500"}, {"pc-black", "0.200"},
                {"pc-white", "0.200"}, {"sl-size", "32"}, {"sl-comp", "20"}, {"sl-iter", "1"}, {"sg-radius", "10.000"}, {"sg-bright", "0.300"},
                {"sg-sharp", "0.850"}, {"wp-size", "32"}, {"wp-smooth", "1.000"}, {"wp-reg", "0"}, {"px-w", "16"}, {"px-h", "16"}, {"pg-size", "16"}, {"pg-angle", "0"}, {"rd-size", "80"}, {"rd-count", "80"}, {"rd-fish", "30"}, {"bk-size", "3.00"}, {"bk-ratio", "1.60"}, {"bk-var", "0.50"},
                {"bk-count", "50"}, {"bk-op", "0.50"}, {"bk-flip", "64"}, {"ku-iter", "2"}, {"ku-radius", "5"}, {"po-smooth", "150.0"},
                {"po-edges", "30.0"}, {"po-paint", "1.00"}, {"po-colors", "12"}, {"po-area", "0"}, {"po-outline", "0.0"}, {"rc-amount", "100"},
                {"rc-clean", "0"}};
            if (dialog == "dlg-fx-shadow")
                SetShadowColor(0x000000);
            for (const char* id : {"ed-alg", "ed-border", "ig-mode", "wp-color", "bk-space", "rc-method", "pg-type"})
                if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id)))
                    select->SetSelection(0);
            for (const auto& [id, value] : defaults)
                if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id)))
                    b->SetValue(value);
            check("nl-atm", true);
            check("nl-opt", false);
            check("nl-edge", false);
        }
        if (dialog == "dlg-fx-gaussian") {
            for (const char* id : {"gb-x", "gb-y"})
                if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(id)))
                    box->SetValue("1.50");
            if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gb-filter")))
                select->SetSelection(0);
            if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gb-abyss")))
                select->SetSelection(1);
            check("gb-link", true);
        }
        if (dialog == "dlg-fx-bevel") {
            ShowBevel(doc::BevelSettings{});
            presetApplied_ = false;
        }
        if (dialog == "dlg-fx-canvas")
            first("cv-dir");
        if (dialog == "dlg-fx-glasstile")
            check("gt-link", true);
        if (dialog == "dlg-fx-oilify")
            check("oi-intensity", true);
        if (dialog == "dlg-fx-blockism")
            check("bk-reverse", false);
        if (dialog == "dlg-fx-posterize")
            check("po-normalize", false);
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
    if (!target_ || !Effect(dialog, fn)) {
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
                             : dialog == "dlg-fx-bevel" ? (bevelOuter_ ? doc::OuterBevelLayer(*target_, before, BevelSettings())
                                                                       : doc::InnerBevelLayer(*target_, before, BevelSettings()))
                                                         : doc::FilterLayer(*target_, before, fn);
    static const std::map<std::string, std::string> names{{"dlg-adj-brightness", "Brightness/Contrast"},
        {"dlg-adj-mixer", "Channel Mixer"}, {"dlg-adj-balance", "Color Balance"}, {"dlg-adj-curves", "Curves"}, {"dlg-adj-gamma", "Gamma Correction"},
        {"dlg-adj-hms", "Highlight/Midtone/Shadow"}, {"dlg-adj-hsl", "Hue/Saturation/Lightness"}, {"dlg-adj-huemap", "Hue Map"},
        {"dlg-adj-levels", "Levels"}, {"dlg-adj-rgb", "Red/Green/Blue"}, {"dlg-adj-threshold", "Threshold"},
        {"dlg-adj-colorize", "Colorize"}, {"dlg-adj-posterize", "Posterize"}, {"dlg-adj-solarize", "Solarize"},
        {"dlg-fx-gaussian", "Gaussian Blur"}, {"dlg-fx-unsharp", "Unsharp Mask"}, {"dlg-fx-highpass", "High Pass"}, {"dlg-fx-nl", "NL Filter"},
        {"dlg-fx-dog", "Difference of Gaussians"}, {"dlg-fx-edge", "Edge Detect"}, {"dlg-fx-gradient", "Image Gradient"},
        {"dlg-fx-cielch", "CIE lch Noise"}, {"dlg-fx-shadow", "Drop Shadow"}, {"dlg-fx-buttonize", "Buttonize"}, {"dlg-fx-chisel", "Chisel"}, {"dlg-fx-cutout", "Cutout"}, {"dlg-fx-bevel", "Inner Bevel"}, {"dlg-fx-canvas", "Apply Canvas"}, {"dlg-fx-cartoon", "Cartoon"}, {"dlg-fx-glasstile", "Glass Tile"}, {"dlg-fx-oilify", "Oilify"}, {"dlg-fx-photocopy", "Photocopy"}, {"dlg-fx-slic", "Simple Linear Iterative Clustering"}, {"dlg-fx-softglow", "Softglow"}, {"dlg-fx-waterpixels", "Waterpixels"}, {"dlg-fx-pixelize", "Pixelize"}, {"dlg-fx-pattern", "Pattern Generator"}, {"dlg-fx-raindrops", "Raindrops"}, {"dlg-fx-blockism", "Blockism"}, {"dlg-fx-kuwahara", "Kuwahara"}, {"dlg-fx-posterize", "Posterize"}, {"dlg-adj-dither", "Dither to Palette"}, {"dlg-adj-recolor", "Recolor to Palette"}};
    const auto it = names.find(dialog);
    const std::string name = dialog == "dlg-fx-bevel" && bevelOuter_ ? "Outer Bevel" : it == names.end() ? "Adjust" : it->second;
    target_->EndEdit(name, changed);
    if (dialog == "dlg-fx-bevel")
        Db().Set(BevelLastKey(), BevelText(BevelSettings(), ';'));
    if (dialog == "dlg-adj-dither" || dialog == "dlg-adj-recolor")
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
        image = nvgCreateImageRGBA(vg, previewW_, previewH_, 0, reinterpret_cast<const unsigned char*>((result ? result_ : preview_).data()));
        dirty = false;
    }
    const int previewImage = image;
    // Centred at 1:1, clipped to the box.
    const float x = std::round(r.x + (r.w - previewW_) / 2), y = std::round(r.y + (r.h - previewH_) / 2);
    nvgSave(vg);
    nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg);
    nvgRect(vg, x, y, float(previewW_), float(previewH_));
    nvgFillPaint(vg, nvgImagePattern(vg, x, y, float(previewW_), float(previewH_), 0, previewImage, 1));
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
        if (target->GetId() == "ib-dial") {
            dialDrag_ = true;
            SetDialAngle(x, y);
            return true;
        }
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
    if (dialDrag_)
        SetDialAngle(x, y);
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
    dialDrag_ = false;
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
        // the small end, as GIMP's blur sizes), and the box leads when the dialog opens.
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
    if (dialog == "dlg-fx-gaussian")
        SyncLinked("gb-x", "gb-y", "gb-link", gaussX_, gaussY_);
    if (dialog == "dlg-fx-glasstile")
        SyncLinked("gt-w", "gt-h", "gt-link", tileX_, tileY_);
    if (dialog == "dlg-fx-pixelize")
        SyncLinked("px-w", "px-h", "px-link", pixelX_, pixelY_);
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
        // The dial shows the angle box's angle.
        if (Rml::Element* dial = doc_->GetElementById("ib-dial"))
            if (auto* b = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ib-angle")))
                if (dial->GetAttribute<Rml::String>("angle", "") != b->GetValue())
                    dial->SetAttribute("angle", b->GetValue());
    }
    // The result preview (and the image, with auto proof) follow the values.
    if (const std::string values = Values(dialog); values != values_) {
        // Settings changed by hand make the preset Custom.
        if (dialog == "dlg-fx-bevel" && !values_.empty() && !presetApplied_)
            if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ib-preset"));
                list && !list->GetValue().empty()) {
                list->SetValue("");
                presetShown_.clear();
                if (Rml::Element* del = doc_->GetElementById("ib-delete"))
                    del->SetAttribute("disabled", "");
            }
        presetApplied_ = false;
        values_ = values;
        doc::AreaFn fn;
        if (Effect(dialog, fn)) {
            result_ = preview_;
            fn(result_, previewW_, previewH_);
            resultDirty_ = true;
            if (autoProof_)
                ShowProof(dialog);
        } else
            result_.clear();
    }
    if (dialog == "dlg-adj-gamma")
        if (Rml::Element* graph = doc_->GetElementById("gm-graph"))
            if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gm-r-v")))
                graph->SetAttribute("gamma", box->GetValue());
}

} // namespace pictur::ui
