// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/MenuController.hpp"
#include "app/Config.hpp"

#include "ui/UiUtil.hpp"

#include <GLFW/glfw3.h>
#include <RmlUi/Core.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace pictur::ui {

namespace {

// Seconds of hovering before a submenu opens or closes.
double SubmenuDelay() { return Conf().Number("ui.submenu_delay", 0.25); }

bool IsDisabled(Rml::Element* item)
{
    return item->HasAttribute("disabled");
}

} // namespace

MenuController::MenuController(Rml::ElementDocument* doc, CommandFn onCommand, StatusFn onStatus)
    : doc_(doc), onCommand_(std::move(onCommand)), onStatus_(std::move(onStatus))
{
    bar_ = doc_->GetElementById("menubar");
}

bool MenuController::Load(const std::string& menusFile)
{
    std::ifstream in(menusFile);
    if (!in) {
        Rml::Log::Message(Rml::Log::LT_ERROR, "Cannot open %s", menusFile.c_str());
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    Rml::Element* container = doc_->GetElementById("menus");
    if (!container)
        return false;
    container->SetInnerRML(ss.str());
    DecorateItems();
    return true;
}

void MenuController::Refresh()
{
    DecorateItems();
    Rml::ElementList menus;
    doc_->GetElementsByClassName(menus, "menu");
    for (Rml::Element* m : menus)
        m->RemoveAttribute("sized");
}

// Turns <mi icon=".." key="..">Label</mi> into icon / label / accelerator / arrow cells.
void MenuController::DecorateItems()
{
    Rml::ElementList items;
    doc_->GetElementsByTagName(items, "mi");
    for (Rml::Element* mi : items) {
        if (mi->HasAttribute("decorated"))
            continue;
        const std::string label = mi->GetInnerRML();
        const std::string icon = Attr(mi, "icon");
        const std::string key = Attr(mi, "key");
        if (auto u = label.find("<u>"); u != std::string::npos && u + 3 < label.size())
            mi->SetAttribute("mn", std::string(1, char(std::tolower(static_cast<unsigned char>(label[u + 3])))));
        if (mi->HasAttribute("sub"))
            mi->SetClass("sub", true);
        if (mi->HasAttribute("disabled"))
            mi->SetAttribute("always-disabled", "1");
        mi->RemoveAttribute("icon");
        mi->SetInnerRML("<span class=\"mi-icon\"" + (icon.empty() ? std::string() : " icon=\"" + icon + "\"") + "></span>" +
            "<span class=\"mi-label\">" + label + "</span>" + (key.empty() ? std::string() : "<span class=\"mi-key\">" + key + "</span>") +
            "<span class=\"mi-arrow\"></span>");
        mi->SetAttribute("decorated", "1");
    }
}

// Sizes a popup like Windows does: icon column, label column, left-aligned accelerator column, arrow.
void MenuController::SizeMenu(Rml::Element* menu)
{
    if (menu->HasAttribute("sized"))
        return;
    auto plain = [](const std::string& rml) {
        std::string out;
        bool tag = false;
        for (char c : rml) {
            if (c == '<')
                tag = true;
            else if (c == '>')
                tag = false;
            else if (!tag)
                out += c;
        }
        // Undo entity escaping for measuring.
        for (auto [from, to] : {std::pair<const char*, const char*>{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}})
            for (size_t p; (p = out.find(from)) != std::string::npos;)
                out.replace(p, std::strlen(from), to);
        return out;
    };
    float labelW = 0, keyW = 0;
    std::vector<Rml::Element*> labels, keys;
    for (Rml::Element* it : Items(menu)) {
        if (Rml::Element* l = it->QuerySelector(".mi-label")) {
            labels.push_back(l);
            labelW = std::max(labelW, float(Rml::ElementUtilities::GetStringWidth(l, plain(l->GetInnerRML()))));
        }
        if (Rml::Element* k = it->QuerySelector(".mi-key")) {
            keys.push_back(k);
            keyW = std::max(keyW, float(Rml::ElementUtilities::GetStringWidth(k, plain(k->GetInnerRML()))));
        }
    }
    labelW = std::ceil(labelW) + 14;
    keyW = keyW > 0 ? std::ceil(keyW) + 8 : 0;
    for (Rml::Element* l : labels)
        SetPx(l, "width", labelW);
    for (Rml::Element* k : keys)
        SetPx(k, "width", keyW);
    // 6 padding, icon column (22, or 10 in compact menus), 14 arrow column.
    SetPx(menu, "width", 6 + (menu->IsClassSet("compact") ? 10 : 22) + labelW + keyW + 14);
    menu->SetAttribute("sized", "1");
}

std::vector<Rml::Element*> MenuController::BarItems() const
{
    std::vector<Rml::Element*> out;
    for (int i = 0; i < bar_->GetNumChildren(); ++i) {
        Rml::Element* c = bar_->GetChild(i);
        if (c->IsClassSet("mb") && c->GetComputedValues().display() != Rml::Style::Display::None)
            out.push_back(c);
    }
    return out;
}

std::vector<Rml::Element*> MenuController::Items(Rml::Element* menu) const
{
    std::vector<Rml::Element*> out;
    Rml::ElementList items;
    menu->GetElementsByTagName(items, "mi");
    for (Rml::Element* mi : items)
        if (mi->GetParentNode() == menu || mi->GetParentNode()->GetParentNode() == menu) // direct, or inside #window-list
            out.push_back(mi);
    return out;
}

size_t MenuController::LevelOf(Rml::Element* menu) const
{
    for (size_t i = 0; i < stack_.size(); ++i)
        if (stack_[i].menu == menu)
            return i;
    return size_t(-1);
}

void MenuController::CloseAll()
{
    CloseFrom(0);
}

void MenuController::CloseFrom(size_t level)
{
    while (stack_.size() > level) {
        Level& l = stack_.back();
        l.menu->SetClass("shown", false);
        if (l.hot)
            l.hot->SetClass("hot", false);
        stack_.pop_back();
    }
    if (stack_.empty()) {
        if (openBarItem_)
            openBarItem_->SetClass("open", false);
        openBarItem_ = nullptr;
        bar_->SetClass("tracking", false);
        for (Rml::Element* b : BarItems())
            b->SetClass("hot", false);
        keyboardBar_ = -1;
        pendingSub_ = nullptr;
        onStatus_({});
    }
}

void MenuController::OpenBarMenu(Rml::Element* barItem, bool selectFirst)
{
    Rml::Element* menu = doc_->GetElementById(Attr(barItem, "menu"));
    if (!menu)
        return;
    const int keepKeyboard = keyboardBar_;
    CloseFrom(0);
    keyboardBar_ = keepKeyboard;
    for (Rml::Element* b : BarItems())
        b->SetClass("hot", false);

    openBarItem_ = barItem;
    barItem->SetClass("open", true);
    bar_->SetClass("tracking", true);

    SizeMenu(menu);
    const Rml::Vector2f p = Pos(barItem), s = Size(barItem);
    SetPx(menu, "left", p.x);
    SetPx(menu, "top", p.y + s.y);
    menu->SetClass("shown", true);
    doc_->UpdateDocument();

    // Keep the popup on screen.
    const Rml::Vector2i dim = doc_->GetContext()->GetDimensions();
    const Rml::Vector2f ms = Size(menu);
    if (p.x + ms.x > dim.x)
        SetPx(menu, "left", std::max(0.f, dim.x - ms.x));

    stack_.push_back({menu, nullptr, barItem});
    if (selectFirst) {
        for (Rml::Element* it : Items(menu))
            if (it->IsVisible(true)) {
                SetHot(0, it);
                break;
            }
    }
}

void MenuController::OpenPopup(const std::string& menuId, float x, float y)
{
    Rml::Element* menu = doc_->GetElementById(menuId);
    if (!menu)
        return;
    CloseAll();
    DecorateItems();
    SizeMenu(menu);
    SetPx(menu, "left", x);
    SetPx(menu, "top", y);
    menu->SetClass("shown", true);
    doc_->UpdateDocument();
    const Rml::Vector2i dim = doc_->GetContext()->GetDimensions();
    const Rml::Vector2f ms = Size(menu);
    if (x + ms.x > float(dim.x))
        SetPx(menu, "left", std::max(0.f, x - ms.x));
    if (y + ms.y > float(dim.y))
        SetPx(menu, "top", std::max(0.f, y - ms.y));
    stack_.push_back({menu, nullptr, nullptr});
}

void MenuController::OpenSubmenu(Rml::Element* item, bool selectFirst)
{
    Rml::Element* parentMenu = ClosestClass(item, "menu");
    const size_t level = LevelOf(parentMenu);
    if (level == size_t(-1))
        return;
    Rml::Element* sub = doc_->GetElementById(Attr(item, "sub"));
    if (!sub)
        return;
    if (stack_.size() > level + 1 && stack_[level + 1].menu == sub) {
        if (selectFirst && !stack_[level + 1].hot)
            MoveHot(+1);
        return;
    }
    CloseFrom(level + 1);
    SetHot(level, item);

    const Rml::Vector2f pm = Pos(parentMenu), psz = Size(parentMenu);
    const Rml::Vector2f pi = Pos(item);
    SizeMenu(sub);
    float left = pm.x + psz.x - 3, top = pi.y - 3;
    SetPx(sub, "left", left);
    SetPx(sub, "top", top);
    sub->SetClass("shown", true);
    doc_->UpdateDocument();

    const Rml::Vector2i dim = doc_->GetContext()->GetDimensions();
    const Rml::Vector2f ss = Size(sub);
    if (left + ss.x > dim.x)
        SetPx(sub, "left", std::max(0.f, pm.x - ss.x + 3));
    if (top + ss.y > dim.y)
        SetPx(sub, "top", std::max(0.f, dim.y - ss.y));

    stack_.push_back({sub, nullptr, item});
    pendingSub_ = nullptr;
    if (selectFirst)
        MoveHot(+1);
}

void MenuController::SetHot(size_t level, Rml::Element* item)
{
    if (level >= stack_.size())
        return;
    Level& l = stack_[level];
    if (l.hot == item)
        return;
    if (l.hot)
        l.hot->SetClass("hot", false);
    l.hot = item;
    if (item) {
        item->SetClass("hot", true);
        onStatus_(Attr(item, "status"));
    }
}

void MenuController::Activate(Rml::Element* item)
{
    if (IsDisabled(item))
        return;
    if (item->HasAttribute("sub")) {
        OpenSubmenu(item, true);
        return;
    }
    const std::string cmd = Attr(item, "cmd");
    CloseAll();
    if (!cmd.empty())
        onCommand_(cmd, item);
}

void MenuController::MoveHot(int direction)
{
    if (stack_.empty())
        return;
    Level& l = stack_.back();
    std::vector<Rml::Element*> items;
    for (Rml::Element* it : Items(l.menu))
        if (it->IsVisible(true))
            items.push_back(it);
    if (items.empty())
        return;
    auto it = std::find(items.begin(), items.end(), l.hot);
    int idx = it == items.end() ? (direction > 0 ? -1 : 0) : int(it - items.begin());
    idx = (idx + direction + int(items.size())) % int(items.size());
    SetHot(stack_.size() - 1, items[size_t(idx)]);
}

void MenuController::SwitchBar(int direction)
{
    std::vector<Rml::Element*> bar = BarItems();
    if (bar.empty())
        return;
    Rml::Element* current = openBarItem_;
    if (!current && keyboardBar_ >= 0 && keyboardBar_ < int(bar.size()))
        current = bar[size_t(keyboardBar_)];
    auto it = std::find(bar.begin(), bar.end(), current);
    int idx = it == bar.end() ? 0 : int(it - bar.begin());
    idx = (idx + direction + int(bar.size())) % int(bar.size());
    if (IsOpen()) {
        OpenBarMenu(bar[size_t(idx)], true);
    } else {
        for (Rml::Element* b : bar)
            b->SetClass("hot", false);
        bar[size_t(idx)]->SetClass("hot", true);
        keyboardBar_ = idx;
    }
}

void MenuController::EnterKeyboardMode()
{
    if (IsOpen()) {
        CloseAll();
        return;
    }
    if (keyboardBar_ >= 0) {
        CloseAll();
        return;
    }
    std::vector<Rml::Element*> bar = BarItems();
    if (bar.empty())
        return;
    keyboardBar_ = 0;
    bar[0]->SetClass("hot", true);
}

bool MenuController::OpenByMnemonic(char letter)
{
    letter = char(std::tolower(static_cast<unsigned char>(letter)));
    for (Rml::Element* b : BarItems()) {
        const std::string rml = b->GetInnerRML();
        auto u = rml.find("<u>");
        if (u != std::string::npos && u + 3 < rml.size() && std::tolower(static_cast<unsigned char>(rml[u + 3])) == letter) {
            OpenBarMenu(b, true);
            return true;
        }
    }
    return false;
}

bool MenuController::OnMouseDown(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (Rml::Element* barItem = ClosestClass(target, "mb")) {
        if (openBarItem_ == barItem)
            CloseAll();
        else
            OpenBarMenu(barItem, false);
        return true;
    }
    if (ClosestClass(target, "menu"))
        return true;
    if (IsOpen() || keyboardBar_ >= 0) {
        CloseAll();
        return true; // the click that closes a menu does nothing else, as in Windows
    }
    return false;
}

bool MenuController::OnMouseOver(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (!IsOpen()) {
        return false;
    }
    if (Rml::Element* barItem = ClosestClass(target, "mb")) {
        if (barItem != openBarItem_)
            OpenBarMenu(barItem, false);
        return true;
    }
    Rml::Element* item = nullptr;
    for (Rml::Element* e = target; e; e = e->GetParentNode())
        if (e->GetTagName() == "mi") {
            item = e;
            break;
        }
    if (!item)
        return ClosestClass(target, "menu") != nullptr;

    const size_t level = LevelOf(ClosestClass(item, "menu"));
    if (level == size_t(-1))
        return true;
    // Hovering back into a parent menu: the open submenu's owner stays highlighted until the delay.
    SetHot(level, item);
    if (stack_.size() > level + 1 && stack_[level + 1].owner == item) {
        pendingSub_ = nullptr;
        if (stack_.size() > level + 2)
            CloseFrom(level + 2);
        return true;
    }
    pendingSub_ = item;
    pendingSince_ = now_;
    return true;
}

bool MenuController::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    for (Rml::Element* e = target; e; e = e->GetParentNode()) {
        if (e->GetTagName() == "mi") {
            Activate(e);
            return true;
        }
        if (e->IsClassSet("menu"))
            return true;
    }
    return false;
}

void MenuController::Update(double now)
{
    now_ = now;
    if (!pendingSub_ || now - pendingSince_ < SubmenuDelay())
        return;
    Rml::Element* item = pendingSub_;
    pendingSub_ = nullptr;
    const size_t level = LevelOf(ClosestClass(item, "menu"));
    if (level == size_t(-1) || !item->IsClassSet("hot"))
        return;
    if (item->HasAttribute("sub") && !IsDisabled(item))
        OpenSubmenu(item, false);
    else
        CloseFrom(level + 1);
}

bool MenuController::OnKey(int key, int mods)
{
    const bool keyboardOnly = !IsOpen() && keyboardBar_ >= 0;
    if (!IsOpen() && !keyboardOnly)
        return false;

    switch (key) {
    case GLFW_KEY_ESCAPE:
        if (stack_.size() > 1)
            CloseFrom(stack_.size() - 1);
        else
            CloseAll();
        return true;
    case GLFW_KEY_DOWN:
        if (keyboardOnly) {
            auto bar = BarItems();
            OpenBarMenu(bar[size_t(std::min(keyboardBar_, int(bar.size()) - 1))], true);
        } else {
            MoveHot(+1);
        }
        return true;
    case GLFW_KEY_UP:
        if (!keyboardOnly)
            MoveHot(-1);
        return true;
    case GLFW_KEY_RIGHT:
        if (!keyboardOnly && stack_.back().hot && stack_.back().hot->HasAttribute("sub") && !IsDisabled(stack_.back().hot))
            OpenSubmenu(stack_.back().hot, true);
        else
            SwitchBar(+1);
        return true;
    case GLFW_KEY_LEFT:
        if (stack_.size() > 1)
            CloseFrom(stack_.size() - 1);
        else
            SwitchBar(-1);
        return true;
    case GLFW_KEY_ENTER:
    case GLFW_KEY_KP_ENTER:
    case GLFW_KEY_SPACE:
        if (keyboardOnly) {
            auto bar = BarItems();
            OpenBarMenu(bar[size_t(std::min(keyboardBar_, int(bar.size()) - 1))], true);
        } else if (stack_.back().hot) {
            Activate(stack_.back().hot);
        }
        return true;
    default:
        break;
    }

    if ((key >= GLFW_KEY_A && key <= GLFW_KEY_Z) || (key >= GLFW_KEY_0 && key <= GLFW_KEY_9)) {
        const char letter = key >= GLFW_KEY_A ? char('a' + (key - GLFW_KEY_A)) : char('0' + (key - GLFW_KEY_0));
        if (keyboardOnly)
            return OpenByMnemonic(letter) || true;
        for (Rml::Element* it : Items(stack_.back().menu))
            if (Attr(it, "mn") == std::string(1, letter) && it->IsVisible(true)) {
                SetHot(stack_.size() - 1, it);
                Activate(it);
                return true;
            }
        return true;
    }
    (void)mods;
    return true; // menus own the keyboard while open
}

void MenuController::SetHaveImage(bool haveImage)
{
    if (haveImage_ != haveImage)
        CloseAll();
    haveImage_ = haveImage;
}

void MenuController::SetChecked(const std::string& cmd, bool checked)
{
    Rml::ElementList items;
    doc_->QuerySelectorAll(items, "mi[cmd=" + cmd + "]");
    for (Rml::Element* it : items) {
        if (checked)
            it->SetAttribute("checked", "1");
        else
            it->RemoveAttribute("checked");
    }
}

void MenuController::SetWindowList(const std::vector<std::string>& titles, int active)
{
    Rml::Element* list = doc_->GetElementById("window-list");
    Rml::Element* sep = doc_->GetElementById("window-list-sep");
    if (!list)
        return;
    std::string rml;
    for (size_t i = 0; i < titles.size() && i < 9; ++i) {
        rml += "<mi cmd=\"win.activate\" index=\"" + std::to_string(i) + "\"" + (int(i) == active ? " checked=\"1\"" : "") + "><u>" +
            std::to_string(i + 1) + "</u> " + Escape(titles[i]) + "</mi>";
    }
    list->SetInnerRML(rml);
    if (Rml::Element* menu = ClosestClass(list, "menu"))
        menu->RemoveAttribute("sized");
    if (sep)
        sep->SetProperty("display", titles.empty() ? "none" : "block");
    DecorateItems();
}

} // namespace pictur::ui
