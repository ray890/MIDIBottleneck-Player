// the Synth app's file dialogs ("Add a soundfont...", "Find BASS..."), with the real program. Start it on the hidden desktop only:
//   run-hidden.ps1 -Command "& '<...>\synth_file_dialog_test.exe' '<...>\MIDIBottleneckSynth.exe'"
// The app is copied into a new folder in TEMP and started with --null-sink. Nothing is chosen: each dialog is looked at and cancelled.
// exit 0 = pass, 1 = fail, 2 = could not run (no program, or another copy of the synth is running)
#include <windows.h>
#include <cstdio>
#include <string>

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); } }

const UINT kIdAddFont = 110, kIdFindBass = 112;   // main.cpp's control numbers (IdStatus = 100 and on)
struct Windows { DWORD pid; HWND main, panel, dialog; };
static BOOL CALLBACK each(HWND h, LPARAM l)
{
    Windows& w = *reinterpret_cast<Windows*>(l);
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != w.pid) return TRUE;
    wchar_t c[80] = L""; GetClassNameW(h, c, 80);
    if (!wcscmp(c, L"MIDIBottleneckSynthWindow")) w.main = h;
    else if (!wcscmp(c, L"#32770") && IsWindowVisible(h)) w.dialog = h;
    else if (IsWindowVisible(h) && (GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) w.panel = h;
    return TRUE;
}
static Windows look(DWORD pid) { Windows w = { pid, nullptr, nullptr, nullptr }; EnumWindows(each, reinterpret_cast<LPARAM>(&w)); return w; }
template <class F> static bool wait_for(int ms, F f) { for (int t = 0; t < ms; t += 50) { if (f()) return true; Sleep(50); } return f(); }

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR no program given\n"); return 2; }
    wchar_t temp[MAX_PATH]; GetTempPathW(MAX_PATH, temp);
    const std::wstring folder = std::wstring(temp) + L"winsyn-d" + std::to_wstring(GetCurrentProcessId()), exe = folder + L"\\MIDIBottleneckSynth.exe";
    CreateDirectoryW(folder.c_str(), nullptr);
    if (!CopyFileW(argv[1], exe.c_str(), TRUE)) { std::printf("ERROR copy\n"); return 2; }
    std::wstring line = L"\"" + exe + L"\" --null-sink --stay-in-back --no-save --exit-after-ms 30000";
    STARTUPINFOW si = {}; si.cb = sizeof si;
    PROCESS_INFORMATION p = {};
    if (!CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &p)) { std::printf("ERROR start\n"); return 2; }
    int result = 0;
    Windows w = {};
    if (!wait_for(6000, [&] { w = look(p.dwProcessId); return w.main && w.panel; })) { std::printf("ERROR the program's window did not come (another copy may be running)\n"); result = 2; }
    else {
        const HWND panel = w.panel, hidden = w.main;
        Sleep(500);
        for (const UINT id : { kIdAddFont, kIdFindBass }) {
            const std::string name = id == kIdAddFont ? "Add a soundfont: " : "Find BASS: ";
            PostMessageW(hidden, WM_COMMAND, id, 0);
            HWND d = nullptr;
            if (!wait_for(8000, [&] { d = look(p.dwProcessId).dialog; return d != nullptr; })) { std::printf("ERROR %sthe dialog did not come\n", name.c_str()); result = 2; break; }
            Sleep(500);
            check(GetWindow(d, GW_OWNER) == panel, (name + "belongs to the window the user sees, not to the hidden one").c_str());
            check(!IsWindowEnabled(panel), (name + "the window behind it takes no clicks meanwhile").c_str());
            PostMessageW(d, WM_COMMAND, IDCANCEL, 0);
            check(wait_for(5000, [&] { return look(p.dwProcessId).dialog == nullptr; }), (name + "closes").c_str());
            check(wait_for(2000, [&] { return IsWindowEnabled(panel) != FALSE; }), (name + "the window takes clicks again").c_str());
        }
        if (!result) {   // the program ends while a dialog is open
            PostMessageW(hidden, WM_COMMAND, kIdAddFont, 0);
            check(wait_for(8000, [&] { return look(p.dwProcessId).dialog != nullptr; }), "the dialog comes again");
        }
    }
    if (result == 0) {
        DWORD code = 99;
        const bool gone = WaitForSingleObject(p.hProcess, 40000) == WAIT_OBJECT_0;
        if (gone) GetExitCodeProcess(p.hProcess, &code);
        check(gone && code == 0, "the program can end while the dialog is open");
    }
    if (WaitForSingleObject(p.hProcess, 0) != WAIT_OBJECT_0) TerminateProcess(p.hProcess, 99);   // the program this test started
    WaitForSingleObject(p.hProcess, 5000);
    CloseHandle(p.hThread); CloseHandle(p.hProcess);
    DeleteFileW((folder + L"\\MIDIBottleneckSynth.ini").c_str()); DeleteFileW(exe.c_str()); RemoveDirectoryW(folder.c_str());
    if (result) return result;
    std::printf("synth_file_dialog_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
