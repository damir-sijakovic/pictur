// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Draws an RmlUi document with NanoVG.
//
// RmlUi does the HTML/CSS layout. Instead of feeding RmlUi's triangle meshes to a GPU backend,
// this walks the laid-out element tree and draws each box with NanoVG in an orthographic
// 2D projection (one unit = one CSS pixel).
//
// Extra RCSS properties understood by the renderer:
//   bevel:        none | raised | window | sunken | pressed | default | thin-raised | thin-sunken
//                 | etched | etched-h | etched-v | grip-v | grip-h | field | frame
//                 Classic Windows 3D edges, drawn inside the border box.
//   gradient-to:  <colour>   horizontal gradient from background-color to this colour.
//   pattern:      none | dither | checker
//   text-emboss:  none | disabled   (inherited) classic disabled look: white shadow + grey text.
//   icon:         <tabler icon name>  drawn centred in the content box (the "icon" attribute wins).
//   icon-size:    <number> px, default fits the content box.
//   icon-weight:  <number> stroke width multiplier.
// Elements with a "paint" attribute call a custom painter registered with SetPainter().

#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/Types.h>

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct NVGcontext;

namespace Rml {
class Context;
class Element;
class ElementText;
} // namespace Rml

namespace pictur {

class NvgFontEngine;
class SvgIcons;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float Right() const { return x + w; }
    float Bottom() const { return y + h; }
    bool Empty() const { return w <= 0 || h <= 0; }
    Rect Intersect(const Rect& o) const;
};

// RmlUi requires a render interface. Nothing goes through it: the tree is drawn by NvgRenderer.
class NullRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override { return 1; }
    void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override {}
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String&) override
    {
        dimensions = {1, 1};
        return 1;
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override { return 1; }
    void ReleaseTexture(Rml::TextureHandle) override {}
    void EnableScissorRegion(bool) override {}
    void SetScissorRegion(Rml::Rectanglei) override {}
};

class NvgRenderer {
public:
    using Painter = std::function<void(NVGcontext*, Rml::Element*, const Rect& content)>;

    NvgRenderer(NVGcontext* vg, NvgFontEngine& fonts, SvgIcons& icons);

    // Must be called after Rml::Initialise() and before any style sheet is loaded.
    static void RegisterProperties();

    void SetPainter(const std::string& name, Painter painter);
    void Render(Rml::Context* context);

    // The colour scheme's colours for bevels, disabled text and selected input text (UseScheme).
    static inline unsigned kFace = 0xD4D0C8, kLight = 0xD4D0C8, kHighlight = 0xFFFFFF, kShadow = 0x808080, kDarkShadow = 0x404040;
    static inline unsigned kDisabled = 0x808080, kSelected = 0x0A246A, kSelectedText = 0xFFFFFF;
    // Takes the current colour scheme's colours (gfx/Scheme.hpp).
    static void UseScheme();

    NVGcontext* Vg() const { return vg_; }
    SvgIcons& Icons() { return icons_; }

private:
    struct SyntaxCache {
        const Rml::Element* element = nullptr;
        std::string language, text;
        std::vector<uint8_t> classes;
    } syntax_;
    struct Deferred {
        Rml::Element* element;
        Rect clip;
        float alpha;
        float z;
        size_t order;
    };

    void DrawElement(Rml::Element* el, Rect clip, float alpha, bool asStackingRoot);
    void DrawBox(Rml::Element* el, const Rect& border, float alpha);
    void DrawBevel(int kind, const Rect& r, float alpha);
    void DrawText(Rml::Element* el, float alpha);
    // The Editor's syntax colours: a class per byte of a text area's text (syntax="markup" or "glsl"), or null.
    const std::vector<uint8_t>* SyntaxClasses(Rml::ElementText* text);
    void DrawIcon(Rml::Element* el, const Rect& content, float alpha);
    void DrawCaret(Rml::Element* input, float alpha);
    void Scissor(const Rect& clip);

    NVGcontext* vg_;
    NvgFontEngine& fonts_;
    SvgIcons& icons_;
    Rml::Context* context_ = nullptr;
    std::unordered_map<std::string, Painter> painters_;
    std::vector<Deferred> deferred_;
    size_t deferredOrder_ = 0;
    double time_ = 0;
};

} // namespace pictur
