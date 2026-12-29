// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#pragma once
// The Oil Brush's Advanced engine: David Li's Fluid Paint (https://github.com/dli/paint, MIT licence,
// Copyright (c) 2017 David Li) on the GPU, its shaders ported to OpenGL ES 3 with its constants and steps unchanged:
// bristles simulated in float textures by position-based dynamics, wet paint (RYB colour and height) and its velocity
// in float textures over the whole layer, splats from the bristles, a pressure projection and RK2 advection, and the
// paint lit as a glossy relief.
//
// Differences, for an image editor: the paint starts as the layer's own pixels (and goes back to them whenever the
// layer was changed some other way); only pixels the paint reached are written back, lit so that flat paint keeps its
// colour; the paint stays wet between strokes, as in Fluid Paint. Main thread only (it needs the GL context).

#include "doc/Document.hpp"

namespace pictur::gpu {

struct OilSettings {
    int size = 50;     // Fluid Paint's brush size (5..75): the bristles are 4.5 times as long
    int bristles = 100; // 10..100
    int opacity = 80;  // the paint's alpha (0..100)
    int wetness = 67;  // 0..100: Fluid Paint's fluidity 0.6..0.9
    int relief = 50;   // 0..100 (50 as Fluid Paint)
    bool natural = true; // RYB (else RGB)
    doc::Rgba color{0, 0, 0, 255};
};

// Whether the engine can run on an image this size here (float render targets, texture size, main thread).
bool OilAvailable(int width, int height);
// A stroke on the document's current layer at (x, y). False if the GPU could not set it up.
bool OilBegin(doc::Document& d, const OilSettings& s, float x, float y);
void OilMove(float x, float y);
// Runs 60 steps a second for the time that passed and draws what changed into the layer.
void OilAdvance(double seconds);
// The brush lifted: the paint flows on to the end (Fluid Paint simulates 60 frames after the last splat).
void OilEnd();
doc::IRect OilChanged();
// Frees what the engine keeps on the GPU (before the GL context goes).
void OilRelease();

} // namespace pictur::gpu
