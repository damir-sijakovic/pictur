// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Syntax colours for the Editor (a text area with syntax="markup" or syntax="glsl"): a class for every byte of the
// text, from small hand-written lexers.
//   markup  HTML and SVG: tags, attributes, values, comments, entities, <!DOCTYPE> and <?xml?>; CSS inside <style>
//           and C-like script inside <script>.
//   glsl    shaders: keywords, types, built-in functions and variables, numbers, comments, preprocessor lines.
// The lexers never fail: text they do not follow stays plain.

#include <cstdint>
#include <string_view>
#include <vector>

namespace pictur::syntax {

enum Class : uint8_t {
    Plain,
    Tag,       // <svg, </g>, />
    Attribute, // attribute names; CSS properties
    Value,     // attribute values, strings
    Comment,
    Entity,    // &amp;
    Directive, // <!DOCTYPE>, <?xml?>, #version
    Keyword,
    Type,
    Builtin,
    Number,
    Count
};

enum class Language { None, Markup, Glsl };

Language FromName(std::string_view name); // "markup", "glsl"; else None
std::vector<uint8_t> Highlight(std::string_view text, Language language);

// The colour (0xRRGGBB) of a class: the colour scheme's.
unsigned Color(uint8_t c);

} // namespace pictur::syntax
