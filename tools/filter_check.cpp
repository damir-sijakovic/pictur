// Runs Gaussian Blur on an image, to compare with GIMP or a reference.
// usage: filter_check in.png out.png sizeX sizeY auto|iir|fir none|clamp
#include "doc/Filter.hpp"
#include "doc/ImageFile.hpp"

#include <stb_image_write.h>

#include <cstdlib>
#include <string>

using namespace pictur::doc;

int main(int argc, char** argv)
{
    if (argc < 7)
        return 1;
    PatternImage in;
    if (!LoadImageFile(argv[1], in))
        return 2;
    const std::string f = argv[5], a = argv[6];
    GaussianBlur(in.px, in.width, in.height, std::atof(argv[3]), std::atof(argv[4]),
        f == "iir" ? GaussFilter::Iir : f == "fir" ? GaussFilter::Fir : GaussFilter::Auto, a == "none" ? Abyss::None : Abyss::Clamp);
    return stbi_write_png(argv[2], in.width, in.height, 4, in.px.data(), in.width * 4) ? 0 : 1;
}
