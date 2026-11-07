// Vignette: the corners darkened.
// uParam1: Amount = 60
// uParam2: Size = 50

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float d = length((uv - 0.5) * vec2(uResolution.x / uResolution.y, 1.0));
    float edge = 0.2 + uParam2 * 0.6;
    float v = 1.0 - smoothstep(edge, edge + 0.5, d) * uParam1;
    return vec4(color.rgb * v, color.a);
}
