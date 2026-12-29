// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "ui/FileDialog.hpp"

#include "app/Platform.hpp"
#include "app/SettingsDb.hpp"
#include "gfx/NvgRenderer.hpp"
#include "doc/ImageFile.hpp"
#include "doc/JxlFile.hpp"
#include "doc/PicturFile.hpp"
#include "gfx/Painters.hpp"
#include "ui/UiUtil.hpp"

#include <GLFW/glfw3.h>
#include <nanovgx.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace pictur::ui {

namespace {

constexpr int kPreviewSize = 128;
constexpr std::uintmax_t kMaxPreviewBytes = 64u << 20;

using FileType = FileDialog::FileType;

const std::vector<FileType>& OpenTypes()
{
    static const std::vector<FileType> types = {
        {"All Supported Images", {"pictur", "jxl", "png", "jpg", "jpeg", "bmp", "tga", "gif", "psd", "webp", "pnm", "ppm", "pgm", "hdr", "iff", "ilbm", "lbm", "info"}},
        {"Pictur Image (*.pictur)", {"pictur"}},
        {"PNG - Portable Network Graphics (*.png)", {"png"}},
        {"JPEG - JFIF Compliant (*.jpg, *.jpeg)", {"jpg", "jpeg"}},
        {"BMP - Windows Bitmap (*.bmp)", {"bmp"}},
        {"TGA - Truevision Targa (*.tga)", {"tga"}},
        {"GIF - CompuServe Graphics Interchange (*.gif)", {"gif"}},
        {"PSD - Photoshop (*.psd)", {"psd"}},
        {"WebP (*.webp)", {"webp"}},
        {"JPEG XL (*.jxl)", {"jxl"}},
        {"PNM - Portable Anymap (*.pnm, *.ppm, *.pgm)", {"pnm", "ppm", "pgm"}},
        {"HDR - Radiance (*.hdr)", {"hdr"}},
        {"IFF - Amiga Interleaved Bitmap (*.iff, *.ilbm, *.lbm)", {"iff", "ilbm", "lbm"}},
        {"Amiga Icons (*.info)", {"info"}},
        {"All Files (*.*)", {}},
    };
    return types;
}

const std::vector<FileType>& SaveTypes()
{
    static const std::vector<FileType> types = {
        {"Pictur Image (*.pictur)", {"pictur"}},
        {"PNG - Portable Network Graphics (*.png)", {"png"}},
        {"JPEG XL (*.jxl)", {"jxl"}},
        {"JPEG - JFIF Compliant (*.jpg)", {"jpg", "jpeg"}},
        {"BMP - Windows Bitmap (*.bmp)", {"bmp"}},
        {"TGA - Truevision Targa (*.tga)", {"tga"}},
    };
    return types;
}

std::string Lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string Extension(const std::string& name)
{
    std::string ext = fs::path(name).extension().string();
    return ext.empty() ? ext : Lower(ext.substr(1));
}

// Box-filtered thumbnail of RGBA pixels, no larger than kPreviewSize.
void BoxThumbnail(const unsigned char* data, int w, int h, std::vector<unsigned char>& out, int& ow, int& oh)
{
    const float scale = std::min(1.f, float(kPreviewSize) / float(std::max(w, h)));
    ow = std::max(1, int(std::lround(w * scale)));
    oh = std::max(1, int(std::lround(h * scale)));
    out.assign(size_t(ow) * oh * 4, 0);
    for (int ty = 0; ty < oh; ++ty) {
        const int y0 = ty * h / oh, y1 = std::max(y0 + 1, (ty + 1) * h / oh);
        for (int tx = 0; tx < ow; ++tx) {
            const int x0 = tx * w / ow, x1 = std::max(x0 + 1, (tx + 1) * w / ow);
            unsigned sum[4] = {0, 0, 0, 0};
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x)
                    for (int c = 0; c < 4; ++c)
                        sum[c] += data[(size_t(y) * w + x) * 4 + c];
            const unsigned count = unsigned((y1 - y0) * (x1 - x0));
            for (int c = 0; c < 4; ++c)
                out[(size_t(ty) * ow + tx) * 4 + c] = uint8_t(sum[c] / count);
        }
    }
}

std::string SizeText(std::uintmax_t bytes)
{
    if (bytes < 1024)
        return std::format("{} bytes", bytes);
    return std::format("{} KB", (bytes + 1023) / 1024);
}

std::string TypeText(const std::string& name)
{
    const std::string ext = Extension(name);
    if (ext == "pictur")
        return "Pictur Image";
    if (ext == "iff" || ext == "ilbm" || ext == "lbm")
        return "Amiga IFF Image";
    if (ext == "jxl")
        return "JPEG XL Image";
    if (ext == "info")
        return "Amiga Icon";
    if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "tga" || ext == "gif" || ext == "psd" || ext == "webp" || ext == "hdr")
        return Lower(ext) == "jpeg" ? "JPG Image" : std::string(1, char(std::toupper(ext[0]))) + ext.substr(1) + " Image";
    return ext.empty() ? "File" : ext + " File";
}

std::string DateText(fs::file_time_type t)
{
    const std::time_t tt = platform::FileTimeToTimeT(t);
    const std::tm tm = platform::LocalTime(tt);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

bool IsImageName(const std::string& name)
{
    for (const auto& e : OpenTypes()[0].extensions)
        if (Extension(name) == e)
            return true;
    return false;
}

Rml::ElementFormControlSelect* SelectById(Rml::ElementDocument* doc, const char* id)
{
    return rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById(id));
}

Rml::ElementFormControlInput* InputById(Rml::ElementDocument* doc, const char* id)
{
    return rmlui_dynamic_cast<Rml::ElementFormControlInput*>(doc->GetElementById(id));
}

} // namespace

FileDialog::FileDialog(Rml::ElementDocument* doc) : doc_(doc) {}

void FileDialog::Prepare(Mode mode, const std::string& title, const fs::path& dir, const std::string& fileName, AcceptFn onAccept,
    std::vector<FileType> types)
{
    mode_ = mode;
    types_ = types.empty() ? (mode == Mode::Open ? OpenTypes() : SaveTypes()) : std::move(types);
    onAccept_ = std::move(onAccept);
    updating_ = true;
    if (Rml::Element* t = doc_->GetElementById("fd-title"))
        t->SetInnerRML(Escape(title));
    if (Rml::Element* ok = doc_->GetElementById("fd-ok"))
        ok->SetInnerRML(mode == Mode::Open ? "<u>O</u>pen" : "<u>S</u>ave");
    if (Rml::Element* l = doc_->GetElementById("fd-type-label"))
        l->SetInnerRML(mode == Mode::Open ? "Files of <u>t</u>ype:" : "Save as <u>t</u>ype:");
    if (Rml::Element* l = doc_->GetElementById("fd-lookin-label"))
        l->SetInnerRML(mode == Mode::Open ? "Look <u>i</u>n:" : "Save <u>i</u>n:");

    if (auto* type = SelectById(doc_, "fd-type")) {
        type->RemoveAll();
        const auto& types = types_;
        for (size_t i = 0; i < types.size(); ++i)
            type->Add(Escape(types[i].label), std::to_string(i));
        int sel = 0;
        if (mode == Mode::Save)
            for (size_t i = 0; i < types.size(); ++i)
                for (const auto& e : types[i].extensions)
                    if (e == Extension(fileName))
                        sel = int(i);
        type->SetSelection(sel);
    }
    if (auto* name = InputById(doc_, "fd-name"))
        name->SetValue(fileName);
    updating_ = false;

    std::error_code ec;
    Navigate(fs::is_directory(dir, ec) ? dir : platform::HomeDir());
}

int FileDialog::TypeIndex() const
{
    auto* type = SelectById(doc_, "fd-type");
    return type ? std::max(0, type->GetSelection()) : 0;
}

std::vector<std::string> FileDialog::FilterExtensions() const
{
    const auto& types = types_;
    const int i = TypeIndex();
    return i < int(types.size()) ? types[size_t(i)].extensions : std::vector<std::string>{};
}

bool FileDialog::MatchesFilter(const std::string& name) const
{
    const auto exts = FilterExtensions();
    if (exts.empty())
        return true;
    const std::string e = Extension(name);
    return std::find(exts.begin(), exts.end(), e) != exts.end();
}

void FileDialog::Navigate(const fs::path& dir)
{
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(dir, ec);
    if (ec || !fs::is_directory(canonical, ec))
        return;
    dir_ = canonical;

    // "Look in": the chain of folders from the root down to here, indented like Explorer.
    if (auto* look = SelectById(doc_, "fd-lookin")) {
        updating_ = true;
        look->RemoveAll();
        std::vector<fs::path> chain;
        for (fs::path p = dir_;; p = p.parent_path()) {
            chain.push_back(p);
            if (p == p.parent_path())
                break;
        }
        std::reverse(chain.begin(), chain.end());
        // Every root (Windows: each drive), the current one opened down to here.
        int selection = 0;
        for (const fs::path& root : platform::Roots()) {
            if (root != chain.front()) {
                look->Add(Escape(root.string()), root.string());
                continue;
            }
            for (size_t i = 0; i < chain.size(); ++i) {
                std::string indent;
                for (size_t k = 0; k < i; ++k)
                    indent += "&#160;&#160;";
                const std::string label = chain[i] == chain[i].root_path() ? chain[i].string() : chain[i].filename().string();
                selection = look->Add("<span class=\"indent\">" + indent + "</span>" + Escape(label), chain[i].string());
            }
        }
        look->SetSelection(selection);
        updating_ = false;
    }
    Refresh();
}

void FileDialog::Refresh()
{
    entries_.clear();
    selected_ = -1;
    folderPicked_ = false;
    std::error_code ec;
    for (fs::directory_iterator it(dir_, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.empty() || name[0] == '.')
            continue;
        std::error_code e2;
        const bool isDir = it->is_directory(e2);
        if (!isDir && !MatchesFilter(name))
            continue;
        Entry entry{name, isDir, isDir ? 0 : it->file_size(e2), it->last_write_time(e2)};
        entries_.push_back(std::move(entry));
    }
    Show();
    previewPx_.clear();
    previewDirty_ = true;
    if (Rml::Element* info = doc_->GetElementById("fd-info"))
        info->SetInnerRML("");
}

void FileDialog::Show()
{
    // Folders first (as Explorer), then by the chosen column; the name settles ties.
    const std::string chosen = selected_ >= 0 && selected_ < int(entries_.size()) ? entries_[size_t(selected_)].name : std::string();
    std::sort(entries_.begin(), entries_.end(), [this](const Entry& a, const Entry& b) {
        if (a.dir != b.dir)
            return a.dir;
        auto byName = [](const Entry& x, const Entry& y) { return Lower(x.name) < Lower(y.name); };
        auto compare = [&](const Entry& x, const Entry& y) {
            switch (sortColumn_) {
            case 1:
                if (x.size != y.size)
                    return x.size < y.size;
                break;
            case 2:
                if (const std::string tx = x.dir ? "" : Lower(TypeText(x.name)), ty = y.dir ? "" : Lower(TypeText(y.name)); tx != ty)
                    return tx < ty;
                break;
            case 3:
                if (x.modified != y.modified)
                    return x.modified < y.modified;
                break;
            default: break;
            }
            return byName(x, y);
        };
        return sortDescending_ ? compare(b, a) : compare(a, b);
    });
    // The header shows the column and direction.
    if (Rml::Element* dlg = doc_->GetElementById("dlg-file")) {
        Rml::ElementList heads;
        dlg->QuerySelectorAll(heads, ".fd-header div");
        for (Rml::Element* h : heads) {
            const bool on = h->GetAttribute<int>("sort", -1) == sortColumn_;
            h->SetClass("asc", on && !sortDescending_);
            h->SetClass("desc", on && sortDescending_);
        }
    }
    selected_ = -1;

    std::string rml;
    rml.reserve(entries_.size() * 200);
    for (size_t i = 0; i < entries_.size(); ++i) {
        const Entry& e = entries_[i];
        const char* icon = e.dir ? "filled/folder" : (IsImageName(e.name) ? "photo" : "file");
        rml += std::format(R"(<div class="fd-row" idx="{}"><div class="fd-ic{}" icon="{}"/><div class="fd-name">{}</div>)"
                           R"(<div class="fd-size">{}</div><div class="fd-type">{}</div><div class="fd-date">{}</div></div>)",
            i, e.dir ? " dir" : "", icon, Escape(e.name), e.dir ? "" : SizeText(e.size), e.dir ? "File Folder" : TypeText(e.name),
            DateText(e.modified));
    }
    if (Rml::Element* list = doc_->GetElementById("fd-list")) {
        list->SetInnerRML(rml);
        list->SetScrollTop(0);
    }
    // What was chosen stays chosen.
    if (!chosen.empty())
        for (size_t i = 0; i < entries_.size(); ++i)
            if (entries_[i].name == chosen) {
                Select(int(i), false);
                break;
            }
}

void FileDialog::Select(int index, bool fillName)
{
    Rml::Element* list = doc_->GetElementById("fd-list");
    if (!list || entries_.empty())
        return;
    index = std::clamp(index, 0, int(entries_.size()) - 1);
    if (selected_ >= 0 && selected_ < list->GetNumChildren())
        list->GetChild(selected_)->SetClass("sel", false);
    selected_ = index;
    Rml::Element* row = list->GetChild(index);
    row->SetClass("sel", true);
    // Scrolled only as far as needed to show the row (a click on a visible row leaves the list where it is).
    const float top = row->GetAbsoluteTop() - (list->GetAbsoluteTop() + list->GetClientTop());
    const float bottom = top + row->GetOffsetHeight(), view = list->GetClientHeight();
    if (top < 0)
        list->SetScrollTop(list->GetScrollTop() + top);
    else if (bottom > view)
        list->SetScrollTop(list->GetScrollTop() + bottom - view);

    const Entry& e = entries_[size_t(index)];
    folderPicked_ = e.dir;
    if (fillName && !e.dir)
        if (auto* name = InputById(doc_, "fd-name"))
            name->SetValue(e.name);
    if (e.dir) {
        previewPx_.clear();
        previewDirty_ = true;
        if (Rml::Element* info = doc_->GetElementById("fd-info"))
            info->SetInnerRML("");
    } else {
        LoadPreview((dir_ / e.name).string());
    }
}

void FileDialog::LoadPreview(const std::string& path)
{
    previewPx_.clear();
    previewDirty_ = true;
    Rml::Element* info = doc_->GetElementById("fd-info");
    std::error_code ec;
    int w = 0, h = 0, n = 0;
    if (Extension(path) == "jxl") {
        doc::PatternImage image;
        std::string error;
        if (fs::file_size(path, ec) > kMaxPreviewBytes || !doc::LoadJxlFile(path, image, error)) {
            if (info)
                info->SetInnerRML("No preview available");
            return;
        }
        if (info)
            info->SetInnerRML(std::format("{} x {}<br/>JPEG XL", image.width, image.height));
        BoxThumbnail(reinterpret_cast<const unsigned char*>(image.px.data()), image.width, image.height, previewPx_, previewW_, previewH_);
        return;
    }
    if (const std::string ext = Extension(path); ext == "iff" || ext == "ilbm" || ext == "lbm" || ext == "info") {
        // Amiga images and icons: the picture, with the format's name.
        doc::PatternImage image, selected;
        std::string kind;
        if (fs::file_size(path, ec) > kMaxPreviewBytes || !doc::LoadAmigaFile(path, image, &selected, &kind)) {
            if (info)
                info->SetInnerRML("No preview available");
            return;
        }
        if (info)
            info->SetInnerRML(std::format("{} x {}<br/>{}{}", image.width, image.height, Escape(kind),
                selected.Empty() ? "" : "<br/>+ selected image"));
        BoxThumbnail(reinterpret_cast<const unsigned char*>(image.px.data()), image.width, image.height, previewPx_, previewW_, previewH_);
        return;
    }
    if (Extension(path) == "pictur") {
        // The thumbnail stored in the file.
        std::vector<uint8_t> thumb;
        int tw = 0, th = 0;
        if (!doc::ReadPicturThumbnail(path, thumb, tw, th, w, h)) {
            if (info)
                info->SetInnerRML("No preview available");
            return;
        }
        if (info)
            info->SetInnerRML(std::format("{} x {}<br/>Pictur image", w, h));
        BoxThumbnail(thumb.data(), tw, th, previewPx_, previewW_, previewH_);
        return;
    }
    if (!stbi_info(path.c_str(), &w, &h, &n)) {
        if (info)
            info->SetInnerRML("No preview available");
        return;
    }
    if (info)
        info->SetInnerRML(std::format("{} x {}<br/>{}", w, h, n == 1 ? "Greyscale" : n == 2 || n == 4 ? "16 Million + alpha" : "16 Million colors"));
    if (fs::file_size(path, ec) > kMaxPreviewBytes)
        return;
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!data)
        return;
    BoxThumbnail(data, w, h, previewPx_, previewW_, previewH_);
    stbi_image_free(data);
}

void FileDialog::DrawPreview(NVGcontext* vg, const Rect& r)
{
    if (previewDirty_) {
        if (previewTex_ >= 0)
            nvgDeleteImage(vg, previewTex_);
        previewTex_ = previewPx_.empty() ? -1 : nvgCreateImageRGBA(vg, previewW_, previewH_, 0, previewPx_.data());
        previewDirty_ = false;
    }
    if (previewTex_ < 0)
        return;
    const float x = std::round(r.x + (r.w - float(previewW_)) / 2), y = std::round(r.y + (r.h - float(previewH_)) / 2);
    // Checkerboard behind transparent images.
    FillChecker(vg, x, y, float(previewW_), float(previewH_), 4, x, y);
    nvgBeginPath(vg);
    nvgRect(vg, x, y, float(previewW_), float(previewH_));
    nvgFillPaint(vg, nvgImagePattern(vg, x, y, float(previewW_), float(previewH_), 0, previewTex_, 1));
    nvgFill(vg);
}

void FileDialog::CreateFolder()
{
    std::error_code ec;
    fs::path p = dir_ / "New Folder";
    for (int i = 2; fs::exists(p, ec); ++i)
        p = dir_ / std::format("New Folder ({})", i);
    if (fs::create_directory(p, ec)) {
        Refresh();
        for (size_t i = 0; i < entries_.size(); ++i)
            if (entries_[i].name == p.filename().string())
                Select(int(i), false);
    }
}

FileDialog::Result FileDialog::Accept(std::string& outPath)
{
    auto* nameInput = InputById(doc_, "fd-name");
    std::string name = nameInput ? nameInput->GetValue() : std::string();
    name.erase(0, name.find_first_not_of(" \t"));
    name.erase(name.find_last_not_of(" \t") + 1);

    if (name.empty() || folderPicked_) {
        if (selected_ >= 0 && entries_[size_t(selected_)].dir)
            Navigate(dir_ / entries_[size_t(selected_)].name);
        return Result::Stay;
    }
    if (name[0] == '~')
        name = platform::HomeDir().string() + name.substr(1);
    fs::path p = fs::path(name).is_absolute() ? fs::path(name) : dir_ / name;

    std::error_code ec;
    if (fs::is_directory(p, ec)) {
        Navigate(p);
        if (nameInput)
            nameInput->SetValue("");
        return Result::Stay;
    }
    Rml::Element* info = doc_->GetElementById("fd-info");
    if (mode_ == Mode::Open) {
        if (!fs::exists(p, ec)) {
            if (info)
                info->SetInnerRML("File not found.<br/>Check the file name.");
            return Result::Stay;
        }
        outPath = p.string();
        return Result::Done;
    }
    // Save: add the extension of the chosen type when there is none.
    if (Extension(p.filename().string()).empty()) {
        const auto exts = FilterExtensions();
        if (!exts.empty())
            p += "." + exts.front();
    }
    if (!fs::is_directory(p.parent_path(), ec)) {
        if (info)
            info->SetInnerRML("That folder does not exist.");
        return Result::Stay;
    }
    outPath = p.string();
    return fs::exists(p, ec) ? Result::AskOverwrite : Result::Done;
}

bool FileDialog::OnClick(Rml::Event& event)
{
    Rml::Element* target = event.GetTargetElement();
    if (!IsInside(target, doc_->GetElementById("dlg-file")))
        return false;
    if (Rml::Element* row = ClosestClass(target, "fd-row")) {
        Select(row->GetAttribute<int>("idx", 0), true);
        return true;
    }
    // A column header sorts by it; again, the other way.
    if (Rml::Element* head = Closest(target, "sort"); head && ClosestClass(head, "fd-header")) {
        const int column = head->GetAttribute<int>("sort", 0);
        sortDescending_ = column == sortColumn_ ? !sortDescending_ : false;
        sortColumn_ = column;
        Show();
        return true;
    }
    if (Rml::Element* cmd = Closest(target, "cmd")) {
        const std::string c = Attr(cmd, "cmd");
        if (c == "fd.up") {
            Navigate(dir_.parent_path());
            return true;
        }
        if (c == "fd.home") {
            Navigate(platform::HomeDir());
            return true;
        }
        if (c == "fd.newfolder") {
            CreateFolder();
            return true;
        }
    }
    return false;
}

std::vector<std::string> FileDialog::Favorites() const
{
    std::vector<std::string> out;
    std::istringstream in(Db().Get("files.favorites", ""));
    for (std::string line; std::getline(in, line);)
        if (!line.empty())
            out.push_back(line);
    return out;
}

void FileDialog::AddFavorite(const std::string& dir)
{
    std::vector<std::string> list = Favorites();
    if (dir.empty() || std::find(list.begin(), list.end(), dir) != list.end())
        return;
    list.push_back(dir);
    std::string text;
    for (const std::string& d : list)
        text += d + "\n";
    Db().Set("files.favorites", text);
}

void FileDialog::ClearFavorites()
{
    Db().Set("files.favorites", "");
}

void FileDialog::RemoveFavorite(const std::string& dir)
{
    std::vector<std::string> list = Favorites();
    std::erase(list, dir);
    std::string text;
    for (const std::string& d : list)
        text += d + "\n";
    Db().Set("files.favorites", text);
}

std::string FileDialog::FavoritesMenu(const std::string& dir, bool addOnly) const
{
    const std::string target = dir.empty() ? dir_.string() : dir;
    const std::vector<std::string> list = Favorites();
    const bool known = std::find(list.begin(), list.end(), target) != list.end();
    std::string rml;
    if (!addOnly) {
        // Each favourite where it is (home as ~), the shown folder ticked.
        const std::string home = platform::HomeDir().string();
        for (const std::string& d : list) {
            const std::filesystem::path p(d);
            std::string where = d;
            if (!home.empty() && where.starts_with(home))
                where = "~" + where.substr(home.size());
            rml += std::format(R"(<mi cmd="fd.favgo" folder="{}" icon="folder"{}>{}</mi>)", Escape(d), d == dir_.string() ? R"( checked="1")" : "",
                Escape(where));
        }
        if (list.empty())
            rml += R"(<mi cmd="fd.favnone" disabled="1">(No favorites yet)</mi>)";
        rml += std::format(R"(<sep/><mi cmd="fd.favclear" icon="trash"{}>Remove All Places</mi>)", list.empty() ? R"( disabled="1")" : "");
        return rml;
    }
    // A folder in the list right-clicked: Add to Favorites (Remove when it is one).
    rml += std::format(R"(<mi cmd="fd.favadd" folder="{}" icon="bookmark-plus"{}>Add to Favorites</mi>)", Escape(target), known ? R"( disabled="1")" : "");
    if (known)
        rml += std::format(R"(<mi cmd="fd.favremove" folder="{}" icon="bookmark-minus">Remove from Favorites</mi>)", Escape(target));
    return rml;
}

std::string FileDialog::FolderAt(Rml::Element* target) const
{
    Rml::Element* row = ClosestClass(target, "fd-row");
    if (!row)
        return {};
    const int i = row->GetAttribute<int>("idx", -1);
    if (i < 0 || i >= int(entries_.size()) || !entries_[size_t(i)].dir)
        return {};
    return (dir_ / entries_[size_t(i)].name).string();
}

bool FileDialog::OnDoubleClick(Rml::Event& event)
{
    Rml::Element* row = ClosestClass(event.GetTargetElement(), "fd-row");
    if (!row)
        return false;
    const int i = row->GetAttribute<int>("idx", -1);
    if (i < 0 || i >= int(entries_.size()))
        return false;
    if (entries_[size_t(i)].dir) {
        Navigate(dir_ / entries_[size_t(i)].name);
        return true;
    }
    return false; // App treats a double click on a file as OK
}

bool FileDialog::OnChange(Rml::Event& event)
{
    if (updating_)
        return false;
    Rml::Element* target = event.GetTargetElement();
    if (target->GetId() == "fd-lookin") {
        if (auto* look = SelectById(doc_, "fd-lookin")) {
            const std::string v = look->GetValue();
            if (!v.empty() && fs::path(v) != dir_)
                Navigate(v);
        }
        return true;
    }
    if (target->GetId() == "fd-name") {
        folderPicked_ = false; // typing a name takes over from a folder picked in the list
        return true;
    }
    if (target->GetId() == "fd-type") {
        // Saving: change the extension of the typed name to the chosen type.
        if (mode_ == Mode::Save)
            if (auto* name = InputById(doc_, "fd-name")) {
                fs::path n = name->GetValue();
                const auto exts = FilterExtensions();
                if (!n.empty() && !exts.empty()) {
                    n.replace_extension(exts.front());
                    name->SetValue(n.string());
                }
            }
        Refresh();
        return true;
    }
    return false;
}

bool FileDialog::OnKey(int key, bool textFocused)
{
    switch (key) {
    case GLFW_KEY_DOWN: Select(selected_ + 1, true); return true;
    case GLFW_KEY_UP: Select(std::max(0, selected_ - 1), true); return true;
    case GLFW_KEY_PAGE_DOWN: Select(selected_ + 12, true); return true;
    case GLFW_KEY_PAGE_UP: Select(std::max(0, selected_ - 12), true); return true;
    case GLFW_KEY_HOME:
        if (textFocused)
            return false;
        Select(0, true);
        return true;
    case GLFW_KEY_END:
        if (textFocused)
            return false;
        Select(int(entries_.size()) - 1, true);
        return true;
    case GLFW_KEY_BACKSPACE:
        if (textFocused)
            return false;
        Navigate(dir_.parent_path());
        return true;
    default: return false;
    }
}

} // namespace pictur::ui
