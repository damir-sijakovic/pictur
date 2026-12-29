// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Colour schemes (File > Preferences > Color Scheme), as Windows 98's Appearance tab: the colours of the program's own
// interface: window faces and their 3D edges, title bars, text fields, selections, menus, tooltips, and the
// Editor's syntax colours. Not the images, nor the transparency checkerboard (Preferences > Transparency).
//
// The stylesheet (resources/ui/psp.rcss) names its colours $face, $shadow, $title1...; Fill() writes in the current
// scheme's. C++ drawing (bevels, painters) asks Color().
//
// A scheme is a file of "key = #rrggbb" lines with a name line: the built-in ones in resources/schemes, the user's
// in ~/.config/pictur/schemes. Keys it leaves out take the Standard scheme's colours.

#include <string>
#include <vector>

namespace pictur::scheme {

// One row of the Color Scheme list: a name and one or two colours.
struct Item {
    const char* label;
    const char* keys[2]; // the second may be null
    const char* status;
};
const std::vector<Item>& Items();

struct Scheme {
    std::string name;
    std::vector<std::pair<std::string, unsigned>> colors; // every key of Items(), in order
    unsigned Get(const std::string& key) const;
    void Set(const std::string& key, unsigned rgb);
};

Scheme Standard();
// A scheme file; Standard's colours where it says nothing. False when it cannot be read.
bool Load(const std::string& path, Scheme& out);
bool Save(const std::string& path, const Scheme& s);
// "key=rrggbb;..." for the settings database, and back (onto Standard).
std::string Serialize(const Scheme& s);
Scheme Deserialize(const std::string& name, const std::string& text);

// The scheme the interface is drawn in.
const Scheme& Current();
void SetCurrent(const Scheme& s);
unsigned Color(const char* key);

// The stylesheet with each $key replaced by the current scheme's colour (#rrggbb).
std::string Fill(const std::string& rcss);

} // namespace pictur::scheme
