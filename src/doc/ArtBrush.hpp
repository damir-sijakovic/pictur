// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Art Brush: procedural brushes that build a stroke from many faint lines, dots or shapes instead of stamping a
// tip. Pictur's own versions of well-known generative-drawing ideas (as in Mr.doob's Harmony and similar canvas
// brushes): lines to nearby earlier points of the stroke (Sketchy, Shaded, Fur, Long Fur, Web), spring-driven
// followers (Ribbon), shapes along the path (Squares), scattered grains (Crayon, Spray), a bundle of tips (Ink) and a
// flat nib (Marker). Each mark is antialiased and laid over what is there, so overlaps build up.

#include "doc/Document.hpp"
#include "doc/PaintSource.hpp"
#include "doc/Texture.hpp"
#include "doc/Selection.hpp"

#include <array>
#include <memory>
#include <random>
#include <vector>

namespace pictur::doc {

enum class ArtBrushKind { Sketchy, Shaded, Fur, LongFur, Web, Ribbon, Squares, Crayon, Ink, Marker, Spray };
constexpr int kArtBrushKinds = 11;
const char* ArtBrushName(ArtBrushKind kind);

struct ArtBrushSettings {
    ArtBrushKind kind = ArtBrushKind::Sketchy;
    int size = 10;     // 1..100: how far marks reach and how wide they are (10 as the brushes were designed)
    int opacity = 100; // 1..100
    Rgba color{0, 0, 0, 255};
    Rgba fill{255, 255, 255, 255}; // Squares' inside (the other colour)
};

class ArtStroke {
public:
    ArtStroke(Document& doc, const ArtBrushSettings& settings);
    // A gradient or pattern instead of the colour (and for Squares' inside, instead of the fill colour); null keeps
    // the colour. 'noFill': the other style is the null style, so Squares are left empty.
    void SetSources(std::shared_ptr<const PaintSource> paint, std::shared_ptr<const PaintSource> fill, bool noFill)
    {
        source_ = std::move(paint);
        fillSource_ = std::move(fill);
        noFill_ = noFill;
    }
    // Paints through a texture (Textures swatch).
    void SetTexture(std::shared_ptr<const TextureMask> texture) { texture_ = std::move(texture); }
    void MoveTo(float x, float y);
    void LineTo(float x, float y);
    // Time passing with the button held: Ribbon's followers keep moving, Spray keeps spraying.
    void Tick(double seconds);
    IRect Changed() const { return changed_; }

private:
    // Marks, painted with their Mirror Edit and Wrap Around copies.
    void Line(float x0, float y0, float x1, float y1, float width, float alpha, Rgba color);
    void Dot(float x, float y, float radius, float alpha, Rgba color);
    void Quad(const std::array<PointF, 4>& corners, Rgba fill, Rgba edge, float alpha);
    void LineOnce(float x0, float y0, float x1, float y1, float width, float alpha, Rgba color);
    void Blend(int x, int y, float alpha, Rgba color, bool fill = false); // fill: Squares' inside
    float Rand() { return std::uniform_real_distribution<float>(0.f, 1.f)(rng_); }

    Document& doc_;
    ArtBrushSettings s_;
    std::shared_ptr<const PaintSource> source_, fillSource_;
    std::shared_ptr<const TextureMask> texture_;
    bool noFill_ = false;
    float scale_ = 1, alpha_ = 1;
    IRect area_, changed_, dirty_; // dirty_: changed since the canvas was last told
    void Flush(); // tells the document what changed (it redraws that)
    std::mt19937 rng_{20240611};
    std::vector<PointF> points_; // the stroke so far
    PointF last_{}, target_{};
    double sprayTime_ = 0;
    struct Follower {
        float x, y, vx = 0, vy = 0, ease;
    };
    std::vector<Follower> ribbon_;
    std::vector<PointF> inkTips_; // offsets of Ink's bundle
    // Marker: the most each pixel has been covered in this stroke (0..255); it is painted from the picture as it was
    // before the stroke, so the stroke does not darken where it overlaps itself.
    std::vector<uint8_t> cover_;
};

} // namespace pictur::doc
