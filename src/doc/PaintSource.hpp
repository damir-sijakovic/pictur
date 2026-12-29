// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// What a painting tool paints with when the style is not a solid colour (pattern, gradient):
// a colour for every image pixel.

#include "doc/Document.hpp"

namespace pictur::doc {

class PaintSource {
public:
    virtual ~PaintSource() = default;
    virtual Rgba At(int x, int y) const = 0;
};

} // namespace pictur::doc
