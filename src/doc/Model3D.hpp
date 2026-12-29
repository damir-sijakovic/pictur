// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Effects > 3D Effects > Load 3D Object: a Wavefront .obj model (with its .mtl materials and their textures), drawn
// by the GPU (gfx/ModelRenderer.hpp) turned, zoomed and lit as the dialog sets it, and painted onto the layer.
//
// The .obj reader follows the format as Wavefront documented it: v, vt, vn and f (polygons, fanned into triangles;
// indices counting from 1, or back from the end when negative), usemtl and mtllib; from .mtl: newmtl, Kd, Ks, Ns,
// d / Tr and map_Kd. Faces without normals get smooth ones (each corner the average of the faces round it that meet
// its face at less than 60 degrees, so edges stay sharp).

#include "doc/Document.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace pictur::doc {

struct ModelMaterial {
    std::string name;
    float kd[3] = {0.8f, 0.8f, 0.8f}; // diffuse colour
    float ks[3] = {0.2f, 0.2f, 0.2f}; // specular colour
    float ns = 32;                    // specular exponent
    float d = 1;                      // opacity
    std::shared_ptr<const SkinImage> texture; // map_Kd, if it was found
};

struct Model3D {
    std::string name; // the .obj file's name, without its folder
    // The files as loaded: the .obj first, then the .mtl files and textures, each under the name the others use for
    // it (without folders).
    std::vector<std::pair<std::string, std::string>> files;

    // The triangles, three vertices each: position (3), normal (3), texture coordinate (2).
    std::vector<float> vertices;
    struct Range {
        int material, first, count; // vertices
    };
    std::vector<Range> ranges; // the triangles grouped by material
    std::vector<ModelMaterial> materials;
    float center[3] = {0, 0, 0}; // the middle of its bounding box
    float radius = 1;            // half the box's diagonal
    bool hasTexCoords = false;
    std::vector<std::string> missing; // files it names that were not there
    int Triangles() const { return int(vertices.size() / 24); }
};

// How the model is shown. All whole numbers, as the dialog shows them.
struct ModelView {
    int yaw = -30, pitch = 20, roll = 0; // degrees: turned about the up line, tilted toward the viewer, rolled
    int zoom = 100;                      // percent: 100 fits the model's bounding sphere in the image
    int panX = 0, panY = 0;              // image pixels
    int lens = 35;                       // field of view in degrees; 0 flat (orthographic)
    int lightAngle = -45, lightHeight = 40; // degrees: the light's direction round the view, and above it
    int light = 100, ambient = 30;       // percent
    int shine = 50;                      // percent of the materials' highlights
    int shading = 0;                     // 0 smooth, 1 flat, 2 toon, 3 clay, 4 wireframe
    int outline = 0;                     // pixels (0 none)
    bool operator==(const ModelView&) const = default;
};

constexpr int kModelShadings = 5;
const char* ModelShadingName(int shading);

// Reads a model from its files (the .obj first). False with a message when the .obj has no faces.
bool BuildModel3D(Model3D& model, std::string& error);
// Loads an .obj file, the .mtl files it names and their textures (looked for beside it).
std::shared_ptr<const Model3D> LoadModel3D(const std::string& path, std::string& error);

// One line naming everything that changes the picture (to tell when to draw again).
std::string ModelViewKey(const ModelView& v);

// The drawn model (the image's size, not premultiplied) over 'original' into the current layer: source over, only
// inside the selection (partly where it is feathered). Returns the area changed.
IRect PaintModelLayer(Document& doc, const std::vector<Rgba>& original, const std::vector<Rgba>& model);

} // namespace pictur::doc
