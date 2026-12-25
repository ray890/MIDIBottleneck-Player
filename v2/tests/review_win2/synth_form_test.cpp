// the synth windows' form helpers (synth_form.cpp): the EVENT BUFFER rows after a change made elsewhere, the keyboard's place
// after another window was in front, the folder a program is left in by "Open...", and a level just under full. No sound, no device, no
// real Open dialog (a stand-in takes its place). Run it on the hidden desktop.
//   synth_form_test            exit 0 = pass, 1 = fail, 2 = could not run
#include "sonivox_panel.h"
#include "sonivox_win_output.h"
#include "synth_form_internal.h"
#include "ui_common.h"
#include "controls.h"
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <cstdio>
#include <cstring>
#include <string>
using namespace midibn;
using namespace midibn::synths;
using namespace midibn::win32;

namespace {
int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
}
class Host : public SonivoxPanelHost {
public:
    SonivoxWinOutput out;
    std::wstring file;
    SonivoxWinOutput& output() override { return out; }
    void save() override {}
    const std::wstring& settings_file() const override { return file; }
    std::wstring title() const override { return L"Test"; }
    bool sending() const override { return false; }
    bool in_use() const override { return true; }
    void status_message(const std::wstring&) override {}
};

std::wstring item(HWND c, LRESULT i)
{
    const LRESULT n = SendMessageW(c, CB_GETLBTEXTLEN, static_cast<WPARAM>(i), 0);
    if (n <= 0 || n > 400) return std::wstring();
    std::wstring t(static_cast<size_t>(n) + 1, L'\0');
    SendMessageW(c, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&t[0]));
    t.resize(static_cast<size_t>(n));
    return t;
}
struct Look { int kind; std::wstring want; HWND found; };
bool shown(HWND h) { return (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0; }
BOOL CALLBACK look(HWND h, LPARAM l)
{
    Look& k = *reinterpret_cast<Look*>(l);
    wchar_t cls[32] = {}, t[100] = {};
    GetClassNameW(h, cls, 32);
    bool hit = false;
    if (k.kind == 0) { GetWindowTextW(h, t, 100); hit = lstrcmpiW(cls, L"Edit") == 0 && shown(h) && k.want == t; }   // a box with this text
    else if (lstrcmpiW(cls, L"ComboBox") == 0) {
        const LRESULT n = SendMessageW(h, CB_GETCOUNT, 0, 0);
        if (k.kind == 1) hit = n == 5 && item(h, 1).find(L"oldest") != std::wstring::npos;        // "When full"
        else if (k.kind == 2) hit = n == 3 && item(h, 2).find(L", every") != std::wstring::npos;  // "Take events"
        else hit = n == 2 && item(h, 1).find(L"Bursts") == 0;                                     // "Timing"
    }
    if (hit) k.found = h;
    return !hit;
}
HWND find(HWND w, int kind, const wchar_t* text = L"") { Look k = { kind, text, nullptr }; EnumChildWindows(w, look, reinterpret_cast<LPARAM>(&k)); return k.found; }
int chosen(HWND w, int kind) { const HWND c = find(w, kind); return c ? static_cast<int>(SendMessageW(c, CB_GETCURSEL, 0, 0)) : -9; }

output::EventBufferSettings start_values()
{
    output::EventBufferSettings s;
    s.size = 1024; s.when_full = output::WhenFull::DropOldest; s.intake = output::IntakeMode::Immediately; s.intake_step_us = 2000; s.timing = output::EventTiming::Even;
    s.wait_limit_ms = 2000;
    return s;
}
output::EventBufferSettings other_values()
{
    output::EventBufferSettings s = start_values();
    s.size = 4096; s.when_full = output::WhenFull::Wait; s.intake = output::IntakeMode::Steady; s.intake_step_us = 2500; s.timing = output::EventTiming::Bursts;
    s.wait_limit_ms = 850;
    return s;
}

// the Sonivox window's rows
int rows(ui::UiContext& ctx)
{
    Host h;
    h.out.set_event_buffer(start_values());
    if (!(h.out.event_buffer() == start_values())) { std::printf("ERROR: the settings were not taken\n"); return 2; }
    SonivoxPanel p(h, &ctx);
    if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
    const HWND w = p.window();
    const HWND size = find(w, 0, L"1024");
    if (!size || chosen(w, 1) != 1 || chosen(w, 2) != 0 || chosen(w, 3) != 0) { std::printf("ERROR: the rows were not found with their first values\n"); return 2; }
    p.refresh();
    // a size chosen here and not applied, then only the timing changed elsewhere
    ui::scrub_field_set_value(size, 512);
    output::EventBufferSettings s = start_values();
    s.timing = output::EventTiming::Bursts;
    h.out.set_event_buffer(s);
    p.refresh();
    check(chosen(w, 3) == 1, "Timing changed elsewhere shows");
    check(ui::scrub_field_value(size) == 512, "a size not applied yet stays when something else changed");
    // everything changed elsewhere
    h.out.set_event_buffer(other_values());
    p.refresh();
    std::printf("     changed elsewhere: size box %lld, When full %d, Take events %d, Timing %d\n", static_cast<long long>(ui::scrub_field_value(size)), chosen(w, 1), chosen(w, 2), chosen(w, 3));
    check(ui::scrub_field_value(size) == 4096, "the size changed elsewhere shows");
    check(chosen(w, 1) == 4, "When full changed elsewhere shows");
    check(chosen(w, 2) == 2, "Take events changed elsewhere shows");
    const std::string step = app::common_value_step_ms_text(2500);
    check(find(w, 0, std::wstring(step.begin(), step.end()).c_str()) != nullptr, "the step changed elsewhere shows");
    HWND limit = find(w, 0, L"850");
    check(limit != nullptr, "a custom Wait limit set elsewhere shows its box");
    if (limit) {   // the rows' own change is no change from elsewhere: the box stays open while a time from the list is typed
        SetWindowTextW(limit, L"2000");
        p.refresh();
        check(h.out.event_buffer().wait_limit_ms == 2000 && shown(limit), "a time of the list typed into the box: the box stays open");
    }
    // rows hidden by the other mode are not shown by a change made there, and are right when shown again
    const HWND full = find(w, 1);
    ShowWindow(size, SW_HIDE); ShowWindow(full, SW_HIDE);
    if (limit) ShowWindow(limit, SW_HIDE);
    h.out.set_event_buffer(start_values());
    p.refresh();
    check(!shown(size) && !shown(full) && !(limit && shown(limit)), "hidden rows stay hidden");
    ShowWindow(size, SW_SHOWNA); ShowWindow(full, SW_SHOWNA);
    p.refresh();
    check(chosen(w, 1) == 1 && ui::scrub_field_value(size) == 1024, "shown again: the settings in force");
    return 0;
}

// the wide rows (the player's other windows)
int wide_rows(ui::UiContext& ctx)
{
    SynthForm f;
    f.ctx = &ctx;
    f.hwnd = sfi::create_form_window(nullptr, &ctx, L"rows", 560, 420, &f, false);
    if (!f.hwnd) { std::printf("ERROR: no form\n"); return 2; }
    output::EventBufferSettings now = start_values();
    int y = 10;
    add_event_buffer_controls(f, y, [&now] { return now; }, [&now](const output::EventBufferSettings& s) { now = s; });
    if (!find(f.hwnd, 0, L"1024")) { std::printf("ERROR: no size box on the wide form\n"); return 2; }
    now = other_values();
    for (const auto& follow : f.follows) follow();
    std::printf("     wide rows: size %d, step %d, When full %d, Take events %d, Timing %d\n", find(f.hwnd, 0, L"4096") ? 1 : 0, find(f.hwnd, 0, L"2.50") ? 1 : 0, chosen(f.hwnd, 1), chosen(f.hwnd, 2), chosen(f.hwnd, 3));
    check(find(f.hwnd, 0, L"4096") && find(f.hwnd, 0, L"2.50") && chosen(f.hwnd, 1) == 4 && chosen(f.hwnd, 2) == 2 && chosen(f.hwnd, 3) == 1, "the wide rows show a change made elsewhere");
    check(now == other_values(), "showing it changes no setting");
    DestroyWindow(f.hwnd);
    return 0;
}

int focus_back(ui::UiContext& ctx)
{
    Host h;
    SonivoxPanel p(h, &ctx);
    if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
    const HWND w = p.window(), box = find(w, 3);
    const HWND other = CreateWindowExW(0, L"STATIC", L"another window", WS_POPUP | WS_VISIBLE, 0, 0, 50, 50, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!box || !other) { std::printf("ERROR: no list or no second window\n"); return 2; }
    SetActiveWindow(w);
    SetFocus(box);
    if (GetFocus() != box) { std::printf("ERROR: the list does not take the focus (run it on the hidden desktop)\n"); return 2; }
    SetActiveWindow(other);
    if (GetActiveWindow() != other) { std::printf("ERROR: the second window did not become the active one\n"); return 2; }
    SetActiveWindow(w);
    check(GetFocus() == box, "back from another window: the same control has the keyboard");
    SetFocus(w);
    check(GetFocus() == w, "the window itself can still be given the keyboard");
    SetFocus(box);
    SetActiveWindow(other);
    EnableWindow(box, FALSE);
    SetActiveWindow(w);
    check(GetFocus() != box, "a control greyed meanwhile does not get it");
    DestroyWindow(other);
    return 0;
}

// The Open dialog's stand-in: it "chooses" a file in the Windows folder and, as the real one, leaves the program in that folder unless told not to.
wchar_t g_dir[MAX_PATH] = {};
int g_asked = 0;
BOOL WINAPI stand_in(LPOPENFILENAMEW o)
{
    ++g_asked;
    lstrcpynW(o->lpstrFile, (std::wstring(g_dir) + L"\\a.sf2").c_str(), static_cast<int>(o->nMaxFile));
    if (!(o->Flags & OFN_NOCHANGEDIR)) SetCurrentDirectoryW(g_dir);
    return TRUE;
}
bool take_over()   // puts the stand-in into this program's import table
{
    const HMODULE dlg = GetModuleHandleW(L"comdlg32.dll");
    const ULONG_PTR real = dlg ? reinterpret_cast<ULONG_PTR>(GetProcAddress(dlg, "GetOpenFileNameW")) : 0;
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const DWORD at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!real || !at) return false;
    for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + at); d->Name; ++d)
        for (auto* t = reinterpret_cast<ULONG_PTR*>(base + d->FirstThunk); *t; ++t)
            if (*t == real) {
                DWORD old = 0;
                if (!VirtualProtect(t, sizeof *t, PAGE_READWRITE, &old)) return false;
                *t = reinterpret_cast<ULONG_PTR>(&stand_in);
                VirtualProtect(t, sizeof *t, old, &old);
                return true;
            }
    return false;
}
int open_folder()
{
    wchar_t before[MAX_PATH] = {}, after[MAX_PATH] = {};
    GetWindowsDirectoryW(g_dir, MAX_PATH);
    GetCurrentDirectoryW(MAX_PATH, before);
    if (lstrcmpiW(before, g_dir) == 0 || !take_over()) { std::printf("ERROR: the Open dialog's stand-in could not be put in place\n"); return 2; }
    const std::wstring got = synth_open_file_dialog(nullptr, L"Open", L"All files\0*.*\0");
    GetCurrentDirectoryW(MAX_PATH, after);
    if (g_asked != 1 || got.empty()) { std::printf("ERROR: the stand-in was not asked\n"); return 2; }
    check(lstrcmpiW(before, after) == 0, "after \"Open...\" the program is still in its own folder");
    return 0;
}
} // namespace

int main()
{
    INITCOMMONCONTROLSEX cc = { sizeof cc, ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&cc);
    ui::UiContext ctx;
    if (rows(ctx) || wide_rows(ctx) || focus_back(ctx) || open_folder()) return 2;
    std::printf("     levels: %ls | %ls | %ls | %ls\n", sfi::db_text(-0.04).c_str(), sfi::db_text(0.01).c_str(), sfi::db_text(-0.06).c_str(), sfi::db_text(1.0).c_str());
    check(sfi::db_text(-0.04) == L"0.0 dB" && sfi::db_text(0.01) == L"0.0 dB" && sfi::db_text(0.0) == L"0.0 dB", "a level that reads as zero has no sign");
    check(sfi::db_text(-0.06) == L"-0.1 dB" && sfi::db_text(1.0) == L"+1.0 dB", "other levels keep theirs");
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
