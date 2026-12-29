// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Resizes or rotates an image as the Image menu does, to compare with Paint Shop Pro 7.
// usage: transform_check in.png out.png resize W H smart|bilinear|bicubic|pixel
//        transform_check in.png out.png rotate DEGREES   (clockwise; corners filled white)
#include "doc/ImageFile.hpp"
#include "doc/Transform.hpp"

#include <stb_image_write.h>

#include <cstdlib>
#include <string>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 5)
        return 1;
    PatternImage in;
    if (!LoadImageFile(argv[1], in))
        return 2;
    const std::string op = argv[3];
    std::vector<Rgba> out;
    int w = 0, h = 0;
    if (op == "resize" && argc >= 7) {
        w = std::atoi(argv[4]);
        h = std::atoi(argv[5]);
        const std::string t = argv[6];
        const ResizeType type = t == "bilinear" ? ResizeType::Bilinear : t == "bicubic" ? ResizeType::Bicubic : t == "pixel" ? ResizeType::Pixel
                                                                                                                : ResizeType::Smart;
        out = ResamplePixels(in.px, in.width, in.height, w, h, type);
    } else if (op == "rotate") {
        const double deg = std::atof(argv[4]);
        RotatedSize(in.width, in.height, deg, w, h);
        out = RotatePixels(in.px, in.width, in.height, deg, w, h, Rgba{255, 255, 255, 255});
    } else
        return 1;
    return stbi_write_png(argv[2], w, h, 4, out.data(), w * 4) ? 0 : 1;
}
