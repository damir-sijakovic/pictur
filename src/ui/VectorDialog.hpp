// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Vector Properties (#dlg-vector), as in Paint Shop Pro 7: an SVG object's name, stroke and fill styles (solid
// colour, gradient, pattern or null), stroke width, join, miter limit, visibility and antialiasing.
//
// The Stroke and Fill swatches are StylePalette's vector swatches. Gradients and patterns become SVG paint servers in
// the layer's <defs>, marked data-pictur with the settings they were made from so the dialog can show them again:
//   Linear, Sunburst        <linearGradient> / <radialGradient> over the shape's bounding box, repeats and invert
//                           written out as stops;
//   Rectangular, Radial     no SVG equivalent: the gradient drawn into an image, as a <pattern> over the bounding box;
//   pattern                 the pattern image (scaled) as a <pattern>, laid on the image's pixels like a painted one.

#include "ui/StylePalette.hpp"

#include <string>

namespace Rml {
class ElementDocument;
}

namespace pictur::doc {
class Document;
}

namespace pictur::ui {

class VectorDialog {
public:
    VectorDialog(Rml::ElementDocument* doc, StylePalette& styles) : doc_(doc), styles_(styles) {}

    // Fills the dialog for an object of a vector layer; false when the path is not an object.
    bool Prepare(doc::Document& d, int layer, const std::string& path);
    // Greys the stroke settings when there is no stroke (each frame while the dialog is open).
    void Update();
    // Writes the changes into the layer's SVG (undoable); false when nothing changed.
    bool Apply(doc::Document& d);
    void Cancel();
    // Gives an object of a vector layer these stroke and fill styles (gradients and patterns as paint servers), as OK
    // does; no undo step (the caller makes one). False when the path is not an object.
    bool SetPaints(doc::Document& d, int layer, const std::string& path, const StylePalette::Style& stroke, const StylePalette::Style& fill);
    // The same on SVG text for an image of this size (a shape being dragged out, before it is in a layer).
    bool SetPaints(std::string& svg, int width, int height, const std::string& path, const StylePalette::Style& stroke, const StylePalette::Style& fill);
    // A paint value (a colour, none, or url(#...) of one of Pictur's gradients or patterns in svg) as the style that
    // made it (Text Entry shows an edited text's paints with it).
    StylePalette::Style StyleOfPaint(const std::string& paint, const std::string& svg)
    {
        bool foreign = false;
        return FromPaint(paint, svg, foreign);
    }

private:
    using Style = StylePalette::Style;

    Style FromPaint(const std::string& paint, const std::string& svg, bool& foreign);
    static bool SameStyle(const Style& a, const Style& b);

    Rml::ElementDocument* doc_;
    StylePalette& styles_;
    int layer_ = -1;
    std::string path_;
    Style stroke_, fill_;        // as the dialog opened
    std::string strokePaint_, fillPaint_;
    int width_ = 1, miter_ = 10; // stroke width in image pixels, miter limit
    std::string join_ = "miter";
    int lineStyle_ = 0; // the object's line style when the dialog opened
};

} // namespace pictur::ui
