// Test of the names screen readers get for the main window's controls.      main_window_names_test <player.exe>
// exit 0 = pass, 1 = fail, 2 = could not run.      Opens the player (its settings are not read or saved): run it on the hidden desktop.
#include "screen_reader_names.h"
#include <cstdio>
#include <set>

namespace {
struct Find { DWORD pid; HWND w; };
BOOL CALLBACK main_window(HWND w, LPARAM l)
{
    Find* f = reinterpret_cast<Find*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    RECT r = {};
    if (pid == f->pid && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == nullptr && GetWindowRect(w, &r) && r.right - r.left > 300) { f->w = w; return FALSE; }
    return TRUE;
}
BOOL CALLBACK collect(HWND w, LPARAM l) { reinterpret_cast<std::set<std::wstring>*>(l)->insert(msaa_name(w)); return TRUE; }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR: give the player's path\n"); return 2; }
    CoInitialize(nullptr);
    std::wstring line = std::wstring(L"\"") + argv[1] + L"\" --no-settings --stay-in-back --auto-close-ms 20000";
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { std::printf("ERROR: the player did not start\n"); return 2; }
    Find f = { pi.dwProcessId, nullptr };
    for (int i = 0; i < 400 && !f.w; ++i) { Sleep(25); EnumWindows(main_window, reinterpret_cast<LPARAM>(&f)); }
    int failures = 0, checks = 0;
    if (f.w) {
        Sleep(2000);   // the names are given just after the window is shown
        std::set<std::wstring> names;
        EnumChildWindows(f.w, collect, reinterpret_cast<LPARAM>(&names));
        const wchar_t* want[] = { L"MIDI output", L"Rate model", L"Overflow policy", L"Rate", L"Playback position", L"Statistics", L"Queue length limit",
            L"Processing time per event", L"Tempo scale in percent", L"File name", L"File information", L"Playback state" };
        for (const wchar_t* n : want) { ++checks; if (!names.count(n)) { ++failures; std::printf("FAIL: no control is named \"%ls\"\n", n); } }
        PostMessageW(f.w, WM_CLOSE, 0, 0);
    }
    if (WaitForSingleObject(pi.hProcess, 25000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 9);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (!f.w) { std::printf("ERROR: the player's window was not found\n"); return 2; }
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
