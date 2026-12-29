// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Image menu geometry: Resize, Rotate and Canvas Size, as in Paint Shop Pro 7.
// Measured on PSP 7 (200 px checker resized to 300 and 130 px):
//   Pixel resize       nearest pixel
//   Bilinear resample  area average when shrinking, a Hamming-windowed filter when enlarging
//   Bicubic resample   cubic interpolation (a = -0.5)
//   Smart size         Bicubic when enlarging, Bilinear when shrinking (decided per direction)
// Rotate grows the canvas to the rotated image's bounding box; 90, 180 and 270 degrees move pixels exactly.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

// Order of PSP's Resize type list.
enum class ResizeType { Smart, Bilinear, Bicubic, Pixel };

std::vector<Rgba> ResamplePixels(const std::vector<Rgba>& src, int width, int height, int newWidth, int newHeight, ResizeType type);

// Rotates clockwise by 'degrees' about the image centre into a newWidth x newHeight buffer (the centres
// line up); uncovered pixels get 'fill'.
std::vector<Rgba> RotatePixels(const std::vector<Rgba>& src, int width, int height, double degrees, int newWidth, int newHeight, Rgba fill);
// The bounding box size of a width x height image rotated by 'degrees'.
void RotatedSize(int width, int height, double degrees, int& newWidth, int& newHeight);

// The image placed at (left, top) on a newWidth x newHeight canvas of 'fill'.
std::vector<Rgba> PlacePixels(const std::vector<Rgba>& src, int width, int height, int newWidth, int newHeight, int left, int top, Rgba fill);

// Whole-document operations (push canvas undo first). The Background layer fills with 'background',
// other layers with transparency. With allLayers false (and more than one layer) only the current
// layer changes and the canvas keeps its size.
void ResizeImage(Document& doc, int newWidth, int newHeight, ResizeType type, bool allLayers, Rgba background);
void RotateImage(Document& doc, double degrees, bool allLayers, Rgba background);
void ResizeCanvas(Document& doc, int newWidth, int newHeight, int left, int top, Rgba background);

} // namespace pictur::doc
