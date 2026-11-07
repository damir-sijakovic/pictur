// Emboss: the picture pressed into grey metal, lit from one side.
// uParam1: Strength = 50
// uParam2: Light angle = 37

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    float a = uParam2 * 6.2831853;
    vec2 d = vec2(cos(a), sin(a));
    vec3 lum = vec3(0.299, 0.587, 0.114);
    float before = dot(around(-d.x, -d.y).rgb, lum);
    float after = dot(around(d.x, d.y).rgb, lum);
    float v = 0.5 + (before - after) * uParam1 * 4.0;
    return vec4(vec3(v), color.a);
}
