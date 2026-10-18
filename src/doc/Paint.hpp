#pragma once
// Pixel operations for the painting tools. They change the document's current layer
// and report the changed area; the caller wraps them in Document::BeginEdit/EndEdit.

#include "doc/Document.hpp"

#include <random>
#include <vector>

namespace pictur::doc {

struct BrushSettings {
    int size = 11;       // diameter in pixels, 1..200
    int hardness = 0;    // 0..100: 0 fades from the centre, 100 is a hard edge
    int opacity = 100;   // 1..100
    int step = 1;        // dab spacing, percent of the size
    int density = 100;   // percent of pixels touched by each dab
    bool round = false;  // shape: round or square
    bool buildUp = true; // overlapping dabs add up; otherwise a stroke never exceeds the opacity
};

enum class BrushMode { Paint, Erase };

class Stroke {
public:
    // color is the paint colour; for Erase on a Background layer it is the background colour.
    Stroke(Document& doc, const BrushSettings& brush, BrushMode mode, Rgba color);

    void MoveTo(float x, float y);
    void LineTo(float x, float y);
    void Dab(float x, float y);

    IRect Changed() const { return changed_; }

private:
    float Coverage(float dx, float dy) const;
    void Apply(int x, int y, float k);

    Document& doc_;
    BrushSettings brush_;
    BrushMode mode_;
    Rgba color_;
    IRect area_;
    IRect changed_;
    float lastX_ = 0, lastY_ = 0;
    float carry_ = 0; // distance travelled since the last dab
    std::vector<float> mask_; // per-pixel stroke coverage when not building up
    std::minstd_rand rng_{12345};
};

enum class MatchMode { None, Rgb, Hue, Brightness, Opacity };

// Fills the area of similar colour around (x, y). Returns the changed area.
IRect FloodFill(Document& doc, int x, int y, Rgba color, MatchMode mode, int tolerance, int opacity, bool sampleMerged);

// Clears the edit area: transparent, or the background colour on a Background layer.
IRect ClearArea(Document& doc, Rgba background);
// Flips (top to bottom) or mirrors (left to right) the edit area of the current layer.
IRect FlipArea(Document& doc, bool vertical);

} // namespace pictur::doc
