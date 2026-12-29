// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Custom NanoVG painters for elements with a paint="..." attribute.

struct NVGcontext;

namespace pictur {

class NvgRenderer;
struct Rect;

// Registers: hsl-field, checker, ruler-h, ruler-v, ruler-corner, no-color, brush-preview,
// opacity-ramp, layer-raster, swatch.
void RegisterPainters(NvgRenderer& renderer);
// A ruler: white with ticks and labels; offset is where image pixel 0 lies along it, length the image's size.
void DrawRuler(NVGcontext* vg, const Rect& r, bool horizontal, float offset, float length, float zoom);

// Fills a rectangle with the grey/white transparency checkerboard (cell = square size in pixels),
// as one textured quad. The pattern is anchored at (originX, originY).
// The transparency checkerboard: square size (screen pixels) and its two colours. Starts from pictur.conf's
// [canvas] checker_*; File > Preferences > Transparency changes it (call CheckerChanged after).
struct CheckerSettings {
    int size = 8;
    unsigned light = 0xFFFFFF, dark = 0xC0C0C0;
    // How much the wire pattern around images shows through the colour scheme's ruler background, 0..100.
    int wireOpacity = 50;
    // The app background (the workspace behind the image windows): diagonal stripes in two colours (64 pixels
    // wide, at 30 degrees), or plain.
    bool stripes = false;
    unsigned stripe1 = 0x666666, stripe2 = 0x555555;
};
CheckerSettings& Checker();
void CheckerChanged();
// The checker in given colours (previews of other settings).
void FillCheckerColors(NVGcontext* vg, float x, float y, float w, float h, float cell, float originX, float originY, unsigned light,
    unsigned dark);
void FillChecker(NVGcontext* vg, float x, float y, float w, float h, float cell, float originX, float originY);
// Diagonal stripes, 'width' wide in each colour, tilted 'degrees' (clockwise from vertical), from an origin.
void FillStripes(NVGcontext* vg, float x, float y, float w, float h, float originX, float originY, unsigned c1, unsigned c2,
    float width = 64, float degrees = 30);

// Colour of the PSP colour field at (u, v) in [0,1]: hue runs top to bottom, lightness left to right.
void HslFieldColor(float u, float v, unsigned char rgb[3]);

} // namespace pictur
