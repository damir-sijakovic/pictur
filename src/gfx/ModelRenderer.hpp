// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Draws a 3D model (doc/Model3D.hpp) with OpenGL ES 3 into an off-screen image (the picture's size, or a preview's) and
// reads it back into the layer's pixels (transparent round the model). The light sits with the viewer, so turning the
// model shows its other sides lit the same way. Shadings: smooth (the model's normals), flat (one per face), toon
// (three bands and a hard highlight), clay (one grey, no textures) and wireframe (the triangles' edges). An outline is
// the model's back faces pushed out along their normals and drawn behind it. Drawn with 4x multisampling, or once
// without it (a draft) while the model is being dragged.
//
// The model's triangles and textures stay on the GPU while the same model is drawn again.

#include "doc/Document.hpp"
#include "doc/Model3D.hpp"

#include <memory>
#include <string>
#include <vector>

namespace pictur {

class ModelRenderer {
public:
    ModelRenderer() = default;
    ~ModelRenderer();
    ModelRenderer(const ModelRenderer&) = delete;
    ModelRenderer& operator=(const ModelRenderer&) = delete;

    // Call with the GL context current and outside a NanoVG frame. The pixels are not premultiplied.
    bool Render(const std::shared_ptr<const doc::Model3D>& model, const doc::ModelView& view, int width, int height, bool draft,
        std::vector<doc::Rgba>& out, std::string& error);

private:
    bool EnsureProgram(std::string& error);
    bool EnsureTargets(int width, int height, std::string& error);
    void Upload(const std::shared_ptr<const doc::Model3D>& model);
    void FreeModel();
    void FreeTargets();

    unsigned program_ = 0;
    unsigned vao_ = 0, vbo_ = 0;
    std::vector<unsigned> textures_; // per material (0: none)
    std::weak_ptr<const doc::Model3D> uploaded_;
    const doc::Model3D* uploadedPtr_ = nullptr;
    unsigned msFbo_ = 0, msColor_ = 0, msDepth_ = 0; // multisampled
    unsigned fbo_ = 0, color_ = 0, depth_ = 0;       // resolved (and drafts)
    int width_ = 0, height_ = 0, samples_ = 0;
};

} // namespace pictur
