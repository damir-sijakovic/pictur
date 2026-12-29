// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// An image being edited: raster layers, the composite shown on screen, selection and undo.
// Pixels are 8-bit RGBA, straight (not premultiplied) alpha, rows top to bottom.

#include "doc/Blend.hpp"

#include <cstdint>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace pictur::doc {

// View > Mirror Edit and Wrap Around Edit: where paint dabs go besides where they are painted. Mirror: also mirrored
// across the line at half the width. Wrap: the image repeats, so a dab past an edge lands on the other side too.
struct PaintSymmetry {
    bool mirror = false;
    bool wrap = false;
};
PaintSymmetry& Symmetry();
// A copy of a dab: mirrored across the middle (x to width - x), then moved by (dx, dy).
struct DabCopy {
    bool mirror = false;
    float dx = 0, dy = 0;
    float X(float x, int width) const { return (mirror ? float(width) - x : x) + dx; }
    float Y(float y) const { return y + dy; }
};
// The copies a dab at (x, y) is painted as (the dab itself first), for the current symmetry.
std::vector<DabCopy> DabCopies(float x, float y, int width, int height);

struct IRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0; // half-open: [x0, x1) x [y0, y1)

    bool Empty() const { return x1 <= x0 || y1 <= y0; }
    bool operator==(const IRect&) const = default;
    int W() const { return x1 - x0; }
    int H() const { return y1 - y0; }
    IRect Union(const IRect& o) const;
    IRect Intersect(const IRect& o) const;
    bool Contains(int x, int y) const { return x >= x0 && y >= y0 && x < x1 && y < y1; }
};

struct Rgba {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    static Rgba FromRgb(unsigned rgb, uint8_t a = 255) { return {uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), a}; }
    unsigned Rgb() const { return unsigned(r) << 16 | unsigned(g) << 8 | b; }
    bool operator==(const Rgba&) const = default;
};

// Layer types: pixels you paint on, HTML (laid out by RmlUi, the body being the image), Vector (SVG), Shader (a GLSL
// fragment shader run over the image) or Skin (nine-slice pictures, see doc/Skin.hpp); all but Raster are drawn into px.
enum class LayerKind { Raster, Html, Vector, Shader, Skin };

// A Skin Layer's picture source (shared by the objects made from it).
struct SkinImage {
    int width = 0, height = 0;
    std::vector<Rgba> px;
};

// A Skin Layer's object: a picture drawn "nine-slice" into a box: its corners as they are, its edges repeated (or
// stretched) along the box's sides and its middle filling the inside, so the box can take any size while the border
// stays sharp (as the parts of XP visual styles and GNOME 2 themes).
struct SkinObject {
    std::shared_ptr<const SkinImage> source;
    int top = 0, right = 0, bottom = 0, left = 0; // the border's widths in the source (the guides)
    IRect box;                                    // where it is drawn (image pixels)
    int edges = 0;  // 0 tile, 1 stretch, 2 round (tiled, a whole number of times)
    int centre = 1; // 0 tile, 1 stretch, 2 hidden
    std::string name; // as the Layer palette lists it ("Object 3" when empty)
    bool visible = true;
};

struct Layer {
    std::string name;
    std::vector<Rgba> px;
    LayerKind kind = LayerKind::Raster;
    std::string markup;      // Html and Vector layers: the HTML or SVG
    std::string markupShown; // what px was last drawn from (markup and size); differs when it needs drawing again
    std::string selectedObject; // Vector layers: the object chosen in the Layer palette (its SvgObject path), or ""
    std::vector<SkinObject> skins; // Skin layers: the objects, bottom first
    int selectedSkin = -1;         // Skin layers: the object chosen (in the Layer palette or with the Skin Object tool)
    bool visible = true;
    float opacity = 1.f;
    bool background = false; // the opaque Background layer: erasing paints the background colour
    BlendMode blend = BlendMode::Normal;
    bool lockAlpha = false;  // Lock transparency: painting keeps each pixel's alpha
    int group = 0;           // layer group number (0 = none)
    bool floating = false;   // a floating selection (moved with the Mover, merged down by Defloat)
    // A floating selection keeps all of itself, also what lies outside the image: its pixels and selection mask
    // (floatW x floatH), its top-left corner at (floatX, floatY). px and the document's selection hold the part
    // inside the image. None (floatW 0) after the canvas changes size: then px is all there is.
    std::vector<Rgba> floatPx;
    std::vector<uint8_t> floatMask;
    int floatX = 0, floatY = 0, floatW = 0, floatH = 0;
    bool HasFloatContent() const { return floating && floatW > 0 && floatH > 0; }

    // Layer mask: a grey picture the size of the image (r = g = b; white shows the layer, black hides it, greys
    // let it partly through), empty when the layer has none. While it is painted (Document::SetEditMask) it and px
    // trade places, so every tool and effect paints it; Colors() and MaskPx() find each wherever it is.
    std::vector<Rgba> mask;
    bool maskEnabled = true;   // off: the layer shows as if it had no mask
    bool maskInverted = false; // black shows, white hides
    bool maskSwapped = false;  // px holds the mask and mask the colours (the mask is being painted)
    bool HasMask() const { return !mask.empty(); }
    const std::vector<Rgba>& Colors() const { return maskSwapped ? mask : px; }
    const std::vector<Rgba>& MaskPx() const { return maskSwapped ? px : mask; }
    // How much of pixel i the mask lets through, 0..255 (255 without a mask, or with it switched off).
    int MaskAt(size_t i) const
    {
        if (mask.empty() || !maskEnabled)
            return 255;
        const int v = MaskPx()[i].r;
        return maskInverted ? 255 - v : v;
    }
};

// Image type: 16 million colours, 256 greys, or a palette of up to 256 colours (see doc/Palette.hpp).
enum class ColorMode { Rgb, Greyscale, Palette };

// A guide line across the image (View > Guides), dragged out of a ruler.
struct Guide {
    bool horizontal = true; // a horizontal line at y = position; else vertical at x = position
    int position = 0;       // image pixels
    unsigned color = 0x00C0FF;
};

// A piece of the marching-ants outline: a horizontal (y0 == y1) or vertical (x0 == x1) segment on pixel edges.
struct OutlineRun {
    int x0, y0, x1, y1;
};

class Document {
public:
    Document(int width, int height, bool transparent, unsigned background);

    // Image files: PNG, JPEG, BMP, TGA, GIF (first frame), PSD (composite), PNM read; PNG, JPEG, BMP, TGA written.
    static std::unique_ptr<Document> Load(const std::string& path, std::string& error);
    bool Save(const std::string& path, std::string& error, int jpegQuality = 90);
    static bool CanSave(const std::string& path);

    int Width() const { return width_; }
    int Height() const { return height_; }
    IRect Bounds() const { return {0, 0, width_, height_}; }

    // Layers, bottom (index 0) to top.
    std::vector<Layer>& Layers() { return layers_; }
    int LayerCount() const { return int(layers_.size()); }
    Layer& Current() { return layers_[size_t(current_)]; }
    const Layer& Current() const { return layers_[size_t(current_)]; }
    int CurrentIndex() const { return current_; }
    void SetCurrent(int index);

    // Layer structure. Call PushStructureUndo() first to make the change undoable.
    int AddLayer(const std::string& name); // a transparent raster layer above the current one; becomes current
    void DeleteLayer(int index);
    int DuplicateLayer(int index);
    void MoveLayer(int from, int to);
    void MergeVisible();
    void MergeAll(unsigned background); // flatten into an opaque Background layer
    // Layers > Merge > Merge With: the current layer and 'other' as shapes, as Inkscape's path operations on their
    // pixels (each taken as it shows: its mask and opacity in its transparency; any kind of layer). Of the two, the
    // lower is the bottom shape and the upper the top one:
    //   Union         both, the upper over the lower
    //   Difference    the lower without where the upper is
    //   Intersection  only where both are (the upper over the lower there)
    //   Exclusion     where one is but not both
    //   Division      the lower cut by the upper's outline: two layers, inside and outside it
    // The result is a raster layer in the lower one's place (and name); the upper is gone. Returns false when it
    // cannot be (the same layer, or one out of range).
    enum class MergeOp { Union, Difference, Intersection, Exclusion, Division };
    bool MergeWith(int other, MergeOp op);
    std::string NextLayerName();        // "Layer2", "Layer3", ...
    // Call after changing a layer's visibility, opacity or blend mode.
    void LayersChanged() { Invalidate(Bounds()); }

    // Layer masks. AddMask gives the current layer one, all black (hiding it) or white, and paints it. Painting goes
    // to the current layer's mask while EditingMask(); changing layer, or the layers, paints the layer again.
    // Call PushStructureUndo() before AddMask and DeleteMask.
    void AddMask(uint8_t value);
    void AddMask(std::vector<uint8_t> values); // from grey values, one per pixel
    void DeleteMask();
    // Merge Mask: the mask (as it shows: off or inverted too) taken into the current raster layer's transparency,
    // then removed. A Background layer that gains transparency becomes an ordinary layer.
    void MergeMask();
    bool EditingMask() const { return Current().maskSwapped; }
    void SetEditMask(bool on);

    // Composite of the visible layers; recomputed lazily for the dirty area.
    const std::vector<Rgba>& Composite();
    Rgba CompositeAt(int x, int y);
    void Invalidate(const IRect& r);
    // Area changed since the last call (for texture uploads); clears it.
    IRect TakeDisplayDirty();

    // Selection: a mask of 0..255 per pixel. No selection means tools affect the whole layer.
    bool HasSelection() const { return !selBounds_.Empty(); }
    IRect SelectionBounds() const { return selBounds_; }
    const std::vector<uint8_t>& SelectionMask() const { return mask_; } // empty when there is no selection
    uint8_t SelectionAt(int x, int y) const
    {
        return selBounds_.Empty() ? 255 : (selBounds_.Contains(x, y) ? mask_[size_t(y) * width_ + x] : 0);
    }
    void SetSelection(std::vector<uint8_t> mask); // takes a full-size mask; all zero clears the selection
    void SelectAll();
    void SelectNone();
    // Marching ants, cached. step > 1 samples the mask every 'step' pixels (for zoomed-out views),
    // so the outline never has more detail than the screen can show.
    const std::vector<OutlineRun>& SelectionOutline(int step = 1);
    IRect EditArea() const { return HasSelection() ? selBounds_ : Bounds(); }
    bool marqueeHidden = false;

    // Floating selections and other selection-to-layer operations (push undo first).
    int FloatingIndex() const; // -1 when there is no floating selection
    bool Float();              // cut the selection from the current layer into a floating layer
    void Defloat();            // merge the floating layer into the layer below
    bool PromoteSelection();   // copy the selection into a new layer
    // A floating layer's whole content (see Layer::floatPx), w x h with its top-left corner at (x, y); the part
    // inside the image becomes the layer's pixels and the selection.
    void SetFloatingContent(int index, std::vector<Rgba> px, std::vector<uint8_t> mask, int w, int h, int x, int y);
    // The same from what the layer and the selection hold now (the selection's bounds).
    void CaptureFloating(int index);
    // Moves it so its top-left corner is at (x, y). What was done to its part inside the image since it was
    // placed (painted, the selection changed) goes with it.
    void PlaceFloating(int index, int x, int y);
    // The same in two steps, for a drag drawn as a preview: LiftFloating takes its part inside the image back into
    // its own pixels (the image shows it no more); PutDownFloating then places it with its top-left corner at (x, y).
    void LiftFloating(int index);
    void PutDownFloating(int index, int x, int y);
    // The marching ants around all of it, relative to its top-left corner (empty without one).
    const std::vector<OutlineRun>& FloatingOutline();
    // Replaces a layer's pixels with 'from' moved by (dx, dy); uncovered pixels become transparent.
    void ShiftLayer(int index, const std::vector<Rgba>& from, int dx, int dy);
    void ShiftSelection(const std::vector<uint8_t>& from, int dx, int dy);
    // The same while dragging, touching only what changes: 'from' has its pixels (or mask) inside 'content', and
    // was last placed at (prevDx, prevDy). The selection outline is moved, not traced again (FinishMove traces it).
    void MoveLayerContent(int index, const std::vector<Rgba>& from, const IRect& content, int dx, int dy, int prevDx, int prevDy);
    void MoveSelectionContent(const std::vector<uint8_t>& from, const IRect& content, int dx, int dy, int prevDx, int prevDy);
    void FinishMove() { outlineDirty_ = true; }
    // Canvas size changes (undo with PushCanvasUndo).
    void Crop(const IRect& r);
    // New canvas size with new pixels for every layer (bottom to top); clears the selection.
    void SetCanvas(int width, int height, std::vector<std::vector<Rgba>> layerPixels);
    // The same with each layer's mask changed alike (an empty one for a layer without a mask).
    void SetCanvas(int width, int height, std::vector<std::vector<Rgba>> layerPixels, std::vector<std::vector<Rgba>> layerMasks);
    int Generation() const { return generation_; } // changes when the canvas size changes
    unsigned Changes() const { return changes_; }   // changes with every change of pixels or of the selection

    // Undo. BeginEdit() snapshots the current layer; EndEdit() stores the changed area.
    void BeginEdit();
    const std::vector<Rgba>& EditSnapshot() const { return snapshot_; }
    void EndEdit(const std::string& name, const IRect& changed);
    bool CanUndo() const { return undoPos_ > 0; }
    bool CanRedo() const { return undoPos_ < undo_.size(); }
    std::string UndoName() const { return CanUndo() ? undo_[undoPos_ - 1].name : std::string(); }
    std::string RedoName() const { return CanRedo() ? undo_[undoPos_].name : std::string(); }
    void Undo();
    void Redo();
    // Snapshots the whole layer stack (structure changes) or just the layer properties (name,
    // visibility, opacity, blend mode, lock, group), so the next change can be undone.
    void PushStructureUndo(const std::string& name);
    void PushPropertiesUndo(const std::string& name);
    void PushSelectionUndo(const std::string& name);
    void PushCanvasUndo(const std::string& name); // layers, size and selection

    // Image type. Greyscale and Palette images keep their colours in 'palette' and every edit is snapped to it.
    ColorMode colorMode = ColorMode::Rgb;
    std::vector<Rgba> palette;
    bool Paletted() const { return colorMode != ColorMode::Rgb; }
    // The current layer's pixels in r to the nearest palette colours (nothing for RGB images); all layers when
    // allLayers.
    void SnapToPalette(const IRect& r, bool allLayers = false);

    std::string path;   // file it was loaded from or saved to; empty for new images
    std::vector<Guide> guides;
    // Creator information (Image > Image Information). Loaded files start with the file's time.
    struct CreatorInfo {
        std::string title, artist, copyright, description;
    } creator;
    std::time_t created = std::time(nullptr), lastModified = created; // lastModified moves with every undoable change
    size_t UndoBytes() const; // memory held by the undo steps
    bool modified = false;

private:
    struct LayerProps {
        std::string name;
        bool visible;
        float opacity;
        BlendMode blend;
        bool lockAlpha;
        int group;
    };
    struct UndoStep {
        enum class Kind { Pixels, Structure, Properties, Selection, Canvas } kind = Kind::Pixels;
        std::string name;
        int layer = 0;
        IRect rect;
        bool maskPixels = false;       // Pixels: the step changed the layer's mask, not its colours
        std::vector<Rgba> pixels;      // Pixels: the other state of rect; applying the step swaps it in
        std::vector<Layer> layers;     // Structure: the other layer stack
        int current = 0;
        std::vector<LayerProps> props; // Properties: the other layer properties
        std::vector<uint8_t> mask;     // Selection, Canvas: the other selection mask
        IRect maskBounds;
        int width = 0, height = 0;     // Canvas: the other canvas size
        ColorMode colorMode = ColorMode::Rgb; // Canvas: the other image type and palette
        std::vector<Rgba> palette;
    };
    void Swap(UndoStep& step);
    void GreyMask(const IRect& r); // the painted mask (in px) back to greys
    void PushUndo(UndoStep step);

    int width_, height_;
    std::vector<Layer> layers_;
    int current_ = 0;
    int layerCounter_ = 0;
    std::vector<Rgba> composite_;
    IRect compositeDirty_;
    IRect displayDirty_;
    std::vector<Rgba> snapshot_;
    std::vector<uint8_t> mask_;
    IRect selBounds_;
    std::vector<OutlineRun> outline_;
    bool outlineDirty_ = true;
    std::vector<OutlineRun> floatOutline_; // FloatingOutline, traced when the floating mask is set
    bool floatOutlineDirty_ = true;
    int outlineStep_ = 1;
    int generation_ = 0;
    unsigned changes_ = 0;
    std::vector<UndoStep> undo_;
    size_t undoPos_ = 0;
};

} // namespace pictur::doc
