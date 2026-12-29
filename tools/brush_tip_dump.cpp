// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Prints brush tips and painted dabs as numbers, to compare with measurements of PSP 7.
//   brush_tip_dump tip <size> <hardness> <shape 0..5>      coverage 0..255 of one tip
//   brush_tip_dump paint <size> <hardness> <shape> <opacity> <buildUp 0/1> x,y [x,y ...]
//       black dabs (separate strokes when a point is prefixed with '+', else one stroke)
//       on a white 64x64 image; prints the red channel around the dabs
#include "doc/Paint.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace pictur::doc;

static BrushSettings Brush(char** argv)
{
    BrushSettings b;
    b.size = std::atoi(argv[0]);
    b.hardness = std::atoi(argv[1]);
    b.shape = BrushShape(std::atoi(argv[2]));
    return b;
}

int main(int argc, char** argv)
{
    if (argc >= 5 && !std::strcmp(argv[1], "tip")) {
        const BrushTip tip = MakeBrushTip(Brush(argv + 2));
        std::printf("%d %d %d %d\n", tip.width, tip.height, tip.offsetX, tip.offsetY);
        for (int y = 0; y < tip.height; ++y) {
            for (int x = 0; x < tip.width; ++x)
                std::printf("%3d ", int(std::lround(tip.coverage[size_t(y) * tip.width + x] * 255)));
            std::printf("\n");
        }
        return 0;
    }
    if (argc >= 8 && !std::strcmp(argv[1], "paint")) {
        BrushSettings b = Brush(argv + 2);
        b.opacity = std::atoi(argv[5]);
        b.buildUp = std::atoi(argv[6]) != 0;
        Document doc(64, 64, false, 0xFFFFFF);
        doc.BeginEdit();
        Stroke* stroke = nullptr;
        IRect all;
        for (int i = 7; i < argc; ++i) {
            const char* p = argv[i];
            const bool separate = *p == '+';
            float x = 0, y = 0;
            std::sscanf(p + separate, "%f,%f", &x, &y);
            if (!stroke || separate) {
                if (stroke) {
                    all = all.Union(stroke->Changed());
                    delete stroke;
                }
                stroke = new Stroke(doc, b, BrushMode::Paint, Rgba{0, 0, 0, 255});
                stroke->MoveTo(x, y);
            } else {
                stroke->LineTo(x, y);
            }
        }
        all = all.Union(stroke->Changed());
        delete stroke;
        std::printf("changed %d,%d - %d,%d\n", all.x0, all.y0, all.x1, all.y1);
        for (int y = all.y0; y < all.y1; ++y) {
            std::printf("%2d: ", y);
            for (int x = all.x0; x < all.x1; ++x)
                std::printf("%3d ", doc.CompositeAt(x, y).r);
            std::printf("\n");
        }
        return 0;
    }
    std::fprintf(stderr, "usage: %s tip size hardness shape | paint size hardness shape opacity buildUp x,y...\n", argv[0]);
    return 1;
}
