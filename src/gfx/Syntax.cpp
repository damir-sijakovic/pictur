// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/Syntax.hpp"

#include "gfx/Scheme.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <unordered_map>

namespace pictur::syntax {

namespace {

bool IdentStart(char c)
{
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool IdentChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

bool Digit(char c)
{
    return std::isdigit(static_cast<unsigned char>(c));
}

// Case-insensitive: does text at i start with word?
bool StartsWithNoCase(std::string_view text, size_t i, std::string_view word)
{
    if (text.size() - i < word.size())
        return false;
    for (size_t k = 0; k < word.size(); ++k)
        if (std::tolower(static_cast<unsigned char>(text[i + k])) != word[k])
            return false;
    return true;
}

struct Painter {
    std::string_view text;
    std::vector<uint8_t>& out;
    void Mark(size_t from, size_t to, uint8_t c) { std::fill(out.begin() + long(from), out.begin() + long(std::min(to, text.size())), c); }
};

// ---- C-like code: GLSL, and the script of <script> ------------------------------------------------------------

using WordClasses = std::unordered_map<std::string_view, uint8_t>;

const WordClasses& GlslWords()
{
    static const WordClasses words = [] {
        WordClasses w;
        for (std::string_view k : {"attribute", "const", "uniform", "varying", "buffer", "shared", "layout", "centroid", "flat", "smooth",
                 "noperspective", "patch", "sample", "break", "continue", "do", "for", "while", "switch", "case", "default", "if", "else",
                 "subroutine", "in", "out", "inout", "true", "false", "invariant", "precise", "discard", "return", "lowp", "mediump",
                 "highp", "precision", "struct", "coherent", "volatile", "restrict", "readonly", "writeonly"})
            w[k] = Keyword;
        for (std::string_view t : {"void", "bool", "int", "uint", "float", "double", "vec2", "vec3", "vec4", "dvec2", "dvec3", "dvec4",
                 "bvec2", "bvec3", "bvec4", "ivec2", "ivec3", "ivec4", "uvec2", "uvec3", "uvec4", "mat2", "mat3", "mat4", "mat2x2",
                 "mat2x3", "mat2x4", "mat3x2", "mat3x3", "mat3x4", "mat4x2", "mat4x3", "mat4x4", "sampler1D", "sampler2D", "sampler3D",
                 "samplerCube", "sampler2DShadow", "sampler2DArray", "isampler2D", "usampler2D", "image2D"})
            w[t] = Type;
        for (std::string_view b : {"radians", "degrees", "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "pow", "exp",
                 "log", "exp2", "log2", "sqrt", "inversesqrt", "abs", "sign", "floor", "trunc", "round", "roundEven", "ceil", "fract",
                 "mod", "modf", "min", "max", "clamp", "mix", "step", "smoothstep", "isnan", "isinf", "length", "distance", "dot", "cross",
                 "normalize", "faceforward", "reflect", "refract", "matrixCompMult", "outerProduct", "transpose", "determinant",
                 "inverse", "lessThan", "lessThanEqual", "greaterThan", "greaterThanEqual", "equal", "notEqual", "any", "all", "not",
                 "texture", "textureLod", "textureSize", "texelFetch", "textureGrad", "texture2D", "textureCube", "dFdx", "dFdy",
                 "fwidth", "floatBitsToInt", "intBitsToFloat", "packUnorm2x16", "unpackUnorm2x16", "main", "mainImage",
                 // Built-in variables, and the uniforms shader layers are given (Shadertoy's names).
                 "gl_FragCoord", "gl_FragColor", "gl_Position", "gl_PointCoord", "gl_FrontFacing", "gl_FragDepth", "fragColor",
                 "fragCoord", "iResolution", "iTime", "iTimeDelta", "iFrame", "iMouse", "iDate", "iChannel0", "iChannel1", "iChannel2",
                 "iChannel3", "iChannelResolution"})
            w[b] = Builtin;
        return w;
    }();
    return words;
}

const WordClasses& ScriptWords()
{
    static const WordClasses words = [] {
        WordClasses w;
        for (std::string_view k : {"var", "let", "const", "function", "return", "if", "else", "for", "while", "do", "break", "continue",
                 "switch", "case", "default", "new", "delete", "typeof", "instanceof", "in", "of", "this", "class", "extends", "super",
                 "import", "export", "from", "try", "catch", "finally", "throw", "async", "await", "yield", "true", "false", "null",
                 "undefined"})
            w[k] = Keyword;
        for (std::string_view b : {"document", "window", "console", "Math", "Date", "JSON", "Array", "Object", "String", "Number"})
            w[b] = Builtin;
        return w;
    }();
    return words;
}

// Code from i to end (exclusive). preprocessor: # lines are directives (GLSL).
void Code(Painter& p, size_t i, size_t end, const WordClasses& words, bool preprocessor)
{
    std::string_view t = p.text;
    bool lineStart = true;
    while (i < end) {
        const char c = t[i];
        if (c == '\n') {
            lineStart = true;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < end && t[i + 1] == '/') {
            const size_t e = std::min(end, t.find('\n', i));
            p.Mark(i, e, Comment);
            i = e;
            continue;
        }
        if (c == '/' && i + 1 < end && t[i + 1] == '*') {
            const size_t found = t.find("*/", i + 2);
            const size_t e = found == std::string_view::npos || found + 2 > end ? end : found + 2;
            p.Mark(i, e, Comment);
            i = e;
            lineStart = false;
            continue;
        }
        if (preprocessor && lineStart && c == '#') {
            // To the end of the line; a // comment on it stays a comment.
            size_t e = std::min(end, t.find('\n', i));
            const size_t comment = t.find("//", i);
            p.Mark(i, std::min(e, comment), Directive);
            i = std::min(e, comment);
            lineStart = false;
            continue;
        }
        lineStart = false;
        if (c == '"' || c == '\'' || (c == '`' && !preprocessor)) {
            size_t e = i + 1;
            while (e < end && t[e] != c && t[e] != '\n')
                e += t[e] == '\\' ? 2 : 1;
            e = std::min(end, e + 1);
            p.Mark(i, e, Value);
            i = e;
            continue;
        }
        if (Digit(c) || (c == '.' && i + 1 < end && Digit(t[i + 1]))) {
            size_t e = i;
            if (c == '0' && i + 1 < end && (t[i + 1] == 'x' || t[i + 1] == 'X')) {
                e += 2;
                while (e < end && std::isxdigit(static_cast<unsigned char>(t[e])))
                    ++e;
            } else {
                while (e < end && (Digit(t[e]) || t[e] == '.'))
                    ++e;
                if (e < end && (t[e] == 'e' || t[e] == 'E')) {
                    ++e;
                    if (e < end && (t[e] == '+' || t[e] == '-'))
                        ++e;
                    while (e < end && Digit(t[e]))
                        ++e;
                }
            }
            while (e < end && (t[e] == 'f' || t[e] == 'F' || t[e] == 'u' || t[e] == 'U' || t[e] == 'l' || t[e] == 'L'))
                ++e;
            p.Mark(i, e, Number);
            i = e;
            continue;
        }
        if (IdentStart(c)) {
            size_t e = i;
            while (e < end && IdentChar(t[e]))
                ++e;
            if (const auto it = words.find(t.substr(i, e - i)); it != words.end())
                p.Mark(i, e, it->second);
            i = e;
            continue;
        }
        ++i;
    }
}

// ---- CSS, inside <style> ---------------------------------------------------------------------------------------

void Css(Painter& p, size_t i, size_t end)
{
    std::string_view t = p.text;
    int depth = 0;           // inside { }
    bool property = true;    // before a declaration's ':'
    while (i < end) {
        const char c = t[i];
        if (c == '/' && i + 1 < end && t[i + 1] == '*') {
            const size_t found = t.find("*/", i + 2);
            const size_t e = found == std::string_view::npos || found + 2 > end ? end : found + 2;
            p.Mark(i, e, Comment);
            i = e;
            continue;
        }
        if (c == '{') {
            ++depth;
            property = true;
        } else if (c == '}') {
            depth = std::max(0, depth - 1);
            property = true;
        } else if (c == ';') {
            property = true;
        } else if (c == ':' && depth > 0) {
            property = false;
        } else if (c == '"' || c == '\'') {
            size_t e = i + 1;
            while (e < end && t[e] != c && t[e] != '\n')
                e += t[e] == '\\' ? 2 : 1;
            e = std::min(end, e + 1);
            p.Mark(i, e, Value);
            i = e;
            continue;
        } else if (c == '@' && depth == 0) {
            size_t e = i + 1;
            while (e < end && (IdentChar(t[e]) || t[e] == '-'))
                ++e;
            p.Mark(i, e, Directive);
            i = e;
            continue;
        } else if (depth > 0 && property && (IdentStart(c) || c == '-')) {
            size_t e = i;
            while (e < end && (IdentChar(t[e]) || t[e] == '-'))
                ++e;
            p.Mark(i, e, Attribute);
            i = e;
            continue;
        } else if (depth > 0 && !property && (Digit(c) || c == '#' || (c == '.' && i + 1 < end && Digit(t[i + 1])))) {
            // Numbers with their units, and #rgb colours.
            size_t e = i + 1;
            while (e < end && (std::isalnum(static_cast<unsigned char>(t[e])) || t[e] == '.' || t[e] == '%'))
                ++e;
            p.Mark(i, e, Number);
            i = e;
            continue;
        } else if (depth == 0 && (IdentStart(c) || c == '.' || c == '#')) {
            // Selectors.
            size_t e = i + 1;
            while (e < end && (IdentChar(t[e]) || t[e] == '-'))
                ++e;
            p.Mark(i, e, Tag);
            i = e;
            continue;
        }
        ++i;
    }
}

// ---- HTML and SVG ----------------------------------------------------------------------------------------------

void Markup(Painter& p)
{
    std::string_view t = p.text;
    const size_t n = t.size();
    size_t i = 0;
    while (i < n) {
        const char c = t[i];
        if (c == '&') {
            size_t e = i + 1;
            while (e < n && e - i < 32 && (std::isalnum(static_cast<unsigned char>(t[e])) || t[e] == '#'))
                ++e;
            if (e < n && t[e] == ';' && e > i + 1)
                p.Mark(i, e + 1, Entity);
            i = e;
            continue;
        }
        if (c != '<') {
            ++i;
            continue;
        }
        if (t.substr(i, 4) == "<!--") {
            const size_t found = t.find("-->", i + 4);
            const size_t e = found == std::string_view::npos ? n : found + 3;
            p.Mark(i, e, Comment);
            i = e;
            continue;
        }
        if (t.substr(i, 9) == "<![CDATA[") {
            p.Mark(i, i + 9, Directive);
            const size_t found = t.find("]]>", i + 9);
            if (found != std::string_view::npos)
                p.Mark(found, found + 3, Directive);
            i += 9;
            continue;
        }
        if (t.substr(i, 2) == "<!" || t.substr(i, 2) == "<?") {
            const size_t found = t.find('>', i + 2);
            const size_t e = found == std::string_view::npos ? n : found + 1;
            p.Mark(i, e, Directive);
            i = e;
            continue;
        }
        // A tag: <name or </name.
        size_t e = i + 1;
        if (e < n && t[e] == '/')
            ++e;
        if (e >= n || !(IdentStart(t[e]) || t[e] == ':')) {
            ++i;
            continue;
        }
        const bool closing = t[i + 1] == '/';
        const size_t nameAt = e;
        while (e < n && (IdentChar(t[e]) || t[e] == '-' || t[e] == ':' || t[e] == '.'))
            ++e;
        std::string name(t.substr(nameAt, e - nameAt));
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        p.Mark(i, e, Tag);
        // Attributes, to the tag's end.
        while (e < n && t[e] != '>') {
            const char a = t[e];
            if (a == '/' && e + 1 < n && t[e + 1] == '>') {
                p.Mark(e, e + 1, Tag);
                ++e;
                continue;
            }
            if (a == '"' || a == '\'') {
                const size_t found = t.find(a, e + 1);
                const size_t ve = found == std::string_view::npos ? n : found + 1;
                p.Mark(e, ve, Value);
                e = ve;
                continue;
            }
            if (a == '=') {
                // An unquoted value.
                size_t v = e + 1;
                while (v < n && (t[v] == ' ' || t[v] == '\t'))
                    ++v;
                if (v < n && t[v] != '"' && t[v] != '\'') {
                    size_t ve = v;
                    while (ve < n && !std::isspace(static_cast<unsigned char>(t[ve])) && t[ve] != '>')
                        ++ve;
                    p.Mark(v, ve, Value);
                    e = ve;
                    continue;
                }
                ++e;
                continue;
            }
            if (IdentStart(a) || a == ':' || a == '-') {
                size_t ae = e;
                while (ae < n && (IdentChar(t[ae]) || t[ae] == '-' || t[ae] == ':' || t[ae] == '.'))
                    ++ae;
                p.Mark(e, ae, Attribute);
                e = ae;
                continue;
            }
            if (a == '<')
                break; // an unclosed tag: the next one starts here
            ++e;
        }
        if (e < n && t[e] == '>') {
            p.Mark(e, e + 1, Tag);
            ++e;
        }
        i = e;
        // The contents of <style> and <script>, to their end tag.
        if (!closing && (name == "style" || name == "script")) {
            size_t close = i;
            while (close < n && !(t[close] == '<' && StartsWithNoCase(t, close, "</" + name)))
                ++close;
            if (name == "style")
                Css(p, i, close);
            else
                Code(p, i, close, ScriptWords(), false);
            i = close;
        }
    }
}

} // namespace

Language FromName(std::string_view name)
{
    return name == "markup" ? Language::Markup : name == "glsl" ? Language::Glsl : Language::None;
}

std::vector<uint8_t> Highlight(std::string_view text, Language language)
{
    std::vector<uint8_t> out(text.size(), Plain);
    Painter p{text, out};
    if (language == Language::Markup)
        Markup(p);
    else if (language == Language::Glsl)
        Code(p, 0, text.size(), GlslWords(), true);
    return out;
}

unsigned Color(uint8_t c)
{
    // The colour scheme's (File > Preferences > Color Scheme).
    static constexpr std::array<const char*, Count> keys{"syn_plain", "syn_tag", "syn_attribute", "syn_value", "syn_comment", "syn_entity",
        "syn_directive", "syn_keyword", "syn_type", "syn_builtin", "syn_number"};
    return scheme::Color(c < Count ? keys[c] : "syn_plain");
}

} // namespace pictur::syntax
