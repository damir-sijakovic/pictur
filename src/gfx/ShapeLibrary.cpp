// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/ShapeLibrary.hpp"

#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string_view>

namespace pictur {

namespace {

std::string Local(const char* n)
{
    const char* colon = std::strchr(n, ':');
    return colon ? colon + 1 : n;
}

std::vector<float> Numbers(const char* s)
{
    std::vector<float> out;
    while (*s) {
        while (*s && (std::isspace(static_cast<unsigned char>(*s)) || *s == ','))
            ++s;
        if (!*s)
            break;
        char* end = nullptr;
        const float v = std::strtof(s, &end);
        if (end == s)
            break;
        out.push_back(v);
        s = end;
    }
    return out;
}

// The colours of the shape's own style go when the tool's style is used instead.
void StripPaint(pugi::xml_node node)
{
    for (const char* a : {"fill", "stroke", "stroke-width"})
        node.remove_attribute(a);
    if (pugi::xml_attribute style = node.attribute("style")) {
        std::istringstream in(style.value());
        std::string kept;
        for (std::string decl; std::getline(in, decl, ';');) {
            const size_t colon = decl.find(':');
            std::string key = colon == std::string::npos ? decl : decl.substr(0, colon);
            key.erase(std::remove_if(key.begin(), key.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }), key.end());
            if (key != "fill" && key != "stroke" && key != "stroke-width" && !decl.empty())
                kept += (kept.empty() ? "" : ";") + decl;
        }
        if (kept.empty())
            node.remove_attribute(style);
        else
            style.set_value(kept.c_str());
    }
    for (pugi::xml_node c : node.children())
        if (c.type() == pugi::node_element)
            StripPaint(c);
}

// Every outline taken out: the stroke attributes and style properties (stroke, stroke-width, stroke-dasharray...).
void StripStroke(pugi::xml_node node)
{
    for (pugi::xml_attribute a = node.first_attribute(); a;) {
        pugi::xml_attribute next = a.next_attribute();
        if (std::string_view(a.name()).starts_with("stroke"))
            node.remove_attribute(a);
        a = next;
    }
    if (pugi::xml_attribute style = node.attribute("style")) {
        std::istringstream in(style.value());
        std::string kept;
        for (std::string decl; std::getline(in, decl, ';');) {
            const size_t colon = decl.find(':');
            std::string key = colon == std::string::npos ? decl : decl.substr(0, colon);
            key.erase(std::remove_if(key.begin(), key.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }), key.end());
            if (!key.starts_with("stroke") && !decl.empty())
                kept += (kept.empty() ? "" : ";") + decl;
        }
        if (kept.empty())
            node.remove_attribute(style);
        else
            style.set_value(kept.c_str());
    }
    for (pugi::xml_node c : node.children())
        if (c.type() == pugi::node_element)
            StripStroke(c);
}

} // namespace

void ShapeLibrary::Load()
{
    shapes_.clear();
    skipped_ = 0;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const std::string& dir : dirs_)
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
            if (entry.is_regular_file() && entry.path().extension() == ".svg" &&
                std::none_of(files.begin(), files.end(), [&](const auto& f) { return f.filename() == entry.path().filename(); }))
                files.push_back(entry.path());
    // By file name, those starting with "_" first (a way to put favourites at the top of the list).
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        const std::string x = a.filename().string(), y = b.filename().string();
        const bool ux = !x.empty() && x[0] == '_', uy = !y.empty() && y[0] == '_';
        return ux != uy ? ux : x < y;
    });
    for (const auto& f : files) {
        std::ifstream in(f, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        pugi::xml_document doc;
        // Real SVG only: an image with an .svg name does not parse, or has no <svg> root.
        if (!doc.load_string(text.c_str()) || Local(doc.document_element().name()) != "svg") {
            ++skipped_;
            continue;
        }
        PresetShape shape;
        shape.file = f.string();
        shape.markup = text;
        for (pugi::xml_node c : doc.document_element().children())
            if (Local(c.name()) == "title")
                shape.name = c.child_value();
        if (shape.name.empty()) {
            // "09-star-1.svg" -> "Star 1" (and "_09-star-1.svg": the leading "_" only orders the list)
            std::string stem = f.stem().string();
            stem.erase(0, stem.find_first_not_of('_'));
            const size_t dash = stem.find('-');
            if (dash != std::string::npos && dash > 0 && std::all_of(stem.begin(), stem.begin() + long(dash), ::isdigit))
                stem = stem.substr(dash + 1);
            std::replace(stem.begin(), stem.end(), '-', ' ');
            if (!stem.empty())
                stem[0] = char(std::toupper(static_cast<unsigned char>(stem[0])));
            shape.name = stem;
        }
        shapes_.push_back(std::move(shape));
    }
}

const PresetShape* ShapeLibrary::Find(const std::string& name) const
{
    for (const PresetShape& s : shapes_)
        if (s.name == name)
            return &s;
    return nullptr;
}

std::string ShapeElement(const PresetShape& shape, float x0, float y0, float x1, float y1, const ShapeStyle& style, const std::string& id)
{
    pugi::xml_document doc;
    if (!doc.load_string(shape.markup.c_str()))
        return {};
    pugi::xml_node root = doc.document_element();
    // The shape's own area: its viewBox, else its width and height, else 100 x 100.
    std::vector<float> box = Numbers(root.attribute("viewBox").value());
    if (box.size() != 4 || box[2] <= 0 || box[3] <= 0) {
        const float w = std::strtof(root.attribute("width").value(), nullptr), h = std::strtof(root.attribute("height").value(), nullptr);
        box = {0, 0, w > 0 ? w : 100, h > 0 ? h : 100};
    }
    if (x1 < x0)
        std::swap(x0, x1);
    if (y1 < y0)
        std::swap(y0, y1);
    const float sx = std::max(0.001f, x1 - x0) / box[2], sy = std::max(0.001f, y1 - y0) / box[3];
    const std::string place = std::format("matrix({:.6g} 0 0 {:.6g} {:.6g} {:.6g})", sx, sy, x0 - box[0] * sx, y0 - box[1] * sy);

    // What is drawn (not the title or metadata).
    std::vector<pugi::xml_node> parts;
    bool defs = false;
    for (pugi::xml_node c : root.children()) {
        if (c.type() != pugi::node_element)
            continue;
        const std::string n = Local(c.name());
        if (n == "title" || n == "desc" || n == "metadata")
            continue;
        defs = defs || n == "defs" || n == "style";
        parts.push_back(c);
    }
    pugi::xml_document out;
    pugi::xml_node el;
    if (parts.size() == 1 && !defs) {
        // One part: the element itself, placed by its transform (keeping any of its own).
        el = out.append_copy(parts[0]);
        const std::string own = el.attribute("transform").value();
        el.remove_attribute("transform");
        el.prepend_attribute("transform").set_value((place + (own.empty() ? "" : " " + own)).c_str());
    } else {
        el = out.append_child("g");
        el.append_attribute("transform").set_value(place.c_str());
        for (pugi::xml_node p : parts)
            el.append_copy(p);
    }
    el.remove_attribute("id");
    el.prepend_attribute("id").set_value(id.c_str());
    if (!style.retain) {
        StripPaint(el);
        // The outline width is given in the box's units; the shape's units are scaled by the transform.
        el.append_attribute("fill").set_value(style.fill.c_str());
        if (style.stroke) {
            el.append_attribute("stroke").set_value(style.strokeColor.c_str());
            el.append_attribute("stroke-width").set_value(std::format("{:.6g}", style.strokeWidth / std::max(0.001f, (sx + sy) / 2)).c_str());
        }
    }
    if (!style.stroke) {
        // No outlines: none of the shape's own either.
        StripStroke(el);
        el.append_attribute("stroke").set_value("none");
    }
    if (!style.antialias)
        el.append_attribute("shape-rendering").set_value("crispEdges");
    std::ostringstream s;
    el.print(s, "  ", pugi::format_raw);
    return s.str();
}

} // namespace pictur
