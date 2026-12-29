// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Picture tubes, as in Paint Shop Pro 7: an image sheet of cells (left to right, top to bottom) that the
// Picture Tube tool stamps along a stroke. A tube is a ".tube" settings file with an image beside it
// (same name, any image format LoadImageFile reads).

#include "doc/Document.hpp"
#include "doc/Pattern.hpp"

#include <random>
#include <string>
#include <vector>

namespace pictur::doc {

// Orders as in PSP's Placement mode and Selection mode lists (and its .tub files, counting from 1).
enum class TubePlacement { Random, Continuous };
enum class TubeSelection { Random, Incremental, Angular, Pressure, Velocity };

struct Tube {
    std::string name;
    PatternImage sheet;
    int across = 1, down = 1, count = 1;
    int step = 100;
    TubePlacement placement = TubePlacement::Random;
    TubeSelection selection = TubeSelection::Random;
    bool mask = false; // greyscale cells (GIMP brushes): painted in the foreground colour

    int CellWidth() const { return across > 0 ? sheet.width / across : sheet.width; }
    int CellHeight() const { return down > 0 ? sheet.height / down : sheet.height; }
};

// Reads a tube: "name.tube" with the image beside it, or a GIMP image hose "name.gih" (its own cells and
// settings; a "name.tube" beside it overrides step, placement and selection). Only the settings when
// withImage is false.
bool LoadTube(const std::string& file, Tube& out, bool withImage = true);
// Writes the settings to "path.tube" (the image is left as it is).
bool SaveTubeSettings(const std::string& tubeFile, const Tube& tube);
// Converts a Paint Shop Pro picture tube (.tub, PSP 6 or 7) into "name.png" and "name.tube" in tubeDir: its
// visible layers flattened, with its cells, step, placement and selection. name is the .tub's, with " 2",
// " 3"... when a tube of that name is there already; it is set to the name used. False with error when the
// file cannot be read.
bool ImportTub(const std::string& tubFile, const std::string& tubeDir, std::string& name, std::string& error);

class TubeStroke {
public:
    // scale: percent (10..250); step: pixels between cells at that scale.
    // color: what greyscale (mask) tubes paint with.
    TubeStroke(Document& doc, const Tube& tube, int scale, int step, TubePlacement placement, TubeSelection selection, unsigned seed,
        Rgba color = {0, 0, 0, 255});

    void MoveTo(float x, float y, double time);
    void LineTo(float x, float y, double time);
    IRect Changed() const { return changed_; }

private:
    void Place(float x, float y, float dirX, float dirY, float speed);
    void PlaceAt(int index, float x, float y); // one cell, where it is
    const PatternImage& Cell(int index);
    float NextGap();

    Document& doc_;
    const Tube& tube_;
    int scale_, step_;
    TubePlacement placement_;
    TubeSelection selection_;
    Rgba color_;
    std::vector<PatternImage> cells_; // scaled, made on first use
    // Each scaled cell's rows: where its visible (not fully transparent) pixels start and end, so a dab skips the rest.
    std::vector<std::vector<std::pair<int, int>>> spans_;
    std::minstd_rand rng_;
    float lastX_ = 0, lastY_ = 0, travelled_ = 0, gap_ = 0;
    double lastTime_ = 0;
    int next_ = 0; // Incremental selection
    IRect area_, changed_;
};

} // namespace pictur::doc
