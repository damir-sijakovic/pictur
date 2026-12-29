// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/ColorSchemeDialog.hpp"

#include "gfx/NvgRenderer.hpp"
#include "gfx/SvgIcons.hpp"
#include "gfx/Syntax.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <nanovgx.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>

namespace fs = std::filesystem;

namespace pictur::ui {

namespace {

NVGcolor C(unsigned rgb)
{
    return nvgRGB(uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb));
}

int ItemOf(const char* key)
{
    const auto& items = scheme::Items();
    for (size_t i = 0; i < items.size(); ++i)
        for (const char* k : items[i].keys)
            if (k && std::string_view(k) == key)
                return int(i);
    return 0;
}

std::string FileNameFor(const std::string& name)
{
    std::string out;
    for (char c : name)
        out += std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : '-';
    return out + ".conf";
}

} // namespace

void ColorSchemeDialog::RegisterPainters(NvgRenderer& renderer)
{
    NvgRenderer* r = &renderer;
    renderer.SetPainter("scheme-preview", [this, r](NVGcontext* vg, Rml::Element*, const Rect& box) {
        const scheme::Scheme& s = edit_;
        auto col = [&](const char* key) { return C(s.Get(key)); };
        hits_.clear();
        const float ox = std::round(box.x), oy = std::round(box.y);
        auto rect = [&](float x, float y, float w, float h, NVGcolor c) {
            nvgBeginPath(vg);
            nvgRect(vg, ox + x, oy + y, w, h);
            nvgFillColor(vg, c);
            nvgFill(vg);
        };
        auto hit = [&](float x, float y, float w, float h, const char* key) { hits_.push_back({x, y, w, h, ItemOf(key)}); };
        // A classic two-pixel edge: raised (light top-left) or sunken.
        auto bevel = [&](float x, float y, float w, float h, bool raised) {
            const NVGcolor hl = col("highlight"), li = col("light"), sh = col("shadow"), dk = col("darkshadow");
            auto frame = [&](float fx, float fy, float fw, float fh, NVGcolor tl, NVGcolor br) {
                rect(fx, fy, fw, 1, tl);
                rect(fx, fy, 1, fh, tl);
                rect(fx, fy + fh - 1, fw, 1, br);
                rect(fx + fw - 1, fy, 1, fh, br);
            };
            if (raised) {
                frame(x, y, w, h, hl, dk);
                frame(x + 1, y + 1, w - 2, h - 2, li, sh);
            } else {
                frame(x, y, w, h, sh, hl);
                frame(x + 1, y + 1, w - 2, h - 2, dk, li);
            }
        };
        auto text = [&](float x, float y, const std::string& t, NVGcolor c, bool bold = false) {
            nvgFontFace(vg, bold ? "roboto-700" : "roboto-400");
            nvgFontSize(vg, 12);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, c);
            return nvgText(vg, ox + x, oy + y, t.c_str(), nullptr) - ox;
        };
        auto gradient = [&](float x, float y, float w, float h, NVGcolor a, NVGcolor b) {
            nvgBeginPath(vg);
            nvgRect(vg, ox + x, oy + y, w, h);
            nvgFillPaint(vg, nvgLinearGradient(vg, ox + x, 0, ox + x + w, 0, a, b));
            nvgFill(vg);
        };
        auto window = [&](float x, float y, float w, float h, bool active, const char* title) {
            rect(x, y, w, h, col("face"));
            bevel(x, y, w, h, true);
            hit(x, y, w, h, "face");
            gradient(x + 4, y + 4, w - 8, 18, col(active ? "title1" : "ititle1"), col(active ? "title2" : "ititle2"));
            hit(x + 4, y + 4, w - 8, 18, active ? "title1" : "ititle1");
            const float tx = text(x + 8, y + 13, title, col(active ? "titletext" : "ititletext"), true);
            hit(x + 8, y + 6, tx - x - 8, 14, "titletext");
            // Its close button.
            rect(x + w - 22, y + 6, 16, 14, col("face"));
            bevel(x + w - 22, y + 6, 16, 14, true);
            r->Icons().Draw(vg, "x", ox + x + w - 19, oy + y + 8, 10, col("text"), 2);
        };
        rect(0, 0, box.w, box.h, col("desktop"));
        hit(0, 0, box.w, box.h, "desktop");

        window(8, 8, 300, 84, false, "Inactive Window");
        window(30, 34, 320, std::min(box.h - 40, 116.f), true, "Active Window");
        // Menu bar: an open menu in the selected colours.
        float mx = 38;
        for (const char* m : {"File", "Edit", "View"}) {
            const bool open = std::string_view(m) == "Edit";
            const float w = 34;
            if (open) {
                rect(mx, 60, w, 18, col("selected"));
                hit(mx, 60, w, 18, "selected");
            }
            text(mx + 6, 69, m, col(open ? "selectedtext" : "text"));
            mx += w;
        }
        // A text field: Editor colours on the first line, window text and a text selection on the second.
        const float fx = 38, fy = 82, fw = 200, fh = std::min(box.h - 82 - 12, 44.f);
        rect(fx, fy, fw, fh, col("window"));
        bevel(fx, fy, fw, fh, false);
        hit(fx, fy, fw, fh, "window");
        float x = fx + 5;
        const std::pair<const char*, const char*> code[] = {{"<", "syn_tag"}, {"rect", "syn_tag"}, {" x", "syn_attribute"}, {"=", "syn_plain"},
            {"\"10\"", "syn_value"}, {"/>", "syn_tag"}, {" <!-- note -->", "syn_comment"}};
        for (auto [t, key] : code) {
            const float nx = text(x, fy + 12, t, col(key));
            hit(x, fy + 4, nx - x, 16, key);
            x = nx;
        }
        x = text(fx + 5, fy + 30, "Window text ", col("windowtext"));
        hit(fx + 5, fy + 22, x - fx - 5, 16, "windowtext");
        nvgFontFace(vg, "roboto-400");
        nvgFontSize(vg, 12);
        float bounds[4];
        const float sw = nvgTextBounds(vg, 0, 0, "selected", nullptr, bounds);
        rect(x, fy + 23, sw, 15, col("textsel"));
        text(x, fy + 30, "selected", col("textseltext"));
        hit(x, fy + 23, sw, 15, "textsel");
        // A button, an icon and disabled text.
        rect(250, 84, 75, 23, col("face"));
        bevel(250, 84, 75, 23, true);
        text(279, 96, "OK", col("text"));
        hit(250, 84, 75, 23, "face");
        r->Icons().Draw(vg, "folder-open", ox + 252, oy + 112, 16, col("text"), 1);
        hit(252, 112, 16, 16, "text");
        text(275, 121, "Disabled", col("highlight"));
        text(274, 120, "Disabled", col("disabled"));
        hit(274, 112, 50, 16, "disabled");

        // A menu, with a chosen item and a disabled one.
        const float px = 362, py = 18, pw = 120, ph = 74;
        rect(px, py, pw, ph, col("menu"));
        bevel(px, py, pw, ph, true);
        hit(px, py, pw, ph, "menu");
        text(px + 10, py + 13, "Normal", col("menutext"));
        hit(px + 3, py + 4, pw - 6, 18, "menutext");
        rect(px + 3, py + 23, pw - 6, 19, col("selected"));
        text(px + 10, py + 32, "Selected", col("selectedtext"));
        hit(px + 3, py + 23, pw - 6, 19, "selected");
        text(px + 11, py + 52, "Disabled", col("highlight"));
        text(px + 10, py + 51, "Disabled", col("disabled"));
        hit(px + 3, py + 43, pw - 6, 18, "disabled");
        // A tooltip.
        const float qx = 372, qy = 104;
        rect(qx, qy, 64, 18, col("tooltiptext"));
        rect(qx + 1, qy + 1, 62, 16, col("tooltip"));
        text(qx + 6, qy + 9, "Tooltip", col("tooltiptext"));
        hit(qx, qy, 64, 18, "tooltip");
        // A ruler.
        const float rx = 362, ry = 132, rw = 120, rh = 16;
        rect(rx, ry, rw, rh, col("ruler"));
        hit(rx, ry, rw, rh, "ruler");
        for (int v = 0; v <= 110; v += 5) {
            const float t = v % 50 == 0 ? rh : v % 10 == 0 ? 7.f : 3.f;
            rect(rx + 2 + float(v), ry + rh - t, 1, t, col("rulermarks"));
        }
        rect(rx, ry + rh - 1, rw, 1, col("rulermarks"));
        nvgFontFace(vg, "roboto-400");
        nvgFontSize(vg, 10);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
        nvgFillColor(vg, col("rulermarks"));
        for (int v : {0, 50, 100})
            nvgText(vg, ox + rx + 4 + float(v), oy + ry + 8, std::to_string(v).c_str(), nullptr);
    });
}

void ColorSchemeDialog::ScanSchemes()
{
    schemes_.clear();
    auto scan = [&](const std::string& dir, bool user) {
        std::vector<Entry> found;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (e.path().extension() != ".conf")
                continue;
            scheme::Scheme s;
            if (scheme::Load(e.path().string(), s))
                found.push_back({s.name.empty() ? e.path().stem().string() : s.name, e.path().string(), user});
        }
        // Standard first, then by name.
        std::sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
            if ((a.name == "Standard") != (b.name == "Standard"))
                return a.name == "Standard";
            return a.name < b.name;
        });
        schemes_.insert(schemes_.end(), found.begin(), found.end());
    };
    scan(builtinDir_, false);
    scan(userDir_, true);
}

void ColorSchemeDialog::ShowSchemeList()
{
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("ap-scheme"));
    if (!list)
        return;
    fillingList_ = true;
    list->RemoveAll();
    if (modified_)
        list->Add(Escape(edit_.name + " (modified)"), "");
    for (size_t i = 0; i < schemes_.size(); ++i)
        list->Add(Escape(schemes_[i].name), std::to_string(i));
    std::string value;
    if (!modified_)
        for (size_t i = 0; i < schemes_.size(); ++i)
            if (schemes_[i].name == edit_.name)
                value = std::to_string(i);
    list->SetValue(value);
    fillingList_ = false;
    UpdateDeleteButton();
}

void ColorSchemeDialog::BuildRows()
{
    Rml::Element* list = doc_->GetElementById("ap-list");
    if (!list)
        return;
    std::string rml;
    const auto& items = scheme::Items();
    for (size_t i = 0; i < items.size(); ++i) {
        rml += std::format(R"(<div class="ap-row{}" item="{}" status="{}"><div class="ap-name">{}</div>)", int(i) == item_ ? " sel" : "", i,
            Escape(items[i].status), Escape(items[i].label));
        for (const char* key : items[i].keys) {
            if (key)
                rml += std::format(R"(<div class="ap-slot" key="{}" style="background-color: {};" tip="Click to choose the color"/>)", key,
                    Hex(edit_.Get(key)));
            else
                rml += R"(<div class="ap-gap"/>)";
        }
        rml += "</div>";
    }
    list->SetInnerRML(rml);
}

void ColorSchemeDialog::SelectItem(int item)
{
    item_ = std::clamp(item, 0, int(scheme::Items().size()) - 1);
    Rml::ElementList rows;
    doc_->QuerySelectorAll(rows, "#ap-list .ap-row");
    for (Rml::Element* row : rows) {
        const bool sel = row->GetAttribute<int>("item", -1) == item_;
        row->SetClass("sel", sel);
        if (sel)
            row->ScrollIntoView(false);
    }
}

void ColorSchemeDialog::UpdateDeleteButton()
{
    if (Rml::Element* b = doc_->GetElementById("ap-delete")) {
        if (CanDelete())
            b->RemoveAttribute("disabled");
        else
            b->SetAttribute("disabled", "");
    }
}

void ColorSchemeDialog::Prepare()
{
    ScanSchemes();
    edit_ = scheme::Current();
    modified_ = false;
    // A scheme saved in the settings that no longer matches its file shows as modified.
    for (const Entry& e : schemes_)
        if (e.name == edit_.name) {
            scheme::Scheme file;
            modified_ = scheme::Load(e.path, file) && scheme::Serialize(file) != scheme::Serialize(edit_);
        }
    item_ = 0;
    ShowSchemeList();
    BuildRows();
}

std::string ColorSchemeDialog::OnClick(Rml::Element* target, Rml::Vector2f mouse)
{
    if (!target)
        return {};
    if (target->IsClassSet("ap-slot")) {
        if (Rml::Element* row = ClosestClass(target, "ap-row"))
            SelectItem(row->GetAttribute<int>("item", 0));
        return target->GetAttribute<Rml::String>("key", "");
    }
    if (Rml::Element* row = ClosestClass(target, "ap-row")) {
        SelectItem(row->GetAttribute<int>("item", 0));
        return {};
    }
    if (target->GetId() == "ap-preview") {
        // The last drawn (topmost) part under the mouse.
        const Rml::Vector2f p = target->GetAbsoluteOffset(Rml::BoxArea::Content);
        const float x = mouse.x - std::round(p.x), y = mouse.y - std::round(p.y);
        for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
            if (x >= it->x && y >= it->y && x < it->x + it->w && y < it->y + it->h) {
                SelectItem(it->item);
                break;
            }
    }
    return {};
}

bool ColorSchemeDialog::OnChange(Rml::Element* target)
{
    if (target->GetId() != "ap-scheme")
        return false;
    if (fillingList_)
        return true;
    auto* list = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(target);
    if (!list || list->GetValue().empty())
        return true;
    const size_t i = size_t(std::atoi(list->GetValue().c_str()));
    if (i < schemes_.size() && scheme::Load(schemes_[i].path, edit_)) {
        if (edit_.name.empty())
            edit_.name = schemes_[i].name;
        modified_ = false;
        ShowSchemeList();
        BuildRows();
        SelectItem(item_);
    }
    return true;
}

void ColorSchemeDialog::SetColor(const std::string& key, unsigned rgb)
{
    if (edit_.Get(key) == (rgb & 0xFFFFFF))
        return;
    edit_.Set(key, rgb);
    if (!modified_) {
        modified_ = true;
        ShowSchemeList();
    }
    Rml::ElementList slots;
    doc_->QuerySelectorAll(slots, "#ap-list .ap-slot");
    for (Rml::Element* slot : slots)
        if (slot->GetAttribute<Rml::String>("key", "") == key)
            slot->SetProperty("background-color", Hex(rgb));
}

bool ColorSchemeDialog::SaveAs(const std::string& name, std::string& error)
{
    if (name.empty()) {
        error = "Please enter a name for the scheme.";
        return false;
    }
    for (const Entry& e : schemes_)
        if (!e.user && e.name == name) {
            error = std::format("\"{}\" is a built-in scheme. Please choose another name.", name);
            return false;
        }
    std::error_code ec;
    fs::create_directories(userDir_, ec);
    scheme::Scheme s = edit_;
    s.name = name;
    if (!scheme::Save((fs::path(userDir_) / FileNameFor(name)).string(), s)) {
        error = std::format("Unable to save the scheme in {}.", userDir_);
        return false;
    }
    edit_ = s;
    modified_ = false;
    ScanSchemes();
    ShowSchemeList();
    return true;
}

bool ColorSchemeDialog::CanDelete() const
{
    if (modified_)
        return false;
    for (const Entry& e : schemes_)
        if (e.name == edit_.name)
            return e.user;
    return false;
}

void ColorSchemeDialog::DeleteCurrent()
{
    for (const Entry& e : schemes_)
        if (e.user && e.name == edit_.name) {
            std::error_code ec;
            fs::remove(e.path, ec);
        }
    ScanSchemes();
    // What is left on screen stays, as a scheme of its own until it is saved again.
    modified_ = true;
    ShowSchemeList();
}

} // namespace pictur::ui
