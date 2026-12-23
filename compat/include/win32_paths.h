#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>

// The compatibility layer presents the host filesystem as drive C:, so a
// Windows path and a host path differ only by the prefix and separators.
inline std::string CompatHostToWindowsPath(const std::string& host)
{
    std::string path = "C:";
    for (const char ch : host)
        path.push_back(ch == '/' ? '\\' : ch);
    return path;
}

inline std::string CompatWindowsToHostPath(const std::string& windows)
{
    std::string path = windows;
    if (path.size() >= 2 && path[1] == ':')
        path.erase(0, 2);
    for (char& ch : path)
        if (ch == '\\')
            ch = '/';
    return path.empty() ? "/" : path;
}

// Maps a CSIDL_* folder to a Windows-style path that maps back to a real,
// writable host directory. The game stores its profile and save games under
// CSIDL_PERSONAL + "/Total Overdose/"; returning an unmappable
// "C:\Documents and Settings\..." path makes every save fail.
inline std::string CompatFolderPathForCsidl(const int32_t csidl)
{
    const char* const homeValue = std::getenv("HOME");
    const std::string home =
        (homeValue && homeValue[0]) ? homeValue : "/tmp";
    switch (csidl & 0xff)
    {
    case 0x1a: return CompatHostToWindowsPath(home + "/.config"); // CSIDL_APPDATA
    case 0x1c: return CompatHostToWindowsPath(home + "/.local/share"); // CSIDL_LOCAL_APPDATA
    case 0x05: return CompatHostToWindowsPath(home + "/Documents"); // CSIDL_PERSONAL
    case 0x23: return CompatHostToWindowsPath(home + "/.local/share"); // CSIDL_COMMON_APPDATA
    case 0x24: return "C:\\WINDOWS"; // CSIDL_WINDOWS
    case 0x25: return "C:\\Program Files"; // CSIDL_PROGRAM_FILES
    case 0x26: return "C:\\Program Files\\Common Files";
    case 0x06: return CompatHostToWindowsPath(home + "/Pictures"); // CSIDL_MYPICTURES
    default: return CompatHostToWindowsPath(home);
    }
}
