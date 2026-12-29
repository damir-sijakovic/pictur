// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Image menu's Rotate, Change Canvas Size and Resize dialogs, laid out and linked as in Paint Shop Pro 7:
// Canvas Size keeps its Top/Bottom and Left/Right margins adding up to the size change (centring uses the
// lower half on the top and left); Resize keeps pixel, percentage and print sizes in step, with the
// aspect ratio held when asked.

#include "doc/Document.hpp"

#include <map>
#include <string>

namespace Rml {
class Element;
class ElementDocument;
} // namespace Rml

namespace pictur::ui {

class ImageDialogs {
public:
    explicit ImageDialogs(Rml::ElementDocument* doc) : doc_(doc) {}

    static bool Handles(const std::string& dialog) { return dialog == "dlg-rotate" || dialog == "dlg-canvas" || dialog == "dlg-resize" || dialog == "dlg-info"; }

    // Fill a dialog for the image before showing it (choices the user made last time stay).
    void PrepareCanvas(const doc::Document& d);
    void PrepareResize(const doc::Document& d);
    // Image Information: file, size, status and memory on the first page, creator information on the second.
    void PrepareInfo(const doc::Document& d);
    // Keeps linked fields in step and greys out the unused ones; call every frame while the dialog is on top.
    void Update(const std::string& dialog);
    // Applies the dialog to the image, with an undo step. False (and error set) when a value is out of range.
    bool Apply(const std::string& dialog, doc::Document& d, doc::Rgba background, std::string& error);

private:
    Rml::Element* El(const char* id) const;
    int Num(const char* id) const;
    void SetNum(const char* id, int value);
    bool Checked(const char* id) const;
    std::string Text(const char* id) const;
    void SetText(const char* id, const std::string& value);
    void SetOff(Rml::Element* el, bool off);
    void SetGroupOff(const char* cls, bool off);
    void UpdateCanvas();
    void UpdateResize();

    Rml::ElementDocument* doc_;
    int srcW_ = 1, srcH_ = 1;                  // the image's size when the dialog opened
    std::map<std::string, std::string> last_; // field values seen last frame, to tell which one the user changed
};

} // namespace pictur::ui
