#pragma once
// The Styles swatches of the colour palette: solid colour, gradient, pattern or null for the foreground
// (stroke) and background (fill), the style flyout, and the Pattern dialog with its pattern picker.

#include "doc/Gradient.hpp"
#include "doc/Pattern.hpp"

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
    };
    struct OpenImage {
        std::string title;
        std::shared_ptr<const doc::PatternImage> image;
    };

    // patternDir: pattern images; gradientFile: gradient definitions (see doc::ParseGradients).
    // colors gives the current foreground and background colours (for the colour gradients).
    StylePalette(Rml::ElementDocument* doc, std::string patternDir, std::string gradientFile,
        std::function<std::pair<unsigned, unsigned>()> colors);
    ~StylePalette();

    void RegisterPainters(NvgRenderer& renderer);
    void LoadState();
    void SaveState() const;

    const Style& Get(bool background) const { return background ? bg_ : fg_; }
    void Swap();
    // What a painting tool paints with on a document: null when the style is a solid colour.
    // Gradients span the selection's bounds, or the whole image.
    std::shared_ptr<const doc::PaintSource> Source(bool background, doc::Document& doc) const;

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

private:
    struct Entry {
        std::string id, name, path;
        std::shared_ptr<const doc::PatternImage> image; // loaded on first use
    };

    void ScanPatterns();
    std::shared_ptr<const doc::PatternImage> Load(Entry& entry);
    Entry* Find(const std::string& id);
    void OpenFlyout(bool background);
    void SetKind(Kind kind);
    void OpenPicker();
    void SelectPattern(size_t index);
    void SetAngle(int angle);
    void ShowDialogState();
    void AngleFromMouse(float x, float y);
    std::vector<doc::Gradient> Gradients() const; // the colour gradients first, then the file's
    doc::Gradient FindGradient(const std::string& name) const;
    void ShowGradientState();
    void OpenGradientPicker();
    void GradientFromMouse(float x, float y);
    int GradientThumbnail(NVGcontext* vg, const doc::Gradient& gradient, const doc::GradientSettings& settings, int w, int h);
    // Thumbnail texture: the pattern tiled twice across, optionally at a scale and angle.
    int Thumbnail(NVGcontext* vg, const doc::PatternImage& image, int w, int h, int scale, int angle);

    Rml::ElementDocument* doc_;
    std::string patternDir_;
    Style fg_, bg_;
    std::vector<Entry> entries_;      // open images first, then the pattern folder
    bool scanned_ = false;
    bool flyoutBackground_ = false;
    bool flyoutOpen_ = false;

    // Pattern dialog state.
    bool dialogBackground_ = false;
    Style edit_;
    std::vector<OpenImage> openImages_;
    bool draggingDial_ = false;
    bool draggingGradient_ = false;
    bool gradientDialog_ = false;

    std::string gradientFile_;
    std::vector<doc::Gradient> fileGradients_;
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
