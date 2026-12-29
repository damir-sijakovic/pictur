// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/TextDialog.hpp"

#include "gfx/LineStyles.hpp"

#include "gfx/FontLibrary.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/SvgDraw.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <nanovgx.h>
#include <pugixml.hpp>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>

namespace pictur::ui {

namespace {

using Kind = StylePalette::Kind;

std::string XmlEscape(const std::string& s)
{
    std::string out;
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

std::string Num(float v)
{
    std::string s = std::format("{:.2f}", v);
    s.erase(s.find_last_not_of('0') + 1);
    if (s.back() == '.')
        s.pop_back();
    return s == "-0" ? "0" : s;
}

std::string ColorValue(unsigned rgb)
{
    return std::format("#{:06x}", rgb & 0xFFFFFF);
}

} // namespace

std::string TextDialog::Element(const TextSettings& s, float x, float y, float scale, const std::string& fill, const std::string& stroke,
    const std::string& id)
{
    std::vector<std::string> lines;
    std::istringstream in(s.text);
    for (std::string line; std::getline(in, line);)
        lines.push_back(line);
    if (!s.text.empty() && s.text.back() == '\n')
        lines.push_back("");
    if (lines.empty())
        return {};
    const float size = float(s.size) / scale;
    std::string decoration;
    if (s.underline)
        decoration += "underline";
    if (s.strike)
        decoration += decoration.empty() ? "line-through" : " line-through";
    std::string el = std::format(R"(<text id="{}" x="{}" y="{}" font-family="{}" font-size="{}")", XmlEscape(id), Num(x), Num(y),
        XmlEscape(s.family), Num(size));
    if (s.bold)
        el += R"( font-weight="bold")";
    if (s.italic)
        el += R"( font-style="italic")";
    if (!decoration.empty())
        el += std::format(R"( text-decoration="{}")", decoration);
    if (s.align)
        el += std::format(R"( text-anchor="{}")", s.align == 1 ? "middle" : "end");
    if (s.kerning)
        el += std::format(R"( letter-spacing="{}")", Num(size * float(s.kerning) / 1000));
    el += std::format(R"( fill="{}" stroke="{}")", fill, stroke);
    if (stroke != "none") {
        el += std::format(R"( stroke-width="{}")", Num(s.strokeWidth / scale));
        el += LineStyleAttributes(s.lineStyle, s.strokeWidth / scale, true);
    }
    if (!s.antialias)
        el += R"( shape-rendering="crispEdges")";
    // Pictur's settings, to edit the text again as it was made.
    el += std::format(R"( data-pictur-text="{};{}" xml:space="preserve">)", s.kerning, s.leading);
    const float step = size * 1.2f + float(s.leading) / scale;
    for (size_t i = 0; i < lines.size(); ++i)
        el += std::format(R"(<tspan x="{}" dy="{}">{}</tspan>)", Num(x), i ? Num(step) : "0", XmlEscape(lines[i]));
    return el + "</text>";
}

void TextDialog::Prepare(Rml::Vector2f at, const std::string& element, float scale, Rml::Vector2f offset, unsigned background)
{
    at_ = at;
    original_ = element;
    originalId_.clear();
    originalFill_.clear();
    originalStroke_.clear();
    TextSettings s = last_;
    s.text.clear();
    // The palette's styles, as in PSP: the foreground strokes the letters' outlines, the background fills them.
    StylePalette::Style stroke = styles_.Get(false), fill = styles_.Get(true);
    if (!element.empty()) {
        // The text being changed: its settings, text and paints.
        pugi::xml_document d;
        d.load_string(element.c_str(), pugi::parse_default | pugi::parse_ws_pcdata);
        const pugi::xml_node el = d.document_element();
        originalId_ = el.attribute("id").value();
        s.family = el.attribute("font-family").as_string(s.family.c_str());
        s.size = std::max(1, int(std::lround(el.attribute("font-size").as_float(16) * scale)));
        const std::string weight = el.attribute("font-weight").value();
        s.bold = weight == "bold" || std::atoi(weight.c_str()) >= 600;
        s.italic = std::string(el.attribute("font-style").value()) == "italic";
        const std::string decoration = el.attribute("text-decoration").value();
        s.underline = decoration.find("underline") != std::string::npos;
        s.strike = decoration.find("line-through") != std::string::npos;
        const std::string anchor = el.attribute("text-anchor").value();
        s.align = anchor == "middle" ? 1 : anchor == "end" ? 2 : 0;
        s.antialias = std::string(el.attribute("shape-rendering").value()) != "crispEdges";
        // Its outline as it is (the line style from its dashes).
        outlineWidth_ = el.attribute("stroke-width") ? std::max(0.01f, el.attribute("stroke-width").as_float(1) * scale) : 1.f;
        outlineStyle_ = 0;
        for (int i = 0; i < kLineStyles; ++i)
            if (!LineStyleHasArrows(i) && !LineStyleAttributes(i, outlineWidth_ / scale, true).empty() &&
                LineStyleAttributes(i, outlineWidth_ / scale, true).find(el.attribute("stroke-dasharray").value()) != std::string::npos &&
                *el.attribute("stroke-dasharray").value())
                outlineStyle_ = i;
        s.createAs = 0;
        int kerning = 0, leading = 0;
        if (std::sscanf(el.attribute("data-pictur-text").value(), "%d;%d", &kerning, &leading) == 2) {
            s.kerning = kerning;
            s.leading = leading;
        } else {
            s.kerning = 0;
            s.leading = 0;
        }
        std::string text;
        bool spans = false;
        for (pugi::xml_node c : el.children())
            if (c.type() == pugi::node_element && std::string_view(c.name()) == "tspan") {
                text += (spans ? "\n" : "") + std::string(c.child_value());
                spans = true;
            }
        s.text = spans ? text : std::string(el.child_value());
        at_ = {el.attribute("x").as_float() * scale + offset.x, el.attribute("y").as_float() * scale + offset.y};
        // Paints: colours and none shown as they are; a gradient or pattern kept unless the swatch changes.
        originalFill_ = el.attribute("fill").as_string("black");
        originalStroke_ = el.attribute("stroke").as_string("none");
        auto style = [&](const std::string& paint, StylePalette::Style fallback) {
            StylePalette::Style st = fallback;
            if (paint == "none") {
                st.kind = Kind::None;
            } else if (const auto rgb = SvgColor(paint)) {
                st.kind = Kind::Color;
                st.color = *rgb;
            }
            return st;
        };
        StylePalette::Style asGradient;
        asGradient.kind = Kind::Gradient;
        fill = style(originalFill_, asGradient);
        stroke = style(originalStroke_, asGradient);
    }
    if (element.empty())
        fill.color = background & 0xFFFFFF;
    startFill_ = fill;
    startStroke_ = stroke;
    styles_.BeginVector(stroke, fill, "te-stroke", "te-fill");

    // The fonts.
    if (auto* font = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("te-font"))) {
        const std::vector<std::string>& families = Fonts().Families();
        if (font->GetNumOptions() != int(families.size())) {
            font->RemoveAll();
            for (size_t i = 0; i < families.size(); ++i)
                font->Add(Escape(families[i]), families[i]);
        }
        if (!Fonts().HasFamily(s.family) && !families.empty())
            s.family = Fonts().HasFamily("DejaVu Sans") ? "DejaVu Sans" : families.front();
        font->SetValue(s.family);
    }
    auto num = [&](const char* id, int v) {
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
    };
    num("te-size", s.size);
    num("te-kern", s.kerning);
    num("te-lead", s.leading);
    SetToggle("te-bold", s.bold);
    SetToggle("te-italic", s.italic);
    SetToggle("te-under", s.underline);
    SetToggle("te-strike", s.strike);
    ShowAlign(s.align);
    for (int i = 0; i < 3; ++i)
        if (Rml::Element* radio = doc_->GetElementById(std::format("te-as{}", i))) {
            if (i == s.createAs)
                radio->SetAttribute("checked", "");
            else
                radio->RemoveAttribute("checked");
            // A text being changed stays a vector object.
            if (!element.empty() && i)
                radio->SetAttribute("disabled", "");
            else
                radio->RemoveAttribute("disabled");
        }
    if (Rml::Element* aa = doc_->GetElementById("te-aa")) {
        if (s.antialias)
            aa->SetAttribute("checked", "");
        else
            aa->RemoveAttribute("checked");
    }
    if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlTextArea*>(doc_->GetElementById("te-text")))
        box->SetValue(s.text);
    if (Rml::Element* eye = doc_->GetElementById("te-eye"))
        eye->SetClass("on", preview_);
}

void TextDialog::Cancel()
{
    styles_.EndVector();
}

void TextDialog::ShowPaints(const StylePalette::Style& stroke, const StylePalette::Style& fill)
{
    startStroke_ = stroke;
    startFill_ = fill;
    styles_.BeginVector(stroke, fill, "te-stroke", "te-fill");
}

TextSettings TextDialog::Settings() const
{
    TextSettings s;
    if (auto* font = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("te-font")))
        s.family = font->GetValue();
    auto num = [&](const char* id, int fallback) {
        Rml::Element* el = doc_->GetElementById(id);
        return el ? ToolOptions::NumEditValue(el) : fallback;
    };
    s.size = std::clamp(num("te-size", 36), 1, 2000);
    s.kerning = std::clamp(num("te-kern", 0), -1000, 1000);
    s.leading = std::clamp(num("te-lead", 0), -1000, 1000);
    s.bold = Toggle("te-bold");
    s.italic = Toggle("te-italic");
    s.underline = Toggle("te-under");
    s.strike = Toggle("te-strike");
    s.align = align_;
    s.antialias = doc_->GetElementById("te-aa") && doc_->GetElementById("te-aa")->HasAttribute("checked");
    for (int i = 0; i < 3; ++i)
        if (Rml::Element* radio = doc_->GetElementById(std::format("te-as{}", i)); radio && radio->HasAttribute("checked"))
            s.createAs = i;
    if (auto* box = rmlui_dynamic_cast<Rml::ElementFormControlTextArea*>(doc_->GetElementById("te-text")))
        s.text = box->GetValue();
    s.strokeWidth = outlineWidth_;
    s.lineStyle = outlineStyle_;
    return s;
}

bool TextDialog::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    for (Rml::Element* e = target; e; e = e->GetParentNode()) {
        const std::string id = e->GetId();
        if (id == "te-bold" || id == "te-italic" || id == "te-under" || id == "te-strike") {
            e->SetClass("on", !e->IsClassSet("on"));
            return true;
        }
        if (id == "te-left" || id == "te-center" || id == "te-right") {
            ShowAlign(id == "te-left" ? 0 : id == "te-center" ? 1 : 2);
            return true;
        }
        if (id == "te-standard") {
            // Standard text: no bold, italic, underline or strikethrough; left aligned, no kerning or leading.
            for (const char* t : {"te-bold", "te-italic", "te-under", "te-strike"})
                SetToggle(t, false);
            ShowAlign(0);
            for (const char* n : {"te-kern", "te-lead"})
                if (Rml::Element* el = doc_->GetElementById(n))
                    ToolOptions::SetNumEditValue(el, 0);
            return true;
        }
        if (id == "te-eye") {
            preview_ = !preview_;
            e->SetClass("on", preview_);
            return true;
        }
    }
    return false;
}

std::string TextDialog::Paint(const StylePalette::Style& s, const StylePalette::Style& start, const std::string& original) const
{
    const bool unchanged = s.kind == start.kind && (s.kind != Kind::Color || s.color == start.color) && s.kind != Kind::Pattern &&
        s.gradient == start.gradient;
    if (!original.empty() && unchanged)
        return original;
    switch (s.kind) {
    case Kind::None: return "none";
    case Kind::Color: return ColorValue(s.color);
    case Kind::Gradient: {
        // As a colour until the object has its gradient: the gradient's first.
        const doc::Gradient g = styles_.GradientOf(s);
        return g.stops.empty() ? std::string("#000000") : ColorValue(g.stops.front().color.Rgb());
    }
    case Kind::Pattern: return "#808080";
    }
    return "#000000";
}

std::string TextDialog::FillPaint() const
{
    return Paint(styles_.VectorStyle(true), startFill_, originalFill_);
}

std::string TextDialog::StrokePaint() const
{
    return Paint(styles_.VectorStyle(false), startStroke_, originalStroke_);
}

bool TextDialog::FillChanged() const
{
    const auto& s = styles_.VectorStyle(true);
    return s.kind != startFill_.kind || s.color != startFill_.color || s.gradient != startFill_.gradient || s.pattern != startFill_.pattern;
}

bool TextDialog::StrokeChanged() const
{
    const auto& s = styles_.VectorStyle(false);
    return s.kind != startStroke_.kind || s.color != startStroke_.color || s.gradient != startStroke_.gradient || s.pattern != startStroke_.pattern;
}

void TextDialog::SetToggle(const char* id, bool on)
{
    if (Rml::Element* el = doc_->GetElementById(id))
        el->SetClass("on", on);
}

bool TextDialog::Toggle(const char* id) const
{
    Rml::Element* el = doc_->GetElementById(id);
    return el && el->IsClassSet("on");
}

void TextDialog::ShowAlign(int align)
{
    align_ = align;
    SetToggle("te-left", align == 0);
    SetToggle("te-center", align == 1);
    SetToggle("te-right", align == 2);
}

void TextDialog::RegisterPainters(NvgRenderer& renderer)
{
    // Sample text in the chosen font, as large as fits.
    renderer.SetPainter("text-sample", [this](NVGcontext* vg, Rml::Element*, const Rect& r) {
        const TextSettings s = Settings();
        const FontFace* face = Fonts().Find(s.family, s.bold, s.italic);
        const int font = face ? Fonts().NvgFont(vg, *face) : -1;
        if (font < 0)
            return;
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
        nvgFontFaceId(vg, font);
        nvgFontSize(vg, std::min(float(s.size), r.h * 0.9f));
        nvgTextLetterSpacing(vg, 0);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, nvgRGB(0, 0, 0));
        nvgText(vg, r.x + 2, r.y + r.h / 2, "Test", nullptr);
        nvgRestore(vg);
    });
    // Alignment buttons: four lines lined up left, centred or right.
    renderer.SetPainter("align-glyph", [](NVGcontext* vg, Rml::Element* el, const Rect& r) {
        const int align = std::atoi(Attr(el, "align").c_str());
        static const float lengths[] = {1.f, 0.6f, 0.85f, 0.5f};
        const float w = std::min(r.w, 18.f), x0 = std::round(r.x + (r.w - w) / 2), y0 = std::round(r.y + (r.h - 13) / 2);
        nvgBeginPath(vg);
        for (int i = 0; i < 4; ++i) {
            const float len = std::round(w * lengths[i]);
            const float x = align == 0 ? x0 : align == 1 ? x0 + std::round((w - len) / 2) : x0 + w - len;
            nvgRect(vg, x, y0 + float(i) * 4, len, 2);
        }
        nvgFillColor(vg, nvgRGB(0, 0, 0));
        nvgFill(vg);
    });
}

} // namespace pictur::ui
