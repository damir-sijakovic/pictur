// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/Scheme.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>

namespace pictur::scheme {

namespace {

// Every key and its colour in the Standard scheme (the Windows classic look Pictur was drawn in).
const std::vector<std::pair<std::string, unsigned>>& Defaults()
{
    static const std::vector<std::pair<std::string, unsigned>> d{
        {"desktop", 0x808080},
        {"face", 0xd4d0c8},
        {"text", 0x000000},
        {"highlight", 0xffffff},
        {"light", 0xd4d0c8},
        {"shadow", 0x808080},
        {"darkshadow", 0x404040},
        {"title1", 0x0a246a},
        {"title2", 0xa6caf0},
        {"ititle1", 0x808080},
        {"ititle2", 0xc0c0c0},
        {"titletext", 0xffffff},
        {"ititletext", 0xd4d0c8},
        {"window", 0xffffff},
        {"windowtext", 0x000000},
        {"selected", 0x0a246a},
        {"selectedtext", 0xffffff},
        {"textsel", 0x0000ff},
        {"textseltext", 0xffffff},
        {"menu", 0xd4d0c8},
        {"menutext", 0x000000},
        {"tooltip", 0xffffe1},
        {"tooltiptext", 0x000000},
        {"disabled", 0x808080},
        {"ruler", 0xffffff},
        {"rulermarks", 0x000000},
        {"syn_tag", 0x0000c0},
        {"syn_attribute", 0xc00000},
        {"syn_value", 0x8000a0},
        {"syn_comment", 0x008000},
        {"syn_entity", 0xa06000},
        {"syn_directive", 0x808000},
        {"syn_keyword", 0x0000c0},
        {"syn_type", 0x008080},
        {"syn_builtin", 0xa05000},
        {"syn_number", 0xc04000},
        {"syn_plain", 0x000000},
    };
    return d;
}

Scheme& CurrentRef()
{
    static Scheme s = Standard();
    return s;
}

std::string Trim(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\r"), z = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : s.substr(a, z - a + 1);
}

bool ParseHex(const std::string& v, unsigned& out)
{
    std::string h = Trim(v);
    if (!h.empty() && h[0] == '#')
        h.erase(0, 1);
    if (h.size() != 6 || !std::all_of(h.begin(), h.end(), [](unsigned char c) { return std::isxdigit(c); }))
        return false;
    out = unsigned(std::strtoul(h.c_str(), nullptr, 16));
    return true;
}

} // namespace

const std::vector<Item>& Items()
{
    static const std::vector<Item> items{
        {"Desktop (workspace)", {"desktop", nullptr}, "Behind the image windows."},
        {"3D Objects (face / text)", {"face", "text"}, "Windows, palettes, dialogs and buttons, and their text and icons."},
        {"3D Highlight", {"highlight", nullptr}, "The lit outer edge of raised buttons and frames."},
        {"3D Light", {"light", nullptr}, "The lit inner edge of raised buttons and frames."},
        {"3D Shadow", {"shadow", nullptr}, "The shaded inner edge of buttons and frames."},
        {"3D Dark Shadow", {"darkshadow", nullptr}, "The shaded outer edge of buttons and frames."},
        {"Active Title Bar (gradient)", {"title1", "title2"}, "The title bar of the active window and of palettes, left to right."},
        {"Inactive Title Bar (gradient)", {"ititle1", "ititle2"}, "The title bar of the other windows, left to right."},
        {"Title Text (active / inactive)", {"titletext", "ititletext"}, "The text of active and inactive title bars."},
        {"Window (fields, lists / text)", {"window", "windowtext"}, "Text boxes, lists and drop-down lists, and their text."},
        {"Selected Items (background / text)", {"selected", "selectedtext"}, "Chosen menu items, list rows and layers."},
        {"Text Selection (background / text)", {"textsel", "textseltext"}, "Selected text in the Editor and text areas."},
        {"Menu (background / text)", {"menu", "menutext"}, "Menus and their items."},
        {"Tooltip (background / text)", {"tooltip", "tooltiptext"}, "The tips shown over buttons."},
        {"Disabled Text", {"disabled", nullptr}, "Commands and controls that cannot be used now."},
        {"Rulers (background / marks)", {"ruler", "rulermarks"}, "The rulers of image windows, and their ticks and numbers."},
        {"Editor: Plain Text", {"syn_plain", nullptr}, "Editor text that is not coloured otherwise."},
        {"Editor: Tags", {"syn_tag", nullptr}, "HTML and SVG tags; CSS selectors."},
        {"Editor: Attributes", {"syn_attribute", nullptr}, "HTML and SVG attributes; CSS properties."},
        {"Editor: Values and Strings", {"syn_value", nullptr}, "Attribute values and quoted strings."},
        {"Editor: Comments", {"syn_comment", nullptr}, "Comments in HTML, SVG, CSS, script and GLSL."},
        {"Editor: Entities", {"syn_entity", nullptr}, "Character references such as &amp;amp;."},
        {"Editor: Directives", {"syn_directive", nullptr}, "<!DOCTYPE>, <?xml?>, #version and #define."},
        {"Editor: Keywords", {"syn_keyword", nullptr}, "if, for, return, uniform..."},
        {"Editor: Types", {"syn_type", nullptr}, "float, vec3, sampler2D..."},
        {"Editor: Built-ins", {"syn_builtin", nullptr}, "mix, sin, texture, iTime, fragColor..."},
        {"Editor: Numbers", {"syn_number", nullptr}, "Numbers, and CSS lengths and colours."},
    };
    return items;
}

unsigned Scheme::Get(const std::string& key) const
{
    for (const auto& [k, v] : colors)
        if (k == key)
            return v;
    for (const auto& [k, v] : Defaults())
        if (k == key)
            return v;
    return 0;
}

void Scheme::Set(const std::string& key, unsigned rgb)
{
    // Only the keys there are (an older file's others are left out).
    if (std::none_of(Defaults().begin(), Defaults().end(), [&](const auto& d) { return d.first == key; }))
        return;
    for (auto& [k, v] : colors)
        if (k == key) {
            v = rgb & 0xFFFFFF;
            return;
        }
    colors.emplace_back(key, rgb & 0xFFFFFF);
}

Scheme Standard()
{
    return Scheme{"Standard", Defaults()};
}

bool Load(const std::string& path, Scheme& out)
{
    std::ifstream in(path);
    if (!in)
        return false;
    out = Standard();
    out.name.clear();
    for (std::string line; std::getline(in, line);) {
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#')
            continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
        unsigned rgb;
        if (key == "name")
            out.name = value;
        else if (ParseHex(value, rgb))
            out.Set(key, rgb);
    }
    return true;
}

bool Save(const std::string& path, const Scheme& s)
{
    std::ofstream out(path);
    if (!out)
        return false;
    out << "; Pictur colour scheme (File > Preferences > Color Scheme)\n";
    out << "name = " << s.name << "\n";
    for (const auto& [k, v] : s.colors)
        out << k << " = " << std::format("#{:06x}", v) << "\n";
    return bool(out);
}

std::string Serialize(const Scheme& s)
{
    std::string out;
    for (const auto& [k, v] : s.colors)
        out += std::format("{}={:06x};", k, v);
    return out;
}

Scheme Deserialize(const std::string& name, const std::string& text)
{
    Scheme s = Standard();
    s.name = name;
    std::istringstream in(text);
    for (std::string pair; std::getline(in, pair, ';');) {
        const size_t eq = pair.find('=');
        unsigned rgb;
        if (eq != std::string::npos && ParseHex(pair.substr(eq + 1), rgb))
            s.Set(pair.substr(0, eq), rgb);
    }
    return s;
}

const Scheme& Current()
{
    return CurrentRef();
}

void SetCurrent(const Scheme& s)
{
    CurrentRef() = s;
}

unsigned Color(const char* key)
{
    return CurrentRef().Get(key);
}

std::string Fill(const std::string& rcss)
{
    std::string out;
    out.reserve(rcss.size());
    for (size_t i = 0; i < rcss.size(); ++i) {
        if (rcss[i] != '$') {
            out += rcss[i];
            continue;
        }
        size_t e = i + 1;
        while (e < rcss.size() && (std::isalnum(static_cast<unsigned char>(rcss[e])) || rcss[e] == '_'))
            ++e;
        out += std::format("#{:06x}", Color(rcss.substr(i + 1, e - i - 1).c_str()));
        i = e - 1;
    }
    return out;
}

} // namespace pictur::scheme
