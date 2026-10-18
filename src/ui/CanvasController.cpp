#include "ui/CanvasController.hpp"

#include "gfx/NvgRenderer.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <nanovgx.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

constexpr double kAirbrushRate = 1.0 / 30.0; // seconds between airbrush dabs while the mouse is still

void Fill(NVGcontext* vg, float x, float y, float w, float h, NVGcolor c)
{
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, c);
    nvgFill(vg);
}

// Marching ants: a black and white dashed rectangle whose dashes crawl over time.
void MarchingAnts(NVGcontext* vg, float x0, float y0, float x1, float y1, double time)
{
    const int phase = int(time * 12) % 8;
    x0 = std::floor(x0);
    y0 = std::floor(y0);
    x1 = std::floor(x1) - 1;
    y1 = std::floor(y1) - 1;
    // Each edge: a white line with black dashes on top.
    auto dashed = [&](float ax, float ay, float bx, float by) {
        const bool horizontal = ay == by;
        const float len = horizontal ? bx - ax + 1 : by - ay + 1;
        nvgBeginPath(vg);
        if (horizontal)
            nvgRect(vg, ax, ay, len, 1);
        else
            nvgRect(vg, ax, ay, 1, len);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        nvgBeginPath(vg);
        for (float t = float(-phase); t < len; t += 8) {
            const float s = std::max(0.f, t), e = std::min(len, t + 4);
            if (e <= s)
                continue;
            if (horizontal)
                nvgRect(vg, ax + s, ay, e - s, 1);
            else
                nvgRect(vg, ax, ay + s, 1, e - s);
        }
        nvgFillColor(vg, nvgRGB(0, 0, 0));
        nvgFill(vg);
    };
    dashed(x0, y0, x1, y0);
    dashed(x0, y1, x1, y1);
    dashed(x0, y0, x0, y1);
    dashed(x1, y0, x1, y1);
}

} // namespace

CanvasController::CanvasController(Rml::ElementDocument* doc, WindowManager& windows, ToolOptions& tools, Host host)
    : doc_(doc), windows_(windows), tools_(tools), host_(std::move(host))
{
}

// ---- drawing ---------------------------------------------------------------

void CanvasController::DrawCanvas(NVGcontext* vg, Rml::Element* el, const Rect& r)
{
    WindowManager::Image* image = windows_.FindByElement(el);
    if (!image)
        return;
    doc::Document& d = *image->doc;
    const std::vector<doc::Rgba>& px = d.Composite();

    // Keep the textures in sync, uploading only the changed rectangle. Zoomed-out views sample a
    // linear-filtered copy so they don't shimmer; 1:1 and closer show crisp pixels.
    const auto* bytes = reinterpret_cast<const unsigned char*>(px.data());
    const bool smooth = image->zoom < 1.f;
    int& wanted = smooth ? image->smoothTexture : image->texture;
    const doc::IRect dirty = d.TakeDisplayDirty();
    NVGparams* params = nvgInternalParams(vg);
    for (int tex : {image->texture, image->smoothTexture})
        if (tex >= 0 && !dirty.Empty())
            params->renderUpdateTexture(params->userPtr, tex, dirty.x0, dirty.y0, dirty.W(), dirty.H(), bytes);
    if (wanted < 0)
        wanted = nvgCreateImageRGBA(vg, d.Width(), d.Height(), smooth ? 0 : NVG_IMAGE_NEAREST, bytes);
    const int texture = wanted;

    const float w = float(d.Width()) * image->zoom, h = float(d.Height()) * image->zoom;
    // Transparency checkerboard (fixed 8 px squares on screen, as in PSP).
    nvgSave(vg);
    nvgIntersectScissor(vg, r.x, r.y, w, h);
    Fill(vg, r.x, r.y, w, h, nvgRGB(255, 255, 255));
    nvgBeginPath(vg);
    for (float y = 0; y < h; y += 8)
        for (float x = (int(y / 8) & 1) ? 8.f : 0.f; x < w; x += 16)
            nvgRect(vg, r.x + x, r.y + y, 8, 8);
    nvgFillColor(vg, nvgRGB(192, 192, 192));
    nvgFill(vg);
    nvgRestore(vg);

    nvgBeginPath(vg);
    nvgRect(vg, r.x, r.y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, r.x, r.y, w, h, 0, texture, 1));
    nvgFill(vg);

    if (!d.selection.Empty()) {
        const doc::IRect s = d.selection;
        MarchingAnts(vg, r.x + float(s.x0) * image->zoom, r.y + float(s.y0) * image->zoom, r.x + float(s.x1) * image->zoom,
            r.y + float(s.y1) * image->zoom, now_);
    }
}

void CanvasController::DrawOverview(NVGcontext* vg, const Rect& r)
{
    WindowManager::Image* image = windows_.Active();
    const int texture = image ? (image->smoothTexture >= 0 ? image->smoothTexture : image->texture) : -1;
    if (texture < 0)
        return;
    const doc::Document& d = *image->doc;
    const float scale = std::min(r.w / float(d.Width()), r.h / float(d.Height()));
    const float w = float(d.Width()) * scale, h = float(d.Height()) * scale;
    const float x = std::round(r.x + (r.w - w) / 2), y = std::round(r.y + (r.h - h) / 2);
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, nvgRGB(255, 255, 255));
    nvgFill(vg);
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, x, y, w, h, 0, texture, 1));
    nvgFill(vg);

    // The part of the image visible in its window.
    if (Rml::Element* vp = windows_.Viewport(image)) {
        const Rml::Vector2f vs = vp->GetBox().GetSize(Rml::BoxArea::Padding);
        const float z = image->zoom;
        const float vx = vp->GetScrollLeft() / z, vy = vp->GetScrollTop() / z;
        const float vw = std::min(vs.x / z, float(d.Width())), vh = std::min(vs.y / z, float(d.Height()));
        nvgBeginPath(vg);
        nvgRect(vg, x + vx * scale + .5f, y + vy * scale + .5f, std::max(2.f, vw * scale - 1), std::max(2.f, vh * scale - 1));
        nvgStrokeColor(vg, nvgRGB(255, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    }
}

void CanvasController::ReleaseTexture(NVGcontext* vg, WindowManager::Image* image)
{
    for (int* tex : {&image->texture, &image->smoothTexture}) {
        if (*tex >= 0 && vg)
            nvgDeleteImage(vg, *tex);
        *tex = -1;
    }
    if (target_ == image) {
        action_ = Action::None;
        stroke_.reset();
        target_ = nullptr;
    }
}

// ---- tool options ----------------------------------------------------------

int CanvasController::ReadNum(const char* id, int fallback) const
{
    Rml::Element* el = doc_->GetElementById(id);
    return el ? ToolOptions::NumEditValue(el) : fallback;
}

int CanvasController::ReadSelect(const char* id, int fallback) const
{
    if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id))) {
        const std::string v = sel->GetValue();
        return v.empty() ? fallback : std::atoi(v.c_str());
    }
    return fallback;
}

bool CanvasController::ReadCheck(const char* id, bool fallback) const
{
    Rml::Element* el = doc_->GetElementById(id);
    return el ? el->HasAttribute("checked") : fallback;
}

doc::BrushSettings CanvasController::ReadBrush() const
{
    doc::BrushSettings b;
    b.size = ReadNum("opt-size", 11);
    b.hardness = ReadNum("opt-hardness", 0);
    b.opacity = ReadNum("opt-opacity", 100);
    b.step = ReadNum("opt-step", 1);
    b.density = ReadNum("opt-density", 100);
    b.round = ReadSelect("opt-shape", 0) == 1;
    b.buildUp = ReadCheck("opt-buildup", true);
    return b;
}

// ---- mouse -----------------------------------------------------------------

std::optional<doc::Rgba> CanvasController::PixelAt(Rml::Vector2f mouse, int* outX, int* outY)
{
    Rml::Element* hover = doc_->GetContext()->GetHoverElement();
    WindowManager::Image* image = hover && hover->IsClassSet("canvas") ? windows_.FindByElement(hover) : nullptr;
    if (!image)
        return std::nullopt;
    const Rml::Vector2f p = windows_.ToImage(image, mouse);
    const int x = int(std::floor(p.x)), y = int(std::floor(p.y));
    if (!image->doc->Bounds().Contains(x, y))
        return std::nullopt;
    if (outX)
        *outX = x;
    if (outY)
        *outY = y;
    return image->doc->CompositeAt(x, y);
}

void CanvasController::PickColor(Rml::Vector2f mouse, bool background)
{
    const Rml::Vector2f p = windows_.ToImage(target_, mouse);
    const int x = int(std::floor(p.x)), y = int(std::floor(p.y));
    if (target_->doc->Bounds().Contains(x, y))
        host_.setColor(target_->doc->CompositeAt(x, y).Rgb(), background);
}

void CanvasController::PanOverview(Rml::Vector2f mouse)
{
    WindowManager::Image* image = windows_.Active();
    Rml::Element* thumb = doc_->GetElementById("overview-thumb");
    Rml::Element* vp = windows_.Viewport(image);
    if (!image || !thumb || !vp)
        return;
    const Rml::Vector2f tp = thumb->GetAbsoluteOffset(Rml::BoxArea::Content), ts = thumb->GetBox().GetSize(Rml::BoxArea::Content);
    const doc::Document& d = *image->doc;
    const float scale = std::min(ts.x / float(d.Width()), ts.y / float(d.Height()));
    const float ox = tp.x + (ts.x - float(d.Width()) * scale) / 2, oy = tp.y + (ts.y - float(d.Height()) * scale) / 2;
    const float ix = (mouse.x - ox) / scale, iy = (mouse.y - oy) / scale;
    const Rml::Vector2f vs = vp->GetBox().GetSize(Rml::BoxArea::Padding);
    vp->SetScrollLeft(ix * image->zoom - vs.x / 2);
    vp->SetScrollTop(iy * image->zoom - vs.y / 2);
}

bool CanvasController::OnMouseDown(Rml::Event& event, Rml::Vector2f mouse)
{
    Rml::Element* target = event.GetTargetElement();
    const int button = event.GetParameter<int>("button", 0);
    if (button > 1)
        return false;

    if (target->GetId() == "overview-thumb" || target->GetId() == "overview-view") {
        action_ = Action::OverviewPan;
        PanOverview(mouse);
        return true;
    }

    if (!target->IsClassSet("canvas") && !target->IsClassSet("viewport"))
        return false;
    WindowManager::Image* image = windows_.FindByElement(target);
    if (!image)
        return false;
    windows_.Activate(image);

    target_ = image;
    rightButton_ = button == 1;
    startMouse_ = lastMouse_ = mouse;
    startImage_ = windows_.ToImage(image, mouse);
    doc::Document& d = *image->doc;
    const Tool& tool = tools_.Current();
    const std::string id = tool.id;

    if (id == "arrow" || (id != "zoom" && target->IsClassSet("viewport"))) {
        // Drag to scroll (also the fallback when clicking the grey area around the image).
        Rml::Element* vp = windows_.Viewport(image);
        startScroll_ = {vp->GetScrollLeft(), vp->GetScrollTop()};
        action_ = Action::Pan;
        return true;
    }
    if (id == "zoom") {
        windows_.SetZoom(image, WindowManager::StepZoom(image->zoom, rightButton_ ? -1 : 1), &mouse);
        return true;
    }
    if (id == "selection") {
        action_ = Action::Select;
        d.selection = {};
        host_.documentChanged();
        return true;
    }
    if (id == "dropper") {
        action_ = Action::Dropper;
        PickColor(mouse, rightButton_);
        return true;
    }
    if (id == "fill") {
        const int x = int(std::floor(startImage_.x)), y = int(std::floor(startImage_.y));
        const unsigned rgb = rightButton_ ? host_.background() : host_.foreground();
        d.BeginEdit();
        const doc::IRect changed = doc::FloodFill(d, x, y, doc::Rgba::FromRgb(rgb), doc::MatchMode(ReadSelect("opt-match", 1)),
            ReadNum("opt-tolerance", 10), ReadNum("opt-opacity", 100), ReadCheck("opt-merged", false));
        d.EndEdit("Flood Fill", changed);
        host_.documentChanged();
        return true;
    }
    if (id == "paintbrush" || id == "airbrush" || id == "eraser") {
        const bool erase = id == "eraser";
        unsigned rgb = rightButton_ ? host_.background() : host_.foreground();
        if (erase)
            rgb = host_.background(); // erasing a Background layer paints the background colour
        d.BeginEdit();
        stroke_ = std::make_unique<doc::Stroke>(d, ReadBrush(), erase ? doc::BrushMode::Erase : doc::BrushMode::Paint, doc::Rgba::FromRgb(rgb));
        strokeName_ = tool.name;
        stroke_->MoveTo(startImage_.x, startImage_.y);
        action_ = id == "airbrush" ? Action::Airbrush : Action::Stroke;
        lastDab_ = now_;
        return true;
    }
    host_.status(std::format("The {} tool is not available yet.", tool.name));
    return true;
}

void CanvasController::OnMouseMove(Rml::Vector2f mouse)
{
    if (action_ == Action::None)
        return;
    if (action_ == Action::OverviewPan) {
        PanOverview(mouse);
        return;
    }
    if (!target_)
        return;
    const Rml::Vector2f ip = windows_.ToImage(target_, mouse);
    switch (action_) {
    case Action::Pan: {
        Rml::Element* vp = windows_.Viewport(target_);
        vp->SetScrollLeft(startScroll_.x - (mouse.x - startMouse_.x));
        vp->SetScrollTop(startScroll_.y - (mouse.y - startMouse_.y));
        break;
    }
    case Action::Select: {
        doc::Document& d = *target_->doc;
        auto clampX = [&](float v) { return std::clamp(int(std::lround(v)), 0, d.Width()); };
        auto clampY = [&](float v) { return std::clamp(int(std::lround(v)), 0, d.Height()); };
        doc::IRect s{clampX(std::min(startImage_.x, ip.x)), clampY(std::min(startImage_.y, ip.y)), clampX(std::max(startImage_.x, ip.x)),
            clampY(std::max(startImage_.y, ip.y))};
        d.selection = s.Empty() ? doc::IRect{} : s;
        host_.status(std::format("Selection: ({}, {}) - ({}, {}) = {} x {}", s.x0, s.y0, s.x1, s.y1, s.W(), s.H()));
        break;
    }
    case Action::Dropper:
        PickColor(mouse, rightButton_);
        break;
    case Action::Stroke:
    case Action::Airbrush:
        if (stroke_)
            stroke_->LineTo(ip.x, ip.y);
        break;
    default:
        break;
    }
    lastMouse_ = mouse;
}

void CanvasController::OnMouseUp()
{
    if (stroke_ && target_) {
        target_->doc->EndEdit(strokeName_, stroke_->Changed());
        stroke_.reset();
        host_.documentChanged();
    }
    if (action_ == Action::Select)
        host_.documentChanged();
    action_ = Action::None;
}

void CanvasController::Update(double now)
{
    now_ = now;
    // The airbrush keeps spraying while the button is held still.
    if (action_ == Action::Airbrush && stroke_ && target_ && now - lastDab_ >= kAirbrushRate) {
        const Rml::Vector2f ip = windows_.ToImage(target_, lastMouse_);
        stroke_->Dab(ip.x, ip.y);
        lastDab_ = now;
    }
}

// ---- commands --------------------------------------------------------------

void CanvasController::Undo()
{
    if (WindowManager::Image* im = windows_.Active(); im && im->doc->CanUndo() && !Busy()) {
        im->doc->Undo();
        host_.documentChanged();
    }
}

void CanvasController::Redo()
{
    if (WindowManager::Image* im = windows_.Active(); im && im->doc->CanRedo() && !Busy()) {
        im->doc->Redo();
        host_.documentChanged();
    }
}

void CanvasController::SelectAll()
{
    if (WindowManager::Image* im = windows_.Active()) {
        im->doc->selection = im->doc->Bounds();
        host_.documentChanged();
    }
}

void CanvasController::SelectNone()
{
    if (WindowManager::Image* im = windows_.Active()) {
        im->doc->selection = {};
        host_.documentChanged();
    }
}

void CanvasController::ZoomBy(int steps)
{
    if (WindowManager::Image* im = windows_.Active())
        windows_.SetZoom(im, WindowManager::StepZoom(im->zoom, steps));
}

void CanvasController::SetZoom(float zoom)
{
    if (WindowManager::Image* im = windows_.Active())
        windows_.SetZoom(im, zoom);
}

} // namespace pictur::ui
