// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/ColorDialog.hpp"

#include "gfx/NvgRenderer.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <nanovgx.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <vector>

namespace pictur::ui {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kRingWidth = 14;

const char* const kFieldIds[6] = {"cd-red", "cd-green", "cd-blue", "cd-hue", "cd-sat", "cd-light"};

// PSP's basic colours: one row per hue (red, yellow, green, cyan, blue, magenta); columns go from the
// pure colour through darker shades to lighter tints, the last column is a grey ramp.
std::vector<unsigned> BasicColors()
{
    static const unsigned hues[6] = {0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF};
    static const int greys[6] = {0x00, 0x40, 0x80, 0xA0, 0xC0, 0xFF};
    std::vector<unsigned> out;
    for (int row = 0; row < 6; ++row) {
        const unsigned c = hues[row];
        auto scale = [&](float k) {
            auto ch = [&](int shift) { return unsigned(std::lround(((c >> shift) & 255) * k)) << shift; };
            return ch(16) | ch(8) | ch(0);
        };
        auto tint = [&](float k) { // mix toward white
            auto ch = [&](int shift) {
                const float v = float((c >> shift) & 255);
                return unsigned(std::lround(v + (255 - v) * k)) << shift;
            };
            return ch(16) | ch(8) | ch(0);
        };
        out.push_back(c);
        out.push_back(scale(0.25f));
        out.push_back(scale(0.5f));
        out.push_back(scale(0.75f));
        out.push_back(tint(0.5f));
        out.push_back(tint(0.66f));
        out.push_back(tint(0.83f));
        out.push_back(unsigned(greys[row]) * 0x010101u);
    }
    return out;
}

struct Wheel {
    float cx, cy, outer, inner, sqX, sqY, side;
};

Wheel Geometry(const Rect& r)
{
    Wheel w;
    w.cx = r.x + r.w / 2;
    w.cy = r.y + r.h / 2;
    w.outer = std::floor(std::min(r.w, r.h) / 2) - 8;
    w.inner = w.outer - kRingWidth;
    w.side = std::floor(w.inner * std::sqrt(2.f)) - 10;
    w.sqX = std::round(w.cx - w.side / 2);
    w.sqY = std::round(w.cy - w.side / 2);
    return w;
}

// Position on the ring for a hue (0..255): red at the top, increasing counter-clockwise.
void HuePoint(const Wheel& w, float hue, float radius, float& x, float& y)
{
    const float a = hue / 255.f * 2 * kPi;
    x = w.cx - radius * std::sin(a);
    y = w.cy - radius * std::cos(a);
}

} // namespace

ColorDialog::ColorDialog(Rml::ElementDocument* doc) : doc_(doc)
{
    custom_.fill(0xFFFFFF);
}

void ColorDialog::RgbToHsl(unsigned rgb, float& h, float& s, float& l)
{
    const float r = ((rgb >> 16) & 255) / 255.f, g = ((rgb >> 8) & 255) / 255.f, b = (rgb & 255) / 255.f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    l = (mx + mn) / 2;
    s = d <= 0 ? 0 : d / (1 - std::fabs(2 * l - 1));
    float hh = 0;
    if (d > 0) {
        if (mx == r)
            hh = std::fmod((g - b) / d + 6, 6.f);
        else if (mx == g)
            hh = (b - r) / d + 2;
        else
            hh = (r - g) / d + 4;
    }
    h = hh / 6 * 255;
    s *= 255;
    l *= 255;
}

unsigned ColorDialog::HslToRgb(float h, float s, float l)
{
    const float hh = std::fmod(h / 255.f * 6, 6.f), ss = std::clamp(s / 255.f, 0.f, 1.f), ll = std::clamp(l / 255.f, 0.f, 1.f);
    const float c = (1 - std::fabs(2 * ll - 1)) * ss, x = c * (1 - std::fabs(std::fmod(hh, 2.f) - 1)), m = ll - c / 2;
    float r = 0, g = 0, b = 0;
    switch (int(hh)) {
    case 0: r = c, g = x; break;
    case 1: r = x, g = c; break;
    case 2: g = c, b = x; break;
    case 3: g = x, b = c; break;
    case 4: r = x, b = c; break;
    default: r = c, b = x; break;
    }
    auto q = [](float v) { return unsigned(std::clamp(std::lround(v * 255), 0l, 255l)); };
    return q(r + m) << 16 | q(g + m) << 8 | q(b + m);
}

void ColorDialog::BuildGrids()
{
    if (Rml::Element* basic = doc_->GetElementById("cd-basic"); basic && basic->GetNumChildren() == 0) {
        std::string rml;
        for (unsigned c : BasicColors())
            rml += std::format(R"(<div class="cd-swatch" color="{}" style="background-color: {};"/>)", Hex(c), Hex(c));
        basic->SetInnerRML(rml);
    }
    if (Rml::Element* custom = doc_->GetElementById("cd-custom")) {
        std::string rml;
        for (int i = 0; i < 16; ++i)
            rml += std::format(R"(<div class="cd-swatch custom{}" slot="{}" color="{}" style="background-color: {};"/>)", i == customSlot_ ? " slot" : "",
                i, Hex(custom_[size_t(i)]), Hex(custom_[size_t(i)]));
        custom->SetInnerRML(rml);
    }
}

void ColorDialog::Prepare(const std::string& title, unsigned rgb, AcceptFn onAccept)
{
    onAccept_ = std::move(onAccept);
    old_ = rgb;
    if (Rml::Element* t = doc_->GetElementById("cd-title"))
        t->SetInnerRML(Escape(title));
    ToolOptions::BuildNumEdits(doc_->GetElementById("dlg-color"));
    BuildGrids();
    if (Rml::Element* old = doc_->GetElementById("cd-old"))
        old->SetProperty("background-color", Hex(old_));
    SetRgb(rgb, false);
}

void ColorDialog::Accept() const
{
    if (onAccept_)
        onAccept_(rgb_);
}

void ColorDialog::SetRgb(unsigned rgb, bool keepHue)
{
    rgb_ = rgb & 0xFFFFFF;
    float h, s, l;
    RgbToHsl(rgb_, h, s, l);
    // Greys have no hue: keep the ring where it was.
    if (!(keepHue && s < 0.5f))
        h_ = h;
    s_ = s;
    l_ = l;
    WriteFields();
}

void ColorDialog::SetHsl(float h, float s, float l)
{
    h_ = std::fmod(h + 255.f, 255.f);
    s_ = std::clamp(s, 0.f, 255.f);
    l_ = std::clamp(l, 0.f, 255.f);
    rgb_ = HslToRgb(h_, s_, l_);
    WriteFields();
}

void ColorDialog::WriteFields()
{
    const int values[6] = {int((rgb_ >> 16) & 255), int((rgb_ >> 8) & 255), int(rgb_ & 255), int(std::lround(h_)) % 256,
        int(std::lround(s_)), int(std::lround(l_))};
    for (int i = 0; i < 6; ++i) {
        if (Rml::Element* f = doc_->GetElementById(kFieldIds[i]))
            ToolOptions::SetNumEditValue(f, values[i]);
        shown_[size_t(i)] = values[i];
    }
    if (auto* html = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("cd-html"))) {
        const std::string code = std::format("#{:06X}", rgb_);
        if (html->GetValue() != code)
            html->SetValue(code);
    }
    if (Rml::Element* nc = doc_->GetElementById("cd-new"))
        nc->SetProperty("background-color", Hex(rgb_));
    // The S and L bars show the current hue.
    if (Rml::Element* bar = doc_->GetElementById("cd-sat"); bar && bar->QuerySelector(".bar .fill"))
        bar->QuerySelector(".bar .fill")->SetProperty("background-color", Hex(HslToRgb(h_, 255, 128)));
    if (Rml::Element* wheel = doc_->GetElementById("cd-wheel"))
        wheel->SetAttribute("v", std::format("{}", rgb_ ^ unsigned(h_ * 1000))); // repaint marker
}

void ColorDialog::Update()
{
    int values[6];
    bool changedRgb = false, changedHsl = false;
    for (int i = 0; i < 6; ++i) {
        Rml::Element* f = doc_->GetElementById(kFieldIds[i]);
        values[i] = f ? ToolOptions::NumEditValue(f) : shown_[size_t(i)];
        if (values[i] != shown_[size_t(i)])
            (i < 3 ? changedRgb : changedHsl) = true;
    }
    if (changedRgb)
        SetRgb(unsigned(values[0]) << 16 | unsigned(values[1]) << 8 | unsigned(values[2]), true);
    else if (changedHsl)
        SetHsl(float(values[3]), float(values[4]), float(values[5]));
}

void ColorDialog::PickWheel(float x, float y, bool start)
{
    Rml::Element* wheel = doc_->GetElementById("cd-wheel");
    if (!wheel)
        return;
    const Rml::Vector2f p = Pos(wheel), sz = Size(wheel);
    const Wheel w = Geometry({p.x, p.y, sz.x, sz.y});
    if (start) {
        const float d = std::hypot(x - w.cx, y - w.cy);
        if (d >= w.inner - 2 && d <= w.outer + 4)
            drag_ = Drag::Ring;
        else if (x >= w.sqX && y >= w.sqY && x < w.sqX + w.side && y < w.sqY + w.side)
            drag_ = Drag::Square;
        else
            drag_ = Drag::None;
    }
    if (drag_ == Drag::Ring) {
        // Counter-clockwise from the top.
        float a = std::atan2(-(x - w.cx), -(y - w.cy));
        if (a < 0)
            a += 2 * kPi;
        SetHsl(a / (2 * kPi) * 255, s_, l_);
    } else if (drag_ == Drag::Square) {
        const float sat = std::clamp((x - w.sqX) / (w.side - 1), 0.f, 1.f) * 255;
        const float light = std::clamp((y - w.sqY) / (w.side - 1), 0.f, 1.f) * 255;
        SetHsl(h_, sat, light);
    }
}

bool ColorDialog::OnMouseDown(Rml::Event& event, float x, float y)
{
    Rml::Element* target = event.GetTargetElement();
    if (target->GetId() == "cd-wheel") {
        PickWheel(x, y, true);
        return drag_ != Drag::None;
    }
    return false;
}

void ColorDialog::OnMouseMove(float x, float y)
{
    if (drag_ != Drag::None)
        PickWheel(x, y, false);
}

void ColorDialog::OnMouseUp()
{
    drag_ = Drag::None;
}

bool ColorDialog::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (!IsInside(target, doc_->GetElementById("dlg-color")))
        return false;
    if (target->IsClassSet("cd-swatch")) {
        if (target->HasAttribute("slot")) {
            customSlot_ = target->GetAttribute<int>("slot", 0);
            Rml::ElementList slots;
            doc_->QuerySelectorAll(slots, "#cd-custom .cd-swatch");
            for (Rml::Element* sl : slots)
                sl->SetClass("slot", sl == target);
        }
        const std::string c = Attr(target, "color");
        if (c.size() == 7)
            SetRgb(unsigned(std::stoul(c.substr(1), nullptr, 16)), false);
        return true;
    }
    if (target->GetId() == "cd-add") {
        // Stores the colour in the selected custom slot and moves to the next one, like Windows.
        custom_[size_t(customSlot_)] = rgb_;
        customSlot_ = (customSlot_ + 1) % 16;
        BuildGrids();
        return true;
    }
    if (target->GetId() == "cd-old") {
        SetRgb(old_, false);
        return true;
    }
    return false;
}

bool ColorDialog::OnChange(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (target->GetId() == "cd-html") {
        auto* html = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target);
        std::string v = html ? html->GetValue() : std::string();
        if (!v.empty() && v[0] == '#')
            v.erase(0, 1);
        if (v.size() == 6 && v.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
            SetRgb(unsigned(std::stoul(v, nullptr, 16)), false);
        return true;
    }
    return false;
}

void ColorDialog::DrawWheel(NVGcontext* vg, const Rect& r)
{
    const Wheel w = Geometry(r);
    const int ringSize = int(w.outer * 2) + 2;
    if (ringTex_ < 0 || ringSize_ != ringSize) {
        if (ringTex_ >= 0)
            nvgDeleteImage(vg, ringTex_);
        // The ring: hue by angle, anti-aliased edges in the alpha channel.
        std::vector<unsigned char> px(size_t(ringSize) * ringSize * 4, 0);
        const float c = float(ringSize) / 2;
        for (int y = 0; y < ringSize; ++y)
            for (int x = 0; x < ringSize; ++x) {
                const float dx = float(x) + .5f - c, dy = float(y) + .5f - c, d = std::hypot(dx, dy);
                const float cover = std::clamp(w.outer - d + .5f, 0.f, 1.f) * std::clamp(d - w.inner + .5f, 0.f, 1.f);
                if (cover <= 0)
                    continue;
                float a = std::atan2(-dx, -dy);
                if (a < 0)
                    a += 2 * kPi;
                const unsigned rgb = HslToRgb(a / (2 * kPi) * 255, 255, 128);
                unsigned char* p = &px[(size_t(y) * ringSize + x) * 4];
                p[0] = (rgb >> 16) & 255;
                p[1] = (rgb >> 8) & 255;
                p[2] = rgb & 255;
                p[3] = (unsigned char)std::lround(cover * 255);
            }
        ringTex_ = nvgCreateImageRGBA(vg, ringSize, ringSize, 0, px.data());
        ringSize_ = ringSize;
    }
    const int side = int(w.side);
    if (squareTex_ < 0 || squareSize_ != side || squareHue_ != h_) {
        // Saturation left to right, lightness top (black) to bottom (white), for the current hue.
        std::vector<unsigned char> px(size_t(side) * side * 4);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const unsigned rgb = HslToRgb(h_, float(x) / float(side - 1) * 255, float(y) / float(side - 1) * 255);
                unsigned char* p = &px[(size_t(y) * side + x) * 4];
                p[0] = (rgb >> 16) & 255;
                p[1] = (rgb >> 8) & 255;
                p[2] = rgb & 255;
                p[3] = 255;
            }
        if (squareTex_ >= 0 && squareSize_ == side)
            nvgUpdateImage(vg, squareTex_, px.data());
        else {
            if (squareTex_ >= 0)
                nvgDeleteImage(vg, squareTex_);
            squareTex_ = nvgCreateImageRGBA(vg, side, side, 0, px.data());
        }
        squareSize_ = side;
        squareHue_ = h_;
    }

    const float rx = w.cx - float(ringSize) / 2, ry = w.cy - float(ringSize) / 2;
    nvgBeginPath(vg);
    nvgRect(vg, rx, ry, float(ringSize), float(ringSize));
    nvgFillPaint(vg, nvgImagePattern(vg, rx, ry, float(ringSize), float(ringSize), 0, ringTex_, 1));
    nvgFill(vg);
    nvgBeginPath(vg);
    nvgRect(vg, w.sqX, w.sqY, w.side, w.side);
    nvgFillPaint(vg, nvgImagePattern(vg, w.sqX, w.sqY, w.side, w.side, 0, squareTex_, 1));
    nvgFill(vg);

    // Markers: small open circles, black or white for contrast.
    auto marker = [&](float x, float y, bool dark) {
        nvgBeginPath(vg);
        nvgCircle(vg, x, y, 4.5f);
        nvgStrokeColor(vg, dark ? nvgRGB(0, 0, 0) : nvgRGB(255, 255, 255));
        nvgStrokeWidth(vg, 1.2f);
        nvgStroke(vg);
    };
    float hx, hy;
    HuePoint(w, h_, w.inner + kRingWidth / 2, hx, hy);
    marker(hx, hy, true);
    marker(w.sqX + s_ / 255 * (w.side - 1), w.sqY + l_ / 255 * (w.side - 1), l_ > 140);
}

} // namespace pictur::ui
