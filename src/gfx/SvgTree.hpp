#pragma once
// A vector layer's SVG as a tree of objects, for the Layer palette: the drawn elements (shapes, paths, groups, text,
// <use> copies) with their names and visibility. An object is addressed by its path: the element indices from the
// root <svg>, counting element children only ("2/0" = the first element inside the root's third).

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

// Shows or hides an object (display="none"), writing the SVG back. False when the path is not an object.
bool SetSvgObjectVisible(std::string& svg, const std::string& path, bool visible);

} // namespace pictur
