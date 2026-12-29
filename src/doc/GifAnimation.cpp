// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/GifAnimation.hpp"

#include "doc/Palette.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <regex>
#include <unordered_map>

namespace pictur::doc {

namespace {

// A layer name's own time: "(250ms)" or "(250 ms)".
int NamedDelay(const std::string& name)
{
    static const std::regex delay(R"(\((\d+)\s*ms\))", std::regex::icase);
    std::smatch m;
    if (std::regex_search(name, m, delay))
        return std::clamp(std::atoi(m[1].str().c_str()), 10, 655350);
    return 0;
}

// Source over destination (straight alpha).
void Over(Rgba& d, const Rgba& s)
{
    if (s.a == 0)
        return;
    if (s.a == 255 || d.a == 0) {
        d = s;
        return;
    }
    const float sa = s.a / 255.f, da = d.a / 255.f, oa = sa + da * (1 - sa);
    auto mix = [&](uint8_t sc, uint8_t dc) { return uint8_t(std::lround((sc * sa + dc * da * (1 - sa)) / oa)); };
    d = {mix(s.r, d.r), mix(s.g, d.g), mix(s.b, d.b), uint8_t(std::lround(oa * 255))};
}

// LZW-compressed image data (the minimum code size byte, then sub-blocks of at most 255 bytes, then 0).
void Lzw(std::vector<uint8_t>& out, const std::vector<uint8_t>& pixels, int minCodeSize)
{
    out.push_back(uint8_t(minCodeSize));
    std::vector<uint8_t> block;
    uint32_t bits = 0;
    int bitCount = 0;
    auto flushBlock = [&] {
        if (block.empty())
            return;
        out.push_back(uint8_t(block.size()));
        out.insert(out.end(), block.begin(), block.end());
        block.clear();
    };
    int codeSize = minCodeSize + 1;
    auto emit = [&](int code) {
        bits |= uint32_t(code) << bitCount;
        bitCount += codeSize;
        while (bitCount >= 8) {
            block.push_back(uint8_t(bits & 0xFF));
            bits >>= 8;
            bitCount -= 8;
            if (block.size() == 255)
                flushBlock();
        }
    };
    const int clear = 1 << minCodeSize, end = clear + 1;
    // The string table: open addressing on (prefix code, next index) -> code.
    constexpr int kSlots = 8192;
    std::vector<int32_t> keys(kSlots, -1);
    std::vector<int16_t> codes(kSlots, 0);
    int next = clear + 2;
    auto reset = [&] {
        std::fill(keys.begin(), keys.end(), -1);
        next = clear + 2;
        codeSize = minCodeSize + 1;
    };
    emit(clear);
    if (pixels.empty()) {
        emit(end);
    } else {
        int prefix = pixels[0];
        for (size_t i = 1; i < pixels.size(); ++i) {
            const int k = pixels[i];
            const int32_t key = (prefix << 8) | k;
            size_t slot = (size_t(key) * 2654435761u) % kSlots;
            while (keys[slot] != -1 && keys[slot] != key)
                slot = (slot + 1) % kSlots;
            if (keys[slot] == key) {
                prefix = codes[slot];
                continue;
            }
            emit(prefix);
            if (next < 4096) {
                keys[slot] = key;
                codes[slot] = int16_t(next++);
                // The decoder, one code behind, widens its codes when its table reaches the next power of two.
                if (next > (1 << codeSize) && codeSize < 12)
                    ++codeSize;
            } else {
                emit(clear);
                reset();
            }
            prefix = k;
        }
        emit(prefix);
        emit(end);
    }
    if (bitCount > 0)
        block.push_back(uint8_t(bits & 0xFF));
    flushBlock();
    out.push_back(0);
}

void Put16(std::vector<uint8_t>& out, int v)
{
    out.push_back(uint8_t(v & 0xFF));
    out.push_back(uint8_t((v >> 8) & 0xFF));
}

} // namespace

std::vector<GifFrameRgba> GifFrames(Document& doc, const GifAnimationOptions& o)
{
    const int w = doc.Width(), h = doc.Height();
    const size_t n = size_t(w) * h;
    std::vector<const Layer*> layers;
    for (const Layer& l : doc.Layers())
        if ((l.visible || !o.skipHidden) && l.Colors().size() == n)
            layers.push_back(&l);
    if (!o.bottomFirst)
        std::reverse(layers.begin(), layers.end());
    std::vector<GifFrameRgba> frames;
    std::vector<Rgba> built(n, Rgba{0, 0, 0, 0});
    for (const Layer* l : layers) {
        // The layer as it shows: its opacity and mask in its alpha.
        std::vector<Rgba> px = l->Colors();
        const float opacity = std::clamp(l->opacity, 0.f, 1.f);
        for (size_t i = 0; i < n; ++i)
            px[i].a = uint8_t(std::lround(px[i].a * opacity * l->MaskAt(i) / 255.f));
        GifFrameRgba f;
        const int named = o.delayFromNames ? NamedDelay(l->name) : 0;
        f.delayMs = named > 0 ? named : std::max(10, o.delayMs);
        if (o.combine) {
            for (size_t i = 0; i < n; ++i)
                Over(built[i], px[i]);
            f.px = built;
        } else {
            f.px = std::move(px);
        }
        frames.push_back(std::move(f));
    }
    if (o.pingPong && frames.size() > 2)
        for (size_t i = frames.size() - 2; i >= 1; --i)
            frames.push_back(frames[i]);
    if (!frames.empty() && o.lastDelayMs > 0)
        frames.back().delayMs = std::max(10, o.lastDelayMs);
    return frames;
}

std::vector<Rgba> QuantizeGifFrames(std::vector<GifFrameRgba>& frames, int width, int height, const GifAnimationOptions& o,
    std::vector<std::vector<uint8_t>>& index, int& transparentIndex)
{
    const size_t n = size_t(width) * height;
    const Rgba bg = Rgba::FromRgb(o.background);
    const int threshold = std::clamp(o.alphaThreshold, 1, 255);
    // Every pixel see-through or opaque: the faint ones gone (or the background), the rest blended onto the background.
    bool anyClear = false;
    for (GifFrameRgba& f : frames)
        for (Rgba& p : f.px) {
            if (p.a < threshold) {
                if (o.transparent) {
                    p = {0, 0, 0, 0};
                    anyClear = true;
                } else {
                    p = bg;
                }
                continue;
            }
            if (p.a < 255) {
                const float a = p.a / 255.f;
                p = {uint8_t(std::lround(p.r * a + bg.r * (1 - a))), uint8_t(std::lround(p.g * a + bg.g * (1 - a))),
                    uint8_t(std::lround(p.b * a + bg.b * (1 - a))), 255};
            }
        }
    // A see-through entry when a frame has holes, or for keeping only what changes.
    const bool reserve = anyClear || (o.optimize && frames.size() > 1);
    const int room = reserve ? 255 : 256;
    std::vector<Rgba> palette;
    if (o.paletteKind == 2 && !o.fixed.empty()) {
        palette = o.fixed;
        if (int(palette.size()) > room)
            palette.resize(size_t(room));
    } else {
        std::vector<const std::vector<Rgba>*> images;
        for (const GifFrameRgba& f : frames)
            images.push_back(&f.px);
        palette = OptimizedPalette(images, std::min(room, std::max(2, o.colors) - (reserve ? 1 : 0)), o.paletteKind == 1);
    }
    for (Rgba& c : palette)
        c.a = 255;
    std::unordered_map<uint32_t, int> lookup;
    for (size_t i = 0; i < palette.size(); ++i)
        lookup.emplace(palette[i].Rgb(), int(i));
    transparentIndex = reserve ? int(palette.size()) : -1;
    index.assign(frames.size(), {});
    for (size_t f = 0; f < frames.size(); ++f) {
        DitherToPalette(frames[f].px, width, height, palette, o.dither, o.strength, o.serpentine);
        std::vector<uint8_t>& out = index[f];
        out.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const Rgba p = frames[f].px[i];
            if (p.a == 0) {
                out[i] = uint8_t(std::max(0, transparentIndex));
                continue;
            }
            const auto it = lookup.find(p.Rgb());
            out[i] = uint8_t(it != lookup.end() ? it->second : NearestIndex(palette, p));
        }
    }
    if (reserve)
        palette.push_back({bg.r, bg.g, bg.b, 0});
    return palette;
}

std::vector<uint8_t> EncodeGif(int width, int height, const std::vector<Rgba>& palette, int transparentIndex,
    const std::vector<std::vector<uint8_t>>& index, const std::vector<int>& delaysMs, const GifAnimationOptions& o)
{
    std::vector<uint8_t> out;
    const char* header = "GIF89a";
    out.insert(out.end(), header, header + 6);
    Put16(out, width);
    Put16(out, height);
    int tableBits = 1; // the colour table holds 2^tableBits entries
    while ((1 << tableBits) < int(palette.size()) && tableBits < 8)
        ++tableBits;
    out.push_back(uint8_t(0x80 | (7 << 4) | (tableBits - 1))); // global colour table, 8-bit colour resolution
    out.push_back(uint8_t(transparentIndex >= 0 ? transparentIndex : NearestIndex(palette, Rgba::FromRgb(o.background))));
    out.push_back(0); // pixel aspect ratio
    for (int i = 0; i < (1 << tableBits); ++i) {
        const Rgba c = i < int(palette.size()) ? palette[size_t(i)] : Rgba{0, 0, 0, 255};
        out.push_back(c.r), out.push_back(c.g), out.push_back(c.b);
    }
    // Looping: NETSCAPE2.0, 0 = forever, else the number of repeats after the first play.
    if (index.size() > 1 && (o.loopForever || o.plays > 1)) {
        const uint8_t app[] = {0x21, 0xFF, 0x0B, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 0x03, 0x01};
        out.insert(out.end(), std::begin(app), std::end(app));
        Put16(out, o.loopForever ? 0 : std::clamp(o.plays - 1, 1, 65535));
        out.push_back(0);
    }
    const int T = transparentIndex;
    const size_t frames = index.size(), n = size_t(width) * height;
    // A frame that leaves holes where the one before had something cannot just be drawn over it: the one before is
    // then cleared away after it shows (disposal 2) and both are whole frames.
    std::vector<bool> clearBefore(frames + 1, false);
    if (T >= 0) {
        for (size_t f = 1; f < frames; ++f)
            for (size_t i = 0; i < n; ++i)
                if (index[f - 1][i] != T && index[f][i] == T) {
                    clearBefore[f] = true;
                    break;
                }
        // Starting over: the last frame is cleared away when the first has holes.
        clearBefore[frames] = frames > 1 && std::find(index[0].begin(), index[0].end(), uint8_t(T)) != index[0].end();
    }
    const int minCode = std::max(2, tableBits);
    std::vector<uint8_t> pixels;
    for (size_t f = 0; f < frames; ++f) {
        const bool whole = f == 0 || !o.optimize || clearBefore[f] || clearBefore[f + 1];
        int x0 = 0, y0 = 0, x1 = width, y1 = height;
        if (!whole) {
            // Only the box of what changed.
            x0 = width, y0 = height, x1 = 0, y1 = 0;
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    const size_t i = size_t(y) * width + x;
                    if (index[f][i] != index[f - 1][i])
                        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
                }
            if (x1 <= x0)
                x0 = 0, y0 = 0, x1 = 1, y1 = 1; // nothing changed: one pixel
        }
        const int disposal = clearBefore[f + 1] ? 2 : 1;
        // Graphic Control Extension: disposal, see-through entry, delay in hundredths.
        out.insert(out.end(), {0x21, 0xF9, 0x04});
        out.push_back(uint8_t((disposal << 2) | (T >= 0 ? 1 : 0)));
        Put16(out, std::clamp(int(std::lround((f < delaysMs.size() ? delaysMs[f] : o.delayMs) / 10.0)), 1, 65535));
        out.push_back(uint8_t(std::max(0, T)));
        out.push_back(0);
        // Image descriptor (no local colour table, not interlaced).
        out.push_back(0x2C);
        Put16(out, x0), Put16(out, y0), Put16(out, x1 - x0), Put16(out, y1 - y0);
        out.push_back(0);
        pixels.clear();
        pixels.reserve(size_t(x1 - x0) * (y1 - y0));
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const size_t i = size_t(y) * width + x;
                const uint8_t v = index[f][i];
                // Unchanged pixels see-through, so the frame before shows (they compress well).
                pixels.push_back(!whole && T >= 0 && v == index[f - 1][i] ? uint8_t(T) : v);
            }
        Lzw(out, pixels, minCode);
    }
    out.push_back(0x3B);
    return out;
}

bool SaveGifAnimation(Document& doc, const std::string& path, const GifAnimationOptions& o, std::string& error)
{
    std::vector<GifFrameRgba> frames = GifFrames(doc, o);
    if (frames.empty()) {
        error = "There are no layers to make frames of.";
        return false;
    }
    std::vector<std::vector<uint8_t>> index;
    int transparent = -1;
    const std::vector<Rgba> palette = QuantizeGifFrames(frames, doc.Width(), doc.Height(), o, index, transparent);
    std::vector<int> delays;
    for (const GifFrameRgba& f : frames)
        delays.push_back(f.delayMs);
    const std::vector<uint8_t> bytes = EncodeGif(doc.Width(), doc.Height(), palette, transparent, index, delays, o);
    std::ofstream file(path, std::ios::binary);
    if (!file || !file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()))) {
        error = "The file could not be written.";
        return false;
    }
    return true;
}

} // namespace pictur::doc
