// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#define GLFW_INCLUDE_ES3
#define GLFW_INCLUDE_GLEXT
#include <GLFW/glfw3.h>

#include "gfx/ModelRenderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>

namespace pictur {

namespace {

constexpr const char* kVertex = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNor;
layout(location = 2) in vec2 aTex;
uniform mat4 uModelView;
uniform mat4 uProj;
uniform mat3 uNormal;
uniform float uOutline; // pixels the back faces are pushed out (the outline pass)
uniform vec2 uPixel;    // one pixel in clip space (2 / width, 2 / height)
uniform vec2 uPan;
uniform bool uOrtho;
out vec3 vNor;
out vec3 vPos;
out vec2 vTex;
out vec3 vBary;
void main() {
    vec4 pv = uModelView * vec4(aPos, 1.0);
    vPos = pv.xyz;
    vNor = normalize(uNormal * aNor);
    vTex = aTex;
    int k = gl_VertexID % 3;
    vBary = vec3(k == 0 ? 1.0 : 0.0, k == 1 ? 1.0 : 0.0, k == 2 ? 1.0 : 0.0);
    // The outline's faces also set back a little from the viewer, so they show only round the edge, never through it.
    if (uOutline > 0.0)
        pv.xyz += (uOrtho ? vec3(0.0, 0.0, -1.0) : normalize(pv.xyz)) * 0.04;
    vec4 p = uProj * pv;
    if (uOutline > 0.0) {
        vec2 n = (uProj * vec4(vNor, 0.0)).xy;
        float l = length(n);
        if (l > 1e-6)
            p.xy += n / l * uOutline * uPixel * p.w;
    }
    p.xy += uPan * p.w;
    gl_Position = p;
}
)";

constexpr const char* kFragment = R"(#version 300 es
precision highp float;
in vec3 vNor;
in vec3 vPos;
in vec2 vTex;
in vec3 vBary;
uniform int uMode; // 0 smooth, 1 flat, 2 toon, 3 clay, 4 wireframe, 5 the outline
uniform vec3 uKd;
uniform vec3 uKs;
uniform float uNs;
uniform float uD;
uniform bool uHasTex;
uniform sampler2D uTex;
uniform vec3 uLight;
uniform float uLightK;
uniform float uAmbient;
uniform float uShine;
uniform bool uOrtho;
uniform vec3 uLine;
out vec4 frag;
void main() {
    if (uMode == 5) {
        frag = vec4(uLine, 1.0);
        return;
    }
    vec4 base = vec4(uKd, uD);
    if (uMode == 3)
        base = vec4(0.80, 0.78, 0.74, 1.0);
    else if (uHasTex)
        base *= texture(uTex, vec2(vTex.x, 1.0 - vTex.y));
    if (base.a < 0.02)
        discard;
    vec3 n = normalize(vNor);
    if (uMode == 1)
        n = normalize(cross(dFdx(vPos), dFdy(vPos)));
    vec3 v = uOrtho ? vec3(0.0, 0.0, 1.0) : normalize(-vPos);
    if (dot(n, v) < 0.0)
        n = -n; // both sides lit
    float diff = max(dot(n, uLight), 0.0);
    vec3 h = normalize(uLight + v);
    float ns = uMode == 3 ? 24.0 : max(uNs, 1.0);
    float spec = diff > 0.0 ? pow(max(dot(n, h), 0.0), ns) : 0.0;
    vec3 ks = uMode == 3 ? vec3(0.25) : uKs;
    if (uMode == 2) {
        diff = diff > 0.55 ? 1.0 : diff > 0.2 ? 0.6 : 0.25;
        spec = spec > 0.45 ? 1.0 : 0.0;
    }
    vec3 col = base.rgb * (uAmbient + uLightK * diff) + ks * spec * uShine * uLightK;
    col = clamp(col, 0.0, 1.0);
    float a = base.a;
    if (uMode == 4) {
        vec3 d = fwidth(vBary);
        vec3 e = smoothstep(vec3(0.0), d * 1.5, vBary);
        a *= 1.0 - min(min(e.x, e.y), e.z);
        if (a < 0.01)
            discard;
    }
    frag = vec4(col * a, a); // premultiplied: the multisampled edges average right
}
)";

using Mat4 = std::array<float, 16>; // column major

Mat4 Mul(const Mat4& a, const Mat4& b)
{
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float s = 0;
            for (int k = 0; k < 4; ++k)
                s += a[k * 4 + row] * b[c * 4 + k];
            r[c * 4 + row] = s;
        }
    return r;
}

Mat4 Identity()
{
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

Mat4 RotX(float a)
{
    const float c = std::cos(a), s = std::sin(a);
    return {1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, 0, 1};
}

Mat4 RotY(float a)
{
    const float c = std::cos(a), s = std::sin(a);
    return {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
}

Mat4 RotZ(float a)
{
    const float c = std::cos(a), s = std::sin(a);
    return {c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

GLuint Compile(GLenum type, const char* src, std::string& log)
{
    const GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[2048] = {};
        glGetShaderInfoLog(s, sizeof buf - 1, nullptr, buf);
        log = buf;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

} // namespace

ModelRenderer::~ModelRenderer()
{
    FreeModel();
    FreeTargets();
    if (program_)
        glDeleteProgram(program_);
}

bool ModelRenderer::EnsureProgram(std::string& error)
{
    if (program_)
        return true;
    std::string log;
    const GLuint vs = Compile(GL_VERTEX_SHADER, kVertex, log);
    const GLuint fs = vs ? Compile(GL_FRAGMENT_SHADER, kFragment, log) : 0;
    if (!vs || !fs) {
        if (vs)
            glDeleteShader(vs);
        error = "3D shader: " + log;
        return false;
    }
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[2048] = {};
        glGetProgramInfoLog(program_, sizeof buf - 1, nullptr, buf);
        error = std::string("3D shader: ") + buf;
        glDeleteProgram(program_);
        program_ = 0;
        return false;
    }
    return true;
}

void ModelRenderer::FreeTargets()
{
    for (GLuint* f : {&msFbo_, &fbo_})
        if (*f)
            glDeleteFramebuffers(1, f), *f = 0;
    for (GLuint* r : {&msColor_, &msDepth_, &depth_})
        if (*r)
            glDeleteRenderbuffers(1, r), *r = 0;
    if (color_)
        glDeleteTextures(1, &color_), color_ = 0;
    width_ = height_ = 0;
}

bool ModelRenderer::EnsureTargets(int width, int height, std::string& error)
{
    if (fbo_ && width == width_ && height == height_)
        return true;
    FreeTargets();
    GLint maxSize = 0, maxSamples = 0;
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxSize);
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    if (width > maxSize || height > maxSize) {
        error = std::format("3D models can be drawn at most {} x {} pixels here.", maxSize, maxSize);
        return false;
    }
    samples_ = std::min(4, int(maxSamples));

    glGenTextures(1, &color_);
    glBindTexture(GL_TEXTURE_2D, color_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenRenderbuffers(1, &depth_);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    if (ok && samples_ > 1) {
        glGenRenderbuffers(1, &msColor_);
        glBindRenderbuffer(GL_RENDERBUFFER, msColor_);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples_, GL_RGBA8, width, height);
        glGenRenderbuffers(1, &msDepth_);
        glBindRenderbuffer(GL_RENDERBUFFER, msDepth_);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples_, GL_DEPTH_COMPONENT24, width, height);
        glGenFramebuffers(1, &msFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, msFbo_);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColor_);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepth_);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            // No multisampling then: drawn once, edges stepped.
            glDeleteFramebuffers(1, &msFbo_), msFbo_ = 0;
            glDeleteRenderbuffers(1, &msColor_), msColor_ = 0;
            glDeleteRenderbuffers(1, &msDepth_), msDepth_ = 0;
            samples_ = 0;
        }
    }
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) {
        FreeTargets();
        error = "Could not make an off-screen image this size.";
        return false;
    }
    width_ = width, height_ = height;
    return true;
}

void ModelRenderer::FreeModel()
{
    if (vbo_)
        glDeleteBuffers(1, &vbo_), vbo_ = 0;
    if (vao_)
        glDeleteVertexArrays(1, &vao_), vao_ = 0;
    for (GLuint t : textures_)
        if (t)
            glDeleteTextures(1, &t);
    textures_.clear();
    uploaded_.reset();
    uploadedPtr_ = nullptr;
}

void ModelRenderer::Upload(const std::shared_ptr<const doc::Model3D>& model)
{
    if (uploadedPtr_ == model.get() && !uploaded_.expired())
        return;
    FreeModel();
    uploaded_ = model;
    uploadedPtr_ = model.get();
    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(model->vertices.size() * sizeof(float)), model->vertices.data(), GL_STATIC_DRAW);
    const GLsizei stride = 8 * sizeof(float);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(6 * sizeof(float)));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    for (const doc::ModelMaterial& m : model->materials) {
        GLuint t = 0;
        if (m.texture && m.texture->width > 0 && m.texture->height > 0) {
            glGenTextures(1, &t);
            glBindTexture(GL_TEXTURE_2D, t);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m.texture->width, m.texture->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, m.texture->px.data());
            glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        }
        textures_.push_back(t);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

bool ModelRenderer::Render(const std::shared_ptr<const doc::Model3D>& model, const doc::ModelView& view, int width, int height, bool draft,
    std::vector<doc::Rgba>& out, std::string& error)
{
    if (!model || width <= 0 || height <= 0)
        return false;
    // What NanoVG and the other off-screen drawing may not set again themselves.
    GLint previousFbo = 0, viewport[4] = {}, previousProgram = 0, previousVao = 0, previousBuffer = 0, previousTexture = 0, activeTexture = 0,
          cullMode = 0, depthFunc = 0, packAlign = 0;
    GLboolean depthMask = GL_TRUE;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousBuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glGetIntegerv(GL_CULL_FACE_MODE, &cullMode);
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    glGetIntegerv(GL_PACK_ALIGNMENT, &packAlign);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    const GLboolean blend = glIsEnabled(GL_BLEND), scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST),
                    depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE);
    auto restore = [&] {
        glUseProgram(GLuint(previousProgram));
        glBindVertexArray(GLuint(previousVao));
        glBindBuffer(GL_ARRAY_BUFFER, GLuint(previousBuffer));
        glBindTexture(GL_TEXTURE_2D, GLuint(previousTexture));
        glActiveTexture(GLenum(activeTexture));
        glBindFramebuffer(GL_FRAMEBUFFER, GLuint(previousFbo));
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glCullFace(GLenum(cullMode));
        glDepthFunc(GLenum(depthFunc));
        glDepthMask(depthMask);
        glPixelStorei(GL_PACK_ALIGNMENT, packAlign);
        auto set = [](GLenum cap, GLboolean on) { on ? glEnable(cap) : glDisable(cap); };
        set(GL_BLEND, blend);
        set(GL_SCISSOR_TEST, scissor);
        set(GL_STENCIL_TEST, stencil);
        set(GL_DEPTH_TEST, depth);
        set(GL_CULL_FACE, cull);
    };
    if (!EnsureProgram(error) || !EnsureTargets(width, height, error)) {
        restore();
        return false;
    }
    Upload(model);

    const bool multi = !draft && msFbo_;
    glBindFramebuffer(GL_FRAMEBUFFER, multi ? msFbo_ : fbo_);
    glViewport(0, 0, width, height);
    for (GLenum cap : {GL_BLEND, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_CULL_FACE})
        glDisable(cap);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // The model fitted into a sphere of radius 1 at the origin, turned, and set back from the viewer far enough for
    // the sphere to fill the lens's view across the image's smaller side.
    constexpr float kRad = 3.14159265f / 180.f;
    const float s = 1.f / std::max(model->radius, 1e-6f);
    Mat4 fit = Identity();
    fit[0] = fit[5] = fit[10] = s;
    fit[12] = -model->center[0] * s, fit[13] = -model->center[1] * s, fit[14] = -model->center[2] * s;
    const Mat4 turn = Mul(RotZ(view.roll * kRad), Mul(RotX(view.pitch * kRad), RotY(view.yaw * kRad)));
    const bool ortho = view.lens <= 0;
    const float half = std::clamp(view.lens, 1, 150) * kRad / 2;
    const float dist = ortho ? 3.f : 1.f / std::sin(half);
    Mat4 back = Identity();
    back[14] = -dist;
    const Mat4 modelView = Mul(back, Mul(turn, fit));
    const float zoom = std::max(view.zoom, 1) / 100.f, side = float(std::min(width, height));
    const float t = (ortho ? 1.f : 1.f / std::tan(half)) * zoom;
    const float sx = t * side / width, sy = t * side / height;
    const float zn = std::max(dist - 1.05f, 0.01f), zf = dist + 1.05f;
    Mat4 proj{};
    proj[0] = sx, proj[5] = sy;
    if (ortho) {
        proj[10] = -2.f / (zf - zn), proj[14] = -(zf + zn) / (zf - zn), proj[15] = 1;
    } else {
        proj[10] = -(zf + zn) / (zf - zn), proj[11] = -1, proj[14] = -2.f * zf * zn / (zf - zn);
    }
    const float normal[9] = {turn[0], turn[1], turn[2], turn[4], turn[5], turn[6], turn[8], turn[9], turn[10]};
    const float la = view.lightAngle * kRad, lh = std::clamp(view.lightHeight, -90, 90) * kRad;
    const float light[3] = {std::sin(la) * std::cos(lh), std::sin(lh), std::cos(la) * std::cos(lh)};

    glUseProgram(program_);
    auto loc = [&](const char* name) { return glGetUniformLocation(program_, name); };
    glUniformMatrix4fv(loc("uModelView"), 1, GL_FALSE, modelView.data());
    glUniformMatrix4fv(loc("uProj"), 1, GL_FALSE, proj.data());
    glUniformMatrix3fv(loc("uNormal"), 1, GL_FALSE, normal);
    glUniform2f(loc("uPixel"), 2.f / width, 2.f / height);
    glUniform2f(loc("uPan"), 2.f * view.panX / width, -2.f * view.panY / height);
    glUniform3fv(loc("uLight"), 1, light);
    glUniform1f(loc("uLightK"), view.light / 100.f);
    glUniform1f(loc("uAmbient"), view.ambient / 100.f);
    glUniform1f(loc("uShine"), view.shine / 100.f);
    glUniform1i(loc("uOrtho"), ortho ? 1 : 0);
    glUniform3f(loc("uLine"), 0.f, 0.f, 0.f);
    glUniform1i(loc("uTex"), 0);
    const int mode = std::clamp(view.shading, 0, doc::kModelShadings - 1);
    glBindVertexArray(vao_);

    // The outline first: the back faces, pushed out, behind the model.
    if (view.outline > 0 && mode != 4) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT);
        glUniform1i(loc("uMode"), 5);
        glUniform1f(loc("uOutline"), float(view.outline));
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(model->vertices.size() / 8));
        glDisable(GL_CULL_FACE);
    }
    glUniform1f(loc("uOutline"), 0.f);
    glUniform1i(loc("uMode"), mode);
    for (const doc::Model3D::Range& r : model->ranges) {
        static const doc::ModelMaterial kDefault;
        const doc::ModelMaterial& m = r.material >= 0 && r.material < int(model->materials.size()) ? model->materials[size_t(r.material)] : kDefault;
        const GLuint tex = r.material >= 0 && r.material < int(textures_.size()) ? textures_[size_t(r.material)] : 0;
        glUniform3fv(loc("uKd"), 1, m.kd);
        glUniform3fv(loc("uKs"), 1, m.ks);
        glUniform1f(loc("uNs"), m.ns);
        glUniform1f(loc("uD"), std::clamp(m.d, 0.f, 1.f));
        glUniform1i(loc("uHasTex"), tex && model->hasTexCoords ? 1 : 0);
        glBindTexture(GL_TEXTURE_2D, tex);
        glDrawArrays(GL_TRIANGLES, r.first, r.count);
    }

    if (multi) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
        glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    std::vector<unsigned char> px(size_t(width) * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    restore();

    // Rows come bottom up, premultiplied.
    out.assign(size_t(width) * height, doc::Rgba{0, 0, 0, 0});
    for (int y = 0; y < height; ++y) {
        const unsigned char* row = &px[size_t(height - 1 - y) * width * 4];
        doc::Rgba* dst = &out[size_t(y) * width];
        for (int x = 0; x < width; ++x) {
            const unsigned char* p = row + x * 4;
            const int a = p[3];
            if (a == 0)
                continue;
            auto un = [a](int c) { return uint8_t(std::min(255, (c * 255 + a / 2) / a)); };
            dst[x] = {un(p[0]), un(p[1]), un(p[2]), uint8_t(a)};
        }
    }
    return true;
}

} // namespace pictur
