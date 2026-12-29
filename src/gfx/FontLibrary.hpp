// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The fonts for text (the Text tool, SVG <text>): TrueType and OpenType files in the folders pictur.conf names
// ([files] font_dir, ":"-separated, with their subfolders) and Pictur's own resources/fonts. Only each file's
// name and OS/2 tables are read when scanning; NanoVG loads a font when text first uses it.

#include <map>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

struct NVGcontext;

namespace pictur {

struct FontFace {
    std::string file;
    int index = 0;      // in a .ttc collection
    std::string family; // "DejaVu Sans"
    std::string style;  // "Bold Oblique"
    int weight = 400;   // 100..900
    bool italic = false;
};

class FontLibrary {
public:
    // Folders scanned on first use (besides pictur.conf's font_dir).
    void AddFolder(const std::string& dir) { extra_.push_back(dir); }
    // Scans in the background now, so the first text does not wait for it.
    void ScanSoon();
    ~FontLibrary();
    // The family names, sorted (scans the folders the first time).
    const std::vector<std::string>& Families();
    bool HasFamily(const std::string& family);
    // The face closest to the family, weight and slant; another family's when there is no such family. Null when
    // there are no fonts at all.
    const FontFace* Find(const std::string& family, bool bold, bool italic);
    // The NanoVG font for a face (loaded the first time), -1 when it cannot be loaded.
    int NvgFont(NVGcontext* vg, const FontFace& face);
    // How wide a run of UTF-8 text is at this size (em-scaled, as NanoVG draws it), with kerning and letter spacing;
    // -1 when the face cannot be read. Needs no NanoVG context (for objects' boxes).
    float TextWidth(const FontFace& face, const std::string& text, float size, float letterSpacing = 0);
    // The run's glyph outlines (for stroked text: NanoVG draws glyphs only filled), from its start on the baseline,
    // y down, in pixels at this size. op: 0 move to (p0, p1), 1 line to, 2 quadratic (control p0 p1, to p2 p3),
    // 3 cubic (controls p0..p3, to p4 p5). False when the face cannot be read.
    struct OutlineCmd {
        int op;
        float p[6];
    };
    bool TextOutline(const FontFace& face, const std::string& text, float size, float letterSpacing, std::vector<OutlineCmd>& out);

private:
    void Scan(); // with mutex_ held
    std::mutex mutex_;
    std::thread scanner_;
    bool scanned_ = false;
    std::vector<std::string> extra_;
    std::vector<FontFace> faces_;
    std::vector<std::string> families_;
    std::map<std::string, std::vector<size_t>> byFamily_; // lower-case family -> faces
    std::map<std::pair<NVGcontext*, std::string>, int> loaded_;
};

FontLibrary& Fonts();

} // namespace pictur
