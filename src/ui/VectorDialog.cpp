// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/VectorDialog.hpp"

#include "gfx/LineStyles.hpp"

#include "doc/Document.hpp"
#include "doc/ImageFile.hpp"
#include "gfx/SvgDraw.hpp"
#include "gfx/SvgTree.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <pugixml.hpp>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <format>
#include <map>
#include <numbers>
#include <set>
#include <sstream>

namespace pictur::ui {

namespace {

using Kind = StylePalette::Kind;
using Affine = std::array<float, 6>; // [a b c d e f]: x' = a x + c y + e, y' = b x + d y + f

Affine Mul(const Affine& m, const Affine& n) // n first, then m
{
    return {m[0] * n[0] + m[2] * n[1], m[1] * n[0] + m[3] * n[1], m[0] * n[2] + m[2] * n[3], m[1] * n[2] + m[3] * n[3],
        m[0] * n[4] + m[2] * n[5] + m[4], m[1] * n[4] + m[3] * n[5] + m[5]};
}

Affine Inverse(const Affine& m)
{
    const float det = m[0] * m[3] - m[1] * m[2];
    if (std::fabs(det) < 1e-12f)
        return {1, 0, 0, 1, 0, 0};
    return {m[3] / det, -m[1] / det, -m[2] / det, m[0] / det, (m[2] * m[5] - m[3] * m[4]) / det, (m[1] * m[4] - m[0] * m[5]) / det};
}

std::string Num(float v)
{
    return std::format("{:.6g}", std::fabs(v) < 1e-7f ? 0.f : v);
}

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

// A shape's place on the image: its bounding box in its own units, how they map to pixels, and its size in pixels.
struct Geometry {
    std::array<float, 4> bbox{0, 0, 1, 1};
    Affine toImage{1, 0, 0, 1, 0, 0};
    float widthPx = 1, heightPx = 1;
    float scale = 1; // pixels per unit (for stroke widths)
};

Geometry ShapeGeometry(const std::string& svg, int width, int height, const std::string& path)
{
    Geometry g;
    if (!SvgObjectGeometry(svg, float(width), float(height), path, g.bbox, g.toImage))
        return g;
    const Affine& m = g.toImage;
    g.widthPx = std::max(1e-3f, (g.bbox[2] - g.bbox[0]) * std::hypot(m[0], m[1]));
    g.heightPx = std::max(1e-3f, (g.bbox[3] - g.bbox[1]) * std::hypot(m[2], m[3]));
    g.scale = std::max(1e-6f, std::sqrt(std::fabs(m[0] * m[3] - m[1] * m[2])));
    return g;
}

// The gradient's stops after Invert and Repeats (PSP bounces the gradient back and forth n + 1 times).
std::vector<doc::GradientStop> FinalStops(const doc::Gradient& gradient, const doc::GradientSettings& settings)
{
    std::vector<doc::GradientStop> base = gradient.stops;
    if (base.empty())
        base = {{0, {0, 0, 0, 255}}, {1, {255, 255, 255, 255}}};
    if (settings.invert) {
        std::reverse(base.begin(), base.end());
        for (auto& s : base)
            s.position = 1 - s.position;
    }
    const int n = std::clamp(settings.repeats, 0, 999);
    std::vector<doc::GradientStop> out;
    for (int k = 0; k <= n; ++k) {
        const bool forward = k % 2 == 0;
        for (size_t i = 0; i < base.size(); ++i) {
            const doc::GradientStop& s = base[forward ? i : base.size() - 1 - i];
            out.push_back({(float(k) + (forward ? s.position : 1 - s.position)) / float(n + 1), s.color});
        }
    }
    return out;
}

std::string StopsMarkup(const std::vector<doc::GradientStop>& stops)
{
    std::string out;
    for (const doc::GradientStop& s : stops) {
        out += std::format(R"(<stop offset="{}" stop-color="#{:06x}")", Num(s.position), s.color.Rgb());
        if (s.color.a != 255)
            out += std::format(R"( stop-opacity="{}")", Num(s.color.a / 255.f));
        out += "/>";
    }
    return out;
}

std::string GradientMarker(const StylePalette::Style& s)
{
    const auto& g = s.gradientSettings;
    return std::format("gradient;{};{};{};{};{};{};{}", int(g.style), g.angle, g.repeats, g.centerX, g.centerY, g.invert ? 1 : 0, s.gradient);
}

void SetChecked(Rml::Element* el, bool on)
{
    if (!el)
        return;
    if (on)
        el->SetAttribute("checked", "");
    else
        el->RemoveAttribute("checked");
}

// The SVG paints of a stroke and a fill style (null: left as they are) for an object's shapes: a colour or none,
// or gradients and patterns added to ch.defs.
void BuildPaints(StylePalette& styles, const std::string& svg, int width, int height, const std::vector<std::string>& shapes,
    std::map<std::string, Geometry>& geometry, const StylePalette::Style* stroke, const StylePalette::Style* fill, SvgStyleChange& ch)
{
    using Style = StylePalette::Style;
    std::set<std::string> ids;
    auto newId = [&](const std::string& base) {
        for (int n = 1;; ++n) {
            const std::string id = base + std::to_string(n);
            if (svg.find("id=\"" + id + "\"") == std::string::npos && ids.insert(id).second)
                return id;
        }
    };

    // The paint of one swatch: a colour or none for every shape, or gradients and patterns in <defs>.
    auto paint = [&](const Style& s, std::string& value, std::map<std::string, std::string>& perShape) {
        if (s.kind == Kind::None) {
            value = "none";
            return;
        }
        if (s.kind == Kind::Color) {
            value = std::format("#{:06x}", s.color & 0xFFFFFF);
            return;
        }
        if (shapes.empty()) {
            value = "none";
            return;
        }
        if (s.kind == Kind::Gradient) {
            const doc::Gradient gradient = styles.GradientOf(s);
            const doc::GradientSettings& g = s.gradientSettings;
            // Shaped by the first shape's size in pixels (each shape spans its own bounding box).
            const Geometry& geo = geometry[shapes.front()];
            const float w = geo.widthPx, h = geo.heightPx;
            const std::string id = newId("pictur-gradient");
            const std::string marker = XmlEscape(GradientMarker(s));
            if (g.style == doc::GradientStyle::Linear) {
                // From the first colour's end (angle 0: the bottom, turning clockwise) across the box.
                const double a = g.angle * std::numbers::pi / 180;
                const float dx = float(-std::sin(a)), dy = float(std::cos(a));
                const float half = (w * std::fabs(dx) + h * std::fabs(dy)) / 2;
                ch.defs.push_back(std::format(R"(<linearGradient id="{}" data-pictur="{}" x1="{}" y1="{}" x2="{}" y2="{}">{}</linearGradient>)", id,
                    marker, Num(0.5f + dx * half / w), Num(0.5f + dy * half / h), Num(0.5f - dx * half / w), Num(0.5f - dy * half / h),
                    StopsMarkup(FinalStops(gradient, g))));
            } else if (g.style == doc::GradientStyle::Sunburst) {
                // A circle in pixels, centred, reaching the farthest corner.
                const float fx = std::clamp(g.centerX, 0, 100) / 100.f, fy = std::clamp(g.centerY, 0, 100) / 100.f;
                const float r = std::hypot(std::max(fx, 1 - fx) * w, std::max(fy, 1 - fy) * h);
                ch.defs.push_back(std::format(
                    R"svg(<radialGradient id="{}" data-pictur="{}" cx="0" cy="0" r="1" gradientTransform="matrix({} 0 0 {} {} {})">{}</radialGradient>)svg", id,
                    marker, Num(r / w), Num(r / h), Num(fx), Num(fy), StopsMarkup(FinalStops(gradient, g))));
            } else {
                // Rectangular and Radial: drawn into an image the size of the box.
                const int iw = std::clamp(int(std::lround(w)), 1, 1024), ih = std::clamp(int(std::lround(h)), 1, 1024);
                const doc::GradientFill fillSource(gradient, g, doc::IRect{0, 0, iw, ih});
                std::vector<doc::Rgba> px(size_t(iw) * ih);
                for (int y = 0; y < ih; ++y)
                    for (int x = 0; x < iw; ++x)
                        px[size_t(y) * iw + x] = fillSource.At(x, y);
                ch.defs.push_back(std::format(R"(<pattern id="{}" data-pictur="{}" x="0" y="0" width="1" height="1" patternContentUnits="objectBoundingBox">)"
                                              R"(<image width="1" height="1" preserveAspectRatio="none" href="{}"/></pattern>)",
                    id, marker, doc::PngDataUri(px, iw, ih)));
            }
            value = "url(#" + id + ")";
            return;
        }
        // Pattern: on the image's pixels, as painting with it would lay it, turned about the image's centre.
        if (!s.image || s.image->Empty()) {
            value = "none";
            return;
        }
        const doc::PatternImage tile = doc::ScalePattern(*s.image, std::clamp(s.scale, 10, 250));
        // Kept small: the pattern file itself when it is not scaled, else JPEG for opaque tiles and PNG for the rest.
        std::string image;
        if (const std::string file = styles.PatternFile(s.pattern); !file.empty() && s.scale == 100) {
            std::string ext = std::filesystem::path(file).extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            const std::string mime = ext == ".png" ? "image/png" : ext == ".jpg" || ext == ".jpeg" ? "image/jpeg" : ext == ".gif" ? "image/gif" : "";
            std::ifstream in(file, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!mime.empty() && !bytes.empty())
                image = doc::DataUri(bytes, mime);
        }
        if (image.empty()) {
            const bool opaque = std::all_of(tile.px.begin(), tile.px.end(), [](const doc::Rgba& p) { return p.a == 255; });
            image = opaque ? doc::JpegDataUri(tile.px, tile.width, tile.height, 92) : doc::PngDataUri(tile.px, tile.width, tile.height);
        }
        const double a = s.angle * std::numbers::pi / 180;
        const float cs = float(std::cos(a)), sn = float(std::sin(a)), cx = width / 2.f, cy = height / 2.f;
        const Affine turn = Mul(Affine{1, 0, 0, 1, cx, cy}, Mul(Affine{cs, sn, -sn, cs, 0, 0}, Affine{1, 0, 0, 1, -cx, -cy}));
        const std::string marker = XmlEscape(std::format("pattern;{};{};{}", s.scale, s.angle, s.pattern));
        // One pattern per placement of the shapes (shapes in one group share theirs).
        std::map<std::string, std::string> byPlacement;
        for (const std::string& p : shapes) {
            const Affine t = Mul(Inverse(geometry[p].toImage), turn);
            const std::string matrix = std::format("matrix({} {} {} {} {} {})", Num(t[0]), Num(t[1]), Num(t[2]), Num(t[3]), Num(t[4]), Num(t[5]));
            std::string& id = byPlacement[matrix];
            if (id.empty()) {
                id = newId("pictur-pattern");
                ch.defs.push_back(std::format(R"(<pattern id="{}" data-pictur="{}" patternUnits="userSpaceOnUse" x="0" y="0" width="{}" height="{}" )"
                                              R"(patternTransform="{}"><image width="{}" height="{}" href="{}"/></pattern>)",
                    id, marker, tile.width, tile.height, matrix, tile.width, tile.height, image));
            }
            perShape[p] = "url(#" + id + ")";
        }
        value = perShape[shapes.front()];
    };
    if (stroke)
        paint(*stroke, ch.style.stroke, ch.strokeFor);
    if (fill)
        paint(*fill, ch.style.fill, ch.fillFor);
}

} // namespace

// ---- reading -----------------------------------------------------------------------------

VectorDialog::Style VectorDialog::FromPaint(const std::string& paintValue, const std::string& svg, bool& foreign)
{
    Style s;
    foreign = false;
    std::string paint = paintValue;
    paint.erase(0, paint.find_first_not_of(" \t"));
    if (paint.empty() || paint == "none") {
        s.kind = Kind::None;
        return s;
    }
    if (paint.rfind("url(", 0) == 0) {
        const size_t hash = paint.find('#'), close = paint.find(')');
        const std::string id = hash == std::string::npos ? "" : paint.substr(hash + 1, close == std::string::npos ? std::string::npos : close - hash - 1);
        pugi::xml_document def;
        def.load_string(SvgElementById(svg, id).c_str());
        const pugi::xml_node el = def.document_element();
        const std::string marker = el.attribute("data-pictur").value();
        std::vector<std::string> f;
        std::istringstream in(marker);
        for (std::string part; std::getline(in, part, ';');)
            f.push_back(part);
        if (f.size() >= 8 && f[0] == "gradient") {
            s.kind = Kind::Gradient;
            auto& g = s.gradientSettings;
            g.style = doc::GradientStyle(std::clamp(std::atoi(f[1].c_str()), 0, 3));
            g.angle = std::clamp(std::atoi(f[2].c_str()), 0, 359);
            g.repeats = std::clamp(std::atoi(f[3].c_str()), 0, 999);
            g.centerX = std::clamp(std::atoi(f[4].c_str()), 0, 100);
            g.centerY = std::clamp(std::atoi(f[5].c_str()), 0, 100);
            g.invert = f[6] == "1";
            // The name (after the seventh ';') may hold ';' itself.
            size_t at = 0;
            for (int i = 0; i < 7; ++i)
                at = marker.find(';', at) + 1;
            s.gradient = marker.substr(at);
            return s;
        }
        if (f.size() >= 4 && f[0] == "pattern") {
            s.kind = Kind::Pattern;
            s.scale = std::clamp(std::atoi(f[1].c_str()), 10, 250);
            s.angle = std::clamp(std::atoi(f[2].c_str()), 0, 359);
            size_t at = 0;
            for (int i = 0; i < 3; ++i)
                at = marker.find(';', at) + 1;
            s.pattern = marker.substr(at);
            if (styles_.LoadPattern(s))
                return s;
        }
        // Made elsewhere: shown as a gradient or pattern, and kept unless it is changed here.
        foreign = true;
        s.kind = std::string_view(el.name()).ends_with("attern") ? Kind::Pattern : Kind::Gradient;
        if (s.kind == Kind::Pattern && !styles_.LoadPattern(s))
            s.kind = Kind::Gradient;
        return s;
    }
    if (const auto rgb = SvgColor(paint)) {
        s.kind = Kind::Color;
        s.color = *rgb;
        return s;
    }
    foreign = true; // currentColor and the like
    s.kind = Kind::Color;
    return s;
}

bool VectorDialog::SameStyle(const Style& a, const Style& b)
{
    if (a.kind != b.kind)
        return false;
    const auto &g = a.gradientSettings, &h = b.gradientSettings;
    switch (a.kind) {
    case Kind::Color: return a.color == b.color;
    case Kind::Gradient:
        return a.gradient == b.gradient && g.style == h.style && g.angle == h.angle && g.repeats == h.repeats && g.centerX == h.centerX &&
               g.centerY == h.centerY && g.invert == h.invert;
    case Kind::Pattern: return a.pattern == b.pattern && a.scale == b.scale && a.angle == b.angle;
    case Kind::None: return true;
    }
    return true;
}

bool VectorDialog::Prepare(doc::Document& d, int layer, const std::string& path)
{
    if (layer < 0 || layer >= d.LayerCount() || d.Layers()[size_t(layer)].kind != doc::LayerKind::Vector)
        return false;
    const std::string& svg = d.Layers()[size_t(layer)].markup;
    SvgObjectStyle st;
    if (!GetSvgObjectStyle(svg, path, st))
        return false;
    layer_ = layer;
    path_ = path;
    bool foreign = false;
    stroke_ = FromPaint(st.stroke, svg, foreign);
    fill_ = FromPaint(st.fill, svg, foreign);
    strokePaint_ = st.stroke;
    fillPaint_ = st.fill;
    // The stroke width in image pixels, from the first shape.
    const std::vector<std::string> shapes = SvgShapePaths(svg, path);
    const float scale = shapes.empty() ? 1.f : ShapeGeometry(svg, d.Width(), d.Height(), shapes.front()).scale;
    width_ = std::clamp(int(std::lround(st.strokeWidth * scale)), 1, 500);
    join_ = st.join;
    miter_ = std::clamp(int(std::lround(st.miterLimit)), 1, 100);
    styles_.BeginVector(stroke_, fill_);

    if (auto* name = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("vp-name")))
        name->SetValue(st.name);
    if (Rml::Element* el = doc_->GetElementById("vp-width"))
        ToolOptions::SetNumEditValue(el, width_);
    if (Rml::Element* el = doc_->GetElementById("vp-miter"))
        ToolOptions::SetNumEditValue(el, miter_);
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("vp-join")))
        sel->SetValue(join_);
    // The line styles (the list made once), the object's chosen.
    lineStyle_ = st.lineStyle;
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("vp-linestyle"))) {
        if (sel->GetNumOptions() != kLineStyles) {
            sel->RemoveAll();
            for (int i = 0; i < kLineStyles; ++i)
                sel->Add(std::format(R"(<div class="ls-opt"><div class="ls-sample" paint="line-style" ls="{}"/><div class="ls-name">#{} {}</div></div>)", i,
                             i + 1, LineStyleName(i)),
                    std::to_string(i));
        }
        sel->SetValue(std::to_string(lineStyle_));
    }
    SetChecked(doc_->GetElementById("vp-visible"), st.visible);
    SetChecked(doc_->GetElementById("vp-antialias"), st.antialias);
    Update();
    return true;
}

void VectorDialog::Update()
{
    const bool stroke = styles_.VectorStyle(false).kind != Kind::None;
    std::string join = "miter";
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("vp-join")))
        join = sel->GetValue();
    for (const char* id : {"vp-width-label", "vp-width", "vp-join-label", "vp-join"})
        if (Rml::Element* el = doc_->GetElementById(id); el && el->IsClassSet("off") == stroke)
            el->SetClass("off", !stroke);
    // As in PSP: the miter limit only matters for miter joins.
    const bool miter = stroke && join == "miter";
    for (const char* id : {"vp-miter-label", "vp-miter"})
        if (Rml::Element* el = doc_->GetElementById(id); el && el->IsClassSet("off") == miter)
            el->SetClass("off", !miter);
}

void VectorDialog::Cancel()
{
    styles_.EndVector();
}

// ---- writing -------------------------------------------------------------------------------

bool VectorDialog::Apply(doc::Document& d)
{
    styles_.EndVector();
    if (layer_ < 0 || layer_ >= d.LayerCount())
        return false;
    doc::Layer& layer = d.Layers()[size_t(layer_)];
    const std::string& svg = layer.markup;
    SvgObjectStyle before;
    if (layer.kind != doc::LayerKind::Vector || !GetSvgObjectStyle(svg, path_, before))
        return false;

    SvgStyleChange ch;
    SvgObjectStyle& st = ch.style;
    if (auto* name = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("vp-name")))
        st.name = name->GetValue();
    st.visible = doc_->GetElementById("vp-visible") && doc_->GetElementById("vp-visible")->HasAttribute("checked");
    st.antialias = doc_->GetElementById("vp-antialias") && doc_->GetElementById("vp-antialias")->HasAttribute("checked");
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("vp-join")))
        st.join = sel->GetValue();
    const int width = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("vp-width")), 1, 500);
    const int miter = std::clamp(ToolOptions::NumEditValue(doc_->GetElementById("vp-miter")), 1, 100);
    st.miterLimit = float(miter);
    st.stroke = strokePaint_;
    st.fill = fillPaint_;

    const Style stroke = styles_.VectorStyle(false), fill = styles_.VectorStyle(true);
    ch.stroke = !SameStyle(stroke, stroke_);
    ch.fill = !SameStyle(fill, fill_);
    ch.join = st.join != join_;
    ch.miterLimit = miter != miter_;
    ch.strokeWidth = width != width_;
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("vp-linestyle")); sel && !sel->GetValue().empty())
        st.lineStyle = std::clamp(std::atoi(sel->GetValue().c_str()), 0, kLineStyles - 1);
    else
        st.lineStyle = lineStyle_;
    // A new style, or a new width for dashes and arrowheads (they are sized from it).
    ch.lineStyle = st.lineStyle != lineStyle_ || (ch.strokeWidth && st.lineStyle != 0);

    const std::vector<std::string> shapes = SvgShapePaths(svg, path_);
    std::map<std::string, Geometry> geometry;
    for (const std::string& p : shapes)
        geometry[p] = ShapeGeometry(svg, d.Width(), d.Height(), p);
    if (ch.strokeWidth)
        for (const std::string& p : shapes)
            ch.strokeWidthFor[p] = float(width) / geometry[p].scale;

    BuildPaints(styles_, svg, d.Width(), d.Height(), shapes, geometry, ch.stroke ? &stroke : nullptr, ch.fill ? &fill : nullptr, ch);

    const bool changed = ch.stroke || ch.fill || ch.join || ch.miterLimit || ch.strokeWidth || ch.lineStyle || st.name != before.name ||
                         st.visible != before.visible || st.antialias != before.antialias;
    if (!changed)
        return false;
    std::string out = svg;
    if (!SetSvgObjectStyle(out, path_, ch))
        return false;
    d.PushStructureUndo("Vector Properties");
    d.Layers()[size_t(layer_)].markup = std::move(out);
    d.modified = true;
    return true;
}

bool VectorDialog::SetPaints(doc::Document& d, int layer, const std::string& path, const Style& stroke, const Style& fill)
{
    if (layer < 0 || layer >= d.LayerCount())
        return false;
    return SetPaints(d.Layers()[size_t(layer)].markup, d.Width(), d.Height(), path, stroke, fill);
}

bool VectorDialog::SetPaints(std::string& svg, int width, int height, const std::string& path, const Style& stroke, const Style& fill)
{
    SvgStyleChange ch;
    if (!GetSvgObjectStyle(svg, path, ch.style))
        return false;
    ch.stroke = ch.fill = true;
    const std::vector<std::string> shapes = SvgShapePaths(svg, path);
    std::map<std::string, Geometry> geometry;
    for (const std::string& p : shapes)
        geometry[p] = ShapeGeometry(svg, width, height, p);
    BuildPaints(styles_, svg, width, height, shapes, geometry, &stroke, &fill, ch);
    std::string out = svg;
    if (!SetSvgObjectStyle(out, path, ch))
        return false;
    svg = std::move(out);
    return true;
}

} // namespace pictur::ui
