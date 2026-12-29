# Pictur

<p align="center">
<a href="https://www.youtube.com/watch?v=PfJHK65kI8s"><img src="https://img.youtube.com/vi/PfJHK65kI8s/hqdefault.jpg" alt="Pictur video 1" width="32%"></a>
<a href="https://www.youtube.com/watch?v=HRDIqA3_Xo4"><img src="https://img.youtube.com/vi/HRDIqA3_Xo4/hqdefault.jpg" alt="Pictur video 2" width="32%"></a>
<a href="https://www.youtube.com/watch?v=vmDEwq9gyO8"><img src="https://img.youtube.com/vi/vmDEwq9gyO8/hqdefault.jpg" alt="Pictur video 3" width="32%"></a>
</p>

A retro image editor for Linux and Windows, inspired by Paint Shop Pro 7. It has the classic Windows look, with
layers, vector drawing and a large set of effects.

Pictur is in beta: expect bugs, and some menu items that are not available yet.

## Features

- **Layers:** raster, vector (SVG), HTML, shader (GLSL) and skin layers, with blend modes.
- **Painting:** paintbrush, airbrush, retouching, Oil Brush, Ink Brush and picture tubes.
- **Vector drawing:** preset shapes and node editing. SVG drawings can be imported as vector layers.
- **Colour adjustments:** curves, levels, channel mixer, hue map, colour balance and more.
- **Effects:** blur, sharpen, 3D bevels and shadows, plaid and landscape generators, QR codes, and your own effects
  written in GLSL.
- **3D objects:** load a Wavefront `.obj` model into an image.
- **Animated GIFs:** export the layers as frames, with a playing preview.
- **Gradients and palettes:** a gradient editor that imports GIMP, Paint Shop Pro and old Photoshop gradients, and GIMP
  and Jasc palettes.
- **Colour schemes:** 19 for the interface, from the standard grey to Dracula and Tokyo Night.

## File formats

| | Formats |
|---|---|
| Open | Pictur, PNG, JPEG, JPEG XL, WebP, GIF, BMP, TGA, PSD, PNM, HDR, Amiga IFF/ILBM and Amiga icons (`.info`) |
| Save | Pictur, PNG, JPEG, JPEG XL, BMP, TGA |
| Import | SVG |
| Export | Animated GIF |

Pictur's own `.pictur` format keeps every layer editable. It is an ordinary ZIP archive, described in
[docs/pictur-file-format.txt](docs/pictur-file-format.txt).

## Building on Linux

You need GNU Make, a C++20 compiler with `<format>` (GCC 13 or newer) and OpenGL ES 3. On Ubuntu or
Debian:

```sh
sudo apt install make g++ pkg-config libglfw3-dev libgles2-mesa-dev \
    libwebp-dev libjxl-dev libzip-dev libpng-dev zlib1g-dev
```

Then build and start it:

```sh
make
./build/pictur
```

`make run` does both, and `make DEBUG=1` makes a debug build. It uses half of your cores; `make -j8`, for
example, runs 8 jobs instead. To build from scratch, delete the `build` folder first.

`make install` puts Pictur in `~/.local`, for you only. `sudo make install` puts it in `/usr/local`, for every user; run
`make` first. Both add an entry to the applications menu. `make uninstall` (or
`sudo make uninstall`) removes it again and keeps your settings.

## Making packages

| Command | Makes |
|---|---|
| `make appimage` | Linux AppImage (glibc 2.35 or newer) |
| `make windows` | 64-bit Windows zip, and an installer if NSIS is there; cross-compiled from Linux |
| `make packages` | Both |

The packages go into `dist/`. They need more tools than a normal build: see the top of
`packaging/package-appimage.sh` and `packaging/package-windows.sh`.

## Settings

Settings are kept in `~/.config/pictur` (or `$XDG_CONFIG_HOME/pictur`), and in `%APPDATA%\Pictur` on Windows.

Start with `--hide-splash` to skip the splash screen.

## Drawing with an AI assistant

Pictur includes an [MCP](https://modelcontextprotocol.io) server, so an assistant such as Claude can draw in the open
image while you watch. For Claude Code, put this in `.mcp.json` in the project folder:

```json
{
  "mcpServers": {
    "pictur": {
      "command": "./build/pictur",
      "args": ["--mcp"]
    }
  }
}
```

The assistant can open images, paint SVG, use Pictur's own tools, look at the result and undo. To let it connect to a
Pictur you started yourself, start it with `./build/pictur --remote`.

## Licence

Copyright (C) 2026 Damir Sijakovic

Pictur is free software under the GNU General Public License, version 3 only. It comes with no warranty. See
[LICENSE](LICENSE).

The libraries, ported code, icons and fonts it uses are credited in [THIRD_PARTY.md](THIRD_PARTY.md), which also lists
bundled artwork whose origin is still being checked. That artwork is not covered by Pictur's licence.

Pictur is an independent project, not affiliated with the makers of Paint Shop Pro.
