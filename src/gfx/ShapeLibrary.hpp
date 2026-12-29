// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Preset Shapes: the SVG files in resources/shapes (sorted by file name, named by their <title>), drawn into a box
// as an SVG object for a vector layer, or as pixels.

#include <string>
#include <vector>

namespace pictur {

struct PresetShape {
    std::string name;   // the SVG's <title>, else the file name
    std::string file;
    std::string markup; // the whole SVG
};

class ShapeLibrary {
public:
    // The shapes in these folders (an earlier folder's file winning over a later one of the same name).
    explicit ShapeLibrary(std::vector<std::string> dirs) : dirs_(std::move(dirs)) {}
    // Reads the folder; files that are not SVG (an image renamed .svg, say) are left out and counted.
    void Load();
    const std::vector<PresetShape>& Shapes() const { return shapes_; }
    const PresetShape* Find(const std::string& name) const;
    int Skipped() const { return skipped_; }

private:
    std::vector<std::string> dirs_;
    std::vector<PresetShape> shapes_;
    int skipped_ = 0;
};

struct ShapeStyle {
    bool retain = true;        // the shape's own colours; otherwise these:
    std::string strokeColor = "#000000", fill = "#ffffff"; // "none" for no outline / no fill
    float strokeWidth = 1;     // in the units of the box
    bool antialias = true;     // false: shape-rendering="crispEdges"
    bool stroke = true;        // false: no outlines at all (the shape's own ones taken out too)
};

// The shape stretched over the box (x0, y0) - (x1, y1), as one SVG element (or a group when the shape has several
// parts), named 'id'.
std::string ShapeElement(const PresetShape& shape, float x0, float y0, float x1, float y1, const ShapeStyle& style, const std::string& id);

} // namespace pictur
