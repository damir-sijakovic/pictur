// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/SvgTree.hpp"

#include "gfx/LineStyles.hpp"

#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace pictur {

namespace {

constexpr unsigned kParse = pugi::parse_default | pugi::parse_comments | pugi::parse_declaration;

std::string Local(const char* n)
{
    const char* colon = std::strchr(n, ':');
    return colon ? colon + 1 : n;
}

// The kind of a drawn element ("" for what is not drawn: defs, gradients, styles, metadata).
std::string KindOf(const pugi::xml_node& el)
{
    static const std::map<std::string, std::string> kinds{{"rect", "rect"}, {"circle", "ellipse"}, {"ellipse", "ellipse"},
        {"line", "line"}, {"polyline", "line"}, {"polygon", "polygon"}, {"path", "path"}, {"g", "group"}, {"a", "group"},
        {"switch", "group"}, {"svg", "group"}, {"text", "text"}, {"image", "image"}, {"use", "use"}};
    const auto it = kinds.find(Local(el.name()));
    return it == kinds.end() ? std::string() : it->second;
}

std::string TypeName(const pugi::xml_node& el)
{
    static const std::map<std::string, std::string> names{{"rect", "Rectangle"}, {"circle", "Circle"}, {"ellipse", "Ellipse"},
        {"line", "Line"}, {"polyline", "Polyline"}, {"polygon", "Polygon"}, {"path", "Path"}, {"g", "Group"}, {"a", "Link"},
        {"switch", "Switch"}, {"svg", "SVG"}, {"text", "Text"}, {"image", "Image"}, {"use", "Copy"}};
    const auto it = names.find(Local(el.name()));
    return it == names.end() ? std::string(el.name()) : it->second;
}

bool Hidden(const pugi::xml_node& el)
{
    if (std::string(el.attribute("display").value()) == "none")
        return true;
    std::string style = el.attribute("style").value();
    style.erase(std::remove_if(style.begin(), style.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }), style.end());
    return style.find("display:none") != std::string::npos;
}

void Collect(const pugi::xml_node& parent, const std::string& prefix, int depth, std::vector<SvgObject>& out)
{
    int index = 0;
    for (pugi::xml_node c : parent.children()) {
        if (c.type() != pugi::node_element)
            continue;
        const std::string path = prefix.empty() ? std::to_string(index) : prefix + "/" + std::to_string(index);
        ++index;
        const std::string kind = KindOf(c);
        if (kind.empty())
            continue;
        SvgObject o;
        o.path = path;
        o.kind = kind;
        o.depth = depth;
        o.visible = !Hidden(c);
        if (const char* label = c.attribute("inkscape:label").value(); *label)
            o.name = label;
        else if (const char* id = c.attribute("id").value(); *id)
            o.name = id;
        else
            o.name = TypeName(c);
        const size_t at = out.size();
        out.push_back(o);
        if (kind == "group") {
            Collect(c, path, depth + 1, out);
            out[at].hasChildren = out.size() > at + 1;
        }
    }
}

pugi::xml_node Find(pugi::xml_node root, const std::string& path)
{
    pugi::xml_node node = root;
    std::istringstream in(path);
    for (std::string part; std::getline(in, part, '/');) {
        int want = std::atoi(part.c_str()), index = 0;
        pugi::xml_node next;
        for (pugi::xml_node c : node.children())
            if (c.type() == pugi::node_element && index++ == want) {
                next = c;
                break;
            }
        if (!next)
            return {};
        node = next;
    }
    return node;
}

// A property from the element's style="" declarations, else its attribute; "" when it has neither.
std::string Property(const pugi::xml_node& el, const std::string& name)
{
    std::istringstream in(el.attribute("style").value());
    std::string found;
    for (std::string decl; std::getline(in, decl, ';');) {
        const size_t colon = decl.find(':');
        if (colon == std::string::npos)
            continue;
        std::string key = decl.substr(0, colon), value = decl.substr(colon + 1);
        key.erase(std::remove_if(key.begin(), key.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }), key.end());
        if (key == name) {
            const size_t a = value.find_first_not_of(" \t\r\n"), b = value.find_last_not_of(" \t\r\n");
            found = a == std::string::npos ? "" : value.substr(a, b - a + 1);
        }
    }
    return found.empty() ? std::string(el.attribute(name.c_str()).value()) : found;
}

// The value in effect: the element's own, else inherited from its parents.
std::string Inherited(pugi::xml_node el, const std::string& name, const std::string& fallback)
{
    for (; el && el.type() == pugi::node_element; el = el.parent())
        if (std::string v = Property(el, name); !v.empty() && v != "inherit")
            return v;
    return fallback;
}

// Sets an attribute, dropping the same property from style="" (which would win over it).
void SetProperty(pugi::xml_node el, const char* name, const std::string& value)
{
    if (pugi::xml_attribute style = el.attribute("style")) {
        std::istringstream in(style.value());
        std::string kept;
        for (std::string decl; std::getline(in, decl, ';');) {
            std::string key = decl.substr(0, decl.find(':'));
            key.erase(std::remove_if(key.begin(), key.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }), key.end());
            if (key != name && !key.empty())
                kept += (kept.empty() ? "" : ";") + decl;
        }
        if (kept.empty())
            el.remove_attribute(style);
        else
            style.set_value(kept.c_str());
    }
    if (value.empty())
        el.remove_attribute(name);
    else
        (el.attribute(name) ? el.attribute(name) : el.append_attribute(name)).set_value(value.c_str());
}

bool IsShape(const pugi::xml_node& el)
{
    const std::string k = KindOf(el);
    return !k.empty() && k != "group" && k != "use";
}

void ShapesUnder(const pugi::xml_node& el, const std::string& path, std::vector<std::pair<std::string, pugi::xml_node>>& out)
{
    if (IsShape(el)) {
        out.push_back({path, el});
        return;
    }
    if (KindOf(el) != "group")
        return;
    int index = 0;
    for (pugi::xml_node c : el.children()) {
        if (c.type() != pugi::node_element)
            continue;
        ShapesUnder(c, path.empty() ? std::to_string(index) : path + "/" + std::to_string(index), out);
        ++index;
    }
}

std::string Save(const pugi::xml_document& doc)
{
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_indent | pugi::format_no_declaration);
    return out.str();
}

} // namespace

std::vector<SvgObject> SvgObjects(const std::string& svg)
{
    std::vector<SvgObject> out;
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return out;
    Collect(doc.document_element(), "", 0, out);
    return out;
}

bool AppendSvgObject(std::string& svg, const std::string& element, std::string& path)
{
    pugi::xml_document doc, part;
    if (!doc.load_string(svg.c_str(), kParse) || !part.load_string(element.c_str()) || !part.document_element())
        return false;
    pugi::xml_node root = doc.document_element();
    int index = 0;
    for (pugi::xml_node c : root.children())
        if (c.type() == pugi::node_element)
            ++index;
    root.append_copy(part.document_element());
    path = std::to_string(index);
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_indent | pugi::format_no_declaration);
    svg = out.str();
    return true;
}

std::string UniqueSvgId(const std::string& svg, const std::string& base)
{
    for (int n = 1;; ++n) {
        const std::string id = n == 1 ? base : base + std::to_string(n);
        if (svg.find("id=\"" + id + "\"") == std::string::npos)
            return id;
    }
}

namespace {

// The objects among an element's siblings (other elements, such as <defs>, left out), in drawing order.
std::vector<pugi::xml_node> SiblingObjects(const pugi::xml_node& el)
{
    std::vector<pugi::xml_node> out;
    for (pugi::xml_node c : el.parent().children())
        if (c.type() == pugi::node_element && !KindOf(c).empty())
            out.push_back(c);
    return out;
}

} // namespace

bool SvgObjectPlace(const std::string& svg, const std::string& path, int& place, int& count)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return false;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el || KindOf(el).empty())
        return false;
    const std::vector<pugi::xml_node> siblings = SiblingObjects(el);
    count = int(siblings.size());
    place = int(std::find(siblings.begin(), siblings.end(), el) - siblings.begin());
    return true;
}

bool MoveSvgObject(std::string& svg, std::string& path, int steps)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return false;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el || KindOf(el).empty())
        return false;
    const std::vector<pugi::xml_node> siblings = SiblingObjects(el);
    const int place = int(std::find(siblings.begin(), siblings.end(), el) - siblings.begin());
    const int to = std::clamp(place + steps, 0, int(siblings.size()) - 1);
    if (to == place)
        return false;
    pugi::xml_node parent = el.parent();
    // Past the object it trades places with (other elements, as <defs>, stay where they are).
    const bool moved = to > place ? bool(parent.insert_move_after(el, siblings[size_t(to)])) : bool(parent.insert_move_before(el, siblings[size_t(to)]));
    if (!moved)
        return false;
    // Its new path: the same parents, its new index among the elements there.
    int index = 0;
    for (pugi::xml_node c : parent.children()) {
        if (c == el)
            break;
        if (c.type() == pugi::node_element)
            ++index;
    }
    const size_t slash = path.rfind('/');
    path = (slash == std::string::npos ? std::string() : path.substr(0, slash + 1)) + std::to_string(index);
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_indent | pugi::format_no_declaration);
    svg = out.str();
    return true;
}

bool SetSvgObjectVisible(std::string& svg, const std::string& path, bool visible)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return false;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el || KindOf(el).empty())
        return false;
    if (visible) {
        el.remove_attribute("display");
        // A display:none in the style goes too.
        if (pugi::xml_attribute style = el.attribute("style")) {
            std::string s = style.value(), kept;
            std::istringstream in(s);
            for (std::string decl; std::getline(in, decl, ';');) {
                std::string compact = decl;
                compact.erase(std::remove_if(compact.begin(), compact.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }),
                    compact.end());
                if (compact != "display:none" && !compact.empty())
                    kept += (kept.empty() ? "" : ";") + decl;
            }
            if (kept.empty())
                el.remove_attribute(style);
            else
                style.set_value(kept.c_str());
        }
    } else {
        (el.attribute("display") ? el.attribute("display") : el.append_attribute("display")).set_value("none");
    }
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_indent | pugi::format_no_declaration);
    svg = out.str();
    return true;
}

std::vector<std::string> SvgShapePaths(const std::string& svg, const std::string& path)
{
    std::vector<std::string> out;
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return out;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el || path.empty())
        return out;
    std::vector<std::pair<std::string, pugi::xml_node>> shapes;
    ShapesUnder(el, path, shapes);
    for (auto& s : shapes)
        out.push_back(s.first);
    return out;
}

std::string SvgElementById(const std::string& svg, const std::string& id)
{
    pugi::xml_document doc;
    if (id.empty() || !doc.load_string(svg.c_str(), kParse))
        return {};
    pugi::xml_node el = doc.find_node([&](pugi::xml_node n) { return n.type() == pugi::node_element && id == n.attribute("id").value(); });
    if (!el)
        return {};
    std::ostringstream out;
    el.print(out, "", pugi::format_raw);
    return out.str();
}

bool GetSvgObjectStyle(const std::string& svg, const std::string& path, SvgObjectStyle& out)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return false;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el || path.empty() || KindOf(el).empty())
        return false;
    out = SvgObjectStyle{};
    out.name = el.attribute("id").value();
    out.visible = !Hidden(el);
    std::vector<std::pair<std::string, pugi::xml_node>> shapes;
    ShapesUnder(el, path, shapes);
    const pugi::xml_node shape = shapes.empty() ? el : shapes.front().second;
    out.fill = Inherited(shape, "fill", "black");
    out.stroke = Inherited(shape, "stroke", "none");
    out.strokeWidth = std::strtof(Inherited(shape, "stroke-width", "1").c_str(), nullptr);
    out.join = Inherited(shape, "stroke-linejoin", "miter");
    if (out.join != "round" && out.join != "bevel")
        out.join = "miter";
    out.miterLimit = std::strtof(Inherited(shape, "stroke-miterlimit", "4").c_str(), nullptr);
    std::string rendering = Inherited(shape, "shape-rendering", "auto");
    std::transform(rendering.begin(), rendering.end(), rendering.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    out.antialias = rendering != "crispedges" && rendering != "optimizespeed";
    out.lineStyle = LineStyleOf(Inherited(shape, "stroke-dasharray", ""), !Inherited(shape, "marker-start", "").empty(),
        !Inherited(shape, "marker-end", "").empty(), out.strokeWidth);
    return true;
}

bool SetSvgObjectStyle(std::string& svg, const std::string& path, const SvgStyleChange& change)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return false;
    pugi::xml_node root = doc.document_element();
    pugi::xml_node el = Find(root, path);
    if (!el || path.empty() || KindOf(el).empty())
        return false;
    const SvgObjectStyle& st = change.style;

    // Name: the id, unless another element has it.
    if (st.name != el.attribute("id").value()) {
        pugi::xml_node other = st.name.empty() ? pugi::xml_node()
                                               : doc.find_node([&](pugi::xml_node n) {
                                                     return n.type() == pugi::node_element && n != el && st.name == n.attribute("id").value();
                                                 });
        const std::string id = other ? UniqueSvgId(svg, st.name) : st.name;
        if (id.empty())
            el.remove_attribute("id");
        else
            (el.attribute("id") ? el.attribute("id") : el.prepend_attribute("id")).set_value(id.c_str());
    }
    SetProperty(el, "display", st.visible ? "" : "none");
    // Antialias on the object; its shapes inherit it.
    SetProperty(el, "shape-rendering", st.antialias ? "" : "crispEdges");

    std::vector<std::pair<std::string, pugi::xml_node>> shapes;
    ShapesUnder(el, path, shapes);
    std::vector<std::string> lineDefs; // arrowhead markers the shapes' line style needs
    for (auto& [shapePath, shape] : shapes) {
        if (shape != el)
            SetProperty(shape, "shape-rendering", "");
        if (change.stroke) {
            const auto it = change.strokeFor.find(shapePath);
            SetProperty(shape, "stroke", it != change.strokeFor.end() ? it->second : st.stroke);
        }
        if (change.fill) {
            const auto it = change.fillFor.find(shapePath);
            SetProperty(shape, "fill", it != change.fillFor.end() ? it->second : st.fill);
        }
        if (change.strokeWidth) {
            const auto it = change.strokeWidthFor.find(shapePath);
            SetProperty(shape, "stroke-width", std::format("{:.6g}", it != change.strokeWidthFor.end() ? it->second : st.strokeWidth));
        }
        if (change.join)
            SetProperty(shape, "stroke-linejoin", st.join);
        if (change.miterLimit)
            SetProperty(shape, "stroke-miterlimit", std::format("{:.6g}", st.miterLimit));
        if (change.lineStyle) {
            // At the shape's own stroke width (as set now, or as it is).
            float width = std::strtof(Inherited(shape, "stroke-width", "1").c_str(), nullptr);
            if (change.strokeWidth) {
                const auto it = change.strokeWidthFor.find(shapePath);
                width = it != change.strokeWidthFor.end() ? it->second : st.strokeWidth;
            }
            const bool text = Local(shape.name()) == "text";
            SetProperty(shape, "stroke-dasharray", LineStyleDash(st.lineStyle, width));
            SetProperty(shape, "marker-start", text ? std::string() : LineStyleMarkerStart(st.lineStyle, width));
            SetProperty(shape, "marker-end", text ? std::string() : LineStyleMarkerEnd(st.lineStyle, width));
            if (!text)
                lineDefs.push_back(LineStyleDefs(st.lineStyle, width));
        }
    }

    // Arrowhead markers too (each once: shapes of one width share theirs, and the layer may have them already).
    std::vector<std::string> defsToAdd = change.defs;
    for (const std::string& group : lineDefs) {
        pugi::xml_document part;
        if (!part.load_string(("<g>" + group + "</g>").c_str()))
            continue;
        for (pugi::xml_node m : part.document_element().children()) {
            const std::string id = m.attribute("id").value();
            const bool have = doc.find_node([&](pugi::xml_node n) { return id == n.attribute("id").value(); }) ||
                std::any_of(defsToAdd.begin(), defsToAdd.end(), [&](const std::string& d) { return d.find("id=\"" + id + "\"") != std::string::npos; });
            if (have)
                continue;
            std::ostringstream one;
            m.print(one, "", pugi::format_raw);
            defsToAdd.push_back(one.str());
        }
    }
    // Paint servers into <defs> (made when there is none).
    if (!defsToAdd.empty()) {
        pugi::xml_node defs;
        for (pugi::xml_node c : root.children())
            if (Local(c.name()) == "defs") {
                defs = c;
                break;
            }
        if (!defs)
            defs = root.prepend_child("defs");
        for (const std::string& markup : defsToAdd) {
            pugi::xml_document part;
            if (part.load_string(markup.c_str()) && part.document_element())
                defs.append_copy(part.document_element());
        }
    }

    // Pictur's paint servers nothing refers to any more go.
    std::string text = Save(doc);
    std::vector<pugi::xml_node> unused;
    doc.find_node([&](pugi::xml_node n) {
        if (n.type() == pugi::node_element && n.attribute("data-pictur")) {
            const std::string ref = std::string("url(#") + n.attribute("id").value() + ")";
            if (text.find(ref) == std::string::npos)
                unused.push_back(n);
        }
        return false;
    });
    for (pugi::xml_node n : unused)
        n.parent().remove_child(n);
    svg = Save(doc);
    return true;
}

std::string SvgElementMarkup(const std::string& svg, const std::string& path)
{
    pugi::xml_document doc;
    if (path.empty() || !doc.load_string(svg.c_str(), kParse))
        return {};
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el)
        return {};
    std::ostringstream out;
    el.print(out, "", pugi::format_raw);
    return out.str();
}

std::string SvgElementName(const std::string& svg, const std::string& path)
{
    pugi::xml_document doc;
    if (path.empty() || !doc.load_string(svg.c_str(), kParse))
        return {};
    pugi::xml_node el = Find(doc.document_element(), path);
    return el ? Local(el.name()) : std::string();
}

bool ReplaceSvgElement(std::string& svg, const std::string& path, const std::string& element)
{
    pugi::xml_document doc, part;
    if (path.empty() || !doc.load_string(svg.c_str(), kParse) || !part.load_string(element.c_str(), kParse | pugi::parse_ws_pcdata) ||
        !part.document_element())
        return false;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el)
        return false;
    el.parent().insert_copy_before(part.document_element(), el);
    el.parent().remove_child(el);
    svg = Save(doc);
    return true;
}

std::string SvgWithoutObject(const std::string& svg, const std::string& path)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), pugi::parse_default | pugi::parse_ws_pcdata))
        return svg;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el || KindOf(el).empty())
        return svg;
    el.parent().remove_child(el);
    std::ostringstream out;
    doc.save(out, "", pugi::format_raw | pugi::format_no_declaration);
    return out.str();
}

std::string SvgOnlyObject(const std::string& svg, const std::string& path)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), pugi::parse_default | pugi::parse_ws_pcdata))
        return svg;
    pugi::xml_node el = Find(doc.document_element(), path);
    if (!el || KindOf(el).empty())
        return svg;
    // Up from the object: at each level, the other objects go (definitions, styles and the like stay).
    for (pugi::xml_node keep = el; keep && keep != doc.document_element(); keep = keep.parent()) {
        pugi::xml_node parent = keep.parent();
        for (pugi::xml_node c = parent.first_child(); c;) {
            pugi::xml_node next = c.next_sibling();
            if (c != keep && c.type() == pugi::node_element && !KindOf(c).empty())
                parent.remove_child(c);
            c = next;
        }
    }
    std::ostringstream out;
    doc.save(out, "", pugi::format_raw | pugi::format_no_declaration);
    return out.str();
}

void AddSvgDefs(std::string& svg, const std::string& defs)
{
    if (defs.empty())
        return;
    pugi::xml_document doc, part;
    if (!doc.load_string(svg.c_str(), kParse) || !part.load_string(("<defs>" + defs + "</defs>").c_str()))
        return;
    pugi::xml_node root = doc.document_element();
    pugi::xml_node into;
    for (pugi::xml_node c : root.children())
        if (c.type() == pugi::node_element && Local(c.name()) == "defs") {
            into = c;
            break;
        }
    bool added = false;
    for (pugi::xml_node d : part.document_element().children()) {
        if (d.type() != pugi::node_element)
            continue;
        const std::string id = d.attribute("id").value();
        if (!id.empty() && doc.find_node([&](pugi::xml_node n) { return id == n.attribute("id").value(); }))
            continue;
        if (!into)
            into = root.append_child("defs");
        into.append_copy(d);
        added = true;
    }
    if (!added)
        return;
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_indent | pugi::format_no_declaration);
    svg = out.str();
}

std::string SvgDefsMarkup(const std::string& svg)
{
    pugi::xml_document doc;
    if (!doc.load_string(svg.c_str(), kParse))
        return {};
    std::ostringstream out;
    for (pugi::xml_node c : doc.document_element().children())
        if (c.type() == pugi::node_element && Local(c.name()) == "defs")
            c.print(out, "", pugi::format_raw);
    return out.str();
}

} // namespace pictur

