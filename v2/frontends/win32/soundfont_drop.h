// project decision of 12-23): what a synth window does with dropped files. The window itself (form_proc in synth_form.cpp) takes the drop:
// Windows gives files dropped on a control that does not take them itself to the window the control is in.
#pragma once
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>   // DROPFILES

#include <cstring>
#include <string>
#include <vector>

namespace midibn {
namespace win32 {

// All names of a drop (the caller ends the drop with DragFinish).
inline std::vector<std::wstring> dropped_files(HDROP drop)
{
    std::vector<std::wstring> files;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    std::vector<wchar_t> path(32768);
    for (UINT i = 0; i < count; ++i) {
        path[0] = 0;
        if (DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size())) && path[0]) files.push_back(path.data());
    }
    return files;
}

// Whether the file's ending is one of `types` (small letters, a space before and after each: L" dls sf2 sfz ").
inline bool file_type_in(const std::wstring& path, const std::wstring& types)
{
    const size_t dot = path.find_last_of(L".\\/");
    if (dot == std::wstring::npos || path[dot] != L'.' || dot + 1 >= path.size()) return false;
    std::wstring end = L" ";
    for (size_t i = dot + 1; i < path.size(); ++i) end += path[i] >= L'A' && path[i] <= L'Z' ? static_cast<wchar_t>(path[i] - L'A' + L'a') : path[i];
    return end.find(L' ', 1) == std::wstring::npos && types.find(end + L" ") != std::wstring::npos;
}

// Which of the dropped files a synth window opens: the first of its own `types`; else the first soundfont of any type (the synth says why
// it cannot open it); else, with nothing the main window plays among them, the first file (the same message as when it is chosen with the
// button). kDropToPlayer: a MIDI file and no soundfont, for the main window (only when there is one). -1: nothing was dropped.
const int kDropToPlayer = -2;
inline int soundfont_of_drop(const std::vector<std::wstring>& files, const std::wstring& types, bool player)
{
    for (size_t i = 0; i < files.size(); ++i) if (file_type_in(files[i], types)) return static_cast<int>(i);
    for (size_t i = 0; i < files.size(); ++i) if (file_type_in(files[i], L" sf2 sf3 sfz dls sf2pack sfpack ")) return static_cast<int>(i);
    if (player) for (const std::wstring& f : files) if (file_type_in(f, L" mid midi kar rmi zip ")) return kDropToPlayer;   // as drop_text.h
    return files.empty() ? -1 : 0;
}

// For the tests: a drop of these files as Windows makes it, with wide names or with names in the system's code page.
inline HDROP drop_for_tests(const std::vector<std::wstring>& files, bool wide = true)
{
    std::string list;
    for (const std::wstring& f : files) {
        if (wide) { list.append(reinterpret_cast<const char*>(f.c_str()), (f.size() + 1) * sizeof(wchar_t)); continue; }
        char name[1024] = "";
        WideCharToMultiByte(CP_ACP, 0, f.c_str(), -1, name, sizeof(name), nullptr, nullptr);
        list.append(name, lstrlenA(name) + 1);
    }
    list.append(sizeof(wchar_t), '\0');
    const HGLOBAL memory = GlobalAlloc(GHND, sizeof(DROPFILES) + list.size());
    DROPFILES* d = memory ? static_cast<DROPFILES*>(GlobalLock(memory)) : nullptr;
    if (!d) return nullptr;
    d->pFiles = sizeof(DROPFILES);
    d->fWide = wide;
    memcpy(d + 1, list.data(), list.size());
    GlobalUnlock(memory);
    return static_cast<HDROP>(memory);
}
// For the tests: gives the drop to the first window from `at` upwards that takes files, as Windows does. false: none does.
inline bool give_drop_for_tests(HWND at, HDROP drop)
{
    while (at && !(GetWindowLongW(at, GWL_EXSTYLE) & WS_EX_ACCEPTFILES)) at = (GetWindowLongW(at, GWL_STYLE) & WS_CHILD) ? GetParent(at) : nullptr;
    if (at) SendMessageW(at, WM_DROPFILES, reinterpret_cast<WPARAM>(drop), 0);
    else DragFinish(drop);
    return at != nullptr;
}

} // namespace win32
} // namespace midibn
