// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > 3D Effects > Perspective Shadow: the shape (the selection, or the layer's own pixels) casts a shadow. Its
// box is mapped onto a four-cornered shape (a projective transform, Heckbert 1989): kept a rectangle it is a drop
// shadow under a hovering object; with its top corners pulled back it lies on the floor behind the object, pulled
// below the base it becomes a reflection. The shadow blurs more and fades towards its far end; it can take the
// shape's own colours (a reflection) instead of one colour. Pictur's own.

#include "doc/Deform.hpp"
#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct PerspectiveShadowSettings {
    int mode = 1;      // 0 drop shadow (the box stays a rectangle), 1 perspective
    Quad quad{};       // where the shape's box goes (image pixels): top-left, top-right, bottom-right, bottom-left
    int direction = 135, distance = 0; // the whole shadow moved (degrees clockwise from the top, pixels)
    int opacity = 60;          // 0..100
    int blur = 3;              // pixels, everywhere
    int perspectiveBlur = 12;  // pixels more at the far end (Perspective)
    int fadeOut = 60;          // 0..100: how much fainter the far end is (Perspective)
    Rgba color{0, 0, 0, 255};
    bool reflect = false;      // the shape's own colours instead of 'color'
    bool keepShape = true;     // the shape stays on top of its shadow
};

// The shape's box: the pixels where 'shape' is set.
IRect ShapeBox(const std::vector<uint8_t>& shape, int width, int height);
// A mode's starting box for the shadow: drop: the shape's box; perspective: lying on the floor behind it.
Quad DefaultShadowQuad(const IRect& box, int mode);

// Pictur's ready-made shadows; the box comes from the shape's box.
constexpr int kShadowPresets = 9;
const char* ShadowPresetName(int index);
PerspectiveShadowSettings ShadowPreset(int index, const IRect& box);

// On a buffer: 'shape' (255 inside) casts the shadow.
void PerspectiveShadow(std::vector<Rgba>& px, int width, int height, const std::vector<uint8_t>& shape, const PerspectiveShadowSettings& s);
// On the current layer: the selection as the shape (else the layer's pixels).
IRect PerspectiveShadowLayer(Document& doc, const std::vector<Rgba>& original, const PerspectiveShadowSettings& s);
// The shape a layer effect works on: the selection, else the layer's pixels' alpha.
std::vector<uint8_t> EffectShape(const Document& doc, const std::vector<Rgba>& px);

} // namespace pictur::doc
