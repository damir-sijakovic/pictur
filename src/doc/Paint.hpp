#pragma once
// Pixel operations for the painting tools. They change the document's current layer
// and report the changed area; the caller wraps them in Document::BeginEdit/EndEdit.

#include "doc/Document.hpp"
#include "doc/PaintSource.hpp"
#include "doc/Texture.hpp"

#include <memory>

#include <random>
#include <vector>

namespace pictur::doc {

// Brush tip shapes, in PSP's order.
enum class BrushShape { Square, Round, LeftSlash, RightSlash, Horizontal, Vertical };

struct BrushSettings {
    int size = 11;       // diameter in pixels, 1..200
    int hardness = 0;    // 0..100: 0 fades from the centre, 100 is a hard edge
    int opacity = 100;   // 1..100
    int step = 1;        // dab spacing, percent of the size
    int density = 100;   // percent of pixels touched by each dab
    BrushShape shape = BrushShape::Square;
    bool buildUp = true; // overlapping dabs add up; otherwise a stroke never exceeds the opacity
};

// One brush dab as coverage (0..1) per pixel, measured from PSP 7:
//  - the tip is a size x size box whose left/top edge is at floor(x) - size/2 (integer division),
//    so even sizes centre on a pixel corner and odd sizes on a pixel centre;
//  - round/square: coverage falls linearly from 1 to 0 at distance size/2 + 0.5 from the centre,
//    over floor(size/2) * (1 - hardness) pixels (circular or square distance); hardness 100 gives
//    an aliased tip covering the pixels within size/2;
//  - line shapes (slashes, horizontal, vertical) are 2k+1 pixels thick, k = floor(0.2275 size - 0.55),
//    with the same linear falloff across the line.
struct BrushTip {
    int width = 0, height = 0;
    int offsetX = 0, offsetY = 0; // top-left pixel relative to the dab position
    std::vector<float> coverage;
};
BrushTip MakeBrushTip(const BrushSettings& brush);

// Replace: the Color Replacer (pixels near a target colour become the paint colour).
enum class BrushMode { Paint, Erase, Replace };

// The Clone Brush's source: the image at an offset, read as it is being painted (so a stroke that runs
// into what it has just cloned repeats it, as in PSP 7). Pixels outside the source image are skipped.
class CloneSource final : public PaintSource {
public:
    CloneSource(Document& source, int offsetX, int offsetY, bool sampleMerged)
        : source_(source), offsetX_(offsetX), offsetY_(offsetY), merged_(sampleMerged) {}
    Rgba At(int x, int y) const override;

private:
    Document& source_;
    int offsetX_, offsetY_;
    bool merged_;
};

class Stroke {
public:
    // color is the paint colour; for Erase on a Background layer it is the background colour.
    Stroke(Document& doc, const BrushSettings& brush, BrushMode mode, Rgba color);
    // Paints a pattern or gradient instead of the colour.
    void SetSource(std::shared_ptr<const PaintSource> source) { source_ = std::move(source); }
    // Color Replacer: pixels whose channels are all within tolerance (0..200, as PSP) of target.
    void SetReplace(Rgba target, int tolerance)
    {
        replaceTarget_ = target;
        replaceLimit_ = tolerance * 255 / 200;
    }
    // Paints through a texture (Textures swatch).
    void SetTexture(std::shared_ptr<const TextureMask> texture) { texture_ = std::move(texture); }

    void MoveTo(float x, float y);
    void LineTo(float x, float y);
    void Dab(float x, float y);

    // Airbrush: the nozzle moved from (x0, y0) to (x1, y1) over 'seconds', spraying all the while (a still
    // nozzle keeps building up). Paint comes out at 'rate' (1..100; 30 covers the centre to about 95% in a
    // second) in a cone of the brush size: a Gaussian falloff at hardness 0, an even disc at 100. Density sets
    // how fine the spray is: 100 is a smooth mist, lower values put more of the paint into visible droplets,
    // larger as density falls, like a spray can. Coverage builds up as 1 - exp(-paint), approaching the colour
    // without a hard step, so a fast pass leaves a light mist and a slow one a solid line.
    void Spray(float x0, float y0, float x1, float y1, double seconds, int rate);

    IRect Changed() const { return changed_; }

private:
    void DabAt(float x, float y); // one dab, where it is
    void SprayAt(float x0, float y0, float x1, float y1, double seconds, int rate);
    void Apply(int x, int y, float k);
    // The pixel as it was before the stroke with paint at 'alpha' (0..1, opacity included) over it.
    void ApplyFromSnapshot(int x, int y, float alpha);

    Document& doc_;
    BrushSettings brush_;
    BrushMode mode_;
    Rgba color_;
    std::shared_ptr<const PaintSource> source_;
    std::shared_ptr<const TextureMask> texture_;
    Rgba replaceTarget_;
    int replaceLimit_ = 0;
    BrushTip tip_;
    IRect area_;
    IRect changed_;
    float lastX_ = 0, lastY_ = 0;
    float carry_ = 0; // distance travelled since the last dab
    std::vector<float> mask_; // per-pixel stroke coverage when not building up
    std::vector<float> spray_; // airbrush coverage so far, per pixel
    float dropletCarry_ = 0;   // fractional droplets left from the last spray step
    std::minstd_rand rng_{12345};
};

enum class MatchMode { None, Rgb, Hue, Brightness, Opacity };

// Fills the area of similar colour around (x, y). Returns the changed area.
// With a source (pattern, gradient), the filled pixels take its colours instead of color.
IRect FloodFill(Document& doc, int x, int y, Rgba color, MatchMode mode, int tolerance, int opacity, bool sampleMerged,
    const PaintSource* source = nullptr, const TextureMask* texture = nullptr);

// Clears the edit area: transparent, or the background colour on a Background layer.
IRect ClearArea(Document& doc, Rgba background);
// Flips (top to bottom) or mirrors (left to right) the edit area of the current layer.
IRect FlipArea(Document& doc, bool vertical);

} // namespace pictur::doc
