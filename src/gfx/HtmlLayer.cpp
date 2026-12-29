// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#define GLFW_INCLUDE_ES3
#define GLFW_INCLUDE_GLEXT
#include <GLFW/glfw3.h>

#include "gfx/HtmlLayer.hpp"

#include "app/Platform.hpp"
#include "gfx/NvgRenderer.hpp"
#include "gfx/SvgDraw.hpp"

#include <RmlUi/Core.h>
#include <nanovgx.h>

#include <algorithm>
#include <cstring>
#include <chrono>
#include <ctime>
#include <cmath>
#include <format>
#include <regex>

namespace pictur {

namespace {

// HTML's usual look for the common elements (RmlUi has no default style sheet).
constexpr const char* kBaseStyle = R"(
body { display: block; margin: 0; padding: 0; font-family: roboto; font-size: 16px; color: #000000; }
div, p, h1, h2, h3, h4, h5, h6, ul, ol, li, section, header, footer, article, aside, nav, main, blockquote, pre, figure,
figcaption, address, hr, form, fieldset { display: block; }
span, a, b, i, em, strong, u, small, big, label, code, sub, sup, s { display: inline; }
p { margin-top: 1em; margin-bottom: 1em; }
h1 { font-size: 2em; font-weight: bold; margin-top: 0.67em; margin-bottom: 0.67em; }
h2 { font-size: 1.5em; font-weight: bold; margin-top: 0.83em; margin-bottom: 0.83em; }
h3 { font-size: 1.17em; font-weight: bold; margin-top: 1em; margin-bottom: 1em; }
h4 { font-size: 1em; font-weight: bold; margin-top: 1.33em; margin-bottom: 1.33em; }
h5 { font-size: 0.83em; font-weight: bold; margin-top: 1.67em; margin-bottom: 1.67em; }
h6 { font-size: 0.67em; font-weight: bold; margin-top: 2.33em; margin-bottom: 2.33em; }
b, strong, th { font-weight: bold; }
i, em { font-style: italic; }
u { text-decoration: underline; }
small { font-size: 0.83em; }
big { font-size: 1.2em; }
ul, ol { margin-top: 1em; margin-bottom: 1em; padding-left: 40px; }
blockquote { margin: 1em 40px; }
pre, code { white-space: pre; }
hr { height: 1px; background-color: #808080; margin: 0.5em 0; }
table { display: table; } tr { display: table-row; } td, th { display: table-cell; padding: 1px; }
)";

std::string ReplaceAll(std::string s, const std::regex& re, const std::string& with)
{
    return std::regex_replace(s, re, with);
}

} // namespace

std::string HtmlToRml(const std::string& html, int width, int height)
{
    std::string s = html;
    // Things XML (RmlUi's parser) does not take: the doctype, unclosed void tags.
    s = ReplaceAll(s, std::regex(R"(<!DOCTYPE[^>]*>)", std::regex::icase), "");
    s = ReplaceAll(s, std::regex(R"(<(br|hr|img|meta|link|input|col|source|wbr)(\s[^>]*?)?\s*>)", std::regex::icase), "<$1$2/>");
    s = ReplaceAll(s, std::regex(R"(<(br|hr|img|meta|link|input|col|source|wbr)(\s[^>]*?)?\s*//>)", std::regex::icase), "<$1$2/>");
    // CSS: rgba() alpha 0..1 to RmlUi's 0..255.
    std::string out;
    {
        const std::regex rgba(R"(rgba\(\s*([0-9.]+%?)\s*,\s*([0-9.]+%?)\s*,\s*([0-9.]+%?)\s*,\s*([0-9]*\.?[0-9]+)\s*\))", std::regex::icase);
        auto begin = std::sregex_iterator(s.begin(), s.end(), rgba);
        size_t last = 0;
        for (auto it = begin; it != std::sregex_iterator(); ++it) {
            const std::smatch& m = *it;
            out += s.substr(last, size_t(m.position()) - last);
            const double a = std::stod(m[4].str());
            const int alpha = a <= 1.0 ? int(std::lround(a * 255)) : int(std::lround(std::min(a, 255.0)));
            out += std::format("rgba({}, {}, {}, {})", m[1].str(), m[2].str(), m[3].str(), alpha);
            last = size_t(m.position() + m.length());
        }
        out += s.substr(last);
    }
    s = out;
    // Borders: RmlUi's shorthand is width and colour only, so the style keyword goes ("none" is no width).
    {
        const std::regex decl(R"((border(?:-top|-right|-bottom|-left)?\s*:\s*)([^;"}]*))", std::regex::icase);
        const std::regex styleWord(R"(\b(solid|dashed|dotted|double|groove|ridge|inset|outset|hidden)\b)", std::regex::icase);
        const std::regex noneWord(R"(\bnone\b)", std::regex::icase);
        std::string fixed;
        size_t last = 0;
        for (auto it = std::sregex_iterator(s.begin(), s.end(), decl); it != std::sregex_iterator(); ++it) {
            const std::smatch& m = *it;
            fixed += s.substr(last, size_t(m.position()) - last) + m[1].str();
            fixed += std::regex_replace(std::regex_replace(m[2].str(), styleWord, ""), noneWord, "0px");
            last = size_t(m.position() + m.length());
        }
        s = fixed + s.substr(last);
    }
    s = ReplaceAll(s, std::regex(R"(border-style\s*:[^;"}]*;?)", std::regex::icase), "");
    // "background: <colour>" (the common shorthand) as background-color.
    s = ReplaceAll(s, std::regex(R"(background\s*:\s*(#[0-9a-fA-F]{3,8}|rgba?\([^)]*\)|[a-zA-Z]+)\s*(;|"|\}))"), "background-color: $1$2");

    const std::string base = std::format("<style>{}\nbody {{ width: {}px; height: {}px; }}\n</style>", kBaseStyle, width, height);
    const bool hasHtml = std::regex_search(s, std::regex(R"(<html[\s>])", std::regex::icase));
    const bool hasBody = std::regex_search(s, std::regex(R"(<body[\s>])", std::regex::icase));
    if (hasHtml) {
        s = ReplaceAll(s, std::regex(R"(<html(\s[^>]*)?>)", std::regex::icase), "<rml>");
        s = ReplaceAll(s, std::regex(R"(</html\s*>)", std::regex::icase), "</rml>");
    } else {
        s = "<rml>" + s + "</rml>";
    }
    if (!hasBody) {
        // A fragment: everything after any <head> goes into the body.
        const std::regex headEnd(R"(</head\s*>)", std::regex::icase);
        std::smatch m;
        if (std::regex_search(s, m, headEnd)) {
            const size_t at = size_t(m.position() + m.length());
            const size_t end = s.rfind("</rml>");
            s = s.substr(0, at) + "<body>" + s.substr(at, end - at) + "</body></rml>";
        } else {
            s = std::regex_replace(s, std::regex("<rml>"), "<rml><body>", std::regex_constants::format_first_only);
            const size_t end = s.rfind("</rml>");
            if (end != std::string::npos)
                s.insert(end, "</body>");
        }
    }
    // <style> blocks outside the head (browsers take them anywhere; RmlUi only in the head) are gathered.
    std::string styles;
    {
        const std::regex block(R"(<style(\s[^>]*)?>[\s\S]*?</style\s*>)", std::regex::icase);
        const std::regex headBlock(R"(<head(\s[^>]*)?>[\s\S]*?</head\s*>)", std::regex::icase);
        std::smatch head;
        size_t headStart = std::string::npos, headEnd = std::string::npos;
        if (std::regex_search(s, head, headBlock)) {
            headStart = size_t(head.position());
            headEnd = headStart + size_t(head.length());
        }
        std::string kept;
        size_t last = 0;
        for (auto it = std::sregex_iterator(s.begin(), s.end(), block); it != std::sregex_iterator(); ++it) {
            const size_t at = size_t(it->position());
            if (at >= headStart && at < headEnd)
                continue; // already in the head
            kept += s.substr(last, at - last);
            styles += it->str();
            last = at + size_t(it->length());
        }
        s = kept + s.substr(last);
    }
    // The base style first, so the page's own styles win.
    if (std::regex_search(s, std::regex(R"(<head(\s[^>]*)?>)", std::regex::icase)))
        s = std::regex_replace(s, std::regex(R"((<head(\s[^>]*)?>))", std::regex::icase), "$1" + base + styles, std::regex_constants::format_first_only);
    else
        s = std::regex_replace(s, std::regex("<rml>"), "<rml><head>" + base + styles + "</head>", std::regex_constants::format_first_only);
    return s;
}

HtmlLayerRenderer::~HtmlLayerRenderer()
{
    if (fbo_)
        glDeleteFramebuffers(1, &fbo_);
    if (texture_)
        glDeleteTextures(1, &texture_);
    if (stencil_)
        glDeleteRenderbuffers(1, &stencil_);
    if (vao_)
        glDeleteVertexArrays(1, &vao_);
    if (context_)
        Rml::RemoveContext(context_->GetName());
}

bool HtmlLayerRenderer::EnsureTarget(int width, int height)
{
    if (fbo_ && width == width_ && height == height_)
        return true;
    if (fbo_)
        glDeleteFramebuffers(1, &fbo_);
    if (texture_)
        glDeleteTextures(1, &texture_);
    if (stencil_)
        glDeleteRenderbuffers(1, &stencil_);
    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenRenderbuffers(1, &stencil_);
    glBindRenderbuffer(GL_RENDERBUFFER, stencil_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, stencil_);
    const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    width_ = width;
    height_ = height;
    return ok;
}

bool HtmlLayerRenderer::Render(const std::string& html, int width, int height, std::vector<doc::Rgba>& out, std::string& error)
{
    if (width <= 0 || height <= 0)
        return false;
    if (!context_)
        context_ = Rml::CreateContext("html-layers", {width, height});
    if (!context_) {
        error = "Could not set up HTML drawing.";
        return false;
    }
    context_->SetDimensions({width, height});
    Rml::ElementDocument* doc = context_->LoadDocumentFromMemory(HtmlToRml(html, width, height), "[html layer]");
    if (!doc) {
        error = "The HTML could not be read.";
        return false;
    }
    doc->Show();
    context_->Update();
    context_->Render(); // RmlUi's own render-time layout (text geometry)

    const bool ok = DrawOffscreen(
        width, height,
        [&] {
            renderer_.Render(context_);
            return true;
        },
        out, error);
    doc->Close();
    context_->Update();
    return ok;
}

bool HtmlLayerRenderer::RenderSvg(const std::string& svg, int width, int height, std::vector<doc::Rgba>& out, std::string& error)
{
    if (width <= 0 || height <= 0)
        return false;
    return DrawOffscreen(width, height, [&] { return DrawSvg(vg_, svg, float(width), float(height), error); }, out, error);
}

namespace {

// A compiled shader, or 0 with the log in error.
GLuint CompileShader(GLenum type, const std::string& source, std::string& error)
{
    const GLuint shader = glCreateShader(type);
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        GLint length = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        std::string log(size_t(std::max(length, 1)), '\0');
        glGetShaderInfoLog(shader, length, nullptr, log.data());
        error = log.c_str();
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

bool HtmlLayerRenderer::RenderShader(const std::string& source, int width, int height, std::vector<doc::Rgba>& out, std::string& error)
{
    if (width <= 0 || height <= 0)
        return false;
    if (!EnsureTarget(width, height)) {
        error = "Could not make an off-screen image this size.";
        return false;
    }
    // A full-image triangle from the vertex number alone.
    static const char* kVertex = "#version 300 es\n"
                                 "void main() {\n"
                                 "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                                 "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
                                 "}\n";
    // The uniforms, and mainImage called from a main() unless the source has its own; #line keeps the compiler's line
    // numbers those of the source.
    const bool ownMain = std::regex_search(source, std::regex(R"(\bvoid\s+main\s*\()"));
    std::string fragment = "#version 300 es\n"
                           "precision highp float;\nprecision highp int;\n"
                           "uniform vec3 iResolution;\nuniform float iTime;\nuniform float iTimeDelta;\nuniform int iFrame;\n"
                           "uniform vec4 iMouse;\nuniform vec4 iDate;\n";
    if (!ownMain)
        fragment += "out vec4 pictur_FragColor;\n";
    fragment += "#line 1\n" + source + "\n";
    if (!ownMain)
        fragment += "void main() {\n    vec4 color = vec4(0.0, 0.0, 0.0, 1.0);\n    mainImage(color, gl_FragCoord.xy);\n"
                    "    pictur_FragColor = color;\n}\n";
    std::string log;
    const GLuint vs = CompileShader(GL_VERTEX_SHADER, kVertex, log);
    const GLuint fs = vs ? CompileShader(GL_FRAGMENT_SHADER, fragment, log) : 0;
    if (!vs || !fs) {
        error = "GLSL: " + log;
        if (vs)
            glDeleteShader(vs);
        return false;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        GLint length = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
        std::string linkLog(size_t(std::max(length, 1)), '\0');
        glGetProgramInfoLog(program, length, nullptr, linkLog.data());
        error = std::string("GLSL: ") + linkLog.c_str();
        glDeleteProgram(program);
        return false;
    }

    // NanoVG sets its own state at every flush; what it may not is put back.
    GLint previousFbo = 0, viewport[4] = {}, previousProgram = 0, previousVao = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVao);
    const GLboolean blend = glIsEnabled(GL_BLEND), scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST),
                    depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, width, height);
    for (GLenum cap : {GL_BLEND, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_DEPTH_TEST, GL_CULL_FACE})
        glDisable(cap);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!vao_)
        glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    glUseProgram(program);
    // Shadertoy's inputs, for a still picture: time 0, frame 0, no mouse, today's date.
    const std::time_t now = std::time(nullptr);
    const std::tm local = platform::LocalTime(now);
    glUniform3f(glGetUniformLocation(program, "iResolution"), float(width), float(height), 1.f);
    glUniform1f(glGetUniformLocation(program, "iTime"), 0.f);
    glUniform1f(glGetUniformLocation(program, "iTimeDelta"), 0.f);
    glUniform1i(glGetUniformLocation(program, "iFrame"), 0);
    glUniform4f(glGetUniformLocation(program, "iMouse"), 0.f, 0.f, 0.f, 0.f);
    glUniform4f(glGetUniformLocation(program, "iDate"), float(local.tm_year + 1900), float(local.tm_mon), float(local.tm_mday),
        float(local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    std::vector<unsigned char> px(size_t(width) * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());

    glUseProgram(GLuint(previousProgram));
    glBindVertexArray(GLuint(previousVao));
    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(previousFbo));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    auto restore = [](GLenum cap, GLboolean on) { on ? glEnable(cap) : glDisable(cap); };
    restore(GL_BLEND, blend);
    restore(GL_SCISSOR_TEST, scissor);
    restore(GL_STENCIL_TEST, stencil);
    restore(GL_DEPTH_TEST, depth);
    restore(GL_CULL_FACE, cull);
    glDeleteProgram(program);

    // Rows come bottom up; the colours are as the shader wrote them.
    out.assign(size_t(width) * height, doc::Rgba{0, 0, 0, 0});
    for (int y = 0; y < height; ++y)
        std::memcpy(&out[size_t(y) * width], &px[size_t(height - 1 - y) * width * 4], size_t(width) * 4);
    return true;
}

bool HtmlLayerRenderer::DrawOffscreen(int width, int height, const std::function<bool()>& draw, std::vector<doc::Rgba>& out, std::string& error)
{
    if (!EnsureTarget(width, height)) {
        error = "Could not make an off-screen image this size.";
        return false;
    }
    GLint previousFbo = 0, viewport[4] = {};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, width, height);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    nvgBeginFrame(vg_, float(width), float(height), 1.f);
    const bool drawn = draw();
    nvgEndFrame(vg_);
    std::vector<unsigned char> px(size_t(width) * height * 4);
    if (drawn)
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(previousFbo));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    if (!drawn)
        return false;

    // Rows come bottom up, colours premultiplied (NanoVG blends that way).
    out.assign(size_t(width) * height, doc::Rgba{0, 0, 0, 0});
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const unsigned char* p = &px[(size_t(height - 1 - y) * width + x) * 4];
            const int a = p[3];
            if (a == 0)
                continue;
            auto un = [a](int c) { return uint8_t(std::min(255, (c * 255 + a / 2) / a)); };
            out[size_t(y) * width + x] = {un(p[0]), un(p[1]), un(p[2]), uint8_t(a)};
        }
    return true;
}

} // namespace pictur
