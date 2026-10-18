#include "doc/Document.hpp"
#include "app/Config.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>

namespace pictur::doc {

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
    if (visible == 1 && only->opacity >= 1.f && only->blend != BlendMode::Dissolve) {
        for (int y = r.y0; y < r.y1; ++y)
            std::copy_n(&only->px[size_t(y) * width_ + r.x0], r.W(), &composite_[size_t(y) * width_ + r.x0]);
        return composite_;
    }
    for (int y = r.y0; y < r.y1; ++y) {
        for (int x = r.x0; x < r.x1; ++x) {
            const size_t i = size_t(y) * width_ + x;
            std::array<float, 3> c{0, 0, 0}; // straight colour 0..1
            float ca = 0;                     // coverage
            for (size_t li = 0; li < layers_.size(); ++li) {
                const Layer& l = layers_[li];
                if (!l.visible)
                    continue;
                const Rgba s = l.px[i];
                float sa = s.a / 255.f * l.opacity;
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
    UndoStep step;
    step.name = name;
    step.layer = current_;
    step.rect = r;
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
}

void Document::Swap(UndoStep& step)
{
    switch (step.kind) {
    case UndoStep::Kind::Pixels: {
        Layer& layer = layers_[size_t(step.layer)];
        const IRect r = step.rect;
        for (int y = r.y0; y < r.y1; ++y)
            std::swap_ranges(&layer.px[size_t(y) * width_ + r.x0], &layer.px[size_t(y) * width_ + r.x1], &step.pixels[size_t(y - r.y0) * r.W()]);
        Invalidate(r);
        break;
    }
    case UndoStep::Kind::Structure:
        std::swap(layers_, step.layers);
        std::swap(current_, step.current);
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
    current_ = std::clamp(index, 0, LayerCount() - 1);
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
    layers_.erase(layers_.begin() + index);
    current_ = std::clamp(index < current_ ? current_ - 1 : current_, 0, LayerCount() - 1);
    Invalidate(Bounds());
    modified = true;
}

int Document::DuplicateLayer(int index)
{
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

void Document::MergeAll(unsigned background)
{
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
