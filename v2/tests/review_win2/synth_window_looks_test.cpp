// the Sonivox window at 75, 100, 150 and 200 %: texts cut off, controls over each other, the keyboard's order, names for screen
// readers. No sound, no device. Run it on the hidden desktop.
//   synth_window_looks_test <an existing folder for the pictures> [cut]      exit 0 = pass, 1 = fail, 2 = could not run
//   synth_window_looks_test <folder> app <MIDIBottleneckSynth.exe> <mode> [scale %] [small|low|end|advanced]    the Synth app itself (small: made as small as it can be; low: on a made-up 768-pixel screen; end: ADVANCED open, scrolled to its end; advanced: its rows from the heading to the end, a screenful a picture) (sonivox, bassmidi, or own in a build that has it), nothing pressed or saved
//   "cut" makes one label too narrow and puts one button over another: the test must then fail (a trial of the test itself).
#include "sonivox_panel.h"
#include "sonivox_win_output.h"
#include "synth_form_internal.h"
#include "ui_common.h"
#include "screen_reader_names.h"
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
using namespace midibn;
using namespace midibn::synths;
using namespace midibn::win32;

namespace {
int g_failed = 0;
class Host : public SonivoxPanelHost {
public:
    SonivoxWinOutput out;
    std::wstring file;
    SonivoxWinOutput& output() override { return out; }
    void save() override {}
    const std::wstring& settings_file() const override { return file; }
    std::wstring title() const override { return L"Built-in synth (Sonivox)"; }
    bool sending() const override { return false; }
    bool in_use() const override { return true; }
    void status_message(const std::wstring&) override {}
};
struct Ctl { HWND h, parent; std::wstring cls, text; RECT r; LONG style; };
BOOL CALLBACK gather(HWND h, LPARAM l)
{
    if (!IsWindowVisible(h)) return TRUE;
    Ctl c;
    c.h = h; c.parent = GetParent(h);
    wchar_t cls[64] = {}, t[1200] = {};
    GetClassNameW(h, cls, 64);
    if (GetParent(h) && GetClassNameW(GetParent(h), t, 60) && lstrcmpiW(t, L"ComboBox") == 0) return TRUE;
    t[0] = 0;
    SendMessageW(h, WM_GETTEXT, 1200, reinterpret_cast<LPARAM>(t));
    c.cls = cls; c.text = t; c.style = GetWindowLongW(h, GWL_STYLE);
    GetWindowRect(h, &c.r);
    reinterpret_cast<std::vector<Ctl>*>(l)->push_back(c);
    return TRUE;
}
bool is(const Ctl& c, const wchar_t* cls) { return lstrcmpiW(c.cls.c_str(), cls) == 0; }
std::wstring who(const Ctl& c) { return c.cls + L" \"" + c.text.substr(0, 60) + L"\""; }
std::string plain(const std::wstring& w) { std::string s; for (wchar_t c : w) s += c < 128 ? static_cast<char>(c) : '?'; return s; }
void fault(int scale, const char* what, const std::wstring& which) { ++g_failed; std::printf("FAIL %d %%: %s: %s\n", scale, what, plain(which).c_str()); }

bool picture(HWND w, const std::wstring& file)
{
    RECT r;
    GetWindowRect(w, &r);
    const int cx = r.right - r.left, cy = r.bottom - r.top;
    HDC s = GetDC(nullptr), m = CreateCompatibleDC(s);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = cx; bi.bmiHeader.biHeight = cy; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(s, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(m, b);
    const bool got = PrintWindow(w, m, 0) != 0;
    GdiFlush();
    BITMAPFILEHEADER fh = {};
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bi.bmiHeader; fh.bfSize = fh.bfOffBits + static_cast<DWORD>(cx * cy * 4);
    FILE* f = got ? _wfopen(file.c_str(), L"wb") : nullptr;
    if (f) { fwrite(&fh, sizeof fh, 1, f); fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f); fwrite(bits, 4, static_cast<size_t>(cx) * cy, f); fclose(f); }
    SelectObject(m, old); DeleteObject(b); DeleteDC(m); ReleaseDC(nullptr, s);
    return f != nullptr;
}

void judge(HWND w, ui::UiContext& ctx, int scale)
{
    std::vector<Ctl> all;
    EnumChildWindows(w, gather, reinterpret_cast<LPARAM>(&all));
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, ctx.ui_font());
    int texts = 0, named = 0;
    for (const Ctl& c : all) {
        const int cw = c.r.right - c.r.left, ch = c.r.bottom - c.r.top;
        if (c.text.empty() || cw <= 0) continue;
        if (is(c, L"Static")) {
            const LONG type = c.style & SS_TYPEMASK;
            if (type > SS_RIGHT && type != SS_LEFTNOWORDWRAP) continue;
            if (c.style & SS_ELLIPSISMASK) continue;
            std::wstring words = c.text;   // an empty last line shows nothing
            while (!words.empty() && (words.back() == L'\r' || words.back() == L'\n')) words.pop_back();
            RECT need = { 0, 0, cw, 0 };
            const bool one = ch < 2 * ctx.font_height() - 2;
            DrawTextW(dc, words.c_str(), -1, &need, DT_CALCRECT | DT_EXPANDTABS | (one ? DT_SINGLELINE : DT_WORDBREAK) | ((c.style & SS_NOPREFIX) ? DT_NOPREFIX : 0));
            ++texts;
            if (need.right > cw || need.bottom > ch + 1) fault(scale, "text cut off", who(c) + L" needs " + std::to_wstring(need.right) + L"x" + std::to_wstring(need.bottom) + L", has " + std::to_wstring(cw) + L"x" + std::to_wstring(ch));
        } else if (is(c, L"Button")) {
            const LONG type = c.style & BS_TYPEMASK;
            if (type == BS_GROUPBOX || type == BS_OWNERDRAW) continue;
            const bool push = type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON;
            SIZE need = {};
            if (!push && (c.style & BS_MULTILINE)) continue;
            GetTextExtentPoint32W(dc, c.text.c_str(), static_cast<int>(c.text.size()), &need);
            ++texts;
            const int room = push ? cw - 6 : cw - GetSystemMetrics(SM_CXMENUCHECK) - 3;
            if (need.cx > room) fault(scale, "text cut off", who(c) + L" needs " + std::to_wstring(need.cx) + L", has " + std::to_wstring(room));
        } else if (is(c, L"ComboBox") && !(c.style & CBS_OWNERDRAWFIXED)) {
            SIZE need = {};
            GetTextExtentPoint32W(dc, c.text.c_str(), static_cast<int>(c.text.size()), &need);
            ++texts;
            const int room = cw - GetSystemMetrics(SM_CXVSCROLL) - 6;
            if (need.cx > room) fault(scale, "chosen line cut off", who(c) + L" needs " + std::to_wstring(need.cx) + L", has " + std::to_wstring(room));
        }
    }
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    for (size_t i = 0; i < all.size(); ++i)
        for (size_t k = i + 1; k < all.size(); ++k) {
            const Ctl &a = all[i], &b = all[k];
            if (a.parent != b.parent) continue;
            const auto skip = [](const Ctl& c) { return (is(c, L"Button") && (c.style & BS_TYPEMASK) == BS_GROUPBOX) || (is(c, L"Static") && c.text.empty()) || is(c, sfi::kViewClass); };
            if (skip(a) || skip(b)) continue;
            RECT x;
            if (IntersectRect(&x, &a.r, &b.r) && x.right - x.left > 2 && x.bottom - x.top > 2)
                fault(scale, "one over the other", who(a) + L" and " + who(b) + L" by " + std::to_wstring(x.right - x.left) + L"x" + std::to_wstring(x.bottom - x.top));
        }
    // names, and the keyboard's order: within a column no step goes up (a new column or the pinned buttons start again at the top)
    std::vector<HWND> stops;
    HWND first = GetNextDlgTabItem(w, nullptr, FALSE);
    for (HWND h = first; h && stops.size() < 300; h = GetNextDlgTabItem(w, h, FALSE)) { if (!stops.empty() && h == first) break; stops.push_back(h); }
    const Ctl* before = nullptr;
    for (HWND h : stops) {
        const Ctl* c = nullptr;
        for (const Ctl& a : all) if (a.h == h) c = &a;
        if (!c) continue;
        std::wstring n = uia_name(h);
        if (n.empty()) n = msaa_name(h);
        if (n.empty()) fault(scale, "no name for screen readers", who(*c) + L" at " + std::to_wstring(c->r.left) + L"," + std::to_wstring(c->r.top)); else ++named;
        if (before && before->parent == c->parent && c->r.bottom <= before->r.top && c->r.left < before->r.right && before->r.left < c->r.right)
            fault(scale, "the Tab key goes up", who(*before) + L" to " + who(*c));
        before = c;
    }
    std::printf("     %d %%: %zu controls, %d texts measured, %zu Tab stops, %d with a name\n", scale, all.size(), texts, stops.size(), named);
    std::fflush(stdout);
}

struct Pick { DWORD pid; HWND found; };
BOOL CALLBACK of_process(HWND h, LPARAM l)
{
    Pick& p = *reinterpret_cast<Pick*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    if (pid != p.pid || lstrcmpW(cls, L"MidiBnSynthForm") != 0 || !IsWindowVisible(h)) return TRUE;
    p.found = h;
    return FALSE;
}
// the window made as narrow and as low as it can be: all pinned rows inside it, room for at least three setting rows (80 units)
// between them (a 768-pixel screen, 728 above its taskbar: on_low_screen).
void smallest(HWND w, int scale)
{
    SetWindowPos(w, nullptr, 0, 0, 1, 1, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Sleep(700);
    RECT o = {}, c = {};
    GetWindowRect(w, &o);
    GetClientRect(w, &c);
    int room = -1;
    for (HWND h = GetWindow(w, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (!IsWindowVisible(h)) continue;
        const RECT r = sfi::child_rect(h, w);
        wchar_t cls[64] = {}, text[80] = {};
        GetClassNameW(h, cls, 64);
        SendMessageTimeoutW(h, WM_GETTEXT, 80, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 1000, nullptr);
        const std::wstring name = std::wstring(cls) + L" '" + text + L"' at " + std::to_wstring(r.top) + L" to " + std::to_wstring(r.bottom) + L" of " + std::to_wstring(c.bottom);
        if (lstrcmpW(cls, sfi::kViewClass) == 0) room = r.bottom - r.top;
        if (r.bottom > r.top && (r.top < 0 || r.bottom > c.bottom || r.right > c.right)) fault(scale, "outside the smallest window", name);
        if (lstrcmpW(cls, sfi::kViewClass) != 0)
            for (HWND k = GetWindow(h, GW_HWNDNEXT); k; k = GetWindow(k, GW_HWNDNEXT)) {
                const RECT q = sfi::child_rect(k, w);
                wchar_t other[64] = {};
                GetClassNameW(k, other, 64);
                RECT x;
                if (IsWindowVisible(k) && lstrcmpW(other, sfi::kViewClass) == 0 && IntersectRect(&x, &r, &q)) fault(scale, "the settings lie over a pinned row", name);
            }
    }
    std::printf("     smallest window %ld x %ld, room for the settings %d\n", o.right - o.left, o.bottom - o.top, room);
    if (room < 80 * scale / 100) fault(scale, "no room for the settings", std::to_wstring(room) + L" pixels high");
}
// the app was started with --screen 1366x728 at 0,500, so low that it had to move up: the whole window is on that screen, the
// settings have room, and every control is reached by the Tab key, by the wheel (also over the volume) and by the scroll bar.
HWND the_view(HWND w) { return FindWindowExW(w, nullptr, sfi::kViewClass, nullptr); }
int scrolled(HWND v) { SCROLLINFO si = { sizeof si, SIF_POS }; GetScrollInfo(v, SB_VERT, &si); return si.nPos; }
bool inside(HWND h, HWND v)
{
    RECT r = {}, c = {};
    GetWindowRect(h, &r);
    GetWindowRect(v, &c);
    return r.bottom > r.top && r.top >= c.top && (r.bottom <= c.bottom || r.bottom - r.top > c.bottom - c.top);
}
void on_low_screen(HWND w, int scale)
{
    RECT o = {}, vr = {};
    GetWindowRect(w, &o);
    HWND v = the_view(w);
    if (!v) { fault(scale, "no scrolling part", L""); return; }
    GetClientRect(v, &vr);
    std::printf("     low screen: window from %ld to %ld of 728, room for the settings %ld\n", o.top, o.bottom, vr.bottom);
    if (o.top < 0 || o.bottom > 728) fault(scale, "the window is not whole on the low screen", std::to_wstring(o.top) + L" to " + std::to_wstring(o.bottom));
    if (vr.bottom < 80 * scale / 100) fault(scale, "no room for the settings on the low screen", std::to_wstring(vr.bottom) + L" pixels high");
    // the Tab key, once round the page
    int steps = 0, missed = 0;
    HWND h = GetNextDlgTabItem(w, nullptr, FALSE);
    const HWND first = h;
    for (; h && steps < 200; ++steps) {
        PostMessageW(h, WM_KEYDOWN, VK_TAB, 0x000F0001);
        PostMessageW(h, WM_KEYUP, VK_TAB, static_cast<LPARAM>(0xC00F0001));
        const HWND next = GetNextDlgTabItem(w, h, FALSE);
        GUITHREADINFO gi = {};
        gi.cbSize = sizeof gi;
        for (int i = 0; i < 40 && gi.hwndFocus != next; ++i) { Sleep(15); GetGUIThreadInfo(GetWindowThreadProcessId(w, nullptr), &gi); }
        Sleep(15);
        const bool there = gi.hwndFocus == next;
        if (!there || !inside(next, IsChild(v, next) ? v : w)) {
            wchar_t text[80] = {};
            GetWindowTextW(next, text, 80);
            if (++missed <= 5) fault(scale, there ? "Tab goes to a control that is not in sight" : "Tab does not reach a control", text);
        }
        h = next;
        if (h == first) { ++steps; break; }
    }
    std::printf("     %d Tab steps, %d missed\n", steps, missed);
    if (steps < 10) fault(scale, "hardly any Tab steps", std::to_wstring(steps));
    // the wheel, over the page and over the volume slider (which must keep its value)
    HWND slider = nullptr;
    for (HWND root : { w, v }) if (!slider) slider = FindWindowExW(root, nullptr, TRACKBAR_CLASSW, nullptr);
    const bool moves_with = slider && GetParent(slider) == v;
    SendMessageW(v, WM_VSCROLL, SB_TOP, 0);
    if (scrolled(v) != 0) fault(scale, "the scroll bar does not go to the top", L"");
    if (moves_with) {
        const LRESULT was = SendMessageW(slider, TBM_GETPOS, 0, 0);
        PostMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0);
        Sleep(300);
        if (scrolled(v) == 0) fault(scale, "the wheel over the volume does not scroll", L"");
        if (SendMessageW(slider, TBM_GETPOS, 0, 0) != was) fault(scale, "the wheel changed the volume", L"");
    }
    for (int i = 0; i < 80; ++i) SendMessageW(w, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0);
    const int by_wheel = scrolled(v);
    SendMessageW(v, WM_VSCROLL, SB_TOP, 0);
    SendMessageW(v, WM_VSCROLL, SB_BOTTOM, 0);
    std::printf("     header %s; the wheel scrolls to %d, the scroll bar to %d\n", moves_with ? "scrolls with the settings" : "stays", by_wheel, scrolled(v));
    if (by_wheel <= 0 || by_wheel != scrolled(v)) fault(scale, "the wheel does not reach the end", std::to_wstring(by_wheel) + L" of " + std::to_wstring(scrolled(v)));
    SendMessageW(v, WM_VSCROLL, SB_TOP, 0);
    Sleep(300);
}
// for the pictures: ADVANCED opened if it is closed, and the page at its end
void to_the_end(HWND w)
{
    HWND v = the_view(w);
    for (HWND h = v ? GetWindow(v, GW_CHILD) : nullptr; h; h = GetWindow(h, GW_HWNDNEXT)) {
        wchar_t text[80] = {};
        SendMessageTimeoutW(h, WM_GETTEXT, 80, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 1000, nullptr);
        if (wcsncmp(text, L"ADVANCED", 8) == 0 && IsWindowVisible(h)) { SendMessageW(h, BM_CLICK, 0, 0); break; }
    }
    Sleep(500);
    if (v) SendMessageW(v, WM_VSCROLL, SB_BOTTOM, 0);
    Sleep(500);
}
// the rows under ADVANCED, from the heading on: <name>-1.bmp, <name>-2.bmp ...
bool the_rows(HWND w, const std::wstring& name)
{
    to_the_end(w);
    HWND v = the_view(w), head = nullptr;
    for (HWND h = v ? GetWindow(v, GW_CHILD) : nullptr; h && !head; h = GetWindow(h, GW_HWNDNEXT)) {
        wchar_t text[80] = {};
        SendMessageTimeoutW(h, WM_GETTEXT, 80, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 1000, nullptr);
        if (wcsncmp(text, L"ADVANCED", 8) == 0 && IsWindowVisible(h)) head = h;
    }
    if (!head) { std::printf("ERROR: there is no ADVANCED heading\n"); return false; }
    RECT view = {}, r = {};
    GetWindowRect(v, &view);
    for (int i = 0; i < 400 && GetWindowRect(head, &r) && r.top < view.top; ++i) SendMessageW(v, WM_VSCROLL, SB_LINEUP, 0);
    for (int k = 1; k < 9; ++k) {
        Sleep(400);
        if (!picture(w, name + L"-" + std::to_wstring(k) + L".bmp")) return false;
        const int was = scrolled(v);
        SendMessageW(v, WM_VSCROLL, SB_PAGEDOWN, 0);
        if (scrolled(v) == was) { std::printf("     %d pictures of the rows\n", k); return true; }
    }
    return true;
}
int the_app(ui::UiContext& ctx, const std::wstring& folder, const wchar_t* exe, const std::wstring& mode, int scale, const std::wstring& way)
{
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES || (mode != L"sonivox" && mode != L"bassmidi" && mode != L"own") || scale < 50 || scale > 200) { std::printf("ERROR: name the Synth app, sonivox, bassmidi or own, and a scale from 50 to 200\n"); return 2; }
    std::wstring line = L"\"" + std::wstring(exe) + L"\" --mode " + mode + L" --no-save --stay-in-back --position 0," + (way == L"low" ? L"500 --screen 1366x728" : L"0") + L" --exit-after-ms 40000 --ui-scale " + std::to_wstring(scale) + L" " +
        (mode == L"sonivox" ? std::wstring(L"--null-sink") : L"--bass-folder \"" + folder + L"\"");   // (--null-sink would force Sonivox mode; no BASS in the folder: nothing plays)
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe, &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { std::printf("ERROR: the Synth app did not start\n"); return 2; }
    Pick p = { pi.dwProcessId, nullptr };
    for (int i = 0; i < 100 && !p.found; ++i) { Sleep(100); EnumWindows(of_process, reinterpret_cast<LPARAM>(&p)); }
    int rc = 2;
    ctx.set_scale(scale);   // the texts are measured with this program's font of the same size
    if (p.found) {
        Sleep(1500);
        wchar_t title[200] = {};
        SendMessageW(p.found, WM_GETTEXT, 200, reinterpret_cast<LPARAM>(title));
        std::printf("     title: %s\n", plain(title).c_str());
        const bool right = std::wstring(title).find(mode == L"sonivox" ? L"Sonivox" : mode == L"own" ? L"MIDIBottleneck mode" : L"BASSMIDI") != std::wstring::npos;
        if (!right) std::printf("ERROR: the window is in the other mode\n");
        if (way == L"small") smallest(p.found, scale);
        if (way == L"low") on_low_screen(p.found, scale);
        if (way == L"end") to_the_end(p.found);
        const bool rows = way != L"advanced" || the_rows(p.found, folder + L"\\app-" + mode + L"-" + std::to_wstring(scale) + L"-advanced");
        judge(p.found, ctx, scale);
        rc = !right || !rows ? 2 : picture(p.found, folder + L"\\app-" + mode + L"-" + std::to_wstring(scale) + (way.empty() ? L"" : L"-" + way) + L".bmp") ? 0 : 2;
        PostMessageW(p.found, WM_CLOSE, 0, 0);
    } else std::printf("ERROR: the Synth app shows no window\n");
    if (WaitForSingleObject(pi.hProcess, 8000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 3);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return rc;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2 || !(GetFileAttributesW(argv[1]) != INVALID_FILE_ATTRIBUTES && (GetFileAttributesW(argv[1]) & FILE_ATTRIBUTE_DIRECTORY))) { std::printf("ERROR: name an existing folder for the pictures\n"); return 2; }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX cc = { sizeof cc, ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&cc);
    ui::UiContext ctx;
    const std::wstring folder = argv[1];
    const std::wstring way = argc == 7 ? argv[6] : L"";
    if ((argc == 5 || argc == 6 || way == L"small" || way == L"low" || way == L"end" || way == L"advanced") && lstrcmpW(argv[2], L"app") == 0) {
        if (const int rc = the_app(ctx, folder, argv[3], argv[4], argc >= 6 ? _wtoi(argv[5]) : 100, way)) return rc;
    } else {
        const bool cut = argc > 2 && lstrcmpW(argv[2], L"cut") == 0;
        sfi::g_window_labels = false;   // separate label controls, so that each text can be measured (the picture is the same)
        for (int scale : { 75, 100, 150, 200 }) {
            ctx.set_scale(scale);
            Host h;
            SonivoxPanel p(h, &ctx);
            if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
            p.refresh();
            const HWND w = p.window();
            if (cut) {
                std::vector<Ctl> all;
                EnumChildWindows(w, gather, reinterpret_cast<LPARAM>(&all));
                HWND label = nullptr, one = nullptr, two = nullptr;
                for (const Ctl& c : all) {
                    if (is(c, L"Static") && c.text.size() > 8) label = c.h;
                    if (is(c, L"Button") && c.parent == w) { if (!one) one = c.h; else if (!two) two = c.h; }
                }
                if (!label || !one || !two) { std::printf("ERROR: nothing to spoil\n"); return 2; }
                SetWindowPos(label, nullptr, 0, 0, 9, 12, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                const RECT r = sfi::child_rect(one, w);
                SetWindowPos(two, nullptr, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            judge(w, ctx, scale);
            RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            if (!picture(w, folder + L"\\sonivox-" + std::to_wstring(scale) + L".bmp")) { std::printf("ERROR: no picture\n"); return 2; }
        }
    }
    std::printf("%d faults\n", g_failed);
    return g_failed ? 1 : 0;
}
