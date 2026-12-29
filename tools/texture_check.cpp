// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Paints a textured stroke on a white image, to compare with Paint Shop Pro 7.
// usage: texture_check out.png width height texture size hardness opacity x,y [x,y ...]   ('+' starts a new stroke)
#include "doc/ImageFile.hpp"
#include "doc/Paint.hpp"

#include <stb_image_write.h>

#include <cstdio>
#include <cstdlib>
#include <memory>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 9)
        return 1;
    const int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
    PatternImage image;
    if (!LoadImageFile(argv[4], image))
        return 2;
    auto texture = std::make_shared<TextureMask>(image);
    Document doc(w, h, false, 0xFFFFFF);
    BrushSettings b;
    b.size = std::atoi(argv[5]);
    b.hardness = std::atoi(argv[6]);
    b.opacity = std::atoi(argv[7]);
    b.shape = BrushShape::Square;
    std::unique_ptr<Stroke> stroke;
    auto finish = [&] {
        if (stroke)
            stroke.reset();
    };
    for (int i = 8; i < argc; ++i) {
        const bool fresh = argv[i][0] == '+';
        float x = 0, y = 0;
        std::sscanf(argv[i] + fresh, "%f,%f", &x, &y);
        if (!stroke || fresh) {
            finish();
            doc.BeginEdit();
            stroke = std::make_unique<Stroke>(doc, b, BrushMode::Paint, Rgba{0, 162, 246, 255});
            stroke->SetTexture(texture);
            stroke->MoveTo(x, y);
        } else {
            stroke->LineTo(x, y);
        }
    }
    finish();
    std::vector<Rgba> px(doc.Composite());
    return stbi_write_png(argv[1], w, h, 4, px.data(), w * 4) ? 0 : 1;
}
