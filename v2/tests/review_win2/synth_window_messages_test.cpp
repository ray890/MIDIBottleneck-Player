// the Sonivox window's last-message line and its two "Custom..." boxes. A made-up sound device takes the place of Windows'
// own: nothing is heard, no device is opened. Run it on the hidden desktop.
//   synth_window_messages_test <an existing file that is no sound bank>     exit 0 = pass, 1 = fail, 2 = could not run
#include "sonivox_panel.h"
#include "settings_file.h"
#include "sonivox_win_output.h"
#include "ui_common.h"
#include "wasapi_sink.h"
#include <windows.h>
#include <commctrl.h>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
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

bool g_refuse = false, g_gone = false;   // the made-up device refuses to open; it is taken away while playing

class MadeUpStream : public WasapiStream {
public:
    bool open(int, bool is_float, int, Opened& o, std::string&, std::string&) override
    {
        if (g_refuse) return false;
        o.device = "made up"; o.buffer_frames = 4800; o.period_us = 10000;
        buf_.assign(static_cast<size_t>(4800) * (is_float ? 8 : 4), 0);
        return true;
    }
    bool wait(uint32_t) override { Sleep(2); held_ -= held_ < 480 ? held_ : 480; return true; }
    long padding(uint32_t& f) override { f = held_; return g_gone ? static_cast<long>(0x88890004L) : S_OK; }   // (AUDCLNT_E_DEVICE_INVALIDATED)
    long get_buffer(uint32_t f, uint8_t*& data) override { if (f > 4800 - held_) return E_FAIL; data = buf_.data(); return S_OK; }
    long release_buffer(uint32_t f) override { held_ += f; return S_OK; }
    long start() override { return S_OK; }
    void stop() override {}
private:
    std::vector<uint8_t> buf_;
    uint32_t held_ = 0;
};

class Host : public SonivoxPanelHost {
public:
    SonivoxWinOutput out;
    std::wstring file;      // (empty: nothing is written)
    bool used = true;
    int written = 0;        // how often the line was written
    SonivoxWinOutput& output() override { return out; }
    void save() override {}
    const std::wstring& settings_file() const override { return file; }
    std::wstring title() const override { return L"Test"; }
    bool sending() const override { return false; }
    bool in_use() const override { return used; }
    void status_message(const std::wstring&) override { ++written; }
};

struct Look { std::wstring want; bool part; HWND found; };
BOOL CALLBACK look(HWND h, LPARAM l)
{
    Look& k = *reinterpret_cast<Look*>(l);
    wchar_t t[1200] = {}, cls[32] = {};
    GetClassNameW(h, cls, 32);
    if (!(GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) || lstrcmpiW(cls, k.part ? L"Static" : L"Edit") != 0) return TRUE;
    SendMessageW(h, WM_GETTEXT, 1200, reinterpret_cast<LPARAM>(t));
    if (k.part ? std::wstring(t).find(k.want) != std::wstring::npos : k.want == t) { k.found = h; return FALSE; }
    return TRUE;
}
HWND find(HWND w, const wchar_t* text, bool part) { Look k = { text, part, nullptr }; EnumChildWindows(w, look, reinterpret_cast<LPARAM>(&k)); return k.found; }
bool line(HWND w, const wchar_t* text) { return find(w, text, true) != nullptr; }

// The shown tick box of the limit ("Wait limit:" or "Lateness limit:"), and the shown list whose last entry is "Custom...".
BOOL CALLBACK look_tick(HWND h, LPARAM l)
{
    wchar_t cls[32] = {}, words[60] = {};
    GetClassNameW(h, cls, 32);
    GetWindowTextW(h, words, 60);
    const std::wstring t = words;
    if (!(GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) || lstrcmpiW(cls, L"Button") != 0 || (t.find(L"Wait limit") != 0 && t.find(L"Lateness limit") != 0)) return TRUE;
    *reinterpret_cast<HWND*>(l) = h;
    return FALSE;
}
BOOL CALLBACK look_list(HWND h, LPARAM l)
{
    wchar_t cls[32] = {}, t[100] = {};
    GetClassNameW(h, cls, 32);
    if (!(GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) || lstrcmpiW(cls, L"ComboBox") != 0) return TRUE;
    const LRESULT n = SendMessageW(h, CB_GETCOUNT, 0, 0);
    if (n < 1 || SendMessageW(h, CB_GETLBTEXTLEN, n - 1, 0) > 90) return TRUE;
    SendMessageW(h, CB_GETLBTEXT, n - 1, reinterpret_cast<LPARAM>(t));
    if (std::wstring(t).find(L"Custom") == std::wstring::npos) return TRUE;
    *reinterpret_cast<HWND*>(l) = h;
    return FALSE;
}
// Choose "Custom..." in the list, then take the tick out: no limit may be in force, and the box may not be ticked.
int untick(ui::UiContext& ctx, output::WhenFull full, const char* what)
{
    const bool wait = full == output::WhenFull::Wait;
    Host h;
    output::EventBufferSettings s = h.out.event_buffer();
    s.when_full = full;
    s.wait_limit_ms = wait ? 2000 : 0;
    s.late_drop_ms = wait ? 0 : 500;
    h.out.set_event_buffer(s);
    SonivoxPanel p(h, &ctx);
    if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
    HWND tick = nullptr, list = nullptr;
    EnumChildWindows(p.window(), look_tick, reinterpret_cast<LPARAM>(&tick));
    EnumChildWindows(p.window(), look_list, reinterpret_cast<LPARAM>(&list));
    if (!tick || !list) { std::printf("ERROR: no tick box or list for %s\n", what); return 2; }
    SendMessageW(list, CB_SETCURSEL, SendMessageW(list, CB_GETCOUNT, 0, 0) - 1, 0);
    SendMessageW(GetParent(list), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(list), CBN_SELCHANGE), reinterpret_cast<LPARAM>(list));
    const std::wstring ms = std::to_wstring(wait ? s.wait_limit_ms : s.late_drop_ms);
    if (!find(p.window(), ms.c_str(), false)) { std::printf("ERROR: \"Custom...\" did not open its box for %s\n", what); return 2; }
    for (int round = 0; round < 2; ++round) {
        SetFocus(tick);
        SendMessageW(tick, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 6));
        SendMessageW(tick, WM_LBUTTONUP, 0, MAKELPARAM(4, 6));
        const output::EventBufferSettings now = h.out.event_buffer();
        const uint32_t in_force = wait ? now.wait_limit_ms : now.late_drop_ms;
        const bool ticked = SendMessageW(tick, BM_GETCHECK, 0, 0) == BST_CHECKED;
        std::printf("     %s, click %d: ticked %d, in force %u\n", what, round + 1, ticked ? 1 : 0, in_force);
        if (round == 0) check(!ticked && in_force == 0, "the tick taken out: no limit");
        else check(ticked && in_force == (wait ? s.wait_limit_ms : s.late_drop_ms), "ticked again: the limit is back");
    }
    return 0;
}

// how often a control of the window is switched on or off (each time it is drawn again).
int g_switched = 0;
LRESULT CALLBACK count_enable(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    if (m == WM_ENABLE) ++g_switched;
    return DefSubclassProc(h, m, w, l);
}
BOOL CALLBACK watch(HWND h, LPARAM) { SetWindowSubclass(h, count_enable, 77, 0); return TRUE; }
int not_in_use(ui::UiContext& ctx)
{
    Host h;
    output::EventBufferSettings s = h.out.event_buffer();
    s.when_full = output::WhenFull::Wait;
    s.keep_block_on_time = false;
    h.out.set_event_buffer(s);
    h.used = false;
    SonivoxPanel p(h, &ctx);
    if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
    p.refresh();
    EnumChildWindows(p.window(), watch, 0);
    g_switched = 0;
    for (int i = 0; i < 20; ++i) p.refresh();
    std::printf("     \"Not in use\": controls switched on or off %d times in 20 refreshes\n", g_switched);
    check(g_switched == 0, "a window that is not in use leaves its grey controls alone");
    h.used = true; p.refresh();
    HWND box = nullptr;
    struct Find { static BOOL CALLBACK at(HWND c, LPARAM l) { wchar_t t[80] = {}; GetWindowTextW(c, t, 80); if (std::wstring(t).find(L"Per-block time limit") == std::wstring::npos) return TRUE; *reinterpret_cast<HWND*>(l) = c; return FALSE; } };
    EnumChildWindows(p.window(), &Find::at, reinterpret_cast<LPARAM>(&box));
    if (!box) { std::printf("ERROR: no \"Per-block time limit\" box\n"); return 2; }
    check(IsWindowEnabled(box) != FALSE, "in use again: the box can be used");
    return 0;
}
// Fixed delay with a device that refuses to start again: the list and the setting in force must agree.
int refused_delay(ui::UiContext& ctx)
{
    Host h;
    h.out.sink_for_tests().set_stream_factory([] { return std::unique_ptr<WasapiStream>(new MadeUpStream()); });
    if (!h.out.open(0).ok()) { std::printf("ERROR: the synth does not open\n"); return 2; }
    SonivoxPanel p(h, &ctx);
    if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
    HWND list = nullptr;
    struct Find { static BOOL CALLBACK at(HWND c, LPARAM l) { wchar_t k[32] = {}, t[100] = {}; GetClassNameW(c, k, 32);
        if (lstrcmpiW(k, L"ComboBox") != 0 || SendMessageW(c, CB_GETCOUNT, 0, 0) < 3 || SendMessageW(c, CB_GETLBTEXTLEN, 0, 0) > 90) return TRUE;
        SendMessageW(c, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(t)); if (std::wstring(t).find(L"One buffer") != 0) return TRUE; *reinterpret_cast<HWND*>(l) = c; return FALSE; } };
    EnumChildWindows(p.window(), &Find::at, reinterpret_cast<LPARAM>(&list));
    if (!list) { std::printf("ERROR: no Fixed delay list\n"); return 2; }
    g_refuse = true;
    SendMessageW(list, CB_SETCURSEL, 2, 0);
    SendMessageW(GetParent(list), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(list), CBN_SELCHANGE), reinterpret_cast<LPARAM>(list));
    g_refuse = false;
    wchar_t t[100] = {};
    SendMessageW(list, CB_GETLBTEXT, SendMessageW(list, CB_GETCURSEL, 0, 0), reinterpret_cast<LPARAM>(t));
    std::printf("     Fixed delay after a refusal: the list shows %ls, in force %d ms\n", t, h.out.delay_ms());
    check(_wtoi(t) == h.out.delay_ms() && h.out.delay_ms() > 0, "a refused Fixed delay: the list shows the setting in force");
    return 0;
}

const wchar_t kNote[] = L"The chosen sound bank could not be loaded";
const wchar_t kOther[] = L"Another message of the window.";

int custom_box(ui::UiContext& ctx, output::WhenFull full, uint32_t wait_ms, uint32_t late_ms, const wchar_t* shown, const char* what)
{
    Host h;
    output::EventBufferSettings s = h.out.event_buffer();
    s.when_full = full;
    s.wait_limit_ms = wait_ms;
    s.late_drop_ms = late_ms;
    h.out.set_event_buffer(s);
    SonivoxPanel p(h, &ctx);
    if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
    HWND box = find(p.window(), shown, false);
    if (!box) { std::printf("ERROR: no box showing %ls\n", shown); return 2; }
    SetWindowTextW(box, L"850");   // (as typing: the box tells the window EN_CHANGE)
    const output::EventBufferSettings now = h.out.event_buffer();
    std::printf("     %s: typed 850, in force %u\n", what, full == output::WhenFull::Wait ? now.wait_limit_ms : now.late_drop_ms);
    check((full == output::WhenFull::Wait ? now.wait_limit_ms : now.late_drop_ms) == 850, what);
    check((full == output::WhenFull::Wait ? now.late_drop_ms == late_ms : now.wait_limit_ms == wait_ms), "the other limit stays");
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR: give an existing file that is no sound bank\n"); return 2; }
    INITCOMMONCONTROLSEX cc = { sizeof cc, ICC_BAR_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&cc);
    ui::UiContext ctx;
    if (custom_box(ctx, output::WhenFull::Wait, 750, 0, L"750", "a saved custom Wait limit can be typed over")) return 2;
    if (custom_box(ctx, output::WhenFull::Drop, 2000, 760, L"760", "a saved custom Lateness limit can be typed over")) return 2;
    if (untick(ctx, output::WhenFull::Wait, "Wait limit with \"Custom...\"")) return 2;
    if (untick(ctx, output::WhenFull::Drop, "Lateness limit with \"Custom...\"")) return 2;
    if (not_in_use(ctx)) return 2;
    if (refused_delay(ctx)) return 2;

    Host h;
    h.out.sink_for_tests().set_stream_factory([] { return std::unique_ptr<WasapiStream>(new MadeUpStream()); });
    IniFile ini;
    ini.set_int("sonivox.bank_mode", static_cast<int>(SonivoxWinOutput::kDlsFile));
    std::string path;
    for (const wchar_t* c = argv[1]; *c; ++c) path += static_cast<char>(*c);   // (an ASCII path)
    ini.set("sonivox.bank_path", path);
    h.out.load_settings(ini);
    if (!h.out.open(0).ok()) { std::printf("ERROR: the synth does not open\n"); return 2; }
    if (h.out.live().note.empty()) { std::printf("ERROR: the synth has no note (is the file a sound bank?)\n"); return 2; }
    SonivoxPanel p(h, &ctx);
    if (!p.open(nullptr)) { std::printf("ERROR: the window was not made\n"); return 2; }
    const HWND w = p.window();
    p.refresh();
    check(line(w, kNote), "the note about the sound bank shows");
    h.written = 0;
    for (int i = 0; i < 20; ++i) p.refresh();
    std::printf("     the line was written %d times in 20 refreshes\n", h.written);
    check(h.written == 0, "the same note is not written again");
    p.set_status(kOther);
    p.refresh();
    check(line(w, kOther), "another message stays after a refresh");
    h.used = false; p.refresh();
    check(line(w, L"Not in use"), "\"Not in use\" shows");
    p.refresh();
    check(line(w, L"Not in use"), "\"Not in use\" stays");
    h.used = true; p.refresh();
    check(line(w, kNote), "in use again: the note shows again");
    p.set_status(kOther);
    h.out.close(); p.refresh();
    if (!h.out.open(0).ok()) { std::printf("ERROR: the synth does not open again\n"); return 2; }
    p.refresh();
    check(line(w, kNote), "opened again: the note shows again");
    h.out.select_builtin(); p.refresh();
    check(!line(w, kNote), "the note goes when it no longer applies");
    p.set_status(L"");
    h.out.close(); p.refresh();
    check(line(w, L"Nothing is playing: "), "\"Nothing is playing\" shows");
    if (!h.out.open(0).ok()) { std::printf("ERROR: the synth does not open a third time\n"); return 2; }
    p.refresh();
    check(!line(w, L"Nothing is playing: "), "\"Nothing is playing\" goes when it runs");
    // the sound device is taken away while the window is open
    g_gone = true;
    for (int i = 0; i < 400 && !h.out.live().ended; ++i) Sleep(25);
    if (!h.out.live().ended) { std::printf("ERROR: the made-up device did not stop\n"); return 2; }
    p.refresh();
    check(line(w, L"The sound output stopped"), "\"The sound output stopped\" shows");
    h.written = 0;
    for (int i = 0; i < 20; ++i) p.refresh();
    check(h.written == 0, "it is written once");
    p.set_status(kOther);
    p.refresh();
    check(line(w, kOther), "another message stays while the sound output is stopped");
    p.set_status(L"");
    g_gone = false;
    h.out.close();
    if (!h.out.open(0).ok()) { std::printf("ERROR: the synth does not open after the device came back\n"); return 2; }
    p.refresh();
    check(!line(w, L"The sound output stopped"), "it goes when the sound is back");
    // a new bank (Windows' own gm.dls, read where it is) after one that could not be loaded
    if (SonivoxWinOutput::windows_gm_available()) {
        h.out.close();
        h.out.load_settings(ini);
        if (!h.out.open(0).ok()) { std::printf("ERROR: the synth does not open with the bad bank\n"); return 2; }
        p.refresh();
        check(line(w, kNote), "the bad bank's note shows once more");
        HWND gm = nullptr;
        struct Find { static BOOL CALLBACK at(HWND c, LPARAM l) { wchar_t k[32] = {}, t[100] = {}; GetClassNameW(c, k, 32); GetWindowTextW(c, t, 100);
            if (lstrcmpiW(k, L"Button") != 0 || std::wstring(t).find(L"gm.dls") == std::wstring::npos) return TRUE; *reinterpret_cast<HWND*>(l) = c; return FALSE; } };
        EnumChildWindows(w, &Find::at, reinterpret_cast<LPARAM>(&gm));
        if (!gm) { std::printf("ERROR: no gm.dls button\n"); return 2; }
        SendMessageW(GetParent(gm), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(gm), BN_CLICKED), reinterpret_cast<LPARAM>(gm));
        for (int i = 0; i < 1200 && !line(w, L"Using Windows' own sounds"); ++i) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            Sleep(25);
        }
        check(line(w, L"Using Windows' own sounds"), "a new bank says what it is");
        for (int i = 0; i < 20; ++i) p.refresh();
        check(line(w, L"Using Windows' own sounds") && !line(w, kNote), "and that stays: the earlier bank's note does not come back");
    } else std::printf("     NOT RUN: this Windows has no gm.dls, so no new bank was loaded\n");
    p.close();
    h.out.close();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
