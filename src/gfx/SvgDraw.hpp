// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// SVG drawn with NanoVG, for vector layers. A static subset of SVG 1.1:
//   elements   svg, g, path, rect, circle, ellipse, line, polyline, polygon, use, defs,
//              linearGradient, radialGradient (with stops, href inheritance, gradientTransform)
//   painting   fill, stroke (colour, none, url(#gradient)), fill-rule, opacity, fill-/stroke-opacity,
//              stroke-width, stroke-linecap, stroke-linejoin, stroke-miterlimit, display, visibility
//   other      shape-rendering="crispEdges" (no antialiasing), transform (matrix, translate, scale, rotate, skewX, skewY), style="..." declarations
//   patterns   <pattern> whose tile is one <image> with a data: URI (PNG, JPEG...), repeated; patternUnits,
//              patternContentUnits, patternTransform
// Not yet: text, CSS <style> blocks and classes, filters, masks, clip paths, other pattern content, dashes, <image> elements.
// A root viewBox is scaled to fit the image (preserveAspectRatio, default xMidYMid meet); without one,
// one SVG unit is one pixel.

#include <array>
#include <optional>
#include <string>
#include <vector>

struct NVGcontext;

namespace pictur {

// Draws the SVG into the current NanoVG frame over width x height. False (and error set) when it cannot be read.
bool DrawSvg(NVGcontext* vg, const std::string& svg, float width, float height, std::string& error);

// How the SVG's own units sit on a width x height image: image = scale * unit + offset (per axis), from the root
// viewBox as DrawSvg places it; scale 1 and offset 0 without one.
void SvgUnitsOnImage(const std::string& svg, float width, float height, float& scaleX, float& scaleY, float& offsetX, float& offsetY);

// An SVG colour value ("#abc", "#aabbcc", "rgb(...)", a colour name) as 0xRRGGBB; nullopt for none, url(...) and the like.
std::optional<unsigned> SvgColor(const std::string& value);

// The shape at an object path (see SvgTree.hpp): its bounding box in its own user units, and the matrix
// [a b c d e f] taking those units to image pixels (all transforms above it, and the root viewBox). False when the
// path is not a shape.
bool SvgObjectGeometry(const std::string& svg, float width, float height, const std::string& path, std::array<float, 4>& bbox,
    std::array<float, 6>& toImage);

// ---- objects on the image (Object Selector). Object paths as in SvgTree.hpp; coordinates in image pixels. ----

// The object (a child of the root <svg>) whose shape is under an image point: inside its fill, or within
// tolerance pixels of its outline (or half its stroke width). The topmost one; "" for none.
std::string SvgObjectAt(const std::string& svg, float width, float height, float x, float y, float tolerance);

// An object's shapes as paths on the image, with their nodes (the points the path runs through).
struct SvgOutline {
    struct Segment {
        char op;    // 'M', 'L', 'C' (two control points, then the end), 'Z'
        float p[6];
    };
    std::vector<Segment> segments;
    std::vector<std::array<float, 2>> nodes;
};
std::vector<SvgOutline> SvgObjectOutlines(const std::string& svg, float width, float height, const std::string& path);

// The bounding box [x0 y0 x1 y1] of an object's shapes on the image; false when it has none.
bool SvgObjectBox(const std::string& svg, float width, float height, const std::string& path, std::array<float, 4>& box);

// Moves, scales... an object by an image transform [a b c d e f] (x' = a x + c y + e), folded into its transform="".
bool TransformSvgObject(std::string& svg, float width, float height, const std::string& path, const std::array<float, 6>& onImage);

// Node Edit: an object's nodes on the image, contour by contour, each with its curve handles (control points).
// Nodes are numbered in that order; the functions below take and give those numbers. Shapes become <path>s once their
// nodes change (as in PSP), keeping the node types in data-pictur-nodes.
struct SvgNode {
    std::string shape;            // the shape's object path
    int contour = 0, index = 0;   // in the shape
    std::array<float, 2> p{}, in{}, out{};
    bool hasIn = false, hasOut = false;
    char type = 'c';              // c cusp, s symmetric, a asymmetric, t smooth/tangent
    bool before = false, after = false;           // a segment before / after it
    bool curveBefore = false, curveAfter = false; // ...that is a curve
    bool closed = false, first = false, last = false;
};
std::vector<SvgNode> SvgObjectNodes(const std::string& svg, float width, float height, const std::string& path);

// Moves nodes by (dx, dy) with their handles (part 0), or one node's incoming (1) or outgoing (2) handle to (x, y):
// the other handle follows as the node's type wants.
bool MoveSvgNodes(std::string& svg, float width, float height, const std::string& path, const std::vector<int>& nodes, int part, float dx,
    float dy, float x, float y);

enum class SvgNodeOp { Delete, Merge, Join, Break, Close, ReverseContour, ReversePath, Symmetric, Asymmetric, Cusp, Tangent, ToLine, LineBefore,
    LineAfter, CurveBefore, CurveAfter };
// Edits the chosen nodes (and updates which nodes are chosen); false when it does not apply.
bool EditSvgNodes(std::string& svg, float width, float height, const std::string& path, std::vector<int>& selection, SvgNodeOp op);

// The contours of the chosen nodes (all with none chosen) as path data on the image.
std::string SvgNodesCopy(const std::string& svg, float width, float height, const std::string& path, const std::vector<int>& selection);
// Adds copied contours, moved by (dx, dy), to the shape of node 'target'; the pasted nodes become the chosen ones.
bool SvgNodesPaste(std::string& svg, float width, float height, const std::string& path, int target, const std::string& data, float dx, float dy,
    std::vector<int>& selection);
// Drawing mode: a node at (x, y) after node 'after' (continuing an open contour from its end), or starting a new
// contour. Returns the new node's number, -1 when it could not be added.
int SvgAddNode(std::string& svg, float width, float height, const std::string& path, int after, float x, float y);

} // namespace pictur
