// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "doc/EditOps.hpp"

#include "doc/Selection.hpp"

#include <algorithm>
#include <deque>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace pictur::doc {

namespace {

bool Close(Rgba a, Rgba b, int tolerance)
{
    const int t = tolerance * 255 / 200;
    return std::abs(a.r - b.r) <= t && std::abs(a.g - b.g) <= t && std::abs(a.b - b.b) <= t;
}

// Adds a floating layer above the current one holding px, selected by its alpha.
void AddFloating(Document& doc, std::vector<Rgba> px)
{
    if (doc.FloatingIndex() >= 0)
        doc.Defloat();
    const int index = doc.AddLayer("Floating Selection");
    Layer& l = doc.Layers()[size_t(index)];
    l.floating = true;
    l.px = std::move(px);
    Mask mask(l.px.size());
    for (size_t i = 0; i < mask.size(); ++i)
        mask[i] = l.px[i].a;
    doc.SetSelection(std::move(mask));
    doc.CaptureFloating(index);
    doc.Invalidate(doc.Bounds());
}

// Places clip pixels into a canvas-sized buffer at (ox, oy).
std::vector<Rgba> Place(const Document& doc, const ClipImage& clip, int ox, int oy)
{
    std::vector<Rgba> px(size_t(doc.Width()) * doc.Height(), Rgba{255, 255, 255, 0});
    for (int y = 0; y < clip.height; ++y)
        for (int x = 0; x < clip.width; ++x) {
            const int tx = ox + x, ty = oy + y;
            if (tx >= 0 && ty >= 0 && tx < doc.Width() && ty < doc.Height())
                px[size_t(ty) * doc.Width() + tx] = clip.px[size_t(y) * clip.width + x];
        }
    return px;
}

} // namespace

ClipImage CopySelection(Document& doc, bool merged)
{
    const IRect r = doc.EditArea();
    const std::vector<Rgba>& src = merged ? doc.Composite() : doc.Current().px;
    ClipImage clip{r.W(), r.H(), std::vector<Rgba>(size_t(r.W()) * r.H())};
    clip.x = r.x0;
    clip.y = r.y0;
    clip.hasOrigin = true;
    for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
            Rgba p = src[size_t(y) * doc.Width() + x];
            p.a = uint8_t(p.a * doc.SelectionAt(x, y) / 255);
            clip.px[size_t(y - r.y0) * r.W() + (x - r.x0)] = p;
        }
    return clip;
}

std::unique_ptr<Document> DocumentFromClip(const ClipImage& clip)
{
    bool opaque = std::all_of(clip.px.begin(), clip.px.end(), [](Rgba p) { return p.a == 255; });
    auto doc = std::make_unique<Document>(clip.width, clip.height, !opaque, 0xFFFFFF);
    doc->Current().px = clip.px;
    doc->Invalidate(doc->Bounds());
    return doc;
}

void PasteAsLayer(Document& doc, const ClipImage& clip, const std::string& name)
{
    const int index = doc.AddLayer(name);
    const int x = clip.hasOrigin ? clip.x : (doc.Width() - clip.width) / 2, y = clip.hasOrigin ? clip.y : (doc.Height() - clip.height) / 2;
    doc.Layers()[size_t(index)].px = Place(doc, clip, x, y);
    doc.Invalidate(doc.Bounds());
}

void PasteAsSelection(Document& doc, const ClipImage& clip, bool transparent, Rgba background, const PointF* at)
{
    ClipImage c = clip;
    if (transparent)
        for (Rgba& p : c.px)
            if (p.r == background.r && p.g == background.g && p.b == background.b)
                p.a = 0;
    const int x = at ? int(std::lround(at->x - float(c.width) / 2)) : (doc.Width() - c.width) / 2;
    const int y = at ? int(std::lround(at->y - float(c.height) / 2)) : (doc.Height() - c.height) / 2;
    // All of the clip floats, also what is outside the image (bigger than it, or placed over an edge).
    if (doc.FloatingIndex() >= 0)
        doc.Defloat();
    const int index = doc.AddLayer("Floating Selection");
    doc.Layers()[size_t(index)].floating = true;
    Mask mask(c.px.size());
    for (size_t i = 0; i < mask.size(); ++i)
        mask[i] = c.px[i].a;
    doc.SetFloatingContent(index, std::move(c.px), std::move(mask), c.width, c.height, x, y);
}

void PasteIntoSelection(Document& doc, const ClipImage& clip)
{
    const IRect r = doc.HasSelection() ? doc.SelectionBounds() : doc.Bounds();
    const std::vector<uint8_t> oldMask = doc.HasSelection() ? doc.SelectionMask() : std::vector<uint8_t>{};
    // Bilinear scale of the clip into the selection rectangle.
    std::vector<Rgba> px(size_t(doc.Width()) * doc.Height(), Rgba{255, 255, 255, 0});
    for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
            const float fx = (float(x - r.x0) + .5f) * float(clip.width) / float(r.W()) - .5f;
            const float fy = (float(y - r.y0) + .5f) * float(clip.height) / float(r.H()) - .5f;
            const int x0 = std::clamp(int(std::floor(fx)), 0, clip.width - 1), y0 = std::clamp(int(std::floor(fy)), 0, clip.height - 1);
            const int x1 = std::min(x0 + 1, clip.width - 1), y1 = std::min(y0 + 1, clip.height - 1);
            const float tx = std::clamp(fx - float(x0), 0.f, 1.f), ty = std::clamp(fy - float(y0), 0.f, 1.f);
            auto at = [&](int xx, int yy) { return clip.px[size_t(yy) * clip.width + xx]; };
            auto lerp = [&](auto get) {
                const float a = get(at(x0, y0)) * (1 - tx) + get(at(x1, y0)) * tx;
                const float b = get(at(x0, y1)) * (1 - tx) + get(at(x1, y1)) * tx;
                return uint8_t(std::lround(a * (1 - ty) + b * ty));
            };
            Rgba p{lerp([](Rgba c) { return float(c.r); }), lerp([](Rgba c) { return float(c.g); }), lerp([](Rgba c) { return float(c.b); }),
                lerp([](Rgba c) { return float(c.a); })};
            if (!oldMask.empty())
                p.a = uint8_t(p.a * oldMask[size_t(y) * doc.Width() + x] / 255);
            px[size_t(y) * doc.Width() + x] = p;
        }
    AddFloating(doc, std::move(px));
}

IRect RemoveMatte(Document& doc, bool white, bool inSelection)
{
    Layer& layer = doc.Current();
    const IRect area = inSelection ? doc.EditArea() : doc.Bounds();
    const bool selectionAlpha = inSelection && doc.HasSelection() && !layer.floating;
    const float matte = white ? 255.f : 0.f;
    IRect changed;
    for (int y = area.y0; y < area.y1; ++y)
        for (int x = area.x0; x < area.x1; ++x) {
            Rgba& p = layer.px[size_t(y) * doc.Width() + x];
            const int m = doc.SelectionAt(x, y);
            if (inSelection && m == 0)
                continue;
            const float a = p.a / 255.f * (selectionAlpha ? m / 255.f : 1.f);
            // Nothing there, or nothing mixed in.
            if (a <= 0 || a >= 1)
                continue;
            auto unmix = [&](uint8_t c) { return uint8_t(std::clamp(std::lround((c - (1 - a) * matte) / a), 0L, 255L)); };
            const Rgba q{unmix(p.r), unmix(p.g), unmix(p.b), p.a};
            if (q.r != p.r || q.g != p.g || q.b != p.b) {
                p = q;
                changed = changed.Union({x, y, x + 1, y + 1});
            }
        }
    doc.Invalidate(changed);
    return changed;
}

IRect Defringe(Document& doc, int width)
{
    if (!doc.HasSelection())
        return {};
    width = std::clamp(width, 1, 100);
    const int w = doc.Width(), h = doc.Height();
    const IRect r = doc.SelectionBounds();
    // How far in from the selection's edge each selected pixel is (in steps to any of its 8 neighbours), up to
    // width + 1; the image's own edge is not an edge of the selection.
    constexpr int kFar = 1 << 20;
    std::vector<int> depth(size_t(w) * h, 0);
    std::deque<std::pair<int, int>> queue;
    for (int y = r.y0; y < r.y1; ++y)
        for (int x = r.x0; x < r.x1; ++x) {
            if (doc.SelectionAt(x, y) < 128)
                continue;
            bool edge = false;
            for (int dy = -1; dy <= 1 && !edge; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx >= 0 && ny >= 0 && nx < w && ny < h && doc.SelectionAt(nx, ny) < 128) {
                        edge = true;
                        break;
                    }
                }
            depth[size_t(y) * w + x] = edge ? 1 : kFar;
            if (edge)
                queue.push_back({x, y});
        }
    while (!queue.empty()) {
        const auto [x, y] = queue.front();
        queue.pop_front();
        const int d = depth[size_t(y) * w + x];
        if (d > width)
            continue;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                    continue;
                int& n = depth[size_t(ny) * w + nx];
                if (n > d + 1) {
                    n = d + 1;
                    queue.push_back({nx, ny});
                }
            }
    }
    // From the innermost fringe outwards: each pixel the average colour of its neighbours further in (already
    // done), weighted by their alpha.
    Layer& layer = doc.Current();
    IRect changed;
    for (int d = width; d >= 1; --d)
        for (int y = r.y0; y < r.y1; ++y)
            for (int x = r.x0; x < r.x1; ++x) {
                if (depth[size_t(y) * w + x] != d)
                    continue;
                float sr = 0, sg = 0, sb = 0, sa = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h || depth[size_t(ny) * w + nx] <= d)
                            continue;
                        const Rgba q = layer.px[size_t(ny) * w + nx];
                        const float k = q.a / 255.f;
                        sr += q.r * k, sg += q.g * k, sb += q.b * k, sa += k;
                    }
                if (sa <= 0)
                    continue; // nothing further in (a thin part): left as it is
                Rgba& p = layer.px[size_t(y) * w + x];
                p = {uint8_t(std::lround(sr / sa)), uint8_t(std::lround(sg / sa)), uint8_t(std::lround(sb / sa)), p.a};
                changed = changed.Union({x, y, x + 1, y + 1});
            }
    doc.Invalidate(changed);
    return changed;
}

void InvertSelection(Document& doc)
{
    Mask m = doc.HasSelection() ? doc.SelectionMask() : Mask(size_t(doc.Width()) * doc.Height(), 0);
    for (uint8_t& v : m)
        v = uint8_t(255 - v);
    doc.SetSelection(std::move(m));
}

void GrowSelection(Document& doc, const std::vector<Rgba>& px, int tolerance)
{
    if (!doc.HasSelection())
        return;
    const int w = doc.Width(), h = doc.Height();
    Mask m = doc.SelectionMask();
    std::vector<std::pair<int, int>> stack;
    const IRect b = doc.SelectionBounds();
    for (int y = b.y0; y < b.y1; ++y)
        for (int x = b.x0; x < b.x1; ++x)
            if (m[size_t(y) * w + x] >= 128)
                stack.push_back({x, y});
    while (!stack.empty()) {
        auto [x, y] = stack.back();
        stack.pop_back();
        const Rgba c = px[size_t(y) * w + x];
        const int nx[4] = {x - 1, x + 1, x, x}, ny[4] = {y, y, y - 1, y + 1};
        for (int k = 0; k < 4; ++k) {
            if (nx[k] < 0 || ny[k] < 0 || nx[k] >= w || ny[k] >= h)
                continue;
            uint8_t& v = m[size_t(ny[k]) * w + nx[k]];
            if (v < 128 && Close(px[size_t(ny[k]) * w + nx[k]], c, tolerance)) {
                v = 255;
                stack.push_back({nx[k], ny[k]});
            }
        }
    }
    doc.SetSelection(std::move(m));
}

void SelectSimilar(Document& doc, const std::vector<Rgba>& px, int tolerance)
{
    if (!doc.HasSelection())
        return;
    // Colours in the selection, at 5 bits per channel.
    std::vector<bool> present(32 * 32 * 32, false);
    const IRect b = doc.SelectionBounds();
    const int w = doc.Width();
    for (int y = b.y0; y < b.y1; ++y)
        for (int x = b.x0; x < b.x1; ++x)
            if (doc.SelectionAt(x, y) >= 128) {
                const Rgba c = px[size_t(y) * w + x];
                present[size_t(c.r >> 3) << 10 | size_t(c.g >> 3) << 5 | size_t(c.b >> 3)] = true;
            }
    // Spread the colour set by the tolerance (in 5-bit steps): a box dilation, one channel axis at a time.
    const int t = std::clamp(tolerance * 32 / 200, 0, 31);
    std::vector<bool> near = present;
    for (int axis = 0; axis < 3 && t > 0; ++axis) {
        const int stride = axis == 0 ? 1 << 10 : axis == 1 ? 1 << 5 : 1;
        std::vector<bool> out(near.size(), false);
        for (size_t i = 0; i < near.size(); ++i) {
            if (!near[i])
                continue;
            const int v = int(i / size_t(stride)) % 32;
            for (int d = std::max(0, v - t); d <= std::min(31, v + t); ++d)
                out[i + size_t(d - v) * size_t(stride)] = true;
        }
        near = std::move(out);
    }
    Mask m(px.size());
    for (size_t i = 0; i < px.size(); ++i)
        m[i] = near[size_t(px[i].r >> 3) << 10 | size_t(px[i].g >> 3) << 5 | size_t(px[i].b >> 3)] ? 255 : 0;
    doc.SetSelection(std::move(m));
}

} // namespace pictur::doc
