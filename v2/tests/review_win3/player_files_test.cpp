// the player and odd files: player_files_test <player.exe> <a made-up MIDI file, copied to a temporary folder>
// 1. a song with a path of more than 260 characters, dropped on the window, opens; 2. a settings file that is damaged and cannot be
// written: the user is told both. exit 0 = pass, 1 = fail, 2 = could not run. Opens the player: run it on the hidden desktop.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>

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
BOOL CALLBACK collect(HWND w, LPARAM l)
{
    wchar_t t[2048] = L"";
    DWORD_PTR done = 0;
    if (SendMessageTimeoutW(w, WM_GETTEXT, 2048, reinterpret_cast<LPARAM>(t), SMTO_ABORTIFHUNG, 1000, &done)) *reinterpret_cast<std::wstring*>(l) += std::wstring(t) + L"\n";
    return TRUE;
}
bool shows(HWND w, const wchar_t* text, int ms)
{
    for (int i = 0; i * 50 <= ms; ++i, Sleep(50)) {
        std::wstring all;
        collect(w, reinterpret_cast<LPARAM>(&all));
        EnumChildWindows(w, collect, reinterpret_cast<LPARAM>(&all));
        if (all.find(text) != std::wstring::npos) return true;
    }
    return false;
}
int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what) { ++g_checks; if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); }
void drop(HWND w, const std::wstring& path)
{
    const size_t bytes = sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    DROPFILES* d = static_cast<DROPFILES*>(GlobalLock(g));
    d->pFiles = sizeof(DROPFILES);
    d->fWide = TRUE;
    CopyMemory(d + 1, path.c_str(), path.size() * sizeof(wchar_t));
    GlobalUnlock(g);
    if (!PostMessageW(w, WM_DROPFILES, reinterpret_cast<WPARAM>(g), 0)) std::puts("ERROR: the file could not be dropped");
}
}

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    for (int i = 1; i < 3; ++i)
        if (argc < 3 || GetFileAttributesW(argv[i]) == INVALID_FILE_ATTRIBUTES) { std::puts("ERROR: give the player and a MIDI file"); return 2; }
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"review_win3_files_" + std::to_wstring(GetCurrentProcessId());
    const std::wstring part = L"\\" + std::wstring(120, L'd'), prefix = L"\\\\?\\";
    const std::wstring ini = root + L"\\settings.ini", folder = root + part + part, longSong = folder + L"\\far away song.mid", nearSong = root + L"\\near song.mid";
    CreateDirectoryW(root.c_str(), nullptr);
    CreateDirectoryW((prefix + root + part).c_str(), nullptr);
    CreateDirectoryW((prefix + folder).c_str(), nullptr);
    bool ready = CopyFileW(argv[2], (prefix + longSong).c_str(), FALSE) && CopyFileW(argv[2], nearSong.c_str(), FALSE);
    if (FILE* f = _wfopen(ini.c_str(), L"wb")) { std::fputs("this is no settings file\n", f); std::fclose(f); } else ready = false;
    int result = 2;
    PROCESS_INFORMATION pi = {};
    if (!ready || longSong.size() < 260) std::puts("ERROR: the files could not be made");
    else {
        std::wstring line = std::wstring(L"\"") + argv[1] + L"\" --settings \"" + ini + L"\" --stay-in-back --auto-close-ms 25000";
        STARTUPINFOW si = { sizeof si };
        if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) std::puts("ERROR: the player did not start");
        else {
            Find f = { pi.dwProcessId, nullptr };
            for (int i = 0; i < 400 && !f.w; ++i) { Sleep(25); EnumWindows(main_window, reinterpret_cast<LPARAM>(&f)); }
            if (!f.w) std::puts("ERROR: the player's window was not found");
            else {
                check(shows(f.w, L"Your saved settings", 4000), "a damaged settings file: the window says it could not be read");
                Sleep(1500);
                WIN32_FILE_ATTRIBUTE_DATA now = {};
                GetFileAttributesExW(ini.c_str(), GetFileExInfoStandard, &now);
                check(now.nFileSizeLow == 25 && shows(f.w, L"Your saved settings", 0), "nothing was changed: the file is not rewritten and the window still says so");
                SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_READONLY);
                PostMessageW(f.w, WM_SYSCOMMAND, 0x1F30, 0);   // Always on top, a remembered option (main_window.h CmdAlwaysOnTop)
                check(shows(f.w, L"Your settings could", 3000), "then an option changed, the file read-only: the window says it could not be saved");
                drop(f.w, nearSong);
                check(shows(f.w, L"near song", 4000), "a dropped song with a short path opens");
                drop(f.w, longSong);
                check(shows(f.w, L"far away song", 4000), "a dropped song with a path of more than 260 characters opens");
                PostMessageW(f.w, WM_CLOSE, 0, 0);
                result = g_failed ? 1 : 0;
            }
            if (WaitForSingleObject(pi.hProcess, 30000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 9);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(ini.c_str());
    DeleteFileW(nearSong.c_str());
    DeleteFileW((prefix + longSong).c_str());
    RemoveDirectoryW((prefix + folder).c_str());
    RemoveDirectoryW((prefix + root + part).c_str());
    RemoveDirectoryW(root.c_str());
    if (result != 2) std::printf("%d of %d failed\n", g_failed, g_checks);
    return result;
}
