// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > 3D Effects > Load 3D Object: a model chosen from the objs resource folders (the user's first, a file there
// winning over Pictur's own of the same name) or any .obj file, shown in a preview as it will be drawn (dragged to turn
// it), with its view. OK paints it onto the current layer: centred in the image, or fitted into the selection's box
// and only inside the selection. Proof shows it on the image meanwhile; Auto proof keeps doing so as it changes.

#include "doc/Model3D.hpp"

#include <memory>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Element;
class ElementDocument;
} // namespace Rml

namespace pictur {
class ModelRenderer;
struct Rect;
} // namespace pictur

namespace pictur::ui {

class ModelDialog {
public:
    ModelDialog(Rml::ElementDocument* doc, std::vector<std::string> dirs) : doc_(doc), dirs_(std::move(dirs)) {}

    // Lists the models again (keeping the one chosen last time, when it is still there); 'target' gets the model.
    void Open(doc::Document* target);
    // m3.proof, m3.autoproof and m3.reset (the view as at first).
    void Command(const std::string& cmd);
    // OK: the model painted (one undo step). Call with the GL context current, outside NanoVG's frame.
    bool Apply(ModelRenderer& renderer, std::string& error);
    // Cancel: the image as it was.
    void Cancel();
    // A file from elsewhere (Browse...), listed and chosen.
    void Choose(const std::string& path);
    // Before each frame while the dialog shows (outside NanoVG's frame): the model loaded when another is chosen,
    // the view read from the dialog, the preview drawn again when either changed.
    void Update(ModelRenderer& renderer);
    // The preview's painter.
    void DrawPreview(NVGcontext* vg, const Rect& r);
    // Dragging in the preview turns the model (true when the press was there).
    bool OnMouseDown(Rml::Element* target, float x, float y, bool right);
    void OnMouseMove(float x, float y);
    void OnMouseUp();

    std::shared_ptr<const doc::Model3D> Model() const { return model_; }
    doc::ModelView View() const { return view_; }

private:
    doc::ModelView ReadView() const;
    void ShowView(const doc::ModelView& v);
    void SetInfo(const std::string& text);
    // The view for the whole image: fitted into the selection's box when there is one.
    doc::ModelView ImageView() const;
    bool RenderImage(ModelRenderer& renderer, std::vector<doc::Rgba>& out, std::string& error);
    void RestoreImage();

    Rml::ElementDocument* doc_;
    std::vector<std::string> dirs_;
    std::string chosen_;   // the file chosen in the list
    std::string loaded_;   // the file model_ came from
    std::shared_ptr<const doc::Model3D> model_;
    doc::ModelView view_;
    // The preview: drawn into pixels by the GPU, shown as a NanoVG image.
    int previewW_ = 0, previewH_ = 0;
    std::string previewKey_;
    std::vector<doc::Rgba> previewPx_;
    int pxW_ = 0, pxH_ = 0; // previewPx_'s size
    bool previewNew_ = false;
    int image_ = -1, imageW_ = 0, imageH_ = 0;
    NVGcontext* vg_ = nullptr;
    // Proof: the layer as it was while the image shows the model.
    doc::Document* target_ = nullptr;
    std::vector<doc::Rgba> original_;
    bool proofWanted_ = false, autoProof_ = false;
    std::string proofKey_;
    // Turning by dragging.
    bool dragging_ = false, dragRight_ = false;
    float dragX_ = 0, dragY_ = 0;
    doc::ModelView dragStart_;
};

} // namespace pictur::ui
