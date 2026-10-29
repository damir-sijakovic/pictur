# GPL_CODE

Code that came from GPL (or GPL-compatible copyleft) programs. **None of it is built into Pictur** (CMakeLists.txt
does not list it), so the Pictur builds that are handed out do not contain it. It is kept for reference and in case
Pictur is ever released under the GPL, when it can go back in.

The full, working app with all of it in place is commit `781417a` ("Splash: new picture; the old HTML mock-up goes"):
the UI glue (dialog code in `src/ui/AdjustDialogs.cpp`, the tools in `src/ui/CanvasController.cpp` and
`src/ui/ToolOptions.cpp`, menu entries in `resources/ui/menus.rml`) is there.

## What is here

| File | What |
|---|---|
| `src/doc/Filter.cpp`, `src/doc/Filter.hpp` | The whole effects file as it was before the split (it also holds Pictur's own effects, which are still in `src/doc/Filter.cpp`). |
| `src/doc/AbstractBrush.cpp`, `.hpp` | The Abstract Brush tool. |
| `resources/ui/effect-dialogs.rml` | The dialogs of the effects below, as they were in `resources/ui/main.rml`. |
| `tools/filter_check.cpp` | A tool that ran the GIMP-style Gaussian Blur, to compare with GIMP. |

## Where each part came from

| Pictur feature | Ported from | Licence | In `Filter.cpp` (old) |
|---|---|---|---|
| Gaussian Blur (IIR/FIR, abyss, linear light) | GIMP | GPL-3.0-or-later | `GaussianBlur`, `BlurLine` |
| Unsharp Mask, High Pass, NL Filter | GIMP | GPL-3.0-or-later | `UnsharpMask`, `HighPass`, `NlFilter` |
| Difference of Gaussians, Edge, Image Gradient | GIMP | GPL-3.0-or-later | `DifferenceOfGaussians`, `EdgeDetect`, `ImageGradient` |
| CIE LCh Noise | GIMP | GPL-3.0-or-later | `CieLchNoise` |
| Apply Canvas, Cartoon, Glass Tile, Oilify, Photocopy, SLIC, Softglow, Waterpixels | GIMP | GPL-3.0-or-later | `ApplyCanvas`, `Cartoon`, `GlassTile`, `Oilify`, `Photocopy`, `Slic`, `Softglow`, `Waterpixels` |
| Pixelize | GIMP | GPL-3.0-or-later | `Pixelize` |
| Kuwahara, Posterize, Blockism | G'MIC | CeCILL-2.1 (GPL-compatible) | `Kuwahara`, `Posterize`, `Blockism` |
| Raindrops | Krita | GPL | `Raindrops` |
| Scratch Remover (Smart Patch inpainting) | Krita | GPL | `Inpaint` |
| Recolor to Palette | moved out to be safe (written with the G'MIC ports) | — | `RecolorToPalette` |
| Abstract Brush (Shapes, Splatter, Speed, Scrawl) | Alchemy | GPL-3.0 | `AbstractBrush.cpp` |

Pictur keeps its own code: the PSP-measured 3D effects (Buttonize, Chisel, Cutout, Drop Shadow, Inner and Outer
Bevel), Pattern Generator, dithering, matting, and a new PSP-style Gaussian Blur written for Pictur.

Readers of GIMP's file formats (`.gpl` palettes, `.ggr` gradients, `.gih` image hoses) stay in Pictur: they are
Pictur's own code reading those formats, not ported code.
