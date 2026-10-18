#include "doc/ImageFile.hpp"

#include <stb_image.h>
#include <webp/decode.h>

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
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".tga" || e == ".gif" || e == ".webp";
}

bool LoadImageFile(const std::string& path, PatternImage& out)
{
    std::string ext = path.substr(std::min(path.size(), path.find_last_of('.')));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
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

} // namespace pictur::doc
