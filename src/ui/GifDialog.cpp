// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/GifDialog.hpp"

#include "app/SettingsDb.hpp"
#include "gfx/NvgRenderer.hpp"
#include "ui/SwatchPalette.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <nanovgx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <sstream>

namespace pictur::ui {

namespace {

double Now()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// The palette list's values: the optimized palettes, then the palette files by number.
constexpr const char* kMedianCut = "mc";
constexpr const char* kOctree = "oct";

} // namespace

void GifDialog::LoadPalettes()
{
    if (!palettes_.empty())
        return;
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
            if (colors.size() >= 2)
                palettes_.emplace_back(e.path().stem().string(), std::move(colors));
        }
    std::sort(palettes_.begin(), palettes_.end(), [](const auto& a, const auto& b) {
        return std::lexicographical_compare(a.first.begin(), a.first.end(), b.first.begin(), b.first.end(),
            [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
    });
}

void GifDialog::Open(doc::Document* target)
{
    target_ = target;
    LoadPalettes();
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ga-palette")); list && list->GetNumOptions() == 0) {
        list->Add("Optimized (Median Cut)", kMedianCut);
        list->Add("Optimized (Octree)", kOctree);
        for (size_t i = 0; i < palettes_.size(); ++i)
            list->Add(Escape(palettes_[i].first) + std::format(" ({} colors)", palettes_[i].second.size()), std::to_string(i));
    }
    // The layers made smaller once (their opacity and mask in their alpha), for a quick preview.
    small_.reset();
    key_.clear();
    frames_.clear();
    shown_ = -1;
    if (target) {
        const int w = target->Width(), h = target->Height();
        const float scale = std::min({1.f, float(previewW_) / w, float(previewH_) / h});
        const int sw = std::max(1, int(std::lround(w * scale))), sh = std::max(1, int(std::lround(h * scale)));
        small_ = std::make_unique<doc::Document>(sw, sh, true, 0xFFFFFF);
        bool first = true;
        for (doc::Layer& l : target->Layers()) {
            const std::vector<doc::Rgba>& px = l.Colors();
            if (px.size() != size_t(w) * h)
                continue;
            const int index = first ? 0 : small_->AddLayer(l.name);
            first = false;
            doc::Layer& s = small_->Layers()[size_t(index)];
            s.name = l.name;
            s.visible = l.visible;
            s.px.assign(size_t(sw) * sh, doc::Rgba{0, 0, 0, 0});
            // Each small pixel the average of the pixels it covers (colours weighted by their alpha).
            for (int y = 0; y < sh; ++y) {
                const int y0 = y * h / sh, y1 = std::max(y0 + 1, (y + 1) * h / sh);
                for (int x = 0; x < sw; ++x) {
                    const int x0 = x * w / sw, x1 = std::max(x0 + 1, (x + 1) * w / sw);
                    double r = 0, g = 0, b = 0, a = 0;
                    int count = 0;
                    for (int yy = y0; yy < y1; ++yy)
                        for (int xx = x0; xx < x1; ++xx) {
                            const size_t i = size_t(yy) * w + xx;
                            const doc::Rgba p = px[i];
                            const double pa = p.a * l.opacity * l.MaskAt(i) / 255.0;
                            r += p.r * pa, g += p.g * pa, b += p.b * pa, a += pa;
                            ++count;
                        }
                    if (a > 0)
                        s.px[size_t(y) * sw + x] = {uint8_t(std::lround(r / a)), uint8_t(std::lround(g / a)), uint8_t(std::lround(b / a)),
                            uint8_t(std::lround(a / count))};
                }
            }
        }
    }
    // The options used last time.
    doc::GifAnimationOptions o;
    std::istringstream in(Db().Get("gifanim.options", ""));
    int order = 0, combine = 0, skip = 1, ping = 0, names = 1, loop = 1, transparent = 1, serp = 1, opt = 1, dither = 1, kind = 0, palette = -1;
    unsigned bg = 0xFFFFFF;
    if (in >> order >> combine >> skip >> ping >> o.delayMs >> o.lastDelayMs >> names >> loop >> o.plays >> transparent >> std::hex >> bg >> std::dec >>
        o.alphaThreshold >> kind >> palette >> o.colors >> dither >> o.strength >> serp >> opt) {
        o.bottomFirst = order == 0, o.combine = combine, o.skipHidden = skip, o.pingPong = ping, o.delayFromNames = names, o.loopForever = loop;
        o.transparent = transparent, o.background = bg, o.serpentine = serp, o.optimize = opt;
        o.dither = doc::Dither(std::clamp(dither, 0, 8));
        o.paletteKind = palette >= 0 && palette < int(palettes_.size()) ? 2 : std::clamp(kind, 0, 1);
        if (o.paletteKind == 2)
            o.fixed = palettes_[size_t(palette)].second;
        Show(o);
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ga-palette")); list && o.paletteKind == 2)
            list->SetSelection(palette + 2);
    } else {
        Show(o);
    }
    startedAt_ = Now();
}

void GifDialog::Command(const std::string& cmd)
{
    if (cmd == "ga.reset")
        Show(doc::GifAnimationOptions{});
}

void GifDialog::SetBackground(unsigned rgb)
{
    background_ = rgb & 0xFFFFFF;
    if (Rml::Element* swatch = doc_->GetElementById("ga-bg"))
        swatch->SetProperty("background-color", std::format("#{:06x}", background_));
}

void GifDialog::Show(const doc::GifAnimationOptions& o)
{
    auto check = [&](const char* id, bool on) {
        if (Rml::Element* el = doc_->GetElementById(id))
            on ? el->SetAttribute("checked", "") : el->RemoveAttribute("checked");
    };
    auto num = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    auto select = [&](const char* id, int i) {
        if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id)))
            list->SetSelection(i);
    };
    select("ga-order", o.bottomFirst ? 0 : 1);
    select("ga-mode", o.combine ? 1 : 0);
    check("ga-skiphidden", o.skipHidden);
    check("ga-pingpong", o.pingPong);
    num("ga-delay", o.delayMs);
    num("ga-lastdelay", o.lastDelayMs);
    check("ga-names", o.delayFromNames);
    check("ga-loop", o.loopForever);
    num("ga-plays", o.plays);
    check("ga-transparent", o.transparent);
    SetBackground(o.background);
    num("ga-threshold", o.alphaThreshold);
    select("ga-palette", std::clamp(o.paletteKind, 0, 1));
    num("ga-colors", o.colors);
    select("ga-dither", int(o.dither));
    num("ga-strength", int(std::lround(o.strength)));
    check("ga-serpentine", o.serpentine);
    check("ga-optimize", o.optimize);
}

doc::GifAnimationOptions GifDialog::Read() const
{
    auto checked = [&](const char* id) {
        Rml::Element* el = doc_->GetElementById(id);
        return el && el->HasAttribute("checked");
    };
    auto num = [&](const char* id, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? ToolOptions::NumEditValue(el) : fallback;
    };
    auto value = [&](const char* id) {
        auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id));
        return list ? std::string(list->GetValue()) : std::string();
    };
    doc::GifAnimationOptions o;
    o.bottomFirst = value("ga-order") != "1";
    o.combine = value("ga-mode") == "1";
    o.skipHidden = checked("ga-skiphidden");
    o.pingPong = checked("ga-pingpong");
    o.delayMs = std::clamp(num("ga-delay", 100), 20, 60000);
    o.lastDelayMs = std::clamp(num("ga-lastdelay", 0), 0, 60000);
    o.delayFromNames = checked("ga-names");
    o.loopForever = checked("ga-loop");
    o.plays = std::clamp(num("ga-plays", 1), 1, 1000);
    o.transparent = checked("ga-transparent");
    o.background = background_;
    o.alphaThreshold = std::clamp(num("ga-threshold", 128), 1, 255);
    const std::string palette = value("ga-palette");
    if (palette == kOctree) {
        o.paletteKind = 1;
    } else if (palette != kMedianCut && !palette.empty()) {
        const int i = std::atoi(palette.c_str());
        if (i >= 0 && i < int(palettes_.size()))
            o.paletteKind = 2, o.fixed = palettes_[size_t(i)].second;
    }
    o.colors = std::clamp(num("ga-colors", 256), 2, 256);
    o.dither = doc::Dither(std::clamp(std::atoi(value("ga-dither").c_str()), 0, 8));
    o.strength = std::clamp(num("ga-strength", 100), 0, 100);
    o.serpentine = checked("ga-serpentine");
    o.optimize = checked("ga-optimize");
    return o;
}

std::string GifDialog::Serialize(const doc::GifAnimationOptions& o, int palette)
{
    return std::format("{} {} {} {} {} {} {} {} {} {} {:06x} {} {} {} {} {} {} {} {}", o.bottomFirst ? 0 : 1, int(o.combine), int(o.skipHidden),
        int(o.pingPong), o.delayMs, o.lastDelayMs, int(o.delayFromNames), int(o.loopForever), o.plays, int(o.transparent), o.background,
        o.alphaThreshold, o.paletteKind, palette, o.colors, int(o.dither), int(std::lround(o.strength)), int(o.serpentine), int(o.optimize));
}

doc::GifAnimationOptions GifDialog::Options()
{
    const doc::GifAnimationOptions o = Read();
    int palette = -1;
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ga-palette")); list && o.paletteKind == 2)
        palette = std::atoi(std::string(list->GetValue()).c_str());
    Db().Set("gifanim.options", Serialize(o, palette));
    return o;
}

void GifDialog::Update()
{
    if (!small_)
        return;
    const doc::GifAnimationOptions o = Read();
    std::string palette;
    if (auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ga-palette")))
        palette = list->GetValue();
    // Colours are left out of the key only for the Colors box with a palette file, where it does nothing.
    const std::string key = Serialize(o, o.paletteKind == 2 ? std::atoi(palette.c_str()) : -1);
    if (key == key_)
        return;
    key_ = key;
    // Dimmed: what does nothing with these settings.
    auto enable = [&](const char* id, bool on) {
        if (Rml::Element* el = doc_->GetElementById(id))
            el->SetClass("disabled", !on);
    };
    enable("ga-plays", !o.loopForever);
    enable("ga-colors", o.paletteKind != 2);
    enable("ga-strength", o.dither != doc::Dither::None);
    std::vector<doc::GifFrameRgba> frames = doc::GifFrames(*small_, o);
    frameW_ = small_->Width(), frameH_ = small_->Height();
    std::vector<std::vector<uint8_t>> index;
    int transparent = -1;
    const std::vector<doc::Rgba> colors = frames.empty() ? std::vector<doc::Rgba>{}
                                                         : doc::QuantizeGifFrames(frames, frameW_, frameH_, o, index, transparent);
    frames_.clear();
    delays_.clear();
    for (size_t f = 0; f < index.size(); ++f) {
        std::vector<doc::Rgba> px(index[f].size());
        for (size_t i = 0; i < px.size(); ++i)
            px[i] = int(index[f][i]) == transparent ? doc::Rgba{0, 0, 0, 0} : colors[index[f][i]];
        frames_.push_back(std::move(px));
        delays_.push_back(frames[f].delayMs);
    }
    shown_ = -1;
    startedAt_ = Now();
    int total = 0;
    for (int d : delays_)
        total += d;
    if (Rml::Element* info = doc_->GetElementById("ga-info")) {
        const std::string text = target_ ? std::format("{} frames, {} x {} pixels, {:.2f} seconds{}, {} colors", frames_.size(), target_->Width(),
                                               target_->Height(), total / 1000.0, o.loopForever ? " (looping)" : "",
                                               colors.size() - (transparent >= 0 ? 1 : 0))
                                         : std::string();
        info->SetInnerRML(frames_.empty() ? std::string("No layers to make frames of.") : Escape(text));
    }
}

double GifDialog::FrameDue(double) const
{
    if (frames_.size() < 2)
        return 1.0;
    int total = 0;
    for (int d : delays_)
        total += d;
    if (total <= 0)
        return 1.0;
    // The time to the next frame change.
    double t = std::fmod((Now() - startedAt_) * 1000.0, double(total));
    for (int d : delays_) {
        if (t < d)
            return std::max(0.005, (d - t) / 1000.0);
        t -= d;
    }
    return 0.005;
}

void GifDialog::DrawPreview(NVGcontext* vg, const Rect& r)
{
    if (vg_ != vg) {
        vg_ = vg;
        image_ = -1;
    }
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    // A light checkerboard shows through the see-through parts.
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
    if (!frames_.empty()) {
        // The frame for now, by the delays.
        int frame = 0;
        int total = 0;
        for (int d : delays_)
            total += d;
        if (total > 0) {
            double t = std::fmod((Now() - startedAt_) * 1000.0, double(total));
            for (size_t f = 0; f < delays_.size(); ++f) {
                if (t < delays_[f]) {
                    frame = int(f);
                    break;
                }
                t -= delays_[f];
            }
        }
        if (image_ >= 0 && (imageW_ != frameW_ || imageH_ != frameH_))
            nvgDeleteImage(vg, image_), image_ = -1, shown_ = -1;
        const auto* data = reinterpret_cast<const unsigned char*>(frames_[size_t(frame)].data());
        if (image_ < 0) {
            image_ = nvgCreateImageRGBA(vg, frameW_, frameH_, NVG_IMAGE_NEAREST, data), imageW_ = frameW_, imageH_ = frameH_;
            shown_ = frame;
        } else if (shown_ != frame) {
            nvgUpdateImage(vg, image_, data);
            shown_ = frame;
        }
        const float x = std::floor(r.x + (r.w - frameW_) / 2), y = std::floor(r.y + (r.h - frameH_) / 2);
        nvgBeginPath(vg);
        nvgRect(vg, x, y, float(frameW_), float(frameH_));
        nvgFillPaint(vg, nvgImagePattern(vg, x, y, float(frameW_), float(frameH_), 0, image_, 1));
        nvgFill(vg);
    }
    nvgRestore(vg);
}

} // namespace pictur::ui
