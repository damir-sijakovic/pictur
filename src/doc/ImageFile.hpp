#pragma once
// Loads pattern and texture images: PNG, JPEG, BMP, TGA, GIF (stb_image) and WebP (libwebp).

#include "doc/Pattern.hpp"

#include <string>

namespace pictur::doc {

bool LoadImageFile(const std::string& path, PatternImage& out);

// File extensions LoadImageFile reads, lower case with the dot.
bool IsImageFileExtension(const std::string& extension);

} // namespace pictur::doc
