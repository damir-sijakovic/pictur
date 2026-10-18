#include "ui/CanvasController.hpp"
#include "app/Config.hpp"

#include "gfx/NvgRenderer.hpp"
#include "gfx/Painters.hpp"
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
constexpr float kClickTolerance = 2;         // a drag shorter than this (screen pixels) is a click

// 8x8 diagonal black/white stripes: as a stroke paint, any line shows crawling dashes.
int AntsTexture(NVGcontext* vg)
{
    static NVGcontext* owner = nullptr;
    static int texture = -1;
    if (owner != vg || texture < 0) {
        unsigned char px[8 * 8 * 4];
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                const unsigned char v = ((x + y) % 8) < 4 ? 0 : 255;
                unsigned char* p = &px[(y * 8 + x) * 4];
                p[0] = p[1] = p[2] = v;
                p[3] = 255;
            }
        texture = nvgCreateImageRGBA(vg, 8, 8, NVG_IMAGE_REPEATX | NVG_IMAGE_REPEATY | NVG_IMAGE_NEAREST, px);
        owner = vg;
    }
    return texture;
}

NVGpaint AntsPaint(NVGcontext* vg, double time)
{
    const float phase = float(int(time * 12) % 8);
    return nvgImagePattern(vg, phase, 0, 8, 8, 0, AntsTexture(vg), 1);
}

} // namespace

CanvasController::CanvasController(Rml::ElementDocument* doc, WindowManager& windows, ToolOptions& tools, Host host)
    : doc_(doc), windows_(windows), tools_(tools), host_(std::move(host))
{
}

// ---- drawing ---------------------------------------------------------------

void CanvasController::DrawAnts(NVGcontext* vg, const Rect& r, float zoom, const std::vector<doc::OutlineRun>& runs, const Rect& visible)
{
    // Only the part of the outline on screen, as 1-pixel rectangles filled with the crawling stripes.
    const float sx = visible.x, sy = visible.y, sw = visible.w, sh = visible.h;
    nvgBeginPath(vg);
    int segments = 0;
    for (const doc::OutlineRun& run : runs) {
        const float x0 = r.x + float(run.x0) * zoom, y0 = r.y + float(run.y0) * zoom;
        const float x1 = r.x + float(run.x1) * zoom, y1 = r.y + float(run.y1) * zoom;
        if (x1 < sx - 1 || x0 > sx + sw + 1 || y1 < sy - 1 || y0 > sy + sh + 1)
            continue;
        // On the pixel edge, kept inside the visible area so the right and bottom borders show.
        const float fx = std::floor(x0), fy = std::floor(y0);
        const float maxX = std::floor(sx + sw) - 1, maxY = std::floor(sy + sh) - 1;
        if (run.y0 == run.y1)
            nvgRect(vg, fx, std::min(fy, maxY), std::max(1.f, std::floor(x1) - fx), 1);
        else
            nvgRect(vg, std::min(fx, maxX), fy, 1, std::max(1.f, std::floor(y1) - fy));
        ++segments;
    }
    if (!segments)
        return;
    // Pixel-aligned rectangles need no anti-aliasing fringe, which saves most of the geometry.
    nvgShapeAntiAlias(vg, 0);
    nvgFillPaint(vg, AntsPaint(vg, now_));
    nvgFill(vg);
    nvgShapeAntiAlias(vg, 1);
}

void CanvasController::DrawAntsPolygon(NVGcontext* vg, const Rect& r, float zoom, const std::vector<doc::PointF>& pts, bool closed)
{
    if (pts.size() < 2)
        return;
    nvgBeginPath(vg);
    nvgMoveTo(vg, std::floor(r.x + pts[0].x * zoom) + .5f, std::floor(r.y + pts[0].y * zoom) + .5f);
    for (size_t i = 1; i < pts.size(); ++i)
        nvgLineTo(vg, std::floor(r.x + pts[i].x * zoom) + .5f, std::floor(r.y + pts[i].y * zoom) + .5f);
    if (closed)
        nvgClosePath(vg);
    nvgStrokePaint(vg, AntsPaint(vg, now_));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

void CanvasController::DrawCanvas(NVGcontext* vg, Rml::Element* el, const Rect& r)
{
    WindowManager::Image* image = windows_.FindByElement(el);
    if (!image)
        return;
    doc::Document& d = *image->doc;
    const std::vector<doc::Rgba>& px = d.Composite();

    // A different canvas size (crop, undo of a crop) needs new textures.
    if (image->texW != d.Width() || image->texH != d.Height()) {
        for (int* tex : {&image->texture, &image->smoothTexture}) {
            if (*tex >= 0)
                nvgDeleteImage(vg, *tex);
            *tex = -1;
        }
        image->texW = d.Width();
        image->texH = d.Height();
    }

    // Keep the textures in sync, uploading only the changed rectangle. Zoomed-out views sample a
    // linear-filtered copy so they don't shimmer; 1:1 and closer show crisp pixels.
    const auto* bytes = reinterpret_cast<const unsigned char*>(px.data());
    const bool smooth = image->zoom < 1.f && Conf().Bool("canvas.smooth_zoom_out", true);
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
    // Transparency checkerboard (fixed 8 px squares on screen, as in PSP), one textured quad.
    FillChecker(vg, r.x, r.y, w, h, float(std::max(1, Conf().Int("canvas.checker_size", 8))), r.x, r.y);

    nvgBeginPath(vg);
    nvgRect(vg, r.x, r.y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, r.x, r.y, w, h, 0, texture, 1));
    nvgFill(vg);

    nvgSave(vg);
    nvgIntersectScissor(vg, r.x, r.y, w, h);
    if (d.HasSelection() && !d.marqueeHidden) {
        Rect visible{r.x, r.y, w, h};
        if (Rml::Element* vp = windows_.Viewport(image)) {
            const Rml::Vector2f p = vp->GetAbsoluteOffset(Rml::BoxArea::Padding), s = vp->GetBox().GetSize(Rml::BoxArea::Padding);
            visible = visible.Intersect({p.x, p.y, s.x, s.y});
        }
        const int step = image->zoom < 1.f ? int(std::lround(1.f / image->zoom)) : 1;
        DrawAnts(vg, r, image->zoom, d.SelectionOutline(step), visible);
    }
    if (pointsImage_ == image && !points_.empty())
        DrawAntsPolygon(vg, r, image->zoom, points_, action_ == Action::Select);
    if (cropImage_ == image && !crop_.Empty() && tools_.Current().kind == ToolKind::Crop) {
        const std::vector<doc::PointF> box{{float(crop_.x0), float(crop_.y0)}, {float(crop_.x1), float(crop_.y0)},
            {float(crop_.x1), float(crop_.y1)}, {float(crop_.x0), float(crop_.y1)}};
        // Dim what will be cut away.
        nvgBeginPath(vg);
        nvgRect(vg, r.x, r.y, w, h);
        nvgRect(vg, r.x + float(crop_.x0) * image->zoom, r.y + float(crop_.y0) * image->zoom, float(crop_.W()) * image->zoom,
            float(crop_.H()) * image->zoom);
        nvgPathWinding(vg, NVG_HOLE);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 90));
        nvgFill(vg);
        DrawAntsPolygon(vg, r, image->zoom, box, true);
    }
    if (doc_->GetContext()->GetHoverElement() == el)
        DrawCursor(vg, image, r);
    nvgRestore(vg);
}

void CanvasController::DrawCursor(NVGcontext* vg, WindowManager::Image* image, const Rect& r)
{
    const CursorOptions& options = tools_.Cursor();
    const ToolKind kind = tools_.Current().kind;
    const bool outline = options.outline && (kind == ToolKind::Brush || kind == ToolKind::Eraser || kind == ToolKind::Retouch);
    if (!outline && !options.precise)
        return;

    nvgSave(vg);
    nvgShapeAntiAlias(vg, 0);
    nvgBeginPath(vg);
    const float zoom = image->zoom;
    if (outline) {
        // As in PSP: the edge pixels of the brush's hard footprint, at the pixels a dab would cover.
        doc::BrushSettings hard = ReadBrush();
        hard.hardness = 100;
        const bool screenPixels = zoom <= 1.f; // footprint rebuilt at screen size; else image pixels scaled up
        if (screenPixels)
            hard.size = std::max(1, int(std::lround(float(hard.size) * zoom)));
        const doc::BrushTip tip = doc::MakeBrushTip(hard);
        auto inside = [&](int x, int y) {
            return x >= 0 && y >= 0 && x < tip.width && y < tip.height && tip.coverage[size_t(y) * tip.width + x] > 0;
        };
        if (screenPixels) {
            const float left = std::floor(mouse_.x) + float(tip.offsetX), top = std::floor(mouse_.y) + float(tip.offsetY);
            for (int y = 0; y < tip.height; ++y)
                for (int x = 0; x < tip.width; ++x) {
                    if (!inside(x, y))
                        continue;
                    bool edge = false;
                    for (int dy = -1; dy <= 1 && !edge; ++dy)
                        for (int dx = -1; dx <= 1 && !edge; ++dx)
                            edge = !inside(x + dx, y + dy);
                    if (edge)
                        nvgRect(vg, left + float(x), top + float(y), 1, 1);
                }
        } else {
            // Zoomed in: a one pixel line just inside each edge between covered and uncovered pixels.
            const float left = r.x + std::floor((mouse_.x - r.x) / zoom + float(tip.offsetX)) * zoom;
            const float top = r.y + std::floor((mouse_.y - r.y) / zoom + float(tip.offsetY)) * zoom;
            for (int y = 0; y < tip.height; ++y)
                for (int x = 0; x < tip.width; ++x) {
                    if (!inside(x, y))
                        continue;
                    const float px = std::round(left + float(x) * zoom), py = std::round(top + float(y) * zoom);
                    const float pw = std::round(left + float(x + 1) * zoom) - px, ph = std::round(top + float(y + 1) * zoom) - py;
                    if (!inside(x, y - 1))
                        nvgRect(vg, px, py, pw, 1);
                    if (!inside(x, y + 1))
                        nvgRect(vg, px, py + ph - 1, pw, 1);
                    if (!inside(x - 1, y))
                        nvgRect(vg, px, py, 1, ph);
                    if (!inside(x + 1, y))
                        nvgRect(vg, px + pw - 1, py, 1, ph);
                }
        }
    }
    if (options.precise) {
        // Dotted crosshair with a small ring, like PSP's precise cursor.
        const float cx = std::floor(mouse_.x), cy = std::floor(mouse_.y);
        nvgRect(vg, cx, cy, 1, 1);
        for (int d : {7, 8, 11, 12, 13})
            for (int sign : {-1, 1}) {
                nvgRect(vg, cx + float(sign * d), cy, 1, 1);
                nvgRect(vg, cx, cy + float(sign * d), 1, 1);
            }
        for (auto [dx, dy] : {std::pair{3, 4}, std::pair{4, 3}})
            for (int sx : {-1, 1})
                for (int sy : {-1, 1})
                    nvgRect(vg, cx + float(sx * dx), cy + float(sy * dy), 1, 1);
    }
    // Invert what is underneath (PSP XORs), keeping the window's alpha. Overlapping rectangles in one
    // path are filled once.
    nvgGlobalCompositeBlendFuncSeparate(vg, NVG_ONE_MINUS_DST_COLOR, NVG_ZERO, NVG_ZERO, NVG_ONE);
    nvgFillColor(vg, nvgRGB(255, 255, 255));
    nvgFill(vg);
    nvgRestore(vg);
}

void CanvasController::DrawOverview(NVGcontext* vg, const Rect& r)
{
    WindowManager::Image* image = windows_.Active();
    const int texture = image ? (image->smoothTexture >= 0 ? image->smoothTexture : image->texture) : -1;
    if (texture < 0 || image->texW != image->doc->Width() || image->texH != image->doc->Height())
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
        retouch_.reset();
        target_ = nullptr;
    }
    if (strokeEndImage_ == image)
        strokeEndImage_ = nullptr;
    if (pointsImage_ == image) {
        points_.clear();
        pointsImage_ = nullptr;
    }
    if (cursorCanvas_ && windows_.FindByElement(cursorCanvas_) == image)
        cursorCanvas_ = nullptr;
    if (cropImage_ == image) {
        crop_ = {};
        cropImage_ = nullptr;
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
    b.shape = doc::BrushShape(std::clamp(ReadSelect("opt-shape", 0), 0, 5));
    b.buildUp = ReadCheck("opt-buildup", true);
    return b;
}

void CanvasController::UpdateCropOptions()
{
    const doc::IRect c = crop_;
    const std::pair<const char*, int> fields[] = {{"opt-left", c.x0}, {"opt-top", c.y0}, {"opt-right", c.x1}, {"opt-bottom", c.y1}};
    for (auto [id, v] : fields)
        if (Rml::Element* el = doc_->GetElementById(id))
            ToolOptions::SetNumEditValue(el, v);
}

// ---- selections ------------------------------------------------------------

void CanvasController::CommitMask(doc::Mask mask, int feather, const char* undoName)
{
    if (!target_)
        return;
    doc::Document& d = *target_->doc;
    if (feather > 0)
        doc::Feather(mask, d.Width(), d.Height(), feather);
    // A floating selection is merged down before a new selection replaces it.
    if (d.FloatingIndex() >= 0) {
        d.PushCanvasUndo("Defloat");
        d.Defloat();
    }
    d.PushSelectionUndo(undoName);
    doc::Mask current = d.HasSelection() ? d.SelectionMask() : doc::Mask(size_t(d.Width()) * d.Height(), 0);
    doc::CombineMasks(current, mask, combine_);
    d.SetSelection(std::move(current));
    host_.documentChanged();
}

void CanvasController::CommitSelection(const std::vector<doc::PointF>& polygon, bool antialias, int feather)
{
    if (!target_)
        return;
    doc::Document& d = *target_->doc;
    CommitMask(doc::RasterizePolygon(d.Width(), d.Height(), polygon, antialias), feather, "Selection");
}

bool CanvasController::OverSelection(WindowManager::Image* image, Rml::Vector2f window) const
{
    if (!image || !image->doc->HasSelection())
        return false;
    const Rml::Vector2f p = windows_.ToImage(image, window);
    const int x = int(std::floor(p.x)), y = int(std::floor(p.y));
    return image->doc->Bounds().Contains(x, y) && image->doc->SelectionAt(x, y) >= 128;
}

bool CanvasController::StartMove(doc::Document& d, bool floatSelection, const char* undoName)
{
    const bool willFloat = floatSelection && d.HasSelection() && d.FloatingIndex() < 0;
    if (!willFloat && d.FloatingIndex() < 0 && d.Current().background) {
        host_.status("The Background layer can't be moved. Promote it to a layer first.");
        return false;
    }
    // One undo step covers lifting the pixels and moving them.
    d.PushCanvasUndo(undoName);
    if (willFloat)
        d.Float();
    const int layer = d.FloatingIndex() >= 0 ? d.FloatingIndex() : d.CurrentIndex();
    moveLayer_ = layer;
    moveFrom_ = d.Layers()[size_t(layer)].px;
    moveMaskFrom_ = d.Layers()[size_t(layer)].floating ? d.SelectionMask() : std::vector<uint8_t>{};
    action_ = Action::Move;
    host_.documentChanged();
    return true;
}

void CanvasController::UpdateHoverCursor(Rml::Vector2f mouse)
{
    // Selection tools show the move cursor over the selection: dragging there moves the selected pixels.
    // With precise cursors the system cursor is hidden over images and DrawCursor draws a crosshair.
    Rml::Element* hover = doc_->GetContext()->GetHoverElement();
    Rml::Element* canvas = hover && hover->IsClassSet("canvas") ? hover : nullptr;
    const ToolKind kind = tools_.Current().kind;
    const bool selectTool = kind == ToolKind::Selection || kind == ToolKind::Freehand || kind == ToolKind::MagicWand;
    const bool over = canvas && selectTool && points_.empty() && OverSelection(windows_.FindByElement(canvas), mouse);
    const std::string name = over ? "move" : canvas && tools_.Cursor().precise ? "none" : "";
    Rml::Element* want = name.empty() ? nullptr : canvas;
    if (want == cursorCanvas_ && name == cursorName_)
        return;
    if (cursorCanvas_)
        cursorCanvas_->RemoveProperty("cursor");
    if (want)
        want->SetProperty("cursor", name);
    cursorCanvas_ = want;
    cursorName_ = name;
}

bool CanvasController::Cancel()
{
    if (!points_.empty()) {
        points_.clear();
        pointsImage_ = nullptr;
        action_ = Action::None;
        return true;
    }
    if (!crop_.Empty()) {
        crop_ = {};
        cropImage_ = nullptr;
        return true;
    }
    return false;
}

void CanvasController::ToolChanged()
{
    points_.clear();
    pointsImage_ = nullptr;
    if (tools_.Current().kind != ToolKind::Crop) {
        crop_ = {};
        cropImage_ = nullptr;
    }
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
    startImage_ = lastImage_ = windows_.ToImage(image, mouse);
    const bool shift = event.GetParameter<int>("shift_key", 0) != 0;
    const bool ctrl = event.GetParameter<int>("ctrl_key", 0) != 0;
    combine_ = shift ? doc::Combine::Add : ctrl ? doc::Combine::Subtract : doc::Combine::Replace;
    doc::Document& d = *image->doc;
    const Tool& tool = tools_.Current();
    const std::string id = tool.id;

    if (id == "arrow" || (id != "zoom" && id != "freehand" && target->IsClassSet("viewport"))) {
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
    const bool selectTool = id == "selection" || id == "magicwand" || (id == "freehand" && points_.empty());
    if (selectTool && !rightButton_ && combine_ == doc::Combine::Replace && OverSelection(image, mouse)) {
        StartMove(d, true, "Move");
        return true;
    }
    if (id == "selection") {
        action_ = Action::Select;
        points_.clear();
        pointsImage_ = image;
        return true;
    }
    if (id == "freehand") {
        const int type = ReadSelect("opt-seltype", 0);
        pointsImage_ = image;
        if (type == 0) {
            // Freehand: the path follows the mouse while the button is down.
            action_ = Action::Freehand;
            points_ = {{startImage_.x, startImage_.y}};
        } else {
            // Point to point / smart edge: each click adds a corner; double click or right click closes it.
            if (rightButton_ && points_.size() >= 3) {
                std::vector<doc::PointF> poly = points_;
                points_.clear();
                CommitSelection(poly, ReadCheck("opt-aa", false), ReadNum("opt-feather", 0));
                return true;
            }
            if (points_.empty())
                points_.push_back({startImage_.x, startImage_.y});
            points_.push_back({startImage_.x, startImage_.y}); // the rubber-band point that follows the mouse
        }
        return true;
    }
    if (id == "magicwand") {
        const int x = int(std::floor(startImage_.x)), y = int(std::floor(startImage_.y));
        if (!d.Bounds().Contains(x, y))
            return true;
        const std::vector<doc::Rgba>& sample = ReadCheck("opt-merged", false) ? d.Composite() : d.Current().px;
        CommitMask(doc::ColorRegion(sample, d.Width(), d.Height(), x, y, ReadSelect("opt-match", 1), ReadNum("opt-tolerance", 10), true),
            ReadNum("opt-feather", 0), "Selection");
        return true;
    }
    if (id == "mover") {
        // Left drag moves the layer (or the floating selection); right drag floats the selection and moves it.
        StartMove(d, rightButton_, "Move");
        return true;
    }
    if (id == "crop") {
        const int x = int(std::lround(startImage_.x)), y = int(std::lround(startImage_.y));
        if (cropImage_ == image && crop_.Contains(x, y)) {
            action_ = Action::CropMove;
            cropFrom_ = crop_;
        } else {
            action_ = Action::CropDraw;
            cropImage_ = image;
            crop_ = {};
        }
        return true;
    }
    if (id == "dropper") {
        action_ = Action::Dropper;
        PickColor(mouse, rightButton_);
        return true;
    }
    if (id == "fill") {
        // Left fills with the foreground style, right with the background style; the null style does nothing.
        if (host_.nullStyle(rightButton_))
            return true;
        const int x = int(std::floor(startImage_.x)), y = int(std::floor(startImage_.y));
        const unsigned rgb = rightButton_ ? host_.background() : host_.foreground();
        const auto source = host_.paint(rightButton_, d);
        d.BeginEdit();
        const doc::IRect changed = doc::FloodFill(d, x, y, doc::Rgba::FromRgb(rgb), doc::MatchMode(ReadSelect("opt-match", 1)),
            ReadNum("opt-tolerance", 10), ReadNum("opt-opacity", 100), ReadCheck("opt-merged", false), source.get(),
            host_.texture(rightButton_).get());
        d.EndEdit("Flood Fill", changed);
        host_.documentChanged();
        return true;
    }
    if (id == "paintbrush" || id == "airbrush" || id == "eraser") {
        const bool erase = id == "eraser";
        unsigned rgb = rightButton_ ? host_.background() : host_.foreground();
        if (erase)
            rgb = host_.background(); // erasing a Background layer paints the background colour
        if (!erase && host_.nullStyle(rightButton_))
            return true; // the null style paints nothing
        d.BeginEdit();
        stroke_ = std::make_unique<doc::Stroke>(d, ReadBrush(), erase ? doc::BrushMode::Erase : doc::BrushMode::Paint, doc::Rgba::FromRgb(rgb));
        if (!erase)
            stroke_->SetSource(host_.paint(rightButton_, d));
        stroke_->SetTexture(host_.texture(rightButton_));
        strokeName_ = tool.name;
        if (shift && strokeEndImage_ == image) {
            // Shift+click: a straight line from the end of the previous stroke, as in PSP.
            stroke_->MoveTo(strokeEnd_.x, strokeEnd_.y);
            stroke_->LineTo(startImage_.x, startImage_.y);
        } else {
            stroke_->MoveTo(startImage_.x, startImage_.y);
        }
        action_ = id == "airbrush" ? Action::Airbrush : Action::Stroke;
        lastDab_ = now_;
        return true;
    }
    if (id == "retouch") {
        d.BeginEdit();
        retouch_ = std::make_unique<doc::RetouchStroke>(d, ReadBrush(), doc::RetouchMode(std::clamp(ReadSelect("opt-retouch", 0), 0, doc::kRetouchModeCount - 1)),
            doc::Rgba::FromRgb(host_.foreground()), ReadCheck("opt-merged", false));
        strokeName_ = tool.name;
        if (shift && strokeEndImage_ == image) {
            retouch_->MoveTo(strokeEnd_.x, strokeEnd_.y);
            retouch_->LineTo(startImage_.x, startImage_.y);
        } else {
            retouch_->MoveTo(startImage_.x, startImage_.y);
        }
        action_ = Action::Stroke;
        return true;
    }
    host_.status(std::format("The {} tool is not available yet.", tool.name));
    return true;
}

bool CanvasController::OnDoubleClick(Rml::Event& event, Rml::Vector2f mouse)
{
    Rml::Element* target = event.GetTargetElement();
    if (!target->IsClassSet("canvas") && !target->IsClassSet("viewport"))
        return false;
    WindowManager::Image* image = windows_.FindByElement(target);
    if (!image)
        return false;
    const std::string id = tools_.Current().id;
    if (id == "freehand" && pointsImage_ == image && points_.size() >= 4) {
        // The double click added two points at the end; drop the duplicates and close the shape.
        std::vector<doc::PointF> poly = points_;
        poly.resize(poly.size() - 2);
        points_.clear();
        target_ = image;
        if (poly.size() >= 3)
            CommitSelection(poly, ReadCheck("opt-aa", false), ReadNum("opt-feather", 0));
        return true;
    }
    if (id == "crop" && cropImage_ == image && !crop_.Empty()) {
        const Rml::Vector2f p = windows_.ToImage(image, mouse);
        if (crop_.Contains(int(p.x), int(p.y))) {
            ApplyCrop();
            return true;
        }
    }
    return false;
}

void CanvasController::OnMouseMove(Rml::Vector2f mouse)
{
    mouse_ = mouse;
    if (action_ == Action::None)
        UpdateHoverCursor(mouse);
    // Point-to-point selections: the last point follows the mouse between clicks.
    if (action_ == Action::None && pointsImage_ && !points_.empty() && tools_.Current().kind == ToolKind::Freehand) {
        const Rml::Vector2f ip = windows_.ToImage(pointsImage_, mouse);
        points_.back() = {ip.x, ip.y};
        return;
    }
    if (action_ == Action::None)
        return;
    if (action_ == Action::OverviewPan) {
        PanOverview(mouse);
        return;
    }
    if (!target_)
        return;
    const Rml::Vector2f ip = windows_.ToImage(target_, mouse);
    doc::Document& d = *target_->doc;
    auto clampX = [&](float v) { return std::clamp(v, 0.f, float(d.Width())); };
    auto clampY = [&](float v) { return std::clamp(v, 0.f, float(d.Height())); };
    switch (action_) {
    case Action::Pan: {
        Rml::Element* vp = windows_.Viewport(target_);
        vp->SetScrollLeft(startScroll_.x - (mouse.x - startMouse_.x));
        vp->SetScrollTop(startScroll_.y - (mouse.y - startMouse_.y));
        break;
    }
    case Action::Select: {
        // Snap the drag to whole pixels, like PSP's marquee.
        const doc::PointF a{std::round(clampX(startImage_.x)), std::round(clampY(startImage_.y))};
        const doc::PointF b{std::round(clampX(ip.x)), std::round(clampY(ip.y))};
        points_ = doc::ShapeOutline(doc::SelectionShape(ReadSelect("opt-seltype", 0)), a, b);
        host_.status(std::format("Selection: ({}, {}) - ({}, {}) = {} x {}", int(std::min(a.x, b.x)), int(std::min(a.y, b.y)),
            int(std::max(a.x, b.x)), int(std::max(a.y, b.y)), int(std::fabs(b.x - a.x)), int(std::fabs(b.y - a.y))));
        break;
    }
    case Action::Freehand:
        if (std::hypot(ip.x - points_.back().x, ip.y - points_.back().y) * target_->zoom >= 2)
            points_.push_back({ip.x, ip.y});
        break;
    case Action::Move: {
        const int dx = int(std::lround(ip.x - startImage_.x)), dy = int(std::lround(ip.y - startImage_.y));
        const int ldx = int(std::lround(lastImage_.x - startImage_.x)), ldy = int(std::lround(lastImage_.y - startImage_.y));
        if (dx != ldx || dy != ldy) {
            d.ShiftLayer(moveLayer_, moveFrom_, dx, dy);
            if (!moveMaskFrom_.empty())
                d.ShiftSelection(moveMaskFrom_, dx, dy);
            host_.status(std::format("Move: {}, {}", dx, dy));
        }
        break;
    }
    case Action::CropDraw: {
        const int x0 = int(std::lround(clampX(std::min(startImage_.x, ip.x)))), y0 = int(std::lround(clampY(std::min(startImage_.y, ip.y))));
        const int x1 = int(std::lround(clampX(std::max(startImage_.x, ip.x)))), y1 = int(std::lround(clampY(std::max(startImage_.y, ip.y))));
        crop_ = {x0, y0, x1, y1};
        UpdateCropOptions();
        break;
    }
    case Action::CropMove: {
        const int dx = std::clamp(int(std::lround(ip.x - startImage_.x)), -cropFrom_.x0, d.Width() - cropFrom_.x1);
        const int dy = std::clamp(int(std::lround(ip.y - startImage_.y)), -cropFrom_.y0, d.Height() - cropFrom_.y1);
        crop_ = {cropFrom_.x0 + dx, cropFrom_.y0 + dy, cropFrom_.x1 + dx, cropFrom_.y1 + dy};
        UpdateCropOptions();
        break;
    }
    case Action::Dropper:
        PickColor(mouse, rightButton_);
        break;
    case Action::Stroke:
    case Action::Airbrush:
        if (stroke_)
            stroke_->LineTo(ip.x, ip.y);
        if (retouch_)
            retouch_->LineTo(ip.x, ip.y);
        break;
    default:
        break;
    }
    lastMouse_ = mouse;
    lastImage_ = ip;
}

void CanvasController::OnMouseUp()
{
    if ((stroke_ || retouch_) && target_) {
        strokeEndImage_ = target_;
        strokeEnd_ = lastImage_;
        target_->doc->EndEdit(strokeName_, stroke_ ? stroke_->Changed() : retouch_->Changed());
        stroke_.reset();
        retouch_.reset();
        host_.documentChanged();
    }
    const float dragged = std::hypot(lastMouse_.x - startMouse_.x, lastMouse_.y - startMouse_.y);
    if (action_ == Action::Select && target_) {
        std::vector<doc::PointF> poly = points_;
        points_.clear();
        pointsImage_ = nullptr;
        if (dragged < kClickTolerance || poly.size() < 3) {
            // A click without a drag clears the selection (in replace mode).
            if (combine_ == doc::Combine::Replace && (target_->doc->HasSelection() || target_->doc->FloatingIndex() >= 0))
                CommitMask(doc::Mask(size_t(target_->doc->Width()) * target_->doc->Height(), 0), 0, "Select None");
        } else {
            CommitSelection(poly, ReadCheck("opt-aa", false), ReadNum("opt-feather", 0));
        }
    }
    if (action_ == Action::Freehand && target_) {
        std::vector<doc::PointF> poly = points_;
        points_.clear();
        pointsImage_ = nullptr;
        if (poly.size() >= 3 && dragged >= kClickTolerance)
            CommitSelection(poly, ReadCheck("opt-aa", false), ReadNum("opt-feather", 0));
        else if (combine_ == doc::Combine::Replace && (target_->doc->HasSelection() || target_->doc->FloatingIndex() >= 0))
            CommitMask(doc::Mask(size_t(target_->doc->Width()) * target_->doc->Height(), 0), 0, "Select None");
    }
    if (action_ == Action::Move) {
        moveFrom_.clear();
        moveMaskFrom_.clear();
        moveLayer_ = -1;
        host_.documentChanged();
    }
    if ((action_ == Action::CropDraw || action_ == Action::CropMove) && crop_.Empty())
        cropImage_ = nullptr;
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

void CanvasController::ApplyCrop()
{
    if (!cropImage_ || crop_.Empty())
        return;
    doc::Document& d = *cropImage_->doc;
    d.PushCanvasUndo("Crop");
    d.Crop(crop_);
    crop_ = {};
    cropImage_ = nullptr;
    host_.documentChanged();
}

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
