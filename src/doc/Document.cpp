// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Document.hpp"

#include "app/Platform.hpp"
#include "doc/Filter.hpp"
#include "doc/ImageFile.hpp"
#include "doc/JxlFile.hpp"
#include "doc/Palette.hpp"
#include "doc/PicturFile.hpp"
#include "doc/Selection.hpp"
#include "app/Config.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>
#include <cctype>
#include <cstring>
#include <filesystem>

namespace pictur::doc {

PaintSymmetry& Symmetry()
{
    static PaintSymmetry symmetry;
    return symmetry;
}

std::vector<DabCopy> DabCopies(float x, float y, int width, int height)
{
    std::vector<DabCopy> copies{DabCopy{}};
    if (Symmetry().mirror)
        copies.push_back({true, 0, 0});
    if (!Symmetry().wrap || width <= 0 || height <= 0)
        return copies;
    // Each brought into the image, and repeated one image over in every direction (most of those land outside,
    // costing nothing; those over an edge paint its other side).
    std::vector<DabCopy> wrapped;
    for (const DabCopy& c : copies) {
        const float cx = c.X(x, width), cy = c.Y(y);
        const float inX = -std::floor(cx / float(width)) * float(width), inY = -std::floor(cy / float(height)) * float(height);
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
                wrapped.push_back({c.mirror, c.dx + inX + float(i * width), c.dy + inY + float(j * height)});
    }
    // The dab in the image first.
    std::stable_partition(wrapped.begin(), wrapped.end(), [](const DabCopy& c) { return !c.mirror; });
    return wrapped;
}

namespace {


std::string LowerExtension(const std::string& path)
{
    std::string ext = std::filesystem::path(path).extension().string();
    if (!ext.empty())
        ext.erase(0, 1);
    for (char& c : ext)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

} // namespace

IRect IRect::Union(const IRect& o) const
{
    if (Empty())
        return o;
    if (o.Empty())
        return *this;
    return {std::min(x0, o.x0), std::min(y0, o.y0), std::max(x1, o.x1), std::max(y1, o.y1)};
}

IRect IRect::Intersect(const IRect& o) const
{
    IRect r{std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)};
    return r.Empty() ? IRect{} : r;
}

Document::Document(int width, int height, bool transparent, unsigned background) : width_(width), height_(height)
{
    Layer layer;
    layer.name = transparent ? "Layer1" : "Background";
    layer.background = !transparent;
    layer.px.assign(size_t(width) * height, transparent ? Rgba{255, 255, 255, 0} : Rgba::FromRgb(background));
    layers_.push_back(std::move(layer));
    composite_.resize(size_t(width) * height);
    Invalidate(Bounds());
}

std::unique_ptr<Document> Document::Load(const std::string& path, std::string& error)
{
    // Amiga IFF images and .info icons (an icon's selected image as a second, hidden layer).
    if (IsAmigaFile(path)) {
        PatternImage normal, selected;
        std::string kind;
        if (!LoadAmigaFile(path, normal, &selected, &kind, &error))
            return nullptr;
        const int w = std::max(normal.width, selected.width), h = std::max(normal.height, selected.height);
        const bool alpha = std::any_of(normal.px.begin(), normal.px.end(), [](const Rgba& p) { return p.a < 255; }) || !selected.Empty() ||
            normal.width != w || normal.height != h;
        auto doc = std::make_unique<Document>(w, h, alpha, 0xFFFFFF);
        auto place = [&](const PatternImage& from, Layer& layer) {
            layer.px.assign(size_t(w) * h, Rgba{255, 255, 255, 0});
            for (int y = 0; y < from.height; ++y)
                std::copy_n(&from.px[size_t(y) * from.width], from.width, &layer.px[size_t(y) * w]);
        };
        place(normal, doc->layers_[0]);
        if (!selected.Empty()) {
            doc->layers_[0].name = "Normal";
            Layer sel;
            sel.name = "Selected";
            sel.visible = false;
            place(selected, sel);
            doc->layers_.push_back(std::move(sel));
        }
        doc->path = path;
        doc->Invalidate(doc->Bounds());
        return doc;
    }
    if (LowerExtension(path) == "pictur")
        return LoadPicturFile(path, error);
    if (LowerExtension(path) == "jxl") {
        PatternImage image;
        if (!LoadJxlFile(path, image, error))
            return nullptr;
        const bool alpha = std::any_of(image.px.begin(), image.px.end(), [](const Rgba& p) { return p.a < 255; });
        auto doc = std::make_unique<Document>(image.width, image.height, alpha, 0xFFFFFF);
        doc->layers_[0].px = std::move(image.px);
        doc->path = path;
        doc->Invalidate(doc->Bounds());
        return doc;
    }
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!data) {
        // What stb_image does not read: WebP, run-length BMP.
        PatternImage image;
        if (!LoadImageFile(path, image) || image.Empty()) {
            error = stbi_failure_reason() ? stbi_failure_reason() : "unknown error";
            return nullptr;
        }
        const bool alpha = std::any_of(image.px.begin(), image.px.end(), [](const Rgba& p) { return p.a < 255; });
        auto doc = std::make_unique<Document>(image.width, image.height, alpha, 0xFFFFFF);
        doc->layers_[0].px = std::move(image.px);
        doc->path = path;
        doc->Invalidate(doc->Bounds());
        return doc;
    }
    // Images without alpha open as a Background layer, like PSP.
    const bool hasAlpha = n == 2 || n == 4;
    auto doc = std::make_unique<Document>(w, h, hasAlpha, 0xFFFFFF);
    std::memcpy(doc->layers_[0].px.data(), data, size_t(w) * h * 4);
    stbi_image_free(data);
    doc->path = path;
    std::error_code ec;
    if (const auto t = std::filesystem::last_write_time(path, ec); !ec)
        doc->created = doc->lastModified =
            platform::FileTimeToTimeT(t);
    doc->Invalidate(doc->Bounds());
    return doc;
}

bool Document::CanSave(const std::string& path)
{
    const std::string ext = LowerExtension(path);
    return ext == "pictur" || ext == "jxl" || ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "tga";
}

bool Document::Save(const std::string& file, std::string& error, int jpegQuality)
{
    const std::string ext = LowerExtension(file);
    if (ext == "pictur") {
        if (!SavePicturFile(*this, file, error, std::clamp(Conf().Int("files.jxl_effort", 3), 1, 9)))
            return false;
        path = file;
        modified = false;
        return true;
    }
    const std::vector<Rgba>& img = Composite();
    if (ext == "jxl") {
        if (!SaveJxlFile(file, img, width_, height_, std::clamp(Conf().Int("files.jxl_quality", 100), 1, 100),
                std::clamp(Conf().Int("files.jxl_effort", 3), 1, 9), error))
            return false;
        path = file;
        modified = false;
        return true;
    }
    const void* data = img.data();
    int ok = 0;
    if (ext == "png")
        ok = stbi_write_png(file.c_str(), width_, height_, 4, data, width_ * 4);
    else if (ext == "bmp")
        ok = stbi_write_bmp(file.c_str(), width_, height_, 4, data);
    else if (ext == "tga")
        ok = stbi_write_tga(file.c_str(), width_, height_, 4, data);
    else if (ext == "jpg" || ext == "jpeg") {
        // JPEG has no alpha: flatten onto white.
        std::vector<uint8_t> rgb(size_t(width_) * height_ * 3);
        for (size_t i = 0; i < img.size(); ++i) {
            const Rgba p = img[i];
            rgb[i * 3 + 0] = uint8_t((p.r * p.a + 255 * (255 - p.a)) / 255);
            rgb[i * 3 + 1] = uint8_t((p.g * p.a + 255 * (255 - p.a)) / 255);
            rgb[i * 3 + 2] = uint8_t((p.b * p.a + 255 * (255 - p.a)) / 255);
        }
        ok = stbi_write_jpg(file.c_str(), width_, height_, 3, rgb.data(), jpegQuality);
    } else {
        error = "Unsupported file type: ." + ext;
        return false;
    }
    if (!ok) {
        error = "Could not write " + file;
        return false;
    }
    path = file;
    modified = false;
    return true;
}

void Document::Invalidate(const IRect& r)
{
    const IRect c = r.Intersect(Bounds());
    ++changes_;
    compositeDirty_ = compositeDirty_.Union(c);
    displayDirty_ = displayDirty_.Union(c);
}

IRect Document::TakeDisplayDirty()
{
    Composite();
    IRect r = displayDirty_;
    displayDirty_ = {};
    return r;
}

const std::vector<Rgba>& Document::Composite()
{
    if (compositeDirty_.Empty())
        return composite_;
    const IRect r = compositeDirty_;
    compositeDirty_ = {};
    // Fast path: a single visible layer at full opacity is its own composite.
    const Layer* only = nullptr;
    int visible = 0;
    for (const Layer& l : layers_)
        if (l.visible)
            ++visible, only = &l;
    if (visible == 1 && only->opacity >= 1.f && only->blend != BlendMode::Dissolve && !only->HasMask()) {
        for (int y = r.y0; y < r.y1; ++y)
            std::copy_n(&only->Colors()[size_t(y) * width_ + r.x0], r.W(), &composite_[size_t(y) * width_ + r.x0]);
        return composite_;
    }
    // Rows in bands across the cores (each pixel depends only on the layers' pixels there).
    ParallelRows(r.H(), [&](int b0, int b1) {
    for (int y = r.y0 + b0; y < r.y0 + b1; ++y) {
        for (int x = r.x0; x < r.x1; ++x) {
            const size_t i = size_t(y) * width_ + x;
            std::array<float, 3> c{0, 0, 0}; // straight colour 0..1
            float ca = 0;                     // coverage
            for (size_t li = 0; li < layers_.size(); ++li) {
                const Layer& l = layers_[li];
                if (!l.visible)
                    continue;
                const Rgba s = l.Colors()[i];
                float sa = s.a / 255.f * l.opacity * (float(l.MaskAt(i)) / 255.f);
                if (l.blend == BlendMode::Dissolve) {
                    // Each pixel is either fully shown or hidden, with probability = its opacity.
                    uint32_t h = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(li) * 83492791u;
                    h ^= h >> 13;
                    h *= 0x5bd1e995u;
                    h ^= h >> 15;
                    sa = (h & 0xFFFF) / 65535.f < sa ? 1.f : 0.f;
                }
                if (sa <= 0)
                    continue;
                const std::array<float, 3> cs{s.r / 255.f, s.g / 255.f, s.b / 255.f};
                // Blend with the backdrop where there is one (W3C compositing model), then source-over.
                std::array<float, 3> mixed = cs;
                if (ca > 0 && l.blend != BlendMode::Normal && l.blend != BlendMode::Dissolve) {
                    const std::array<float, 3> bl = BlendColor(l.blend, c, cs);
                    for (int k = 0; k < 3; ++k)
                        mixed[k] = (1 - ca) * cs[k] + ca * bl[k];
                }
                const float oa = sa + ca * (1 - sa);
                for (int k = 0; k < 3; ++k)
                    c[k] = (mixed[k] * sa + c[k] * ca * (1 - sa)) / oa;
                ca = oa;
            }
            auto q = [](float v) { return uint8_t(std::clamp(v, 0.f, 1.f) * 255.f + .5f); };
            composite_[i] = {q(c[0]), q(c[1]), q(c[2]), q(ca)};
        }
    }
    }, (long long)r.W() * r.H());
    return composite_;
}

Rgba Document::CompositeAt(int x, int y)
{
    if (!Bounds().Contains(x, y))
        return {0, 0, 0, 0};
    return Composite()[size_t(y) * width_ + x];
}

void Document::BeginEdit()
{
    snapshot_ = Current().px;
}

void Document::EndEdit(const std::string& name, const IRect& changed)
{
    const IRect r = changed.Intersect(Bounds());
    if (r.Empty() || snapshot_.empty()) {
        snapshot_.clear();
        return;
    }
    // Greyscale and Palette images keep to their colours; a mask to greys.
    SnapToPalette(r);
    if (EditingMask())
        GreyMask(r);
    UndoStep step;
    step.name = name;
    step.layer = current_;
    step.rect = r;
    step.maskPixels = EditingMask();
    step.pixels.resize(size_t(r.W()) * r.H());
    for (int y = r.y0; y < r.y1; ++y)
        std::copy_n(&snapshot_[size_t(y) * width_ + r.x0], r.W(), &step.pixels[size_t(y - r.y0) * r.W()]);
    snapshot_.clear();
    snapshot_.shrink_to_fit();

    PushUndo(std::move(step));
}

void Document::PushUndo(UndoStep step)
{
    undo_.resize(undoPos_); // drop the redo branch
    undo_.push_back(std::move(step));
    if (undo_.size() > size_t(std::max(1, Conf().Int("canvas.undo_levels", 64))))
        undo_.erase(undo_.begin());
    undoPos_ = undo_.size();
    modified = true;
    lastModified = std::time(nullptr);
}

size_t Document::UndoBytes() const
{
    size_t bytes = 0;
    for (const UndoStep& u : undo_) {
        bytes += u.pixels.size() * sizeof(Rgba) + u.mask.size() + u.props.size() * sizeof(LayerProps);
        for (const Layer& l : u.layers)
            bytes += l.px.size() * sizeof(Rgba);
    }
    return bytes;
}

void Document::Swap(UndoStep& step)
{
    floatOutlineDirty_ = true; // a floating selection may come or go
    ++changes_;
    switch (step.kind) {
    case UndoStep::Kind::Pixels: {
        Layer& layer = layers_[size_t(step.layer)];
        const IRect r = step.rect;
        // The colours or the mask, wherever that is now (the two trade places while the mask is painted).
        std::vector<Rgba>& target = layer.maskSwapped == step.maskPixels ? layer.px : layer.mask;
        if (target.size() != size_t(width_) * height_)
            break;
        for (int y = r.y0; y < r.y1; ++y)
            std::swap_ranges(&target[size_t(y) * width_ + r.x0], &target[size_t(y) * width_ + r.x1], &step.pixels[size_t(y - r.y0) * r.W()]);
        Invalidate(r);
        break;
    }
    case UndoStep::Kind::Structure:
        std::swap(layers_, step.layers);
        std::swap(current_, step.current);
        Invalidate(Bounds());
        break;
    case UndoStep::Kind::Selection:
        std::swap(mask_, step.mask);
        std::swap(selBounds_, step.maskBounds);
        outlineDirty_ = true;
        break;
    case UndoStep::Kind::Canvas:
        std::swap(layers_, step.layers);
        std::swap(current_, step.current);
        std::swap(mask_, step.mask);
        std::swap(selBounds_, step.maskBounds);
        std::swap(width_, step.width);
        std::swap(height_, step.height);
        std::swap(colorMode, step.colorMode);
        std::swap(palette, step.palette);
        composite_.assign(size_t(width_) * height_, Rgba{});
        compositeDirty_ = {};
        outlineDirty_ = true;
        ++generation_;
        Invalidate(Bounds());
        break;
    case UndoStep::Kind::Properties:
        for (size_t i = 0; i < layers_.size() && i < step.props.size(); ++i) {
            Layer& l = layers_[i];
            LayerProps& p = step.props[i];
            std::swap(l.name, p.name);
            std::swap(l.visible, p.visible);
            std::swap(l.opacity, p.opacity);
            std::swap(l.blend, p.blend);
            std::swap(l.lockAlpha, p.lockAlpha);
            std::swap(l.group, p.group);
        }
        Invalidate(Bounds());
        break;
    }
    modified = true;
}

void Document::PushStructureUndo(const std::string& name)
{
    UndoStep step;
    step.kind = UndoStep::Kind::Structure;
    step.name = name;
    step.layers = layers_;
    step.current = current_;
    PushUndo(std::move(step));
}

void Document::PushSelectionUndo(const std::string& name)
{
    UndoStep step;
    step.kind = UndoStep::Kind::Selection;
    step.name = name;
    step.mask = mask_;
    step.maskBounds = selBounds_;
    PushUndo(std::move(step));
}

void Document::PushCanvasUndo(const std::string& name)
{
    UndoStep step;
    step.kind = UndoStep::Kind::Canvas;
    step.name = name;
    step.layers = layers_;
    step.current = current_;
    step.mask = mask_;
    step.maskBounds = selBounds_;
    step.width = width_;
    step.height = height_;
    step.colorMode = colorMode;
    step.palette = palette;
    PushUndo(std::move(step));
}

void Document::SnapToPalette(const IRect& rect, bool allLayers)
{
    if (!Paletted())
        return;
    const IRect r = rect.Intersect(Bounds());
    for (size_t li = 0; li < layers_.size(); ++li) {
        if (!allLayers && int(li) != current_)
            continue;
        std::vector<Rgba>& px = layers_[li].px;
        for (int y = r.y0; y < r.y1; ++y)
            for (int x = r.x0; x < r.x1; ++x) {
                Rgba& p = px[size_t(y) * width_ + x];
                p = SnapColor(colorMode, palette, p);
            }
    }
    Invalidate(r);
}

// ---- selection ---------------------------------------------------------------

void Document::SetSelection(std::vector<uint8_t> mask)
{
    ++changes_;
    selBounds_ = mask.size() == size_t(width_) * height_ ? MaskBounds(mask, width_, height_) : IRect{};
    mask_ = selBounds_.Empty() ? std::vector<uint8_t>{} : std::move(mask);
    outlineDirty_ = true;
}

void Document::SelectAll()
{
    SetSelection(std::vector<uint8_t>(size_t(width_) * height_, 255));
}

void Document::SelectNone()
{
    SetSelection({});
}

const std::vector<OutlineRun>& Document::SelectionOutline(int step)
{
    step = std::max(1, step);
    if (outlineDirty_ || step != outlineStep_) {
        if (step == 1) {
            outline_ = MaskOutline(mask_, width_, height_, selBounds_);
        } else {
            // Point-sample the mask on a coarse grid, outline that, and scale back up.
            const int cw = (width_ + step - 1) / step, ch = (height_ + step - 1) / step;
            std::vector<uint8_t> coarse(size_t(cw) * ch, 0);
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x) {
                    const int sx = std::min(width_ - 1, x * step + step / 2), sy = std::min(height_ - 1, y * step + step / 2);
                    coarse[size_t(y) * cw + x] = mask_[size_t(sy) * width_ + sx];
                }
            const IRect cb{selBounds_.x0 / step, selBounds_.y0 / step, (selBounds_.x1 + step - 1) / step, (selBounds_.y1 + step - 1) / step};
            outline_ = MaskOutline(coarse, cw, ch, cb);
            for (OutlineRun& r : outline_) {
                r.x0 = std::min(r.x0 * step, width_);
                r.x1 = std::min(r.x1 * step, width_);
                r.y0 = std::min(r.y0 * step, height_);
                r.y1 = std::min(r.y1 * step, height_);
            }
        }
        outlineDirty_ = false;
        outlineStep_ = step;
    }
    return outline_;
}

int Document::FloatingIndex() const
{
    for (int i = 0; i < LayerCount(); ++i)
        if (layers_[size_t(i)].floating)
            return i;
    return -1;
}

bool Document::Float()
{
    SetEditMask(false);
    if (!HasSelection() || FloatingIndex() >= 0)
        return false;
    Layer& src = Current();
    Layer f;
    f.name = "Floating Selection";
    f.floating = true;
    f.px.assign(size_t(width_) * height_, Rgba{255, 255, 255, 0});
    for (int y = selBounds_.y0; y < selBounds_.y1; ++y)
        for (int x = selBounds_.x0; x < selBounds_.x1; ++x) {
            const size_t i = size_t(y) * width_ + x;
            const unsigned m = mask_[i];
            if (!m)
                continue;
            Rgba p = src.px[i];
            f.px[i] = {p.r, p.g, p.b, uint8_t(p.a * m / 255)};
            // What is cut out leaves transparency (or the background colour on the Background layer: white).
            if (src.background)
                src.px[i] = {uint8_t((p.r * (255 - m) + 255 * m) / 255), uint8_t((p.g * (255 - m) + 255 * m) / 255),
                    uint8_t((p.b * (255 - m) + 255 * m) / 255), 255};
            else
                src.px[i].a = uint8_t(p.a * (255 - m) / 255);
        }
    layers_.insert(layers_.begin() + current_ + 1, std::move(f));
    ++current_;
    CaptureFloating(current_);
    Invalidate(selBounds_);
    modified = true;
    return true;
}

void Document::Defloat()
{
    SetEditMask(false);
    const int fi = FloatingIndex();
    if (fi < 0)
        return;
    if (fi > 0) {
        Layer& dst = layers_[size_t(fi) - 1];
        const Layer& f = layers_[size_t(fi)];
        for (size_t i = 0; i < f.px.size(); ++i) {
            const Rgba s = f.px[i];
            if (!s.a)
                continue;
            const Rgba d = dst.px[i];
            const float sa = s.a / 255.f, da = d.a / 255.f;
            const float oa = sa + da * (1 - sa);
            auto ch = [&](uint8_t a, uint8_t b) { return uint8_t(std::lround((a * sa + b * da * (1 - sa)) / oa)); };
            dst.px[i] = {ch(s.r, d.r), ch(s.g, d.g), ch(s.b, d.b), dst.background ? uint8_t(255) : uint8_t(std::lround(oa * 255))};
        }
    }
    layers_.erase(layers_.begin() + fi);
    current_ = std::max(0, fi - 1);
    Invalidate(Bounds());
    modified = true;
}

void Document::SetFloatingContent(int index, std::vector<Rgba> px, std::vector<uint8_t> mask, int w, int h, int x, int y)
{
    Layer& l = layers_[size_t(index)];
    // Nothing of it on the image yet; PlaceFloating puts the part inside there.
    l.px.assign(size_t(width_) * height_, Rgba{255, 255, 255, 0});
    mask_.assign(size_t(width_) * height_, 0);
    l.floatPx = std::move(px);
    l.floatMask = std::move(mask);
    l.floatW = w;
    l.floatH = h;
    l.floatX = x;
    l.floatY = y;
    floatOutlineDirty_ = true;
    // Placed where it is: nothing to keep from the (empty) image part.
    const IRect at = IRect{x, y, x + w, y + h}.Intersect(Bounds());
    for (int yy = at.y0; yy < at.y1; ++yy) {
        std::copy_n(&l.floatPx[size_t(yy - y) * w + (at.x0 - x)], at.W(), &l.px[size_t(yy) * width_ + at.x0]);
        std::copy_n(&l.floatMask[size_t(yy - y) * w + (at.x0 - x)], at.W(), &mask_[size_t(yy) * width_ + at.x0]);
    }
    selBounds_ = MaskBounds(mask_, width_, height_);
    if (selBounds_.Empty())
        mask_.clear();
    ++changes_;
    outlineDirty_ = true;
    Invalidate(Bounds());
    modified = true;
}

void Document::CaptureFloating(int index)
{
    const Layer& l = layers_[size_t(index)];
    const IRect r = selBounds_;
    if (r.Empty()) {
        layers_[size_t(index)].floatW = 0;
        return;
    }
    std::vector<Rgba> px(size_t(r.W()) * r.H());
    std::vector<uint8_t> mask(px.size());
    for (int y = r.y0; y < r.y1; ++y) {
        std::copy_n(&l.px[size_t(y) * width_ + r.x0], r.W(), &px[size_t(y - r.y0) * r.W()]);
        std::copy_n(&mask_[size_t(y) * width_ + r.x0], r.W(), &mask[size_t(y - r.y0) * r.W()]);
    }
    SetFloatingContent(index, std::move(px), std::move(mask), r.W(), r.H(), r.x0, r.y0);
}

void Document::PlaceFloating(int index, int x, int y)
{
    const Layer& l = layers_[size_t(index)];
    if (!l.HasFloatContent() || (x == l.floatX && y == l.floatY))
        return;
    LiftFloating(index);
    PutDownFloating(index, x, y);
}

void Document::LiftFloating(int index)
{
    Layer& l = layers_[size_t(index)];
    if (!l.HasFloatContent())
        return;
    const int w = l.floatW;
    const IRect before = IRect{l.floatX, l.floatY, l.floatX + w, l.floatY + l.floatH}.Intersect(Bounds());
    if (mask_.size() != size_t(width_) * height_)
        mask_.assign(size_t(width_) * height_, 0);
    // The part on the image as it is now goes back into the whole, then leaves the image.
    for (int yy = before.y0; yy < before.y1; ++yy) {
        const size_t from = size_t(yy - l.floatY) * w + (before.x0 - l.floatX), at = size_t(yy) * width_ + before.x0;
        std::copy_n(&l.px[at], before.W(), &l.floatPx[from]);
        if (!std::equal(&mask_[at], &mask_[at] + before.W(), &l.floatMask[from])) {
            std::copy_n(&mask_[at], before.W(), &l.floatMask[from]);
            floatOutlineDirty_ = true;
        }
        std::fill_n(&l.px[at], before.W(), Rgba{255, 255, 255, 0});
        std::fill_n(&mask_[at], before.W(), uint8_t(0));
    }
    Invalidate(before);
}

void Document::PutDownFloating(int index, int x, int y)
{
    Layer& l = layers_[size_t(index)];
    if (!l.HasFloatContent())
        return;
    const int w = l.floatW;
    if (mask_.size() != size_t(width_) * height_)
        mask_.assign(size_t(width_) * height_, 0);
    const IRect after = IRect{x, y, x + w, y + l.floatH}.Intersect(Bounds());
    l.floatX = x;
    l.floatY = y;
    // Its part inside the image at the new place, and the selection's bounds there (each row's first and last
    // selected pixel).
    int bx0 = width_, by0 = height_, bx1 = 0, by1 = 0;
    for (int yy = after.y0; yy < after.y1; ++yy) {
        const size_t from = size_t(yy - y) * w + (after.x0 - x), at = size_t(yy) * width_ + after.x0;
        std::copy_n(&l.floatPx[from], after.W(), &l.px[at]);
        std::copy_n(&l.floatMask[from], after.W(), &mask_[at]);
        const uint8_t* row = &mask_[at];
        int first = -1, last = -1;
        for (int xx = 0; xx < after.W(); ++xx)
            if (row[xx]) {
                first = xx;
                break;
            }
        if (first < 0)
            continue;
        for (int xx = after.W() - 1; xx >= first; --xx)
            if (row[xx]) {
                last = xx;
                break;
            }
        bx0 = std::min(bx0, after.x0 + first), bx1 = std::max(bx1, after.x0 + last + 1);
        by0 = std::min(by0, yy), by1 = std::max(by1, yy + 1);
    }
    selBounds_ = bx1 > bx0 ? IRect{bx0, by0, bx1, by1} : IRect{};
    if (selBounds_.Empty())
        mask_.clear();
    ++changes_;
    outlineDirty_ = true;
    Invalidate(after);
    modified = true;
}

const std::vector<OutlineRun>& Document::FloatingOutline()
{
    const int fi = FloatingIndex();
    if (fi < 0 || !layers_[size_t(fi)].HasFloatContent()) {
        floatOutline_.clear();
        floatOutlineDirty_ = true;
        return floatOutline_;
    }
    // The selection changed on the image (feathered, contracted...) since it was placed: the whole takes that.
    Layer& f = layers_[size_t(fi)];
    const IRect on = IRect{f.floatX, f.floatY, f.floatX + f.floatW, f.floatY + f.floatH}.Intersect(Bounds());
    for (int yy = on.y0; yy < on.y1; ++yy) {
        const size_t from = size_t(yy - f.floatY) * f.floatW + (on.x0 - f.floatX), at = size_t(yy) * width_ + on.x0;
        const uint8_t* now = mask_.empty() ? nullptr : &mask_[at];
        for (int xx = 0; xx < on.W(); ++xx) {
            const uint8_t v = now ? now[xx] : 0;
            if (f.floatMask[from + size_t(xx)] != v) {
                f.floatMask[from + size_t(xx)] = v;
                floatOutlineDirty_ = true;
            }
        }
    }
    if (floatOutlineDirty_) {
        const Layer& l = layers_[size_t(fi)];
        floatOutline_ = MaskOutline(l.floatMask, l.floatW, l.floatH, MaskBounds(l.floatMask, l.floatW, l.floatH));
        floatOutlineDirty_ = false;
    }
    return floatOutline_;
}

bool Document::PromoteSelection()
{
    SetEditMask(false);
    if (!HasSelection())
        return false;
    const Layer& src = Current();
    Layer l;
    l.name = "Promoted Selection";
    l.px.assign(size_t(width_) * height_, Rgba{255, 255, 255, 0});
    for (int y = selBounds_.y0; y < selBounds_.y1; ++y)
        for (int x = selBounds_.x0; x < selBounds_.x1; ++x) {
            const size_t i = size_t(y) * width_ + x;
            const Rgba p = src.px[i];
            l.px[i] = {p.r, p.g, p.b, uint8_t(p.a * mask_[i] / 255)};
        }
    layers_.insert(layers_.begin() + current_ + 1, std::move(l));
    ++current_;
    Invalidate(selBounds_);
    modified = true;
    return true;
}

void Document::ShiftLayer(int index, const std::vector<Rgba>& from, int dx, int dy)
{
    Layer& l = layers_[size_t(index)];
    const Rgba empty = l.background ? Rgba{255, 255, 255, 255} : Rgba{255, 255, 255, 0};
    for (int y = 0; y < height_; ++y)
        for (int x = 0; x < width_; ++x) {
            const int sx = x - dx, sy = y - dy;
            l.px[size_t(y) * width_ + x] = sx >= 0 && sy >= 0 && sx < width_ && sy < height_ ? from[size_t(sy) * width_ + sx] : empty;
        }
    Invalidate(Bounds());
    modified = true;
}

void Document::ShiftSelection(const std::vector<uint8_t>& from, int dx, int dy)
{
    ++changes_;
    if (from.empty())
        return;
    std::vector<uint8_t> m(size_t(width_) * height_, 0);
    for (int y = 0; y < height_; ++y)
        for (int x = 0; x < width_; ++x) {
            const int sx = x - dx, sy = y - dy;
            if (sx >= 0 && sy >= 0 && sx < width_ && sy < height_)
                m[size_t(y) * width_ + x] = from[size_t(sy) * width_ + sx];
        }
    SetSelection(std::move(m));
}

namespace {

IRect Shifted(const IRect& r, int dx, int dy)
{
    return {r.x0 + dx, r.y0 + dy, r.x1 + dx, r.y1 + dy};
}

} // namespace

void Document::MoveLayerContent(int index, const std::vector<Rgba>& from, const IRect& content, int dx, int dy, int prevDx, int prevDy)
{
    Layer& l = layers_[size_t(index)];
    const Rgba empty = l.background ? Rgba{255, 255, 255, 255} : Rgba{255, 255, 255, 0};
    const IRect before = Shifted(content, prevDx, prevDy).Intersect(Bounds()), after = Shifted(content, dx, dy).Intersect(Bounds());
    // Where it was: empty again; where it goes: the content.
    for (int y = before.y0; y < before.y1; ++y)
        std::fill_n(&l.px[size_t(y) * width_ + before.x0], before.W(), empty);
    for (int y = after.y0; y < after.y1; ++y)
        std::copy_n(&from[size_t(y - dy) * width_ + (after.x0 - dx)], after.W(), &l.px[size_t(y) * width_ + after.x0]);
    Invalidate(before.Union(after));
    modified = true;
}

void Document::MoveSelectionContent(const std::vector<uint8_t>& from, const IRect& content, int dx, int dy, int prevDx, int prevDy)
{
    if (from.empty() || content.Empty())
        return;
    ++changes_;
    if (mask_.size() != size_t(width_) * height_)
        mask_.assign(size_t(width_) * height_, 0);
    const IRect before = Shifted(content, prevDx, prevDy).Intersect(Bounds()), after = Shifted(content, dx, dy).Intersect(Bounds());
    for (int y = before.y0; y < before.y1; ++y)
        std::fill_n(&mask_[size_t(y) * width_ + before.x0], before.W(), uint8_t(0));
    for (int y = after.y0; y < after.y1; ++y)
        std::copy_n(&from[size_t(y - dy) * width_ + (after.x0 - dx)], after.W(), &mask_[size_t(y) * width_ + after.x0]);
    selBounds_ = after;
    // The marching ants move along (traced again when the move ends); cut by an image edge, before or now, they are
    // traced again.
    if (before != Shifted(content, prevDx, prevDy) || after != Shifted(content, dx, dy))
        outlineDirty_ = true;
    if (!outlineDirty_)
        for (OutlineRun& r : outline_) {
            r.x0 += dx - prevDx, r.x1 += dx - prevDx;
            r.y0 += dy - prevDy, r.y1 += dy - prevDy;
        }
}

void Document::Crop(const IRect& rect)
{
    const IRect r = rect.Intersect(Bounds());
    if (r.Empty())
        return;
    SetEditMask(false);
    auto cut = [&](const std::vector<Rgba>& from) {
        std::vector<Rgba> out(size_t(r.W()) * r.H());
        for (int y = r.y0; y < r.y1; ++y)
            std::copy_n(&from[size_t(y) * width_ + r.x0], r.W(), &out[size_t(y - r.y0) * r.W()]);
        return out;
    };
    std::vector<std::vector<Rgba>> pixels, masks;
    for (const Layer& l : layers_) {
        pixels.push_back(cut(l.px));
        masks.push_back(l.HasMask() ? cut(l.mask) : std::vector<Rgba>{});
    }
    SetCanvas(r.W(), r.H(), std::move(pixels), std::move(masks));
}

void Document::SetCanvas(int width, int height, std::vector<std::vector<Rgba>> layerPixels)
{
    SetCanvas(width, height, std::move(layerPixels), {});
}

void Document::SetCanvas(int width, int height, std::vector<std::vector<Rgba>> layerPixels, std::vector<std::vector<Rgba>> layerMasks)
{
    SetEditMask(false);
    for (size_t i = 0; i < layers_.size() && i < layerPixels.size(); ++i) {
        layers_[i].px = std::move(layerPixels[i]);
        // A mask not resized with its layer would no longer fit: it goes.
        std::vector<Rgba> m = i < layerMasks.size() ? std::move(layerMasks[i]) : std::vector<Rgba>{};
        layers_[i].mask = m.size() == size_t(width) * height ? std::move(m) : std::vector<Rgba>{};
        // A floating selection is what the new canvas shows of it.
        layers_[i].floatPx.clear();
        layers_[i].floatMask.clear();
        layers_[i].floatW = layers_[i].floatH = 0;
    }
    width_ = width;
    height_ = height;
    mask_.clear();
    selBounds_ = {};
    outlineDirty_ = true;
    composite_.assign(size_t(width_) * height_, Rgba{});
    compositeDirty_ = {};
    displayDirty_ = {};
    ++generation_;
    SnapToPalette(Bounds(), true); // resampled edges back to the palette
    Invalidate(Bounds());
    modified = true;
}

void Document::PushPropertiesUndo(const std::string& name)
{
    UndoStep step;
    step.kind = UndoStep::Kind::Properties;
    step.name = name;
    for (const Layer& l : layers_)
        step.props.push_back({l.name, l.visible, l.opacity, l.blend, l.lockAlpha, l.group});
    PushUndo(std::move(step));
}

// ---- layers ------------------------------------------------------------------

void Document::SetCurrent(int index)
{
    index = std::clamp(index, 0, LayerCount() - 1);
    if (index != current_)
        SetEditMask(false);
    current_ = index;
}

void Document::GreyMask(const IRect& rect)
{
    // Whatever was painted, as greys: its lightness, cleared parts black.
    std::vector<Rgba>& px = Current().px;
    const IRect r = rect.Intersect(Bounds());
    for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
            Rgba& p = px[size_t(y) * width_ + x];
            const int v = (p.r * 299 + p.g * 587 + p.b * 114) / 1000 * p.a / 255;
            p = {uint8_t(v), uint8_t(v), uint8_t(v), 255};
        }
}

void Document::AddMask(uint8_t value)
{
    AddMask(std::vector<uint8_t>(size_t(width_) * height_, value));
}

void Document::AddMask(std::vector<uint8_t> values)
{
    SetEditMask(false);
    Layer& l = Current();
    l.mask.resize(size_t(width_) * height_);
    for (size_t i = 0; i < l.mask.size() && i < values.size(); ++i)
        l.mask[i] = {values[i], values[i], values[i], 255};
    l.maskEnabled = true;
    l.maskInverted = false;
    SetEditMask(true);
    Invalidate(Bounds());
    modified = true;
}

void Document::DeleteMask()
{
    SetEditMask(false);
    Current().mask.clear();
    Invalidate(Bounds());
    modified = true;
}

void Document::MergeMask()
{
    SetEditMask(false);
    Layer& l = Current();
    if (!l.HasMask())
        return;
    bool clear = false;
    for (size_t i = 0; i < l.px.size(); ++i) {
        Rgba& p = l.px[i];
        p.a = uint8_t((p.a * l.MaskAt(i) + 127) / 255);
        clear = clear || p.a < 255;
    }
    l.mask.clear();
    if (l.background && clear)
        l.background = false;
    Invalidate(Bounds());
    modified = true;
}

void Document::SetEditMask(bool on)
{
    Layer& l = Current();
    if (!l.HasMask() || l.maskSwapped == on)
        return;
    std::swap(l.px, l.mask);
    l.maskSwapped = on;
    ++changes_;
}

std::string Document::NextLayerName()
{
    for (;;) {
        std::string name = "Layer" + std::to_string(++layerCounter_);
        if (std::none_of(layers_.begin(), layers_.end(), [&](const Layer& l) { return l.name == name; }))
            return name;
    }
}

int Document::AddLayer(const std::string& name)
{
    SetEditMask(false);
    Layer layer;
    layer.name = name;
    layer.px.assign(size_t(width_) * height_, Rgba{255, 255, 255, 0});
    layers_.insert(layers_.begin() + current_ + 1, std::move(layer));
    ++current_;
    modified = true;
    return current_;
}

void Document::DeleteLayer(int index)
{
    if (LayerCount() <= 1 || index < 0 || index >= LayerCount())
        return;
    SetEditMask(false);
    layers_.erase(layers_.begin() + index);
    current_ = std::clamp(index < current_ ? current_ - 1 : current_, 0, LayerCount() - 1);
    Invalidate(Bounds());
    modified = true;
}

int Document::DuplicateLayer(int index)
{
    SetEditMask(false);
    Layer copy = layers_[size_t(index)];
    copy.name = "Copy of " + copy.name;
    copy.background = false;
    layers_.insert(layers_.begin() + index + 1, std::move(copy));
    current_ = index + 1;
    Invalidate(Bounds());
    modified = true;
    return current_;
}

void Document::MoveLayer(int from, int to)
{
    to = std::clamp(to, 0, LayerCount() - 1);
    if (from == to || from < 0 || from >= LayerCount())
        return;
    // The Background layer can't be moved and nothing can go below it.
    if (layers_[size_t(from)].background || (to == 0 && layers_[0].background))
        return;
    SetEditMask(false);
    Layer moving = std::move(layers_[size_t(from)]);
    layers_.erase(layers_.begin() + from);
    layers_.insert(layers_.begin() + to, std::move(moving));
    if (current_ == from)
        current_ = to;
    else if (from < current_ && to >= current_)
        --current_;
    else if (from > current_ && to <= current_)
        ++current_;
    Invalidate(Bounds());
    modified = true;
}

void Document::MergeVisible()
{
    SetEditMask(false);
    std::vector<Rgba> merged = Composite();
    int bottom = -1;
    for (int i = 0; i < LayerCount(); ++i)
        if (layers_[size_t(i)].visible) {
            bottom = i;
            break;
        }
    if (bottom < 0)
        return;
    Layer result = layers_[size_t(bottom)];
    result.px = std::move(merged);
    result.mask.clear(); // its mask is in the merged pixels
    result.opacity = 1.f;
    result.blend = BlendMode::Normal;
    result.name = layers_[size_t(bottom)].background ? "Background" : "Merged";
    std::vector<Layer> kept;
    for (int i = 0; i < LayerCount(); ++i) {
        if (i == bottom)
            kept.push_back(std::move(result));
        else if (!layers_[size_t(i)].visible)
            kept.push_back(std::move(layers_[size_t(i)]));
    }
    layers_ = std::move(kept);
    current_ = std::min(bottom, LayerCount() - 1);
    Invalidate(Bounds());
    modified = true;
}

bool Document::MergeWith(int other, MergeOp op)
{
    if (other < 0 || other >= LayerCount() || other == current_)
        return false;
    SetEditMask(false);
    const int lo = std::min(current_, other), hi = std::max(current_, other);
    // Each layer's pixels as they show: its mask and opacity in their alpha (alpha 0..1 as floats).
    auto shown = [this](const Layer& l) {
        std::vector<Rgba> px = l.Colors();
        for (size_t i = 0; i < px.size(); ++i)
            px[i].a = uint8_t(std::lround(px[i].a * l.MaskAt(i) / 255.0 * std::clamp(l.opacity, 0.f, 1.f)));
        return px;
    };
    const std::vector<Rgba> L = shown(layers_[size_t(lo)]), U = shown(layers_[size_t(hi)]);
    const size_t n = L.size();
    if (U.size() != n)
        return false;
    // Colours weighted by their coverage: the upper's share 'wu' and the lower's 'wl' of 'alpha'.
    auto mix = [](Rgba l, Rgba u, float wl, float wu, float alpha) {
        const float sum = wl + wu;
        if (alpha <= 0 || sum <= 0)
            return Rgba{0, 0, 0, 0};
        auto c = [&](uint8_t a, uint8_t b) { return uint8_t(std::clamp(std::lround((a * wl + b * wu) / sum), 0L, 255L)); };
        return Rgba{c(l.r, u.r), c(l.g, u.g), c(l.b, u.b), uint8_t(std::clamp(std::lround(alpha * 255), 0L, 255L))};
    };
    std::vector<Rgba> out(n), outside;
    if (op == MergeOp::Division)
        outside.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const float al = L[i].a / 255.f, au = U[i].a / 255.f;
        switch (op) {
        case MergeOp::Union: // the upper over the lower
            out[i] = mix(L[i], U[i], al * (1 - au), au, au + al * (1 - au));
            break;
        case MergeOp::Difference:
            out[i] = mix(L[i], U[i], 1, 0, al * (1 - au));
            break;
        case MergeOp::Intersection: // where both are, coloured as the upper over the lower
            out[i] = mix(L[i], U[i], al * (1 - au), au, al * au);
            break;
        case MergeOp::Exclusion:
            out[i] = mix(L[i], U[i], al * (1 - au), au * (1 - al), al * (1 - au) + au * (1 - al));
            break;
        case MergeOp::Division: // the lower, inside and outside the upper
            out[i] = mix(L[i], U[i], 1, 0, al * au);
            outside[i] = mix(L[i], U[i], 1, 0, al * (1 - au));
            break;
        }
    }
    // The result as a plain raster layer in the lower one's place.
    auto plain = [](Layer l, std::vector<Rgba> px) {
        l.px = std::move(px);
        l.kind = LayerKind::Raster;
        l.markup.clear(), l.markupShown.clear(), l.selectedObject.clear();
        l.skins.clear(), l.selectedSkin = -1;
        l.mask.clear(), l.maskSwapped = false, l.maskEnabled = true, l.maskInverted = false;
        l.opacity = 1.f, l.blend = BlendMode::Normal, l.visible = true;
        l.floating = false, l.floatPx.clear(), l.floatMask.clear(), l.floatW = l.floatH = 0;
        // A Background layer that now has transparency is an ordinary layer.
        if (l.background && std::any_of(l.px.begin(), l.px.end(), [](const Rgba& c) { return c.a < 255; }))
            l.background = false;
        return l;
    };
    const Layer lower = layers_[size_t(lo)];
    layers_.erase(layers_.begin() + hi);
    Layer result = plain(lower, std::move(out));
    if (op == MergeOp::Division) {
        Layer outer = plain(lower, std::move(outside));
        outer.background = false;
        result.background = false;
        const std::string base = lower.background ? std::string("Background") : lower.name;
        result.name = base + " inside";
        outer.name = base + " outside";
        layers_[size_t(lo)] = std::move(outer);
        layers_.insert(layers_.begin() + lo + 1, std::move(result));
        current_ = lo + 1;
    } else {
        layers_[size_t(lo)] = std::move(result);
        current_ = lo;
    }
    Invalidate(Bounds());
    modified = true;
    return true;
}

void Document::MergeAll(unsigned background)
{
    SetEditMask(false);
    const std::vector<Rgba>& comp = Composite();
    const Rgba bg = Rgba::FromRgb(background);
    Layer flat;
    flat.name = "Background";
    flat.background = true;
    flat.px.resize(comp.size());
    for (size_t i = 0; i < comp.size(); ++i) {
        const Rgba c = comp[i];
        auto mix = [&](uint8_t a, uint8_t b) { return uint8_t((a * c.a + b * (255 - c.a) + 127) / 255); };
        flat.px[i] = {mix(c.r, bg.r), mix(c.g, bg.g), mix(c.b, bg.b), 255};
    }
    layers_.clear();
    layers_.push_back(std::move(flat));
    current_ = 0;
    Invalidate(Bounds());
    modified = true;
}

void Document::Undo()
{
    if (!CanUndo())
        return;
    Swap(undo_[--undoPos_]);
}

void Document::Redo()
{
    if (!CanRedo())
        return;
    Swap(undo_[undoPos_++]);
}

} // namespace pictur::doc
