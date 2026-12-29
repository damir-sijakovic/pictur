// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/ImageDialogs.hpp"

#include "app/Platform.hpp"
#include "doc/Transform.hpp"
#include "ui/ToolOptions.hpp"
#include "ui/UiUtil.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <format>

namespace pictur::ui {

namespace {

double ParseDouble(const std::string& s, double fallback)
{
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end != s.c_str() ? v : fallback;
}

// Floor division, so a shrinking canvas loses its odd pixel on the right and bottom too.
int Half(int diff)
{
    return int(std::floor(diff / 2.0));
}

// "Monday, October 19, 2026 5:50:50 PM", as PSP writes dates.
std::string LongDate(std::time_t t)
{
    const std::tm tm = platform::LocalTime(t);
    static const char* days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char* months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
        "November", "December"};
    const int hour = tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12;
    return std::format("{}, {} {}, {} {}:{:02}:{:02} {}", days[tm.tm_wday], months[tm.tm_mon], tm.tm_mday, tm.tm_year + 1900, hour, tm.tm_min,
        tm.tm_sec, tm.tm_hour < 12 ? "AM" : "PM");
}

std::string FileType(const std::string& path)
{
    if (path.empty())
        return "Pictur";
    std::string ext = std::filesystem::path(path).extension().string();
    for (char& c : ext)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".png")
        return "Portable Network Graphics";
    if (ext == ".jpg" || ext == ".jpeg" || ext == ".jpe" || ext == ".jfif")
        return "JPEG - JFIF Compliant";
    if (ext == ".bmp")
        return "Windows or OS/2 Bitmap";
    if (ext == ".gif")
        return "CompuServe Graphics Interchange";
    if (ext == ".tga")
        return "Truevision Targa";
    if (ext == ".psd")
        return "Photoshop";
    if (ext == ".pnm" || ext == ".ppm" || ext == ".pgm" || ext == ".pbm")
        return "Portable Bitmap";
    if (ext == ".webp")
        return "WebP";
    return ext.empty() ? "Unknown" : ext.substr(1);
}

std::string Kilobytes(size_t bytes)
{
    return std::format("{}K", bytes / 1024);
}

} // namespace

Rml::Element* ImageDialogs::El(const char* id) const
{
    return doc_->GetElementById(id);
}

int ImageDialogs::Num(const char* id) const
{
    Rml::Element* el = El(id);
    return el ? ToolOptions::NumEditValue(el) : 0;
}

void ImageDialogs::SetNum(const char* id, int value)
{
    if (Rml::Element* el = El(id))
        ToolOptions::SetNumEditValue(el, value);
}

bool ImageDialogs::Checked(const char* id) const
{
    Rml::Element* el = El(id);
    return el && el->HasAttribute("checked");
}

std::string ImageDialogs::Text(const char* id) const
{
    if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(El(id)))
        return input->GetValue();
    if (auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(El(id)))
        return select->GetValue();
    Rml::Element* el = El(id);
    return el ? el->GetInnerRML() : std::string();
}

void ImageDialogs::SetText(const char* id, const std::string& value)
{
    if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(El(id))) {
        if (input->GetValue() != value)
            input->SetValue(value);
    } else if (Rml::Element* el = El(id); el && el->GetInnerRML() != value)
        el->SetInnerRML(value);
}

void ImageDialogs::SetOff(Rml::Element* el, bool off)
{
    if (el && el->IsClassSet("off") != off)
        el->SetClass("off", off);
}

void ImageDialogs::SetGroupOff(const char* cls, bool off)
{
    Rml::ElementList list;
    doc_->GetElementsByClassName(list, cls);
    for (Rml::Element* el : list)
        SetOff(el, off);
}

// ---- Change Canvas Size --------------------------------------------------------

void ImageDialogs::PrepareCanvas(const doc::Document& d)
{
    srcW_ = d.Width();
    srcH_ = d.Height();
    SetText("cs-curw", std::to_string(srcW_));
    SetText("cs-curh", std::to_string(srcH_));
    SetNum("cs-width", srcW_);
    SetNum("cs-height", srcH_);
    for (const char* id : {"cs-top", "cs-bottom", "cs-left", "cs-right"})
        SetNum(id, 0);
    last_.clear();
    UpdateCanvas();
}

void ImageDialogs::UpdateCanvas()
{
    // One axis: the two margins add up to the size change; centred, the first gets the lower half.
    auto axis = [&](const char* size, const char* center, const char* first, const char* second, const char* firstLabel,
                    const char* secondLabel, int current) {
        const bool centred = Checked(center);
        for (const char* id : {first, second, firstLabel, secondLabel})
            SetOff(El(id), centred);
        const int diff = Num(size) - current;
        int a = Num(first), b = Num(second);
        if (centred)
            a = Half(diff), b = diff - a;
        else if (last_.contains(second) && std::to_string(b) != last_[second])
            a = diff - b;
        else
            b = diff - a;
        SetNum(first, a);
        SetNum(second, b);
        last_[first] = std::to_string(Num(first));
        last_[second] = std::to_string(Num(second));
    };
    axis("cs-width", "cs-hcenter", "cs-left", "cs-right", "cs-lleft", "cs-lright", srcW_);
    axis("cs-height", "cs-vcenter", "cs-top", "cs-bottom", "cs-ltop", "cs-lbottom", srcH_);
}

// ---- Resize --------------------------------------------------------------------

void ImageDialogs::PrepareResize(const doc::Document& d)
{
    srcW_ = d.Width();
    srcH_ = d.Height();
    SetNum("rs-w", srcW_);
    SetNum("rs-h", srcH_);
    SetNum("rs-pw", 100);
    SetNum("rs-ph", 100);
    SetText("rs-ratio", std::format("{:.4f}", double(srcW_) / srcH_));
    last_.clear();
    UpdateResize();
}

void ImageDialogs::UpdateResize()
{
    const std::string mode = Checked("rs-pct") ? "percent" : Checked("rs-print") ? "print" : "pixel";
    SetGroupOff("rs-g-pixel", mode != "pixel");
    SetGroupOff("rs-g-pct", mode != "percent");
    SetGroupOff("rs-g-print", mode != "print");
    const bool keep = Checked("rs-keep");
    SetOff(El("rs-ratio"), !keep);

    // Pixels per print unit.
    const double res = std::max(0.001, ParseDouble(Text("rs-res"), 72));
    const bool cm = Text("rs-units") == "cm", resCm = Text("rs-resunits") == "cm";
    const double perUnit = res * (cm == resCm ? 1.0 : cm ? 1 / 2.54 : 2.54);
    const double ratio = std::max(0.0001, ParseDouble(Text("rs-ratio"), double(srcW_) / srcH_));

    auto changed = [&](const char* id, const std::string& now) { return !last_.empty() && last_[id] != now; };
    const std::string w = std::to_string(Num("rs-w")), h = std::to_string(Num("rs-h")), pw = std::to_string(Num("rs-pw")),
                      ph = std::to_string(Num("rs-ph")), iw = Text("rs-iw"), ih = Text("rs-ih"), ratioText = Text("rs-ratio");
    int W = Num("rs-w"), H = Num("rs-h");
    std::string source; // the field the user is editing: left as typed
    auto fromWidth = [&] {
        if (keep)
            H = std::max(1, int(std::lround(W / ratio)));
    };
    auto fromHeight = [&] {
        if (keep)
            W = std::max(1, int(std::lround(H * ratio)));
    };
    if (changed("rs-w", w))
        source = "rs-w", fromWidth();
    else if (changed("rs-h", h))
        source = "rs-h", fromHeight();
    else if (changed("rs-pw", pw))
        source = "rs-pw", W = std::max(1, int(std::lround(srcW_ * Num("rs-pw") / 100.0))), fromWidth();
    else if (changed("rs-ph", ph))
        source = "rs-ph", H = std::max(1, int(std::lround(srcH_ * Num("rs-ph") / 100.0))), fromHeight();
    else if (changed("rs-iw", iw))
        source = "rs-iw", W = std::max(1, int(std::lround(ParseDouble(iw, W / perUnit) * perUnit))), fromWidth();
    else if (changed("rs-ih", ih))
        source = "rs-ih", H = std::max(1, int(std::lround(ParseDouble(ih, H / perUnit) * perUnit))), fromHeight();
    else if (changed("rs-ratio", ratioText) || changed("rs-keep", keep ? "1" : "0"))
        fromWidth();

    auto put = [&](const char* id, int v) {
        if (source != id)
            SetNum(id, v);
    };
    auto putText = [&](const char* id, const std::string& v) {
        if (source != id)
            SetText(id, v);
    };
    put("rs-w", W);
    put("rs-h", H);
    put("rs-pw", int(std::lround(W * 100.0 / srcW_)));
    put("rs-ph", int(std::lround(H * 100.0 / srcH_)));
    putText("rs-iw", std::format("{:.3f}", W / perUnit));
    putText("rs-ih", std::format("{:.3f}", H / perUnit));
    // Remember what the fields hold now.
    for (const char* id : {"rs-w", "rs-h", "rs-pw", "rs-ph"})
        last_[id] = std::to_string(Num(id));
    last_["rs-iw"] = Text("rs-iw");
    last_["rs-ih"] = Text("rs-ih");
    last_["rs-ratio"] = Text("rs-ratio");
    last_["rs-keep"] = keep ? "1" : "0";
}

// ---- Image Information ----------------------------------------------------------

void ImageDialogs::PrepareInfo(const doc::Document& d)
{
    auto set = [&](const char* id, const std::string& v) { SetText(id, Escape(v)); };
    const size_t pixels = size_t(d.Width()) * d.Height();
    constexpr double ppi = 72; // images carry no resolution yet
    set("ii-file", d.path.empty() ? std::string() : std::filesystem::path(d.path).filename().string());
    set("ii-type", FileType(d.path));
    set("ii-dim", std::format("{} x {} Pixels", d.Width(), d.Height()));
    set("ii-size", std::format("{:.3f} x {:.3f} Inches", d.Width() / ppi, d.Height() / ppi));
    set("ii-ppi", std::format("{}", int(ppi)));
    set("ii-depth", d.colorMode == doc::ColorMode::Rgb ? "24/16 Million"
            : d.colorMode == doc::ColorMode::Greyscale  ? "8/256 Greys"
                                                        : std::format("8/{} Colors", d.palette.size()));
    set("ii-mod", d.modified ? "Yes" : "No");
    set("ii-sel", d.HasSelection() ? "Yes" : "No");
    set("ii-layers", std::to_string(d.LayerCount()));
    set("ii-alphas", "0");
    // Memory as PSP counts it: colour (3 bytes a pixel) and transparency (1 byte) for each layer.
    const size_t image = pixels * 3 * size_t(d.LayerCount()), selection = d.HasSelection() ? pixels : 0,
                 masks = pixels * size_t(d.LayerCount()), undo = d.UndoBytes();
    set("ii-r-img", Kilobytes(image));
    set("ii-r-sel", Kilobytes(selection));
    set("ii-r-mask", Kilobytes(masks + 512));
    set("ii-r-undo", Kilobytes(undo));
    // The total adds the rounded figures, as PSP's does.
    set("ii-r-total", std::format("{}K", image / 1024 + selection / 1024 + (masks + 512) / 1024 + undo / 1024));
    // Pictur keeps undo in memory, so nothing is on disk.
    set("ii-d-undo", "0K");
    set("ii-d-total", "0K");
    SetText("ii-title", d.creator.title);
    SetText("ii-artist", d.creator.artist);
    SetText("ii-copy", d.creator.copyright);
    SetText("ii-desc", d.creator.description);
    set("ii-created", LongDate(d.created));
    set("ii-modified", LongDate(d.lastModified));
}

// ---- both ----------------------------------------------------------------------

void ImageDialogs::Update(const std::string& dialog)
{
    if (dialog == "dlg-canvas")
        UpdateCanvas();
    else if (dialog == "dlg-resize")
        UpdateResize();
}

bool ImageDialogs::Apply(const std::string& dialog, doc::Document& d, doc::Rgba background, std::string& error)
{
    // Canvas changes take a floating selection down first (undone with the change).
    auto begin = [&](const char* name) {
        d.PushCanvasUndo(name);
        if (d.FloatingIndex() >= 0)
            d.Defloat();
    };
    if (dialog == "dlg-info") {
        const doc::Document::CreatorInfo info{Text("ii-title"), Text("ii-artist"), Text("ii-copy"), Text("ii-desc")};
        if (info.title != d.creator.title || info.artist != d.creator.artist || info.copyright != d.creator.copyright ||
            info.description != d.creator.description) {
            d.creator = info;
            d.modified = true;
        }
        return true;
    }
    if (dialog == "dlg-rotate") {
        double degrees = 90;
        if (Checked("rt-180"))
            degrees = 180;
        else if (Checked("rt-270"))
            degrees = 270;
        else if (Checked("rt-free")) {
            degrees = ParseDouble(Text("rt-angle"), -1);
            if (degrees < 0.01 || degrees > 359.99) {
                error = "Please enter a number of degrees between .01 and 359.99.";
                return false;
            }
        }
        begin("Rotate");
        doc::RotateImage(d, Checked("rt-left") ? -degrees : degrees, Checked("rt-all"), background);
        return true;
    }
    if (dialog == "dlg-canvas") {
        UpdateCanvas();
        const int w = Num("cs-width"), h = Num("cs-height"), left = Num("cs-left"), top = Num("cs-top");
        if (w == d.Width() && h == d.Height() && left == 0 && top == 0)
            return true;
        begin("Canvas Size");
        doc::ResizeCanvas(d, w, h, left, top, background);
        return true;
    }
    if (dialog == "dlg-resize") {
        UpdateResize();
        const int w = Num("rs-w"), h = Num("rs-h");
        if (w == d.Width() && h == d.Height())
            return true;
        const auto type = doc::ResizeType(std::clamp(std::atoi(Text("rs-type").c_str()), 0, 3));
        begin("Resize");
        doc::ResizeImage(d, w, h, type, Checked("rs-all"), background);
        return true;
    }
    return false;
}

} // namespace pictur::ui
