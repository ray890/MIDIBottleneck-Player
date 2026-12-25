// the answer of the 9x player's own GetGUIThreadInfo (platform/win9x/w98_win95_stubs.cpp) on a Windows without that
// function (Windows 95), tried on a modern PC: the look-up of the real function is made to fail. Run it on a hidden desktop
// (v2/tools/visual/run-hidden.ps1): it shows an empty 1 x 1 menu window for a moment.
//   g++ -std=c++17 -O1 -DWINVER=0x0501 -D_WIN32_WINNT=0x0501 -static w98_win95_stubs_tests.cpp -lcomctl32 -lgdi32
// Exit 0 pass, 1 a check failed, 2 ERROR (no menu window could be made).
#include <windows.h>
#include <cstdio>
#include <cstring>

static FARPROC real_address(HMODULE m, LPCSTR n) { return GetProcAddress(m, n); }
static FARPROC test_address(HMODULE m, LPCSTR n) { return std::strcmp(n, "GetGUIThreadInfo") == 0 || std::strncmp(n, "MonitorFrom", 11) == 0 ? nullptr : real_address(m, n); }
#define GetProcAddress test_address
#include "../platform/win9x/w98_win95_stubs.cpp"
#undef GetProcAddress

static int g_noted = 0, g_failed = 0;
extern "C" void w98_note_missing(const char*, const char* name, const char*) { if (std::strcmp(name, "GetGUIThreadInfo") == 0) ++g_noted; }
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++g_failed; }
static bool in_menu(DWORD thread)   // as sonivox_panel.cpp asks
{
    GUITHREADINFO g = { sizeof(g) };
    return GetGUIThreadInfo(thread, &g) && (g.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE)) != 0;
}
static DWORD g_main = 0;
static DWORD WINAPI other(LPVOID) { return (in_menu(GetCurrentThreadId()) ? 1 : 0) | (in_menu(g_main) ? 2 : 0); }

int main()
{
    g_main = GetCurrentThreadId();
    // Windows 95 has no MonitorFrom...: a place beside its one screen (kept from a larger screen size) is on no screen.
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    RECT inside = { 10, 10, 200, 100 }, beside = { sw + 10, 10, sw + 200, 100 }, below = { 10, sh, 200, sh + 90 }, edge = { sw - 1, sh - 1, sw + 50, sh + 50 };
    check(MonitorFromRect(&inside, MONITOR_DEFAULTTONULL) != nullptr, "Windows 95: a window on the screen is on the screen");
    check(MonitorFromRect(&beside, MONITOR_DEFAULTTONULL) == nullptr, "Windows 95: a window right of the screen is on no screen");
    check(MonitorFromRect(&below, MONITOR_DEFAULTTONULL) == nullptr, "Windows 95: a window just below the screen is on no screen");
    check(MonitorFromRect(&edge, MONITOR_DEFAULTTONULL) != nullptr, "Windows 95: a window with one corner on the screen is on the screen");
    check(MonitorFromRect(&beside, MONITOR_DEFAULTTONEAREST) != nullptr, "Windows 95: the nearest screen is always the one screen");
    const POINT in = { sw - 1, sh - 1 }, out = { sw, 0 };
    check(MonitorFromPoint(in, MONITOR_DEFAULTTONULL) != nullptr && MonitorFromPoint(out, MONITOR_DEFAULTTONULL) == nullptr, "Windows 95: a point is on the screen or beside it");
    HWND away = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "STATIC", "", WS_POPUP, sw + 5, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
    check(MonitorFromWindow(away, MONITOR_DEFAULTTONULL) == nullptr && MonitorFromWindow(away, MONITOR_DEFAULTTONEAREST) != nullptr, "Windows 95: the same asked with the window itself");
    DestroyWindow(away);
    check(!in_menu(g_main), "no menu open: the page takes its keys");
    check(g_noted == 1, "the missing function is noted once in midibn9x-missing.txt");
    HWND plain = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "STATIC", "", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(plain, SW_SHOWNOACTIVATE);
    check(!in_menu(g_main), "a window of another kind is not a menu");
    HWND menu = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "#32768", "", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
    if (!menu) { std::printf("ERROR: no menu window (Windows error %lu)\n", GetLastError()); return 2; }
    check(!in_menu(g_main), "a menu window that is not shown is not an open menu");
    ShowWindow(menu, SW_SHOWNOACTIVATE);
    if (!IsWindowVisible(menu)) { std::puts("ERROR: the menu window cannot be shown"); return 2; }
    check(in_menu(g_main), "an open menu is seen: it keeps its own keys");
    DWORD r = 9; HANDLE t = CreateThread(nullptr, 0, other, nullptr, 0, nullptr);
    if (WaitForSingleObject(t, 10000) != WAIT_OBJECT_0) { std::puts("ERROR: the second thread did not end"); return 2; }
    GetExitCodeThread(t, &r);
    check(r == 2, "asked about by thread: only the menu's own thread is in a menu");
    DestroyWindow(menu);
    check(!in_menu(g_main), "after the menu closes the page takes its keys again");
    GUITHREADINFO bad = {}; check(!GetGUIThreadInfo(g_main, &bad), "a record without its size is refused");
    check(g_noted == 1, "still noted only once");
    std::printf("%s (%d failed)\n", g_failed ? "FAIL" : "PASS", g_failed);
    return g_failed ? 1 : 0;
}
