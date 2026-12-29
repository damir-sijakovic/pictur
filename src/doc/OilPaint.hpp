// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#pragma once
// The Oil Brush: wet paint pushed around by a brush of simulated bristles, after David Li's Fluid Paint
// (https://github.com/dli/paint, MIT licence, Copyright (c) 2017 David Li): the method, its constants and its
// colour model, written again in C++ for Pictur's layers.
//
// - Bristles: chains of points under gravity, kept to their length and stiffness and above the canvas by repeated
//   constraint passes (position-based dynamics).
// - Paint: a grid of colour and thickness with a velocity field. Bristles touching the canvas lay paint and drag it;
//   the velocity is made divergence-free (a short pressure solve) and carries the paint (semi-Lagrangian advection,
//   as in Stam's "Stable Fluids").
// - Colour: mixed in RYB, as paint mixes (blue and yellow make green), with the RYB colour cube of Gossett and Chen,
//   "Paint Inspired Color Compositing" (2004); or plainly in RGB ("Digital").
// - Look: the paint's thickness lit as a relief (diffuse light and a glossy highlight); flat paint keeps its colour.
//
// Only the region around the brush is simulated, in tiles made from the layer as they are first reached.

#include "doc/Document.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace pictur::doc {

struct OilBrushSettings {
    int size = 30;     // 4..200: the bristles' length in pixels
    int bristles = 50; // 10..100
    int pressure = 50; // 0..100: how far the brush is pressed down (more splays the bristles)
    int wetness = 60;  // 0..100: how long the paint keeps flowing
    int relief = 50;   // 0..100: how much the paint's thickness shows
    bool natural = true; // RYB mixing (else RGB)
    Rgba color{0, 0, 0, 255};
};

// RGB (0..1) to red-yellow-blue paint amounts (0..1) on Gossett and Chen's RYB cube (its nearest where it cannot make
// the colour); shared by the Advanced (GPU) engine.
std::array<float, 3> RgbToRyb(float r, float g, float b);

class OilStroke {
public:
    OilStroke(Document& doc, const OilBrushSettings& settings);
    ~OilStroke();
    void MoveTo(float x, float y);
    void LineTo(float x, float y);
    // Runs the simulation for the time that passed (60 steps a second), the brush moving to where it was last led.
    void Advance(double seconds);
    // The brush lifted: the paint settles, and the last of it is drawn.
    void Finish();
    IRect Changed() const { return changed_; }

private:
    struct Vec3 {
        float x = 0, y = 0, z = 0;
    };
    struct Bristle {
        float offsetX = 0, offsetY = 0, stiffness = 1;
        std::array<Vec3, 10> p{}, prev{};
    };
    struct Tile;

    void Step(bool brushDown);
    void PlaceBristles(bool reset);
    void SimulateBristles();
    Tile& TileAt(int tx, int ty);
    void Render(const IRect& box, const std::vector<float>& paint, const std::vector<uint8_t>& dirty, int bw);

    Document& doc_;
    OilBrushSettings s_;
    IRect area_, changed_, active_;
    float length_ = 30, height_ = 15, segment_ = 3, fluidity_ = 0.8f;
    float brushX_ = 0, brushY_ = 0, fromX_ = 0, fromY_ = 0, toX_ = 0, toY_ = 0;
    double pending_ = 0;
    std::array<float, 4> brushPaint_{}; // the brush colour as stored (RYB or RGB) and full thickness
    std::vector<Bristle> bristles_;
    std::unordered_map<int64_t, std::unique_ptr<Tile>> tiles_;
};

} // namespace pictur::doc
