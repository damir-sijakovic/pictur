# NanoVGX2

NanoVGX2 is a fork of [NanoVG](https://github.com/memononen/nanovg) by Mikko Mononen, for
NanoVG's OpenGL backends. It adds:

- **Multi-stop gradients:** linear, elliptical radial and conic.
- **Clipping to any path,** anti-aliased, like the HTML canvas `clip()`.
- **Layers** with group opacity, **blur** and **drop shadows** for any shape.
- **Three ways to draw a font:** the glyph atlas, **subpixel (LCD) text** and **Slug** outline
  rendering, chosen per font.
- **Bitmap fonts,** with a built-in 3x5 pixel font.
- **Text contrast,** to make text bolder or thinner.
- **A grayscale mode.**
- **Fixes:** memory leaks in failure paths, and FreeType kerning.

It continues NanoVGX, and its sources keep the `nanovgx` file names. New code is marked with
`NanoVGX` or `NanoVGX2` comments.

This is an **altered version** of NanoVG, as required by the zlib license. See
[LICENSE.txt](LICENSE.txt) for the original license, which still applies.

![NanoVGX gradients](example/screenshot-gradients.png)

![NanoVGX2 clipping, layers and shadows](example/screenshot-effects.png)

## Changes from NanoVG

All of NanoVG's existing API is unchanged. Existing code compiles as before.

### Multi-stop gradients

- New gradient paints with any number of colour stops:
  - `nvgLinearGradientStops` for linear gradients.
  - `nvgRadialGradientStops` for radial gradients, which can be elliptical.
  - `nvgConicGradient` for conic (sweep) gradients.
- Gradients are evaluated per pixel in the fragment shader, so they stay sharp at any size.
  Hard colour stops stay sharp too.
- Optional CSS-style colour hints (the position where two colours mix 50/50), and a repeat flag
  for `repeating-*-gradient` style patterns.
- Colours are interpolated in premultiplied sRGB, which is what CSS does, so fading to
  transparent doesn't produce dark fringes.
- The new paints work everywhere a NanoVG paint works:
  - fills (`nvgFillPaint`)
  - strokes (`nvgStrokePaint`)
  - text
  - transforms (rotating or scaling the canvas moves the gradient with the shape)
  - `nvgGlobalAlpha`
- Gradients with more stops than the shader handles (`NVG_MAX_GRADIENT_STOPS`, 16 by default)
  are baked into a cached colour lookup texture (1024 px wide). The gradient position is still
  computed per pixel.

### Clipping

`nvgClip(vg)` clips all later drawing to the current path, intersected with the clip that is
already set, like the HTML canvas `clip()`. Rounded panels, circular avatars and scroll views
that clip their content all work, at any transform.

```c
nvgSave(vg);
nvgBeginPath(vg);
nvgRoundedRect(vg, x, y, w, h, 12);
nvgClip(vg);              // the path is not drawn
drawScrollContent(vg);
nvgRestore(vg);           // back to the previous clip
```

- **Anti-aliased edges.** The GL back-end keeps a clip mask: an offscreen texture the size of
  the viewport. Each clip path is drawn into it with NanoVG's own fill (stencil winding plus
  anti-aliased fringe), and every draw is multiplied by the mask.
- **State.** The clip is saved and restored by `nvgSave` and `nvgRestore`, and `nvgResetClip`
  removes it. It combines with `nvgScissor`.
- **Nonzero fill rule,** like `nvgFill`. Mark holes with `nvgPathWinding(vg, NVG_HOLE)` as
  usual.
- **Cost.** One offscreen pass per clip change. Nested clips only add the new path; going back
  with `nvgRestore` rebuilds the mask from the saved clip paths. Drawing is unchanged when no
  clip is set.
- **Fallback.** On GL2, GLES2 and back-ends without clip support, `nvgClip` narrows the scissor
  to the path's bounding box instead.

### Layers, blur and drop shadows

Drawing between `nvgBeginLayer` and `nvgEndLayer` goes to an offscreen layer, which is then
composited once with an effect: opacity, blur and a drop shadow.

```c
// Group opacity: the panel fades as one, its overlapping parts don't show through.
NVGlayerEffect fade = nvgLayerEffect(0.5f);
nvgBeginLayer(vg, &fade);
drawPanel(vg);
nvgEndLayer(vg);

// A drop shadow for any shape, including text and clipped content.
NVGlayerEffect shadow = nvgLayerShadow(nvgRGBA(0, 0, 0, 110), 24, 0, 8);  // blur, offset x, y
nvgBeginLayer(vg, &shadow);
drawCard(vg);
nvgEndLayer(vg);

// Blur everything in the layer (standard deviation in pixels).
NVGlayerEffect blur = nvgLayerEffect(1.0f);
blur.blur = 6.0f;
```

- **Effects.** Opacity applies to the layer as a whole. The shadow is the layer's alpha in a
  colour, blurred like CSS `box-shadow` (blur radius, so sigma = radius/2) and offset. The blur
  is a Gaussian, applied in two separable passes.
- **Units.** Blur and offsets are in window pixels and are not affected by the transform.
- **State.** `nvgBeginLayer` saves the state and `nvgEndLayer` restores it. The layer is
  composited with the composite operation, clip and global alpha in effect after the restore.
- **Nesting.** Layers nest up to 8 deep; deeper layers draw directly. Layers still open at
  `nvgEndFrame` are closed there.
- **Cost.** Only the area that was drawn, plus the blur and shadow margins, is composited and
  blurred. Each nesting level keeps a viewport-sized texture and stencil buffer (about 8 MB each
  at 1920x1080), created on first use and kept for later frames.
- **LCD text** inside a layer is drawn in grayscale, because its colour subpixels would land in
  a transparent buffer, not on their final background.
- **Fallback.** On back-ends without layer support, opacity is applied to each shape instead,
  and blur and shadows are skipped.

The [effects example](#examples) draws all of this; the whole sheet takes 1.7 ms per frame on
an integrated AMD GPU (Renoir).

### Bitmap fonts

`nvgCreateFontBitmap` adds a pixel font that works like any other NanoVG font: `nvgText`,
`nvgTextBox`, `nvgTextBounds`, alignment, fallback fonts, paints and transforms all work with it.
Pass `NULL` for the built-in 3x5 font (ASCII 32-90, lowercase drawn as uppercase), or describe
your own font with up to 8 pixels per row.

- The font size is the line height in font pixels. For the built-in font that is 6, so
  `nvgFontSize(vg, 6)` draws one screen pixel per font pixel, and 12, 18, 24... draw 2x, 3x, 4x.
- Whole multiples are pixel-exact, with no blur. Other sizes are anti-aliased evenly.
- Glyphs go into the normal font atlas, so there is no extra draw call or texture.

```c
int tiny = nvgCreateFontBitmap(vg, "tiny", NULL);
nvgFontFaceId(vg, tiny);
nvgFontSize(vg, 12);                 // 2x
nvgFillColor(vg, nvgRGB(255, 255, 255));
nvgText(vg, 10, 20, "INSPECTOR", NULL);
```

### Font modes

Every font is drawn one of three ways, chosen with `nvgSetFontMode` or `nvgCreateFontMode`.
Fonts that are never given a mode stay in atlas mode, exactly as in NanoVG.

| Mode | Best for | Positions | Back-ends |
|---|---|---|---|
| `NVG_FONT_ATLAS` (default) | General use, any back-end | Whole pixels | All |
| `NVG_FONT_LCD` | Small UI text on normal-DPI LCD screens | Subpixel | Colour: GL 3.3+, GLES3 + extension. Grayscale: GL2, GLES2 |
| `NVG_FONT_SLUG` | Large, rotated, scaled or animated text | Exact | GL3, GLES3; others use the atlas |

A mode also changes how text is measured, so set it right after creating the font. Mixing
modes is normal: for example LCD for labels and Slug for headings. For the crispest small text,
use LCD with the FreeType build (`nanovgx2_freetype`), which adds vertical hinting.

### Slug text

A font can be drawn with [Slug](https://jcgt.org/published/0006/02/02/), Eric Lengyel's
algorithm that computes glyph coverage per pixel from the glyph outline, instead of from a
glyph bitmap in the atlas:

```c
int title = nvgCreateFontMode(vg, "title", "Roboto-Bold.ttf", NVG_FONT_SLUG);
// or, for a font that already exists: nvgSetFontMode(vg, font, NVG_FONT_SLUG);
```

Everything else is unchanged: `nvgText`, `nvgTextBox`, measuring, alignment, fallback fonts,
gradient paints, `nvgGlobalAlpha` and scissoring all work with Slug fonts.

- **Sharp under any transform.** Rotated, skewed and scaled text is drawn from the outline at
  its final size, while atlas glyphs are resampled bitmaps and go soft.
- **Exact positions.** Glyph advances and kerning keep their fractions instead of being
  rounded to whole pixels, and text measures the same way.
- **No atlas.** Each glyph's curves are stored once, whatever sizes it is drawn at, in two
  textures shared by all Slug fonts. There is no atlas to fill up or reset.
- **No hinting.** Very small text (about 9-12 px on a normal-DPI screen) is softer than hinted
  text from `nanovgx2_freetype`. Use LCD or the atlas for that, and Slug for larger or
  transformed text. Bitmap fonts can use Slug too, which keeps them blocky when rotated.
- **Back-ends.** The GL3 and GLES3 back-ends draw Slug text. On GL2 and GLES2, and in any
  back-end without the two Slug callbacks, Slug fonts are drawn with the atlas instead.
- **Cost.** More shader work per pixel than an atlas lookup. The font comparison sheet (see
  [Examples](#examples)) takes 1.7 ms per frame with Slug and 0.9 ms with the atlas on an
  integrated AMD GPU (Renoir).

How it fits together:

- `fontstash.h` gets each glyph's outline as quadratic curves from stb_truetype or FreeType.
  Cubic (CFF) curves are split into quadratics, and bitmap glyphs become one square per pixel.
- `nanovgx.c` builds the Slug curve and band data the first time a glyph is drawn, and emits one
  quad per glyph. The quad is widened by half a device pixel on the CPU, which is exact because
  NanoVG transforms are 2D affine.
- `nanovgx_gl.h` draws the quads with a second shader program, ported from Lengyel's reference
  pixel shader. Coverage is multiplied by the paint, so it reuses NanoVG's paint uniforms.

### LCD text

`NVG_FONT_LCD` draws ClearType-style subpixel text: each glyph keeps separate red, green and
blue coverage, which gives small text about three times the horizontal resolution on a normal
RGB-stripe LCD.

```c
int ui = nvgCreateFontMode(vg, "ui", "Roboto-Regular.ttf", NVG_FONT_LCD);
```

- **Any background.** Each colour channel is blended separately with dual-source blending, so
  LCD text works over images, gradients and translucent shapes. There is no background colour to
  pass, unlike ClearType forks that blend against a known solid colour.
- **Rendering.** `nanovgx2_freetype` uses FreeType's LCD mode with light hinting, which only
  snaps vertically. This is the crispest small text NanoVGX2 can draw. The stb_truetype build
  renders glyphs at 3x horizontal resolution and applies the same 5-tap filter FreeType uses by
  default, `[8 77 86 77 8]/256`.
- **Subpixel positioning.** Glyphs keep fractional advances and kerning, so letter spacing is
  even instead of snapping each glyph to a whole pixel. The quad stays on whole pixels and its
  texture coordinates move by the fraction, three texels per pixel, so linear filtering
  interpolates between subpixels (Rougier, JCGT 2013). No shifted copies are cached.
- **Glyphs** sit in the normal font atlas, three texels per pixel, so they take three times the
  atlas space of grayscale glyphs.
- **Falls back to grayscale** (the same glyphs, averaged) when the text is rotated, skewed,
  mirrored or unevenly scaled, when the composite operation is not `NVG_SOURCE_OVER`, and on
  back-ends without dual-source blending. Font blur is ignored.
- **Back-ends.** Dual-source blending needs GL 3.3+ (or `GL_ARB_blend_func_extended`), or GLES3
  with `GL_EXT_blend_func_extended`. GL2 and GLES2 draw LCD fonts in grayscale. A back-end
  without the `renderTrianglesLCD` callback keeps LCD fonts in atlas mode.
- **Limits.** Only the common RGB stripe order is supported, not BGR or vertical panels, and
  there is no gamma correction. Subpixel text makes little difference on HiDPI screens, and
  can show colour fringes on OLED panels with other subpixel layouts.

### Text contrast

`nvgTextContrast(vg, amount)` makes text bolder (positive) or thinner (negative) by adjusting
anti-aliased coverage. It works for every font mode, is part of the state saved by `nvgSave`,
and defaults to 0 (no change). Useful values are about -0.5 to 0.5; a little positive contrast
helps light text on dark backgrounds.

```c
nvgSave(vg);
nvgTextContrast(vg, 0.2f);   // slightly bolder
nvgText(vg, x, y, "Light text on a dark panel", NULL);
nvgRestore(vg);
```

The formula is the linear "coverage adjustment" from
[Stephan Soller's subpixel text article](https://arkanis.de/weblog/2023-08-14-simple-good-quality-subpixel-text-rendering-in-opengl-with-stb-truetype-and-dual-source-blending/):
with `a >= 0`, coverage `c` becomes `min(c*(1+a), 1)`, and with `a < 0` it becomes
`max(1 - (1-c)*(1-a), 0)`.

### Grayscale mode

`nvglSetGrayscale(ctx, enabled)` in the GL backend turns all drawing grayscale, images
included, by converting each final pixel colour to luminance in the shader. When it's off, the
only cost is one uniform check per pixel. It takes effect from the next frame.

### Leak fixes

These leaks are all in failure paths:

- `fontstash.h`: four `x = realloc(x, ...)` calls lost the old block (and then dereferenced
  NULL) when `realloc` failed.
- `fonsAddFontMem`: font data handed over with `freeData=1` (as `nvgCreateFont` does) leaked if
  allocating the font slot failed.
- `glnvg__createShader`: the GL program and shader objects leaked when compiling or linking
  failed.
- `nvgCreateInternal`: the GL backend leaked if the context itself couldn't be allocated. It's
  now freed the same way as on every other failure.
- `nvg__allocTextAtlas`: if creating a new font atlas texture failed, it switched to the missing
  atlas anyway, and `nvgEndFrame` then never cleaned up the atlases again.

Each fix is marked with a `NanoVGX` comment in the source. The two well-known upstream leaks
were already fixed in the NanoVG version this fork is based on: font images leaking in
`nvgEndFrame` (PR #626) and buffers not freed in `glnvg__renderDelete` (PR #115).

### FreeType kerning fix

With `FONS_USE_FREETYPE`, NanoVG's fontstash applied almost no kerning:

- `FT_Get_Kerning(FT_KERNING_DEFAULT)` returns pixels at whatever size FreeType last rendered,
  rounded to whole pixels, and fontstash then scaled that again from font units to pixels.
- `FT_Get_Kerning` only reads the old `kern` table. Many fonts, Roboto Regular among them, only
  have kerning in GPOS.

The FreeType build now reads kerning with stb_truetype, which handles both tables (compiled
`static`, for kerning only), and falls back to `FT_KERNING_UNSCALED`. Text now has the same
spacing in both builds.

## Using it

NanoVGX2 is a drop-in replacement for NanoVG. You can include either the new header names or
the old ones:

```c
#include "nanovgx.h"          // or "nanovg.h"
#define NANOVG_GLES3_IMPLEMENTATION
#include "nanovgx_gl.h"       // or "nanovg_gl.h"
```

Build `src/nanovgx.c` along with your code. With CMake, add the folder as a subdirectory and
link the `nanovgx2` target:

```cmake
add_subdirectory(path/to/nanovgx2)
target_link_libraries(myapp PRIVATE nanovgx2)
```

`nanovgx2` renders TrueType fonts with the bundled stb_truetype. If FreeType is installed, CMake
also builds `nanovgx2_freetype`, which renders them with FreeType and light autohinting. Small
text is usually crisper that way. Outside CMake, define `FONS_USE_FREETYPE` and link FreeType.

## API

```c
typedef struct NVGcolorStop {
	float offset;    // position along the gradient, normally 0..1
	NVGcolor color;
	float hint;      // optional colour hint between this stop and the next; 0 = none
} NVGcolorStop;

enum NVGgradientFlags {
	NVG_GRADIENT_REPEAT = 1<<0,   // repeat the span from the first to the last stop
};

// Offset 0 at (sx,sy), offset 1 at (ex,ey).
NVGpaint nvgLinearGradientStops(NVGcontext* ctx, float sx, float sy, float ex, float ey,
                                const NVGcolorStop* stops, int nstops, int flags);

// Offset 0 at the centre, offset 1 on the ellipse with radii (rx,ry).
NVGpaint nvgRadialGradientStops(NVGcontext* ctx, float cx, float cy, float rx, float ry,
                                const NVGcolorStop* stops, int nstops, int flags);

// Offset 0 at 'angle' (radians, 0 = +x axis); offsets go clockwise; 1 = one full turn.
NVGpaint nvgConicGradient(NVGcontext* ctx, float cx, float cy, float angle,
                          const NVGcolorStop* stops, int nstops, int flags);
```

Stops must be sorted by offset. If two stops share an offset, the colour changes sharply there
(a hard stop).

From `nanovgx_gl.h`:

```c
// Draw everything in grayscale (luminance), images included. Takes effect from the next frame.
void nvglSetGrayscale(NVGcontext* ctx, int enabled);
```

Bitmap fonts:

```c
enum NVGbitmapFontFlags {
	NVG_BITMAP_UPPERCASE = 1<<0,  // draw a-z with the A-Z glyphs when the font has no lowercase
};

typedef struct NVGbitmapFont {
	int width, height;          // glyph cell size (width <= 8)
	int advance;                // horizontal advance per glyph
	int ascent, descent;        // above and below the baseline; descent <= 0
	int firstChar, numChars;    // codepoints covered by 'rows'
	int flags;                  // NVGbitmapFontFlags
	const unsigned char* rows;  // numChars*height bytes, MSB = leftmost pixel; copied
} NVGbitmapFont;

// NULL = the built-in 3x5 font. Returns the font handle, or -1.
int nvgCreateFontBitmap(NVGcontext* ctx, const char* name, const NVGbitmapFont* font);
```

Font modes:

```c
enum NVGfontMode {
	NVG_FONT_ATLAS = 0,   // glyph bitmaps in the atlas (default)
	NVG_FONT_LCD   = 1,   // subpixel (ClearType-style) glyphs in the atlas
	NVG_FONT_SLUG  = 2,   // Slug: outlines evaluated per pixel
};

// Set the mode right after creating the font: it also changes how text is measured.
// Returns 0 if the font does not exist. NVG_FONT_LCD stays NVG_FONT_ATLAS on a back-end
// without LCD support; NVG_FONT_SLUG falls back to the atlas when drawing instead.
int nvgSetFontMode(NVGcontext* ctx, int font, int mode);
int nvgFontMode(NVGcontext* ctx, int font);
int nvgCreateFontMode(NVGcontext* ctx, const char* name, const char* filename, int mode);
int nvgCreateFontMemMode(NVGcontext* ctx, const char* name, unsigned char* data, int ndata,
                         int freeData, int mode);
```

Clipping and layers:

```c
void nvgClip(NVGcontext* ctx);        // clip to the current path (intersects)
void nvgResetClip(NVGcontext* ctx);

typedef struct NVGlayerEffect {
	float opacity;                       // whole-layer opacity, 0..1
	float blur;                          // Gaussian blur, standard deviation in pixels; 0 = none
	NVGcolor shadowColor;                // drop shadow from the layer's alpha; transparent = none
	float shadowBlur;                    // shadow blur radius in pixels (CSS box-shadow)
	float shadowOffsetX, shadowOffsetY;  // shadow offset in pixels
} NVGlayerEffect;

NVGlayerEffect nvgLayerEffect(float opacity);
NVGlayerEffect nvgLayerShadow(NVGcolor color, float blur, float offsetX, float offsetY);
void nvgBeginLayer(NVGcontext* ctx, const NVGlayerEffect* effect);   // NULL = opacity 1
void nvgEndLayer(NVGcontext* ctx);
```

Text style:

```c
// Coverage adjustment for the current text style: > 0 bolder, < 0 thinner, 0 = off (default).
void nvgTextContrast(NVGcontext* ctx, float amount);
```

Example:

```c
NVGcolorStop stops[3] = {
	{ 0.0f, nvgRGB(59, 91, 219) },
	{ 0.5f, nvgRGB(112, 72, 232) },
	{ 1.0f, nvgRGB(194, 37, 92) },
};
nvgBeginPath(vg);
nvgRoundedRect(vg, 10, 10, 300, 80, 12);
nvgFillPaint(vg, nvgLinearGradientStops(vg, 10, 0, 310, 0, stops, 3, 0));
nvgFill(vg);
```

### Converting from CSS

| CSS | NanoVGX2 |
|---|---|
| `linear-gradient(...)` | `nvgLinearGradientStops` from the start point to the end point of the gradient line. |
| `radial-gradient(ellipse rx ry at cx cy, ...)` | `nvgRadialGradientStops(ctx, cx, cy, rx, ry, ...)` |
| `conic-gradient(from A at cx cy, ...)` | `nvgConicGradient(ctx, cx, cy, nvgDegToRad(A) - NVG_PI/2, ...)` |
| `repeating-*-gradient(...)` | Same function, with `NVG_GRADIENT_REPEAT`. |
| Colour hint `red, 30%, blue` | `stops[i].hint = 0.3f` on the `red` stop. |

### Slug in other back-ends

A back-end supports Slug fonts by filling in two optional `NVGparams` callbacks. Back-ends that
leave them `NULL` keep working and draw Slug fonts with the atlas.

```c
// Curve texture: RGBA float (4 floats per texel). Band texture: RG uint16.
// Both are NVG_SLUG_TEXTURE_WIDTH (2048) texels wide; rows from the dirty row on changed.
// Return 0 if the back-end cannot draw Slug text.
int (*renderSlugUpdate)(void* uptr, const float* curves, int curveRows, int curveDirtyRow,
                        const unsigned short* bands, int bandRows, int bandDirtyRow);
// Glyph triangles (NVGslugVertex), shaded as coverage times the paint, like atlas text.
void (*renderSlugTriangles)(void* uptr, NVGpaint* paint, NVGcompositeOperationState op,
                            NVGscissor* scissor, const NVGslugVertex* verts, int nverts);
```

The pixel shader is the `SLUG` part of the fragment shader in `nanovgx_gl.h`.

### LCD in other back-ends

LCD fonts need one more optional callback. Without it, `nvgSetFontMode` keeps the font in
atlas mode.

```c
// Atlas text whose atlas holds R, G, B coverage in three texels per pixel.
// subpixel = 0: draw the average coverage (grayscale).
// subpixel = 1: per-channel blending is allowed (unrotated text, NVG_SOURCE_OVER).
void (*renderTrianglesLCD)(void* uptr, NVGpaint* paint, NVGcompositeOperationState op,
                           NVGscissor* scissor, const NVGvertex* verts, int nverts,
                           float fringe, int subpixel);
```

In `nanovgx_gl.h` this is shader type 6: three atlas samples one texel apart, a second
fragment output with the per-channel coverage, and the blend function
`(GL_ONE, GL_ONE_MINUS_SRC1_COLOR)`. Subpixel positioning needs nothing from the back-end: it is
done in the texture coordinates of the glyph quads.

### Clipping and layers in other back-ends

Three more optional callbacks. Without them, clipping falls back to the scissor and layers to
per-shape opacity.

```c
// Intersect the clip with a filled path (the geometry nvgFill would get), or turn clipping
// off when paths is NULL. Return 0 if the back-end cannot clip.
int (*renderClip)(void* uptr, const NVGpath* paths, int npaths, float fringe);
// Start drawing into a new layer; return 0 if not possible.
int (*renderLayerBegin)(void* uptr);
// Composite the layer with the effect and opacity 'alpha', within bounds
// (minx, miny, maxx, maxy in window pixels, including blur and shadow).
void (*renderLayerEnd)(void* uptr, const NVGlayerEffect* effect, float alpha,
                       NVGcompositeOperationState op, const float* bounds);
```

The core keeps the clip paths, so `renderClip` is called again with the right paths whenever
the clip changes back after `nvgRestore`.

### OpenGL state

NanoVG's GL back-end sets the state it needs in `nvgEndFrame` (see NanoVG's notes on the state
it touches). NanoVGX2 adds:

- **Framebuffer and viewport.** With clipping or layers, `nvgEndFrame` draws into its own
  framebuffers, and then binds your framebuffer again and restores your viewport. It reads both
  with `glGetIntegerv` at the start of the flush, so drawing into your own framebuffer, or into
  part of one through `glViewport`, works. The tests check this.
- **Texture units.** Unit 3 holds the clip mask, and units 1 and 2 the Slug data, during the
  flush. All three are left unbound afterwards.
- **Clear colour and clear stencil value** are changed when layers or clipping are used.
- **Dual-source blending** (for LCD text) needs one colour buffer bound at a time. Tell the
  project if you draw NanoVG into several colour buffers at once.

### Text contrast in other back-ends

Text draws (`renderTriangles`, `renderTrianglesLCD`, `renderSlugTriangles`) get the amount in
`NVGpaint.textContrast`. A back-end that ignores it draws text unadjusted.

## Limits

- **Text:** text supports up to `NVG_MAX_GRADIENT_STOPS` stops. Text drawn with a gradient
  that has more stops is drawn in a single colour.
- **Interpolation modes:** only the CSS default (premultiplied sRGB) is supported. CSS
  `in oklab` / `in hsl` interpolation isn't.
- **Uniform memory:** each stop costs two vec4 fragment uniforms, so the shader needs
  `12 + 2*NVG_MAX_GRADIENT_STOPS` uniform vectors (44 by default). Desktop GL and GLES3 have
  plenty. On old GLES2 hardware with very few uniforms, compile with a smaller value, for
  example `-DNVG_MAX_GRADIENT_STOPS=8`. Gradients with more stops than that use the lookup
  texture automatically.
- **Lookup texture cache:** up to 64 lookup textures are cached. One that hasn't been drawn
  for 60 frames is freed.
- **Slug glyph data:** a glyph's band data has to fit in one texture row (2048 texels), which
  only very complex glyphs exceed; such a glyph is not drawn.
- **Font blur** (`nvgFontBlur`) works in atlas mode only. LCD and Slug fonts ignore it.
- **Clipping and layers** need the GL3 or GLES3 back-end; GL2 and GLES2 use the fallbacks.
  Layers nest up to 8 deep. Blur is limited to a standard deviation of about 42 device pixels
  (128 taps each way).
- **LCD text:** RGB stripe order only, no gamma correction, and three times the atlas space of
  grayscale glyphs.

## Examples

The examples use OpenGL ES 3 through GLFW:

```sh
cmake -S . -B build && cmake --build build
./build/example_gradients                # animated window
./build/example_gradients --png out.png  # render one frame to a PNG and exit
./build/example_effects                  # clipping, layers, blur and shadows
./build/example_effects --png compare/effects.png
```

`example/example_fonts.c` draws a font comparison sheet:

- the bitmap font at four sizes, with the boxes `nvgTextBounds` reports, plus gradient and
  rotated bitmap text;
- rotated, skewed and scaled text;
- the same line at `nvgTextContrast` -0.3, 0 and +0.3;
- Roboto Light, Regular, Medium and Bold from 9 to 16 px, on a light and a dark background.

It is built twice, once per font renderer, and `--slug` and `--lcd` switch every font to Slug
or LCD, so the sheets can be compared. It loads the Roboto files from the project folder.

```sh
./build/example_fonts                --png compare/fonts_stb.png          --zoom 3
./build/example_fonts_freetype       --png compare/fonts_freetype.png     --zoom 3
./build/example_fonts --slug         --png compare/fonts_slug.png         --zoom 3
./build/example_fonts --lcd          --png compare/fonts_lcd_stb.png      --zoom 3
./build/example_fonts_freetype --lcd --png compare/fonts_lcd_freetype.png --zoom 3
```

`--zoom 3` also writes a copy scaled up 3x without filtering (`*_x3.png`), for checking single
pixels. `compare/fonts_lcd_*_snapped.png` are LCD sheets from before subpixel positioning, kept
for comparison.

## Testing

```sh
cmake -S . -B build && cmake --build build
ctest --test-dir build --output-on-failure
```

| Test | What it checks | Needs |
|---|---|---|
| `core` | Clip and layer logic with a fake back-end: the scissor and per-shape-opacity fallbacks, which clip commands a back-end receives across `nvgSave`/`nvgRestore`, layer bounds, opacity, nesting limits | Nothing (no GPU) |
| `render_gles3`, `render_gl3` | 47 pixel checks each: rectangular, nested, rotated and anti-aliased clips; group opacity against per-shape alpha; nested layers; hard and soft shadows; blur; a layer composited through a clip; drawing into your own framebuffer through an offset viewport, which must be restored | A display and GLES3 / desktop GL 3.2 |
| `image_*` | Every example sheet (effects, gradients, and the atlas, Slug and LCD font sheets for both font renderers) against the reference images in `tests/reference` | A display and GLES3 |

Tests that need a display are skipped (not failed) when no OpenGL context can be created.

The image tests allow small differences: an image matches when at most 0.2% of its pixels
differ by more than 8/255. A failing test writes the rendered image and a diff (differing pixels
in red) to `build/test_images/`. The references were made on Mesa (radeonsi). Another GPU or
driver may anti-alias slightly differently; after checking the images by eye, make them the new
references with:

```sh
cmake --build build --target update_references
```

Also checked by hand, on Mesa (radeonsi):

- The gradient sheet is pixel-identical to the original NanoVGX, and the font sheets are
  pixel-identical to before clipping and layers were added.
- Slug and LCD text on GLES3 and a desktop GL3.2 core context, and their fallbacks (atlas for
  Slug, grayscale for LCD) on GL2.
- The stb_truetype and FreeType builds place text identically: their Slug sheets differ by at
  most 9/255 per pixel, from rounding in the outlines.
- All four backends (GL2, GL3, GLES2, GLES3) compile without warnings with `-Wall -Wextra`.
  GLES2 hasn't been run.

## Credits

NanoVG is by Mikko Mononen (zlib license).

The Slug algorithm is by Eric Lengyel, who dedicated its patent to the public domain. The Slug
pixel shader in `nanovgx_gl.h` is ported from his reference shaders,
https://github.com/EricLengyel/Slug, Copyright 2017 Eric Lengyel, used under the MIT license
(see [LICENSE.txt](LICENSE.txt)).

LCD text follows Stephan Soller's
[Simple good quality subpixel text rendering in OpenGL](https://arkanis.de/weblog/2023-08-14-simple-good-quality-subpixel-text-rendering-in-opengl-with-stb-truetype-and-dual-source-blending/)
(dual-source blending, the FreeType LCD filter and the coverage adjustment) and Nicolas
Rougier's [Higher Quality 2D Text Rendering](https://jcgt.org/published/0002/01/04/)
(JCGT 2013, subpixel positioning).

The Roboto fonts are under the SIL Open Font License ([LICENSE_OFL.txt](example/LICENSE_OFL.txt)).
