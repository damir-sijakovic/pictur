// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Warps an image's content onto a quad, to compare with Paint Shop Pro 7's Deform tool.
// usage: deform_check in.png out.png x0,y0 x1,y1 x2,y2 x3,y3   (corners: top-left, top-right, bottom-right, bottom-left)
#include "doc/Deform.hpp"
#include "doc/ImageFile.hpp"

#include <stb_image_write.h>

#include <cstdio>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 7)
        return 1;
    PatternImage in;
    if (!LoadImageFile(argv[1], in))
        return 2;
    Quad q;
    for (int i = 0; i < 4; ++i)
        std::sscanf(argv[3 + i], "%f,%f", &q[size_t(i)].x, &q[size_t(i)].y);
    std::vector<Rgba> dst(in.px.size(), Rgba{0, 0, 0, 0});
    WarpInto(in.px, in.width, in.height, {0, 0, in.width, in.height}, q, dst, {0, 0, in.width, in.height});
    return stbi_write_png(argv[2], in.width, in.height, 4, dst.data(), in.width * 4) ? 0 : 1;
}
