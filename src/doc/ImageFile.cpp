// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/ImageFile.hpp"

#include "doc/JxlFile.hpp"

#include <stb_image.h>
#include <stb_image_write.h>
#include <webp/decode.h>

extern "C" {
#include <iffliction.h>
}

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace pictur::doc {

namespace {

uint32_t U32(const std::vector<uint8_t>& b, size_t i) { return b[i] | b[i + 1] << 8 | b[i + 2] << 16 | uint32_t(b[i + 3]) << 24; }
uint16_t U16(const std::vector<uint8_t>& b, size_t i) { return uint16_t(b[i] | b[i + 1] << 8); }

// 8-bit run-length encoded BMPs (as Paint Shop Pro 7's textures are), which stb_image does not read.
bool LoadBmpRle8(const std::vector<uint8_t>& b, PatternImage& out)
{
    if (b.size() < 54 || b[0] != 'B' || b[1] != 'M' || U16(b, 28) != 8 || U32(b, 30) != 1)
        return false;
    const uint32_t offset = U32(b, 10), header = U32(b, 14);
    const int w = int(U32(b, 18));
    const int32_t rawH = int32_t(U32(b, 22));
    const int h = rawH < 0 ? -rawH : rawH;
    uint32_t colors = U32(b, 46);
    if (colors == 0)
        colors = 256;
    if (w <= 0 || h <= 0 || 14 + header + colors * 4 > b.size())
        return false;
    std::vector<Rgba> palette(256, Rgba{0, 0, 0, 255});
    for (uint32_t i = 0; i < colors && i < 256; ++i) {
        const size_t p = 14 + header + i * 4;
        palette[i] = {b[p + 2], b[p + 1], b[p], 255};
    }
    out.width = w;
    out.height = h;
    out.px.assign(size_t(w) * h, Rgba{0, 0, 0, 255});
    int x = 0, row = 0; // rows run bottom-up
    auto put = [&](uint8_t index) {
        if (x < w && row < h) {
            const int y = rawH < 0 ? row : h - 1 - row;
            out.px[size_t(y) * w + x] = palette[index];
        }
        ++x;
    };
    for (size_t i = offset; i + 1 < b.size() && row < h;) {
        const uint8_t n = b[i], v = b[i + 1];
        i += 2;
        if (n > 0) {
            for (int k = 0; k < n; ++k)
                put(v);
        } else if (v == 0) { // end of line
            x = 0;
            ++row;
        } else if (v == 1) { // end of bitmap
            break;
        } else if (v == 2) { // delta
            if (i + 1 >= b.size())
                break;
            x += b[i];
            row += b[i + 1];
            i += 2;
        } else { // absolute run, padded to 16 bits
            for (int k = 0; k < v && i < b.size(); ++k)
                put(b[i++]);
            if (v & 1)
                ++i;
        }
    }
    return true;
}

} // namespace

bool IsImageFileExtension(const std::string& e)
{
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".tga" || e == ".gif" || e == ".webp" || e == ".jxl" || e == ".iff" ||
           e == ".ilbm" || e == ".lbm" || e == ".info";
}

bool IsAmigaFile(const std::string& path)
{
    return iffliction_detect_type(path.c_str()) != IFFLICTION_TYPE_UNKNOWN;
}

bool LoadAmigaFile(const std::string& path, PatternImage& normal, PatternImage* selected, std::string* kind, std::string* error)
{
    const iffliction_type_t type = iffliction_detect_type(path.c_str());
    iffliction_image_t a{}, b{};
    int images = -1;
    switch (type) {
    case IFFLICTION_TYPE_IFF_IMAGE: images = iffliction_iff_decode(path.c_str(), &a) == 0 ? 1 : -1; break;
    case IFFLICTION_TYPE_CLASSIC_ICON:
    case IFFLICTION_TYPE_MAGICWB_ICON: images = iffliction_magicwb_icon_decode(path.c_str(), &a, &b); break;
    case IFFLICTION_TYPE_NEW_ICON: images = iffliction_new_icon_decode(path.c_str(), &a, &b); break;
    case IFFLICTION_TYPE_GLOW_ICON: images = iffliction_glow_icon_decode(path.c_str(), &a, &b); break;
    default: break;
    }
    if (images < 1 || !a.pixels) {
        if (error)
            *error = iffliction_last_error() ? iffliction_last_error() : "not an Amiga image or icon";
        iffliction_free_image(&a);
        iffliction_free_image(&b);
        return false;
    }
    auto take = [](iffliction_image_t& from, PatternImage& to) {
        to.width = from.width;
        to.height = from.height;
        to.px.resize(size_t(from.width) * from.height);
        std::memcpy(to.px.data(), from.pixels, to.px.size() * 4);
    };
    take(a, normal);
    if (selected) {
        *selected = {};
        if (images >= 2 && b.pixels)
            take(b, *selected);
    }
    if (kind)
        *kind = iffliction_type_name(type);
    iffliction_free_image(&a);
    iffliction_free_image(&b);
    return true;
}

bool LoadImageFile(const std::string& path, PatternImage& out)
{
    std::string ext = path.substr(std::min(path.size(), path.find_last_of('.')));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext == ".iff" || ext == ".ilbm" || ext == ".lbm" || ext == ".info")
        return LoadAmigaFile(path, out, nullptr, nullptr);
    if (ext == ".jxl") {
        std::string error;
        return LoadJxlFile(path, out, error);
    }
    int w = 0, h = 0;
    unsigned char* data = nullptr;
    bool webp = ext == ".webp";
    if (webp) {
        std::ifstream in(path, std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        data = bytes.empty() ? nullptr : WebPDecodeRGBA(bytes.data(), bytes.size(), &w, &h);
    } else {
        int n = 0;
        data = stbi_load(path.c_str(), &w, &h, &n, 4);
        if (!data && ext == ".bmp") {
            std::ifstream in(path, std::ios::binary);
            const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            return LoadBmpRle8(bytes, out);
        }
    }
    if (!data)
        return false;
    out.width = w;
    out.height = h;
    out.px.resize(size_t(w) * h);
    std::memcpy(out.px.data(), data, out.px.size() * 4);
    if (webp)
        WebPFree(data);
    else
        stbi_image_free(data);
    return true;
}

std::string DataUri(const std::string& bytes, const std::string& mime)
{
    static const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out = "data:" + mime + ";base64,";
    out.reserve(out.size() + (bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const unsigned b0 = uint8_t(bytes[i]), b1 = i + 1 < bytes.size() ? uint8_t(bytes[i + 1]) : 0, b2 = i + 2 < bytes.size() ? uint8_t(bytes[i + 2]) : 0;
        const unsigned v = b0 << 16 | b1 << 8 | b2;
        out += chars[v >> 18 & 63];
        out += chars[v >> 12 & 63];
        out += i + 1 < bytes.size() ? chars[v >> 6 & 63] : '=';
        out += i + 2 < bytes.size() ? chars[v & 63] : '=';
    }
    return out;
}

namespace {

void Append(void* ctx, void* data, int n)
{
    static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), size_t(n));
}

} // namespace

std::string PngDataUri(const std::vector<Rgba>& px, int width, int height)
{
    std::string png;
    stbi_write_png_to_func(Append, &png, width, height, 4, px.data(), width * 4);
    return DataUri(png, "image/png");
}

std::string JpegDataUri(const std::vector<Rgba>& px, int width, int height, int quality)
{
    std::vector<uint8_t> rgb(px.size() * 3);
    for (size_t i = 0; i < px.size(); ++i) {
        rgb[i * 3] = px[i].r;
        rgb[i * 3 + 1] = px[i].g;
        rgb[i * 3 + 2] = px[i].b;
    }
    std::string jpg;
    stbi_write_jpg_to_func(Append, &jpg, width, height, 3, rgb.data(), quality);
    return DataUri(jpg, "image/jpeg");
}

} // namespace pictur::doc
