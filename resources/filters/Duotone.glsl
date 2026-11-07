// Duotone: dark parts in the foreground colour, light parts in the background colour.
// uParam1: Contrast = 50

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float l = dot(color.rgb, vec3(0.299, 0.587, 0.114));
    l = clamp((l - 0.5) * (0.5 + uParam1 * 2.0) + 0.5, 0.0, 1.0);
    return vec4(mix(uForeground.rgb, uBackground.rgb, l), color.a);
}
