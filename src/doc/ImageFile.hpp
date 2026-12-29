// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Loads pattern and texture images: PNG, JPEG, BMP, TGA, GIF (stb_image), WebP (libwebp), and the Amiga's IFF
// images and .info icons (iffliction).

#include "doc/Pattern.hpp"

#include <string>
#include <vector>

namespace pictur::doc {

bool LoadImageFile(const std::string& path, PatternImage& out);

// Amiga files (by their contents): IFF ILBM images (bitplanes, 24-bit, HAM, EHB) and .info icons (classic, MagicWB,
// NewIcons, GlowIcons). An icon may have a second, "selected" image. kind names the format ("GlowIcon"...).
bool IsAmigaFile(const std::string& path);
bool LoadAmigaFile(const std::string& path, PatternImage& normal, PatternImage* selected, std::string* kind, std::string* error = nullptr);

// File extensions LoadImageFile reads, lower case with the dot.
bool IsImageFileExtension(const std::string& extension);

// Images embedded in SVG: "data:<mime>;base64,..." URIs of file bytes, of RGBA pixels as PNG, or (opaque pixels) as JPEG.
std::string DataUri(const std::string& bytes, const std::string& mime);
std::string PngDataUri(const std::vector<Rgba>& px, int width, int height);
std::string JpegDataUri(const std::vector<Rgba>& px, int width, int height, int quality);

} // namespace pictur::doc
