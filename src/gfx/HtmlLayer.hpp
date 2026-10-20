#pragma once
// HTML layers: markup laid out by RmlUi (its HTML/CSS subset: no scripts, canvas or grid) and drawn by NanoVG into an
// off-screen image the size of the picture, then read back into the layer's pixels. The <body> is the image area.

#include "doc/Document.hpp"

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

private:
    bool EnsureTarget(int width, int height);

    NVGcontext* vg_;
    NvgRenderer& renderer_;
    Rml::Context* context_ = nullptr;
    unsigned fbo_ = 0, texture_ = 0, stencil_ = 0;
    int width_ = 0, height_ = 0;
};

} // namespace pictur
