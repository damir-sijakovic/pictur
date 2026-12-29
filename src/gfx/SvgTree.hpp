// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// A vector layer's SVG as a tree of objects, for the Layer palette: the drawn elements (shapes, paths, groups, text,
// <use> copies) with their names and visibility. An object is addressed by its path: the element indices from the
// root <svg>, counting element children only ("2/0" = the first element inside the root's third).

#include <map>
#include <string>
#include <vector>

namespace pictur {

struct SvgObject {
    std::string path;    // element indices, "/"-separated
    std::string name;    // the id or Inkscape label; else the type, as PSP names objects ("Ellipse", "Rectangle")
    std::string kind;    // ellipse, rect, line, polygon, path, group, text, image, use
    int depth = 0;       // 0 = directly in the root
    bool visible = true; // not display="none"
    bool hasChildren = false;
};

// The objects in drawing order (first drawn first), groups before what they hold. Empty when the SVG cannot be read.
std::vector<SvgObject> SvgObjects(const std::string& svg);

// Adds an element (SVG markup) at the top of the drawing, writing the SVG back; its object path in 'path'.
bool AppendSvgObject(std::string& svg, const std::string& element, std::string& path);
// An id not yet used in the SVG: base, else base2, base3...
std::string UniqueSvgId(const std::string& svg, const std::string& base);

// An object's place among its siblings (the objects drawn in the same group, or the root): 0 drawn first (the
// bottom); 'count' of them. False when the path is not an object.
bool SvgObjectPlace(const std::string& svg, const std::string& path, int& place, int& count);
// Moves an object among its siblings by 'steps' places (positive: up, drawn later, on top; negative: down; a large
// number goes all the way), writing the SVG back; 'path' becomes its new path. False when it does not move.
bool MoveSvgObject(std::string& svg, std::string& path, int steps);
// For a drag drawn as a preview: the SVG without the object at 'path' (the layer drawn once under it), and the SVG with
// only that object (its groups' transforms and styles, and the <defs>, kept; every other object left out). Unchanged
// copies when the path is not an object.
// Definitions (markers, gradients...: elements with ids, as markup) added to the SVG's <defs> when it has none of
// that id yet; a <defs> is made at the end when there is none (objects' paths stay as they were).
void AddSvgDefs(std::string& svg, const std::string& defs);
// The SVG's <defs> (each whole, as markup; "" when it has none).
std::string SvgDefsMarkup(const std::string& svg);
std::string SvgWithoutObject(const std::string& svg, const std::string& path);
std::string SvgOnlyObject(const std::string& svg, const std::string& path);

// Shows or hides an object (display="none"), writing the SVG back. False when the path is not an object.
bool SetSvgObjectVisible(std::string& svg, const std::string& path, bool visible);

// An object's look, as the Vector Properties dialog shows it: read from its first shape, inherited values included.
// Paints are SVG values: "none", a colour, or "url(#id)" for a gradient or pattern.
struct SvgObjectStyle {
    std::string name;               // the element's id
    std::string stroke = "none", fill = "black";
    float strokeWidth = 1;
    std::string join = "miter";     // miter, round, bevel
    float miterLimit = 4;
    bool visible = true;
    bool antialias = true;          // false: shape-rendering="crispEdges"
    int lineStyle = 0;              // gfx/LineStyles.hpp: from the stroke's dashes and arrowhead markers
};
bool GetSvgObjectStyle(const std::string& svg, const std::string& path, SvgObjectStyle& out);

// The shapes at or under an object (their paths), in drawing order.
std::vector<std::string> SvgShapePaths(const std::string& svg, const std::string& path);
// The element at an object path, as markup ("" when there is none), and its tag ("text", "rect"...).
std::string SvgElementMarkup(const std::string& svg, const std::string& path);
std::string SvgElementName(const std::string& svg, const std::string& path);
// Puts new markup (one element) in the place of the element at an object path, writing the SVG back.
bool ReplaceSvgElement(std::string& svg, const std::string& path, const std::string& element);
// The element with an id, as markup; "" when there is none.
std::string SvgElementById(const std::string& svg, const std::string& id);

struct SvgStyleChange {
    SvgObjectStyle style;
    // What to write; the shapes keep the rest.
    bool stroke = false, fill = false, strokeWidth = false, join = false, miterLimit = false;
    bool lineStyle = false; // dashes and arrowheads for style.lineStyle at each shape's stroke width (text: dashes only)
    // Per shape path, a paint instead of style.stroke / style.fill (patterns placed for each shape's transform),
    // and a stroke width instead of style.strokeWidth (in each shape's own units).
    std::map<std::string, std::string> strokeFor, fillFor;
    std::map<std::string, float> strokeWidthFor;
    std::vector<std::string> defs; // gradients and patterns (markup) the paints refer to, added to <defs>
};
// Names, shows or hides the object and sets its shapes' painting, writing the SVG back. Paint servers Pictur made
// (data-pictur) that nothing refers to any more are removed. False when the path is not an object.
bool SetSvgObjectStyle(std::string& svg, const std::string& path, const SvgStyleChange& change);

} // namespace pictur
