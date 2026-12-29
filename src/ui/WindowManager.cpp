// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/WindowManager.hpp"
#include "app/Config.hpp"

#include "ui/UiUtil.hpp"
#include "app/SettingsDb.hpp"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

namespace pictur::ui {

namespace {

constexpr float kFrame = 4;       // window border (bevel + padding)
constexpr float kCaption = 19;    // caption height including the gap below it
constexpr float kRuler = 16;
constexpr float kEdgeGrab = 5;    // resize border width
constexpr float kMinimizedW = 160, kMinimizedH = 27;

} // namespace

std::string WindowManager::Image::Title() const
{
    return std::format("{}{} [{}] ({})", name, doc->modified ? "*" : "", ZoomLabel(zoom), doc->Current().name);
}

namespace {
constexpr float kZoomLevels[] = {1 / 16.f, 1 / 12.f, 1 / 10.f, 1 / 8.f, 1 / 6.f, 1 / 5.f, 1 / 4.f, 1 / 3.f, 1 / 2.f, 1, 2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32};
}

std::string WindowManager::ZoomLabel(float zoom)
{
    zoom = ShownZoom(zoom);
    return zoom >= 1 ? std::format("{}:1", int(std::lround(zoom))) : std::format("1:{}", int(std::lround(1 / zoom)));
}

float WindowManager::StepZoom(float zoom, int steps)
{
    const int n = int(std::size(kZoomLevels));
    int i = 0;
    zoom = ShownZoom(zoom);
    while (i < n - 1 && kZoomLevels[i] < zoom - 1e-4f)
        ++i;
    return LayoutZoom(kZoomLevels[std::clamp(i + steps, 0, n - 1)]);
}

WindowManager::WindowManager(Rml::ElementDocument* doc, std::function<void()> onChanged)
    : doc_(doc), onChanged_(std::move(onChanged))
{
    workspace_ = doc_->GetElementById("workspace");
    Rml::ElementList list;
    doc_->GetElementsByClassName(list, "palette");
    for (Rml::Element* p : list) {
        palettes_.push_back({p, 0});
        // Palettes that start open are pinned open.
        if (!p->IsClassSet("rolled"))
            p->SetAttribute("pinned", "1");
    }
}

Rml::Vector2f WindowManager::WorkspaceSize() const
{
    return workspace_->GetBox().GetSize(Rml::BoxArea::Padding);
}

void WindowManager::SetRect(Rml::Element* el, float x, float y, float w, float h)
{
    SetPx(el, "left", std::round(x));
    SetPx(el, "top", std::round(y));
    SetPx(el, "width", std::round(w));
    SetPx(el, "height", std::round(h));
}

WindowManager::Image* WindowManager::CreateImage(std::unique_ptr<doc::Document> document)
{
    auto image = std::make_unique<Image>();
    image->doc = std::move(document);
    image->name = image->doc->path.empty() ? std::format("Image{}", ++counter_)
                                           : std::filesystem::path(image->doc->path).filename().string();
    const int width = image->Width(), height = image->Height();

    Rml::ElementPtr el = doc_->CreateElement("div");
    el->SetClass("mdi", true);
    if (!rulers_)
        el->SetClass("no-rulers", true);
    el->SetInnerRML(std::format(R"(
        <div class="caption">
            <div class="cicon" icon="photo" style="color: #e8a000;"/>
            <div class="ctitle">{}</div>
            <div class="cbtn" cmd="win.min" icon="minus" tip="Minimize"/>
            <div class="cbtn max" cmd="win.max" icon="square" tip="Maximize"/>
            <div class="cbtn close" cmd="win.close" icon="x" tip="Close"/>
        </div>
        <div class="imgarea">
            <div class="ruler-row"><div class="ruler-corner" paint="ruler-corner"/><div class="ruler-h" paint="ruler-h" length="{}" offset="0" zoom="1"/></div>
            <div class="canvas-row">
                <div class="ruler-v" paint="ruler-v" length="{}" offset="0" zoom="1"/>
                <div class="viewport"><div class="canvas" paint="canvas" style="width: {}px; height: {}px;"/></div>
            </div>
        </div>
        <div class="resize-grip"/>)",
        Escape(image->Title()), width, height, width, height));

    // Large images open zoomed out until they fit, like PSP.
    const Rml::Vector2f ws = WorkspaceSize();
    const float offset = float((images_.size() % 8) * 24);
    const float room = rulers_ ? kRuler : 0;
    image->zoom = LayoutZoom(1); // 1:1 on screen
    while (ShownZoom(image->zoom) > kZoomLevels[0] + 1e-4f &&
           (float(width) * image->zoom > ws.x - offset - 2 * kFrame - room - 20 || float(height) * image->zoom > ws.y - offset - 2 * kFrame - kCaption - room - 20))
        image->zoom = StepZoom(image->zoom, -1);
    const float w = std::min(float(width) * image->zoom + 2 * kFrame + room, std::max(160.f, ws.x - offset - 4));
    const float h = std::min(float(height) * image->zoom + 2 * kFrame + kCaption + room, std::max(100.f, ws.y - offset - 4));
    image->el = workspace_->AppendChild(std::move(el));
    SetRect(image->el, 2 + offset, 2 + offset, std::max(w, 160.f), std::max(h, 80.f));

    images_.push_back(std::move(image));
    Image* created = images_.back().get();
    if (created->zoom != 1.f) {
        const float z = created->zoom;
        created->zoom = 1.f;
        SetZoom(created, z);
    }
    Activate(created);
    return created;
}

Rml::Element* WindowManager::Viewport(Image* image) const
{
    return image ? image->el->QuerySelector(".viewport") : nullptr;
}

Rml::Vector2f WindowManager::ToImage(Image* image, Rml::Vector2f window) const
{
    Rml::Element* canvas = image->el->QuerySelector(".canvas");
    const Rml::Vector2f p = canvas->GetAbsoluteOffset(Rml::BoxArea::Content);
    return {(window.x - p.x) / image->zoom, (window.y - p.y) / image->zoom};
}

void WindowManager::UpdateTitle(Image* image)
{
    if (Rml::Element* t = image->el->QuerySelector(".ctitle")) {
        const std::string rml = Escape(image->Title());
        if (t->GetInnerRML() != rml)
            t->SetInnerRML(rml);
    }
}

void WindowManager::SyncCanvasSize(Image* image)
{
    if (!image || image->generation == image->doc->Generation())
        return;
    image->generation = image->doc->Generation();
    if (Rml::Element* canvas = image->el->QuerySelector(".canvas")) {
        SetPx(canvas, "width", std::round(float(image->Width()) * image->zoom));
        SetPx(canvas, "height", std::round(float(image->Height()) * image->zoom));
    }
    if (Rml::Element* r = image->el->QuerySelector(".ruler-h"))
        r->SetAttribute("length", image->Width());
    if (Rml::Element* r = image->el->QuerySelector(".ruler-v"))
        r->SetAttribute("length", image->Height());
    UpdateRulers(image);
}

void WindowManager::SetZoom(Image* image, float zoom, const Rml::Vector2f* anchor)
{
    if (!image || zoom == image->zoom)
        return;
    Rml::Element* viewport = Viewport(image);
    Rml::Element* canvas = image->el->QuerySelector(".canvas");
    // The image point that stays put.
    const Rml::Vector2f vpos = viewport->GetAbsoluteOffset(Rml::BoxArea::Padding);
    const Rml::Vector2f vsize = viewport->GetBox().GetSize(Rml::BoxArea::Padding);
    const Rml::Vector2f screen = anchor ? *anchor : Rml::Vector2f{vpos.x + vsize.x / 2, vpos.y + vsize.y / 2};
    const Rml::Vector2f ip = ToImage(image, screen);

    image->zoom = zoom;
    SetPx(canvas, "width", std::round(float(image->Width()) * zoom));
    SetPx(canvas, "height", std::round(float(image->Height()) * zoom));
    for (const char* sel : {".ruler-h", ".ruler-v"})
        if (Rml::Element* r = image->el->QuerySelector(sel))
            r->SetAttribute("zoom", std::format("{}", zoom));
    doc_->UpdateDocument();
    UpdateRulers(image);
    doc_->UpdateDocument();

    const float mx = canvas->GetProperty<float>("margin-left"), my = canvas->GetProperty<float>("margin-top");
    viewport->SetScrollLeft(mx + ip.x * zoom - (screen.x - vpos.x));
    viewport->SetScrollTop(my + ip.y * zoom - (screen.y - vpos.y));
    UpdateRulers(image);
    UpdateTitle(image);
    if (onChanged_)
        onChanged_();
}

WindowManager::Image* WindowManager::FindByElement(Rml::Element* el) const
{
    Rml::Element* mdi = ClosestClass(el, "mdi");
    for (const auto& im : images_)
        if (im->el == mdi)
            return im.get();
    return nullptr;
}

void WindowManager::Restack()
{
    for (size_t i = 0; i < images_.size(); ++i)
        images_[i]->el->SetProperty("z-index", std::to_string(i + 1));
}

void WindowManager::Activate(Image* image)
{
    // Another image while one is maximized: it takes the maximized one's place, which goes back to its own size (as
    // Windows' MDI does). Command("win.max") activates as it goes, with nothing maximized left to swap.
    if (image && active_ && image != active_ && active_->maximized && !image->maximized) {
        Command("win.max", active_->el);
        if (image->minimized)
            Command("win.max", image->el); // restore first
        Command("win.max", image->el);
    }
    if (image) {
        auto it = std::find_if(images_.begin(), images_.end(), [&](const auto& p) { return p.get() == image; });
        if (it != images_.end() && it + 1 != images_.end()) {
            auto ptr = std::move(*it);
            images_.erase(it);
            images_.push_back(std::move(ptr));
        }
    }
    for (const auto& im : images_)
        im->el->SetClass("active", im.get() == image);
    const bool changed = active_ != image;
    active_ = image;
    Restack();
    if (changed && onChanged_)
        onChanged_();
}

void WindowManager::Close(Image* image)
{
    if (!image)
        return;
    if (drag_.el == image->el)
        drag_ = {};
    if (edgeCursorEl_ == image->el)
        edgeCursorEl_ = nullptr;
    if (onClosing)
        onClosing(image);
    workspace_->RemoveChild(image->el);
    images_.erase(std::remove_if(images_.begin(), images_.end(), [&](const auto& p) { return p.get() == image; }), images_.end());
    active_ = nullptr;
    LayoutMinimized();
    // Windows activates the next window in the z-order.
    for (auto it = images_.rbegin(); it != images_.rend(); ++it)
        if (!(*it)->minimized) {
            Activate(it->get());
            return;
        }
    Activate(images_.empty() ? nullptr : images_.back().get());
}

void WindowManager::CloseAll()
{
    while (!images_.empty())
        Close(images_.back().get());
}

void WindowManager::UpdateCaptionButtons(Image* image)
{
    Rml::Element* min = image->el->QuerySelector(".cbtn[cmd=win.min]");
    Rml::Element* max = image->el->QuerySelector(".cbtn.max");
    if (min)
        min->SetAttribute("icon", image->minimized ? "app-window" : "minus");
    if (max)
        max->SetAttribute("icon", image->maximized || image->minimized ? "copy" : "square");
}

void WindowManager::LayoutMinimized()
{
    const Rml::Vector2f ws = WorkspaceSize();
    int n = 0;
    for (const auto& im : images_) {
        if (!im->minimized)
            continue;
        const int perRow = std::max(1, int(ws.x / kMinimizedW));
        SetRect(im->el, float(n % perRow) * kMinimizedW, ws.y - kMinimizedH * float(1 + n / perRow), kMinimizedW, kMinimizedH);
        ++n;
    }
}

bool WindowManager::Command(const std::string& cmd, Rml::Element* source)
{
    if (cmd.starts_with("palette.")) {
        Rml::Element* pal = ClosestClass(source, "palette");
        if (!pal)
            return false;
        if (cmd == "palette.pin") {
            const bool pinned = !pal->HasAttribute("pinned");
            if (pinned) {
                pal->SetAttribute("pinned", "1");
                pal->SetClass("rolled", false);
            } else {
                pal->RemoveAttribute("pinned");
            }
            if (Rml::Element* pin = pal->QuerySelector(".pin"))
                pin->SetAttribute("icon", pinned ? "filled/caret-up" : "filled/caret-down");
        } else if (cmd == "palette.close") {
            SetPaletteVisible(pal->GetId(), false);
        }
        return true;
    }

    Image* image = FindByElement(source);
    if (!image)
        image = active_;
    if (!image)
        return false;
    const Rml::Vector2f ws = WorkspaceSize();

    if (cmd == "win.close") {
        Close(image);
    } else if (cmd == "win.max") {
        if (image->maximized || image->minimized) {
            // Restore.
            image->maximized = image->minimized = false;
            image->el->SetClass("maximized", false);
            image->el->SetClass("minimized", false);
            SetRect(image->el, image->restoreX, image->restoreY, image->restoreW, image->restoreH);
        } else {
            image->restoreX = image->el->GetOffsetLeft();
            image->restoreY = image->el->GetOffsetTop();
            image->restoreW = Size(image->el).x;
            image->restoreH = Size(image->el).y;
            image->maximized = true;
            image->el->SetClass("maximized", true);
            SetRect(image->el, 0, 0, ws.x, ws.y);
        }
        LayoutMinimized();
        Activate(image);
    } else if (cmd == "win.min") {
        if (image->minimized) {
            return Command("win.max", source); // restore
        }
        if (!image->maximized) {
            image->restoreX = image->el->GetOffsetLeft();
            image->restoreY = image->el->GetOffsetTop();
            image->restoreW = Size(image->el).x;
            image->restoreH = Size(image->el).y;
        }
        image->maximized = false;
        image->minimized = true;
        image->el->SetClass("maximized", false);
        image->el->SetClass("minimized", true);
        LayoutMinimized();
        // Activate the next restored window.
        Image* next = nullptr;
        for (auto it = images_.rbegin(); it != images_.rend(); ++it)
            if (!(*it)->minimized) {
                next = it->get();
                break;
            }
        Activate(next ? next : image);
    } else {
        return false;
    }
    if (std::find_if(images_.begin(), images_.end(), [&](const auto& p) { return p.get() == image; }) != images_.end())
        UpdateCaptionButtons(image);
    return true;
}

void WindowManager::Cascade()
{
    float offset = 0;
    for (const auto& im : images_) {
        if (im->minimized)
            continue;
        im->maximized = false;
        im->el->SetClass("maximized", false);
        const Rml::Vector2f ws = WorkspaceSize();
        const float w = std::min(float(im->Width()) * im->zoom + 2 * kFrame + (rulers_ ? kRuler : 0), ws.x * 0.75f);
        const float h = std::min(float(im->Height()) * im->zoom + 2 * kFrame + kCaption + (rulers_ ? kRuler : 0), ws.y * 0.75f);
        SetRect(im->el, offset, offset, w, h);
        UpdateCaptionButtons(im.get());
        offset += 24;
    }
}

void WindowManager::Tile(bool vertical)
{
    std::vector<Image*> open;
    for (const auto& im : images_)
        if (!im->minimized)
            open.push_back(im.get());
    if (open.empty())
        return;
    const Rml::Vector2f ws = WorkspaceSize();
    const float n = float(open.size());
    for (size_t i = 0; i < open.size(); ++i) {
        Image* im = open[i];
        im->maximized = false;
        im->el->SetClass("maximized", false);
        if (vertical)
            SetRect(im->el, ws.x / n * float(i), 0, ws.x / n, ws.y);
        else
            SetRect(im->el, 0, ws.y / n * float(i), ws.x, ws.y / n);
        UpdateCaptionButtons(im);
    }
}

void WindowManager::FitToImage(Image* image)
{
    if (!image || image->minimized)
        return;
    image->maximized = false;
    image->el->SetClass("maximized", false);
    const Rml::Vector2f ws = WorkspaceSize();
    SetPx(image->el, "width", std::min(std::round(float(image->Width()) * image->zoom) + 2 * kFrame + (rulers_ ? kRuler : 0), ws.x - image->el->GetOffsetLeft()));
    SetPx(image->el, "height", std::min(std::round(float(image->Height()) * image->zoom) + 2 * kFrame + kCaption + (rulers_ ? kRuler : 0), ws.y - image->el->GetOffsetTop()));
    UpdateCaptionButtons(image);
}

void WindowManager::SetRulers(bool visible)
{
    rulers_ = visible;
    for (const auto& im : images_)
        im->el->SetClass("no-rulers", !visible);
}

void WindowManager::LoadState()
{
    const Rml::Vector2i dim = doc_->GetContext()->GetDimensions();
    for (auto& p : palettes_) {
        const std::string key = "palette." + p.el->GetId() + ".";
        const auto x = Db().Get(key + "x"), y = Db().Get(key + "y");
        if (x && y) {
            // Keep at least the caption on screen if the window got smaller.
            SetPx(p.el, "left", std::clamp(float(std::atoi(x->c_str())), 0.f, float(std::max(0, dim.x - 60))));
            SetPx(p.el, "top", std::clamp(float(std::atoi(y->c_str())), 0.f, float(std::max(0, dim.y - 40))));
        }
        if (auto pinned = Db().Get(key + "pinned")) {
            const bool on = *pinned == "1";
            if (on)
                p.el->SetAttribute("pinned", "1");
            else
                p.el->RemoveAttribute("pinned");
            p.el->SetClass("rolled", !on);
            if (Rml::Element* pin = p.el->QuerySelector(".pin"))
                pin->SetAttribute("icon", on ? "filled/caret-up" : "filled/caret-down");
        }
        // Tool Options, the Layer palette and the Overview start hidden every time (opened from the toolbar);
        // the others come back as they were left.
        const std::string id = p.el->GetId();
        const bool startHidden = id == "pal-tooloptions" || id == "pal-layers" || id == "pal-overview";
        if (auto visible = Db().Get(key + "visible"); visible && !startHidden)
            SetPaletteVisible(id, *visible == "1");
        if (p.el->IsClassSet("resizable")) {
            if (auto w = Db().Get(key + "width"))
                SetPx(p.el, "width", std::max(120.f, float(std::atoi(w->c_str()))));
            if (auto h = Db().Get(key + "height"))
                if (Rml::Element* stretch = p.el->QuerySelector(".stretch"))
                    SetPx(stretch, "height", std::max(40.f, float(std::atoi(h->c_str()))));
            if (auto split = Db().Get(key + "split"))
                if (Rml::Element* divider = p.el->QuerySelector(".vsplit"))
                    SetSplit(divider, float(std::atof(split->c_str())));
        }
    }
    if (auto rulers = Db().Get("view.rulers"))
        SetRulers(*rulers == "1");
}

void WindowManager::SaveState() const
{
    for (const auto& p : palettes_) {
        const std::string key = "palette." + p.el->GetId() + ".";
        Db().Set(key + "pinned", p.el->HasAttribute("pinned") ? "1" : "0");
        Db().Set(key + "visible", IsPaletteVisible(p.el->GetId()) ? "1" : "0");
        // A hidden palette has no layout (it reads as 0, 0 and no size): keep what was saved when it was shown.
        if (!IsPaletteVisible(p.el->GetId()))
            continue;
        Db().Set(key + "x", std::to_string(int(p.el->GetOffsetLeft())));
        Db().Set(key + "y", std::to_string(int(p.el->GetOffsetTop())));
        if (p.el->IsClassSet("resizable")) {
            Db().Set(key + "width", std::to_string(int(std::lround(Size(p.el).x))));
            if (Rml::Element* stretch = p.el->QuerySelector(".stretch"))
                Db().Set(key + "height", std::to_string(int(std::lround(stretch->GetBox().GetSize().y))));
            if (Rml::Element* divider = p.el->QuerySelector(".vsplit"); divider && divider->HasAttribute("ratio"))
                Db().Set(key + "split", divider->GetAttribute<Rml::String>("ratio", "0.49"));
        }
    }
    Db().Set("view.rulers", rulers_ ? "1" : "0");
}

void WindowManager::SetPaletteVisible(const std::string& id, bool visible, bool placeAtTop)
{
    Rml::Element* pal = doc_->GetElementById(id);
    if (!pal)
        return;
    if (visible && placeAtTop && !IsPaletteVisible(id)) {
        // Palettes are positioned in their parent's coordinates; the workspace starts below the toolbar.
        const Rml::Vector2f ws = Pos(workspace_);
        Rml::Element* parent = pal->GetParentNode();
        const Rml::Vector2f origin = parent ? parent->GetAbsoluteOffset(Rml::BoxArea::Padding) : Rml::Vector2f{};
        SetPx(pal, "left", ws.x - origin.x + 4);
        SetPx(pal, "top", ws.y - origin.y + 4);
    }
    pal->SetProperty("display", visible ? "block" : "none");
    if (onPaletteVisibility)
        onPaletteVisibility(id, visible);
}

bool WindowManager::IsPaletteVisible(const std::string& id) const
{
    Rml::Element* pal = doc_->GetElementById(id);
    return pal && pal->GetComputedValues().display() != Rml::Style::Display::None;
}

bool WindowManager::OnMouseDown(Rml::Event& event, Rml::Vector2f mouse)
{
    Rml::Element* target = event.GetTargetElement();
    if (ClosestClass(target, "cbtn"))
        return false;
    const int button = event.GetParameter<int>("button", 0);
    if (button != 0)
        return false;

    // Column dividers inside palettes.
    if (target->IsClassSet("vsplit")) {
        splitDrag_ = target;
        return true;
    }

    // Dialogs and palettes move by their caption.
    Rml::Element* win = ClosestClass(target, "palette");
    if (!win)
        win = ClosestClass(target, "dialog");
    if (win) {
        if (const int edges = win->IsClassSet("palette") ? PaletteEdgesAt(win, mouse) : 0) {
            Rml::Element* stretch = win->QuerySelector(".stretch");
            drag_ = {win, mouse, {win->GetOffsetLeft(), win->GetOffsetTop()}, Size(win), edges, stretch,
                stretch ? stretch->GetBox().GetSize().y : 0.f};
            return true;
        }
        if (ClosestClass(target, "caption")) {
            drag_ = {win, mouse, {win->GetOffsetLeft(), win->GetOffsetTop()}, Size(win), 0};
            return true;
        }
        return false;
    }

    Image* image = FindByElement(target);
    if (!image)
        return false;
    Activate(image);
    // Window edges resize, whatever part of the window is under them (caption, rulers, scrollbars); the
    // bottom-right grip and the corner between the scrollbars resize from the corner.
    if (!image->maximized && !image->minimized) {
        int edges = EdgesAt(image, mouse);
        if (target->IsClassSet("resize-grip") || target->GetTagName() == "scrollbarcorner")
            edges = 2 | 8;
        if (edges) {
            drag_ = {image->el, mouse, {image->el->GetOffsetLeft(), image->el->GetOffsetTop()}, Size(image->el), edges};
            return true;
        }
    }
    if (ClosestClass(target, "caption")) {
        // Double click on the caption maximizes or restores (RmlUi's dblclick needs the first click to propagate).
        const double t = Rml::GetSystemInterface()->GetElapsedTime();
        const bool dbl = lastCaptionEl_ == image->el && t - lastCaptionTime_ < 0.5;
        lastCaptionEl_ = dbl ? nullptr : image->el;
        lastCaptionTime_ = t;
        if (dbl) {
            Command("win.max", image->el);
            return true;
        }
        if (!image->maximized)
            drag_ = {image->el, mouse, {image->el->GetOffsetLeft(), image->el->GetOffsetTop()}, Size(image->el), 0};
        return true;
    }
    return false;
}

bool WindowManager::OnDoubleClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (ClosestClass(target, "cbtn") || !ClosestClass(target, "caption"))
        return false;
    if (Image* image = FindByElement(target)) {
        Command(image->minimized ? "win.max" : "win.max", image->el);
        return true;
    }
    return false;
}

int WindowManager::EdgesAt(Image* image, Rml::Vector2f mouse) const
{
    return EdgesAt(image->el, mouse);
}

int WindowManager::PaletteEdgesAt(Rml::Element* palette, Rml::Vector2f mouse) const
{
    if (!palette->IsClassSet("resizable"))
        return 0;
    const int edges = EdgesAt(palette, mouse);
    return palette->IsClassSet("rolled") ? edges & (1 | 2) : edges;
}

int WindowManager::EdgesAt(Rml::Element* window, Rml::Vector2f mouse) const
{
    const Rml::Vector2f p = Pos(window), s = Size(window);
    if (mouse.x < p.x || mouse.y < p.y || mouse.x >= p.x + s.x || mouse.y >= p.y + s.y)
        return 0;
    int edges = 0;
    if (mouse.x < p.x + kEdgeGrab)
        edges |= 1;
    if (mouse.x >= p.x + s.x - kEdgeGrab)
        edges |= 2;
    if (mouse.y < p.y + kEdgeGrab)
        edges |= 4;
    if (mouse.y >= p.y + s.y - kEdgeGrab)
        edges |= 8;
    return edges;
}

void WindowManager::UpdateEdgeCursor(Rml::Vector2f mouse)
{
    // Resize cursors along the edges of the image window under the mouse.
    Rml::Element* hover = doc_->GetContext()->GetHoverElement();
    Image* image = hover ? FindByElement(hover) : nullptr;
    int edges = image && !image->maximized && !image->minimized ? EdgesAt(image, mouse) : 0;
    Rml::Element* window = image ? image->el : nullptr;
    if (Rml::Element* palette = hover ? ClosestClass(hover, "palette") : nullptr) {
        edges = PaletteEdgesAt(palette, mouse);
        window = palette;
    }
    if (hover && (hover->IsClassSet("resize-grip") || hover->GetTagName() == "scrollbarcorner"))
        edges = 2 | 8;
    const char* cursor = edges == (1 | 4) || edges == (2 | 8) ? "nwse-resize"
        : edges == (2 | 4) || edges == (1 | 8)                 ? "nesw-resize"
        : edges & (1 | 2)                                      ? "ew-resize"
        : edges & (4 | 8)                                      ? "ns-resize"
                                                               : nullptr;
    Rml::Element* el = cursor ? window : nullptr;
    if (edgeCursorEl_ && (edgeCursorEl_ != el || !cursor))
        edgeCursorEl_->RemoveProperty("cursor");
    if (el)
        el->SetProperty("cursor", cursor);
    edgeCursorEl_ = el;
}

void WindowManager::SetSplit(Rml::Element* divider, float ratio)
{
    Rml::Element* parent = divider->GetParentNode();
    Rml::Element* a = parent ? parent->QuerySelector(".split-a") : nullptr;
    Rml::Element* b = parent ? parent->QuerySelector(".split-b") : nullptr;
    if (!a || !b)
        return;
    // Keep both columns at least 80 px wide.
    // Before the first layout the width is unknown: then only keep the ratio sensible.
    const float total = Size(parent).x - Size(divider).x;
    const float lo = total > 160 ? 80.f / total : 0.1f;
    ratio = std::clamp(ratio, lo, 1 - lo);
    a->SetProperty("flex", std::format("{:.4f} 1 0", ratio));
    b->SetProperty("flex", std::format("{:.4f} 1 0", 1 - ratio));
    divider->SetAttribute("ratio", std::format("{:.4f}", ratio));
}

void WindowManager::OnMouseMove(Rml::Vector2f mouse)
{
    if (splitDrag_) {
        Rml::Element* parent = splitDrag_->GetParentNode();
        const float x0 = Pos(parent).x, w = Size(parent).x - Size(splitDrag_).x;
        SetSplit(splitDrag_, (mouse.x - x0 - Size(splitDrag_).x / 2) / std::max(1.f, w));
        return;
    }
    if (!drag_.el) {
        UpdateEdgeCursor(mouse);
        return;
    }
    const Rml::Vector2f d = mouse - drag_.startMouse;
    if (drag_.edges == 0) {
        float x = drag_.startPos.x + d.x, y = drag_.startPos.y + d.y;
        // Keep the caption reachable.
        const Rml::Vector2i dim = doc_->GetContext()->GetDimensions();
        if (!ClosestClass(drag_.el, "mdi")) {
            x = std::clamp(x, 40 - drag_.startSize.x, float(dim.x) - 40);
            y = std::clamp(y, 0.f, float(dim.y) - 20);
        } else {
            const Rml::Vector2f ws = WorkspaceSize();
            x = std::clamp(x, 40 - drag_.startSize.x, ws.x - 40);
            y = std::clamp(y, -4.f, ws.y - 20);
        }
        SetPx(drag_.el, "left", std::round(x));
        SetPx(drag_.el, "top", std::round(y));
        return;
    }
    constexpr float kMinW = 120, kMinH = 60;
    float x = drag_.startPos.x, y = drag_.startPos.y, w = drag_.startSize.x, h = drag_.startSize.y;
    if (drag_.edges & 1) {
        const float nw = std::max(kMinW, w - d.x);
        x += w - nw;
        w = nw;
    }
    if (drag_.edges & 2)
        w = std::max(kMinW, w + d.x);
    if (drag_.edges & 4) {
        const float nh = std::max(kMinH, h - d.y);
        y += h - nh;
        h = nh;
    }
    if (drag_.edges & 8)
        h = std::max(kMinH, h + d.y);
    if (drag_.stretch) {
        // A palette keeps its natural height: the stretching part takes the change.
        SetPx(drag_.el, "left", std::round(x));
        SetPx(drag_.el, "top", std::round(y));
        SetPx(drag_.el, "width", std::round(w));
        SetPx(drag_.stretch, "height", std::round(std::max(40.f, drag_.stretchStart + h - drag_.startSize.y)));
        return;
    }
    SetRect(drag_.el, x, y, w, h);
}

void WindowManager::OnMouseUp()
{
    splitDrag_ = nullptr;
    drag_ = {};
}

void WindowManager::UpdateRulers(Image* image)
{
    if (image->minimized)
        return;
    Rml::Element* viewport = image->el->QuerySelector(".viewport");
    Rml::Element* canvas = image->el->QuerySelector(".canvas");
    if (!viewport || !canvas)
        return;
    // Centre the image when the view is larger than it.
    const Rml::Vector2f vs = viewport->GetBox().GetSize(Rml::BoxArea::Padding);
    const int mx = std::max(0, int((vs.x - std::round(float(image->Width()) * image->zoom)) / 2));
    const int my = std::max(0, int((vs.y - std::round(float(image->Height()) * image->zoom)) / 2));
    const std::string mxs = std::format("{}px", mx), mys = std::format("{}px", my);
    if (Attr(canvas, "mx") != mxs || Attr(canvas, "my") != mys) {
        canvas->SetProperty("margin-left", mxs);
        canvas->SetProperty("margin-top", mys);
        canvas->SetAttribute("mx", mxs);
        canvas->SetAttribute("my", mys);
    }
    auto setOffset = [](Rml::Element* ruler, float value) {
        if (!ruler)
            return;
        const std::string v = std::to_string(int(value));
        if (Attr(ruler, "offset") != v)
            ruler->SetAttribute("offset", v);
    };
    setOffset(image->el->QuerySelector(".ruler-h"), float(mx) - viewport->GetScrollLeft());
    setOffset(image->el->QuerySelector(".ruler-v"), float(my) - viewport->GetScrollTop());
}

void WindowManager::Update(double now, Rml::Vector2f mouse)
{
    const Rml::Vector2f ws = WorkspaceSize();
    for (const auto& im : images_) {
        if (im->maximized) {
            const Rml::Vector2f s = Size(im->el);
            if (std::fabs(s.x - ws.x) > 0.5f || std::fabs(s.y - ws.y) > 0.5f)
                SetRect(im->el, 0, 0, ws.x, ws.y);
        }
        UpdateRulers(im.get());
    }

    // Roll-up palettes: open while the mouse is over them, roll up shortly after it leaves.
    for (auto& p : palettes_) {
        if (p.el->HasAttribute("pinned") || p.el->GetComputedValues().display() == Rml::Style::Display::None)
            continue;
        const bool inside = Contains(p.el, mouse) || drag_.el == p.el;
        if (inside) {
            p.lastInside = now;
            if (p.el->IsClassSet("rolled"))
                p.el->SetClass("rolled", false);
        } else if (!p.el->IsClassSet("rolled") && now - p.lastInside > Conf().Number("ui.rollup_delay", 0.35)) {
            // Keep it open while one of its drop-down lists is open.
            Rml::Element* focus = doc_->GetContext()->GetFocusElement();
            if (!(focus && IsInside(focus, p.el) && focus->GetTagName() == "select"))
                p.el->SetClass("rolled", true);
        }
    }
}

} // namespace pictur::ui
