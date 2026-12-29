// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/CanvasController.hpp"
#include "doc/Inpaint.hpp"
#include "gfx/GpuOilPaint.hpp"

#include "gfx/ShapeLibrary.hpp"
#include "gfx/SvgDraw.hpp"
#include "gfx/LineStyles.hpp"
#include "gfx/SvgTree.hpp"
#include "app/Config.hpp"
#include "doc/Filter.hpp"

#include "gfx/NvgRenderer.hpp"
#include "gfx/Painters.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <GLFW/glfw3.h>
#include <nanovgx.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <format>
#include <numbers>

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

constexpr double kAntsSteps = 12; // marching ants: steps a second

NVGpaint AntsPaint(NVGcontext* vg, double time)
{
    const float phase = float(int(time * kAntsSteps) % 8);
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
    antsDrawnAt_ = now_;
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
    antsDrawnAt_ = now_;
    nvgStrokePaint(vg, AntsPaint(vg, now_));
    nvgStrokeWidth(vg, 1);
    nvgStroke(vg);
}

void CanvasController::DrawCanvas(NVGcontext* vg, Rml::Element* el, const Rect& content)
{
    // On whole screen pixels: with the interface scaled, a layout position can fall between them, and 1:1 would
    // then show some image pixels twice.
    const float scale = UiScale();
    const Rect r{std::round(content.x * scale) / scale, std::round(content.y * scale) / scale, content.w, content.h};
    WindowManager::Image* image = windows_.FindByElement(el);
    if (!image)
        return;
    doc::Document& d = *image->doc;
    const std::vector<doc::Rgba>& px = d.Composite();
    // A Deform preview texture left from a Deform that has ended.
    if (deformTexture_ >= 0 && (!deform_.image || deform_.session != deformTextureSession_)) {
        nvgDeleteImage(vg, deformTexture_);
        deformTexture_ = -1;
    }

    // A different canvas size (crop, undo of a crop) needs new textures.
    if (image->texW != d.Width() || image->texH != d.Height()) {
        for (int* tex : {&image->texture, &image->smoothTexture, &image->wrapTexture}) {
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
    const bool smooth = WindowManager::ShownZoom(image->zoom) < 0.999f && Conf().Bool("canvas.smooth_zoom_out", true);
    int& wanted = smooth ? image->smoothTexture : image->texture;
    const doc::IRect dirty = d.TakeDisplayDirty();
    NVGparams* params = nvgInternalParams(vg);
    for (int tex : {image->texture, image->smoothTexture, image->wrapTexture})
        if (tex >= 0 && !dirty.Empty())
            params->renderUpdateTexture(params->userPtr, tex, dirty.x0, dirty.y0, dirty.W(), dirty.H(), bytes);
    if (wanted < 0)
        wanted = nvgCreateImageRGBA(vg, d.Width(), d.Height(), smooth ? 0 : NVG_IMAGE_NEAREST, bytes);
    const int texture = wanted;

    const float w = float(d.Width()) * image->zoom, h = float(d.Height()) * image->zoom;
    // Wrap Around Edit: the image repeated over the grey around it, as one repeating pattern.
    if (doc::Symmetry().wrap) {
        if (image->wrapTexture < 0)
            image->wrapTexture = nvgCreateImageRGBA(vg, d.Width(), d.Height(), NVG_IMAGE_REPEATX | NVG_IMAGE_REPEATY | (smooth ? 0 : NVG_IMAGE_NEAREST), bytes);
        if (Rml::Element* vp = windows_.Viewport(image)) {
            const Rml::Vector2f p = vp->GetAbsoluteOffset(Rml::BoxArea::Padding), s = vp->GetBox().GetSize(Rml::BoxArea::Padding);
            FillChecker(vg, p.x, p.y, s.x, s.y, float(std::max(1, Checker().size)), r.x, r.y);
            nvgBeginPath(vg);
            nvgRect(vg, p.x, p.y, s.x, s.y);
            nvgFillPaint(vg, nvgImagePattern(vg, r.x, r.y, w, h, 0, image->wrapTexture, 1));
            nvgFill(vg);
        }
    }
    // Transparency checkerboard (fixed 8 px squares on screen, as in PSP), one textured quad.
    FillChecker(vg, r.x, r.y, w, h, float(std::max(1, Checker().size)), r.x, r.y);

    nvgBeginPath(vg);
    nvgRect(vg, r.x, r.y, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, r.x, r.y, w, h, 0, texture, 1));
    nvgFill(vg);

    nvgSave(vg);
    nvgIntersectScissor(vg, r.x, r.y, w, h);
    const int floating = d.FloatingIndex();
    const bool floatAnts = floating >= 0 && d.Layers()[size_t(floating)].HasFloatContent();
    // While it is deformed, the floating selection's own ants would show where it was: the Deform box shows it.
    const bool deforming = deform_.image == image && deform_.floating;
    if (d.HasSelection() && !d.marqueeHidden && !floatAnts && !deforming) {
        Rect visible{r.x, r.y, w, h};
        if (Rml::Element* vp = windows_.Viewport(image)) {
            const Rml::Vector2f p = vp->GetAbsoluteOffset(Rml::BoxArea::Padding), s = vp->GetBox().GetSize(Rml::BoxArea::Padding);
            visible = visible.Intersect({p.x, p.y, s.x, s.y});
        }
        const float shown = WindowManager::ShownZoom(image->zoom);
        const int step = shown < 0.999f ? int(std::lround(1.f / shown)) : 1;
        DrawAnts(vg, r, image->zoom, d.SelectionOutline(step), visible);
    }
    DrawGridGuides(vg, image, r);
    // A floating selection: the ants around all of it, also where it reaches past the image's edges.
    if (floatDrag_ == image)
        DrawFloatDrag(vg, image, r); // the dragged floating selection, with a box instead of its ants
    else if (floatAnts && !d.marqueeHidden && !deforming) {
        const doc::Layer& f = d.Layers()[size_t(floating)];
        Rect visible{r.x + float(f.floatX) * image->zoom, r.y + float(f.floatY) * image->zoom, float(f.floatW) * image->zoom, float(f.floatH) * image->zoom};
        nvgSave(vg);
        nvgResetScissor(vg);
        if (Rml::Element* vp = windows_.Viewport(image)) {
            const Rml::Vector2f p = vp->GetAbsoluteOffset(Rml::BoxArea::Padding), s = vp->GetBox().GetSize(Rml::BoxArea::Padding);
            visible = visible.Intersect({p.x, p.y, s.x, s.y});
            nvgScissor(vg, p.x, p.y, s.x, s.y);
        }
        // The outline is traced inside its box; one pixel more each way lets the right and bottom edges show.
        visible = {visible.x - 1, visible.y - 1, visible.w + 2, visible.h + 2};
        DrawAnts(vg, {r.x + float(f.floatX) * image->zoom, r.y + float(f.floatY) * image->zoom, 0, 0}, image->zoom, d.FloatingOutline(), visible);
        nvgRestore(vg);
    }
    // Mirror Edit: the line strokes are mirrored across (dashed, to show on any picture).
    if (doc::Symmetry().mirror) {
        const float x = std::round(r.x + float(d.Width()) / 2 * image->zoom) + 0.5f;
        for (int pass = 0; pass < 2; ++pass)
            for (float y = r.y + (pass ? 6.f : 0.f); y < r.y + h; y += 12) {
                nvgBeginPath(vg);
                nvgMoveTo(vg, x, y);
                nvgLineTo(vg, x, std::min(r.y + h, y + 6));
                nvgStrokeColor(vg, pass ? nvgRGB(255, 255, 255) : nvgRGB(0, 120, 255));
                nvgStrokeWidth(vg, 1);
                nvgStroke(vg);
            }
    }
    if (pointsImage_ == image && !points_.empty())
        DrawAntsPolygon(vg, r, image->zoom, points_, action_ == Action::Select);
    if (action_ == Action::Scratch && target_ == image)
        DrawAntsPolygon(vg, r, image->zoom, ScratchOutline(), true);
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
    if (doc_->GetContext()->GetHoverElement() == el) {
        DrawCursor(vg, image, r);
    }
    nvgRestore(vg);
    // The chosen skin object's box and handles (the Skin Object tool).
    if (tools_.Current().kind == ToolKind::Skin)
        DrawSkinBox(vg, r, image);
    // Deform handles may lie outside the image (still inside the window).
    if (deform_.image == image)
        DrawDeform(vg, r, image->zoom);
    // The selected object's box: with the Object Selector, and with Draw once a line is drawn (as in PSP).
    if (tools_.Current().kind == ToolKind::Object || (tools_.Current().kind == ToolKind::Draw && !draw_.image && action_ != Action::Draw))
        DrawObject(vg, image, r);
    if (draw_.image == image)
        DrawLinePreview(vg, image, r);
    // Text being typed in the Text Entry dialog.
    if (textPreviewImage_ == image && !textPreview_.empty()) {
        const std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)", textPreview_);
        std::string error;
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x, r.y, image->doc->Width() * image->zoom, image->doc->Height() * image->zoom);
        nvgTranslate(vg, r.x, r.y);
        nvgScale(vg, image->zoom, image->zoom);
        DrawSvg(vg, svg, float(image->doc->Width()), float(image->doc->Height()), error);
        nvgRestore(vg);
    }
    // A vector object being dragged: drawn alone over the image (its layer is drawn without it meanwhile).
    if (action_ == Action::Object && object_.undo && target_ == image && object_.layer >= 0 && object_.layer < image->doc->LayerCount()) {
        const doc::Layer& l = image->doc->Layers()[size_t(object_.layer)];
        if (l.visible) {
            const std::string svg = SvgOnlyObject(l.markup, object_.path);
            std::string error;
            nvgSave(vg);
            nvgIntersectScissor(vg, r.x, r.y, image->doc->Width() * image->zoom, image->doc->Height() * image->zoom);
            nvgTranslate(vg, r.x, r.y);
            nvgScale(vg, image->zoom, image->zoom);
            nvgGlobalAlpha(vg, l.opacity);
            DrawSvg(vg, svg, float(image->doc->Width()), float(image->doc->Height()), error);
            nvgRestore(vg);
        }
    }
    // The preset shape being dragged out, as it will be drawn.
    if (action_ == Action::Shape && target_ == image) {
        std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)", ShapeMarkup(true));
        // Gradient and pattern styles as the shape will have them (without Retain style).
        if (!ReadCheck("opt-retain", true) && host_.styleSvg)
            host_.styleSvg(svg, image->doc->Width(), image->doc->Height(), "0", ReadCheck("opt-stroke", true));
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
    for (int* tex : {&image->texture, &image->smoothTexture, &image->wrapTexture}) {
        if (*tex >= 0 && vg)
            nvgDeleteImage(vg, *tex);
        *tex = -1;
    }
    if (target_ == image) {
        action_ = Action::None;
        stroke_.reset();
        retouch_.reset();
        tube_.reset();
        art_.reset();
        ink_.reset();
        oil_.reset();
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

std::string CanvasController::ReadValue(const char* id, const char* fallback) const
{
    Rml::Element* el = doc_->GetElementById(id);
    return el ? Attr(el, "value", fallback) : std::string(fallback);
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

void CanvasController::StartPasteFollow(WindowManager::Image* image, Rml::Vector2f mouse)
{
    EndPasteFollow();
    doc::Document& d = *image->doc;
    const int index = d.FloatingIndex();
    if (index < 0)
        return;
    moveLayer_ = index;
    pasteImage_ = image;
    pasteDx_ = pasteDy_ = 0;
    // The whole paste follows the mouse by its centre (it may be bigger than the image).
    if (const doc::Layer& f = d.Layers()[size_t(index)]; f.HasFloatContent()) {
        pasteCx_ = float(f.floatX) + float(f.floatW) / 2;
        pasteCy_ = float(f.floatY) + float(f.floatH) / 2;
        floatStartX_ = f.floatX;
        floatStartY_ = f.floatY;
        BeginFloatDrag(image, index);
    } else {
        moveFrom_ = d.Layers()[size_t(index)].px;
        moveMaskFrom_ = d.SelectionMask();
        moveMaskContent_ = d.SelectionBounds();
        moveContent_ = doc::ContentBounds(moveFrom_, d.Width(), d.Height());
        pasteCx_ = float(moveMaskContent_.x0 + moveMaskContent_.x1) / 2;
        pasteCy_ = float(moveMaskContent_.y0 + moveMaskContent_.y1) / 2;
    }
    host_.status("Move the pasted selection where it should go and click to place it. Esc takes it back.");
    // Already under the mouse when that is over the image.
    if (Rml::Element* hover = doc_->GetContext()->GetHoverElement(); hover && hover->IsClassSet("canvas") && windows_.FindByElement(hover) == image)
        FollowPaste(mouse);
}

void CanvasController::FollowPaste(Rml::Vector2f mouse)
{
    if (!pasteImage_ || moveLayer_ < 0 || moveLayer_ >= pasteImage_->doc->LayerCount())
        return;
    doc::Document& d = *pasteImage_->doc;
    const Rml::Vector2f ip = windows_.ToImage(pasteImage_, mouse);
    const int dx = int(std::lround(ip.x - pasteCx_)), dy = int(std::lround(ip.y - pasteCy_));
    if (dx == pasteDx_ && dy == pasteDy_)
        return;
    if (floatDrag_ == pasteImage_ && !dragLayerContent_ && floatDragLayer_ == moveLayer_) {
        floatDragX_ = floatStartX_ + dx, floatDragY_ = floatStartY_ + dy; // drawn there; put down when placed
    } else if (d.Layers()[size_t(moveLayer_)].HasFloatContent()) {
        d.PlaceFloating(moveLayer_, floatStartX_ + dx, floatStartY_ + dy);
    } else {
        d.MoveLayerContent(moveLayer_, moveFrom_, moveContent_, dx, dy, pasteDx_, pasteDy_);
        d.MoveSelectionContent(moveMaskFrom_, moveMaskContent_, dx, dy, pasteDx_, pasteDy_);
    }
    pasteDx_ = dx;
    pasteDy_ = dy;
}

void CanvasController::BeginFloatDrag(WindowManager::Image* image, int layer)
{
    doc::Document& d = *image->doc;
    if (layer < 0 || layer >= d.LayerCount() || !d.Layers()[size_t(layer)].HasFloatContent())
        return;
    const doc::Layer& f = d.Layers()[size_t(layer)];
    d.LiftFloating(layer);
    floatDrag_ = image;
    floatDragLayer_ = layer;
    floatDragX_ = f.floatX, floatDragY_ = f.floatY;
    floatTextureMade_ = false; // made at the next draw (with the GL context)
}

// Far enough to be off any image: content moved there has left it.
constexpr int kAway = 1 << 24;

void CanvasController::BeginLayerDrag(WindowManager::Image* image, int layer)
{
    doc::Document& d = *image->doc;
    if (layer < 0 || layer >= d.LayerCount() || moveContent_.Empty() || moveFrom_.size() != size_t(d.Width()) * d.Height())
        return;
    d.MoveLayerContent(layer, moveFrom_, moveContent_, kAway, kAway, 0, 0); // lifted off: its box empty
    floatDrag_ = image;
    floatDragLayer_ = layer;
    dragLayerContent_ = true;
    floatDragX_ = moveContent_.x0, floatDragY_ = moveContent_.y0;
    floatTextureMade_ = false;
}

void CanvasController::EndFloatDrag()
{
    if (!floatDrag_)
        return;
    doc::Document& d = *floatDrag_->doc;
    if (dragLayerContent_) {
        if (floatDragLayer_ >= 0 && floatDragLayer_ < d.LayerCount())
            d.MoveLayerContent(floatDragLayer_, moveFrom_, moveContent_, floatDragX_ - moveContent_.x0, floatDragY_ - moveContent_.y0, kAway, kAway);
        dragLayerContent_ = false;
    } else if (floatDragLayer_ >= 0 && floatDragLayer_ < d.LayerCount()) {
        d.PutDownFloating(floatDragLayer_, floatDragX_, floatDragY_);
    }
    floatDrag_ = nullptr;
    floatDragLayer_ = -1;
    host_.documentChanged();
}

void CanvasController::DrawFloatDrag(NVGcontext* vg, WindowManager::Image* image, const Rect& r)
{
    doc::Document& d = *image->doc;
    if (floatDragLayer_ < 0 || floatDragLayer_ >= d.LayerCount())
        return;
    const doc::Layer& f = d.Layers()[size_t(floatDragLayer_)];
    if (!dragLayerContent_ && !f.HasFloatContent())
        return;
    // The size of what is dragged: a floating selection's whole, or the layer content's box.
    const int pw = dragLayerContent_ ? moveContent_.W() : f.floatW, ph = dragLayerContent_ ? moveContent_.H() : f.floatH;
    // Its pixels (outside the selection clear), once a drag.
    if (!floatTextureMade_) {
        floatTextureMade_ = true;
        if (floatTexture_ >= 0)
            nvgDeleteImage(vg, floatTexture_);
        floatTexture_ = -1;
        if (pw > 0 && ph > 0 && pw <= 16384 && ph <= 16384) {
            std::vector<doc::Rgba> px;
            if (dragLayerContent_) {
                px.resize(size_t(pw) * ph);
                for (int yy = 0; yy < ph; ++yy)
                    std::copy_n(&moveFrom_[size_t(moveContent_.y0 + yy) * d.Width() + moveContent_.x0], pw, &px[size_t(yy) * pw]);
            } else {
                px = f.floatPx;
                for (size_t i = 0; i < px.size() && i < f.floatMask.size(); ++i)
                    px[i].a = uint8_t(px[i].a * f.floatMask[i] / 255);
            }
            const int tex = nvgCreateImageRGBA(vg, pw, ph, image->zoom >= 1 ? NVG_IMAGE_NEAREST : 0, reinterpret_cast<const unsigned char*>(px.data()));
            floatTexture_ = tex > 0 ? tex : -1;
        }
    }
    const float z = image->zoom;
    const float x = r.x + float(floatDragX_) * z, y = r.y + float(floatDragY_) * z, w = float(pw) * z, h = float(ph) * z;
    if (floatTexture_ >= 0 && f.visible) {
        nvgBeginPath(vg);
        nvgRect(vg, x, y, w, h);
        nvgFillPaint(vg, nvgImagePattern(vg, x, y, w, h, 0, floatTexture_, f.opacity));
        nvgFill(vg);
    }
    // Its box, dashed black and white (the marching ants come back when it is put down).
    const std::vector<doc::PointF> box{{float(floatDragX_), float(floatDragY_)}, {float(floatDragX_ + pw), float(floatDragY_)},
        {float(floatDragX_ + pw), float(floatDragY_ + ph)}, {float(floatDragX_), float(floatDragY_ + ph)}};
    DrawAntsPolygon(vg, r, z, box, true);
}

void CanvasController::EndPasteFollow()
{
    if (!pasteImage_)
        return;
    if (floatDrag_ == pasteImage_)
        EndFloatDrag();
    pasteImage_->doc->FinishMove();
    pasteImage_ = nullptr;
    moveFrom_.clear();
    moveMaskFrom_.clear();
    moveLayer_ = -1;
    host_.documentChanged();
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
    // A floating selection moves whole (its part outside the image too).
    if (const doc::Layer& f = d.Layers()[size_t(layer)]; f.HasFloatContent()) {
        floatStartX_ = f.floatX;
        floatStartY_ = f.floatY;
        action_ = Action::Move;
        if (target_ && target_->doc.get() == &d)
            BeginFloatDrag(target_, layer);
        host_.documentChanged();
        return true;
    }
    moveFrom_ = d.Layers()[size_t(layer)].px;
    moveMaskFrom_ = d.Layers()[size_t(layer)].floating ? d.SelectionMask() : std::vector<uint8_t>{};
    moveMaskContent_ = moveMaskFrom_.empty() ? doc::IRect{} : d.SelectionBounds();
    // Only the part of the layer with pixels moves (a floating selection's box), so dragging stays quick.
    moveContent_ = d.Layers()[size_t(layer)].background ? d.Bounds() : doc::ContentBounds(moveFrom_, d.Width(), d.Height());
    action_ = Action::Move;
    // A layer moved whole: drawn as a preview while dragging (with a moving selection, as before).
    if (moveMaskFrom_.empty() && target_ && target_->doc.get() == &d)
        BeginLayerDrag(target_, layer);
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
    std::string name = over ? "move" : canvas && tools_.Cursor().precise ? "none" : "";
    // Node Edit: the move cursor over nodes and the chosen node's handles.
    if (WindowManager::Image* image = canvas ? windows_.FindByElement(canvas) : nullptr; image && kind == ToolKind::Object && nodeEdit_) {
        const Rml::Vector2f ip = windows_.ToImage(image, mouse);
        const float reach = 5 / image->zoom;
        auto near = [&](const std::array<float, 2>& p) { return std::fabs(p[0] - ip.x) <= reach && std::fabs(p[1] - ip.y) <= reach; };
        const std::vector<SvgNode> nodes = SelectedNodes(*image->doc);
        for (size_t i = 0; i < nodes.size(); ++i) {
            const bool chosen = std::find(nodeSel_.begin(), nodeSel_.end(), int(i)) != nodeSel_.end();
            if (near(nodes[i].p) || (chosen && ((nodes[i].hasIn && near(nodes[i].in)) || (nodes[i].hasOut && near(nodes[i].out)))))
                name = "move";
        }
    }
    // Object Selector: move inside the selected object's box, resize arrows on its handles.
    const bool drawHandles = kind == ToolKind::Draw && !draw_.image;
    if (WindowManager::Image* image = canvas ? windows_.FindByElement(canvas) : nullptr;
        image && ((kind == ToolKind::Object && !nodeEdit_) || drawHandles)) {
        std::array<float, 4> box{};
        if (SelectedObjectBox(*image->doc, box)) {
            static const char* const cursors[] = {"nwse-resize", "nesw-resize", "nwse-resize", "nesw-resize", "ns-resize", "ew-resize", "ns-resize",
                "ew-resize", "move", "move"};
            const int handle = ObjectHandleAt(box, windows_.ToImage(image, mouse), image->zoom);
            if (handle >= 0 && !(drawHandles && handle == 8))
                name = cursors[handle];
        }
    }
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
    if (pasteImage_) {
        // Esc: the paste is taken back.
        EndPasteFollow();
        Undo();
        return true;
    }
    if (draw_.image) {
        draw_ = {};
        return true;
    }
    if (nodeEdit_) {
        nodeEdit_ = false;
        return true;
    }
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
    EndPasteFollow();
    // A line still being drawn (point to point, Bezier) is kept when another tool is chosen.
    if (draw_.image && tools_.Current().kind != ToolKind::Draw)
        FinishDraw();
    if (tools_.Current().kind != ToolKind::Object)
        nodeEdit_ = false;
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
    return Press(event.GetTargetElement(), event.GetParameter<int>("button", 0), event.GetParameter<int>("shift_key", 0) != 0,
        event.GetParameter<int>("ctrl_key", 0) != 0, mouse);
}

Rml::Vector2f CanvasController::ToWindow(WindowManager::Image* image, doc::PointF p) const
{
    Rml::Element* canvas = image->el->QuerySelector(".canvas");
    const Rml::Vector2f at = canvas->GetAbsoluteOffset(Rml::BoxArea::Content);
    return {at.x + p.x * image->zoom, at.y + p.y * image->zoom};
}

bool CanvasController::RemotePress(WindowManager::Image* image, doc::PointF p, bool right)
{
    Rml::Element* canvas = image->el->QuerySelector(".canvas");
    if (!canvas || action_ != Action::None)
        return false;
    const Rml::Vector2f mouse = ToWindow(image, p);
    mouse_ = mouse;
    return Press(canvas, right ? 1 : 0, false, false, mouse);
}

bool CanvasController::Press(Rml::Element* target, int button, bool shift, bool ctrl, Rml::Vector2f mouse)
{
    if (button > 1)
        return false;

    if (target->GetId() == "overview-thumb" || target->GetId() == "overview-view") {
        action_ = Action::OverviewPan;
        PanOverview(mouse);
        return true;
    }

    // A paste following the mouse: a click on its image puts it there.
    if (pasteImage_ && (target->IsClassSet("canvas") || target->IsClassSet("viewport")) && windows_.FindByElement(target) == pasteImage_) {
        if (button == 0) {
            FollowPaste(mouse);
            EndPasteFollow();
        }
        return true;
    }
    if (target->IsClassSet("ruler-h") || target->IsClassSet("ruler-v"))
        return StartGuide(target, mouse, button == 1);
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
    ctrlPress_ = ctrl;
    combine_ = shift ? doc::Combine::Add : ctrl ? doc::Combine::Subtract : doc::Combine::Replace;
    doc::Document& d = *image->doc;
    const Tool& tool = tools_.Current();
    const std::string id = tool.id;
    // Points snap to the grid and guides for the tools that place them.
    if (id == "selection" || id == "crop" || id == "shapes" || id == "draw")
        startImage_ = lastImage_ = Snap(d, startImage_);

    // HTML and vector layers' pixels come from their markup: no painting on them.
    static const char* const kPixelTools[] = {"deform", "mover", "paintbrush", "clone", "replacer", "retouch", "scratch", "eraser", "tube",
        "airbrush", "artbrush", "oilbrush", "inkbrush", "fill"};
    if (d.Current().kind != doc::LayerKind::Raster && std::find(std::begin(kPixelTools), std::end(kPixelTools), id) != std::end(kPixelTools)) {
        const doc::LayerKind kind = d.Current().kind;
        host_.status(kind == doc::LayerKind::Skin
                ? std::string("This is a skin layer: change it with the Skin Object tool, or use Layers > Convert to Raster Layer to paint on it.")
                : std::format("This is {} layer: change it in the Editor, or use Layers > Convert to Raster Layer to paint on it.",
                      kind == doc::LayerKind::Vector ? "a vector" : kind == doc::LayerKind::Shader ? "a shader" : "an HTML"));
        return true;
    }

    if (id == "object" && nodeEdit_ && target->IsClassSet("viewport")) {
        nodeSel_.clear(); // outside the image: no node chosen
        return true;
    }
    if (id == "object" && target->IsClassSet("canvas"))
        return StartObject(image, startImage_, shift);
    if (id == "text" && target->IsClassSet("canvas")) {
        if (host_.textTool)
            host_.textTool(image, startImage_);
        return true;
    }
    if (id == "draw") {
        // The line just drawn can be resized and rotated by its handles; elsewhere a new line begins.
        if (!draw_.image && target->IsClassSet("canvas") && StartObjectHandle(image, startImage_, shift))
            return true;
        return StartDraw(image, startImage_, shift);
    }
    if (id == "scratch") {
        // Scratch Remover: drag a box along the scratch; letting go fills it from around it.
        scratchEnd_ = {startImage_.x, startImage_.y};
        action_ = Action::Scratch;
        return true;
    }
    if (id == "shapes") {
        // Preset Shapes: drag a box from corner to corner (Shift keeps it square).
        shapeEnd_ = {startImage_.x, startImage_.y};
        shapeSquare_ = shift;
        action_ = Action::Shape;
        return true;
    }
    if (id == "skin")
        return SkinPress(image, mouse);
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
        deform_.shift = shift;
        deform_.ctrl = ctrl;
        deform_.startQuad = deform_.quad;
        deform_.startPivot = deform_.pivot;
        deform_.startAngle = deform_.angle;
        deform_.grabAngle = std::atan2(ip.y - deform_.pivot.y, ip.x - deform_.pivot.x);
        action_ = Action::Deform;
        return true;
    }

    // Wrap Around Edit: painting tools paint over the repeats around the image too.
    const bool wrapPaint = doc::Symmetry().wrap && (tool.kind == ToolKind::Brush || tool.kind == ToolKind::Eraser ||
                                                       tool.kind == ToolKind::Retouch || tool.kind == ToolKind::Tube || tool.kind == ToolKind::ArtBrush);
    if (id == "arrow" || (id != "zoom" && id != "freehand" && !wrapPaint && target->IsClassSet("viewport"))) {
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
    if (id == "oilbrush") {
        // The left button paints the foreground colour, the right the background.
        doc::OilBrushSettings s;
        s.natural = ReadSelect("opt-oilmix", 0) == 0;
        s.size = ReadNum("opt-size", 30);
        s.bristles = ReadNum("opt-bristles", 50);
        s.pressure = ReadNum("opt-pressure", 50);
        s.wetness = ReadNum("opt-wetness", 60);
        s.relief = ReadNum("opt-relief", 50);
        s.color = doc::Rgba::FromRgb(rightButton_ ? host_.background() : host_.foreground());
        if (ReadSelect("opt-oilengine", 0) == 1) {
            // Advanced: Fluid Paint on the GPU (Simple instead when this GPU cannot).
            gpu::OilSettings g;
            g.size = s.size;
            g.bristles = s.bristles;
            g.opacity = ReadNum("opt-oilopacity", 80);
            g.wetness = s.wetness;
            g.relief = s.relief;
            g.natural = s.natural;
            g.color = s.color;
            d.BeginEdit();
            if (gpu::OilBegin(d, g, startImage_.x, startImage_.y)) {
                oilGpu_ = true;
                strokeName_ = "Oil Brush";
                lastDab_ = now_;
                action_ = Action::Stroke;
                return true;
            }
            d.EndEdit("Oil Brush", {});
            host_.status("The Advanced oil engine needs float render targets on the GPU: painting with Simple.");
        }
        d.BeginEdit();
        oil_ = std::make_unique<doc::OilStroke>(d, s);
        strokeName_ = "Oil Brush";
        oil_->MoveTo(startImage_.x, startImage_.y);
        lastDab_ = now_;
        action_ = Action::Stroke;
        return true;
    }
    if (id == "inkbrush") {
        // The left button inks with the foreground colour, the right with the background; Erase takes paint away
        // (on the Background layer, which has no transparency, it paints the background colour).
        doc::InkSettings s;
        s.weight = float(ReadNum("opt-inkweight", 2));
        s.smoothing = float(ReadNum("opt-inksmooth", 85)) / 100;
        s.adaptive = ReadCheck("opt-inkadaptive", true);
        s.opacity = ReadNum("opt-opacity", 100);
        s.erase = ReadSelect("opt-inkmode", 0) == 1;
        s.color = doc::Rgba::FromRgb(rightButton_ ? host_.background() : host_.foreground());
        if (s.erase && d.Current().background) {
            s.erase = false;
            s.color = doc::Rgba::FromRgb(host_.background());
        }
        s.zoom = image->zoom;
        d.BeginEdit();
        ink_ = std::make_unique<doc::InkStroke>(d, s);
        strokeName_ = s.erase ? "Ink Brush - Erase" : "Ink Brush";
        ink_->MoveTo(startImage_.x, startImage_.y);
        action_ = Action::Stroke;
        return true;
    }
    if (id == "artbrush") {
        // The left button paints the foreground colour, the right the background; Squares fill with the other.
        doc::ArtBrushSettings s;
        s.kind = doc::ArtBrushKind(std::clamp(ReadSelect("opt-artkind", 0), 0, doc::kArtBrushKinds - 1));
        s.size = ReadNum("opt-size", 10);
        s.opacity = ReadNum("opt-opacity", 100);
        s.color = doc::Rgba::FromRgb(rightButton_ ? host_.background() : host_.foreground());
        s.fill = doc::Rgba::FromRgb(rightButton_ ? host_.foreground() : host_.background());
        if (host_.nullStyle(rightButton_))
            return true; // the null style paints nothing
        d.BeginEdit();
        art_ = std::make_unique<doc::ArtStroke>(d, s);
        // Gradients and patterns from the Styles swatches, as the Paint Brush paints them; the texture too.
        art_->SetSources(host_.paint(rightButton_, d), host_.paint(!rightButton_, d), host_.nullStyle(!rightButton_));
        art_->SetTexture(host_.texture(rightButton_));
        strokeName_ = std::string("Art Brush - ") + doc::ArtBrushName(s.kind);
        art_->MoveTo(startImage_.x, startImage_.y);
        lastDab_ = now_;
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
    if (id == "object") {
        // Double click on an object: Vector Properties, as in PSP.
        doc::Document& d = *image->doc;
        if (d.Current().kind == doc::LayerKind::Vector && !d.Current().selectedObject.empty() && host_.objectProperties)
            host_.objectProperties(d.CurrentIndex(), d.Current().selectedObject);
        return true;
    }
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
    if (skinGuide_ >= 0) {
        DragSkinGuide(mouse); // a guide in the Skin Object preview
        return;
    }
    if (pasteImage_ && action_ == Action::None) {
        FollowPaste(mouse);
        return;
    }
    if (action_ == Action::None)
        UpdateHoverCursor(mouse);
    // Point-to-point selections: the last point follows the mouse between clicks.
    if (action_ == Action::None && pointsImage_ && !points_.empty() && tools_.Current().kind == ToolKind::Freehand) {
        const Rml::Vector2f ip = windows_.ToImage(pointsImage_, mouse);
        points_.back() = {ip.x, ip.y};
        return;
    }
    if (action_ == Action::None && draw_.image) {
        const Rml::Vector2f ip = windows_.ToImage(draw_.image, mouse);
        draw_.hover = {ip.x, ip.y};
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
    Rml::Vector2f ip = windows_.ToImage(target_, mouse);
    if (const std::string tool = tools_.Current().id; tool == "selection" || tool == "crop" || tool == "shapes" || tool == "draw")
        ip = Snap(*target_->doc, ip);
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
            if (floatDrag_ == target_ && !dragLayerContent_ && floatDragLayer_ == moveLayer_) {
                floatDragX_ = floatStartX_ + dx, floatDragY_ = floatStartY_ + dy; // drawn there; put down when let go
            } else if (floatDrag_ == target_ && dragLayerContent_) {
                floatDragX_ = moveContent_.x0 + dx, floatDragY_ = moveContent_.y0 + dy; // drawn there; put down when let go
            } else if (moveLayer_ >= 0 && moveLayer_ < d.LayerCount() && d.Layers()[size_t(moveLayer_)].HasFloatContent()) {
                d.PlaceFloating(moveLayer_, floatStartX_ + dx, floatStartY_ + dy);
            } else {
                d.MoveLayerContent(moveLayer_, moveFrom_, moveContent_, dx, dy, ldx, ldy);
                if (!moveMaskFrom_.empty())
                    d.MoveSelectionContent(moveMaskFrom_, moveMaskContent_, dx, dy, ldx, ldy);
            }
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
    case Action::Skin:
        DragSkin(ip);
        break;
    case Action::Object:
        DragObject(ip);
        break;
    case Action::Guide:
        if (guideDrag_ >= 0 && guideDrag_ < int(d.guides.size())) {
            doc::Guide& g = d.guides[size_t(guideDrag_)];
            g.position = int(std::lround(g.horizontal ? ip.y : ip.x));
            const bool off = g.position < 0 || g.position > (g.horizontal ? d.Height() : d.Width());
            host_.status(off ? std::string("Release here to remove the guide.") : std::format("Guide at {}", g.position));
            d.modified = true;
        }
        break;
    case Action::Draw:
        DragDraw(ip);
        break;
    case Action::Scratch:
        scratchEnd_ = {ip.x, ip.y};
        break;
    case Action::Shape: {
        shapeEnd_ = {ip.x, ip.y};
        // Shift or Ctrl (at the press, or held now): a square box.
        if (shapeSquare_ || (host_.shiftHeld && host_.shiftHeld()) || (host_.ctrlHeld && host_.ctrlHeld())) {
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
        if (art_)
            art_->LineTo(ip.x, ip.y);
        if (ink_)
            ink_->LineTo(ip.x, ip.y);
        if (oil_)
            oil_->LineTo(ip.x, ip.y);
        if (oilGpu_)
            gpu::OilMove(ip.x, ip.y);
        break;
    default:
        break;
    }
    lastMouse_ = mouse;
    lastImage_ = ip;
}

void CanvasController::OnMouseUp()
{
    // A skin object moved or resized: one step, now done; a guide in the Skin Object preview let go.
    if (action_ == Action::Skin && skinUndo_)
        host_.documentChanged();
    skinGuide_ = -1;
    if (oilGpu_ && target_) {
        strokeEndImage_ = target_;
        strokeEnd_ = lastImage_;
        gpu::OilEnd(); // the paint flows on, then the step is recorded
        target_->doc->EndEdit(strokeName_, gpu::OilChanged());
        oilGpu_ = false;
        host_.documentChanged();
    }
    if ((stroke_ || retouch_ || tube_ || art_ || oil_ || ink_) && target_) {
        strokeEndImage_ = target_;
        strokeEnd_ = lastImage_;
        if (oil_)
            oil_->Finish(); // the paint settles before the step is recorded
        if (ink_)
            ink_->Finish(); // the pen's last step towards the mouse
        target_->doc->EndEdit(strokeName_, stroke_   ? stroke_->Changed()
                                            : retouch_ ? retouch_->Changed()
                                            : tube_    ? tube_->Changed()
                                            : art_     ? art_->Changed()
                                            : ink_     ? ink_->Changed()
                                                       : oil_->Changed());
        stroke_.reset();
        retouch_.reset();
        tube_.reset();
        art_.reset();
        ink_.reset();
        oil_.reset();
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
    if (action_ == Action::Scratch && target_)
        RemoveScratch();
    if (action_ == Action::Draw)
        EndDrag();
    if (action_ == Action::Guide && target_) {
        // A guide let go outside the image is removed.
        doc::Document& d = *target_->doc;
        if (guideDrag_ >= 0 && guideDrag_ < int(d.guides.size())) {
            const doc::Guide& g = d.guides[size_t(guideDrag_)];
            if (g.position < 0 || g.position > (g.horizontal ? d.Height() : d.Width()))
                d.guides.erase(d.guides.begin() + guideDrag_);
        }
        guideDrag_ = -1;
    }
    if (action_ == Action::Object && object_.undo)
        host_.documentChanged();
    if (action_ == Action::Object)
        object_ = {};
    if (action_ == Action::Move) {
        if (floatDrag_ && floatDrag_ == target_)
            EndFloatDrag();
        if (target_)
            target_->doc->FinishMove();
        moveFrom_.clear();
        moveMaskFrom_.clear();
        moveLayer_ = -1;
        host_.documentChanged();
    }
    if (action_ == Action::Deform && (deform_.hidden || DeformQuality() != doc::WarpQuality::Bilinear))
        RenderDeform(); // drawn once the handle is let go (hidden while it lagged), in the chosen Resize type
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
    style.strokeColor = host_.nullStyle(false) ? "none" : std::format("#{:06x}", host_.foreground() & 0xFFFFFF);
    style.stroke = ReadCheck("opt-stroke", true);
    style.fill = host_.nullStyle(true) ? "none" : std::format("#{:06x}", host_.background() & 0xFFFFFF);
    (void)forPreview;
    return ShapeElement(*shape, startImage_.x, startImage_.y, shapeEnd_.x, shapeEnd_.y, style, "shape");
}

// ---- Draw ----------------------------------------------------------------------------

namespace {

// Ramer-Douglas-Peucker: the points that keep the line within epsilon.
void Simplify(const std::vector<doc::PointF>& in, size_t first, size_t last, float epsilon, std::vector<bool>& keep)
{
    if (last <= first + 1)
        return;
    const float dx = in[last].x - in[first].x, dy = in[last].y - in[first].y, len = std::hypot(dx, dy);
    float worst = -1;
    size_t at = first;
    for (size_t i = first + 1; i < last; ++i) {
        const float d = len > 1e-6f ? std::fabs(dy * (in[i].x - in[first].x) - dx * (in[i].y - in[first].y)) / len
                                    : std::hypot(in[i].x - in[first].x, in[i].y - in[first].y);
        if (d > worst) {
            worst = d;
            at = i;
        }
    }
    if (worst > epsilon) {
        keep[at] = true;
        Simplify(in, first, at, epsilon, keep);
        Simplify(in, at, last, epsilon, keep);
    }
}

// A coordinate with at most two decimals, without trailing zeros.
std::string Coord(float v)
{
    std::string s = std::format("{:.2f}", v);
    s.erase(s.find_last_not_of('0') + 1);
    if (s.back() == '.')
        s.pop_back();
    return s == "-0" ? "0" : s;
}

} // namespace

bool CanvasController::StartDraw(WindowManager::Image* image, Rml::Vector2f ip, bool shift)
{
    const int type = std::clamp(ReadSelect("opt-linetype", 0), 0, 3);
    if (draw_.image && (draw_.image != image || draw_.type != type))
        FinishDraw();
    const doc::PointF p{ip.x, ip.y};
    draw_.shift = shift;
    if (draw_.image && type == 1) {
        // Bezier: the next press places a control point.
        draw_.pts[size_t(1 + draw_.phase)] = p;
        action_ = Action::Draw;
        return true;
    }
    if (draw_.image && type == 3) {
        // Point to point: a double click, or a click on the first node, ends the line.
        const doc::PointF first = draw_.pts.front();
        const bool onFirst = draw_.pts.size() >= 3 && std::hypot(p.x - first.x, p.y - first.y) * image->zoom < 5;
        const bool twice = now_ - draw_.clickTime < 0.5 && std::hypot(startMouse_.x - draw_.clickAt.x, startMouse_.y - draw_.clickAt.y) < 4;
        if (onFirst || twice) {
            FinishDraw();
            return true;
        }
        draw_.clickTime = now_;
        draw_.clickAt = startMouse_;
        draw_.pts.push_back(p);
        draw_.handles.push_back({0, 0});
        action_ = Action::Draw;
        return true;
    }
    draw_ = {};
    draw_.image = image;
    draw_.type = type;
    draw_.shift = shift;
    draw_.hover = p;
    if (type == 0)
        draw_.pts = {p, p};
    else if (type == 1)
        draw_.pts = {p, p, p, p};
    else
        draw_.pts = {p};
    if (type == 3) {
        draw_.handles = {{0, 0}};
        draw_.clickTime = now_;
        draw_.clickAt = startMouse_;
    }
    action_ = Action::Draw;
    return true;
}

void CanvasController::DragDraw(Rml::Vector2f ip)
{
    if (!draw_.image)
        return;
    doc::PointF p{ip.x, ip.y};
    draw_.hover = p;
    auto& pts = draw_.pts;
    switch (draw_.type) {
    case 0:
        if (draw_.shift) {
            // Shift: in steps of 45 degrees.
            const float dx = p.x - pts[0].x, dy = p.y - pts[0].y, len = std::hypot(dx, dy);
            const float a = std::round(std::atan2(dy, dx) / (std::numbers::pi_v<float> / 4)) * (std::numbers::pi_v<float> / 4);
            p = {pts[0].x + len * std::cos(a), pts[0].y + len * std::sin(a)};
        }
        pts[1] = p;
        break;
    case 1:
        if (draw_.phase == 0) {
            // The line first; its control points start on it, a third of the way from each end.
            pts[1] = p;
            pts[2] = {pts[0].x + (p.x - pts[0].x) / 3, pts[0].y + (p.y - pts[0].y) / 3};
            pts[3] = {pts[0].x + (p.x - pts[0].x) * 2 / 3, pts[0].y + (p.y - pts[0].y) * 2 / 3};
        } else {
            pts[size_t(1 + draw_.phase)] = p;
        }
        break;
    case 2: {
        const doc::PointF& last = pts.back();
        if (std::hypot(p.x - last.x, p.y - last.y) * draw_.image->zoom >= 1)
            pts.push_back(p);
        break;
    }
    case 3:
        // Dragging from a new node pulls out its control points: a smooth node.
        draw_.handles.back() = {p.x - pts.back().x, p.y - pts.back().y};
        break;
    }
}

void CanvasController::EndDrag()
{
    if (!draw_.image)
        return;
    switch (draw_.type) {
    case 0:
    case 2:
        FinishDraw();
        break;
    case 1:
        if (draw_.phase == 0 && std::hypot(draw_.pts[1].x - draw_.pts[0].x, draw_.pts[1].y - draw_.pts[0].y) < 1) {
            draw_ = {}; // a click, no line
            break;
        }
        if (++draw_.phase > 2)
            FinishDraw();
        else
            host_.status(draw_.phase == 1 ? "Click or drag to place the first control point." : "Click or drag to place the second control point.");
        break;
    case 3:
        host_.status("Click to add points (drag for a curve). Double click, or click the first point, to finish. Esc cancels.");
        break;
    }
}

std::string CanvasController::DrawPathData(float sx, float sy, float ox, float oy, bool preview) const
{
    const auto& pts = draw_.pts;
    auto pt = [&](doc::PointF p) { return Coord((p.x - ox) / sx) + " " + Coord((p.y - oy) / sy); };
    const bool close = ReadCheck("opt-close", false);
    std::string d;
    switch (draw_.type) {
    case 0:
        if (std::hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y) < (preview ? 0.01f : 1.f))
            return {};
        d = "M " + pt(pts[0]) + " L " + pt(pts[1]);
        break;
    case 1:
        d = "M " + pt(pts[0]) + " C " + pt(pts[2]) + " " + pt(pts[3]) + " " + pt(pts[1]);
        break;
    case 2: {
        if (pts.size() < 2)
            return {};
        // Curve tracking: how closely the line keeps to the mouse's way (higher: fewer nodes, smoother).
        const float epsilon = std::max(0.25f, float(ReadNum("opt-tracking", 10)) / 10.f);
        std::vector<bool> keep(pts.size(), false);
        keep.front() = keep.back() = true;
        Simplify(pts, 0, pts.size() - 1, epsilon, keep);
        std::vector<doc::PointF> k;
        for (size_t i = 0; i < pts.size(); ++i)
            if (keep[i])
                k.push_back(pts[i]);
        d = "M " + pt(k[0]);
        if (k.size() == 2) {
            d += " L " + pt(k[1]);
            break;
        }
        // Through the kept points as a smooth curve (Catmull-Rom as cubic Beziers).
        for (size_t i = 0; i + 1 < k.size(); ++i) {
            const doc::PointF p0 = k[i == 0 ? 0 : i - 1], p1 = k[i], p2 = k[i + 1], p3 = k[std::min(i + 2, k.size() - 1)];
            const doc::PointF c1{p1.x + (p2.x - p0.x) / 6, p1.y + (p2.y - p0.y) / 6}, c2{p2.x - (p3.x - p1.x) / 6, p2.y - (p3.y - p1.y) / 6};
            d += " C " + pt(c1) + " " + pt(c2) + " " + pt(p2);
        }
        break;
    }
    case 3: {
        std::vector<doc::PointF> nodes = pts;
        std::vector<doc::PointF> handles = draw_.handles;
        if (preview && action_ != Action::Draw) {
            nodes.push_back(draw_.hover); // the segment to come
            handles.push_back({0, 0});
        }
        if (nodes.size() < 2)
            return {};
        d = "M " + pt(nodes[0]);
        for (size_t i = 0; i + 1 < nodes.size(); ++i) {
            const doc::PointF h0 = handles[i], h1 = handles[i + 1];
            if (h0.x == 0 && h0.y == 0 && h1.x == 0 && h1.y == 0)
                d += " L " + pt(nodes[i + 1]);
            else
                d += " C " + pt({nodes[i].x + h0.x, nodes[i].y + h0.y}) + " " + pt({nodes[i + 1].x - h1.x, nodes[i + 1].y - h1.y}) + " " + pt(nodes[i + 1]);
        }
        break;
    }
    }
    if (close && draw_.type != 0)
        d += " Z";
    return d;
}

std::string CanvasController::DrawElement(const std::string& data, const std::string& id, float unitScale) const
{
    // As in PSP: the foreground style draws the line, the background style fills it (not a single line).
    const std::string stroke = host_.nullStyle(false) ? "none" : std::format("#{:06x}", host_.foreground() & 0xFFFFFF);
    const std::string fill = host_.nullStyle(true) || draw_.type == 0 ? "none" : std::format("#{:06x}", host_.background() & 0xFFFFFF);
    static const char* const joins[] = {"miter", "round", "bevel"};
    const char* join = joins[std::clamp(ReadSelect("opt-join", 0), 0, 2)];
    const float width = float(ReadNum("opt-width", 1)) / unitScale;
    std::string el = std::format(R"(<path id="{}" d="{}" fill="{}" stroke="{}" stroke-width="{}" stroke-linejoin="{}")", id, data, fill, stroke,
        Coord(width), join);
    el += LineStyleAttributes(ReadSelect("opt-linestyle", 0), width); // dashes, arrowheads
    if (std::string(join) == "miter")
        el += std::format(R"( stroke-miterlimit="{}")", ReadNum("opt-miter", 10));
    if (!ReadCheck("opt-aa", true))
        el += R"( shape-rendering="crispEdges")";
    return el + "/>";
}

void CanvasController::FinishDraw()
{
    WindowManager::Image* image = draw_.image;
    if (!image) {
        draw_ = {};
        return;
    }
    doc::Document& d = *image->doc;
    static const char* const names[] = {"Line", "Curve", "Freehand", "Path"};
    // A palette or greyscale image has no vector layers: drawn as pixels.
    if (ReadCheck("opt-vector", true) && !d.Paletted()) {
        // The layer's own units (it may have a viewBox); checked before anything changes.
        const std::string& current = d.Current().kind == doc::LayerKind::Vector ? d.Current().markup : std::string();
        float sx = 1, sy = 1, ox = 0, oy = 0;
        if (!current.empty())
            SvgUnitsOnImage(current, float(d.Width()), float(d.Height()), sx, sy, ox, oy);
        const std::string data = DrawPathData(sx, sy, ox, oy, false);
        if (data.empty()) {
            draw_ = {};
            return;
        }
        doc::Layer& layer = VectorLayerForObject(d, "Draw");
        const float unitScale = std::max(0.001f, (sx + sy) / 2);
        const std::string element = DrawElement(data, UniqueSvgId(layer.markup, names[draw_.type]), unitScale);
        std::string path;
        if (AppendSvgObject(layer.markup, element, path)) {
            layer.selectedObject = path;
            // The arrowheads it names, in the layer's <defs> (added after it: its path stays).
            AddSvgDefs(layer.markup, LineStyleDefs(ReadSelect("opt-linestyle", 0), float(ReadNum("opt-width", 1)) / unitScale));
        }
        d.modified = true;
        draw_ = {};
        host_.documentChanged();
        return;
    }
    if (d.Current().kind != doc::LayerKind::Raster) {
        host_.status("Lines drawn as pixels need a raster layer (or tick Create as vector).");
        draw_ = {};
        return;
    }
    const std::string data = DrawPathData(1, 1, 0, 0, false);
    const std::string element =
        data.empty() ? std::string() : "<defs>" + LineStyleDefs(ReadSelect("opt-linestyle", 0), float(ReadNum("opt-width", 1))) + "</defs>" + DrawElement(data, "line", 1);
    const bool aa = ReadCheck("opt-aa", true);
    draw_ = {};
    if (!element.empty())
        PaintSvgOnLayer(d, element, aa, "Draw");
}

void CanvasController::DrawLinePreview(NVGcontext* vg, WindowManager::Image* image, const Rect& r)
{
    const std::string data = DrawPathData(1, 1, 0, 0, true);
    const float zoom = image->zoom;
    nvgSave(vg);
    if (!data.empty()) {
        const std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg"><defs>{}</defs>{}</svg>)",
            LineStyleDefs(ReadSelect("opt-linestyle", 0), float(ReadNum("opt-width", 1))), DrawElement(data, "preview", 1));
        std::string error;
        nvgSave(vg);
        nvgIntersectScissor(vg, r.x, r.y, image->doc->Width() * zoom, image->doc->Height() * zoom);
        nvgTranslate(vg, r.x, r.y);
        nvgScale(vg, zoom, zoom);
        DrawSvg(vg, svg, float(image->doc->Width()), float(image->doc->Height()), error);
        nvgRestore(vg);
    }
    // Control points: lines to the handles, and the nodes.
    auto sx = [&](float x) { return std::floor(r.x + x * zoom) + .5f; };
    auto sy = [&](float y) { return std::floor(r.y + y * zoom) + .5f; };
    auto handleLine = [&](doc::PointF a, doc::PointF b) {
        nvgBeginPath(vg);
        nvgMoveTo(vg, sx(a.x), sy(a.y));
        nvgLineTo(vg, sx(b.x), sy(b.y));
        nvgStrokeColor(vg, nvgRGB(0, 0, 255));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    };
    auto node = [&](doc::PointF p, bool round) {
        nvgBeginPath(vg);
        if (round)
            nvgCircle(vg, sx(p.x), sy(p.y), 3);
        else
            nvgRect(vg, sx(p.x) - 3, sy(p.y) - 3, 6, 6);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    };
    const auto& pts = draw_.pts;
    if (draw_.type == 1 && draw_.phase > 0) {
        handleLine(pts[0], pts[2]);
        handleLine(pts[1], pts[3]);
        node(pts[2], true);
        node(pts[3], true);
        node(pts[0], false);
        node(pts[1], false);
    }
    if (draw_.type == 3) {
        for (size_t i = 0; i < pts.size(); ++i) {
            const doc::PointF h = draw_.handles[i];
            if (h.x != 0 || h.y != 0) {
                handleLine({pts[i].x - h.x, pts[i].y - h.y}, {pts[i].x + h.x, pts[i].y + h.y});
                node({pts[i].x - h.x, pts[i].y - h.y}, true);
                node({pts[i].x + h.x, pts[i].y + h.y}, true);
            }
            node(pts[i], false);
        }
    }
    nvgRestore(vg);
}

// ---- Object Selector ---------------------------------------------------------------

void CanvasController::ToggleNodeEdit()
{
    WindowManager::Image* image = windows_.Active();
    std::array<float, 4> box{};
    if (!nodeEdit_ && (!image || !SelectedObjectBox(*image->doc, box))) {
        host_.status("Select a vector object first (click it with the Object Selector).");
        return;
    }
    nodeEdit_ = !nodeEdit_;
    nodeSel_.clear();
    nodeDrawing_ = false;
}

std::vector<SvgNode> CanvasController::SelectedNodes(doc::Document& d)
{
    const doc::Layer& l = d.Current();
    if (l.kind != doc::LayerKind::Vector || l.selectedObject.empty())
        return {};
    return SvgObjectNodes(l.markup, float(d.Width()), float(d.Height()), l.selectedObject);
}

bool CanvasController::SelectedObjectBox(doc::Document& d, std::array<float, 4>& box)
{
    const doc::Layer& l = d.Layers()[size_t(d.CurrentIndex())];
    if (l.kind != doc::LayerKind::Vector || l.selectedObject.empty())
        return false;
    ObjectCache& c = objectCache_;
    if (c.markup != l.markup || c.path != l.selectedObject || c.width != d.Width() || c.height != d.Height()) {
        c.markup = l.markup;
        c.path = l.selectedObject;
        c.width = d.Width();
        c.height = d.Height();
        c.ok = SvgObjectBox(l.markup, float(d.Width()), float(d.Height()), l.selectedObject, c.box);
    }
    box = c.box;
    return c.ok;
}

Rml::Vector2f CanvasController::RotationHandle(const std::array<float, 4>& b, float zoom)
{
    const float cx = (b[0] + b[2]) / 2, cy = (b[1] + b[3]) / 2;
    return {cx + std::max((b[2] - b[0]) / 4, 24 / zoom), cy};
}

int CanvasController::ObjectHandleAt(const std::array<float, 4>& b, Rml::Vector2f p, float zoom)
{
    const float reach = 4 / zoom; // handles are drawn 7 screen pixels across
    const Rml::Vector2f rot = RotationHandle(b, zoom);
    if (std::fabs(p.x - rot.x) <= reach && std::fabs(p.y - rot.y) <= reach)
        return 9;
    const float cx = (b[0] + b[2]) / 2, cy = (b[1] + b[3]) / 2;
    const float hx[8] = {b[0], b[2], b[2], b[0], cx, b[2], cx, b[0]};
    const float hy[8] = {b[1], b[1], b[3], b[3], b[1], cy, b[3], cy};
    for (int i = 0; i < 8; ++i)
        if (std::fabs(p.x - hx[i]) <= reach && std::fabs(p.y - hy[i]) <= reach)
            return i;
    if (p.x >= b[0] && p.x <= b[2] && p.y >= b[1] && p.y <= b[3])
        return 8;
    return -1;
}

// ---- Grid and guides ----------------------------------------------------------------

float CanvasController::GridStep(bool vertical) const
{
    const float spacing = std::max(0.01f, vertical ? grid_.vSpacing : grid_.hSpacing);
    return grid_.units == 1 ? spacing * 72 : grid_.units == 2 ? spacing * 72 / 2.54f : spacing;
}

std::vector<float> CanvasController::GridLines(bool vertical, int size, bool edges) const
{
    std::vector<float> out;
    if (edges)
        out.push_back(0);
    if (grid_.units == 3) {
        // Columns and rows: the image split evenly, each line on the nearest pixel.
        const int n = std::clamp(vertical ? grid_.rows : grid_.columns, 1, 1000);
        for (int i = 1; i < n; ++i)
            out.push_back(std::round(float(i) * float(size) / float(n)));
    } else {
        const float step = GridStep(vertical);
        for (float v = step; v < float(size); v += step)
            out.push_back(v);
    }
    if (edges)
        out.push_back(float(size));
    return out;
}

Rml::Vector2f CanvasController::Snap(doc::Document& d, Rml::Vector2f p) const
{
    if (!grid_.snapGrid && !grid_.snapGuides)
        return p;
    float bestX = float(grid_.influence) + 0.01f, bestY = bestX;
    Rml::Vector2f out = p;
    auto consider = [](float value, float line, float& best, float& result) {
        if (std::fabs(value - line) < best) {
            best = std::fabs(value - line);
            result = line;
        }
    };
    if (grid_.snapGuides)
        for (const doc::Guide& g : d.guides) {
            if (g.horizontal)
                consider(p.y, float(g.position), bestY, out.y);
            else
                consider(p.x, float(g.position), bestX, out.x);
        }
    if (grid_.snapGrid) {
        if (grid_.units == 3) {
            for (float x : GridLines(false, d.Width(), true))
                consider(p.x, x, bestX, out.x);
            for (float y : GridLines(true, d.Height(), true))
                consider(p.y, y, bestY, out.y);
        } else {
            const float sx = GridStep(false), sy = GridStep(true);
            consider(p.x, std::round(p.x / sx) * sx, bestX, out.x);
            consider(p.y, std::round(p.y / sy) * sy, bestY, out.y);
        }
    }
    return out;
}

bool CanvasController::StartGuide(Rml::Element* ruler, Rml::Vector2f mouse, bool right)
{
    WindowManager::Image* image = windows_.FindByElement(ruler);
    if (!image)
        return false;
    windows_.Activate(image);
    doc::Document& d = *image->doc;
    // The top ruler holds the vertical guides, the left one the horizontal guides.
    const bool horizontal = ruler->IsClassSet("ruler-v");
    const Rml::Vector2f ip = windows_.ToImage(image, mouse);
    const float at = horizontal ? ip.y : ip.x;
    int found = -1;
    if (grid_.showGuides)
        for (int i = 0; i < int(d.guides.size()); ++i)
            if (d.guides[size_t(i)].horizontal == horizontal && std::fabs(float(d.guides[size_t(i)].position) - at) * image->zoom <= 4)
                found = i;
    if (right) {
        if (found >= 0 && host_.guideProperties)
            host_.guideProperties(image, found);
        return true;
    }
    if (found < 0) {
        // A new guide where the ruler was pressed; drag to place it.
        doc::Guide g;
        g.horizontal = horizontal;
        g.position = int(std::lround(at));
        g.color = grid_.guideColor;
        d.guides.push_back(g);
        found = int(d.guides.size()) - 1;
        d.modified = true;
    }
    grid_.showGuides = true;
    guideDrag_ = found;
    target_ = image;
    startMouse_ = lastMouse_ = mouse;
    action_ = Action::Guide;
    return true;
}

void CanvasController::DrawGridGuides(NVGcontext* vg, WindowManager::Image* image, const Rect& r)
{
    doc::Document& d = *image->doc;
    const float zoom = image->zoom, w = float(d.Width()) * zoom, h = float(d.Height()) * zoom;
    auto rgb = [](unsigned c) { return nvgRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)); };
    if (grid_.showGrid) {
        const float sx = grid_.units == 3 ? float(d.Width()) / float(std::clamp(grid_.columns, 1, 1000)) : GridStep(false);
        const float sy = grid_.units == 3 ? float(d.Height()) / float(std::clamp(grid_.rows, 1, 1000)) : GridStep(true);
        // Too dense to see at this zoom: no grid.
        if (sx * zoom >= 3 && sy * zoom >= 3) {
            nvgBeginPath(vg);
            for (float x : GridLines(false, d.Width(), false))
                nvgRect(vg, std::floor(r.x + x * zoom), r.y, 1, h);
            for (float y : GridLines(true, d.Height(), false))
                nvgRect(vg, r.x, std::floor(r.y + y * zoom), w, 1);
            nvgFillColor(vg, rgb(grid_.gridColor));
            nvgFill(vg);
        }
    }
    if (grid_.showGuides)
        for (const doc::Guide& g : d.guides) {
            nvgBeginPath(vg);
            if (g.horizontal)
                nvgRect(vg, r.x, std::floor(r.y + float(g.position) * zoom), w, 1);
            else
                nvgRect(vg, std::floor(r.x + float(g.position) * zoom), r.y, 1, h);
            nvgFillColor(vg, rgb(g.color));
            nvgFill(vg);
        }
}

void CanvasController::DrawRulerGuides(NVGcontext* vg, Rml::Element* ruler, const Rect& r, bool horizontal)
{
    WindowManager::Image* image = windows_.FindByElement(ruler);
    Rml::Element* canvas = image ? image->el->QuerySelector(".canvas") : nullptr;
    if (!canvas || !grid_.showGuides)
        return;
    const Rml::Vector2f origin = canvas->GetAbsoluteOffset(Rml::BoxArea::Content);
    nvgSave(vg);
    nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
    for (const doc::Guide& g : image->doc->guides) {
        if (g.horizontal == horizontal)
            continue; // the top ruler shows the vertical guides
        // A small box at the guide, as in PSP.
        const float p = std::floor((horizontal ? origin.x : origin.y) + float(g.position) * image->zoom);
        nvgBeginPath(vg);
        if (horizontal)
            nvgRect(vg, p - 3.5f, r.y + 3.5f, 8, r.h - 7);
        else
            nvgRect(vg, r.x + 3.5f, p - 3.5f, r.w - 7, 8);
        nvgFillColor(vg, nvgRGB(uint8_t(g.color >> 16), uint8_t(g.color >> 8), uint8_t(g.color)));
        nvgFill(vg);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    }
    nvgRestore(vg);
}

// ---- Node Edit ---------------------------------------------------------------------

bool CanvasController::StartNode(WindowManager::Image* image, Rml::Vector2f ip, bool toggle)
{
    doc::Document& d = *image->doc;
    doc::Layer& l = d.Current();
    if (l.kind != doc::LayerKind::Vector || l.selectedObject.empty())
        return false;
    const std::vector<SvgNode> nodes = SelectedNodes(d);
    const float reach = 5 / image->zoom;
    auto near = [&](const std::array<float, 2>& p) { return std::fabs(p[0] - ip.x) <= reach && std::fabs(p[1] - ip.y) <= reach; };
    auto chosen = [&](int i) { return std::find(nodeSel_.begin(), nodeSel_.end(), i) != nodeSel_.end(); };
    auto begin = [&](int part) {
        object_ = {};
        object_.layer = d.CurrentIndex();
        object_.path = l.selectedObject;
        object_.markup = l.markup;
        object_.handle = -1;
        nodePart_ = part;
        action_ = Action::Object;
    };
    int hit = -1;
    for (int i = 0; hit < 0 && i < int(nodes.size()); ++i)
        if (near(nodes[size_t(i)].p))
            hit = i;
    if (rightButton_) {
        // The node menu, for the node under the mouse (chosen if it was not) or the chosen ones.
        if (hit >= 0 && !chosen(hit))
            nodeSel_ = {hit};
        OpenNodeMenu(d, startMouse_);
        return true;
    }
    // A chosen node's handle.
    for (int k : nodeSel_) {
        const SvgNode& n = nodes[size_t(k)];
        const int part = n.hasIn && near(n.in) ? 1 : n.hasOut && near(n.out) ? 2 : 0;
        if (part) {
            nodeGrab_ = k;
            begin(part);
            return true;
        }
    }
    if (hit >= 0) {
        // Ctrl or Shift adds or removes a node; a plain click chooses it (keeping a group already chosen).
        if (toggle && chosen(hit)) {
            std::erase(nodeSel_, hit);
            return true;
        }
        if (toggle)
            nodeSel_.push_back(hit);
        else if (!chosen(hit))
            nodeSel_ = {hit};
        begin(0);
        return true;
    }
    if (nodeDrawing_) {
        // Drawing Mode: a new node, after the chosen end node (or starting a new contour); drag for a curve.
        std::string svg = l.markup;
        const int after = nodeSel_.size() == 1 ? nodeSel_[0] : -1;
        const int added = SvgAddNode(svg, float(d.Width()), float(d.Height()), l.selectedObject, after, ip.x, ip.y);
        if (added < 0)
            return true;
        d.PushStructureUndo("Add Node");
        l.markup = std::move(svg);
        d.modified = true;
        nodeSel_ = {added};
        nodeGrab_ = added;
        begin(3);
        object_.undo = true;
        host_.documentChanged();
        return true;
    }
    if (!toggle)
        nodeSel_.clear();
    return false;
}

void CanvasController::OpenNodeMenu(doc::Document& d, Rml::Vector2f window)
{
    const std::vector<SvgNode> nodes = SelectedNodes(d);
    std::vector<const SvgNode*> sel;
    for (int k : nodeSel_)
        if (k >= 0 && k < int(nodes.size()))
            sel.push_back(&nodes[size_t(k)]);
    auto any = [&](auto f) { return std::any_of(sel.begin(), sel.end(), [&](const SvgNode* n) { return f(*n); }); };
    auto set = [&](const char* id, bool enabled, bool checked = false) {
        if (Rml::Element* item = doc_->GetElementById(id)) {
            if (enabled)
                item->RemoveAttribute("disabled");
            else
                item->SetAttribute("disabled", "1");
            if (checked)
                item->SetAttribute("checked", "1");
            else
                item->RemoveAttribute("checked");
        }
    };
    const bool has = !sel.empty();
    auto isEnd = [](const SvgNode& n) { return !n.closed && (n.first || n.last); };
    const bool twoEnds = sel.size() == 2 && isEnd(*sel[0]) && isEnd(*sel[1]);
    // The type all the chosen nodes have is marked (and has nothing to do).
    const char type = has && std::all_of(sel.begin(), sel.end(), [&](const SvgNode* n) { return n->type == sel[0]->type; }) ? sel[0]->type : 0;
    set("nm-drawing", true, nodeDrawing_);
    set("nm-undo", d.CanUndo());
    set("nm-redo", d.CanRedo());
    set("nm-copy", true);
    set("nm-paste", !nodeClipboard_.empty());
    set("nm-delete", has);
    set("nm-selall", !nodes.empty());
    set("nm-selnone", has);
    set("nm-join", twoEnds);
    set("nm-merge", twoEnds);
    set("nm-break", any([](const SvgNode& n) { return n.closed || (!n.first && !n.last); }));
    set("nm-close", any([](const SvgNode& n) { return !n.closed; }));
    set("nm-revcontour", has);
    set("nm-revpath", true);
    set("nm-asym", any([](const SvgNode& n) { return n.before || n.after; }) && type != 'a', type == 'a');
    set("nm-sym", any([](const SvgNode& n) { return n.before || n.after; }) && type != 's', type == 's');
    set("nm-cusp", has && type != 'c', type == 'c');
    set("nm-tangent", any([](const SvgNode& n) { return n.before && n.after && n.curveBefore != n.curveAfter; }) && type != 't', type == 't');
    set("nm-toline", any([](const SvgNode& n) { return n.curveBefore || n.curveAfter; }));
    set("nm-linebefore", any([](const SvgNode& n) { return n.curveBefore; }));
    set("nm-lineafter", any([](const SvgNode& n) { return n.curveAfter; }));
    // As in PSP, a curve already there shows its mark.
    const bool allCurveBefore = has && std::all_of(sel.begin(), sel.end(), [](const SvgNode* n) { return n->curveBefore; });
    const bool allCurveAfter = has && std::all_of(sel.begin(), sel.end(), [](const SvgNode* n) { return n->curveAfter; });
    set("nm-curvebefore", any([](const SvgNode& n) { return n.before && !n.curveBefore; }), allCurveBefore);
    set("nm-curveafter", any([](const SvgNode& n) { return n.after && !n.curveAfter; }), allCurveAfter);
    if (host_.popup)
        host_.popup("m-node", window.x, window.y);
}

const char* CanvasController::NodeKeyCommand(int key, bool ctrl, bool shift, bool alt)
{
    struct Key {
        bool ctrl, shift, alt;
        int key;
        const char* cmd;
    };
    static const Key keys[] = {
        {true, false, false, GLFW_KEY_E, "node.drawing"},
        {true, false, false, GLFW_KEY_Z, "node.undo"},
        {true, false, true, GLFW_KEY_Z, "node.redo"},
        {true, false, false, GLFW_KEY_C, "node.copy"},
        {true, false, false, GLFW_KEY_V, "node.paste"},
        {false, false, false, GLFW_KEY_DELETE, "node.delete"},
        {true, false, false, GLFW_KEY_A, "node.selectall"},
        {true, false, false, GLFW_KEY_D, "node.selectnone"},
        {true, false, false, GLFW_KEY_J, "node.join"},
        {true, false, false, GLFW_KEY_M, "node.merge"},
        {true, false, false, GLFW_KEY_K, "node.break"},
        {true, true, false, GLFW_KEY_C, "node.close"},
        {true, false, false, GLFW_KEY_R, "node.reversecontour"},
        {true, true, false, GLFW_KEY_R, "node.reversepath"},
        {true, true, false, GLFW_KEY_S, "node.asymmetric"},
        {true, false, false, GLFW_KEY_S, "node.symmetric"},
        {true, false, false, GLFW_KEY_X, "node.cusp"},
        {true, false, false, GLFW_KEY_T, "node.tangent"},
        {true, false, false, GLFW_KEY_L, "node.toline"},
        {true, false, false, GLFW_KEY_B, "node.linebefore"},
        {true, false, false, GLFW_KEY_F, "node.lineafter"},
        {true, false, false, GLFW_KEY_1, "node.curvebefore"},
        {true, false, false, GLFW_KEY_2, "node.curveafter"},
        {false, false, false, GLFW_KEY_F5, "node.refresh"},
        {true, false, false, GLFW_KEY_Q, "node.quit"},
    };
    for (const Key& k : keys)
        if (k.key == key && k.ctrl == ctrl && k.shift == shift && k.alt == alt)
            return k.cmd;
    return nullptr;
}

bool CanvasController::NodeCommand(const std::string& cmd)
{
    WindowManager::Image* image = windows_.Active();
    if (!nodeEdit_ || !image)
        return false;
    doc::Document& d = *image->doc;
    doc::Layer& l = d.Current();
    if (l.kind != doc::LayerKind::Vector || l.selectedObject.empty())
        return false;
    const float w = float(d.Width()), h = float(d.Height());
    // A change to the layer's SVG, undoable; the object goes when its last node does.
    auto commit = [&](std::string svg, const char* name) {
        if (svg == l.markup)
            return;
        const size_t before = SvgObjects(l.markup).size();
        d.PushStructureUndo(name);
        l.markup = std::move(svg);
        d.modified = true;
        if (SvgObjects(l.markup).size() < before && SvgObjectNodes(l.markup, w, h, l.selectedObject).empty()) {
            l.selectedObject.clear();
            nodeEdit_ = false;
            nodeSel_.clear();
        }
        host_.documentChanged();
    };
    static const std::pair<const char*, std::pair<SvgNodeOp, const char*>> ops[] = {
        {"node.delete", {SvgNodeOp::Delete, "Delete Nodes"}}, {"node.join", {SvgNodeOp::Join, "Join Nodes"}},
        {"node.merge", {SvgNodeOp::Merge, "Merge Nodes"}}, {"node.break", {SvgNodeOp::Break, "Break"}},
        {"node.close", {SvgNodeOp::Close, "Close Contour"}}, {"node.reversecontour", {SvgNodeOp::ReverseContour, "Reverse Contour"}},
        {"node.reversepath", {SvgNodeOp::ReversePath, "Reverse Path"}}, {"node.symmetric", {SvgNodeOp::Symmetric, "Symmetric Node"}},
        {"node.asymmetric", {SvgNodeOp::Asymmetric, "Asymmetric Node"}}, {"node.cusp", {SvgNodeOp::Cusp, "Cusp Node"}},
        {"node.tangent", {SvgNodeOp::Tangent, "Smooth Node"}}, {"node.toline", {SvgNodeOp::ToLine, "Convert To Line"}},
        {"node.linebefore", {SvgNodeOp::LineBefore, "Line Before"}}, {"node.lineafter", {SvgNodeOp::LineAfter, "Line After"}},
        {"node.curvebefore", {SvgNodeOp::CurveBefore, "Curve Before"}}, {"node.curveafter", {SvgNodeOp::CurveAfter, "Curve After"}},
    };
    for (const auto& [name, op] : ops)
        if (cmd == name) {
            std::string svg = l.markup;
            std::vector<int> sel = nodeSel_;
            if (!EditSvgNodes(svg, w, h, l.selectedObject, sel, op.first)) {
                host_.status(op.first == SvgNodeOp::Join || op.first == SvgNodeOp::Merge ? "Choose the two end nodes to join (Ctrl+click the second)."
                                                                                     : "That does not apply to the chosen nodes.");
                return true;
            }
            nodeSel_ = sel;
            commit(std::move(svg), op.second);
            return true;
        }
    if (cmd == "node.drawing") {
        nodeDrawing_ = !nodeDrawing_;
        host_.status(nodeDrawing_ ? "Drawing Mode: click to add nodes (after a chosen end node, or a new contour); drag for curves."
                                  : "Drawing Mode is off.");
    } else if (cmd == "node.undo") {
        Undo();
    } else if (cmd == "node.redo") {
        Redo();
    } else if (cmd == "node.copy") {
        nodeClipboard_ = SvgNodesCopy(l.markup, w, h, l.selectedObject, nodeSel_);
    } else if (cmd == "node.paste") {
        if (nodeClipboard_.empty())
            return true;
        std::string svg = l.markup;
        std::vector<int> sel;
        if (SvgNodesPaste(svg, w, h, l.selectedObject, nodeSel_.empty() ? -1 : nodeSel_[0], nodeClipboard_, 10, 10, sel)) {
            commit(std::move(svg), "Paste Nodes");
            nodeSel_ = sel;
        }
    } else if (cmd == "node.selectall") {
        nodeSel_.clear();
        for (int i = 0; i < int(SelectedNodes(d).size()); ++i)
            nodeSel_.push_back(i);
    } else if (cmd == "node.selectnone") {
        nodeSel_.clear();
    } else if (cmd == "node.refresh") {
        objectCache_ = {};
    } else if (cmd == "node.quit") {
        nodeEdit_ = false;
        nodeSel_.clear();
        nodeDrawing_ = false;
    } else {
        return false;
    }
    return true;
}

bool CanvasController::StartObjectHandle(WindowManager::Image* image, Rml::Vector2f ip, bool shift)
{
    doc::Document& d = *image->doc;
    std::array<float, 4> box{};
    if (nodeEdit_ || !SelectedObjectBox(d, box))
        return false;
    const int handle = ObjectHandleAt(box, ip, image->zoom);
    if (handle < 0 || handle == 8)
        return false;
    object_ = {};
    object_.layer = d.CurrentIndex();
    object_.path = d.Current().selectedObject;
    object_.markup = d.Current().markup;
    object_.handle = handle;
    object_.shift = shift;
    object_.box = box;
    action_ = Action::Object;
    return true;
}

bool CanvasController::StartObject(WindowManager::Image* image, Rml::Vector2f ip, bool shift)
{
    doc::Document& d = *image->doc;
    const float w = float(d.Width()), h = float(d.Height());
    auto begin = [&](int layer, const std::string& path, int handle) {
        doc::Layer& l = d.Layers()[size_t(layer)];
        object_ = {};
        object_.layer = layer;
        object_.path = path;
        object_.markup = l.markup;
        object_.handle = handle;
        object_.shift = shift;
        SvgObjectBox(l.markup, w, h, path, object_.box);
        action_ = Action::Object;
    };
    // Node Edit: nodes and handles first.
    if (nodeEdit_ && StartNode(image, ip, shift || ctrlPress_))
        return true;
    // The selected object's handles come first.
    std::array<float, 4> box{};
    const bool selected = SelectedObjectBox(d, box);
    const int handle = selected && !nodeEdit_ ? ObjectHandleAt(box, ip, image->zoom) : -1;
    if (handle >= 0 && handle != 8) {
        begin(d.CurrentIndex(), d.Current().selectedObject, handle);
        return true;
    }
    // The object under the mouse: on the current vector layer, else the topmost vector layer with one there.
    std::vector<int> order{d.CurrentIndex()};
    for (int i = d.LayerCount() - 1; i >= 0; --i)
        if (i != d.CurrentIndex())
            order.push_back(i);
    const float tolerance = 3 / image->zoom;
    for (int i : order) {
        doc::Layer& l = d.Layers()[size_t(i)];
        if (l.kind != doc::LayerKind::Vector || !l.visible)
            continue;
        const std::string path = SvgObjectAt(l.markup, w, h, ip.x, ip.y, tolerance);
        if (path.empty())
            continue;
        // A second press on the same object, quickly and in place: Vector Properties, as in PSP.
        if (l.selectedObject == path && d.CurrentIndex() == i && now_ - objectClickTime_ < 0.5 &&
            std::hypot(startMouse_.x - objectClickAt_.x, startMouse_.y - objectClickAt_.y) < 4 && host_.objectProperties) {
            objectClickTime_ = -1;
            host_.objectProperties(i, path);
            return true;
        }
        objectClickTime_ = now_;
        objectClickAt_ = startMouse_;
        if (d.CurrentIndex() != i)
            d.SetCurrent(i);
        if (l.selectedObject != path) {
            nodeEdit_ = false;
            nodeSel_.clear();
            nodeDrawing_ = false;
        }
        l.selectedObject = path;
        begin(i, path, 8);
        host_.documentChanged();
        return true;
    }
    // Inside the selected object's box (between its shapes): drag it.
    if (handle == 8) {
        begin(d.CurrentIndex(), d.Current().selectedObject, 8);
        return true;
    }
    // Nothing there: no object selected.
    if (d.Current().kind == doc::LayerKind::Vector && !d.Current().selectedObject.empty()) {
        d.Current().selectedObject.clear();
        host_.documentChanged();
    }
    nodeEdit_ = false;
    return true;
}

void CanvasController::DragObject(Rml::Vector2f ip)
{
    if (!target_ || object_.layer < 0 || object_.layer >= target_->doc->LayerCount())
        return;
    doc::Document& d = *target_->doc;
    if (nodeEdit_) {
        // A node or handle follows the mouse (from the SVG as it was at the press).
        if (object_.handle != -1 || nodePart_ < 0 || (ip.x == startImage_.x && ip.y == startImage_.y && nodePart_ != 3))
            return;
        std::string markup = object_.markup;
        const float w = float(d.Width()), h = float(d.Height());
        bool ok = false;
        if (nodePart_ == 0) {
            ok = MoveSvgNodes(markup, w, h, object_.path, nodeSel_, 0, ip.x - startImage_.x, ip.y - startImage_.y, 0, 0);
        } else if (nodePart_ == 3) {
            // A node just added in Drawing Mode: dragging pulls out its handles (a smooth node).
            std::vector<int> one{nodeGrab_};
            if (std::hypot(ip.x - startImage_.x, ip.y - startImage_.y) * target_->zoom < 2)
                return;
            ok = EditSvgNodes(markup, w, h, object_.path, one, SvgNodeOp::Symmetric);
            const std::vector<SvgNode> nodes = SvgObjectNodes(markup, w, h, object_.path);
            if (ok && nodeGrab_ < int(nodes.size())) {
                const SvgNode& n = nodes[size_t(nodeGrab_)];
                ok = n.after ? MoveSvgNodes(markup, w, h, object_.path, one, 2, 0, 0, ip.x, ip.y)
                             : MoveSvgNodes(markup, w, h, object_.path, one, 1, 0, 0, 2 * n.p[0] - ip.x, 2 * n.p[1] - ip.y);
            }
        } else {
            ok = MoveSvgNodes(markup, w, h, object_.path, {nodeGrab_}, nodePart_, 0, 0, ip.x, ip.y);
        }
        if (!ok)
            return;
        if (!object_.undo) {
            d.PushStructureUndo("Node Edit");
            object_.undo = true;
        }
        d.Layers()[size_t(object_.layer)].markup = std::move(markup);
        d.modified = true;
        return;
    }
    const float dx = ip.x - startImage_.x, dy = ip.y - startImage_.y;
    const std::array<float, 4>& b = object_.box;
    // Shift or Ctrl, at the press or held now (pressed or let go during the drag).
    const bool shift = object_.shift || (host_.shiftHeld && host_.shiftHeld());
    const bool keep = shift || (host_.ctrlHeld && host_.ctrlHeld());
    std::array<float, 6> a{1, 0, 0, 1, dx, dy};
    if (object_.handle == 8 && (grid_.snapGrid || grid_.snapGuides)) {
        // The chosen point of the object's box snaps (Grid and Guide Properties: Snap).
        const int sp = std::clamp(grid_.snapPoint, 0, 8);
        const float ax = b[0] + (b[2] - b[0]) * float(sp % 3) / 2, ay = b[1] + (b[3] - b[1]) * float(sp / 3) / 2;
        const Rml::Vector2f snapped = Snap(d, {ax + dx, ay + dy});
        a[4] = snapped.x - ax;
        a[5] = snapped.y - ay;
    }
    if (object_.handle == 9) {
        // Rotate about the box's centre by the angle the mouse turned (Shift: in steps of 15 degrees).
        const float cx = (b[0] + b[2]) / 2, cy = (b[1] + b[3]) / 2;
        float angle = std::atan2(ip.y - cy, ip.x - cx) - std::atan2(startImage_.y - cy, startImage_.x - cx);
        if (shift) {
            const float step = std::numbers::pi_v<float> / 12;
            angle = std::round(angle / step) * step;
        }
        const float c = std::cos(angle), s = std::sin(angle);
        a = {c, s, -s, c, cx - c * cx + s * cy, cy - s * cx - c * cy};
    } else if (object_.handle >= 0 && object_.handle < 8) {
        // Resize: the dragged corner or edge follows the mouse, the opposite one stays.
        std::array<float, 4> n = b;
        const int hd = object_.handle;
        if (hd == 0 || hd == 3 || hd == 7)
            n[0] += dx;
        if (hd == 1 || hd == 2 || hd == 5)
            n[2] += dx;
        if (hd == 0 || hd == 1 || hd == 4)
            n[1] += dy;
        if (hd == 2 || hd == 3 || hd == 6)
            n[3] += dy;
        const float bw = std::max(1e-3f, b[2] - b[0]), bh = std::max(1e-3f, b[3] - b[1]);
        // Signed: dragged past the opposite side, the object turns over (mirrored about that side), as in PSP. Never
        // thinner than a pixel.
        auto scale = [](float size, float was) {
            const float k = size / was;
            return std::abs(size) < 1 ? std::copysign(1.f / was, k == 0 ? 1.f : k) : k;
        };
        float kx = scale(n[2] - n[0], bw), ky = scale(n[3] - n[1], bh);
        // The fixed point: the corner or edge opposite the handle.
        float fx = (hd == 0 || hd == 3 || hd == 7) ? b[2] : b[0];
        float fy = (hd == 0 || hd == 1 || hd == 4) ? b[3] : b[1];
        if (keep && hd < 4) {
            // Shift or Ctrl on a corner: the proportions kept (each way keeping whether it turned over).
            const float k = std::max(std::abs(kx), std::abs(ky));
            kx = std::copysign(k, kx), ky = std::copysign(k, ky);
        } else if (keep) {
            // On an edge: the other way grows as much, about the middle.
            if (hd == 4 || hd == 6)
                kx = std::abs(ky), fx = (b[0] + b[2]) / 2;
            else
                ky = std::abs(kx), fy = (b[1] + b[3]) / 2;
        } else {
            if (hd == 4 || hd == 6)
                kx = 1;
            if (hd == 5 || hd == 7)
                ky = 1;
        }
        a = {kx, 0, 0, ky, fx - kx * fx, fy - ky * fy};
    }
    if (a == std::array<float, 6>{1, 0, 0, 1, 0, 0} && !object_.undo)
        return;
    std::string markup = object_.markup;
    if (!TransformSvgObject(markup, float(d.Width()), float(d.Height()), object_.path, a))
        return;
    if (!object_.undo) {
        d.PushStructureUndo(object_.handle == 8 ? "Move Object" : object_.handle == 9 ? "Rotate Object" : "Resize Object");
        object_.undo = true;
    }
    d.Layers()[size_t(object_.layer)].markup = std::move(markup);
    d.modified = true;
}

void CanvasController::DrawObject(NVGcontext* vg, WindowManager::Image* image, const Rect& r)
{
    doc::Document& d = *image->doc;
    if (image != windows_.Active())
        return;
    std::array<float, 4> box{};
    if (!SelectedObjectBox(d, box))
        return;
    const float zoom = image->zoom;
    auto sx = [&](float x) { return r.x + x * zoom; };
    auto sy = [&](float y) { return r.y + y * zoom; };
    nvgSave(vg);
    if (nodeEdit_) {
        // Node Edit: the object's paths as lines, a handle on every node.
        const doc::Layer& l = d.Current();
        const std::vector<SvgOutline> outlines = SvgObjectOutlines(l.markup, float(d.Width()), float(d.Height()), l.selectedObject);
        nvgBeginPath(vg);
        for (const SvgOutline& o : outlines)
            for (const SvgOutline::Segment& s : o.segments) {
                if (s.op == 'M')
                    nvgMoveTo(vg, sx(s.p[0]), sy(s.p[1]));
                else if (s.op == 'L')
                    nvgLineTo(vg, sx(s.p[0]), sy(s.p[1]));
                else if (s.op == 'C')
                    nvgBezierTo(vg, sx(s.p[0]), sy(s.p[1]), sx(s.p[2]), sy(s.p[3]), sx(s.p[4]), sy(s.p[5]));
                else
                    nvgClosePath(vg);
            }
        nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 200));
        nvgStrokeWidth(vg, 3);
        nvgStroke(vg);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        // The nodes; the chosen ones filled, with their handles.
        const std::vector<SvgNode> nodes = SelectedNodes(d);
        std::erase_if(nodeSel_, [&](int k) { return k < 0 || k >= int(nodes.size()); }); // the object changed (undo)
        auto px = [&](const std::array<float, 2>& p) { return std::array<float, 2>{std::floor(sx(p[0])) + .5f, std::floor(sy(p[1])) + .5f}; };
        for (int k : nodeSel_) {
            const SvgNode& n = nodes[size_t(k)];
            const auto c = px(n.p);
            for (int side = 0; side < 2; ++side) {
                if (!(side == 0 ? n.hasIn : n.hasOut))
                    continue;
                const auto hp = px(side == 0 ? n.in : n.out);
                nvgBeginPath(vg);
                nvgMoveTo(vg, c[0], c[1]);
                nvgLineTo(vg, hp[0], hp[1]);
                nvgStrokeColor(vg, nvgRGB(0, 0, 255));
                nvgStrokeWidth(vg, 1);
                nvgStroke(vg);
                nvgBeginPath(vg);
                nvgCircle(vg, hp[0], hp[1], 3);
                nvgFillColor(vg, nvgRGB(255, 255, 255));
                nvgFill(vg);
                nvgStrokeColor(vg, nvgRGB(0, 0, 255));
                nvgStroke(vg);
            }
        }
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto c = px(nodes[i].p);
            const bool chosen = std::find(nodeSel_.begin(), nodeSel_.end(), int(i)) != nodeSel_.end();
            nvgBeginPath(vg);
            nvgRect(vg, c[0] - 3, c[1] - 3, 6, 6);
            nvgFillColor(vg, chosen ? nvgRGB(0, 0, 0) : nvgRGB(255, 255, 255));
            nvgFill(vg);
            nvgStrokeColor(vg, nvgRGB(0, 0, 0));
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
        }
    } else {
        // The selection box, with handles at the corners and the middles of the edges.
        const std::vector<doc::PointF> corners{{box[0], box[1]}, {box[2], box[1]}, {box[2], box[3]}, {box[0], box[3]}};
        DrawAntsPolygon(vg, r, zoom, corners, true);
        const float cx = (box[0] + box[2]) / 2, cy = (box[1] + box[3]) / 2;
        const float hx[8] = {box[0], box[2], box[2], box[0], cx, box[2], cx, box[0]};
        const float hy[8] = {box[1], box[1], box[3], box[3], box[1], cy, box[3], cy};
        // The rotation handle at the end of a line from the centre.
        const Rml::Vector2f rot = RotationHandle(box, zoom);
        nvgBeginPath(vg);
        nvgMoveTo(vg, std::floor(sx(cx)) + .5f, std::floor(sy(cy)) + .5f);
        nvgLineTo(vg, std::floor(sx(rot.x)) + .5f, std::floor(sy(rot.y)) + .5f);
        nvgStrokeColor(vg, nvgRGB(0, 0, 0));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
        float hx9[9], hy9[9];
        std::copy(hx, hx + 8, hx9);
        std::copy(hy, hy + 8, hy9);
        hx9[8] = rot.x;
        hy9[8] = rot.y;
        for (int i = 0; i < 9; ++i) {
            const float x = std::floor(sx(hx9[i])), y = std::floor(sy(hy9[i]));
            nvgBeginPath(vg);
            nvgRect(vg, x - 3, y - 3, 7, 7);
            nvgFillColor(vg, nvgRGB(0, 0, 0));
            nvgFill(vg);
            nvgBeginPath(vg);
            nvgRect(vg, x - 2.5f, y - 2.5f, 6, 6);
            nvgStrokeColor(vg, nvgRGB(255, 255, 255));
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
        }
    }
    nvgRestore(vg);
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
    if (ReadCheck("opt-vector", true) && !d.Paletted()) {
        doc::Layer& layer = VectorLayerForObject(d, "Preset Shapes");
        // The box in the layer's own SVG units (it may have a viewBox).
        float sx = 1, sy = 1, ox = 0, oy = 0;
        SvgUnitsOnImage(layer.markup, float(w), float(h), sx, sy, ox, oy);
        ShapeStyle style;
        style.retain = ReadCheck("opt-retain", true);
        style.antialias = ReadCheck("opt-aa", true);
        style.strokeWidth = float(ReadNum("opt-width", 1)) / std::max(0.001f, (sx + sy) / 2);
        style.strokeColor = host_.nullStyle(false) ? "none" : std::format("#{:06x}", host_.foreground() & 0xFFFFFF);
        style.stroke = ReadCheck("opt-stroke", true);
        style.fill = host_.nullStyle(true) ? "none" : std::format("#{:06x}", host_.background() & 0xFFFFFF);
        std::string id = shape->name;
        std::replace(id.begin(), id.end(), ' ', '_');
        id = UniqueSvgId(layer.markup, id);
        const std::string element = ShapeElement(*shape, (startImage_.x - ox) / sx, (startImage_.y - oy) / sy, (shapeEnd_.x - ox) / sx,
            (shapeEnd_.y - oy) / sy, style, id);
        std::string path;
        if (AppendSvgObject(layer.markup, element, path)) {
            layer.selectedObject = path;
            // Without Retain style, gradient and pattern styles too (as paint servers in the layer's <defs>).
            if (!style.retain && host_.stylePaints)
                host_.stylePaints(d, d.CurrentIndex(), path, style.stroke);
        }
        d.modified = true;
        host_.documentChanged();
        return;
    }
    // As pixels, on a raster layer.
    if (d.Current().kind != doc::LayerKind::Raster) {
        host_.status("Shapes drawn as pixels need a raster layer (or tick Create as vector).");
        return;
    }
    std::string markup = ShapeMarkup(false);
    if (!ReadCheck("opt-retain", true) && host_.styleSvg) {
        // Gradient and pattern styles: given to the shape (as Create as vector would), then drawn.
        std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)", markup);
        if (host_.styleSvg(svg, w, h, "0", ReadCheck("opt-stroke", true))) {
            const size_t open = svg.find('>'), close = svg.rfind("</svg>");
            if (open != std::string::npos && close != std::string::npos && close > open)
                markup = svg.substr(open + 1, close - open - 1);
        }
    }
    PaintSvgOnLayer(d, markup, ReadCheck("opt-aa", true), "Preset Shapes");
}

doc::Layer& CanvasController::VectorLayerForObject(doc::Document& d, const char* undoName)
{
    // Into the current vector layer, or a new one above the current layer.
    d.PushStructureUndo(undoName);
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
    return d.Current();
}

bool CanvasController::PaintSvgOnLayer(doc::Document& d, const std::string& element, bool aa, const char* undoName)
{
    const int w = d.Width(), h = d.Height();
    std::vector<doc::Rgba> px;
    const std::string svg = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg">{}</svg>)", element);
    if (!host_.rasterizeSvg || !host_.rasterizeSvg(svg, w, h, px))
        return false;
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
    d.Invalidate(changed); // EndEdit records the undo step; the composite must be redrawn here
    d.EndEdit(undoName, changed);
    host_.documentChanged();
    return true;
}

double CanvasController::FrameDue(double now, double lastFrame) const
{
    if (Busy())
        return 0; // a tool at work (the airbrush sprays while the mouse is still)
    // Ants drawn in the last frame march on: due when they take their next step.
    if (antsDrawnAt_ < 0 || antsDrawnAt_ != lastFrame)
        return 1e9;
    const double step = std::floor(antsDrawnAt_ * kAntsSteps);
    return std::max(0.0, (step + 1) / kAntsSteps - now);
}

void CanvasController::Update(double now)
{
    const double frame = std::clamp(now - now_, 0.0, 0.05);
    now_ = now;
    AutoScroll(frame);
    // The airbrush sprays every frame while the button is held, moving or not: the frame's time spread along
    // the way the mouse went, so a fast pass leaves less paint than a slow one.
    if (action_ == Action::Airbrush && stroke_ && target_) {
        const Rml::Vector2f ip = windows_.ToImage(target_, lastMouse_);
        SprayTo({ip.x, ip.y});
    }
    // Oil Brush: the bristles and the paint move on, 60 steps a second.
    if (oilGpu_ && target_ && action_ == Action::Stroke) {
        gpu::OilAdvance(std::clamp(now - lastDab_, 0.0, 0.1));
        lastDab_ = now;
    }
    if (oil_ && target_ && action_ == Action::Stroke) {
        oil_->Advance(std::clamp(now - lastDab_, 0.0, 0.1));
        lastDab_ = now;
    }
    // Art Brush: Ribbon's followers and Spray go on while the button is held.
    if (art_ && target_ && action_ == Action::Stroke) {
        art_->Tick(std::clamp(now - lastDab_, 0.0, 0.1));
        lastDab_ = now;
    }
}

void CanvasController::AutoScroll(double seconds)
{
    // Dragging out a selection, crop, shape or scratch box near or past the window's edge scrolls the image along
    // (faster the further out), so the far edge can be placed precisely while zoomed in.
    const bool dragging = action_ == Action::Select || action_ == Action::Freehand || action_ == Action::CropDraw || action_ == Action::Shape ||
                          action_ == Action::Scratch;
    if (!dragging || !target_ || seconds <= 0)
        return;
    Rml::Element* vp = windows_.Viewport(target_);
    if (!vp)
        return;
    const Rml::Vector2f p = vp->GetAbsoluteOffset(Rml::BoxArea::Padding);
    const float w = vp->GetClientWidth(), h = vp->GetClientHeight();
    constexpr float kMargin = 12;
    auto speed = [&](float at, float lo, float hi) {
        const float beyond = at < lo + kMargin ? at - (lo + kMargin) : at > hi - kMargin ? at - (hi - kMargin) : 0.f;
        return std::clamp(beyond * 15, -3000.f, 3000.f); // pixels a second
    };
    const float vx = speed(mouse_.x, p.x, p.x + w), vy = speed(mouse_.y, p.y, p.y + h);
    if (vx == 0 && vy == 0)
        return;
    const float left = vp->GetScrollLeft(), top = vp->GetScrollTop();
    vp->SetScrollLeft(left + vx * float(seconds));
    vp->SetScrollTop(top + vy * float(seconds));
    if (vp->GetScrollLeft() != left || vp->GetScrollTop() != top)
        OnMouseMove(mouse_); // the point under the pointer moved: the drag follows it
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
    deform_ = {};
    deform_.image = image;
    deform_.session = ++deformSessions_;
    deform_.layer = d.CurrentIndex();
    deform_.original = layer.px;
    if (layer.HasFloatContent()) {
        // A floating selection: all of it, also what lies past the image's edges (as in PSP, the box goes round
        // the whole of it). Its part on the image may have been painted since it was placed: that is taken as it is.
        deform_.floating = true;
        deform_.srcX = layer.floatX, deform_.srcY = layer.floatY, deform_.srcW = layer.floatW, deform_.srcH = layer.floatH;
        deform_.source = layer.floatPx;
        deform_.sourceMask = layer.floatMask;
        const std::vector<uint8_t>& mask = d.SelectionMask();
        const doc::IRect on = doc::IRect{layer.floatX, layer.floatY, layer.floatX + layer.floatW, layer.floatY + layer.floatH}.Intersect(d.Bounds());
        for (int y = on.y0; y < on.y1; ++y)
            for (int x = on.x0; x < on.x1; ++x) {
                const size_t i = size_t(y - layer.floatY) * layer.floatW + (x - layer.floatX), j = size_t(y) * d.Width() + x;
                deform_.source[i] = layer.px[j];
                deform_.sourceMask[i] = mask.empty() ? 0 : mask[j];
            }
        // Pixels the selection leaves out are not part of it.
        for (size_t i = 0; i < deform_.source.size(); ++i)
            if (!deform_.sourceMask[i])
                deform_.source[i].a = 0;
        deform_.from = doc::ContentBounds(deform_.source, deform_.srcW, deform_.srcH);
        if (deform_.from.Empty())
            deform_.from = {0, 0, deform_.srcW, deform_.srcH};
        deform_.from = {deform_.from.x0 + deform_.srcX, deform_.from.y0 + deform_.srcY, deform_.from.x1 + deform_.srcX, deform_.from.y1 + deform_.srcY};
        // Undone as a whole on Apply (PushCanvasUndo): its content outside the image changes too.
        deform_.cleared.assign(layer.px.size(), doc::Rgba{255, 255, 255, 0});
    } else {
        d.BeginEdit();
        deform_.source = layer.px;
        deform_.srcW = d.Width(), deform_.srcH = d.Height();
        deform_.from = doc::ContentBounds(layer.px, d.Width(), d.Height());
        deform_.cleared = layer.px;
        for (int y = deform_.from.y0; y < deform_.from.y1; ++y)
            for (int x = deform_.from.x0; x < deform_.from.x1; ++x)
                deform_.cleared[size_t(y) * d.Width() + x] = {0, 0, 0, 0};
    }
    deform_.quad = doc::QuadFromRect(deform_.from);
    deform_.pivot = {(deform_.from.x0 + deform_.from.x1) / 2.f, (deform_.from.y0 + deform_.from.y1) / 2.f};
    deform_.drawn = deform_.from;
    return true;
}

doc::WarpQuality CanvasController::DeformQuality() const
{
    return doc::WarpQuality(std::clamp(ReadSelect("opt-deformtype", 1), 0, 4));
}

void CanvasController::HideDeform()
{
    // The content off the layer while dragging (the GPU draws it on the box); drawn into it again on release.
    doc::Document& d = *deform_.image->doc;
    doc::Layer& layer = d.Layers()[size_t(deform_.layer)];
    const doc::IRect area = deform_.drawn.Intersect(d.Bounds());
    for (int y = area.y0; y < area.y1; ++y)
        std::copy_n(&deform_.cleared[size_t(y) * d.Width() + area.x0], area.W(), &layer.px[size_t(y) * d.Width() + area.x0]);
    deform_.touched = deform_.touched.Union(area);
    deform_.drawn = {};
    deform_.hidden = true;
    d.Invalidate(area);
}

void CanvasController::RenderDeform(bool dragging)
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
    // Bilinear while dragging keeps it quick (Pixel stays Pixel, so its hard edges show).
    doc::WarpQuality quality = DeformQuality();
    if (dragging && quality != doc::WarpQuality::Pixel)
        quality = doc::WarpQuality::Bilinear;
    doc::WarpBuffer(deform_.source, deform_.srcW, deform_.srcH, deform_.srcX, deform_.srcY, deform_.from, deform_.quad, layer.px,
        d.Width(), d.Height(), 0, 0, area, quality);
    deform_.drawn = now;
    deform_.hidden = false;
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
    // While dragging the GPU draws the content on the box (DrawDeformPreview); the layer gets it on release.
    if (!deform_.hidden)
        HideDeform();
}

void CanvasController::DrawDeformPreview(NVGcontext* vg, const Rect& r, float zoom)
{
    // The content's texture, once a session (and again if the Resize type changes between nearest and smooth).
    const int flags = DeformQuality() == doc::WarpQuality::Pixel ? NVG_IMAGE_NEAREST : 0;
    if (deformTexture_ >= 0 && (deformTextureSession_ != deform_.session || deformTextureFlags_ != flags)) {
        nvgDeleteImage(vg, deformTexture_);
        deformTexture_ = -1;
    }
    if (deformTexture_ < 0 && (deformTextureSession_ != deform_.session || deformTextureFlags_ != flags)) {
        deformTextureSession_ = deform_.session;
        deformTextureFlags_ = flags;
        if (deform_.srcW <= 16384 && deform_.srcH <= 16384) {
            const int tex = nvgCreateImageRGBA(vg, deform_.srcW, deform_.srcH, flags, reinterpret_cast<const unsigned char*>(deform_.source.data()));
            deformTexture_ = tex > 0 ? tex : -1;
        }
    }
    if (deformTexture_ < 0)
        return;
    doc::Document& d = *deform_.image->doc;
    const doc::Layer& layer = d.Layers()[size_t(deform_.layer)];
    if (!layer.visible)
        return;
    const doc::Quad& q = deform_.quad;
    const doc::Mat3 m = doc::SquareToQuad(q);
    auto at = [&](float u, float v) {
        const double w = m[6] * u + m[7] * v + m[8];
        return doc::PointF{r.x + float((m[0] * u + m[1] * v + m[2]) / w) * zoom, r.y + float((m[3] * u + m[4] * v + m[5]) / w) * zoom};
    };
    // A parallelogram (moved, turned, scaled, skewed) is one affine piece; a perspective box is drawn in small pieces,
    // each affine.
    const bool affine = std::abs(q[0].x + q[2].x - q[1].x - q[3].x) < 0.5f && std::abs(q[0].y + q[2].y - q[1].y - q[3].y) < 0.5f;
    const int n = affine ? 1 : 24;
    const doc::IRect& f = deform_.from;
    const float fw = float(f.W()), fh = float(f.H());
    nvgSave(vg);
    // A layer's content stays inside the image; a floating selection's may reach past it.
    if (!deform_.floating)
        nvgIntersectScissor(vg, r.x, r.y, float(d.Width()) * zoom, float(d.Height()) * zoom);
    nvgShapeAntiAlias(vg, affine ? 1 : 0); // pieces drawn without soft edges meet without seams
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const float u0 = float(i) / float(n), u1 = float(i + 1) / float(n), v0 = float(j) / float(n), v1 = float(j + 1) / float(n);
            const doc::PointF s00 = at(u0, v0), s10 = at(u1, v0), s01 = at(u0, v1);
            // The piece's source rectangle (image pixels) onto the screen: its top-left corner and two edges.
            const float x0 = float(f.x0) + u0 * fw, y0 = float(f.y0) + v0 * fh, cw = (u1 - u0) * fw, ch = (v1 - v0) * fh;
            const float ax = (s10.x - s00.x) / cw, ay = (s10.y - s00.y) / cw, cx = (s01.x - s00.x) / ch, cy = (s01.y - s00.y) / ch;
            nvgSave(vg);
            nvgTransform(vg, ax, ay, cx, cy, s00.x - ax * x0 - cx * y0, s00.y - ay * x0 - cy * y0);
            // Pieces overlap by half a screen pixel so none shows a gap.
            const float padX = affine ? 0.f : 0.5f / std::max(1e-3f, std::hypot(ax, ay)), padY = affine ? 0.f : 0.5f / std::max(1e-3f, std::hypot(cx, cy));
            nvgBeginPath(vg);
            nvgRect(vg, x0 - padX, y0 - padY, cw + 2 * padX, ch + 2 * padY);
            nvgFillPaint(vg, nvgImagePattern(vg, float(deform_.srcX), float(deform_.srcY), float(deform_.srcW), float(deform_.srcH), 0, deformTexture_,
                                 layer.opacity));
            nvgFill(vg);
            nvgRestore(vg);
        }
    nvgShapeAntiAlias(vg, 1);
    nvgRestore(vg);
}

void CanvasController::DrawDeform(NVGcontext* vg, const Rect& r, float zoom)
{
    if (deform_.hidden)
        DrawDeformPreview(vg, r, zoom);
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
    if (deform_.hidden && deformTexture_ < 0) {
        // No texture for the GPU to draw (too big for it): the box's diagonals show where it goes meanwhile.
        for (int i = 0; i < 2; ++i) {
            const doc::PointF a = screen(q[size_t(i)]), b = screen(q[size_t(i + 2)]);
            nvgMoveTo(vg, std::floor(a.x) + .5f, std::floor(a.y) + .5f);
            nvgLineTo(vg, std::floor(b.x) + .5f, std::floor(b.y) + .5f);
        }
    }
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
    if (moved && deform_.floating && deform_.layer < d.LayerCount()) {
        // The whole floating selection deformed, also outside the image, becomes its new content.
        d.Layers()[size_t(deform_.layer)].px = deform_.original;
        d.PushCanvasUndo("Deform");
        float x0 = deform_.quad[0].x, x1 = x0, y0 = deform_.quad[0].y, y1 = y0;
        for (const doc::PointF& q : deform_.quad) {
            x0 = std::min(x0, q.x), x1 = std::max(x1, q.x);
            y0 = std::min(y0, q.y), y1 = std::max(y1, q.y);
        }
        const doc::IRect box{int(std::floor(x0)) - 1, int(std::floor(y0)) - 1, int(std::ceil(x1)) + 2, int(std::ceil(y1)) + 2};
        const doc::WarpQuality quality = DeformQuality();
        std::vector<doc::Rgba> px(size_t(box.W()) * box.H(), doc::Rgba{255, 255, 255, 0});
        doc::WarpBuffer(deform_.source, deform_.srcW, deform_.srcH, deform_.srcX, deform_.srcY, deform_.from, deform_.quad, px,
            box.W(), box.H(), box.x0, box.y0, box, quality);
        // The selection goes along: its mask deformed the same way, as alpha.
        std::vector<doc::Rgba> maskSrc(deform_.sourceMask.size());
        for (size_t i = 0; i < maskSrc.size(); ++i)
            maskSrc[i] = {255, 255, 255, deform_.sourceMask[i]};
        std::vector<doc::Rgba> maskPx(px.size(), doc::Rgba{255, 255, 255, 0});
        doc::WarpBuffer(maskSrc, deform_.srcW, deform_.srcH, deform_.srcX, deform_.srcY, deform_.from, deform_.quad, maskPx,
            box.W(), box.H(), box.x0, box.y0, box, quality == doc::WarpQuality::Pixel ? quality : doc::WarpQuality::Bilinear);
        std::vector<uint8_t> mask(px.size());
        for (size_t i = 0; i < mask.size(); ++i)
            mask[i] = std::max(maskPx[i].a, px[i].a);
        d.SetFloatingContent(deform_.layer, std::move(px), std::move(mask), box.W(), box.H(), box.x0, box.y0);
    } else if (moved && !deform_.floating && !deform_.touched.Empty()) {
        if (deform_.hidden || DeformQuality() != doc::WarpQuality::Bilinear)
            RenderDeform(); // the chosen Resize type (and drawn, if it was hidden), before it is kept
        d.EndEdit("Deform", deform_.touched);
    } else if (deform_.floating && deform_.layer < d.LayerCount()) {
        d.Layers()[size_t(deform_.layer)].px = deform_.original;
        d.Invalidate(d.Bounds());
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

std::vector<doc::PointF> CanvasController::ScratchOutline() const
{
    const float x0 = startImage_.x, y0 = startImage_.y, x1 = scratchEnd_.x, y1 = scratchEnd_.y;
    const float len = std::hypot(x1 - x0, y1 - y0);
    const float ux = len > 0 ? (x1 - x0) / len : 1, uy = len > 0 ? (y1 - y0) / len : 0;
    const float half = float(std::max(1, ReadNum("opt-width", 20))) / 2;
    const float nx = -uy * half, ny = ux * half;
    if (ReadValue("opt-scratchbox", "0") == "1")
        return {{x0 - ux * half, y0 - uy * half}, {x0 + nx, y0 + ny}, {x1 + nx, y1 + ny}, {x1 + ux * half, y1 + uy * half}, {x1 - nx, y1 - ny}, {x0 - nx, y0 - ny}};
    return {{x0 + nx, y0 + ny}, {x1 + nx, y1 + ny}, {x1 - nx, y1 - ny}, {x0 - nx, y0 - ny}};
}

void CanvasController::RemoveScratch()
{
    doc::Document& d = *target_->doc;
    const int w = d.Width(), h = d.Height();
    std::vector<uint8_t> mask = doc::ScratchBox(w, h, startImage_.x, startImage_.y, scratchEnd_.x, scratchEnd_.y, float(std::max(1, ReadNum("opt-width", 20))),
        ReadValue("opt-scratchbox", "0") == "1");
    // Only inside the selection, and only on the layer's own pixels when its transparency is locked.
    doc::Layer& layer = d.Current();
    doc::IRect changed;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t& m = mask[size_t(y) * w + x];
            if (!m)
                continue;
            m = uint8_t(m * d.SelectionAt(x, y) / 255);
            if (layer.lockAlpha && layer.px[size_t(y) * w + x].a == 0)
                m = 0;
            if (m)
                changed = changed.Union({x, y, x + 1, y + 1});
        }
    if (changed.Empty())
        return;
    d.BeginEdit();
    const std::vector<uint8_t> alpha = [&] {
        std::vector<uint8_t> a;
        if (layer.lockAlpha || layer.background)
            for (const doc::Rgba& p : layer.px)
                a.push_back(p.a);
        return a;
    }();
    doc::Inpaint(layer.px, w, h, mask);
    if (!alpha.empty())
        for (size_t i = 0; i < layer.px.size(); ++i)
            layer.px[i].a = alpha[i];
    d.Invalidate(changed);
    d.EndEdit("Scratch Remover", changed);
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
    EndPasteFollow();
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
    EndPasteFollow();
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
        windows_.SetZoom(im, WindowManager::LayoutZoom(zoom));
}

} // namespace pictur::ui
