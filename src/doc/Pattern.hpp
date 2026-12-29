// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Pattern styles: an image tiled over the document, as in Paint Shop Pro 7's Pattern style.
// Measured on PSP 7: the tile is anchored at the image's top-left corner; scaling enlarges with nearest
// neighbour and shrinks by averaging (exact at 50%); the angle turns the pattern clockwise.

#include "doc/PaintSource.hpp"

#include <vector>

namespace pictur::doc {

struct PatternImage {
    int width = 0, height = 0;
    std::vector<Rgba> px;
    bool Empty() const { return width <= 0 || height <= 0; }
};

// The pattern prepared for one document: scaled once, then sampled per pixel.
class PatternFill final : public PaintSource {
public:
    // scale: percent (10..250); angle: degrees clockwise; the rotation turns about the document's centre.
    PatternFill(const PatternImage& source, int scale, int angle, int docWidth, int docHeight);

    Rgba At(int x, int y) const override;
    bool Empty() const { return tile_.Empty(); }

private:
    Rgba TileAt(int x, int y) const;

    PatternImage tile_;
    bool rotated_ = false;
    float cos_ = 1, sin_ = 0, cx_ = 0, cy_ = 0;
};

// The pattern scaled to scale percent (nearest neighbour up, area average down).
PatternImage ScalePattern(const PatternImage& source, int scale);

} // namespace pictur::doc
