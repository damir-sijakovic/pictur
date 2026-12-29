// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Small helpers for working with RmlUi elements.

#include <RmlUi/Core.h>

#include <format>
#include <string>

namespace pictur::ui {

// Nearest element (starting at el) that has the attribute.
inline Rml::Element* Closest(Rml::Element* el, const char* attribute)
{
    for (; el; el = el->GetParentNode())
        if (el->HasAttribute(attribute))
            return el;
    return nullptr;
}

// Nearest element (starting at el) that has the class.
inline Rml::Element* ClosestClass(Rml::Element* el, const char* cls)
{
    for (; el; el = el->GetParentNode())
        if (el->IsClassSet(cls))
            return el;
    return nullptr;
}

inline bool IsInside(Rml::Element* el, Rml::Element* ancestor)
{
    for (; el; el = el->GetParentNode())
        if (el == ancestor)
            return true;
    return false;
}

inline std::string Attr(Rml::Element* el, const char* name, const std::string& fallback = {})
{
    return el ? el->GetAttribute<Rml::String>(name, fallback) : fallback;
}

inline void SetPx(Rml::Element* el, const char* property, float value)
{
    el->SetProperty(property, std::format("{}px", int(value)));
}

inline Rml::Vector2f Pos(Rml::Element* el)
{
    return el->GetAbsoluteOffset(Rml::BoxArea::Border);
}

inline Rml::Vector2f Size(Rml::Element* el)
{
    return el->GetBox().GetSize(Rml::BoxArea::Border);
}

inline bool Contains(Rml::Element* el, Rml::Vector2f p)
{
    const Rml::Vector2f a = Pos(el), s = Size(el);
    return p.x >= a.x && p.y >= a.y && p.x < a.x + s.x && p.y < a.y + s.y;
}

inline std::string Hex(unsigned rgb)
{
    return std::format("#{:06x}", rgb & 0xFFFFFF);
}

// Escape text for insertion into RML.
inline std::string Escape(const std::string& s)
{
    std::string out;
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

} // namespace pictur::ui
