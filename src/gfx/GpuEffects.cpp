// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
#include "gfx/GpuEffects.hpp"
#include "gfx/GpuOilPaint.hpp"

#include "doc/Filter.hpp"

#define GLFW_INCLUDE_ES3
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>

namespace pictur::gpu {

namespace {

std::thread::id g_thread;
bool g_installed = false;

// Every pass draws one triangle over the whole target from the vertex number alone.
constexpr const char* kVertex = "#version 300 es\n"
                                "void main() {\n"
                                "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                                "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
                                "}\n";

constexpr const char* kHeader = "#version 300 es\n"
                                "precision highp float;\nprecision highp int;\n"
                                "uniform sampler2D src;\n"
                                "out vec4 color;\n";

// Straight alpha (8 bits) to premultiplied (half float).
constexpr const char* kPremultiply = "void main() {\n"
                                     "    vec4 c = texelFetch(src, ivec2(gl_FragCoord.xy), 0);\n"
                                     "    color = vec4(c.rgb * c.a, c.a);\n"
                                     "}\n";

// One direction of the Gaussian. Pairs of weights are fetched with one linear-filtered sample placed between their
// two pixels, by their weights (the sample is then their weighted mix), halving the fetches. zeroEdges: past the
// picture is nothing. unpremultiply: the result back to straight alpha (the last pass).
constexpr const char* kGaussian = "uniform vec2 texel;\n"
                                  "uniform vec2 dir;\n"
                                  "uniform float sigma;\n"
                                  "uniform int reach;\n"
                                  "uniform bool zeroEdges;\n"
                                  "uniform bool unpremultiply;\n"
                                  "vec4 fetch(vec2 uv) {\n"
                                  "    if (zeroEdges && (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))))\n"
                                  "        return vec4(0.0);\n"
                                  "    return texture(src, uv);\n"
                                  "}\n"
                                  "void main() {\n"
                                  "    vec2 uv = gl_FragCoord.xy * texel;\n"
                                  "    float k = -1.0 / (2.0 * sigma * sigma);\n"
                                  "    vec4 sum = texture(src, uv);\n"
                                  "    float total = 1.0;\n"
                                  "    for (int i = 1; i <= reach; i += 2) {\n"
                                  "        float a = exp(float(i * i) * k);\n"
                                  "        float b = i + 1 <= reach ? exp(float((i + 1) * (i + 1)) * k) : 0.0;\n"
                                  "        float w = a + b;\n"
                                  "        vec2 off = (float(i) + b / w) * dir * texel;\n"
                                  "        sum += w * (fetch(uv + off) + fetch(uv - off));\n"
                                  "        total += 2.0 * w;\n"
                                  "    }\n"
                                  "    sum /= total;\n"
                                  "    color = unpremultiply ? (sum.a > 0.5 / 255.0 ? vec4(sum.rgb / sum.a, sum.a) : vec4(0.0)) : sum;\n"
                                  "}\n";

// Straight alpha to premultiplied on a larger canvas, the picture 'offset' in: around it its edge pixels repeated
// (or nothing, zeroEdges), as far as a large blur reaches.
constexpr const char* kPremultiplyPadded = "uniform ivec2 offset;\n"
                                           "uniform ivec2 size;\n"
                                           "uniform bool zeroEdges;\n"
                                           "void main() {\n"
                                           "    ivec2 p = ivec2(gl_FragCoord.xy) - offset;\n"
                                           "    if (zeroEdges && (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, size)))) {\n"
                                           "        color = vec4(0.0);\n"
                                           "        return;\n"
                                           "    }\n"
                                           "    vec4 c = texelFetch(src, clamp(p, ivec2(0), size - 1), 0);\n"
                                           "    color = vec4(c.rgb * c.a, c.a);\n"
                                           "}\n";

// Half size: each pixel the average of the 2 x 2 below it (one linear-filtered sample at their shared corner).
constexpr const char* kHalve = "uniform vec2 texel;\n" // of the target
                               "void main() { color = texture(src, gl_FragCoord.xy * texel); }\n";

// Back to full size (linear filtering), to straight alpha, for the 8-bit output; the picture lies 'offset' into the
// (padded) canvas of size 'canvas' (in full-size pixels).
constexpr const char* kExpand = "uniform vec2 offset;\n"
                                "uniform vec2 canvas;\n"
                                "void main() {\n"
                                "    vec4 c = texture(src, (gl_FragCoord.xy + offset) / canvas);\n"
                                "    color = c.a > 0.5 / 255.0 ? vec4(c.rgb / c.a, c.a) : vec4(0.0);\n"
                                "}\n";

// Motion blur: 'count' samples 'step' apart (texture coordinates) along the line, centred; to straight alpha.
constexpr const char* kMotion = "uniform vec2 texel;\n"
                                "uniform vec2 step;\n"
                                "uniform int count;\n"
                                "void main() {\n"
                                "    vec2 uv = gl_FragCoord.xy * texel;\n"
                                "    vec4 sum = vec4(0.0);\n"
                                "    float middle = float(count - 1) * 0.5;\n"
                                "    for (int i = 0; i < count; ++i)\n"
                                "        sum += texture(src, uv + (float(i) - middle) * step);\n"
                                "    sum /= float(count);\n"
                                "    color = sum.a > 0.5 / 255.0 ? vec4(sum.rgb / sum.a, sum.a) : vec4(0.0);\n"
                                "}\n";

// One direction of a box: 'radius' pixels each way, every one counting the same (texelFetch, the edge pixels repeated).
// unpremultiply: to straight alpha (the last pass).
constexpr const char* kBox = "uniform ivec2 dir;\n"
                             "uniform int radius;\n"
                             "uniform bool unpremultiply;\n"
                             "void main() {\n"
                             "    ivec2 p = ivec2(gl_FragCoord.xy), last = textureSize(src, 0) - 1;\n"
                             "    vec4 sum = vec4(0.0);\n"
                             "    for (int i = -radius; i <= radius; ++i)\n"
                             "        sum += texelFetch(src, clamp(p + i * dir, ivec2(0), last), 0);\n"
                             "    sum /= float(2 * radius + 1);\n"
                             "    color = unpremultiply ? (sum.a > 0.5 / 255.0 ? vec4(sum.rgb / sum.a, sum.a) : vec4(0.0)) : sum;\n"
                             "}\n";

// A small kernel (up to 5 x 5, 'size' across, weights row by row), the edge pixels repeated; to straight alpha.
constexpr const char* kKernel = "uniform float weights[25];\n"
                                "uniform int size;\n"
                                "void main() {\n"
                                "    ivec2 p = ivec2(gl_FragCoord.xy), last = textureSize(src, 0) - 1;\n"
                                "    int r = size / 2;\n"
                                "    vec4 sum = vec4(0.0);\n"
                                "    for (int y = -r; y <= r; ++y)\n"
                                "        for (int x = -r; x <= r; ++x)\n"
                                "            sum += weights[(y + r) * size + (x + r)] * texelFetch(src, clamp(p + ivec2(x, y), ivec2(0), last), 0);\n"
                                "    color = sum.a > 0.5 / 255.0 ? vec4(sum.rgb / sum.a, sum.a) : vec4(0.0);\n"
                                "}\n";

// AMD FidelityFX CAS (MIT licence, Copyright (c) Advanced Micro Devices, Inc.), on the straight colours; see
// doc::SmartSharpen.
constexpr const char* kCas = "uniform float peak;\n"
                             "vec3 at(ivec2 p) { return texelFetch(src, clamp(p, ivec2(0), textureSize(src, 0) - 1), 0).rgb; }\n"
                             "void main() {\n"
                             "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
                             "    vec3 a = at(p + ivec2(-1, -1)), b = at(p + ivec2(0, -1)), c = at(p + ivec2(1, -1));\n"
                             "    vec3 d = at(p + ivec2(-1, 0)), f = at(p + ivec2(1, 0));\n"
                             "    vec3 g = at(p + ivec2(-1, 1)), h = at(p + ivec2(0, 1)), i = at(p + ivec2(1, 1));\n"
                             "    vec4 e4 = texelFetch(src, p, 0);\n"
                             "    vec3 e = e4.rgb;\n"
                             "    vec3 mn = min(min(min(d, e), min(f, b)), h);\n"
                             "    vec3 mx = max(max(max(d, e), max(f, b)), h);\n"
                             "    mn += min(mn, min(min(a, c), min(g, i)));\n"
                             "    mx += max(mx, max(max(a, c), max(g, i)));\n"
                             "    vec3 amp = sqrt(clamp(min(mn, 2.0 - mx) / max(mx, vec3(1e-5)), 0.0, 1.0));\n"
                             "    vec3 w = amp * peak;\n"
                             "    color = vec4(clamp((w * (b + d + f + h) + e) / (1.0 + 4.0 * w), 0.0, 1.0), e4.a);\n"
                             "}\n";

// Richardson-Lucy (see doc::Deblur), on straight colours in half floats: the picture as it is; the picture over the
// blurred estimate; the estimate times the blurred ratio; and the estimate out to 8 bits.
constexpr const char* kStraight = "void main() { color = texelFetch(src, ivec2(gl_FragCoord.xy), 0); }\n";
constexpr const char* kRatio = "uniform sampler2D seen;\n" // src: the estimate blurred
                               "void main() {\n"
                               "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
                               "    vec4 s = texelFetch(seen, p, 0);\n"
                               "    color = vec4(s.rgb / max(texelFetch(src, p, 0).rgb, vec3(1e-3)), s.a);\n"
                               "}\n";
constexpr const char* kUpdate = "uniform sampler2D ratio;\n" // src: the estimate
                                "void main() {\n"
                                "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
                                "    vec4 e = texelFetch(src, p, 0);\n"
                                "    color = vec4(clamp(e.rgb * texelFetch(ratio, p, 0).rgb, 0.0, 2.0), e.a);\n"
                                "}\n";
constexpr const char* kOut = "void main() { color = clamp(texelFetch(src, ivec2(gl_FragCoord.xy), 0), 0.0, 1.0); }\n";

// Non-local means (see doc::TexturePreservingSmooth), from the 8-bit picture into the 8-bit output.
constexpr const char* kNlMeans = "uniform float inv;\n"
                                 "vec3 at(ivec2 p) { return texelFetch(src, clamp(p, ivec2(0), textureSize(src, 0) - 1), 0).rgb; }\n"
                                 "void main() {\n"
                                 "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
                                 "    vec3 sum = vec3(0.0);\n"
                                 "    float total = 0.0;\n"
                                 "    for (int sy = -3; sy <= 3; ++sy)\n"
                                 "        for (int sx = -3; sx <= 3; ++sx) {\n"
                                 "            float d = 0.0;\n"
                                 "            for (int py = -1; py <= 1; ++py)\n"
                                 "                for (int px = -1; px <= 1; ++px) {\n"
                                 "                    vec3 e = at(p + ivec2(px, py)) - at(p + ivec2(sx + px, sy + py));\n"
                                 "                    d += dot(e, e);\n"
                                 "                }\n"
                                 "            float w = exp(-d / 27.0 * inv);\n"
                                 "            sum += w * at(p + ivec2(sx, sy));\n"
                                 "            total += w;\n"
                                 "        }\n"
                                 "    color = vec4(sum / total, texelFetch(src, p, 0).a);\n"
                                 "}\n";

GLuint Compile(GLenum type, const std::string& source)
{
    const GLuint shader = glCreateShader(type);
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        std::fprintf(stderr, "GPU effect shader: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

// What the effects keep on the GPU.
struct State {
    std::map<std::string, GLuint> programs; // by name
    GLuint vao = 0;
    GLuint input = 0;                       // the picture, 8 bits
    std::array<GLuint, 2> work{};           // half-float textures, ping-pong
    GLuint output = 0;                      // 8 bits, read back
    std::array<GLuint, 3> fbo{};            // for work[0], work[1], output
    int width = 0, height = 0;
    int floatTargets = -1;                  // -1: not checked yet
    GLuint pack = 0;                        // pixel buffer for reading back
    GLsizeiptr packBytes = 0;
} g;

// Effects > User Defined: compiled sources (a few kept: the previews' and the image's are the same), and why each failed.
std::map<std::string, std::pair<GLuint, std::string>> g_user;

GLuint Program(const std::string& name, const char* body)
{
    if (const auto it = g.programs.find(name); it != g.programs.end())
        return it->second;
    GLuint program = 0;
    const GLuint vs = Compile(GL_VERTEX_SHADER, kVertex), fs = vs ? Compile(GL_FRAGMENT_SHADER, std::string(kHeader) + body) : 0;
    if (vs && fs) {
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            glDeleteProgram(program);
            program = 0;
        }
    }
    if (vs)
        glDeleteShader(vs);
    if (fs)
        glDeleteShader(fs);
    g.programs[name] = program; // 0 is remembered too: no second try
    return program;
}

bool FloatTargets()
{
    if (g.floatTargets < 0) {
        g.floatTargets = 0;
        GLint count = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &count);
        for (GLint i = 0; i < count; ++i) {
            const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
            if (e && (std::strcmp(e, "GL_EXT_color_buffer_float") == 0 || std::strcmp(e, "GL_EXT_color_buffer_half_float") == 0))
                g.floatTargets = 1;
        }
    }
    return g.floatTargets == 1;
}

void FreeLevels();

void FreeTextures()
{
    FreeLevels();
    for (GLuint* t : {&g.input, &g.work[0], &g.work[1], &g.output})
        if (*t) {
            glDeleteTextures(1, t);
            *t = 0;
        }
    for (GLuint& f : g.fbo)
        if (f) {
            glDeleteFramebuffers(1, &f);
            f = 0;
        }
    g.width = g.height = 0;
}

GLuint MakeTexture(GLenum internal, GLenum format, GLenum type, int w, int h)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GLint(internal), w, h, 0, format, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

// Half-float targets of other sizes (the smaller levels of a large blur), two of each size, kept.
struct Target {
    GLuint texture = 0, fbo = 0;
};
std::map<std::pair<int, int>, std::array<Target, 2>> g_levels;

const std::array<Target, 2>& Level(int w, int h)
{
    auto& level = g_levels[{w, h}];
    for (Target& t : level)
        if (!t.texture) {
            t.texture = MakeTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h);
            glGenFramebuffers(1, &t.fbo);
            glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
        }
    return level;
}

void FreeLevels()
{
    for (auto& [size, level] : g_levels)
        for (Target& t : level) {
            glDeleteTextures(1, &t.texture);
            glDeleteFramebuffers(1, &t.fbo);
        }
    g_levels.clear();
}

// The textures and targets for a w x h picture.
bool Targets(int w, int h)
{
    if (g.width == w && g.height == h)
        return true;
    FreeTextures();
    g.input = MakeTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h);
    g.work[0] = MakeTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h);
    g.work[1] = MakeTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h);
    g.output = MakeTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h);
    glGenFramebuffers(3, g.fbo.data());
    const std::array<GLuint, 3> targets{g.work[0], g.work[1], g.output};
    for (size_t i = 0; i < 3; ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, g.fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, targets[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            FreeTextures();
            return false;
        }
    }
    g.width = w;
    g.height = h;
    return true;
}

// The GL state NanoVG (and the rest of Pictur) counts on, put back when a run ends. NanoVG sets most of its state at
// each flush, but remembers the bound texture and expects the default pixel-store settings.
class SavedState {
public:
    SavedState()
    {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo_);
        glGetIntegerv(GL_VIEWPORT, viewport_);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program_);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao_);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &unit_);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture_);
        for (size_t i = 0; i < caps_.size(); ++i)
            on_[i] = glIsEnabled(caps_[i]);
        for (GLenum cap : caps_)
            glDisable(cap);
    }
    ~SavedState()
    {
        glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fbo_));
        glViewport(viewport_[0], viewport_[1], viewport_[2], viewport_[3]);
        glUseProgram(GLuint(program_));
        glBindVertexArray(GLuint(vao_));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, GLuint(texture_));
        glActiveTexture(GLenum(unit_));
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        for (size_t i = 0; i < caps_.size(); ++i)
            on_[i] ? glEnable(caps_[i]) : glDisable(caps_[i]);
    }

private:
    GLint fbo_ = 0, viewport_[4] = {}, program_ = 0, vao_ = 0, unit_ = 0, texture_ = 0;
    std::array<GLenum, 5> caps_{GL_BLEND, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_DEPTH_TEST, GL_CULL_FACE};
    std::array<GLboolean, 5> on_{};
};

// A pass: 'program' reading 'from' into framebuffer 'fbo' (its uniforms set by the caller after this binds it).
void Pass(GLuint program, GLuint from, GLuint fbo, int w = 0, int h = 0)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, w ? w : g.width, h ? h : g.height);
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, from);
    glUniform1i(glGetUniformLocation(program, "src"), 0);
}

void Draw()
{
    glBindVertexArray(g.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

// Ready to run on w x h: the right thread, float targets, a size a texture can have.
bool Ready(int w, int h)
{
    if (!g_installed || std::this_thread::get_id() != g_thread || w <= 0 || h <= 0)
        return false;
    GLint max = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
    return w <= max && h <= max && FloatTargets();
}

bool Upload(const std::vector<doc::Rgba>& px, int w, int h)
{
    if (!Targets(w, h))
        return false;
    if (!g.vao)
        glGenVertexArrays(1, &g.vao);
    glBindTexture(GL_TEXTURE_2D, g.input);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    return true;
}

// Through a pixel buffer: the driver copies out by DMA, and the mapping hands the pixels over.
void ReadBack(std::vector<doc::Rgba>& px)
{
    glBindFramebuffer(GL_FRAMEBUFFER, g.fbo[2]);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    const GLsizeiptr bytes = GLsizeiptr(px.size() * sizeof(doc::Rgba));
    if (!g.pack)
        glGenBuffers(1, &g.pack);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g.pack);
    if (g.packBytes != bytes) {
        glBufferData(GL_PIXEL_PACK_BUFFER, bytes, nullptr, GL_STREAM_READ);
        g.packBytes = bytes;
    }
    glReadPixels(0, 0, g.width, g.height, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    if (const void* data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, bytes, GL_MAP_READ_BIT)) {
        std::memcpy(px.data(), data, size_t(bytes));
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

bool DeblurHook(std::vector<doc::Rgba>& px, int w, int h, double radius, int iterations)
{
    return pictur::gpu::Deblur(px, w, h, radius, iterations);
}

bool TextureSmoothHook(std::vector<doc::Rgba>& px, int w, int h, int amount)
{
    return pictur::gpu::TextureSmooth(px, w, h, amount);
}

bool SmartSharpenHook(std::vector<doc::Rgba>& px, int w, int h, int amount)
{
    return pictur::gpu::SmartSharpen(px, w, h, amount);
}

bool BoxHook(std::vector<doc::Rgba>& px, int w, int h, int aperture)
{
    return pictur::gpu::BoxBlur(px, w, h, aperture);
}

bool ConvolveHook(std::vector<doc::Rgba>& px, int w, int h, const std::vector<float>& kernel, int size)
{
    return pictur::gpu::Convolve(px, w, h, kernel, size);
}

bool MotionHook(std::vector<doc::Rgba>& px, int w, int h, double angle, double length)
{
    return pictur::gpu::MotionBlur(px, w, h, angle, length);
}

bool BlurHook(std::vector<doc::Rgba>& px, int w, int h, double radius, bool clampEdges)
{
    return pictur::gpu::GaussianBlur(px, w, h, radius, clampEdges);
}

} // namespace

void Install()
{
    g_thread = std::this_thread::get_id();
    g_installed = true;
    doc::SetGpuGaussianBlur(&BlurHook);
    doc::SetGpuMotionBlur(&MotionHook);
    doc::SetGpuBoxBlur(&BoxHook);
    doc::SetGpuSmartSharpen(&SmartSharpenHook);
    doc::SetGpuDeblur(&DeblurHook);
    doc::SetGpuTextureSmooth(&TextureSmoothHook);
    doc::SetGpuConvolve(&ConvolveHook);
}

void Release()
{
    if (!g_installed)
        return;
    doc::SetGpuGaussianBlur(nullptr);
    doc::SetGpuMotionBlur(nullptr);
    doc::SetGpuBoxBlur(nullptr);
    doc::SetGpuSmartSharpen(nullptr);
    doc::SetGpuDeblur(nullptr);
    doc::SetGpuTextureSmooth(nullptr);
    doc::SetGpuConvolve(nullptr);
    OilRelease();
    FreeTextures();
    for (auto& [name, program] : g.programs)
        if (program)
            glDeleteProgram(program);
    g.programs.clear();
    for (auto& [text, entry] : g_user)
        if (entry.first)
            glDeleteProgram(entry.first);
    g_user.clear();
    if (g.vao)
        glDeleteVertexArrays(1, &g.vao);
    g.vao = 0;
    if (g.pack)
        glDeleteBuffers(1, &g.pack);
    g.pack = 0;
    g.packBytes = 0;
    g_installed = false;
}

bool GaussianBlur(std::vector<doc::Rgba>& px, int width, int height, double radius, bool clampEdges)
{
    if (radius <= 0)
        return true;
    if (!Ready(width, height) || px.size() != size_t(width) * height)
        return false;
    while (glGetError() != GL_NO_ERROR) {
    } // errors from before are not this run's
    SavedState saved;
    const GLuint premultiply = Program("premultiply", kPremultiply), gaussian = Program("gaussian", kGaussian);
    if (!premultiply || !gaussian || !Upload(px, width, height))
        return false;
    Pass(premultiply, g.input, g.fbo[0]);
    Draw();
    auto blur = [&](GLuint from, GLuint fbo, int w, int h, double sigma, float dx, float dy, bool last) {
        Pass(gaussian, from, fbo, w, h);
        glUniform2f(glGetUniformLocation(gaussian, "texel"), 1.f / float(w), 1.f / float(h));
        glUniform2f(glGetUniformLocation(gaussian, "dir"), dx, dy);
        glUniform1f(glGetUniformLocation(gaussian, "sigma"), float(sigma));
        // Out to where the weights fall below 1/1000 of the centre's.
        glUniform1i(glGetUniformLocation(gaussian, "reach"), std::max(1, int(std::ceil(3.72 * sigma))));
        glUniform1i(glGetUniformLocation(gaussian, "zeroEdges"), clampEdges ? 0 : 1);
        glUniform1i(glGetUniformLocation(gaussian, "unpremultiply"), last ? 1 : 0);
        Draw();
    };
    // A large blur at a smaller size: halved 'levels' times (each pixel the average of 2 x 2), blurred there, then
    // scaled back up (linear filtering). Halving to 1/s is a box s wide (variance (s^2 - 1) / 12), scaling up a tent
    // (s^2 / 6): the blur at the small size makes up the rest, and stays at least 2 of its pixels wide so the
    // scaling up is smooth.
    int levels = 0;
    while (radius / double(2 << levels) >= 2.0 && (width >> (levels + 1)) >= 8 && (height >> (levels + 1)) >= 8)
        ++levels;
    if (levels == 0) {
        blur(g.work[0], g.fbo[1], width, height, radius, 1, 0, false); // across
        blur(g.work[1], g.fbo[2], width, height, radius, 0, 1, true);  // down, into the 8-bit output
    } else {
        const GLuint halve = Program("halve", kHalve), expand = Program("expand", kExpand), padded = Program("premultiplyPadded", kPremultiplyPadded);
        if (!halve || !expand || !padded)
            return false;
        // The picture on a canvas wider by the blur's reach on every side, a whole number of small pixels across, so
        // its edges at the small size are the real edges repeated (not averaged into the picture's own).
        const int scale = 1 << levels;
        const int pad = (int(std::ceil(3.72 * radius)) + scale - 1) / scale * scale;
        const int canvasW = (width + 2 * pad + scale - 1) / scale * scale, canvasH = (height + 2 * pad + scale - 1) / scale * scale;
        const auto& full = Level(canvasW, canvasH);
        Pass(padded, g.input, full[0].fbo, canvasW, canvasH);
        glUniform2i(glGetUniformLocation(padded, "offset"), pad, pad);
        glUniform2i(glGetUniformLocation(padded, "size"), width, height);
        glUniform1i(glGetUniformLocation(padded, "zeroEdges"), clampEdges ? 0 : 1);
        Draw();
        GLuint from = full[0].texture;
        int w = canvasW, h = canvasH;
        for (int i = 0; i < levels; ++i) {
            w /= 2, h /= 2;
            const auto& level = Level(w, h);
            Pass(halve, from, level[0].fbo, w, h);
            glUniform2f(glGetUniformLocation(halve, "texel"), 1.f / float(w), 1.f / float(h));
            Draw();
            from = level[0].texture;
        }
        const double s = double(scale);
        const double rest = std::sqrt(std::max(0.25, radius * radius - (s * s - 1) / 12 - s * s / 6)) / s;
        const auto& level = Level(w, h);
        blur(level[0].texture, level[1].fbo, w, h, rest, 1, 0, false);
        blur(level[1].texture, level[0].fbo, w, h, rest, 0, 1, false);
        Pass(expand, level[0].texture, g.fbo[2], width, height);
        glUniform2f(glGetUniformLocation(expand, "offset"), float(pad), float(pad));
        glUniform2f(glGetUniformLocation(expand, "canvas"), float(canvasW), float(canvasH));
        Draw();
    }
    // Into a buffer of its own: a failed run leaves the picture as it was for the CPU.
    std::vector<doc::Rgba> out(px.size());
    ReadBack(out);
    if (glGetError() != GL_NO_ERROR)
        return false;
    px = std::move(out);
    return true;
}

bool MotionBlur(std::vector<doc::Rgba>& px, int width, int height, double angle, double length)
{
    if (length < 1)
        return true;
    if (!Ready(width, height) || px.size() != size_t(width) * height)
        return false;
    while (glGetError() != GL_NO_ERROR) {
    } // errors from before are not this run's
    SavedState saved;
    const GLuint premultiply = Program("premultiply", kPremultiply), motion = Program("motion", kMotion);
    if (!premultiply || !motion || !Upload(px, width, height))
        return false;
    Pass(premultiply, g.input, g.fbo[0]);
    Draw();
    // As on the CPU: samples about a pixel apart, centred. Texture rows run as the picture's (row 0 first), so y down
    // in the picture is +v.
    const double a = angle * 3.14159265358979323846 / 180;
    const int count = std::max(2, int(std::ceil(length)) + 1);
    const double spacing = length / double(count - 1);
    Pass(motion, g.work[0], g.fbo[2]);
    glUniform2f(glGetUniformLocation(motion, "texel"), 1.f / float(width), 1.f / float(height));
    glUniform2f(glGetUniformLocation(motion, "step"), float(std::sin(a) * spacing / width), float(-std::cos(a) * spacing / height));
    glUniform1i(glGetUniformLocation(motion, "count"), count);
    Draw();
    std::vector<doc::Rgba> out(px.size());
    ReadBack(out);
    if (glGetError() != GL_NO_ERROR)
        return false;
    px = std::move(out);
    return true;
}

// A run's start and end, shared by the effects below: ready, the picture uploaded and premultiplied into work[0];
// then the 8-bit output read back.
namespace {

bool Begin(const std::vector<doc::Rgba>& px, int width, int height)
{
    if (!Ready(width, height) || px.size() != size_t(width) * height)
        return false;
    while (glGetError() != GL_NO_ERROR) {
    } // errors from before are not this run's
    const GLuint premultiply = Program("premultiply", kPremultiply);
    if (!premultiply || !Upload(px, width, height))
        return false;
    Pass(premultiply, g.input, g.fbo[0]);
    Draw();
    return true;
}

bool Finish(std::vector<doc::Rgba>& px)
{
    std::vector<doc::Rgba> out(px.size());
    ReadBack(out);
    if (glGetError() != GL_NO_ERROR)
        return false;
    px = std::move(out);
    return true;
}

} // namespace

bool BoxBlur(std::vector<doc::Rgba>& px, int width, int height, int aperture)
{
    SavedState saved;
    const GLuint box = Program("box", kBox);
    if (!box || !Begin(px, width, height))
        return false;
    auto pass = [&](GLuint from, GLuint fbo, int dx, int dy, bool last) {
        Pass(box, from, fbo);
        glUniform2i(glGetUniformLocation(box, "dir"), dx, dy);
        glUniform1i(glGetUniformLocation(box, "radius"), aperture / 2);
        glUniform1i(glGetUniformLocation(box, "unpremultiply"), last ? 1 : 0);
        Draw();
    };
    pass(g.work[0], g.fbo[1], 1, 0, false);
    pass(g.work[1], g.fbo[2], 0, 1, true);
    return Finish(px);
}

bool Convolve(std::vector<doc::Rgba>& px, int width, int height, const std::vector<float>& kernel, int size)
{
    if (size < 1 || size > 5 || kernel.size() != size_t(size) * size)
        return false;
    SavedState saved;
    const GLuint program = Program("kernel", kKernel);
    if (!program || !Begin(px, width, height))
        return false;
    Pass(program, g.work[0], g.fbo[2]);
    glUniform1fv(glGetUniformLocation(program, "weights"), GLsizei(kernel.size()), kernel.data());
    glUniform1i(glGetUniformLocation(program, "size"), size);
    Draw();
    return Finish(px);
}

bool SmartSharpen(std::vector<doc::Rgba>& px, int width, int height, int amount)
{
    if (!Ready(width, height) || px.size() != size_t(width) * height)
        return false;
    while (glGetError() != GL_NO_ERROR) {
    } // errors from before are not this run's
    SavedState saved;
    const GLuint cas = Program("cas", kCas);
    if (!cas || !Upload(px, width, height))
        return false;
    // Straight from the 8-bit picture into the 8-bit output: one pass.
    Pass(cas, g.input, g.fbo[2]);
    glUniform1f(glGetUniformLocation(cas, "peak"), -1.f / (8.f - 3.f * float(std::clamp(amount, 0, 100)) / 100.f));
    Draw();
    return Finish(px);
}

bool Deblur(std::vector<doc::Rgba>& px, int width, int height, double radius, int iterations)
{
    if (!Ready(width, height) || px.size() != size_t(width) * height)
        return false;
    while (glGetError() != GL_NO_ERROR) {
    } // errors from before are not this run's
    SavedState saved;
    const GLuint straight = Program("straight", kStraight), ratio = Program("ratio", kRatio), update = Program("update", kUpdate),
                 out = Program("out", kOut), gaussian = Program("gaussian", kGaussian);
    if (!straight || !ratio || !update || !out || !gaussian || !Upload(px, width, height))
        return false;
    // The picture (kept) and the estimate (starting as the picture), and two more for the work in between.
    Target seen{g.work[0], g.fbo[0]}, estimate{g.work[1], g.fbo[1]};
    const auto& level = Level(width, height);
    Target a = level[0], b = level[1];
    Pass(straight, g.input, seen.fbo);
    Draw();
    Pass(straight, g.input, estimate.fbo);
    Draw();
    const int reach = std::max(1, int(std::ceil(3.72 * radius)));
    auto blur = [&](GLuint from, GLuint fbo, float dx, float dy) {
        Pass(gaussian, from, fbo);
        glUniform2f(glGetUniformLocation(gaussian, "texel"), 1.f / float(width), 1.f / float(height));
        glUniform2f(glGetUniformLocation(gaussian, "dir"), dx, dy);
        glUniform1f(glGetUniformLocation(gaussian, "sigma"), float(radius));
        glUniform1i(glGetUniformLocation(gaussian, "reach"), reach);
        glUniform1i(glGetUniformLocation(gaussian, "zeroEdges"), 0);
        glUniform1i(glGetUniformLocation(gaussian, "unpremultiply"), 0);
        Draw();
    };
    // A second texture for a pass, on unit 1.
    auto second = [](GLuint program, const char* name, GLuint texture) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, texture);
        glUniform1i(glGetUniformLocation(program, name), 1);
        glActiveTexture(GL_TEXTURE0);
    };
    for (int k = 0; k < iterations; ++k) {
        blur(estimate.texture, a.fbo, 1, 0);
        blur(a.texture, b.fbo, 0, 1); // the estimate blurred, in b
        Pass(ratio, b.texture, a.fbo);
        second(ratio, "seen", seen.texture);
        Draw(); // the ratio, in a
        blur(a.texture, b.fbo, 1, 0);
        blur(b.texture, a.fbo, 0, 1); // the ratio blurred, in a
        Pass(update, estimate.texture, b.fbo);
        second(update, "ratio", a.texture);
        Draw(); // the new estimate, in b
        std::swap(estimate, b);
    }
    Pass(out, estimate.texture, g.fbo[2]);
    Draw();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    return Finish(px);
}

bool TextureSmooth(std::vector<doc::Rgba>& px, int width, int height, int amount)
{
    if (!Ready(width, height) || px.size() != size_t(width) * height)
        return false;
    while (glGetError() != GL_NO_ERROR) {
    } // errors from before are not this run's
    SavedState saved;
    const GLuint program = Program("nlmeans", kNlMeans);
    if (!program || !Upload(px, width, height))
        return false;
    const float h = 0.01f + 0.0014f * float(std::clamp(amount, 1, 100));
    Pass(program, g.input, g.fbo[2]);
    glUniform1f(glGetUniformLocation(program, "inv"), 1.f / (h * h));
    Draw();
    return Finish(px);
}

// ---- User Defined -------------------------------------------------------------

namespace {

constexpr const char* kUserHeader = "#version 300 es\n"
                                    "precision highp float;\nprecision highp int;\n"
                                    "uniform sampler2D uImage;\n"
                                    "uniform vec2 uResolution;\n"
                                    "uniform float uParam1, uParam2, uParam3, uParam4;\n"
                                    "uniform vec4 uForeground, uBackground;\n"
                                    "uniform float pictur_scale;\n"
                                    "uniform vec2 pictur_origin, pictur_size;\n"
                                    "out vec4 pictur_color;\n"
                                    "vec2 pictur_pos;\n"
                                    "vec4 pixelAt(vec2 p) { return texture(uImage, (p - pictur_origin) * pictur_scale / pictur_size); }\n"
                                    "vec4 pixelAt(float x, float y) { return pixelAt(vec2(x, y)); }\n"
                                    "vec4 around(float dx, float dy) { return pixelAt(pictur_pos + vec2(dx, dy)); }\n"
                                    "#line 1\n";
constexpr const char* kUserMain = "\nvoid main() {\n"
                                  "    pictur_pos = pictur_origin + gl_FragCoord.xy / pictur_scale;\n"
                                  "    vec4 c = texelFetch(uImage, ivec2(gl_FragCoord.xy), 0);\n"
                                  "    pictur_color = clamp(effect(c, pictur_pos, pictur_pos / uResolution), 0.0, 1.0);\n"
                                  "}\n";


GLuint UserProgram(const std::string& source, std::string& error)
{
    if (const auto it = g_user.find(source); it != g_user.end()) {
        error = it->second.second;
        return it->second.first;
    }
    if (g_user.size() > 8) {
        for (auto& [text, entry] : g_user)
            if (entry.first)
                glDeleteProgram(entry.first);
        g_user.clear();
    }
    auto compile = [](GLenum type, const std::string& text, std::string& log) {
        const GLuint shader = glCreateShader(type);
        const char* p = text.c_str();
        glShaderSource(shader, 1, &p, nullptr);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char buf[4096] = {};
            glGetShaderInfoLog(shader, sizeof buf - 1, nullptr, buf);
            log = buf;
            glDeleteShader(shader);
            return GLuint(0);
        }
        return shader;
    };
    std::string log;
    GLuint program = 0;
    const GLuint vs = compile(GL_VERTEX_SHADER, kVertex, log);
    const GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, std::string(kUserHeader) + source + kUserMain, log) : 0;
    if (vs && fs) {
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            char buf[4096] = {};
            glGetProgramInfoLog(program, sizeof buf - 1, nullptr, buf);
            log = buf;
            glDeleteProgram(program);
            program = 0;
        }
    }
    if (vs)
        glDeleteShader(vs);
    if (fs)
        glDeleteShader(fs);
    // The messages tidied: no trailing blank lines.
    while (!log.empty() && (log.back() == '\n' || log.back() == '\0' || log.back() == ' '))
        log.pop_back();
    if (!program && log.empty())
        log = "The shader could not be compiled.";
    g_user[source] = {program, log};
    error = log;
    return program;
}

} // namespace

bool UserShader(std::vector<doc::Rgba>& px, int width, int height, const std::string& source, const UserShaderInputs& in, std::string& error)
{
    error.clear();
    if (!g_installed || std::this_thread::get_id() != g_thread || width <= 0 || height <= 0 || px.size() != size_t(width) * height) {
        error = "The GPU is not available for this.";
        return false;
    }
    GLint max = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
    if (width > max || height > max) {
        error = "The image is too big for the GPU.";
        return false;
    }
    SavedState saved;
    while (glGetError() != GL_NO_ERROR) {
    }
    const GLuint program = UserProgram(source, error);
    if (!program || !Upload(px, width, height))
        return false;
    Pass(program, g.input, g.fbo[2]);
    glUniform1i(glGetUniformLocation(program, "uImage"), 0);
    glUniform2f(glGetUniformLocation(program, "uResolution"), float(std::max(in.imageWidth, 1)), float(std::max(in.imageHeight, 1)));
    glUniform1f(glGetUniformLocation(program, "uParam1"), in.params[0]);
    glUniform1f(glGetUniformLocation(program, "uParam2"), in.params[1]);
    glUniform1f(glGetUniformLocation(program, "uParam3"), in.params[2]);
    glUniform1f(glGetUniformLocation(program, "uParam4"), in.params[3]);
    glUniform4fv(glGetUniformLocation(program, "uForeground"), 1, in.foreground);
    glUniform4fv(glGetUniformLocation(program, "uBackground"), 1, in.background);
    glUniform1f(glGetUniformLocation(program, "pictur_scale"), in.scale > 0 ? in.scale : 1.f);
    glUniform2f(glGetUniformLocation(program, "pictur_origin"), in.originX, in.originY);
    glUniform2f(glGetUniformLocation(program, "pictur_size"), float(width), float(height));
    Draw();
    std::vector<doc::Rgba> out(px.size());
    ReadBack(out);
    if (glGetError() != GL_NO_ERROR) {
        error = "The GPU could not run the shader.";
        return false;
    }
    px = std::move(out);
    return true;
}

} // namespace pictur::gpu
