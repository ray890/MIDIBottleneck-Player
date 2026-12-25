// Test of the Player's small windows: names for screen readers, the speed window's decimal sign, and a window that Windows
// cannot create.      exit 0 = pass, 1 = fail, 2 = could not run.      Opens windows: run it on the hidden desktop (run-hidden.ps1).
#include "dialogs.h"
#include "screen_reader_names.h"
#include <atomic>
#include <cstdio>
#include <functional>
#include <thread>

using namespace midibn::ui;
namespace {
int g_failures = 0, g_checks = 0;
void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL: %s\n", what); } }

void named(HWND w, const wchar_t* want, const char* what)
{
    const std::wstring m = msaa_name(w), u = uia_name(w);
    std::printf("%s: \"%ls\" and \"%ls\"\n", what, m.c_str(), u.c_str());
    check(w != nullptr && m == want, what);
    check(u == want, what);
}
HWND wait_for(const wchar_t* title)
{
    for (int i = 0; i < 200; ++i) { HWND w = FindWindowW(L"MidiBnDialog", title); if (w && IsWindowVisible(w)) return w; Sleep(25); }
    return nullptr;
}
// Runs a modal window on this thread while `during` looks at it from another; a failure when it has not ended after 5 s more.
void modal(const std::function<void()>& open, const std::function<void()>& during)
{
    std::atomic<bool> ended(false), looked(false);
    const DWORD me = GetCurrentThreadId();
    std::thread look([&] {
        CoInitialize(nullptr);
        during();
        CoUninitialize();
        looked = true;
        for (int i = 0; i < 200 && !ended; ++i) Sleep(25);
        if (!ended) { check(false, "the window's loop ended"); PostThreadMessageW(me, WM_QUIT, 0, 0); }
    });
    open();
    // Screen-reader calls from the other thread are answered by this one, so it goes on handling messages until that thread is done.
    const auto handle = [] { MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m); };
    while (!looked) { handle(); Sleep(5); }
    ended = true;
    look.join();
    handle();
}
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitialize(nullptr);
    HWND owner = CreateWindowExW(0, L"STATIC", L"review owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 700, 500, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!owner) { std::printf("ERROR: no window can be made here\n"); return 2; }
    UiContext ctx;
    int64_t us = 0;

    // The windows' class is not registered yet, so Windows cannot create them.
    bool disabled = false;
    modal([&] { check(!show_speed_window_dialog(owner, ctx, 250000, us), "no speed window: as cancelled"); },
        [&] { Sleep(300); disabled = IsWindowEnabled(owner) == FALSE; });
    check(!disabled, "no speed window: the owner can be used");
    modal([&] { check(!show_large_file_dialog(owner, ctx, "t", "h", "x"), "no large-file window: as cancelled"); },
        [&] { Sleep(300); disabled = IsWindowEnabled(owner) == FALSE; });
    check(!disabled, "no large-file window: the owner can be used");
    EnableWindow(owner, TRUE);

    register_dialog_classes(GetModuleHandleW(nullptr));
    HWND help = show_help_window(owner, ctx, nullptr, 0);
    modal([] {}, [&] {
        named(GetDlgItem(help, 20), L"Help topics", "Help: topic list");
        named(GetDlgItem(help, 21), L"Help text", "Help: text");
    });
    if (help) DestroyWindow(help);

    modal([&] { show_about_dialog(owner, ctx); }, [&] {
        HWND about = wait_for(nullptr);
        PostMessageW(about, WM_COMMAND, MAKEWPARAM(30, BN_CLICKED), 0);
        HWND licences = wait_for(L"Licences");
        named(GetDlgItem(licences, 21), L"Licence text", "Licences: text");
        PostMessageW(licences, WM_CLOSE, 0, 0);
        Sleep(200);
        PostMessageW(about, WM_CLOSE, 0, 0);
    });

    // This process only: a comma as Windows' decimal sign cannot be set without changing the user's setting, so the sign in use is taken.
    wchar_t sign[8] = L".";
    GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, sign, 8);
    modal([&] { check(show_speed_window_dialog(owner, ctx, 300500, us) && us == 300500, "the speed window's own number is taken"); }, [&] {
        HWND d = wait_for(nullptr);
        wchar_t t[64] = {};
        GetWindowTextW(GetDlgItem(d, 10), t, 64);
        std::printf("speed window shows \"%ls\"\n", t);
        check(std::wstring(t) == std::wstring(L"300") + sign[0] + L"500", "the speed window shows Windows' decimal sign");
        PostMessageW(d, WM_COMMAND, MAKEWPARAM(1, BN_CLICKED), 0);
    });
    check(IsWindowEnabled(owner) != FALSE, "the owner can be used at the end");
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
