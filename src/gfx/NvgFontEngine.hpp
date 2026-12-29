// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// RmlUi font engine that measures text with NanoVG.
// RmlUi only does layout with it; NvgRenderer draws the text with the same fonts.

#include <RmlUi/Core/FontEngineInterface.h>
#include <string>
#include <vector>

struct NVGcontext;

namespace pictur {

class NvgFontEngine final : public Rml::FontEngineInterface {
public:
    explicit NvgFontEngine(NVGcontext* vg);

    bool LoadFontFace(const Rml::String& file_name, int face_index, bool fallback_face, Rml::Style::FontWeight weight) override;
    bool LoadFontFace(const Rml::String& file_name, int face_index, const Rml::String& family, Rml::Style::FontStyle style,
        Rml::Style::FontWeight weight, bool fallback_face) override;
    bool LoadFontFace(Rml::Span<const Rml::byte> data, int face_index, const Rml::String& family, Rml::Style::FontStyle style,
        Rml::Style::FontWeight weight, bool fallback_face) override;

    Rml::FontFaceHandle GetFontFaceHandle(const Rml::String& family, Rml::Style::FontStyle style, Rml::Style::FontWeight weight,
        int size) override;
    Rml::FontEffectsHandle PrepareFontEffects(Rml::FontFaceHandle handle, const Rml::FontEffectList& font_effects) override;
    const Rml::FontMetrics& GetFontMetrics(Rml::FontFaceHandle handle) override;
    int GetStringWidth(Rml::FontFaceHandle handle, Rml::StringView string, const Rml::TextShapingContext& ctx,
        Rml::Character prior_character) override;
    int GenerateString(Rml::RenderManager& render_manager, Rml::FontFaceHandle face_handle, Rml::FontEffectsHandle effects,
        Rml::StringView string, Rml::Vector2f position, Rml::ColourbPremultiplied colour, float opacity,
        const Rml::TextShapingContext& ctx, Rml::TexturedMeshList& mesh_list) override;
    int GetVersion(Rml::FontFaceHandle handle) override;
    void ReleaseFontResources() override;

    // Used by the renderer: NanoVG font id and pixel size behind a handle.
    struct Face {
        int nvgFont;
        int size;
        float letterSpacing;
        Rml::FontMetrics metrics;
    };
    const Face* GetFace(Rml::FontFaceHandle handle) const;

    // Measures with the face's font, size and letter spacing. Safe to call inside a NanoVG frame.
    float MeasureText(const Face& face, std::string_view text) const;

private:
    struct Registered {
        std::string family;
        Rml::Style::FontStyle style;
        Rml::Style::FontWeight weight;
        int nvgFont;
    };
    int FindFont(const std::string& family, Rml::Style::FontStyle style, Rml::Style::FontWeight weight) const;

    NVGcontext* vg_;
    std::vector<Registered> fonts_;
    std::vector<Face> faces_;
    int fallback_ = -1;
};

} // namespace pictur
