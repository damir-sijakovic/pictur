// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// pictur.conf: user tweaks in a small INI file (~/.config/pictur/pictur.conf).
//
//   [section]
//   key = value    ; comment
//
// The file is created with every option and its default on first run. Values not in the file
// keep their defaults, so old files keep working when options are added.

#include <map>
#include <string>

namespace pictur {

class Config {
public:
    // Loads <dir>/pictur.conf (default: ~/.config/pictur), writing a commented default file first if there is none.
    void Load(const std::string& dir = {});
    const std::string& Path() const { return path_; }

    std::string String(const std::string& key, const std::string& fallback) const; // key: "section.name"
    double Number(const std::string& key, double fallback) const;
    int Int(const std::string& key, int fallback) const;
    bool Bool(const std::string& key, bool fallback) const;
    unsigned Color(const std::string& key, unsigned fallback) const; // #rrggbb

private:
    std::string path_;
    std::map<std::string, std::string> values_;
};

// The application's configuration.
Config& Conf();

} // namespace pictur
