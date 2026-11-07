// Sepia: warm brown tones, as an old photograph.
// uParam1: Amount = 100

vec4 effect(vec4 color, vec2 pos, vec2 uv)
{
    vec3 s = vec3(dot(color.rgb, vec3(0.393, 0.769, 0.189)),
                  dot(color.rgb, vec3(0.349, 0.686, 0.168)),
                  dot(color.rgb, vec3(0.272, 0.534, 0.131)));
    return vec4(mix(color.rgb, s, uParam1), color.a);
}
