// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// JPEG XL (libjxl): .jxl files, and the raster layers of .pictur files. 8 bits a channel, sRGB, straight alpha; only
// the channels the pixels need are stored (grey, alpha).

#include "doc/Pattern.hpp"

#include <string>
#include <vector>

namespace pictur::doc {

// distance 0: lossless; else lossy, 1 being about visually lossless (libjxl's Butteraugli distance).
bool EncodeJxl(const std::vector<Rgba>& px, int width, int height, int effort, float distance, std::string& out, std::string& error);
// Any size; width and height set from the file.
bool DecodeJxl(const std::string& data, std::vector<Rgba>& px, int& width, int& height, std::string& error);
// A JPEG-like quality (1..100, 100 lossless) as a JPEG XL distance.
float JxlDistance(int quality);

bool LoadJxlFile(const std::string& path, PatternImage& out, std::string& error);
// quality: 100 lossless, lower lossy; effort 1 (fastest) .. 9 (smallest).
bool SaveJxlFile(const std::string& path, const std::vector<Rgba>& px, int width, int height, int quality, int effort, std::string& error);

} // namespace pictur::doc
