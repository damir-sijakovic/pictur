// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Colors > Adjust dialogs of Paint Shop Pro 7 (Brightness/Contrast, Channel Mixer, Color Balance, Curves,
// Gamma Correction, Highlight/Midtone/Shadow, Hue/Saturation/Lightness, Hue Map, Levels, Red/Green/Blue,
// Threshold), Colors > Colorize, Posterize, Solarize, and the Effects dialogs (Blur, Sharpen, Noise, Geometric,
// Artistic, 3D): their before/after previews, trackbars and graphs, and the changes they make.
//
// The right preview shows the change; Proof shows it on the image itself, and Auto proof keeps doing so as the
// values change. Cancel puts the image back; OK makes the change as one undo step.

#include "doc/Adjust.hpp"
#include "doc/Document.hpp"
#include "doc/Filter.hpp"
#include "doc/Illumination.hpp"
#include "doc/TextureEffects.hpp"
#include "doc/Extrude.hpp"
#include "doc/BevelAdvanced.hpp"
#include "doc/Gradient.hpp"
#include "doc/GradientGlow.hpp"
#include "doc/Glass.hpp"
#include "doc/PerspectiveShadow.hpp"
#include "doc/Smoke.hpp"
#include "doc/Clouds.hpp"
#include "doc/Landscape.hpp"
#include "doc/Wood.hpp"

#include <array>
#include <filesystem>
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

class AdjustDialogs {
public:
    explicit AdjustDialogs(Rml::ElementDocument* doc) : doc_(doc) {}

    void RegisterPainters(NvgRenderer& renderer);

    // The dialog for an "adj.*" command ("" when there is none).
    static std::string DialogFor(const std::string& cmd);
    static bool Handles(const std::string& dialog) { return dialog.starts_with("dlg-adj-") || dialog.starts_with("dlg-fx-"); }
    // Takes the preview picture from the image and resets the dialog's previews.
    void Prepare(const std::string& dialog, doc::Document& d);
    // Keeps trackbars and their number boxes in step; call every frame while the dialog is on top.
    void Update(const std::string& dialog);

    // The previews' view of the current layer, zoomed by 'steps' of the wheel (true when the dialog has one).
    bool ZoomView(int steps);
    // Trackbar dragging, and dragging a preview to move its view. OnMouseDown returns true when it took the press.
    bool OnMouseDown(Rml::Event& event, float x, float y);
    void OnMouseMove(float x, float y);
    void OnMouseUp();

    // adj.proof, adj.autoproof and adj.reset from the dialog's buttons.
    void Command(const std::string& dialog, const std::string& cmd);
    // OK: makes the change (with an undo step) and returns its name; "" when the dialog changes nothing yet.
    std::string Apply(const std::string& dialog);
    // Cancel: the image as it was.
    void Cancel();
    // The foreground and background colours (Pattern Generator paints with them); set before Prepare.
    void SetPaintColors(unsigned foreground, unsigned background)
    {
        foreground_ = foreground;
        background_ = background;
    }
    // Drop Shadow's colour (its colour box opens the Color dialog).
    unsigned ShadowColor() const { return shadowColor_; }
    // Colour boxes of the effect dialogs (Cutout's co-shadow and co-interior): the colour, and setting it.
    bool IsColorBox(const std::string& id) const
    {
        return id == "co-shadow" || id == "co-interior" || id == "ib-light" || id == "pc-back" || id == "pc-color" || artColors_.contains(id);
    }
    unsigned BoxColor(const std::string& id) const
    {
        if (const auto it = artColors_.find(id); it != artColors_.end())
            return it->second;
        return id == "co-shadow" ? cutoutShadow_ : id == "ib-light" ? bevelLight_ : id == "pc-back" ? curlBack_ : id == "pc-color" ? curlColor_ : cutoutInterior_;
    }
    // Bevel presets: Pictur's (builtin) and the user's folders; Save As (false and why when the name cannot be
    // used), Delete (only the user's).
    // The folders each kind of file is read from, in order (an earlier folder's file winning over a later one's of the
    // same name): Dither to Palette's palettes (.gpl), Sculpture's patterns and Texture's textures, Gradient Glow's
    // gradients, Cloud Generator's puffs, Glass's reflection maps.
    void SetPaletteDirs(std::vector<std::string> dirs) { paletteDirs_ = std::move(dirs); }
    void SetImageDirs(std::vector<std::string> patterns, std::vector<std::string> textures)
    {
        patternDirs_ = std::move(patterns);
        textureDirs_ = std::move(textures);
    }
    void SetGradientDirs(std::vector<std::string> dirs) { gradientDirs_ = std::move(dirs); }
    void SetGeneratorDirs(std::vector<std::string> clouds, std::vector<std::string> reflections)
    {
        cloudDirs_ = std::move(clouds);
        reflectionDirs_ = std::move(reflections);
    }
    // Effects > User Defined: the folders its shaders (.glsl) are read from (the user's first), and the one saved to.
    void SetUserShaderDirs(std::vector<std::string> dirs, std::string saveDir)
    {
        userShaderDirs_ = std::move(dirs);
        userShaderSaveDir_ = std::move(saveDir);
    }
    // User Defined's Save As: the code saved under 'name' in the user's folder, and chosen in the list.
    bool SaveUserShader(const std::string& name, std::string& error);
    std::string UserShaderName() const; // the one chosen ("" when the code was changed)
    void SetPresetDirs(std::string builtin, std::string user)
    {
        presetDir_ = std::move(builtin);
        userPresetDir_ = std::move(user);
    }
    // The bevel dialog does Outer Bevel (else Inner Bevel); set before Prepare.
    void SetBevelOuter(bool outer);
    bool SaveBevelPreset(const std::string& name, std::string& error);
    bool CanDeleteBevelPreset() const;
    std::string BevelPresetName() const;
    void DeleteBevelPreset();
    void SetBoxColor(const std::string& id, unsigned rgb);
    // Buttonize's edge colour (the background colour); set before Prepare.
    void SetBackgroundColor(unsigned rgb) { backgroundColor_ = rgb & 0xFFFFFF; }
    void SetShadowColor(unsigned rgb);

private:
    // The dialog's colour change; false for dialogs that do not adjust anything yet.
    bool Op(const std::string& dialog, doc::PixelOp& op) const;
    // The dialog's change as a filter over a whole buffer (per-pixel changes included).
    bool Effect(const std::string& dialog, doc::AreaFn& fn) const;
    bool ArtEffect(const std::string& dialog, doc::AreaFn& fn) const; // Effects > Artistic Effects
    doc::DropShadowSettings ShadowSettings() const;
    unsigned shadowColor_ = 0x000000;
    // Page Curl: the corner (0..3, clockwise from the top left) and the colours behind the page and of its back.
    int curlCorner_ = 2;
    unsigned curlBack_ = 0x808080, curlColor_ = 0xFFFFFF;
    void SetCurlCorner(int corner); // also moves the point the corner curls to, to the same place from that corner
    // The Artistic Effects dialogs' colour boxes, by id: their colours (the defaults until changed).
    static const std::map<std::string, unsigned>& ArtColorDefaults();
    std::map<std::string, unsigned> artColors_ = ArtColorDefaults();
    // Lights: the five lights (the controls show lightShown_'s), and the Illumination dialogs' preset last applied
    // with the values it gave (changing them by hand makes the preset Custom).
    doc::LightSet lights_;
    int lightShown_ = 0;
    std::string illumPreset_, illumPresetValues_;
    void ShowLight();  // lights_[lightShown_] into the controls
    void StoreLight(); // and back
    void ApplyIllumPreset(const std::string& dialog, const std::string& name);
    std::vector<std::string> patternDirs_, textureDirs_, cloudDirs_, reflectionDirs_;
    // The image files in these folders, by name (an earlier folder's winning).
    static std::vector<std::filesystem::path> ImageFiles(const std::vector<std::string>& dirs);
    void LoadImageList(const char* selectId, const std::vector<std::string>& dirs); // fills the list once
    // The images Sculpture and Texture use, by path, loaded on first use.
    mutable std::map<std::string, std::shared_ptr<const doc::PatternImage>> images_;
    std::shared_ptr<const doc::PatternImage> Image(const std::string& path) const;
    doc::ReliefLight Relief(const std::string& pre) const; // a dialog's Image and Light groups
    doc::ExtrudeSettings ExtrudeSettings() const;
    void ApplyExtrudePreset(const std::string& name);
    std::string extrudePreset_ = "custom"; // the preset list's value last applied
    // Bevel Advanced: its profile (edited in the dialog), the point selected and being dragged, the surface's seed.
    doc::BevelAdvancedSettings BevelAdvancedSettings() const;
    std::vector<doc::ProfilePoint> bevadvProfile_ = doc::BevelProfile(0);
    int bevadvSelected_ = -1;
    bool bevadvDrag_ = false, bevadvOut_ = false;
    unsigned bevadvSeed_ = 1;
    std::string bevadvProfileShown_ = "0";
    // Gradient Glow: the gradient's stops (edited in the dialog), the selected one, the lumps' seed, the preset list's
    // value last applied, and the gradient presets for "From a gradient" (loaded on first use).
    // Glass: its settings from the controls, the preset list's value last applied, and the reflections folder's
    // images added to the map list (once).
    // Perspective Shadow: the box the shape's box is mapped onto (image pixels), the shape's box, the mode it is set
    // up for, the handle being dragged (0-3 corners, 4-7 sides top/right/bottom/left, 8 inside) and from where.
    // Smoke: its settings from the controls, the preset list's value last applied, the shape's width (presets are
    // sized to it) and the random seed.
    // Cloud Generator: its settings from the controls, and the clouds' random seed.
    // Wood: its settings from the controls, and the preset list's value last applied.
    doc::WoodSettings WoodSettings() const;
    void ApplyWoodPreset(int index);
    std::string woodPreset_ = "0";
    doc::LandscapeSettings LandscapeSettings() const;
    doc::CloudSettings CloudSettings() const;
    unsigned cloudSeed_ = 1;
    doc::SmokeSettings SmokeSettings() const;
    void ApplySmokePreset(int index);
    std::string smokePreset_ = "0";
    int smokeScale_ = 70;
    unsigned smokeSeed_ = 1;
    doc::PerspectiveShadowSettings ShadowBoxSettings() const;
    void ApplyShadowPreset(int index);
    void DragShadowBox(float x, float y);
    doc::Quad psQuad_{};
    doc::Quad psStartQuad_{};
    doc::IRect psBox_;
    int psMode_ = 1, psHandle_ = -1;
    float psStartX_ = 0, psStartY_ = 0;
    std::string psPreset_ = "0";
    // Image <-> editor (the left preview) for the box.
    doc::PointF ShadowToScreen(doc::PointF p) const;
    doc::Quad ShownShadowQuad() const; // the box where the shadow is: moved by Direction and Distance too
    doc::PointF ShadowFromScreen(float x, float y) const;
    doc::GlassSettings GlassSettings() const;
    void ApplyGlassPreset(int index);
    std::string glassPreset_ = "0";
    bool glassMapsLoaded_ = false;
    doc::GradientGlowSettings GlowSettings() const;
    std::vector<doc::GlowStop> glowStops_ = doc::GradientGlowSettings{}.stops;
    int glowSelected_ = -1;
    bool glowDrag_ = false, glowOut_ = false;
    unsigned glowSeed_ = 1;
    std::string glowPreset_ = "0";
    std::vector<std::string> gradientDirs_;
    std::vector<doc::Gradient> glowGradients_;
    bool glowGradientsLoaded_ = false;
    void ShowGlowStop();                  // the selected stop's colour and opacity into their boxes
    void DragGlowStop(float x, float y);
    void ApplyGlowPreset(int index);
    void ShowBevadvSelection(); // the Sharp box as the selected point
    void DragProfile(float x, float y);
    unsigned foreground_ = 0x000000, background_ = 0xFFFFFF;
    unsigned backgroundColor_ = 0xFFFFFF;
    // The image's size and its edit area when the dialog opened; whole="1" previews show the area scaled down.
    int imageW_ = 0, imageH_ = 0;
    doc::IRect area_;
    // Effects > User Defined.
    std::vector<std::string> userShaderDirs_;
    std::string userShaderSaveDir_;
    std::string userShaderShown_;   // the list's value last seen (a file, or "custom")
    std::string userShaderLoaded_;  // that file's text as loaded (the code differs: Custom)
    mutable std::string userError_; // the compiler's messages from the last run
    void LoadUserShaderList(const std::string& choose);
    void LoadUserShader(const std::string& path);
    std::string UserShaderCode() const;
    void SetUserShaderCode(const std::string& code);
    doc::ButtonizeSettings ButtonizeSettings() const;
    doc::ChiselSettings ChiselSettings() const;
    doc::CutoutSettings CutoutSettings() const;
    doc::BevelSettings BevelSettings() const;
    void ShowBevel(const doc::BevelSettings& s); // into the dialog's controls
    void LoadBevelPresets(const std::string& select);
    void SetDialAngle(float x, float y);
    std::vector<std::string> paletteDirs_;
    std::vector<std::pair<std::string, std::vector<doc::Rgba>>> palettes_; // name, colours (16 or more)
    void LoadPalettes(const char* selectId); // fills the dialog's palette list
    int bevelShape_ = 0;
    bool bevelOuter_ = false;
    std::string BevelLastKey() const { return bevelOuter_ ? "bevel.last.outer" : "bevel.last"; }
    unsigned bevelLight_ = 0xFFFFFF;
    std::string presetDir_, userPresetDir_;
    std::string presetShown_;      // the preset list's value last seen
    bool presetApplied_ = false;   // the values just changed by a preset (it stays chosen)
    Rml::Element* dialDrag_ = nullptr; // the dial being dragged
    unsigned cutoutShadow_ = 0x000000, cutoutInterior_ = 0xFFFFFF;
    std::vector<uint8_t> previewSelection_; // Chisel: the selection scaled as the preview (empty: no selection)
    // Channel Mixer: the fields show one output channel's settings (or the monochrome ones).
    void SyncMixer();
    void ShowMixerFields(const doc::MixerChannel& m);
    doc::MixerChannel MixerFields() const;
    // Color Balance: the sliders show one tone range's settings.
    void SyncBalance();
    void ShowTracks(const std::vector<std::pair<const char*, int>>& values);
    // Levels, Curves and Hue/Saturation/Lightness: settings per channel or colour range, shown one at a time.
    void SyncLevels();
    void SyncCurves();
    void SyncHsl();
    void SyncHueMap();
    // Dragging a Levels marker or a Curves point.
    void DragLevels(float x);
    void DragCurve(float x, float y, bool release);
    void ShowCurvePoint(); // the chosen point in the Input and Output boxes
    int Selected(const char* selectId) const; // a select box's value as a number
    std::string Values(const std::string& dialog) const; // the dialog's settings, to notice changes
    bool Checked(const char* id) const;                  // a check box or radio button is on
    void ShowProof(const std::string& dialog);
    void RestoreImage();
    void SetTrackFromMouse(Rml::Element* track, float x, float y);
    void DrawPreview(NVGcontext* vg, Rml::Element* el, const Rect& r);

    Rml::ElementDocument* doc_;
    Rml::Element* drag_ = nullptr;
    std::map<Rml::Element*, std::string> lastTrack_, lastText_; // values seen last frame, to tell which side changed
    // The previews' view of the current layer: its centre (image pixels) and zoom (preview to image pixels). Dragging
    // a preview moves it, the wheel zooms it. 'whole_': the dialog shows its whole area scaled down instead.
    std::vector<doc::Rgba> layer_; // the current layer's pixels when the dialog opened
    float viewX_ = 0, viewY_ = 0, viewZoom_ = 1;
    bool whole_ = false, viewChanged_ = false, panning_ = false;
    float panFromX_ = 0, panFromY_ = 0, panViewX_ = 0, panViewY_ = 0;
    // The preview picture: as much of the layer as the previews show at the view's zoom, around its centre.
    void TakeView();
    // Preview: the part of the current layer in view.
    std::vector<doc::Rgba> preview_;
    int previewW_ = 0, previewH_ = 0;
    int previewImage_ = 0;
    bool previewDirty_ = false;
    std::vector<doc::Rgba> result_; // the preview through the adjustment
    int resultImage_ = 0;
    bool resultDirty_ = false;
    std::string values_;            // settings the result preview was made for
    doc::Document* target_ = nullptr;
    std::vector<doc::Rgba> original_; // the current layer before a proof changed it (empty: not proofed)
    bool autoProof_ = false;
    // Channel Mixer settings for the red, green and blue outputs and for monochrome; which one the fields show.
    std::array<doc::MixerChannel, 3> mixer_{doc::MixerChannel{100, 0, 0, 0}, {0, 100, 0, 0}, {0, 0, 100, 0}};
    doc::MixerChannel mono_{100, 0, 0, 0};
    bool mixerMono_ = false;
    int mixerShown_ = -1; // output channel in the fields (-1: none yet)
    // Color Balance settings for shadows, midtones and highlights; which range the sliders show.
    std::array<doc::BalanceRange, 3> balance_{};
    int balanceShown_ = -1;
    // Levels for RGB, red, green and blue; the channel shown.
    std::array<doc::LevelsChannel, 4> levels_{};
    int levelsShown_ = -1;
    Rml::Element* levelsDrag_ = nullptr;
    int levelsMarker_ = 0; // marker being dragged: 0 low, 1 gamma (input only), 2 high
    doc::Lut levelsRamp_{};
    // Curves for RGB, red, green and blue; the channel shown and the chosen point.
    std::array<doc::CurvePoints, 4> curves_;
    int curvesShown_ = -1, curvePoint_ = -1;
    bool curveDrag_ = false;
    float mouseX_ = 0, mouseY_ = 0;
    // Hue/Saturation/Lightness for Master and the six colour ranges; the one shown.
    std::array<doc::HslEdit, 7> hsl_{};
    int hslShown_ = -1;
    // Gaussian Blur: sizes seen last frame, for the chain link.
};

} // namespace pictur::ui
