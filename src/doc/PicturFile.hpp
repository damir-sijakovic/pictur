#pragma once
// Pictur's own image file (.pictur): a zip holding every layer as it is edited.
//
//   mimetype                "application/x-pictur", first and uncompressed
//   info.conf               format version, size, colour mode and palette, creator information, current layer
//   thumbnail.png           the flattened image, at most 256 pixels across (file dialog previews)
//   layer_0_raster/         one folder per layer, bottom first:
//       layer.conf          name, visibility, opacity, blend mode, locks, group
//       pixels.jxl          raster layers: lossless JPEG XL
//       mask.jxl            the layer mask, when it has one (greys; on and inverted in layer.conf)
//   layer_1_vector/image.svg
//   layer_2_html/index.html
//
// The .conf files are "key = value" lines; in values, \n and \\ stand for a line break and a backslash.

#include "doc/Document.hpp"

#include <memory>
#include <string>
#include <vector>

namespace pictur::doc {

std::unique_ptr<Document> LoadPicturFile(const std::string& path, std::string& error);
// effort: JPEG XL effort, 1 (fastest) .. 9 (smallest).
bool SavePicturFile(Document& doc, const std::string& path, std::string& error, int effort = 3);

// The stored thumbnail (RGBA) and the image size, for previews without opening the file.
bool ReadPicturThumbnail(const std::string& path, std::vector<uint8_t>& rgba, int& thumbW, int& thumbH, int& width, int& height);

} // namespace pictur::doc
