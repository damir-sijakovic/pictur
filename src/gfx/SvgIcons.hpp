// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Tabler icons (24x24 SVG path icons) loaded with pugixml and drawn as NanoVG vector paths.
//
// Names: "brush" loads icons/outline/brush.svg (stroked),
//        "filled/brush" loads icons/filled/brush.svg (filled).

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct NVGcontext;
struct NVGcolor;

namespace pictur {

class SvgIcons {
public:
    explicit SvgIcons(std::string iconDir);

    // Draws the icon centred in the box (x, y, size, size). weight scales the stroke width.
    // Returns false if the icon could not be loaded.
    bool Draw(NVGcontext* vg, std::string_view name, float x, float y, float size, const NVGcolor& color, float weight = 1.f);

private:
    struct Pt {
        float x, y;
    };
    struct SubPath {
        std::vector<Pt> pts;
        bool closed = false;
        bool hole = false;
    };
    struct Icon {
        std::vector<SubPath> paths;
        bool filled = false;
        float strokeWidth = 2.f;
    };

    const Icon* Get(std::string_view name);
    static void ParsePath(const char* d, std::vector<SubPath>& out);
    static void MarkHoles(std::vector<SubPath>& paths);

    std::string dir_;
    std::unordered_map<std::string, std::unique_ptr<Icon>> cache_;
};

} // namespace pictur
