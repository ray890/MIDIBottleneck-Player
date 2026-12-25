// the Wait limit's and the Lateness limit's rows of the synth windows (synth_form.cpp, add_event_buffer_controls): a click on the
// words ticks the box, a time outside the limits does not stay in its box, and each control has a name for screen readers. No sound, no
// device. The clicks are messages to the test's own window. Run it on the hidden desktop.
//   synth_form_limit_test            exit 0 = pass, 1 = fail, 2 = could not run
#include "synth_form_internal.h"
#include "ui_common.h"
#include "controls.h"
#include <windows.h>
#include <commctrl.h>
#include <oleacc.h>
#include <cstdio>
#include <string>
#include <vector>
using namespace midibn;
using namespace midibn::win32;

namespace {
int g_checks = 0, g_failed = 0;
void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    std::fflush(stdout);
}
bool shown(HWND h) { return (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0; }
std::wstring text(HWND h) { wchar_t t[100] = {}; GetWindowTextW(h, t, 100); return t; }
struct Row { HWND tick = nullptr, list = nullptr, box = nullptr; };   // the limit's row that shows
BOOL CALLBACK collect(HWND h, LPARAM l) { reinterpret_cast<std::vector<HWND>*>(l)->push_back(h); return TRUE; }
Row row_of(HWND w)
{
    std::vector<HWND> all;
    EnumChildWindows(w, collect, reinterpret_cast<LPARAM>(&all));
    Row r;
    for (HWND h : all) {
        wchar_t cls[32] = {};
        GetClassNameW(h, cls, 32);
        if (!shown(h)) continue;
        if (lstrcmpiW(cls, L"Button") == 0 && (GetWindowLongW(h, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX && !r.tick) r.tick = h;
        else if (lstrcmpiW(cls, L"ComboBox") == 0 && SendMessageW(h, CB_GETCOUNT, 0, 0) == 6) r.list = h;   // five times and Custom...
        else if (lstrcmpiW(cls, L"Edit") == 0 && r.list && !r.box) r.box = h;
    }
    return r;
}
std::wstring name_of(HWND h)
{
    IAccessible* acc = nullptr;
    if (FAILED(AccessibleObjectFromWindow(h, static_cast<DWORD>(OBJID_CLIENT), IID_IAccessible, reinterpret_cast<void**>(&acc))) || !acc) return L"(no answer)";
    VARIANT self;
    VariantInit(&self);
    self.vt = VT_I4;
    self.lVal = CHILDID_SELF;
    BSTR b = nullptr;
    std::wstring n;
    if (SUCCEEDED(acc->get_accName(self, &b)) && b) { n = b; SysFreeString(b); }
    acc->Release();
    return n;
}
void click(HWND parent, POINT p)   // a click at this place of the window, given to the control that Windows would give it to
{
    HWND to = ChildWindowFromPointEx(parent, p, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
    wchar_t cls[32] = {};
    if (to) GetClassNameW(to, cls, 32);
    if (!to || lstrcmpiW(cls, L"Static") == 0) to = parent;   // (a label lets the mouse through)
    MapWindowPoints(parent, to, &p, 1);
    SendMessageW(to, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    SendMessageW(to, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
}

int run(ui::UiContext& ctx, bool waits)
{
    const std::string who = waits ? "Wait limit" : "Lateness limit";
    const std::wstring wname(who.begin(), who.end());
    SynthForm f;
    f.ctx = &ctx;
    f.hwnd = sfi::create_form_window(nullptr, &ctx, L"rows", 560, 420, &f, false);
    if (!f.hwnd) { std::printf("ERROR: no form\n"); return 2; }
    output::EventBufferSettings now;
    now.when_full = waits ? output::WhenFull::Wait : output::WhenFull::DropOldest;
    uint32_t& used = waits ? now.wait_limit_ms : now.late_drop_ms;
    used = 750;   // a custom time: its box shows
    int y = 10;
    add_event_buffer_controls(f, y, [&now] { return now; }, [&now](const output::EventBufferSettings& s) { now = s; }, false, true, true);
    const Row r = row_of(f.hwnd);
    if (!r.tick || !r.list || !r.box || text(r.box) != L"750") { std::printf("ERROR: the %s's controls were not found\n", who.c_str()); DestroyWindow(f.hwnd); return 2; }
    std::printf("     names: '%ls', '%ls', '%ls'\n", name_of(r.tick).c_str(), name_of(r.list).c_str(), name_of(r.box).c_str());
    check(name_of(r.tick) == wname, who + ": the tick box has a name");
    check(name_of(r.list).find(wname) == 0, who + ": the list has a name");
    check(name_of(r.box) == wname + L" in milliseconds", who + ": the custom time's box has a name");

    RECT t = sfi::child_rect(r.tick, f.hwnd), l = sfi::child_rect(r.list, f.hwnd);
    check(t.right <= l.left, who + ": the tick box and its words end before the list");
    const POINT words = { l.left - ctx.px(30), (t.top + t.bottom) / 2 };   // on the last letters of the words
    click(f.hwnd, words);
    check(used == 0, who + ": a click on the words unticks the box");
    click(f.hwnd, words);
    check(used == 750, who + ": a second click ticks it again, with the time it had");

    SetFocus(r.box);
    if (GetFocus() != r.box) { std::printf("ERROR: the box does not take the focus (run it on the hidden desktop)\n"); DestroyWindow(f.hwnd); return 2; }
    SetWindowTextW(r.box, L"3");
    check(used == 750 && text(r.box) == L"3", who + ": 3 ms is not used, and stays in the box while it is being typed");
    SetFocus(r.list);
    check(text(r.box) == L"750" && used == 750, who + ": when the box is left it shows the time in use");
    SetFocus(r.box);
    SetWindowTextW(r.box, L"900");
    SetFocus(r.list);
    check(text(r.box) == L"900" && used == 900, who + ": a time inside the limits is used and stays");
    SetFocus(r.box);
    SetWindowTextW(r.box, L"");
    DestroyWindow(f.hwnd);   // closed with an empty box that has the keyboard
    check(used == 900, who + ": closing the window with an empty box changes nothing");
    return 0;
}

int step_name(ui::UiContext& ctx)
{
    SynthForm f;
    f.ctx = &ctx;
    f.hwnd = sfi::create_form_window(nullptr, &ctx, L"rows", 560, 420, &f, false);
    if (!f.hwnd) { std::printf("ERROR: no form\n"); return 2; }
    output::EventBufferSettings now;
    now.intake_step_us = 2500;
    int y = 10;
    add_event_buffer_controls(f, y, [&now] { return now; }, [&now](const output::EventBufferSettings& s) { now = s; }, false, true, true);
    std::vector<HWND> all;
    EnumChildWindows(f.hwnd, collect, reinterpret_cast<LPARAM>(&all));
    HWND step = nullptr;
    for (HWND h : all) if (f.scrubs.count(h) && text(h).find(L"2.5") == 0) step = h;
    if (!step) { std::printf("ERROR: the time of Take events was not found\n"); DestroyWindow(f.hwnd); return 2; }
    std::printf("     name: '%ls'\n", name_of(step).c_str());
    check(!name_of(step).empty(), "the time of Take events has a name");
    DestroyWindow(f.hwnd);
    return 0;
}
} // namespace

int main()
{
    CoInitialize(nullptr);
    INITCOMMONCONTROLSEX cc = { sizeof cc, ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&cc);
    ui::UiContext ctx;
    if (run(ctx, true) || run(ctx, false) || step_name(ctx)) return 2;
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
