// Sharpen: edges made crisper (unsharp mask).
// uParam1: Amount = 40
// uParam2: Radius = 10

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float r = 1.0 + uParam2 * 9.0;
    vec4 blur = (around(-r, 0.0) + around(r, 0.0) + around(0.0, -r) + around(0.0, r)) * 0.25;
    vec3 c = color.rgb + (color.rgb - blur.rgb) * uParam1 * 4.0;
    return vec4(c, color.a);
}
