# NanoVGX2 compared with Skia

Skia is the renderer inside Chrome and Android, around a hundred times nanovg's size. Here are the main gaps, grouped:

## Shapes and clipping
| Skia | NanoVGX2 |
|---|---|
| Clip to any path, anti-aliased, and to the inside or outside of it | Clip to any path, anti-aliased (`nvgClip`); no inverse (outside) clip |
| Boolean path operations (union, intersect, difference) | None |
| Path measuring (length, position along a path), text on a path | None |
| Dashed lines, rounded corners and other effects on any path | None (dashes have to be drawn by hand) |
| Even-odd and non-zero fill rules | Winding direction per sub-path only |
| More accurate anti-aliasing, including hairlines and self-overlapping strokes | Edge-fringe anti-aliasing, weaker on thin or overlapping shapes |
| Perspective (3D) transforms | 2D only |

## Painting and effects
| Skia | NanoVGX2 |
|---|---|
| Blur and drop shadow on anything | Blur and drop shadows on any layer (`nvgBeginLayer`) |
| Blend modes (multiply, screen, overlay, ...) | Basic compositing only |
| **Layers:** draw a group offscreen, then apply opacity or a filter to the whole group | Layers with group opacity, blur and shadow (`nvgBeginLayer`); no other filters yet |
| Colour filters (colour matrix, greyscale, ...) and image filters | None |
| Custom shaders written in Skia's shader language | None (only by forking, as NanoVGX2 does) |
| Colour management, linear-light blending, dithering | sRGB only, no dithering |
| Image tiling with mirror/clamp modes, mipmaps, high-quality image scaling | Repeat or clamp, plain bilinear filtering |

## Text
| Skia | NanoVGX2 |
|---|---|
| Text shaping with HarfBuzz (ligatures, Arabic, Indic scripts), right-to-left text, paragraph layout | Glyphs placed one by one, with pair kerning (kern and GPOS tables) |
| System fonts and fallback through fontconfig, colour emoji, variable fonts | Font files you load yourself, no colour emoji |
| Hinting, LCD subpixel text, glyphs drawn as paths at large sizes | Covered: hinting with the FreeType build, LCD text with subpixel positioning, Slug outlines for large or transformed text. Not covered: BGR and vertical LCD panels, gamma-correct text |

## Everything else
- **Backends:** a CPU renderer, plus Vulkan, Metal and Direct3D. NanoVGX2 has OpenGL only.
- **Output formats:** PDF and SVG, plus SVG input and picture recording and replay.
- **Image formats:** WebP, GIF, AVIF and HEIF decoding, including animation. nanovg uses stb_image.

## What matters most for UI work
Done in NanoVGX2: rounded and path clipping, group opacity (layers), blur and drop shadows.
What is left, in rough order of how much you'd notice:
1. **Text shaping and right-to-left text:** only if you need non-Latin scripts.
2. **Blend modes:** multiply, screen and the rest.
3. **Backdrop blur** (frosted glass): blurring what is behind a panel, not the panel itself.

## What could realistically be added to NanoVGX2
| Feature | Effort | How |
|---|---|---|
| Common blend modes (multiply, screen) | Small to medium | Blend settings for the simple ones; the rest need the destination, which layers can provide |
| Backdrop blur | Small to medium | Copy the target under the panel into a layer texture, blur it, draw it clipped to the panel |
| Inverse clip (clip to the outside of a path) | Small | Invert the clip mask after drawing the path |
| Even-odd fill | Small | A change to how the stencil buffer is filled |
| Dashing on any path | Small | Split the flattened path into dashes on the CPU |
| Text shaping | Large | Add HarfBuzz between the text layout and fontstash |
| BGR and vertical LCD panels | Small | A context setting that swaps or rotates the subpixel order |
| Gamma-correct text blending | Small to medium | Blend in linear light, with a contrast boost so dark text does not thin out |
| Perspective transforms, PDF output, extra backends | Not worth it | At that point, switch to Skia or ThorVG |

**Recommendation:** with fonts, clipping, layers and shadows done, the most useful remaining steps are the common blend modes and backdrop blur, which build on the layer code. If you need full shaping, filters and every blend mode, the extra work stops paying off around there, and Skia becomes the better choice despite its size.
