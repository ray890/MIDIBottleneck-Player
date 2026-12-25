// Smoke test of the Win32 Analysis window: a PlayerController on a recording output loads a committed
// fixture, an Analysis window opens on it, the test pumps messages until the calculation finishes, clicks
// and double-clicks the graph (the double-click seeks the player), presses Space, checks the system-menu
// commands, and closes the window. Screenshots are rendered with WM_PRINT (never from the screen) into the
// output directory.
//
// Usage: midibn-analysis-window-smoke [fixture-directory] [output-directory]
// (defaults v2\harness\fixtures and v2\out\analysis-smoke). Exit code 0 when every check passes.
// The window is shown on screen: run it on a hidden desktop, or set MIDIBN_SMOKE_HOST_AT=X,Y to a point on the
// monitor it may use (the window opens beside that point's monitor's stand-in main window, DD-098).
#include "analysis_window.h"
#include "touch_input.h"
#include "ui_common.h"
#include "workload_graph.h"

#include "midibn/app/analysis_cache.h"
#include "midibn/app/player_controller.h"
#include "midibn/midi_output.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <commctrl.h>
#include <windowsx.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s\n", what.c_str());
    }
}

std::string g_fixtures = "v2\\harness\\fixtures";
std::string g_out = "v2\\out\\analysis-smoke";

LRESULT CALLBACK host_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(window, message, wParam, lParam);
}

struct World {
    win32::Win32FileSystem files;
    std::shared_ptr<platform::RecordingMidiOutput> winmm = std::make_shared<platform::RecordingMidiOutput>();
    std::shared_ptr<platform::RecordingMidiOutput> kdmapi = std::make_shared<platform::RecordingMidiOutput>();
    std::unique_ptr<app::PlayerController> controller;
    ui::UiContext ctx;
    HWND main_window = nullptr;
    ui::CompanionHost host;
    std::vector<int64_t> seeks;
    int channel_requests = 0;
    int transport_toggles = 0;

    World()
    {
        app::PlayerEnvironment env;
        env.services = std::make_shared<win32::Win32EngineServices>();
        env.files = &files;
        env.list_devices = [] {
            std::vector<platform::OutputDeviceInfo> devices(1);
            devices[0].device_id = 0;
            devices[0].name = "Recording device";
            return devices;
        };
        env.create_winmm = [this] { return std::shared_ptr<platform::MidiOutput>(winmm); };
        env.create_kdmapi = [this] { return std::shared_ptr<platform::MidiOutput>(kdmapi); };
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.wake_ui = [] {};
        controller.reset(new app::PlayerController(env));
        controller->select_output(1);   // the recording device: no real device is opened
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = host_proc;
        wc.lpszClassName = L"AnalysisSmokeHost";
        RegisterClassExW(&wc);
        // The (invisible) stand-in main window sits at 3900,1150 (Internal Display), or at the point in MIDIBN_SMOKE_HOST_AT ("X,Y"): the
        // Analysis window opens beside it on its monitor (DD-098), so this chooses the monitor the window shows on.
        int hostX = 3900, hostY = 1150;   // inside Internal Display, never the primary 4K monitor
        char at[64] = {};
        if (GetEnvironmentVariableA("MIDIBN_SMOKE_HOST_AT", at, sizeof at) > 0) {
            char* rest = nullptr;
            hostX = static_cast<int>(std::strtol(at, &rest, 10));
            if (rest && *rest == ',') hostY = static_cast<int>(std::strtol(rest + 1, nullptr, 10));
        }
        main_window = CreateWindowExW(0, wc.lpszClassName, L"host", WS_OVERLAPPEDWINDOW, hostX, hostY, 700, 500, nullptr, nullptr, wc.hInstance,
            nullptr);
        host.controller = controller.get();
        host.ctx = &ctx;
        host.main_window = main_window;
        host.analysis_seek = [this](int64_t t) {
            seeks.push_back(t);
            controller->analysis_seek(t);
        };
        host.toggle_transport = [this] {
            ++transport_toggles;
            controller->play_clicked();
        };
        host.open_channels = [this] { ++channel_requests; };
        host.request_refresh = [] {};
    }
    ~World()
    {
        controller->shutdown();
        if (main_window) DestroyWindow(main_window);
    }
};

void pump(World& w, ui::CompanionWindow* window, int milliseconds, bool refresh = true)
{
    int64_t start = win32::performance_counter();
    do {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        w.controller->pump();
        if (refresh) {
            w.controller->refresh();
            if (window && IsWindow(window->hwnd())) window->on_refresh();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    } while (win32::milliseconds_since(start) < milliseconds);
}

bool pump_until(World& w, ui::AnalysisCompanion* window, int timeoutMs, bool (*done)(ui::AnalysisCompanion*))
{
    int64_t start = win32::performance_counter();
    while (win32::milliseconds_since(start) < timeoutMs) {
        pump(w, window, 20);
        if (done(window)) return true;
    }
    return false;
}

bool completed(ui::AnalysisCompanion* window) { return window->model().has_completed_analysis() && !window->model().calculation_pending(); }

std::wstring out_path(const std::string& name) { return ui::W(g_out + "\\" + name); }

void shot(ui::AnalysisCompanion* window, const std::string& name)
{
    check(ui::save_window_bitmap(window->hwnd(), out_path(name)), "screenshot " + name);
}

void click(HWND graph, int x, int y, bool doubleClick = false)
{
    LPARAM position = MAKELPARAM(x, y);
    SendMessageW(graph, WM_MOUSEMOVE, 0, position);
    SendMessageW(graph, WM_LBUTTONDOWN, MK_LBUTTON, position);
    SendMessageW(graph, WM_LBUTTONUP, 0, position);
    if (doubleClick) {
        SendMessageW(graph, WM_LBUTTONDBLCLK, MK_LBUTTON, position);
        SendMessageW(graph, WM_LBUTTONUP, 0, position);
    }
}

// DD-645: the Custom... prompt while it is open (it runs its own message loop): its label, and every text whole at this scale.
int g_prompts = 0;
std::string g_prompt_name;

void CALLBACK look_at_prompt(HWND, UINT, UINT_PTR timer, DWORD)
{
    HWND prompt = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM out) -> BOOL {
        wchar_t cls[64] = {};
        GetClassNameW(h, cls, 64);
        if (std::wstring(cls) != L"MidiBnAnalysisPrompt" || !IsWindowVisible(h)) return TRUE;
        *reinterpret_cast<HWND*>(out) = h;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&prompt));
    if (!prompt) return;
    KillTimer(nullptr, timer);
    ++g_prompts;
    RECT client = {};
    GetClientRect(prompt, &client);
    bool label = false;
    std::vector<RECT> places;
    for (HWND c = GetWindow(prompt, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        wchar_t cls[32] = {}, text[128] = {};
        GetClassNameW(c, cls, 32);
        GetWindowTextW(c, text, 128);
        RECT place = {};
        GetWindowRect(c, &place);
        MapWindowPoints(nullptr, prompt, reinterpret_cast<POINT*>(&place), 2);
        check(place.left >= 0 && place.top >= 0 && place.right <= client.right && place.bottom <= client.bottom, g_prompt_name + ": \"" + ui::U(text) + "\" lies inside the prompt");
        if (_wcsicmp(cls, UPDOWN_CLASSW) == 0) continue;   // it sits in the number's box
        for (const RECT& other : places) {
            RECT both;
            check(!IntersectRect(&both, &place, &other), g_prompt_name + ": \"" + ui::U(text) + "\" covers nothing");
        }
        places.push_back(place);
        if (_wcsicmp(cls, L"Static") != 0) continue;
        HDC dc = GetDC(c);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(c, WM_GETFONT, 0, 0)));
        SIZE size = {};
        GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
        SelectObject(dc, old);
        ReleaseDC(c, dc);
        check(size.cx <= place.right - place.left && size.cy <= place.bottom - place.top, g_prompt_name + ": \"" + ui::U(text) + "\" is shown whole");
        label = label || std::wstring(text) == L"Length of one step:";
    }
    check(label, g_prompt_name + ": the number is called \"Length of one step:\"");
    check(ui::save_window_bitmap(prompt, out_path(g_prompt_name + ".bmp")), "screenshot " + g_prompt_name);
    PostMessageW(prompt, WM_COMMAND, IDCANCEL, 0);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc > 1) g_fixtures = argv[1];
    if (argc > 2) g_out = argv[2];
    CreateDirectoryA("v2\\out", nullptr);
    CreateDirectoryA(g_out.c_str(), nullptr);
    INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&controls);

    {
        World w;
        w.controller->open_file(g_fixtures + "\\models-notes.mid");
        for (int i = 0; i < 2000 && !w.controller->has_song(); ++i) {
            w.controller->pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(w.controller->has_song(), "the fixture loads");

        // ---- opening: calculating, then finished
        std::unique_ptr<ui::CompanionWindow> created = ui::create_analysis_window(w.host);
        check(created != nullptr, "the Analysis window opens");
        if (!created) return 1;
        ui::AnalysisCompanion* window = static_cast<ui::AnalysisCompanion*>(created.get());
        check(IsWindow(window->hwnd()) != FALSE, "the window exists");
        {
            // DD-098: on the main window's monitor, wholly inside its work area
            RECT wr = {}, work = ui::monitor_work_area(w.main_window);
            GetWindowRect(window->hwnd(), &wr);
            check(MonitorFromWindow(window->hwnd(), MONITOR_DEFAULTTONEAREST) == MonitorFromWindow(w.main_window, MONITOR_DEFAULTTONEAREST),
                "the window opens on the main window's monitor");
            check(wr.left >= work.left && wr.top >= work.top && wr.right <= work.right && wr.bottom <= work.bottom,
                "the window lies inside the work area of the main window's monitor");
        }
        wchar_t title[256] = {};
        GetWindowTextW(window->hwnd(), title, 256);
        check(std::wstring(title) == L"MIDIBottleneck Player \x2014 Analysis \x2014 models-notes.mid", "title names the file");
        RECT client;
        GetClientRect(window->hwnd(), &client);
        check(client.right >= w.ctx.px(1000) && client.bottom >= w.ctx.px(600), "default client size is about 1080 x 660");
        check(window->using_rich_edit(), "the report is a RichEdit control");
        check(pump_until(w, window, 5000, completed), "the analysis finishes");
        check(!window->model().analysis_busy(), "no longer busy");
        wchar_t text[64] = {};
        GetWindowTextW(window->summary_window(), text, 64);
        check(std::wstring(text).compare(0, 9, L"MIDI FILE") == 0, "the report pane shows the report");
        shot(window, "finished.bmp");

        // ---- the Resolution combo and the status area
        HWND resolution = GetDlgItem(window->hwnd(), 1005);
        check(resolution != nullptr && SendMessageW(resolution, CB_GETCOUNT, 0, 0) == 9, "Resolution lists Auto, seven fixed choices and Custom...");

        // ---- a click pins, a double-click seeks
        HWND graph = window->graph_window();
        pump(w, window, 100);
        app::GraphRect area = window->model().graph().graph_area();
        click(graph, area.x + area.width / 3, area.y + area.height / 2);
        check(window->model().graph().has_pinned(), "a click pins a time");
        check(IsWindowEnabled(window->seek_button()) != FALSE, "Seek to pin becomes enabled");
        wchar_t inspection[256] = {};
        GetWindowTextW(window->inspection_window(), inspection, 256);
        check(std::wstring(inspection).compare(0, 7, L"Pinned:") == 0, "the inspection box shows the pin");
        SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1014, BN_CLICKED), reinterpret_cast<LPARAM>(window->seek_button()));
        check(w.seeks.size() == 1, "Seek to pin seeks");
        int64_t pinned = window->model().graph().pinned_time();
        check(!w.seeks.empty() && w.seeks[0] == pinned, "it seeks to the pinned time");
        click(graph, area.x + area.width * 2 / 3, area.y + area.height / 2, true);
        check(w.seeks.size() == 2, "a double-click seeks");
        pump(w, window, 100);
        check(w.controller->selected_position() > 0 || w.controller->engine().state() != engine::PlaybackState::Stopped, "the player moved to the new position");
        shot(window, "pinned.bmp");

        // ---- hover shows the tip
        SendMessageW(graph, WM_MOUSEMOVE, 0, MAKELPARAM(area.x + area.width / 2, area.y + 40));
        pump(w, window, 120);
        shot(window, "hover.bmp");

        // ---- a queue projection with a finite limit and an age limit
        w.controller->select_rate_choice(app::RateModelChoice::ProcessingTime);
        w.controller->set_processing_value(2500);
        w.controller->set_queue_limit_checked(true);
        w.controller->set_queue_value(40);
        w.controller->stop_clicked();
        pump(w, window, 100);
        check(pump_until(w, window, 5000, [](ui::AnalysisCompanion* a) {
            return a->model().has_completed_analysis() && !a->model().calculation_pending() && !a->model().analysis_busy() &&
                a->model().summary_text().find("Overflow policy") != std::string::npos;
        }), "a queue-limit setting refreshes the analysis");
        shot(window, "queue.bmp");

        // ---- the inspection table with a queue limit (prompt 016 step 8): pinned, then the event-count view
        {
            app::GraphRect plot = window->model().graph().graph_area();
            click(graph, plot.x + plot.width / 4, plot.y + plot.height / 2);
            wchar_t box[512] = {};
            std::wstring boxText;
            for (int tries = 0; tries < 20; ++tries) {   // the box follows the model through the window's own messages
                pump(w, window, 50);
                GetWindowTextW(window->inspection_window(), box, 512);
                boxText = box;
                if (boxText.find(L"Pinned: ") == 0 && boxText.find(L"Queue usage: ") != std::wstring::npos) break;
            }
            check(boxText.find(L"Pinned: ") == 0 && boxText.find(L"Range: ") != std::wstring::npos, "table: Pinned and Range");
            check(boxText.find(L"Queue usage: ") != std::wstring::npos && boxText.find(L"of 40") != std::wstring::npos, "table: Queue usage with the limit");
            check(boxText.find(L"Dropped: ") != std::wstring::npos && boxText.find(L"Most simultaneous events: ") != std::wstring::npos, "table: Dropped and Most simultaneous events");
            check(boxText.find(L"Step") == std::wstring::npos && boxText.find(L"queue fill") == std::wstring::npos, "table: none of the old names");
            shot(window, "table-pinned-queue.bmp");
            window->model().set_show_event_counts(true);
            pump(w, window, 100);
            GetWindowTextW(window->inspection_window(), box, 512);
            check(std::wstring(box).find(L"Events in range: ") != std::wstring::npos, "table: the event-count view says Events in range");
            shot(window, "table-event-counts.bmp");
            window->model().set_show_event_counts(false);
            pump(w, window, 50);
        }

        // ---- zoomed
        SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(0, 240), MAKELPARAM(0, 0));   // outside: nothing happens
        POINT inside = { area.x + area.width / 2, area.y + area.height / 2 };
        ClientToScreen(graph, &inside);
        SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(0, 480), MAKELPARAM(inside.x, inside.y));
        pump(w, window, 450);
        check(window->model().graph().view_end() - window->model().graph().view_start() < window->model().analysis().duration_us(), "the wheel zooms");
        shot(window, "zoomed.bmp");
        SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1001, BN_CLICKED), 0);
        check(window->model().graph().view_start() == 0, "Reset zoom shows the whole file");

        // ---- the Zoom in / Zoom out buttons (a mouse without a scroll wheel; the Android version's zoom bar)
        {
            HWND zoomIn = FindWindowExW(window->hwnd(), nullptr, L"BUTTON", L"Zoom in");
            HWND zoomOut = FindWindowExW(window->hwnd(), nullptr, L"BUTTON", L"Zoom out");
            HWND resetButton = GetDlgItem(window->hwnd(), 1001);
            check(zoomIn && zoomOut && IsWindowVisible(zoomIn) && IsWindowVisible(zoomOut), "the Zoom in and Zoom out buttons are shown");
            RECT a = {}, b = {}, c = {};
            GetWindowRect(zoomIn, &a);
            GetWindowRect(zoomOut, &b);
            GetWindowRect(resetButton, &c);
            check(a.left < b.left && b.left < c.left && a.top == b.top && b.top == c.top, "Zoom in, Zoom out, Reset zoom sit side by side in that order");
            const app::WorkloadGraphModel& g = window->model().graph();
            int64_t whole = g.view_end() - g.view_start();
            SendMessageW(zoomIn, BM_CLICK, 0, 0);
            pump(w, window, 50);
            int64_t in1 = g.view_end() - g.view_start();
            check(in1 < whole, "Zoom in shows a shorter stretch of the song");
            int64_t middle = (g.view_start() + g.view_end()) / 2;
            check(middle > whole * 2 / 5 && middle < whole * 3 / 5, "Zoom in keeps the middle of the graph in the middle");
            SendMessageW(zoomIn, BM_CLICK, 0, 0);
            pump(w, window, 50);
            check(g.view_end() - g.view_start() < in1, "a second Zoom in zooms further");
            SendMessageW(zoomOut, BM_CLICK, 0, 0);
            pump(w, window, 50);
            int64_t out1 = g.view_end() - g.view_start();
            check(out1 > in1 - in1 / 100 && out1 < in1 + in1 / 100, "Zoom out undoes one Zoom in");
            shot(window, "zoom-buttons.bmp");
            // A 640 x 480 screen (the Windows 98 build shares this window): the header wraps and every zoom button stays whole,
            // above the graph.
            RECT before = {};
            GetWindowRect(window->hwnd(), &before);
            SetWindowPos(window->hwnd(), nullptr, 0, 0, 640, 450, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            pump(w, window, 100);
            RECT client = {}, graphRect = {};
            GetClientRect(window->hwnd(), &client);
            GetWindowRect(graph, &graphRect);
            MapWindowPoints(nullptr, window->hwnd(), reinterpret_cast<POINT*>(&graphRect), 2);
            bool allWhole = true;
            for (HWND b : { zoomIn, zoomOut, resetButton }) {
                RECT r = {};
                GetWindowRect(b, &r);
                MapWindowPoints(nullptr, window->hwnd(), reinterpret_cast<POINT*>(&r), 2);
                if (r.left < 0 || r.right > client.right || r.bottom > graphRect.top) allWhole = false;
            }
            check(allWhole, "at 640 x 450 the zoom buttons are whole and above the graph");
            shot(window, "zoom-buttons-640x450.bmp");
            SetWindowPos(window->hwnd(), nullptr, 0, 0, before.right - before.left, before.bottom - before.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            pump(w, window, 100);
            for (int i = 0; i < 6; ++i) SendMessageW(zoomOut, BM_CLICK, 0, 0);
            pump(w, window, 50);
            check(g.view_start() == 0 && g.view_end() - g.view_start() == whole, "Zoom out stops at the whole song");
        }

        // ---- a finger drag: mouse messages marked as touch (SetMessageExtraInfo); the chart follows the finger one to one,
        // keeps following when the system releases the pointer capture mid-drag, and a drag whose "finger up" never came ends
        {
            const LPARAM touchSignature = static_cast<LPARAM>(0xFF515780u);
            app::WorkloadGraphModel& g = window->model().graph();
            POINT centre = { 0, 0 };
            app::GraphRect plot = g.graph_area();
            centre.x = plot.x + plot.width / 2;
            centre.y = plot.y + plot.height / 2;
            ClientToScreen(graph, &centre);
            SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(0, 480), MAKELPARAM(centre.x, centre.y));   // zoom in so there is room to pan
            check(g.view_end() - g.view_start() < window->model().analysis().duration_us(), "finger drag: zoomed in for the test");
            plot = g.graph_area();
            const int x0 = plot.x + plot.width / 2, y0 = plot.y + plot.height / 2;
            const int64_t span = g.view_end() - g.view_start();
            const int64_t tolerance = span / std::max(1, plot.width) + 2;
            const int64_t under = g.time_at_client_x(x0);
            const int64_t pinnedBefore = g.pinned_time();
            SetMessageExtraInfo(touchSignature);
            SendMessageW(graph, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x0, y0));
            check(g.mouse_captured(), "finger drag: touching the chart starts a drag");
            SendMessageW(graph, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 60, y0));
            SendMessageW(graph, WM_CAPTURECHANGED, 0, 0);   // the system took the capture away; no other window has it
            check(g.mouse_captured(), "finger drag: the drag survives the system releasing the capture");
            SendMessageW(graph, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 150, y0));
            for (int i = 0; i < 40; ++i) SendMessageW(graph, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x0 + 150, y0));   // resting
            check(std::llabs(g.time_at_client_x(x0 + 150) - under) <= tolerance, "finger drag: the moment under the finger stays under it after a large movement");
            SendMessageW(graph, WM_LBUTTONUP, 0, MAKELPARAM(x0 + 150, y0));
            check(!g.mouse_captured() && g.pinned_time() == pinnedBefore, "finger drag: lifting the finger ends the drag and pins nothing new");
            // the finger-up message never comes: the next report without the button ends the drag instead of pulling the chart along
            const int64_t start2 = g.view_start();
            SendMessageW(graph, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x0, y0));
            SendMessageW(graph, WM_MOUSEMOVE, 0, MAKELPARAM(x0 + 100, y0));
            check(!g.mouse_captured() && g.view_start() == start2, "finger drag: a report without the button ends the drag without moving the chart");
            SetMessageExtraInfo(0);
            // a mouse drag whose capture is lost still ends (unchanged)
            SendMessageW(graph, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x0, y0));
            SendMessageW(graph, WM_CAPTURECHANGED, 0, 0);
            check(!g.mouse_captured(), "mouse drag: a lost capture ends the drag as before");
            if (GetCapture() == graph) ReleaseCapture();
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1001, BN_CLICKED), 0);
        }

        // ---- touchpad pinch (Ctrl + wheel with fine steps) zooms about the pointer, even a little below the plot
        {
            app::GraphRect plot = window->model().graph().graph_area();
            const int64_t whole = window->model().analysis().duration_us();
            POINT below = { plot.x + plot.width / 4, plot.bottom() + 6 };
            ClientToScreen(graph, &below);
            SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(below.x, below.y));   // the plain wheel keeps v1's rule
            check(window->model().graph().view_end() - window->model().graph().view_start() == whole, "the plain wheel below the plot does nothing");
            int64_t before = window->model().graph().view_end() - window->model().graph().view_start();
            for (int i = 0; i < 10; ++i) SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, 24), MAKELPARAM(below.x, below.y));
            int64_t after = window->model().graph().view_end() - window->model().graph().view_start();
            check(after < before, "Ctrl + wheel zooms in below the plot");
            // 240 units of wheel = two steps of 0.8: the same zoom as the plain wheel over the plot (+-1 microsecond of rounding per step)
            double expected = static_cast<double>(before) * std::pow(0.8, 2.0);
            check(std::fabs(static_cast<double>(after) - expected) < 20.0, "ten fine steps zoom like the same total wheel amount");
            for (int i = 0; i < 10; ++i) SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, static_cast<WORD>(-24 & 0xFFFF)), MAKELPARAM(below.x, below.y));
            int64_t back = window->model().graph().view_end() - window->model().graph().view_start();
            check(std::llabs(back - before) < 40, "the opposite steps zoom back out");
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1001, BN_CLICKED), 0);
        }

        // ---- fingers through WM_POINTER messages (prompt 016 step 3.4): the chart reads the finger itself. The system's pointer
        // functions are replaced by a script (no touch hardware); the messages are sent to the real chart window.
        {
            struct Script {
                static POINT& pos(unsigned id) { static POINT p[8]; return p[id & 7]; }
                static bool& contact(unsigned id) { static bool c[8]; return c[id & 7]; }
                static unsigned& type(unsigned id) { static unsigned t[8]; return t[id & 7]; }
                static bool type_of(UINT id, UINT* t) { if (id == 0 || id > 7) return false; *t = type(id); return true; }
                static bool position_of(UINT id, POINT* p, bool* c) { if (id == 0 || id > 7) return false; *p = pos(id); *c = contact(id); return true; }
            };
            ui::touch::PointerApi saved = ui::touch::pointer_api();
            ui::touch::pointer_api().type_of = Script::type_of;
            ui::touch::pointer_api().position_of = Script::position_of;
            app::WorkloadGraphModel& g = window->model().graph();
            app::GraphRect plot = g.graph_area();
            const int cx = plot.x + plot.width / 2, cy = plot.y + plot.height / 2;
            auto screen = [&](int x, int y) { POINT p = { x, y }; ClientToScreen(graph, &p); return p; };
            auto send = [&](UINT message, unsigned id, int x, int y, bool inContact) {
                Script::type(id) = ui::touch::kPtTouch;
                Script::pos(id) = screen(x, y);
                Script::contact(id) = inContact;
                return SendMessageW(graph, message, MAKEWPARAM(id, 0), 0);
            };
            POINT centre = screen(cx, cy);
            SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(0, 480), MAKELPARAM(centre.x, centre.y));   // zoom in to have room to pan
            plot = g.graph_area();
            const int64_t whole2 = window->model().analysis().duration_us();
            check(g.view_end() - g.view_start() < whole2, "pointer finger: zoomed in for the test");
            const int64_t span = g.view_end() - g.view_start();
            const int64_t tolerance = span / std::max(1, plot.width) + 2;
            const int64_t under = g.time_at_client_x(cx);
            const int64_t pinnedBefore = g.pinned_time();
            LRESULT handled = send(ui::touch::kWmPointerDown, 1, cx, cy, true);
            check(handled == 0 && g.mouse_captured(), "pointer finger: touching starts a drag");
            send(ui::touch::kWmPointerUpdate, 1, cx + 60, cy, true);
            send(ui::touch::kWmPointerUpdate, 1, cx + 150, cy, true);
            for (int i = 0; i < 40; ++i) send(ui::touch::kWmPointerUpdate, 1, cx + 150, cy, true);   // resting
            check(std::llabs(g.time_at_client_x(cx + 150) - under) <= tolerance, "pointer finger: the moment under the finger stays under it after a large movement");
            send(ui::touch::kWmPointerUp, 1, cx + 150, cy, false);
            check(!g.mouse_captured() && g.pinned_time() == pinnedBefore, "pointer finger: lifting ends the drag and pins nothing new");
            // a drag in 1 report and in 60 reports end at the same place
            const int64_t startA = g.view_start();
            send(ui::touch::kWmPointerDown, 1, cx, cy, true);
            send(ui::touch::kWmPointerUpdate, 1, cx - 200, cy, true);
            send(ui::touch::kWmPointerUp, 1, cx - 200, cy, false);
            const int64_t afterOne = g.view_start();
            check(afterOne != startA, "pointer finger: a drag in one report moves the chart");
            send(ui::touch::kWmPointerDown, 1, cx, cy, true);
            send(ui::touch::kWmPointerUpdate, 1, cx + 200, cy, true);
            send(ui::touch::kWmPointerUp, 1, cx + 200, cy, false);
            const int64_t restored = g.view_start();
            send(ui::touch::kWmPointerDown, 1, cx, cy, true);
            for (int i = 1; i <= 60; ++i) send(ui::touch::kWmPointerUpdate, 1, cx - 200 * i / 60, cy, true);
            send(ui::touch::kWmPointerUp, 1, cx - 200, cy, false);
            check(g.view_start() == afterOne && restored == startA, "pointer finger: one report and sixty reports give the same drag");
            // a tap pins; a pen is read the same way
            send(ui::touch::kWmPointerDown, 2, cx, cy, true);
            Script::type(2) = ui::touch::kPtPen;
            send(ui::touch::kWmPointerUp, 2, cx, cy, false);
            check(g.has_pinned(), "pointer finger: a tap pins a time");
            // two fingers pinch: apart zooms in, together zooms out, and the drag is not started
            window->model().reset_zoom();
            const int64_t wholeSpan = g.view_end() - g.view_start();
            send(ui::touch::kWmPointerDown, 1, cx - 50, cy, true);
            send(ui::touch::kWmPointerDown, 2, cx + 50, cy, true);
            check(!g.mouse_captured(), "pointer fingers: two fingers are no drag");
            for (int i = 1; i <= 10; ++i) {
                send(ui::touch::kWmPointerUpdate, 1, cx - 50 - i * 12, cy, true);
                send(ui::touch::kWmPointerUpdate, 2, cx + 50 + i * 12, cy, true);
            }
            const int64_t zoomedSpan = g.view_end() - g.view_start();
            check(zoomedSpan < wholeSpan, "pointer fingers: fingers apart zoom in");
            for (int i = 9; i >= 0; --i) {
                send(ui::touch::kWmPointerUpdate, 1, cx - 50 - i * 12, cy, true);
                send(ui::touch::kWmPointerUpdate, 2, cx + 50 + i * 12, cy, true);
            }
            check(g.view_end() - g.view_start() > zoomedSpan, "pointer fingers: fingers together zoom out");
            send(ui::touch::kWmPointerUp, 2, cx + 50, cy, false);
            send(ui::touch::kWmPointerUp, 1, cx - 50, cy, false);
            // a mouse pointer is not handled here (the message goes on to the system, which makes mouse messages)
            Script::type(3) = 1;   // PT_POINTER's mouse sibling: any type other than touch and pen
            handled = SendMessageW(graph, ui::touch::kWmPointerDown, MAKEWPARAM(3, 0), 0);
            check(handled == 0 && !g.mouse_captured(), "a mouse pointer is left to the system (the chart starts no drag from it)");
            ui::touch::pointer_api() = saved;
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1001, BN_CLICKED), 0);
        }

        // ---- optional (MIDIBN_SMOKE_TOUCH=1, for a hand-run helper that injects two touch points): waits for a real two-finger
        // pinch on the plot, which reaches the chart as WM_GESTURE / GID_ZOOM, and checks that the chart zoomed in. Prints READY with the
        // plot's centre in screen pixels for the injector. The window must be on a monitor that may be used (DD-098, MIDIBN_SMOKE_HOST_AT).
        if (std::getenv("MIDIBN_SMOKE_TOUCH")) {
            SetWindowPos(window->hwnd(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetForegroundWindow(window->hwnd());
            app::GraphRect plot = window->model().graph().graph_area();
            POINT centre = { plot.x + plot.width / 2, plot.y + plot.height / 2 };
            ClientToScreen(graph, &centre);
            std::printf("READY %ld %ld\n", centre.x, centre.y);
            std::fflush(stdout);
            const int64_t whole = window->model().analysis().duration_us();
            bool zoomed = false;
            for (int i = 0; i < 400 && !zoomed; ++i) {   // up to about 12 seconds
                pump(w, window, 30);
                zoomed = window->model().graph().view_end() - window->model().graph().view_start() < whole;
            }
            SetWindowPos(window->hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            check(zoomed, "a two-finger pinch zooms the chart (WM_GESTURE)");
            std::printf("TOUCH view %lld..%lld of %lld\n", static_cast<long long>(window->model().graph().view_start()),
                static_cast<long long>(window->model().graph().view_end()), static_cast<long long>(whole));
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1001, BN_CLICKED), 0);
        }

        // ---- optional (MIDIBN_SMOKE_TOUCH_PAN=1, for a hand-run injector that sends ONE real touch point through the system):
        // zooms in, prints READY with the plot's centre in screen pixels, waits for a one-finger drag and prints how far the
        // view moved and how many mouse messages the chart got from it (the chart reads fingers itself, so none is expected).
        if (std::getenv("MIDIBN_SMOKE_TOUCH_PAN")) {
            SetWindowPos(window->hwnd(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetForegroundWindow(window->hwnd());
            app::GraphRect plot = window->model().graph().graph_area();
            POINT centre = { plot.x + plot.width / 2, plot.y + plot.height / 2 };
            ClientToScreen(graph, &centre);
            SendMessageW(graph, WM_MOUSEWHEEL, MAKEWPARAM(0, 480), MAKELPARAM(centre.x, centre.y));
            plot = window->model().graph().graph_area();
            const int64_t before = window->model().graph().view_start();
            const int64_t span = window->model().graph().view_end() - before;
            std::printf("READY %ld %ld width %d span %lld\n", centre.x, centre.y, plot.width, static_cast<long long>(span));
            std::fflush(stdout);
            bool moved = false;
            for (int i = 0; i < 400 && !moved; ++i) {
                pump(w, window, 30);
                moved = window->model().graph().view_start() != before;
            }
            // let the whole drag arrive: until the view has not changed for half a second
            int64_t last = window->model().graph().view_start();
            for (int still = 0; still < 17 ;) {
                pump(w, window, 30);
                int64_t now = window->model().graph().view_start();
                still = now == last ? still + 1 : 0;
                last = now;
            }
            SetWindowPos(window->hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            check(moved, "a real one-finger drag pans the chart");
            std::printf("PAN start %lld -> %lld span %lld\n", static_cast<long long>(before),
                static_cast<long long>(window->model().graph().view_start()), static_cast<long long>(span));
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1001, BN_CLICKED), 0);
        }

        // ---- Playback statistics overlay while playing
        SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1006, BN_CLICKED), 0);   // toggles nothing visible until checked
        SendMessageW(GetDlgItem(window->hwnd(), 1006), BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1006, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(window->hwnd(), 1006)));
        check(window->model().graph().playback_statistics_visible(), "Playback statistics can be switched on");
        w.controller->play_clicked();
        pump(w, window, 400);
        check(w.controller->engine().state() == engine::PlaybackState::Playing, "playing");
        check(window->model().graph().has_playback_positions(), "the playback markers are updated");
        shot(window, "playing.bmp");

        // ---- Space toggles the transport (v1 TryHandleAnalysisSpace)
        SetActiveWindow(window->hwnd());
        SetFocus(graph);
        PostMessageW(graph, WM_KEYDOWN, VK_SPACE, 0);
        PostMessageW(graph, WM_KEYUP, VK_SPACE, 0);
        pump(w, window, 200);
        check(w.transport_toggles == 1, "Space asks the main window to toggle the transport");
        check(w.controller->engine().state() == engine::PlaybackState::Paused, "and the player paused");
        w.controller->stop_clicked();

        // ---- Tab moves between the controls (the thread's message loop only knows the main window)
        SetFocus(GetDlgItem(window->hwnd(), 1001));
        PostMessageW(GetDlgItem(window->hwnd(), 1001), WM_KEYDOWN, VK_TAB, 0);
        PostMessageW(GetDlgItem(window->hwnd(), 1001), WM_KEYUP, VK_TAB, 0);
        pump(w, window, 100);
        check(GetFocus() == GetDlgItem(window->hwnd(), 1003), "Tab moves from Reset zoom to the Follow combo");

        // ---- system menu commands
        SendMessageW(window->hwnd(), WM_SYSCOMMAND, 0x1F20, 0);
        check(window->model().show_event_counts(), "Show event counts");
        shot(window, "event-counts.bmp");
        SendMessageW(window->hwnd(), WM_SYSCOMMAND, 0x1F20, 0);
        SendMessageW(window->hwnd(), WM_SYSCOMMAND, 0x1F30, 0);
        check(window->always_on_top(), "Always on top");
        check((GetWindowLongW(window->hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0, "the window is top-most");
        SendMessageW(window->hwnd(), WM_SYSCOMMAND, 0x1F30, 0);
        SendMessageW(window->hwnd(), WM_SYSCOMMAND, 0x1F40, 0);
        check(window->model().project_forced_overrides(), "Include values set in Channels");
        wchar_t command[64] = {};
        GetMenuStringW(GetSystemMenu(window->hwnd(), FALSE), 0x1F40, command, 64, MF_BYCOMMAND);
        check(std::wstring(command) == L"Include values set in Channels", "the menu's words for the Channels values");
        check(pump_until(w, window, 5000, completed), "projection with overrides finishes");
        SendMessageW(window->hwnd(), WM_SYSCOMMAND, 0x1F40, 0);
        check(pump_until(w, window, 5000, completed), "and finishes again when switched off");

        // ---- a gate projection
        w.controller->select_rate_choice(app::RateModelChoice::PerNoteIntervalGate);
        check(pump_until(w, window, 5000, [](ui::AnalysisCompanion* a) {
            return a->model().has_completed_analysis() && !a->model().calculation_pending() &&
                a->model().summary_text().find("PER-NOTE PROJECTION") != std::string::npos;
        }), "a gate setting refreshes the analysis");
        shot(window, "gate.bmp");

        // ---- calculating: hold the song's base-workload cache so a new resolution cannot finish
        {
            std::shared_ptr<app::SongAnalysisCaches> caches = app::song_analysis_caches(window->model().song());
            check(caches->workloads.try_enter(1), "hold the base-workload cache");
            SendMessageW(resolution, CB_SETCURSEL, 3, 0);   // 50 ms
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1005, CBN_SELCHANGE), reinterpret_cast<LPARAM>(resolution));
            pump(w, window, 400);
            check(window->model().analysis_busy() && !window->model().busy_view().status_visible, "busy but the indicator waits one second");
            check(!IsWindowVisible(GetDlgItem(window->hwnd(), 1010)), "Cancel is hidden at first");
            pump(w, window, 1000);
            check(window->model().busy_view().status_visible && IsWindowVisible(GetDlgItem(window->hwnd(), 1008)), "after one second the status shows");
            check(IsWindowVisible(GetDlgItem(window->hwnd(), 1009)) && IsWindowVisible(GetDlgItem(window->hwnd(), 1010)), "progress bar and Cancel show");
            shot(window, "calculating.bmp");
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1010, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(window->hwnd(), 1010)));
            check(!window->model().analysis_busy() && !IsWindowVisible(GetDlgItem(window->hwnd(), 1010)), "Cancel hides the status controls");
            // the list names what the graph shows, and the cancelled entry can be chosen again
            const int cancelledEntry = 3;
            check(static_cast<int>(SendMessageW(resolution, CB_GETCURSEL, 0, 0)) != cancelledEntry, "after Cancel the Resolution list does not name the cancelled 50 ms");
            shot(window, "cancelled.bmp");
            caches->workloads.leave();
            pump(w, window, 300);
            SendMessageW(resolution, CB_SETCURSEL, cancelledEntry, 0);
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1005, CBN_SELCHANGE), reinterpret_cast<LPARAM>(resolution));
            check(pump_until(w, window, 5000, [](ui::AnalysisCompanion* c) { return completed(c) && c->model().analysis().bucket_us() == 50000; }), "50 ms chosen again after Cancel is calculated");
            SendMessageW(resolution, CB_SETCURSEL, 0, 0);   // back to Auto
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1005, CBN_SELCHANGE), reinterpret_cast<LPARAM>(resolution));
            check(pump_until(w, window, 5000, completed), "back to Auto finishes");
        }

        // ---- the Custom... prompt at each size (DD-645)
        for (int percent : { 50, 150, 200, 100 }) {
            w.ctx.set_scale(percent);
            window->on_scale_changed();
            pump(w, window, 200);
            g_prompt_name = "prompt-" + std::to_string(percent);
            const int seen = g_prompts;
            SetTimer(nullptr, 0, 150, look_at_prompt);
            SendMessageW(resolution, CB_SETCURSEL, 8, 0);
            SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1005, CBN_SELCHANGE), reinterpret_cast<LPARAM>(resolution));
            check(g_prompts == seen + 1, g_prompt_name + ": the prompt was looked at");
            check(IsWindowEnabled(window->hwnd()) != FALSE && SendMessageW(resolution, CB_GETCURSEL, 0, 0) == 0, g_prompt_name + ": Cancel leaves Auto chosen");
        }

        // ---- Application scale and the minimum window size
        for (int percent : { 150, 50, 100 }) {
            w.ctx.set_scale(percent);
            window->on_scale_changed();
            pump(w, window, 300);
            GetClientRect(window->hwnd(), &client);
            check(client.right > 0 && window->model().graph().client_width() > 0, "scale " + std::to_string(percent) + " keeps a drawable window");
            shot(window, "scale-" + std::to_string(percent) + ".bmp");
        }
        SetWindowPos(window->hwnd(), nullptr, 0, 0, 100, 100, SWP_NOMOVE | SWP_NOZORDER);
        pump(w, window, 300);
        GetWindowRect(window->hwnd(), &client);
        check(client.right - client.left >= w.ctx.px(820) && client.bottom - client.top >= w.ctx.px(520), "the window cannot get smaller than 820 x 520");
        shot(window, "minimum.bmp");
        SetWindowPos(window->hwnd(), nullptr, 0, 0, w.ctx.px(1100), w.ctx.px(700), SWP_NOMOVE | SWP_NOZORDER);
        pump(w, window, 200);

        // ---- Channels button
        SendMessageW(window->hwnd(), WM_COMMAND, MAKEWPARAM(1007, BN_CLICKED), 0);
        check(w.channel_requests == 1, "Channels... asks the main window");

        // ---- song replacement
        w.controller->open_file(g_fixtures + "\\tempo-changes.mid");
        pump(w, window, 50);
        check(!window->model().attached() || w.controller->has_song(), "the window detaches while the new file loads");
        for (int i = 0; i < 2000 && !w.controller->has_song(); ++i) {
            pump(w, window, 5);
        }
        check(pump_until(w, window, 5000, completed), "the new song is analysed");
        GetWindowTextW(window->hwnd(), title, 256);
        check(std::wstring(title).find(L"tempo-changes.mid") != std::wstring::npos, "the title follows the new file");
        shot(window, "second-song.bmp");

        // ---- a second window and clean close
        std::unique_ptr<ui::CompanionWindow> second = ui::create_analysis_window(w.host);
        check(second != nullptr, "a second Analysis window opens");
        if (second) {
            ui::AnalysisCompanion* other = static_cast<ui::AnalysisCompanion*>(second.get());
            check(pump_until(w, other, 5000, completed), "the second window finishes too");
            second->close();
            check(!IsWindow(second->hwnd()), "the second window closes");
        }
        created->close();
        check(!IsWindow(window->hwnd()), "the window closes");
        pump(w, nullptr, 100, false);
    }
    std::printf("midibn-analysis-window-smoke: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
