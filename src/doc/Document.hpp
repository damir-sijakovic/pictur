#pragma once
// An image being edited: raster layers, the composite shown on screen, selection and undo.
// Pixels are 8-bit RGBA, straight (not premultiplied) alpha, rows top to bottom.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pictur::doc {

struct IRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0; // half-open: [x0, x1) x [y0, y1)

    bool Empty() const { return x1 <= x0 || y1 <= y0; }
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
};

struct Layer {
    std::string name;
    std::vector<Rgba> px;
    bool visible = true;
    float opacity = 1.f;
    bool background = false; // the opaque Background layer: erasing paints the background colour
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

    std::vector<Layer>& Layers() { return layers_; }
    Layer& Current() { return layers_[size_t(current_)]; }
    int CurrentIndex() const { return current_; }

    // Composite of the visible layers; recomputed lazily for the dirty area.
    const std::vector<Rgba>& Composite();
    Rgba CompositeAt(int x, int y);
    void Invalidate(const IRect& r);
    // Area changed since the last call (for texture uploads); clears it.
    IRect TakeDisplayDirty();

    // Selection: empty means "no selection" (tools then affect the whole layer).
    IRect selection;
    IRect EditArea() const { return selection.Empty() ? Bounds() : selection; }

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

    std::string path;   // file it was loaded from or saved to; empty for new images
    bool modified = false;

private:
    struct UndoStep {
        std::string name;
        int layer;
        IRect rect;
        std::vector<Rgba> pixels; // the other state of rect; applying the step swaps it in
    };
    void Swap(UndoStep& step);

    int width_, height_;
    std::vector<Layer> layers_;
    int current_ = 0;
    std::vector<Rgba> composite_;
    IRect compositeDirty_;
    IRect displayDirty_;
    std::vector<Rgba> snapshot_;
    std::vector<UndoStep> undo_;
    size_t undoPos_ = 0;
};

} // namespace pictur::doc
