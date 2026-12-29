// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Skin Layers: nine-slice pictures (see SkinObject in Document.hpp). The source is cut by four guides into corners,
// edges and a middle; drawn into a box, the corners stay as they are, the edges repeat (or stretch, or repeat a whole
// number of times) along the box's sides and the middle fills the inside, so a button, panel or frame can be any
// size with a sharp border. Each part is sampled only from its own slice, so neighbouring slices never bleed.
//
// Saved in .pictur files as skin.conf (the objects) beside their sources (PNG, each once), and on its own as a .skin
// file: a PNG whose "pictur-skin" text chunk holds the guides and modes (any viewer shows it as the picture).

#include "doc/Document.hpp"

#include <string>
#include <vector>

namespace pictur::doc {

// The smallest box an object can have: its borders (at least one pixel each way).
int SkinMinWidth(const SkinObject& o);
int SkinMinHeight(const SkinObject& o);
// The guides kept inside the source (each border at most what is left beside the other).
void ClampSkinMargins(SkinObject& o);

// Draws the object over px (width x height), source over.
void DrawSkinObject(std::vector<Rgba>& px, int width, int height, const SkinObject& o);
// Draws a Skin layer from its objects (into its colours, wherever they are).
void RenderSkinLayer(Document& doc, int index);
// The topmost (shown) object of a Skin layer at (x, y), or -1.
int SkinObjectAt(const Layer& layer, int x, int y);
// An object's name as listed ("Object 3" when it has none), and a new object's: the first "Object N" not taken.
std::string SkinObjectName(const Layer& layer, int index);
std::string NewSkinObjectName(const Layer& layer);
// Moves object 'from' to place 'to' (0 the bottom), the chosen object going with it.
void MoveSkinObject(Layer& layer, int from, int to);

// A .pictur layer's skin.conf: the objects in order, each naming its source's file (sourceFiles, one per object).
std::string WriteSkinConf(const std::vector<SkinObject>& objects, const std::vector<std::string>& sourceFiles);
// Reads it back: the objects (without sources) and the file each names.
bool ReadSkinConf(const std::string& text, std::vector<SkinObject>& objects, std::vector<std::string>& sourceFiles);

// A .skin file: the source as a PNG with the guides and modes in it. The box is not kept.
bool SaveSkinFile(const std::string& path, const SkinObject& o, std::string& error);
bool LoadSkinFile(const std::string& path, SkinObject& o, std::string& error);
// A PNG (bytes) into a source picture.
std::shared_ptr<const SkinImage> DecodeSkinPng(const std::string& png);
std::string EncodeSkinPng(const SkinImage& image);

} // namespace pictur::doc
