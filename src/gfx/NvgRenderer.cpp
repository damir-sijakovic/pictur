// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "gfx/NvgRenderer.hpp"

#include "gfx/NvgFontEngine.hpp"
#include "gfx/Painters.hpp"
#include "gfx/SvgIcons.hpp"
#include "gfx/Scheme.hpp"
#include "gfx/Syntax.hpp"

#include <nanovgx.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <algorithm>
#include <tuple>
#include <cstdio>
#include <limits>
#include <cmath>

namespace pictur {

namespace {

enum Bevel {
    BevelNone,
    BevelRaised,
    BevelWindow,
    BevelSunken,
    BevelPressed,
    BevelDefault,
    BevelThinRaised,
    BevelThinSunken,
    BevelEtched,
    BevelEtchedH,
    BevelEtchedV,
    BevelGripV,
    BevelGripH,
    BevelField,
    BevelFrame,
};
enum Pattern { PatternNone, PatternDither, PatternChecker, PatternWire, PatternStripes };
enum Emboss { EmbossNone, EmbossDisabled, EmbossShadow };

Rml::PropertyId g_bevel, g_gradientTo, g_pattern, g_textEmboss, g_icon, g_iconSize, g_iconWeight, g_dropShadow;

NVGcolor Rgb(unsigned rgb, float alpha = 1.f)
{
    return nvgRGBAf(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, alpha);
}

NVGcolor ToNvg(Rml::Colourb c, float alpha)
{
    return nvgRGBA(c.red, c.green, c.blue, (unsigned char)std::lround(c.alpha * alpha));
}

template <typename T>
T PropertyOr(Rml::Element* el, Rml::PropertyId id, T fallback)
{
    if (const Rml::Property* p = el->GetProperty(id))
        return p->Get<T>();
    return fallback;
}

} // namespace

Rect Rect::Intersect(const Rect& o) const
{
    float x0 = std::max(x, o.x), y0 = std::max(y, o.y);
    float x1 = std::min(Right(), o.Right()), y1 = std::min(Bottom(), o.Bottom());
    return {x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0)};
}

NvgRenderer::NvgRenderer(NVGcontext* vg, NvgFontEngine& fonts, SvgIcons& icons) : vg_(vg), fonts_(fonts), icons_(icons) {}

void NvgRenderer::RegisterProperties()
{
    using Spec = Rml::StyleSheetSpecification;
    g_bevel = Spec::RegisterProperty("bevel", "none", false)
                  .AddParser("keyword",
                      "none, raised, window, sunken, pressed, default, thin-raised, thin-sunken, etched, etched-h, etched-v, grip-v, "
                      "grip-h, field, frame")
                  .GetId();
    g_gradientTo = Spec::RegisterProperty("gradient-to", "transparent", false).AddParser("color").GetId();
    g_pattern = Spec::RegisterProperty("pattern", "none", false).AddParser("keyword", "none, dither, checker, wire, stripes").GetId();
    g_textEmboss = Spec::RegisterProperty("text-emboss", "none", true).AddParser("keyword", "none, disabled, shadow").GetId();
    // drop-shadow: a soft shadow this many pixels wide all round the box (as CSS box-shadow: 0 0 Npx).
    g_dropShadow = Spec::RegisterProperty("drop-shadow", "0", false).AddParser("number").GetId();
    g_icon = Spec::RegisterProperty("icon", "", false).AddParser("string").GetId();
    g_iconSize = Spec::RegisterProperty("icon-size", "0", false).AddParser("number").GetId();
    g_iconWeight = Spec::RegisterProperty("icon-weight", "1", true).AddParser("number").GetId();
}

void NvgRenderer::SetPainter(const std::string& name, Painter painter)
{
    painters_[name] = std::move(painter);
}

void NvgRenderer::Scissor(const Rect& clip)
{
    nvgScissor(vg_, clip.x, clip.y, clip.w, clip.h);
}

void NvgRenderer::Render(Rml::Context* context)
{
    context_ = context;
    time_ = Rml::GetSystemInterface()->GetElapsedTime();
    const Rml::Vector2i dim = context->GetDimensions();
    const Rect screen{0, 0, float(dim.x), float(dim.y)};

    deferred_.clear();
    deferredOrder_ = 0;
    for (int i = 0; i < context->GetNumDocuments(); ++i) {
        Rml::ElementDocument* doc = context->GetDocument(i);
        if (doc->IsVisible())
            DrawElement(doc, screen, 1.f, true);
    }
    // Positioned elements with a z-index draw after the normal flow, lowest z first.
    while (!deferred_.empty()) {
        auto it = std::min_element(deferred_.begin(), deferred_.end(), [](const Deferred& a, const Deferred& b) {
            return a.z != b.z ? a.z < b.z : a.order < b.order;
        });
        Deferred d = *it;
        deferred_.erase(it);
        DrawElement(d.element, d.clip, d.alpha, true);
    }
    nvgResetScissor(vg_);
}

void NvgRenderer::DrawElement(Rml::Element* el, Rect clip, float alpha, bool asStackingRoot)
{
    if (!el->IsVisible())
        return;
    const Rml::ComputedValues& cv = el->GetComputedValues();
    if (cv.display() == Rml::Style::Display::None)
        return;

    // An open drop-down list is a popup: drawn after everything else, clipped only by the screen.
    const bool popup = el->GetTagName() == "selectbox";
    if (!asStackingRoot && popup) {
        deferred_.push_back({el, clip, alpha, std::numeric_limits<float>::max(), deferredOrder_++});
        return;
    }
    if (!asStackingRoot && cv.position() != Rml::Style::Position::Static && cv.z_index().type == Rml::Style::ZIndex::Number &&
        cv.z_index().value != 0) {
        deferred_.push_back({el, clip, alpha, cv.z_index().value, deferredOrder_++});
        return;
    }
    // Fixed elements and popups are only clipped by the screen.
    if (cv.position() == Rml::Style::Position::Fixed || popup) {
        Rml::Vector2i dim = context_->GetDimensions();
        clip = {0, 0, float(dim.x), float(dim.y)};
    }

    alpha *= cv.opacity();
    if (alpha <= 0.001f)
        return;

    const Rml::Box& box = el->GetBox();
    const Rml::Vector2f pos = el->GetAbsoluteOffset(Rml::BoxArea::Border);
    const Rml::Vector2f size = box.GetSize(Rml::BoxArea::Border);
    const Rect border{pos.x, pos.y, size.x, size.y};

    if (clip.Empty())
        return;
    Scissor(clip);

    if (auto* text = rmlui_dynamic_cast<Rml::ElementText*>(el)) {
        DrawText(text, alpha);
        return;
    }

    DrawBox(el, border, alpha);

    const Rml::Vector2f cpos = el->GetAbsoluteOffset(Rml::BoxArea::Content);
    const Rml::Vector2f csize = box.GetSize(Rml::BoxArea::Content);
    const Rect content{cpos.x, cpos.y, csize.x, csize.y};

    if (Rml::Variant* v = el->GetAttribute("paint")) {
        auto it = painters_.find(v->Get<Rml::String>());
        if (it != painters_.end()) {
            nvgSave(vg_);
            nvgGlobalAlpha(vg_, alpha);
            it->second(vg_, el, content);
            nvgRestore(vg_);
            Scissor(clip);
        }
    }

    DrawIcon(el, content, alpha);

    // Children: clipped to the padding box when overflow is not visible.
    Rect childClip = clip;
    if (cv.overflow_x() != Rml::Style::Overflow::Visible || cv.overflow_y() != Rml::Style::Overflow::Visible) {
        const Rml::Vector2f ppos = el->GetAbsoluteOffset(Rml::BoxArea::Padding);
        const Rml::Vector2f psize = box.GetSize(Rml::BoxArea::Padding);
        childClip = clip.Intersect({ppos.x, ppos.y, psize.x, psize.y});
    }
    if (cv.clip().GetType() == Rml::Style::Clip::Type::Number || cv.clip().GetType() == Rml::Style::Clip::Type::Always) {
        const Rml::Vector2f ppos = el->GetAbsoluteOffset(Rml::BoxArea::Padding);
        const Rml::Vector2f psize = box.GetSize(Rml::BoxArea::Padding);
        childClip = childClip.Intersect({ppos.x, ppos.y, psize.x, psize.y});
    }

    const int n = el->GetNumChildren(true);
    for (int i = 0; i < n; ++i) {
        Rml::Element* child = el->GetChild(i);
        // Scrollbars live in the padding box edge; clip them to the border box, not the content clip.
        const bool nonDom = i >= el->GetNumChildren(false);
        DrawElement(child, nonDom ? clip.Intersect(border) : childClip, alpha, false);
    }

    if (el == context_->GetFocusElement() && el->GetTagName() == "input") {
        Scissor(childClip);
        DrawCaret(el, alpha);
    }
}

void NvgRenderer::DrawBox(Rml::Element* el, const Rect& b, float alpha)
{
    const Rml::ComputedValues& cv = el->GetComputedValues();
    const Rml::Box& box = el->GetBox();

    const float bt = box.GetEdge(Rml::BoxArea::Border, Rml::BoxEdge::Top);
    const float br = box.GetEdge(Rml::BoxArea::Border, Rml::BoxEdge::Right);
    const float bb = box.GetEdge(Rml::BoxArea::Border, Rml::BoxEdge::Bottom);
    const float bl = box.GetEdge(Rml::BoxArea::Border, Rml::BoxEdge::Left);
    const Rml::CornerSizes radius = cv.border_radius();
    const bool rounded = radius[0] > 0 || radius[1] > 0 || radius[2] > 0 || radius[3] > 0;

    // CSS box-shadow (outer shadows): each shadow a blurred copy of the box, offset and spread; the first listed
    // on top, as in CSS. The blur radius is the width of the soft edge.
    if (const Rml::Property* p = el->GetProperty(Rml::PropertyId::BoxShadow); p && p->unit == Rml::Unit::BOXSHADOWLIST) {
        const Rml::BoxShadowList& shadows = p->value.GetReference<Rml::BoxShadowList>();
        for (auto it = shadows.rbegin(); it != shadows.rend(); ++it) {
            if (it->inset || it->color.alpha == 0)
                continue;
            const float a = it->color.alpha / 255.f;
            const NVGcolor c = nvgRGBAf(it->color.red / 255.f / a, it->color.green / 255.f / a, it->color.blue / 255.f / a, a * alpha);
            const float blur = std::max(0.5f, it->blur_radius.number), spread = it->spread_distance.number;
            const float x = b.x + it->offset_x.number - spread, y = b.y + it->offset_y.number - spread;
            const float w = b.w + 2 * spread, h = b.h + 2 * spread;
            nvgBeginPath(vg_);
            nvgRect(vg_, x - blur, y - blur, w + 2 * blur, h + 2 * blur);
            nvgFillPaint(vg_, nvgBoxGradient(vg_, x, y, w, h, 0, blur, c, nvgRGBAf(c.r, c.g, c.b, 0)));
            nvgFill(vg_);
        }
    }

    // Drop shadow under the box.
    if (const float shadow = PropertyOr<float>(el, g_dropShadow, 0.f); shadow > 0) {
        nvgBeginPath(vg_);
        nvgRect(vg_, b.x - shadow * 2, b.y - shadow * 2, b.w + shadow * 4, b.h + shadow * 4);
        nvgFillPaint(vg_, nvgBoxGradient(vg_, b.x, b.y, b.w, b.h, 0, shadow * 2, nvgRGBAf(0.2f, 0.2f, 0.2f, 0.8f * alpha), nvgRGBAf(0, 0, 0, 0)));
        nvgFill(vg_);
    }

    // Background.
    const Rml::Colourb bg = cv.background_color();
    const Rml::Colourb grad = PropertyOr<Rml::Colourb>(el, g_gradientTo, Rml::Colourb(0, 0, 0, 0));
    if (bg.alpha > 0 || grad.alpha > 0) {
        nvgBeginPath(vg_);
        if (rounded)
            nvgRoundedRectVarying(vg_, b.x, b.y, b.w, b.h, radius[0], radius[1], radius[2], radius[3]);
        else
            nvgRect(vg_, b.x, b.y, b.w, b.h);
        if (grad.alpha > 0)
            nvgFillPaint(vg_, nvgLinearGradient(vg_, b.x, b.y, b.Right(), b.y, ToNvg(bg, alpha), ToNvg(grad, alpha)));
        else
            nvgFillColor(vg_, ToNvg(bg, alpha));
        nvgFill(vg_);
    }

    // Patterns: classic 50% dither (checked toolbar buttons), transparency checkerboard or wire mesh.
    const int pattern = PropertyOr<int>(el, g_pattern, PatternNone);
    if (pattern == PatternStripes) {
        // The workspace: stripes when Preferences > Transparency has them, else its plain background colour.
        if (Checker().stripes) {
            const Rect inner{b.x + bl, b.y + bt, b.w - bl - br, b.h - bt - bb};
            FillStripes(vg_, inner.x, inner.y, inner.w, inner.h, std::round(inner.x), std::round(inner.y), Checker().stripe1, Checker().stripe2);
        }
    } else if (pattern == PatternWire) {
        // PSP's background around an image: light grey diagonal wires on white, as one textured quad.
        static NVGcontext* owner = nullptr;
        static int texture = 0;
        if (owner != vg_ || !texture) {
            unsigned char px[8 * 8 * 4];
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const bool wire = (x - y + 8) % 8 == 0 || (x + y) % 8 == 0;
                    unsigned char* p = px + (y * 8 + x) * 4;
                    p[0] = p[1] = p[2] = wire ? 0xC0 : 0xFF;
                    p[3] = 255;
                }
            texture = nvgCreateImageRGBA(vg_, 8, 8, NVG_IMAGE_REPEATX | NVG_IMAGE_REPEATY | NVG_IMAGE_NEAREST, px);
            owner = vg_;
        }
        const Rect inner{b.x + bl, b.y + bt, b.w - bl - br, b.h - bt - bb};
        nvgBeginPath(vg_);
        nvgRect(vg_, inner.x, inner.y, inner.w, inner.h);
        nvgFillPaint(vg_, nvgImagePattern(vg_, std::round(inner.x), std::round(inner.y), 8, 8, 0, texture, alpha));
        nvgFill(vg_);
        // Tinted with the colour scheme's ruler background: the wire shows as much as Preferences > Transparency says.
        nvgBeginPath(vg_);
        nvgRect(vg_, inner.x, inner.y, inner.w, inner.h);
        nvgFillColor(vg_, Rgb(scheme::Color("ruler"), alpha * (1 - float(std::clamp(Checker().wireOpacity, 0, 100)) / 100)));
        nvgFill(vg_);
    } else if (pattern != PatternNone) {
        const Rect inner{b.x + bl, b.y + bt, b.w - bl - br, b.h - bt - bb};
        nvgSave(vg_);
        nvgIntersectScissor(vg_, inner.x, inner.y, inner.w, inner.h);
        nvgBeginPath(vg_);
        const float cell = pattern == PatternDither ? 1.f : 8.f;
        for (float y = inner.y; y < inner.Bottom(); y += cell)
            for (float x = inner.x + (int((y - inner.y) / cell) % 2 ? cell : 0.f); x < inner.Right(); x += cell * 2)
                nvgRect(vg_, x, y, cell, cell);
        nvgFillColor(vg_, pattern == PatternDither ? Rgb(kHighlight, alpha) : Rgb(0xC0C0C0, alpha));
        nvgFill(vg_);
        nvgRestore(vg_);
    }

    // CSS borders, as filled bands.
    auto band = [&](float x, float y, float w, float h, Rml::Colourb c) {
        if (w <= 0 || h <= 0 || c.alpha == 0)
            return;
        nvgBeginPath(vg_);
        nvgRect(vg_, x, y, w, h);
        nvgFillColor(vg_, ToNvg(c, alpha));
        nvgFill(vg_);
    };
    if (rounded && (bt > 0 || bl > 0)) {
        // Rounded borders: uniform stroke with the top colour.
        nvgBeginPath(vg_);
        nvgRoundedRectVarying(vg_, b.x + bt / 2, b.y + bt / 2, b.w - bt, b.h - bt, radius[0], radius[1], radius[2], radius[3]);
        nvgStrokeWidth(vg_, bt);
        nvgStrokeColor(vg_, ToNvg(cv.border_top_color(), alpha));
        nvgStroke(vg_);
    } else {
        band(b.x, b.y, b.w, bt, cv.border_top_color());
        band(b.x, b.Bottom() - bb, b.w, bb, cv.border_bottom_color());
        band(b.x, b.y + bt, bl, b.h - bt - bb, cv.border_left_color());
        band(b.Right() - br, b.y + bt, br, b.h - bt - bb, cv.border_right_color());
    }

    const int bevel = PropertyOr<int>(el, g_bevel, BevelNone);
    if (bevel != BevelNone) {
        // Class "classic": the classic greys whatever the colour scheme (things on the splash screen's white).
        if (el->IsClassSet("classic")) {
            const auto scheme = std::tuple{kLight, kHighlight, kShadow, kDarkShadow};
            kLight = 0xD4D0C8, kHighlight = 0xFFFFFF, kShadow = 0x808080, kDarkShadow = 0x404040;
            DrawBevel(bevel, b, alpha);
            std::tie(kLight, kHighlight, kShadow, kDarkShadow) = scheme;
        } else {
            DrawBevel(bevel, b, alpha);
        }
    }
}

void NvgRenderer::DrawBevel(int kind, const Rect& r, float alpha)
{
    auto fill = [&](float x, float y, float w, float h, unsigned c) {
        if (w <= 0 || h <= 0)
            return;
        nvgBeginPath(vg_);
        nvgRect(vg_, x, y, w, h);
        nvgFillColor(vg_, Rgb(c, alpha));
        nvgFill(vg_);
    };
    // Two-tone 1px frame: top/left in tl, bottom/right in brc.
    auto frame = [&](Rect f, unsigned tl, unsigned brc) {
        fill(f.x, f.y, f.w - 1, 1, tl);
        fill(f.x, f.y + 1, 1, f.h - 2, tl);
        fill(f.x, f.Bottom() - 1, f.w, 1, brc);
        fill(f.Right() - 1, f.y, 1, f.h - 1, brc);
    };
    auto inset = [](Rect f, float d) { return Rect{f.x + d, f.y + d, f.w - 2 * d, f.h - 2 * d}; };
    const float x = std::round(r.x), y = std::round(r.y);
    const Rect a{x, y, std::round(r.Right()) - x, std::round(r.Bottom()) - y};

    switch (kind) {
    case BevelRaised:
        frame(a, kHighlight, kDarkShadow);
        frame(inset(a, 1), kLight, kShadow);
        break;
    case BevelWindow:
        frame(a, kLight, kDarkShadow);
        frame(inset(a, 1), kHighlight, kShadow);
        break;
    case BevelSunken:
    case BevelField:
        frame(a, kShadow, kHighlight);
        frame(inset(a, 1), kDarkShadow, kLight);
        break;
    case BevelPressed:
        frame(a, kDarkShadow, kHighlight);
        frame(inset(a, 1), kShadow, kLight);
        break;
    case BevelDefault:
        frame(a, 0x000000, 0x000000);
        frame(inset(a, 1), kHighlight, kDarkShadow);
        frame(inset(a, 2), kLight, kShadow);
        break;
    case BevelThinRaised:
        frame(a, kHighlight, kShadow);
        break;
    case BevelThinSunken:
        frame(a, kShadow, kHighlight);
        break;
    case BevelFrame:
        frame(a, 0x000000, 0x000000);
        break;
    case BevelEtched:
        frame({a.x + 1, a.y + 1, a.w - 1, a.h - 1}, kHighlight, kHighlight);
        frame({a.x, a.y, a.w - 1, a.h - 1}, kShadow, kShadow);
        break;
    case BevelEtchedH: {
        float cy = std::floor(a.y + a.h / 2) - 1;
        fill(a.x, cy, a.w, 1, kShadow);
        fill(a.x, cy + 1, a.w, 1, kHighlight);
        break;
    }
    case BevelEtchedV: {
        float cx = std::floor(a.x + a.w / 2) - 1;
        fill(cx, a.y, 1, a.h, kShadow);
        fill(cx + 1, a.y, 1, a.h, kHighlight);
        break;
    }
    case BevelGripV: // two raised bars side by side, for horizontal toolbars
        frame({a.x, a.y, 3, a.h}, kHighlight, kShadow);
        frame({a.x + 3, a.y, 3, a.h}, kHighlight, kShadow);
        break;
    case BevelGripH: // two raised bars stacked, for vertical toolbars
        frame({a.x, a.y, a.w, 3}, kHighlight, kShadow);
        frame({a.x, a.y + 3, a.w, 3}, kHighlight, kShadow);
        break;
    default:
        break;
    }
}

void NvgRenderer::UseScheme()
{
    kFace = scheme::Color("face");
    kLight = scheme::Color("light");
    kHighlight = scheme::Color("highlight");
    kShadow = scheme::Color("shadow");
    kDarkShadow = scheme::Color("darkshadow");
    kDisabled = scheme::Color("disabled");
    kSelected = scheme::Color("selected");
    kSelectedText = scheme::Color("selectedtext");
}

const std::vector<uint8_t>* NvgRenderer::SyntaxClasses(Rml::ElementText* text)
{
    Rml::Element* area = text->GetParentNode();
    if (!area || area->GetTagName() != "textarea" || area->HasAttribute("disabled"))
        return nullptr;
    const Rml::String language = area->GetAttribute<Rml::String>("syntax", "");
    if (syntax::FromName(language) == syntax::Language::None)
        return nullptr;
    // The area's own text (its first text element); the second holds the selection, drawn in the selection's colour.
    for (int i = 0; i < area->GetNumChildren(true); ++i)
        if (auto* t = rmlui_dynamic_cast<Rml::ElementText*>(area->GetChild(i))) {
            if (t != text)
                return nullptr;
            break;
        }
    // The lines (white-space: pre: one a text line, each with its break) make up the whole text.
    std::string all;
    for (const auto& line : text->GetLines())
        all += line.text;
    if (syntax_.element != area || syntax_.language != language || syntax_.text != all) {
        syntax_.element = area;
        syntax_.language = language;
        syntax_.classes = syntax::Highlight(all, syntax::FromName(language));
        syntax_.text = std::move(all);
    }
    return &syntax_.classes;
}

void NvgRenderer::DrawText(Rml::Element* el, float alpha)
{
    auto* text = static_cast<Rml::ElementText*>(el);
    const Rml::ComputedValues& cv = el->GetComputedValues();
    const NvgFontEngine::Face* face = fonts_.GetFace(cv.font_face_handle());
    if (!face || text->GetLines().empty())
        return;

    const Rml::Vector2f origin = el->GetAbsoluteOffset(Rml::BoxArea::Border);
    const int emboss = PropertyOr<int>(el, g_textEmboss, EmbossNone);
    const bool underline = cv.text_decoration() == Rml::Style::TextDecoration::Underline;
    const NVGcolor color = ToNvg(cv.color(), alpha);

    nvgFontFaceId(vg_, face->nvgFont);
    nvgFontSize(vg_, float(face->size));
    nvgTextLetterSpacing(vg_, cv.letter_spacing());
    nvgTextAlign(vg_, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);

    // A text area's selected text (RmlUi keeps it in its second text element, and draws the highlight as geometry
    // Pictur does not use): the highlight behind it, in the colour of the area's "selection" (background-color).
    if (Rml::Element* area = el->GetParentNode(); area && area->GetTagName() == "textarea") {
        Rml::ElementText* selected = nullptr;
        Rml::Element* selection = nullptr;
        int texts = 0;
        for (int i = 0; i < area->GetNumChildren(true); ++i) {
            Rml::Element* c = area->GetChild(i);
            if (auto* t = rmlui_dynamic_cast<Rml::ElementText*>(c); t && ++texts == 2)
                selected = t;
            if (c->GetTagName() == "selection")
                selection = c;
        }
        if (selected == text && selection) {
            const Rml::Colourb bg = selection->GetComputedValues().background_color();
            nvgBeginPath(vg_);
            for (const auto& line : text->GetLines()) {
                std::string_view t = line.text;
                while (!t.empty() && (t.back() == '\n' || t.back() == '\r'))
                    t.remove_suffix(1);
                float bounds[4];
                const float w = nvgTextBounds(vg_, 0, 0, t.data(), t.data() + t.size(), bounds);
                const float x = std::round(origin.x + line.position.x), y = std::round(origin.y + line.position.y);
                nvgRect(vg_, x, y - face->metrics.ascent, std::max(w, t.empty() ? 4.f : 0.f), face->metrics.ascent + face->metrics.descent);
            }
            nvgFillColor(vg_, ToNvg(bg, alpha));
            nvgFill(vg_);
        }
    }

    // The Editor: in syntax colours, only the lines in view.
    const std::vector<uint8_t>* classes = emboss == EmbossNone ? SyntaxClasses(text) : nullptr;
    float viewTop = -std::numeric_limits<float>::max(), viewBottom = std::numeric_limits<float>::max(), viewRight = viewBottom;
    if (classes) {
        Rml::Element* area = el->GetParentNode();
        const Rml::Vector2f p = area->GetAbsoluteOffset(Rml::BoxArea::Border), s = area->GetBox().GetSize(Rml::BoxArea::Border);
        viewTop = p.y - face->metrics.descent;
        viewBottom = p.y + s.y + face->metrics.ascent;
        viewRight = p.x + s.x;
    }
    size_t offset = 0; // of the line in the text
    for (const auto& line : text->GetLines()) {
        const size_t lineOffset = offset;
        offset += line.text.size();
        const float x = std::round(origin.x + line.position.x);
        const float y = std::round(origin.y + line.position.y);
        const char* s = line.text.c_str();
        const char* e = s + line.text.size();
        // A line's own break (text areas keep it in the line) is not drawn.
        while (e > s && (e[-1] == '\n' || e[-1] == '\r'))
            --e;
        if (classes) {
            if (y < viewTop || y > viewBottom)
                continue;
            // Runs of one class, each in its colour, to the area's right edge.
            float cx = x;
            for (const char* run = s; run < e && cx < viewRight;) {
                const uint8_t c = (*classes)[lineOffset + size_t(run - s)];
                const char* end = run;
                while (end < e && (*classes)[lineOffset + size_t(end - s)] == c)
                    ++end;
                const unsigned rgb = syntax::Color(c);
                nvgFillColor(vg_, nvgRGBAf(float(rgb >> 16 & 255) / 255, float(rgb >> 8 & 255) / 255, float(rgb & 255) / 255, alpha));
                cx = nvgText(vg_, cx, y, run, end);
                run = end;
            }
            continue;
        }
        auto draw = [&](float dx, float dy, NVGcolor c) {
            nvgFillColor(vg_, c);
            float adv = nvgText(vg_, x + dx, y + dy, s, e);
            if (underline) {
                nvgBeginPath(vg_);
                nvgRect(vg_, x + dx, y + dy + face->metrics.underline_position, adv - (x + dx), 1);
                nvgFill(vg_);
            }
        };
        if (emboss == EmbossDisabled) {
            draw(1, 1, Rgb(kHighlight, alpha));
            draw(0, 0, Rgb(kDisabled, alpha));
        } else if (emboss == EmbossShadow) {
            // A tiny dark shadow below and to the right, so light text reads on pictures.
            draw(1, 1, nvgRGBAf(0, 0, 0, 0.65f * alpha));
            draw(0, 0, color);
        } else {
            draw(0, 0, color);
        }
    }
}

void NvgRenderer::DrawIcon(Rml::Element* el, const Rect& content, float alpha)
{
    Rml::String name;
    if (Rml::Variant* v = el->GetAttribute("icon"))
        name = v->Get<Rml::String>();
    else
        name = PropertyOr<Rml::String>(el, g_icon, "");
    if (name.empty() || name == "none")
        return;

    float size = PropertyOr<float>(el, g_iconSize, 0.f);
    if (size <= 0)
        size = std::min(content.w, content.h);
    if (size <= 0)
        return;
    const float x = std::round(content.x + (content.w - size) / 2);
    const float y = std::round(content.y + (content.h - size) / 2);
    const float weight = PropertyOr<float>(el, g_iconWeight, 1.f);
    const Rml::ComputedValues& cv = el->GetComputedValues();

    if (PropertyOr<int>(el, g_textEmboss, EmbossNone) == EmbossDisabled) {
        icons_.Draw(vg_, name, x + 1, y + 1, size, Rgb(kHighlight, alpha), weight);
        icons_.Draw(vg_, name, x, y, size, Rgb(kDisabled, alpha), weight);
    } else {
        icons_.Draw(vg_, name, x, y, size, ToNvg(cv.color(), alpha), weight);
    }
}

void NvgRenderer::DrawCaret(Rml::Element* input, float alpha)
{
    auto* control = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(input);
    if (!control)
        return;
    const Rml::String type = control->GetAttribute<Rml::String>("type", "text");
    if (type != "text" && type != "password")
        return;

    // The input's text lives in a non-DOM ElementText child.
    Rml::ElementText* textEl = nullptr;
    for (int i = 0; i < input->GetNumChildren(true) && !textEl; ++i)
        textEl = rmlui_dynamic_cast<Rml::ElementText*>(input->GetChild(i));
    const NvgFontEngine::Face* face = fonts_.GetFace(input->GetComputedValues().font_face_handle());
    if (!face)
        return;

    int selStart = 0, selEnd = 0;
    control->GetSelection(&selStart, &selEnd, nullptr);
    const Rml::String value = control->GetValue();
    const Rml::Vector2f content = input->GetAbsoluteOffset(Rml::BoxArea::Content);
    const float baseX = textEl ? textEl->GetAbsoluteOffset(Rml::BoxArea::Border).x : content.x;
    const float lineH = face->metrics.ascent + face->metrics.descent;
    const float h = input->GetBox().GetSize(Rml::BoxArea::Content).y;
    const float top = std::round(content.y + (h - lineH) / 2);

    auto xAt = [&](int index) {
        index = std::clamp(index, 0, int(value.size()));
        return baseX + fonts_.MeasureText(*face, std::string_view(value).substr(0, size_t(index)));
    };

    if (selEnd > selStart) {
        // Classic selection: navy block with white text on top.
        const float x0 = std::round(xAt(selStart)), x1 = std::round(xAt(selEnd));
        nvgBeginPath(vg_);
        nvgRect(vg_, x0, top, x1 - x0, lineH);
        nvgFillColor(vg_, Rgb(kSelected, alpha));
        nvgFill(vg_);
        nvgSave(vg_);
        nvgIntersectScissor(vg_, x0, top, x1 - x0, lineH);
        nvgFontFaceId(vg_, face->nvgFont);
        nvgFontSize(vg_, float(face->size));
        nvgTextAlign(vg_, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
        nvgFillColor(vg_, Rgb(kSelectedText, alpha));
        const float baseline = textEl && !textEl->GetLines().empty()
            ? textEl->GetAbsoluteOffset(Rml::BoxArea::Border).y + textEl->GetLines()[0].position.y
            : top + face->metrics.ascent;
        nvgText(vg_, std::round(baseX), std::round(baseline), value.c_str(), nullptr);
        nvgRestore(vg_);
    } else if (std::fmod(time_, 1.06) < 0.53) {
        const float x = std::round(xAt(selEnd));
        nvgBeginPath(vg_);
        nvgRect(vg_, x, top, 1, lineH);
        nvgFillColor(vg_, Rgb(0x000000, alpha));
        nvgFill(vg_);
    }
}

} // namespace pictur
