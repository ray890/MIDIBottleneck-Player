// controls that draw into an off-screen picture first, when Windows has no memory left for that picture (Windows 9x
// short of GDI memory). CreateCompatibleBitmap is made to fail; each control must then look as with the picture.
// Run it on a hidden desktop (tools/visual/run-hidden.ps1). Fails before patches-1222/REVOLD3-draw-without-picture.patch. From v2:
//   cl /nologo /std:c++17 /utf-8 /EHsc /MT /bigobj /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0601 /I. /FI tests\w98_no_picture.h
//      /Icore\include /Ifrontends\win32 /Iplatform\win32 /Isynths\win-integrated /Iplatform\android\synth tests\w98_no_picture_tests.cpp frontends\win32\ui_common.cpp
//      frontends\win32\controls.cpp frontends\win32\inspection_table.cpp frontends\win32\synth_form.cpp
//      /link /FORCE:UNRESOLVED user32.lib gdi32.lib comctl32.lib advapi32.lib shell32.lib ole32.lib winmm.lib
// (the unresolved names are parts of the player that these controls do not call here). Exit 0 pass, 1 a check failed, 2 ERROR.
#include "controls.h"
#include "inspection_table.h"
#include "synth_form_internal.h"
#include <commctrl.h>
#include <cstdio>
#include <string>
#include <vector>
#undef CreateCompatibleBitmap

namespace midibn { namespace win32 { namespace sfi { void register_drawn_class(); } } }
// (the player's own are in win32_platform.cpp, which would bring the whole platform with it)
namespace midibn { namespace win32 {
std::wstring utf8_to_wide(const std::string& t) { return std::wstring(t.begin(), t.end()); }
std::string wide_to_utf8(const std::wstring& t) { std::string o; for (wchar_t c : t) o += static_cast<char>(c); return o; }
} }
static bool g_refuse = false;
static int g_refused = 0, g_failed = 0;
HBITMAP WINAPI test_bitmap(HDC dc, int w, int h) { if (g_refuse) { ++g_refused; return nullptr; } return CreateCompatibleBitmap(dc, w, h); }
static void check(bool ok, const char* who, const char* what) { std::printf("%s %s: %s\n", ok ? "ok  " : "FAIL", who, what); if (!ok) ++g_failed; }

const COLORREF kOdd = RGB(255, 0, 255);
// The window painted over an odd colour, all of it or only `part`, and read back.
static bool picture(HWND h, const RECT* part, bool refuse, std::vector<DWORD>& px)
{
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = GetDC(h);
    HBRUSH odd = CreateSolidBrush(kOdd);
    FillRect(dc, &rc, odd);
    DeleteObject(odd);
    ValidateRect(h, nullptr);
    InvalidateRect(h, part, FALSE);
    g_refuse = refuse;
    UpdateWindow(h);
    g_refuse = false;
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = rc.right;
    info.bmiHeader.biHeight = -rc.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mem || !bmp) return false;
    HGDIOBJ old = SelectObject(mem, bmp);
    const bool ok = BitBlt(mem, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY) != 0;
    GdiFlush();
    px.assign(static_cast<DWORD*>(bits), static_cast<DWORD*>(bits) + rc.right * rc.bottom);
    for (DWORD& p : px) p &= 0xFFFFFF;
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(h, dc);
    return ok;
}
// Letters smoothed straight on a window round differently from letters smoothed in a picture (seen: one step of 255 at their edges)
static bool same(const std::vector<DWORD>& a, const std::vector<DWORD>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        for (int k = 0; k < 24; k += 8) { const int d = static_cast<int>(a[i] >> k & 255) - static_cast<int>(b[i] >> k & 255); if (d > 3 || d < -3) return false; }
    return true;
}
static size_t odd_pixels(const std::vector<DWORD>& px) { size_t n = 0; for (DWORD p : px) if (p == 0xFF00FF) ++n; return n; }

static bool try_control(const char* who, HWND h)
{
    if (!h) { std::printf("ERROR: %s could not be made\n", who); return false; }
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    const RECT part = { 17, 5, 60, 14 };
    for (int cache = 0; cache < 2; ++cache) {
        midibn::ui::set_paint_cache(cache != 0);
        std::vector<DWORD> with, without, with_part, without_part;
        if (!picture(h, nullptr, false, with) || !picture(h, &part, false, with_part)) return false;
        midibn::ui::paint_cache_release();
        g_refused = 0;
        if (!picture(h, nullptr, true, without) || !picture(h, &part, true, without_part)) return false;
        if (odd_pixels(with) || g_refused < 2) { std::printf("ERROR: %s: the usual painting left %u pixels, %d pictures refused\n", who, (unsigned)odd_pixels(with), g_refused); return false; }
        check(same(with, without), who, cache ? "same picture without memory (kept picture on)" : "same picture without memory");
        check(same(with_part, without_part), who, "the same when only a part is painted");
    }
    std::vector<DWORD> px;
    const DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int i = 0; i < 200; ++i) picture(h, nullptr, true, px);
    const DWORD after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    check(after <= before + 2, who, "200 such paintings leave no drawing objects behind");
    return true;
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    using namespace midibn;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    InitCommonControls();
    static ui::UiContext ctx;
    ctx.set_scale(100);
    ui::register_control_classes(inst);
    ui::register_inspection_table_class(inst);
    win32::sfi::register_drawn_class();
    HWND top = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 420, 320, nullptr, nullptr, inst, nullptr);
    if (!top) { std::puts("ERROR: no window"); return 2; }
    ShowWindow(top, SW_SHOWNOACTIVATE);
    HWND label = ui::create_label(top, 1, ui::LabelLeft, &ctx);
    SetWindowPos(label, nullptr, 0, 0, 200, 20, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowTextW(label, L"A label of the player");
    HWND box = CreateWindowExW(0, L"BUTTON", L"A tick box", WS_CHILD | BS_AUTOCHECKBOX, 0, 30, 200, 20, top, nullptr, inst, nullptr);
    ui::attach_scaled_button(box, &ctx);
    HWND table = ui::create_inspection_table(top, 2, &ctx);
    SetWindowPos(table, nullptr, 0, 60, 400, 120, SWP_NOZORDER | SWP_NOACTIVATE);
    app::InspectionTable t;
    t.add("Notes", "1,234");
    t.add("Tracks", "16");
    ui::inspection_table_set(table, t, "nothing", "x");
    static win32::sfi::DrawnCtl drawn;
    drawn.paint = [](HDC dc, const RECT& rc) { FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE)); Ellipse(dc, 2, 2, rc.right - 2, rc.bottom - 2); };
    HWND bar = CreateWindowExW(0, L"MidiBnSynthDrawn", L"", WS_CHILD, 0, 190, 200, 20, top, nullptr, inst, &drawn);
    if (!try_control("label", label) || !try_control("tick box", box) || !try_control("inspection table", table) || !try_control("synth window's level bar", bar)) return 2;
    std::printf("RESULT: %s (%d failed)\n", g_failed ? "FAIL" : "PASS", g_failed);
    return g_failed ? 1 : 0;
}
