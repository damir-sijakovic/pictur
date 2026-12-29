// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Skin.hpp"

#include <stb_image.h>
#include <stb_image_write.h>
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>

namespace pictur::doc {

int SkinMinWidth(const SkinObject& o)
{
    return std::max(1, o.left + o.right);
}

int SkinMinHeight(const SkinObject& o)
{
    return std::max(1, o.top + o.bottom);
}

void ClampSkinMargins(SkinObject& o)
{
    const int sw = o.source ? o.source->width : 0, sh = o.source ? o.source->height : 0;
    o.left = std::clamp(o.left, 0, sw), o.right = std::clamp(o.right, 0, sw - o.left);
    o.top = std::clamp(o.top, 0, sh), o.bottom = std::clamp(o.bottom, 0, sh - o.top);
}

namespace {

// Where along one axis a box coordinate takes its source from, and which slice that is (lo..hi).
struct AxisMap {
    float src = 0;
    int lo = 0, hi = 0;
    bool middle = false, wrap = false;
};

// d: the coordinate in the box (pixel centre), length: the box's; s1, s2: the borders, slen: the source's length.
AxisMap MapAxis(float d, int length, int s1, int s2, int slen, int mode)
{
    AxisMap m;
    if (length < s1 + s2) {
        // Smaller than its borders: they shrink together.
        const float k = float(length) / float(std::max(1, s1 + s2));
        if (d < float(s1) * k)
            m.src = d / k, m.lo = 0, m.hi = s1;
        else
            m.src = float(slen) - (float(length) - d) / k, m.lo = slen - s2, m.hi = slen;
        return m;
    }
    if (d < float(s1)) {
        m.src = d, m.lo = 0, m.hi = s1;
        return m;
    }
    if (d >= float(length - s2)) {
        m.src = float(slen) - (float(length) - d), m.lo = slen - s2, m.hi = slen;
        return m;
    }
    // The middle: tiled, stretched, or tiled a whole number of times (each tile a little resized).
    m.middle = true;
    const int sm = slen - s1 - s2, dm = length - s1 - s2;
    m.lo = s1, m.hi = s1 + std::max(1, sm);
    if (sm <= 0) {
        m.src = float(s1) + 0.5f;
        m.lo = std::max(0, s1 - 1), m.hi = m.lo + 1;
        return m;
    }
    const float t = d - float(s1);
    if (mode == 1) {
        m.src = float(s1) + t * float(sm) / float(std::max(1, dm));
    } else {
        const float scale = mode == 2 ? float(sm) * float(std::max(1, int(std::lround(float(dm) / float(sm))))) / float(std::max(1, dm)) : 1.f;
        m.src = float(s1) + std::fmod(t * scale, float(sm));
        m.wrap = true;
    }
    return m;
}

} // namespace

void DrawSkinObject(std::vector<Rgba>& px, int width, int height, const SkinObject& o0)
{
    if (!o0.source || o0.source->width <= 0 || o0.source->height <= 0 || o0.box.Empty())
        return;
    SkinObject o = o0;
    ClampSkinMargins(o);
    const SkinImage& img = *o.source;
    const IRect area = o.box.Intersect({0, 0, width, height});
    const int bw = o.box.W(), bh = o.box.H();
    for (int y = area.y0; y < area.y1; ++y) {
        const float dy = float(y - o.box.y0) + 0.5f;
        const bool yMiddle = dy >= float(o.top) && dy < float(bh - o.bottom) && bh >= o.top + o.bottom;
        for (int x = area.x0; x < area.x1; ++x) {
            const float dx = float(x - o.box.x0) + 0.5f;
            const bool xMiddle = dx >= float(o.left) && dx < float(bw - o.right) && bw >= o.left + o.right;
            // The middle uses the centre's way; the edges theirs.
            if (xMiddle && yMiddle && o.centre == 2)
                continue;
            const int modeX = xMiddle && yMiddle ? o.centre : o.edges, modeY = modeX;
            const AxisMap mx = MapAxis(dx, bw, o.left, o.right, img.width, modeX), my = MapAxis(dy, bh, o.top, o.bottom, img.height, modeY);
            if (mx.hi <= mx.lo || my.hi <= my.lo)
                continue;
            // Bilinear inside the slice (wrapping round a repeated one, else held at its ends).
            auto index = [](int i, const AxisMap& m) {
                const int n = m.hi - m.lo;
                return m.wrap ? m.lo + ((i - m.lo) % n + n) % n : std::clamp(i, m.lo, m.hi - 1);
            };
            const float fx = mx.src - 0.5f, fy = my.src - 0.5f;
            const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
            const float tx = fx - float(x0), ty = fy - float(y0);
            float r = 0, g = 0, b = 0, a = 0;
            for (int k = 0; k < 4; ++k) {
                const int sx = index(x0 + (k & 1), mx), sy = index(y0 + (k >> 1), my);
                const float w = (k & 1 ? tx : 1 - tx) * (k >> 1 ? ty : 1 - ty);
                const Rgba& p = img.px[size_t(sy) * img.width + sx];
                const float pa = p.a / 255.f * w;
                r += p.r * pa, g += p.g * pa, b += p.b * pa, a += pa;
            }
            if (a <= 1e-4f)
                continue;
            // Over what is there.
            Rgba& d = px[size_t(y) * width + x];
            const float da = d.a / 255.f, oa = a + da * (1 - a);
            auto ch = [&](float s, uint8_t dc) { return uint8_t(std::clamp(std::lround((s + dc * da * (1 - a)) / oa), 0L, 255L)); };
            d = {ch(r, d.r), ch(g, d.g), ch(b, d.b), uint8_t(std::lround(std::clamp(oa, 0.f, 1.f) * 255))};
        }
    }
}

void RenderSkinLayer(Document& doc, int index)
{
    if (index < 0 || index >= doc.LayerCount())
        return;
    Layer& layer = doc.Layers()[size_t(index)];
    if (layer.kind != LayerKind::Skin)
        return;
    std::vector<Rgba>& px = layer.maskSwapped ? layer.mask : layer.px; // its colours, wherever they are
    px.assign(size_t(doc.Width()) * doc.Height(), Rgba{255, 255, 255, 0});
    for (const SkinObject& o : layer.skins)
        if (o.visible)
            DrawSkinObject(px, doc.Width(), doc.Height(), o);
    doc.Invalidate(doc.Bounds());
    doc.modified = true;
}

int SkinObjectAt(const Layer& layer, int x, int y)
{
    for (int i = int(layer.skins.size()) - 1; i >= 0; --i)
        if (layer.skins[size_t(i)].visible && layer.skins[size_t(i)].box.Contains(x, y))
            return i;
    return -1;
}

std::string SkinObjectName(const Layer& layer, int index)
{
    if (index < 0 || index >= int(layer.skins.size()))
        return {};
    const std::string& name = layer.skins[size_t(index)].name;
    return name.empty() ? std::format("Object {}", index + 1) : name;
}

std::string NewSkinObjectName(const Layer& layer)
{
    for (int n = 1;; ++n) {
        const std::string name = std::format("Object {}", n);
        if (std::none_of(layer.skins.begin(), layer.skins.end(), [&](const SkinObject& o) { return o.name == name; }))
            return name;
    }
}

void MoveSkinObject(Layer& layer, int from, int to)
{
    const int n = int(layer.skins.size());
    if (from < 0 || from >= n)
        return;
    to = std::clamp(to, 0, n - 1);
    if (from == to)
        return;
    const SkinObject moved = layer.skins[size_t(from)];
    layer.skins.erase(layer.skins.begin() + from);
    layer.skins.insert(layer.skins.begin() + to, moved);
    // The chosen object stays chosen wherever it went.
    int& sel = layer.selectedSkin;
    if (sel == from)
        sel = to;
    else if (from < sel && to >= sel)
        --sel;
    else if (from > sel && to <= sel)
        ++sel;
}

namespace {

const char* const kEdges[] = {"tile", "stretch", "round"};
const char* const kCentre[] = {"tile", "stretch", "hidden"};

int ModeIndex(const std::string& name, const char* const (&names)[3], int fallback)
{
    for (int i = 0; i < 3; ++i)
        if (name == names[i])
            return i;
    return fallback;
}

} // namespace

std::string WriteSkinConf(const std::vector<SkinObject>& objects, const std::vector<std::string>& sourceFiles)
{
    std::string out = "; Pictur skin layer: its objects, bottom first\n";
    for (size_t i = 0; i < objects.size(); ++i) {
        const SkinObject& o = objects[i];
        out += std::format("\nobject = {}\nname = {}\nvisible = {}\nsource = {}\nmargins = {} {} {} {}\nbox = {} {} {} {}\nedges = {}\ncentre = {}\n", i,
            o.name, o.visible ? "true" : "false", i < sourceFiles.size() ? sourceFiles[i] : std::string(), o.top, o.right, o.bottom, o.left, o.box.x0,
            o.box.y0, o.box.W(), o.box.H(), kEdges[std::clamp(o.edges, 0, 2)], kCentre[std::clamp(o.centre, 0, 2)]);
    }
    return out;
}

bool ReadSkinConf(const std::string& text, std::vector<SkinObject>& objects, std::vector<std::string>& sourceFiles)
{
    objects.clear();
    sourceFiles.clear();
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == ';')
            continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        auto trim = [](std::string s) {
            while (!s.empty() && (s.back() == ' ' || s.back() == '\r'))
                s.pop_back();
            while (!s.empty() && s.front() == ' ')
                s.erase(s.begin());
            return s;
        };
        const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        if (key == "object") {
            objects.emplace_back();
            sourceFiles.emplace_back();
            continue;
        }
        if (objects.empty())
            continue;
        SkinObject& o = objects.back();
        std::istringstream v(value);
        if (key == "source")
            sourceFiles.back() = value;
        else if (key == "name")
            o.name = value;
        else if (key == "visible")
            o.visible = value != "false";
        else if (key == "margins")
            v >> o.top >> o.right >> o.bottom >> o.left;
        else if (key == "box") {
            int x = 0, y = 0, w = 0, h = 0;
            v >> x >> y >> w >> h;
            o.box = {x, y, x + std::max(1, w), y + std::max(1, h)};
        } else if (key == "edges")
            o.edges = ModeIndex(value, kEdges, 0);
        else if (key == "centre")
            o.centre = ModeIndex(value, kCentre, 1);
    }
    return true;
}

std::shared_ptr<const SkinImage> DecodeSkinPng(const std::string& png)
{
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(png.data()), int(png.size()), &w, &h, &n, 4);
    if (!data)
        return nullptr;
    auto image = std::make_shared<SkinImage>();
    image->width = w, image->height = h;
    image->px.resize(size_t(w) * h);
    std::memcpy(image->px.data(), data, image->px.size() * 4);
    stbi_image_free(data);
    return image;
}

std::string EncodeSkinPng(const SkinImage& image)
{
    std::string png;
    stbi_write_png_to_func([](void* ctx, void* d, int n) { static_cast<std::string*>(ctx)->append(static_cast<const char*>(d), size_t(n)); }, &png,
        image.width, image.height, 4, image.px.data(), image.width * 4);
    return png;
}

namespace {

constexpr const char* kSkinKey = "pictur-skin";

uint32_t ReadBe32(const std::string& s, size_t at)
{
    return uint32_t(uint8_t(s[at])) << 24 | uint32_t(uint8_t(s[at + 1])) << 16 | uint32_t(uint8_t(s[at + 2])) << 8 | uint32_t(uint8_t(s[at + 3]));
}

void PutBe32(std::string& s, uint32_t v)
{
    for (int i = 3; i >= 0; --i)
        s += char((v >> (i * 8)) & 0xFF);
}

} // namespace

bool SaveSkinFile(const std::string& path, const SkinObject& o, std::string& error)
{
    if (!o.source) {
        error = "There is no picture to save.";
        return false;
    }
    std::string png = EncodeSkinPng(*o.source);
    // A tEXt chunk with the guides and modes, just before the closing IEND chunk (12 bytes).
    const std::string text = std::format("{}{}margins={} {} {} {};edges={};centre={}", kSkinKey, '\0', o.top, o.right, o.bottom, o.left,
        kEdges[std::clamp(o.edges, 0, 2)], kCentre[std::clamp(o.centre, 0, 2)]);
    std::string chunk;
    PutBe32(chunk, uint32_t(text.size()));
    const std::string typed = "tEXt" + text;
    chunk += typed;
    PutBe32(chunk, uint32_t(crc32(0, reinterpret_cast<const Bytef*>(typed.data()), uInt(typed.size()))));
    if (png.size() < 12) {
        error = "Could not make the picture.";
        return false;
    }
    png.insert(png.size() - 12, chunk);
    std::ofstream out(path, std::ios::binary);
    out.write(png.data(), std::streamsize(png.size()));
    if (!out) {
        error = "Could not write " + path;
        return false;
    }
    return true;
}

bool LoadSkinFile(const std::string& path, SkinObject& o, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    const std::string png((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto image = DecodeSkinPng(png);
    if (!image) {
        error = "Not a picture: " + path;
        return false;
    }
    o = {};
    o.source = image;
    // The guides from the "pictur-skin" text chunk (a plain picture has none: no borders).
    for (size_t at = 8; at + 12 <= png.size();) {
        const uint32_t len = ReadBe32(png, at);
        if (at + 12 + len > png.size())
            break;
        if (png.compare(at + 4, 4, "tEXt") == 0) {
            const std::string data = png.substr(at + 8, len);
            const auto zero = data.find('\0');
            if (zero != std::string::npos && data.substr(0, zero) == kSkinKey) {
                std::istringstream fields(data.substr(zero + 1));
                for (std::string f; std::getline(fields, f, ';');) {
                    const auto eq = f.find('=');
                    if (eq == std::string::npos)
                        continue;
                    const std::string key = f.substr(0, eq), value = f.substr(eq + 1);
                    if (key == "margins")
                        std::istringstream(value) >> o.top >> o.right >> o.bottom >> o.left;
                    else if (key == "edges")
                        o.edges = ModeIndex(value, kEdges, 0);
                    else if (key == "centre")
                        o.centre = ModeIndex(value, kCentre, 1);
                }
            }
        }
        at += 12 + len;
    }
    ClampSkinMargins(o);
    o.box = {0, 0, image->width, image->height};
    return true;
}

} // namespace pictur::doc
