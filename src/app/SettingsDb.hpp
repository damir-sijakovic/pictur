// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// pictur.db: what the application remembers between sessions (colours, folders, recent files...),
// in SQLite. Hand-edited tweaks live in pictur.conf instead (see Config).
//
// Location: a pictur.db next to the executable when one exists there (portable mode), otherwise
// $XDG_CONFIG_HOME/pictur/pictur.db (~/.config/pictur/pictur.db), or %APPDATA%\Pictur\pictur.db on Windows.
//
// Schema (PRAGMA user_version = 1):
//   settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)
//   recent_files(position INTEGER PRIMARY KEY, path TEXT NOT NULL)

#include <optional>
#include <utility>
#include <string>
#include <vector>

struct sqlite3;

namespace pictur {

class SettingsDb {
public:
    ~SettingsDb();

    // Opens (and creates or upgrades) the database. On first use, imports the old settings.txt.
    bool Open();
    void Close();
    const std::string& Path() const { return path_; }
    bool Portable() const { return portable_; }

    std::optional<std::string> Get(const std::string& key) const;
    std::string Get(const std::string& key, const std::string& fallback) const;
    void Set(const std::string& key, const std::string& value);
    void Remove(const std::string& key);
    // All settings whose key starts with prefix.
    std::vector<std::pair<std::string, std::string>> Prefixed(const std::string& prefix) const;

    std::vector<std::string> RecentFiles() const;
    void SetRecentFiles(const std::vector<std::string>& paths);

    // Groups several writes into one transaction (one disk sync).
    void Begin();
    void Commit();

private:
    bool Exec(const char* sql) const;
    void ImportSettingsTxt(const std::string& file);

    sqlite3* db_ = nullptr;
    std::string path_;
    bool portable_ = false;
};

// The application's settings database.
SettingsDb& Db();

} // namespace pictur
