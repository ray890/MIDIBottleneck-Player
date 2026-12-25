// the Analysis window's keyboard focus, "Playback statistics" by keyboard and the colours of a high-contrast theme:
// analysis_window_focus_test <a MIDI file>. Output None, no device asked for. Windows' own settings are not touched: high contrast
// and its colours are pretended, for the Analysis window's source only.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <richedit.h>
#include <windowsx.h>
static bool g_contrast = false;
static const COLORREF kPretendBack = RGB(1, 2, 3), kPretendText = RGB(250, 251, 252);
static BOOL pretend_parameters(UINT action, UINT size, PVOID value, UINT flags)
{
    const BOOL ok = SystemParametersInfoW(action, size, value, flags);
    if (action != SPI_GETHIGHCONTRAST || !ok) return ok;
    HIGHCONTRASTW* c = static_cast<HIGHCONTRASTW*>(value);
    c->dwFlags = g_contrast ? c->dwFlags | HCF_HIGHCONTRASTON : c->dwFlags & ~static_cast<DWORD>(HCF_HIGHCONTRASTON);
    return ok;
}
static DWORD pretend_color(int index)
{
    if (!g_contrast) return GetSysColor(index);
    return index == COLOR_WINDOW || index == COLOR_BTNFACE ? kPretendBack : kPretendText;
}
#define SystemParametersInfoW pretend_parameters
#define GetSysColor pretend_color
#include REVIEW_ANALYSIS
#undef SystemParametersInfoW
#undef GetSysColor
#include "midibn/app/player_controller.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include <cstdio>
using namespace midibn;

static int g_checks = 0, g_failed = 0, g_toggles = 0;
static void check(bool ok, const char* what, long long got, long long wanted)
{
    ++g_checks;
    std::printf("%s %s (%lld, wanted %lld)\n", ok ? "ok  " : "FAIL", what, got, wanted);
    if (!ok) ++g_failed;
}
static app::PlayerController* g_controller;
static ui::CompanionWindow* g_window;
static void run(int ms)
{
    const DWORD start = GetTickCount();
    do {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        g_controller->pump();
        if (g_window) g_window->on_refresh();
        Sleep(10);
    } while (GetTickCount() - start < static_cast<DWORD>(ms));
}
static HWND part(int id) { return GetDlgItem(g_window->hwnd(), id); }
static int focus_id() { HWND f = GetFocus(); return f == g_window->hwnd() ? -1 : f ? GetDlgCtrlID(f) : 0; }   // -1 the window itself, 0 nothing
static void key(WPARAM vk, LPARAM scan)   // a press as a real one arrives, to what has the focus
{
    HWND to = GetFocus() ? GetFocus() : g_window->hwnd();
    PostMessageW(to, WM_KEYDOWN, vk, scan << 16 | 1);
    PostMessageW(to, WM_KEYUP, vk, static_cast<LPARAM>(static_cast<int>(0xC0000001u | static_cast<unsigned>(scan) << 16)));
    run(100);
}
static bool heading(CHARFORMAT2W& f)   // the first heading of the report
{
    ui::AnalysisCompanion& a = static_cast<ui::AnalysisCompanion&>(*g_window);
    const std::vector<app::SummaryHeadingSpan> spans = app::find_summary_headings(a.model().summary_text());
    if (spans.empty()) return false;
    CHARRANGE r = { static_cast<LONG>(spans[0].start), static_cast<LONG>(spans[0].start + spans[0].length) };
    SendMessageW(a.summary_window(), EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&r));
    f = CHARFORMAT2W();
    f.cbSize = sizeof f;
    SendMessageW(a.summary_window(), EM_GETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&f));
    return true;
}
static COLORREF status_color()
{
    HDC dc = GetDC(nullptr);
    SendMessageW(g_window->hwnd(), WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(part(ui::IdStatus)));
    const COLORREF c = GetTextColor(dc);
    ReleaseDC(nullptr, dc);
    return c;
}
static bool open(const char* file)
{
    g_controller->open_file(file);
    for (int i = 0; i < 1000 && (!g_controller->has_song() || g_controller->loading()); ++i) run(10);
    return g_controller->has_song();
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesA(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::puts("ERROR: give a MIDI file"); return 2; }
    win32::Win32FileSystem files;
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
    env.wake_ui = [] {};
    app::PlayerController controller(env);
    g_controller = &controller;
    controller.select_output(0);   // None
    if (!open(argv[1])) { std::puts("ERROR: the song did not load"); return 2; }
    ui::UiContext ctx;
    ctx.set_scale(100);
    ui::CompanionHost host;
    host.controller = &controller;
    host.ctx = &ctx;
    host.toggle_transport = [] { ++g_toggles; };
    std::unique_ptr<ui::CompanionWindow> w = ui::create_analysis_window(host);
    if (!w) { std::puts("ERROR: no window"); return 2; }
    g_window = w.get();
    run(700);
    HWND other = CreateWindowExW(0, L"STATIC", L"another window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr);
    SetActiveWindow(w->hwnd());
    SetFocus(part(ui::IdFollow));
    if (!other || GetActiveWindow() != w->hwnd() || focus_id() != ui::IdFollow) { std::puts("ERROR: the window did not become active"); return 2; }

    SetActiveWindow(other);
    run(50);
    SetActiveWindow(w->hwnd());
    run(50);
    check(focus_id() == ui::IdFollow, "another window in front, then back: the control with the focus", focus_id(), ui::IdFollow);

    SetFocus(part(ui::IdResolution));
    SendMessageW(w->hwnd(), WM_SYSCOMMAND, SC_MINIMIZE, 0);
    SetActiveWindow(other);
    run(50);
    SendMessageW(w->hwnd(), WM_SYSCOMMAND, SC_RESTORE, 0);
    SetActiveWindow(w->hwnd());
    run(50);
    check(focus_id() == ui::IdResolution, "minimized and restored: the control with the focus", focus_id(), ui::IdResolution);

    SetActiveWindow(w->hwnd());
    SetFocus(part(ui::IdZoomIn));
    EnableWindow(part(ui::IdZoomIn), TRUE);
    controller.open_file(argv[1]);   // (the present song goes at once)
    w->on_refresh();
    if (IsWindowEnabled(part(ui::IdZoomIn))) { std::puts("ERROR: opening a song did not turn the controls off"); return 2; }
    check(focus_id() == -1, "a song being opened: the focus is on the window (0 = nowhere, keys are lost)", focus_id(), -1);
    for (int i = 0; i < 1000 && (!controller.has_song() || controller.loading()); ++i) run(10);
    if (!controller.has_song()) { std::puts("ERROR: the song did not load again"); return 2; }
    run(700);
    check(focus_id() == ui::IdZoomIn, "a song opened again: the control with the focus", focus_id(), ui::IdZoomIn);

    SetFocus(part(ui::IdPlaybackStats));
    HWND stats = part(ui::IdPlaybackStats);
    SendMessageW(stats, BM_SETCHECK, BST_UNCHECKED, 0);
    key(VK_ADD, 0x4E);
    check(SendMessageW(stats, BM_GETCHECK, 0, 0) == BST_CHECKED, "Playback statistics after the plus key", static_cast<long long>(SendMessageW(stats, BM_GETCHECK, 0, 0)), 1);
    key(VK_SUBTRACT, 0x4A);
    check(SendMessageW(stats, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "Playback statistics after the minus key", static_cast<long long>(SendMessageW(stats, BM_GETCHECK, 0, 0)), 0);
    g_toggles = 0;
    key(VK_SPACE, 0x39);
    check(g_toggles == 1 && SendMessageW(stats, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "Space there still plays or pauses", g_toggles, 1);

    CHARFORMAT2W f;
    if (!static_cast<ui::AnalysisCompanion&>(*w).using_rich_edit() || !heading(f)) { std::puts("ERROR: no report with headings"); return 2; }
    check(f.crTextColor == RGB(42, 92, 150) && status_color() == RGB(105, 105, 105), "usual theme: the headings' blue", f.crTextColor, RGB(42, 92, 150));
    g_contrast = true;
    SendMessageW(w->hwnd(), WM_SYSCOLORCHANGE, 0, 0);
    run(50);
    heading(f);
    check((f.dwEffects & CFE_AUTOCOLOR) != 0 && (f.dwEffects & CFE_BOLD) != 0, "high contrast: the headings are bold in the system's colour (1 = yes)", (f.dwEffects & CFE_AUTOCOLOR) != 0, 1);
    check(status_color() == kPretendText, "high contrast: the \"Recalculating\" text", status_color(), kPretendText);
    HWND summary = static_cast<ui::AnalysisCompanion&>(*w).summary_window();
    COLORREF back = static_cast<COLORREF>(SendMessageW(summary, EM_SETBKGNDCOLOR, 0, 0));
    SendMessageW(summary, EM_SETBKGNDCOLOR, 0, back);
    check(back == kPretendBack, "high contrast: the report's background follows the theme", back, kPretendBack);
    g_contrast = false;
    SendMessageW(w->hwnd(), WM_SYSCOLORCHANGE, 0, 0);
    run(50);
    heading(f);
    check(f.crTextColor == RGB(42, 92, 150) && (f.dwEffects & CFE_AUTOCOLOR) == 0, "the usual theme again: the headings' blue", f.crTextColor, RGB(42, 92, 150));
    DestroyWindow(other);
    w->close();
    std::printf("%d of %d failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}
