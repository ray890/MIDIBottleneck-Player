// a test tool's start ("--stay-in-back") on a hidden desktop leaves the keyboard alone there, also when Windows does not say which
// desktop has the input (a lock screen or an administrator prompt is up): routing_keys_test once found no control with the keyboard.
// The program makes a hidden desktop of its own; nothing is shown.   exit 0 = pass, 1 = fail, 2 = could not run
#include <windows.h>
#include <cstdio>
static HDESK no_input_desktop(DWORD, BOOL, ACCESS_MASK) { SetLastError(ERROR_ACCESS_DENIED); return nullptr; }
#define OpenInputDesktop no_input_desktop
#ifndef REVIEW_BACK
#define REVIEW_BACK "stay_in_back.h"
#endif
#include REVIEW_BACK
static int g_failed = 0;
static void check(bool ok, const char* what) { if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); }
static DWORD WINAPI on_hidden(LPVOID desktop)
{
    if (!SetThreadDesktop(static_cast<HDESK>(desktop))) return 2;
    midibn::back::set_stay_in_back(true);
    HWND top = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 200, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 20, top, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!top || !edit) return 2;
    midibn::back::show(top, SW_SHOW);
    SetFocus(edit);
    check(!midibn::back::stay_in_back(), "on a hidden desktop nothing is refused");
    check(GetFocus() == edit, "a control there gets the keyboard");
    DestroyWindow(top);
    midibn::back::set_stay_in_back(false);
    return 0;
}
int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    HDESK desktop = CreateDesktopW(L"mb-stay-in-back-test", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) { std::printf("ERROR: no desktop\n"); return 2; }
    HANDLE t = CreateThread(nullptr, 0, on_hidden, desktop, 0, nullptr);
    DWORD code = 2;
    if (t) { if (WaitForSingleObject(t, 20000) == WAIT_OBJECT_0) GetExitCodeThread(t, &code); CloseHandle(t); }
    CloseDesktop(desktop);
    if (code != 0) { std::printf("ERROR: the part on the hidden desktop did not run\n"); return 2; }
    std::printf("%d failed\n", g_failed);
    return g_failed ? 1 : 0;
}
