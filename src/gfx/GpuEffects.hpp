// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects on the GPU (OpenGL ES 3): the picture is uploaded, run through fragment shaders and read back. Shaders are
// compiled once; textures and half-float render targets are kept between runs (made again when the size changes).
// Call on the thread that holds the GL context (Pictur's main thread). Each effect returns false when the GPU cannot
// do it (another thread, no float render targets, bigger than a texture can be): the caller then does it on the CPU.

#include "doc/Document.hpp"

#include <string>
#include <vector>

namespace pictur::gpu {

// After the GL context is made current: notes the thread and gives the document's effects their GPU versions
// (doc::GaussianBlur and the others look for them).
void Install();
// Before the GL context goes: frees what the effects keep on the GPU.
void Release();

// As doc::GaussianBlur.
bool GaussianBlur(std::vector<doc::Rgba>& px, int width, int height, double radius, bool clampEdges);
// As doc::BoxBlur and doc::Convolve.
bool BoxBlur(std::vector<doc::Rgba>& px, int width, int height, int aperture);
bool Convolve(std::vector<doc::Rgba>& px, int width, int height, const std::vector<float>& kernel, int size);
// As doc::SmartSharpen.
bool SmartSharpen(std::vector<doc::Rgba>& px, int width, int height, int amount);
// As doc::Deblur.
bool Deblur(std::vector<doc::Rgba>& px, int width, int height, double radius, int iterations);
// As doc::TexturePreservingSmooth.
bool TextureSmooth(std::vector<doc::Rgba>& px, int width, int height, int amount);
// As doc::MotionBlur.
bool MotionBlur(std::vector<doc::Rgba>& px, int width, int height, double angle, double length);

// Effects > User Defined: the user's GLSL ES 3.00 run once over every pixel. The source defines
//     vec4 effect(vec4 color, vec2 pos, vec2 uv)
// color: the pixel (straight alpha, 0..1); pos: its place in image pixels (its centre, y down from the top); uv: pos
// over the image's size. It returns the new colour. Also there: uImage (the picture), uResolution (the image's size),
// uParam1..uParam4 (0..1, the dialog's sliders), uForeground and uBackground (the colours), and
//     vec4 pixelAt(vec2 pos), pixelAt(float x, float y): the picture at a place in image pixels (smoothly between
//                                                        pixels, the edge pixels past the edges);
//     vec4 around(float dx, float dy): the picture that far from this pixel (image pixels).
// The buffer may be a scaled-down part of the image (a preview): 'scale' buffer pixels to an image pixel, 'origin'
// its top left corner in the image, image the image's size; positions and offsets stay in image pixels.
struct UserShaderInputs {
    float scale = 1, originX = 0, originY = 0;
    int imageWidth = 0, imageHeight = 0;
    float params[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    float foreground[4] = {0, 0, 0, 1}, background[4] = {1, 1, 1, 1};
};
// False when the GPU cannot run it, or the source does not compile (the compiler's messages in error, with the
// source's own line numbers).
bool UserShader(std::vector<doc::Rgba>& px, int width, int height, const std::string& source, const UserShaderInputs& in, std::string& error);

} // namespace pictur::gpu
