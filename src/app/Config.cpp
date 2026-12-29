// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "app/Config.hpp"

#include "app/Platform.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace pictur {

namespace {

constexpr const char* kDefaultFile = R"(; Pictur configuration. Edit and restart Pictur.
; Lines starting with ; or # are comments. Delete this file to get the defaults back.

[ui]
tooltip_delay = 0.5        ; seconds before a tooltip appears
tooltip_duration = 6       ; seconds a tooltip stays up
submenu_delay = 0.25       ; seconds of hovering before a submenu opens
rollup_delay = 0.35        ; seconds before an unpinned palette rolls up after the mouse leaves
svg_html_edit_font_size = 16 ; font size (pixels) of the Editor box (HTML, SVG, GLSL)

[canvas]
checker_size = 8           ; transparency checkerboard square size in screen pixels
checker_light = #ffffff
checker_dark = #c0c0c0
smooth_zoom_out = true     ; filter the image when zoomed out below 1:1 (false: nearest pixel)
undo_levels = 64           ; undo steps kept per image

[files]
jpeg_quality = 90          ; 1..100
jxl_effort = 3             ; JPEG XL (.jxl files, .pictur raster layers): 1 fastest .. 9 smallest
jxl_quality = 100          ; .jxl files: 100 lossless, 90 about visually lossless, lower smaller
start_dir =                ; folder the Open dialog starts in when there is no recent folder
font_dir = /usr/share/fonts ; folders (and their subfolders) with the Text tool's fonts, separated by ":"

[performance]
vsync = true               ; wait for the display refresh (false: draw as fast as possible)
frame_rate = 60            ; redraws per second when vsync is off
show_frame_times = false   ; print frame timings to the terminal (same as PICTUR_PERF=1)

[remote]
enabled = false            ; take drawing requests on 127.0.0.1 (as --remote), for `pictur --mcp` (Claude)
)";

std::string Trim(std::string s)
{
    const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

} // namespace

Config& Conf()
{
    static Config config;
    return config;
}

void Config::Load(const std::string& where)
{
    const fs::path dir = !where.empty() ? fs::path(where) : platform::ConfigDir();
    path_ = (dir / "pictur.conf").string();

    std::error_code ec;
    if (!fs::exists(path_, ec)) {
        fs::create_directories(dir, ec);
        std::ofstream(path_) << kDefaultFile;
    }

    values_.clear();
    std::ifstream in(path_);
    std::string section;
    for (std::string line; std::getline(in, line);) {
        // Comments: whole lines starting with ; or #, and ; after whitespace (# is kept, it starts colours).
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#')
            continue;
        for (size_t i = 1; i < line.size(); ++i)
            if (line[i] == ';' && std::isspace(static_cast<unsigned char>(line[i - 1]))) {
                line.erase(i);
                break;
            }
        line = Trim(line);
        if (line.front() == '[' && line.back() == ']') {
            section = Trim(line.substr(1, line.size() - 2));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        values_[section + "." + Trim(line.substr(0, eq))] = Trim(line.substr(eq + 1));
    }
}

std::string Config::String(const std::string& key, const std::string& fallback) const
{
    auto it = values_.find(key);
    return it == values_.end() ? fallback : it->second;
}

double Config::Number(const std::string& key, double fallback) const
{
    auto it = values_.find(key);
    if (it == values_.end() || it->second.empty())
        return fallback;
    char* end = nullptr;
    const double v = std::strtod(it->second.c_str(), &end);
    return end && *end == '\0' ? v : fallback;
}

int Config::Int(const std::string& key, int fallback) const
{
    return int(Number(key, fallback));
}

bool Config::Bool(const std::string& key, bool fallback) const
{
    auto it = values_.find(key);
    if (it == values_.end())
        return fallback;
    std::string v = it->second;
    for (char& c : v)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    if (v == "true" || v == "yes" || v == "on" || v == "1")
        return true;
    if (v == "false" || v == "no" || v == "off" || v == "0")
        return false;
    return fallback;
}

unsigned Config::Color(const std::string& key, unsigned fallback) const
{
    const std::string v = String(key, "");
    if (v.size() == 7 && v[0] == '#')
        return unsigned(std::strtoul(v.c_str() + 1, nullptr, 16));
    return fallback;
}

} // namespace pictur
