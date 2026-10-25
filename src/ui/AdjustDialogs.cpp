#include "ui/AdjustDialogs.hpp"

#include "gfx/NvgRenderer.hpp"
#include "gfx/Painters.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <nanovgx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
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
        {"fx.noise.cielch", "dlg-fx-cielch"}, {"fx.3d.shadow", "dlg-fx-shadow"}};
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
    previewDirty_ = true;
    target_ = &d;
    original_.clear();
    mixerShown_ = -1;
    gaussX_.clear();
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

void AdjustDialogs::SyncGaussian()
{
    // With Link, a size set in one box (or by its slider) goes into the other.
    auto* x = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gb-x"));
    auto* y = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("gb-y"));
    if (!x || !y)
        return;
    if (Checked("gb-link") && !gaussX_.empty()) {
        if (x->GetValue() != gaussX_ && x->GetValue() != y->GetValue())
            y->SetValue(x->GetValue());
        else if (y->GetValue() != gaussY_ && y->GetValue() != x->GetValue())
            x->SetValue(y->GetValue());
    }
    gaussX_ = x->GetValue();
    gaussY_ = y->GetValue();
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
    std::string out = dialog == "dlg-fx-shadow" ? std::format("{:06x};", shadowColor_) : std::string();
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
        if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(el))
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
            dialog == "dlg-fx-gradient" || dialog == "dlg-fx-cielch" || dialog == "dlg-fx-shadow") {
            static const std::pair<const char*, const char*> defaults[] = {{"um-radius", "3.00"}, {"um-amount", "0.500"},
                {"um-threshold", "0.000"}, {"hp-stddev", "4.00"}, {"hp-contrast", "1.000"}, {"nl-alpha", "0.30"}, {"nl-radius", "0.33"},
                {"dog-r1", "1.00"}, {"dog-r2", "2.00"}, {"ed-amount", "2.000"}, {"cn-dull", "2"}, {"cn-light", "40.00"},
                {"cn-chroma", "40.00"}, {"cn-hue", "3.00"}, {"cn-seed", "0"}, {"sh-v", "10"}, {"sh-h", "10"}, {"sh-op", "50"}, {"sh-blur", "5.0"}};
            if (dialog == "dlg-fx-shadow")
                SetShadowColor(0x000000);
            for (const char* id : {"ed-alg", "ed-border", "ig-mode"})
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
    const doc::IRect changed = dialog == "dlg-fx-shadow" ? doc::DropShadowLayer(*target_, before, ShadowSettings()) : doc::FilterLayer(*target_, before, fn);
    static const std::map<std::string, std::string> names{{"dlg-adj-brightness", "Brightness/Contrast"},
        {"dlg-adj-mixer", "Channel Mixer"}, {"dlg-adj-balance", "Color Balance"}, {"dlg-adj-curves", "Curves"}, {"dlg-adj-gamma", "Gamma Correction"},
        {"dlg-adj-hms", "Highlight/Midtone/Shadow"}, {"dlg-adj-hsl", "Hue/Saturation/Lightness"}, {"dlg-adj-huemap", "Hue Map"},
        {"dlg-adj-levels", "Levels"}, {"dlg-adj-rgb", "Red/Green/Blue"}, {"dlg-adj-threshold", "Threshold"},
        {"dlg-adj-colorize", "Colorize"}, {"dlg-adj-posterize", "Posterize"}, {"dlg-adj-solarize", "Solarize"},
        {"dlg-fx-gaussian", "Gaussian Blur"}, {"dlg-fx-unsharp", "Unsharp Mask"}, {"dlg-fx-highpass", "High Pass"}, {"dlg-fx-nl", "NL Filter"},
        {"dlg-fx-dog", "Difference of Gaussians"}, {"dlg-fx-edge", "Edge Detect"}, {"dlg-fx-gradient", "Image Gradient"},
        {"dlg-fx-cielch", "CIE lch Noise"}, {"dlg-fx-shadow", "Drop Shadow"}};
    const auto it = names.find(dialog);
    const std::string name = it == names.end() ? "Adjust" : it->second;
    target_->EndEdit(name, changed);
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
        SyncGaussian();
    // The result preview (and the image, with auto proof) follow the values.
    if (const std::string values = Values(dialog); values != values_) {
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
