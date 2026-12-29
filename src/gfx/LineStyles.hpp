// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Line styles, as Paint Shop Pro's Draw and Text tools offer them: solid, arrowheads at either or both ends, and
// dashes. Written into an object's SVG: dashes as stroke-dasharray (in steps of the line's width, at least 2 units,
// so thin lines still show them), arrowheads as marker-start / marker-end naming Pictur's arrow <marker>s
// (filled with the line's own stroke, context-stroke; sized from the width, at least 10 units).

#include <string>

namespace pictur {

constexpr int kLineStyles = 8;
// "#3 Arrowhead at End" is style 2 with the name "Arrowhead at End".
const char* LineStyleName(int style);
bool LineStyleHasArrows(int style);
// The attributes for a line of this width in this style (" stroke-dasharray=..." and/or " marker-...=..."; empty
// for Solid). noArrows: the dashes only (text has no ends for arrows).
std::string LineStyleAttributes(int style, float width, bool noArrows = false);
// The <marker>s those attributes name (empty when none), to go in the SVG's <defs>.
std::string LineStyleDefs(int style, float width);
// The same as separate values ("" when the style has none): stroke-dasharray, marker-start, marker-end.
std::string LineStyleDash(int style, float width);
std::string LineStyleMarkerStart(int style, float width);
std::string LineStyleMarkerEnd(int style, float width);
// Which style a shape has, from its stroke-dasharray and whether it has start / end markers (dashes not one of
// Pictur's: Dashed).
int LineStyleOf(const std::string& dasharray, bool markerStart, bool markerEnd, float width);
// The line style list's options for a <select> (each drawn by the "line-style" painter, with its number and name).
std::string LineStyleOptions(int selected);

} // namespace pictur
