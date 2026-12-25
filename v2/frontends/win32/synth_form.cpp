// the synth windows' form helpers (SynthForm, tooltips, the scrolling part, the drawn level bar and CLIP box, the event
// buffer controls), moved unchanged out of synth_page.cpp so the MIDIBottleneck Synth app can build them without the player's SynthUi.
#include "synth_form_internal.h"
#include "stay_in_back.h"   //

#include "controls.h"
#include "ui_common.h"
#include "choice_box.h"
#include "soundfont_drop.h"
#include "display_pacer.h"
#include "settings_file.h"
#include "midibn/app/extreme_values.h"
#include "midibn/app/ui_mappings.h"

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

#include "vlabels.h"   // last include (it redirects window calls for labels the window draws itself)

namespace midibn {
namespace win32 {
namespace sfi {
std::wstring widen(const std::string& s) { return synth_widen(s); }
ui::UiContext* g_test_ctx = nullptr;   // the player's interface context and main window, for synth_form_selftest_fit (synth_form_set_test_owner)
HWND g_test_main = nullptr;
bool g_forms_frozen = false;   // set_synth_forms_frozen

// test (--open-timing FILE, --open-no-animation; project decision of 12-17): each step of a synth window's opening, in ms since its start, and every WM_PAINT of the program's windows (posted or
// sent) from then on, appended to FILE. Windows' own open animation paints no WM_PAINT; --open-no-animation turns it off for the synth
// windows only (DWMWA_TRANSITIONS_FORCEDISABLED), so screen pictures with and without it tell the two apart. Off (empty) normally.
std::wstring g_open_timing_file;
bool g_open_no_animation = false;
bool g_window_labels = true;   // the Sonivox page's labels drawn by the window (--no-window-labels: separate controls, as before)
// project decision of 12-18). Where the screen-reader library (oleacc) and its helper calls are present (Windows 98 and later, or a Windows 95 that
// has the library) the labels are drawn and answered through it, as before. Where they are missing (Windows 95 as shipped) a screen
// reader cannot get the drawn labels' names, so the window draws them only while Windows says no screen reader is running
// (SPI_GETSCREENREADER: the flag a screen reader sets for the whole system). If Windows cannot answer, a reader counts as running:
// separate labels whenever unsure. A reader that starts while the window is open is noticed by WM_SETTINGCHANGE with
// SPI_SETSCREENREADER (sent when a reader sets the flag with SPIF_SENDCHANGE) or at the window's next activation (a reader that set it
// without telling); the page is then built again with separate labels (WM_APP + 2, the same rebuild as after "Reset all settings").
int g_reader_test = 0;        // test (--test-screen-reader on|late): 1 a reader counts as running; 2 none until a window draws, then one "starts"
bool g_no_msaa_test = false;  // test (--test-no-oleacc): decide as on a Windows 95 without oleacc (oleacc, where present, still answers)
namespace {
bool s_reader_late_fired = false;
HWND s_reader_rebuild_posted = nullptr;   // the form a rebuild was posted to (one rebuild per form)
int reader_running(const char** why)      // 1: a reader runs, or Windows cannot say; 0: Windows says none runs
{
    if (g_reader_test == 1) { *why = "a screen reader counts as running: --test-screen-reader"; return 1; }
    BOOL on = FALSE;   // (SystemParametersInfoA: on the proven Windows 95 import list; the value is a BOOL, no text)
    if (!::SystemParametersInfoA(SPI_GETSCREENREADER, 0, &on, 0)) { *why = "Windows could not say whether a screen reader runs (SPI_GETSCREENREADER failed), counted as running"; return 1; }
    *why = on ? "Windows says a screen reader runs (SPI_GETSCREENREADER on)" : "Windows says no screen reader runs (SPI_GETSCREENREADER off)";
    return on ? 1 : 0;
}
bool msaa_ok() { return !g_no_msaa_test && vl::oa::usable(); }
}
bool labels_drawn_choice(HWND form, std::string* note)
{
    note->clear();
    if (!g_window_labels) { *note = " (--no-window-labels)"; return false; }
    if (msaa_ok()) return true;
    const std::string lack = g_no_msaa_test ? std::string(" --test-no-oleacc") : vl::oa::missing();
    const char* why = "";
    const bool reader = reader_running(&why) != 0;
    *note = " (screen-reader calls missing:" + lack + "; " + why + ")";
    if (reader) return false;
    if (g_reader_test == 2 && !s_reader_late_fired && form) {   // test: a reader "starts" once the window is open (the real message path)
        s_reader_late_fired = true;
        g_reader_test = 1;
        // (Windows refuses to POST WM_SETTINGCHANGE, error 1159 "message sync only": the form posts a private message that sends it to itself)
        PostMessageW(form, WM_APP + 3, 0, 0);
    }
    return true;
}
void form_reader_check(HWND form, bool drawn, bool can_rebuild)
{
    if (!drawn || !can_rebuild || msaa_ok() || s_reader_rebuild_posted == form) return;
    const char* why = "";
    if (!reader_running(&why)) return;
    s_reader_rebuild_posted = form;
    open_mark((std::string("screen reader started while the window was open (") + why + "): building the page again with separate labels").c_str());
    PostMessageW(form, WM_APP + 2, 0, 0);
}
namespace {
LARGE_INTEGER s_open_t0 = {};
int s_open_paints = 0;
HHOOK s_open_get_hook = nullptr, s_open_call_hook = nullptr;
void open_paint_seen(HWND h, const char* how)
{
    if (s_open_paints >= 400) return;
    ++s_open_paints;
    wchar_t cls[48] = {};
    GetClassNameW(h, cls, 47);
    char line[128];
    std::snprintf(line, sizeof line, "WM_PAINT (%s) %ls %p", how, cls, static_cast<void*>(h));
    open_mark(line);
}
LRESULT CALLBACK open_get_hook(int code, WPARAM w, LPARAM l)
{
    const MSG* m = reinterpret_cast<const MSG*>(l);
    if (code >= 0 && w == PM_REMOVE && m && m->message == WM_PAINT) open_paint_seen(m->hwnd, "posted");
    return CallNextHookEx(s_open_get_hook, code, w, l);
}
LRESULT CALLBACK open_call_hook(int code, WPARAM w, LPARAM l)
{
    const CWPSTRUCT* m = reinterpret_cast<const CWPSTRUCT*>(l);
    if (code >= 0 && m && m->message == WM_PAINT) open_paint_seen(m->hwnd, "sent");
    return CallNextHookEx(s_open_call_hook, code, w, l);
}
int64_t s_cost[kCostCount] = {};
int s_cost_n[kCostCount] = {};
struct NamedCost { char name[40]; int64_t t; int n; };
NamedCost s_named[24] = {};
int s_named_n = 0;
} // namespace
void open_cost_named(const char* name, int64_t since, int count)
{
    if (!since) return;
    const int64_t d = open_cost_now() - since;
    for (int i = 0; i < s_named_n; i++)
        if (std::strcmp(s_named[i].name, name) == 0) { s_named[i].t += d; s_named[i].n += count; return; }
    if (s_named_n >= 24) return;
    NamedCost& e = s_named[s_named_n++];
    std::snprintf(e.name, sizeof e.name, "%s", name);
    e.t = d;
    e.n = count;
}
int64_t open_cost_now()
{
    if (g_open_timing_file.empty()) return 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}
void open_cost_add(int which, int64_t since)
{
    if (!since || which < 0 || which >= kCostCount) return;
    s_cost[which] += open_cost_now() - since;
    ++s_cost_n[which];
}
// test: "first idle", the first moment after "shown" with no paint waiting. Windows hands a thread its timer
// messages only when no WM_PAINT is pending, so this one-off timer set at "shown" fires once the window's first paints are all done
// (the paint marks above are taken when a paint starts, and later marks include the window's regular refreshes)
static void CALLBACK open_idle_timer(HWND, UINT, UINT_PTR id, DWORD)
{
    KillTimer(nullptr, id);
    open_mark("first idle");   // (a name ending in "shown" would set this timer again)
}
void open_mark(const char* step)
{
    if (g_open_timing_file.empty()) return;
    LARGE_INTEGER now, fq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&fq);
    const size_t sl = std::strlen(step);
    if (sl >= 5 && std::strcmp(step + sl - 5, "shown") == 0) {
        static const char* names[kCostCount] = { "CreateWindowExW", "WM_SETFONT", "text_need + widen", "tooltips (tip)", "drop-down lines" };
        for (int i = 0; i < kCostCount; i++) {
            char line[128];
            std::snprintf(line, sizeof line, "  sum %s: %.2f ms in %d calls", names[i], static_cast<double>(s_cost[i]) * 1000.0 / static_cast<double>(fq.QuadPart), s_cost_n[i]);
            if (FILE* fp = _wfopen(g_open_timing_file.c_str(), L"ab")) { std::fprintf(fp, "%s\r\n", line); std::fclose(fp); }
        }
        for (int i = 0; i < s_named_n; i++) {
            if (FILE* fp = _wfopen(g_open_timing_file.c_str(), L"ab")) {
                std::fprintf(fp, "  sum %s: %.2f ms in %d\r\n", s_named[i].name, static_cast<double>(s_named[i].t) * 1000.0 / static_cast<double>(fq.QuadPart), s_named[i].n);
                std::fclose(fp);
            }
        }
        SetTimer(nullptr, 0, USER_TIMER_MINIMUM, open_idle_timer);
    }
    if (std::strcmp(step, "start") == 0) {
        // test baseline: the same calls on a plain hidden window of no class of ours, before and after the paint hooks
        auto baseline = [&](const char* when) {
            HWND top = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 400, 400, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            LARGE_INTEGER a, b, c2;
            QueryPerformanceCounter(&a);
            for (int i = 0; i < 50; i++) CreateWindowExW(0, L"STATIC", L"Baseline text:", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, i * 4, 100, 18, top, nullptr, GetModuleHandleW(nullptr), nullptr);
            QueryPerformanceCounter(&b);
            HWND cb = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 200, 200, top, nullptr, GetModuleHandleW(nullptr), nullptr);
            for (int i = 0; i < 30; i++) SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"A line of a drop-down list"));
            QueryPerformanceCounter(&c2);
            LARGE_INTEGER d, e2, g;
            HWND cb2 = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 200, 200, top, nullptr, GetModuleHandleW(nullptr), nullptr);
            QueryPerformanceCounter(&d);
            SendMessageW(cb2, WM_SETREDRAW, FALSE, 0);
            for (int i = 0; i < 30; i++) SendMessageW(cb2, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"A line of a drop-down list"));
            SendMessageW(cb2, WM_SETREDRAW, TRUE, 0);
            QueryPerformanceCounter(&e2);
            HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            for (HWND ch = GetWindow(top, GW_CHILD); ch; ch = GetWindow(ch, GW_HWNDNEXT)) SendMessageW(ch, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            QueryPerformanceCounter(&g);
            LARGE_INTEGER h2;
            for (HWND ch = GetWindow(top, GW_CHILD); ch; ch = GetWindow(ch, GW_HWNDNEXT)) SendMessageW(ch, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            QueryPerformanceCounter(&h2);
            DestroyWindow(top);
            const double k = 1000.0 / static_cast<double>(fq.QuadPart);
            if (FILE* fp = _wfopen(g_open_timing_file.c_str(), L"ab")) {
                std::fprintf(fp, "  baseline %s: 50 STATIC %.2f ms, 1 COMBOBOX + 30 lines %.2f ms, 30 lines with redraw off %.2f ms, 52 WM_SETFONT redraw %.2f ms, no redraw %.2f ms\r\n", when,
                    static_cast<double>(b.QuadPart - a.QuadPart) * k, static_cast<double>(c2.QuadPart - b.QuadPart) * k,
                    static_cast<double>(e2.QuadPart - d.QuadPart) * k, static_cast<double>(g.QuadPart - e2.QuadPart) * k, static_cast<double>(h2.QuadPart - g.QuadPart) * k);
                std::fclose(fp);
            }
        };
        baseline("no hooks");
        for (int i = 0; i < kCostCount; i++) { s_cost[i] = 0; s_cost_n[i] = 0; }
        s_named_n = 0;
        s_open_paints = 0;
        if (!s_open_get_hook) s_open_get_hook = SetWindowsHookExW(WH_GETMESSAGE, open_get_hook, nullptr, GetCurrentThreadId());
        if (!s_open_call_hook) s_open_call_hook = SetWindowsHookExW(WH_CALLWNDPROC, open_call_hook, nullptr, GetCurrentThreadId());
        baseline("with paint hooks");
        QueryPerformanceCounter(&now);   // (the opening's time starts after the baselines)
        s_open_t0 = now;
    }
    const double ms = s_open_t0.QuadPart ? static_cast<double>(now.QuadPart - s_open_t0.QuadPart) * 1000.0 / static_cast<double>(fq.QuadPart) : 0.0;
    if (FILE* fp = _wfopen(g_open_timing_file.c_str(), L"ab")) { std::fprintf(fp, "%9.2f ms  %s\r\n", ms, step); std::fclose(fp); }
}
void open_before_show(HWND form)
{
    if (!g_open_no_animation || !form) return;
    no_transitions(form);
}
void no_transitions(HWND form)
{
    if (!form) return;
    wchar_t sys[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 16) return;
    HMODULE dwm = LoadLibraryW((std::wstring(sys, n) + L"\\dwmapi.dll").c_str());   // (the system folder only; none on XP)
    if (!dwm) return;
    typedef HRESULT (WINAPI* SetAttr)(HWND, DWORD, LPCVOID, DWORD);
    if (SetAttr set = reinterpret_cast<SetAttr>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) {
        const BOOL off = TRUE;
        set(form, 3 /* DWMWA_TRANSITIONS_FORCEDISABLED */, &off, sizeof off);
    }
    FreeLibrary(dwm);
}

// follow-up, "Reset all settings"): a rebuild destroys the window and makes a new one at the same place; the
// opening took 80-152 ms (measured, --open-timing) and Windows' window animations made the window vanish and fade back for about half a
// second (filmed). During a rebuild a still copy of what the screen showed at the old window's place stays there, above every window
// it was just below the old window), until the new window has painted. The copy is taken from the screen (BitBlt, every Windows version; no PrintWindow, which
// Windows 9x lacks); its window never takes the focus or a click and has no animation of its own.
namespace {
HWND s_cover = nullptr;
HBITMAP s_cover_bmp = nullptr;
// Waits for Windows' compositor's next pass (DwmFlush, dwmapi from the system folder; none on XP or 9x, and it returns at once when
// composition is off)
void compositor_flush()
{
    wchar_t sys[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 16) return;
    if (HMODULE dwm = LoadLibraryW((std::wstring(sys, n) + L"\\dwmapi.dll").c_str())) {
        typedef HRESULT (WINAPI* Flush)();
        if (Flush flush = reinterpret_cast<Flush>(GetProcAddress(dwm, "DwmFlush"))) flush();
        FreeLibrary(dwm);
    }
}
LRESULT CALLBACK cover_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (s_cover_bmp) {
            HDC mem = CreateCompatibleDC(dc);
            if (mem) {
                HGDIOBJ old = SelectObject(mem, s_cover_bmp);
                BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
                       mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
                SelectObject(mem, old);
                DeleteDC(mem);
            }
        }
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}
} // namespace
// Whether Windows' compositor is on (Vista and 7 with Aero; always on from Windows 8; never on XP or 9x)
bool composition_on()
{
    wchar_t sys[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 16) return false;
    BOOL on = FALSE;
    if (HMODULE dwm = LoadLibraryW((std::wstring(sys, n) + L"\\dwmapi.dll").c_str())) {
        typedef HRESULT (WINAPI* IsOn)(BOOL*);
        if (IsOn f = reinterpret_cast<IsOn>(GetProcAddress(dwm, "DwmIsCompositionEnabled"))) { if (f(&on) != S_OK) on = FALSE; }
        FreeLibrary(dwm);
    }
    return on != FALSE;
}
void rebuild_cover_show(HWND page)
{
    rebuild_cover_end();
    RECT r;
    if (!page || !GetWindowRect(page, &r) || r.right <= r.left || r.bottom <= r.top) return;
    const int cw = r.right - r.left, ch = r.bottom - r.top;
    // with the compositor on (Aero), the copy is not read from the screen. On Windows 7 with Aero the screen copy took
    // 200 ms to 2 s on the test machine and about one filmed picture per Reset showed the window empty inside. Instead the copy is a
    // window with the old window's own frame (the same style, title, icon and active look, so Windows draws the same glass frame for
    // it), and its inside is the old window's own picture (its client area, read from the window, not from the screen): filmed 1 odd
    // picture in 12 Resets (Windows 7, Aero on), 0.1 % from the window in the others. Without the compositor, the screen copy as before.
    bool framed = false;
#ifndef MIDIBN_WIN98_BUILD
    framed = composition_on() && !IsZoomed(page);
#endif
    RECT src_r = { 0, 0, cw, ch };
    if (framed && (!GetClientRect(page, &src_r) || src_r.right <= 0 || src_r.bottom <= 0)) return;
    const int bw = src_r.right, bh = src_r.bottom;
    HDC src = GetDC(framed ? page : nullptr);
    if (!src) return;
    HDC mem = CreateCompatibleDC(src);
    HBITMAP bmp = mem ? CreateCompatibleBitmap(src, bw, bh) : nullptr;
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, bw, bh, src, framed ? 0 : r.left, framed ? 0 : r.top, SRCCOPY);
        SelectObject(mem, old);
    }
    if (mem) DeleteDC(mem);
    ReleaseDC(framed ? page : nullptr, src);
    if (!bmp) return;
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = cover_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"MidibnRebuildCover";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        registered = RegisterClassW(&wc) != 0;
    }
#ifdef MIDIBN_WIN98_BUILD
    const DWORD ex = WS_EX_TOOLWINDOW;   // (WS_EX_NOACTIVATE is Windows 2000 and later; WS_DISABLED and MA_NOACTIVATE do it here)
#else
    const DWORD ex = WS_EX_TOOLWINDOW | 0x08000000L /* WS_EX_NOACTIVATE */;
#endif
    s_cover_bmp = bmp;
    // the copy is topmost. Below the old window (as first made) it was also below the new one, which open_page shows on
    // top before it is painted: its first painting (the grey background first, then each control in turn) reached the screen half
    // done in 1 of 12 filmed rebuilds, 13-20 ms after the new window appeared. Above everything, the copy shows the same picture
    // as the old window until the new one is painted (rebuild_cover_end).
    DWORD style = WS_POPUP | WS_DISABLED, exs = ex | WS_EX_TOPMOST;
    std::wstring title;
    if (framed) {
        style = (static_cast<DWORD>(GetWindowLongW(page, GWL_STYLE)) & ~static_cast<DWORD>(WS_VISIBLE | WS_MINIMIZE | WS_MAXIMIZE | WS_CHILD | WS_DISABLED)) | WS_DISABLED;
        exs = (static_cast<DWORD>(GetWindowLongW(page, GWL_EXSTYLE)) & ~static_cast<DWORD>(WS_EX_APPWINDOW | WS_EX_LAYERED | WS_EX_TOPMOST)) | 0x08000000L /* WS_EX_NOACTIVATE */ | WS_EX_TOPMOST;
        const int tn = GetWindowTextLengthW(page);
        if (tn > 0) { title.resize(static_cast<size_t>(tn) + 1); title.resize(static_cast<size_t>(GetWindowTextW(page, &title[0], tn + 1))); }
    }
    s_cover = CreateWindowExW(exs, L"MidibnRebuildCover", title.c_str(), style, r.left, r.top, cw, ch,
                              GetWindow(page, GW_OWNER), nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!s_cover) { DeleteObject(s_cover_bmp); s_cover_bmp = nullptr; return; }
#ifndef MIDIBN_WIN98_BUILD
    if (framed) {
        HICON small_icon = reinterpret_cast<HICON>(SendMessageW(page, WM_GETICON, ICON_SMALL, 0));
        HICON big_icon = reinterpret_cast<HICON>(SendMessageW(page, WM_GETICON, ICON_BIG, 0));
        if (!small_icon) small_icon = reinterpret_cast<HICON>(GetClassLongPtrW(page, GCLP_HICONSM));
        if (!big_icon) big_icon = reinterpret_cast<HICON>(GetClassLongPtrW(page, GCLP_HICON));
        if (small_icon) SendMessageW(s_cover, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small_icon));
        if (big_icon) SendMessageW(s_cover, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big_icon));
        // the old window's frame is drawn active or inactive: the copy's the same (never activated, it would be drawn inactive)
        WINDOWINFO wi;
        wi.cbSize = sizeof wi;
        const BOOL active = GetWindowInfo(page, &wi) && wi.dwWindowStatus == WS_ACTIVECAPTION;
        SendMessageW(s_cover, WM_NCACTIVATE, active, 0);
    }
#endif
    no_transitions(s_cover);
    // with the compositor the copy is shown fully transparent, painted, and made opaque in one step once the compositor has
    // its picture, so it is never on the screen before it has painted.
    typedef BOOL (WINAPI* SetAlpha)(HWND, COLORREF, BYTE, DWORD);
    SetAlpha set_alpha = nullptr;
    if (framed) {
        if (HMODULE user = GetModuleHandleW(L"user32.dll")) set_alpha = reinterpret_cast<SetAlpha>(GetProcAddress(user, "SetLayeredWindowAttributes"));
        if (set_alpha) {
            SetWindowLongW(s_cover, GWL_EXSTYLE, GetWindowLongW(s_cover, GWL_EXSTYLE) | 0x00080000L /* WS_EX_LAYERED */);
            set_alpha(s_cover, 0, 0, 2 /* LWA_ALPHA */);
        }
    }
    // SWP_DEFERERASE: without it, showing the copy made Windows erase the old window at once (logged: WM_NCPAINT and WM_ERASEBKGND to the
    // form), and its controls were not drawn again: the empty window filmed in 10 of 12 Resets (Windows 7, Aero on).
    SetWindowPos(s_cover, HWND_TOPMOST, r.left, r.top, cw, ch, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_DEFERERASE);   // (the same picture as the old window there)
    if (set_alpha) {
        UpdateWindow(s_cover);
        GdiFlush();
        compositor_flush();
        compositor_flush();   // (the first can return at the end of a pass that had begun before the painting)
        set_alpha(s_cover, 0, 255, 2 /* LWA_ALPHA */);
    }
    UpdateWindow(s_cover);
    // Windows' compositor (Vista and later) puts a newly shown window on the screen at its next pass: wait for that pass, or the old
    // window can go first and the place is empty for a frame (filmed once in 6 rebuilds without this wait)
    compositor_flush();
}
// without the compositor, puts the new window's finished picture into the still copy, which shows it in one step. The new
// window draws itself into a memory picture (PrintWindow: Windows XP and later, looked up at run time); outside the window's own shape
// (rounded corners) the copy keeps the screen's picture. False: not possible here, nothing changed.
static bool cover_takes_new_picture(HWND page)
{
    typedef BOOL (WINAPI* Print)(HWND, HDC, UINT);
    HMODULE user = GetModuleHandleW(L"user32.dll");
    Print print = user ? reinterpret_cast<Print>(GetProcAddress(user, "PrintWindow")) : nullptr;
    RECT cr, pr;
    if (!print || !s_cover || !s_cover_bmp || !page || !GetWindowRect(s_cover, &cr) || !GetWindowRect(page, &pr) || !EqualRect(&cr, &pr)) return false;
    const int w = pr.right - pr.left, h = pr.bottom - pr.top;
    bool ok = false;
    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    HDC from = CreateCompatibleDC(screen), to = CreateCompatibleDC(screen);
    HBITMAP bmp = from && to ? CreateCompatibleBitmap(screen, w, h) : nullptr;
    if (bmp) {
        HGDIOBJ old_from = SelectObject(from, bmp);
        if (print(page, from, 0)) {
            HGDIOBJ old_to = SelectObject(to, s_cover_bmp);
            HRGN shape = CreateRectRgn(0, 0, 0, 0);
            if (shape) {
                if (GetWindowRgn(page, shape) != ERROR) SelectClipRgn(to, shape);
                for (HWND o = GetTopWindow(nullptr); o && o != page; o = GetWindow(o, GW_HWNDNEXT)) {   // windows in front keep their picture
                    RECT wr;
                    if (o != s_cover && IsWindowVisible(o) && GetWindowRect(o, &wr)) ExcludeClipRect(to, wr.left - pr.left, wr.top - pr.top, wr.right - pr.left, wr.bottom - pr.top);
                }
                ok = BitBlt(to, 0, 0, w, h, from, 0, 0, SRCCOPY) != 0;
                SelectClipRgn(to, nullptr);
                DeleteObject(shape);
            }
            SelectObject(to, old_to);
        }
        SelectObject(from, old_from);
        DeleteObject(bmp);
    }
    if (from) DeleteDC(from);
    if (to) DeleteDC(to);
    ReleaseDC(nullptr, screen);
    if (ok) RedrawWindow(s_cover, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    return ok;
}
void rebuild_cover_end(HWND new_page)
{
    if (s_cover) {
        // the new window has been painted behind the copy; let the compositor take that picture up before the copy goes
        GdiFlush();
        compositor_flush();
        if (!composition_on()) {
            // without the compositor (Windows 7 without Aero, XP, 9x) the new window behind the copy could not draw on the
            // screen; when the copy went, it was erased and drawn again control by control: 2 to 4 blank or half-drawn pictures per
            // Reset (filmed, Windows 7 without Aero). The copy is taken away without repainting what was under it (the screen keeps
            // the copy's picture), then everything there draws itself over it without erasing first.
            RECT rc;
            const bool have_rc = GetWindowRect(s_cover, &rc) != 0;
            const bool new_shown = cover_takes_new_picture(new_page);
            SetWindowPos(s_cover, nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOREDRAW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            DestroyWindow(s_cover);
            s_cover = nullptr;
            if (new_shown) {
                // The screen already shows the new window as it drew itself a moment ago, so it is not drawn again: a redraw for "every
                // window" (null) makes each one erase first (logged on Windows 7: that was the blank picture), and one of this window alone
                // fills the background over its buttons and lists before they draw (filmed). The windows in front of it do draw again, in
                // case they changed under the copy, and this window's part under them too (a see-through one shows it).
                RedrawWindow(new_page, nullptr, nullptr, RDW_VALIDATE | RDW_ALLCHILDREN | RDW_NOERASE | RDW_NOFRAME);
                for (HWND w = GetTopWindow(nullptr); w && w != new_page; w = GetWindow(w, GW_HWNDNEXT)) {
                    RECT wr, both;
                    if (!IsWindowVisible(w) || !GetWindowRect(w, &wr) || !IntersectRect(&both, &wr, &rc)) continue;
                    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
                    MapWindowPoints(nullptr, new_page, reinterpret_cast<POINT*>(&both), 2);
                    RedrawWindow(new_page, &both, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
                }
            } else if (have_rc) {
                RedrawWindow(nullptr, &rc, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
            }
        } else {
            DestroyWindow(s_cover);
            s_cover = nullptr;
        }
    }
    if (s_cover_bmp) { DeleteObject(s_cover_bmp); s_cover_bmp = nullptr; }
}
} // namespace sfi
using namespace sfi;

void set_synth_forms_frozen(bool frozen) { g_forms_frozen = frozen; }

void synth_form_set_test_owner(ui::UiContext* ctx, HWND main) { g_test_ctx = ctx; g_test_main = main; }

std::wstring synth_widen(const std::string& s)
{
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

// ------------------------------------------------------------------------------------------------ a small form

HWND SynthForm::make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int* id_out, DWORD ex)
{
    const int id = next_id++;
    if (id_out) *id_out = id;
    // no text of these windows marks an access key with "&", but a sound bank's or soundfont's file name may hold one
    // ("R&B.sf2" was shown and read out as "RB.sf2")
    if (::lstrcmpiW(cls, L"STATIC") == 0 && vl::text_style(style)) style |= SS_NOPREFIX;
    const bool measured = letters_grow();
    const int rx = px(x) + (measured ? shift_for(x, y, h) : 0);
    int64_t t0 = open_cost_now();   // test sums; 0 and no cost when --open-timing is off)
    HWND c = (vlabels && ((view && host() == view) || (vlabel_make && vlabel_host && host() == vlabel_host))   // the FM tab pages)
              && ex == 0 && ::lstrcmpiW(cls, L"STATIC") == 0 && vl::text_style(style))
        ? vl::make(host(), text, style, rx, px(y), px(w), px(h), ctx->ui_font())   // drawn by the window (no control)
        : CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, rx, px(y), px(w), px(h), host(), reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (t0) {
        char n[40];
        std::snprintf(n, sizeof n, "create %ls", cls);
        open_cost_named(n, t0);
    }
    open_cost_add(kCostCreate, t0);
    t0 = open_cost_now();
    // opening time): while the form is still hidden (being built) no redraw is asked for; the control is drawn
    // whole when the form is shown, so the picture is the same (measured on this PC: 52 WM_SETFONT about 5-11 ms without, 8-19 ms with)
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_font()), IsWindowVisible(host()) ? TRUE : FALSE);
    open_cost_add(kCostFont, t0);
    if (measured && c && text && *text && h <= (_wcsicmp(cls, L"BUTTON") == 0 ? 30 : 24)) {   // one-line text controls only (paragraphs keep their width)
        t0 = open_cost_now();
        const int need = text_need(c);
        if (need > px(w)) {
            widened.push_back({ c, y, h, x + w, need - px(w), shift_group });
            SetWindowPos(c, nullptr, 0, 0, need, px(h), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        open_cost_add(kCostNeed, t0);
    }
    return c;
}

int SynthForm::shift_for(int x, int y, int h) const
{
    int shift = 0;
    const int hh = std::min(h, 24);   // (a drop-down list's height is its open list; only its closed row counts)
    for (const Widened& e : widened)
        if (IsWindow(e.c) && GetParent(e.c) == host() && e.right <= x && e.right > shift_floor && e.group == shift_group && e.y < y + hh && y < e.y + std::min(e.h, 24)) shift += e.extra;
    return shift;
}

// below 100 % the letters do not shrink as far as their controls, with the pixel font (50 %) or without it (the Synth app at
// 50 %, both programs at 75 %): "Built-in sounds", "Open soundfont..." and "Windows' own gm.dls" were cut in the Synth app at 50 %
bool SynthForm::letters_grow() const { return ctx && (ctx->scale_percent() < 100 || ui::pixel_font_on(ctx->scale_percent())); }
// in the normal font a button under 15 pixels cuts the tails of "p" and "g" (the Synth app at 50 %); in the pixel font one under 13
// cuts the tops of its letters ("Reset", "Apply" and "ADVANCED" in the Player at 50 %)
int SynthForm::button_height(int h) const { return letters_grow() ? std::max(px(h), (ui::pixel_font_on(ctx->scale_percent()) ? 13 : 15) * ctx->dpi() / 96) : px(h); }

int SynthForm::text_need(HWND c) const
{
    if (!c || !ctx || !letters_grow()) return 0;
    wchar_t cls[16] = {}, text[160] = {};
    GetClassNameW(c, cls, 15);
    GetWindowTextW(c, text, 159);
    if (!text[0] || wcschr(text, L'\n')) return 0;
    const LONG style = GetWindowLongW(c, GWL_STYLE);
    if (_wcsicmp(cls, L"BUTTON") == 0) {
        const LONG type = style & BS_TYPEMASK;
        if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) return ctx->text_width(text) + 2 * ctx->button_padding() + px(4);
        if (type == BS_CHECKBOX || type == BS_AUTOCHECKBOX || type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON || type == BS_3STATE || type == BS_AUTO3STATE)
            return ctx->text_width(text) + ctx->check_box_space() + px(12);   // (Windows' square and gap are wider than 22 canonical px at 50 %)
        return 0;
    }
    if (_wcsicmp(cls, L"STATIC") == 0) {
        const LONG type = style & SS_TYPEMASK;
        if (type == SS_LEFT || type == SS_CENTER || type == SS_RIGHT || type == SS_LEFTNOWORDWRAP) return ctx->text_width(text) + px(8);   // a visible gap before the control that follows
    }
    return 0;
}

HWND SynthForm::button(const wchar_t* text, int x, int y, int w, std::function<void()> fn, int h)
{
    int id;
    HWND b = make(L"BUTTON", text, WS_TABSTOP | BS_PUSHBUTTON, x, y, w, h, &id);
    if (b && button_height(h) > px(h)) {
        RECT r;
        GetWindowRect(b, &r);
        MapWindowPoints(nullptr, host(), reinterpret_cast<POINT*>(&r), 2);
        // in the pixel font the extra pixels go above and below, so that the button stays in line with its row and off the text under it
        const int up = ui::pixel_font_on(ctx->scale_percent()) ? (button_height(h) - px(h) + 1) / 2 : 0;
        SetWindowPos(b, nullptr, r.left, r.top - up, std::max(px(w), text_need(b)), button_height(h), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    on_command[id] = [fn](int code) { if (code == BN_CLICKED) fn(); };
    return b;
}

HWND SynthForm::check(const wchar_t* text, int x, int y, int w, bool on, std::function<void(bool)> fn)
{
    int id;
    HWND b = make(L"BUTTON", text, WS_TABSTOP | BS_AUTOCHECKBOX, x, y, w, 20, &id);
    // "At 50% scale, the some elements within both synth windows are clipped."): a tick with no text of its own
    // (the Wait limit's and Lateness limit's, captioned by a label beside it) is as wide as Windows' square and the gap a ticked text gets,
    // and the row's later controls move by as much. At 50 % its 9 px cut the square's right edge and the caption touched it. 30 design
    // units (15 px at 50 %) put the caption where Windows puts a tick's own text: measured on "Keep each audio block on time", its text
    // starts 16 px right of the tick's left edge, as the Lateness caption now does (check_box_space() + px(8) put it 6 px further right).
    if (b && (!text || !*text) && letters_grow()) {
        const int need = px(30);
        if (need > px(w)) {
            widened.push_back({ b, y, 20, x + w, need - px(w), shift_group });
            SetWindowPos(b, nullptr, 0, 0, need, px(20), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (ctx->scale_percent() > 100) ui::attach_scaled_button(b, ctx);   // its square stayed at the 100 % size; at 100 % and below as Windows draws it
    SendMessageW(b, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    on_command[id] = [fn, b](int code) { if (code == BN_CLICKED) fn(SendMessageW(b, BM_GETCHECK, 0, 0) == BST_CHECKED); };
    return b;
}

HWND SynthForm::combo(const std::vector<std::wstring>& items, int selected, int x, int y, int w, std::function<void(int)> fn)
{
    int id;
    // the closed box shows the chosen line without " (default)", the open list with it (ui::choice_box_install / _notify)
    HWND b = make(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, x, y, w, 200, &id);
    const int64_t t0 = open_cost_now();
    ui::choice_box_install(b);
    open_cost_named("combo install", t0);
    const int64_t t1 = open_cost_now();
    // opening time): the lines go in with redraw off, then the box is drawn once (measured on this PC: 30 lines
    // 161-275 ms with redraw, 41-72 ms without, on a plain window of no class of ours)
    if (items.size() > 1) SendMessageW(b, WM_SETREDRAW, FALSE, 0);
    for (const std::wstring& s : items) SendMessageW(b, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
    if (items.size() > 1) {
        SendMessageW(b, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(b, nullptr, TRUE);
    }
    open_cost_named("combo lines (n = lines)", t1, static_cast<int>(items.size()));
    const int64_t t2 = open_cost_now();
    SendMessageW(b, CB_SETCURSEL, static_cast<WPARAM>(selected), 0);
    open_cost_named("combo select", t2);
    open_cost_add(kCostComboFill, t0);
    // the closed box fits its longest choice. "At 50% scale, the some elements within both synth
    // windows are clipped."): measured with " (default)" too, because while the list is open Windows draws the chosen line in the box with
    // its mark (choice_box_notify puts the full lines in on CBN_DROPDOWN), and at 50 % the FM boxes cut it ("44,100 Hz (de", "Low pass
    // (defau", "Off (every operator) (d"). The closed box still shows the plain label; only the pixel-font scales are measured here.
    if (letters_grow()) {
        int widest = 0;
        for (const std::wstring& s : items) widest = std::max(widest, ctx->text_width(s));
        const int need = widest + GetSystemMetrics(SM_CXVSCROLL) + px(10);
        if (need > px(w)) {
            widened.push_back({ b, y, 24, x + w, need - px(w), shift_group });
            RECT r;
            GetWindowRect(b, &r);
            SetWindowPos(b, nullptr, 0, 0, need, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    on_command[id] = [fn, b](int code) { const bool chosen = ui::combo_is_choice(b, code); ui::choice_box_notify(b, code); if (chosen) fn(static_cast<int>(SendMessageW(b, CB_GETCURSEL, 0, 0))); };
    return b;
}

HWND SynthForm::slider(int lo, int hi, int value, int x, int y, int w, std::function<void(int)> fn)
{
    int id;
    HWND t = make(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_HORZ | TBS_AUTOTICKS | TBS_TOOLTIPS, x, y, w, 30, &id);
    SendMessageW(t, TBM_SETRANGE, TRUE, MAKELPARAM(lo, hi));
    SendMessageW(t, TBM_SETTICFREQ, (hi - lo) / 10, 0);
    SendMessageW(t, TBM_SETPOS, TRUE, value);
    on_scroll[id] = [fn, t]() { fn(static_cast<int>(SendMessageW(t, TBM_GETPOS, 0, 0))); };
    return t;
}

HWND SynthForm::scrub(int64_t value, int64_t lo, int64_t hi, int x, int y, int w, int h, bool log_scrub, std::function<void(int64_t)> fn,
                      std::function<ui::CommonList()> common, std::function<std::wstring(int64_t)> to_text,
                      std::function<bool(const std::wstring&, int64_t&)> from_text)
{
    static const format::NumberCulture culture;
    std::function<int64_t(int64_t, int64_t)> mapper;
    if (log_scrub) mapper = [lo, hi](int64_t start, int64_t pixels) { return static_cast<int64_t>(app::log_scrub_value(static_cast<int>(start), pixels, static_cast<int>(lo), static_cast<int>(std::min<int64_t>(hi, INT_MAX)))); };
    const int id = next_id++;
    HWND c = ui::create_scrub_field(host(), id, ctx, &culture, mapper);
    MoveWindow(c, px(x) + (letters_grow() ? shift_for(x, y, h) : 0), px(y) - ui::scrub_field_lift(c, px(h)), px(w), px(h), TRUE);   //
    app::NumericFieldView v;
    v.value = value; v.minimum = lo; v.maximum = hi; v.increment = 1;
    v.coarse_units = 1; v.coarse_pixels = 2; v.fine_units = 1; v.fine_pixels = 4;
    v.scrub = log_scrub ? app::ScrubKind::Queue : app::ScrubKind::None;
    ui::scrub_field_apply(c, v);
    if (to_text) ui::scrub_field_set_text(c, to_text, from_text);
    if (common) ui::scrub_field_set_common(c, common);
    scrubs.insert(c);
    on_field[id] = std::move(fn);
    return c;
}

HWND SynthForm::ms_box(std::function<int()> current, int lo, int hi, int def, int advanced_below, int x, int y, int w, std::function<bool(int)> apply,
                       std::vector<std::pair<int, const char*>> names)
{
    // `seen` is the setting as last read, `last` the value last given to apply(): under the advanced floor the two differ on
    // purpose (the box keeps what was typed, the setting holds the floor).
    struct State { HWND field = nullptr; int seen = 0, last = 0; bool failed = false; std::function<int()> current; std::function<bool(int)> apply; };
    auto s = std::make_shared<State>();
    const int value = current();
    s->seen = s->last = value;
    s->current = std::move(current);
    s->apply = std::move(apply);
    const auto run = [s](int64_t v) {
        const int ms = static_cast<int>(v), now = s->current();
        // a drag that came back to where it started restarts nothing; a value the output failed on is tried again
        if (!s->failed && (ms == now || (ms == s->last && now == s->seen))) return;
        s->failed = !s->apply(ms);
        s->last = ms;
        s->seen = s->current();
    };
    s->field = scrub(value, lo, hi, x, y, w, 22, hi - lo > 200,
        [s, run](int64_t v) { if (!ui::scrub_field_scrubbing(s->field)) run(v); },
        [s, lo, hi, def, advanced_below, names] {
            ui::CommonList l;
            const int64_t now = ui::scrub_field_value(s->field);
            l.entries = app::common_values(app::CommonBox::SoundBufferMs, lo, hi, def, now);
            for (const auto& n : names) {   // a named value is in the list even where the common values have none
                if (n.first < lo || n.first > hi) continue;
                auto it = l.entries.begin();
                while (it != l.entries.end() && it->value < n.first) ++it;
                if (it == l.entries.end() || it->value != n.first) {
                    app::CommonEntry e;
                    e.value = n.first;
                    e.is_default = n.first == def;
                    l.entries.insert(it, e);
                }
            }
            for (app::CommonEntry& e : l.entries) {
                std::string name;
                for (const auto& n : names) if (n.first == e.value) name = std::string(", ") + n.second;
                e.label = std::to_string(e.value) + " ms" + name + (e.value < advanced_below ? " (advanced)" : "") + (e.is_default ? " (default)" : "")
                    + (e.is_current && name.empty() ? " (current)" : "");
            }
            l.selected = app::common_index_of(l.entries, now);
            return l;
        },
        [](int64_t v) { return std::to_wstring(v) + L" ms"; },
        [](const std::wstring& t, int64_t& v) {   // "40" or "40 ms"
            std::wstring a;
            for (wchar_t c : t) if (c != L' ') a += static_cast<wchar_t>(towlower(c));
            if (a.size() > 2 && a.compare(a.size() - 2, 2, L"ms") == 0) a.resize(a.size() - 2);
            if (a.empty() || a.size() > 6) return false;
            for (wchar_t c : a) if (c < L'0' || c > L'9') return false;
            v = std::stoll(a);
            return true;
        });
    ui::scrub_field_set_drag_end(s->field, [s, run] { run(ui::scrub_field_value(s->field)); });
    // A scrub field clips its siblings (the main window needs that); in a synth page's group box, which is made first and so lies above
    // it, that left the box nothing to paint in. Without the style it paints over the group box, as the page's other controls do.
    SetWindowLongW(s->field, GWL_STYLE, GetWindowLongW(s->field, GWL_STYLE) & ~WS_CLIPSIBLINGS);
    follows.push_back([s, advanced_below] {   // the setting changed from outside (Reset all settings, ADVANCED): show it
        if (!IsWindow(s->field)) return;
        const int now = s->current();
        if (now == s->seen) return;
        const bool typing = (GetWindowLongW(s->field, GWL_STYLE) & ES_READONLY) == 0;
        if (typing || ui::scrub_field_scrubbing(s->field)) return;
        const bool held = advanced_below > 0 && now == advanced_below && ui::scrub_field_value(s->field) < advanced_below;
        if (!held) { ui::scrub_field_set_value(s->field, now); s->last = now; }
        s->seen = now;
        s->failed = false;
    });
    return s->field;
}

// ------------------------------------------------------------------------------------------------ tooltips
// One tooltip window per form. Each described window has a rect tool on its parent (covers the place, so a greyed control and a label
// show the text too); a control that takes the mouse itself also has a tool of its own. The text shows after 500 ms and for 30 s.

namespace sfi {

TOOLINFOW tip_tool(HWND owner, UINT_PTR id, UINT flags, const wchar_t* text)
{
    TOOLINFOW ti = {};
    ti.cbSize = TTTOOLINFOW_V1_SIZE;
    ti.uFlags = flags;
    ti.hwnd = owner;
    ti.uId = id;
    ti.lpszText = const_cast<wchar_t*>(text);
    return ti;
}

RECT tip_rect(HWND c)
{
    RECT r = { 0, 0, 0, 0 };
    HWND parent = GetParent(c);
    if (!parent || !(GetWindowLongW(c, GWL_STYLE) & WS_VISIBLE)) return r;
    GetWindowRect(c, &r);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

} // namespace

void SynthForm::tip(HWND control, const std::wstring& text, HWND label)
{
    if (!control || !hwnd) return;
    struct CostScope { int64_t t0 = open_cost_now(); ~CostScope() { open_cost_add(kCostTip, t0); } } cost_scope;   // test
    if (!tips) {
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!tips) return;
        ui::set_hover_tip_delays(tips);
        SendMessageW(tips, TTM_SETMAXTIPWIDTH, 0, px(420));
    }
    HWND targets[2] = { control, label };
    for (HWND t : targets) {
        if (!t) continue;
        auto it = tip_texts.find(t);
        if (it != tip_texts.end()) {   // again: only the text changes
            it->second.text = text;
            TOOLINFOW own = tip_tool(GetParent(t), reinterpret_cast<UINT_PTR>(t), TTF_IDISHWND | TTF_SUBCLASS, text.c_str());
            SendMessageW(tips, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&own));
            TOOLINFOW rc = tip_tool(GetParent(t), it->second.rect_id, TTF_SUBCLASS, text.c_str());
            SendMessageW(tips, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&rc));
            continue;
        }
        Tip& e = tip_texts[t];
        e.text = text;
        e.rect_id = next_tip_id++;
        wchar_t cls[16] = {};
        GetClassNameW(t, cls, 16);
        if (lstrcmpiW(cls, L"STATIC") != 0) {   // a static label passes the mouse to its parent: the rect tool covers it
            TOOLINFOW own = tip_tool(GetParent(t), reinterpret_cast<UINT_PTR>(t), TTF_IDISHWND | TTF_SUBCLASS, text.c_str());
            SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&own));
        }
        TOOLINFOW rc = tip_tool(GetParent(t), e.rect_id, TTF_SUBCLASS, text.c_str());
        rc.rect = tip_rect(t);
        SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&rc));
    }
}

void synth_form_update_tips(SynthForm& f)
{
    if (!f.tips) return;
    for (auto& kv : f.tip_texts) {
        TOOLINFOW rc = tip_tool(GetParent(kv.first), kv.second.rect_id, TTF_SUBCLASS, nullptr);
        rc.rect = tip_rect(kv.first);
        SendMessageW(f.tips, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&rc));
    }
}

namespace sfi {


void close_form(SynthForm* f)
{
    if (!f) return;
    if (f->on_close) f->on_close();
}

// The scrub-or-type field's face is the drop-down's; its text colour comes from `colors` (warnings) while it is enabled.
LRESULT scrub_colors(SynthForm& f, HWND c, HDC dc)
{
    const bool enabled = IsWindowEnabled(c) != FALSE;
    auto it = f.colors.find(c);
    SetTextColor(dc, enabled ? (it != f.colors.end() ? it->second : GetSysColor(COLOR_WINDOWTEXT)) : f.ctx->disabled_text_color());
    SetBkColor(dc, ui::scrub_field_back_color(enabled));
    return reinterpret_cast<LRESULT>(ui::scrub_field_back_brush(enabled));
}

// tick boxes without words of their own that were given a name for screen readers; taken off before the window goes (the
// name is kept by Windows under the window's number, which may be given out again)
std::set<HWND> g_named_ticks;
void name_tick(HWND tick, const std::wstring& name) { if (tick) { ui::set_screen_reader_name(tick, name); g_named_ticks.insert(tick); } }
void unname_ticks(HWND page)
{
    for (auto it = g_named_ticks.begin(); it != g_named_ticks.end();) {
        if (!IsWindow(*it)) { it = g_named_ticks.erase(it); continue; }
        if (!IsChild(page, *it)) { ++it; continue; }
        ui::set_screen_reader_name(*it, L"");
        it = g_named_ticks.erase(it);
    }
}
const wchar_t kFocusProp[] = L"MidiBnFocusBack";   // the control that had the focus when the form stopped being the active window
LRESULT CALLBACK form_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    SynthForm* f = reinterpret_cast<SynthForm*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        break;
    case WM_COMMAND:
        if (f) {
            auto it = f->on_command.find(LOWORD(w));
            if (it != f->on_command.end()) it->second(HIWORD(w));
            else if (LOWORD(w) == IDCANCEL || LOWORD(w) == IDOK) close_form(f);
        }
        return 0;
    case WM_DROPFILES:   //
        if (f && f->on_soundfont) {
            const HDROP drop = reinterpret_cast<HDROP>(w);
            const HWND player = ui::process_main_window();
            const std::vector<std::wstring> files = dropped_files(drop);
            const int which = IsWindowEnabled(h) ? soundfont_of_drop(files, f->soundfont_types(), player && player != h) : -1;   // (not while its own file or question box is open)
            if (which == kDropToPlayer && IsWindowEnabled(player)) return SendMessageW(player, WM_DROPFILES, w, l);   // the main window ends the drop
            DragFinish(drop);
            if (which >= 0) f->on_soundfont(files[static_cast<size_t>(which)]);
        }
        return 0;
    case ui::WM_MIDIBN_FIELD:   // a scrub-or-type field changed its value
        if (f) {
            auto it = f->on_field.find(static_cast<int>(w));
            if (it != f->on_field.end()) it->second(*reinterpret_cast<int64_t*>(l));
        }
        return 0;
    case WM_HSCROLL:
        if (f) {
            auto it = f->on_scroll.find(GetDlgCtrlID(reinterpret_cast<HWND>(l)));
            if (it != f->on_scroll.end()) it->second();
        }
        return 0;
    case WM_TIMER:
        if (f && f->on_timer && !g_forms_frozen) f->on_timer();
        return 0;
    case WM_CTLCOLORSTATIC:
        if (f && f->scrubs.count(reinterpret_cast<HWND>(l))) return scrub_colors(*f, reinterpret_cast<HWND>(l), reinterpret_cast<HDC>(w));   //
        if (f) {
            auto it = f->colors.find(reinterpret_cast<HWND>(l));
            if (it != f->colors.end()) {
                HDC dc = reinterpret_cast<HDC>(w);
                SetTextColor(dc, it->second);
                SetBkMode(dc, TRANSPARENT);
                return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
            }
        }
        break;
    case WM_CTLCOLOREDIT:   // a typed number box whose value is extreme (the event buffer size at 1 or 2) has orange text; the box keeps its fill
        if (f && f->scrubs.count(reinterpret_cast<HWND>(l))) return scrub_colors(*f, reinterpret_cast<HWND>(l), reinterpret_cast<HDC>(w));   //
        if (f) {
            auto it = f->colors.find(reinterpret_cast<HWND>(l));
            if (it != f->colors.end()) {
                HDC dc = reinterpret_cast<HDC>(w);
                SetTextColor(dc, it->second);
                SetBkColor(dc, GetSysColor(COLOR_WINDOW));
                return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
            }
        }
        break;
    case WM_MEASUREITEM:
        if (f) {
            MEASUREITEMSTRUCT* mi = reinterpret_cast<MEASUREITEMSTRUCT*>(l);
            mi->itemHeight = static_cast<UINT>(f->ctx->font_height() + f->px(4));
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        if (f) {
            DRAWITEMSTRUCT* di = reinterpret_cast<DRAWITEMSTRUCT*>(l);
            auto it = f->on_draw.find(static_cast<int>(di->CtlID));
            if (it != f->on_draw.end()) { it->second(di); return TRUE; }
        }
        break;
    case WM_NOTIFY:
        if (f && f->on_notify) f->on_notify(reinterpret_cast<NMHDR*>(l));
        return 0;
    case WM_GETOBJECT:   // a form that holds drawn labels itself (the FM window) lists them for screen readers, as the Sonivox view does
        if (f && f->vlabels && f->vlabel_host == h && static_cast<LONG>(l) == static_cast<LONG>(OBJID_CLIENT)) { if (const LRESULT r = vl::acc::answer(h, w)) return r; }
        if (f && f->vlabels && f->vlabel_host == h && static_cast<LONG>(l) == -25 /* UiaRootObjectId */) { if (const LRESULT r = vl::acc::answer_uia(h, w, l)) return r; }
        break;
    case WM_DESTROY:   // as the Sonivox view: the names given are taken off; UI Automation lets go
        unname_ticks(h);   // (before the children go: the scrolling part's too)
        if (f && f->vlabel_host == h) { vl::acc::clear_names(h); vl::acc::answer_uia(h, 0, 0); }
        break;
    case WM_NCDESTROY:   // the labels this form held go with it
        RemovePropW(h, kFocusProp);
        vl::release(h);
        break;
    case WM_PAINT:
        if (f && f->on_paint) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            f->on_paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        break;
    case WM_MOUSEWHEEL:   // a wheel turn over the pinned bottom rows (or with the focus there) scrolls the content too
        if (f && f->view && f->scroll_range > 0) { SendMessageW(f->view, m, w, l); return 0; }
        break;
    case WM_SIZE:   // a resizable form places its controls itself
        if (f && f->on_layout && w != SIZE_MINIMIZED) f->on_layout();
        break;
    case WM_GETMINMAXINFO:   // the smallest window size
        if (f && f->min_w > 0) {
            MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(l);
            mm->ptMinTrackSize.x = f->min_w;
            mm->ptMinTrackSize.y = f->min_h;
            return 0;
        }
        break;
    case WM_EXITSIZEMOVE:   // moved to another screen: fit that screen's height
        if (f && f->on_moved) f->on_moved();   //
        if (f && !f->on_layout && f->view && MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != f->fit_monitor) synth_form_fit_screen(*f, f->fit_width, f->fit_height, f->fit_footer);
        break;
    case WM_DISPLAYCHANGE:   // the screen or its taskbar changed
        if (f && f->on_screen) f->on_screen();   //
        else if (f && f->on_layout) f->on_layout();
        else if (f && f->view) synth_form_fit_screen(*f, f->fit_width, f->fit_height, f->fit_footer);
        break;
    case WM_SETTINGCHANGE:
        if (f && f->on_screen && w == SPI_SETWORKAREA) f->on_screen();
        else if (f && f->on_layout && w == SPI_SETWORKAREA) f->on_layout();
        else if (f && f->view && w == SPI_SETWORKAREA) synth_form_fit_screen(*f, f->fit_width, f->fit_height, f->fit_footer);
        if (f && w == SPI_SETSCREENREADER) form_reader_check(h, f->vlabels, static_cast<bool>(f->on_rebuild_page));   //
        break;
    case WM_ACTIVATE:   // a reader that set the flag without telling the windows is noticed when this window is next activated
        if (f && LOWORD(w) != WA_INACTIVE) form_reader_check(h, f->vlabels, static_cast<bool>(f->on_rebuild_page));
        // the control in use is kept while another window is in front, as a dialog does. Windows gives the focus to the form
        // itself when it comes back (WM_SETFOCUS below); without this the keys did nothing and Tab began again at the first control.
        if (f && LOWORD(w) == WA_INACTIVE) { const HWND k = GetFocus(); if (k && IsChild(h, k)) SetPropW(h, kFocusProp, k); }
        break;
    case WM_SETFOCUS:
        if (const HWND k = static_cast<HWND>(RemovePropW(h, kFocusProp))) {   // (once per return: the form may be given the focus on purpose)
            if (IsChild(h, k) && IsWindowVisible(k) && IsWindowEnabled(k)) { SetFocus(k); return 0; }
        }
        break;
    case WM_CLOSE:
        close_form(f);
        return 0;
    case WM_APP + 1:   // the synth page asked to be closed (posted, so it is not destroyed inside its own handler)
        if (f && f->on_close_page) { const std::function<void()> fn = f->on_close_page; fn(); }   // (a copy: the call destroys the form)
        return 0;
    case WM_APP + 3:   // test (--test-screen-reader late): "a screen reader started": the same message a reader's flag change sends
        SendMessageW(h, WM_SETTINGCHANGE, SPI_SETSCREENREADER, 0);
        return 0;
    case WM_APP + 2:   // "Reset all settings" is done: build the page again so every box shows its starting value
        if (s_reader_rebuild_posted == h) s_reader_rebuild_posted = nullptr;   // (the window number may be given out again)
        if (f && f->on_rebuild_page) { const std::function<void(HWND)> fn = f->on_rebuild_page; fn(h); }
        return 0;
    }
    if (f && f->on_pace && m == ui::DisplayPacer::message()) {   // one display refresh
        if (g_forms_frozen) { ui::DisplayPacer::instance().finished(static_cast<int>(w)); return 0; }   // closing
        f->on_pace(w);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void register_form_class()
{
    static bool registered = false;
    if (registered) return;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = form_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"MidiBnSynthForm";
    RegisterClassW(&wc);
    registered = true;
}

// Creates the form's window beside its owner, inside the owner's monitor.
bool g_form_start_set = false;
int g_form_start_x = 0, g_form_start_y = 0;

// where a new window goes. Fills the anchor rectangle and its monitor; always valid.
static bool window_rect_on_screen(HWND h, RECT& o)
{
    if (!h || !IsWindow(h)) return false;
    if (IsIconic(h)) {
        WINDOWPLACEMENT wp = { sizeof(wp) };
        if (!GetWindowPlacement(h, &wp)) return false;
        o = wp.rcNormalPosition;
        return true;
    }
    return GetWindowRect(h, &o) != 0;
}
void form_anchor(HWND owner, RECT& o, HMONITOR& mon)
{
    if (window_rect_on_screen(owner, o) || window_rect_on_screen(g_test_main, o) || window_rect_on_screen(ui::process_main_window(), o)) {
        mon = MonitorFromRect(&o, MONITOR_DEFAULTTONEAREST);
        return;
    }
    POINT pt = { 0, 0 };
    if (g_form_start_set) { pt.x = g_form_start_x; pt.y = g_form_start_y; }
    else GetCursorPos(&pt);
    o.left = o.right = pt.x - 40;   // so that the window lands at the point itself
    o.top = o.bottom = pt.y - 60;
    mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
}

HWND create_form_window(HWND owner, ui::UiContext* ctx, const wchar_t* title, int width, int height, SynthForm* f, bool owned, bool sizable, bool hidden)
{
    register_form_class();
    const int ls = f ? f->layout_scale : 0;   // the form's own layout scale (f->ctx may not be set yet)
    RECT r = { 0, 0, ls > 0 ? MulDiv(width, ctx->dpi() * ls, 9600) : ctx->px(width), ls > 0 ? MulDiv(height, ctx->dpi() * ls, 9600) : ctx->px(height) };
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | (hidden ? 0 : ::midibn::back::visible_style()) | (sizable ? WS_THICKFRAME : 0);   // the Sonivox page can be resized
    const DWORD exstyle = sizable ? 0 : WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&r, style & ~WS_VISIBLE, FALSE, exstyle);
    // the anchor is the owner; without a usable owner the player's main window; without that the --position point; without
    // that the pointer's screen. Never an unset rectangle and never the primary screen by default (hard rule 8).
    RECT o = { 0, 0, 0, 0 };
    HMONITOR mon = nullptr;
    form_anchor(owner, o, mon);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    int x = o.left + 40, y = o.top + 60;
    const int w = r.right - r.left, h = r.bottom - r.top;
    x = std::max<int>(mi.rcWork.left, std::min<int>(x, mi.rcWork.right - w));
    y = std::max<int>(mi.rcWork.top, std::min<int>(y, mi.rcWork.bottom - h));
    (void)owned;
    if (!owner && g_form_start_set) { x = g_form_start_x; y = g_form_start_y; }
    HWND made = CreateWindowExW(exstyle, L"MidiBnSynthForm", title, style, x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), f);
    // a window created visible is activated; while the program stays in the back it is shown here without asking (stay_in_back.h)
    if (made && !hidden && !(style & WS_VISIBLE)) ShowWindow(made, SW_SHOWNA);
    return made;
}

} // namespace

std::wstring synth_open_file_dialog(HWND owner, const wchar_t* title, const wchar_t* filter)
{
    std::vector<wchar_t> path(32768, L'\0');   // the longest path; a longer choice than the room did nothing, without a word
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path.data();
    ofn.nMaxFile = static_cast<DWORD>(path.size());
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER | OFN_HIDEREADONLY |
        OFN_NOCHANGEDIR;   // or the program stays in the chosen file's folder, which can then not be deleted, nor its drive ejected
    return GetOpenFileNameW(&ofn) ? std::wstring(path.data()) : std::wstring();
}

// ------------------------------------------------------------------------------------------------ a form taller than its screen
// The synth windows are taller than a 1080-pixel screen at 100 %. The controls above the bottom buttons move into a child window (the
// "view") that scrolls; the bottom buttons stay on the form, pinned to its bottom edge. The view passes every notification of its
// controls on to the form, so the form's handlers (by control id or window) work as before; it has the extended style
// WS_EX_CONTROLPARENT, so Tab moves through its controls as through the form's. Windows XP and later.

namespace sfi {

const wchar_t kViewClass[] = L"MidiBnSynthView";
const UINT kViewShowFocus = WM_APP + 40;   // posted to the view: scroll the control with the keyboard focus into view

int view_line(const SynthForm& f) { return std::max(1, f.px(20)); }

void view_scroll_to(SynthForm& f, int pos)
{
    pos = std::max(0, std::min(pos, f.scroll_range));
    if (pos == f.scroll_pos || !f.view) return;
    const int dy = f.scroll_pos - pos;
    f.scroll_pos = pos;
    SCROLLINFO si = {};
    si.cbSize = sizeof(si);
    si.fMask = SIF_POS;
    si.nPos = pos;
    SetScrollInfo(f.view, SB_VERT, &si, TRUE);
    if (f.vlabels) vl::scroll(f.view, dy);   // the labels the view draws move with the controls
    ScrollWindowEx(f.view, 0, dy, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    UpdateWindow(f.view);
    synth_form_update_tips(f);   // the tooltips' places move with the controls
}

// Scrolls as little as needed so the view's control that holds `c` is inside the view (its top first when it is taller than the view).
void view_show_child(SynthForm& f, HWND c)
{
    if (!f.view || f.scroll_range <= 0 || !c || !IsChild(f.view, c)) return;
    HWND top = c;
    while (GetParent(top) && GetParent(top) != f.view) top = GetParent(top);
    RECT r;
    GetWindowRect(top, &r);
    MapWindowPoints(nullptr, f.view, reinterpret_cast<POINT*>(&r), 2);
    const int margin = f.px(6);
    if (r.top < margin) view_scroll_to(f, f.scroll_pos + r.top - margin);
    else if (r.bottom > f.view_height - margin) view_scroll_to(f, f.scroll_pos + std::min<int>(r.bottom - (f.view_height - margin), r.top - margin));
}

void view_wheel(SynthForm& f, int delta)
{
    if (f.scroll_range <= 0) return;
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    if (lines == 0) return;
    const int per = lines == WHEEL_PAGESCROLL ? std::max(1, f.view_height - view_line(f)) : static_cast<int>(lines) * view_line(f);   // pixels per notch
    f.wheel_rest += delta;
    const int move = MulDiv(f.wheel_rest, per, WHEEL_DELTA);   // (a fine-grained wheel sends parts of a notch: they add up)
    if (move == 0) return;
    f.wheel_rest -= MulDiv(move, WHEEL_DELTA, per);
    view_scroll_to(f, f.scroll_pos - move);
    if (f.scroll_pos == 0 || f.scroll_pos == f.scroll_range) f.wheel_rest = 0;
}

LRESULT CALLBACK view_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    SynthForm* f = reinterpret_cast<SynthForm*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        break;
    case WM_ERASEBKGND:
        // with the drawn labels, the view's own background is filled in WM_PAINT's memory picture (below), so a label's
        // text is never on screen erased but not yet redrawn (the Render time number was filmed missing in 28 of 593 frames on the
        // real screen). Only the view's own DC: themed children ask their parent to paint their background with their DC.
        if (f && f->vlabels && WindowFromDC(reinterpret_cast<HDC>(w)) == h) return 1;
        break;
    case WM_VSCROLL:
        if (l != 0) return SendMessageW(GetParent(h), m, w, l);   // a control's own scroll bar: the form's business
        if (f) {
            SCROLLINFO si = {};
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(h, SB_VERT, &si);
            int pos = f->scroll_pos;
            const int page = std::max(1, f->view_height - view_line(*f));
            switch (LOWORD(w)) {
            case SB_LINEUP: pos -= view_line(*f); break;
            case SB_LINEDOWN: pos += view_line(*f); break;
            case SB_PAGEUP: pos -= page; break;
            case SB_PAGEDOWN: pos += page; break;
            case SB_TOP: pos = 0; break;
            case SB_BOTTOM: pos = f->scroll_range; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: pos = si.nTrackPos; break;
            default: return 0;
            }
            view_scroll_to(*f, pos);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (f && f->scroll_range > 0) { view_wheel(*f, GET_WHEEL_DELTA_WPARAM(w)); return 0; }
        break;
    case kViewShowFocus:
        if (f) view_show_child(*f, GetFocus());
        return 0;
    case WM_GETOBJECT:   // screen readers see the labels this view draws as text items (vl::acc::View)
        if (f && f->vlabels && static_cast<LONG>(l) == static_cast<LONG>(OBJID_CLIENT)) { if (const LRESULT r = vl::acc::answer(h, w)) return r; }
        if (f && f->vlabels && static_cast<LONG>(l) == -25 /* UiaRootObjectId */) { if (const LRESULT r = vl::acc::answer_uia(h, w, l)) return r; }   // Narrator
        break;
    case WM_DESTROY:   // the accessible names given to its controls are taken off; UI Automation lets go
        vl::acc::clear_names(h);
        vl::acc::answer_uia(h, 0, 0);
        break;
    case WM_NCDESTROY:   // the labels this view drew go with it (vl::release)
        vl::release(h);
        break;
    case WM_PAINT:   // the status line's rings around figures inside the view; the labels the view draws itself
        if (f && (f->on_paint || f->vlabels)) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            const RECT& rc = ps.rcPaint;
            const HBRUSH face = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);   // the class background (what the erase painted before)
            HDC mem = nullptr;
            HBITMAP bmp = nullptr, old = nullptr;
            // with the drawn labels, background, rings and labels go into a memory picture of the area, copied to the
            // screen in one step (WM_ERASEBKGND above leaves the view's own background to this). No picture (Windows 9x short of
            // GDI memory): filled and drawn straight onto the window as before.
            if (f->vlabels && rc.right > rc.left && rc.bottom > rc.top) {
                mem = CreateCompatibleDC(dc);
                bmp = mem ? CreateCompatibleBitmap(dc, rc.right - rc.left, rc.bottom - rc.top) : nullptr;
                if (bmp) { old = static_cast<HBITMAP>(SelectObject(mem, bmp)); SetViewportOrgEx(mem, -rc.left, -rc.top, nullptr); }
                else if (mem) { DeleteDC(mem); mem = nullptr; }
            }
            HDC to = mem ? mem : dc;
            if (f->vlabels) FillRect(to, &rc, face);
            if (f->on_paint) f->on_paint(to);
            if (f->vlabels) vl::paint(to, h, rc, f->ctx->ui_font(), f->colors);
            if (mem) {
                SetViewportOrgEx(mem, 0, 0, nullptr);
                BitBlt(dc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
                DeleteObject(bmp);
                DeleteDC(mem);
            }
            EndPaint(h, &ps);
            static bool told = false;   // how the labels were painted, once, in the --open-timing file (nothing without it)
            if (f->vlabels && !told && vl::stamp_works() >= 0) {
                told = true;
                open_mark(vl::stamp_works() ? "labels painted by the hidden labels (printed)" : "labels painted by own drawing (paint_own)");
                open_mark(vl::stamp_note().c_str());   // the stamp test's counts
            }
            return 0;
        }
        break;
    case ui::WM_MIDIBN_FIELD: case WM_COMMAND: case WM_NOTIFY: case WM_HSCROLL: case WM_DRAWITEM: case WM_MEASUREITEM: case WM_COMPAREITEM: case WM_DELETEITEM:
    case WM_VKEYTOITEM: case WM_CHARTOITEM: case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORBTN: case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSCROLLBAR:
        return SendMessageW(GetParent(h), m, w, l);   // the controls' notifications and colours: the form handles them as before
    }
    return DefWindowProcW(h, m, w, l);
}

void register_view_class()
{
    static bool registered = false;
    if (registered) return;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = view_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kViewClass;
    RegisterClassW(&wc);
    registered = true;
}

SynthForm* view_form(HWND view)
{
    wchar_t cls[40] = {};
    if (!view || !GetClassNameW(view, cls, 40) || lstrcmpW(cls, kViewClass) != 0) return nullptr;
    return reinterpret_cast<SynthForm*>(GetWindowLongPtrW(view, GWLP_USERDATA));
}

RECT child_rect(HWND c, HWND parent)
{
    RECT r;
    GetWindowRect(c, &r);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

} // namespace

void synth_form_fit_screen(SynthForm& f, int width, int height, int footer_top)
{
    if (!f.hwnd) return;
    f.fit_width = width;
    f.fit_height = height;
    f.fit_footer = footer_top;
    const int W = f.px(width), H = f.px(height), top = f.px(footer_top);
    if (!f.view) {
        // The controls above the bottom rows, in their order (the Tab order), move into the view. The view's corner is the form's,
        // so they keep their places.
        std::vector<HWND> moving;
        for (HWND c = GetWindow(f.hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            if (child_rect(c, f.hwnd).top < top) moving.push_back(c);
        register_view_class();
        f.view = CreateWindowExW(WS_EX_CONTROLPARENT, kViewClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, W, top, f.hwnd, nullptr, GetModuleHandleW(nullptr), &f);
        if (!f.view) return;
        SetWindowPos(f.view, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // first in the Tab order, as its controls were
        HWND after = HWND_TOP;
        for (HWND c : moving) {
            SetParent(c, f.view);
            SetWindowPos(c, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            after = c;
        }
        f.footer_shift = 0;
        f.scroll_pos = 0;
        f.scroll_range = 0;
        // (look review P3-3): a thin etched line, the usual dialog divider, at the top of the pinned rows: it shows where
        // the part that scrolls ends and the buttons that stay begin. It belongs to the pinned rows (it moves with them).
        f.divider = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ, f.px(14), top, std::max(1, W - 2 * f.px(14)), 2,
                                    f.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    } else if (f.divider) {
        SetWindowPos(f.divider, nullptr, 0, 0, std::max(1, W - 2 * f.px(14)), 2, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);   // (Details shown or hidden)
    }
    // How tall the form may be: the work area of its screen (without the taskbar), less the title bar and frame.
    HMONITOR mon = MonitorFromWindow(f.hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    f.fit_monitor = mon;
    const RECT& work = mi.rcWork;
    RECT nc = { 0, 0, 0, 0 };
    AdjustWindowRectEx(&nc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
    const int ncH = nc.bottom - nc.top;
    const int footerH = H - top;
    int clientH = H, clientW = W, viewH = top, range = 0;
    const int maxClient = (work.bottom - work.top) - ncH;
    if (H > maxClient && maxClient - footerH >= f.px(60)) {   // (a screen too small even for that: no scrolling, as before)
        clientH = maxClient;
        viewH = clientH - footerH;
        range = top - viewH;
        clientW = W + GetSystemMetrics(SM_CXVSCROLL);   // the scroll bar comes beside the content, not over it
    }
    // Back to the top part of the content that stays reachable, then the new range.
    if (f.scroll_pos > range) view_scroll_to(f, range);
    f.scroll_range = range;
    f.view_height = viewH;
    if (range > 0) {
        SCROLLINFO si = {};
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = top - 1;
        si.nPage = static_cast<UINT>(viewH);
        si.nPos = f.scroll_pos;
        SetScrollInfo(f.view, SB_VERT, &si, FALSE);
        ShowScrollBar(f.view, SB_VERT, TRUE);
    } else {
        ShowScrollBar(f.view, SB_VERT, FALSE);
        f.wheel_rest = 0;
    }
    SetWindowPos(f.view, nullptr, 0, 0, clientW, viewH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    // The bottom rows: pinned to the bottom edge.
    const int shift = H - clientH;
    if (shift != f.footer_shift) {
        for (HWND c = GetWindow(f.hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            if (c == f.view) continue;
            const RECT r = child_rect(c, f.hwnd);
            SetWindowPos(c, nullptr, r.left, r.top - (shift - f.footer_shift), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        f.footer_shift = shift;
    }
    // The window: its new size, moved only as far as needed to stay inside the work area.
    RECT r = { 0, 0, clientW, clientH };
    AdjustWindowRectEx(&r, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    RECT now;
    GetWindowRect(f.hwnd, &now);
    const int x = std::max<int>(work.left, std::min<int>(now.left, work.right - ww));
    const int y = std::max<int>(work.top, std::min<int>(now.top, work.bottom - wh));
    if (x != now.left || y != now.top || ww != now.right - now.left || wh != now.bottom - now.top)
        SetWindowPos(f.hwnd, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}

bool synth_form_take_wheel(const MSG& m)
{
    if (m.message != WM_MOUSEWHEEL || !m.hwnd) return false;
    wchar_t cls[40] = {};
    if (!GetClassNameW(m.hwnd, cls, 40)) return false;
    const bool combo = lstrcmpiW(cls, L"ComboBox") == 0;
    if (!combo && lstrcmpiW(cls, TRACKBAR_CLASSW) != 0) return false;
    HWND view = GetParent(m.hwnd);
    SynthForm* f = view_form(view);
    if (!f || f->scroll_range <= 0) return false;
    if (combo && SendMessageW(m.hwnd, CB_GETDROPPEDSTATE, 0, 0)) return false;   // an open list scrolls itself
    PostMessageW(view, WM_MOUSEWHEEL, m.wParam, m.lParam);   // posted: this runs inside a message hook
    return true;
}

void synth_form_after_key(const SynthForm& f, const MSG& m)
{
    if (f.view && f.scroll_range > 0 && (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN || m.message == WM_SYSCHAR))
        PostMessageW(f.view, kViewShowFocus, 0, 0);
}

// an ownerless form and one owned by the main window both land on the main window's monitor
bool synth_form_selftest_placement(HWND main, std::string& why)
{
    ui::UiContext* ctx = g_test_ctx;
    if (!ctx || !main) { why = "(no interface context)"; return false; }
    HMONITOR want = MonitorFromWindow(main, MONITOR_DEFAULTTONEAREST);
    if (ui::placement_monitor(nullptr) != want) { why = "(a null owner's monitor is not the main window's)"; return false; }
    for (int pass = 0; pass < 2; ++pass) {
        SynthForm f;
        f.ctx = ctx;
        f.hwnd = create_form_window(pass == 0 ? nullptr : main, ctx, L"placement test", 300, 200, &f, true, pass == 1);
        if (!f.hwnd) { why = "(no test window)"; return false; }
        RECT r;
        GetWindowRect(f.hwnd, &r);
        const POINT mid = { (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
        const bool inside = MonitorFromPoint(mid, MONITOR_DEFAULTTONULL) == want;
        DestroyWindow(f.hwnd);
        if (!inside) { why = std::string("(the ") + (pass == 0 ? "ownerless" : "owned") + " form opened on another monitor)"; return false; }
    }
    return true;
}

bool synth_form_selftest_fit(std::string& why)
{
    ui::UiContext* ctx = g_test_ctx;
    if (!ctx) { why = "(no interface context)"; return false; }
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    POINT origin = { 0, 0 };
    // the main window's screen (where the self-test was placed with --position); the primary screen without one
    GetMonitorInfoW(g_test_main ? MonitorFromWindow(g_test_main, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int workH = mi.rcWork.bottom - mi.rcWork.top;
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; ++pass) {
        const bool tall = pass == 0;
        SynthForm f;
        f.ctx = ctx;
        register_form_class();
        // hidden (shown without activation only for the Tab check), at that screen's work area corner
        f.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"MidiBnSynthForm", L"fit test", WS_POPUP | WS_CAPTION | WS_SYSMENU, mi.rcWork.left, mi.rcWork.top,
                                 200, 200, nullptr, nullptr, GetModuleHandleW(nullptr), &f);
        if (!f.hwnd) { why = "(no test window)"; return false; }
        // a column of edit boxes (Tab stops) and two bottom buttons, 28 design units apart
        const int rows = tall ? std::max(40, MulDiv(workH, 100, std::max(1, ctx->px(100))) / 28 + 10) : 5;
        std::vector<HWND> boxes;
        for (int i = 0; i < rows; ++i) boxes.push_back(f.make(L"EDIT", L"", WS_TABSTOP | WS_BORDER, 14, 12 + 28 * i, 200, 22));
        const int footer = 12 + 28 * rows;
        HWND close = f.button(L"Close", 14, footer + 4, 100, [] {});
        synth_form_fit_screen(f, 300, footer + 4 + 26 + 12, footer);
        RECT client, wr;
        GetClientRect(f.hwnd, &client);
        GetWindowRect(f.hwnd, &wr);
        const RECT b = child_rect(close, f.hwnd);
        const bool bar = (GetWindowLongW(f.view, GWL_STYLE) & WS_VSCROLL) != 0;
        // (P3-3): the divider lies below the part that scrolls and above the pinned button, in both cases
        if (!f.divider || GetParent(f.divider) != f.hwnd || child_rect(f.divider, f.hwnd).top < f.view_height || child_rect(f.divider, f.hwnd).bottom > b.top) {
            why = "(the divider above the pinned rows is missing or out of place)";
            ok = false;
        }
        if (!ok) {
            // (reported above)
        } else if (!tall) {
            if (bar || f.scroll_range != 0 || client.bottom != f.px(footer + 42) || client.right != f.px(300) || b.top != f.px(footer + 4)) {
                why = "(a short form changed: scroll bar " + std::string(bar ? "yes" : "no") + ", height " + std::to_string(client.bottom) + ")";
                ok = false;
            }
        } else {
            if (!bar || f.scroll_range <= 0 || wr.bottom - wr.top > workH || b.bottom > client.bottom || b.top < 0 || client.right != f.px(300) + GetSystemMetrics(SM_CXVSCROLL)) {
                why = "(a tall form: scroll bar " + std::string(bar ? "yes" : "no") + ", window " + std::to_string(wr.bottom - wr.top) + " of " + std::to_string(workH) +
                      " pixels, button " + std::to_string(b.top) + ".." + std::to_string(b.bottom) + " of " + std::to_string(client.bottom) + ")";
                ok = false;
            }
            // the wheel scrolls (down three lines), the last box with the focus is scrolled into view, the button stays put
            if (ok) {
                const int before = child_rect(boxes[0], f.view).top;
                SendMessageW(f.view, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0);
                if (f.scroll_pos <= 0 || child_rect(boxes[0], f.view).top != before - f.scroll_pos) { why = "(the wheel did not scroll)"; ok = false; }
            }
            if (ok) {
                view_show_child(f, boxes.back());   // (what Tab to it does; the test does not take the keyboard focus)
                const RECT last = child_rect(boxes.back(), f.view);
                if (f.scroll_pos != f.scroll_range && (last.top < 0 || last.bottom > f.view_height)) { why = "(the focused box was not scrolled into view)"; ok = false; }
                if (last.bottom > f.view_height || child_rect(close, f.hwnd).top != b.top) { why = "(the last box or the button is out of place)"; ok = false; }
            }
            // a notification of a control inside the view reaches the form
            if (ok) {
                int hits = 0;
                const int id = GetDlgCtrlID(boxes[0]);
                f.on_command[id] = [&hits](int) { ++hits; };
                SendMessageW(f.view, WM_COMMAND, MAKEWPARAM(id, EN_CHANGE), reinterpret_cast<LPARAM>(boxes[0]));
                if (hits != 1) { why = "(a control's notification did not reach the form)"; ok = false; }
            }
            // Tab, through the dialog manager as the synth windows' message handling passes it: from the last box in view to the next
            // one (below the view) moves the focus there and scrolls it into view. Only with the main window (its screen: Internal
            // Display under --position); the form is shown without activation for this, since hidden boxes are no Tab stops.
            if (ok && g_test_main) {
                ShowWindow(f.hwnd, SW_SHOWNOACTIVATE);
                const HWND before_focus = GetFocus();
                size_t k = 0;
                BOOL handled = FALSE;
                bool withdrawn = false;
                HWND tab_focus = nullptr;   // where the focus was right after Tab, before any message was read
                // while another program is in front, Windows can tell this thread that it is no longer the active one.
                // The notice waits in the thread's queue and arrives with the next message read (the one below; the self-test reads
                // none before this check), and it takes the focus away after Tab has done its work, before the result is looked at
                // (12-10: 21 failures in 160 runs; the 19 that were logged all had another program's window in front, and none of the
                // 49 logged runs with the player's own window in front failed).
                // Such an attempt says nothing about the form, so the step is done again. An attempt after which the form is still
                // the active window is judged exactly as before; five attempts in a row without one fail the check. A repeat is
                // named in the report line, also when the check passes.
                const int kAttempts = 5;
                int attempts = 0;
                while (attempts < kAttempts) {
                    ++attempts;
                    view_scroll_to(f, 0);
                    k = 0;
                    while (k + 1 < boxes.size() && child_rect(boxes[k + 1], f.view).bottom <= f.view_height) ++k;
                    SetFocus(boxes[k]);
                    MSG m = {};
                    m.hwnd = boxes[k];
                    m.message = WM_KEYDOWN;
                    m.wParam = VK_TAB;
                    // The dialog manager reads Shift from this thread's key state, which follows the real keyboard: with Shift held
                    // at that moment (someone typing a capital letter) the made-up Tab went backwards, to the box before, and the
                    // check failed with "scrolled 0 pixels" (12-10: 4 of 300 runs). The key sent here is a plain Tab, so Shift is up in the thread's own
                    // table while the dialog manager handles it, and the table is put back afterwards (the real keyboard is not touched).
                    BYTE keys[256], plain[256];
                    const bool have_keys = GetKeyboardState(keys) != 0;
                    if (have_keys) {
                        std::copy(keys, keys + 256, plain);
                        plain[VK_SHIFT] &= 0x7F;
                        plain[VK_LSHIFT] &= 0x7F;
                        plain[VK_RSHIFT] &= 0x7F;
                        SetKeyboardState(plain);
                    }
                    handled = IsDialogMessageW(f.hwnd, &m);
                    tab_focus = GetFocus();
                    if (have_keys) SetKeyboardState(keys);
                    if (handled) synth_form_after_key(f, m);
                    MSG q;
                    while (PeekMessageW(&q, f.view, kViewShowFocus, kViewShowFocus, PM_REMOVE)) DispatchMessageW(&q);
                    withdrawn = GetActiveWindow() != f.hwnd;
                    if (!withdrawn) break;
                }
                const RECT next = k + 1 < boxes.size() ? child_rect(boxes[k + 1], f.view) : RECT();
                const auto name = [&](HWND w) -> std::string {   // for the reason text
                    if (!w) return "no window";
                    for (size_t i = 0; i < boxes.size(); ++i) if (boxes[i] == w) return "box " + std::to_string(i + 1);
                    return w == f.hwnd ? "the form" : "another window";
                };
                if (withdrawn && ::midibn::back::stay_in_back()) {
                    // the Tab key moves the keyboard focus, so this step needs the test window to be the thread's active
                    // window; a self-test that stays in the back (stay_in_back.h) refuses that activation, because it would take the
                    // keyboard from the person at the PC. The step runs in full on a hidden desktop and whenever the player is in front.
                    why = "(the Tab step was not run: the self-test stays in the back, so its window cannot become the active one; it runs on a hidden desktop)";
                } else if (withdrawn) {
                    why = "(Tab to a box below the view: the test window was not the active window after any of " + std::to_string(attempts) + " attempts)";
                    ok = false;
                } else if (!handled || k + 1 >= boxes.size() || GetFocus() != boxes[k + 1] || f.scroll_pos <= 0 || next.top < 0 || next.bottom > f.view_height) {
                    why = "(Tab to a box below the view: handled " + std::string(handled ? "yes" : "no") + ", focus moved " +
                          std::string(k + 1 < boxes.size() && GetFocus() == boxes[k + 1] ? "yes" : "no") + ", scrolled " + std::to_string(f.scroll_pos) + " pixels; sent from box " +
                          std::to_string(k + 1) + ", the focus went to " + name(tab_focus) + " and is now on " + name(GetFocus()) + "; Shift is " +
                          std::string(GetKeyState(VK_SHIFT) < 0 ? "down" : "up") + " for this thread; attempt " + std::to_string(attempts) + ")";
                    ok = false;
                } else if (attempts > 1) {
                    why = "(the Tab step was done " + std::to_string(attempts) + " times: Windows took the activation from the test window meanwhile)";
                }
                ShowWindow(f.hwnd, SW_HIDE);
                if (before_focus && IsWindow(before_focus)) SetFocus(before_focus);
            }
        }
        DestroyWindow(f.hwnd);
    }
    return ok;
}

// ------------------------------------------------------------------------------------------------ custom drawn controls (level bar, CLIP box)

namespace sfi {


LRESULT CALLBACK drawn_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    DrawnCtl* c = reinterpret_cast<DrawnCtl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        return DefWindowProcW(h, m, w, l);   // keeps the window's text (a plain TRUE lost it, so a screen reader had no name for the light)
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        const auto focus_frame = [&](HDC to) { if (GetFocus() == h) { RECT in = rc; InflateRect(&in, -2, -2); DrawFocusRect(to, &in); } };
        if (c && c->paint) {
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = mem ? CreateCompatibleBitmap(dc, rc.right, rc.bottom) : nullptr;
            if (bmp) {
                HGDIOBJ old = SelectObject(mem, bmp);
                c->paint(mem, rc);
                focus_frame(mem);
                BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
                DeleteObject(bmp);
            }
            else { c->paint(dc, rc); focus_frame(dc); }   // no memory for the picture (Windows 9x): drawn straight onto the window
            if (mem) DeleteDC(mem);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:   // left click = the tap action (on release inside the box); a long press does nothing extra
        if (c && c->tap) {
            c->pressed = true;
            SetCapture(h);
        }
        return 0;
    case WM_LBUTTONUP:
        if (c && c->pressed) {
            c->pressed = false;
            ReleaseCapture();
            RECT rc;
            GetClientRect(h, &rc);
            POINT p = { static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l)) };
            if (PtInRect(&rc, p) && c->tap) c->tap();
        }
        return 0;
    case WM_RBUTTONUP:   // right click = the former hold action, at once
        if (c && c->hold) {
            // a double right-click runs the action once: ignore a second right click within the double-click time
            const DWORD now = static_cast<DWORD>(GetMessageTime());
            // every right click, ignored ones included, restarts the window, so a triple click counts once
            const bool quick = c->has_hold && now - c->last_hold_time < GetDoubleClickTime();
            c->has_hold = true;
            c->last_hold_time = now;
            if (quick) return 0;
            RECT rc;
            GetClientRect(h, &rc);
            POINT p = { static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l)) };
            if (PtInRect(&rc, p)) c->hold();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (c && c->pressed) c->pressed = false;
        return 0;
    // without a mouse (a box made with WS_TABSTOP): Space is the click; Shift+F10 and the Menu key, which Windows turns into
    // WM_CONTEXTMENU at (-1, -1), are the right click.
    case WM_GETDLGCODE:
        return c && c->tap ? DLGC_WANTCHARS : 0;
    case WM_KEYDOWN:
        if (w == VK_SPACE && c && c->tap) { if (!(l & (1 << 30))) c->tap(); return 0; }   // (a key held down counts once)
        break;
    case WM_CHAR:
        return 0;
    case WM_CONTEXTMENU:
        if (static_cast<short>(LOWORD(l)) == -1 && static_cast<short>(HIWORD(l)) == -1 && c && c->hold) c->hold();
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void register_drawn_class()
{
    static bool registered = false;
    if (registered) return;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = drawn_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MidiBnSynthDrawn";
    RegisterClassW(&wc);
    registered = true;
}

COLORREF blend(COLORREF a, COLORREF b, double t)
{
    t = std::max(0.0, std::min(1.0, t));
    return RGB(static_cast<int>(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t), static_cast<int>(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
        static_cast<int>(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
}

// The bar covers kBarMinDb .. 0 dB. The colour gradient starts early: green at the left end, yellow from -24 dB, red at 0 dB.
const double kBarMinDb = -60.0;
COLORREF bar_colour(double db)
{
    const COLORREF green = RGB(40, 170, 70), yellow = RGB(235, 200, 20), red = RGB(215, 35, 35);
    if (db <= -30.0) return blend(green, yellow, (db - kBarMinDb) / (-30.0 - kBarMinDb));   // green turns yellow from the very first part
    return blend(yellow, red, (db + 30.0) / 30.0);
}

std::wstring db_text(double db)
{
    wchar_t b[40];
    if (db <= -99.0) return L"-\x221E dB";
    swprintf_s(b, L"%+.1f dB", db);
    std::wstring t = b;
    if ((t[0] == L'+' && db < 0.05) || t == L"-0.0 dB") t = t.substr(1);   // nor "-0.0 dB" just under full level
      // "+0.0" reads as 0.0 only for tiny positives; keep real positives signed
    return t;
}

const COLORREF kWarning = RGB(0x9C, 0x44, 0x00);   // the one orange of every platform, #9C4400 (4.5 to 1 or better on white and on the grey window; was #C85A00)
const COLORREF kBad = RGB(0xB3, 0x26, 0x1E);   // Android's warning red (Palette.java, light theme #B3261E)

// the colour of the typed number of the event buffer size box: orange at size 1 or 2, otherwise the usual text.
COLORREF event_buffer_size_text(int64_t size) { return app::is_extreme(app::ExtremeBox::EventBufferSize, size) ? kWarning : GetSysColor(COLOR_WINDOWTEXT); }

// The note under the event buffer's choices (what the "When full" choices cost).
const wchar_t* const kWhenFullNote =
    L"The two \"events\" choices are the fastest, but a note may keep sounding when far too much arrives at once. The two "
              L"\"notes\" choices make sure that every note ends. \"Wait so nothing is missed\" slows the song down until the synth has room "
              L"(Stop and Pause still work at once); a message is lost only if a wait passes the Wait limit. With Wait, a smaller buffer, "
              L"\"Per audio block\" and \"Steadily\" slow the song down more.";

// (look review P2-2): the note's height in design units: three text rows as before, or as many as the words really
// take at the page width (at 100 % they take four, and the last line was cut off).
int when_full_note_height(ui::UiContext* ctx)
{
    const int fh = ctx->font_height();
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, ctx->ui_font());
    RECT r = { 0, 0, ctx->px(524), 0 };
    midibn::ui::draw_text(dc, kWhenFullNote, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return std::max(3 * fh, MulDiv(r.bottom, 100, std::max(1, ctx->px(100))) + 2);
}

} // namespace

// ------------------------------------------------------------------------------------------------ event buffer settings

int event_buffer_controls_height(ui::UiContext* ctx, bool keep_block_row)
{
    const int fh = ctx->font_height();   // as the Sonivox page measures its text rows
    // the rows add_event_buffer_controls() adds (+ the Wait limit's note line: at least as tall as the
    // custom time box it may hold, + the "Keep each audio block on time" row on a Sonivox page)
    return 28 + (fh + 6) + 28 + std::max(fh + 2, 26) + (keep_block_row ? 26 : 0) + 28 + 28 + (fh + 6) + (when_full_note_height(ctx) + 10);
}

namespace sfi {

const output::WhenFull kFullOrder[5] = { output::WhenFull::Drop, output::WhenFull::DropOldest, output::WhenFull::KeepNoteOffs, output::WhenFull::DropOldestNotes, output::WhenFull::Wait };
const int kFullDefaultIndex = 1;   // Drop oldest events

int full_index(output::WhenFull w)
{
    for (int i = 0; i < 5; ++i) if (kFullOrder[i] == w) return i;
    return kFullDefaultIndex;
}

std::wstring widen_ascii(const std::string& s) { return std::wstring(s.begin(), s.end()); }
std::string narrow_ascii(const wchar_t* w)
{
    std::string s;
    for (; *w; ++w) s += *w < 128 ? static_cast<char>(*w) : '?';
    return s;
}

// a count box of the Sonivox window as the player's scrub-or-type field: drag to scrub (logarithmic feel over lo..hi), click to
// type, double-click / F4 / Alt+Down for the list of common values of `box` (`def` marked). `changed` runs on every new value (scrubbing,
// typing, a pick). Copy this call for another box (Voices per key).
HWND count_field(SynthForm& f, int64_t value, int64_t lo, int64_t hi, int x, int y, int w, app::CommonBox box, int64_t def, std::function<void(int64_t)> changed, bool plain)
{
    auto self = std::make_shared<HWND>(nullptr);
    *self = f.scrub(value, lo, hi, x, y, w, 22, hi - lo > 200, std::move(changed), [self, box, lo, hi, def] {
        ui::CommonList l;
        const int64_t now = ui::scrub_field_value(*self);
        l.entries = app::common_values(box, lo, hi, def, now);
        l.selected = app::common_index_of(l.entries, now);
        return l;
    }, plain ? std::function<std::wstring(int64_t)>([](int64_t v) { return std::to_wstring(v); }) : nullptr);   // plain: digits only, so the text reads back as typed
    return *self;
}

// The controls and what they show, shared by the callbacks.
struct EvUi {
    HWND size = nullptr, apply = nullptr, memory = nullptr, verdict = nullptr, full = nullptr, limit = nullptr, limit_note = nullptr;
    HWND intake = nullptr, step = nullptr, step_unit = nullptr, timing = nullptr, ceiling = nullptr;
    // (P1-5): the Wait limit's tick box (unticked = no limit), the custom time box under the list, and its unit
    HWND limit_tick = nullptr, custom = nullptr, custom_unit = nullptr;
    uint32_t remembered_ms = output::EventBufferSettings::kDefaultWaitLimitMs;   // the limit ticking the box again restores
    bool custom_open = false;   // "Custom..." was picked: the box shows even while the time is one of the list's
    // (project decision of 12-13): the Lateness limit of the Drop choices, in the Wait limit's place (Sonivox pages only;
    // null elsewhere): its tick box (unticked = off, the default), label, list, custom time box and unit, as the Wait limit's
    HWND late_tick = nullptr, late = nullptr, late_custom = nullptr, late_unit = nullptr;
    uint32_t late_remembered_ms = output::EventBufferSettings::kLateDropTickMs;   // what ticking the box gives
    bool late_custom_open = false;
    std::wstring tip_late;
    // "Keep each audio block on time" (Sonivox pages only) and its note (every "When full" choice)
    HWND keep = nullptr, keep_note = nullptr;
    bool compact = false;   // tooltips instead of notes (see add_event_buffer_controls)
    std::wstring tip_limit, tip_keep;   // the Wait limit's and the keep box's tooltips without the line that depends on the choice
    // the size text that Apply could not get memory for; while the box still holds exactly that text,
    // refresh shows the "not enough free memory" sentence instead of the usual verdict (a changed size or a new Apply clears it).
    std::wstring memory_failed_text;
    output::EventBufferSettings shown;   // the settings the rows show: when the ones in force differ, they were changed elsewhere
    std::function<void()> refresh;
};

const wchar_t* const kNoMemorySentence = L"There is not enough free memory for that size, so the earlier size stays.";

// the width in design units a list needs for its longest entry (the text, the scroll bar's width and 12 pixels), or of one text.
int text_width_design(ui::UiContext* ctx, const std::vector<std::wstring>& items, int extra_px)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, ctx->ui_font());
    int widest = 0;
    for (const std::wstring& s : items) {
        SIZE sz = {};
        midibn::ui::text_extent(dc, s.c_str(), static_cast<int>(s.size()), &sz);
        widest = std::max<int>(widest, sz.cx);
    }
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return MulDiv(widest + extra_px, 100, std::max(1, ctx->px(100))) + 1;
}
int list_width_design(ui::UiContext* ctx, const std::vector<std::wstring>& items) { return text_width_design(ctx, items, GetSystemMetrics(SM_CXVSCROLL) + ctx->px(12)); }
int label_width_design(ui::UiContext* ctx, const std::wstring& s) { return text_width_design(ctx, { s }, ctx->px(4)); }
// a tick box with its words: Windows' square keeps its size at every Application scale, so at 50 % it needs more than the scaled 20 units
int tick_width_design(ui::UiContext* ctx, const std::vector<std::wstring>& items)
{
    return text_width_design(ctx, items, std::max(ctx->px(24), GetSystemMetrics(SM_CXMENUCHECK) + 6) + (ui::pixel_font_on(ctx->scale_percent()) ? ctx->px(12) : 0));
}

// "1", "1.83", "0,5" -> microseconds; 0 when it is not a step between 0.5 and 50 ms.
uint32_t parse_step_us(const wchar_t* text)
{
    std::wstring t = text;
    for (wchar_t& c : t) if (c == L',') c = L'.';
    wchar_t* end = nullptr;
    const double ms = std::wcstod(t.c_str(), &end);
    if (t.empty() || (end && *end != 0) || ms < 0.5 || ms > 50.0) return 0;
    return static_cast<uint32_t>(ms * 1000.0 + 0.5);
}

} // namespace

void add_event_buffer_controls(SynthForm& f, int& y, std::function<output::EventBufferSettings()> get,
    std::function<void(const output::EventBufferSettings&)> set, bool keep_block_row, bool compact, bool late_drop_row)
{
    // this is a design-unit height: the pixel font's real text height divided by the scale (it was the real height, half a row too short at 50 %)
    // at 75 % too (the size's line over two rows lost its last pixels there); from 100 % up the first of the two is the larger, as before
    const int fh = std::max(f.ctx->font_height(), MulDiv(f.ctx->font_height(), 100, std::max(1, f.ctx->px(100))));
    const output::EventBufferSettings now = get();
    std::shared_ptr<EvUi> ui = std::make_shared<EvUi>();
    ui->compact = compact;
    ui->shown = now;
    set = [ui, get, apply = std::move(set)](const output::EventBufferSettings& s) { apply(s); ui->shown = get(); };   // the rows' own changes
    SynthForm* form = &f;
    // the compact layout starts at x = 0 and is 380 wide; the wide one (the private BASSMIDI window) at 14, 524 wide.
    const int X = compact ? 0 : 14;
    const int W = compact ? 380 : 524;
    const int two = (ui::pixel_font_on(f.ctx->scale_percent()) ? 4 : 2) * fh + 4;   // a compact line that may need two text rows (four with the pixel font)

    // Row 1: the size, its memory, Reset and Apply (a new size counts after Apply; it may be applied while playing).
    // at 50 % a label can need more than its usual width (the letters do not shrink as far): it gets it, and its row moves along (with the pixel font make() does that)
    const auto label_more = [&f, compact](const std::wstring& t, int w) { return compact && !f.letters_grow() ? std::max(0, label_width_design(f.ctx, t) - w) : 0; };
    const std::wstring size_text = L"Event buffer size:";
    const int size_more = label_more(size_text, 112);
    HWND size_label = f.label(size_text.c_str(), X, y + 4, 112 + size_more);
    int sizeId = 0;
    if (compact) {
        // the size is a scrub-or-type box with a list of common sizes (as the main window's fields); a new size still counts at Apply
        ui->size = count_field(f, now.size, 1, std::min<uint32_t>(output::max_event_buffer_size(), 0x7FFFFFFFu), X + 114 + size_more, y, 86, app::CommonBox::EventBufferSize,
                               output::EventBufferSettings::kDefaultSize, [ui](int64_t) { ui->refresh(); }, true);
    } else {
    ui->size = f.make(L"EDIT", std::to_wstring(now.size).c_str(), WS_TABSTOP | ES_AUTOHSCROLL, X + 114, y, 86, 22, &sizeId, WS_EX_CLIENTEDGE);
    SendMessageW(ui->size, EM_SETLIMITTEXT, 14, 0);
    // double-click for a list of common sizes; a pick fills the box as typing would (Apply still applies it)
    ui::attach_common_values(ui->size, [get] {
        ui::CommonList l;
        const output::EventBufferSettings s = get();
        l.entries = app::common_values(app::CommonBox::EventBufferSize, 1, output::max_event_buffer_size(), output::EventBufferSettings::kDefaultSize, s.size);
        l.selected = app::common_index_of(l.entries, s.size);
        return l;
    }, [ui](const app::CommonEntry& e) { SetWindowTextW(ui->size, widen_ascii(app::common_value_box_text(app::CommonBox::EventBufferSize, e.value).c_str()).c_str()); });
    }
    HWND reset_button = f.button(L"Reset", X + 206 + size_more, y - 1, 52, [ui, compact] {
        if (compact) { ui::scrub_field_set_value(ui->size, output::EventBufferSettings::kDefaultSize); ui->refresh(); }
        else SetWindowTextW(ui->size, std::to_wstring(output::EventBufferSettings::kDefaultSize).c_str());
    }, 24);
    ui->apply = f.button(L"Apply", X + 262 + size_more, y - 1, 52, [ui, get, set] {
        wchar_t text[32] = {};
        GetWindowTextW(ui->size, text, 31);
        const output::SizeVerdict v = output::judge_event_buffer_size(narrow_ascii(text));
        if (!v.applicable()) return;
        output::EventBufferSettings s = get();
        s.size = v.size;
        set(s);
        // the memory could not be had: refresh keeps the sentence while the box holds this text
        ui->memory_failed_text = (get().size != v.size) ? std::wstring(text) : std::wstring();
        ui->refresh();
    }, 24);
    if (compact) {   // the memory line goes under the box
        y += 26;
        ui->memory = f.label(L"", X, y, W, fh + 2);
        y += fh + 4;
    } else {
        ui->memory = f.label(L"", 336, y + 4, 202);
        y += 28;
    }
    ui->verdict = f.label(L"", X, y, W, compact ? two : fh + 2);
    y += compact ? two + 4 : fh + 6;

    // Row 3: what happens when full, and how long a sender waits.
    const std::wstring full_text = synth_word(app::UiWord::WhenFull, L":");
    const int full_more = label_more(full_text, 62);
    HWND full_label = f.label(full_text.c_str(), X, y + 4, 62 + full_more);
    const std::vector<std::wstring> full_items = { synth_choice(app::UiWord::WhenFull, 0), synth_choice(app::UiWord::WhenFull, 1), synth_choice(app::UiWord::WhenFull, 2), synth_choice(app::UiWord::WhenFull, 3), synth_choice(app::UiWord::WhenFull, 4) };
    ui->full = f.combo(full_items,
        full_index(now.when_full), X + 64 + full_more, y, compact ? list_width_design(f.ctx, full_items) : 200, [ui, get, set](int i) {
            output::EventBufferSettings s = get();
            s.when_full = kFullOrder[i < 0 || i > 4 ? kFullDefaultIndex : i];
            set(s);
            ui->refresh();
        });
    // (P1-5, project decision of 11-09 settings review item 2): the same choice as Android: a tick box (unticked = no limit),
    // then the list 0.5 s, 1 s, 2 s (default), 5 s, 10 s, Custom...; Custom... opens a box under the list for any time from 50 ms
    // to 10 s (applied as soon as a valid number stands in it).
    if (now.wait_limit_ms != 0) ui->remembered_ms = now.wait_limit_ms;
    // compact: the Wait limit has its own row after When full: tick box, label, list, then the custom time box and its unit
    std::vector<std::wstring> limit_items;
    for (int k = 0; k <= output::kWaitLimitListCount; ++k) limit_items.push_back(synth_choice(app::UiWord::WaitLimit, k));
    const std::wstring limit_text = synth_word(app::UiWord::WaitLimit, L":");
    // the Lateness limit takes the same place, so the label and list widths fit both (the boxes then line up)
    std::vector<std::wstring> late_items;
    if (late_drop_row) for (int k = 0; k <= output::kLateDropListCount; ++k) late_items.push_back(synth_choice(app::UiWord::LatenessLimit, k));
    const std::wstring late_text = synth_word(app::UiWord::LatenessLimit, L":");
    const int limit_label_w = compact ? std::max(label_width_design(f.ctx, limit_text), late_drop_row ? label_width_design(f.ctx, late_text) : 0) : 66;
    const int limit_list_w = compact ? std::max(list_width_design(f.ctx, limit_items), late_drop_row ? list_width_design(f.ctx, late_items) : 0) : 120;
    // the words belong to the tick box, so that a click on them ticks it, as on Linux. Both boxes are made wide enough for the longer name
    // here: a box widened later would push the rest of the row aside twice
    const int limit_tick_w = compact ? std::max(20 + limit_label_w, tick_width_design(f.ctx, late_drop_row ? std::vector<std::wstring>{ limit_text, late_text } : std::vector<std::wstring>{ limit_text }))
        : 20 + limit_label_w;
    const int limit_list_x = compact ? limit_tick_w + 4 : 378;
    // a row is at least as tall as its list box really is (at 50 % a closed list box is taller than 14 px; 28 design units)
    auto row_pitch = [&f](HWND box) {
        if (f.ctx->scale_percent() >= 100) return 28;   // 100 % and up: unchanged
        RECT fr;
        GetWindowRect(box, &fr);
        const int sp = std::max<int>(1, static_cast<int>(f.ctx->scale_percent()));
        return std::max<int>(28, ((fr.bottom - fr.top) * 100 + sp - 1) / sp + 4);
    };
    if (compact) y += row_pitch(ui->full);
    const int limit_row_y = y;   // the Lateness limit's row too
    ui->limit_tick = f.check(limit_text.c_str(), compact ? X : 290, y + 3, limit_tick_w, now.wait_limit_ms != 0, [ui, get, set](bool on) {
        output::EventBufferSettings s = get();
        if (!on && s.wait_limit_ms != 0) ui->remembered_ms = s.wait_limit_ms;   // unticking keeps the limit for the next tick
        s.wait_limit_ms = on ? ui->remembered_ms : 0;
        set(s);
        ui->refresh();
    });
    {
        const int li = output::wait_limit_list_index(ui->remembered_ms);
        ui->limit = f.combo(limit_items, li, limit_list_x, y, limit_list_w, [ui, get, set](int i) {
            if (i >= output::kWaitLimitListCount) {   // "Custom...": the box under the list takes the time
                ui->custom_open = true;
                ui->refresh();
                SetFocus(ui->custom);
                SendMessageW(ui->custom, EM_SETSEL, 0, -1);
                return;
            }
            ui->custom_open = false;
            output::EventBufferSettings s = get();
            s.wait_limit_ms = output::wait_limit_list_ms()[i < 0 ? 2 : i];
            ui->remembered_ms = s.wait_limit_ms;
            set(s);
            ui->refresh();
        });
    }
    y += row_pitch(ui->limit);
    // (greyed with words): the Wait limit is used only by Wait; a small grey line under it says so while it is greyed (empty
    // otherwise). the same line holds the custom time box while Custom... is in use.
    const int note_h = std::max(fh + 2, 26);
    if (!compact) {
        ui->limit_note = f.label(L"", 290, y - 2, 248, fh + 2);
        f.colors[ui->limit_note] = GetSysColor(COLOR_GRAYTEXT);
    }
    int customId = 0;
    const int custom_x = compact ? limit_list_x + limit_list_w + 6 : 378;
    const int custom_y = compact ? y - 28 : y - 2;   // compact: on the Wait limit's row
    const std::wstring unit_text = L"ms (50 to 10000)";
    ui->custom = f.make(L"EDIT", std::to_wstring(ui->remembered_ms).c_str(), WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER, custom_x, custom_y, 60, 22, &customId, WS_EX_CLIENTEDGE);
    SendMessageW(ui->custom, EM_SETLIMITTEXT, 5, 0);
    ui->custom_unit = f.label(unit_text.c_str(), compact ? custom_x + 64 : 442, compact ? custom_y + 4 : y + 2, compact ? label_width_design(f.ctx, unit_text) : 96);
    // a time outside the limits is not used, so it does not stay in the box either: when the box is left it shows the time in use again, as on Linux
    // (not while the window closes: its boxes are hidden first)
    const auto show_used = [](HWND box, uint32_t ms) {
        wchar_t t[16] = {};
        GetWindowTextW(box, t, 15);
        const std::wstring used = std::to_wstring(ms);
        if (IsWindowVisible(box) && used != t) SetWindowTextW(box, used.c_str());
    };
    f.on_command[customId] = [ui, get, set, show_used](int code) {
        if (code == EN_KILLFOCUS) { show_used(ui->custom, ui->remembered_ms); return; }
        if (code != EN_CHANGE || !ui->custom_open) return;
        wchar_t t[16] = {};
        GetWindowTextW(ui->custom, t, 15);
        const long v = std::wcstol(t, nullptr, 10);
        if (v < static_cast<long>(output::EventBufferSettings::kWaitLimitMinMs) || v > static_cast<long>(output::EventBufferSettings::kWaitLimitMaxMs)) return;
        output::EventBufferSettings s = get();
        if (s.wait_limit_ms == 0 || s.wait_limit_ms == static_cast<uint32_t>(v)) return;   // 0 = unticked, the box is greyed: this is refresh writing the time, which put the limit back in force
        s.wait_limit_ms = static_cast<uint32_t>(v);
        ui->remembered_ms = s.wait_limit_ms;
        set(s);
    };
    // (project decision of 12-13Wait limit" setting whenever a drop mode is enabled
    // (instead of showing but greying the wait limit setting)"): the Lateness limit, the same controls in the same places as the
    // Wait limit's; refresh shows one set at a time. Ticked: a message more than this late is dropped (Sonivox's late_drop_ms).
    if (late_drop_row) {
        if (now.late_drop_ms != 0) ui->late_remembered_ms = now.late_drop_ms;
        ui->late_tick = f.check(late_text.c_str(), compact ? X : 290, limit_row_y + 3, limit_tick_w, now.late_drop_ms != 0, [ui, get, set](bool on) {
            output::EventBufferSettings s = get();
            if (!on && s.late_drop_ms != 0) ui->late_remembered_ms = s.late_drop_ms;   // unticking keeps the time for the next tick
            s.late_drop_ms = on ? ui->late_remembered_ms : 0;
            set(s);
            ui->refresh();
        });
        ui->late = f.combo(late_items, output::late_drop_list_index(ui->late_remembered_ms), limit_list_x, limit_row_y, limit_list_w, [ui, get, set](int i) {
            if (i >= output::kLateDropListCount) {   // "Custom...": the time box beside (compact) or under the list takes the time
                ui->late_custom_open = true;
                ui->refresh();
                SetFocus(ui->late_custom);
                SendMessageW(ui->late_custom, EM_SETSEL, 0, -1);
                return;
            }
            ui->late_custom_open = false;
            output::EventBufferSettings s = get();
            s.late_drop_ms = output::late_drop_list_ms()[i < 0 ? 2 : i];
            ui->late_remembered_ms = s.late_drop_ms;
            set(s);
            ui->refresh();
        });
        int lateId = 0;
        const std::wstring late_unit_text = L"ms (10 to 10000)";
        ui->late_custom = f.make(L"EDIT", std::to_wstring(ui->late_remembered_ms).c_str(), WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER, custom_x, custom_y, 60, 22, &lateId, WS_EX_CLIENTEDGE);
        SendMessageW(ui->late_custom, EM_SETLIMITTEXT, 5, 0);
        ui->late_unit = f.label(late_unit_text.c_str(), compact ? custom_x + 64 : 442, compact ? custom_y + 4 : y + 2, compact ? label_width_design(f.ctx, late_unit_text) : 96);
        f.on_command[lateId] = [ui, get, set, show_used](int code) {
            if (code == EN_KILLFOCUS) { show_used(ui->late_custom, ui->late_remembered_ms); return; }
            if (code != EN_CHANGE || !ui->late_custom_open) return;
            wchar_t t[16] = {};
            GetWindowTextW(ui->late_custom, t, 15);
            const long v = std::wcstol(t, nullptr, 10);
            if (v < static_cast<long>(output::EventBufferSettings::kLateDropMinMs) || v > static_cast<long>(output::EventBufferSettings::kLateDropMaxMs)) return;
            output::EventBufferSettings s = get();
            if (s.late_drop_ms == 0 || s.late_drop_ms == static_cast<uint32_t>(v)) return;   // as the Wait limit's
            s.late_drop_ms = static_cast<uint32_t>(v);
            ui->late_remembered_ms = s.late_drop_ms;
            set(s);
        };
    }
    if (!compact) y += note_h;
    // (P1-4, project decision of 11-18): "Keep each audio block on time", a tick box.
    // used with every "When full" choice (no greying any more); the note beside it says what happens with the choice
    // made, and the box has the help as its tooltip. The synth reads it at every audio block, at once, also while playing.
    if (keep_block_row) {
        const std::wstring keep_text = synth_word(app::UiWord::KeepBlockOnTime);
        ui->keep = f.check(keep_text.c_str(), X, y, compact ? std::max(label_width_design(f.ctx, keep_text) + 20, tick_width_design(f.ctx, { keep_text })) : 230, now.keep_block_on_time, [ui, get, set](bool on) {
            output::EventBufferSettings s = get();
            s.keep_block_on_time = on;
            set(s);
            ui->refresh();
        });
        static const std::wstring keep_help = synth_word(app::UiWord::KeepBlockOnTimeHelp);   // the tooltip keeps a pointer to it
        ui->tip_keep = keep_help;
        if (compact) {   // the note beside the box is a line of the tooltip (set by refresh)
        } else {
        ui->keep_note = f.label(L"", 250, y + 3, 288, fh + 2);
        f.colors[ui->keep_note] = GetSysColor(COLOR_GRAYTEXT);
        HWND tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0,
            f.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (tip) {
            SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, 420);
            ui::set_hover_tip_delays(tip);
            TOOLINFOW ti = {};
            ti.cbSize = sizeof(ti);
            ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = GetParent(ui->keep);
            ti.uId = reinterpret_cast<UINT_PTR>(ui->keep);
            ti.lpszText = const_cast<wchar_t*>(keep_help.c_str());
            SendMessageW(tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        }
        }
        y += 26;
    }

    // Row 4: when the synth takes events.
    const std::wstring intake_text = synth_word(app::UiWord::TakeEvents, L":");
    const int intake_more = label_more(intake_text, 78);
    HWND intake_label = f.label(intake_text.c_str(), X, y + 4, 78 + intake_more);
    const std::vector<std::wstring> intake_items = { synth_choice(app::UiWord::TakeEvents, 0, 0), synth_choice(app::UiWord::TakeEvents, 1, 0), synth_choice(app::UiWord::TakeEvents, 2, 0) + L", every" };
    const int intake_w = compact ? list_width_design(f.ctx, intake_items) : 170;
    ui->intake = f.combo(intake_items, static_cast<int>(now.intake), X + 80 + intake_more, y, intake_w,
        [ui, get, set](int i) {
            output::EventBufferSettings s = get();
            s.intake = static_cast<output::IntakeMode>(i < 0 || i > 2 ? 0 : i);
            set(s);
            ui->refresh();
        });
    char stepText[32];
    if (now.intake_step_us % 1000 == 0) std::snprintf(stepText, sizeof stepText, "%u", now.intake_step_us / 1000);
    else std::snprintf(stepText, sizeof stepText, "%.2f", now.intake_step_us / 1000.0);
    int stepId = 0;
    if (compact) {
        // the step is a scrub-or-type box in milliseconds (0.5 to 50; the value is microseconds) with the list of common steps
        ui->step = f.scrub(now.intake_step_us, output::EventBufferSettings::kStepMinUs, output::EventBufferSettings::kStepMaxUs,
            X + 80 + intake_more + intake_w + 6, y, 56, 22, true, [ui, get, set](int64_t us) {
                output::EventBufferSettings s = get();
                if (s.intake_step_us != static_cast<uint32_t>(us)) { s.intake_step_us = static_cast<uint32_t>(us); set(s); }
                ui->refresh();
            }, [get] {
                ui::CommonList l;
                const output::EventBufferSettings s = get();
                l.entries = app::common_values(app::CommonBox::EventBufferStepUs, output::EventBufferSettings::kStepMinUs, output::EventBufferSettings::kStepMaxUs,
                                               output::EventBufferSettings::kStepDefaultUs, s.intake_step_us);
                l.selected = app::common_index_of(l.entries, s.intake_step_us);
                return l;
            }, [](int64_t us) { return widen_ascii(app::common_value_step_ms_text(us).c_str()); },
            [](const std::wstring& t, int64_t& us) { const uint32_t v = parse_step_us(t.c_str()); us = v; return v != 0; });
    } else {
    ui->step = f.make(L"EDIT", widen_ascii(stepText).c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 270, y, 56, 22, &stepId, WS_EX_CLIENTEDGE);
    SendMessageW(ui->step, EM_SETLIMITTEXT, 8, 0);
    // double-click for a list of common steps (shown in milliseconds, as the box is); a pick is applied as typing it is
    ui::attach_common_values(ui->step, [get] {
        ui::CommonList l;
        const output::EventBufferSettings s = get();
        l.entries = app::common_values(app::CommonBox::EventBufferStepUs, output::EventBufferSettings::kStepMinUs, output::EventBufferSettings::kStepMaxUs,
                                       output::EventBufferSettings::kStepDefaultUs, s.intake_step_us);
        l.selected = app::common_index_of(l.entries, s.intake_step_us);
        return l;
    }, [ui](const app::CommonEntry& e) { SetWindowTextW(ui->step, widen_ascii(app::common_value_box_text(app::CommonBox::EventBufferStepUs, e.value).c_str()).c_str()); });
    }
    const std::wstring step_text = L"ms (0.5 to 50)";
    ui->step_unit = f.label(step_text.c_str(), compact ? X + 80 + intake_more + intake_w + 6 + 60 : 332, y + 4, compact ? label_width_design(f.ctx, step_text) : 120);
    y += row_pitch(ui->intake);

    // Row 5: how a taken event is placed in time.
    const int timing_more = label_more(L"Timing:", 56);
    HWND timing_label = f.label(L"Timing:", X, y + 4, 56 + timing_more);
    const std::vector<std::wstring> timing_items = { L"Even (default)", L"Bursts" };
    ui->timing = f.combo(timing_items, now.timing == output::EventTiming::Bursts ? 1 : 0, X + 58 + timing_more, y, compact ? list_width_design(f.ctx, timing_items) : 130, [ui, get, set](int i) {
        output::EventBufferSettings s = get();
        s.timing = i == 1 ? output::EventTiming::Bursts : output::EventTiming::Even;
        set(s);
        ui->refresh();
    });
    if (!compact) f.label(L"Even spreads slowed notes out evenly; Bursts plays them in groups.", 210, y + 4, 328);
    y += row_pitch(ui->timing);

    // Row 6: the ceiling, live.
    ui->ceiling = f.label(L"", X, y, W, compact ? two : fh + 2);
    y += compact ? two + 4 : fh + 6;
    if (!compact) {
        const int noteH = when_full_note_height(f.ctx);   // (P2-2): the whole note shows, also at 100 %
        f.label(kWhenFullNote, 14, y, 524, noteH);
        y += noteH + 10;
    }

    // the explanations and short notes are tooltips on the Sonivox page (compact), each on the control and its label.
    if (compact) {
        static const std::wstring when_full_tip = std::wstring(kWhenFullNote);
        f.tip(ui->size, L"How many MIDI messages can wait for the synth. 4096 is the usual size; a larger one helps when very dense songs lose notes. "
              L"One place always stays free, so 4096 holds 4095 messages, and sizes 1 and 2 both hold one. With \"Wait so nothing is "
              L"missed\", a very small size slows the song down the most. Press Apply to use a new size, also while a song plays.", size_label);
        f.tip(reset_button, L"Puts the usual size, 4096, in the box. Press Apply to use it.");
        f.tip(ui->apply, L"Uses the size in the box, also while a song plays. The button is grey when that size is already in use or is not allowed.");
        f.tip(ui->memory, L"How much memory this size takes. From one eighth of the computer's memory you are told how much is left for Windows; more "
              L"than one quarter is not allowed.");
        f.tip(ui->full, L"What happens when the event buffer is full. " + when_full_tip, full_label);
        ui->tip_limit = L"The longest the song is held each time the event buffer is full; after that the message is dropped and counted. Choose 0.5 s, 1 s, 2 s (the default), 5 s, 10 s or Custom... from 50 ms to 10 s. Untick the box for no limit. "
                        L"Stop, Pause and closing always end a wait at once.";
        f.tip(ui->limit_tick, ui->tip_limit);
        f.tip(ui->limit, ui->tip_limit);
        f.tip(ui->custom, L"The wait limit in milliseconds, from 50 to 10000. It is used as soon as you type a valid number.", ui->custom_unit);
        if (ui->late_tick) {   // the help of the word table, as Android's
            ui->tip_late = synth_word(app::UiWord::LatenessLimitHelp);
            f.tip(ui->late_tick, ui->tip_late);
            f.tip(ui->late, ui->tip_late);
            f.tip(ui->late_custom, L"The lateness limit in milliseconds, from 10 to 10000. It is used as soon as you type a valid number.", ui->late_unit);
        }
        if (ui->keep) f.tip(ui->keep, ui->tip_keep);
        f.tip(ui->intake, L"When the synth takes the waiting events out of the event buffer. Immediately is the usual choice. With Wait and a small "
              L"buffer, \"Per audio block\" slows the song down much more. \"Steadily\" takes events at the interval you type, 0.5 to "
              L"50 ms, and each time at most as many as the buffer can hold.", intake_label);
        f.tip(ui->step, L"How often events are taken: every 0.5 to 50 ms. Used only with \"Steadily\".", ui->step_unit);
        f.tip(timing_label, L"How slowed-down music sounds. Even spreads its notes out evenly; Bursts plays all notes that were taken together at the same "
              L"moment.");
        f.tip(ui->timing, L"How slowed-down music sounds. Even spreads its notes out evenly; Bursts plays all notes that were taken together at the same "
              L"moment.");
        f.tip(ui->ceiling, L"The most events the synth can take every second with these settings.");
    }

    ui->refresh = [u = ui.get(), form, get] {   // (a plain pointer: the function lives inside the structure it uses)
        EvUi* ui = u;
        const output::EventBufferSettings s = get();
        wchar_t text[32] = {};
        GetWindowTextW(ui->size, text, 31);
        const output::SizeVerdict v = output::judge_event_buffer_size(narrow_ascii(text));
        // The size row.
        EnableWindow(ui->apply, v.applicable() && v.size != s.size);
        std::wstring mem = v.applicable() ? widen_ascii(v.memory_text) : std::wstring();
        SetWindowTextW(ui->memory, mem.c_str());
        std::wstring say = widen_ascii(v.text);
        COLORREF col = v.level == output::SizeVerdict::Refuse ? kBad : kWarning;
        if (v.level == output::SizeVerdict::Ok) {
            const uint32_t holds = output::event_buffer_holds(v.size);
            say = v.size <= 1 ? L"Up to 1 event waits for the synth, the same as size 2. Largest size here: " + widen_ascii(output::group_digits(output::max_event_buffer_size())) + L"."
                              : L"Up to " + widen_ascii(output::group_digits(holds)) + (holds == 1 ? L" event waits" : L" events wait") + L" for the synth (one place stays free). Largest size here: " +
                                widen_ascii(output::group_digits(output::max_event_buffer_size())) + L".";
            col = GetSysColor(COLOR_WINDOWTEXT);
        }
        if (!ui->memory_failed_text.empty()) {
            if (ui->memory_failed_text == text) { say = kNoMemorySentence; col = kBad; }
            else ui->memory_failed_text.clear();   // the size was changed: the sentence has done its job
        }
        SetWindowTextW(ui->verdict, say.c_str());
        form->colors[ui->verdict] = col;
        InvalidateRect(ui->verdict, nullptr, TRUE);
        // the typed size itself is orange at 1 or 2 (a size that is not a number keeps the usual text)
        {
            const COLORREF want = v.applicable() ? event_buffer_size_text(v.size) : GetSysColor(COLOR_WINDOWTEXT);
            auto have = form->colors.find(ui->size);
            if (have == form->colors.end() || have->second != want) { form->colors[ui->size] = want; InvalidateRect(ui->size, nullptr, TRUE); }
        }
        // Wait limit only matters when waiting; the step only when steady.
        const bool waits = s.when_full == output::WhenFull::Wait;
        // (P1-5): the tick box, the list (on the limit in use, or the remembered one while unticked) and the custom box
        if (s.wait_limit_ms != 0) ui->remembered_ms = s.wait_limit_ms;
        const bool limited = s.wait_limit_ms != 0;
        if ((SendMessageW(ui->limit_tick, BM_GETCHECK, 0, 0) == BST_CHECKED) != limited) SendMessageW(ui->limit_tick, BM_SETCHECK, limited ? BST_CHECKED : BST_UNCHECKED, 0);
        const int li = output::wait_limit_list_index(ui->remembered_ms);
        const bool custom = ui->custom_open || li >= output::kWaitLimitListCount;
        const int shown_index = custom ? output::kWaitLimitListCount : li;
        ui->custom_open = custom;   // a window opened with a saved custom time shows the box, so typing in it must count
        if (SendMessageW(ui->limit, CB_GETCURSEL, 0, 0) != shown_index) SendMessageW(ui->limit, CB_SETCURSEL, shown_index, 0);
        if (GetFocus() != ui->custom) SetWindowTextW(ui->custom, std::to_wstring(ui->remembered_ms).c_str());
        EnableWindow(ui->limit_tick, waits);
        EnableWindow(ui->limit, waits && limited);
        ShowWindow(ui->custom, waits && custom ? SW_SHOWNA : SW_HIDE);
        ShowWindow(ui->custom_unit, waits && custom ? SW_SHOWNA : SW_HIDE);
        EnableWindow(ui->custom, waits && limited);
        EnableWindow(ui->custom_unit, waits && limited);
        // (project decision of 12-13): where there is a Lateness limit, a Drop choice shows it in the Wait limit's place
        // (one set of controls at a time, neither greyed); Wait shows the Wait limit. Elsewhere the Wait limit greys as before.
        if (ui->late_tick) {
            const UINT wait_show = waits ? SW_SHOWNA : SW_HIDE, late_show = waits ? SW_HIDE : SW_SHOWNA;
            ShowWindow(ui->limit_tick, wait_show);
            ShowWindow(ui->limit, wait_show);
            if (s.late_drop_ms != 0) ui->late_remembered_ms = s.late_drop_ms;
            const bool late_on = s.late_drop_ms != 0;
            if ((SendMessageW(ui->late_tick, BM_GETCHECK, 0, 0) == BST_CHECKED) != late_on) SendMessageW(ui->late_tick, BM_SETCHECK, late_on ? BST_CHECKED : BST_UNCHECKED, 0);
            const int lli = output::late_drop_list_index(ui->late_remembered_ms);
            const bool late_custom = ui->late_custom_open || lli >= output::kLateDropListCount;
            const int late_shown = late_custom ? output::kLateDropListCount : lli;
            ui->late_custom_open = late_custom;   // as the Wait limit's
            if (SendMessageW(ui->late, CB_GETCURSEL, 0, 0) != late_shown) SendMessageW(ui->late, CB_SETCURSEL, late_shown, 0);
            if (GetFocus() != ui->late_custom) SetWindowTextW(ui->late_custom, std::to_wstring(ui->late_remembered_ms).c_str());
            ShowWindow(ui->late_tick, late_show);
            ShowWindow(ui->late, late_show);
            ShowWindow(ui->late_custom, !waits && late_custom ? SW_SHOWNA : SW_HIDE);
            ShowWindow(ui->late_unit, !waits && late_custom ? SW_SHOWNA : SW_HIDE);
            EnableWindow(ui->late, late_on);
            EnableWindow(ui->late_custom, late_on);
            EnableWindow(ui->late_unit, late_on);
            if (ui->limit_note) SetWindowTextW(ui->limit_note, L"");
            else if (ui->compact) { form->tip(ui->limit_tick, ui->tip_limit); form->tip(ui->limit, ui->tip_limit); }
        } else if (ui->limit_note) SetWindowTextW(ui->limit_note, waits ? L"" : synth_word(app::UiWord::UsedOnlyByWait).c_str());   //
        else if (ui->compact) {   // the note is a line of the tooltip while the limit is greyed
            const std::wstring text = waits ? ui->tip_limit : ui->tip_limit + L"\n\n" + synth_word(app::UiWord::UsedOnlyByWait) + L".";
            form->tip(ui->limit_tick, text);
            form->tip(ui->limit, text);
        }
        // (P1-4); used with every "When full" choice; the note says what happens to what does
        // not fit with the choice made
        if (ui->keep) {
            if ((SendMessageW(ui->keep, BM_GETCHECK, 0, 0) == BST_CHECKED) != s.keep_block_on_time) SendMessageW(ui->keep, BM_SETCHECK, s.keep_block_on_time ? BST_CHECKED : BST_UNCHECKED, 0);
            const wchar_t* note = waits ? L"The sound stays on time; the song slows down instead." : L"The sound stays on time; what does not fit is dropped.";
            if (ui->keep_note) SetWindowTextW(ui->keep_note, waits ? L"(the sound stays on time; the song slows down instead)" : L"(the sound stays on time; what does not fit is dropped)");
            else if (ui->compact) form->tip(ui->keep, std::wstring(note) + L"\n\n" + ui->tip_keep);   // the note is a line of the tooltip
        }
        const bool steady = s.intake == output::IntakeMode::Steady;
        EnableWindow(ui->step, steady);
        EnableWindow(ui->step_unit, steady);
        // The ceiling, for the typed step and size when they are valid.
        output::EventBufferSettings c = s;
        if (v.applicable()) c.size = v.size;
        wchar_t st[32] = {};
        GetWindowTextW(ui->step, st, 31);
        const uint32_t us = parse_step_us(st);
        std::wstring line;
        if (steady && us == 0) {
            line = L"Type a time from 0.5 to 50 ms.";
            form->colors[ui->ceiling] = kBad;
        } else {
            if (steady) c.intake_step_us = us;
            line = widen_ascii(output::describe_intake_ceiling(c));
            form->colors[ui->ceiling] = GetSysColor(COLOR_WINDOWTEXT);
        }
        SetWindowTextW(ui->ceiling, line.c_str());
        InvalidateRect(ui->ceiling, nullptr, TRUE);
        if (ui->compact) synth_form_update_tips(*form);   // the custom box shows and hides
    };
    if (!compact) f.on_command[sizeId] = [ui](int code) { if (code == EN_CHANGE) ui->refresh(); };
    if (!compact) f.on_command[stepId] = [ui, get, set](int code) {
        if (code != EN_CHANGE) return;
        wchar_t st[32] = {};
        GetWindowTextW(ui->step, st, 31);
        const uint32_t us = parse_step_us(st);
        if (us) {
            output::EventBufferSettings s = get();
            if (s.intake_step_us != us) { s.intake_step_us = us; set(s); }
        }
        ui->refresh();
    };
    ui->refresh();
    // the controls without a label just before them get a name for screen readers (the words of the Linux page)
    const std::wstring limit_name = synth_word(app::UiWord::WaitLimit), late_name = synth_word(app::UiWord::LatenessLimit);
    for (HWND c : { ui->limit_tick, ui->limit }) name_tick(c, limit_name);
    name_tick(ui->custom, limit_name + L" in milliseconds");
    for (HWND c : { ui->late_tick, ui->late }) name_tick(c, late_name);
    name_tick(ui->late_custom, late_name + L" in milliseconds");
    name_tick(ui->step, L"Milliseconds between two takes, used with Steadily");
    // the settings were changed elsewhere (the Synth app's BASSMIDI mode has rows of its own for the same settings, and a
    // reset there): the rows show the ones in force. A size typed here and not applied yet stays unless the size itself was changed.
    f.follows.push_back([ui, get] {
        if (!IsWindow(ui->size) || !(GetWindowLongW(ui->size, GWL_STYLE) & WS_VISIBLE)) return;   // (rows hidden by the other mode stay hidden; renewed when shown)
        const output::EventBufferSettings s = get();
        if (s == ui->shown) return;
        const auto typing = [&](HWND box) { return ui->compact ? (GetWindowLongW(box, GWL_STYLE) & ES_READONLY) == 0 || ui::scrub_field_scrubbing(box) : GetFocus() == box; };
        const output::EventBufferSettings before = ui->shown;
        ui->shown = s;
        if (s.size != before.size && !typing(ui->size)) {
            if (ui->compact) ui::scrub_field_set_value(ui->size, s.size);
            else SetWindowTextW(ui->size, std::to_wstring(s.size).c_str());
        }
        if (s.intake_step_us != before.intake_step_us && !typing(ui->step)) {
            if (ui->compact) ui::scrub_field_set_value(ui->step, s.intake_step_us);
            else SetWindowTextW(ui->step, widen_ascii(app::common_value_box_text(app::CommonBox::EventBufferStepUs, s.intake_step_us)).c_str());
        }
        SendMessageW(ui->full, CB_SETCURSEL, full_index(s.when_full), 0);
        SendMessageW(ui->intake, CB_SETCURSEL, static_cast<WPARAM>(s.intake), 0);
        SendMessageW(ui->timing, CB_SETCURSEL, s.timing == output::EventTiming::Bursts ? 1 : 0, 0);
        if (s.wait_limit_ms != before.wait_limit_ms && GetFocus() != ui->custom) ui->custom_open = false;
        if (s.late_drop_ms != before.late_drop_ms && GetFocus() != ui->late_custom) ui->late_custom_open = false;
        ui->refresh();
    });
}



} // namespace win32
} // namespace midibn
