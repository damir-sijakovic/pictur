// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Saves a .pictur file with raster, vector and HTML layers, opens it again and compares, and times
// the JPEG XL efforts. Usage: pictur_file_check out.pictur [photo.png]
#include "doc/Document.hpp"
#include "doc/PicturFile.hpp"

#include <stb_image.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: pictur_file_check out.pictur [photo.png]\n");
        return 2;
    }
    int w = 320, h = 200, n = 0;
    unsigned char* photo = argc > 2 ? stbi_load(argv[2], &w, &h, &n, 4) : nullptr;
    Document doc(w, h, false, 0xFFFFFF);
    Layer& bg = doc.Layers()[0];
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            bg.px[i] = photo ? Rgba{photo[i * 4], photo[i * 4 + 1], photo[i * 4 + 2], 255} : Rgba{uint8_t(x), uint8_t(y), uint8_t(x ^ y), 255};
        }
    if (photo)
        stbi_image_free(photo);
    doc.AddLayer("Paint \\ with\nodd name");
    Layer& paint = doc.Layers()[1];
    for (int y = 20; y < 80; ++y)
        for (int x = 30; x < 120; ++x)
            paint.px[size_t(y) * w + x] = Rgba{200, 30, 40, uint8_t(x * 2)};
    paint.opacity = 0.75f;
    paint.blend = BlendMode::HardLight;
    paint.lockAlpha = true;
    doc.AddLayer("Vector 1");
    doc.Layers()[2].kind = LayerKind::Vector;
    doc.Layers()[2].markup =
        "<svg xmlns=\"http://www.w3.org/2000/svg\"><circle cx=\"160\" cy=\"100\" r=\"60\" fill=\"#36c\" stroke=\"#000\" stroke-width=\"4\"/></svg>";
    doc.AddLayer("Html 1");
    doc.Layers()[3].kind = LayerKind::Html;
    doc.Layers()[3].markup = "<html><body><h1 style=\"color: #a00\">Hello Pictur</h1><p>Line 1\nLine 2</p></body></html>";
    doc.Layers()[3].visible = false;
    doc.creator.title = "Round trip";
    doc.creator.description = "two\nlines; with = signs";

    std::string error;
    for (int effort = 1; effort <= 9; effort += 2) {
        const auto t0 = std::chrono::steady_clock::now();
        if (!SavePicturFile(doc, argv[1], error, effort)) {
            std::fprintf(stderr, "save failed: %s\n", error.c_str());
            return 1;
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("effort %d: %8ju bytes, %.0f ms\n", effort, std::uintmax_t(std::filesystem::file_size(argv[1])), ms);
    }
    if (!SavePicturFile(doc, argv[1], error, 3))
        return 1;
    const auto t0 = std::chrono::steady_clock::now();
    auto back = LoadPicturFile(argv[1], error);
    if (!back) {
        std::fprintf(stderr, "load failed: %s\n", error.c_str());
        return 1;
    }
    std::printf("load: %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    int bad = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("MISMATCH: %s\n", what);
            ++bad;
        }
    };
    check(back->Width() == w && back->Height() == h, "size");
    check(back->LayerCount() == doc.LayerCount(), "layer count");
    check(back->CurrentIndex() == doc.CurrentIndex(), "current layer");
    check(back->creator.title == doc.creator.title && back->creator.description == doc.creator.description, "creator");
    for (int i = 0; i < std::min(back->LayerCount(), doc.LayerCount()); ++i) {
        const Layer &a = doc.Layers()[size_t(i)], &b = back->Layers()[size_t(i)];
        check(a.name == b.name, "name");
        check(a.kind == b.kind && a.visible == b.visible && a.blend == b.blend && a.lockAlpha == b.lockAlpha && a.background == b.background,
            "props");
        check(std::fabs(a.opacity - b.opacity) < 1e-3f, "opacity");
        check(a.markup == b.markup, "markup");
        if (a.kind == LayerKind::Raster)
            check(a.px == b.px, "pixels");
    }
    std::vector<uint8_t> thumb;
    int tw = 0, th = 0, iw = 0, ih = 0;
    check(ReadPicturThumbnail(argv[1], thumb, tw, th, iw, ih) && iw == w && ih == h && std::max(tw, th) <= 256, "thumbnail");
    std::printf("%s\n", bad ? "FAILED" : "round trip OK");
    return bad ? 1 : 0;
}
