// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/NvgFontEngine.hpp"

#include <nanovgx.h>
#include <RmlUi/Core/Log.h>
#include <RmlUi/Core/StringUtilities.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace pictur {

namespace {

// NanoVG font name: "<family>-<weight>[i]", e.g. "roboto-400" or "roboto-700i".
std::string FontName(const std::string& family, Rml::Style::FontStyle style, Rml::Style::FontWeight weight)
{
    int w = weight == Rml::Style::FontWeight::Auto ? 400 : int(weight);
    return Rml::StringUtilities::ToLower(family) + "-" + std::to_string(w) + (style == Rml::Style::FontStyle::Italic ? "i" : "");
}

} // namespace

NvgFontEngine::NvgFontEngine(NVGcontext* vg) : vg_(vg) {}

bool NvgFontEngine::LoadFontFace(const Rml::String& file_name, int face_index, bool fallback_face, Rml::Style::FontWeight weight)
{
    // Family name from the file name, e.g. ".../Roboto-Bold.ttf" -> "roboto".
    std::string base = file_name.substr(file_name.find_last_of("/\\") + 1);
    std::string family = base.substr(0, base.find_first_of("-_."));
    return LoadFontFace(file_name, face_index, Rml::StringUtilities::ToLower(family), Rml::Style::FontStyle::Normal, weight, fallback_face);
}

bool NvgFontEngine::LoadFontFace(const Rml::String& file_name, int face_index, const Rml::String& family, Rml::Style::FontStyle style,
    Rml::Style::FontWeight weight, bool fallback_face)
{
    std::string name = FontName(family, style, weight);
    int id = nvgCreateFontAtIndex(vg_, name.c_str(), file_name.c_str(), face_index);
    if (id < 0) {
        Rml::Log::Message(Rml::Log::LT_ERROR, "Failed to load font %s", file_name.c_str());
        return false;
    }
    if (weight == Rml::Style::FontWeight::Auto)
        weight = Rml::Style::FontWeight::Normal;
    fonts_.push_back({Rml::StringUtilities::ToLower(family), style, weight, id});
    if (fallback_face) {
        for (auto& f : fonts_)
            if (f.nvgFont != id)
                nvgAddFallbackFontId(vg_, f.nvgFont, id);
        fallback_ = id;
    } else if (fallback_ >= 0) {
        nvgAddFallbackFontId(vg_, id, fallback_);
    }
    return true;
}

bool NvgFontEngine::LoadFontFace(Rml::Span<const Rml::byte> data, int face_index, const Rml::String& family, Rml::Style::FontStyle style,
    Rml::Style::FontWeight weight, bool fallback_face)
{
    // NanoVG keeps the pointer, so give it its own copy.
    auto* copy = static_cast<unsigned char*>(std::malloc(data.size()));
    std::memcpy(copy, data.data(), data.size());
    std::string name = FontName(family, style, weight);
    int id = nvgCreateFontMemAtIndex(vg_, name.c_str(), copy, int(data.size()), 1, face_index);
    if (id < 0)
        return false;
    fonts_.push_back({Rml::StringUtilities::ToLower(family), style, weight, id});
    if (fallback_face)
        fallback_ = id;
    return true;
}

int NvgFontEngine::FindFont(const std::string& family, Rml::Style::FontStyle style, Rml::Style::FontWeight weight) const
{
    const std::string want = Rml::StringUtilities::ToLower(family);
    const int w = weight == Rml::Style::FontWeight::Auto ? 400 : int(weight);
    int best = -1, bestScore = 1 << 30;
    for (const auto& f : fonts_) {
        int score = std::abs(int(f.weight) - w);
        if (f.family != want)
            score += 100000;
        if (f.style != style)
            score += 1000;
        if (score < bestScore) {
            bestScore = score;
            best = f.nvgFont;
        }
    }
    return best;
}

Rml::FontFaceHandle NvgFontEngine::GetFontFaceHandle(const Rml::String& family, Rml::Style::FontStyle style, Rml::Style::FontWeight weight,
    int size)
{
    // The family property may be a list: "roboto, sans-serif".
    int font = -1;
    for (auto& part : [&] {
             Rml::StringList list;
             Rml::StringUtilities::ExpandString(list, family, ',');
             return list;
         }()) {
        std::string name = Rml::StringUtilities::StripWhitespace(part);
        for (const auto& f : fonts_)
            if (f.family == Rml::StringUtilities::ToLower(name)) {
                font = FindFont(name, style, weight);
                break;
            }
        if (font >= 0)
            break;
    }
    if (font < 0)
        font = fallback_ >= 0 ? fallback_ : (fonts_.empty() ? -1 : FindFont(fonts_.front().family, style, weight));
    if (font < 0)
        return 0;

    for (size_t i = 0; i < faces_.size(); ++i)
        if (faces_[i].nvgFont == font && faces_[i].size == size)
            return Rml::FontFaceHandle(i + 1);

    Face face{font, size, 0.f, {}};
    nvgSave(vg_);
    nvgFontFaceId(vg_, font);
    nvgFontSize(vg_, float(size));
    float asc = 0, desc = 0, lineh = 0;
    nvgTextMetrics(vg_, &asc, &desc, &lineh);
    float b[4];
    nvgTextBounds(vg_, 0, 0, "x", nullptr, b);
    nvgRestore(vg_);

    face.metrics.size = size;
    face.metrics.ascent = std::round(asc);
    face.metrics.descent = std::round(-desc);
    face.metrics.line_spacing = std::round(lineh);
    face.metrics.x_height = float(size) * 0.5f;
    face.metrics.underline_position = std::max(1.f, std::round(size * 0.1f));
    face.metrics.underline_thickness = 1.f;
    face.metrics.has_ellipsis = true;
    faces_.push_back(face);
    return Rml::FontFaceHandle(faces_.size());
}

Rml::FontEffectsHandle NvgFontEngine::PrepareFontEffects(Rml::FontFaceHandle, const Rml::FontEffectList&)
{
    return 0;
}

const NvgFontEngine::Face* NvgFontEngine::GetFace(Rml::FontFaceHandle handle) const
{
    if (handle == 0 || handle > faces_.size())
        return nullptr;
    return &faces_[handle - 1];
}

const Rml::FontMetrics& NvgFontEngine::GetFontMetrics(Rml::FontFaceHandle handle)
{
    static Rml::FontMetrics empty{};
    const Face* f = GetFace(handle);
    return f ? f->metrics : empty;
}

float NvgFontEngine::MeasureText(const Face& face, std::string_view text) const
{
    if (text.empty())
        return 0.f;
    nvgSave(vg_);
    nvgResetTransform(vg_);
    nvgFontFaceId(vg_, face.nvgFont);
    nvgFontSize(vg_, float(face.size));
    nvgTextLetterSpacing(vg_, face.letterSpacing);
    float w = nvgTextBounds(vg_, 0, 0, text.data(), text.data() + text.size(), nullptr);
    nvgRestore(vg_);
    return w;
}

int NvgFontEngine::GetStringWidth(Rml::FontFaceHandle handle, Rml::StringView string, const Rml::TextShapingContext& ctx,
    Rml::Character)
{
    const Face* f = GetFace(handle);
    if (!f)
        return 0;
    Face tmp = *f;
    tmp.letterSpacing = ctx.letter_spacing;
    return int(std::ceil(MeasureText(tmp, std::string_view(string.begin(), string.size()))));
}

int NvgFontEngine::GenerateString(Rml::RenderManager&, Rml::FontFaceHandle face_handle, Rml::FontEffectsHandle, Rml::StringView string,
    Rml::Vector2f, Rml::ColourbPremultiplied, float, const Rml::TextShapingContext& ctx, Rml::TexturedMeshList&)
{
    // No meshes: NvgRenderer draws text directly from ElementText lines.
    return GetStringWidth(face_handle, string, ctx, Rml::Character::Null);
}

int NvgFontEngine::GetVersion(Rml::FontFaceHandle)
{
    return 1;
}

void NvgFontEngine::ReleaseFontResources() {}

} // namespace pictur
