// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Styles swatches of the colour palette: solid colour, gradient, pattern or null for the foreground
// (stroke) and background (fill), the style flyout, and the Pattern dialog with its pattern picker.

#include "doc/Gradient.hpp"
#include "doc/Pattern.hpp"
#include "doc/Texture.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
class NvgRenderer;
struct Rect;
} // namespace pictur

namespace pictur::ui {

class StylePalette {
public:
    enum class Kind { Color, Gradient, Pattern, None };
    struct Style {
        Kind kind = Kind::Color;
        std::string pattern;                       // pattern id: "file:<file name>" or "image:<title>"
        int scale = 100;                           // percent, 10..250
        int angle = 0;                             // degrees clockwise, 0..359
        std::shared_ptr<const doc::PatternImage> image;
        std::string gradient = "#1 Foreground-Background"; // gradient name
        doc::GradientSettings gradientSettings;
        unsigned color = 0; // Color: the colour, for the Vector Properties swatches (the palette's come from the colours)
    };
    struct OpenImage {
        std::string title;
        std::shared_ptr<const doc::PatternImage> image;
    };

    // patternDirs: pattern images; gradientDirs: gradient presets (see doc::LoadGradients); textureDirs: textures. Each
    // read in order, a file in an earlier folder winning; new gradients are saved in userGradientDir.
    // colors gives the current foreground and background colours (for the colour gradients).
    StylePalette(Rml::ElementDocument* doc, std::vector<std::string> patternDirs, std::vector<std::string> gradientDirs,
        std::vector<std::string> textureDirs, std::string userGradientDir, std::function<std::pair<unsigned, unsigned>()> colors);
    ~StylePalette();

    void RegisterPainters(NvgRenderer& renderer);

    // Gradients: the colour gradients, the Gradient Editor's current gradient, then the presets.
    static constexpr const char* kCurrentGradient = "Current gradient";
    std::vector<doc::Gradient> Gradients() const;
    const std::string& GradientDir() const { return userGradientDir_; } // where new gradients are saved
    void ReloadGradients(); // after the Gradient Editor changed the presets
    void SetCurrentGradient(const doc::GradientDef& def);
    // The gradient the Gradient dialog shows, and choosing another there.
    const std::string& EditedGradient() const { return edit_.gradient; }
    void ChooseEditedGradient(const std::string& name);
    void LoadState();
    void SaveState() const;

    const Style& Get(bool background) const { return background ? bg_ : fg_; }
    // The foreground or background style made the plain colour, without a texture (the remote control's colours)
    // unless keepTexture (Recent Colors). Returns whether anything changed.
    bool UseSolidColor(bool background, bool keepTexture = false);
    void Swap();
    // What a painting tool paints with on a document: null when the style is a solid colour.
    // Gradients span the selection's bounds, or the whole image.
    std::shared_ptr<const doc::PaintSource> Source(bool background, doc::Document& doc) const;

    // Textures swatches: on (a texture) or null.
    struct TextureStyle {
        bool on = false;
        std::string id; // "file:<file name>"
        std::shared_ptr<const doc::PatternImage> image;
        int strength = 100; // percent, 0..200 (100 = as in PSP)
        int scale = 100;    // percent, 10..250
        int angle = 0;      // degrees clockwise
    };
    const TextureStyle& GetTexture(bool background) const { return background ? bgTex_ : fgTex_; }
    // The texture a painting tool paints through, or null.
    std::shared_ptr<const doc::TextureMask> Texture(bool background) const;
    void SwapTextures();
    void PrepareTextureDialog(bool background);
    void AcceptTextureDialog();

    // Mouse and form events; true when handled.
    bool OnMouseDown(Rml::Event& event, float x, float y);
    bool OnClick(Rml::Event& event);
    void OnMouseMove(float x, float y);
    void OnMouseUp();
    bool OnChange(Rml::Event& event);
    void Update(); // picks up Scale changes made with the spin buttons and bar

    // Fills #dlg-pattern for one swatch; App then shows the dialog. Open images are offered as patterns too.
    void PrepareDialog(bool background, std::vector<OpenImage> openImages);
    void AcceptDialog();
    // Fills #dlg-gradient for one swatch; App then shows it.
    void PrepareGradientDialog(bool background);
    void AcceptGradientDialog();
    void CloseFlyout();
    void ClosePicker();

    // Vector Properties: while it is open, the style flyout and the Pattern and Gradient dialogs work on its Stroke
    // and Fill swatches (#vp-stroke, #vp-fill; the Text dialog's #te-stroke, #te-fill) instead of the palette's.
    void BeginVector(const Style& stroke, const Style& fill, const std::string& strokeId = "vp-stroke", const std::string& fillId = "vp-fill");
    void EndVector();
    bool VectorMode() const { return vector_; }
    Style& VectorStyle(bool fill) { return fill ? vFill_ : vStroke_; }
    // The gradient a style names (the colour gradients from the current colours).
    doc::Gradient GradientOf(const Style& style) const { return FindGradient(style.gradient); }
    // Loads the image of a style's pattern id; false when there is no such pattern.
    bool LoadPattern(Style& style);
    // The file of a pattern id ("" for open images and unknown ids).
    std::string PatternFile(const std::string& id);

private:
    struct Entry {
        std::string id, name, path;
        std::shared_ptr<const doc::PatternImage> image; // loaded on first use
    };

    void ScanPatterns();
    std::shared_ptr<const doc::PatternImage> Load(Entry& entry);
    Entry* Find(const std::string& id);
    void OpenFlyout(bool background, bool texture = false);
    void ScanTextures();
    Entry* FindTexture(const std::string& id);
    void UpdateTextureSwatches();
    void OpenTexturePicker();
    void SetKind(Kind kind);
    void OpenPicker();
    void SelectPattern(size_t index);
    void SetAngle(int angle);
    void SetTextureAngle(int angle); // the Texture dialog's
    void ShowDialogState();
    void AngleFromMouse(float x, float y);
    doc::Gradient FindGradient(const std::string& name) const;
    void ShowGradientState();
    void OpenGradientPicker();
    void GradientFromMouse(float x, float y);
    int GradientThumbnail(NVGcontext* vg, const doc::Gradient& gradient, const doc::GradientSettings& settings, int w, int h);
    // Thumbnail texture: the pattern tiled twice across, optionally at a scale and angle.
    int Thumbnail(NVGcontext* vg, const doc::PatternImage& image, int w, int h, int scale, int angle);

    Style& Slot(bool background) { return vector_ ? (background ? vFill_ : vStroke_) : (background ? bg_ : fg_); }

    Rml::ElementDocument* doc_;
    std::vector<std::string> patternDirs_;
    Style fg_, bg_;
    Style vStroke_, vFill_; // the Vector Properties swatches
    bool vector_ = false;
    std::string vStrokeId_ = "vp-stroke", vFillId_ = "vp-fill";
    std::vector<Entry> entries_;      // open images first, then the pattern folder
    bool scanned_ = false;
    bool flyoutBackground_ = false;
    bool flyoutOpen_ = false;
    bool flyoutTexture_ = false; // the open flyout belongs to a Textures swatch

    std::vector<std::string> textureDirs_;
    std::vector<Entry> textures_;
    bool texturesScanned_ = false;
    TextureStyle fgTex_, bgTex_, editTex_;
    bool textureDialog_ = false;
    // The texture as the dialog preview shows it (with its strength), and what it was made from.
    std::shared_ptr<const doc::PatternImage> texturePreview_;
    std::pair<const void*, int> texturePreviewKey_{};

    // Pattern dialog state.
    bool dialogBackground_ = false;
    Style edit_;
    std::vector<OpenImage> openImages_;
    bool draggingDial_ = false;
    bool draggingGradient_ = false;
    bool gradientDialog_ = false;

    std::vector<std::string> gradientDirs_;
    std::string userGradientDir_;
    std::vector<doc::Gradient> fileGradients_;
    doc::GradientDef currentGradient_; // the Gradient Editor's "Current gradient"
    int gradientsVersion_ = 0;         // in the thumbnails' keys: presets of the same name may have changed
    std::function<std::pair<unsigned, unsigned>()> colors_;

    // NanoVG thumbnails: entry id (or "swatch-fg"...) with the settings they were made for.
    struct Thumb {
        int image = 0;
        std::string key;
    };
    std::map<std::string, Thumb> thumbs_;
    NVGcontext* vg_ = nullptr;
};

} // namespace pictur::ui
