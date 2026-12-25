// the keyboard in the Synth app's "Advanced..." and About windows, with the real program. Start it on the hidden desktop only:
//   run-hidden.ps1 -Command "& '<...>\synth_app_keys_test.exe' '<...>\MIDIBottleneckSynth.exe'"
// The program is copied into a new folder in TEMP (its settings stay there) and started with --null-sink: no sound, nothing installed.
// Enter is never sent while "Source page" has the keyboard: it would open the browser. That case is tested on this program's own window.
// exit 0 = pass, 1 = fail, 2 = could not run (no program, or another copy of the synth is running)
#include "../../synths/win-synth/src/dialog_keys.h"
#include <cstdio>
#include <string>
#include <utility>

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); } }
template <class F> static bool wait_for(int ms, F f) { for (int t = 0; t < ms; t += 20) { if (f()) return true; Sleep(20); } return f(); }

struct Find { DWORD pid; const wchar_t* cls; HWND found; };
static BOOL CALLBACK each(HWND h, LPARAM l)
{
    Find& f = *reinterpret_cast<Find*>(l);
    DWORD pid = 0;
    wchar_t c[80] = L"";
    GetWindowThreadProcessId(h, &pid);
    GetClassNameW(h, c, 80);
    if (pid == f.pid && !wcscmp(c, f.cls)) { f.found = h; return FALSE; }
    return TRUE;
}
static HWND look(DWORD pid, const wchar_t* cls) { Find f = { pid, cls, nullptr }; EnumWindows(each, reinterpret_cast<LPARAM>(&f)); return f.found; }

static DWORD g_thread = 0;
static HWND focus() { GUITHREADINFO g = {}; g.cbSize = sizeof g; GetGUIThreadInfo(g_thread, &g); return g.hwndFocus; }
static int focus_id() { const HWND f = focus(); return f ? GetDlgCtrlID(f) : -1; }
static void key(WPARAM vk, bool shift = false)   // to the control that has the keyboard, with the scan code of a real press
{
    const HWND f = focus();
    BYTE state[256] = {};
    GetKeyboardState(state);
    state[VK_SHIFT] = shift ? 0x80 : 0;
    SetKeyboardState(state);
    const LPARAM scan = 1 | static_cast<LPARAM>(MapVirtualKeyW(static_cast<UINT>(vk), 0)) << 16;
    PostMessageW(f, WM_KEYDOWN, vk, scan);
    PostMessageW(f, WM_KEYUP, vk, scan | 0xC0000000);
    Sleep(150);
    state[VK_SHIFT] = 0;
    SetKeyboardState(state);
}
static std::wstring text(HWND h) { wchar_t t[80] = L""; SendMessageW(h, WM_GETTEXT, 80, reinterpret_cast<LPARAM>(t)); return t; }

static int g_pressed = 0;
static LRESULT CALLBACK own_proc(HWND h, UINT m, WPARAM w, LPARAM l) { if (m == WM_COMMAND && HIWORD(w) == BN_CLICKED) g_pressed = LOWORD(w); return DefWindowProcW(h, m, w, l); }
static void own_window()   // Enter presses the button that has the keyboard, not the default one
{
    WNDCLASSW c = {};
    c.lpfnWndProc = own_proc; c.lpszClassName = L"revsyn9-own"; c.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&c);
    const HWND w = CreateWindowExW(0, c.lpszClassName, L"own", WS_CAPTION | WS_VISIBLE, 0, 0, 300, 200, nullptr, nullptr, c.hInstance, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 60, 30, w, reinterpret_cast<HMENU>(1), c.hInstance, nullptr);
    const HWND src = CreateWindowExW(0, L"BUTTON", L"Source page", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 70, 0, 60, 30, w, reinterpret_cast<HMENU>(901), c.hInstance, nullptr);
    SetFocus(src);
    PostMessageW(src, WM_KEYDOWN, VK_RETURN, 1 | 0x1C << 16);
    MSG m;
    for (int i = 0; i < 20; ++i, Sleep(10)) while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) if (!mbsynth::dialog_key(w, m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    check(g_pressed == 901, "Enter presses the button that has the keyboard");
    DestroyWindow(w);
}

// The "Sound engine:" box's BASSMIDI entry, wherever the box is now.
static BOOL CALLBACK engine_box(HWND h, LPARAM l)
{
    std::wstring& s = *reinterpret_cast<std::wstring*>(l);
    wchar_t c[80] = L"", t[300] = L"";
    GetClassNameW(h, c, 80);
    if (!lstrcmpiW(c, L"ComboBox") && SendMessageW(h, CB_GETLBTEXTLEN, 1, 0) < 299 && SendMessageW(h, CB_GETLBTEXT, 1, reinterpret_cast<LPARAM>(t)) != CB_ERR && !wcsncmp(t, L"BASSMIDI", 8)) s = t;
    return TRUE;
}
static BOOL CALLBACK engine_window(HWND h, LPARAM l)
{
    const std::pair<DWORD, std::wstring>& w = *reinterpret_cast<std::pair<DWORD, std::wstring>*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == w.first) EnumChildWindows(h, engine_box, reinterpret_cast<LPARAM>(&w.second));
    return TRUE;
}
static std::wstring engine_text(DWORD pid) { std::pair<DWORD, std::wstring> w(pid, L""); EnumWindows(engine_window, reinterpret_cast<LPARAM>(&w)); return w.second; }

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR no program given\n"); return 2; }
    own_window();
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring folder = std::wstring(temp) + L"revsyn9-" + std::to_wstring(GetCurrentProcessId()), exe = folder + L"\\MIDIBottleneckSynth.exe";
    CreateDirectoryW(folder.c_str(), nullptr);
    if (!CopyFileW(argv[1], exe.c_str(), TRUE)) { std::printf("ERROR copy\n"); return 2; }
    std::wstring line = L"\"" + exe + L"\" --null-sink --stay-in-back --exit-after-ms 40000";
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION p;
    if (!CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &p)) { std::printf("ERROR start\n"); return 2; }
    HWND main = nullptr;
    int result = 0;
    if (!wait_for(8000, [&] { return (main = look(p.dwProcessId, L"MIDIBottleneckSynthWindow")) != nullptr; })) { std::printf("ERROR no window (another copy running?)\n"); result = 2; }
    else {
        Sleep(1500);
        g_thread = GetWindowThreadProcessId(main, nullptr);
        MSG m;
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);
        if (!AttachThreadInput(GetCurrentThreadId(), g_thread, TRUE)) { std::printf("ERROR the keyboard state cannot be shared\n"); result = 2; }
        const wchar_t* const advanced = L"MIDIBottleneckSynthAdvanced";
        HWND a = nullptr;
        auto open = [&](WPARAM id, const wchar_t* cls) {
            PostMessageW(main, WM_COMMAND, id, 0);
            if (!wait_for(4000, [&] { return (a = look(p.dwProcessId, cls)) != nullptr; })) return false;
            Sleep(300);
            SetFocus(a);
            return focus() == a;
        };
        check(engine_text(p.dwProcessId) == L"BASSMIDI (your soundfonts)", "engine choice: without the BASS files it does not say they are there");
        const UINT kAbout = 108, kAdvanced = 120, kFirst = 2000;   // main.cpp's control numbers
        if (!result && !open(kAdvanced, advanced)) { std::printf("ERROR \"Advanced...\" did not open with the keyboard\n"); result = 2; }
        if (!result) {
            key(VK_TAB);
            check(focus_id() == static_cast<int>(kFirst), "Advanced: Tab goes to the first box");
            key(VK_TAB);
            check(focus_id() == static_cast<int>(kFirst) + 1, "Advanced: Tab goes on to its ? button");
            key(VK_TAB, true);
            check(focus_id() == static_cast<int>(kFirst), "Advanced: Shift+Tab goes back");
            const HWND box = GetDlgItem(a, kFirst);
            const std::wstring was = text(box);
            std::printf("first box: \"%ls\"\n", was.c_str());
            SetFocus(box);
            SendMessageW(box, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"x"));
            key(VK_RETURN);
            check(look(p.dwProcessId, advanced) == a && text(box) == was, "Advanced: Enter in a box checks the number and leaves the window open");
            SetFocus(GetDlgItem(a, kFirst + 2));
            SendMessageW(box, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"x"));
            key(VK_RETURN);
            check(text(box) == was, "Advanced: Enter on Reset presses it");
            SetFocus(box);
            key(VK_ESCAPE);
            check(wait_for(1500, [&] { return look(p.dwProcessId, advanced) == nullptr; }), "Advanced: Escape closes it");
            check(IsWindow(main) != FALSE, "Advanced: the program goes on after Escape");
            if (HWND still = look(p.dwProcessId, advanced)) { SendMessageW(still, WM_CLOSE, 0, 0); Sleep(300); }
            if (open(kAdvanced, advanced)) {
                SetFocus(GetDlgItem(a, 1999));
                key(VK_RETURN);
                check(wait_for(1500, [&] { return look(p.dwProcessId, advanced) == nullptr; }), "Advanced: Enter on Close closes it");
                if (HWND still = look(p.dwProcessId, advanced)) { SendMessageW(still, WM_CLOSE, 0, 0); Sleep(300); }
            } else check(false, "Advanced: opens again");
            const wchar_t* const about = L"MIDIBottleneckSynthAbout";
            if (open(kAbout, about)) {
                const HWND licence = FindWindowExW(a, nullptr, L"EDIT", nullptr);
                key(VK_TAB);
                check(focus() == licence, "About: Tab goes to the licence text");
                SetFocus(licence);
                key(VK_TAB);
                check(focus_id() == IDOK, "About: Tab goes on to Close");
                key(VK_TAB);
                check(focus_id() == 901, "About: Tab goes on to Source page");
                key(VK_TAB, true);
                check(focus_id() == IDOK, "About: Shift+Tab goes back to Close");
                SetFocus(licence);
                key(VK_ESCAPE);
                check(wait_for(1500, [&] { return look(p.dwProcessId, about) == nullptr; }), "About: Escape closes it");
                if (HWND still = look(p.dwProcessId, about)) { SendMessageW(still, WM_CLOSE, 0, 0); Sleep(300); }
                if (open(kAbout, about)) {
                    SetFocus(GetDlgItem(a, IDOK));
                    key(VK_RETURN);
                    check(wait_for(1500, [&] { return look(p.dwProcessId, about) == nullptr; }), "About: Enter on Close closes it");
                } else check(false, "About: opens again");
            } else check(false, "About: opens");
        }
    }
    const HWND left = look(p.dwProcessId, L"MIDIBottleneckSynthAbout");
    if (left) SendMessageW(left, WM_CLOSE, 0, 0);
    if (main) PostMessageW(main, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(p.hProcess, 8000) != WAIT_OBJECT_0) { TerminateProcess(p.hProcess, 99); WaitForSingleObject(p.hProcess, 5000); std::printf("the program had to be stopped\n"); }
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
    // The same with two files of those names beside the program (empty ones: in Sonivox mode only looked for, never loaded)
    const std::wstring bass[2] = { folder + L"\\bass.dll", folder + L"\\bassmidi.dll" };
    if (!result) {
        for (const std::wstring& b : bass) CloseHandle(CreateFileW(b.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
        line = L"\"" + exe + L"\" --null-sink --stay-in-back --exit-after-ms 3000";
        if (!CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &p)) { std::printf("ERROR second start\n"); result = 2; }
        else {
            check(wait_for(2500, [&] { return engine_text(p.dwProcessId) == L"BASSMIDI (your soundfonts; BASS is included beside this program)"; }), "engine choice: with the BASS files beside it, it says so");
            if (WaitForSingleObject(p.hProcess, 10000) != WAIT_OBJECT_0) { TerminateProcess(p.hProcess, 99); WaitForSingleObject(p.hProcess, 5000); }
            CloseHandle(p.hThread);
            CloseHandle(p.hProcess);
        }
        for (const std::wstring& b : bass) DeleteFileW(b.c_str());
    }
    DeleteFileW((folder + L"\\MIDIBottleneckSynth.ini").c_str());
    DeleteFileW(exe.c_str());
    RemoveDirectoryW(folder.c_str());
    if (result) return result;
    std::printf("synth_app_keys_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
