// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// File > Export > GIF Animation: the image's layers as the frames of an animated GIF (GIF89a, written from the
// specification: LZW-compressed indexed pictures, Graphic Control Extensions for delays, disposal and transparency,
// and the NETSCAPE2.0 application extension for looping).
//
// Every layer is taken as it shows (vector, HTML and other layers by their drawn pixels), with its opacity and mask.
// Frames are the layers one each ("Replace") or built up, each frame adding the next layer over the ones before
// ("Combine"). All frames share one palette: an optimized one made from their colours, or a fixed palette file's,
// dithered as Colors > Dither to Palette does.

#include "doc/Document.hpp"
#include "doc/Filter.hpp"

#include <string>
#include <vector>

namespace pictur::doc {

struct GifAnimationOptions {
    // Frames
    bool bottomFirst = true; // the bottom layer is the first frame
    bool combine = false;    // each frame the layers so far, one over another (else one layer each)
    bool skipHidden = true;  // hidden layers make no frame
    bool pingPong = false;   // played forwards, then backwards (the ends not repeated)
    // Timing
    int delayMs = 100;       // each frame's time
    int lastDelayMs = 0;     // the last frame's (0: as the others)
    bool delayFromNames = true; // a layer named like "Walk 2 (250ms)" shows for 250 ms
    bool loopForever = true;
    int plays = 1;           // without loopForever: how many times it plays
    // Background
    bool transparent = true;    // where no layer covers, see-through (else the background colour)
    unsigned background = 0xFFFFFF;
    int alphaThreshold = 128;   // pixels less opaque than this are see-through; the rest are blended onto the background
    // Colours
    int paletteKind = 0;        // 0 optimized Median Cut, 1 optimized Octree, 2 the 'fixed' palette
    std::vector<Rgba> fixed;    // with paletteKind 2
    int colors = 256;           // optimized: at most this many (one less with transparency)
    Dither dither = Dither::FloydSteinberg;
    double strength = 100;
    bool serpentine = true;
    bool optimize = true;       // frames after the first keep only what changed
};

struct GifFrameRgba {
    std::vector<Rgba> px; // the image's size; alpha 0 or 255 after Quantize
    int delayMs = 100;
};

// The frames, before their colours are reduced (in playing order, ping-pong included).
std::vector<GifFrameRgba> GifFrames(Document& doc, const GifAnimationOptions& options);

// The frames' colours reduced to one palette (dithered as asked); the palette returned has the transparent entry
// last when 'transparent' frames need one. 'index' gets each frame's palette indices.
std::vector<Rgba> QuantizeGifFrames(std::vector<GifFrameRgba>& frames, int width, int height, const GifAnimationOptions& options,
    std::vector<std::vector<uint8_t>>& index, int& transparentIndex);

// Writes the GIF. False with 'error' when it could not be written.
bool SaveGifAnimation(Document& doc, const std::string& path, const GifAnimationOptions& options, std::string& error);

// The encoded file's bytes (for tests and the size shown in the dialog).
std::vector<uint8_t> EncodeGif(int width, int height, const std::vector<Rgba>& palette, int transparentIndex,
    const std::vector<std::vector<uint8_t>>& index, const std::vector<int>& delaysMs, const GifAnimationOptions& options);

} // namespace pictur::doc
