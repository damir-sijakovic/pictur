#include "ui/App.hpp"

#include "gfx/Painters.hpp"
#include "ui/UiUtil.hpp"

#include <GLFW/glfw3.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>

namespace pictur::ui {

namespace {

constexpr double kTooltipDelay = 0.5;
constexpr double kTooltipDuration = 6.0;

void ForEachElement(Rml::Element* root, const std::function<void(Rml::Element*)>& fn)
{
    fn(root);
    for (int i = 0; i < root->GetNumChildren(); ++i)
        ForEachElement(root->GetChild(i), fn);
}

} // namespace

App::App(GLFWwindow* window, Rml::Context* context) : window_(window), context_(context) {}

App::~App()
{
    if (doc_) {
        for (auto id : {Rml::EventId::Mousedown, Rml::EventId::Click, Rml::EventId::Dblclick, Rml::EventId::Mousemove,
                 Rml::EventId::Mouseover, Rml::EventId::Change})
            doc_->RemoveEventListener(id, this, id != Rml::EventId::Change);
    }
}

bool App::Load(const std::string& resourceDir)
{
    doc_ = context_->LoadDocument(resourceDir + "/ui/main.rml");
    if (!doc_)
        return false;

    menus_ = std::make_unique<MenuController>(
        doc_, [this](const std::string& cmd, Rml::Element* item) { Execute(cmd, item); },
        [this](const std::string& text) { SetStatus(text); });
    menus_->Load(resourceDir + "/ui/menus.rml");

    windows_ = std::make_unique<WindowManager>(doc_, [this] { RefreshImageState(); });
    windows_->onPaletteVisibility = [this](const std::string& id, bool visible) {
        static const std::pair<const char*, const char*> map[] = {
            {"pal-tooloptions", "tb-tooloptions"}, {"pal-layers", "tb-layers"}, {"pal-overview", "tb-overview"}, {"pal-histogram", "tb-histogram"}};
        for (auto [pal, btn] : map)
            if (id == pal)
                if (Rml::Element* b = doc_->GetElementById(btn))
                    b->SetClass("checked", visible);
    };

    tools_ = std::make_unique<ToolOptions>(doc_);
    tools_->BuildToolStrip();
    tools_->Select("arrow");
    ToolOptions::BuildNumEdits(doc_);

    // Capture phase: menus and window dragging see clicks before the target does.
    for (auto id : {Rml::EventId::Mousedown, Rml::EventId::Click, Rml::EventId::Dblclick, Rml::EventId::Mousemove, Rml::EventId::Mouseover})
        doc_->AddEventListener(id, this, true);
    doc_->AddEventListener(Rml::EventId::Change, this, false);

    UpdateColors();
    RefreshImageState();
    doc_->Show();
    return true;
}

void App::SetStatus(const std::string& text)
{
    if (Rml::Element* msg = doc_->GetElementById("status-msg")) {
        const std::string rml = Escape(text.empty() ? defaultStatus_ : text);
        if (msg->GetInnerRML() != rml)
            msg->SetInnerRML(rml);
    }
}

void App::RefreshImageState()
{
    const bool have = !windows_->Images().empty();
    const WindowManager::Image* active = windows_->Active();

    ForEachElement(doc_, [&](Rml::Element* el) {
        if (!el->HasAttribute("needs-image"))
            return;
        if (el->IsClassSet("mb")) {
            el->SetProperty("display", have ? "block" : "none");
        } else if (!el->HasAttribute("always-disabled")) {
            if (have)
                el->RemoveAttribute("disabled");
            else
                el->SetAttribute("disabled", "1");
        }
    });
    menus_->SetHaveImage(have);

    // Window menu list.
    std::vector<std::string> titles;
    int activeIndex = -1;
    for (size_t i = 0; i < windows_->Images().size(); ++i) {
        titles.push_back(windows_->Images()[i]->Title());
        if (windows_->Images()[i].get() == active)
            activeIndex = int(i);
    }
    menus_->SetWindowList(titles, activeIndex);

    // Status bar, window title, layer palette and overview.
    if (Rml::Element* info = doc_->GetElementById("status-img")) {
        info->SetInnerRML(active ? std::format("Image:  {} x {} x 16 Million - {:.1f} KBytes", active->width, active->height,
                                       double(active->width) * active->height * 4 / 1024.0 + 1.0)
                                 : "Image: None");
    }
    glfwSetWindowTitle(window_, active ? std::format("Pictur - {}", active->name).c_str() : "Pictur");

    if (Rml::Element* title = doc_->GetElementById("layers-title"))
        title->SetInnerRML(active ? "Layer Palette - " + Escape(active->layer) : "Layer Palette");
    if (Rml::Element* list = doc_->GetElementById("layer-list")) {
        list->SetInnerRML(active ? std::format(R"(<div class="layer-row"><div class="ltree"/><div class="ldots" paint="layer-raster"/>)"
                                               R"(<div class="lname">{}</div><div class="leye" icon="eyeglass" tip="Toggle Layer Visibility"/></div>)",
                                       Escape(active->layer))
                                 : "");
    }
    if (Rml::Element* props = doc_->GetElementById("layer-props")) {
        props->SetInnerRML(active ? R"(<div class="lprops-row"><div class="lopacity" paint="opacity-ramp" value="100" tip="Layer Opacity"/>)"
                                    R"(<div class="lblend" tip="Blend Mode">Normal</div><div class="lblend-arrow"/>)"
                                    R"(<div class="llock" icon="lock-open-off" tip="Lock Transparency"/></div>)"
                                  : "");
    }
    if (Rml::Element* thumb = doc_->GetElementById("overview-thumb")) {
        if (!active) {
            thumb->RemoveAttribute("paint");
        } else if (active->transparent) {
            thumb->SetAttribute("paint", "checker");
            thumb->SetAttribute("cell", "4");
        } else {
            thumb->SetAttribute("paint", "swatch");
            thumb->SetAttribute("color", Hex(active->background));
        }
    }
}

void App::ShowDialog(const std::string& id)
{
    Rml::Element* dlg = doc_->GetElementById(id);
    if (!dlg)
        return;
    menus_->CloseAll();
    CloseDialog();
    openDialog_ = id;
    doc_->GetElementById("modal-shade")->SetClass("shown", true);
    dlg->SetClass("shown", true);
    doc_->UpdateDocument();
    const Rml::Vector2i dim = context_->GetDimensions();
    const Rml::Vector2f s = Size(dlg);
    SetPx(dlg, "left", std::round((float(dim.x) - s.x) / 2));
    SetPx(dlg, "top", std::round((float(dim.y) - s.y) / 2.5f));
    if (id == "dlg-new")
        UpdateNewImageMemory();
}

void App::CloseDialog()
{
    if (openDialog_.empty())
        return;
    if (Rml::Element* dlg = doc_->GetElementById(openDialog_))
        dlg->SetClass("shown", false);
    doc_->GetElementById("modal-shade")->SetClass("shown", false);
    openDialog_.clear();
}

void App::UpdateNewImageMemory()
{
    Rml::Element* w = doc_->GetElementById("new-width");
    Rml::Element* h = doc_->GetElementById("new-height");
    Rml::Element* mem = doc_->GetElementById("new-mem");
    if (!w || !h || !mem)
        return;
    const double kb = double(ToolOptions::NumEditValue(w)) * ToolOptions::NumEditValue(h) * 4 / 1024.0 + 1.0;
    mem->SetInnerRML(kb >= 1024 ? std::format("Memory Required: {:.1f} MBytes", kb / 1024.0) : std::format("Memory Required: {:.1f} KBytes", kb));
}

void App::TogglePalette(const std::string& paletteId, const std::string& buttonId)
{
    windows_->SetPaletteVisible(paletteId, !windows_->IsPaletteVisible(paletteId));
    (void)buttonId;
}

void App::UpdateColors()
{
    auto set = [&](const char* id, unsigned rgb) {
        if (Rml::Element* el = doc_->GetElementById(id))
            el->SetProperty("background-color", Hex(rgb));
    };
    set("cp-fg", fg_);
    set("cp-fg-small", fg_);
    set("cp-bg", bg_);
    set("cp-bg-small", bg_);
}

void App::UpdateColorReadout(Rml::Element* field, Rml::Vector2f mouse)
{
    Rml::Element* r = doc_->GetElementById("cp-r");
    Rml::Element* g = doc_->GetElementById("cp-g");
    Rml::Element* b = doc_->GetElementById("cp-b");
    Rml::Element* preview = doc_->GetElementById("cp-preview");
    if (!field) {
        for (Rml::Element* e : {r, g, b})
            if (e && e->GetInnerRML() != "--")
                e->SetInnerRML("--");
        if (preview && Attr(preview, "paint") != "no-color")
            preview->SetAttribute("paint", "no-color");
        return;
    }
    const Rml::Vector2f p = Pos(field), s = Size(field);
    unsigned char rgb[3];
    HslFieldColor((mouse.x - p.x) / std::max(1.f, s.x - 1), (mouse.y - p.y) / std::max(1.f, s.y), rgb);
    r->SetInnerRML(std::to_string(rgb[0]));
    g->SetInnerRML(std::to_string(rgb[1]));
    b->SetInnerRML(std::to_string(rgb[2]));
    preview->SetAttribute("paint", "swatch");
    preview->SetAttribute("color", Hex(unsigned(rgb[0]) << 16 | unsigned(rgb[1]) << 8 | rgb[2]));
}

void App::Execute(const std::string& cmd, Rml::Element* source)
{
    if (cmd.starts_with("palette.") || cmd == "win.min" || cmd == "win.max" || (cmd == "win.close" && source && ClosestClass(source, "mdi"))) {
        windows_->Command(cmd, source);
        return;
    }
    if (cmd.starts_with("dialog.")) {
        if (cmd == "dialog.ok" && openDialog_ == "dlg-new") {
            const int w = ToolOptions::NumEditValue(doc_->GetElementById("new-width"));
            const int h = ToolOptions::NumEditValue(doc_->GetElementById("new-height"));
            std::string bg = "transparent";
            if (auto* sel = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("new-bg")))
                bg = sel->GetValue();
            const unsigned color = bg == "white" ? 0xFFFFFF : bg == "black" ? 0x000000 : bg == "fg" ? fg_ : bg == "bg" ? bg_ : 0xFFFFFF;
            CloseDialog();
            windows_->CreateImage(w, h, bg == "transparent", color);
        } else {
            CloseDialog();
        }
        return;
    }

    if (cmd == "file.new") {
        ShowDialog("dlg-new");
    } else if (cmd == "file.close" || cmd == "win.close") {
        windows_->Close(windows_->Active());
    } else if (cmd == "file.exit") {
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
    } else if (cmd == "help.about") {
        ShowDialog("dlg-about");
    } else if (cmd == "toggle.tooloptions") {
        TogglePalette("pal-tooloptions", "tb-tooloptions");
    } else if (cmd == "toggle.layers") {
        TogglePalette("pal-layers", "tb-layers");
    } else if (cmd == "toggle.overview") {
        TogglePalette("pal-overview", "tb-overview");
    } else if (cmd == "toggle.histogram") {
        TogglePalette("pal-histogram", "tb-histogram");
    } else if (cmd == "toggle.colorpanel" || cmd == "toggle.toolstrip") {
        const char* id = cmd == "toggle.colorpanel" ? "colorpanel" : "toolstrip";
        Rml::Element* el = doc_->GetElementById(id);
        const bool visible = el->GetComputedValues().display() == Rml::Style::Display::None;
        el->SetProperty("display", visible ? "block" : "none");
        if (Rml::Element* b = doc_->GetElementById(cmd == "toggle.colorpanel" ? "tb-colorpanel" : "tb-toolstrip"))
            b->SetClass("checked", visible);
    } else if (cmd == "view.rulers") {
        windows_->SetRulers(!windows_->Rulers());
        menus_->SetChecked("view.rulers", windows_->Rulers());
    } else if (cmd == "win.cascade") {
        windows_->Cascade();
    } else if (cmd == "win.tileh" || cmd == "win.tilev") {
        windows_->Tile(cmd == "win.tilev");
    } else if (cmd == "win.closeall") {
        windows_->CloseAll();
    } else if (cmd == "win.fit") {
        windows_->FitToImage(windows_->Active());
    } else if (cmd == "win.new" || cmd == "win.duplicate") {
        if (const auto* a = windows_->Active())
            windows_->CreateImage(a->width, a->height, a->transparent, a->background);
    } else if (cmd == "win.activate") {
        const int index = source ? source->GetAttribute<int>("index", -1) : -1;
        if (index >= 0 && index < int(windows_->Images().size())) {
            WindowManager::Image* im = windows_->Images()[size_t(index)].get();
            if (im->minimized)
                windows_->Command("win.max", im->el);
            windows_->Activate(im);
        }
    } else if (cmd == "color.swap") {
        std::swap(fg_, bg_);
        UpdateColors();
    } else {
        SetStatus(std::format("\"{}\" is not available yet.", source ? Attr(source, "tip", cmd) : cmd));
    }
}

void App::OnMouseDown(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    tipTarget_ = nullptr;
    if (tipShown_) {
        doc_->GetElementById("tooltip")->SetClass("shown", false);
        tipShown_ = false;
    }
    if (menus_->OnMouseDown(event)) {
        event.StopPropagation();
        return;
    }
    if (tools_->OnMouseDown(event)) {
        event.StopPropagation();
        return;
    }
    if (windows_->OnMouseDown(event, mouse_)) {
        event.StopPropagation();
        return;
    }
    // Colour field: left click picks the foreground, right click the background.
    if (target->GetId() == "cp-field-inner") {
        const Rml::Vector2f p = Pos(target), s = Size(target);
        unsigned char rgb[3];
        HslFieldColor((mouse_.x - p.x) / std::max(1.f, s.x - 1), (mouse_.y - p.y) / std::max(1.f, s.y), rgb);
        const unsigned c = unsigned(rgb[0]) << 16 | unsigned(rgb[1]) << 8 | rgb[2];
        (event.GetParameter<int>("button", 0) == 1 ? bg_ : fg_) = c;
        UpdateColors();
    }
}

void App::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (menus_->OnClick(event)) {
        event.StopPropagation();
        return;
    }
    if (tools_->OnClick(event)) {
        event.StopPropagation();
        if (!openDialog_.empty())
            UpdateNewImageMemory();
        return;
    }
    if (Rml::Element* toolBtn = ClosestClass(target, "tool")) {
        tools_->Select(Attr(toolBtn, "tool"));
        return;
    }
    if (Rml::Element* cmdEl = Closest(target, "cmd")) {
        if (cmdEl->HasAttribute("disabled"))
            return;
        Execute(Attr(cmdEl, "cmd"), cmdEl);
        event.StopPropagation();
    }
}

void App::OnMouseMove(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (target && target->GetId() == "cp-field-inner")
        UpdateColorReadout(target, mouse_);
    else
        UpdateColorReadout(nullptr, mouse_);

    if (!menus_->IsOpen() && target && target->IsClassSet("canvas")) {
        const Rml::Vector2f p = Pos(target);
        SetStatus(std::format("({}, {})", int(mouse_.x - p.x), int(mouse_.y - p.y)));
    }
}

void App::OnMouseOver(Rml::Event& event)
{
    if (menus_->OnMouseOver(event))
        return;
    Rml::Element* target = event.GetTargetElement();
    if (!menus_->IsOpen()) {
        Rml::Element* s = Closest(target, "status");
        SetStatus(s ? Attr(s, "status") : std::string());
    }
    Rml::Element* tip = Closest(target, "tip");
    if (tip != tipTarget_) {
        tipTarget_ = tip;
        tipSince_ = now_;
        if (tipShown_) {
            doc_->GetElementById("tooltip")->SetClass("shown", false);
            tipShown_ = false;
            // Moving between toolbar buttons keeps tooltips coming without the delay.
            tipSince_ = now_ - kTooltipDelay + 0.05;
        }
    }
}

void App::OnChange(Rml::Event& event)
{
    if (tools_->OnChange(event) && !openDialog_.empty())
        UpdateNewImageMemory();
}

void App::ProcessEvent(Rml::Event& event)
{
    switch (event.GetId()) {
    case Rml::EventId::Mousedown: OnMouseDown(event); break;
    case Rml::EventId::Click: OnClick(event); break;
    case Rml::EventId::Dblclick:
        if (windows_->OnDoubleClick(event))
            event.StopPropagation();
        break;
    case Rml::EventId::Mousemove: OnMouseMove(event); break;
    case Rml::EventId::Mouseover: OnMouseOver(event); break;
    case Rml::EventId::Change: OnChange(event); break;
    default: break;
    }
}

void App::OnRawMouseMove(float x, float y)
{
    mouse_ = {x, y};
    windows_->OnMouseMove(mouse_);
    tools_->OnMouseMove(x);
}

void App::OnRawMouseUp()
{
    windows_->OnMouseUp();
    tools_->OnMouseUp();
}

void App::UpdateTooltip(double now)
{
    Rml::Element* tooltip = doc_->GetElementById("tooltip");
    if (!tipTarget_ || menus_->IsOpen() || windows_->Dragging()) {
        if (tipShown_) {
            tooltip->SetClass("shown", false);
            tipShown_ = false;
        }
        return;
    }
    if (!tipShown_ && now - tipSince_ > kTooltipDelay && now - tipSince_ < kTooltipDuration) {
        tooltip->SetInnerRML(Escape(Attr(tipTarget_, "tip")));
        SetPx(tooltip, "left", mouse_.x);
        SetPx(tooltip, "top", mouse_.y + 20);
        tooltip->SetClass("shown", true);
        doc_->UpdateDocument();
        // Keep it inside the window.
        const Rml::Vector2i dim = context_->GetDimensions();
        const Rml::Vector2f s = Size(tooltip);
        if (mouse_.x + s.x > float(dim.x))
            SetPx(tooltip, "left", float(dim.x) - s.x - 1);
        if (mouse_.y + 20 + s.y > float(dim.y))
            SetPx(tooltip, "top", mouse_.y - s.y - 4);
        tipShown_ = true;
    } else if (tipShown_ && now - tipSince_ > kTooltipDuration) {
        tooltip->SetClass("shown", false);
        tipShown_ = false;
    }
}

void App::Update(double now)
{
    now_ = now;
    menus_->Update(now);
    windows_->Update(now, mouse_);
    UpdateTooltip(now);
    doc_->SetClass("alt-keys", altDown_ || menus_->InKeyboardMode());
}

bool App::OnKey(int key, int action, int mods)
{
    const bool press = action == GLFW_PRESS || action == GLFW_REPEAT;
    const bool isAlt = key == GLFW_KEY_LEFT_ALT || key == GLFW_KEY_RIGHT_ALT;

    if (isAlt) {
        if (action == GLFW_PRESS) {
            altDown_ = true;
            altUsed_ = false;
        } else if (action == GLFW_RELEASE) {
            if (altDown_ && !altUsed_ && openDialog_.empty())
                menus_->EnterKeyboardMode();
            altDown_ = false;
        }
        return true;
    }
    if (!press)
        return false;
    if (altDown_)
        altUsed_ = true;

    if (!openDialog_.empty()) {
        if (key == GLFW_KEY_ESCAPE) {
            CloseDialog();
            return true;
        }
        if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) {
            Execute("dialog.ok");
            return true;
        }
        return false;
    }

    if (menus_->IsOpen() || menus_->InKeyboardMode())
        return menus_->OnKey(key, mods);

    if (key == GLFW_KEY_F10) {
        menus_->EnterKeyboardMode();
        return true;
    }
    if ((mods & GLFW_MOD_ALT) && !(mods & GLFW_MOD_CONTROL) && key >= GLFW_KEY_A && key <= GLFW_KEY_Z)
        return menus_->OpenByMnemonic(char('a' + (key - GLFW_KEY_A)));

    // Accelerators.
    const bool ctrl = mods & GLFW_MOD_CONTROL, shift = mods & GLFW_MOD_SHIFT, alt = mods & GLFW_MOD_ALT;
    const bool haveImage = windows_->Active() != nullptr;
    if (ctrl && !shift && !alt && key == GLFW_KEY_N) {
        Execute("file.new");
        return true;
    }
    if (ctrl && alt && key == GLFW_KEY_R) {
        Execute("view.rulers");
        return true;
    }
    if (ctrl && !alt && key == GLFW_KEY_W && haveImage) {
        Execute("win.fit");
        return true;
    }
    if (ctrl && key == GLFW_KEY_F4 && haveImage) {
        Execute("file.close");
        return true;
    }
    if (shift && !ctrl && key == GLFW_KEY_W && haveImage) {
        Execute("win.new");
        return true;
    }
    return false;
}

} // namespace pictur::ui
