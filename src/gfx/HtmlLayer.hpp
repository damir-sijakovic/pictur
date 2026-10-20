#pragma once
// Markup layers. HTML layers: laid out by RmlUi (its HTML/CSS subset: no scripts, canvas or grid), the <body> being
// the image area. Vector layers: SVG (gfx/SvgDraw.hpp). Either is drawn by NanoVG into an off-screen image the size of
// the picture, then read back into the layer's pixels.

#include "doc/Document.hpp"

#include <functional>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Context;
}

namespace pictur {

class NvgRenderer;

// The markup as an RmlUi document: <html> becomes <rml>, a fragment is put into a body, void tags are closed,
// rgba() alphas from 0..1 are scaled to RmlUi's 0..255, "background: <colour>" becomes background-color, and a
// base style sheet gives the usual HTML defaults (block elements, headings, bold, italic) with the body the
// size of the image.
std::string HtmlToRml(const std::string& html, int width, int height);

class HtmlLayerRenderer {
public:
    HtmlLayerRenderer(NVGcontext* vg, NvgRenderer& renderer) : vg_(vg), renderer_(renderer) {}
    ~HtmlLayerRenderer();

    // Draws the markup into width x height pixels (transparent where nothing is drawn). Call outside a NanoVG
    // frame. False (and error set) when the markup cannot be read.
    bool Render(const std::string& html, int width, int height, std::vector<doc::Rgba>& out, std::string& error);
    // The same for SVG.
    bool RenderSvg(const std::string& svg, int width, int height, std::vector<doc::Rgba>& out, std::string& error);

private:
    bool EnsureTarget(int width, int height);
    // Runs draw inside a NanoVG frame on the off-screen image and reads the pixels back.
    bool DrawOffscreen(int width, int height, const std::function<bool()>& draw, std::vector<doc::Rgba>& out, std::string& error);

    NVGcontext* vg_;
    NvgRenderer& renderer_;
    Rml::Context* context_ = nullptr;
    unsigned fbo_ = 0, texture_ = 0, stencil_ = 0;
    int width_ = 0, height_ = 0;
};

} // namespace pictur
