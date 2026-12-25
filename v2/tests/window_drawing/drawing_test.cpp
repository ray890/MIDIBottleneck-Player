// The Player's timeline and statistics drawn by two versions of controls.cpp and compared pixel for pixel after every step (CMakeLists.txt).
// Each program draws the same steps; the other one's picture is read from shared memory. Windows only on the hidden desktop.
#define PROBE_IMPLEMENTATION
#include "probe.h"
#include <mmsystem.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include "midibn/app/player_controller.h"
#include "midibn/midi_output.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include "ui_common.h"
#include "controls.h"
#include <algorithm>
using namespace midibn;

namespace {
struct Canvas { HWND window = nullptr; HDC dc = nullptr; HBITMAP bitmap = nullptr; uint32_t* pixels = nullptr; int w = 0, h = 0; };
Canvas g_canvas[2];   // the timeline, the statistics
int g_scheme = 0, g_which = 0;
bool g_fault = false;
RECT g_box = {};
struct Counts { long long paints, box_pixels, measured, drawn, cells_box, cells_region; } g_counts[2];
const int kMaxW = 1500, kMaxH = 700;
const DWORD kColours[3][4] = { { RGB(240, 240, 240), RGB(0, 0, 0), RGB(255, 255, 255), RGB(109, 109, 109) },   // face, text, window, grey text
    { RGB(32, 32, 32), RGB(240, 240, 240), RGB(20, 20, 20), RGB(130, 130, 130) }, { RGB(0, 0, 0), RGB(255, 255, 0), RGB(0, 0, 0), RGB(0, 255, 0) } };
int canvas_of(HWND window) { return window == g_canvas[0].window ? 0 : window == g_canvas[1].window ? 1 : -1; }
}
HDC probe_begin_paint(HWND window, PAINTSTRUCT* ps)
{
    const int k = canvas_of(window);
    if (k < 0) return BeginPaint(window, ps);
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    GetUpdateRgn(window, region, FALSE);
    BeginPaint(window, ps);
    SelectClipRgn(g_canvas[k].dc, region);
    GetRgnBox(region, &ps->rcPaint);
    DeleteObject(region);
    g_which = k;
    g_box = ps->rcPaint;
    ++g_counts[k].paints;
    g_counts[k].box_pixels += static_cast<long long>(g_box.right - g_box.left) * (g_box.bottom - g_box.top);
    return g_canvas[k].dc;
}
BOOL probe_end_paint(HWND window, const PAINTSTRUCT* ps)
{
    const int k = canvas_of(window);
    if (k >= 0) SelectClipRgn(g_canvas[k].dc, nullptr);
    return EndPaint(window, ps);
}
BOOL probe_rect_visible(HDC dc, const RECT* rect)
{
    RECT hit;
    static long long calls = 0;
    BOOL seen = RectVisible(dc, rect);
    if (IntersectRect(&hit, rect, &g_box)) ++g_counts[g_which].cells_box;
    if (seen) ++g_counts[g_which].cells_region;
    if (g_fault && seen && ++calls == 5000) return FALSE;   // the planted fault: one cell left as it was, once
    return seen;
}
DWORD probe_sys_color(int index)
{
    switch (index) {
    case COLOR_BTNFACE: return kColours[g_scheme][0];
    case COLOR_WINDOWTEXT: case COLOR_BTNTEXT: return kColours[g_scheme][1];
    case COLOR_WINDOW: return kColours[g_scheme][2];
    case COLOR_GRAYTEXT: return kColours[g_scheme][3];
    }
    return GetSysColor(index);
}
int probe_draw_text(HDC dc, const wchar_t* text, int count, RECT* rect, UINT format) { ++g_counts[g_which].drawn; return DrawTextW(dc, text, count, rect, format); }
BOOL probe_text_extent(HDC dc, const wchar_t* text, int count, SIZE* size) { ++g_counts[g_which].measured; return GetTextExtentPoint32W(dc, text, count, size); }

namespace {
struct Figures { int64_t position = 0, duration = 0; app::StatisticsText text; };

int record(const char* song, const char* file)
{
    win32::Win32FileSystem files;
    auto output = std::make_shared<platform::RecordingMidiOutput>();
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { std::vector<platform::OutputDeviceInfo> d(1); d[0].device_id = 0; d[0].name = "Recording device"; return d; };
    env.create_winmm = env.create_kdmapi = [output] { return std::shared_ptr<platform::MidiOutput>(output); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.wake_ui = [] {};
    app::PlayerController c(env);
    c.select_output(1);
    c.open_file(song);
    const DWORD start = GetTickCount();
    while ((c.pump(), c.refresh(), c.view().loading || c.view().duration_us == 0) && GetTickCount() - start < 20000) Sleep(10);
    if (c.view().duration_us == 0) { std::printf("ERROR the song did not open\n"); return 2; }
    std::ofstream out(file, std::ios::binary);
    c.play_clicked();
    int n = 0;
    bool completed = false;
    for (int after = 0; after < 5 && GetTickCount() - start < 120000; ++n) {
        c.pump();
        c.refresh();
        const app::PlayerView& v = c.view();
        if (v.state_text == "Completed") { completed = true; ++after; }
        out << v.position_us << ' ' << v.duration_us << ' ' << v.statistics.occupied << '\n';
        for (const std::string& value : v.statistics.values) out << value << '\n';
        Sleep(15);
    }
    c.shutdown();
    std::printf("%s: %d updates, song %s\n", completed ? "RECORDED" : "ERROR", n, completed ? "played to its end" : "did not end");
    return completed ? 0 : 2;
}
bool read_figures(const char* file, std::vector<Figures>& all)
{
    std::ifstream in(file, std::ios::binary);
    Figures f;
    std::string rest;
    while (in >> f.position >> f.duration >> f.text.occupied) {
        std::getline(in, rest);
        for (std::string& value : f.text.values) std::getline(in, value);
        all.push_back(f);
    }
    return all.size() > 500;
}

// ---- the steps: the same in both programs ----
struct Shared { volatile LONG step, w[2], h[2]; uint32_t pixels[2][kMaxW * kMaxH]; };
struct Runner {
    std::vector<Figures> song;
    ui::UiContext ctx;
    HWND parent = nullptr;
    bool child = false;
    Shared* shared = nullptr;
    HANDLE ready = nullptr, go = nullptr, other = nullptr;
    long steps = 0, different = 0;
    std::string where;

    void place(int k, int w, int h)
    {
        Canvas& c = g_canvas[k];
        MoveWindow(c.window, 0, k ? 100 : 0, w, h, FALSE);
        c.w = w; c.h = h;
        for (int i = 0; i < kMaxW * kMaxH; ++i) c.pixels[i] = 0x123456;
        InvalidateRect(c.window, nullptr, FALSE);
    }
    bool check()   // paints what Windows asks for, then compares the two pictures
    {
        for (int k = 0; k < 2; ++k) UpdateWindow(g_canvas[k].window);
        GdiFlush();
        ++steps;
        if (child) {
            for (int k = 0; k < 2; ++k) std::memcpy(shared->pixels[k], g_canvas[k].pixels, static_cast<size_t>(kMaxW) * g_canvas[k].h * 4);
            shared->step = steps;
            SetEvent(ready);
            return WaitForSingleObject(go, 60000) == WAIT_OBJECT_0;
        }
        HANDLE wait[2] = { ready, other };
        if (WaitForMultipleObjects(2, wait, FALSE, 60000) != WAIT_OBJECT_0 || shared->step != steps) { std::printf("ERROR the other program stopped at step %ld\n", steps); std::exit(2); }
        for (int k = 0; k < 2; ++k)
            if (std::memcmp(shared->pixels[k], g_canvas[k].pixels, static_cast<size_t>(kMaxW) * g_canvas[k].h * 4) != 0) {
                int n = 0, x0 = kMaxW, y0 = kMaxH, x1 = 0, y1 = 0;
                for (int y = 0; y < g_canvas[k].h; ++y)
                    for (int x = 0; x < kMaxW; ++x)
                        if (shared->pixels[k][y * kMaxW + x] != g_canvas[k].pixels[y * kMaxW + x]) { ++n; x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
                if (++different <= 10) std::printf("DIFFERENT step %ld %s, %s: %d pixels in %d,%d-%d,%d of %dx%d\n", steps, k ? "statistics" : "timeline", where.c_str(), n, x0, y0, x1, y1, g_canvas[k].w, g_canvas[k].h);
            }
        SetEvent(go);
        return true;
    }
    void figures(const Figures& f, unsigned mask, bool limited, int stretch, bool age)
    {
        ui::TimelineApi::set_timeline(g_canvas[0].window, f.position, f.duration * stretch);
        app::StatisticsText t = f.text;
        t.queue_limited = limited;
        t.limit = 40;
        if (limited) t.occupied = f.position / 40000 % 60;   // the bar moves, also past its limit
        t.age_pressure = age;
        t.overflow_pulse = limited && t.occupied > 40;
        ui::StatisticsApi::set_values(g_canvas[1].window, t, mask);
    }
    void run()
    {
        const int scales[] = { 50, 75, 100, 125, 150, 200 };
        int scenario = 0;
        HWND line = g_canvas[0].window, stats = g_canvas[1].window;
        for (int compact = 0; compact < 2; ++compact)
            for (int wide = 0; wide < 2; ++wide)
                for (int scale : scales) {
                    const int kind = scenario % 5;   // 0 plain, 1 queue limited, 2 synth rows, 3 both, 4 half statistics
                    const int stride = scenario % 4 == 3 ? 6 : 1, stretch = scenario % 2 ? 9 : 1, together = scenario % 3 == 2 ? 3 : 1;
                    g_scheme = scenario / 2 % 3;
                    char name[160];
                    std::snprintf(name, sizeof name, "%d %%, %s view, %s, colours %d, kind %d, every %d", scale, compact ? "compact" : "standard", wide ? "wide" : "narrow", g_scheme, kind, stride);
                    where = name;
                    ++scenario;
                    ctx.set_scale(scale);
                    ui::StatisticsApi::set_compact(stats, compact != 0);
                    ui::StatisticsApi::scale_changed(stats);
                    ui::TimelineApi::scale_changed(line);
                    app::SynthBrief brief;
                    ui::StatisticsApi::set_synth(stats, brief);
                    const auto synth = [&](size_t i) {
                        if (kind != 2 && kind != 3) return;
                        brief.shown = true;
                        const char* captions[] = { "Render time now", "Voices", "Event buffer", "Late events" };
                        for (int k = 0; k < app::SynthBrief::kCount; ++k) { brief.caption[k] = captions[k % 4]; brief.value[k] = std::to_string((i / (3 * k + 1)) % 997) + (k ? "" : " %"); brief.problem[k] = i / 50 % (k + 3) == 0; }
                        if (i % 700 > 600) brief.caption[1] = "Voices now";
                        ui::StatisticsApi::set_synth(stats, brief);
                    };
                    synth(0);
                    const int w = ctx.px(wide ? 700 : 392);
                    place(0, w, ctx.px(24));
                    place(1, w, ui::StatisticsApi::preferred_height(stats) + scenario % 4);
                    std::memset(g_counts, 0, sizeof g_counts);
                    const long before = steps;
                    long sets = 0;
                    for (size_t i = 0; i < song.size(); i += stride) {
                        const bool limited = kind == 1 || kind == 3;
                        Figures f = song[i];
                        figures(f, kind == 4 ? (sets & 1 ? 0xF0u : 0x0Fu) : 0xFFu, limited, stretch, i % 900 > 850);
                        synth(i);
                        if (++sets % together == 0 && !check()) return;
                    }
                    if (!check()) return;
                    if (!child) std::printf("%-62s %6ld steps; timeline: measured %.2f, drawn %.2f, box %.0f pixels; statistics: paints %.2f, measured %.1f, drawn %.2f, cells asked: in the box %.2f, changed %.2f (per update)\n", name, steps - before,
                        1.0 * g_counts[0].measured / sets, 1.0 * g_counts[0].drawn / sets, 1.0 * g_counts[0].box_pixels / sets, 1.0 * g_counts[1].paints / sets, 1.0 * g_counts[1].measured / sets, 1.0 * g_counts[1].drawn / sets, 1.0 * g_counts[1].cells_box / sets, 1.0 * g_counts[1].cells_region / sets);
                    else std::printf("OLD %-58s timeline: measured %.2f, drawn %.2f, box %.0f pixels; statistics: paints %.2f, measured %.1f, drawn %.2f\n", name,
                        1.0 * g_counts[0].measured / sets, 1.0 * g_counts[0].drawn / sets, 1.0 * g_counts[0].box_pixels / sets, 1.0 * g_counts[1].paints / sets, 1.0 * g_counts[1].measured / sets, 1.0 * g_counts[1].drawn / sets);
                    // seeking (jumps both ways), dragging, focus, disabled, the queue limit switched, a part uncovered by another window, a colour change
                    size_t at = 7;
                    for (int j = 0; j < 40; ++j) {
                        at = (at * 7919 + 13) % song.size();
                        figures(song[at], 0xFF, j / 8 % 2 != 0, stretch, false);
                        if (j == 10 || j == 30) { g_scheme = (g_scheme + 1) % 3; InvalidateRect(line, nullptr, FALSE); InvalidateRect(stats, nullptr, FALSE); }
                        if (j == 15) SendMessageW(line, WM_SETFOCUS, 0, 0);
                        if (j == 18) SendMessageW(line, WM_KILLFOCUS, 0, 0);
                        if (j == 20 || j == 24) EnableWindow(line, j == 24);
                        if (j % 5 == 0) { RECT r = { w / 3, 3, w / 2 + j, 9 + j }; InvalidateRect(line, &r, FALSE); InvalidateRect(stats, &r, FALSE); }
                        if (!check()) return;
                    }
                    SendMessageW(line, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(w / 4, 5));
                    for (int j = 0; j < 40; ++j) {
                        SendMessageW(line, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(w / 4 + j * 3, 5));
                        figures(song[(at + j) % song.size()], 0xFF, false, stretch, false);
                        if (!check()) return;
                    }
                    SendMessageW(line, WM_LBUTTONUP, 0, MAKELPARAM(w / 3, 5));
                    if (!check()) return;
                    for (int j = 0; j < 30; ++j) { figures(song[(at + j) % song.size()], 0xFF, false, stretch, false); if (!check()) return; }
                }
    }
};
LRESULT CALLBACK host_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) { return DefWindowProcW(window, message, wParam, lParam); }
}

int main(int argc, char** argv)
{
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "record" && argc == 4) return record(argv[2], argv[3]);
    if ((mode != "compare" && mode != "child") || argc < 4) { std::printf("ERROR usage: see CMakeLists.txt\n"); return 2; }
    wchar_t desktop[64] = {};
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof desktop, nullptr);
    if (_wcsicmp(desktop, L"Default") == 0) { std::printf("ERROR only on the hidden desktop\n"); return 2; }
    std::unique_ptr<Runner> r(new Runner);
    r->child = mode == "child";
    if (!read_figures(argv[2], r->song)) { std::printf("ERROR no figures in %s\n", argv[2]); return 2; }
    const std::string name = r->child ? argv[3] : "midibn-drawing-" + std::to_string(GetCurrentProcessId());
    HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), (name + "-m").c_str());
    r->shared = static_cast<Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    r->ready = CreateEventA(nullptr, FALSE, FALSE, (name + "-r").c_str());
    r->go = CreateEventA(nullptr, FALSE, FALSE, (name + "-g").c_str());
    if (!r->shared) { std::printf("ERROR no shared memory\n"); return 2; }
    PROCESS_INFORMATION pi = {};
    if (!r->child) {
        g_fault = argc > 4 && std::string(argv[4]) == "fault";
        STARTUPINFOA si = {};
        si.cb = sizeof si;
        std::string command = std::string("\"") + argv[3] + "\" child \"" + argv[2] + "\" " + name;
        std::fflush(stdout);
        if (!CreateProcessA(nullptr, &command[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) { std::printf("ERROR cannot start %s\n", argv[3]); return 2; }
        r->other = pi.hProcess;
    }
    HINSTANCE instance = GetModuleHandleW(nullptr);
    ui::register_control_classes(instance);
    WNDCLASSW wc = {};
    wc.hInstance = instance; wc.lpfnWndProc = host_proc; wc.lpszClassName = L"DrawingHost";
    RegisterClassW(&wc);
    r->parent = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 0, 0, kMaxW, 900, nullptr, nullptr, instance, nullptr);
    g_canvas[0].window = ui::create_timeline(r->parent, 1, &r->ctx);
    g_canvas[1].window = ui::create_statistics(r->parent, 2, &r->ctx);
    for (Canvas& c : g_canvas) {
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = kMaxW; info.bmiHeader.biHeight = -kMaxH; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
        c.dc = CreateCompatibleDC(nullptr);
        c.bitmap = CreateDIBSection(c.dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&c.pixels), nullptr, 0);
        if (!c.window || !c.pixels) { std::printf("ERROR no window or picture\n"); return 2; }
        SelectObject(c.dc, c.bitmap);
    }
    r->run();
    if (r->child) return 0;
    if (WaitForSingleObject(pi.hProcess, 20000) != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 3); std::printf("ERROR the other program did not end\n"); return 2; }
    std::printf("%s: %ld pictures of each window compared, %ld different\n", r->different ? "FAIL" : "PASS", r->steps, r->different);
    return r->different ? 1 : 0;
}
