#pragma once
// What differs between Linux and Windows: where the program is, the user's home and settings folders, their
// name, the filesystem's roots and how a list of folders is written.

#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace pictur::platform {

// The running executable (empty when it cannot be found).
std::filesystem::path ExecutablePath();
// The user's home folder: $HOME, or %USERPROFILE% on Windows.
std::filesystem::path HomeDir();
// Where pictur.db and pictur.conf live: $XDG_CONFIG_HOME/pictur or ~/.config/pictur; %APPDATA%\Pictur on Windows.
std::filesystem::path ConfigDir();
// The user's login name ("" when unknown).
std::string UserName();
// The filesystem's tops: "/" on Linux; every drive (C:\, D:\...) on Windows.
std::vector<std::filesystem::path> Roots();
// Separator of folder lists in settings (':' on Linux, ';' on Windows, whose paths have colons).
char ListSeparator();
// The system's font folders, as a ListSeparator()-separated list.
std::string DefaultFontDirs();
// A file time as calendar time (std::chrono::clock_cast is missing from libc++).
std::time_t FileTimeToTimeT(std::filesystem::file_time_type t);
// Calendar time in the local time zone (localtime_r on Linux, localtime_s on Windows).
std::tm LocalTime(std::time_t t);

} // namespace pictur::platform
