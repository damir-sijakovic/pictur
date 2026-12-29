// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Applies Retouch dabs to an image, to compare with Paint Shop Pro 7 screenshots.
// usage: retouch_check in.png out.png mode opacity size hardness shape x,y [x,y ...]
//   points prefixed with '+' start a new stroke; others continue it (drag)
#include "doc/Retouch.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 9) {
        std::fprintf(stderr, "usage: %s in.png out.png mode opacity size hardness shape x,y...\n", argv[0]);
        return 1;
    }
    int w, h, n;
    unsigned char* data = stbi_load(argv[1], &w, &h, &n, 4);
    if (!data)
        return 1;
    Document doc(w, h, false, 0xFFFFFF);
    std::memcpy(doc.Current().px.data(), data, size_t(w) * h * 4);
    stbi_image_free(data);
    doc.BeginEdit();

    BrushSettings b;
    b.opacity = std::atoi(argv[4]);
    b.size = std::atoi(argv[5]);
    b.hardness = std::atoi(argv[6]);
    b.shape = BrushShape(std::atoi(argv[7]));
    b.step = 25;
    std::unique_ptr<RetouchStroke> stroke;
    for (int i = 8; i < argc; ++i) {
        const bool fresh = argv[i][0] == '+';
        float x = 0, y = 0;
        std::sscanf(argv[i] + fresh, "%f,%f", &x, &y);
        if (!stroke || fresh) {
            stroke = std::make_unique<RetouchStroke>(doc, b, RetouchMode(std::atoi(argv[3])), Rgba{226, 32, 0, 255}, false);
            stroke->MoveTo(x, y);
        } else {
            stroke->LineTo(x, y);
        }
    }
    return stbi_write_png(argv[2], w, h, 4, doc.Current().px.data(), w * 4) ? 0 : 1;
}
