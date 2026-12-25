// the number box, the "Rate model" list and the short tips of the Player's windows: input_controls_test (no arguments).
// Exit 0 = pass, 1 = fail, 2 = could not run. A menu is opened and cancelled, nothing in it is chosen.
#include "controls.h"
#include <commctrl.h>
#include <oleacc.h>
#include <cstdio>
#include <cstdlib>
using namespace midibn;
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")   // (as the player: tips need it)

static int g_checks = 0, g_failed = 0, g_measured = 0, g_spoken = 0, g_asked = 0;
static bool g_list_empty = false;
static ui::UiContext* g_ctx;
static void check(bool ok, const char* what)
{
    ++g_checks;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    if (m == WM_MEASUREITEM) {
        MEASUREITEMSTRUCT* item = reinterpret_cast<MEASUREITEMSTRUCT*>(b);
        const MSAAMENUINFO* spoken = reinterpret_cast<const MSAAMENUINFO*>(item->itemData);
        ++g_measured;
        if (spoken->dwMSAASignature == static_cast<DWORD>(MSAA_MENU_SIG) && spoken->cchWText > 0 && wcslen(spoken->pszWText) == spoken->cchWText) ++g_spoken;
        PostMessageW(w, WM_CANCELMODE, 0, 0);
        return ui::rate_popup_measure(item, g_ctx) ? TRUE : FALSE;
    }
    if (m == WM_DRAWITEM) return ui::rate_popup_draw(reinterpret_cast<DRAWITEMSTRUCT*>(b), g_ctx) ? TRUE : FALSE;
    if (m == WM_TIMER) { EndMenu(); return 0; }   // (should the menu stay open)
    return DefWindowProcW(w, m, a, b);
}
static void run(DWORD ms)
{
    const DWORD start = GetTickCount();
    do {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(5);
    } while (GetTickCount() - start < ms);
}
static HWND shown_tip()
{
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, TOOLTIPS_CLASSW, nullptr)) != nullptr;) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId() && IsWindowVisible(h)) return h;
    }
    return nullptr;
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    INITCOMMONCONTROLSEX cc = { sizeof(cc), ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&cc);
    ui::UiContext ctx;
    g_ctx = &ctx;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"InputControlsTest";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 500, 300, nullptr, nullptr, wc.hInstance, nullptr);
    format::NumberCulture culture;
    HWND first = ui::create_scrub_field(w, 11, &ctx, &culture, nullptr), second = ui::create_scrub_field(w, 12, &ctx, &culture, nullptr);
    HWND rate = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 10, 100, 200, 200, w, reinterpret_cast<HMENU>(13), wc.hInstance, nullptr);
    if (!w || !first || !second || !rate) { std::puts("ERROR: no window"); return 2; }
    SetWindowPos(first, nullptr, 10, 10, 100, 24, SWP_NOZORDER);
    SetWindowPos(second, nullptr, 160, 10, 100, 24, SWP_NOZORDER);
    for (int i = 0; i < 8; ++i) SendMessageW(rate, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"line"));
    SendMessageW(rate, CB_SETCURSEL, 0, 0);
    ui::install_rate_popup(rate, &ctx);
    ui::scrub_field_set_range(first, 0, 1000);
    ui::scrub_field_set_common(first, [] {
        ++g_asked;
        ui::CommonList list;
        if (g_list_empty) return list;
        app::CommonEntry e;
        e.label = "100";
        e.value = 100;
        list.entries.push_back(e);
        return list;
    });
    SetFocus(first);
    if (GetFocus() != first) { std::puts("ERROR: no keyboard focus"); return 2; }

    // Tab while a number is typed
    SendMessageW(first, WM_KEYDOWN, VK_RETURN, 0x001C0001);
    if (!ui::scrub_field_active(first)) { std::puts("ERROR: typing did not start"); return 2; }
    SetWindowTextW(first, L"55");
    SendMessageW(first, WM_KEYDOWN, VK_TAB, 0x000F0001);
    run(30);
    check(ui::scrub_field_value(first) == 55, "Tab takes the typed number");
    check(GetFocus() == second, "Tab goes on to the next box");

    // a value set by the program ends the typing, with its arrow
    SetFocus(first);
    SendMessageW(first, WM_KEYDOWN, VK_RETURN, 0x001C0001);
    HWND arrow = ui::scrub_field_arrow(first);
    if (!arrow) { std::puts("ERROR: no arrow beside the box"); return 2; }
    SendMessageW(arrow, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(3, 3));
    ReleaseCapture();   // the press is taken away
    g_list_empty = true;
    g_asked = 0;
    SendMessageW(arrow, WM_LBUTTONUP, 0, MAKELPARAM(3, 3));
    check(g_asked == 0, "an interrupted press on the arrow opens nothing later");
    g_list_empty = false;
    ui::scrub_field_set_value(first, 7);
    check(ui::scrub_field_arrow(first) == nullptr, "the arrow goes when the program sets the number");

    // the Rate model list from the keyboard
    SetTimer(w, 1, 3000, nullptr);
    SetFocus(rate);
    SendMessageW(rate, WM_SYSKEYDOWN, VK_DOWN, 0x21500001);
    check(g_measured > 0 && !SendMessageW(rate, CB_GETDROPPEDSTATE, 0, 0), "Alt+Down opens the Rate model list with its headings");
    SendMessageW(rate, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
    g_measured = g_spoken = 0;
    SendMessageW(rate, WM_KEYDOWN, VK_F4, 0x003E0001);
    if (g_measured == 0) { std::puts("ERROR: the Rate model list did not open"); return 2; }
    check(g_spoken == g_measured, "every line of the Rate model list has its text for a screen reader");
    KillTimer(w, 1);

    // two short tips after another
    ui::show_transient_tip(first, L"one", 300);
    run(100);
    ui::show_transient_tip(first, L"two", 1500);
    if (!shown_tip()) { std::puts("ERROR: no tip shown"); return 2; }
    run(600);
    check(shown_tip() != nullptr, "the second tip stays its own time");
    run(1500);
    check(shown_tip() == nullptr, "the second tip goes at its time");
    DestroyWindow(w);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
