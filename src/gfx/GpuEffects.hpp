#pragma once
// Effects on the GPU (OpenGL ES 3): the picture is uploaded, run through fragment shaders and read back. Shaders are
// compiled once; textures and half-float render targets are kept between runs (made again when the size changes).
// Call on the thread that holds the GL context (Pictur's main thread). Each effect returns false when the GPU cannot
// do it (another thread, no float render targets, bigger than a texture can be): the caller then does it on the CPU.

#include "doc/Document.hpp"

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

} // namespace pictur::gpu
