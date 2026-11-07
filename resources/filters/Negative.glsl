// Negative: each colour turned into its opposite.
// uParam1: Amount = 100

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    return vec4(mix(color.rgb, 1.0 - color.rgb, uParam1), color.a);
}
