// Windows opens a path of 260 characters or more only in its long form ("\\?\C:\...", a network path "\\?\UNC\..."): the same rule
// as the player's song files (platform/win32/win32_platform.cpp). Shorter paths come back unchanged. Windows 98 has no long form.
#pragma once
#include <windows.h>
#include <string>

namespace midibn {
namespace synths {

inline std::wstring openable_path(const std::wstring& path)
{
#ifdef MIDIBN_WIN98_BUILD
    return path;
#else
    if (path.compare(0, 4, L"\\\\?\\") == 0) return path;
    const DWORD room = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (room < 248) return path;
    std::wstring full(room, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), room, &full[0], nullptr);
    if (length == 0 || length >= room) return path;
    full.resize(length);
    if (full.compare(0, 4, L"\\\\?\\") == 0) return full;
    return full.compare(0, 2, L"\\\\") == 0 ? L"\\\\?\\UNC" + full.substr(1) : L"\\\\?\\" + full;
#endif
}

// BASSMIDI refuses the long form for every path (BASS error 2) but opens the short 8.3 name Windows keeps beside a long one, and then
// finds the samples an .sfz names ("../piano/a.wav" too) from there. The path in that form; empty when the path is not too long (260 characters or
// more), the disk keeps no short names or the short one is still too long.
inline bool path_too_long(const std::wstring& path)
{
    const std::wstring full = openable_path(path);
    return full.compare(0, 8, L"\\\\?\\UNC\\") == 0 ? full.size() - 6 >= MAX_PATH : full.compare(0, 4, L"\\\\?\\") == 0 && full.size() - 4 >= MAX_PATH;
}
inline std::wstring short_name_path(const std::wstring& path)
{
    if (!path_too_long(path)) return std::wstring();
    const std::wstring full = openable_path(path);
    std::wstring name(full.size() + 1, L'\0');
    const DWORD length = GetShortPathNameW(full.c_str(), &name[0], static_cast<DWORD>(name.size()));
    if (length == 0 || length >= name.size()) return std::wstring();
    name.resize(length);
    if (name.compare(0, 8, L"\\\\?\\UNC\\") == 0) name = L"\\\\" + name.substr(8);
    else if (name.compare(0, 4, L"\\\\?\\") == 0) name.erase(0, 4);
    return name.size() < MAX_PATH ? name : std::wstring();
}
// open(path) gives BASSMIDI's handle or 0: the path as it is, and only when that is refused the short name of a path that is too long.
template <class Open>
inline auto open_font_path(const std::wstring& path, Open open) -> decltype(open(path.c_str()))
{
    auto handle = open(path.c_str());
    if (handle) return handle;
    const std::wstring name = short_name_path(path);
    return name.empty() ? handle : open(name.c_str());
}
// What to tell the user when the path itself is why BASSMIDI could not open the file; empty otherwise.
inline std::string long_path_reason(const std::wstring& path)
{
    if (!path_too_long(path) || !short_name_path(path).empty() || GetFileAttributesW(openable_path(path).c_str()) == INVALID_FILE_ATTRIBUTES) return std::string();
    return "BASSMIDI cannot open a path this long; move the file to a folder with a shorter path";
}

} // namespace synths
} // namespace midibn
