#include "gfx/SvgTree.hpp"

#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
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

} // namespace pictur
