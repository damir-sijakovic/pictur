// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "doc/ArtBrush.hpp"
#include "doc/OilPaint.hpp"
// Draws image windows' canvases and runs the painting and selection tools on them.

#include "doc/Deform.hpp"
#include "doc/InkBrush.hpp"
#include "doc/Paint.hpp"
#include "doc/Retouch.hpp"
#include "doc/Tube.hpp"
#include "gfx/SvgDraw.hpp"
#include "doc/Selection.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/WindowManager.hpp"

#include <RmlUi/Core/Types.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
struct Rect;
struct PresetShape;
}

namespace pictur::ui {

class ToolOptions;

class CanvasController {
public:
    struct Host {
        std::function<unsigned()> foreground, background;
        std::function<void(unsigned rgb, bool background)> setColor;
        // What the foreground (false) or background (true) style paints on a document: a pattern or
        // gradient, or null for a solid colour.
        std::function<std::shared_ptr<const doc::PaintSource>(bool background, doc::Document& doc)> paint;
        std::function<bool(bool background)> nullStyle; // the null style paints nothing
        // Texture the foreground (false) or background (true) paints through, or null.
        std::function<std::shared_ptr<const doc::TextureMask>(bool background)> texture;
        std::function<const doc::Tube*(const std::string& name)> tube; // a picture tube, loaded on first use
        std::function<void(const std::string&)> status;
        // A new vector object given the stroke and fill styles' gradients or patterns (as Vector Properties does);
        // false (nothing done) when neither style is one. 'stroke' false: no stroke.
        std::function<bool(doc::Document& d, int layer, const std::string& path, bool stroke)> stylePaints;
        // The same on SVG text (a whole <svg>) for an image this size: the preview while dragging, a shape drawn as pixels.
        std::function<bool(std::string& svg, int width, int height, const std::string& path, bool stroke)> styleSvg;
        // Shift and Ctrl as they are now (while dragging, not only at the press).
        std::function<bool()> shiftHeld, ctrlHeld;
        std::function<void()> documentChanged; // pixels, undo state, layers or selection changed
        std::function<const PresetShape*(const std::string& name)> shape; // a preset shape (resources/shapes)
        // An SVG drawn into w x h pixels (off-screen); false when it cannot be.
        std::function<bool(const std::string& svg, int w, int h, std::vector<doc::Rgba>& out)> rasterizeSvg;
        std::function<void(int layer, const std::string& path)> objectProperties; // Vector Properties for an object
        std::function<void(const std::string& menu, float x, float y)> popup;      // a context menu at a window position
        std::function<void(WindowManager::Image* image, int guide)> guideProperties; // Guide Properties for a guide
        std::function<void(WindowManager::Image* image, Rml::Vector2f at)> textTool;    // Text tool: a click on the image
    };
    // Text shown over an image while it is typed (an SVG element in image pixels; "" for none).
    void SetTextPreview(WindowManager::Image* image, std::string element)
    {
        textPreviewImage_ = image;
        textPreview_ = std::move(element);
    }

    // View > Grid and Guides, and snapping to them (Grid and Guide Properties).
    struct GridGuides {
        bool showGrid = false, showGuides = true, snapGrid = false, snapGuides = false;
        int units = 0;                  // spacing in 0 pixels, 1 inches, 2 centimetres (72 pixels an inch); 3 columns and rows
        float hSpacing = 10, vSpacing = 10;
        int columns = 3, rows = 3;      // units 3: the image split evenly into this many columns and rows
        unsigned gridColor = 0xC0C0C0;
        unsigned guideColor = 0x00C0FF; // for new guides
        int snapPoint = 0;              // the point of a moved object that snaps: 0-8, upper left to lower right by rows
        int influence = 15;             // how near (image pixels) a point must be to snap
    };
    GridGuides& Grid() { return grid_; }
    // The guides' handles on an image window's ruler (ruler-h shows the vertical guides).
    void DrawRulerGuides(NVGcontext* vg, Rml::Element* ruler, const Rect& r, bool horizontal);

    CanvasController(Rml::ElementDocument* doc, WindowManager& windows, ToolOptions& tools, Host host);

    // Painters (registered by App).
    void DrawCanvas(NVGcontext* vg, Rml::Element* el, const Rect& content);
    void DrawOverview(NVGcontext* vg, const Rect& content);
    void ReleaseTexture(NVGcontext* vg, WindowManager::Image* image);

    // Mouse input; returns true when the event started a tool action.
    bool OnMouseDown(Rml::Event& event, Rml::Vector2f mouse);
    // The remote control: a press of the left or right button at an image point, as if the mouse were there (it
    // need not be in view); OnMouseMove and OnMouseUp carry the stroke on. ToWindow: where an image point is.
    bool RemotePress(WindowManager::Image* image, doc::PointF p, bool right);
    Rml::Vector2f ToWindow(WindowManager::Image* image, doc::PointF p) const;
    // An SVG fragment (image pixels) painted onto the current layer of a document, as one undo step.
    // False when the SVG cannot be drawn.
    bool PaintSvg(doc::Document& d, const std::string& element, bool aa, const char* undoName) { return PaintSvgOnLayer(d, element, aa, undoName); }
    bool OnDoubleClick(Rml::Event& event, Rml::Vector2f mouse);
    void OnMouseMove(Rml::Vector2f mouse);
    void OnMouseUp();
    void Update(double now);
    // Seconds until the canvas needs drawing again by itself (0: now, as while a tool works; huge: not until
    // something changes): marching ants drawn in the frame drawn at lastFrame take their next step.
    double FrameDue(double now, double lastFrame) const;
    bool Busy() const { return action_ != Action::None || !points_.empty() || draw_.image; }
    // Esc: cancels a point-to-point selection in progress. Returns true when something was cancelled.
    bool Cancel();
    void ToolChanged();
    // A vector object being moved, resized, turned or node-edited with the Object Selector, as Deform's preview: its
    // layer is drawn once without it (from the SVG as it was, 'base') and the object alone over the image while
    // dragging. True (with the layer's SVG then and the object's path) for that document's layer.
    bool ObjectDragFor(const doc::Document* d, int layer, std::string& base, std::string& path) const
    {
        if (action_ != Action::Object || !object_.undo || !target_ || target_->doc.get() != d || object_.layer != layer)
            return false;
        base = object_.markup, path = object_.path;
        return true;
    }

    // Colour of the composite under the mouse, if it is over an image.
    std::optional<doc::Rgba> PixelAt(Rml::Vector2f mouse, int* x = nullptr, int* y = nullptr);

    // Commands.
    void Undo();

    // Skin Object tool (SkinTool.cpp). Tool Options set up a picture (pasted, from a selection, loaded from a .skin
    // file, or the chosen object's) with its guides and fill modes; Apply makes it a new object (on a new skin layer
    // when the current layer is not one) or changes the chosen one. On the canvas an object is picked, moved and
    // resized by its handles (its border keeps its size).
    void SkinSetSource(std::shared_ptr<const doc::SkinImage> source);
    void SkinApply(bool add); // add: always a new object (else the chosen one changes, when there is one)
    void SkinDelete();
    bool SkinSave(const std::string& path, std::string& error);
    bool SkinLoad(const std::string& path, std::string& error);
    // The preview in Tool Options: the picture and its four guides (dragged to move them).
    void DrawSkinPreview(NVGcontext* vg, const Rect& r);
    bool SkinPreviewPress(Rml::Element* target, Rml::Vector2f mouse);
    // The chosen object (chosen in the Layer palette, say) shown in Tool Options.
    void SkinShowChosen();
    void Redo();
    void ZoomBy(int steps);
    void SetZoom(float zoom);
    void ApplyCrop(); // Crop tool: crop to the crop rectangle
    // Deform tool: keep the deformation (one undo step) or put the layer back.
    void ApplyDeform();
    void RedrawDeform() { RenderDeform(); }
    void CancelDeform();
    // Object Selector: show the selected object's path and nodes (Node Edit), or its box and handles.
    // Paste As New Selection: the floating selection just pasted follows the mouse (centred on it) until a left click
    // on the image places it; Esc takes the paste back.
    void StartPasteFollow(WindowManager::Image* image, Rml::Vector2f mouse);
    bool PasteFollowing() const { return pasteImage_ != nullptr; }
    void ToggleNodeEdit();
    // The vector layer new objects go in: the current one, or a new one above it (pushes an undo step).
    doc::Layer& ObjectLayer(doc::Document& d, const char* undoName) { return VectorLayerForObject(d, undoName); }
    bool NodeEditing() const { return nodeEdit_; }
    // Node Edit's menu commands (node.*: the right-click menu and its keys); false when not node editing.
    bool NodeCommand(const std::string& cmd);
    // The node.* command for a key while node editing, as in PSP (Ctrl+E Drawing Mode, Del, Ctrl+M Merge...); null for none.
    static const char* NodeKeyCommand(int glfwKey, bool ctrl, bool shift, bool alt);
    void ClearNodeSelection() { nodeSel_.clear(); }

private:
    bool Press(Rml::Element* target, int button, bool shift, bool ctrl, Rml::Vector2f mouse);
    void SprayTo(doc::PointF to); // airbrush: spray for the time since the last spray, moving to 'to'
    enum class Action { None, Stroke, Airbrush, Select, Freehand, Pan, Dropper, OverviewPan, Move, CropDraw, CropMove, Deform, Shape, Object, Draw, Guide, Scratch, Skin };
    double antsDrawnAt_ = -1;               // the frame time marching ants were last drawn at
    int floatStartX_ = 0, floatStartY_ = 0; // a floating selection's top-left corner when its move began
    // A floating selection being dragged (Move, or a paste following the mouse), as Deform's preview: lifted off the
    // image once, drawn as a texture at its new place while dragging, put down once when let go.
    WindowManager::Image* floatDrag_ = nullptr;
    int floatDragLayer_ = -1, floatDragX_ = 0, floatDragY_ = 0;
    int floatTexture_ = -1;
    bool floatTextureMade_ = false;
    // The Mover on a layer (no selection) the same way: its content's box (moveContent_ of moveFrom_) lifted off,
    // drawn at its new place, put down when let go.
    bool dragLayerContent_ = false;
    void BeginLayerDrag(WindowManager::Image* image, int layer);
    void BeginFloatDrag(WindowManager::Image* image, int layer);
    void EndFloatDrag();
    void DrawFloatDrag(NVGcontext* vg, WindowManager::Image* image, const Rect& r);

    // Object Selector: choose the object under the mouse (the current vector layer first, then the others from the
    // top), then move it or, by a handle, resize it.
    bool StartObject(WindowManager::Image* image, Rml::Vector2f imagePoint, bool shift);
    void DragObject(Rml::Vector2f imagePoint);
    // Handle of a box under an image point: 0-3 corners (top left, clockwise), 4-7 edges (top, right, bottom, left),
    // 8 inside, 9 the rotation handle; -1 none.
    static int ObjectHandleAt(const std::array<float, 4>& box, Rml::Vector2f imagePoint, float zoom);
    // The rotation handle: on a line from the box's centre to the right, as in PSP.
    static Rml::Vector2f RotationHandle(const std::array<float, 4>& box, float zoom);
    // Grabs a handle (resize or rotate) of the selected object; false when the point is on none.
    bool StartObjectHandle(WindowManager::Image* image, Rml::Vector2f imagePoint, bool shift);
    // The selected object's box on the image (cached by the SVG); false when no vector object is selected.
    bool SelectedObjectBox(doc::Document& d, std::array<float, 4>& box);
    void DrawObject(NVGcontext* vg, WindowManager::Image* image, const Rect& r);
    struct ObjectDrag {
        int layer = -1;
        std::string path, markup;   // the object, and the layer's SVG before the drag
        std::array<float, 4> box{}; // its box before the drag
        int handle = -1;
        bool shift = false, undo = false;
    } object_;
    bool nodeEdit_ = false;
    WindowManager::Image* textPreviewImage_ = nullptr;
    std::string textPreview_;

    // Grid and guides.
    GridGuides grid_;
    int guideDrag_ = -1; // the guide being dragged out of or along a ruler
    float GridStep(bool horizontal) const; // grid spacing in image pixels (x for horizontal false)
    // The grid's lines across one axis of an image 'size' pixels long (vertical: rows, along y), inner lines only or
    // with the image's edges; empty when there is no grid there.
    std::vector<float> GridLines(bool vertical, int size, bool edges) const;
    // A point snapped to the grid and guides (as set on): each axis to the nearest line within the influence.
    Rml::Vector2f Snap(doc::Document& d, Rml::Vector2f p) const;
    bool StartGuide(Rml::Element* ruler, Rml::Vector2f mouse, bool right);
    void DrawGridGuides(NVGcontext* vg, WindowManager::Image* image, const Rect& r);
    // Node Edit: the chosen node (its index among the object's nodes), and the node being dragged with which part
    // (0 the node, 1 its incoming handle, 2 its outgoing handle).
    std::vector<int> nodeSel_;  // the chosen nodes (numbers as SvgObjectNodes gives them)
    int nodeGrab_ = -1;         // the node whose handle is dragged
    int nodePart_ = -1;         // dragging: 0 the chosen nodes, 1 / 2 a handle, 3 a new node's handles (Drawing Mode)
    bool nodeDrawing_ = false;  // Drawing Mode: clicks add nodes
    bool ctrlPress_ = false;    // Ctrl held at the last press
    std::string nodeClipboard_; // copied contours (path data on the image)
    std::vector<SvgNode> SelectedNodes(doc::Document& d);
    bool StartNode(WindowManager::Image* image, Rml::Vector2f imagePoint, bool toggle);
    void OpenNodeMenu(doc::Document& d, Rml::Vector2f window);

    // Draw tool: the line being drawn, in image coordinates, until it is finished.
    struct DrawLine {
        WindowManager::Image* image = nullptr;
        int type = 0;                     // 0 single line, 1 Bezier curve, 2 freehand, 3 point to point
        int phase = 0;                    // Bezier: 0 dragging the line, 1 and 2 placing its control points
        std::vector<doc::PointF> pts;     // single: start, end; Bezier: start, end, control 1, control 2; else the points
        std::vector<doc::PointF> handles; // point to point: each node's control offset (0 0: a corner)
        doc::PointF hover{};              // point to point: the mouse, for the segment to come
        bool shift = false;
        double clickTime = -1;            // point to point: the last click, for the double click that ends the line
        Rml::Vector2f clickAt{};
    } draw_;
    bool StartDraw(WindowManager::Image* image, Rml::Vector2f imagePoint, bool shift);
    void DragDraw(Rml::Vector2f imagePoint);
    void EndDrag(); // mouse up while drawing
    void FinishDraw(); // the line into the layer (as an SVG path or pixels)
    // The line as SVG path data; image coordinates mapped by (x - ox) / sx. "" while there is no line.
    std::string DrawPathData(float sx, float sy, float ox, float oy, bool preview) const;
    std::string DrawElement(const std::string& data, const std::string& id, float unitScale) const;
    void DrawLinePreview(NVGcontext* vg, WindowManager::Image* image, const Rect& r);
    // The last press on an object, for double clicks (the canvas stops presses, so RmlUi sends none).
    double objectClickTime_ = -1;
    Rml::Vector2f objectClickAt_{};
    struct ObjectCache {
        std::string markup, path;
        int width = 0, height = 0;
        bool ok = false;
        std::array<float, 4> box{};
    } objectCache_;

    // Preset Shapes: the shape in the dragged box as an SVG element, in image coordinates.
    std::string ShapeMarkup(bool forPreview) const;
    void CommitShape();
    // New vector objects go into the current vector layer, or a new one above the current layer (undoable).
    doc::Layer& VectorLayerForObject(doc::Document& d, const char* undoName);
    // An SVG element (image coordinates) painted onto the current raster layer, through the selection (undoable).
    bool PaintSvgOnLayer(doc::Document& d, const std::string& element, bool aa, const char* undoName);
    doc::PointF shapeEnd_{};
    // Scratch Remover: the box's far end while it is dragged out; its outline (image pixels); removing the scratch.
    doc::PointF scratchEnd_{};
    // Scrolls the image while a drag reaches the window's edge (called each frame).
    void AutoScroll(double seconds);
    std::vector<doc::PointF> ScratchOutline() const;
    void RemoveScratch();
    bool shapeSquare_ = false; // Shift held at the press: the box stays square

    doc::BrushSettings ReadBrush() const;
    int ReadNum(const char* id, int fallback) const;
    // Skin Object tool.
    bool SkinPress(WindowManager::Image* image, Rml::Vector2f mouse);
    void DragSkin(Rml::Vector2f ip);
    void DragSkinGuide(Rml::Vector2f mouse);
    void DrawSkinBox(NVGcontext* vg, const Rect& r, WindowManager::Image* image);
    int SkinHandleAt(Rml::Vector2f ip, float zoom) const; // 0-3 corners, 4-7 sides (top right bottom left), 8 inside
    doc::SkinObject SkinFromPanel() const;
    void ShowSkinInPanel(const doc::SkinObject& o);
    // The image's current layer when it is a skin layer with an object chosen (layer.selectedSkin); the active image
    // when none is given.
    doc::Layer* ChosenSkinLayer(WindowManager::Image* image = nullptr) const;
    std::shared_ptr<const doc::SkinImage> skinSource_;
    WindowManager::Image* skinImage_ = nullptr; // the image an object is being dragged in
    int skinHandle_ = -1, skinGuide_ = -1;
    doc::IRect skinStartBox_;
    bool skinUndo_ = false;
    int skinTexture_ = -1;
    const doc::SkinImage* skinTextureFor_ = nullptr;
    float skinPreviewX_ = 0, skinPreviewY_ = 0, skinPreviewScale_ = 1; // where the picture was last drawn in the preview
    int ReadSelect(const char* id, int fallback) const;
    std::string ReadValue(const char* id, const char* fallback) const; // a value box's value
    bool ReadCheck(const char* id, bool fallback) const;
    void PickColor(Rml::Vector2f mouse, bool background);
    void PanOverview(Rml::Vector2f mouse);
    // Finishes a selection outline: rasterize, feather, combine with the current selection.
    void CommitSelection(const std::vector<doc::PointF>& polygon, bool antialias, int feather);
    void CommitMask(doc::Mask mask, int feather, const char* undoName);
    void DrawAnts(NVGcontext* vg, const Rect& r, float zoom, const std::vector<doc::OutlineRun>& runs, const Rect& visible);
    void DrawAntsPolygon(NVGcontext* vg, const Rect& r, float zoom, const std::vector<doc::PointF>& pts, bool closed);
    void UpdateCropOptions();
    // Starts dragging a layer (or, with floatSelection, the selected pixels lifted into a floating layer).
    bool StartMove(doc::Document& d, bool floatSelection, const char* undoName);
    bool OverSelection(WindowManager::Image* image, Rml::Vector2f window) const;
    void UpdateHoverCursor(Rml::Vector2f mouse);
    bool BeginDeform(WindowManager::Image* image);
    // Draws the deformed content; while dragging it is bilinear (quick), otherwise the chosen Resize type.
    void RenderDeform(bool dragging = false);
    doc::WarpQuality DeformQuality() const;
    // Deform handle under the mouse: 0-3 corners, 4-7 edges (top, right, bottom, left), 8 inside (move),
    // 9 rotation handle, 10 pivot; -1 none.
    int DeformHandleAt(Rml::Vector2f imagePoint, float zoom) const;
    void DragDeform(Rml::Vector2f imagePoint);
    void DrawDeform(NVGcontext* vg, const Rect& r, float zoom);
    // Brush outline and precise crosshair under the mouse, drawn by inverting the screen.
    void DrawCursor(NVGcontext* vg, WindowManager::Image* image, const Rect& r);

    Rml::ElementDocument* doc_;
    WindowManager& windows_;
    ToolOptions& tools_;
    Host host_;

    Action action_ = Action::None;
    WindowManager::Image* target_ = nullptr;
    std::unique_ptr<doc::Stroke> stroke_;
    std::unique_ptr<doc::RetouchStroke> retouch_;
    std::unique_ptr<doc::TubeStroke> tube_;
    std::unique_ptr<doc::ArtStroke> art_; // Art Brush
    std::unique_ptr<doc::InkStroke> ink_; // Ink Brush
    std::unique_ptr<doc::OilStroke> oil_; // Oil Brush (Simple)
    bool oilGpu_ = false;                 // Oil Brush (Advanced, gpu::Oil...) painting
    std::string strokeName_;
    // Where the last brush stroke ended: Shift+click paints a straight line from there.
    WindowManager::Image* strokeEndImage_ = nullptr;
    Rml::Vector2f strokeEnd_{};
    bool rightButton_ = false;
    doc::Combine combine_ = doc::Combine::Replace;
    Rml::Vector2f startMouse_{}, lastMouse_{};
    Rml::Vector2f startImage_{}, lastImage_{};
    Rml::Vector2f startScroll_{};
    double now_ = 0, lastDab_ = 0;
    doc::PointF sprayAt_{};  // airbrush nozzle position at the last spray (image coordinates)
    int sprayRate_ = 30;

    // Selection outline being drawn (image coordinates): drag shape, freehand path or point-to-point points.
    std::vector<doc::PointF> points_;
    WindowManager::Image* pointsImage_ = nullptr;

    // Mover.
    int moveLayer_ = -1;
    std::vector<doc::Rgba> moveFrom_;
    std::vector<uint8_t> moveMaskFrom_;
    doc::IRect moveContent_, moveMaskContent_; // where moveFrom_ has pixels, moveMaskFrom_ its selection
    // Paste following the mouse: the image, the offset it is at, and the pasted selection's centre at offset 0.
    WindowManager::Image* pasteImage_ = nullptr;
    int pasteDx_ = 0, pasteDy_ = 0;
    float pasteCx_ = 0, pasteCy_ = 0;
    void FollowPaste(Rml::Vector2f mouse);
    void EndPasteFollow();

    // Crop tool rectangle (image coordinates) for one image.
    doc::IRect crop_;
    WindowManager::Image* cropImage_ = nullptr;
    doc::IRect cropFrom_;

    // Clone Brush: the source set with the right button, and the offset kept between strokes (Aligned).
    WindowManager::Image* cloneImage_ = nullptr;
    Rml::Vector2f cloneSource_{};
    bool cloneHasOffset_ = false;
    Rml::Vector2f cloneOffset_{};
    // Deform tool: the layer content being deformed onto a quad until Apply or Cancel.
    struct DeformState {
        WindowManager::Image* image = nullptr;
        int layer = -1;
        std::vector<doc::Rgba> original; // the layer when deforming started
        std::vector<doc::Rgba> cleared;  // the layer without the deformed content
        doc::IRect from;                 // the content's rectangle (a floating selection's may reach past the image)
        // A floating selection's whole content, also what lies outside the image: deformed as a whole, and made its
        // new content on Apply. Its top-left pixel at (srcX, srcY), srcW x srcH.
        bool floating = false;
        std::vector<doc::Rgba> source;
        std::vector<uint8_t> sourceMask;
        int srcX = 0, srcY = 0, srcW = 0, srcH = 0;
        doc::Quad quad{}, startQuad{};
        doc::PointF pivot{}, startPivot{};
        float angle = 0, startAngle = 0; // rotation so far (radians, clockwise), for the rotation handle
        float grabAngle = 0;
        doc::IRect drawn;                // area the current preview occupies
        doc::IRect touched;              // everything changed since deforming started
        int handle = -1;
        bool shift = false, ctrl = false;
        bool hidden = false;             // while dragging: off the layer, the GPU draws it on the box; drawn on release
        int session = 0;                 // which Deform this is (its content's texture belongs to one)
    } deform_;
    // Deform's drag preview on the GPU: the content as a texture (made once a session), drawn onto the box every
    // frame, so the drag never waits for the CPU. One left over from an ended session is deleted at the next draw.
    int deformTexture_ = -1, deformTextureSession_ = -1, deformTextureFlags_ = 0;
    int deformSessions_ = 0;
    void HideDeform();
    void DrawDeformPreview(NVGcontext* vg, const Rect& r, float zoom);
    Rml::Element* cursorCanvas_ = nullptr; // canvas whose cursor is changed: "move" over the selection, "none" for precise cursors
    std::string cursorName_;
    Rml::Vector2f mouse_{};                 // last mouse position (window coordinates)
};

} // namespace pictur::ui
