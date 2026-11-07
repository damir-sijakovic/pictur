// Pixelate: the picture in big square blocks.
// uParam1: Block size = 20

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float size = 2.0 + floor(uParam1 * 62.0);
    vec2 cell = floor(pos / size) * size + size * 0.5;
    return pixelAt(cell);
}
