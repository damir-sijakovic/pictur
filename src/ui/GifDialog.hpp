// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// File > Export > GIF Animation: the frames' options (doc/GifAnimation.hpp), with a preview of the animation as it
// will be saved, made from a smaller copy of the layers and playing at the frames' delays. Save... asks where.

#include "doc/GifAnimation.hpp"

#include <memory>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class ElementDocument;
} // namespace Rml

namespace pictur {
struct Rect;
} // namespace pictur

namespace pictur::ui {

class GifDialog {
public:
    GifDialog(Rml::ElementDocument* doc, std::vector<std::string> paletteDirs) : doc_(doc), paletteDirs_(std::move(paletteDirs)) {}

    // Fills the dialog for this image (the options used last time).
    void Open(doc::Document* target);
    // ga.reset: the options as at first.
    void Command(const std::string& cmd);
    // Before each frame while the dialog shows: the preview made again when the options changed.
    void Update();
    void DrawPreview(NVGcontext* vg, const Rect& r);
    // Seconds until the preview shows its next frame.
    double FrameDue(double now) const;

    // The options as set (remembered for next time).
    doc::GifAnimationOptions Options();
    doc::Document* Target() const { return target_; }
    unsigned Background() const { return background_; }
    void SetBackground(unsigned rgb);

private:
    void LoadPalettes();
    void Show(const doc::GifAnimationOptions& o);
    doc::GifAnimationOptions Read() const;
    static std::string Serialize(const doc::GifAnimationOptions& o, int palette);

    Rml::ElementDocument* doc_;
    std::vector<std::string> paletteDirs_;
    std::vector<std::pair<std::string, std::vector<doc::Rgba>>> palettes_;
    doc::Document* target_ = nullptr;
    unsigned background_ = 0xFFFFFF;
    // The layers made smaller, for the preview.
    std::unique_ptr<doc::Document> small_;
    std::string key_;
    std::vector<std::vector<doc::Rgba>> frames_; // as saved: the palette's colours
    std::vector<int> delays_;
    int frameW_ = 0, frameH_ = 0;
    // Playing.
    double startedAt_ = -1;
    int shown_ = -1;
    int image_ = -1, imageW_ = 0, imageH_ = 0;
    NVGcontext* vg_ = nullptr;
    int previewW_ = 516, previewH_ = 180;
};

} // namespace pictur::ui
