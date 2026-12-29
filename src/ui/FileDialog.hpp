// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Classic Windows Open / Save As dialog (as used by PSP 7), with an image preview pane.
// The dialog markup is #dlg-file in main.rml; App shows and hides it like the other dialogs.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct NVGcontext;

namespace Rml {
class Element;
class ElementDocument;
class Event;
} // namespace Rml

namespace pictur {
struct Rect;
}

namespace pictur::ui {

class FileDialog {
public:
    enum class Mode { Open, Save };
    using AcceptFn = std::function<void(const std::string& path)>;

    explicit FileDialog(Rml::ElementDocument* doc);

    // A "Files of type" entry: its label and extensions (none: every file).
    struct FileType {
        std::string label;
        std::vector<std::string> extensions;
    };

    // Fills the dialog; App then shows #dlg-file. types: the "Files of type" list, when not the image types.
    void Prepare(Mode mode, const std::string& title, const std::filesystem::path& dir, const std::string& fileName, AcceptFn onAccept,
        std::vector<FileType> types = {});

    // OK / Enter. Done: close the dialog and call Finish(path). AskOverwrite: Save onto an existing file,
    // confirm first. Stay: the dialog navigated or showed a problem.
    enum class Result { Stay, Done, AskOverwrite };
    Result Accept(std::string& path);
    void Finish(const std::string& path) const { if (onAccept_) onAccept_(path); }

    bool OnClick(Rml::Event& event);
    bool OnDoubleClick(Rml::Event& event);
    bool OnChange(Rml::Event& event);
    bool OnKey(int glfwKey, bool textFocused); // list navigation; true when handled

    void DrawPreview(NVGcontext* vg, const Rect& content);
    const std::filesystem::path& Directory() const { return dir_; }

    // Favourite folders (kept in pictur.db). The bookmark button's menu lists them, and Remove All Places; a right
    // click on a folder in the list offers Add to Favorites for it (Remove when it is one).
    std::vector<std::string> Favorites() const;
    void AddFavorite(const std::string& dir);
    void RemoveFavorite(const std::string& dir);
    void ClearFavorites();
    // The favourites menu's items (m-fd-fav): every favourite and Remove All Places; or, with 'addOnly', Add (and
    // Remove) for the folder 'dir'.
    std::string FavoritesMenu(const std::string& dir, bool addOnly) const;
    void GoTo(const std::string& dir) { Navigate(dir); }
    // The folder a right click on the list was over ("" when not a folder).
    std::string FolderAt(Rml::Element* target) const;

private:
    struct Entry {
        std::string name;
        bool dir;
        std::uintmax_t size;
        std::filesystem::file_time_type modified;
    };

    void Navigate(const std::filesystem::path& dir);
    void Refresh(); // reads the folder
    void Show();    // sorts the entries and builds the list
    void Select(int index, bool fillName);
    void LoadPreview(const std::string& path);
    bool MatchesFilter(const std::string& name) const;
    void CreateFolder();
    std::vector<std::string> FilterExtensions() const;
    int TypeIndex() const;

    Rml::ElementDocument* doc_;
    Mode mode_ = Mode::Open;
    std::vector<FileType> types_; // the shown "Files of type" list
    AcceptFn onAccept_;
    std::filesystem::path dir_;
    std::vector<Entry> entries_;
    int sortColumn_ = 0;        // 0 name, 1 size, 2 type, 3 modified (clicking a column header)
    bool sortDescending_ = false;
    int selected_ = -1;
    bool folderPicked_ = false; // a folder was picked in the list last: Enter opens it

    // Preview thumbnail (RGBA), uploaded to a NanoVG texture by DrawPreview.
    std::vector<uint8_t> previewPx_;
    int previewW_ = 0, previewH_ = 0;
    bool previewDirty_ = false;
    int previewTex_ = -1;
    bool updating_ = false; // rebuilding controls; ignore their change events
};

} // namespace pictur::ui
