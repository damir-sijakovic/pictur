// Wave: the picture rippled across and down.
// uParam1: Amplitude = 30
// uParam2: Wavelength = 40

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float amp = uParam1 * 30.0;
    float len = 8.0 + uParam2 * 200.0;
    vec2 p = pos + vec2(sin(pos.y / len * 6.2831853), cos(pos.x / len * 6.2831853)) * amp;
    return pixelAt(p);
}
