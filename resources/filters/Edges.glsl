// Edges: the outlines of things (Sobel), bright on black.
// uParam1: Strength = 50
// uParam2: Keep colour = 0

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    vec3 lum = vec3(0.299, 0.587, 0.114);
    float tl = dot(around(-1.0, -1.0).rgb, lum), t = dot(around(0.0, -1.0).rgb, lum), tr = dot(around(1.0, -1.0).rgb, lum);
    float l = dot(around(-1.0, 0.0).rgb, lum), r = dot(around(1.0, 0.0).rgb, lum);
    float bl = dot(around(-1.0, 1.0).rgb, lum), b = dot(around(0.0, 1.0).rgb, lum), br = dot(around(1.0, 1.0).rgb, lum);
    float gx = (tr + 2.0 * r + br) - (tl + 2.0 * l + bl);
    float gy = (bl + 2.0 * b + br) - (tl + 2.0 * t + tr);
    float e = clamp(length(vec2(gx, gy)) * uParam1 * 4.0, 0.0, 1.0);
    return vec4(mix(vec3(e), color.rgb * e, uParam2), color.a);
}
