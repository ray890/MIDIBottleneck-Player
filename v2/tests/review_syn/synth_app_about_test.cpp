// the Synth app's About window and its list of soundfonts, with the real program. Start it on the hidden desktop only:
//   run-hidden.ps1 -Command "& '<...>\synth_app_about_test.exe' '<...>\MIDIBottleneckSynth.exe'"
// The program is copied into a new folder in TEMP (its settings stay there) and started with --null-sink: no sound, nothing installed.
// exit 0 = pass, 1 = fail, 2 = could not run (no program, or another copy of the synth is running)
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); } }

const UINT kIdAbout = 108, kIdEffects = 114;   // main.cpp's control numbers (IdStatus = 100 and on)
struct Windows { DWORD pid; HWND main, about, panel; };
static BOOL CALLBACK each(HWND h, LPARAM l)
{
    Windows& w = *reinterpret_cast<Windows*>(l);
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != w.pid) return TRUE;
    wchar_t c[80] = L""; GetClassNameW(h, c, 80);
    if (!wcscmp(c, L"MIDIBottleneckSynthWindow")) w.main = h;
    else if (!wcscmp(c, L"MIDIBottleneckSynthAbout")) w.about = h;
    else if (IsWindowVisible(h) && (GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) w.panel = h;
    return TRUE;
}
static Windows look(DWORD pid) { Windows w = { pid, nullptr, nullptr, nullptr }; EnumWindows(each, reinterpret_cast<LPARAM>(&w)); return w; }
template <class F> static bool wait_for(int ms, F f) { for (int t = 0; t < ms; t += 50) { if (f()) return true; Sleep(50); } return f(); }

static bool start(const std::wstring& exe, const wchar_t* options, PROCESS_INFORMATION& p)
{
    std::wstring line = L"\"" + exe + L"\" --null-sink --stay-in-back " + options;
    STARTUPINFOW si = {}; si.cb = sizeof si;
    return CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &p) != FALSE;
}
static bool ended(PROCESS_INFORMATION& p, int ms, DWORD& code)
{
    const bool done = WaitForSingleObject(p.hProcess, ms) == WAIT_OBJECT_0;
    if (!done) TerminateProcess(p.hProcess, 99);
    WaitForSingleObject(p.hProcess, 5000);
    GetExitCodeProcess(p.hProcess, &code); CloseHandle(p.hThread); CloseHandle(p.hProcess);
    return done;
}

// Does Windows itself give the keyboard back here? A window owns a second one; the owner is enabled and the active second one destroyed, as
// About does it. On a hidden desktop without a foreground window Windows then leaves NO window active (seen 12-23, 4:39 AM, with nothing of
// our program running), so the program can only be held to it where this returns true.
static bool windows_gives_back()
{
    WNDCLASSW c = {}; c.lpfnWndProc = DefWindowProcW; c.lpszClassName = L"revsyn-control"; c.hInstance = GetModuleHandleW(nullptr); RegisterClassW(&c);
    const HWND owner = CreateWindowExW(0, c.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300, nullptr, nullptr, c.hInstance, nullptr);
    const HWND second = CreateWindowExW(0, c.lpszClassName, L"second", WS_CAPTION | WS_SYSMENU | WS_VISIBLE, 20, 20, 200, 200, owner, nullptr, c.hInstance, nullptr);
    EnableWindow(owner, FALSE);
    const bool was = GetActiveWindow() == second;
    EnableWindow(owner, TRUE); DestroyWindow(second);
    const bool back = was && GetActiveWindow() == owner;
    DestroyWindow(owner);
    return back;
}

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR no program given\n"); return 2; }
    wchar_t temp[MAX_PATH]; GetTempPathW(MAX_PATH, temp);
    const std::wstring folder = std::wstring(temp) + L"revsyn-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring exe = folder + L"\\MIDIBottleneckSynth.exe", ini = folder + L"\\MIDIBottleneckSynth.ini";
    CreateDirectoryW(folder.c_str(), nullptr);
    if (!CopyFileW(argv[1], exe.c_str(), TRUE)) { std::printf("ERROR copy\n"); return 2; }
    FILE* f = nullptr;
    if (_wfopen_s(&f, ini.c_str(), L"wb") || !f) { std::printf("ERROR settings file\n"); return 2; }
    std::fprintf(f, "mode=0\nbass_font.count=70\n");
    for (int i = 0; i < 70; ++i) std::fprintf(f, "bass_font.%d=C:\\not there\\font%d.sf2\n", i, i);
    std::fclose(f);

    int result = 0;
    PROCESS_INFORMATION p; DWORD code = 0; Windows w = {};
    if (!start(exe, L"--exit-after-ms 9000", p)) { std::printf("ERROR start\n"); result = 2; }
    else if (!wait_for(6000, [&] { w = look(p.dwProcessId); return w.main && w.panel; })) {
        ended(p, 0, code); std::printf("ERROR the program's window did not come (exit %lu; 1 = another copy is running)\n", code); result = 2;
    }
    else {
        const HWND panel = w.panel, hidden = w.main;
        const DWORD thread = GetWindowThreadProcessId(panel, nullptr);
        PostMessageW(hidden, WM_COMMAND, kIdEffects, 0);   // any setting: the settings are saved
        PostMessageW(hidden, WM_COMMAND, kIdAbout, 0);
        check(wait_for(3000, [&] { w = look(p.dwProcessId); return w.about != nullptr; }), "about: opens");
        Sleep(200);
        check(w.about && GetWindow(w.about, GW_OWNER) == panel, "about: belongs to the window the user sees, not to the hidden one");
        check(!IsWindowEnabled(panel), "about: the window behind it takes no clicks meanwhile");
        PostMessageW(w.about, WM_COMMAND, IDOK, 0);
        check(wait_for(3000, [&] { return look(p.dwProcessId).about == nullptr; }), "about: closes");
        Sleep(300);
        GUITHREADINFO gi = {}; gi.cbSize = sizeof gi; const BOOL got = GetGUIThreadInfo(thread, &gi);
        wchar_t cls[80] = L""; if (gi.hwndActive) GetClassNameW(gi.hwndActive, cls, 80);
        std::printf("after About: read %d, active %p (%ls), window %p, hidden %p, foreground %p\n", got, static_cast<void*>(gi.hwndActive), cls,
                    static_cast<void*>(panel), static_cast<void*>(hidden), static_cast<void*>(GetForegroundWindow()));
        check(IsWindowEnabled(panel) != FALSE, "about: the window takes clicks again");
        check(gi.hwndActive != hidden, "about: the keyboard does not go to the hidden window");
        if (gi.hwndActive == panel || windows_gives_back()) check(gi.hwndActive == panel, "about: the keyboard goes back to the window");
        else std::printf("NOT CHECKED about: the keyboard goes back to the window (Windows gives it back to no window on this desktop now)\n");
        PostMessageW(hidden, WM_COMMAND, kIdAbout, 0);
        check(wait_for(3000, [&] { return look(p.dwProcessId).about != nullptr; }), "about: opens again");
        check(ended(p, 14000, code) && code == 0, "about: the program can end while it is open");
        char line[400]; int count = -1; bool last = false;
        if (!_wfopen_s(&f, ini.c_str(), L"rb") && f) {
            while (std::fgets(line, sizeof line, f)) {
                if (!std::strncmp(line, "bass_font.count=", 16)) count = std::atoi(line + 16);
                if (!std::strncmp(line, "bass_font.69=", 13)) last = true;
            }
            std::fclose(f);
        }
        std::printf("soundfonts kept: %d of 70\n", count);
        check(count == 70 && last, "soundfonts: every chosen one is still in the settings after a start");
    }
    DeleteFileW(ini.c_str()); DeleteFileW(exe.c_str()); RemoveDirectoryW(folder.c_str());
    if (result) return result;
    std::printf("synth_app_about_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
