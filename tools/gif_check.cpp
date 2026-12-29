// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
// Writes animated GIFs of a made-up layered image with File > Export > GIF Animation's encoder, to check them with
// other decoders. usage: gif_check out-dir
#include "doc/GifAnimation.hpp"
#include "doc/PicturFile.hpp"

#include <cmath>
#include <cstdio>
#include <string>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 2)
        return 1;
    const std::string dir = argv[1];
    const int w = 120, h = 90;
    Document d(w, h, true, 0xFFFFFF);
    // Five frames: a gradient square moving right over a transparent background, a half-transparent disc.
    for (int f = 0; f < 5; ++f) {
        const int index = f == 0 ? 0 : d.AddLayer("Frame" + std::to_string(f + 1) + (f == 2 ? " (300ms)" : ""));
        Layer& l = d.Layers()[size_t(index)];
        l.px.assign(size_t(w) * h, Rgba{0, 0, 0, 0});
        for (int y = 20; y < 60; ++y)
            for (int x = 10 + f * 15; x < 50 + f * 15; ++x)
                l.px[size_t(y) * w + x] = {uint8_t(x * 2), uint8_t(y * 2), uint8_t(255 - x), 255};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (std::hypot(x - 100, y - 70) < 12)
                    l.px[size_t(y) * w + x] = {255, 0, 0, uint8_t(f % 2 ? 255 : 100)};
    }
    struct Case {
        const char* name;
        GifAnimationOptions o;
    };
    std::vector<Case> cases;
    cases.push_back({"plain", {}});
    GifAnimationOptions o;
    o.optimize = false;
    cases.push_back({"whole", o});
    o = {};
    o.transparent = false;
    o.background = 0x2040A0;
    cases.push_back({"opaque", o});
    o = {};
    o.combine = true;
    o.pingPong = true;
    o.dither = Dither::None;
    o.colors = 16;
    cases.push_back({"combine16", o});
    o = {};
    o.paletteKind = 1;
    o.loopForever = false;
    o.plays = 3;
    cases.push_back({"octree", o});
    int failed = 0;
    for (const Case& c : cases) {
        std::string error;
        const std::string path = dir + "/" + c.name + ".gif";
        if (!SaveGifAnimation(d, path, c.o, error)) {
            std::printf("%s: %s\n", c.name, error.c_str());
            ++failed;
        }
        // The frames as they should look, for comparing.
        std::vector<GifFrameRgba> frames = GifFrames(d, c.o);
        std::vector<std::vector<uint8_t>> index;
        int t = -1;
        const std::vector<Rgba> palette = QuantizeGifFrames(frames, w, h, c.o, index, t);
        FILE* f = std::fopen((dir + "/" + c.name + ".raw").c_str(), "wb");
        for (const auto& frame : index)
            for (uint8_t v : frame) {
                const Rgba p = int(v) == t ? Rgba{0, 0, 0, 0} : palette[v];
                std::fwrite(&p, 4, 1, f);
            }
        std::fclose(f);
        std::printf("%s: %zu frames\n", c.name, index.size());
    }
    std::string error;
    if (!SavePicturFile(d, dir + "/anim.pictur", error, 3))
        std::printf("anim.pictur: %s\n", error.c_str());
    return failed;
}
