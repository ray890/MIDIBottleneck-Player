// The Analysis window's chart when Windows has no memory for its pictures.   graph_without_picture_test <a MIDI file>
// CreateDIBSection is made to refuse big pictures, then all of them: the chart must look as with them. It used to stay unpainted.
// exit 0 = pass, 1 = fail, 2 = could not run.   Run it on the hidden desktop (run-hidden.ps1).
#include <windows.h>
static int g_most_lines = 1 << 30;   // pictures of more lines than this are refused
static int g_refused = 0;
static HBITMAP WINAPI test_dib(HDC dc, const BITMAPINFO* info, UINT use, void** bits, HANDLE section, DWORD offset)
{
    if (labs(info->bmiHeader.biHeight) > g_most_lines) { ++g_refused; *bits = nullptr; return nullptr; }
    return CreateDIBSection(dc, info, use, bits, section, offset);
}
#define CreateDIBSection test_dib
#include REVIEW_GRAPH
#undef CreateDIBSection
#include "midibn/app/player_controller.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include <cstdio>
#include <cstring>
using namespace midibn;

namespace midibn { namespace ui { void set_hover_tip_delays(HWND) {} } }   // (the player's is in controls.cpp; no tooltip is shown here)
static int g_checks = 0, g_failed = 0;
static void check(bool ok, const char* what) { ++g_checks; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++g_failed; }
const int kW = 900, kH = 330;
const DWORD kOdd = 0xFF00FF;

static bool picture(HWND graph, std::vector<DWORD>& px)
{
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = kW;
    info.bmiHeader.biHeight = -kH;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(mem, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !bmp) return false;
    HGDIOBJ old = SelectObject(mem, bmp);
    for (int i = 0; i < kW * kH; ++i) static_cast<DWORD*>(bits)[i] = kOdd;
    ui::workload_graph_paint_to(graph, mem);
    GdiFlush();
    px.assign(static_cast<DWORD*>(bits), static_cast<DWORD*>(bits) + kW * kH);
    for (DWORD& p : px) p &= 0xFFFFFF;
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    return true;
}
static size_t differ(const std::vector<DWORD>& a, const std::vector<DWORD>& b) { size_t n = 0; for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i]; return n; }
static size_t odd(const std::vector<DWORD>& a) { size_t n = 0; for (DWORD p : a) n += p == kOdd; return n; }

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesA(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::puts("ERROR: give a MIDI file"); return 2; }
    const bool lose = argc > 2 && std::strcmp(argv[2], "lose") == 0;   // trial: one drawing object lost at each painting must fail
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    win32::Win32FileSystem files;
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
    env.wake_ui = [] {};
    app::PlayerController controller(env);
    controller.select_output(0);   // None
    controller.open_file(argv[1]);
    for (int i = 0; i < 1000 && !controller.has_song(); ++i) { controller.pump(); Sleep(10); }
    if (!controller.has_song()) { std::puts("ERROR: the song did not load"); return 2; }
    app::AnalysisWindowHost host;
    host.wake = [] {};
    app::AnalysisWindowModel model(controller, host);
    static ui::UiContext ctx;
    ctx.set_scale(100);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ui::register_workload_graph_class(inst);
    HWND top = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, kW, kH, nullptr, nullptr, inst, nullptr);
    HWND graph = top ? ui::create_workload_graph(top, 7, &ctx, &model) : nullptr;
    if (!graph) { std::puts("ERROR: no window"); return 2; }
    SetWindowPos(graph, nullptr, 0, 0, kW, kH, SWP_NOZORDER | SWP_NOACTIVATE);
    model.start();
    for (int i = 0; i < 1000 && !(model.has_completed_analysis() && !model.calculation_pending()); ++i) { model.poll(); Sleep(10); }
    if (!model.has_completed_analysis()) { std::puts("ERROR: no analysis came"); return 2; }
    model.set_playback_statistics_visible(true);   // the half-transparent box over the chart
    SendMessageW(graph, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(500, 150));   // the pinned line
    SendMessageW(graph, WM_LBUTTONUP, 0, MAKELPARAM(500, 150));
    SendMessageW(graph, WM_MOUSEMOVE, 0, MAKELPARAM(350, 140));   // the line under the pointer
    std::vector<DWORD> usual, again, px;
    if (!picture(graph, usual) || !picture(graph, again)) return 2;
    if (odd(usual) || differ(usual, again)) { std::printf("ERROR: the usual painting leaves %u pixels, twice the same: %u differ\n", (unsigned)odd(usual), (unsigned)differ(usual, again)); return 2; }
    const struct { int lines; const char* name; bool exact; } cases[] = { { 100, "only pictures up to 100 lines", true }, { 20, "only pictures up to 20 lines", true }, { 0, "no picture at all", false } };
    for (const auto& c : cases) {
        g_most_lines = c.lines;
        g_refused = 0;
        SetWindowPos(graph, nullptr, 0, 0, kW, kH - 40, SWP_NOZORDER | SWP_NOACTIVATE);   // another size: the pictures are made anew
        picture(graph, px);
        SetWindowPos(graph, nullptr, 0, 0, kW, kH, SWP_NOZORDER | SWP_NOACTIVATE);
        if (!picture(graph, px) || !g_refused) { std::puts("ERROR: nothing was refused"); return 2; }
        const size_t left = odd(px), other = differ(usual, px);
        std::printf("%s: %u pixels unpainted, %u of %u differ\n", c.name, (unsigned)left, (unsigned)other, (unsigned)(kW * kH));
        check(left == 0, "every pixel is painted");
        check(c.exact ? other == 0 : other < static_cast<size_t>(kW * kH / 50), c.exact ? "the chart looks exactly as usual" : "at most 2 % of the pixels differ from usual");
        DWORD count[4] = {};   // Windows fills its own stores in the first two hundreds (once 41 53 53 53); a loss goes on growing
        for (DWORD& n : count) { for (int i = 0; i < 100; ++i) { picture(graph, px); if (lose) CreatePen(PS_SOLID, 1, RGB(i, 0, 0)); } n = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS); }
        std::printf("drawing objects after each 100 paintings: %lu %lu %lu %lu\n", count[0], count[1], count[2], count[3]);
        check(count[3] <= count[1] + 2, "paintings leave no drawing objects behind");
    }
    g_most_lines = 1 << 30;
    check(picture(graph, px) && differ(usual, px) == 0, "with memory again the chart is as usual");
    DestroyWindow(top);
    controller.shutdown();
    std::printf("%d checks, %d failures\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
