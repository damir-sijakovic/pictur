#pragma once
// The Styles swatches of the colour palette: solid colour, gradient, pattern or null for the foreground
// (stroke) and background (fill), the style flyout, and the Pattern dialog with its pattern picker.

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
    };
    struct OpenImage {
        std::string title;
        std::shared_ptr<const doc::PatternImage> image;
    };

    StylePalette(Rml::ElementDocument* doc, std::string patternDir);
    ~StylePalette();

    void RegisterPainters(NvgRenderer& renderer);
    void LoadState();
    void SaveState() const;

    const Style& Get(bool background) const { return background ? bg_ : fg_; }
    void Swap();
    // What a painting tool paints with: null when the style is a solid colour.
    std::shared_ptr<const doc::PatternFill> Fill(bool background, int docWidth, int docHeight) const;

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

    // NanoVG thumbnails: entry id (or "swatch-fg"...) with the settings they were made for.
    struct Thumb {
        int image = 0;
        std::string key;
    };
    std::map<std::string, Thumb> thumbs_;
    NVGcontext* vg_ = nullptr;
};

} // namespace pictur::ui
