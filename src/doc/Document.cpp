#include "doc/Document.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>

namespace pictur::doc {

namespace {

constexpr size_t kMaxUndo = 64;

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
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!data) {
        error = stbi_failure_reason() ? stbi_failure_reason() : "unknown error";
        return nullptr;
    }
    // Images without alpha open as a Background layer, like PSP.
    const bool hasAlpha = n == 2 || n == 4;
    auto doc = std::make_unique<Document>(w, h, hasAlpha, 0xFFFFFF);
    std::memcpy(doc->layers_[0].px.data(), data, size_t(w) * h * 4);
    stbi_image_free(data);
    doc->path = path;
    doc->Invalidate(doc->Bounds());
    return doc;
}

bool Document::CanSave(const std::string& path)
{
    const std::string ext = LowerExtension(path);
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "tga";
}

bool Document::Save(const std::string& file, std::string& error, int jpegQuality)
{
    const std::string ext = LowerExtension(file);
    const std::vector<Rgba>& img = Composite();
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
    if (visible == 1 && only->opacity >= 1.f) {
        for (int y = r.y0; y < r.y1; ++y)
            std::copy_n(&only->px[size_t(y) * width_ + r.x0], r.W(), &composite_[size_t(y) * width_ + r.x0]);
        return composite_;
    }
    for (int y = r.y0; y < r.y1; ++y) {
        for (int x = r.x0; x < r.x1; ++x) {
            const size_t i = size_t(y) * width_ + x;
            float cr = 0, cg = 0, cb = 0, ca = 0; // straight colour, coverage
            for (const Layer& l : layers_) {
                if (!l.visible)
                    continue;
                const Rgba s = l.px[i];
                const float sa = s.a / 255.f * l.opacity;
                if (sa <= 0)
                    continue;
                // Source over destination, straight alpha.
                const float oa = sa + ca * (1 - sa);
                cr = (s.r * sa + cr * ca * (1 - sa)) / oa;
                cg = (s.g * sa + cg * ca * (1 - sa)) / oa;
                cb = (s.b * sa + cb * ca * (1 - sa)) / oa;
                ca = oa;
            }
            composite_[i] = {uint8_t(cr + .5f), uint8_t(cg + .5f), uint8_t(cb + .5f), uint8_t(ca * 255 + .5f)};
        }
    }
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
    UndoStep step{name, current_, r, {}};
    step.pixels.resize(size_t(r.W()) * r.H());
    for (int y = r.y0; y < r.y1; ++y)
        std::copy_n(&snapshot_[size_t(y) * width_ + r.x0], r.W(), &step.pixels[size_t(y - r.y0) * r.W()]);
    snapshot_.clear();
    snapshot_.shrink_to_fit();

    undo_.resize(undoPos_); // drop the redo branch
    undo_.push_back(std::move(step));
    if (undo_.size() > kMaxUndo)
        undo_.erase(undo_.begin());
    undoPos_ = undo_.size();
    modified = true;
}

void Document::Swap(UndoStep& step)
{
    Layer& layer = layers_[size_t(step.layer)];
    const IRect r = step.rect;
    for (int y = r.y0; y < r.y1; ++y)
        std::swap_ranges(&layer.px[size_t(y) * width_ + r.x0], &layer.px[size_t(y) * width_ + r.x1], &step.pixels[size_t(y - r.y0) * r.W()]);
    Invalidate(r);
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
