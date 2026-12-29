// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/FontLibrary.hpp"

#include "app/Config.hpp"
#include "app/Platform.hpp"

#include <nanovgx.h>
// A private copy of stb_truetype (public domain; NanoVG's fontstash keeps its own static one): glyph widths for
// measuring text without a NanoVG context.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>
#include <map>
#include <mutex>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace pictur {

namespace {

std::string Lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Big-endian reads from a file.
struct Reader {
    std::ifstream in;
    bool Seek(uint32_t at)
    {
        in.clear();
        in.seekg(at);
        return bool(in);
    }
    bool Bytes(void* out, size_t n)
    {
        in.read(static_cast<char*>(out), std::streamsize(n));
        return size_t(in.gcount()) == n;
    }
    uint32_t U32()
    {
        unsigned char b[4] = {};
        Bytes(b, 4);
        return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
    }
    uint16_t U16()
    {
        unsigned char b[2] = {};
        Bytes(b, 2);
        return uint16_t(b[0] << 8 | b[1]);
    }
};

std::string FromUtf16Be(const std::string& raw)
{
    std::string out;
    for (size_t i = 0; i + 1 < raw.size(); i += 2) {
        uint32_t c = uint32_t(uint8_t(raw[i])) << 8 | uint8_t(raw[i + 1]);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < raw.size()) {
            const uint32_t lo = uint32_t(uint8_t(raw[i + 2])) << 8 | uint8_t(raw[i + 3]);
            c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
            i += 2;
        }
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | c >> 6);
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | c >> 12);
            out += char(0x80 | (c >> 6 & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | c >> 18);
            out += char(0x80 | (c >> 12 & 0x3F));
            out += char(0x80 | (c >> 6 & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

// One font of a file: family and style from its name table (typographic names first), weight and slant from OS/2.
bool ReadFace(Reader& r, uint32_t base, FontFace& face)
{
    if (!r.Seek(base))
        return false;
    const uint32_t version = r.U32();
    if (version != 0x00010000 && version != 0x4F54544F /* OTTO */ && version != 0x74727565 /* true */)
        return false;
    const uint16_t tables = r.U16();
    r.U16(), r.U16(), r.U16();
    uint32_t nameAt = 0, os2At = 0, os2Length = 0;
    for (uint16_t i = 0; i < tables; ++i) {
        char tag[4];
        r.Bytes(tag, 4);
        r.U32();
        const uint32_t offset = r.U32(), length = r.U32();
        if (std::string(tag, 4) == "name")
            nameAt = offset;
        else if (std::string(tag, 4) == "OS/2") {
            os2At = offset;
            os2Length = length;
        }
    }
    if (!nameAt || !r.Seek(nameAt))
        return false;
    r.U16();
    const uint16_t count = r.U16(), strings = r.U16();
    struct Record {
        uint16_t platform, encoding, language, id, length, offset;
    };
    std::vector<Record> records(count);
    for (Record& rec : records)
        rec = {r.U16(), r.U16(), r.U16(), r.U16(), r.U16(), r.U16()};
    // Best name for an id: Windows English, other Windows, then Macintosh Roman.
    auto name = [&](uint16_t id) -> std::string {
        const Record* best = nullptr;
        int bestScore = -1;
        for (const Record& rec : records) {
            if (rec.id != id)
                continue;
            const int score = rec.platform == 3 && rec.language == 0x409 ? 3 : rec.platform == 3 ? 2 : rec.platform == 1 && rec.language == 0 ? 1 : 0;
            if (score > bestScore) {
                best = &rec;
                bestScore = score;
            }
        }
        if (!best || bestScore == 0 || !r.Seek(nameAt + strings + best->offset))
            return {};
        std::string raw(best->length, '\0');
        r.Bytes(raw.data(), raw.size());
        return best->platform == 3 ? FromUtf16Be(raw) : raw;
    };
    face.family = name(16);
    if (face.family.empty())
        face.family = name(1);
    face.style = name(17);
    if (face.style.empty())
        face.style = name(2);
    if (face.family.empty())
        return false;
    if (os2At && os2Length >= 64 && r.Seek(os2At + 4)) {
        face.weight = std::clamp(int(r.U16()), 1, 1000);
        if (r.Seek(os2At + 62)) {
            const uint16_t selection = r.U16();
            face.italic = selection & 1 || selection & (1 << 9);
        }
    }
    const std::string style = Lower(face.style);
    if (style.find("italic") != std::string::npos || style.find("oblique") != std::string::npos)
        face.italic = true;
    if (!os2At && style.find("bold") != std::string::npos)
        face.weight = 700;
    return true;
}

} // namespace

void FontLibrary::Scan()
{
    if (scanned_)
        return;
    scanned_ = true;
    std::vector<std::string> dirs;
    std::string list = Conf().String("files.font_dir", platform::DefaultFontDirs());
    std::istringstream in(list);
    for (std::string dir; std::getline(in, dir, platform::ListSeparator());) {
        // Quotes around the path are allowed.
        dir.erase(0, dir.find_first_not_of(" \t\"'"));
        dir.erase(dir.find_last_not_of(" \t\"'") + 1);
        if (dir.starts_with("~/"))
            dir = (platform::HomeDir() / dir.substr(2)).string();
        if (!dir.empty())
            dirs.push_back(dir);
    }
    dirs.insert(dirs.end(), extra_.begin(), extra_.end());
    std::set<std::string> seen;
    for (const std::string& dir : dirs) {
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec))
                continue;
            const std::string ext = Lower(it->path().extension().string());
            if (ext != ".ttf" && ext != ".otf" && ext != ".ttc")
                continue;
            const std::string file = it->path().string();
            if (!seen.insert(std::filesystem::weakly_canonical(it->path(), ec).string()).second)
                continue;
            Reader r;
            r.in.open(file, std::ios::binary);
            if (!r.in)
                continue;
            // A collection holds several fonts.
            char tag[4] = {};
            r.Bytes(tag, 4);
            std::vector<uint32_t> offsets{0};
            if (std::string(tag, 4) == "ttcf") {
                r.U32();
                const uint32_t n = std::min<uint32_t>(r.U32(), 64);
                offsets.clear();
                for (uint32_t i = 0; i < n; ++i)
                    offsets.push_back(r.U32());
            }
            for (size_t i = 0; i < offsets.size(); ++i) {
                FontFace face;
                face.file = file;
                face.index = int(i);
                if (ReadFace(r, offsets[i], face))
                    faces_.push_back(face);
            }
        }
    }
    // Hidden families (".Keyboard") are the system's own.
    std::erase_if(faces_, [](const FontFace& f) { return f.family.starts_with('.'); });
    for (size_t i = 0; i < faces_.size(); ++i)
        byFamily_[Lower(faces_[i].family)].push_back(i);
    for (const auto& [key, list] : byFamily_)
        families_.push_back(faces_[list.front()].family);
    std::sort(families_.begin(), families_.end(), [](const std::string& a, const std::string& b) { return Lower(a) < Lower(b); });
}

void FontLibrary::ScanSoon()
{
    if (scanner_.joinable())
        return;
    scanner_ = std::thread([this] {
        std::lock_guard lock(mutex_);
        Scan();
    });
}

FontLibrary::~FontLibrary()
{
    if (scanner_.joinable())
        scanner_.join();
}

const std::vector<std::string>& FontLibrary::Families()
{
    std::lock_guard lock(mutex_);
    Scan();
    return families_;
}

bool FontLibrary::HasFamily(const std::string& family)
{
    std::lock_guard lock(mutex_);
    Scan();
    return byFamily_.contains(Lower(family));
}

namespace {

// The font files read once each (kept for the program's life, like NanoVG's fonts).
struct LoadedFont {
    std::string data;
    stbtt_fontinfo info{};
    bool ok = false;
};

std::mutex g_measureLock;

LoadedFont& LoadFont(const FontFace& face)
{
    static std::map<std::string, LoadedFont> loaded;
    LoadedFont& f = loaded[face.file + "#" + std::to_string(face.index)];
    if (f.data.empty()) {
        std::ifstream in(face.file, std::ios::binary);
        f.data.assign(std::istreambuf_iterator<char>(in), {});
        const auto* bytes = reinterpret_cast<const unsigned char*>(f.data.data());
        const int offset = f.data.empty() ? -1 : stbtt_GetFontOffsetForIndex(bytes, face.index);
        f.ok = offset >= 0 && stbtt_InitFont(&f.info, bytes, offset);
        if (f.data.empty())
            f.data = " "; // tried
    }
    return f;
}

// The next UTF-8 character of text at i (i moves past it).
int NextCodepoint(const std::string& text, size_t& i)
{
    const unsigned char c = static_cast<unsigned char>(text[i]);
    int cp = c, n = 1;
    if (c >= 0xF0 && i + 3 < text.size())
        cp = (c & 7) << 18 | (text[i + 1] & 63) << 12 | (text[i + 2] & 63) << 6 | (text[i + 3] & 63), n = 4;
    else if (c >= 0xE0 && i + 2 < text.size())
        cp = (c & 15) << 12 | (text[i + 1] & 63) << 6 | (text[i + 2] & 63), n = 3;
    else if (c >= 0xC0 && i + 1 < text.size())
        cp = (c & 31) << 6 | (text[i + 1] & 63), n = 2;
    i += size_t(n);
    return cp;
}

} // namespace

float FontLibrary::TextWidth(const FontFace& face, const std::string& text, float size, float letterSpacing)
{
    std::lock_guard<std::mutex> guard(g_measureLock);
    LoadedFont& f = LoadFont(face);
    if (!f.ok)
        return -1;
    const float scale = stbtt_ScaleForMappingEmToPixels(&f.info, size);
    float width = 0;
    int previous = 0;
    for (size_t i = 0; i < text.size();) {
        const int glyph = stbtt_FindGlyphIndex(&f.info, NextCodepoint(text, i));
        int advance = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(&f.info, glyph, &advance, &bearing);
        if (previous)
            width += float(stbtt_GetGlyphKernAdvance(&f.info, previous, glyph)) * scale;
        width += float(advance) * scale + letterSpacing;
        previous = glyph;
    }
    return width;
}

bool FontLibrary::TextOutline(const FontFace& face, const std::string& text, float size, float letterSpacing, std::vector<OutlineCmd>& out)
{
    std::lock_guard<std::mutex> guard(g_measureLock);
    LoadedFont& f = LoadFont(face);
    if (!f.ok)
        return false;
    const float scale = stbtt_ScaleForMappingEmToPixels(&f.info, size);
    float pen = 0;
    int previous = 0;
    for (size_t i = 0; i < text.size();) {
        const int glyph = stbtt_FindGlyphIndex(&f.info, NextCodepoint(text, i));
        if (previous)
            pen += float(stbtt_GetGlyphKernAdvance(&f.info, previous, glyph)) * scale;
        stbtt_vertex* v = nullptr;
        const int n = stbtt_GetGlyphShape(&f.info, glyph, &v);
        auto X = [&](float fx) { return pen + fx * scale; };
        auto Y = [&](float fy) { return -fy * scale; };
        for (int k = 0; k < n; ++k) {
            const stbtt_vertex& e = v[k];
            switch (e.type) {
            case STBTT_vmove: out.push_back({0, {X(e.x), Y(e.y)}}); break;
            case STBTT_vline: out.push_back({1, {X(e.x), Y(e.y)}}); break;
            case STBTT_vcurve: out.push_back({2, {X(e.cx), Y(e.cy), X(e.x), Y(e.y)}}); break;
            case STBTT_vcubic: out.push_back({3, {X(e.cx), Y(e.cy), X(e.cx1), Y(e.cy1), X(e.x), Y(e.y)}}); break;
            }
        }
        stbtt_FreeShape(&f.info, v);
        int advance = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(&f.info, glyph, &advance, &bearing);
        pen += float(advance) * scale + letterSpacing;
        previous = glyph;
    }
    return true;
}

const FontFace* FontLibrary::Find(const std::string& familyList, bool bold, bool italic)
{
    std::lock_guard lock(mutex_);
    Scan();
    if (faces_.empty())
        return nullptr;
    // CSS-style lists: "DejaVu Sans, 'Liberation Sans', sans-serif"; the first one there is.
    const std::vector<size_t>* faces = nullptr;
    std::istringstream in(familyList);
    for (std::string name; !faces && std::getline(in, name, ',');) {
        name.erase(0, name.find_first_not_of(" \t\"'"));
        name.erase(name.find_last_not_of(" \t\"'") + 1);
        std::string key = Lower(name);
        if (key == "sans-serif" || key == "sans")
            key = byFamily_.contains("dejavu sans") ? "dejavu sans" : "roboto";
        else if (key == "serif")
            key = byFamily_.contains("dejavu serif") ? "dejavu serif" : key;
        else if (key == "monospace")
            key = byFamily_.contains("dejavu sans mono") ? "dejavu sans mono" : key;
        if (auto it = byFamily_.find(key); it != byFamily_.end())
            faces = &it->second;
    }
    if (!faces) {
        for (const char* fallback : {"dejavu sans", "roboto", "liberation sans"})
            if (auto it = byFamily_.find(fallback); it != byFamily_.end()) {
                faces = &it->second;
                break;
            }
        if (!faces)
            faces = &byFamily_.begin()->second;
    }
    // Closest weight, the right slant, normal width.
    const int want = bold ? 700 : 400;
    const FontFace* best = nullptr;
    int bestScore = 1 << 30;
    for (size_t i : *faces) {
        const FontFace& f = faces_[i];
        const std::string style = Lower(f.style);
        int score = std::abs(f.weight - want) + (f.italic != italic ? 1000 : 0);
        for (const char* odd : {"condensed", "narrow", "expanded", "extended", "semi", "light", "thin", "black", "heavy"})
            if (style.find(odd) != std::string::npos && !(bold && (std::string(odd) == "black" || std::string(odd) == "heavy")))
                score += 50;
        if (score < bestScore) {
            bestScore = score;
            best = &f;
        }
    }
    return best;
}

int FontLibrary::NvgFont(NVGcontext* vg, const FontFace& face)
{
    const std::string key = face.file + "#" + std::to_string(face.index);
    if (auto it = loaded_.find({vg, key}); it != loaded_.end())
        return it->second;
    const int id = nvgCreateFontAtIndex(vg, key.c_str(), face.file.c_str(), face.index);
    loaded_[{vg, key}] = id;
    return id;
}

FontLibrary& Fonts()
{
    static FontLibrary library;
    return library;
}

} // namespace pictur
