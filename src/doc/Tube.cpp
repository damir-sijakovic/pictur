// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/Tube.hpp"

#include "doc/ImageFile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <sstream>

#include <stb_image_write.h>
#include <zlib.h>

namespace pictur::doc {

namespace {

TubeSelection SelectionFrom(const std::string& v)
{
    return v == "angular" ? TubeSelection::Angular : v == "incremental" ? TubeSelection::Incremental
        : v == "pressure"                              ? TubeSelection::Pressure
        : v == "velocity"                              ? TubeSelection::Velocity
                                                       : TubeSelection::Random;
}

// Settings lines of a .tube file; the cell arrangement only when cells is true.
void ReadSettings(std::istream& in, Tube& out, bool cells)
{
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        std::string key, value;
        words >> key;
        if (key.empty() || key[0] == '#')
            continue;
        if (key == "cells" && cells)
            words >> out.across >> out.down;
        else if (key == "count" && cells)
            words >> out.count;
        else if (key == "step")
            words >> out.step;
        else if (key == "placement" && words >> value)
            out.placement = value == "continuous" ? TubePlacement::Continuous : TubePlacement::Random;
        else if (key == "selection" && words >> value)
            out.selection = SelectionFrom(value);
    }
}

uint32_t BigEndian(const std::vector<uint8_t>& b, size_t i)
{
    return uint32_t(b[i]) << 24 | uint32_t(b[i + 1]) << 16 | uint32_t(b[i + 2]) << 8 | b[i + 3];
}

// GIMP image hose: a name line, a parameter line ("10 ncells:10 cellwidth:27 ... step:100 placement:constant
// sel0:random"), then one GIMP brush (.gbr) per cell. The cells go side by side, each centred in the
// largest cell size.
bool LoadGih(const std::string& file, Tube& out, bool withImage)
{
    std::ifstream in(file, std::ios::binary);
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto nl1 = std::find(b.begin(), b.end(), uint8_t('\n'));
    if (nl1 == b.end())
        return false;
    const auto nl2 = std::find(nl1 + 1, b.end(), uint8_t('\n'));
    if (nl2 == b.end())
        return false;
    std::istringstream params(std::string(nl1 + 1, nl2));
    int count = 0, stepPercent = 100;
    std::string placement = "constant", selection = "random";
    params >> count;
    for (std::string word; params >> word;) {
        const auto colon = word.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string key = word.substr(0, colon), value = word.substr(colon + 1);
        if (key == "step")
            stepPercent = std::atoi(value.c_str());
        else if (key == "placement")
            placement = value;
        else if (key == "sel0")
            selection = value;
    }
    if (count <= 0)
        return false;
    // The cells.
    struct Cell {
        int w, h, bytes;
        size_t data;
    };
    std::vector<Cell> cells;
    size_t p = size_t(nl2 - b.begin()) + 1;
    int maxW = 1, maxH = 1;
    bool grey = true;
    for (int i = 0; i < count && p + 28 <= b.size(); ++i) {
        const uint32_t header = BigEndian(b, p), w = BigEndian(b, p + 8), h = BigEndian(b, p + 12), bytes = BigEndian(b, p + 16);
        if (header < 20 || w == 0 || h == 0 || (bytes != 1 && bytes != 4) || p + header + size_t(w) * h * bytes > b.size())
            break;
        cells.push_back({int(w), int(h), int(bytes), p + header});
        maxW = std::max(maxW, int(w));
        maxH = std::max(maxH, int(h));
        grey = grey && bytes == 1;
        p += header + size_t(w) * h * bytes;
    }
    if (cells.empty())
        return false;
    out.across = int(cells.size());
    out.down = 1;
    out.count = int(cells.size());
    // GIMP's step is a percentage of the brush size.
    out.step = std::max(1, maxW * stepPercent / 100);
    out.placement = placement == "random" ? TubePlacement::Random : TubePlacement::Continuous;
    out.selection = SelectionFrom(selection);
    out.mask = grey;
    if (!withImage)
        return true;
    out.sheet.width = maxW * int(cells.size());
    out.sheet.height = maxH;
    out.sheet.px.assign(size_t(out.sheet.width) * maxH, Rgba{0, 0, 0, 0});
    for (size_t i = 0; i < cells.size(); ++i) {
        const Cell& c = cells[i];
        const int ox = int(i) * maxW + (maxW - c.w) / 2, oy = (maxH - c.h) / 2;
        for (int y = 0; y < c.h; ++y)
            for (int x = 0; x < c.w; ++x) {
                const size_t s = c.data + (size_t(y) * c.w + x) * c.bytes;
                // Greyscale brushes are coverage (0 nothing, 255 full paint).
                const Rgba px = c.bytes == 4 ? Rgba{b[s], b[s + 1], b[s + 2], b[s + 3]} : Rgba{0, 0, 0, b[s]};
                out.sheet.px[size_t(oy + y) * out.sheet.width + ox + x] = px;
            }
    }
    return true;
}

} // namespace

bool LoadTube(const std::string& file, Tube& out, bool withImage)
{
    const std::filesystem::path path(file);
    out.name = path.stem().string();
    if (path.extension() == ".gih") {
        if (!LoadGih(file, out, withImage))
            return false;
        std::filesystem::path settings = path;
        settings.replace_extension(".tube");
        if (std::ifstream in(settings); in)
            ReadSettings(in, out, false);
        return true;
    }
    std::ifstream in(file);
    if (!in)
        return false;
    ReadSettings(in, out, true);
    out.across = std::max(1, out.across);
    out.down = std::max(1, out.down);
    out.count = std::clamp(out.count, 1, out.across * out.down);
    out.step = std::max(1, out.step);
    if (!withImage)
        return true;
    for (const char* ext : {".png", ".webp", ".bmp", ".jpg"}) {
        std::filesystem::path image = path;
        image.replace_extension(ext);
        if (std::filesystem::exists(image))
            return LoadImageFile(image.string(), out.sheet);
    }
    return false;
}

namespace {

// Paint Shop Pro's file format (versions 4 and 5: PSP 6 and 7), as far as a tube needs it. The file is a
// header, then blocks ("~BK\0", a 16-bit id, a 32-bit length); a layer block holds an information chunk,
// a bitmap chunk and one channel block per colour channel and transparency mask.
struct PspReader {
    const std::vector<uint8_t>& d;

    uint16_t U16(size_t i) const { return i + 2 <= d.size() ? uint16_t(d[i] | d[i + 1] << 8) : 0; }
    uint32_t U32(size_t i) const { return i + 4 <= d.size() ? uint32_t(d[i] | d[i + 1] << 8 | d[i + 2] << 16 | uint32_t(d[i + 3]) << 24) : 0; }
    int32_t I32(size_t i) const { return int32_t(U32(i)); }

    struct Block {
        uint16_t id;
        size_t start, end; // the block's contents
    };
    // The blocks from pos to end.
    std::vector<Block> Blocks(size_t pos, size_t end) const
    {
        std::vector<Block> out;
        end = std::min(end, d.size());
        while (pos + 10 <= end && d[pos] == '~' && d[pos + 1] == 'B' && d[pos + 2] == 'K' && d[pos + 3] == 0) {
            const size_t length = U32(pos + 6);
            if (pos + 10 + length > end)
                break;
            out.push_back({U16(pos + 4), pos + 10, pos + 10 + length});
            pos += 10 + length;
        }
        return out;
    }
};

// PSP's run length coding: a count over 128 repeats the next byte count - 128 times, else that many bytes
// follow as they are.
std::vector<uint8_t> UnRle(const uint8_t* p, size_t n, size_t want)
{
    std::vector<uint8_t> out;
    out.reserve(want);
    for (size_t i = 0; i < n && out.size() < want;) {
        const uint8_t c = p[i++];
        if (c > 128) {
            if (i < n)
                out.insert(out.end(), size_t(c - 128), p[i]);
            ++i;
        } else {
            const size_t k = std::min<size_t>(c, n - i);
            out.insert(out.end(), p + i, p + i + k);
            i += k;
        }
    }
    return out;
}

std::vector<uint8_t> Inflate(const uint8_t* p, size_t n, size_t want)
{
    std::vector<uint8_t> out(want);
    uLongf length = uLongf(want);
    if (uncompress(out.data(), &length, p, uLong(n)) != Z_OK)
        return {};
    out.resize(length);
    return out;
}

} // namespace

bool ImportTub(const std::string& tubFile, const std::string& tubeDir, std::string& name, std::string& error)
{
    std::ifstream in(tubFile, std::ios::binary);
    const std::vector<uint8_t> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    static const char kSignature[] = "Paint Shop Pro Image File\n\x1a";
    if (d.size() < 36 || !std::equal(kSignature, kSignature + 27, d.begin())) {
        error = "This is not a Paint Shop Pro picture tube.";
        return false;
    }
    const PspReader r{d};
    if (r.U16(32) < 4) {
        error = "Picture tubes from Paint Shop Pro 5 and older cannot be imported.";
        return false;
    }
    int width = 0, height = 0, compression = 0;
    Tube tube;
    bool haveTube = false;
    std::vector<Rgba> canvas;
    for (const auto& block : r.Blocks(36, d.size())) {
        if (block.id == 0) {
            // General image attributes: size, resolution, then compression and bit depth.
            width = r.I32(block.start + 4);
            height = r.I32(block.start + 8);
            compression = r.U16(block.start + 21);
            if (r.U16(block.start + 23) != 24 || width <= 0 || height <= 0 || width > 16384 || height > 16384) {
                error = "Only 24-bit picture tubes can be imported.";
                return false;
            }
            canvas.assign(size_t(width) * height, Rgba{0, 0, 0, 0});
        } else if (block.id == 11) {
            // Tube block: step, cells across and down, cell count, placement and selection (from 1).
            const size_t p = block.start + 6;
            tube.step = int(r.U32(p));
            tube.across = int(r.U32(p + 4));
            tube.down = int(r.U32(p + 8));
            tube.count = int(r.U32(p + 12));
            tube.placement = TubePlacement(std::clamp(int(r.U32(p + 16)) - 1, 0, 1));
            tube.selection = TubeSelection(std::clamp(int(r.U32(p + 20)) - 1, 0, 4));
            haveTube = true;
        } else if (block.id == 3 && !canvas.empty()) {
            for (const auto& layer : r.Blocks(block.start, block.end)) {
                if (layer.id != 4)
                    continue;
                // Layer information: name, type, image rectangle, saved rectangle (where the channels go),
                // opacity, blend mode, flags (1: visible).
                size_t p = layer.start + 4;
                p += 2 + r.U16(p) + 1 + 16;
                const int left = r.I32(p), top = r.I32(p + 4), right = r.I32(p + 8), bottom = r.I32(p + 12);
                const int opacity = d[std::min(p + 16, d.size() - 1)], flags = d[std::min(p + 18, d.size() - 1)];
                p = layer.start + r.U32(layer.start);
                p += r.U32(p); // bitmap information
                const int w = right - left, h = bottom - top;
                if (!(flags & 1) || w <= 0 || h <= 0)
                    continue;
                const size_t n = size_t(w) * h;
                std::vector<uint8_t> channels[3], alpha;
                for (const auto& ch : r.Blocks(p, layer.end)) {
                    if (ch.id != 5)
                        continue;
                    const size_t header = r.U32(ch.start), packed = r.U32(ch.start + 4);
                    const int bitmap = r.U16(ch.start + 12), channel = r.U16(ch.start + 14);
                    const size_t from = ch.start + header;
                    if (from + packed > ch.end)
                        continue;
                    std::vector<uint8_t> data = compression == 0 ? std::vector<uint8_t>(d.begin() + from, d.begin() + from + packed)
                        : compression == 1                        ? UnRle(&d[from], packed, n)
                                                                  : Inflate(&d[from], packed, n);
                    if (data.size() < n)
                        continue;
                    if (bitmap == 0 && channel >= 1 && channel <= 3)
                        channels[channel - 1] = std::move(data);
                    else if (bitmap == 1)
                        alpha = std::move(data);
                }
                if (channels[0].empty() || channels[1].empty() || channels[2].empty())
                    continue;
                // Over what is below, at the layer's opacity.
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        const int cx = left + x, cy = top + y;
                        if (cx < 0 || cy < 0 || cx >= width || cy >= height)
                            continue;
                        const size_t i = size_t(y) * w + x;
                        const float a = (alpha.empty() ? 255 : alpha[i]) * opacity / (255.f * 255.f);
                        Rgba& o = canvas[size_t(cy) * width + cx];
                        const float oa = o.a / 255.f, na = a + oa * (1 - a);
                        if (na <= 0)
                            continue;
                        auto mix = [&](uint8_t s, uint8_t t) { return uint8_t(std::lround((s * a + t * oa * (1 - a)) / na)); };
                        o = {mix(channels[0][i], o.r), mix(channels[1][i], o.g), mix(channels[2][i], o.b), uint8_t(std::lround(na * 255))};
                    }
            }
        }
    }
    if (canvas.empty() || !haveTube) {
        error = "This Paint Shop Pro image is not a picture tube.";
        return false;
    }
    tube.across = std::max(1, tube.across);
    tube.down = std::max(1, tube.down);
    tube.count = std::clamp(tube.count, 1, tube.across * tube.down);
    tube.step = std::max(1, tube.step);

    namespace fs = std::filesystem;
    const std::string base = fs::path(tubFile).stem().string();
    auto taken = [&](const std::string& n) {
        for (const char* ext : {".tube", ".gih", ".png"})
            if (fs::exists(fs::path(tubeDir) / (n + ext)))
                return true;
        return false;
    };
    name = base;
    for (int i = 2; taken(name); ++i)
        name = base + " " + std::to_string(i);
    const std::string image = (fs::path(tubeDir) / (name + ".png")).string();
    if (!stbi_write_png(image.c_str(), width, height, 4, canvas.data(), width * 4) ||
        !SaveTubeSettings((fs::path(tubeDir) / (name + ".tube")).string(), tube)) {
        error = "Could not write the picture tube into " + tubeDir + ".";
        return false;
    }
    return true;
}

bool SaveTubeSettings(const std::string& tubeFile, const Tube& t)
{
    static const char* placements[] = {"random", "continuous"};
    static const char* selections[] = {"random", "incremental", "angular", "pressure", "velocity"};
    std::ofstream out(tubeFile);
    out << "# Pictur picture tube: the image beside this file holds the cells, left to right, top to bottom.\n"
        << "cells " << t.across << ' ' << t.down << "\ncount " << t.count << "\nstep " << t.step << "\nplacement "
        << placements[int(t.placement)] << "\nselection " << selections[int(t.selection)] << '\n';
    return bool(out);
}

TubeStroke::TubeStroke(Document& doc, const Tube& tube, int scale, int step, TubePlacement placement, TubeSelection selection, unsigned seed,
    Rgba color)
    : doc_(doc), tube_(tube), scale_(std::clamp(scale, 10, 250)), step_(std::max(1, step)), placement_(placement), selection_(selection),
      color_(color), rng_(seed), area_(doc.EditArea())
{
    cells_.resize(size_t(tube.count));
    spans_.resize(size_t(tube.count));
}

const PatternImage& TubeStroke::Cell(int index)
{
    PatternImage& cell = cells_[size_t(index)];
    if (cell.Empty()) {
        const int cw = tube_.CellWidth(), ch = tube_.CellHeight();
        PatternImage raw;
        raw.width = cw;
        raw.height = ch;
        raw.px.resize(size_t(cw) * ch);
        const int cx = (index % tube_.across) * cw, cy = (index / tube_.across) * ch;
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
                raw.px[size_t(y) * cw + x] = tube_.sheet.px[size_t(cy + y) * tube_.sheet.width + cx + x];
        cell = ScalePattern(raw, scale_);
        std::vector<std::pair<int, int>>& spans = spans_[size_t(index)];
        spans.assign(size_t(cell.height), {0, 0});
        for (int y = 0; y < cell.height; ++y) {
            const Rgba* row = &cell.px[size_t(y) * cell.width];
            int x0 = 0, x1 = cell.width;
            while (x0 < x1 && row[x0].a == 0)
                ++x0;
            while (x1 > x0 && row[x1 - 1].a == 0)
                --x1;
            spans[size_t(y)] = {x0, x1};
        }
    }
    return cell;
}

float TubeStroke::NextGap()
{
    // Continuous: a cell every step; Random: anywhere from 1 pixel up to the step.
    if (placement_ == TubePlacement::Continuous)
        return float(step_);
    return 1 + std::uniform_real_distribution<float>(0, float(step_ - 1))(rng_);
}

void TubeStroke::Place(float x, float y, float dirX, float dirY, float speed)
{
    int index = 0;
    switch (selection_) {
    case TubeSelection::Incremental:
        index = next_;
        next_ = (next_ + 1) % tube_.count;
        break;
    case TubeSelection::Angular: {
        // Cells go round the circle, the first pointing up, in the stroke's direction.
        double a = std::atan2(double(dirX), double(-dirY));
        if (a < 0)
            a += 2 * std::numbers::pi;
        index = int(a / (2 * std::numbers::pi) * tube_.count + 0.5) % tube_.count;
        break;
    }
    case TubeSelection::Velocity:
        // Faster strokes pick later cells (pixels per second, up to 2000).
        index = std::clamp(int(speed / 2000.f * tube_.count), 0, tube_.count - 1);
        break;
    case TubeSelection::Pressure: // no pressure tablet: as Random
    case TubeSelection::Random: index = std::uniform_int_distribution<int>(0, tube_.count - 1)(rng_); break;
    }
    // The same cell for the copies (mirrored and wrapped), as for the dab.
    for (const DabCopy& c : DabCopies(x, y, doc_.Width(), doc_.Height()))
        PlaceAt(index, c.X(x, doc_.Width()), c.Y(y));
}

void TubeStroke::PlaceAt(int index, float x, float y)
{
    const PatternImage& cell = Cell(index);
    const std::vector<std::pair<int, int>>& spans = spans_[size_t(index)];
    // The cell is centred on the point and drawn over the layer.
    const int left = int(std::lround(x - cell.width / 2.f)), top = int(std::lround(y - cell.height / 2.f));
    const IRect box = IRect{left, top, left + cell.width, top + cell.height}.Intersect(area_);
    Layer& layer = doc_.Current();
    const int w = doc_.Width();
    const bool selection = doc_.HasSelection();
    for (int py = box.y0; py < box.y1; ++py) {
        // Only the row's visible pixels (a big round cell has wide transparent corners).
        const auto [s0, s1] = spans[size_t(py - top)];
        const int x0 = std::max(box.x0, left + s0), x1 = std::min(box.x1, left + s1);
        const Rgba* src = &cell.px[size_t(py - top) * cell.width - left];
        Rgba* dst = &layer.px[size_t(py) * w];
        for (int px = x0; px < x1; ++px) {
            Rgba s = src[px];
            if (tube_.mask)
                s = {color_.r, color_.g, color_.b, s.a};
            const uint8_t sel = selection ? doc_.SelectionAt(px, py) : uint8_t(255);
            Rgba& d = dst[px];
            // Fully covered: the blends below give the cell's own pixel exactly (keeping a locked alpha).
            if (s.a == 255 && sel == 255) {
                if (!layer.lockAlpha)
                    d = s;
                else if (d.a != 0)
                    d = {s.r, s.g, s.b, d.a};
                continue;
            }
            const float k = s.a / 255.f * (sel / 255.f);
            if (k <= 0)
                continue;
            if (layer.lockAlpha) {
                if (d.a == 0)
                    continue;
                auto ch = [k](uint8_t a, uint8_t b) { return uint8_t(std::lround(b + (a - b) * k)); };
                d = {ch(s.r, d.r), ch(s.g, d.g), ch(s.b, d.b), d.a};
                continue;
            }
            const float da = d.a / 255.f, oa = k + da * (1 - k);
            auto ch = [&](uint8_t a, uint8_t b) { return uint8_t(std::lround((a * k + b * da * (1 - k)) / oa)); };
            d = {ch(s.r, d.r), ch(s.g, d.g), ch(s.b, d.b), layer.background ? uint8_t(255) : uint8_t(std::lround(oa * 255))};
        }
    }
    changed_ = changed_.Union(box);
    doc_.Invalidate(box);
}

void TubeStroke::MoveTo(float x, float y, double time)
{
    lastX_ = x;
    lastY_ = y;
    lastTime_ = time;
    travelled_ = 0;
    gap_ = NextGap();
    Place(x, y, 0, -1, 0);
}

void TubeStroke::LineTo(float x, float y, double time)
{
    const float dx = x - lastX_, dy = y - lastY_;
    const float len = std::hypot(dx, dy);
    if (len <= 0)
        return;
    const float speed = time > lastTime_ ? float(len / (time - lastTime_)) : 0.f;
    // Walk the segment, placing a cell each time the gap is covered.
    float t = gap_ - travelled_;
    while (t <= len) {
        Place(lastX_ + dx * t / len, lastY_ + dy * t / len, dx / len, dy / len, speed);
        gap_ = NextGap();
        t += gap_;
    }
    travelled_ = len - (t - gap_);
    lastX_ = x;
    lastY_ = y;
    lastTime_ = time;
}

} // namespace pictur::doc
