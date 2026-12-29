// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#pragma once
// The Ink Brush: a smoothed ink pen whose line swells as the stroke speeds up, as a pen lets out more ink. The pen
// follows the mouse with a lag that grows with the speed (smoothing), and its thickness creeps towards a target set by
// how far it moved (adaptive stroke). After Atrament by Jakub Fiala (https://github.com/jakubfiala/atrament):
//
//   The MIT License
//
//   Copyright 2024 Jakub Fiala
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
//   permit persons to whom the Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions of
//   the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
//   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
//   TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
//   SOFTWARE.
//
// Pictur's: the pen drawn into the layer with soft edges, each pixel taking the strongest the stroke gave it (so
// part-opaque ink does not bead where segments overlap), the selection, Lock transparency and an eraser.

#include "doc/Document.hpp"

#include <vector>

namespace pictur::doc {

struct InkSettings {
    float weight = 2;       // the pen's thickness, image pixels
    float smoothing = 0.85f; // 0.1..2 (Atrament's): how far the pen lags behind the mouse
    bool adaptive = true;   // the line swells with speed
    int opacity = 100;      // percent
    bool erase = false;     // takes paint away instead
    Rgba color{0, 0, 0, 255};
    float zoom = 1;         // the view's: speeds are measured on screen, as Atrament measures them
};

class InkStroke {
public:
    InkStroke(Document& doc, const InkSettings& s);
    void MoveTo(float x, float y);
    void LineTo(float x, float y);
    void Finish(); // the pen's last step (a dot, for a click)
    IRect Changed() const { return changed_; }

private:
    void Segment(float x0, float y0, float x1, float y1, float thickness);

    Document& doc_;
    InkSettings s_;
    std::vector<Rgba> before_;   // the layer when the stroke began
    std::vector<uint8_t> cover_; // the strongest coverage the stroke gave each pixel
    float mouseX_ = 0, mouseY_ = 0, prevX_ = 0, prevY_ = 0, thickness_ = 2;
    bool moved_ = false;
    IRect changed_;
};

} // namespace pictur::doc
