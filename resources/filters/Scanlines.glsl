// Scanlines: dark lines across, as an old monitor.
// uParam1: Darkness = 50
// uParam2: Spacing = 10

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float spacing = 2.0 + floor(uParam2 * 18.0);
    float line = step(mod(pos.y, spacing), spacing * 0.5);
    return vec4(color.rgb * (1.0 - line * uParam1), color.a);
}
