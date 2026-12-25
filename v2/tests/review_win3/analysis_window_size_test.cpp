// the Analysis window's size, split and Space key: analysis_window_size_test <a MIDI file>. Output None, no device asked for.
#include REVIEW_ANALYSIS
#include "midibn/app/player_controller.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include <cstdio>
using namespace midibn;

static int g_checks = 0, g_failed = 0;
static void check(bool ok, const char* what, int got, int wanted)
{
    ++g_checks;
    std::printf("%s %s (%d, wanted %d)\n", ok ? "ok  " : "FAIL", what, got, wanted);
    if (!ok) ++g_failed;
}
static app::PlayerController* g_controller;
static ui::UiContext g_ctx;
static int g_toggles = 0;

static void run(ui::CompanionWindow* w, int ms)
{
    const DWORD start = GetTickCount();
    do {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        g_controller->pump();
        if (w) w->on_refresh();
        Sleep(10);
    } while (GetTickCount() - start < static_cast<DWORD>(ms));
}
static std::unique_ptr<ui::CompanionWindow> open_at(int percent)
{
    g_ctx.set_scale(percent);
    ui::CompanionHost host;
    host.controller = g_controller;
    host.ctx = &g_ctx;
    host.toggle_transport = [] { ++g_toggles; };
    std::unique_ptr<ui::CompanionWindow> w = ui::create_analysis_window(host);
    if (!w) { std::puts("ERROR: no window"); std::exit(2); }
    run(w.get(), 700);
    return w;
}
static ui::AnalysisCompanion& window_of(ui::CompanionWindow& w) { return static_cast<ui::AnalysisCompanion&>(w); }
static int split(ui::CompanionWindow& w)
{
    RECT r;
    GetWindowRect(window_of(w).summary_window(), &r);
    return r.right - r.left;
}
static int client_width(ui::CompanionWindow& w) { RECT r; GetClientRect(w.hwnd(), &r); return r.right; }
static void scale(ui::CompanionWindow& w, int percent) { g_ctx.set_scale(percent); w.on_scale_changed(); run(&w, 100); }
static void drag_split(ui::CompanionWindow& w, int to)
{
    RECT r;
    GetWindowRect(window_of(w).summary_window(), &r);
    MapWindowPoints(nullptr, w.hwnd(), reinterpret_cast<POINT*>(&r), 2);
    const int y = (r.top + r.bottom) / 2;
    SendMessageW(w.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(r.right + 1, y));
    SendMessageW(w.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(r.left + to + 1, y));
    SendMessageW(w.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(r.left + to + 1, y));
}
static bool same(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }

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
    controller.open_file(argv[1]);
    for (int i = 0; i < 1000 && !controller.has_song(); ++i) { controller.pump(); Sleep(10); }
    if (!controller.has_song()) { std::puts("ERROR: the song did not load"); return 2; }
    RECT a, b;
    {   // minimized while the analysis is made again
        auto w = open_at(100);
        drag_split(*w, 500);
        check(split(*w) == 500, "the split where it was dragged", split(*w), 500);
        ShowWindow(w->hwnd(), SW_SHOWMINNOACTIVE);
        window_of(*w).model().select_resolution(1);
        run(w.get(), 700);
        ShowWindow(w->hwnd(), SW_SHOWNOACTIVATE);
        run(w.get(), 100);
        check(split(*w) == 500, "the split after minimizing, a new analysis and restoring", split(*w), 500);
        w->close();
    }
    {   // the Application scale while maximized
        auto w = open_at(100);
        const int normal = client_width(*w);
        ShowWindow(w->hwnd(), SW_SHOWMAXIMIZED);
        run(w.get(), 100);
        GetWindowRect(w->hwnd(), &a);
        scale(*w, 75);
        GetWindowRect(w->hwnd(), &b);
        check(IsZoomed(w->hwnd()) && same(a, b), "maximized: the width after a change of the Application scale", b.right - b.left, a.right - a.left);
        scale(*w, 50);
        GetWindowRect(w->hwnd(), &b);
        check(IsZoomed(w->hwnd()) && same(a, b), "maximized: the width at the 50 % scale", b.right - b.left, a.right - a.left);
        scale(*w, 75);
        ShowWindow(w->hwnd(), SW_SHOWNOACTIVATE);
        run(w.get(), 100);
        check(!IsZoomed(w->hwnd()) && std::abs(client_width(*w) - normal * 3 / 4) <= 1, "restored: the width belongs to the new scale", client_width(*w), normal * 3 / 4);
        w->close();
    }
    {   // the Application scale while minimized
        auto w = open_at(100);
        const int normal = client_width(*w);
        ShowWindow(w->hwnd(), SW_SHOWMINNOACTIVE);
        GetWindowRect(w->hwnd(), &a);
        scale(*w, 75);
        GetWindowRect(w->hwnd(), &b);
        check(IsIconic(w->hwnd()) && same(a, b), "minimized: the place after a change of the Application scale (its height)", b.bottom - b.top, a.bottom - a.top);
        ShowWindow(w->hwnd(), SW_SHOWNOACTIVATE);
        run(w.get(), 100);
        check(!IsIconic(w->hwnd()) && std::abs(client_width(*w) - normal * 3 / 4) <= 1, "restored: the width belongs to the new scale", client_width(*w), normal * 3 / 4);
        check(split(*w) == 293, "restored: the report's panel belongs to the new scale", split(*w), 293);
        w->close();
    }
    {   // the 50 % scale widens the report's panel to its lines, however the scale was reached
        int fitted, fitted_width;
        {
            auto w = open_at(50);
            if (!ui::pixel_font_on(50)) { std::puts("ERROR: the pixel font is not there"); return 2; }
            fitted = split(*w);
            fitted_width = client_width(*w);
            SendMessageW(w->hwnd(), WM_ENTERSIZEMOVE, 0, 0);   // the user moves the window, its size stays
            SendMessageW(w->hwnd(), WM_EXITSIZEMOVE, 0, 0);
            scale(*w, 100);
            check(split(*w) == 390, "opened at 50 %, then 100 %: the report's panel", split(*w), 390);
            check(client_width(*w) == 1080, "opened at 50 %, moved, then 100 %: the window", client_width(*w), 1080);
            w->close();
        }
        auto w = open_at(100);
        scale(*w, 50);
        check(split(*w) == fitted, "opened at 100 %, then 50 %: the report's panel as when opened at 50 %", split(*w), fitted);
        check(client_width(*w) == fitted_width, "opened at 100 %, then 50 %: the window as when opened at 50 %", client_width(*w), fitted_width);
        w->close();
    }
    {   // dragged to the top edge of the screen (Windows maximizes it), restored, then another scale
        auto w = open_at(100);
        const int normal = client_width(*w);
        SendMessageW(w->hwnd(), WM_ENTERSIZEMOVE, 0, 0);
        ShowWindow(w->hwnd(), SW_SHOWMAXIMIZED);
        SendMessageW(w->hwnd(), WM_EXITSIZEMOVE, 0, 0);
        ShowWindow(w->hwnd(), SW_SHOWNOACTIVATE);
        run(w.get(), 100);
        scale(*w, 75);
        check(std::abs(client_width(*w) - normal * 3 / 4) <= 1, "maximized by dragging, restored, then 75 %: the width", client_width(*w), normal * 3 / 4);
        scale(*w, 200);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(w->hwnd(), MONITOR_DEFAULTTONEAREST), &mi);
        MINMAXINFO mm = {};
        SendMessageW(w->hwnd(), WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mm));
        std::printf("     (screen %ld x %ld)\n", mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top);
        check(mm.ptMinTrackSize.y <= mi.rcWork.bottom - mi.rcWork.top, "200 %: the smallest height fits the screen", mm.ptMinTrackSize.y, mi.rcWork.bottom - mi.rcWork.top);
        w->close();
    }
    {   // Space held down
        auto w = open_at(100);
        SetActiveWindow(w->hwnd());
        SetFocus(w->hwnd());
        if (GetActiveWindow() != w->hwnd()) { std::puts("ERROR: the window did not become active"); return 2; }
        g_toggles = 0;
        for (int i = 0; i < 10; ++i) PostMessageW(w->hwnd(), WM_KEYDOWN, VK_SPACE, i ? 0x40390001 : 0x00390001);
        PostMessageW(w->hwnd(), WM_KEYUP, VK_SPACE, static_cast<LPARAM>(static_cast<int>(0xC0390001)));
        run(w.get(), 100);
        check(g_toggles == 1, "Space held down for ten repeats: Play/Pause", g_toggles, 1);
        w->close();
    }
    std::printf("%d of %d failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}
