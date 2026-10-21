#include "ui/CanvasController.hpp"

#include "gfx/ShapeLibrary.hpp"
#include "gfx/SvgDraw.hpp"
#include "gfx/SvgTree.hpp"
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
#include <cstdio>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

constexpr double kAirbrushMaxStep = 0.1; // longest stretch of time one airbrush spray covers (after a stall)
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
    // Deform handles may lie outside the image (still inside the window).
    if (deform_.image == image)
        DrawDeform(vg, r, image->zoom);
    // The preset shape being dragged out, as it will be drawn.
    if (action_ == Action::Shape && target_ == image) {
        const std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)", ShapeMarkup(true));
        std::string error;
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x, r.y, image->doc->Width() * image->zoom, image->doc->Height() * image->zoom);
        nvgTranslate(vg, r.x, r.y);
        nvgScale(vg, image->zoom, image->zoom);
        DrawSvg(vg, svg, float(image->doc->Width()), float(image->doc->Height()), error);
        nvgRestore(vg);
    }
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
        tube_.reset();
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
    if (deform_.image == image)
        deform_ = {};
    if (cloneImage_ == image)
        cloneImage_ = nullptr;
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
    if (deform_.image) {
        CancelDeform();
        return true;
    }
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
    if (tools_.Current().kind != ToolKind::Deform)
        ApplyDeform();
    else if (WindowManager::Image* image = windows_.Active(); image && !deform_.image && !image->doc->Current().background) {
        // As in PSP, the handles appear as soon as the tool is chosen.
        BeginDeform(image);
    }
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

    // HTML and vector layers' pixels come from their markup: no painting on them.
    static const char* const kPixelTools[] = {"deform", "mover", "paintbrush", "clone", "replacer", "retouch", "scratch", "eraser", "tube",
        "airbrush", "fill"};
    if (d.Current().kind != doc::LayerKind::Raster && std::find(std::begin(kPixelTools), std::end(kPixelTools), id) != std::end(kPixelTools)) {
        host_.status(d.Current().kind == doc::LayerKind::Vector
                ? "This is a vector layer: change it in SVG Edit, or use Layers > Convert to Raster Layer to paint on it."
                : "This is an HTML layer: change it in Html Edit, or use Layers > Convert to Raster Layer to paint on it.");
        return true;
    }

    if (id == "shapes") {
        // Preset Shapes: drag a box from corner to corner (Shift keeps it square).
        shapeEnd_ = {startImage_.x, startImage_.y};
        shapeSquare_ = shift;
        action_ = Action::Shape;
        return true;
    }
    if (id == "deform") {
        // Handles may lie outside the image, over the grey around it.
        if (deform_.image && deform_.image != image)
            ApplyDeform();
        if (!deform_.image && !BeginDeform(image))
            return true;
        const Rml::Vector2f ip = windows_.ToImage(image, mouse);
        deform_.handle = DeformHandleAt(ip, image->zoom);
        if (deform_.handle < 0)
            return true;
        deform_.shift = event.GetParameter<int>("shift_key", 0) != 0;
        deform_.ctrl = event.GetParameter<int>("ctrl_key", 0) != 0;
        deform_.startQuad = deform_.quad;
        deform_.startPivot = deform_.pivot;
        deform_.startAngle = deform_.angle;
        deform_.grabAngle = std::atan2(ip.y - deform_.pivot.y, ip.x - deform_.pivot.x);
        action_ = Action::Deform;
        return true;
    }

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
    if (id == "clone") {
        if (rightButton_) {
            // The right button sets the source (it may be in another image).
            cloneImage_ = image;
            cloneSource_ = startImage_;
            cloneHasOffset_ = false;
            host_.status(std::format("Clone source set at {}, {}.", int(startImage_.x), int(startImage_.y)));
            return true;
        }
        if (!cloneImage_) { // cleared when its image closes
            host_.status("Right click to set the clone source first.");
            return true;
        }
        // Aligned: the first stroke's offset is kept; Non-Aligned: each stroke starts at the source.
        if (!cloneHasOffset_ || ReadSelect("opt-clonemode", 0) == 1) {
            cloneOffset_ = {cloneSource_.x - startImage_.x, cloneSource_.y - startImage_.y};
            cloneHasOffset_ = true;
        }
        d.BeginEdit();
        stroke_ = std::make_unique<doc::Stroke>(d, ReadBrush(), doc::BrushMode::Paint, doc::Rgba{0, 0, 0, 255});
        stroke_->SetSource(std::make_shared<doc::CloneSource>(*cloneImage_->doc, int(std::lround(cloneOffset_.x)), int(std::lround(cloneOffset_.y)),
            ReadCheck("opt-merged", false)));
        stroke_->SetTexture(host_.texture(false));
        strokeName_ = tool.name;
        stroke_->MoveTo(startImage_.x, startImage_.y);
        action_ = Action::Stroke;
        return true;
    }
    if (id == "replacer") {
        // Left: the background colour becomes the foreground colour; right: the other way round.
        const unsigned target = rightButton_ ? host_.foreground() : host_.background();
        const unsigned paint = rightButton_ ? host_.background() : host_.foreground();
        doc::BrushSettings brush = ReadBrush();
        brush.hardness = 100;
        brush.opacity = 100;
        brush.buildUp = true;
        d.BeginEdit();
        stroke_ = std::make_unique<doc::Stroke>(d, brush, doc::BrushMode::Replace, doc::Rgba::FromRgb(paint));
        stroke_->SetReplace(doc::Rgba::FromRgb(target), ReadNum("opt-tolerance", 20));
        strokeName_ = tool.name;
        stroke_->MoveTo(startImage_.x, startImage_.y);
        action_ = Action::Stroke;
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
        if (id == "airbrush") {
            // The airbrush sprays over time from here on (Update); Shift+click first sprays a straight pass
            // from the end of the previous stroke, at an even hand speed of 400 pixels a second.
            sprayRate_ = ReadNum("opt-rate", 30);
            if (shift && strokeEndImage_ == image)
                stroke_->Spray(strokeEnd_.x, strokeEnd_.y, startImage_.x, startImage_.y,
                    std::hypot(startImage_.x - strokeEnd_.x, startImage_.y - strokeEnd_.y) / 400.0, sprayRate_);
            sprayAt_ = {startImage_.x, startImage_.y};
            action_ = Action::Airbrush;
            lastDab_ = now_;
            return true;
        }
        if (shift && strokeEndImage_ == image) {
            // Shift+click: a straight line from the end of the previous stroke, as in PSP.
            stroke_->MoveTo(strokeEnd_.x, strokeEnd_.y);
            stroke_->LineTo(startImage_.x, startImage_.y);
        } else {
            stroke_->MoveTo(startImage_.x, startImage_.y);
        }
        action_ = Action::Stroke;
        return true;
    }
    if (id == "tube") {
        std::string name;
        if (Rml::Element* box = doc_->GetElementById("opt-tube"))
            name = box->GetAttribute<Rml::String>("value", "");
        const doc::Tube* tube = name.empty() ? nullptr : host_.tube(name);
        if (!tube || tube->sheet.Empty()) {
            host_.status("No picture tube: add tubes to resources/tubes.");
            return true;
        }
        d.BeginEdit();
        tube_ = std::make_unique<doc::TubeStroke>(d, *tube, ReadNum("opt-scale", 100), ReadNum("opt-step", tube->step),
            doc::TubePlacement(std::clamp(ReadSelect("opt-place", 0), 0, 1)), doc::TubeSelection(std::clamp(ReadSelect("opt-selmode", 0), 0, 4)),
            unsigned(now_ * 1000), doc::Rgba::FromRgb(rightButton_ ? host_.background() : host_.foreground()));
        strokeName_ = tool.name;
        tube_->MoveTo(startImage_.x, startImage_.y, now_);
        action_ = Action::Stroke;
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
    case Action::Deform:
        DragDeform(ip);
        break;
    case Action::Shape: {
        shapeEnd_ = {ip.x, ip.y};
        if (shapeSquare_) {
            const float side = std::max(std::fabs(ip.x - startImage_.x), std::fabs(ip.y - startImage_.y));
            shapeEnd_ = {startImage_.x + (ip.x < startImage_.x ? -side : side), startImage_.y + (ip.y < startImage_.y ? -side : side)};
        }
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
    case Action::Airbrush:
        break; // sprays once a frame (Update), along the way the mouse went since the last frame
    case Action::Stroke:
        if (stroke_)
            stroke_->LineTo(ip.x, ip.y);
        if (retouch_)
            retouch_->LineTo(ip.x, ip.y);
        if (tube_)
            tube_->LineTo(ip.x, ip.y, now_);
        break;
    default:
        break;
    }
    lastMouse_ = mouse;
    lastImage_ = ip;
}

void CanvasController::OnMouseUp()
{
    if ((stroke_ || retouch_ || tube_) && target_) {
        strokeEndImage_ = target_;
        strokeEnd_ = lastImage_;
        target_->doc->EndEdit(strokeName_, stroke_ ? stroke_->Changed() : retouch_ ? retouch_->Changed() : tube_->Changed());
        stroke_.reset();
        retouch_.reset();
        tube_.reset();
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
    if (action_ == Action::Shape && target_)
        CommitShape();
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

void CanvasController::SprayTo(doc::PointF to)
{
    if (!stroke_)
        return;
    const double seconds = std::min(now_ - lastDab_, kAirbrushMaxStep);
    stroke_->Spray(sprayAt_.x, sprayAt_.y, to.x, to.y, seconds, sprayRate_);
    sprayAt_ = to;
    lastDab_ = now_;
}

// ---- Preset Shapes --------------------------------------------------------------------

std::string CanvasController::ShapeMarkup(bool forPreview) const
{
    std::string name;
    if (Rml::Element* box = doc_->GetElementById("opt-shape"))
        name = box->GetAttribute<Rml::String>("value", "");
    const PresetShape* shape = host_.shape ? host_.shape(name) : nullptr;
    if (!shape)
        return {};
    // The foreground style outlines, the background style fills; a null style draws no outline or no fill.
    ShapeStyle style;
    style.retain = ReadCheck("opt-retain", true);
    style.antialias = ReadCheck("opt-aa", true);
    style.strokeWidth = float(ReadNum("opt-width", 1));
    style.stroke = host_.nullStyle(false) ? "none" : std::format("#{:06x}", host_.foreground() & 0xFFFFFF);
    style.fill = host_.nullStyle(true) ? "none" : std::format("#{:06x}", host_.background() & 0xFFFFFF);
    (void)forPreview;
    return ShapeElement(*shape, startImage_.x, startImage_.y, shapeEnd_.x, shapeEnd_.y, style, "shape");
}

void CanvasController::CommitShape()
{
    doc::Document& d = *target_->doc;
    if (std::fabs(shapeEnd_.x - startImage_.x) < 1 || std::fabs(shapeEnd_.y - startImage_.y) < 1)
        return; // a click, no box
    std::string name;
    if (Rml::Element* box = doc_->GetElementById("opt-shape"))
        name = box->GetAttribute<Rml::String>("value", "");
    const PresetShape* shape = host_.shape ? host_.shape(name) : nullptr;
    if (!shape) {
        host_.status("No preset shape: add SVG files to resources/shapes.");
        return;
    }
    const int w = d.Width(), h = d.Height();
    if (ReadCheck("opt-vector", true)) {
        // Create as vector: into the current vector layer, or a new one above the current layer.
        d.PushStructureUndo("Preset Shapes");
        if (d.Current().kind != doc::LayerKind::Vector) {
            int n = 1;
            auto taken = [&](const std::string& nm) {
                return std::any_of(d.Layers().begin(), d.Layers().end(), [&](const doc::Layer& l) { return l.name == nm; });
            };
            while (taken("Vector" + std::to_string(n)))
                ++n;
            const int index = d.AddLayer("Vector" + std::to_string(n));
            doc::Layer& layer = d.Layers()[size_t(index)];
            layer.kind = doc::LayerKind::Vector;
            layer.markup = "<svg xmlns=\"http://www.w3.org/2000/svg\">\n</svg>\n";
        }
        doc::Layer& layer = d.Current();
        // The box in the layer's own SVG units (it may have a viewBox).
        float sx = 1, sy = 1, ox = 0, oy = 0;
        SvgUnitsOnImage(layer.markup, float(w), float(h), sx, sy, ox, oy);
        ShapeStyle style;
        style.retain = ReadCheck("opt-retain", true);
        style.antialias = ReadCheck("opt-aa", true);
        style.strokeWidth = float(ReadNum("opt-width", 1)) / std::max(0.001f, (sx + sy) / 2);
        style.stroke = host_.nullStyle(false) ? "none" : std::format("#{:06x}", host_.foreground() & 0xFFFFFF);
        style.fill = host_.nullStyle(true) ? "none" : std::format("#{:06x}", host_.background() & 0xFFFFFF);
        std::string id = shape->name;
        std::replace(id.begin(), id.end(), ' ', '_');
        id = UniqueSvgId(layer.markup, id);
        const std::string element = ShapeElement(*shape, (startImage_.x - ox) / sx, (startImage_.y - oy) / sy, (shapeEnd_.x - ox) / sx,
            (shapeEnd_.y - oy) / sy, style, id);
        std::string path;
        if (AppendSvgObject(layer.markup, element, path))
            layer.selectedObject = path;
        d.modified = true;
        host_.documentChanged();
        return;
    }
    // As pixels, on a raster layer.
    if (d.Current().kind != doc::LayerKind::Raster) {
        host_.status("Shapes drawn as pixels need a raster layer (or tick Create as vector).");
        return;
    }
    std::vector<doc::Rgba> px;
    const std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)", ShapeMarkup(false));
    if (!host_.rasterizeSvg || !host_.rasterizeSvg(svg, w, h, px))
        return;
    const bool aa = ReadCheck("opt-aa", true);
    d.BeginEdit();
    doc::Layer& layer = d.Current();
    const doc::IRect area = d.EditArea();
    doc::IRect changed;
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            const doc::Rgba s = px[size_t(y) * w + x];
            float k = (aa ? s.a / 255.f : (s.a >= 128 ? 1.f : 0.f)) * d.SelectionAt(x, y) / 255.f;
            if (k <= 0)
                continue;
            doc::Rgba& p = layer.px[size_t(y) * w + x];
            if (layer.lockAlpha) {
                // Lock transparency: only the colour of what is there changes.
                if (p.a == 0)
                    continue;
                auto mix = [k](uint8_t src, uint8_t dst) { return uint8_t(std::lround(dst + (src - dst) * k)); };
                p = {mix(s.r, p.r), mix(s.g, p.g), mix(s.b, p.b), p.a};
            } else {
                // The shape over the layer (the Background layer stays opaque).
                const float da = p.a / 255.f, oa = k + da * (1 - k);
                auto mix = [&](uint8_t src, uint8_t dst) { return uint8_t(std::clamp(std::lround((src * k + dst * da * (1 - k)) / oa), 0L, 255L)); };
                p = {mix(s.r, p.r), mix(s.g, p.g), mix(s.b, p.b), layer.background ? uint8_t(255) : uint8_t(std::lround(oa * 255))};
            }
            changed = changed.Union({x, y, x + 1, y + 1});
        }
    d.EndEdit("Preset Shapes", changed);
    host_.documentChanged();
}

void CanvasController::Update(double now)
{
    now_ = now;
    // The airbrush sprays every frame while the button is held, moving or not: the frame's time spread along
    // the way the mouse went, so a fast pass leaves less paint than a slow one.
    if (action_ == Action::Airbrush && stroke_ && target_) {
        const Rml::Vector2f ip = windows_.ToImage(target_, lastMouse_);
        SprayTo({ip.x, ip.y});
    }
}

// ---- commands --------------------------------------------------------------

// ---- Deform tool ----------------------------------------------------------------

bool CanvasController::BeginDeform(WindowManager::Image* image)
{
    doc::Document& d = *image->doc;
    doc::Layer& layer = d.Current();
    if (layer.background) {
        // As in PSP, the Background layer cannot be deformed.
        host_.status("The Deform tool works on layers: promote the background to a layer first (Layers > Promote to Layer).");
        return false;
    }
    d.BeginEdit();
    deform_ = {};
    deform_.image = image;
    deform_.layer = d.CurrentIndex();
    deform_.original = layer.px;
    deform_.from = doc::ContentBounds(layer.px, d.Width(), d.Height());
    deform_.cleared = layer.px;
    for (int y = deform_.from.y0; y < deform_.from.y1; ++y)
        for (int x = deform_.from.x0; x < deform_.from.x1; ++x)
            deform_.cleared[size_t(y) * d.Width() + x] = {0, 0, 0, 0};
    deform_.quad = doc::QuadFromRect(deform_.from);
    deform_.pivot = {(deform_.from.x0 + deform_.from.x1) / 2.f, (deform_.from.y0 + deform_.from.y1) / 2.f};
    deform_.drawn = deform_.from;
    return true;
}

void CanvasController::RenderDeform()
{
    if (!deform_.image)
        return;
    doc::Document& d = *deform_.image->doc;
    if (deform_.layer >= d.LayerCount())
        return;
    doc::Layer& layer = d.Layers()[size_t(deform_.layer)];
    float x0 = deform_.quad[0].x, x1 = x0, y0 = deform_.quad[0].y, y1 = y0;
    for (const doc::PointF& q : deform_.quad) {
        x0 = std::min(x0, q.x);
        x1 = std::max(x1, q.x);
        y0 = std::min(y0, q.y);
        y1 = std::max(y1, q.y);
    }
    const doc::IRect now = doc::IRect{int(std::floor(x0)) - 1, int(std::floor(y0)) - 1, int(std::ceil(x1)) + 2, int(std::ceil(y1)) + 2}.Intersect(d.Bounds());
    const doc::IRect area = now.Union(deform_.drawn).Intersect(d.Bounds());
    // Put back the layer without the content, then draw the content onto the quad.
    for (int y = area.y0; y < area.y1; ++y)
        std::copy_n(&deform_.cleared[size_t(y) * d.Width() + area.x0], area.W(), &layer.px[size_t(y) * d.Width() + area.x0]);
    doc::WarpInto(deform_.original, d.Width(), d.Height(), deform_.from, deform_.quad, layer.px, area);
    deform_.drawn = now;
    deform_.touched = deform_.touched.Union(area);
    d.Invalidate(area);
}

int CanvasController::DeformHandleAt(Rml::Vector2f ip, float zoom) const
{
    const float tol = 5.f / zoom;
    auto near = [&](doc::PointF p) { return std::abs(ip.x - p.x) <= tol && std::abs(ip.y - p.y) <= tol; };
    const doc::Quad& q = deform_.quad;
    const doc::PointF rot{deform_.pivot.x + std::cos(deform_.angle) * 50.f / zoom, deform_.pivot.y + std::sin(deform_.angle) * 50.f / zoom};
    if (near(rot))
        return 9;
    for (int i = 0; i < 4; ++i)
        if (near(q[size_t(i)]))
            return i;
    for (int i = 0; i < 4; ++i) {
        const doc::PointF a = q[size_t(i)], b = q[size_t((i + 1) % 4)];
        if (near({(a.x + b.x) / 2, (a.y + b.y) / 2}))
            return 4 + i;
    }
    if (near(deform_.pivot))
        return 10;
    // Inside the quad (crossing test): move.
    bool inside = false;
    for (int i = 0, j = 3; i < 4; j = i++) {
        const doc::PointF a = q[size_t(i)], b = q[size_t(j)];
        if ((a.y > ip.y) != (b.y > ip.y) && ip.x < (b.x - a.x) * (ip.y - a.y) / (b.y - a.y) + a.x)
            inside = !inside;
    }
    return inside ? 8 : -1;
}

void CanvasController::DragDeform(Rml::Vector2f ip)
{
    const doc::Quad& sq = deform_.startQuad;
    doc::Quad q = sq;
    const float dx = ip.x - startImage_.x, dy = ip.y - startImage_.y;
    // The box's own axes: U along the top edge, V down the left edge; a movement split into those.
    const doc::PointF U{sq[1].x - sq[0].x, sq[1].y - sq[0].y}, V{sq[3].x - sq[0].x, sq[3].y - sq[0].y};
    const float det = U.x * V.y - U.y * V.x;
    auto split = [&](float mx, float my, float& a, float& b) {
        if (std::abs(det) < 1e-6f) {
            a = b = 0;
            return;
        }
        a = (mx * V.y - my * V.x) / det;
        b = (U.x * my - U.y * mx) / det;
    };
    auto add = [](doc::PointF p, doc::PointF v, float k) { return doc::PointF{p.x + v.x * k, p.y + v.y * k}; };
    const int h = deform_.handle;
    if (h == 8) { // move
        for (doc::PointF& p : q)
            p = {p.x + dx, p.y + dy};
        deform_.pivot = {deform_.startPivot.x + dx, deform_.startPivot.y + dy};
    } else if (h == 10) { // pivot
        deform_.pivot = {deform_.startPivot.x + dx, deform_.startPivot.y + dy};
        return;
    } else if (h == 9) { // rotate about the pivot
        const float a = std::atan2(ip.y - deform_.pivot.y, ip.x - deform_.pivot.x) - deform_.grabAngle;
        const float c = std::cos(a), sn = std::sin(a);
        for (doc::PointF& p : q) {
            const float px = p.x - deform_.pivot.x, py = p.y - deform_.pivot.y;
            p = {deform_.pivot.x + c * px - sn * py, deform_.pivot.y + sn * px + c * py};
        }
        deform_.angle = deform_.startAngle + a;
    } else if (h >= 0 && h < 4) {
        float a, b;
        split(dx, dy, a, b);
        if (deform_.shift) { // free distort: only this corner
            q[size_t(h)] = {sq[size_t(h)].x + dx, sq[size_t(h)].y + dy};
        } else if (deform_.ctrl) {
            // Perspective: slide the corner along one edge and its neighbour on that edge the other way.
            const bool alongV = std::abs(b) * std::hypot(V.x, V.y) >= std::abs(a) * std::hypot(U.x, U.y);
            const int partner = alongV ? (h == 0 ? 3 : h == 1 ? 2 : h == 2 ? 1 : 0) : (h == 0 ? 1 : h == 1 ? 0 : h == 2 ? 3 : 2);
            const doc::PointF axis = alongV ? V : U;
            const float k = alongV ? b : a;
            q[size_t(h)] = add(sq[size_t(h)], axis, k);
            q[size_t(partner)] = add(sq[size_t(partner)], axis, -k);
        } else {
            // Scale from the opposite corner along the box's axes.
            const bool left = h == 0 || h == 3, top = h == 0 || h == 1;
            const float au = left ? -a : a, bv = top ? -b : b;
            for (int k = 0; k < 4; ++k) {
                doc::PointF p = sq[size_t(k)];
                const bool kl = k == 0 || k == 3, kt = k == 0 || k == 1;
                if (kl == left)
                    p = add(p, U, left ? -au : au);
                if (kt == top)
                    p = add(p, V, top ? -bv : bv);
                q[size_t(k)] = p;
            }
        }
    } else if (h >= 4 && h < 8) {
        const int e = h - 4; // 0 top, 1 right, 2 bottom, 3 left
        const int c0 = e, c1 = (e + 1) % 4;
        float a, b;
        split(dx, dy, a, b);
        const bool horizontalEdge = e == 0 || e == 2;
        if (deform_.shift) { // skew: the edge slides along itself
            const doc::PointF axis = horizontalEdge ? U : V;
            const float k = horizontalEdge ? a : b;
            q[size_t(c0)] = add(sq[size_t(c0)], axis, k);
            q[size_t(c1)] = add(sq[size_t(c1)], axis, k);
        } else { // scale: the edge moves across
            const doc::PointF axis = horizontalEdge ? V : U;
            const float k = horizontalEdge ? b : a;
            q[size_t(c0)] = add(sq[size_t(c0)], axis, k);
            q[size_t(c1)] = add(sq[size_t(c1)], axis, k);
        }
    } else {
        return;
    }
    deform_.quad = q;
    if (h != 9 && h != 8) {
        // Keep the pivot in the middle of the box after scaling or distorting.
        deform_.pivot = {(q[0].x + q[1].x + q[2].x + q[3].x) / 4, (q[0].y + q[1].y + q[2].y + q[3].y) / 4};
    }
    RenderDeform();
}

void CanvasController::DrawDeform(NVGcontext* vg, const Rect& r, float zoom)
{
    auto screen = [&](doc::PointF p) { return doc::PointF{r.x + p.x * zoom, r.y + p.y * zoom}; };
    const doc::Quad& q = deform_.quad;
    nvgBeginPath(vg);
    for (int i = 0; i < 4; ++i) {
        const doc::PointF p = screen(q[size_t(i)]);
        if (i == 0)
            nvgMoveTo(vg, std::floor(p.x) + .5f, std::floor(p.y) + .5f);
        else
            nvgLineTo(vg, std::floor(p.x) + .5f, std::floor(p.y) + .5f);
    }
    nvgClosePath(vg);
    const doc::PointF pv = screen(deform_.pivot);
    const doc::PointF rh{pv.x + std::cos(deform_.angle) * 50.f, pv.y + std::sin(deform_.angle) * 50.f};
    nvgMoveTo(vg, std::floor(pv.x) + .5f, std::floor(pv.y) + .5f);
    nvgLineTo(vg, std::floor(rh.x) + .5f, std::floor(rh.y) + .5f);
    nvgStrokeColor(vg, nvgRGB(0, 0, 0));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
    // Small hollow squares, as in PSP: corners, edge middles, the pivot and the rotation handle.
    nvgBeginPath(vg);
    auto handle = [&](doc::PointF p) { nvgRect(vg, std::floor(p.x) - 2.5f, std::floor(p.y) - 2.5f, 6, 6); };
    for (int i = 0; i < 4; ++i) {
        const doc::PointF a = q[size_t(i)], b = q[size_t((i + 1) % 4)];
        handle(screen(a));
        handle(screen({(a.x + b.x) / 2, (a.y + b.y) / 2}));
    }
    handle(pv);
    handle(rh);
    nvgFillColor(vg, nvgRGB(255, 255, 255));
    nvgFill(vg);
    nvgStroke(vg);
}

void CanvasController::ApplyDeform()
{
    if (!deform_.image)
        return;
    doc::Document& d = *deform_.image->doc;
    const doc::Quad start = doc::QuadFromRect(deform_.from);
    bool moved = false;
    for (size_t i = 0; i < 4; ++i)
        moved = moved || deform_.quad[i].x != start[i].x || deform_.quad[i].y != start[i].y;
    if (moved && !deform_.touched.Empty()) {
        d.EndEdit("Deform", deform_.touched);
    } else if (deform_.layer < d.LayerCount()) {
        // Nothing was deformed: leave no undo step.
        d.Layers()[size_t(deform_.layer)].px = deform_.original;
        d.Invalidate(deform_.touched.Empty() ? deform_.from : deform_.touched);
    }
    deform_ = {};
    action_ = Action::None;
    host_.documentChanged();
}

void CanvasController::CancelDeform()
{
    if (!deform_.image)
        return;
    doc::Document& d = *deform_.image->doc;
    if (deform_.layer < d.LayerCount()) {
        d.Layers()[size_t(deform_.layer)].px = deform_.original;
        d.Invalidate(d.Bounds());
    }
    deform_ = {};
    action_ = Action::None;
    host_.documentChanged();
}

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
    if (deform_.image) { // undo while deforming drops the deformation
        CancelDeform();
        return;
    }
    if (WindowManager::Image* im = windows_.Active(); im && im->doc->CanUndo() && !Busy()) {
        im->doc->Undo();
        host_.documentChanged();
    }
}

void CanvasController::Redo()
{
    ApplyDeform();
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
