// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "app/Platform.hpp"

#include <chrono>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace pictur::platform {

namespace {

fs::path FromEnv(const char* name)
{
#ifdef _WIN32
    // Wide, so folders with non-ASCII names work.
    std::wstring wide(name, name + std::char_traits<char>::length(name));
    if (const wchar_t* v = _wgetenv(wide.c_str()); v && *v)
        return fs::path(v);
    return {};
#else
    const char* v = std::getenv(name);
    return v && *v ? fs::path(v) : fs::path();
#endif
}

} // namespace

fs::path ExecutablePath()
{
#ifdef _WIN32
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
        if (n == 0)
            return {};
        if (n < buffer.size()) {
            buffer.resize(n);
            return fs::path(buffer);
        }
        buffer.resize(buffer.size() * 2);
    }
#else
    std::error_code ec;
    const fs::path exe = fs::canonical("/proc/self/exe", ec);
    return ec ? fs::path() : exe;
#endif
}

fs::path HomeDir()
{
#ifdef _WIN32
    fs::path home = FromEnv("USERPROFILE");
#else
    fs::path home = FromEnv("HOME");
#endif
    return home.empty() ? Roots().front() : home;
}

fs::path ConfigDir()
{
#ifdef _WIN32
    const fs::path appData = FromEnv("APPDATA");
    return (appData.empty() ? HomeDir() : appData) / "Pictur";
#else
    const fs::path xdg = FromEnv("XDG_CONFIG_HOME");
    return (xdg.empty() ? HomeDir() / ".config" : xdg) / "pictur";
#endif
}

std::vector<std::string> ResourceDirs(const std::string& bundled, const std::string& kind)
{
    std::vector<std::string> dirs;
    std::error_code ec;
    const fs::path user = ConfigDir() / kind, own = fs::path(bundled) / kind;
    if (fs::is_directory(user, ec) && !fs::equivalent(user, own, ec))
        dirs.push_back(user.string());
    dirs.push_back(own.string());
    return dirs;
}

std::string UserResourceDir(const std::string& kind)
{
    return (ConfigDir() / kind).string();
}

std::string UserName()
{
#ifdef _WIN32
    return FromEnv("USERNAME").string();
#else
    return FromEnv("USER").string();
#endif
}

std::vector<fs::path> Roots()
{
#ifdef _WIN32
    std::vector<fs::path> roots;
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (drives & (1u << i))
            roots.push_back(fs::path(std::string(1, char('A' + i)) + ":\\"));
    if (roots.empty())
        roots.push_back("C:\\");
    return roots;
#else
    return {"/"};
#endif
}

char ListSeparator()
{
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

std::string DefaultFontDirs()
{
#ifdef _WIN32
    const fs::path windows = FromEnv("WINDIR");
    std::string dirs = ((windows.empty() ? fs::path("C:\\Windows") : windows) / "Fonts").string();
    // Fonts installed for one user (Windows 10 and later).
    if (const fs::path local = FromEnv("LOCALAPPDATA"); !local.empty())
        dirs += ";" + (local / "Microsoft" / "Windows" / "Fonts").string();
    return dirs;
#else
    return "/usr/share/fonts:~/.local/share/fonts";
#endif
}

std::time_t FileTimeToTimeT(fs::file_time_type t)
{
    // By the two clocks' difference now: exact to well within a second.
    const auto system = std::chrono::system_clock::now() +
        std::chrono::duration_cast<std::chrono::system_clock::duration>(t - fs::file_time_type::clock::now());
    return std::chrono::system_clock::to_time_t(system);
}

std::tm LocalTime(std::time_t t)
{
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

} // namespace pictur::platform
