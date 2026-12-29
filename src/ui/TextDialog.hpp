// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Text Entry (#dlg-text), as in Paint Shop Pro 7: font, size, kerning and leading, bold / italic / underline /
// strikethrough, alignment, the stroke and fill styles, and the text. The text is an SVG <text> element: a <tspan> a
// line, in the fonts of the FontLibrary. Created as a vector object (editable again with the Text tool), a
// selection, or a floating selection.

#include "ui/StylePalette.hpp"

#include <RmlUi/Core/Types.h>

#include <string>

namespace Rml {
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
class NvgRenderer;
}

namespace pictur::ui {

struct TextSettings {
    std::string family = "DejaVu Sans";
    int size = 36;    // pixels
    int kerning = 0;  // extra space between letters, 1/1000 em
    int leading = 0;  // extra space between lines, pixels
    bool bold = false, italic = false, underline = false, strike = false;
    int align = 0;    // 0 left, 1 centre, 2 right
    bool antialias = true;
    int createAs = 0; // 0 vector, 1 selection, 2 floating
    float strokeWidth = 1; // the outline's width (image pixels)
    int lineStyle = 0;     // its line style (gfx/LineStyles.hpp; dashes only)
    std::string text;
};

class TextDialog {
public:
    TextDialog(Rml::ElementDocument* doc, StylePalette& styles) : doc_(doc), styles_(styles) {}
    void RegisterPainters(NvgRenderer& renderer);

    // New text at an image point; or, with a text element's markup, that text to change (its point from the
    // element, units mapped to the image by scale and offset).
    // background: the colour the background style fills new text with.
    void Prepare(Rml::Vector2f at, const std::string& element, float scale, Rml::Vector2f offset, unsigned background);
    // The settings given to the next new text.
    void Remember(const TextSettings& s) { last_ = s; }
    // The dialog's buttons (bold... alignment, Standard text, the preview eye); true when handled.
    bool OnClick(Rml::Event& event);
    void Cancel();

    TextSettings Settings() const;
    // Text being changed: its paints as they are in the layer, and the swatches showing them (its gradients and
    // patterns as made, not just "a gradient"; unchanged, they stay as they are).
    const std::string& OriginalFill() const { return originalFill_; }
    const std::string& OriginalStroke() const { return originalStroke_; }
    void ShowPaints(const StylePalette::Style& stroke, const StylePalette::Style& fill);
    // The outline's width and line style for new text (the Text tool's options); text being changed keeps its own.
    void SetOutline(float width, int lineStyle)
    {
        outlineWidth_ = width;
        outlineStyle_ = lineStyle;
    } // as the dialog shows them
    Rml::Vector2f At() const { return at_; }
    bool Editing() const { return !original_.empty(); }
    bool Preview() const { return preview_; }
    // The text element: at (x, y) in units of 'scale' pixels (the layer's SVG units), with the given paints and id.
    static std::string Element(const TextSettings& s, float x, float y, float scale, const std::string& fill, const std::string& stroke,
        const std::string& id);
    // The paints for the dialog's styles: colours as they are; gradients and patterns as a colour (they are given to
    // the object after it is made). keep: the edited text's own paint, while its swatch is unchanged.
    std::string FillPaint() const;
    std::string StrokePaint() const;
    bool FillChanged() const;
    bool StrokeChanged() const;
    const StylePalette::Style& FillStyle() const { return styles_.VectorStyle(true); }
    const StylePalette::Style& StrokeStyle() const { return styles_.VectorStyle(false); }
    std::string OriginalId() const { return originalId_; }

private:
    std::string Paint(const StylePalette::Style& s, const StylePalette::Style& start, const std::string& original) const;
    void SetToggle(const char* id, bool on);
    bool Toggle(const char* id) const;
    void ShowAlign(int align);

    Rml::ElementDocument* doc_;
    StylePalette& styles_;
    Rml::Vector2f at_{};
    std::string original_, originalId_, originalFill_, originalStroke_;
    StylePalette::Style startFill_, startStroke_;
    TextSettings last_; // remembered for the next new text
    float outlineWidth_ = 1;
    int outlineStyle_ = 0;
    int align_ = 0;
    bool preview_ = true;
};

} // namespace pictur::ui
