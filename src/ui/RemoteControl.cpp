// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/RemoteControl.hpp"

#include "doc/Document.hpp"
#include "doc/ImageFile.hpp"
#include "ui/App.hpp"
#include "ui/CanvasController.hpp"
#include "ui/StylePalette.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/WindowManager.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

const char* KindName(doc::LayerKind kind)
{
    switch (kind) {
    case doc::LayerKind::Raster: return "raster";
    case doc::LayerKind::Vector: return "vector";
    case doc::LayerKind::Html: return "html";
    case doc::LayerKind::Shader: return "shader";
    case doc::LayerKind::Skin: return "skin";
    }
    return "raster";
}

std::string Hex(unsigned rgb)
{
    return std::format("#{:06x}", rgb & 0xFFFFFF);
}

// "#rrggbb" or "rrggbb" (or "#rgb").
bool ParseColor(std::string s, unsigned& rgb)
{
    if (!s.empty() && s[0] == '#')
        s.erase(0, 1);
    if (s.size() == 3)
        s = std::string{s[0], s[0], s[1], s[1], s[2], s[2]};
    if (s.size() != 6 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        return false;
    rgb = unsigned(std::stoul(s, nullptr, 16));
    return true;
}

// The image shrunk (averaging) to fit in max x max, if it is bigger.
std::vector<doc::Rgba> Fit(const std::vector<doc::Rgba>& px, int w, int h, int max, int& outW, int& outH)
{
    const float scale = std::min(1.f, float(max) / float(std::max(w, h)));
    if (scale >= 1.f) {
        outW = w, outH = h;
        return px;
    }
    outW = std::max(1, int(std::lround(float(w) * scale)));
    outH = std::max(1, int(std::lround(float(h) * scale)));
    std::vector<doc::Rgba> out(size_t(outW) * outH);
    for (int y = 0; y < outH; ++y) {
        const int y0 = y * h / outH, y1 = std::max(y0 + 1, (y + 1) * h / outH);
        for (int x = 0; x < outW; ++x) {
            const int x0 = x * w / outW, x1 = std::max(x0 + 1, (x + 1) * w / outW);
            // Alpha-weighted, so transparent pixels do not darken the edges.
            double r = 0, g = 0, b = 0, a = 0;
            for (int sy = y0; sy < y1; ++sy)
                for (int sx = x0; sx < x1; ++sx) {
                    const doc::Rgba p = px[size_t(sy) * w + sx];
                    r += p.r * p.a, g += p.g * p.a, b += p.b * p.a, a += p.a;
                }
            const double n = double((x1 - x0) * (y1 - y0));
            out[size_t(y) * outW + x] = a > 0 ? doc::Rgba{uint8_t(std::lround(r / a)), uint8_t(std::lround(g / a)), uint8_t(std::lround(b / a)),
                                                    uint8_t(std::lround(a / n))}
                                              : doc::Rgba{0, 0, 0, 0};
        }
    }
    return out;
}

} // namespace

void RemoteControl::Request(const std::string& line)
{
    queue_.push_back(line);
}

void RemoteControl::Reply(const json::Value& id, bool ok, const std::string& text, const std::string& png)
{
    json::Value reply;
    reply.Set("id", id).Set("ok", ok).Set("text", text);
    if (!png.empty())
        reply.Set("png", png);
    send_(reply.Dump());
}

void RemoteControl::Update()
{
    // The stroke under way: a few points a frame, then the button let go.
    if (stroke_.active) {
        auto* image = static_cast<WindowManager::Image*>(stroke_.image);
        const auto& images = app_.windows_->Images();
        const bool open = std::any_of(images.begin(), images.end(), [&](const auto& im) { return im.get() == image; });
        if (!open) {
            stroke_.active = false;
            Reply(stroke_.id, false, "The image was closed during the stroke.");
        } else if (!stroke_.pressed) {
            if (!app_.canvas_->RemotePress(image, stroke_.points[0], stroke_.right)) {
                stroke_.active = false;
                Reply(stroke_.id, false, "The tool could not start here (another action is under way).");
            }
            stroke_.pressed = true;
            stroke_.next = 1;
        } else if (stroke_.next < stroke_.points.size()) {
            for (int i = 0; i < stroke_.perFrame && stroke_.next < stroke_.points.size(); ++i)
                app_.canvas_->OnMouseMove(app_.canvas_->ToWindow(image, stroke_.points[stroke_.next++]));
        } else {
            app_.canvas_->OnMouseUp();
            stroke_.active = false;
            app_.RefreshImageState();
            Reply(stroke_.id, true, std::format("Stroke of {} points done with the {}.", stroke_.points.size(), app_.tools_->Current().name));
        }
        if (stroke_.active)
            return;
    }
    while (!queue_.empty() && !stroke_.active) {
        const std::string line = std::move(queue_.front());
        queue_.pop_front();
        const auto request = json::Parse(line);
        if (!request || !request->IsObject()) {
            Reply(nullptr, false, "The request is not a JSON object.");
            continue;
        }
        Run(*request);
    }
}

void RemoteControl::Run(const json::Value& request)
{
    const json::Value& id = request["id"];
    const std::string tool = request["tool"].String();
    const json::Value& args = request["args"];
    // The splash screen goes; nothing is done while another dialog is open, as it would act behind it.
    if (app_.TopDialog() == "dlg-splash")
        app_.CloseDialog();
    if (!app_.TopDialog().empty() && tool != "info") {
        Reply(id, false, "A dialog is open in Pictur (" + app_.TopDialog() + "); close it first.");
        return;
    }
    if (tool == "info")
        Reply(id, true, Info().Dump());
    else if (tool == "new_image")
        NewImage(id, args);
    else if (tool == "snapshot")
        Snapshot(id, args);
    else if (tool == "paint_svg")
        PaintSvg(id, args);
    else if (tool == "set_colors")
        SetColors(id, args);
    else if (tool == "undo")
        Undo(id, args);
    else if (tool == "tool_options")
        ToolOptions(id, args);
    else if (tool == "stroke")
        StartStroke(id, args);
    else
        Reply(id, false, "No such request: " + tool);
}

json::Value RemoteControl::Info() const
{
    json::Value info;
    json::Value images = json::Value::Array{};
    for (const auto& im : app_.windows_->Images()) {
        json::Value image;
        image.Set("name", im->name).Set("width", im->Width()).Set("height", im->Height()).Set("active", im.get() == app_.windows_->Active());
        images.Push(std::move(image));
    }
    info.Set("images", std::move(images));
    if (WindowManager::Image* active = app_.windows_->Active()) {
        doc::Document& d = *active->doc;
        json::Value layers = json::Value::Array{};
        for (int i = 0; i < d.LayerCount(); ++i) {
            const doc::Layer& l = d.Layers()[size_t(i)];
            json::Value layer;
            layer.Set("index", i).Set("name", l.name).Set("kind", KindName(l.kind)).Set("visible", l.visible).Set("opacity", double(l.opacity));
            if (i == d.CurrentIndex())
                layer.Set("current", true);
            layers.Push(std::move(layer));
        }
        info.Set("active_layers", std::move(layers));
        info.Set("has_selection", d.HasSelection());
    }
    info.Set("tool", app_.tools_->Current().id);
    info.Set("foreground", Hex(app_.fg_)).Set("background", Hex(app_.bg_));
    // What the left and right buttons paint: the colour, or a gradient or pattern; and a texture over it.
    for (const bool background : {false, true}) {
        const auto& style = app_.styles_->Get(background);
        static const char* kinds[] = {"color", "gradient", "pattern", "none"};
        std::string what = kinds[int(style.kind)];
        if (style.kind == StylePalette::Kind::Gradient)
            what += " " + style.gradient;
        if (app_.styles_->GetTexture(background).on)
            what += " with texture";
        info.Set(background ? "background_style" : "foreground_style", what);
    }
    json::Value tools = json::Value::Array{};
    for (const Tool& t : ToolOptions::Tools())
        tools.Push(json::Value(json::Value::Object{{"id", t.id}, {"name", t.name}, {"what", t.status}}));
    info.Set("tools", std::move(tools));
    return info;
}

void RemoteControl::NewImage(const json::Value& id, const json::Value& args)
{
    const int w = std::clamp(int(args["width"].Number(500)), 1, 10000), h = std::clamp(int(args["height"].Number(500)), 1, 10000);
    const std::string bg = args["background"].IsString() ? args["background"].String() : "white";
    unsigned color = 0xFFFFFF;
    const bool transparent = bg == "transparent";
    if (!transparent && bg != "white") {
        if (bg == "black")
            color = 0;
        else if (!ParseColor(bg, color)) {
            Reply(id, false, "background: \"white\", \"black\", \"transparent\" or \"#rrggbb\".");
            return;
        }
    }
    WindowManager::Image* image = app_.windows_->CreateImage(std::make_unique<doc::Document>(w, h, transparent, color));
    if (!image) {
        Reply(id, false, "The image could not be made.");
        return;
    }
    app_.RefreshImageState();
    Reply(id, true, std::format("New image {} ({} x {}), active.", image->name, w, h));
}

void RemoteControl::Snapshot(const json::Value& id, const json::Value& args)
{
    WindowManager::Image* image = app_.windows_->Active();
    if (!image) {
        Reply(id, false, "No image is open.");
        return;
    }
    doc::Document& d = *image->doc;
    const int max = std::clamp(int(args["max_size"].Number(1024)), 16, 4096);
    int w = 0, h = 0;
    const std::vector<doc::Rgba> px = Fit(d.Composite(), d.Width(), d.Height(), max, w, h);
    std::string png = doc::PngDataUri(px, w, h);
    png.erase(0, png.find(',') + 1); // the data URI's base64 part
    std::string text = std::format("{}: {} x {}", image->name, d.Width(), d.Height());
    if (w != d.Width())
        text += std::format(" (shown at {} x {}; image coordinates are the full size)", w, h);
    Reply(id, true, text + ".", png);
}

void RemoteControl::PaintSvg(const json::Value& id, const json::Value& args)
{
    WindowManager::Image* image = app_.windows_->Active();
    if (!image) {
        Reply(id, false, "No image is open.");
        return;
    }
    doc::Document& d = *image->doc;
    if (d.Current().kind != doc::LayerKind::Raster) {
        Reply(id, false, "The current layer is not a raster layer.");
        return;
    }
    std::string svg = args["svg"].String();
    // A whole document is taken apart: its elements are drawn in image pixels.
    if (const size_t open = svg.find("<svg"); open != std::string::npos) {
        const size_t start = svg.find('>', open), end = svg.rfind("</svg>");
        if (start == std::string::npos || end == std::string::npos || end < start) {
            Reply(id, false, "The SVG is not complete.");
            return;
        }
        svg = svg.substr(start + 1, end - start - 1);
    }
    if (svg.find('<') == std::string::npos) {
        Reply(id, false, "svg: SVG elements to paint, such as <circle cx=\"50\" cy=\"50\" r=\"20\" fill=\"red\"/>.");
        return;
    }
    const bool painted = app_.canvas_->PaintSvg(d, svg, args["antialias"].Bool(true), "Paint SVG");
    Reply(id, painted, painted ? std::string("Painted on layer \"") + d.Current().name + "\"" + (d.HasSelection() ? " (inside the selection)." : ".")
                               : "The SVG could not be drawn (is it valid?).");
}

void RemoteControl::SetColors(const json::Value& id, const json::Value& args)
{
    std::string note;
    for (const char* which : {"foreground", "background"}) {
        if (!args.Has(which))
            continue;
        unsigned rgb;
        if (!ParseColor(args[which].String(), rgb)) {
            Reply(id, false, std::string(which) + ": a colour as \"#rrggbb\".");
            return;
        }
        const bool background = which[0] == 'b';
        (background ? app_.bg_ : app_.fg_) = rgb;
        // The tools paint the style, so it becomes the colour (a gradient, pattern or texture would hide it).
        if (app_.styles_->UseSolidColor(background))
            note += std::format(" The {} style was a gradient, pattern or texture; it is the plain colour now.", which);
    }
    app_.UpdateColors();
    Reply(id, true, std::format("Foreground {}, background {}.{}", Hex(app_.fg_), Hex(app_.bg_), note));
}

void RemoteControl::Undo(const json::Value& id, const json::Value& args)
{
    WindowManager::Image* image = app_.windows_->Active();
    if (!image) {
        Reply(id, false, "No image is open.");
        return;
    }
    const bool redo = args["redo"].Bool(false);
    const int steps = std::clamp(int(args["steps"].Number(1)), 1, 100);
    int done = 0;
    for (; done < steps && (redo ? image->doc->CanRedo() : image->doc->CanUndo()); ++done)
        redo ? app_.canvas_->Redo() : app_.canvas_->Undo();
    app_.RefreshImageState();
    Reply(id, true, std::format("{} {} step{}.", redo ? "Redid" : "Undid", done, done == 1 ? "" : "s"));
}

std::string RemoteControl::UseTool(const std::string& tool, const json::Value& options)
{
    if (!tool.empty() && tool != app_.tools_->Current().id) {
        const auto& tools = ToolOptions::Tools();
        if (std::none_of(tools.begin(), tools.end(), [&](const Tool& t) { return tool == t.id; }))
            return "No tool \"" + tool + "\" (info lists them).";
        app_.tools_->Select(tool);
        app_.canvas_->ToolChanged();
    }
    if (options.IsObject() && !options.Members().empty()) {
        std::map<std::string, std::string> values;
        for (const auto& [key, value] : options.Members()) {
            const std::string id = key.starts_with("opt-") ? key : "opt-" + key;
            values[id] = value.IsString() ? value.String() : value.IsNumber() ? std::format("{}", std::lround(value.Number()))
                                                                               : value.Bool() ? "1" : "0";
        }
        const std::vector<std::string> unknown = app_.tools_->SetOptions(values);
        if (!unknown.empty()) {
            std::string list;
            for (const std::string& u : unknown)
                list += (list.empty() ? "" : ", ") + u;
            return "The " + std::string(app_.tools_->Current().name) + " has no option " + list + " (tool_options lists them).";
        }
    }
    return {};
}

void RemoteControl::ToolOptions(const json::Value& id, const json::Value& args)
{
    if (const std::string error = UseTool(args["tool"].String(), args["options"]); !error.empty()) {
        Reply(id, false, error);
        return;
    }
    json::Value out;
    out.Set("tool", app_.tools_->Current().id).Set("name", app_.tools_->Current().name);
    json::Value options = json::Value::Array{};
    for (const auto& o : app_.tools_->DescribeOptions()) {
        json::Value option;
        option.Set("id", o.id).Set("label", o.label).Set("kind", o.kind).Set("value", o.value);
        if (o.kind == "number")
            option.Set("min", o.min).Set("max", o.max);
        if (o.kind == "choice") {
            json::Value choices = json::Value::Array{};
            for (size_t i = 0; i < o.choices.size(); ++i)
                choices.Push(std::format("{}={}", i, o.choices[i]));
            option.Set("choices", std::move(choices));
        }
        options.Push(std::move(option));
    }
    out.Set("options", std::move(options));
    Reply(id, true, out.Dump());
}

void RemoteControl::StartStroke(const json::Value& id, const json::Value& args)
{
    WindowManager::Image* image = app_.windows_->Active();
    if (!image) {
        Reply(id, false, "No image is open.");
        return;
    }
    if (const std::string error = UseTool(args["tool"].String(), args["options"]); !error.empty()) {
        Reply(id, false, error);
        return;
    }
    std::vector<doc::PointF> given;
    for (const json::Value& p : args["points"].Items())
        if (p.IsArray() && p.Items().size() >= 2)
            given.push_back({float(p.Items()[0].Number()), float(p.Items()[1].Number())});
    if (given.empty()) {
        Reply(id, false, "points: [[x, y], ...] in image pixels (one point is a click).");
        return;
    }
    // Filled in so no move is longer than 'step' pixels, as a mouse moving that way would report.
    const float step = float(std::clamp(args["step"].Number(4), 0.0, 1000.0));
    std::vector<doc::PointF> points{given[0]};
    for (size_t i = 1; i < given.size(); ++i) {
        const doc::PointF a = given[i - 1], b = given[i];
        const int n = step > 0 ? std::max(1, int(std::ceil(std::hypot(b.x - a.x, b.y - a.y) / step))) : 1;
        for (int k = 1; k <= n; ++k)
            points.push_back({a.x + (b.x - a.x) * float(k) / float(n), a.y + (b.y - a.y) * float(k) / float(n)});
    }
    if (points.size() > 20000) {
        Reply(id, false, "The stroke is too long (over 20000 moves); split it or use a bigger step.");
        return;
    }
    stroke_ = {};
    stroke_.active = true;
    stroke_.id = id;
    stroke_.image = image;
    stroke_.points = std::move(points);
    stroke_.right = args["button"].String() == "right";
    // The airbrush sprays for the time the button is down: one move a frame keeps it to the mouse's pace.
    stroke_.perFrame = std::clamp(int(args["points_per_frame"].Number(std::string(app_.tools_->Current().id) == "airbrush" ? 1 : 4)), 1, 1000);
}

} // namespace pictur::ui
