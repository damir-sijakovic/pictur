// Pictur - Effects > User Defined
//
// effect() runs once for every pixel and returns its new
// colour: red, green, blue, alpha, each 0..1.
//   color   this pixel's colour
//   pos     where it is, in image pixels
//           (0,0 the top left; y grows downward)
//   uv      pos over the image's size (0..1)
//
// Also there:
//   pixelAt(vec2 p), pixelAt(x, y)  the image at any place
//   around(dx, dy)          the image dx, dy pixels away
//   uResolution             the image's width and height
//   uParam1 .. uParam4      the four values below, 0..1
//   uForeground, uBackground  the two colours
//
// A line "// uParam1: Name = 50" names a value and sets
// where it starts.
//
// uParam1: Brightness = 50
// uParam2: Contrast = 50

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float brightness = (uParam1 - 0.5) * 2.0;   // -1 .. 1
    float contrast = uParam2 * 2.0;             //  0 .. 2
    vec3 c = (color.rgb - 0.5) * contrast + 0.5 + brightness * 0.5;
    return vec4(c, color.a);
}
