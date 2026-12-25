#include "main_window.h"
#include "stay_in_back.h"   //

#include "dialogs.h"
#include "channels_window.h"   // g_channels_window_show_command
#include "display_pacer.h"
#include "live_pages.h"
#include "thread_report.h"
#include "sonivox_win_output.h"
#include "win32_timing.h"
#include "glue.h"
#include "settings_file.h"
#include "midibn/app/drop_text.h"
#include "kdmapi_midi_output.h"
#include "kdmapi_provider_dialog.h"
#include "winmm_direct_output.h"
#include "midibn/format/display_format.h"
#include "midibn/app/help_text.h"
#include "midibn/app/ui_mappings.h"
#include "winmm_midi_output.h"
#include "winmm_midi_input.h"
#include "synth_page.h"   // the built-in synth (Sonivox) output, its Synth... button and page
#include "sonivox_panel.h"   // SonivoxPanel::set_remember_place
#include "sink_reopener.h"   // the main window says when a synth's sound output is lost
#include "choice_box.h"   // ui::combo_show_selection
#ifdef MIDIBN_WIN98_BUILD
#include "w98_midiout_timing.h"   // --midiout-match writes the device list and its choice to midiout-timing.txt
#endif

#include <commctrl.h>
#include <objbase.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <atomic>
#include <thread>
#include <vector>

extern "C" { int midibn_fm_lag_trace = 0; }   // the test switch --fm-lag-trace (main.cpp); 0 = off, the normal player

namespace midibn {
namespace ui {

namespace {

const wchar_t kMainClass[] = L"MIDIBottleneckPlayerV2";
const wchar_t kProductName[] = L"MIDIBottleneck Player";
#ifdef MIDIBN_WIN98_BUILD
}  // namespace
}  // namespace ui
}  // namespace midibn
extern "C" const int midibn_sonivox_lean_build;   // sonivox_midi_stream.c: 1 in "MIDIBottleneck Player 9x lean" (filter off)
namespace w98timing { void set_end_reason(const char* reason); }   // (w98_sonivox_timing.cpp)
namespace midibn {
namespace ui {
namespace {
// Windows 98 trial 13 (answer 2 "C"): the lean program (Sonivox with the per-voice filter off) names itself in the title.
const wchar_t* product_title() { return midibn_sonivox_lean_build == 2 ? L"MIDIBottleneck Player (lean 2 Sonivox)" : midibn_sonivox_lean_build ? L"MIDIBottleneck Player (lean Sonivox)" : kProductName; }
#else
const wchar_t* product_title() { return kProductName; }
#endif
const UINT_PTR kTimerRefresh = 1;
const UINT_PTR kTimerAutoClose = 2;
const UINT_PTR kTimerDoneClose = 14;       // --close-when-done, started when Playback becomes Completed
const UINT_PTR kTimerOverlay = 3;
const UINT_PTR kTimerScreenshot = 4;
const UINT_PTR kTimerTestDialog = 6;
const UINT_PTR kTimerPopupShot = 7;
const UINT_PTR kTimerThreadReport = 8;
const UINT_PTR kTimerDeviceList = 9;      // 300 ms after a device notice, and again 1.5 s later
const UINT_PTR kTimerSoundLost = 10;       // every 500 ms, the "Sound output stopped, retrying" line
const UINT_PTR kTimerSysMenuShot = 11;     // test pictures (--sysmenu-shot, --channels-shot)
const UINT_PTR kTimerSysMenuGrab = 12;
const UINT_PTR kTimerSysMenuKeys = 13;     // test pictures: keys that open the sub-menus
// Windows 98 fork, --selftest only: answers a real large-file warning. It was timer 14 (trial 12) until an earlier change gave
// 14 to kTimerDoneClose, whose branch comes first: the self-test's timer then closed the main window 250 ms after start
// and every later load's wake-up was lost (288-292 failures of 606 on Windows 10).
const UINT_PTR kTimerSelftestWarning = 15;
// a close still waiting after this long grays the window and says why (a quick close shows nothing)
const UINT_PTR kTimerSongTip = 17;          // a shortened song name's whole name in the song submenu
const UINT_PTR kTimerClosingShow = 16;
const UINT_PTR kTimerNotice = 18;           // takes a short line (show_notice) away again
const UINT kClosingShowMilliseconds = 150;
const UINT WM_MIDIBN_CLOSED = WM_APP + 18;   // posted by the controller's shutdown thread when its shutdown() returned
// posted when a list closes that the view left alone while it was open. Posted, not called from CBN_CLOSEUP: the choice's
// CBN_SELCHANGE must be read before the view writes the lists again.
const UINT WM_MIDIBN_SYNTH_SAVED = WM_APP + 20;   // the synths' settings were saved (wParam 1) or could not be (0)
const UINT WM_MIDIBN_COMBO_APPLY = WM_APP + 19;

// test pictures: a part of the screen (our window and its open menus) as a 32-bit BMP.
// test pictures only: a tooltip pop-up of this program (the guest mouse pointer resting on a slider) must not be in the copy.
// Every visible "tooltips" window of this thread gets TTM_POP and is hidden, then the windows under it are repainted.
BOOL CALLBACK shot_hide_tooltips_each(HWND h, LPARAM p)
{
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    if (wcsstr(cls, L"tooltips") != nullptr) {
        if (IsWindowVisible(h)) {
            SendMessageW(h, WM_USER + 28, 0, 0);   // TTM_POP
            ShowWindow(h, SW_HIDE);
            *reinterpret_cast<bool*>(p) = true;
        }
    }
    return TRUE;
}
BOOL CALLBACK shot_repaint_each(HWND h, LPARAM)
{
    if (IsWindowVisible(h)) RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
    return TRUE;
}
void shot_hide_tooltips()
{
    bool hidden = false;
    EnumThreadWindows(GetCurrentThreadId(), &shot_hide_tooltips_each, reinterpret_cast<LPARAM>(&hidden));
    if (!hidden) return;
    EnumThreadWindows(GetCurrentThreadId(), &shot_repaint_each, 0);
    GdiFlush();
    Sleep(150);
}

void save_screen_bmp(const RECT& r, const std::wstring& path)
{
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return;
    shot_hide_tooltips();
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    BitBlt(dc, 0, 0, w, h, screen, r.left, r.top, SRCCOPY);
    BITMAPFILEHEADER header = {};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + w * h * 4;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(file, &header, sizeof(header), &written, nullptr);
        WriteFile(file, &info.bmiHeader, sizeof(BITMAPINFOHEADER), &written, nullptr);
        WriteFile(file, bits, w * h * 4, &written, nullptr);
        CloseHandle(file);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

// Test option --thread-report FILE: the player's own threads (priority, start module), written once.
void write_thread_report(const std::wstring& path)
{
    std::vector<midibn::win32::ThreadInfo> threads = midibn::win32::snapshot_threads();
    char head[320];
    const bool normal = midibn::win32::few_cpu_normal_threads_active();
    std::snprintf(head, sizeof(head), "midibn-win32 thread report (player process)\nusable logical processors: %u\nplayback priority wanted: %s\nfew-processor options: normal=%d yield-ms=%d\n",
        static_cast<unsigned>(midibn::win32::usable_logical_processors()), normal ? "Normal (few-processor option or test switch on)" : "Above Normal",
        normal ? 1 : 0, midibn::win32::few_cpu_yield_milliseconds_active());
    std::string text = head + midibn::win32::format_thread_table(threads, nullptr, 0);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(file);
}

// the settings file named no title-bar style, or the retired 0 (shown as 5): saved as 0 again, else every start would
// count that as a change, rewrite a damaged file at once and take away the note that it could not be read.
bool g_style_read_as_zero = false;

// DD-099: the one-line file information ("... events  •  ... tracks  •  ... notes  •  time") takes the compact
// layout's two-line form (a line break after "tracks") when it is wider than its label of `width` pixels. At
// Application scale 50 % in the integrated header the right-aligned line was cut off at its left end.
std::string fit_file_info(const std::string& info, int width, const UiContext& ctx)
{
    if (info.empty() || info.find_first_of("\r\n") != std::string::npos || width <= 1) return info;
    if (ctx.text_width(W(info)) <= width) return info;
    const std::string separator = "  \xE2\x80\xA2  ";
    size_t at = info.find(" tracks" + separator);
    if (at == std::string::npos) {   // no figures (nothing to play): break before the last item, the reason
        const size_t last = info.rfind(separator);
        if (last == std::string::npos) {   // one long sentence (a note about the settings file) had no two-line form, so it was never on screen, only in the tooltip: it breaks at the space that gives the shortest lines
            size_t best = std::string::npos;
            int best_width = 0;
            for (size_t space = info.find(' '); space != std::string::npos; space = info.find(' ', space + 1)) {
                const int widest = std::max(ctx.text_width(W(info.substr(0, space))), ctx.text_width(W(info.substr(space + 1))));
                if (best == std::string::npos || widest < best_width) { best = space; best_width = widest; }
            }
            return best == std::string::npos ? info : info.substr(0, best) + "\r\n" + info.substr(best + 1);
        }
        std::string two = info;
        two.replace(last, separator.size(), "\r\n");
        return two;
    }
    std::string out = info;
    out.replace(at + 7, separator.size(), "\r\n");
    // with "Loaded with repairs: ..." the second line was too wide, so the whole information went into the tooltip and nobody
    // saw that the file is damaged: then the break comes before that last item, when both lines fit so.
    const int room = width - ctx.px(4);
    if (ctx.text_width(W(out.substr(at + 9))) > room) {
        const size_t last = info.rfind(separator);
        const std::string first = info.substr(0, last), second = info.substr(last + separator.size());
        if (ctx.text_width(W(first)) <= room && ctx.text_width(W(second)) <= room) return first + "\r\n" + second;
    }
    return out;
}

int client_width(HWND window)
{
    RECT r = {};
    if (window) GetClientRect(window, &r);
    return r.right;
}

void set_text_cached(HWND window, const std::string& utf8)
{
    std::wstring wide = W(utf8);
    // P21-386DRAW: one read of the text instead of a length and then the text (on Windows 95/98 each was two messages and two
    // conversions); a text too long for the buffer is compared as before.
    if (wide.size() < 255) {
        wchar_t shown[256];
        shown[0] = 0;
        const int n = GetWindowTextW(window, shown, 256);
        if (n >= 0 && n < 255 && static_cast<size_t>(n) == wide.size() && wmemcmp(shown, wide.data(), wide.size()) == 0) return;
        if (n >= 0 && n < 255) { SetWindowTextW(window, wide.c_str()); return; }
    }
    int length = GetWindowTextLengthW(window);
    if (length == static_cast<int>(wide.size())) {
        std::wstring current(static_cast<size_t>(length) + 1, L'\0');
        GetWindowTextW(window, &current[0], length + 1);
        current.resize(static_cast<size_t>(length));
        if (current == wide) return;
    }
    SetWindowTextW(window, wide.c_str());
}

bool own_visible(HWND window) { return (GetWindowLongW(window, GWL_STYLE) & WS_VISIBLE) != 0; }

void show(HWND window, bool visible)
{
    if (window != nullptr && own_visible(window) != visible) ShowWindow(window, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
}

void enable(HWND window, bool enabled)
{
    if (window == nullptr || (IsWindowEnabled(window) != FALSE) == enabled) return;
    turn_control(window, enabled);
}

void set_check(HWND box, bool checked)
{
    if ((SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED) != checked)
        SendMessageW(box, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

void fill_combo(HWND combo, const std::vector<std::string>& items, const std::vector<std::string>& previous, bool force)
{
    if (!force && items == previous) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < items.size(); ++i) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(items[i]).c_str()));
}

// Accessible names through IAccPropServices, resolved at run time (oleacc exists from Windows XP).
// DD-058: starting COM and loading the accessibility service takes tens of milliseconds, so the names are collected
// while the window is built and set by flush_accessible_names(), which the window runs from a posted message right
// after it is shown (an accessibility client asks for names only after the window exists, and every name is in place
// a few milliseconds later).
struct PendingName { HWND window; const wchar_t* name; };
std::vector<PendingName>& pending_names()
{
    static std::vector<PendingName> names;
    return names;
}

void set_accessible_name(HWND window, const wchar_t* name) { pending_names().push_back(PendingName{ window, name }); }

void flush_names_now()
{
    // The property id goes BY VALUE (oleacc.h: MSAAPROPID idProp). With "const GUID&" a 32-bit build pushed 4 bytes where the
    // function takes 16 off the stack, and the player stopped at start once the interface id above was right.
    typedef HRESULT(WINAPI * SetNameFn)(void*, HWND, DWORD, DWORD, GUID, LPCWSTR);
    static const GUID clsidAccPropServices = { 0xb5f8350b, 0x0548, 0x48b1, { 0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7 } };
    static const GUID iidAccPropServices = { 0x6e26e776, 0x04f0, 0x495d, { 0x80, 0xe4, 0x33, 0x30, 0x35, 0x2e, 0x31, 0x69 } };
    static const GUID propName = { 0x608d3df8, 0x8128, 0x4aa7, { 0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91 } };
    static void* services = nullptr;
    static bool tried = GetEnvironmentVariableW(L"MIDIBN_NO_ACC", nullptr, 0) != 0;
    std::vector<PendingName> names;
    names.swap(pending_names());
    if (names.empty()) return;
    if (!tried) {
        tried = true;
        CoInitialize(nullptr);
        if (FAILED(CoCreateInstance(clsidAccPropServices, nullptr, CLSCTX_INPROC_SERVER, iidAccPropServices, &services))) services = nullptr;
    }
    if (!services) return;
    // IAccPropServices::SetHwndPropStr is vtable slot 7 (IUnknown 0-2, SetPropValue 3, SetPropServer 4,
    // ClearProps 5, SetHwndProp 6, SetHwndPropStr 7).
    void** vtable = *reinterpret_cast<void***>(services);
    SetNameFn setName = reinterpret_cast<SetNameFn>(vtable[7]);
    for (size_t i = 0; i < names.size(); ++i)
        if (IsWindow(names[i].window))
            setName(services, names[i].window, static_cast<DWORD>(OBJID_CLIENT), static_cast<DWORD>(CHILDID_SELF), propName, names[i].name);
}

} // namespace

void flush_accessible_names() { flush_names_now(); }

MainWindow::MainWindow() {}
MainWindow::~MainWindow() {}

// project decision of 12-20: is the 386's lag at "Highest" "a smooth backpressure or an unstable one"): test switch
// --fm-lag-trace only. A thread at time-critical priority (so it samples on time even when the sound thread starves the window) wakes
// every 250 ms from Play to Completed and keeps, in memory reserved at the start, the engine's snapshot (song time sent and due, the
// last sent event's lateness, the queue's oldest wait, events sent) and the FM synth's counters. Its work per sample is one snapshot
// (the engine's lock, as a window refresh takes it) and a few counter reads.
struct LagTrace {
    struct S { int32_t t_ms, song_ms, due_ms, lag_ms, behind_ms, qage_ms; int64_t events; uint64_t in, dropped, late, gaps; int64_t waiting; };
    std::vector<S> s;
    std::atomic<bool> stop{false};
    std::thread th;
};

void MainWindow::lag_trace_start()
{
    if (lag_trace_) return;
    LagTrace* t = new LagTrace();
    t->s.reserve(4096);   // 17 minutes; past that no more samples are kept
    lag_trace_ = t;
    app::PlayerController* const c = controller_.get();
    t->th = std::thread([t, c] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        LARGE_INTEGER f, t0, now;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        while (!t->stop.load()) {
            QueryPerformanceCounter(&now);
            const engine::PlaybackSnapshot s = c->engine().snapshot();
            win32::SynthUi::FmTraceRead r;
            win32::SynthUi::get().fm_trace_read(r);
            if (t->s.size() < t->s.capacity()) {
                LagTrace::S x;
                x.t_ms = static_cast<int32_t>((now.QuadPart - t0.QuadPart) * 1000 / f.QuadPart);
                x.song_ms = static_cast<int32_t>(s.last_dispatched_timeline_microseconds / 1000);
                x.due_ms = static_cast<int32_t>(s.intended_timeline_microseconds / 1000);
                x.lag_ms = static_cast<int32_t>(s.current_lag_microseconds / 1000);
                x.behind_ms = static_cast<int32_t>((s.intended_timeline_microseconds - s.last_dispatched_timeline_microseconds) / 1000);
                x.qage_ms = static_cast<int32_t>(s.queue_age_microseconds / 1000);
                x.events = s.processed_events;
                x.in = r.in; x.dropped = r.dropped; x.late = r.late; x.gaps = r.gaps; x.waiting = r.waiting;
                t->s.push_back(x);
            }
            for (int i = 0; i < 25 && !t->stop.load(); ++i) Sleep(10);   // 250 ms, ended within about 10 ms by stop
        }
    });
}

void MainWindow::lag_trace_stop()
{
    LagTrace* t = lag_trace_;
    if (!t) return;
    lag_trace_ = nullptr;
    t->stop.store(true);
    if (t->th.joinable()) t->th.join();
    std::string out = "fm_lag_trace: one line per sample, every 250 ms of the PC's clock from Play to Completed (ms): t, song time sent, song time due,"
        " lateness of the last event sent, due minus sent, the engine queue's oldest wait, events sent; then the FM synth's messages received,"
        " dropped, of them too late, waiting, sound gaps\n";
    char line[200];
    for (const LagTrace::S& x : t->s) {
        std::snprintf(line, sizeof(line), "lt %d %d %d %d %d %d %lld %llu %llu %llu %lld %llu\n", x.t_ms, x.song_ms, x.due_ms, x.lag_ms, x.behind_ms, x.qage_ms,
            static_cast<long long>(x.events), static_cast<unsigned long long>(x.in), static_cast<unsigned long long>(x.dropped),
            static_cast<unsigned long long>(x.late), static_cast<long long>(x.waiting), static_cast<unsigned long long>(x.gaps));
        out += line;
    }
    out += "fm_lag_trace_end samples=" + std::to_string(t->s.size()) + "\n";
    lag_trace_text_ = out;
    delete t;
}

bool MainWindow::register_class(HINSTANCE instance)
{
    INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS |
        ICC_WIN95_CLASSES };
    InitCommonControlsEx(&controls);
    register_control_classes(instance);
    register_dialog_classes(instance);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &MainWindow::window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kMainClass;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    // the 16 x 16 image for the title-bar and Retro title bar mini icon (LoadIcon gives the large one, shrunk)
    wc.hIconSm = reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (wc.hIconSm == nullptr) wc.hIconSm = wc.hIcon;
    wc.style = CS_DBLCLKS;
    return RegisterClassExW(&wc) != 0;
}

std::atomic<int> MainWindow::direct_probe_standin{ 0 };

bool MainWindow::create(HINSTANCE instance, int showCommand, const TestOptions& options)
{
    instance_ = instance;
    launched_inactive_ = (showCommand == SW_SHOWNOACTIVATE || showCommand == SW_SHOWMINNOACTIVE || showCommand == SW_SHOWNA || showCommand == SW_SHOWMINIMIZED);
    options_ = options;
    if (options.direct_check_standin != 0) direct_probe_standin = options.direct_check_standin;
    if (options.refresh_ms > 0) refresh_interval_ms_ = options.refresh_ms;
    StatisticsApi::set_paint_all(options.display_paint_all);
    DisplayPacer::instance().configure(options.pace_mode == 1 ? PaceMode::Display : options.pace_mode == 2 ? PaceMode::Timer : PaceMode::Auto,
        options.pace_max_hz, options.pace_hz);
    win32::LivePages::instance().set_test_options(options.display_budget_permille, options.display_fixed_tier, options.adaptive_display);   
    // Remembered settings: read once, before anything is built. Automated launches (self-test, screenshots, reports, auto-close)
    // never read or write the user's file unless they name one with --settings; --no-settings turns them off for any launch.
    app::SettingsLoad remembered;
    const bool automated = options.selftest || options.auto_close_ms > 0 || options.close_when_done_ms > 0 || !options.screenshot_file.empty() || !options.popup_file.empty() || !options.sysmenu_shot_file.empty() || !options.channels_shot_file.empty() ||
        !options.thread_report_file.empty() || options.record_refresh;
    if (!options.no_settings && (!options.settings_path.empty() || options.settings_default || !automated)) {
        settings_store_.reset(new app::SettingsStore(win32::make_settings_io(options.settings_path)));
        remembered = settings_store_->load();
        settings_load_note_ = !settings_store_->note().empty();
    }
    const bool haveSettings = settings_store_ != nullptr;
    few_cpu_stored_ = remembered.settings.few_cpu_yield;
    timer_mode_stored_ = remembered.settings.timer_mode;   // (-1 when there is no settings file)
    timer_mode_override_ = options.timer_mode;
    midibn::win32::apply_timer_mode_setting(timer_mode_in_force());   // before any playback thread starts
    if (options.scale_percent != 0) ctx_.set_scale(options.scale_percent);
    else if (haveSettings && remembered.settings.scale_percent != 100) ctx_.set_scale(remembered.settings.scale_percent);
    scale_percent_ = ctx_.scale_percent();
    if (haveSettings) {
        show_processing_ = remembered.settings.show_processing;
        show_statistics_ = remembered.settings.show_statistics;
        kdmapi_choice_ = remembered.settings.kdmapi_provider;   //
        kdmapi_seen_ = remembered.settings.kdmapi_providers_seen;
        channel_preset_mode_ = remembered.settings.channel_preset_mode;
        channel_presets_ = remembered.settings.channel_presets;
        win32::set_kdmapi_provider_choice(win32::utf8_to_wide(kdmapi_choice_));
    }

    files_.reset(new win32::Win32FileSystem());
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = files_.get();
    env.files_owner = files_;
    env.list_devices = [] { startup_mark("devices_begin"); std::vector<platform::OutputDeviceInfo> d = take_output_devices(); startup_mark("devices_listed"); return d; };
    env.create_winmm = [] { startup_mark("winmm_begin"); std::shared_ptr<platform::MidiOutput> o(new win32::WinMmMidiOutput()); startup_mark("winmm_created"); return o; };
    env.create_kdmapi = [] { startup_mark("kdmapi_begin"); std::shared_ptr<platform::MidiOutput> o(new win32::KdmApiMidiOutput()); startup_mark("kdmapi_created"); return o; };
    env.create_winmm_direct = [] { return std::shared_ptr<platform::MidiOutput>(new win32::WinMmDirectOutput()); };   // DD-085
    env.list_inputs = [] { return win32::WinMmMidiInput::enumerate_devices(); };                                    // MIDI In
    env.create_input = [] { return std::unique_ptr<platform::MidiInput>(new win32::WinMmMidiInput()); };
    // R1: decided when the output selection changes, on the controller's worker thread. resolve_direct_device borrows the
    // drivers winmm already loaded and never opens the device.
    env.probe_direct = [](uint32_t id) {
        app::DirectProbeResult result;
        const int standin = direct_probe_standin.load();
        if (standin == 3) Sleep(1500);   // like 1, but answers late (the visual gate ticks the box first)
        if (standin == 1 || standin == 3) { result.reason = "it is served by Windows' own MIDI driver (stand-in for the self-test)"; return result; }
        if (standin == 2) { result.usable = true; return result; }
        win32::DirectResolution r = win32::resolve_direct_device(id);
        if (r.ok && win32::driver_unresponsive(win32::utf8_to_wide(r.driver_file))) {   // DD-094
            result.reason = "the synthesizer's driver stopped answering earlier, so this program does not call it again";
            return result;
        }
        result.usable = r.ok;
        result.reason = r.reason;
        return result;
    };
    env.quiet_output_removal = true;   // an unplug during playback shows no box; playback goes on on None
    env.show_unplugged_placeholder = true;
    env.output_unplugged = [this] { return controller_ && controller_->selected_output_is_gone(); };
    env.defer_device_listing = true;   // DD-057
    win32::SynthUi::get().install(env, settings_store_ != nullptr);   // adds the output "Built-in synth (Sonivox)" (and, in the private build, "Integrated BASSMIDI")
    env.pointer_size = static_cast<int>(sizeof(void*));
    if (sizeof(void*) == 4) {   // 32-bit build: warn at half of the real user-mode address space (2 GiB on 64-bit Windows, 1 GiB on 32-bit Windows / XP, 1.5 GiB with /3GB)
        SYSTEM_INFO systemInfo;
        GetSystemInfo(&systemInfo);
        env.memory_warning_bytes = midibn::half_address_space_warning_threshold(reinterpret_cast<uintptr_t>(systemInfo.lpMaximumApplicationAddress));
    }
    env.private_bytes = [] { return static_cast<int64_t>(win32::process_memory().current_private); };
    std::shared_ptr<std::atomic<HWND> > wakeTarget = wake_target_;   // never this object (it may be gone)
    env.wake_ui = [wakeTarget] {
        HWND target = wakeTarget->load();
        if (target) PostMessageW(target, WM_MIDIBN_WAKE, 0, 0);
    };
    env.culture = system_number_culture();
#ifdef MIDIBN_WIN98_BUILD
    // Windows 98 (port B, step B3; as the trial window): the large-file question waits on a plain Windows event, there is
    // no x64 version to advise, the address space is 1 GiB at most, the warning comes at half the physical memory, and
    // there is no live memory reading (the user's decision of 11-19, Q5).
    env.create_answer_event = [] { return std::unique_ptr<platform::WakeEvent>(new win32::Win32WakeEvent(false, false)); };
    env.x64_alternative = false;
    env.architecture_limit_bytes = static_cast<int64_t>(1024) * 1024 * 1024;
    {
        MEMORYSTATUS status;
        status.dwLength = sizeof(status);
        GlobalMemoryStatus(&status);
        env.memory_warning_bytes = static_cast<int64_t>(status.dwTotalPhys) / 2;
    }
    env.private_bytes = nullptr;
#endif
    env.has_initial_settings = haveSettings;
    env.initial_settings = remembered.settings;
    startup_mark("environment");
    controller_.reset(new app::PlayerController(env));
    startup_mark("controller");
    if (haveSettings && !settings_store_->note().empty())
        controller_->set_settings_note(settings_store_->note().text, settings_store_->note().detail);
    if (options.force_large_warning) controller_->set_force_large_file_checks_for_tests(true, true);

    int clientWidth = options.client_width > 0 ? options.client_width : ctx_.px(790);
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT rect = { 0, 0, clientWidth, ctx_.px(500) };
    AdjustWindowRectEx(&rect, style, FALSE, 0);
#ifdef MIDIBN_WIN98_BUILD
    // Trial 6 (11-23, "on a 640x480 display I always have to reduce the width"): the first window fits the work area (the
    // narrow width switches to the compact view by itself); an explicit --width is kept. With --position (the trial's BATs use
    // 40,40) the window fits between that point and the work area's right and bottom edges: Windows 98 clips repaints to the
    // screen, so a window reaching past it fails the self-test's repaint checks.
    if (options.client_width <= 0) {
        RECT work = {};
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) && work.right - work.left > 0) {
            if (options.has_position && options.position_x > work.left && options.position_x < work.right - 200) work.left = options.position_x;
            if (options.has_position && options.position_y > work.top && options.position_y < work.bottom - 200) work.top = options.position_y;
            const int overW = (rect.right - rect.left) - (work.right - work.left), overH = (rect.bottom - rect.top) - (work.bottom - work.top);
            if (overW > 0) rect.right -= overW;
            if (overH > 0) rect.bottom -= overH;
        }
    }
#endif
    // on a small screen the first window is at most 75 % of the work area's width of the monitor it opens on.
    // The window's size is not remembered between runs (settings_store.h), so there is no saved width to clamp. An explicit
    // --width is kept (tests) unless --work-width simulates a monitor.
    if (options.client_width <= 0 || options.sim_work_width > 0) {
        const int workWidth = options.sim_work_width > 0 ? options.sim_work_width : startup_work_width();
        rect.right = rect.left + limit_start_width(rect.right - rect.left, workWidth);
    }
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    // DD-106: v1's CenterScreen: centred in the work area of the monitor that holds the mouse pointer.
    POINT origin = startup_window_origin(width, height);
    int x = origin.x, y = origin.y;
    if (options.has_position) { x = options.position_x; y = options.position_y; }
    CreateWindowExW(WS_EX_ACCEPTFILES, kMainClass, product_title(), style, x, y, width, height, nullptr, nullptr, instance, this);
    if (!window_) return false;
#ifdef MIDIBN_WIN98_BUILD
    // Trial 13 ("In 9x, the icon at the top left of the window and the taskbar is the generic windows icon"): the
    // title bar and taskbar take the 16-pixel picture; loaded by size rather than shrunk from the 32-pixel one.
    if (HICON smallIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                                    GetSystemMetrics(SM_CYSMICON), 0)))
        SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    if (HICON big = LoadIconW(instance, MAKEINTRESOURCEW(1))) SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
#endif
    startup_mark("window");
    host_.controller = controller_.get();
    host_.ctx = &ctx_;
    host_.main_window = window_;
    host_.analysis_seek = [this](int64_t microseconds) { controller_->analysis_seek(microseconds); after_action(); };
    host_.toggle_transport = [this] { controller_->play_clicked(); after_action(); };
    host_.open_channels = [this] { open_channels(); };
    host_.request_refresh = [this] { after_action(); };
    host_.open_routing = [this] { open_routing(); };
    host_.get_channel_presets = [this](int& mode, std::vector<std::string>& lines) { mode = channel_preset_mode_; lines = channel_presets_; };
    host_.set_channel_presets = [this](int mode, const std::vector<std::string>& lines) {
        channel_preset_mode_ = mode;
        channel_presets_ = lines;
        save_settings_if_changed();
    };
    if (options.borderless_style >= 0) {
        set_borderless_style(static_cast<BorderlessStyle>(std::min(options.borderless_style, kBorderlessStyleCount - 1)));
        set_borderless(true);
    }
    else if (haveSettings) {
        g_style_read_as_zero = remembered.state != app::SettingsLoadState::Missing && remembered.settings.borderless_style == 0;
        set_borderless_style(static_cast<BorderlessStyle>(remembered.settings.borderless_style));
        // project decision of 12-17): a new user (no settings file yet) starts with the borderless main window in the
        // Modern title bar size; any saved choice, including a saved "off", loads unchanged.
        if (remembered.settings.borderless || remembered.state == app::SettingsLoadState::Missing) set_borderless(true);
    }
    if (haveSettings && remembered.settings.always_on_top) toggle_always_on_top();
    // The few-processor option: offered only on a one-core PC and on by default there (a Hyper-Threaded single core too:
    // decided 2026-10-30 after the Pentium 4 test); a remembered choice wins. The remembered value is kept as read while
    // the option is not offered.
    if (midibn::win32::few_cpu_yield_option_available()) {
        few_cpu_yield_ = app::few_cpu_effective(few_cpu_stored_, midibn::win32::usable_logical_processors(), true);
        apply_few_cpu_option(true);   // Above Normal with a 1 ms nap per 16 ms behind (in-process synths: the pre-12-04 form)
        update_system_menu_states();
    }
    kdmapi_found_ = win32::kdmapi_found_providers();   // the "Provider..." button shows when more than one KDMAPI provider is found
    relayout();
    startup_mark("relayout");
    // Fill every control from the controller's first view (device list, labels, values, enabled states)
    // before the window is shown; relayout() applies the view only when the compact state changes.
    controller_->refresh();
    apply_view(true);
    startup_mark("view");
    ::midibn::back::show(window_, showCommand);   // (stay_in_back.h)
    // (project decision of 11-20: the box stayed ticked but did nothing until switched off and on): a TOPMOST request made before the window is
    // shown is lost, so a remembered "Always on top" is applied again now that the window is visible.
    if (always_on_top_) SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    startup_mark("shown");
    UpdateWindow(window_);
    startup_mark("painted");
    PostMessageW(window_, WM_MIDIBN_ACCESSIBLE_NAMES, 0, 0);   // DD-058
#ifdef MIDIBN_WIN98_BUILD
    // Windows 98 fork (trial 12): on a machine with little free memory (Windows 95, 32 MB) the real large-file warning appeared
    // for the self-test's own song and stopped the unattended test 3 until the user pressed Continue. Under --selftest it is
    // answered Continue automatically whenever the self-test itself is not testing that warning.
    if (options.selftest) SetTimer(window_, kTimerSelftestWarning, 250, nullptr);
#endif
    // the auto-close timer starts before the file is opened (a message box shown during the open used to hold the
    // timer back), and an automated run logs a message instead of waiting for a click that never comes.
    // every automated run (self-test, reports, close timers) logs messages instead of waiting for a click that never
    // comes (12-11: a self-test with a missing --open file sat on a hidden-desktop box for over 10 minutes).
    if (options.selftest || options.auto_close_ms > 0 || options.close_when_done_ms > 0 || options.record_refresh || !options.thread_report_file.empty())
        set_messages_logged_only(true);
    if (options.auto_close_ms > 0) {
        SetTimer(window_, kTimerAutoClose, static_cast<UINT>(options.auto_close_ms), nullptr);
    }
    if (!options.open_file.empty()) {
        controller_->open_file(U(options.open_file));
        test_play_pending_ = options.play;
        after_action();
    }
    // (review P2-2): the "Sound output stopped, retrying" line follows the synth's sound output also when nothing plays
    // (stopped, paused, MIDI In off): a slow look, one counter read, the line redrawn only when the state changed.
    SetTimer(window_, kTimerSoundLost, 500, nullptr);
    if (!options.popup_file.empty()) SetTimer(window_, kTimerPopupShot, 700, nullptr);
    if (!options.sysmenu_shot_file.empty() || !options.channels_shot_file.empty()) SetTimer(window_, kTimerSysMenuShot, 1200, nullptr);   // pictures
    // --thread-report: with --play the timer starts when playback does (handle_wake); otherwise now.
    if (!options.thread_report_file.empty() && !options.play)
        SetTimer(window_, kTimerThreadReport, static_cast<UINT>(options.thread_report_delay_ms), nullptr);
    if (!options.screenshot_file.empty()) SetTimer(window_, kTimerScreenshot, static_cast<UINT>(options.screenshot_delay_ms), nullptr);
    return true;
}

LRESULT CALLBACK MainWindow::window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<MainWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        self->window_ = window;
        self->wake_target_->store(window);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    LRESULT result = self->handle(message, wParam, lParam);
    if (message == WM_SYSCOMMAND) self->save_settings_if_changed();   // the title-bar menu's own options (scale, borderless, ...)
    if (message == WM_NCDESTROY) {
        self->window_ = nullptr;
        self->wake_target_->store(nullptr);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    }
    return result;
}

// ------------------------------------------------------------------ construction of the controls

namespace {

// A group frame covers its whole group, so the main window (WS_CLIPCHILDREN) never paints inside it, and the
// standard group box draws only its border and caption: the space between the controls kept whatever the
// window surface held (white on screen). The frame now fills its own interior with the face colour first.
// WS_CLIPSIBLINGS keeps that fill off the controls above it.
LRESULT CALLBACK group_frame_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR)
{
    if (message == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        FillRect(dc, &ps.rcPaint, GetSysColorBrush(COLOR_BTNFACE));
        DefSubclassProc(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        EndPaint(window, &ps);
        return 0;
    }
    if (message == WM_ERASEBKGND) return 1;
    return DefSubclassProc(window, message, wParam, lParam);
}

// (self-test only): the top-level window of this class and title that belongs to THIS process. FindWindowW alone finds the
// first such window on the whole desktop, so a second self-test running on the same PC (the other build, another helper) could
// answer or close this process's large-file warning or Track routing editor, and this one could answer theirs.
HWND find_own_window(const wchar_t* class_name, const wchar_t* title)
{
    const DWORD self = GetCurrentProcessId();
    for (HWND w = FindWindowExW(nullptr, nullptr, class_name, title); w; w = FindWindowExW(nullptr, w, class_name, title)) {
        DWORD owner = 0;
        GetWindowThreadProcessId(w, &owner);
        if (owner == self) return w;
    }
    return nullptr;
}

} // namespace

HWND MainWindow::make_button(int id, const wchar_t* text, DWORD style)
{
    HWND button = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | style, 0, 0, 10, 10, window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    attach_scaled_button(button, &ctx_);   // check boxes draw at the Application scale (no-op for push buttons)
    return button;
}

HWND MainWindow::make_combo(int id)
{
    return CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0,
        100, 200, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
}

HWND MainWindow::make_static_label(int id, int style) { return create_label(window_, id, style, &ctx_); }

void MainWindow::build_controls()
{
    const wchar_t* groupTitles[4] = { L"File and output", L"Processing model", L"Playback", L"Statistics" };
    startup_mark("build_begin");
    for (int i = 0; i < 4; ++i)
        group_[i] = CreateWindowExW(0, L"BUTTON", groupTitles[i], WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | BS_GROUPBOX, 0, 0, 10, 10, window_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdGroupFile + i)), instance_, nullptr);

    // Caption buttons (borderless chrome): classic strip, integrated header, auto-hide overlay.
    const wchar_t* captionNames[4] = { L"Window menu", L"Minimize window", L"Maximize window", L"Close window" };
    const CaptionGlyph glyphs[4] = { GlyphMenu, GlyphMinimize, GlyphMaximize, GlyphClose };
    for (int s = 0; s < 3; ++s)
        for (int k = 0; k < 4; ++k) {
            caption_[s][k] = create_caption_button(window_, IdCaptionBase + s * 10 + k, glyphs[k], &ctx_, captionNames[k]);
            SendMessageW(caption_[s][k], WM_USER + 1,
                s == 1 ? GetSysColor(COLOR_BTNFACE) : GetSysColor(COLOR_BTNSHADOW), 0);   // strip and overlay are ControlDark
            ShowWindow(caption_[s][k], SW_HIDE);
            set_accessible_name(caption_[s][k], captionNames[k]);
        }

    startup_mark("captions");
    open_ = make_button(IdOpen, L"Open MIDI...");
    file_label_ = make_static_label(IdFileLabel, LabelLeft | LabelEllipsis | LabelTooltip);
    info_label_ = make_static_label(IdInfoLabel, LabelRight | LabelTooltip);
    load_status_ = make_static_label(IdLoadStatus, LabelLeft | LabelEllipsis | LabelTooltip);
    progress_overall_ = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdProgressOverall)), instance_, nullptr);
    progress_stage_ = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdProgressStage)), instance_, nullptr);
    SendMessageW(progress_overall_, PBM_SETRANGE32, 0, 1000);
    SendMessageW(progress_stage_, PBM_SETRANGE32, 0, 1000);
    output_label_ = make_static_label(IdOutputLabel, LabelRight);
    SetWindowTextW(output_label_, L"MIDI output:");
    output_ = make_combo(IdOutput);
    direct_ = make_button(IdDirect, L"Direct WinMM", BS_AUTOCHECKBOX);   // created before KDMAPI: Tab goes output list, Direct WinMM, KDMAPI
    kdmapi_ = make_button(IdKdmapi, L"KDMAPI", BS_AUTOCHECKBOX);
    kdmapi_provider_ = make_button(IdKdmapiProvider, L"Provider...");   // switch the KDMAPI provider during a session
    state_ = make_static_label(IdState, LabelRight);
    live_state_ = make_static_label(IdLiveState, LabelRight | LabelTooltip);   // LabelTooltip: the label takes the mouse, so its tooltip can show   // MIDI In figures: left of the state word, own label

    queue_check_ = make_button(IdQueueCheck, L"Queue length limit:", BS_AUTOCHECKBOX);
    queue_value_ = create_scrub_field(window_, IdQueueValue, &ctx_, &controller_culture_, [this](int64_t start, int64_t pixels) {
        return controller_->scrub_value(false, start, pixels);
    });
    // a drag that would restart playback does it once, here, with the last value
    scrub_field_set_drag_end(queue_value_, [this] { controller_->end_queue_value_drag(); after_action(); });
    events_label_ = make_static_label(IdEventsLabel, LabelLeft);
    overflow_label_ = make_static_label(IdOverflowLabel, LabelRight);
    SetWindowTextW(overflow_label_, win32::synth_word(app::UiWord::Overflow, L":").c_str());   // (review F3): names from the shared word table
    overflow_ = make_combo(IdOverflow);
    rate_label_ = make_static_label(IdRateLabel, LabelLeft);
    rate_ = make_combo(IdRate);
    for (int i = 0; i < app::kRateModelChoiceCount; ++i)
        SendMessageW(rate_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(app::rate_choice_full_label(rate_index_to_choice(i))).c_str()));
    SendMessageW(rate_, CB_SETCURSEL, 0, 0);
    install_rate_popup(rate_, &ctx_);
    service_label_ = make_static_label(IdServiceLabel, LabelLeft);
    processing_value_ = create_scrub_field(window_, IdProcessingValue, &ctx_, &controller_culture_, [this](int64_t start, int64_t pixels) {
        return controller_->scrub_value(true, start, pixels);
    });
    scrub_field_set_drag_end(processing_value_, [this] { controller_->end_rate_drag(); after_action(); });   //
    unit_label_ = make_static_label(IdUnitLabel, LabelLeft);
    din_ = make_button(IdDin, L"5-pin DIN");
    slider_ = create_slider(window_, IdSlider, &ctx_);

    tempo_label_ = make_static_label(IdTempoLabel, LabelLeft);
    SetWindowTextW(tempo_label_, L"Tempo:");
    tempo_value_ = create_scrub_field(window_, IdTempoValue, &ctx_, &controller_culture_, nullptr);   // linear drag: 1 % per 4 pixels (was 2)
    tempo_readout_ = make_static_label(IdTempoReadout, LabelLeft | LabelEllipsis | LabelTooltip);
    // double-click, F4 or Alt+Down on a number box opens a list of common values for what it means now
    scrub_field_set_common(queue_value_, [this] { return common_list_for(last_view_.queue_value); });
    scrub_field_set_common(processing_value_, [this] { return common_list_for(last_view_.processing_value); });
    scrub_field_set_common(tempo_value_, [this] { return common_list_for(last_view_.tempo_value); });
    timeline_ = create_timeline(window_, IdTimeline, &ctx_);
    play_ = make_button(IdPlay, L"Play");
    stop_ = make_button(IdStop, L"Stop");
    back5_ = make_button(IdBack5, (std::wstring(ui::label_minus(ctx_.scale_percent())) + L"5 sec").c_str());
    forward5_ = make_button(IdForward5, L"+5 sec");
    analysis_ = make_button(IdAnalysis, L"Analysis...");
    reset_ = make_button(IdReset, win32::synth_word(app::UiWord::ResetStatistics).c_str());
    stats_ = create_statistics(window_, IdStats, &ctx_);

    startup_mark("controls");
    set_all_fonts();
    // The closed height of a native combo box depends on the font.
    RECT r;
    GetWindowRect(output_, &r);
    combo_closed_h_ = r.bottom - r.top;

    startup_mark("fonts");
    tooltips_.create(window_);
    HWND tipped[] = { tempo_readout_, open_, file_label_, info_label_, output_, direct_, kdmapi_, kdmapi_provider_, queue_check_, queue_value_, overflow_, rate_, processing_value_, din_, tempo_value_,
        slider_, play_, reset_, back5_, forward5_, analysis_, stop_, load_status_, progress_overall_, progress_stage_, live_state_ };
    for (size_t i = 0; i < sizeof(tipped) / sizeof(tipped[0]); ++i) tooltips_.add_control(tipped[i]);

    startup_mark("tooltips");
    // The window text of these controls is what accessibility tools read as their name.
    SetWindowTextW(timeline_, L"Playback position");
    SetWindowTextW(slider_, L"Rate");
    SetWindowTextW(stats_, L"Statistics readouts");
    set_accessible_name(output_, L"MIDI output");
    set_accessible_name(rate_, L"Rate model");
    set_accessible_name(overflow_, L"Overflow policy");
    set_accessible_name(slider_, L"Rate");
    set_accessible_name(timeline_, L"Playback position");
    set_accessible_name(stats_, L"Statistics");
    set_accessible_name(queue_value_, L"Queue length limit");
    set_accessible_name(processing_value_, L"Processing time per event");
    set_accessible_name(tempo_value_, L"Tempo scale in percent");
    set_accessible_name(tempo_readout_, L"Tempo readout");
    set_accessible_name(file_label_, L"File name");
    set_accessible_name(info_label_, L"File information");
    set_accessible_name(state_, L"Playback state");
    set_accessible_name(live_state_, L"MIDI In figures");
    set_accessible_name(kdmapi_provider_, L"KDMAPI provider");
    startup_mark("access_names");
    // The group frames were created first, which puts them at the top of the sibling z-order. Every control
    // has WS_CLIPSIBLINGS, so a frame above it would clip it away completely: move the frames to the bottom
    // (they take no input and are not tab stops, so the tab order is unchanged).
    for (int i = 0; i < 4; ++i) {
        SetWindowPos(group_[i], HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
        SetWindowSubclass(group_[i], &group_frame_proc, 1, 0);
    }
    win32::SynthUi::get().create(window_, output_, &ctx_);   // the "Synth..." button beside the output list
    win32::SynthUi::get().set_saved_message(WM_MIDIBN_SYNTH_SAVED);   // a settings file that cannot be written is said here
    if (options_.no_settings || options_.has_position) win32::SonivoxPanel::set_remember_place(false);   // an explicit position or a settings-free launch never takes the remembered place (it may be on the 4K screen)
    // the synth windows' status line shows only while the song plays (the state as the window last showed it)
    win32::SynthUi::get().set_playing_query([this] { return last_view_.state_text.compare(0, 7, "Playing") == 0; });
    install_child_hooks();
    startup_mark("hooks");
}

void MainWindow::set_all_fonts()
{
    HWND all[] = { group_[0], group_[1], group_[2], group_[3], open_, output_, direct_, kdmapi_, kdmapi_provider_, queue_check_, queue_value_, overflow_, rate_,
        tempo_value_,
        processing_value_, din_, play_, stop_, back5_, forward5_, analysis_, reset_ };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) SendMessageW(all[i], WM_SETFONT, reinterpret_cast<WPARAM>(ctx_.ui_font()), TRUE);
    win32::SynthUi::get().apply_fonts();
}

void MainWindow::install_child_hooks()
{
    for (HWND child = GetWindow(window_, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        bool captionButton = false;
        for (int s = 0; s < 3; ++s)
            for (int k = 0; k < 4; ++k) captionButton = captionButton || child == caption_[s][k];
        install_edge_passthrough(child, captionButton && !options_.old_caption_band ? 1 : 0);   // caption buttons keep their whole drawn area
        DragAcceptFiles(child, TRUE);
    }
}

// ------------------------------------------------------------------ layout

// (project decision of 12-17): at 50 % the pixel font's views need more than 640 units (about 440 pixels against 320). A narrow window
// became compact, grew to the compact view's need, was then above the fixed point and went back to the standard view, which
// grew it again. With the pixel font both views' needs are now measured (layout without applying, for the current content)
// before the choice: the window is compact while it is narrower than the standard view's need. The real layout that follows
// rewrites everything the measuring passes touched.
bool MainWindow::compute_compact(int clientWidth)
{
    if (!ui::pixel_font_on(ctx_.scale_percent())) {
        standard_min_width_ = compact_min_width_ = 0;
        return clientWidth < ctx_.px(640);
    }
    const bool was = compact_;
    compact_ = false;
    layout(clientWidth, false);
    standard_min_width_ = last_pixel_need_;
    compact_ = true;
    layout(clientWidth, false);
    compact_min_width_ = last_pixel_need_;
    compact_ = was;
    return clientWidth < std::max(ctx_.px(640), standard_min_width_);
}

int MainWindow::non_client_height() const
{
    if (!window_) return 0;
    RECT window, client;
    GetWindowRect(window_, &window);
    GetClientRect(window_, &client);
    return std::max<LONG>(0, (window.bottom - window.top) - client.bottom);
}

void MainWindow::relayout()
{
    // DD-090: a size change that arrives while the layout runs (the window's own height correction, or a size set by
    // another program while this one is busy) is not dropped: the layout runs again for the final size.
    if (in_layout_) { relayout_again_ = true; return; }
    if (!window_ || IsIconic(window_)) return;
    in_layout_ = true;
    for (int pass = 0; pass < 3; ++pass) {
        relayout_again_ = false;
        RECT c;
        GetClientRect(window_, &c);
        if (c.right > 0) {
            bool compact = compute_compact(c.right);
            if (compact != compact_ && !closing_) {   // the controller is not touched while it closes
                compact_ = compact;
                controller_->set_compact(compact_);
                StatisticsApi::set_compact(stats_, compact_);
                controller_->refresh();
                apply_view(true);
            }
            required_client_height_ = layout(c.right, true);
            // the Rate model names (the long one where it fits) follow the box's width; they were fitted only when the view changed
            RECT box = {};
            if (rate_ && GetClientRect(rate_, &box) && box.right != rate_names_width_) {
                rate_names_width_ = box.right;
                update_rate_combo_labels();
            }
            apply_window_constraints();
        }
        if (!relayout_again_) break;
    }
    in_layout_ = false;
}

void MainWindow::apply_window_constraints()
{
    required_outer_height_ = required_client_height_ + non_client_height();
    if (IsIconic(window_)) return;
    RECT rect;
    GetWindowRect(window_, &rect);
    if (IsZoomed(window_)) {
        // a maximized window keeps its width and follows the content's height too (it is asked for that height once, when
        // it is maximized). Made large from the compact view it was too low for the standard one: the Statistics were cut off.
        if (rect.bottom - rect.top != required_outer_height_)
            SetWindowPos(window_, nullptr, 0, 0, rect.right - rect.left, required_outer_height_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    RECT client;
    GetClientRect(window_, &client);
    // with the pixel font at 50 % the window is never narrower than its measured text needs
    const int outerW = std::max<int>(rect.right - rect.left, min_client_width_ + ((rect.right - rect.left) - client.right));
    if (rect.bottom - rect.top != required_outer_height_ || outerW != rect.right - rect.left)
        SetWindowPos(window_, nullptr, 0, 0, outerW, required_outer_height_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

int MainWindow::layout(int W_, bool apply)
{
    const app::PlayerView& v = last_view_;
    const bool compact = compact_;
    const int fh = ctx_.font_height();
    auto px = [this](int c) { return ctx_.px(c); };
    const int btnH = fh + ctx_.button_padding();   // DD-099
    const int comboH = combo_closed_h_ > 0 ? combo_closed_h_ : fh + px(8);
    const int checkH = fh + px(4);
    const int editH = fh + px(4);
    const int dropH = px(220);

    HDWP defer = apply ? BeginDeferWindowPos(90) : nullptr;
    auto place = [&](HWND window, int x, int y, int w, int h, bool visible, int extraHeight = 0) {
        if (!apply || window == nullptr) return;
        // Leave a control alone when nothing about it changes. While a file loads, every progress text change
        // relays the window out; repositioning a combo box makes it momentarily as tall as its drop-down list
        // (until it shrinks itself back), which covered the controls below it in the visual gate.
        RECT current;
        GetWindowRect(window, &current);
        MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&current), 2);
        const int targetH = std::max(1, h + extraHeight), closedH = std::max(1, h);
        const int curH = current.bottom - current.top;
        if (current.left == x && current.top == y && current.right - current.left == std::max(1, w) &&
            (curH == targetH || (extraHeight > 0 && curH == closedH)) &&
            ((GetWindowLongW(window, GWL_STYLE) & WS_VISIBLE) != 0) == visible)
            return;
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        // DD-090: a control whose size changes is repainted completely. Without SWP_NOCOPYBITS Windows keeps the old
        // pixels and repaints only the newly uncovered strip, which left stale text and frame lines behind while the
        // window was resized (right-aligned labels, the statistics columns, the group frames). A control that only
        // moves keeps its pixels (they are still right).
        if (current.right - current.left != std::max(1, w) || (curH != targetH && !(extraHeight > 0 && curH == closedH)))
            flags |= SWP_NOCOPYBITS;
        defer = DeferWindowPos(defer, window, nullptr, x, y, std::max(1, w), std::max(1, h + extraHeight), flags);
    };

    const bool strip = borderless_ && strip_style();
    const bool integrated = borderless_ && style_ == BorderlessStyle::IntegratedHeader;
    const bool overlay = borderless_ && style_ == BorderlessStyle::AutoHideOverlay;
    const int pad = px(compact ? 2 : 5);
    // (project decision of 11-26): the Classic strip keeps its Windows
    // 10/11 size where a visual style draws the windows, and takes the system title bar's height (and the system's
    // button cell width) where Windows draws classic title bars (Windows 98/2000, the classic theme). The Retro title
    // bar and the Bevelled strip always take the system title bar's height.
    // (project decision of 11-26): style 0 is the modern-size
    // strip (30 high, 42-wide buttons at 100 %) on every system; style 5 is the same strip at the system title-bar size.
    const bool modernStrip = strip && style_ == BorderlessStyle::ClassicStrip;
    // (project decision): "System title-bar size" (5) takes the title bar a visual style really draws (31 high with
    // 46-wide buttons on Windows 10/11 at 100 %), the system title bar where Windows draws classic ones. The Retro title bar
    // takes Windows 2000's metrics where a visual style is on (project decision 11-27), the system's on classic systems.
    const bool themedSystem = caption_visual_styles_active();
    retro_windows2000_ = strip && style_ == BorderlessStyle::RetroTitleBar;   // (project decision of 11-27): Windows 2000 look on every system
    const SystemCaptionMetrics sysCap = retro_windows2000_ ? windows2000_caption_metrics(ctx_.scale_percent())
        : (strip && style_ == BorderlessStyle::SystemSizeStrip && themedSystem) ? themed_title_bar_metrics(ctx_.scale_percent())
        : system_caption_metrics(ctx_.scale_percent());
    const int stripH = !strip ? 0 : modernStrip ? px(30) : sysCap.height;
    strip_rect_ = { 0, 0, strip ? W_ : 0, stripH };
    int y = stripH + pad;
    const int gx = pad + px(compact ? 1 : 2);
    const int gw = std::max(10, W_ - 2 * gx);
    const int padL = px(compact ? 3 : 6), padT = px(compact ? 3 : 5), padB = px(compact ? 2 : 4);
    const int tp = px(1);
    const int gmTop = px(compact ? 0 : 1), gmBottom = px(compact ? 1 : 3);
    const int ix0 = gx + padL + tp, ix1 = gx + gw - padL - tp;
    const int iw = ix1 - ix0;
    // at 50 % the pixel font is about half as wide again as the normal 50 % font, so the
    // output row and the transport buttons need more room; the window grows to the measured need (min_client_width_).
    const bool pixelFont = ui::pixel_font_on(ctx_.scale_percent());
    int pixelInnerNeed = 0;

    // ---- caption buttons
    const int capW = px(46), capH = px(30);   // (user "yes", about 3:05 PM 11-26): Windows 10/11 size, 46 x 30 at 100 %
    for (int s = 0; s < 3; ++s)
        for (int k = 0; k < 4; ++k) place_hidden_[s][k] = true;

    // ---- File and output
    y += gmTop;
    const int g1top = y;
    const int innerTop1 = g1top + (integrated ? 0 : fh) + padT + tp;
    const int row0 = std::max(px(32), btnH + px(6));
    const int row1 = comboH + px(6);
    const int g1h = (innerTop1 - g1top) + row0 + row1 + tp + padB;

    // DD-091 (user-approved layout change, prompt 009): the Open MIDI... button fits its text with normal push-button
    // padding (8 canonical pixels a side), measured with the button's own font; it keeps one width for both of its texts
    // ("Open MIDI..." and "Cancel" while loading) and Windows' 75-pixel minimum, all scaled.
    HFONT openFont = open_ ? reinterpret_cast<HFONT>(SendMessageW(open_, WM_GETFONT, 0, 0)) : nullptr;
    if (openFont == nullptr) openFont = ctx_.ui_font();
    int openW = std::max(ctx_.text_width(openFont, L"Open MIDI..."), ctx_.text_width(openFont, L"Cancel")) + px(16);
    openW = std::max(openW, px(75));
    int menuW = integrated ? px(30) : 0;
    int outputLabelW = ctx_.text_width(L"MIDI output:") + px(6);
    int block0 = (integrated ? menuW + px(2) : 0) + openW + px(6);
    int col0W = std::max(block0, outputLabelW + px(3));
    int winBtnW = px(30);
    int winBtnsW = integrated ? 3 * winBtnW + px(4) : 0;

    int rowTop0 = innerTop1;
    int rowTop1 = rowTop0 + row0;
    file_row_rect_ = { ix0, rowTop0, ix1, rowTop0 + row0 };

    {
        int x = ix0;
        int btnY = rowTop0 + (row0 - btnH) / 2;
        if (integrated) {
            place(caption_[1][0], x, btnY, menuW, btnH, true);
            if (apply) sys_button_rect_[1] = { x, btnY, x + menuW, btnY + btnH };   // its menu opens here
            place_hidden_[1][0] = false;
            x += menuW + px(2);
        }
        place(open_, x, btnY, openW, btnH, true);
        // header: file name / info or loading status
        int hx = ix0 + col0W;
        int hEnd = ix1 - winBtnsW;
        int hw = std::max(10, hEnd - hx);
        if (v.loading) {
            int fileMin = compact ? 145 : 240, statusMin = compact ? 165 : 215;
            int statusIdeal = px(statusMin);
            std::wstring status = W(v.load_status);
            size_t cut = 0;
            while (cut <= status.size()) {
                size_t next = status.find_first_of(L"\r\n", cut);
                std::wstring line = status.substr(cut, next == std::wstring::npos ? std::wstring::npos : next - cut);
                statusIdeal = std::max(statusIdeal, ctx_.text_width(line) + px(12));
                if (next == std::wstring::npos) break;
                cut = next + 1;
            }
            statusIdeal = std::min(statusIdeal, px(compact ? 215 : 300));
            int statusW = std::min(statusIdeal, std::max(px(statusMin), hw - px(fileMin)));
            if (hw < px(fileMin) + px(statusMin)) statusW = std::max(1, hw / 2);
            place(file_label_, hx, rowTop0, hw - statusW, row0, true);
            place(load_status_, hx + hw - statusW + px(2), rowTop0, statusW - px(2), row0, true);
            place(info_label_, hx, rowTop0, 1, row0, false);
        }
        else {
            // DD-103: in the integrated header the short direct-status text sits at the top right, just left of the
            // minimize button, and takes its share out of the file-information space (at most 40 % of the header; the full
            // sentence is its tooltip; the file information keeps its two-line form and its tooltip).
            // (revised: the status moved to the Playback frame's caption row; the file information is back here,
            // fitted as in every other header style, so it never moves into the tooltip.)
            int fw = hw;
            int fileW = fw * (compact ? 45 : 48) / 100;
            info_in_file_tooltip_ = false;
            if (!v.notice.empty()) fileW = fw;   // a short line has the whole width
            else if (!v.file_info.empty()) {
                // decided by measured width, never by clipping: when even the two-line form is wider than the
                // room, the file information moves into the file name's tooltip and the name gets the room.
                std::wstring fitted = W(fit_file_info(v.file_info, fw - fileW, ctx_));
                int widest = 0;
                for (size_t cut = 0; cut <= fitted.size();) {
                    size_t next = fitted.find_first_of(L"\r\n", cut);
                    widest = std::max(widest, ctx_.text_width(fitted.substr(cut, next == std::wstring::npos ? std::wstring::npos : next - cut)));
                    if (next == std::wstring::npos) break;
                    cut = next + 1;
                }
                if (widest > fw - fileW - px(4)) { fileW = fw; info_in_file_tooltip_ = true; }
            }
            place(file_label_, hx, rowTop0, fileW, row0, true);
            place(info_label_, hx + fileW, rowTop0, fw - fileW, row0, !info_in_file_tooltip_ && v.notice.empty());
            if (apply) set_text_cached(info_label_, fit_file_info(v.file_info, fw - fileW, ctx_));   // DD-099
            place(load_status_, hx, rowTop0, 1, row0, false);
        }
        if (integrated) {
            int bx = ix1 - 3 * winBtnW;
            for (int k = 1; k <= 3; ++k) {
                place(caption_[1][k], bx + (k - 1) * winBtnW, btnY, winBtnW, btnH, true);
                place_hidden_[1][k] = false;
            }
        }
        // second row
        int labelY = rowTop1 + (row1 - fh) / 2;
        place(output_label_, ix0, rowTop1, col0W - px(3), row1, true);
        (void)labelY;
        int kdW = ctx_.text_width(L"KDMAPI") + ctx_.check_box_space();   // DD-099
        int directW = ctx_.text_width(L"Direct WinMM") + ctx_.check_box_space();
        int kdMargin = px(compact ? 4 : 10);
        // the playback state text moved to the Playback heading line, so only the loading panel's progress bars
        // use the right end of this row; the output list, "Direct WinMM" and KDMAPI share the rest.
        int rightW = v.loading ? px(compact ? 118 : 180) + px(compact ? 3 : 7) : 0;
        int rightX = ix1 - rightW;
        // the "Provider..." button sits right of the KDMAPI tick while more than one KDMAPI provider is found
        const wchar_t* providerLabel = compact ? L"..." : L"Provider...";   // the short label where the row is tight
        const int providerW = kdmapi_found_.size() >= 2 ? ctx_.text_width(providerLabel) + 2 * ctx_.button_padding() + px(2) : 0;
        if (kdmapi_provider_ && providerW > 0) { wchar_t cur[32] = {}; GetWindowTextW(kdmapi_provider_, cur, 31); if (std::wstring(cur) != providerLabel) SetWindowTextW(kdmapi_provider_, providerLabel); }
        int kdX = rightX - kdW - px(2) - providerW;
        int directX = kdX - directW - px(compact ? 6 : 10);
        int comboX = ix0 + col0W;
#ifdef MIDIBN_WIN98_BUILD
        // Windows 98: Direct WinMM, KDMAPI, Provider... and Synth... are hidden; the output list takes their room.
        directX = kdX = rightX;
        kdMargin = 0;
#endif
        int comboW = std::max(40, directX - kdMargin - comboX);
        int comboY = rowTop1 + (row1 - comboH) / 2;
        // While a built-in synth is the selected output, a "Synth..." button sits right of the output list.
        comboW = std::max(40, comboW - win32::SynthUi::get().button_width());
        place(output_, comboX, comboY, comboW, comboH, true, dropH);
        {
            const win32::SynthUi::ButtonPlace synthButton = win32::SynthUi::get().button_place(comboX + comboW, comboY, comboH);
            place(synthButton.hwnd, synthButton.x, synthButton.y, synthButton.w, synthButton.h, synthButton.visible);
        }
#ifdef MIDIBN_WIN98_BUILD
        place(direct_, directX, rowTop1 + (row1 - checkH) / 2, 1, checkH, false);
        place(kdmapi_, kdX, rowTop1 + (row1 - checkH) / 2, 1, checkH, false);
        place(kdmapi_provider_, kdX, comboY, 1, comboH, false);
#else
        if (pixelFont) {   // label, a usable output list, the Synth... button, both ticks and the loading bars
            const int loadingW = px(compact ? 118 : 180) + px(compact ? 3 : 7);
            pixelInnerNeed = std::max(pixelInnerNeed, col0W + px(120) + win32::SynthUi::get().button_width() + kdMargin + directW +
                px(compact ? 6 : 10) + kdW + px(2) + providerW + loadingW);
        }
        place(direct_, directX, rowTop1 + (row1 - checkH) / 2, directW, checkH, true);
        place(kdmapi_, kdX, rowTop1 + (row1 - checkH) / 2, kdW, checkH, true);
        place(kdmapi_provider_, kdX + kdW + px(2), comboY, std::max(1, providerW - px(2)), comboH, providerW > 0);
#endif
        if (v.loading) {
            int pw = px(compact ? 118 : 180);
            int px0 = ix1 - pw - px(compact ? 1 : 3);
            int top = rowTop1 + (row1 - px(23)) / 2;
            place(progress_overall_, px0, top + px(1), pw, px(14), true);
            place(progress_stage_, px0, top + px(16), pw, px(6), true);
        }
        else {
            place(progress_overall_, rightX, rowTop1, 1, 1, false);
            place(progress_stage_, rightX, rowTop1, 1, 1, false);
        }
    }
    place(group_[0], gx, integrated ? g1top - fh / 2 : g1top, gw, g1h + (integrated ? fh / 2 : 0), true);
    y = g1top + g1h + gmBottom;

    // ---- Processing model
    HWND processing[] = { queue_check_, queue_value_, events_label_, overflow_label_, overflow_, rate_label_, rate_, service_label_,
        processing_value_, unit_label_, din_, slider_ };
    if (show_processing_) {
        y += gmTop;
        const int g2top = y;
        const int tp2 = compact ? 0 : tp;
        const int innerTop2 = g2top + fh + padT + tp2;
        const int rowA = comboH + px(6), rowB = comboH + px(6);
        const int sliderH = px(compact ? 32 : 36);
        const int rowC = sliderH + px(compact ? 2 : 6);
        const int g2h = (innerTop2 - g2top) + rowA + rowB + rowC + tp2 + padB;
        const int colSplit = ix0 + iw * (compact ? 51 : 48) / 100;
        const int rightStart = colSplit + px(compact ? 0 : 4);
        const int leftW = colSplit - ix0;
        const int rightW = ix1 - rightStart;
        int rowAy = innerTop2, rowBy = rowAy + rowA, rowCy = rowBy + rowB;

        // queue cluster
        int checkW = ctx_.text_width(W(v.queue_check_text)) + ctx_.check_box_space();   // DD-099
        int valueW = scrub_field_preferred_width(queue_value_);
        std::wstring eventsText = W(v.events_label);
        int eventsW = ctx_.text_width(eventsText) + px(4);
        int x = ix0;
        place(queue_check_, x, rowAy + (rowA - checkH) / 2, checkW, checkH, true);
        x += checkW + px(1);
        place(queue_value_, x, rowAy + (rowA - editH) / 2 - scrub_field_lift(queue_value_, editH), valueW, editH, true);
        x += valueW + px(compact ? 3 : 4);
        bool eventsVisible = !compact || (x + eventsW <= ix0 + leftW);
        place(events_label_, x, rowAy, std::max(1, eventsW), rowA, eventsVisible);
        // overflow cluster
        int ovLabelW = ctx_.text_width(win32::synth_word(app::UiWord::Overflow, L":").c_str()) + px(4);
        int ovX = rightStart + px(8);
        place(overflow_label_, ovX, rowAy, ovLabelW, rowA, true);
        int ovComboX = ovX + ovLabelW + px(3);
        // follow-up: at 351 px compact, 50 %, the closed box showed "Drop newest ever"): the
        // closed box fits its chosen line (without " (default)"), and with the pixel font the window's measured need
        // includes it (the longest choice, "Clear buffer and jump to realtime", would make compact wider than standard)
        int ovTextNeed = 0;
        {
            const LRESULT sel = SendMessageW(overflow_, CB_GETCURSEL, 0, 0);
            if (sel >= 0) {
                const LRESULT len = SendMessageW(overflow_, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
                if (len > 0 && len < 256) {
                    std::wstring s(static_cast<size_t>(len) + 1, L'\0');
                    SendMessageW(overflow_, CB_GETLBTEXT, static_cast<WPARAM>(sel), reinterpret_cast<LPARAM>(&s[0]));
                    s.resize(static_cast<size_t>(len));
                    const std::wstring mark = L" (default)";
                    if (s.size() > mark.size() && s.compare(s.size() - mark.size(), mark.size(), mark) == 0) s.resize(s.size() - mark.size());
                    ovTextNeed = ctx_.text_width(s) + GetSystemMetrics(SM_CXVSCROLL) + px(10);
                }
            }
        }
        const int ovAvail = std::max(40, ix1 - ovComboX - px(3));
        int ovComboW = compact ? ovAvail : std::min(std::max(px(235), ovTextNeed), ovAvail);
        if (pixelFont && ovTextNeed > 0) {   // the inner width at which the right column holds label + box
            const int R = px(8) + ovLabelW + px(3) + ovTextNeed + px(3) + (compact ? 0 : px(4));
            pixelInnerNeed = std::max(pixelInnerNeed, R * 100 / (compact ? 49 : 52) + 1);
        }
        place(overflow_, ovComboX, rowAy + (rowA - comboH) / 2, ovComboW, comboH, true, dropH);
        // rate cluster
        int rateLabelW = ctx_.text_width(W(v.rate_label)) + px(5);
        place(rate_label_, ix0, rowBy, rateLabelW, rowB, true);
        int rateComboX = ix0 + rateLabelW + px(2);
        int rateComboW = compact ? std::max(40, ix0 + leftW - rateComboX - px(3)) : px(210);
        place(rate_, rateComboX, rowBy + (rowB - comboH) / 2, rateComboW, comboH, true, dropH);
        last_rate_width_ = rateComboW;
        // service cluster
        bool serviceVisible = v.processing_value.visible;
        int svcLabelW = ctx_.text_width(W(v.service_value_label)) + px(5);
        int sx = rightStart + px(compact ? 0 : 12);
        place(service_label_, sx, rowBy, svcLabelW, rowB, serviceVisible);
        sx += svcLabelW + px(2);
        int pvW = scrub_field_preferred_width(processing_value_);
        place(processing_value_, sx, rowBy + (rowB - editH) / 2 - scrub_field_lift(processing_value_, editH), pvW, editH, serviceVisible);
        sx += pvW + px(3);
        int unitW = ctx_.text_width(W(v.service_unit)) + px(4);
        place(unit_label_, sx, rowBy, std::max(1, unitW), rowB, serviceVisible && v.service_unit_visible);
        sx += unitW + px(3);
        int dinW = ctx_.text_width(L"5-pin DIN") + ctx_.check_box_space();   // DD-099
        place(din_, sx, rowBy + (rowB - btnH) / 2, dinW, btnH, v.din_visible);
        place(slider_, ix0 + px(3), rowCy + px(compact ? 2 : 5), iw - px(6), sliderH, true);
        place(group_[1], gx, g2top, gw, g2h, true);
        (void)rightW;
        y = g2top + g2h + gmBottom;
    }
    else {
        for (size_t i = 0; i < sizeof(processing) / sizeof(processing[0]); ++i) place(processing[i], 0, 0, 1, 1, false);
        place(group_[1], 0, 0, 1, 1, false);
    }

    // ---- Playback
    {
        y += gmTop;
        const int g3top = y;
        const int top3 = compact ? 0 : padT;
        const int innerTop3 = g3top + fh + top3 + tp;
        const int tlMargin = px(compact ? 1 : 3);
        const int tlH = px(compact ? 20 : 38);
        const int tempoRowH = editH + px(compact ? 2 : 4);   // tempo scale line (layout A), first line inside the Playback frame
        const int g3h = (innerTop3 - g3top) + tempoRowH + (tlH + 2 * tlMargin) + (btnH + 2 * tlMargin) + tp + padB;
        {
            int tx = ix0 + tlMargin;
            int labelW = ctx_.text_width(W(v.tempo_label)) + px(5);
            place(tempo_label_, tx, innerTop3, labelW, tempoRowH, true);
            tx += labelW + px(2);
            int tvW = scrub_field_preferred_width(tempo_value_);
            place(tempo_value_, tx, innerTop3 + (tempoRowH - editH) / 2 - scrub_field_lift(tempo_value_, editH), tvW, editH, true);
            tx += tvW + px(6);
            place(tempo_readout_, tx, innerTop3, std::max(1, ix1 - tlMargin - tx), tempoRowH, true);
        }
        place(timeline_, ix0 + tlMargin, innerTop3 + tempoRowH + tlMargin, iw - 2 * tlMargin, tlH, true);
        int by = innerTop3 + tempoRowH + tlH + 2 * tlMargin + tlMargin;
        int bx = ix0 + tlMargin;
        const int gap = tlMargin;
        auto buttonWidth = [&](const wchar_t* text, int minimum) { return std::max(px(minimum), ctx_.text_width(text) + px(compact ? 14 : 24)); };
        int playW = std::max(buttonWidth(L"Resume", 54), buttonWidth(L"Pause", 54));
        int stopW = buttonWidth(L"Stop", 54);
        int backW = buttonWidth((std::wstring(ui::label_minus(ctx_.scale_percent())) + L"5 sec").c_str(), 59), fwdW = buttonWidth(L"+5 sec", 59);
        int anW = buttonWidth(L"Analysis...", 76), rsW = buttonWidth(win32::synth_word(app::UiWord::ResetStatistics).c_str(), 76);
        place(play_, bx, by, playW, btnH, true); bx += playW + 2 * gap;
        place(stop_, bx, by, stopW, btnH, true); bx += stopW + 2 * gap;
        place(back5_, bx, by, backW, btnH, true); bx += backW + 2 * gap;
        place(forward5_, bx, by, fwdW, btnH, true); bx += fwdW + 2 * gap;
        // "Reset statistics" is wider than the old "Reset stats": in a narrow window it gives up its extra room so the two buttons never touch.
        rsW = std::max(ctx_.text_width(win32::synth_word(app::UiWord::ResetStatistics).c_str()) + px(2), std::min(rsW, (ix1 - tlMargin) - (bx + anW + 2 * gap)));
        {   // Still too wide (a font wider than the one the minimum width was made for: found on Windows 95, scale 50 / 75, which the self-test's
            // "controls do not overlap" caught since Trial 12): the two buttons share what is left and never touch, each keeping at least its text.
            const int room = (ix1 - tlMargin) - (bx + 2 * gap);
            if (anW + rsW > room && room > 2) {
                const int anMin = std::min(anW, ctx_.text_width(L"Analysis...") + px(2));
                const int over = anW + rsW - room;
                const int fromAn = std::min(over, anW - anMin);
                anW -= fromAn;
                if (over > fromAn) rsW = std::max(1, rsW - (over - fromAn));
            }
        }
        place(analysis_, bx, by, anW, btnH, true);
        if (pixelFont) pixelInnerNeed = std::max(pixelInnerNeed, (bx - ix0) + anW + 2 * gap +
            ctx_.text_width(win32::synth_word(app::UiWord::ResetStatistics).c_str()) + px(compact ? 14 : 24) + tlMargin);
        last_pixel_need_ = pixelFont ? pixelInnerNeed + ix0 + (W_ - ix1) : 0;   // also when only measuring
        if (apply) min_client_width_ = last_pixel_need_;
        place(reset_, ix1 - tlMargin - rsW, by, rsW, btnH, true);
        place(group_[2], gx, g3top, gw, g3h, true);
        {
            // (prompt 012): the playback state (Stopped / Paused / Playing / Completed) sits at the right end of the
            // Playback frame's heading line in every view (it used to sit at the right of the output row, which the loading
            // panel replaced while a file loaded). As wide as the longest state word, so the box never changes size;
            // it never touches the "Playback" heading. It shows while loading too.
            int headingEnd = gx + px(10) + ctx_.text_width(L"Playback") + px(10);
            int stateRight = gx + gw - px(8);
            int widest = 0;
            for (const wchar_t* word : { L"Stopped", L"Playing", L"Paused", L"Completed" }) widest = std::max(widest, ctx_.text_width(word));
            int stateW = std::min(widest + px(8), std::max(1, stateRight - headingEnd));
            place(state_, stateRight - stateW, g3top, std::max(1, stateW), fh, true);
            // MIDI In figures: between the heading and the state word, right aligned, with the room that is left.
            place(live_state_, headingEnd, g3top, std::max(1, stateRight - stateW - px(8) - headingEnd), fh, GetWindowTextLengthW(live_state_) > 0);
        }
        y = g3top + g3h + gmBottom;
    }

    // ---- Statistics
    if (show_statistics_) {
        y += gmTop;
        const int g4top = y;
        const int top4 = compact ? 0 : padT;
        const int innerTop4 = g4top + fh + top4;
        const int statsH = StatisticsApi::preferred_height(stats_);
        const int g4h = (innerTop4 - g4top) + statsH + padB;
        place(stats_, ix0, innerTop4, iw, statsH, true);
        place(group_[3], gx, g4top, gw, g4h, true);
        y = g4top + g4h + gmBottom;
    }
    else {
        place(stats_, 0, 0, 1, 1, false);
        place(group_[3], 0, 0, 1, 1, false);
    }

    // ---- strip and overlay buttons
    if (strip && (style_ == BorderlessStyle::ClassicStrip || style_ == BorderlessStyle::SystemSizeStrip)) {
        // flat buttons the strip's full height: 46 x 30 with a visual style (as Windows 10/11), the system cell width x the title bar
        // height on a classic system
        const int bw = modernStrip ? capW : sysCap.button_w, bh = modernStrip ? capH : stripH;
        place(caption_[0][0], 0, 0, bw, bh, true);
        if (apply) sys_button_rect_[0] = { 0, 0, bw, bh };   // the window menu opens under this button
        place(caption_[0][3], W_ - bw, 0, bw, bh, true);
        place(caption_[0][2], W_ - 2 * bw, 0, bw, bh, true);
        place(caption_[0][1], W_ - 3 * bw, 0, bw, bh, true);
        strip_title_rect_ = { bw + px(6), 0, W_ - 3 * bw - px(4), stripH };
        for (int k = 0; k < 4; ++k) place_hidden_[0][k] = false;
    }
    else if (strip) {
        // The classic title bar's geometry (Windows 98-7 classic): buttons two pixels narrower and four lower than the
        // system cell, centred in the bar above its one-pixel bottom line, minimize and maximize side by side, a gap
        // before close and after it.
        const int line = std::max(1, (ctx_.scale_percent() + 50) / 100);
        const int barH = std::max(1, stripH - line);
        const int btnW = std::max(4, sysCap.button_w - sysCap.gap), btnH = std::max(4, std::min(barH, sysCap.button_h - 2 * sysCap.gap));
        const int top = std::max(0, (barH - btnH) / 2);
        const int closeX = W_ - sysCap.gap - btnW;
        const int maxX = closeX - sysCap.gap - btnW;
        const int minX = maxX - btnW;
        place(caption_[0][3], closeX, top, btnW, btnH, true);
        place(caption_[0][2], maxX, top, btnW, btnH, true);
        place(caption_[0][1], minX, top, btnW, btnH, true);
        int menuX = sysCap.gap, menuW = btnW, menuY = top, menuH = btnH;
        if (style_ == BorderlessStyle::RetroTitleBar) { menuY = 0; menuH = barH; menuW = std::max(barH, px(16) + 2 * sysCap.gap); menuX = 0; }
        place(caption_[0][0], menuX, menuY, menuW, menuH, true);
        if (apply) sys_button_rect_[0] = { menuX, menuY, menuX + menuW, menuY + menuH };
        strip_title_rect_ = { menuX + menuW + (style_ == BorderlessStyle::RetroTitleBar ? sysCap.gap : px(6)), 0, minX - px(4), barH };
        for (int k = 0; k < 4; ++k) place_hidden_[0][k] = false;
    }
    if (overlay) {
        int inset = px(4);
        int ox = std::max(0, W_ - 4 * capW - inset);
        for (int k = 0; k < 4; ++k) {
            place(caption_[2][k], ox + k * capW, inset, capW, capH, overlay_visible_);
            if (apply && k == 0) sys_button_rect_[2] = { ox, inset, ox + capW, inset + capH };   // (also while hidden: Alt+Space)
            place_hidden_[2][k] = !overlay_visible_;
        }
    }
    for (int s = 0; s < 3; ++s)
        for (int k = 0; k < 4; ++k)
            if (place_hidden_[s][k]) place(caption_[s][k], 0, 0, 1, 1, false);

    if (apply && defer) EndDeferWindowPos(defer);
    if (apply && strip_rect_.bottom > 0) InvalidateRect(window_, nullptr, FALSE);
    if (apply) {
        // Overlay and strip buttons must be above everything else.
        if (overlay && overlay_visible_)
            for (int k = 0; k < 4; ++k) SetWindowPos(caption_[2][k], HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    return y + pad;
}

// ------------------------------------------------------------------ presentation

void MainWindow::update_rate_combo_labels()
{
    // an open list is not touched (its highlight is the line under the pointer); the labels are fitted when it closes
    if (SendMessageW(rate_, CB_GETDROPPEDSTATE, 0, 0)) { combo_apply_deferred_ = true; return; }
    // v1 RateModelComboBox.UpdateCollapsedLabels: show the long name when it fits the collapsed field.
    RECT r;
    GetClientRect(rate_, &r);
    int usable = std::max<int>(0, r.right - GetSystemMetrics(SM_CXVSCROLL) - px_(4));
    int selected = static_cast<int>(SendMessageW(rate_, CB_GETCURSEL, 0, 0));
    for (int i = 0; i < app::kRateModelChoiceCount; ++i) {
        app::RateModelChoice choice = rate_index_to_choice(i);
        std::wstring full = W(app::rate_choice_full_label(choice));
        std::wstring display = ctx_.text_width(full) <= usable ? full : W(app::rate_choice_fallback_label(choice));
        if (last_rate_labels_[i] == display) continue;
        last_rate_labels_[i] = display;
        SendMessageW(rate_, CB_DELETESTRING, static_cast<WPARAM>(i), 0);
        SendMessageW(rate_, CB_INSERTSTRING, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(display.c_str()));
    }
    SendMessageW(rate_, CB_SETCURSEL, static_cast<WPARAM>(std::max(0, selected)), 0);
}

int MainWindow::px_(int canonical) const { return ctx_.px(canonical); }

void MainWindow::apply_view(bool force)
{
    applying_view_ = true;
    const app::PlayerView& v = controller_->view();
    minimised_speed_.song_plays(controller_->engine().state() == engine::PlaybackState::Playing);   //
    const bool first = !view_valid_ || force;
    const app::PlayerView& o = last_view_;

    // Fast path (every display-refresh tick while playing): only the readouts changed.
    LARGE_INTEGER before = {}, after = {};   // read only for the test report
    if (options_.record_refresh) QueryPerformanceCounter(&before);
    if (!first && v.same_controls(o)) {
        if (options_.record_refresh) { QueryPerformanceCounter(&after); meter_total_.view_compare += after.QuadPart - before.QuadPart; }
        LARGE_INTEGER ta, tb;   // P21-386DRAW: the timeline's part of the update (DisplayMeter::timeline_set)
        QueryPerformanceCounter(&ta);
        TimelineApi::set_timeline(timeline_, v.position_us, v.duration_us);
        QueryPerformanceCounter(&tb);
        meter_total_.timeline_set += tb.QuadPart - ta.QuadPart;
        set_statistics_metered(v.statistics);
        if (options_.record_refresh) QueryPerformanceCounter(&before);
        if (v.state_text != o.state_text) set_text_cached(state_, v.state_text);
        if (v.live_input_text != o.live_input_text || sound_lost_shown_ != midibn::synths::SinkReopener::any_lost()) show_live_input_text(v.live_input_text);   // MIDI In figures (own label); the lost sound output
        last_view_.live_input_text = v.live_input_text;
        last_view_.live_input_tooltip = v.live_input_tooltip;   // the tooltip shows the current figures
        if (v.tempo_readout != o.tempo_readout) set_text_cached(tempo_readout_, v.tempo_readout);
        last_view_.tempo_readout = v.tempo_readout;   // a song's return to an earlier tempo was taken as no change, and the other tempo stayed
        last_view_.statistics = v.statistics;
        last_view_.position_us = v.position_us;
        last_view_.state_text = v.state_text;
        if (options_.record_refresh) { QueryPerformanceCounter(&after); meter_total_.view_texts += after.QuadPart - before.QuadPart; }
        applying_view_ = false;
        if (play_waits_open_ && !controller_->output_opening()) {   //
            play_waits_open_ = false;
            play_open_ms_ = GetTickCount() - play_started_tick_;
            play_started_tick_ += play_open_ms_;
        }
        if (play_started_tick_ != 0 && play_completed_tick_ == 0 && v.state_text == "Completed") {
            play_completed_tick_ = GetTickCount();
            completed_events_ = controller_->engine().snapshot().processed_events;
            lag_trace_stop();   // (test switch only; nothing when it is off)
            if (options_.record_refresh) synth_report_done_ = synth_report();
            if (options_.close_when_done_ms > 0) SetTimer(window_, kTimerDoneClose, static_cast<UINT>(options_.close_when_done_ms), nullptr);   //
        }
        return;
    }

    // layout-affecting signature
    std::wstring signature = std::to_wstring(v.loading) + L"|" + W(v.service_value_label) + L"|" + W(v.service_unit) + L"|" +
        std::to_wstring(v.service_unit_visible) + std::to_wstring(v.processing_value.visible) + std::to_wstring(v.din_visible) + L"|" +
        W(v.queue_check_text) + L"|" + W(v.events_label) + L"|" + W(v.rate_label) + L"|" + W(v.open_button_text) + L"|" +
        std::to_wstring(scrub_field_preferred_width(queue_value_)) + L"|" + std::to_wstring(scrub_field_preferred_width(processing_value_)) + L"|" + std::to_wstring(scrub_field_preferred_width(tempo_value_)) + L"|" + W(v.tempo_label);
    size_t cut = v.load_status.find_first_of("\r\n");
    if (v.loading) signature += L"|" + W(v.load_status.substr(0, cut));
    // the status line is sized to its short text; in the integrated header it shares a row with the output list (DD-088)
    signature += L"|p|" + std::to_wstring(v.output_items.size());
    signature += L"|n|" + W(v.notice);
    signature += L"|i|" + W(v.file_info);   // this line has no place while it is empty: a note that settings could not be saved stayed hidden

    set_text_cached(open_, v.open_button_text);
    set_text_cached(file_label_, v.notice.empty() ? v.file_text : v.notice);
    set_text_cached(info_label_, fit_file_info(v.file_info, client_width(info_label_), ctx_));   // DD-099
    set_text_cached(load_status_, v.load_status);
    set_text_cached(state_, v.state_text);
    show_live_input_text(v.live_input_text);
    last_view_.live_input_text = v.live_input_text;
    set_check(direct_, v.direct_checked);
    enable(direct_, v.direct_enabled);
    set_text_cached(queue_check_, v.queue_check_text);
    set_text_cached(events_label_, v.events_label);
    set_text_cached(rate_label_, v.rate_label);
    set_text_cached(service_label_, v.service_value_label);
    set_text_cached(unit_label_, v.service_unit);
    set_text_cached(play_, v.play_text);

    // a list that changes by itself (a device was plugged or unplugged) waits while the list is dropped down
    const bool listChanged = first || v.output_items != o.output_items || output_list_deferred_;
    if (listChanged && !first && SendMessageW(output_, CB_GETDROPPEDSTATE, 0, 0)) output_list_deferred_ = true;
    else {
        if (listChanged) {
            fill_combo(output_, v.output_items, o.output_items, true);
            output_rows_ = v.output_items;
            // a thin line where the MIDI output devices meet the built-in synths ("None", item 0, is neither)
            std::vector<int> above;
            for (size_t i = 2; i < v.output_items.size(); ++i)
                if (win32::SynthUi::is_builtin_output(v.output_items[i]) != win32::SynthUi::is_builtin_output(v.output_items[i - 1]))
                    above.push_back(static_cast<int>(i));
            ui::set_list_dividers(output_, above);
            win32::SynthUi::get().output_list_changed();   // row 3: the Synth page timer's remembered choice is dropped
        }
        output_list_deferred_ = false;
        if (!ui::combo_show_selection(output_, v.output_selected)) combo_apply_deferred_ = true;
    }
    enable(output_, v.output_enabled);
    set_check(kdmapi_, v.kdmapi_checked);
    update_kdmapi_enabled();   // greyed (tick kept) while no KDMAPI provider file is found
    set_check(queue_check_, v.queue_check_checked);
    enable(queue_check_, v.queue_check_enabled);
    scrub_field_apply(queue_value_, v.queue_value);
    if (SendMessageW(overflow_, CB_GETDROPPEDSTATE, 0, 0)) combo_apply_deferred_ = true;   // open: filled and shown when it closes
    else {
        if (first || v.overflow_items != o.overflow_items) fill_combo(overflow_, v.overflow_items, o.overflow_items, true);
        ui::combo_show_selection(overflow_, v.overflow_selected);
    }
    enable(overflow_, v.overflow_enabled);
    rate_popup_set_forward_only(rate_, v.rate_forward_heading);
    if (!ui::combo_show_selection(rate_, rate_choice_to_index(v.rate_choice))) combo_apply_deferred_ = true;
    scrub_field_apply(processing_value_, v.processing_value);
    scrub_field_apply(tempo_value_, v.tempo_value);
    set_text_cached(tempo_label_, v.tempo_label);
    set_text_cached(tempo_readout_, v.tempo_readout);
    if (static_cast<int>(SendMessageW(slider_, TBM_GETPOS, 0, 0)) != v.slider_value) SendMessageW(slider_, TBM_SETPOS, TRUE, v.slider_value);
    enable(slider_, v.slider_enabled);
    enable(din_, v.din_enabled);
    enable(play_, v.play_enabled);
    enable(stop_, v.stop_enabled);
    enable(back5_, v.seek_enabled);
    enable(forward5_, v.seek_enabled);
    enable(analysis_, v.seek_enabled);
    enable(timeline_, v.seek_enabled);
    TimelineApi::set_timeline(timeline_, v.position_us, v.duration_us);
    set_statistics_metered(v.statistics);
    if (first || v.load_overall_permille != o.load_overall_permille)
        SendMessageW(progress_overall_, PBM_SETPOS, static_cast<WPARAM>(v.load_overall_permille), 0);
    if (first || v.load_stage_permille != o.load_stage_permille)
        SendMessageW(progress_stage_, PBM_SETPOS, static_cast<WPARAM>(v.load_stage_permille), 0);

    bool relayoutNeeded = first || signature != layout_signature_;
    layout_signature_ = signature;
    last_view_ = v;
    view_valid_ = true;
    applying_view_ = false;
    if (play_waits_open_ && !controller_->output_opening()) {   //
            play_waits_open_ = false;
            play_open_ms_ = GetTickCount() - play_started_tick_;
            play_started_tick_ += play_open_ms_;
        }
        if (play_started_tick_ != 0 && play_completed_tick_ == 0 && v.state_text == "Completed") {
        play_completed_tick_ = GetTickCount();
        completed_events_ = controller_->engine().snapshot().processed_events;
        lag_trace_stop();   // (test switch only; nothing when it is off)
        if (options_.record_refresh) synth_report_done_ = synth_report();
        if (options_.close_when_done_ms > 0) SetTimer(window_, kTimerDoneClose, static_cast<UINT>(options_.close_when_done_ms), nullptr);   //
    }
    if (relayoutNeeded) {
        update_rate_combo_labels();
        relayout();
        update_rate_combo_labels();
    }
}

// names what ended the run: in the report, and (Windows 98 build) as the timing log's END line.
#ifdef MIDIBN_WIN98_BUILD
// (w98timing::set_end_reason is declared at the top of this file)
#endif
// P21-9XLOOK: "Completed" means the last message was handed to the synth. On a slow PC the built-in synth can still be many seconds
// behind then (386, Sonivox: up to 17 s), and closing cut off the rest of the song, so a timing log ended about 30 s after Play.
// True while the synth has messages waiting; false when it has none, or when their number has not fallen for 10 s (sound lost).
bool MainWindow::synth_still_playing()
{
    const synths::SonivoxWinOutput::Live l = win32::player_sonivox_output().live();
    const uint64_t waiting = l.open ? l.s.queue_pending : win32::SynthUi::get().fm_messages_waiting();
    if (waiting == 0) return false;
    const DWORD now = GetTickCount();
    if (waiting < done_close_least_) { done_close_least_ = waiting; done_close_moved_tick_ = now; }
    return now - done_close_moved_tick_ < 10000;
}

void MainWindow::set_close_reason(const char* reason)
{
    close_reason_ = reason;
#ifdef MIDIBN_WIN98_BUILD
    ::w98timing::set_end_reason(reason);
#endif
}

std::string MainWindow::compute_report()
{
    std::string result;
    if (play_started_tick_ != 0) {
        DWORD end = play_completed_tick_ != 0 ? play_completed_tick_ : GetTickCount();
        int64_t events = play_completed_tick_ != 0 ? completed_events_ : controller_->engine().snapshot().processed_events;
        char text[256];
        std::snprintf(text, sizeof(text), "play_completed=%d\nplay_open_ms=%lu\nplay_ms=%lu\nevents_processed=%lld\n", play_completed_tick_ != 0 ? 1 : 0, static_cast<unsigned long>(play_open_ms_),
            static_cast<unsigned long>(end - play_started_tick_), static_cast<long long>(events));
        result = text;
        // the engine's lateness when the report is written (behind = song time due minus song time sent) and whether
        // the behind back-off test switch was on.
        const auto s = controller_->engine().snapshot();
        std::snprintf(text, sizeof(text), "engine_lag_ms current=%.1f max=%.1f behind=%.1f\nbehind_backoff=%d\n",
            s.current_lag_microseconds / 1000.0, s.maximum_lag_microseconds / 1000.0,
            (s.intended_timeline_microseconds - s.last_dispatched_timeline_microseconds) / 1000.0, display_adapter_.params().behind_backoff ? 1 : 0);
        result += text;
    }
    if (!open_failure_.empty()) result += "FAIL open_file: " + open_failure_ + "\n";
    if (close_reason_) { result += "close_reason="; result += close_reason_; result += "\n"; }   //
    if (controller_ && controller_->device_listing_count() > 0) {
        char text[160];
        std::snprintf(text, sizeof(text), "device_listings=%d device_listing_ms last=%.3f max=%.3f\n", controller_->device_listing_count(),
            controller_->device_listing_last_ms(), controller_->device_listing_max_ms());
        result += text;
    }
    result += synth_report_done_.empty() ? synth_report() : synth_report_done_;
    lag_trace_stop();   // (test switch only): a run that never completed ends its trace here
    result += lag_trace_text_;
    if (options_.record_refresh) {
        // Evenness of the live updates (time between two consecutive updates) and what each update costs the UI thread.
        std::vector<int32_t> sorted = refresh_intervals_us_;
        std::sort(sorted.begin(), sorted.end());
        double sum = 0;
        for (size_t i = 0; i < sorted.size(); ++i) sum += sorted[i];
        size_t n = sorted.size();
        double mean = n ? sum / static_cast<double>(n) : 0;
        double variance = 0;
        for (size_t i = 0; i < n; ++i) variance += (sorted[i] - mean) * (sorted[i] - mean);
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        int64_t posted = 0, coalesced = 0;
        DisplayPacer::instance().counters(posted, coalesced);
        char text[768];
        std::snprintf(text, sizeof(text),
            "refresh_pacing=%s\nrefresh_updates=%lld\nrefresh_interval_ms mean=%.3f sd=%.3f p50=%.3f p99=%.3f max=%.3f\n"
            "refresh_ui_ms_total=%.1f per_update=%.3f\npacer_posted=%lld pacer_coalesced=%lld\n",
            options_.refresh_ms > 0 ? "old Windows timer (test switch)" : DisplayPacer::instance().description().c_str(),
            static_cast<long long>(refresh_count_), mean / 1000.0, n ? std::sqrt(variance / static_cast<double>(n)) / 1000.0 : 0.0,
            n ? sorted[n / 2] / 1000.0 : 0.0, n ? sorted[std::min(n - 1, static_cast<size_t>(static_cast<double>(n) * 0.99))] / 1000.0 : 0.0,
            n ? sorted[n - 1] / 1000.0 : 0.0, refresh_busy_qpc_ * 1000.0 / static_cast<double>(frequency.QuadPart),
            refresh_count_ ? refresh_busy_qpc_ * 1000.0 / static_cast<double>(frequency.QuadPart) / static_cast<double>(refresh_count_) : 0.0,
            static_cast<long long>(posted), static_cast<long long>(coalesced));
        result += text;
        result += std::string("paint_priority_low=") + (ui::paint_priority_low() ? "on" : "off") + " paint_cache=" + (ui::paint_cache() ? "on" : "off") + "\n";   // test switches
        // Adaptive display rate: what an update costs and where, per update, and the tiers the run went through.
        const double ticksToUs = 1000000.0 / static_cast<double>(frequency.QuadPart);
        const double perN = static_cast<double>(std::max<int64_t>(1, meter_total_.updates));
        LARGE_INTEGER nowCounter;
        QueryPerformanceCounter(&nowCounter);
        int64_t inTier[app::DisplayLadder::MaxTiers];
        for (int i = 0; i < app::DisplayLadder::MaxTiers; ++i) inTier[i] = display_adapter_.tier_ticks(i, nowCounter.QuadPart);
        char cost[900];
        int used = std::snprintf(cost, sizeof(cost),
            "display_adaptive=%s budget_pct=%.1f native_hz=%d final_tier=%d tier_changes=%d\n"
            "display_cost_us_per_update tick=%.1f (statistics_values=%.1f) paint_timeline=%.1f paint_statistics=%.1f paint_other=%.1f paint_companions=%.1f total=%.1f\n"
            "display_tier_ms",
            options_.display_fixed_tier >= 0 ? "fixed tier" : options_.adaptive_display ? "on" : "off", display_adapter_.params().budget * 100.0,
            display_adapter_.native_hz(), display_adapter_.tier(), display_adapter_.tier_changes(), meter_total_.tick * ticksToUs / perN, meter_total_.stats_set * ticksToUs / perN,
            meter_total_.paint_timeline * ticksToUs / perN, meter_total_.paint_stats * ticksToUs / perN, meter_total_.paint_other * ticksToUs / perN,
            meter_total_.paint_companions * ticksToUs / perN,
            (meter_total_.tick + meter_total_.paint_timeline + meter_total_.paint_stats + meter_total_.paint_other + meter_total_.paint_companions) * ticksToUs / perN);
        for (int i = 0; i < display_adapter_.ladder().count && used > 0 && used < static_cast<int>(sizeof(cost)) - 40; ++i)
            used += std::snprintf(cost + used, sizeof(cost) - static_cast<size_t>(used), " t%d=%.0f", i, inTier[i] * 1000.0 / static_cast<double>(frequency.QuadPart));
        if (used > 0 && used < static_cast<int>(sizeof(cost)) - 2) { cost[used++] = '\n'; cost[used] = 0; }
        result += cost;
        // P21-386DRAW: the update's parts and paint_other's split, per update (microseconds), and the synth windows' own refreshes
        std::snprintf(cost, sizeof(cost),
            "display_update_parts_us controller=%.1f apply_view=%.1f (timeline=%.1f statistics_values=%.1f) companions=%.1f rest=%.1f\n"
            "paint_other_parts_us main_window_itself=%.1f (%lld paints) other_controls=%.1f (%lld paints)\n",
            meter_total_.controller * ticksToUs / perN, meter_total_.view * ticksToUs / perN, meter_total_.timeline_set * ticksToUs / perN,
            meter_total_.stats_set * ticksToUs / perN, meter_total_.companions * ticksToUs / perN,
            (meter_total_.tick - meter_total_.controller - meter_total_.view - meter_total_.companions) * ticksToUs / perN,
            meter_total_.paint_main_self * ticksToUs / perN, static_cast<long long>(meter_total_.paints_main_self),
            meter_total_.paint_controls * ticksToUs / perN, static_cast<long long>(meter_total_.paints_controls));
        result += cost;
        std::snprintf(cost, sizeof(cost), "apply_view_parts_us compare_with_last=%.1f other_texts_and_copies=%.1f\n",
            meter_total_.view_compare * ticksToUs / perN, meter_total_.view_texts * ticksToUs / perN);   //
        result += cost;
        result += win32::synth_window_refresh_report();
        if (!tier_log_.empty()) result += tier_log_;
    }
    return result;
}

// --report: the built-in synth's own figures (only when a built-in Sonivox output is open) and the engine's behind figures.
std::string MainWindow::synth_report()
{
    std::string r;
    char t[400];
    const engine::PlaybackSnapshot s = controller_->engine().snapshot();
    std::snprintf(t, sizeof(t), "engine_behind_now_ms=%.3f engine_behind_max_ms=%.3f queue_age_max_ms=%.3f dropped_events=%lld\n",
        static_cast<double>(s.current_lag_microseconds) / 1000.0, static_cast<double>(s.maximum_lag_microseconds) / 1000.0,
        static_cast<double>(s.maximum_queue_age_microseconds) / 1000.0, static_cast<long long>(s.dropped_events));
    r += t;
    const synths::SonivoxWinOutput::Live l = win32::player_sonivox_output().live();
    if (l.open) {
        std::snprintf(t, sizeof(t), "synth=Sonivox sound_dropouts=%llu late_messages=%llu late_max_ms=%.3f slow_blocks=%llu\nsynth_render_load_pct=%.1f synth_render_worst_pct=%.1f synth_dropped=%llu\n",
            static_cast<unsigned long long>(l.underruns), static_cast<unsigned long long>(l.s.late_events), static_cast<double>(l.s.late_max_us) / 1000.0,
            static_cast<unsigned long long>(l.s.slow_buffers), l.load_percent, l.render_worst_percent, static_cast<unsigned long long>(l.dropped));
        r += t;
        std::snprintf(t, sizeof(t), "synth_stat: Automatic voice limit: %s    Voice limit in force: %u of the user's %u    Voices shed early: %llu\n",   // test output, shows the setting the run had
            l.s.auto_voices_on ? "on" : "off", static_cast<unsigned>(l.s.voice_limit), static_cast<unsigned>(l.s.user_voice_limit), static_cast<unsigned long long>(l.s.voices_shed));
        r += t;
    }
    else r += "synth=none (no built-in Sonivox output open)\n";
    r += win32::SynthUi::get().other_synths_report();   // FM / BASSMIDI figures when one of them is open
    return r;
}

std::wstring MainWindow::tooltip_for(HWND control)
{
    const app::PlayerView& v = last_view_;
    if (control == open_) return L"";
    if (control == file_label_ && !v.notice.empty()) return W(v.notice_tooltip);
    if (control == file_label_) return info_in_file_tooltip_ ? W(v.file_tooltip + "\r\n\r\n" + v.file_info_tooltip) : W(v.file_tooltip);
    if (control == info_label_) return W(v.file_info_tooltip);
    if (control == direct_) return W(v.direct_tooltip);   // whether Direct mode is in use, or why not
    // v1 shows the loading stage and how to read the two bars on the loading panel and its status text (DD-089).
    if (control == load_status_ || control == progress_overall_ || control == progress_stage_) return v.loading ? W(v.load_tooltip) : L"";
    if (control == output_)
        return L"Chooses where the music is played: a Windows MIDI device, a built-in synth"
#ifndef MIDIBN_PUBLIC_RELEASE
            L", Integrated BASSMIDI"
#endif
            L" or None.\r\nNone plays no sound, but the queue, the rate model and the statistics work as usual. A new choice while a song plays goes on from the same place; what was waiting is dropped and the statistics start again.";
    if (control == kdmapi_ && kdmapi_found_.empty() && !v.kdmapi_checked)
        return L"Plays through a KDMAPI provider (an outside MIDI synth that supports KDMAPI).\r\nNo provider was found on this PC, so this box cannot be used. Install one, then click this window again.";
    if (control == kdmapi_ && kdmapi_found_.empty())
        return L"Plays through a KDMAPI provider (an outside MIDI synth that supports KDMAPI).\r\nNo provider was found on this PC, so nothing can play while this is ticked. Untick it to use the output list.";
    if (control == kdmapi_)
        return L"Plays straight through the KDMAPI provider instead of the output list.\r\nA provider is an outside MIDI synth that supports KDMAPI, beside the player or installed on this PC. While this is ticked, the output list is not used. A change while a song plays goes on from the same place; what was waiting is dropped and the statistics start again.";
    if (control == kdmapi_provider_) return kdmapi_provider_tooltip();   //
    if (control == queue_check_) return W(v.queue_check_tooltip);
    if (control == queue_value_) return W(v.queue_value.tooltip);
    if (control == overflow_) return W(v.overflow_tooltip);
    if (control == rate_) return W(v.rate_tooltip);
    if (control == processing_value_) return W(v.processing_value.tooltip);
    if (control == tempo_value_) return W(v.tempo_value.tooltip);
    if (control == tempo_readout_) return W(v.tempo_value.tooltip);
    if (control == slider_) return W(v.slider_tooltip);
    if (control == live_state_) {   // MIDI In figures: waiting, lag, lost at the input, ignored clock messages
        if (sound_lost_shown_)   //
            return L"The synth's sound output stopped because the playback device was removed or changed, so nothing can be heard. It is opened "
                   L"again on the current playback device about once a second; the sound comes back by itself." +
                   (v.live_input_tooltip.empty() ? std::wstring() : L"\n\n" + W(v.live_input_tooltip));
        return W(v.live_input_tooltip);
    }
    if (control == din_) return L"Sets the rate to the speed of a 5-pin DIN MIDI cable (31,250 bits per second).";
    if (control == play_) return W(v.play_tooltip);
    if (control == reset_) return L"Starts the counts and highest values of the statistics again. The song plays on undisturbed.";   // (review F5): "Reset counters" is the synth pages' button
    return L"";
}

void MainWindow::update_refresh_timer()
{
    bool need = controller_->needs_periodic_refresh();
    if (need && !timer_running_) {
        if (options_.refresh_ms > 0) SetTimer(window_, kTimerRefresh, static_cast<UINT>(refresh_interval_ms_), nullptr);   // test: the old timer
        else refresh_token_ = DisplayPacer::instance().subscribe(window_);
        refresh_last_qpc_ = 0;
        timer_running_ = true;
        // A new run of live updates: the measuring window starts afresh. With 1 or 2 processors the tier is kept (a PC that needed
        // it before will need it again; it steps back up by itself). (018 design, item C): with 3 or more a new run
        // starts at the top rung (the shared feeder's begin_run, display_adapter.h).
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const int changesBefore = display_adapter_.tier_changes();
        display_adapter_.begin_run(now.QuadPart);
        note_tier_change(changesBefore);
    }
    else if (!need && timer_running_) {
        if (options_.refresh_ms > 0) KillTimer(window_, kTimerRefresh);
        else {
            DisplayPacer::instance().unsubscribe(refresh_token_);
            refresh_token_ = 0;
        }
        timer_running_ = false;
        controller_->refresh();   // final sample
        apply_view(false);
    }
}

// One live update of the main window and the companions (called once per display refresh while playing or loading).
void MainWindow::refresh_tick()
{
    ui::PaintPriorityScope lowered;   // (test switch --paint-priority-low): the whole refresh tick at Below Normal
    LARGE_INTEGER start = {}, end;
    QueryPerformanceCounter(&start);
    if (qpc_frequency_ <= 1) {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        qpc_frequency_ = frequency.QuadPart;
    }
    if (options_.record_refresh) {
        if (refresh_last_qpc_ != 0 && refresh_intervals_us_.size() < 4000000)
            refresh_intervals_us_.push_back(static_cast<int32_t>((start.QuadPart - refresh_last_qpc_) * 1000000 / qpc_frequency_));
        refresh_last_qpc_ = start.QuadPart;
    }
    // Adaptive display rate: in the half-statistics tier each update draws half of the statistics cells (cells 0-3 (the top two rows)
    // on one update, 4-7 (the bottom two rows) on the next); the moving parts (bar, time) are always drawn.
    stats_cells_drawn_ = display_adapter_.half_statistics() ? (stats_phase_ ? 0xF0u : 0x0Fu) : 0xFFu;
    const int synth_half = stats_cells_drawn_ == 0xFFu ? -1 : (stats_phase_ ? 1 : 0);   // the Sonivox page draws half its figures too
    stats_phase_ ^= 1u;
    LARGE_INTEGER mark[3];   // P21-386DRAW: the update's parts (DisplayMeter)
    controller_->refresh();
    QueryPerformanceCounter(&mark[0]);
    apply_view(false);
    QueryPerformanceCounter(&mark[1]);
    stats_cells_drawn_ = 0xFFu;
    if (options_.display_cost_us > 0 && pretend_cost_active()) busy_wait_us(options_.display_cost_us);   // test: pretend the update costs more
    update_refresh_timer();
    show_pending_messages();
    QueryPerformanceCounter(&mark[2]);
    refresh_companions(synth_half);
    QueryPerformanceCounter(&end);
    meter_total_.controller += mark[0].QuadPart - start.QuadPart;
    meter_total_.view += mark[1].QuadPart - mark[0].QuadPart;
    meter_total_.companions += end.QuadPart - mark[2].QuadPart;
    meter_total_.tick += end.QuadPart - start.QuadPart;
    display_adapter_.add_cost(app::DisplayCost::Update, end.QuadPart - start.QuadPart);
    ++meter_total_.updates;
    if (options_.record_refresh) {
        refresh_busy_qpc_ += end.QuadPart - start.QuadPart;
        ++refresh_count_;
    }
    adapt_display(end.QuadPart);
}

void MainWindow::set_statistics_metered(const app::StatisticsText& text)
{
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    StatisticsApi::set_values(stats_, text, stats_cells_drawn_);
    // the synth rows follow the same drawing (every update, the same adaptive display rate; only changed cells repaint); the group grows or shrinks when they appear or go
    if (StatisticsApi::set_synth(stats_, win32::SynthUi::get().brief())) relayout();
    if (options_.display_stats_cost_us > 0 && pretend_cost_active()) {   // test: pretend drawing the statistics costs more, in proportion to the cells drawn
        unsigned drawn = stats_cells_drawn_ & 0xFFu;
        int cells = 0;
        for (int i = 0; i < 8; ++i) cells += (drawn >> i) & 1u;
        if (qpc_frequency_ > 1) busy_wait_us(options_.display_stats_cost_us * cells / 8);
    }
    QueryPerformanceCounter(&b);
    meter_total_.stats_set += b.QuadPart - a.QuadPart;
    display_adapter_.add_cost(app::DisplayCost::StatisticsInUpdate, b.QuadPart - a.QuadPart);
}

bool MainWindow::pretend_cost_active() const
{
    return options_.display_cost_for_ms <= 0 || (play_started_tick_ != 0 && GetTickCount() - play_started_tick_ < static_cast<DWORD>(options_.display_cost_for_ms));
}

void MainWindow::busy_wait_us(int us)
{
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    const int64_t ticks = static_cast<int64_t>(us) * qpc_frequency_ / 1000000;
    do QueryPerformanceCounter(&b); while (b.QuadPart - a.QuadPart < ticks);
}

// The message loop reports every dispatched message; only painting is attributed (the updates time themselves).
void MainWindow::note_dispatch(const MSG& message, int64_t ticks)
{
    if (message.message != WM_PAINT) return;
    // (018 design, item D): only the windows the live update redraws are counted: the main window (the timeline, the
    // statistics, its other controls) and the companions it refreshes (Synth page, Channels, Analysis). Paints of any other window
    // (a dialog, the help, a menu) are not drawing the adaptive refresh could reduce. (Paints while a window is moved or a menu is open
    // are dispatched by Windows' own loop, never through here, so they are not counted either.)
    const HWND root = GetAncestor(message.hwnd, GA_ROOT);
    int64_t MainWindow::DisplayMeter::* bucket = nullptr;
    app::DisplayCost kind = app::DisplayCost::Moving;   // what follows the update rate: the timeline and the companions
    if (message.hwnd == timeline_) bucket = &DisplayMeter::paint_timeline;
    else if (message.hwnd == stats_) { bucket = &DisplayMeter::paint_stats; kind = app::DisplayCost::Statistics; }
    else if (root == window_) { bucket = &DisplayMeter::paint_other; kind = app::DisplayCost::Fixed; }   // repaints only when it changes
    else if (is_live_companion(root)) bucket = &DisplayMeter::paint_companions;
    else return;
    meter_total_.*bucket += ticks;
    if (bucket == &DisplayMeter::paint_other) {   // P21-386DRAW: the main window's own paint, or one of its other controls
        if (message.hwnd == window_) { meter_total_.paint_main_self += ticks; ++meter_total_.paints_main_self; }
        else { meter_total_.paint_controls += ticks; ++meter_total_.paints_controls; }
    }
    display_adapter_.add_cost(kind, ticks);
}

bool MainWindow::is_live_companion(HWND root) const
{
    if (!root) return false;
    if (root == win32::SynthUi::page_window()) return true;
    if (channels_window_ && channels_window_->hwnd() == root) return true;
    for (size_t i = 0; i < analysis_windows_.size(); ++i) if (analysis_windows_[i] && analysis_windows_[i]->hwnd() == root) return true;
    return false;
}

// A tier change made by the shared feeder (display_adapter.h): the test report's log line and the pacer's rate cap. Called only
// when the tier changed (not after a ladder rebuild that lowered the tier's number, as before).
void MainWindow::note_tier_change(int changesBefore)
{
    if (display_adapter_.tier_changes() == changesBefore) return;
    char line[160];
    app::format_display_tier_line(line, sizeof(line), display_adapter_.last_change());
    tier_log_ += line;
    DisplayPacer::instance().set_rate_limit(display_adapter_.rate_cap_hz());
}

// The end of one live update: the shared feeder (display_adapter.h) counts it and, once per half second of live updates, turns
// what the interface thread spent drawing into a tier (display_tier.h).
void MainWindow::adapt_display(int64_t nowQpc)
{
    if (display_adapter_.ladder().count == 0) {   // first update: the clock's unit, the PC's processors and the test switches
        app::DisplayAdapterOptions adapterOptions;
        adapterOptions.ticks_per_second = qpc_frequency_;
        DWORD_PTR processMask = 0, systemMask = 0;
        if (GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask))
            for (; processMask; processMask &= processMask - 1) ++adapterOptions.processors;
        adapterOptions.budget_permille = options_.display_budget_permille;
        adapterOptions.fixed_tier = options_.display_fixed_tier;
        adapterOptions.adaptive = options_.adaptive_display;
        adapterOptions.force_behind_backoff = GetEnvironmentVariableW(L"MIDIBN_TEST_BEHIND_BACKOFF", nullptr, 0) != 0;   // test switch
        display_adapter_.configure(adapterOptions);
    }
    // The screen's rate can only be read after a few frames: the feeder rebuilds the ladder when it differs by more than 15 %.
    display_adapter_.set_screen_rate(options_.refresh_ms > 0 ? 1000 / std::max(1, options_.refresh_ms) : DisplayPacer::instance().native_hz());
    // Playback behind: the engine's current lag (how late the last event went out). Read once per window.
    const int64_t lagUs = display_adapter_.lag_wanted(nowQpc) ? controller_->engine().snapshot().current_lag_microseconds : 0;
    const bool forceBehind = options_.display_behind_after_ms >= 0 && play_started_tick_ != 0 &&
        GetTickCount() - play_started_tick_ >= static_cast<DWORD>(options_.display_behind_after_ms) &&
        (options_.display_behind_until_ms < 0 || GetTickCount() - play_started_tick_ < static_cast<DWORD>(options_.display_behind_until_ms));
    const int changesBefore = display_adapter_.tier_changes();
    display_adapter_.end_update(nowQpc, lagUs, forceBehind);
    note_tier_change(changesBefore);
}

void MainWindow::show_pending_messages()
{
    std::vector<app::UiMessage> messages = controller_->take_messages();
    for (size_t i = 0; i < messages.size(); ++i) {
        show_message(window_, messages[i].title, messages[i].text,
            messages[i].kind == app::UiMessage::Error ? 2 : messages[i].kind == app::UiMessage::Warning ? 1 : 0);
        // an automated run (not the self-test, which checks for itself) whose --open file gave an error before any song
        // loaded fails: FAIL line on standard error and in the report, window closed, exit code 1.
        if (messages[i].kind == app::UiMessage::Error && controller_->last_load_failed() && !options_.selftest && !options_.open_file.empty() && open_failure_.empty() &&
            !controller_->has_song() && (options_.auto_close_ms > 0 || options_.close_when_done_ms > 0 || options_.record_refresh || !options_.thread_report_file.empty())) {
            open_failure_ = U(options_.open_file) + " did not open (" + messages_last_logged() + ")";
            std::fprintf(stderr, "FAIL open_file: %s\n", open_failure_.c_str());
            PostMessageW(window_, WM_CLOSE, 0, 0);
        }
    }
}

void MainWindow::after_action()
{
    // --thread-report: the delay timer also starts at the first Play of any kind (a click, the keyboard), not only with --play.
    if (!options_.thread_report_file.empty() && !thread_report_armed_ && controller_->engine().snapshot().state == engine::PlaybackState::Playing) {
        thread_report_armed_ = true;
        KillTimer(window_, kTimerThreadReport);   // the open-time timer (without --play) is replaced by one counted from Play
        SetTimer(window_, kTimerThreadReport, static_cast<UINT>(options_.thread_report_delay_ms), nullptr);
    }
    controller_->refresh();
    apply_view(false);
    update_refresh_timer();
    show_pending_messages();
    refresh_companions();
    save_settings_if_changed();
}

// when KDMAPI is ticked and more than one provider file is found (OmniMIDI installed on the PC, a copy beside the player,
// the MIDIBottleneck Synth bridge, ...), the user chooses one. The choice is remembered with the set of files found; the question comes
// back only when that set changes. With one provider (or none) nothing is asked and any earlier choice is forgotten.
bool MainWindow::confirm_kdmapi_provider()
{
    const std::vector<win32::KdmApiProvider> found = win32::kdmapi_found_providers();
    if (found.size() < 2) {
        kdmapi_choice_.clear();
        kdmapi_seen_.clear();
        win32::set_kdmapi_provider_choice(std::wstring());
        save_settings_if_changed();
        return true;
    }
    const std::string key = win32::kdmapi_provider_set_key(found);
    int current = -1;
    for (size_t i = 0; i < found.size(); ++i)
        if (_stricmp(found[i].path.c_str(), kdmapi_choice_.c_str()) == 0) current = static_cast<int>(i);
    if (current >= 0 && key == kdmapi_seen_) {
        win32::set_kdmapi_provider_choice(win32::utf8_to_wide(kdmapi_choice_));
        return true;
    }
    std::vector<win32ui::ProviderChoiceItem> items;
    for (size_t i = 0; i < found.size(); ++i) {
        win32ui::ProviderChoiceItem it;
        it.description = found[i].description;
        it.path = found[i].path;
        items.push_back(it);
    }
    const int pick = win32ui::show_kdmapi_provider_dialog(window_, items, current >= 0 ? current : 0, ctx_.scale_percent());
    if (pick < 0 || pick >= static_cast<int>(found.size())) return false;
    kdmapi_choice_ = found[pick].path;
    kdmapi_seen_ = key;
    win32::set_kdmapi_provider_choice(win32::utf8_to_wide(kdmapi_choice_));
    save_settings_if_changed();
    return true;
}

// (step 4.7): switching the KDMAPI provider during a session. The "Provider..." button beside the KDMAPI tick (shown while more
// than one provider file is found) lists them; the one in use is marked. The choice takes effect at once: the output is closed and opened
// again with the new provider, and playing goes on from the same position with the state chase (the same path as any output change).
void MainWindow::refresh_kdmapi_providers()
{
    const size_t before = kdmapi_found_.size();
    kdmapi_found_ = win32::kdmapi_found_providers();
    if ((before >= 2) != (kdmapi_found_.size() >= 2)) relayout();
    update_kdmapi_enabled();
}

// With no provider file found the tick is greyed. A tick that is already set (remembered from an earlier start) stays usable so
// that it can still be unticked; the tooltip says why nothing can play then.
void MainWindow::update_kdmapi_enabled()
{
    const bool checked = SendMessageW(kdmapi_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    enable(kdmapi_, !kdmapi_found_.empty() || checked);
}

std::wstring MainWindow::kdmapi_provider_tooltip() const
{
    if (kdmapi_found_.size() < 2) return L"";
    size_t current = 0;
    for (size_t i = 0; i < kdmapi_found_.size(); ++i)
        if (!kdmapi_choice_.empty() && _stricmp(kdmapi_found_[i].path.c_str(), kdmapi_choice_.c_str()) == 0) current = i;
    return L"Several KDMAPI providers were found on this PC. KDMAPI uses: " + W(kdmapi_found_[current].description) + L" (" + W(kdmapi_found_[current].path) +
        L").\r\nClick to choose another one. The change takes effect at once: the output is opened again with the new provider, and a song that is playing goes on from the same place.";
}

void MainWindow::show_kdmapi_provider_menu()
{
    refresh_kdmapi_providers();
    if (kdmapi_found_.size() < 2) return;
    int current = 0;
    for (size_t i = 0; i < kdmapi_found_.size(); ++i)
        if (!kdmapi_choice_.empty() && _stricmp(kdmapi_found_[i].path.c_str(), kdmapi_choice_.c_str()) == 0) current = static_cast<int>(i);
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < kdmapi_found_.size() && i < 20; ++i)
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(1 + i), W(kdmapi_found_[i].description + "  -  " + kdmapi_found_[i].path).c_str());
    CheckMenuRadioItem(menu, 0, static_cast<UINT>(GetMenuItemCount(menu) - 1), static_cast<UINT>(current), MF_BYPOSITION);
    RECT r = {};
    GetWindowRect(kdmapi_provider_, &r);
    const UINT cmd = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN, r.right, r.bottom, 0, window_, nullptr));
    DestroyMenu(menu);
    if (cmd == 0 || cmd > kdmapi_found_.size() || static_cast<int>(cmd - 1) == current) return;
    kdmapi_choice_ = kdmapi_found_[cmd - 1].path;
    kdmapi_seen_ = win32::kdmapi_provider_set_key(kdmapi_found_);
    win32::set_kdmapi_provider_choice(win32::utf8_to_wide(kdmapi_choice_));
    save_settings_if_changed();
    controller_->kdmapi_provider_changed();   // closes the KDMAPI stream that is open with the old provider; reopens at once when KDMAPI is the output
    after_action();
}

// The values to remember now: the controller's part plus the window options of the system menu.
app::RememberedSettings MainWindow::current_settings() const
{
    app::RememberedSettings s = controller_->remembered_settings();
    s.always_on_top = always_on_top_;
    s.borderless = borderless_;
    s.borderless_style = g_style_read_as_zero && style_ == BorderlessStyle::SystemSizeStrip ? 0 : static_cast<int>(style_);   // 0 classic strip ... 4 bevelled strip (the enum keeps the saved values)
    s.show_processing = show_processing_;
    s.show_statistics = show_statistics_;
    s.scale_percent = scale_percent_;
    s.few_cpu_yield = few_cpu_stored_;
    s.timer_mode = timer_mode_stored_;   // (a --timer-mode override is never saved)
    s.kdmapi_provider = kdmapi_choice_;
    s.kdmapi_providers_seen = kdmapi_seen_;
    s.channel_preset_mode = channel_preset_mode_;
    s.channel_presets = channel_presets_;
    return s;
}

// the synths' settings are a file of their own; one that cannot be written was never told. The same words at the same place
// as for the player's own settings (settings_store.cpp); while that note stands, nothing is added to it.
namespace {
const char* const kSettingsNotSaved = "Your settings could not be saved, so they are kept only until the program closes.";
const char* const kSettingsNotWritten = "The settings file could not be written.";
}

void MainWindow::note_synth_settings_saved(bool saved)
{
    if (saved != synth_save_failed_) return;   // nothing new
    synth_save_failed_ = !saved;
    if (settings_load_note_ || settings_failure_noted_ || !controller_) return;
    controller_->set_settings_note(saved ? "" : kSettingsNotSaved, saved ? "" : kSettingsNotWritten);
    controller_->refresh();
    apply_view(false);
}

// Writes the settings file when a remembered option changed (cheap compare; nothing is written at start). A failure never
// shows a box: the first one is noted once in the file-information area and its tooltip.
void MainWindow::save_settings_if_changed()
{
    if (!settings_store_ || !controller_) return;
    const std::string before = settings_store_->note().text;
    const bool wrote = settings_store_->save_if_changed(current_settings());
    const app::SettingsNote& copied = settings_store_->copy_note();
    if (wrote && copied.detail != settings_copy_told_) {   // a damaged file was replaced; its copy is named
        settings_copy_told_ = copied.detail;
        settings_load_note_ = settings_failure_noted_ = false;
        controller_->set_settings_note(copied.text, copied.detail);   // stays in the tooltip (and on screen while no file is loaded)
        show_notice(copied.text, copied.detail);
    }
    else if (wrote && (settings_load_note_ || settings_failure_noted_)) {   // a fresh file replaced the unreadable one, or saving works again
        settings_load_note_ = settings_failure_noted_ = false;
        controller_->set_settings_note(synth_save_failed_ ? kSettingsNotSaved : "", synth_save_failed_ ? kSettingsNotWritten : "");
        controller_->refresh();
        apply_view(false);
    }
    else if (!wrote && settings_store_->note().text != before) {   // also after a note that the file could not be read
        if (!settings_failure_noted_) {
            settings_failure_noted_ = true;
            controller_->set_settings_note(settings_store_->note().text, settings_store_->note().detail);
            controller_->refresh();
            apply_view(false);
        }
    }
}

void MainWindow::handle_wake()
{
    controller_->pump();
    std::string title, heading, text;
    if (controller_->large_file_decision_pending(title, heading, text)) {
        apply_view(false);
        if (options_.force_large_risk && text.find("32-bit warning") == std::string::npos)
            text += "\r\n\r\n32-bit warning: this MIDI may be too large for the 32-bit version of the player. Use the 64-bit version if you can.";
        bool accepted = show_large_file_dialog(window_, ctx_, title, heading, text);
        controller_->answer_large_file(accepted);
    }
    // A loaded file may be played at once (test switch).
    if (test_play_pending_ && controller_->has_song() && !controller_->loading()) {
        test_play_pending_ = false;
        if (options_.select_rate >= 0) controller_->select_rate_choice(rate_index_to_choice(options_.select_rate));
        // 98 trial 13 (RUN-7): --play-sonivox plays on the built-in synth (no device, no driver) instead of None.
        // --play-builtin-synth NAME plays on that built-in synth (name starts "Built-in synth ("; never a driver).
        std::wstring wanted_name;
        if (options_.play_sonivox) wanted_name = L"Built-in synth (Sonivox)";
        if (options_.play_builtin_synth.compare(0, 16, L"Built-in synth (") == 0 || options_.play_builtin_synth == L"Integrated BASSMIDI")   // BASSMIDI too (private build)
            wanted_name = options_.play_builtin_synth;
        const bool wants_synth = options_.play_sonivox || !options_.play_builtin_synth.empty();
        int wanted_output = 0;
        bool wants_device = false;   // --midiout-match
        {
            const std::vector<std::string>& items = controller_->view().output_items;
            if (!wanted_name.empty())
                for (size_t i = 1; i < items.size(); ++i)
                    if (std::wstring(items[i].begin(), items[i].end()) == wanted_name) wanted_output = static_cast<int>(i);
            // (Trial 20): --midiout-match TEXT plays on the first MIDI Out device (not None, not a built-in
            // synth) whose name contains TEXT, ignoring case (ASCII); TEXT may list alternatives separated by ';', tried in order.
            // The 98 build writes the whole device list and the choice to midiout-timing.txt; with no match the run is skipped:
            // nothing plays and the window closes.
            if (!options_.midiout_match.empty() && !wants_synth) {
                std::string want;
                for (wchar_t c : options_.midiout_match) want += static_cast<char>(c < 128 ? (c >= L'A' && c <= L'Z' ? c + 32 : c) : '?');
                std::string list = "MIDI Out devices (--midiout-match \"" + want + "\"):";
                std::vector<std::string> lows(items.size());
                for (size_t i = 1; i < items.size(); ++i) {
                    if (win32::SynthUi::is_builtin_output(items[i])) continue;   // never a built-in synth (Integrated BASSMIDI too)
                    list += " [" + items[i] + "]";
                    lows[i] = items[i];
                    for (char& c : lows[i]) c = static_cast<char>((c >= 'A' && c <= 'Z' ? c + 32 : c));
                }
                for (size_t a = 0; a <= want.size() && wanted_output == 0;) {
                    const size_t b = std::min(want.find(';', a), want.size());
                    const std::string alt = want.substr(a, b - a);
                    for (size_t i = 1; i < items.size() && !alt.empty() && wanted_output == 0; ++i)
                        if (!lows[i].empty() && lows[i].find(alt) != std::string::npos) wanted_output = static_cast<int>(i);
                    a = b + 1;
                }
                wants_device = true;
#ifdef MIDIBN_WIN98_BUILD
                w98midiout::note(list.c_str());
                w98midiout::note(wanted_output > 0 ? ("chosen: " + items[static_cast<size_t>(wanted_output)]).c_str()
                                                   : "SKIPPED: no MIDI Out device name contains the text; nothing was played");
#endif
            }
        }
        if (wants_device && wanted_output == 0) {   // --midiout-match found nothing: skip cleanly (no play, close the window)
            test_play_refusal_ = "play_refused=no MIDI Out device matches --midiout-match\n";
#ifdef MIDIBN_WIN98_BUILD
            OutputDebugStringA("midibn-win32: --midiout-match: no device matches; closing\n");
            PostMessageW(window_, WM_CLOSE, 0, 0);   // the 9x runs skip and close; the desktop is refused and stays as it was
#endif
            after_action();
            return;
        }
        controller_->select_output(wanted_output);   // output None: tests never open a device (except the built-in synth or --midiout-match device asked for above)
        // Fail closed: read the selection back and refuse to play unless the active output is the wanted one (None, the asked-for
        // built-in synth or the --midiout-match device) and KDMAPI is off.
        if (controller_->output_selection() != wanted_output || ((wants_synth || wants_device) && wanted_output == 0) || (controller_->view().kdmapi_checked && !options_.play_kdmapi)) {   // --play-kdmapi allows KDMAPI
            test_play_refusal_ = "play_refused=output is not None\n";
            OutputDebugStringA("midibn-win32: --play refused: the active output is not None\n");
        }
        else {
            // --start-ms seeks after the load (the user's own seek) and then plays from there.
            if (options_.start_ms > 0) controller_->seek_to(static_cast<int64_t>(options_.start_ms) * 1000);
            if (midibn_fm_lag_trace) win32::SynthUi::get().fm_lag_tally_on();   // (test switch only)
            controller_->play_clicked();
            play_started_tick_ = GetTickCount();
            play_waits_open_ = controller_->output_opening();   // the song's time counts from the end of the open (play_ms)
            if (midibn_fm_lag_trace) lag_trace_start();   // (test switch only)
            if (!options_.thread_report_file.empty() && !thread_report_armed_)
            { thread_report_armed_ = true; SetTimer(window_, kTimerThreadReport, static_cast<UINT>(options_.thread_report_delay_ms), nullptr); }
        }
    }
    after_action();
}

void MainWindow::show_notice(const std::string& text, const std::string& detail)
{
    controller_->show_notice(text, detail);
    controller_->refresh();
    apply_view(false);
    SetTimer(window_, kTimerNotice, static_cast<UINT>(app::PlayerController::kNoticeMicroseconds / 1000 + 100), nullptr);
}

void MainWindow::choose_file()
{
    wchar_t path[32768] = L"";
    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window_;
    dialog.lpstrTitle = L"Open Standard MIDI File";
    dialog.lpstrFilter = L"MIDI files (*.mid;*.midi;*.kar;*.rmi;*.zip)\0*.mid;*.midi;*.kar;*.rmi;*.zip\0All files (*.*)\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) {
        controller_->open_file(U(path));
        after_action();
    }
}

void MainWindow::open_dropped(HDROP drop)
{
    // as on Linux: a question or the Track routing window is open and belongs to the present song
    if (!IsWindowEnabled(window_)) { DragFinish(drop); return; }
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    wchar_t path[32768] = L"";
    if (count >= 1) DragQueryFileW(drop, 0, path, static_cast<UINT>(sizeof(path) / sizeof(path[0])));
    const DWORD attributes = path[0] ? GetFileAttributesW(win32::openable_path(path).c_str()) : INVALID_FILE_ATTRIBUTES;   // 260 characters or more too
    const DWORD code = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
    const bool folder = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const app::DropNotice notice = app::drop_notice(count, U(path), folder);   // said, where before nothing happened
    if (!notice.text.empty()) show_notice(notice.text, notice.detail);
    else if (attributes == INVALID_FILE_ATTRIBUTES)   // gone, or not allowed: the song that is loaded stays
        show_notice(app::open_problem_text(app::open_problem_of_code(true, code)), U(path) + "\r\nWindows error " + std::to_string(code));
    else {
        {
            wchar_t full[32768];
            DWORD n = GetFullPathNameW(path, static_cast<DWORD>(sizeof(full) / sizeof(full[0])), full, nullptr);
            controller_->open_file(U(n > 0 ? std::wstring(full) : std::wstring(path)));
            after_action();
        }
    }
    DragFinish(drop);
}

// ------------------------------------------------------------------ system menu

void MainWindow::build_system_menu()
{
    HMENU menu = GetSystemMenu(window_, FALSE);
    if (!menu) return;
    // and the user's change about 2:35 PM 11-26): Window, Playback and Track routing at the top, then
    // Windows' own Move, Size, Minimize, Maximize and Close, then About and Help at the bottom. Windows' Restore item is
    // removed; the Maximize item turns into it while the window is maximized (update_window_menu_items). Its text and
    // picture are kept from Windows' menu, so they stay in Windows' language. Only Windows 98 menu functions are used.
    auto keep = [&](UINT id, SysItem& item) {
        wchar_t text[128] = {};
        MENUITEMINFOW mi = {};
        mi.cbSize = sizeof(mi);
        mi.fMask = MIIM_STRING | MIIM_BITMAP;
        mi.dwTypeData = text;
        mi.cch = 127;
        if (GetMenuItemInfoW(menu, id, FALSE, &mi)) { item.text = text; item.bitmap = mi.hbmpItem; item.has_bitmap = true; }
        else if (GetMenuStringW(menu, id, text, 127, MF_BYCOMMAND) > 0) item.text = text;
    };
    keep(SC_RESTORE, sys_restore_item_);
    keep(SC_MAXIMIZE, sys_maximize_item_);
    if (sys_restore_item_.text.empty()) sys_restore_item_.text = L"&Restore";
    if (sys_maximize_item_.text.empty()) sys_maximize_item_.text = L"Ma&ximize";
    DeleteMenu(menu, SC_RESTORE, MF_BYCOMMAND);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CmdAbout, L"About MIDIBottleneck Player\x2026");
    AppendMenuW(menu, MF_STRING, CmdHelp, L"&Help (F1)\x2026");
    // The title-bar options form two groups (the user's answer, item 6 "I accept A."): "Window" and "Playback".
    HMENU window_menu = CreatePopupMenu();
    HMENU playback_menu = CreatePopupMenu();
    AppendMenuW(window_menu, MF_STRING, CmdAlwaysOnTop, L"Always on top");
    // (the user's answer "A", about 2:50 PM 11-26): "Borderless main window" is a submenu: the on/off tick
    // ("On", working name), a line, then the styles (the separate "Borderless style" submenu is gone).
    style_menu_ = CreatePopupMenu();
    AppendMenuW(style_menu_, MF_STRING, CmdBorderless, L"On");
    AppendMenuW(style_menu_, MF_SEPARATOR, 0, nullptr);
    // (project decision of 11-26): the four
    // strip variants in a "Classic strip" submenu ("Modern size" and "System title-bar size" are working names). Values: 0 Modern size, 5 System
    // title-bar size, 3 Retro title bar, 4 Bevelled strip; 1 and 2 unchanged.
    HMENU strip_menu = CreatePopupMenu();
    // (project decisionModern size" should be retired, leaving only "System title-bar size"
    // which would get renamed to "Modern title bar""): no "Modern size" entry; a saved style 0 loads as style 5 (set_borderless_style).
    AppendMenuW(strip_menu, MF_STRING, CmdStyleSystemSize, L"Modern title bar");
    AppendMenuW(strip_menu, MF_STRING, CmdStyleRetro, L"Retro title bar");      // name approved by the user (about 3:00 PM 11-26)
    AppendMenuW(strip_menu, MF_STRING, CmdStyleBevelled, L"Bevelled strip");    // name approved by the user (about 3:00 PM 11-26)
    AppendMenuW(style_menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(strip_menu), L"Classic strip");
    AppendMenuW(style_menu_, MF_STRING, CmdStyleIntegrated, L"Integrated header");
    AppendMenuW(style_menu_, MF_STRING, CmdStyleOverlay, L"Auto-hide overlay");
    AppendMenuW(window_menu, MF_POPUP, reinterpret_cast<UINT_PTR>(style_menu_), L"Borderless main window");
    AppendMenuW(window_menu, MF_STRING, CmdShowProcessing, L"Show &Processing model");
    AppendMenuW(window_menu, MF_STRING, CmdShowStatistics, L"Show &Statistics");
    scale_menu_ = CreatePopupMenu();
    AppendMenuW(scale_menu_, MF_STRING, CmdScale50, L"50%");
    AppendMenuW(scale_menu_, MF_STRING, CmdScale75, L"75%");
    AppendMenuW(scale_menu_, MF_STRING, CmdScale100, L"100%");
    AppendMenuW(scale_menu_, MF_STRING, CmdScale125, L"125%");
    AppendMenuW(scale_menu_, MF_STRING, CmdScale150, L"150%");
    AppendMenuW(scale_menu_, MF_STRING, CmdScale200, L"200%");
    AppendMenuW(window_menu, MF_POPUP, reinterpret_cast<UINT_PTR>(scale_menu_), L"Application &scale");
    InsertMenuW(menu, 0, MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(window_menu), (L"&" + win32::synth_word(app::UiWord::MenuWindow)).c_str());   // (review F3): the group and option names from the shared word table
    if (controller_->live_input_available())   // MIDI In (post-2.0): live playing from MIDI input devices, default off; opens its window
        AppendMenuW(playback_menu, MF_STRING, CmdMidiIn, L"&MIDI In\x2026");
    AppendMenuW(playback_menu, MF_STRING, CmdChase, win32::synth_word(app::UiWord::ChaseMidiState).c_str());
    AppendMenuW(playback_menu, MF_STRING, CmdPreserve, win32::synth_word(app::UiWord::PreservePlaybackQueue).c_str());
    AppendMenuW(playback_menu, MF_STRING, CmdOutputPaced, L"Output-paced timeline");
    AppendMenuW(playback_menu, MF_STRING, CmdTimerMode, L"Timer mode\x2026");   //
    if (midibn::win32::few_cpu_yield_option_available())   // only a PC with one physical processor core (DD-112)
        AppendMenuW(playback_menu, MF_STRING, CmdFewCpuYield, L"Let other programs run while playback is behind");
    AppendMenuW(playback_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(playback_menu, MF_STRING, CmdApplyQueueLimit, L"Apply queue limit without slowdown");
    AppendMenuW(playback_menu, MF_STRING, CmdQueueAge, win32::synth_word(app::UiWord::QueueAgeLimitOption).c_str());
    AppendMenuW(playback_menu, MF_STRING, CmdScaleInterval, win32::synth_word(app::UiWord::ScaleNoteInterval).c_str());
    InsertMenuW(menu, 1, MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(playback_menu), (L"&" + win32::synth_word(app::UiWord::MenuPlayback)).c_str());
    InsertMenuW(menu, 2, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);   // Track routing goes before this line while it is available
    update_system_menu_states();
}

// the Track routing item is in the menu only while routing can be changed (a file is loaded, not loading,
// not playing): "hide the track routing menu option when it's not available". It sits third, under Window and Playback,
// so those two keep their places whether it is there or not.
void MainWindow::update_track_routing_item(HMENU menu)
{
    const bool present = GetMenuState(menu, CmdTrackRouting, MF_BYCOMMAND) != static_cast<UINT>(-1);
    const bool wanted = controller_->view().menu.track_routing_enabled;
    const UINT at = song_menu_ != nullptr ? 3 : 2;   // under "Songs in this zip" or "Songs in this file" while that is there
    if (wanted && !present) InsertMenuW(menu, at, MF_BYPOSITION | MF_STRING, CmdTrackRouting, L"Track &routing\x2026");
    else if (!wanted && present) DeleteMenu(menu, CmdTrackRouting, MF_BYCOMMAND);
}

// (project decision of 12-14) and an earlier change
// while the loaded file offers a choice of songs, a submenu "Songs in this zip" (a ZIP file with several MIDI files)
// or "Songs in this file" (a MIDI file with several songs) lists them with the loaded one ticked; choosing one loads it like
// opening a file. The list and its title are the core's, as on Linux and Android. Third in the menu, under Window and Playback,
// so those keep their places. Rebuilt only when the title, the list or the tick changed.
void MainWindow::update_song_list_item(HMENU menu)
{
    const std::vector<app::PlayerController::ListedSong>& songs = controller_->listed_songs();
    std::vector<std::string> labels;
    const int count = static_cast<int>(std::min<size_t>(songs.size(), static_cast<size_t>(kSongMenuMax)));
    for (int i = 0; i < count; ++i) labels.push_back(songs[static_cast<size_t>(i)].label);   // the names in the menu follow from these
    const int checked = controller_->listed_song_index();
    const std::string title = labels.empty() ? std::string() : controller_->listed_songs_title();
    if (title == song_menu_title_ && labels == song_menu_labels_ && checked == song_menu_checked_ && (song_menu_ != nullptr) == !labels.empty()) return;
    if (song_menu_ != nullptr) {
        const int n = GetMenuItemCount(menu);
        for (int i = 0; i < n; ++i) if (GetSubMenu(menu, i) == song_menu_) { DeleteMenu(menu, static_cast<UINT>(i), MF_BYPOSITION); break; }   // also destroys the submenu
        song_menu_ = nullptr;
    }
    song_menu_title_ = title;
    song_menu_labels_ = labels;
    song_menu_checked_ = checked;
    if (labels.empty()) return;
    song_menu_ = CreatePopupMenu();
    for (int i = 0; i < count; ++i) {
        std::wstring text;
        for (wchar_t ch : W(songs[static_cast<size_t>(i)].menu_name)) { if (ch == L'&') text += L'&'; text += ch; }   // a name's "&" is shown, not a shortcut
        AppendMenuW(song_menu_, MF_STRING | (i == checked ? MF_CHECKED : 0u), static_cast<UINT_PTR>(CmdSongFirst + 16 * i), text.c_str());
    }
    std::wstring shown = W(title);
    shown.insert(shown.rfind(L' ') + 1, L"&");   // the shortcut: Z for zip, F for file
    InsertMenuW(menu, 2, MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(song_menu_), shown.c_str());
}

// The whole name of a song whose line in that submenu is shortened: a tooltip under the line, half a second after it is selected.
void MainWindow::song_menu_selected(WPARAM wParam, HMENU menu)
{
    KillTimer(window_, kTimerSongTip);
    song_tip_index_ = -1;
    if (song_tip_ != nullptr) {
        TOOLINFOW tool = song_tip_tool();
        SendMessageW(song_tip_, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
    }
    const UINT command = LOWORD(wParam);
    if (menu == nullptr || menu != song_menu_ || (HIWORD(wParam) & MF_POPUP) != 0 || command < static_cast<UINT>(CmdSongFirst)) return;
    const size_t index = (command - CmdSongFirst) / 16;
    if (index >= song_menu_labels_.size()) return;
    const std::vector<app::PlayerController::ListedSong>& songs = controller_->listed_songs();
    if (index >= songs.size() || songs[index].menu_name == songs[index].label || !song_tip_possible()) return;
    song_tip_index_ = static_cast<int>(index);
    SetTimer(window_, kTimerSongTip, 500, nullptr);
}

// A tooltip placed by the program needs version 4.70 of Windows' control library (Internet Explorer 3); Windows 95's own 4.00
// has none, and there the menu does without it. InitCommonControlsEx came with 4.70 too.
bool MainWindow::song_tip_possible()
{
    const HMODULE controls = GetModuleHandleW(L"comctl32.dll");
    return controls != nullptr && GetProcAddress(controls, "InitCommonControlsEx") != nullptr;
}

TOOLINFOW MainWindow::song_tip_tool() const
{
    TOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    tool.hwnd = window_;
    tool.uId = 1;
    tool.lpszText = const_cast<wchar_t*>(L"");
    return tool;
}

void MainWindow::show_song_tip()
{
    KillTimer(window_, kTimerSongTip);
    if (song_tip_index_ < 0 || static_cast<size_t>(song_tip_index_) >= song_menu_labels_.size() || song_menu_ == nullptr) return;
    TOOLINFOW tool = song_tip_tool();
    if (song_tip_ == nullptr) {
        song_tip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0,
            window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (song_tip_ == nullptr) return;
        SendMessageW(song_tip_, TTM_SETMAXTIPWIDTH, 0, 420);   // as the other tooltips: longer text goes on in the next line
        SendMessageW(song_tip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }
    std::wstring name = W(song_menu_labels_[static_cast<size_t>(song_tip_index_)]);
    if (name.size() > 1000) name = name.substr(0, 1000) + L"\x2026";
    tool.lpszText = &name[0];
    SendMessageW(song_tip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
    RECT line = {};
    // Looked up here, not linked: it is not yet proven on Windows 95, and a missing one would keep the 9x program from starting.
    typedef BOOL(WINAPI * MenuItemRect)(HWND, HMENU, UINT, LPRECT);
    static const MenuItemRect item_rect = reinterpret_cast<MenuItemRect>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetMenuItemRect")));
    if (item_rect == nullptr) return;
    // Windows 95 and 98 do not find the menu's window themselves (nullptr) and need it named: the menu window that says it holds this
    // menu (MN_GETHMENU), else the topmost one, which is the submenu opened last.
    const UINT item = static_cast<UINT>(song_tip_index_);
    bool found = item_rect(nullptr, song_menu_, item, &line) != FALSE;
    if (!found) {
        HWND top = nullptr, ours = nullptr;
        for (HWND h = FindWindowExW(nullptr, nullptr, L"#32768", nullptr); h != nullptr && ours == nullptr; h = FindWindowExW(nullptr, h, L"#32768", nullptr)) {
            if (!IsWindowVisible(h) || GetWindowThreadProcessId(h, nullptr) != GetCurrentThreadId()) continue;
            if (top == nullptr) top = h;
            if (reinterpret_cast<HMENU>(SendMessageW(h, 0x01E1, 0, 0)) == song_menu_) ours = h;
        }
        if (ours == nullptr) ours = top;
        found = ours != nullptr && item_rect(ours, song_menu_, item, &line) != FALSE;
        if (!found && ours != nullptr && GetWindowRect(ours, &line)) {   // the lines share the menu's height evenly
            const int count = std::max(1, GetMenuItemCount(song_menu_)), edge = GetSystemMetrics(SM_CYEDGE) + 1, h = line.bottom - line.top - 2 * edge;
            line.bottom = line.top + edge + static_cast<int>((static_cast<long long>(h) * (item + 1)) / count);
            found = true;
        }
    }
    if (found)
        SendMessageW(song_tip_, TTM_TRACKPOSITION, 0, MAKELPARAM(line.left + 24, line.bottom + 2));
    SendMessageW(song_tip_, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
    if (found) ui::keep_tip_on_screen(song_tip_, line.top);
    SetWindowPos(song_tip_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // above the menu, which is topmost too
}

// one Maximize item that reads Restore (and restores) while the window is maximized or minimized, in the
// normal frame and every borderless style. Windows sets these items' states only for menus it opens itself; the
// borderless styles open the menu from their own button, so the states are set here for both.
void MainWindow::update_window_menu_items(HMENU menu)
{
    const bool zoomed = IsZoomed(window_) != FALSE, iconic = IsIconic(window_) != FALSE;
    const UINT want = (zoomed || iconic) ? SC_RESTORE : SC_MAXIMIZE;
    const UINT have = GetMenuState(menu, SC_MAXIMIZE, MF_BYCOMMAND) != static_cast<UINT>(-1) ? SC_MAXIMIZE
        : GetMenuState(menu, SC_RESTORE, MF_BYCOMMAND) != static_cast<UINT>(-1) ? SC_RESTORE : 0;
    if (have != 0 && have != want) {
        const SysItem& item = want == SC_RESTORE ? sys_restore_item_ : sys_maximize_item_;
        MENUITEMINFOW mi = {};
        mi.cbSize = sizeof(mi);
        mi.fMask = MIIM_ID | MIIM_STRING | (item.has_bitmap ? MIIM_BITMAP : 0);
        mi.wID = want;
        mi.dwTypeData = const_cast<wchar_t*>(item.text.c_str());
        mi.hbmpItem = item.bitmap;
        if (!SetMenuItemInfoW(menu, have, FALSE, &mi))
            ModifyMenuW(menu, have, MF_BYCOMMAND | MF_STRING, want, item.text.c_str());
    }
    if (have != 0) EnableMenuItem(menu, want, MF_BYCOMMAND | MF_ENABLED);
    if (!iconic) {   // a minimized window's menu (from the taskbar) keeps Windows' own states
        EnableMenuItem(menu, SC_MOVE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
        EnableMenuItem(menu, SC_SIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
        EnableMenuItem(menu, SC_MINIMIZE, MF_BYCOMMAND | MF_ENABLED);
    }
}

void MainWindow::show_live_input_text(const std::string& text)
{
    // (like Android's "Sound output stopped by Android - retrying", DD-412): while a built-in synth's sound output is lost
    // (the playback device was removed or changed), this line says so until the helper thread has opened it again.
    sound_lost_shown_ = midibn::synths::SinkReopener::any_lost();
    const std::string shown = !sound_lost_shown_ ? text : std::string("Sound output stopped, retrying") + (text.empty() ? "" : "    " + text);
    set_text_cached(live_state_, shown);
    // an empty label is hidden: its background covered the top line of the Playback frame (PLAYERPAGES)
    const bool visible = (GetWindowLongW(live_state_, GWL_STYLE) & WS_VISIBLE) != 0;
    if (visible == shown.empty()) ShowWindow(live_state_, shown.empty() ? SW_HIDE : SW_SHOWNA);
}

// the MIDI In window (a small tool window, not modal): on/off tick, the input devices, the real state in words.
void MainWindow::open_midi_in_window()
{
    if (!controller_->live_input_available()) return;
    if (!midi_in_window_) {
        midi_in_window_.reset(new win32::MidiInWindow(controller_.get()));
        midi_in_window_->toggle_on = [this] { toggle_midi_in(); after_action(); };
        midi_in_window_->skip_changed = [this] { save_settings_if_changed(); };
        midi_in_window_->set_device = [this](const std::string& name, bool ticked) { toggle_midi_in_device(name, ticked); after_action(); };
    }
    midi_in_window_->show(window_, &ctx_);
}

// project decision of 11-27Output-paced timeline" from the menu button open a mini tool window
// (only if enabled by clicking the menu item)"): a menu click that turns the option on also opens its window; start-up and saved
// settings never open it. A click that turns it off leaves an open window open (its tick and greyed box follow).
void MainWindow::menu_toggle_output_paced()
{
    controller_->toggle_output_paced_timeline();
    after_action();
    if (controller_->output_paced_timeline()) open_output_paced_window();
}

void MainWindow::open_output_paced_window()
{
    if (!output_paced_window_) {
        output_paced_window_.reset(new win32::OutputPacedWindow(controller_.get()));
        output_paced_window_->toggle_on = [this] { controller_->toggle_output_paced_timeline(); after_action(); };
        output_paced_window_->set_allowance = [this](int64_t us) { controller_->set_output_paced_allowance_us(us); after_action(); };
    }
    output_paced_window_->show(window_, &ctx_);
}

// the mode in force: this run's --timer-mode, else the remembered choice, else app::kDefaultTimerMode.
int MainWindow::timer_mode_in_force() const
{
    if (timer_mode_override_ >= 0 && timer_mode_override_ <= 3) return timer_mode_override_;
    return static_cast<int>(app::timer_mode_effective(timer_mode_stored_));
}

void MainWindow::set_timer_mode(int mode)
{
    if (mode < 0 || mode > 3) return;
    timer_mode_override_ = -1;   // the user's choice replaces a command-line override, and is remembered
    timer_mode_stored_ = mode;
    midibn::win32::apply_timer_mode_setting(mode);   // at once: every playback waiter takes it at its next wait
    save_settings_if_changed();
}

void MainWindow::open_timer_mode_window()
{
    if (!timer_mode_window_) {
        timer_mode_window_.reset(new win32::TimerModeWindow());
        timer_mode_window_->current = [this] { return timer_mode_in_force(); };
        timer_mode_window_->choose = [this](int mode) { set_timer_mode(mode); };
    }
    timer_mode_window_->show(window_, &ctx_);
}

void MainWindow::toggle_midi_in()
{
    if (controller_->live_input_on()) { controller_->set_live_input_on(false); return; }
    std::string question;
    if (controller_->live_input_feedback_risk(question)) {   // the same device as input and output: ask, never refuse
        if (MessageBoxW(window_, W(question).c_str(), L"MIDI In", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    }
    controller_->set_live_input_on(true);
}

void MainWindow::toggle_midi_in_device(const std::string& name, bool ticked)
{
    controller_->set_live_input_device(name, ticked);
    std::string question;
    // A device ticked while MIDI In is on that is also the output asks the same question.
    if (controller_->live_input_on() && controller_->live_input_feedback_risk(question) &&
        MessageBoxW(window_, W(question).c_str(), L"MIDI In", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        controller_->set_live_input_on(false);
}

void MainWindow::update_system_menu_states()
{
    HMENU menu = GetSystemMenu(window_, FALSE);
    if (!menu) return;
    const app::PlayerView& v = controller_->view();
    update_song_list_item(menu);   // first, so Track routing finds its place under it
    update_track_routing_item(menu);
    update_window_menu_items(menu);
    auto check = [&](UINT id, bool on, bool enabled) {
        CheckMenuItem(menu, id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(menu, id, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
    };
    check(CmdAlwaysOnTop, always_on_top_, true);
    check(CmdBorderless, borderless_, true);
    check(CmdShowProcessing, show_processing_, true);
    check(CmdShowStatistics, show_statistics_, true);
    check(CmdChase, v.menu.chase_checked, v.menu.chase_enabled);
    check(CmdPreserve, v.menu.preserve_checked, v.menu.preserve_enabled);
    check(CmdOutputPaced, v.menu.output_paced_checked, v.menu.output_paced_enabled);
    if (GetMenuState(menu, CmdFewCpuYield, MF_BYCOMMAND) != static_cast<UINT>(-1)) check(CmdFewCpuYield, few_cpu_yield_, true);
    check(CmdApplyQueueLimit, v.menu.apply_queue_limit_checked, v.menu.apply_queue_limit_enabled);
    check(CmdQueueAge, v.menu.queue_age_checked, v.menu.queue_age_enabled);
    check(CmdScaleInterval, v.menu.scale_interval_checked, v.menu.scale_interval_enabled);
    check(CmdTrackRouting, v.menu.track_routing_checked, v.menu.track_routing_enabled);
    if (style_menu_) {
        CheckMenuItem(style_menu_, CmdStyleSystemSize, MF_BYCOMMAND | (style_ == BorderlessStyle::SystemSizeStrip ? MF_CHECKED : MF_UNCHECKED));
        const bool anyStrip = style_ == BorderlessStyle::ClassicStrip || style_ == BorderlessStyle::SystemSizeStrip ||
            style_ == BorderlessStyle::RetroTitleBar || style_ == BorderlessStyle::BevelledStrip;
        CheckMenuItem(style_menu_, 2, MF_BYPOSITION | (anyStrip ? MF_CHECKED : MF_UNCHECKED));   // the Classic strip submenu itself
        CheckMenuItem(style_menu_, CmdStyleIntegrated, MF_BYCOMMAND | (style_ == BorderlessStyle::IntegratedHeader ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(style_menu_, CmdStyleOverlay, MF_BYCOMMAND | (style_ == BorderlessStyle::AutoHideOverlay ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(style_menu_, CmdStyleRetro, MF_BYCOMMAND | (style_ == BorderlessStyle::RetroTitleBar ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(style_menu_, CmdStyleBevelled, MF_BYCOMMAND | (style_ == BorderlessStyle::BevelledStrip ? MF_CHECKED : MF_UNCHECKED));
    }
    if (scale_menu_) {
        const UINT ids[6] = { CmdScale50, CmdScale75, CmdScale100, CmdScale125, CmdScale150, CmdScale200 };
        const int percents[6] = { 50, 75, 100, 125, 150, 200 };
        for (int i = 0; i < 6; ++i)
            CheckMenuItem(scale_menu_, ids[i], MF_BYCOMMAND | (percents[i] == scale_percent_ ? MF_CHECKED : MF_UNCHECKED));
    }
}

void MainWindow::toggle_always_on_top()
{
    always_on_top_ = !always_on_top_;
    SetWindowPos(window_, always_on_top_ ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void MainWindow::set_section_visible(bool processing, bool visible)
{
    bool& flag = processing ? show_processing_ : show_statistics_;
    if (flag == visible) return;
    HWND group = processing ? group_[1] : group_[3];
    if (!visible) {
        HWND focus = GetFocus();
        if (focus && (focus == group || IsChild(group, focus) || IsOverGroupControl(focus, processing))) SetFocus(open_);
    }
    flag = visible;
    relayout();
    if (visible) after_action();
}

bool MainWindow::IsOverGroupControl(HWND focus, bool processing) const
{
    HWND processingControls[] = { queue_check_, queue_value_, overflow_, rate_, processing_value_, din_, slider_ };
    if (processing) {
        for (size_t i = 0; i < sizeof(processingControls) / sizeof(processingControls[0]); ++i)
            if (processingControls[i] == focus) return true;
        return false;
    }
    return focus == stats_;
}

// The window frame's left and right side together, from the window's style (a minimized window cannot be measured).
int MainWindow::frame_width() const
{
    if (borderless_) return 0;
    RECT r = { 0, 0, 0, 0 };
    AdjustWindowRectEx(&r, static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_STYLE)) & ~static_cast<DWORD>(WS_MINIMIZE | WS_MAXIMIZE), FALSE,
        static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_EXSTYLE)));
    return r.right - r.left;
}

void MainWindow::set_scale(int percent)
{
    if (percent != 50 && percent != 75 && percent != 100 && percent != 125 && percent != 150 && percent != 200) return;
    if (percent == scale_percent_) return;
    RECT c;
    GetClientRect(window_, &c);
    double canonicalWidth = c.right * 100.0 / ctx_.scale_percent() / (ctx_.dpi() / 96.0);
    const int before = scale_percent_ > 0 ? scale_percent_ : 100;
    ctx_.set_scale(percent);
    scale_percent_ = percent;
    set_all_fonts();
    for (int i = 0; i < 8; ++i) last_rate_labels_[i].clear();
    RECT r;
    GetWindowRect(output_, &r);
    combo_closed_h_ = r.bottom - r.top;
    StatisticsApi::scale_changed(stats_);
    TimelineApi::scale_changed(timeline_);
    help_window_scale_changed(help_window_, ctx_);
    for (size_t i = 0; i < analysis_windows_.size(); ++i) analysis_windows_[i]->on_scale_changed();
    if (channels_window_) channels_window_->on_scale_changed();
    if (output_paced_window_) output_paced_window_->scale_changed();   //
    if (timer_mode_window_) timer_mode_window_->scale_changed();   //
    if (midi_in_window_) midi_in_window_->scale_changed();   //
    if (borderless_) set_edge_band(std::max(4, ctx_.px(6)));   // as wide as the new scale's resizing edge (resize_hit)
    if (IsZoomed(window_) || IsIconic(window_)) {
        // a maximized window stays as wide as its screen (it was made narrower or wider than the screen); the scale changes the
        // width it goes back to. The same for a minimized one, whose own size says nothing.
        WINDOWPLACEMENT place = {};
        place.length = sizeof(place);
        if (GetWindowPlacement(window_, &place)) {
            const int frame = frame_width();
            const int inner = std::max<int>(1, place.rcNormalPosition.right - place.rcNormalPosition.left - frame);
            place.rcNormalPosition.right = place.rcNormalPosition.left + frame + std::max(1, static_cast<int>(std::lround(inner * static_cast<double>(percent) / before)));
            if (IsIconic(window_)) place.showCmd = SW_SHOWMINNOACTIVE;
            SetWindowPlacement(window_, &place);
        }
    }
    else {
        int target = std::max(1, static_cast<int>(std::lround(canonicalWidth * percent / 100.0 * ctx_.dpi() / 96.0)));
        RECT window;
        GetWindowRect(window_, &window);
        int ncW = (window.right - window.left) - c.right;
        SetWindowPos(window_, nullptr, 0, 0, target + ncW, window.bottom - window.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    controller_->refresh();
    apply_view(true);
    relayout();
    InvalidateRect(window_, nullptr, TRUE);
    update_system_menu_states();
}

// ------------------------------------------------------------------ borderless chrome

void MainWindow::set_borderless_style(BorderlessStyle style)
{
    if (style == BorderlessStyle::ClassicStrip) style = BorderlessStyle::SystemSizeStrip;   // "Modern size" is retired; a saved 0 is the Modern title bar
    style_ = style;
    if (borderless_) {
        apply_chrome_visibility();
        relayout();
    }
    update_system_menu_states();
}

void MainWindow::set_borderless(bool enabled)
{
    if (borderless_ == enabled) return;
    if (IsZoomed(window_)) ShowWindow(window_, SW_RESTORE);
    RECT client;
    GetClientRect(window_, &client);
    POINT origin = { 0, 0 };
    ClientToScreen(window_, &origin);
    LONG_PTR style = GetWindowLongPtrW(window_, GWL_STYLE);
    borderless_ = enabled;
    if (enabled) {
        style = (style & ~static_cast<LONG_PTR>(WS_CAPTION)) | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
        SetWindowLongPtrW(window_, GWL_STYLE, style);
        set_edge_band(std::max(4, ctx_.px(6)));
        SetWindowPos(window_, nullptr, origin.x, origin.y, client.right, client.bottom,
            SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    else {
        set_edge_band(0);
        style |= WS_OVERLAPPEDWINDOW;
        SetWindowLongPtrW(window_, GWL_STYLE, style);
        RECT outer = { origin.x, origin.y, origin.x + client.right, origin.y + client.bottom };
        AdjustWindowRectEx(&outer, static_cast<DWORD>(style), FALSE, static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_EXSTYLE)));
        SetWindowPos(window_, nullptr, outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top,
            SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    apply_chrome_visibility();
    relayout();
    update_caption_glyphs();
    update_system_menu_states();
}

void MainWindow::apply_chrome_visibility()
{
    bool overlay = borderless_ && style_ == BorderlessStyle::AutoHideOverlay;
    if (overlay) SetTimer(window_, kTimerOverlay, 100, nullptr);
    else {
        KillTimer(window_, kTimerOverlay);
        overlay_visible_ = false;
    }
    // The group heading text goes away in the integrated style.
    bool integrated = borderless_ && style_ == BorderlessStyle::IntegratedHeader;
    SetWindowTextW(group_[0], integrated ? L"" : L"File and output");
    apply_chrome_visibility_colours();
    InvalidateRect(window_, nullptr, TRUE);
}

// the strip buttons' look and background for the current strip style.
void MainWindow::apply_chrome_visibility_colours()
{
    const bool w2k = style_ == BorderlessStyle::RetroTitleBar;   // Windows 2000 look on every system (project decision of 11-27)
    CaptionLook look = w2k ? CaptionLookWindows2000
        : style_ == BorderlessStyle::BevelledStrip ? CaptionLookBevelled : CaptionLookModern;
    COLORREF stripColour = GetSysColor(COLOR_BTNSHADOW);
    for (int k = 0; k < 4; ++k) {
        set_caption_look(caption_[0][k], look);
        COLORREF bg = stripColour;
        if (look == CaptionLookClassic || look == CaptionLookWindows2000)
            bg = k != 0 ? (w2k ? RGB(212, 208, 200) : GetSysColor(COLOR_BTNFACE))
                : w2k ? (caption_active_ ? RGB(10, 36, 106) : RGB(128, 128, 128)) : GetSysColor(caption_active_ ? COLOR_ACTIVECAPTION : COLOR_INACTIVECAPTION);
        SendMessageW(caption_[0][k], WM_USER + 1, bg, 0);
    }
}

// the strip behind the buttons. Classic strip and Bevelled strip: the dark strip with the product name in
// the program's font (Bevelled: with a raised 3D edge). Retro title bar: the system caption colours, with the gradient
// where Windows uses one, and the system caption font, active or inactive as the window is.
void MainWindow::paint_strip(HDC dc)
{
    RECT bar = strip_rect_;
    HFONT font = ctx_.ui_font(), ownFont = nullptr;
    COLORREF textColour = GetSysColor(COLOR_WINDOWTEXT);
    if (style_ == BorderlessStyle::RetroTitleBar) {
        int line = std::max(1, (ctx_.scale_percent() + 50) / 100);
        RECT bottomLine = { bar.left, bar.bottom - line, bar.right, bar.bottom };
        FillRect(dc, &bottomLine, reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1));
        bar.bottom -= line;
        // (project decision; main-
        // session decision 11-27): with a visual style on, Windows 2000's standard scheme (active #0A246A to #A6CAF0, inactive
        // #808080 to #C0C0C0, white or #D4D0C8 Tahoma 8 pt bold text) instead of the pale classic colours Windows 10 keeps; on
        // classic systems (Windows 9x, 2000, the classic theme) the system's own caption colours, font and gradient setting.
        const bool w2k = true;   // (project decision of 11-27): classic systems included
        COLORREF left = w2k ? (caption_active_ ? RGB(10, 36, 106) : RGB(128, 128, 128)) : GetSysColor(caption_active_ ? COLOR_ACTIVECAPTION : COLOR_INACTIVECAPTION);
        COLORREF right = w2k ? (caption_active_ ? RGB(166, 202, 240) : RGB(192, 192, 192)) : GetSysColor(caption_active_ ? COLOR_GRADIENTACTIVECAPTION : COLOR_GRADIENTINACTIVECAPTION);
        BOOL gradient = FALSE;
        SystemParametersInfoW(SPI_GETGRADIENTCAPTIONS, 0, &gradient, 0);
        if (w2k) gradient = TRUE;
        if (gradient && left != right) {
            // drawn as narrow bands (GradientFill would need msimg32.dll, which Windows 95 lacks)
            int width = std::max(1, static_cast<int>(bar.right - bar.left));
            int bands = std::min(width, 256);
            for (int i = 0; i < bands; ++i) {
                RECT band = { bar.left + width * i / bands, bar.top, bar.left + width * (i + 1) / bands, bar.bottom };
                int t = bands > 1 ? i * 255 / (bands - 1) : 0;
                COLORREF c = RGB((GetRValue(left) * (255 - t) + GetRValue(right) * t) / 255, (GetGValue(left) * (255 - t) + GetGValue(right) * t) / 255,
                    (GetBValue(left) * (255 - t) + GetBValue(right) * t) / 255);
                HBRUSH brush = CreateSolidBrush(c);
                FillRect(dc, &band, brush);
                DeleteObject(brush);
            }
        }
        else {
            HBRUSH brush = CreateSolidBrush(left);
            FillRect(dc, &bar, brush);
            DeleteObject(brush);
        }
        ownFont = w2k ? create_windows2000_caption_font(ctx_.scale_percent()) : create_system_caption_font(ctx_.scale_percent());
        if (ownFont) font = ownFont;
        textColour = w2k ? (caption_active_ ? RGB(255, 255, 255) : RGB(212, 208, 200)) : GetSysColor(caption_active_ ? COLOR_CAPTIONTEXT : COLOR_INACTIVECAPTIONTEXT);
    }
    else {
        FillRect(dc, &bar, reinterpret_cast<HBRUSH>(COLOR_BTNSHADOW + 1));
        if (style_ == BorderlessStyle::BevelledStrip) {
            // a raised edge: light above, dark below, as the classic window frame around a title bar
            int t = std::max(1, ctx_.px(1));
            RECT top = { bar.left, bar.top, bar.right, bar.top + t }, bottom = { bar.left, bar.bottom - t, bar.right, bar.bottom };
            FillRect(dc, &top, reinterpret_cast<HBRUSH>(COLOR_3DLIGHT + 1));
            FillRect(dc, &bottom, reinterpret_cast<HBRUSH>(COLOR_3DDKSHADOW + 1));
        }
    }
    RECT text = strip_title_rect_;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColour);
    HGDIOBJ old = SelectObject(dc, font);
    midibn::ui::draw_text(dc, product_title(), -1, &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, old);
    if (ownFont) DeleteObject(ownFont);
}

void MainWindow::update_overlay_visibility()
{
    if (!(borderless_ && style_ == BorderlessStyle::AutoHideOverlay)) return;
    POINT p;
    GetCursorPos(&p);
    RECT r;
    GetWindowRect(window_, &r);
    bool inside = options_.overlay_shown || PtInRect(&r, p) != FALSE;
    if (inside != overlay_visible_) {
        overlay_visible_ = inside;
        relayout();
    }
}

void MainWindow::update_caption_glyphs()
{
    bool zoomed = IsZoomed(window_) != FALSE;
    for (int s = 0; s < 3; ++s) set_caption_glyph(caption_[s][2], zoomed ? GlyphRestore : GlyphMaximize);
}

void MainWindow::toggle_maximize()
{
    ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
    update_caption_glyphs();
}

// (project decision;
// project decision 11-27: in every borderless style, as double-clicking the title-bar icon closes a window in every
// Windows version). The first click opens the window menu; the second press of a double-click (within the system's
// double-click time and inside the same button) arrives in the menu's loop, so a message-filter hook sees it, ends the
// menu and the window closes. A single click keeps opening the menu.
namespace {
HHOOK g_menu_dblclk_hook = nullptr;
RECT g_menu_dblclk_button = {};
DWORD g_menu_dblclk_first = 0;
bool g_menu_dblclk_close = false;
}

LRESULT CALLBACK MainWindow::menu_double_click_hook(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == MSGF_MENU && lParam != 0) {
        const MSG* m = reinterpret_cast<const MSG*>(lParam);
        const bool press = m->message == WM_LBUTTONDOWN || m->message == WM_LBUTTONDBLCLK || m->message == WM_NCLBUTTONDOWN || m->message == WM_NCLBUTTONDBLCLK;
        if (press && !g_menu_dblclk_close && PtInRect(&g_menu_dblclk_button, m->pt) &&
            static_cast<DWORD>(m->time - g_menu_dblclk_first) <= GetDoubleClickTime()) {
            g_menu_dblclk_close = true;
            EndMenu();
            return 1;   // the press is used up: it does not reach the button again
        }
    }
    // menu_double_click_test calls this function directly, with no hook installed; Vista's USER32 crashes
    // (c0000005) when CallNextHookEx is called outside a hook, so the next hook is called only from a real one.
    return g_menu_dblclk_hook != nullptr ? CallNextHookEx(g_menu_dblclk_hook, code, wParam, lParam) : 0;
}

bool MainWindow::menu_double_click_test(HWND button, DWORD secondPressTime, POINT screen)
{
    // test entry: what the hook decides for a second press, without a menu loop
    GetWindowRect(button, &g_menu_dblclk_button);
    g_menu_dblclk_first = caption_button_last_press_time(button);
    g_menu_dblclk_close = false;
    MSG m = {};
    m.message = WM_LBUTTONDOWN;
    m.time = secondPressTime;
    m.pt = screen;
    const bool used = menu_double_click_hook(MSGF_MENU, 0, reinterpret_cast<LPARAM>(&m)) == 1;
    const bool close = g_menu_dblclk_close;
    g_menu_dblclk_close = false;
    return used && close;
}

void MainWindow::show_system_menu_for_chrome(HWND fromButton, const POINT* atScreenPoint)
{
    HMENU menu = GetSystemMenu(window_, FALSE);
    if (!menu) return;
    update_system_menu_states();
    // "the system menu should be opened from where the system button is located"): the menu opens
    // right under the current style's window-menu button, left edges aligned, like Windows' own menu under the title-bar
    // icon; also for Alt+Space and for the Auto-hide overlay while its buttons are hidden. Without room below it opens
    // above the button, never over it.
    RECT anchor = system_menu_anchor();
    HHOOK hook = nullptr;
    g_menu_dblclk_close = false;
    if (fromButton != nullptr && g_menu_dblclk_hook == nullptr) {
        GetWindowRect(fromButton, &g_menu_dblclk_button);
        g_menu_dblclk_first = caption_button_last_press_time(fromButton);
        hook = SetWindowsHookExW(WH_MSGFILTER, &MainWindow::menu_double_click_hook, nullptr, GetCurrentThreadId());
        g_menu_dblclk_hook = hook;
    }
    TPMPARAMS params = {};
    params.cbSize = sizeof(params);
    params.rcExclude = anchor;
    UINT command = atScreenPoint != nullptr
        ? TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, atScreenPoint->x, atScreenPoint->y, window_, nullptr)
        : TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL,
            anchor.left, anchor.bottom, window_, &params);
    if (hook != nullptr) { UnhookWindowsHookEx(hook); g_menu_dblclk_hook = nullptr; }
    if (g_menu_dblclk_close) { g_menu_dblclk_close = false; PostMessageW(window_, WM_SYSCOMMAND, SC_CLOSE, 0); return; }
    if (command != 0) SendMessageW(window_, WM_SYSCOMMAND, command, 0);
}

RECT MainWindow::system_menu_anchor() const
{
    int s = 0;
    if (borderless_ && style_ == BorderlessStyle::IntegratedHeader) s = 1;
    else if (borderless_ && style_ == BorderlessStyle::AutoHideOverlay) s = 2;
    RECT r = sys_button_rect_[s];
    if (r.right <= r.left) r = { 0, 0, 1, strip_rect_.bottom };
    MapWindowPoints(window_, nullptr, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

int MainWindow::resize_hit(POINT p) const
{
    RECT c;
    GetClientRect(window_, &c);
    int edge = std::max(4, ctx_.px(6));
    bool left = p.x >= 0 && p.x < edge;
    bool right = p.x < c.right && p.x >= c.right - edge;
    bool top = p.y >= 0 && p.y < edge;
    bool bottom = p.y < c.bottom && p.y >= c.bottom - edge;
    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (bottom && right) return HTBOTTOMRIGHT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
    return 0;
}

LRESULT MainWindow::hit_test(LPARAM lParam)
{
    POINT p = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
    ScreenToClient(window_, &p);
    if (!IsZoomed(window_)) {
        int hit = resize_hit(p);
        if (hit != 0) return hit;
    }
    bool dragZone = false;
    if (strip_style()) dragZone = PtInRect(&strip_rect_, p) != FALSE;
    else if (style_ == BorderlessStyle::IntegratedHeader) {
        RECT zone = file_row_rect_;
        zone.left = 0;
        zone.right = INT_MAX / 2;
        dragZone = PtInRect(&zone, p) != FALSE;
    }
    return dragZone ? HTCAPTION : HTCLIENT;
}

// ------------------------------------------------------------------ small windows

int MainWindow::help_topic_for_focus()
{
    HWND focus = GetFocus();
    auto among = [&](std::initializer_list<HWND> list) {
        for (HWND h : list) if (h == focus) return true;
        return false;
    };
    if (focus == analysis_) return static_cast<int>(app::HelpTopic::Analysis);
    if (among({ queue_check_, queue_value_, overflow_ })) return static_cast<int>(app::HelpTopic::QueueAndOverflow);
    if (among({ open_, output_, direct_, kdmapi_ })) return static_cast<int>(app::HelpTopic::FileAndOutput);
    if (among({ rate_, processing_value_, din_, slider_ })) return static_cast<int>(app::HelpTopic::RateModel);
    if (among({ timeline_, play_, stop_, back5_, forward5_, reset_, tempo_value_ })) return static_cast<int>(app::HelpTopic::Playback);
    if (focus == stats_) return static_cast<int>(app::HelpTopic::Statistics);
    return static_cast<int>(app::HelpTopic::Overview);
}

void MainWindow::show_help(int topic) 
{
    const HWND before = help_window_;
    help_window_ = show_help_window(window_, ctx_, help_window_, topic);
    if (before && before != help_window_) win32::tool_form_keyboard(before, false);
    if (help_window_ && before != help_window_) win32::tool_form_keyboard(help_window_, true);   // Tab, Enter and Esc in Help
}

void MainWindow::show_about() { show_about_dialog(window_, ctx_); }

void MainWindow::custom_speed_window()
{
    int64_t value = 0;
    if (show_speed_window_dialog(window_, ctx_, controller_->effective_speed_window(), value)) {
        controller_->set_effective_speed_window(value);
        after_action();
    }
}

void MainWindow::show_speed_menu(POINT screen)
{
    HMENU menu = CreatePopupMenu();
    struct Item { const wchar_t* text; int64_t us; };
    const Item items[5] = { { L"Instantaneous", 0 }, { L"100 ms", 100000 }, { L"250 ms", 250000 }, { L"500 ms", 500000 }, { L"1.5 s", 1500000 } };
    int64_t current = controller_->effective_speed_window();
    for (int i = 0; i < 5; ++i)
        AppendMenuW(menu, MF_STRING | (items[i].us == current ? MF_CHECKED : 0), 100 + i, items[i].text);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    bool isCustom = true;   // a window that is not one of the five is marked as the custom one
    for (int i = 0; i < 5; ++i) if (items[i].us == current) isCustom = false;
    if (isCustom) AppendMenuW(menu, MF_STRING | MF_CHECKED, 200, W("Custom (" + last_view_.statistics.speed_window_description + ")...").c_str());
    else AppendMenuW(menu, MF_STRING, 200, L"Custom...");
    int command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, window_, nullptr);
    DestroyMenu(menu);
    if (command >= 100 && command < 105) {
        controller_->set_effective_speed_window(items[command - 100].us);
        after_action();
    }
    else if (command == 200) custom_speed_window();
}

void MainWindow::open_analysis()
{
    if (!controller_->has_song()) return;
    reap_companions();
    std::unique_ptr<CompanionWindow> window = create_analysis_window(host_);
    if (window) analysis_windows_.push_back(std::move(window));
    after_action();
}

bool MainWindow::stay_inactive() const
{
    return launched_inactive_ && window_ && GetForegroundWindow() != window_ && GetActiveWindow() != window_;
}

void MainWindow::open_channels()
{
    reap_companions();
    if (channels_window_ && IsWindow(channels_window_->hwnd())) {
        if (stay_inactive()) return;   // a no-activate test launch with nobody working in it: no raise, no focus
        if (IsIconic(channels_window_->hwnd())) ::midibn::back::show(channels_window_->hwnd(), SW_RESTORE);
        ::midibn::back::bring_to_front(channels_window_->hwnd());
        return;
    }
    g_channels_window_show_command = stay_inactive() ? SW_SHOWNOACTIVATE : SW_SHOW;
    channels_window_ = create_channels_window(host_);
    after_action();
}

void MainWindow::open_routing()
{
    if (!controller_->track_routing_available()) return;
    show_track_routing_dialog(host_);
    after_action();
}

void MainWindow::reap_companions()
{
    for (size_t i = analysis_windows_.size(); i > 0; --i)
        if (!analysis_windows_[i - 1] || !IsWindow(analysis_windows_[i - 1]->hwnd())) analysis_windows_.erase(analysis_windows_.begin() + static_cast<long>(i - 1));
    if (channels_window_ && !IsWindow(channels_window_->hwnd())) channels_window_.reset();
}

// project decision of 12-04 to the 16 ms version of "Let other programs run while playback is behind"): applies
// the option in the form the current output needs (win32_timing.h): a built-in synth or KDMAPI (OmniMIDI) renders on Normal-priority
// threads inside this process and keeps the pre-12-04 form; every other output gets the 16 ms form. Called at start, when the
// option is switched (force) and from every live update (re-applied only when the option or the kind of output changed).
void MainWindow::apply_few_cpu_option(bool force)
{
    const bool inProcess = win32::SynthUi::get().button_width() > 0 || controller_->kdmapi_checked();   // the tick read directly, not by rebuilding the view; button shown = a synth entry is selected
    bool want = few_cpu_yield_;
#ifdef MIDIBN_WIN98_BUILD
    // Trial 6 (11-23, "If I remove the checkmark from "Let other programs run while playback is behind" Sonivox stops making sound"):
    // on Windows 98 the built-in synth's sound reaches the card through 98's own wave path, which runs at normal priority; playback at
    // Above Normal that is behind never lets it run. The 98 build therefore keeps yielding while the built-in synth is the output,
    // whatever the menu says.
    want = want || win32::SynthUi::get().button_width() > 0;
#endif
    const int state = (want ? 1 : 0) | (inProcess ? 2 : 0);
    if (!force && state == few_cpu_applied_) return;
    few_cpu_applied_ = state;
    midibn::win32::set_few_cpu_option_in_process_synth(inProcess);
    controller_->engine().set_behind_yield_check_every(midibn::win32::few_cpu_option_check_every());
    controller_->engine().set_behind_yield_microseconds(want ? midibn::win32::few_cpu_option_yield_microseconds() : 0);
    midibn::win32::set_few_cpu_option_normal_priority(want);
}

void MainWindow::refresh_companions(int synth_half)
{
    reap_companions();
#ifdef MIDIBN_WIN98_BUILD
    apply_few_cpu_option(false);   // 98: also where the option is not offered (the built-in synth's forced yield)
#else
    if (few_cpu_applied_ >= 0) apply_few_cpu_option(false);   // only where the option is offered (applied at start)
#endif
    for (size_t i = 0; i < analysis_windows_.size(); ++i) analysis_windows_[i]->on_refresh();
    if (channels_window_) channels_window_->on_refresh();
    if (output_paced_window_) output_paced_window_->refresh();   // the menu tick and the window's tick agree
    // (018 design, item E): the Sonivox page is refreshed here, inside the live update, so it runs at the screen's rate,
    // follows every adaptive step, and its cost is measured as update cost (it had its own fixed 10-per-second timer).
    win32::SynthUi::get().live_refresh(synth_half);
    // the other live pages (the FM window, the MIDI In window) are drawn here too, for the same reasons (live_pages.h).
    win32::LivePages::instance().main_update(synth_half);
}

void MainWindow::close_companions()
{
    for (size_t i = 0; i < analysis_windows_.size(); ++i) analysis_windows_[i]->close();
    if (channels_window_) channels_window_->close();
    analysis_windows_.clear();
    channels_window_.reset();
}

// ------------------------------------------------------------------ closing while a synthesizer finishes
// project decision of 12-11. The controller's shutdown()
// (Stop's final reset, then the output closes: SnappySynth 6-9 s) runs on its own thread; this window keeps answering, grays its
// controls once the close has taken longer than kClosingShowMilliseconds, and closes when the thread posts WM_MIDIBN_CLOSED.
// Until then nothing here calls the controller (closing_filter, pre_translate, set_synth_forms_frozen).

std::wstring MainWindow::closing_synth_name() const
{
    const std::string output = controller_->closing_output_name();
    if (output == "KDMAPI" && !kdmapi_found_.empty()) {   // the provider's own product name (SnappySynth, OmniMIDI, ...)
        size_t current = 0;
        for (size_t i = 0; i < kdmapi_found_.size(); ++i)
            if (!kdmapi_choice_.empty() && _stricmp(kdmapi_found_[i].path.c_str(), kdmapi_choice_.c_str()) == 0) current = i;
        std::string name = kdmapi_found_[current].description;   // "<product>, <place>"
        const size_t cut = name.rfind(", ");
        if (cut != std::string::npos) name = name.substr(0, cut);
        if (!name.empty()) return W(name);
    }
    return output.empty() ? std::wstring(L"the synthesizer") : W(output);
}

void MainWindow::begin_close()
{
    if (closing_) return;   // a second close while the first waits: nothing more
    if (report_text_.empty()) report_text_ = compute_report();
    close_companions();
    closing_text_ = L"Closing: waiting for " + closing_synth_name() + L" to finish\x2026";
    closing_ = true;
    closing_shown_ = false;
    win32::set_synth_forms_frozen(true);
    HWND window = window_;
    if (!controller_->begin_shutdown([window] { PostMessageW(window, WM_MIDIBN_CLOSED, 0, 0); })) {
        show_closing_state();   // no thread could be started: the close waits here, as it did before
        UpdateWindow(window_);
        finish_close(controller_->shutdown());
        return;
    }
    SetTimer(window_, kTimerClosingShow, kClosingShowMilliseconds, nullptr);
}

namespace {
struct ClosingDisable {
    HWND keep_a, keep_b, main;
    std::vector<HWND>* disabled;
};
BOOL CALLBACK closing_disable_child(HWND child, LPARAM data)
{
    ClosingDisable& d = *reinterpret_cast<ClosingDisable*>(data);
    if (child != d.keep_a && child != d.keep_b && IsWindowEnabled(child)) { EnableWindow(child, FALSE); d.disabled->push_back(child); }
    return TRUE;
}
BOOL CALLBACK closing_disable_top(HWND top, LPARAM data)
{
    // the player's other windows (synth pages, MIDI In, ...): grayed too, so nothing in them reaches the closing player
    ClosingDisable& d = *reinterpret_cast<ClosingDisable*>(data);
    wchar_t cls[64] = {};
    GetClassNameW(top, cls, 63);
    if (top != d.main && IsWindowVisible(top) && IsWindowEnabled(top) && _wcsicmp(cls, TOOLTIPS_CLASSW) != 0) {
        EnableWindow(top, FALSE);
        d.disabled->push_back(top);
    }
    return TRUE;
}
} // namespace

void MainWindow::show_closing_state()
{
    if (!closing_ || closing_shown_) return;
    closing_shown_ = true;
    ClosingDisable d = { file_label_, state_, window_, &closing_disabled_ };
    EnumChildWindows(window_, closing_disable_child, reinterpret_cast<LPARAM>(&d));
    EnumThreadWindows(GetCurrentThreadId(), closing_disable_top, reinterpret_cast<LPARAM>(&d));
    // the file name's line says what the close waits for; the state word reads "Closing"
    if (file_label_) SetWindowTextW(file_label_, closing_text_.c_str());
    if (state_) SetWindowTextW(state_, L"Closing");
}

void MainWindow::finish_close(bool closed)
{
    KillTimer(window_, kTimerClosingShow);
    if (!closed) {   // the output is still stopping (a message says so): the window stays and works again
        for (size_t i = closing_disabled_.size(); i-- > 0;)
            if (IsWindow(closing_disabled_[i])) EnableWindow(closing_disabled_[i], TRUE);
        closing_disabled_.clear();
        closing_ = false;
        closing_shown_ = false;
        win32::set_synth_forms_frozen(false);
        apply_view(true);
        show_pending_messages();
        return;
    }
    DestroyWindow(window_);
    // a MIDI driver did not return from closing its device (OmniMIDI can deadlock while it unloads its
    // synthesizer, holding Windows' loader lock). A normal exit would wait for that lock forever, so the process ends
    // here (settings are saved when they change; the window is already gone). Exit code 2 tells test tools.
    if (win32::WinMmMidiOutput::driver_close_stuck()) TerminateProcess(GetCurrentProcess(), 2);
}

bool MainWindow::closing_filter(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
{
    result = 0;
    if (message == DisplayPacer::message()) {   // no live update while closing
        DisplayPacer::instance().finished(static_cast<int>(wParam));
        return true;
    }
    switch (message) {
    case WM_CLOSE:   // a second close while the first waits: nothing more
        return true;
    case WM_TIMER:
        if (wParam == kTimerClosingShow) {
            KillTimer(window_, kTimerClosingShow);
            show_closing_state();
        }
        return true;   // the live update, device, sound and test timers: nothing while closing
    case WM_SYSCOMMAND: {
        // moving, sizing, minimising and restoring still work; the player's own menu entries do nothing
        const UINT command = static_cast<UINT>(wParam) & 0xFFF0;
        if (command == SC_MOVE || command == SC_SIZE || command == SC_MINIMIZE || command == SC_MAXIMIZE || command == SC_RESTORE)
            result = DefWindowProcW(window_, message, wParam, lParam);
        return true;
    }
    case WM_DROPFILES:
        DragFinish(reinterpret_cast<HDROP>(wParam));
        return true;
    case WM_COMMAND:
    case WM_HSCROLL:
    case WM_VSCROLL:
    case WM_DEVICECHANGE:
    case WM_CONTEXTMENU:
    case WM_NCRBUTTONUP:
    case WM_INITMENUPOPUP:
    case WM_MIDIBN_WAKE:
    case WM_MIDIBN_FIELD:
    case WM_MIDIBN_SEEK:
    case WM_MIDIBN_DRAGGING:
    case WM_MIDIBN_SPEEDMENU:
    case WM_MIDIBN_HELP:
    case WM_MIDIBN_COMBO_APPLY:   // it reads the player and would write over the closing text (a refused close applies the view itself)
    case WM_MIDIBN_SYNTH_SAVED:
        return true;
    case WM_NOTIFY:          // tooltips read the player
    case WM_ACTIVATEAPP:     // the KDMAPI provider list is not read again
        result = DefWindowProcW(window_, message, wParam, lParam);
        return true;
    }
    return false;
}

void MainWindow::take_screenshot(const std::wstring& path)
{
    RECT r;
    GetClientRect(window_, &r);
    int w = r.right, h = r.bottom;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    // Render the client area from the window's own paint code (never the screen): the window's
    // background first, then every visible child from the bottom of the z-order up.
    SendMessageW(window_, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    for (HWND child = GetWindow(GetWindow(window_, GW_CHILD), GW_HWNDLAST); child; child = GetWindow(child, GW_HWNDPREV)) {
        if (!own_visible(child)) continue;
        RECT cr;
        GetWindowRect(child, &cr);
        POINT origin = { cr.left, cr.top };
        ScreenToClient(window_, &origin);
        SetViewportOrgEx(dc, origin.x, origin.y, nullptr);
        SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
        SetViewportOrgEx(dc, 0, 0, nullptr);
    }
    if (options_.show_menu_hit && borderless_ && caption_[0][0] != nullptr) {
        // test switch --show-hit-rects: every pixel of the strip where a click reaches the window-menu button
        // (the topmost child at that point, as ChildWindowFromPointEx finds it) is tinted red; the statistics window's
        // rectangle is outlined in blue. A text file next to the picture gives the rectangles.
        unsigned int* px32 = static_cast<unsigned int*>(bits);
        int hitCount = 0;
        const int bandH = std::min(h, std::max<int>(strip_rect_.bottom, 1));
        for (int yy = 0; yy < bandH; ++yy)
            for (int xx = 0; xx < w; ++xx) {
                POINT pt = { xx, yy };
#ifdef MIDIBN_WIN98_BUILD
                // ChildWindowFromPointEx is not on the proven Windows 95 import list (check-package-9x, 12-17); the same search by
                // hand: the first visible child in z-order whose rectangle holds the point (what CWP_SKIPINVISIBLE does).
                HWND topChild = nullptr;
                for (HWND c = GetWindow(window_, GW_CHILD); c != nullptr && topChild == nullptr; c = GetWindow(c, GW_HWNDNEXT)) {
                    if (!IsWindowVisible(c)) continue;
                    RECT cr = {};
                    GetWindowRect(c, &cr);
                    MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&cr), 2);
                    if (PtInRect(&cr, pt)) topChild = c;
                }
                if (topChild != caption_[0][0]) continue;
#else
                if (ChildWindowFromPointEx(window_, pt, CWP_SKIPINVISIBLE) != caption_[0][0]) continue;
#endif
                POINT sp = pt;
                ClientToScreen(window_, &sp);   // the button answers HTTRANSPARENT where the edge band used to take its pixels
                if (static_cast<int>(SendMessageW(caption_[0][0], WM_NCHITTEST, 0, MAKELPARAM(sp.x, sp.y))) == HTTRANSPARENT) continue;
                ++hitCount;
                unsigned int c = px32[yy * w + xx];
                const unsigned int rr = (((c >> 16) & 0xFF) + 255) / 2, gg = ((c >> 8) & 0xFF) / 2, bb = (c & 0xFF) / 2;
                px32[yy * w + xx] = (rr << 16) | (gg << 8) | bb;
            }
        RECT mb = {}, sb = {};
        GetWindowRect(caption_[0][0], &mb);
        MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&mb), 2);
        if (stats_ != nullptr && IsWindowVisible(stats_)) {
            GetWindowRect(stats_, &sb);
            MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&sb), 2);
            for (int xx = std::max<int>(0, sb.left); xx < std::min<int>(w, sb.right); ++xx)
                for (int yy : { sb.top, sb.bottom - 1 }) if (yy >= 0 && yy < h) px32[yy * w + xx] = 0x000000FF;
            for (int yy = std::max<int>(0, sb.top); yy < std::min<int>(h, sb.bottom); ++yy)
                for (int xx : { sb.left, sb.right - 1 }) if (xx >= 0 && xx < w) px32[yy * w + xx] = 0x000000FF;
        }
        char text[400];
        std::snprintf(text, sizeof(text), "scale %d%%\r\nmenu button window %ld,%ld,%ld,%ld (%ld x %ld)\r\nclick area pixels (red) %d\r\nstatistics window %ld,%ld,%ld,%ld\r\n",
            ctx_.scale_percent(), mb.left, mb.top, mb.right, mb.bottom, mb.right - mb.left, mb.bottom - mb.top, hitCount, sb.left, sb.top, sb.right, sb.bottom);
        HANDLE log = CreateFileW((path + L".txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log != INVALID_HANDLE_VALUE) { DWORD n; WriteFile(log, text, static_cast<DWORD>(std::strlen(text)), &n, nullptr); CloseHandle(log); }
    }
    BITMAPFILEHEADER header = {};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + w * h * 4;
    BITMAPINFOHEADER bih = info.bmiHeader;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(file, &header, sizeof(header), &written, nullptr);
        WriteFile(file, &bih, sizeof(bih), &written, nullptr);
        WriteFile(file, bits, w * h * 4, &written, nullptr);
        CloseHandle(file);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

bool MainWindow::pre_translate(MSG* message)
{
    if (message->message == WM_KEYDOWN || message->message == WM_LBUTTONDOWN) focus_was_used();
    // while closing, keys do nothing (no shortcut reaches the player while its outputs close)
    if (closing_ && message->message >= WM_KEYFIRST && message->message <= WM_KEYLAST) return true;
    if (message->message == WM_KEYDOWN && message->wParam == VK_F1) {
        HWND root = GetAncestor(message->hwnd, GA_ROOT);
        if (root == window_) {
            show_help(help_topic_for_focus());
            return true;
        }
        // F1 inside the companion windows opens the topic that covers them (v1 had F1 in the main window only).
        // Help and About themselves are left alone.
        if (root && root != help_window_) {
            for (const auto& w : analysis_windows_)
                if (w && w->hwnd() == root) { show_help(static_cast<int>(app::HelpTopic::Analysis)); return true; }
            if (channels_window_ && channels_window_->hwnd() == root) { show_help(static_cast<int>(app::HelpTopic::Channels)); return true; }
        }
    }
    // Tab goes from the Channels table to the buttons beside it and back, and Enter presses one (the table keeps its keys)
    if (message->message == WM_KEYDOWN && (message->wParam == VK_TAB || message->wParam == VK_RETURN) && channels_window_ && channels_window_->hwnd()
        && GetParent(message->hwnd) == channels_window_->hwnd()) {
        const bool button = (SendMessageW(message->hwnd, WM_GETDLGCODE, 0, 0) & DLGC_BUTTON) != 0;
        if ((message->wParam == VK_TAB || button) && IsDialogMessageW(channels_window_->hwnd(), message)) return true;
    }
    if (message->message == WM_SYSKEYDOWN && message->wParam == VK_SPACE && borderless_ && GetAncestor(message->hwnd, GA_ROOT) == window_) {
        show_system_menu_for_chrome();
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ the window procedure

LRESULT MainWindow::handle(UINT message, WPARAM wParam, LPARAM lParam)
{
    if (closing_) {
        LRESULT result = 0;
        if (closing_filter(message, wParam, lParam, result)) return result;
    }
    if (message == DisplayPacer::message()) {
        // One display-paced live update. A message posted just before the subscription ended is ignored.
        if (timer_running_ && static_cast<int>(wParam) == refresh_token_ && refresh_token_ != 0) refresh_tick();
        DisplayPacer::instance().finished(static_cast<int>(wParam));
        return 0;
    }
    switch (message) {
    case WM_MIDIBN_HELP:   // posted by the Track routing editor's own message loop when F1 is pressed there
        show_help(static_cast<int>(wParam));
        return 0;
    case WM_MIDIBN_ACCESSIBLE_NAMES:
        flush_accessible_names();
        return 0;
    case WM_CREATE:
        controller_culture_ = system_number_culture();
        build_controls();
        build_system_menu();
        DragAcceptFiles(window_, TRUE);
        return 0;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            relayout();
            update_caption_glyphs();
        }
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* info = reinterpret_cast<MINMAXINFO*>(lParam);
        RECT window, client;
        GetWindowRect(window_, &window);
        GetClientRect(window_, &client);
        // while it comes back from the taskbar the window still has the minimized size, with nothing inside: all of it counted
        // as frame, and a window of the smallest width came back 144 pixels wider.
        int ncW = client.right > 0 ? (window.right - window.left) - client.right : frame_width();
        // in the standard view the window may be dragged down to the compact view's need (the
        // layout switches to compact below the standard view's need), not only to the standard view's own
        info->ptMinTrackSize.x = std::max(ctx_.px(416), compact_ ? min_client_width_ : compact_min_width_) + std::max(0, ncW);
        if (required_outer_height_ > 0) {
            info->ptMinTrackSize.y = required_outer_height_;
            info->ptMaxTrackSize.y = required_outer_height_;
            info->ptMaxSize.y = required_outer_height_;
        }
        info->ptMaxTrackSize.x = 10000;
        if (borderless_ || required_outer_height_ > 0) {
            // Windows rescales ptMaxSize to the window's own monitor only while it is left at least as
            // large as the primary monitor. Once the height is fixed above, the width must come from the window's own
            // monitor here, or a framed window maximized on a smaller second monitor kept the primary monitor's width
            // (3856 pixels on the 1920-pixel Internal Display) and ran off the screen's right edge.
            HMONITOR monitor = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi = { sizeof(mi) };
            if (GetMonitorInfoW(monitor, &mi)) {
                const LONG frameX = borderless_ ? 0 : std::max(0L, -info->ptMaxPosition.x);   // Windows' default: minus the frame width
                const LONG frameY = borderless_ ? 0 : std::max(0L, -info->ptMaxPosition.y);
                info->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left - frameX;
                info->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top - frameY;
                info->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left + 2 * frameX;
            }
        }
        return 0;
    }
    case WM_NCCALCSIZE:
        if (borderless_) return 0;   // the whole window is client area; resizing is by hit-testing
        break;
    case WM_NCHITTEST:
        if (borderless_) return hit_test(lParam);
        break;
    case WM_NCRBUTTONUP:   // (project decision of 12-05): right-click anywhere on the title bar (the drag zone) opens the system menu at the cursor
        if (borderless_ && title_bar_right_click_opens_system_menu(wParam)) {
            POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            show_system_menu_for_chrome(nullptr, &pt);
            return 0;
        }
        break;
    case WM_ACTIVATE:   // (FocusKeeper)
        if (LOWORD(wParam) == WA_INACTIVE) focus_keeper_.leaving(window_);
        break;
    case WM_SETFOCUS:
        if (focus_keeper_.back(window_)) return 0;
        break;
    case WM_CONTEXTMENU: {
        // The Menu key or Shift+F10 (lParam -1): the menu that a right click on Effective speed opens, so that it is there without a mouse
        RECT r;
        if (lParam != -1 || !show_statistics_ || !stats_ || !GetWindowRect(stats_, &r)) break;
        show_speed_menu(POINT{ r.left + ctx_.px(20), r.top + ctx_.px(20) });
        return 0;
    }
    case WM_ACTIVATEAPP:   // a provider may have been installed or removed meanwhile
        if (wParam) refresh_kdmapi_providers();
        break;
    case WM_NCACTIVATE:
        if (borderless_) {
            // the Retro title bar shows the active and inactive caption colours as Windows does.
            if (caption_active_ != (wParam != FALSE)) {
                caption_active_ = wParam != FALSE;
                if (style_ == BorderlessStyle::RetroTitleBar) {
                    apply_chrome_visibility_colours();
                    InvalidateRect(window_, &strip_rect_, FALSE);
                }
            }
            return TRUE;
        }
        break;
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        // the strip follows the system title bar's size and colours (theme switched, metrics changed)
        if (borderless_ && strip_style()) {
            apply_chrome_visibility_colours();
            relayout();
            InvalidateRect(window_, nullptr, FALSE);
        }
        break;
    case WM_ERASEBKGND:
        break;
    case WM_PAINT:
    case WM_PRINTCLIENT: {
        PAINTSTRUCT ps;
        HDC dc = message == WM_PAINT ? BeginPaint(window_, &ps) : reinterpret_cast<HDC>(wParam);
        RECT client;
        GetClientRect(window_, &client);
        FillRect(dc, &client, reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1));
        if (borderless_ && strip_style() && strip_rect_.bottom > 0) paint_strip(dc);
        if (message == WM_PAINT) EndPaint(window_, &ps);
        return 0;
    }
    case WM_SETCURSOR:
        break;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HWND control = reinterpret_cast<HWND>(lParam);
        if (control == queue_value_ || control == processing_value_ || control == tempo_value_) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            bool enabled = IsWindowEnabled(control) != FALSE;
            SetTextColor(dc, enabled ? GetSysColor(COLOR_WINDOWTEXT) : ctx_.disabled_text_color());
            SetBkColor(dc, scrub_field_back_color(enabled));
            return reinterpret_cast<LRESULT>(scrub_field_back_brush(enabled));
        }
        // Group frames, check boxes and other static-looking controls ask their parent for a background. A plain
        // window's default answer is white, which showed as white gaps between controls inside every group frame
        // (seen by the user on screen). Answer with the window's own face colour, as a dialog does.
        if (message == WM_CTLCOLOREDIT) break;
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_MEASUREITEM:
        if (rate_popup_measure(reinterpret_cast<MEASUREITEMSTRUCT*>(lParam), &ctx_)) return TRUE;
        break;
    case WM_DRAWITEM:
        if (rate_popup_draw(reinterpret_cast<DRAWITEMSTRUCT*>(lParam), &ctx_)) return TRUE;
        break;
    case WM_NOTIFY: {
        NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
        if (tooltips_.handle_notify(header, [this](HWND control) { return tooltip_for(control); })) return 0;
        break;
    }
    case WM_INITMENUPOPUP:
        if (HIWORD(lParam)) update_system_menu_states();
        break;
    case WM_MENUSELECT:
        song_menu_selected(wParam, reinterpret_cast<HMENU>(lParam));
        break;
    case WM_TIMER:
        if (wParam == kTimerRefresh) refresh_tick();
        else if (wParam == kTimerSongTip) show_song_tip();
        else if (wParam == kTimerSoundLost) {   // while playing, the refresh tick does this too
            if (view_valid_ && sound_lost_shown_ != midibn::synths::SinkReopener::any_lost()) show_live_input_text(last_view_.live_input_text);
        }
        else if (wParam == kTimerDeviceList) {
            // the output list follows plugging and unplugging by itself; the second look catches a device WinMM lists late
            if (device_list_round_ == 0) { device_list_round_ = 1; SetTimer(window_, kTimerDeviceList, 1500, nullptr); }
            else { device_list_round_ = 0; KillTimer(window_, kTimerDeviceList); }
            if (controller_) { controller_->devices_changed(); apply_view(false); }
        }
        else if (wParam == kTimerDoneClose) {   // everything has played (Completed) and the last notes have faded
            KillTimer(window_, kTimerDoneClose);
            if (synth_still_playing()) { done_close_waited_ = true; SetTimer(window_, kTimerDoneClose, 250, nullptr); return 0; }   // P21-9XLOOK
            if (done_close_waited_) { done_close_waited_ = false; SetTimer(window_, kTimerDoneClose, static_cast<UINT>(options_.close_when_done_ms), nullptr); return 0; }   // the last notes fade
            if (!close_reason_) set_close_reason("closed after Completed");
            PostMessageW(window_, WM_CLOSE, 0, 0);
        }
        else if (wParam == kTimerAutoClose) {
            KillTimer(window_, kTimerAutoClose);
            if (!close_reason_) set_close_reason("closed at the safety limit");   //
            PostMessageW(window_, WM_CLOSE, 0, 0);
        }
        else if (wParam == kTimerOverlay) update_overlay_visibility();
        else if (wParam == kTimerNotice) {
            KillTimer(window_, kTimerNotice);
            controller_->refresh();
            apply_view(false);
        }
        else if (wParam == kTimerSysMenuShot) {
            // test pictures. The window menu opens as Alt+Space opens it (borderless: under the window-menu
            // button; normal frame: Windows' own menu); the grab timer runs inside the menu's loop.
            KillTimer(window_, kTimerSysMenuShot);
            if (!options_.shot_kind.empty()) {   // pictures: the grab timer runs first because most of these are modal
                SetTimer(window_, kTimerSysMenuGrab, 2500, nullptr);
                const std::wstring& k = options_.shot_kind;
                if (k == L"analysis") open_analysis();
                else if (k == L"routing") open_routing();
                else if (k == L"paced") open_output_paced_window();
                else if (k == L"timer") open_timer_mode_window();   //
                else if (k == L"about") show_about();
                else if (k == L"speed") custom_speed_window();
                else if (k == L"midiin") open_midi_in_window();   //
                else if (k.size() == 3 && k[0] == L'f' && k[1] == L'm') win32::SynthUi::get().show_fm_page_on_tab(k[2] - L'0');   // fm0..fm4
                else if (k == L"kdmapi") {   // two stand-in providers (the real list needs two installed)
                    std::vector<win32ui::ProviderChoiceItem> items(2);
                    items[0].description = "Example KDMAPI synth 1";
                    items[0].path = "C:\\Windows\\System32\\Synth1\\Synth1.dll";
                    items[1].description = "Example KDMAPI synth 2";
                    items[1].path = "C:\\Program Files\\Synthesizer\\Synthesizer.dll";
                    win32ui::show_kdmapi_provider_dialog(window_, items, 0, ctx_.scale_percent());
                }
                // "largefile": nothing to open here; the picture run passes --force-large-warning-32 and a song, so the dialog opens by itself
                return 0;
            }
            if (!options_.channels_shot_file.empty() && options_.shot_sonivox) {   // pictures
                win32::SynthUi::get().show_sonivox_page();
                if (HWND page = win32::SynthUi::page_window()) {
                    // test pictures: beside the player (not over it) when that still lies on the player's screen,
                    // so the screen copy shows only the Sonivox window
                    RECT mr, pr;
                    GetWindowRect(window_, &mr);
                    GetWindowRect(page, &pr);
                    MONITORINFO mi = { sizeof(mi) };
                    GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &mi);
                    const bool beside = mr.right + 8 + (pr.right - pr.left) <= mi.rcWork.right;
                    // otherwise (150 % and 200 %) at the screen's top left with the player hidden; it was left where it
                    // opened, under the player (150 %) or off the screen (200 %: no picture)
                    SetWindowPos(page, HWND_TOPMOST, beside ? mr.right + 8 : mi.rcWork.left, beside ? mr.top : mi.rcWork.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                    if (!beside) ShowWindow(window_, SW_HIDE);
                }
                SetTimer(window_, kTimerSysMenuGrab, 1500, nullptr);
                return 0;
            }
            if (!options_.channels_shot_file.empty()) {
                open_channels();
                // test pictures only: above other programs' windows on the same screen (the picture is a screen copy)
                if (channels_window_ && IsWindow(channels_window_->hwnd()))
                    SetWindowPos(channels_window_->hwnd(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                SetTimer(window_, kTimerSysMenuGrab, 1500, nullptr);
                return 0;
            }
            if (options_.sysmenu_shot_maximized && !IsZoomed(window_)) {
                ShowWindow(window_, SW_MAXIMIZE);
                SetTimer(window_, kTimerSysMenuShot, 700, nullptr);
                return 0;
            }
            // test pictures only: above other programs' windows that may sit on the same screen (the picture is a screen copy)
            SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            ::midibn::back::bring_to_front(window_);   // the screen-copy modes stay in the back (stay_in_back.h)
            sysmenu_key_index_ = 0;
            SetTimer(window_, kTimerSysMenuKeys, 400, nullptr);
            if (borderless_) show_system_menu_for_chrome();
            else SendMessageW(window_, WM_SYSCOMMAND, SC_KEYMENU, L' ');
        }
        else if (wParam == kTimerSysMenuKeys) {
            if (sysmenu_key_index_ < options_.sysmenu_shot_keys.size()) {
                const wchar_t k = options_.sysmenu_shot_keys[sysmenu_key_index_++];
                const WPARAM vk = k == L'R' ? VK_RIGHT : k == L'U' ? VK_UP : VK_DOWN;
                PostMessageW(window_, WM_KEYDOWN, vk, 1);
                PostMessageW(window_, WM_KEYUP, vk, 0xC0000001);
                return 0;
            }
            KillTimer(window_, kTimerSysMenuKeys);
            SetTimer(window_, kTimerSysMenuGrab, 400, nullptr);
        }
        else if (wParam == kTimerSysMenuGrab) {
            KillTimer(window_, kTimerSysMenuGrab);
            RECT r;
            if (!options_.shot_kind.empty()) {   // pictures: the one other visible window of this program
                // Windows 9x port: a CALLBACK (stdcall) static function, not a lambda (gcc for i386 cannot convert a lambda to WNDENUMPROC)
                struct Find {
                    HWND self; HWND found;
                    static BOOL CALLBACK each(HWND h, LPARAM p) {
                        Find* f = reinterpret_cast<Find*>(p);
                        wchar_t cls[64] = {};
                        GetClassNameW(h, cls, 64);
                        if (h != f->self && IsWindowVisible(h) && cls[0] != L'#' && wcsstr(cls, L"tooltips") == nullptr) f->found = h;
                        return TRUE;
                    }
                } f = { window_, nullptr };
                EnumThreadWindows(GetCurrentThreadId(), &Find::each, reinterpret_cast<LPARAM>(&f));
                if (f.found) {
                    SetWindowPos(f.found, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    if (GetWindow(f.found, GW_OWNER) == window_) ShowWindow(window_, SW_HIDE);   // the screen copy shows only the dialog
                    ::midibn::back::bring_to_front(f.found);   //
                    RedrawWindow(f.found, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
                    GdiFlush();
                    Sleep(300);
                    GetWindowRect(f.found, &r);
                    HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi = {};
                    mi.cbSize = sizeof(mi);
                    // test pictures only: a window that runs off its screen (the FM window on a 640x480 95/98 screen) is moved
                    // to the screen's top-left corner first, so it is still pictured whole
                    if (mon && GetMonitorInfoW(mon, &mi) && (r.right > mi.rcMonitor.right || r.bottom > mi.rcMonitor.bottom)
                        && r.right - r.left <= mi.rcMonitor.right - mi.rcMonitor.left && r.bottom - r.top <= mi.rcMonitor.bottom - mi.rcMonitor.top) {
                        SetWindowPos(f.found, nullptr, mi.rcMonitor.left, mi.rcMonitor.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                        RedrawWindow(f.found, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
                        GdiFlush();
                        Sleep(300);
                        GetWindowRect(f.found, &r);
                    }
                    if (mon && GetMonitorInfoW(mon, &mi) && r.left >= mi.rcMonitor.left && r.right <= mi.rcMonitor.right && r.top >= mi.rcMonitor.top && r.bottom <= mi.rcMonitor.bottom)
                        save_screen_bmp(r, options_.channels_shot_file);
                    if (options_.shot_sonivox_hold) return 0;   // test: --sonivox-hold keeps a --window-shot window open too (--auto-close-ms ends the run)
                    SendMessageW(f.found, WM_CLOSE, 0, 0);   // a modal dialog is closed before the player is
                }
                PostMessageW(window_, WM_CLOSE, 0, 0);
                return 0;
            }
            if (!options_.channels_shot_file.empty()) {
                HWND shot = options_.shot_sonivox ? win32::SynthUi::page_window()
                          : channels_window_ && IsWindow(channels_window_->hwnd()) ? channels_window_->hwnd() : nullptr;
                if (shot && IsWindow(shot)) {
                    if (options_.shot_sonivox) {   // pictures: painted and composed before the screen copy
                        ::midibn::back::bring_to_front(shot);   //
                        if (options_.shot_sonivox_scroll > 0) win32::SynthUi::scroll_page_for_test(options_.shot_sonivox_scroll);   //
                        RedrawWindow(shot, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
                        GdiFlush();
                        Sleep(300);
                    }
                    GetWindowRect(shot, &r);
                    // no picture unless the window lies on its own monitor (the Channels window must not be on the 4K screen)
                    HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
                    MONITORINFO mi = {};
                    mi.cbSize = sizeof(mi);
                    if (mon && GetMonitorInfoW(mon, &mi) && r.left >= mi.rcMonitor.left && r.right <= mi.rcMonitor.right && r.top >= mi.rcMonitor.top && r.bottom <= mi.rcMonitor.bottom)
                        save_screen_bmp(r, options_.channels_shot_file);
                }
            }
            else {
                // the window's top part and every open menu level (a cascade the test opened shows too)
                GetWindowRect(window_, &r);
                // guard: no picture (and an empty file is not written) unless the window lies on its own
                // monitor, give or take Windows' invisible 8-pixel resize border; a maximized window that ran off its
                // monitor (or onto another one) is refused rather than captured.
                MONITORINFO mi = { sizeof(mi) };
                GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &mi);
                const int slack = 2 * GetSystemMetrics(SM_CXSIZEFRAME) + 1;
                if (r.left < mi.rcMonitor.left - slack || r.top < mi.rcMonitor.top - slack ||
                    r.right > mi.rcMonitor.right + slack || r.bottom > mi.rcMonitor.bottom + slack) {
                    EndMenu();
                    PostMessageW(window_, WM_CLOSE, 0, 0);
                    return 0;
                }
                RECT all = r;
                all.bottom = std::min(r.bottom, r.top + ctx_.px(360));
                for (HWND m = FindWindowW(L"#32768", nullptr); m; m = FindWindowExW(nullptr, m, L"#32768", nullptr)) {
                    if (!IsWindowVisible(m)) continue;
                    RECT mr;
                    GetWindowRect(m, &mr);
                    UnionRect(&all, &all, &mr);
                }
                save_screen_bmp(all, options_.sysmenu_shot_file);
                EndMenu();
            }
            if (!(options_.shot_sonivox && options_.shot_sonivox_hold)) PostMessageW(window_, WM_CLOSE, 0, 0);   // --sonivox-hold keeps it open
        }
        else if (wParam == kTimerPopupShot) {
            // Test-only: open the Rate model popup, copy its window to a BMP, close it.
            HWND menu = FindWindowW(L"#32768", nullptr);
            if (menu == nullptr) {
                PostMessageW(rate_, CB_SHOWDROPDOWN, TRUE, 0);
            }
            else {
                KillTimer(window_, kTimerPopupShot);
                RECT r;
                GetWindowRect(menu, &r);
                int w = r.right - r.left, h = r.bottom - r.top;
                HDC screen = GetDC(nullptr);
                HDC dc = CreateCompatibleDC(screen);
                BITMAPINFO info = {};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = w;
                info.bmiHeader.biHeight = -h;
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                HGDIOBJ old = SelectObject(dc, bitmap);
                PrintWindow(menu, dc, 0);
                BITMAPFILEHEADER header = {};
                header.bfType = 0x4D42;
                header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
                header.bfSize = header.bfOffBits + w * h * 4;
                HANDLE file = CreateFileW(options_.popup_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file != INVALID_HANDLE_VALUE) {
                    DWORD written;
                    WriteFile(file, &header, sizeof(header), &written, nullptr);
                    WriteFile(file, &info.bmiHeader, sizeof(BITMAPINFOHEADER), &written, nullptr);
                    WriteFile(file, bits, w * h * 4, &written, nullptr);
                    CloseHandle(file);
                }
                SelectObject(dc, old);
                DeleteObject(bitmap);
                DeleteDC(dc);
                ReleaseDC(nullptr, screen);
                EndMenu();
                PostMessageW(window_, WM_CLOSE, 0, 0);
            }
        }
        else if (wParam == kTimerTestDialog) {
            // Self-test only: answer the large-file warning when it appears.
            if (test_dialog_answer_ == 3) {
                // Self-test: dismiss the Track routing editor (Cancel through the close box).
                HWND routing = find_own_window(nullptr, L"Track routing \x2014 MIDIBottleneck Player");
                if (routing) { test_dialog_seen_ = true; PostMessageW(routing, WM_CLOSE, 0, 0); }
                return 0;
            }
            HWND dialog = find_own_window(L"MidiBnDialog", L"Large MIDI memory warning");
            if (dialog && test_dialog_answer_ != 0) {
                test_dialog_seen_ = true;
                PostMessageW(dialog, WM_COMMAND, test_dialog_answer_ == 1 ? 1 : 2, 0);
            }
        }
        else if (wParam == kTimerSelftestWarning) {   // Windows 98 fork, --selftest only (see the constructor): Continue at a real large-file warning
            HWND dialog = find_own_window(L"MidiBnDialog", L"Large MIDI memory warning");
            if (dialog && test_dialog_answer_ == 0) PostMessageW(dialog, WM_COMMAND, 1, 0);
        }
        else if (wParam == kTimerThreadReport) {
            KillTimer(window_, kTimerThreadReport);
            write_thread_report(options_.thread_report_file);
        }
        else if (wParam == kTimerScreenshot) {
            KillTimer(window_, kTimerScreenshot);
            if (options_.stats_sample) {   // test pictures: the exact figures of the user's 12-17 screenshot
                const std::string slash = compact_ ? "\xE2\x80\x89/\xE2\x80\x89" : " / ";
                app::StatisticsText t;
                t.values[0] = "00:28.489" + slash + "00:28.489"; t.values[1] = "0" + slash + "15";
                t.values[2] = "97.6 events/sec"; t.values[3] = "-";
                t.values[4] = "1,188" + slash + "0"; t.values[5] = "-";
                t.values[6] = "0.354 ms"; t.values[7] = "0.000 ms";
                if (options_.stats_sample == 2) {   // wide figures: the timeline has no hours field, so a 2-hour song reads 123:45.678
                    t.values[0] = "123:45.678" + slash + "123:45.678"; t.values[1] = "12,345" + slash + "65,535";
                    t.values[2] = compact_ ? "1,234,568 events/s" : "1,234,567.8 events/sec";
                    t.values[3] = compact_ ? "987,654 events/s" : "987,654.3 events/sec";
                    t.values[4] = "12,345,678" + slash + "1,234"; t.values[5] = "100.0%";
                    t.values[6] = "12.345 ms"; t.values[7] = "1.234 ms";
                }
                StatisticsApi::set_values(stats_, t, 0xFFu);
                UpdateWindow(stats_);
            }
            take_screenshot(options_.screenshot_file);
            PostMessageW(window_, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_MIDIBN_WAKE:
        handle_wake();
        return 0;
    case WM_MIDIBN_FIELD: {
        int64_t value = *reinterpret_cast<int64_t*>(lParam);
        if (wParam == IdQueueValue) {
            if (scrub_field_scrubbing(queue_value_)) controller_->drag_queue_value(value);   //
            else controller_->set_queue_value(value);
        }
        else if (wParam == IdProcessingValue) {
            if (scrub_field_scrubbing(processing_value_)) controller_->drag_processing_value(value);   //
            else controller_->set_processing_value(value);
        }
        else if (wParam == IdTempoValue) controller_->set_tempo_percent(static_cast<int>(value));
        after_action();
        return 0;
    }
    case WM_MIDIBN_SEEK:
        controller_->seek_to(*reinterpret_cast<int64_t*>(lParam));
        after_action();
        return 0;
    case WM_MIDIBN_DRAGGING:
        controller_->set_timeline_dragging(wParam != 0);
        return 0;
    case WM_MIDIBN_SPEEDMENU: {
        POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        show_speed_menu(p);
        return 0;
    }
    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lParam) == slider_) {
            const int at = static_cast<int>(SendMessageW(slider_, TBM_GETPOS, 0, 0));
            if (LOWORD(wParam) == TB_THUMBTRACK) controller_->drag_slider(at);   // one restart, when the drag ends
            else if (LOWORD(wParam) == TB_ENDTRACK) controller_->end_rate_drag();
            else controller_->set_slider(at);
            after_action();
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam), code = HIWORD(wParam);
        if (applying_view_) return 0;
        switch (id) {
        case IdOpen: {
            bool wantsDialog = false;
            controller_->open_button_clicked(wantsDialog);
            after_action();
            if (wantsDialog) choose_file();
            return 0;
        }
        case IdPlay: controller_->play_clicked(); after_action(); return 0;
        case IdStop: controller_->stop_clicked(); after_action(); return 0;
        case IdBack5: controller_->seek_by(-5000000); after_action(); return 0;
        case IdForward5: controller_->seek_by(5000000); after_action(); return 0;
        case IdAnalysis: open_analysis(); return 0;
        case IdReset: controller_->reset_statistics_clicked(); win32::SynthUi::get().reset_counters(); after_action(); return 0;   // the synth counters too
        case IdDin: controller_->din_preset(); after_action(); return 0;
        case IdDirect:
            // Ticking it does exactly what the old system-menu item did: the controller flips the session-only choice.
            // The box's own tick is then set from the controller's state (a click on a greyed box never arrives).
            if (code == BN_CLICKED) {
                controller_->toggle_direct_winmm();
                after_action();
            }
            return 0;
        case IdKdmapi:
            if (code == BN_CLICKED) {
                const bool on = SendMessageW(kdmapi_, BM_GETCHECK, 0, 0) == BST_CHECKED;
                if (on && !confirm_kdmapi_provider()) {   // several providers and the user cancelled the choice
                    SendMessageW(kdmapi_, BM_SETCHECK, BST_UNCHECKED, 0);
                    return 0;
                }
                controller_->set_kdmapi(on);
                after_action();
            }
            return 0;
        case IdKdmapiProvider:   //
            if (code == BN_CLICKED) show_kdmapi_provider_menu();
            return 0;
        case IdQueueCheck:
            if (code == BN_CLICKED) {
                controller_->set_queue_limit_checked(SendMessageW(queue_check_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                after_action();
            }
            return 0;
        case IdOutput:
            if (code == CBN_CLOSEUP && (output_list_deferred_ || combo_apply_deferred_)) PostMessageW(window_, WM_MIDIBN_COMBO_APPLY, 0, 0);
            if (ui::combo_is_choice(output_, code)) {
                controller_->select_output_shown(static_cast<int>(SendMessageW(output_, CB_GETCURSEL, 0, 0)), output_rows_);
                after_action();
            }
            return 0;
        case IdOverflow:
            if (code == CBN_CLOSEUP && combo_apply_deferred_) PostMessageW(window_, WM_MIDIBN_COMBO_APPLY, 0, 0);
            if (ui::combo_is_choice(overflow_, code)) {
                controller_->set_overflow_selection(static_cast<int>(SendMessageW(overflow_, CB_GETCURSEL, 0, 0)));
                after_action();
                relayout();   // the closed box fits the newly chosen line
            }
            return 0;
        case IdRate:
            if (code == CBN_CLOSEUP && combo_apply_deferred_) PostMessageW(window_, WM_MIDIBN_COMBO_APPLY, 0, 0);
            if (ui::combo_is_choice(rate_, code)) {
                controller_->select_rate_choice(rate_index_to_choice(static_cast<int>(SendMessageW(rate_, CB_GETCURSEL, 0, 0))));
                after_action();
            }
            return 0;
        default:
            if (id >= IdCaptionBase && id < IdCaptionBase + 30 && code == BN_CLICKED) {
                int kind = id % 10;
                if (kind == 0) show_system_menu_for_chrome(reinterpret_cast<HWND>(lParam));
                else if (kind == 1) ShowWindow(window_, SW_MINIMIZE);
                else if (kind == 2) toggle_maximize();
                else if (kind == 3) PostMessageW(window_, WM_CLOSE, 0, 0);
                return 0;
            }
            break;
        }
        break;
    }
    case WM_DEVICECHANGE:   // MIDI devices came or went (DBT_DEVNODES_CHANGED, DBT_DEVICEARRIVAL, DBT_DEVICEREMOVECOMPLETE): MIDI In looks at once
        if (wParam == 0x0007 || wParam == 0x8000 || wParam == 0x8004) {
            if (controller_) controller_->live_input_devices_changed();
            SetTimer(window_, kTimerDeviceList, 300, nullptr);   // Windows sends several notices per plug; look once they stop
            device_list_round_ = 0;
            if (midi_in_window_) midi_in_window_->refresh();
        }
        break;
    case WM_SYSCOMMAND: {
        UINT command = static_cast<UINT>(wParam) & 0xFFF0;
        if (command >= static_cast<UINT>(CmdSongFirst) && command < static_cast<UINT>(CmdSongFirst + 16 * kSongMenuMax)) {   //
            controller_->open_listed_song(static_cast<int>((command - CmdSongFirst) / 16));
            after_action();
            return 0;
        }
        switch (command) {
        case CmdMidiIn: open_midi_in_window(); return 0;
        case CmdAbout: show_about(); return 0;
        case CmdHelp: show_help(help_topic_for_focus()); return 0;
        case CmdTrackRouting: open_routing(); return 0;
        case CmdAlwaysOnTop: toggle_always_on_top(); return 0;
        case CmdBorderless: set_borderless(!borderless_); return 0;
        case CmdStyleIntegrated: set_borderless_style(BorderlessStyle::IntegratedHeader); if (!borderless_) set_borderless(true); return 0;   // a style chosen while off also turns it on
        case CmdStyleOverlay: set_borderless_style(BorderlessStyle::AutoHideOverlay); if (!borderless_) set_borderless(true); return 0;   // a style chosen while off also turns it on
        case CmdStyleRetro: set_borderless_style(BorderlessStyle::RetroTitleBar); if (!borderless_) set_borderless(true); return 0;   // a style chosen while off also turns it on
        case CmdStyleBevelled: set_borderless_style(BorderlessStyle::BevelledStrip); if (!borderless_) set_borderless(true); return 0;   // a style chosen while off also turns it on
        case CmdStyleSystemSize: set_borderless_style(BorderlessStyle::SystemSizeStrip); if (!borderless_) set_borderless(true); return 0;   // a style chosen while off also turns it on
        case CmdApplyQueueLimit: controller_->toggle_apply_queue_limit_without_slowdown(); after_action(); return 0;
        case CmdQueueAge: controller_->toggle_queue_age_limit(); after_action(); return 0;
        case CmdChase: controller_->toggle_state_chase(); after_action(); return 0;
        case CmdPreserve: controller_->toggle_preserve_pause_seek(); after_action(); return 0;
        case CmdOutputPaced: menu_toggle_output_paced(); return 0;
        case CmdTimerMode: open_timer_mode_window(); return 0;   //
        case CmdFewCpuYield:
            few_cpu_yield_ = !few_cpu_yield_;
            few_cpu_stored_ = few_cpu_yield_ ? 1 : 0;   // from now on the user's choice wins over the automatic default
            apply_few_cpu_option(true);   // at once, also while playing
            update_system_menu_states();
            after_action();
            return 0;
        case CmdScaleInterval: controller_->toggle_scale_note_interval_by_traffic(); after_action(); return 0;
        case CmdShowProcessing: set_section_visible(true, !show_processing_); return 0;
        case CmdShowStatistics: set_section_visible(false, !show_statistics_); return 0;
        case CmdScale50: set_scale(50); return 0;
        case CmdScale75: set_scale(75); return 0;
        case CmdScale100: set_scale(100); return 0;
        case CmdScale125: set_scale(125); return 0;
        case CmdScale150: set_scale(150); return 0;
        case CmdScale200: set_scale(200); return 0;
        }
        break;
    }
    case WM_DROPFILES:
        open_dropped(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_CLOSE:
        begin_close();
        return 0;
    case WM_MIDIBN_SYNTH_SAVED:
        if (wParam == 2) win32::SynthUi::get().save();   // asked for by a synth's own thread
        else note_synth_settings_saved(wParam != 0);
        return 0;
    case WM_MIDIBN_COMBO_APPLY:
        // another list was opened meanwhile: it is not filled again under the pointer; its own closing sends this again
        for (HWND list : { output_, overflow_, rate_ })
            if (SendMessageW(list, CB_GETDROPPEDSTATE, 0, 0)) { combo_apply_deferred_ = true; return 0; }
        combo_apply_deferred_ = false;
        apply_view(true);   // what the lists did not take while one was open (a list that changed, a value)
        return 0;
    case WM_MIDIBN_CLOSED:
        if (closing_ && controller_->shutdown_running()) finish_close(controller_->finish_shutdown());
        return 0;
    case WM_DESTROY:
        if (help_window_ && IsWindow(help_window_)) DestroyWindow(help_window_);
        if (refresh_token_ != 0) {
            DisplayPacer::instance().unsubscribe(refresh_token_);
            refresh_token_ = 0;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

} // namespace ui
} // namespace midibn
