// Chromatic Shift: red and blue pulled apart from the middle, as a cheap lens.
// uParam1: Offset = 30

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    vec2 dir = (uv - 0.5) * uParam1 * 30.0;
    float r = pixelAt(pos + dir).r;
    float b = pixelAt(pos - dir).b;
    return vec4(r, color.g, b, color.a);
}
