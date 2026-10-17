#include "ui/WindowManager.hpp"

#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace pictur::ui {

namespace {

constexpr float kFrame = 4;       // window border (bevel + padding)
constexpr float kCaption = 19;    // caption height including the gap below it
constexpr float kRuler = 16;
constexpr float kEdgeGrab = 5;    // resize border width
constexpr float kMinimizedW = 160, kMinimizedH = 27;
constexpr double kRollUpDelay = 0.35;

} // namespace

std::string WindowManager::Image::Title() const
{
    return std::format("{} [1:1] ({})", name, layer);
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

WindowManager::Image* WindowManager::CreateImage(int width, int height, bool transparent, unsigned background)
{
    auto image = std::make_unique<Image>();
    image->name = std::format("Image{}", ++counter_);
    image->layer = transparent ? "Layer1" : "Background";
    image->width = width;
    image->height = height;
    image->transparent = transparent;
    image->background = background;

    Rml::ElementPtr el = doc_->CreateElement("div");
    el->SetClass("mdi", true);
    if (!rulers_)
        el->SetClass("no-rulers", true);
    const std::string canvas = transparent
        ? std::format(R"(<div class="canvas" paint="checker" style="width: {}px; height: {}px;"/>)", width, height)
        : std::format(R"(<div class="canvas" paint="swatch" color="{}" style="width: {}px; height: {}px;"/>)", Hex(background), width, height);
    el->SetInnerRML(std::format(R"(
        <div class="caption">
            <div class="cicon" icon="photo" style="color: #e8a000;"/>
            <div class="ctitle">{}</div>
            <div class="cbtn" cmd="win.min" icon="minus" tip="Minimize"/>
            <div class="cbtn max" cmd="win.max" icon="square" tip="Maximize"/>
            <div class="cbtn close" cmd="win.close" icon="x" tip="Close"/>
        </div>
        <div class="imgarea">
            <div class="ruler-row"><div class="ruler-corner" paint="ruler-corner"/><div class="ruler-h" paint="ruler-h" length="{}" offset="0"/></div>
            <div class="canvas-row">
                <div class="ruler-v" paint="ruler-v" length="{}" offset="0"/>
                <div class="viewport">{}</div>
            </div>
        </div>
        <div class="resize-grip"/>)",
        Escape(image->Title()), width, height, canvas));

    // Size the window to fit the image, cascading from the top left like PSP.
    const Rml::Vector2f ws = WorkspaceSize();
    const float offset = float((images_.size() % 8) * 24);
    const float w = std::min(float(width) + 2 * kFrame + (rulers_ ? kRuler : 0), std::max(160.f, ws.x - offset - 4));
    const float h = std::min(float(height) + 2 * kFrame + kCaption + (rulers_ ? kRuler : 0), std::max(100.f, ws.y - offset - 4));
    image->el = workspace_->AppendChild(std::move(el));
    SetRect(image->el, 2 + offset, 2 + offset, w, h);

    images_.push_back(std::move(image));
    Image* created = images_.back().get();
    Activate(created);
    return created;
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
        const float w = std::min(float(im->width) + 2 * kFrame + (rulers_ ? kRuler : 0), ws.x * 0.75f);
        const float h = std::min(float(im->height) + 2 * kFrame + kCaption + (rulers_ ? kRuler : 0), ws.y * 0.75f);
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
    SetPx(image->el, "width", float(image->width) + 2 * kFrame + (rulers_ ? kRuler : 0));
    SetPx(image->el, "height", float(image->height) + 2 * kFrame + kCaption + (rulers_ ? kRuler : 0));
    UpdateCaptionButtons(image);
}

void WindowManager::SetRulers(bool visible)
{
    rulers_ = visible;
    for (const auto& im : images_)
        im->el->SetClass("no-rulers", !visible);
}

void WindowManager::SetPaletteVisible(const std::string& id, bool visible)
{
    Rml::Element* pal = doc_->GetElementById(id);
    if (!pal)
        return;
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

    // Dialogs and palettes move by their caption.
    Rml::Element* win = ClosestClass(target, "palette");
    if (!win)
        win = ClosestClass(target, "dialog");
    if (win) {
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
    if ((target == image->el || target->IsClassSet("resize-grip")) && !image->maximized && !image->minimized) {
        const Rml::Vector2f p = Pos(image->el), s = Size(image->el);
        int edges = 0;
        if (mouse.x < p.x + kEdgeGrab)
            edges |= 1;
        if (mouse.x >= p.x + s.x - kEdgeGrab)
            edges |= 2;
        if (mouse.y < p.y + kEdgeGrab)
            edges |= 4;
        if (mouse.y >= p.y + s.y - kEdgeGrab)
            edges |= 8;
        if (target->IsClassSet("resize-grip"))
            edges = 2 | 8;
        if (edges) {
            drag_ = {image->el, mouse, {image->el->GetOffsetLeft(), image->el->GetOffsetTop()}, s, edges};
            return true;
        }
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

void WindowManager::OnMouseMove(Rml::Vector2f mouse)
{
    if (!drag_.el)
        return;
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
    SetRect(drag_.el, x, y, w, h);
}

void WindowManager::OnMouseUp()
{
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
    const int mx = std::max(0, int((vs.x - float(image->width)) / 2));
    const int my = std::max(0, int((vs.y - float(image->height)) / 2));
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
        } else if (!p.el->IsClassSet("rolled") && now - p.lastInside > kRollUpDelay) {
            // Keep it open while one of its drop-down lists is open.
            Rml::Element* focus = doc_->GetContext()->GetFocusElement();
            if (!(focus && IsInside(focus, p.el) && focus->GetTagName() == "select"))
                p.el->SetClass("rolled", true);
        }
    }
}

} // namespace pictur::ui
