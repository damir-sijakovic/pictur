// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Win32-style menu bar and popup menus built from resources/ui/menus.rml.
//
// Behaviour follows the classic Windows menu loop: click a menu bar item to open it, slide
// across the bar to switch menus, hover items to open submenus, click or Enter to run, Esc or
// a click elsewhere to close; Alt+letter and the arrow keys work as in Windows.

#include <functional>
#include <string>
#include <vector>

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur::ui {

class MenuController {
public:
    using CommandFn = std::function<void(const std::string& cmd, Rml::Element* item)>;
    using StatusFn = std::function<void(const std::string& text)>;

    MenuController(Rml::ElementDocument* doc, CommandFn onCommand, StatusFn onStatus);

    bool Load(const std::string& menusFile);
    // Call after inserting <mi> items at runtime: decorates them and re-measures the menus.
    void Refresh();

    bool IsOpen() const { return !stack_.empty(); }
    // Opens a menu as a free-standing popup (context menus, drop-down buttons) at window position x, y.
    void OpenPopup(const std::string& menuId, float x, float y);
    void CloseAll();

    // Event hooks called by App; each returns true when it handled the event.
    bool OnMouseDown(Rml::Event& event);
    bool OnMouseOver(Rml::Event& event);
    bool OnClick(Rml::Event& event);
    bool OnKey(int glfwKey, int mods);
    void Update(double now);

    // Alt pressed and released alone: highlight the first menu bar item (keyboard mode).
    void EnterKeyboardMode();
    bool InKeyboardMode() const { return keyboardBar_ >= 0; }
    bool OpenByMnemonic(char letter);

    // Enables or disables items and menu bar entries marked needs-image.
    void SetHaveImage(bool haveImage);
    void SetChecked(const std::string& cmd, bool checked);
    void SetWindowList(const std::vector<std::string>& titles, int active);

private:
    struct Level {
        Rml::Element* menu;
        Rml::Element* hot = nullptr;
        Rml::Element* owner = nullptr; // menu bar item or submenu item that opened it
    };

    void DecorateItems();
    void SizeMenu(Rml::Element* menu);
    void OpenBarMenu(Rml::Element* barItem, bool selectFirst);
    void OpenSubmenu(Rml::Element* item, bool selectFirst);
    void CloseFrom(size_t level);
    void SetHot(size_t level, Rml::Element* item);
    void Activate(Rml::Element* item);
    void MoveHot(int direction);
    void SwitchBar(int direction);
    std::vector<Rml::Element*> BarItems() const;
    std::vector<Rml::Element*> Items(Rml::Element* menu) const;
    size_t LevelOf(Rml::Element* menu) const;

    Rml::ElementDocument* doc_;
    Rml::Element* bar_ = nullptr;
    CommandFn onCommand_;
    StatusFn onStatus_;
    std::vector<Level> stack_;
    Rml::Element* openBarItem_ = nullptr;
    int keyboardBar_ = -1;

    // Delayed submenu opening on hover, as in Windows.
    Rml::Element* pendingSub_ = nullptr;
    double pendingSince_ = 0;
    double now_ = 0;
    bool haveImage_ = false;
};

} // namespace pictur::ui
