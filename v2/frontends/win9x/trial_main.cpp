// Windows 98 SE fork, trial program ("MIDIBottleneck Player 9x trial"). A deliberately small ANSI Win32 window on top of
// the unchanged v2 core (loader, playback engine, PlayerController): open a file, choose the output, Play/Stop, and the
// eight statistics. Plain WinMM output only (no KDMAPI, no Direct WinMM). It writes "midibn9x-log.txt" next to the program so
// that a tester can read what happened without copying message boxes.
//
// Command line:  midibn9x.exe [file.mid]
//                midibn9x.exe --auto file.mid [seconds]   (no window input needed: opens the file, plays it to the
//                                                         chosen output for N seconds, writes midibn9x-report.txt, closes)
//                --output N   (with --auto: output list index, 0 = None, default 0)
//                --position X,Y
//                --no-size-limit      (no "large file" question before loading)
//                --no-answer-event    (test aid, port A: the large-file question waits on the condition variable,
//                                      as the core does without a platform event; proves the A3 waiting code)
//                --selftest-cpu, --selftest-wait, --selftest-wait-stress [seconds]
#include "midibn/app/player_controller.h"

#include "win32_platform.h"
#include "win32_timing.h"
#include "winmm_midi_output.h"

#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using namespace midibn;

#ifndef MIDIBN_W98_BUILD_ID
#define MIDIBN_W98_BUILD_ID "first trial (WinLibs GCC 10.5.0)"
#endif

extern "C" void w98_breadcrumb(const char* line, bool first);
#ifdef MIDIBN_W98_CMOV_EMULATION
// First trial only (prebuilt WinLibs libraries with CMOV): a software replacement for CMOV. The second trial is built with a
// toolchain whose libraries contain no CMOV, so this is not compiled in.
extern "C" void w98_install_cmov_emulation();
extern "C" int w98_cmov_selftest(int* casesRun);
#endif

namespace {

const char kClass[] = "MidiBn98TrialWindow";
const char kTitle[] = "MIDIBottleneck Player 9x (port A test)";
const UINT WM_WAKE = WM_APP + 1;
const UINT_PTR kTimer = 1;

enum { ID_OPEN = 101, ID_OUTPUT, ID_PLAY, ID_STOP, ID_FIRST_VALUE = 200 };

struct App {
    HWND window = nullptr;
    HWND open = nullptr, output = nullptr, play = nullptr, stop = nullptr;
    HWND file = nullptr, state = nullptr, info = nullptr, os = nullptr;
    HWND captions[8] = {}, values[8] = {};
    std::unique_ptr<app::PlayerController> controller;
    std::unique_ptr<win32::Win32FileSystem> files;
    std::string shown[8], shown_file, shown_state, shown_info, shown_play;
    std::vector<std::string> shown_outputs;
    int shown_output = -2;
    bool auto_mode = false;
    std::string auto_file;
    int auto_seconds = 5;
    int auto_output = 0;
    bool auto_output_synth = false;   // --output synth
    DWORD auto_started = 0;
    int auto_phase = 0;
    bool no_size_limit = false;
    int warning_mb = 0;
    DWORD last_tick_ms = 0;
    std::string last_logged_status;
    std::string log_path, report_path;
    int px = 0, py = 0;
    bool has_position = false;
} g;

std::string ansi_from_utf8(const std::string& utf8)
{
    std::wstring wide = win32::utf8_to_wide(utf8);
    // Dashes and the bullet are not in every ANSI code page (the en dash of "22 MiB - 22 MiB" showed as "|" on the test PC): plain ASCII instead.
    for (size_t i = 0; i < wide.size(); ++i) {
        if (wide[i] == 0x2013 || wide[i] == 0x2014 || wide[i] == 0x2212) wide[i] = L'-';
        else if (wide[i] == 0x2022) wide[i] = L'-';
    }
    return w98::to_ansi(wide.c_str(), static_cast<int>(wide.size()));
}

std::string utf8_from_ansi(const std::string& ansi)
{
    std::wstring wide = w98::to_wide(ansi.c_str(), static_cast<int>(ansi.size()));
    return win32::wide_to_utf8(wide);
}

void log_line(const std::string& text)
{
    if (g.log_path.empty()) return;
    FILE* f = std::fopen(g.log_path.c_str(), "ab");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(f, "%02d:%02d:%02d.%03d  %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text.c_str());
    std::fclose(f);
}

void set_text_if_changed(HWND control, std::string& shown, const std::string& utf8)
{
    if (shown == utf8) return;
    shown = utf8;
    SetWindowTextA(control, ansi_from_utf8(utf8).c_str());
}

std::string replace_all(std::string text, const std::string& from, const std::string& to)
{
    for (size_t pos = 0; (pos = text.find(from, pos)) != std::string::npos; pos += to.size()) text.replace(pos, from.size(), to);
    return text;
}

// Memory-based limit on the size of a file (DD-P14-W98-1 in the draft): the event store needs about 28 bytes per event
// after loading, and an average MIDI event is about 3.5 bytes of file, so a file needs about 8 times its size in memory;
// 16 times with the other structures and the operating system. Port A (the user's decision of 11-19, Windows 98 Q4): this
// is a WARNING threshold, not a limit: a larger file gets an explicit question and loads if the user goes on. The
// threshold comes only from the memory Windows reports (no fixed ceiling: some Windows 98 PCs are patched for up to 4 GB).
int64_t file_size_warning_bytes()
{
    MEMORYSTATUS status;
    status.dwLength = sizeof(status);
    GlobalMemoryStatus(&status);
    return static_cast<int64_t>(status.dwTotalPhys) / 16;
}

void show_messages()
{
    std::vector<app::UiMessage> messages = g.controller->take_messages();
    for (size_t i = 0; i < messages.size(); ++i) {
        const app::UiMessage& m = messages[i];
        log_line("message [" + m.title + "] " + replace_all(m.text, "\n", " | "));
        if (g.auto_mode) continue;
        UINT icon = m.kind == app::UiMessage::Error ? MB_ICONERROR : m.kind == app::UiMessage::Warning ? MB_ICONWARNING : MB_ICONINFORMATION;
        MessageBoxA(g.window, replace_all(ansi_from_utf8(m.text), "\n", "\r\n").c_str(), ansi_from_utf8(m.title).c_str(), MB_OK | icon);
    }
    std::string title, heading, text;
    if (g.controller->large_file_decision_pending(title, heading, text)) {
        log_line("large file question: " + heading);
        bool yes = g.auto_mode ||
            MessageBoxA(g.window, ansi_from_utf8(heading + "\r\n\r\n" + text + "\r\n\r\nLoad it anyway?").c_str(), ansi_from_utf8(title).c_str(),
                MB_YESNO | MB_ICONWARNING) == IDYES;
        g.controller->answer_large_file(yes);
    }
}

void update_view()
{
    const app::PlayerView& v = g.controller->view();
    std::string file = v.loading ? v.load_status : v.file_text;
    set_text_if_changed(g.file, g.shown_file, replace_all(file, "\r\n", "  "));
    std::string state = v.state_text + "   " + v.tempo_readout;
    {
        char buffer[96];
        std::snprintf(buffer, sizeof buffer, "   %lld.%03lld s of %lld.%03lld s", static_cast<long long>(v.position_us / 1000000),
            static_cast<long long>((v.position_us / 1000) % 1000), static_cast<long long>(v.duration_us / 1000000),
            static_cast<long long>((v.duration_us / 1000) % 1000));
        state = v.state_text + buffer;
    }
    set_text_if_changed(g.state, g.shown_state, state);
    set_text_if_changed(g.info, g.shown_info, replace_all(v.file_info, "\r\n", "   "));
    set_text_if_changed(g.play, g.shown_play, v.play_text);
    EnableWindow(g.play, v.play_enabled);
    EnableWindow(g.stop, v.stop_enabled);
    EnableWindow(g.open, !v.loading);
    if (v.output_items != g.shown_outputs) {
        g.shown_outputs = v.output_items;
        SendMessageA(g.output, CB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < v.output_items.size(); ++i)
            SendMessageA(g.output, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ansi_from_utf8(v.output_items[i]).c_str()));
        g.shown_output = -2;
    }
    if (v.output_selected != g.shown_output) {
        g.shown_output = v.output_selected;
        SendMessageA(g.output, CB_SETCURSEL, static_cast<WPARAM>(v.output_selected), 0);
    }
    EnableWindow(g.output, v.output_enabled);
    for (int i = 0; i < 8; ++i) set_text_if_changed(g.values[i], g.shown[i], v.statistics.values[i]);
}

void write_report(const char* reason)
{
    const app::PlayerView& v = g.controller->view();
    FILE* f = std::fopen(g.report_path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "MIDIBottleneck Player 9x port A report (%s)\r\n", reason);
    std::fprintf(f, "System: %s\r\n", win32::describe_os().c_str());
    std::fprintf(f, "File: %s\r\nState: %s\r\nPosition: %lld us of %lld us\r\n", replace_all(v.file_text, "\r\n", " ").c_str(), v.state_text.c_str(),
        static_cast<long long>(v.position_us), static_cast<long long>(v.duration_us));
    static const char* const names[8] = { "Timeline / output", "Queue now / maximum", "Maximum rate", "Output rate", "Events sent / dropped", "Effective speed", "Maximum lag", "Current lag" };
    for (int i = 0; i < 8; ++i) std::fprintf(f, "%s: %s\r\n", names[i], ansi_from_utf8(v.statistics.values[i]).c_str());
    std::fclose(f);
}

// --output synth: the first output that is a synthesizer (MOD_SQSYNTH 2, MOD_FMSYNTH 3, MOD_WAVETABLE 6, MOD_SWSYNTH 7), else
// the MIDI mapper, else the first output of any kind, else None. Returns the list index (0 = None; device i is item i + 1).
static int pick_synth_output()
{
    std::vector<platform::OutputDeviceInfo> d = win32::WinMmMidiOutput::enumerate_devices();
    int pick = 0;
    std::string why = "no MIDI output found: None";
    for (size_t i = 0; i < d.size() && pick == 0; ++i) {
        unsigned t = d[i].technology;
        if (t == 2 || t == 3 || t == 6 || t == 7) { pick = static_cast<int>(i) + 1; why = "first synthesizer (technology " + std::to_string(t) + ")"; }
    }
    for (size_t i = 0; i < d.size() && pick == 0; ++i)
        if (d[i].device_id == 0xFFFFFFFFu) { pick = static_cast<int>(i) + 1; why = "no synthesizer found: the MIDI mapper"; }
    if (pick == 0 && !d.empty()) { pick = 1; why = "no synthesizer or mapper found: the first output"; }
    log_line("sound test: chose output " + std::to_string(pick) + (pick > 0 ? " \"" + d[static_cast<size_t>(pick) - 1].name + "\"" : std::string()) + " - " + why);
    return pick;
}

void tick()
{
    // Diagnostics for slow PCs: note when the window was not serviced for a long time, and every change of loading stage.
    DWORD now_ms = GetTickCount();
    if (g.last_tick_ms != 0 && now_ms - g.last_tick_ms > 1000) log_line("window was not serviced for " + std::to_string(now_ms - g.last_tick_ms) + " ms");
    g.last_tick_ms = now_ms;
    {
        const app::PlayerView& lv = g.controller->view();
        if (lv.loading) {
            std::string status = replace_all(lv.load_status, "\r\n", " | ");
            size_t pct = status.find(" overall");
            std::string key = status.substr(0, status.find('|'));   // stage name only, so the log gets one line per stage
            if (key != g.last_logged_status) { g.last_logged_status = key; log_line("loading: " + status); }
            (void)pct;
        }
    }
    g.controller->pump();
    g.controller->refresh();
    show_messages();
    update_view();
    if (!g.auto_mode) return;
    const app::PlayerView& v = g.controller->view();
    if (g.auto_phase == 0 && g.controller->has_song()) {
        if (g.auto_output_synth) g.auto_output = pick_synth_output();
        log_line("auto: song loaded; selecting output " + std::to_string(g.auto_output));
        g.controller->select_output(g.auto_output);
        g.controller->play_clicked();
        g.auto_started = GetTickCount();
        g.auto_phase = 1;
    } else if (g.auto_phase == 1 && (GetTickCount() - g.auto_started > static_cast<DWORD>(g.auto_seconds) * 1000 || (GetTickCount() - g.auto_started > 1500 && v.state_text == "Stopped"))) {
        write_report(v.state_text == "Stopped" ? "song ended or stopped" : "time limit reached");
        log_line("auto: report written; closing");
        g.auto_phase = 2;
        PostMessageA(g.window, WM_CLOSE, 0, 0);
    } else if (g.auto_phase == 0 && GetTickCount() - g.auto_started > 60000 && g.auto_started != 0) {
        PostMessageA(g.window, WM_CLOSE, 0, 0);
    }
}

void open_path_ansi(const std::string& ansi_path)
{
    HANDLE h = CreateFileA(ansi_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD size = GetFileSize(h, nullptr);
        CloseHandle(h);
        int64_t threshold = file_size_warning_bytes();
        if (!g.no_size_limit && size != INVALID_FILE_SIZE && static_cast<int64_t>(size) > threshold) {
            char text[600];
            std::snprintf(text, sizeof text,
                "This MIDI file is large for this PC.\r\n\r\nYour file is %lu KB. On this PC, files above about %lld KB may need more memory "
                "than Windows reports as installed, so loading can become very slow (Windows starts using the swap file) or fail.\r\n\r\n"
                "Details: the threshold is the installed memory Windows reports, divided by 16.\r\n\r\nLoad it anyway?",
                static_cast<unsigned long>(size / 1024), static_cast<long long>(threshold / 1024));
            log_line(std::string("large file warning: ") + replace_all(text, "\r\n", " | "));
            bool go_on = g.auto_mode || MessageBoxA(g.window, text, kTitle, MB_YESNO | MB_ICONWARNING) == IDYES;
            log_line(go_on ? "large file warning: loading anyway" : "large file warning: not loaded (the user chose No)");
            if (!go_on) return;
        }
    }
    log_line("opening " + ansi_path);
    g.controller->open_file(utf8_from_ansi(ansi_path));
}

// Cause of the trial 1/2 failure (verified by compiling a test with the fork's own compiler and flags): mingw-w64's OPENFILENAMEA
// is 88 bytes (it always includes the Windows 2000 fields pvReserved/dwReserved/FlagsEx, whatever _WIN32_WINNT says), but
// Windows 98 only accepts the 76-byte Windows 95/98 layout (OPENFILENAME_SIZE_VERSION_400A) and answers CDERR_STRUCTSIZE (0x0001)
// without showing a dialog.
static const char* common_dialog_error_name(DWORD code)
{
    switch (code) {
    case 0x0001: return "CDERR_STRUCTSIZE";
    case 0x0002: return "CDERR_INITIALIZATION";
    case 0x0003: return "CDERR_NOTEMPLATE";
    case 0x0004: return "CDERR_NOHINSTANCE";
    case 0x0005: return "CDERR_LOADSTRFAILURE";
    case 0x0006: return "CDERR_FINDRESFAILURE";
    case 0x0007: return "CDERR_LOADRESFAILURE";
    case 0x0008: return "CDERR_LOCKRESFAILURE";
    case 0x0009: return "CDERR_MEMALLOCFAILURE";
    case 0x000A: return "CDERR_MEMLOCKFAILURE";
    case 0x000B: return "CDERR_NOHOOK";
    case 0x000C: return "CDERR_REGISTERMSGFAIL";
    case 0x3001: return "FNERR_SUBCLASSFAILURE";
    case 0x3002: return "FNERR_INVALIDFILENAME";
    case 0x3003: return "FNERR_BUFFERTOOSMALL";
    default: return "unknown";
    }
}

void choose_file()
{
    char path[MAX_PATH * 2] = "";
    OPENFILENAMEA ofn;
    std::memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400A;   // 76 bytes: the only size Windows 95/98/NT4 accept
    ofn.hwndOwner = g.window;
    ofn.lpstrFilter = "MIDI files (*.mid;*.midi;*.kar)\0*.mid;*.midi;*.kar\0All files\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof path;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        open_path_ansi(path);
        return;
    }
    DWORD code = CommDlgExtendedError();
    if (code == 0) {
        log_line("open dialog: cancelled by the user");
        return;
    }
    char code_text[48];
    std::snprintf(code_text, sizeof code_text, "0x%04lX", static_cast<unsigned long>(code));
    std::string detail = std::string("CommDlgExtendedError = ") + code_text + " (" + common_dialog_error_name(code) +
        "), OPENFILENAME size used = " + std::to_string(static_cast<int>(ofn.lStructSize));
    log_line("open dialog FAILED: " + detail);
    std::string text = "The file chooser could not be opened.\r\n\r\nYou can still open a file by dragging it onto this window, or by "
        "starting the program with the file name after it.\r\n\r\nDetails: " + detail;
    MessageBoxA(g.window, text.c_str(), kTitle, MB_OK | MB_ICONEXCLAMATION);
}

HWND make(const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, g.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleA(nullptr), nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g.window = hwnd;
        static const char* const names[8] = { "Timeline / output:", "Queue now / maximum:", "Maximum rate:", "Output rate:", "Events sent / dropped:",
            "Effective speed:", "Maximum lag:", "Current lag:" };
        g.open = make("BUTTON", "Open MIDI...", BS_PUSHBUTTON | WS_TABSTOP, 10, 10, 110, 26, ID_OPEN);
        g.file = make("STATIC", "No file loaded", SS_LEFT, 130, 16, 420, 18, 0);
        g.info = make("STATIC", "", SS_LEFT, 10, 42, 540, 18, 0);
        make("STATIC", "MIDI output:", SS_LEFT, 10, 72, 80, 18, 0);
        g.output = make("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 95, 68, 455, 200, ID_OUTPUT);
        g.play = make("BUTTON", "Play", BS_PUSHBUTTON | WS_TABSTOP, 10, 102, 110, 28, ID_PLAY);
        g.stop = make("BUTTON", "Stop", BS_PUSHBUTTON | WS_TABSTOP, 130, 102, 110, 28, ID_STOP);
        g.state = make("STATIC", "Stopped", SS_LEFT, 255, 109, 295, 18, 0);
        for (int i = 0; i < 8; ++i) {
            g.captions[i] = make("STATIC", names[i], SS_LEFT, 10, 146 + i * 22, 170, 18, 0);
            g.values[i] = make("STATIC", "", SS_LEFT, 185, 146 + i * 22, 365, 18, ID_FIRST_VALUE + i);
        }
        g.os = make("STATIC", "", SS_LEFT, 10, 330, 540, 34, 0);
        std::string os = "Port A test build. " + win32::describe_os() + ".  Log: midibn9x-log.txt";
        SetWindowTextA(g.os, os.c_str());
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, kTimer, 50, nullptr);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_OPEN: choose_file(); return 0;
        case ID_PLAY: g.controller->play_clicked(); update_view(); return 0;
        case ID_STOP: g.controller->stop_clicked(); update_view(); return 0;
        case ID_OUTPUT:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                int sel = static_cast<int>(SendMessageA(g.output, CB_GETCURSEL, 0, 0));
                if (sel >= 0) g.controller->select_output(sel);
                update_view();
            }
            return 0;
        }
        break;
    case WM_DROPFILES: {
        char path[MAX_PATH * 2];
        if (DragQueryFileA(reinterpret_cast<HDROP>(wp), 0, path, sizeof path)) open_path_ansi(path);
        DragFinish(reinterpret_cast<HDROP>(wp));
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimer) tick();
        return 0;
    case WM_WAKE: tick(); return 0;
    case WM_CLOSE:
        KillTimer(hwnd, kTimer);
        g.controller->stop_clicked();
        g.controller->shutdown();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

} // namespace

namespace {

// Exercises the compiler's runtime library the way the player does (strings, number formatting and parsing, sorting, maps,
// 64-bit arithmetic, floating point). An instruction the processor cannot run would crash here; midibn9x-crash.txt then
// names it. Returns 0 when every check agrees.
int run_cpu_selftest()
{
    int failures = 0;
    std::string s;
    for (int i = 0; i < 2000; ++i) s += std::to_string(i * 37) + ",";
    if (s.size() < 5000) ++failures;
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.3f|%d|%llu", 3.14159265, -42, 123456789012345ull);
    if (std::string(buffer) != "3.142|-42|123456789012345") ++failures;
    if (std::strtod("2.5e3", nullptr) != 2500.0) ++failures;
    std::vector<int> v;
    for (int i = 0; i < 5000; ++i) v.push_back((i * 7919) % 10007);
    std::sort(v.begin(), v.end());
    if (!std::is_sorted(v.begin(), v.end())) ++failures;
    std::map<std::string, int> m;
    for (int i = 0; i < 300; ++i) m["key" + std::to_string(i % 50)] += i;
    if (m.size() != 50) ++failures;
    volatile long long big = 1234567890123ll;
    if (big * 3 / 7 != 529100524338ll) ++failures;
    volatile double d = 1.0;
    for (int i = 1; i <= 20; ++i) d = d * (1.0 + 1.0 / i);
    if (d < 20.9 || d > 21.1) ++failures;
    log_line(std::string("cpu self-test (strings, printf, strtod, sort, map, 64-bit, floating point): ") + (failures == 0 ? "all agree" : std::to_string(failures) + " DISAGREE"));
    return failures == 0 ? 0 : 3;
}

// --selftest-wait (port A, step A3): the waiting mechanism std::condition_variable uses, which the toolchain's own version
// gets wrong on Windows 95/98/Me (it would hang for ever; w98_pthread_cond.cpp replaces it). Two threads hand a turn to
// each other 2,000 times through one condition variable, then 50 waits of 20 ms that nobody ends must each time out.
// A watchdog writes "FAILED: stuck at ..." and ends the program if the whole test takes more than 10 s.
struct WaitTest {
    std::mutex mutex;
    std::condition_variable cv;
    int turn = 0;               // 0: thread A's turn, 1: thread B's turn
    int handoffs[2] = { 0, 0 };
    volatile LONG round = 0;    // hand-offs done so far (both threads)
    volatile LONG timeouts_done = 0;
    volatile LONG phase = 0;    // 0 = hand-offs, 1 = time-outs, 2 = finished
};
WaitTest* g_wait_test = nullptr;
const int kWaitRounds = 2000;
const int kWaitTimeouts = 50;

DWORD WINAPI wait_test_player(LPVOID arg)
{
    const int me = static_cast<int>(reinterpret_cast<INT_PTR>(arg));
    WaitTest& t = *g_wait_test;
    for (int i = 0; i < kWaitRounds / 2; ++i) {
        std::unique_lock<std::mutex> lock(t.mutex);
        t.cv.wait(lock, [&] { return t.turn == me; });
        ++t.handoffs[me];
        InterlockedIncrement(&t.round);
        t.turn = 1 - me;
        t.cv.notify_all();
    }
    return 0;
}

DWORD WINAPI wait_test_watchdog(LPVOID)
{
    WaitTest& t = *g_wait_test;
    DWORD start = GetTickCount();
    while (t.phase != 2) {
        Sleep(100);
        if (t.phase != 2 && GetTickCount() - start > 10000) {
            if (t.phase == 0) log_line("wait self-test FAILED: stuck at round " + std::to_string(static_cast<long>(t.round)) + " of " + std::to_string(kWaitRounds));
            else log_line("wait self-test FAILED: stuck at time-out " + std::to_string(static_cast<long>(t.timeouts_done) + 1) + " of " + std::to_string(kWaitTimeouts));
            ExitProcess(5);
        }
    }
    return 0;
}

int run_wait_selftest()
{
    static WaitTest test;
    g_wait_test = &test;
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        DWORD_PTR process_mask = 0, system_mask = 0;
        GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask);
        char text[160];
        std::snprintf(text, sizeof text, "wait self-test: start; %lu processors, process affinity mask 0x%lx", static_cast<unsigned long>(si.dwNumberOfProcessors),
            static_cast<unsigned long>(process_mask));
        log_line(text);
    }
    DWORD id = 0;
    HANDLE dog = CreateThread(nullptr, 0, wait_test_watchdog, nullptr, 0, &id);
    if (dog) CloseHandle(dog);
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    HANDLE a = CreateThread(nullptr, 0, wait_test_player, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(0)), 0, &id);
    HANDLE b = CreateThread(nullptr, 0, wait_test_player, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(1)), 0, &id);
    if (!a || !b) { log_line("wait self-test FAILED: could not start the two threads"); return 6; }
    HANDLE both[2] = { a, b };
    WaitForMultipleObjects(2, both, TRUE, INFINITE);
    CloseHandle(a);
    CloseHandle(b);
    QueryPerformanceCounter(&t1);
    double handoff_ms = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);

    test.phase = 1;
    int timed_out = 0;
    double min_ms = 1e9, max_ms = 0;
    {
        std::unique_lock<std::mutex> lock(test.mutex);
        for (int i = 0; i < kWaitTimeouts; ++i) {
            QueryPerformanceCounter(&t0);
            bool woke = test.cv.wait_for(lock, std::chrono::milliseconds(20), [] { return false; });
            QueryPerformanceCounter(&t1);
            double ms = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);
            if (!woke) ++timed_out;
            if (ms < min_ms) min_ms = ms;
            if (ms > max_ms) max_ms = ms;
            InterlockedIncrement(&test.timeouts_done);
        }
    }
    test.phase = 2;

    const int rounds = static_cast<int>(test.round);
    // Agreement: every hand-off happened, each thread did its half, the turn is back with A, every wait timed out and
    // none ended before its 20 ms (1 ms allowance for the clock's rounding).
    bool agree = rounds == kWaitRounds && test.handoffs[0] == kWaitRounds / 2 && test.handoffs[1] == kWaitRounds / 2 && test.turn == 0 &&
        timed_out == kWaitTimeouts && min_ms >= 19.0;
    char text[300];
    std::snprintf(text, sizeof text, "wait self-test: %d rounds, %d time-outs, %s (hand-offs %d + %d in %.1f ms; time-outs %.1f to %.1f ms)", rounds,
        timed_out, agree ? "all agree" : "DISAGREE", test.handoffs[0], test.handoffs[1], handoff_ms, min_ms, max_ms);
    log_line(text);
    return agree ? 0 : 3;
}

// --selftest-wait-stress [seconds] (port A, extra): 4 threads (2 put items, 2 take them) share one mutex and two condition
// variables for N seconds (default 10). Waits alternate between endless waits and short timed waits (0 to 3 ms); wake-ups
// alternate between notify_one and notify_all. Pass: every item put was taken, at least one timed wait timed out, and the
// item count never stood still for 3 s while the test ran (a watchdog writes "FAILED: stuck" and ends the program).
struct StressTest {
    std::mutex mutex;
    std::condition_variable not_empty, not_full;
    int items = 0;
    bool stop = false;
    long long produced = 0, consumed = 0;
    long waits = 0, timed_waits = 0, timeouts = 0;
    volatile LONG progress = 0;
    volatile LONG finished = 0;
};
StressTest* g_stress = nullptr;
const int kStressCapacity = 16;

unsigned next_random(unsigned& seed)
{
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) & 0x7FFF;
}

DWORD WINAPI stress_worker(LPVOID arg)
{
    const int index = static_cast<int>(reinterpret_cast<INT_PTR>(arg));
    const bool producer = index < 2;
    StressTest& t = *g_stress;
    unsigned seed = 1234u + 977u * static_cast<unsigned>(index);
    for (unsigned n = 0;; ++n) {
        std::unique_lock<std::mutex> lock(t.mutex);
        std::condition_variable& my_cv = producer ? t.not_full : t.not_empty;
        auto ready = [&] { return producer ? (t.items < kStressCapacity || t.stop) : (t.items > 0 || t.stop); };
        bool ok;
        ++t.waits;
        if (n % 2 == 0) {
            my_cv.wait(lock, ready);
            ok = true;
        } else {
            ++t.timed_waits;
            ok = my_cv.wait_for(lock, std::chrono::milliseconds(next_random(seed) % 4), ready);
            if (!ok) ++t.timeouts;
        }
        if (!ok) continue;
        if (producer) {
            if (t.stop) break;
            int add = 1 + static_cast<int>(next_random(seed) % 3);
            if (add > kStressCapacity - t.items) add = kStressCapacity - t.items;
            t.items += add;
            t.produced += add;
            InterlockedIncrement(&t.progress);
            if (n % 3 == 0) t.not_empty.notify_all();
            else t.not_empty.notify_one();
        } else {
            if (t.items == 0) {
                if (t.stop) break;
                continue;
            }
            --t.items;
            ++t.consumed;
            InterlockedIncrement(&t.progress);
            if (n % 3 == 0) t.not_full.notify_all();
            else t.not_full.notify_one();
        }
    }
    return 0;
}

DWORD WINAPI stress_watchdog(LPVOID)
{
    StressTest& t = *g_stress;
    LONG last = -1;
    DWORD last_change = GetTickCount();
    while (t.finished == 0) {
        Sleep(100);
        LONG now = t.progress;
        if (now != last) { last = now; last_change = GetTickCount(); }
        else if (t.finished == 0 && GetTickCount() - last_change > 3000) {
            log_line("wait stress test FAILED: stuck (no item moved for 3 s) after " + std::to_string(static_cast<long>(now)) + " moves");
            ExitProcess(5);
        }
    }
    return 0;
}

int run_wait_stress(int seconds)
{
    static StressTest test;
    g_stress = &test;
    log_line("wait stress test: start; 4 threads for " + std::to_string(seconds) + " s");
    DWORD id = 0;
    HANDLE dog = CreateThread(nullptr, 0, stress_watchdog, nullptr, 0, &id);
    if (dog) CloseHandle(dog);
    HANDLE threads[4];
    for (int i = 0; i < 4; ++i) {
        threads[i] = CreateThread(nullptr, 0, stress_worker, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(i)), 0, &id);
        if (!threads[i]) { log_line("wait stress test FAILED: could not start the threads"); return 6; }
    }
    Sleep(static_cast<DWORD>(seconds) * 1000);
    {
        std::lock_guard<std::mutex> lock(test.mutex);
        test.stop = true;
    }
    test.not_empty.notify_all();
    test.not_full.notify_all();
    WaitForMultipleObjects(4, threads, TRUE, INFINITE);
    test.finished = 1;
    for (HANDLE h : threads) CloseHandle(h);
    bool agree = test.produced == test.consumed && test.items == 0 && test.timeouts > 0 && test.produced > 0;
    char text[300];
    std::snprintf(text, sizeof text, "wait stress test: %d s, 4 threads, %lld put, %lld taken, %ld waits (%ld timed, %ld timed out), %s", seconds,
        test.produced, test.consumed, test.waits, test.timed_waits, test.timeouts, agree ? "all agree" : "DISAGREE");
    log_line(text);
    return agree ? 0 : 3;
}

} // namespace

// Watchdog: if the window has not been serviced for 3 s while a file is loading, say so in the log (once per stall), with the
// current loading stage, so that a hang can be told apart from slowness in the next report.
DWORD WINAPI watchdog_thread(LPVOID)
{
    bool reported = false;
    for (;;) {
        Sleep(1000);
        DWORD last = g.last_tick_ms;
        if (last == 0) continue;
        DWORD gap = GetTickCount() - last;
        if (gap > 3000 && !reported) { reported = true; log_line("watchdog: the window has not been serviced for " + std::to_string(gap) + " ms (last stage: " + g.last_logged_status + ")"); }
        else if (gap <= 3000) reported = false;
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show)
{
    char exe[MAX_PATH * 2];
    GetModuleFileNameA(nullptr, exe, sizeof exe);
    std::string dir = exe;
    dir.erase(dir.find_last_of('\\') + 1);
    g.log_path = dir + "midibn9x-log.txt";
    g.report_path = dir + "midibn9x-report.txt";
    std::remove(g.log_path.c_str());
    w98_breadcrumb("2 WinMain reached", false);
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        log_line("start; " + win32::describe_os() + "; processor type " + std::to_string(si.dwProcessorType) + ", level " + std::to_string(si.wProcessorLevel) +
            ", revision " + std::to_string(si.wProcessorRevision) + "; build " + MIDIBN_W98_BUILD_ID);
    }
#ifdef MIDIBN_W98_CMOV_EMULATION
    w98_install_cmov_emulation();   // a Pentium or Pentium MMX has no CMOV, which the toolchain's libraries use
#endif
    std::string initial;
    bool no_answer_event = false;
    for (int i = 1; i < __argc; ++i) {
        std::string a = __argv[i];
#ifdef MIDIBN_W98_CMOV_EMULATION
        if (a == "--selftest-cmov") {
            int cases = 0;
            int failures = w98_cmov_selftest(&cases);
            log_line("cmov emulation self-test: " + std::to_string(cases) + " cases, " + std::to_string(failures) + " failures");
            return failures == 0 ? 0 : 3;
        }
#endif
        if (a == "--selftest-cpu") return run_cpu_selftest();
        if (a == "--selftest-wait") return run_wait_selftest();
        if (a == "--selftest-wait-stress") return run_wait_stress(i + 1 < __argc && __argv[i + 1][0] != '-' ? std::max(1, std::atoi(__argv[i + 1])) : 10);
        if (a == "--selftest-crash") { log_line("deliberate illegal instruction (tests the crash recorder)"); __asm__ volatile("ud2"); return 4; }
        if (a == "--auto" && i + 1 < __argc) { g.auto_mode = true; g.auto_file = __argv[++i]; if (i + 1 < __argc && __argv[i + 1][0] != '-') g.auto_seconds = std::atoi(__argv[++i]); }
        else if (a == "--output" && i + 1 < __argc) { ++i; if (std::strcmp(__argv[i], "synth") == 0) g.auto_output_synth = true; else g.auto_output = std::atoi(__argv[i]); }
        else if (a == "--position" && i + 1 < __argc) { g.has_position = std::sscanf(__argv[++i], "%d,%d", &g.px, &g.py) == 2; }
        else if (a == "--no-size-limit") g.no_size_limit = true;
        else if (a == "--no-answer-event") no_answer_event = true;
        else if (a == "--memory-warning-mb" && i + 1 < __argc) g.warning_mb = std::atoi(__argv[++i]);   // test aid: pretend this much RAM/2
        else if (a[0] != '-') initial = a;
    }

    g.files.reset(new win32::Win32FileSystem());
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = g.files.get();
    env.list_devices = [] { return win32::WinMmMidiOutput::enumerate_devices(); };
    env.create_winmm = [] { return std::shared_ptr<platform::MidiOutput>(new win32::WinMmMidiOutput()); };
    // No KDMAPI and no Direct WinMM in this build: the controller never gets a factory for them.
    env.pointer_size = 4;
    env.architecture_limit_bytes = 1024LL * 1024 * 1024;   // the 32-bit judgement uses the normal x86 limit, not the RAM-based warning threshold
    env.x64_alternative = false;                            // there is no x64 Windows 98
    // The large-file question handshake uses a plain Windows event, not the toolchain's condition variable (suspected hang on 98).
    // --no-answer-event (port A test aid) leaves it empty, so the core waits on its condition variable: that proves the
    // replacement waiting code of step A3 on the user's Windows 98.
    if (no_answer_event) log_line("test switch --no-answer-event: the large-file question waits on the condition variable");
    else env.create_answer_event = [] { return std::unique_ptr<platform::WakeEvent>(new win32::Win32WakeEvent(false, false)); };
    {
        MEMORYSTATUS status;
        status.dwLength = sizeof(status);
        GlobalMemoryStatus(&status);
        env.memory_warning_bytes = g.warning_mb > 0 ? static_cast<int64_t>(g.warning_mb) * 1024 * 1024 : static_cast<int64_t>(status.dwTotalPhys) / 2;
    }
    // No live memory reading on Windows 98 (the user's decision of 11-19, Q5): env.private_bytes stays empty. Windows 98
    // cannot measure the program's own memory, and the system-wide figure is not what such a reading means.
    env.wake_ui = [] { if (g.window) PostMessageA(g.window, WM_WAKE, 0, 0); };
    char sep[16];
    if (GetLocaleInfoA(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, sep, sizeof sep) > 0) env.culture.decimal_separator = sep;
    if (GetLocaleInfoA(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, sep, sizeof sep) > 0) env.culture.group_separator = sep;
    g.controller.reset(new app::PlayerController(env));
    log_line("controller created");

    WNDCLASSA wc;
    std::memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    RegisterClassA(&wc);
    RECT r = { 0, 0, 560, 372 };
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    int x = g.has_position ? g.px : CW_USEDEFAULT, y = g.has_position ? g.py : CW_USEDEFAULT;
    CreateWindowExA(0, kClass, kTitle, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, x, y, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
        instance, nullptr);
    if (!g.window) { log_line("window creation failed"); return 1; }
    log_line("window created");
    { DWORD id = 0; HANDLE w = CreateThread(nullptr, 0, watchdog_thread, nullptr, 0, &id); if (w) CloseHandle(w); }
    ShowWindow(g.window, show);
    UpdateWindow(g.window);
    if (g.auto_mode) { g.auto_started = GetTickCount(); open_path_ansi(g.auto_file); }
    else if (!initial.empty()) open_path_ansi(initial);
    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    log_line("closed normally");
    return 0;
}
