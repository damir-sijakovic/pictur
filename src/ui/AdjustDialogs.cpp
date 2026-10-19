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
#include <cstdlib>
#include <format>
#include <numbers>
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
    nvgFillColor(vg, Rgb(0xD4D0C8));
    nvgFill(vg);
    auto line = [&](float x0, float y0, float x1, float y1, unsigned c) {
        nvgBeginPath(vg);
        nvgMoveTo(vg, x0, y0);
        nvgLineTo(vg, x1, y1);
        nvgStrokeColor(vg, Rgb(c));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    };
    line(-w, bottom, -w, shoulder, 0xFFFFFF);
    line(-w, shoulder, 0, top, 0xFFFFFF);
    line(0, top, w, shoulder, 0x404040);
    line(w, shoulder, w, bottom, 0x404040);
    line(w, bottom, -w, bottom, 0x404040);
    line(w - 1, shoulder + 1, w - 1, bottom - 1, 0x808080);
    line(w - 1, bottom - 1, -w + 1, bottom - 1, 0x808080);
    nvgRestore(vg);
}

// A sunken channel line along the bar.
void DrawChannel(NVGcontext* vg, float x0, float y0, float x1, float y1)
{
    Fill(vg, x0, y0, x1 - x0, 1, 0x808080);
    Fill(vg, x0, y0, 1, y1 - y0, 0x808080);
    Fill(vg, x0 + 1, y0 + 1, x1 - x0 - 2, 1, 0x404040);
    Fill(vg, x0, y1 - 1, x1 - x0, 1, 0xFFFFFF);
    Fill(vg, x1 - 1, y0, 1, y1 - y0, 0xFFFFFF);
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
        {"adj.threshold", "dlg-adj-threshold"}};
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
    balanceShown_ = -1;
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
    return false;
}

bool AdjustDialogs::Checked(const char* id) const
{
    Rml::Element* el = doc_->GetElementById(id);
    return el && el->HasAttribute("checked");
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

std::string AdjustDialogs::Values(const std::string& dialog) const
{
    // Every field's value in the dialog, in order.
    std::string out;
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
    if (dialog == "dlg-adj-mixer") // all channels' settings, not just the ones shown
        for (const doc::MixerChannel& m : {mixer_[0], mixer_[1], mixer_[2], mono_})
            out += std::format("{},{},{},{};", m.red, m.green, m.blue, m.constant);
    if (dialog == "dlg-adj-balance")
        for (const doc::BalanceRange& b : balance_)
            out += std::format("{},{},{};", b.cyanRed, b.magentaGreen, b.yellowBlue);
    return out;
}

void AdjustDialogs::ShowProof(const std::string& dialog)
{
    doc::PixelOp op;
    if (!target_ || !Op(dialog, op))
        return;
    if (original_.empty())
        original_ = target_->Current().px;
    doc::AdjustLayer(*target_, original_, op);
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
    doc::PixelOp op;
    if (!target_ || !Op(dialog, op)) {
        RestoreImage();
        return {};
    }
    // From the image as it was, so the undo step holds the real before.
    RestoreImage();
    const std::vector<doc::Rgba> before = target_->Current().px;
    target_->BeginEdit();
    const doc::IRect changed = doc::AdjustLayer(*target_, before, op);
    const std::string name = dialog == "dlg-adj-brightness" ? "Brightness/Contrast" : dialog == "dlg-adj-mixer" ? "Channel Mixer"
        : dialog == "dlg-adj-balance"                                                                       ? "Color Balance"
                                                                                                            : "Adjust";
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

    // Curves graph: white, a 4 x 4 grid and the curve through its points (attr points = "x,y x,y ..." in 0..255).
    renderer.SetPainter("curve-graph", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        Fill(vg, r.x, r.y, r.w, r.h, 0xFFFFFF);
        for (int i = 1; i < 4; ++i) {
            Fill(vg, std::round(r.x + r.w * i / 4), r.y, 1, r.h, 0x000000);
            Fill(vg, r.x, std::round(r.y + r.h * i / 4), r.w, 1, 0x000000);
        }
        std::vector<float> pts = Numbers(Attr(el, "points", "0,0 255,255"));
        auto at = [&](size_t i) { return std::pair{r.x + pts[i] / 255.f * (r.w - 1), r.Bottom() - 1 - pts[i + 1] / 255.f * (r.h - 1)}; };
        // A dotted red line: a pixel every other pixel along each segment.
        for (size_t i = 2; i + 1 < pts.size(); i += 2) {
            const auto [xa, ya] = at(i - 2);
            const auto [xb, yb] = at(i);
            const int n = std::max(1, int(std::hypot(xb - xa, yb - ya) / 2));
            for (int k = 0; k <= n; ++k)
                Fill(vg, std::round(xa + (xb - xa) * k / n), std::round(ya + (yb - ya) * k / n), 1, 1, 0xFF0000);
        }
        for (size_t i = 0; i + 1 < pts.size(); i += 2) {
            const auto [x, y] = at(i);
            nvgBeginPath(vg);
            nvgRect(vg, std::round(x) - 2.5f, std::round(y) - 2.5f, 5, 5);
            nvgFillColor(vg, Rgb(0xFFFFFF));
            nvgFill(vg);
            nvgStrokeColor(vg, Rgb(0x000000));
            nvgStroke(vg);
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
    Rml::Element* track = ClosestClass(event.GetTargetElement(), "trackbar");
    if (!track)
        return false;
    drag_ = track;
    SetTrackFromMouse(track, x, y);
    return true;
}

void AdjustDialogs::OnMouseMove(float x, float y)
{
    if (drag_)
        SetTrackFromMouse(drag_, x, y);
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
        const bool gamma = Attr(t, "gamma") == "1";
        const std::string value = Attr(t, "value", "0"), text = box->GetValue();
        auto shown = [&](const std::string& v) {
            return gamma ? std::format("{:.2f}", std::pow(5.0, std::atof(v.c_str()) / 100.0)) : v;
        };
        if (lastTrack_[t] != value || lastText_[t].empty()) {
            box->SetValue(shown(value));
            if (lastTrack_[t] != value && !lastTrack_[t].empty())
                linkedValue = value;
        } else if (lastText_[t] != text && !text.empty()) {
            const double v = std::atof(text.c_str());
            const double track = gamma ? std::log(std::max(0.01, v)) / std::log(5.0) * 100.0 : v;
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
    // The result preview (and the image, with auto proof) follow the values.
    if (const std::string values = Values(dialog); values != values_) {
        values_ = values;
        doc::PixelOp op;
        if (Op(dialog, op)) {
            result_ = preview_;
            doc::ApplyOp(result_, op);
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
