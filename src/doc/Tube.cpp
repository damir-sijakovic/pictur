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
    const PatternImage& cell = Cell(index);
    // The cell is centred on the point and drawn over the layer.
    const int left = int(std::lround(x - cell.width / 2.f)), top = int(std::lround(y - cell.height / 2.f));
    const IRect box = IRect{left, top, left + cell.width, top + cell.height}.Intersect(area_);
    Layer& layer = doc_.Current();
    const int w = doc_.Width();
    for (int py = box.y0; py < box.y1; ++py)
        for (int px = box.x0; px < box.x1; ++px) {
            Rgba s = cell.px[size_t(py - top) * cell.width + (px - left)];
            if (tube_.mask)
                s = {color_.r, color_.g, color_.b, s.a};
            const float k = s.a / 255.f * (doc_.SelectionAt(px, py) / 255.f);
            if (k <= 0)
                continue;
            Rgba& d = layer.px[size_t(py) * w + px];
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
