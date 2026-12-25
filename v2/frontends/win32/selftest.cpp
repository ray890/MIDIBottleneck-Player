// In-process smoke test of the main window (test-only: --selftest RESULT_FILE --open FIXTURE).
// It drives the real controls with ordinary window messages (button clicks, combo
// selections, system-menu commands), never opens a MIDI device (output None only),
// and writes one PASS/FAIL line per check.
#include "main_window.h"
#include "combo_hover_test.h"   //
#include "stay_in_back.h"
#include "analysis_window.h"   // the self-test of the Analysis zoom buttons reads the graph's view

#include "glue.h"
#include "settings_file.h"   //
#include "win32_timing.h"
#include "thread_report.h"
#include "synth_page.h"

#include "midibn/app/ui_mappings.h"
#include "midibn/app/common_values.h"

#include <commctrl.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace midibn {
namespace ui {

namespace {

struct Report {
    std::string text;
    int failures = 0;
    int checks = 0;
#ifdef MIDIBN_WIN98_BUILD
    int skipped = 0;
    bool skipping = false;   // Windows 98 build: checks of controls hidden by the user's Q1 answer are counted as skipped, not failed
#endif
    void check(bool ok, const std::string& what)
    {
        ++checks;
#ifdef MIDIBN_WIN98_BUILD
        if (skipping) { ++skipped; text += "SKIP (hidden in the 9x window) " + what + "\n"; win32::selftest_progress("SKIP (hidden in the 9x window) " + what); return; }
#endif
        if (!ok) ++failures;
        text += std::string(ok ? "PASS " : "FAIL ") + what + "\n";
        // P21-386HANG5: on disk at once, so after a crash the line after the last one written is the check that was running
        win32::selftest_progress(std::string(ok ? "PASS " : "FAIL ") + what);
        win32::selftest_check_mark(ok, what);   // P21-386FRZ: the VM watch sees which check the self-test has reached
    }
};

void pump(int milliseconds)
{
    DWORD end = GetTickCount() + static_cast<DWORD>(milliseconds);
    MSG message;
    do {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) { PostQuitMessage(0); return; }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(5);
    } while (static_cast<int>(end - GetTickCount()) > 0);
}

bool wait_until(const std::function<bool()>& condition, int timeoutMs)
{
    DWORD end = GetTickCount() + static_cast<DWORD>(timeoutMs);
    while (!condition()) {
        pump(20);
        if (static_cast<int>(end - GetTickCount()) <= 0) return condition();
    }
    return true;
}

RECT rect_in(HWND parent, HWND child)
{
    RECT r;
    GetWindowRect(child, &r);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

bool own_visible_style(HWND window) { return (GetWindowLongW(window, GWL_STYLE) & WS_VISIBLE) != 0; }

bool overlap(const RECT& a, const RECT& b)
{
    RECT i;
    return IntersectRect(&i, &a, &b) != FALSE;
}

} // namespace

// --selftest with --settings FILE: only the remembered-settings checks (the full self-test toggles many options, which would
// rewrite the file). Writes the state the window started in ("start:" lines, in the settings file format), optionally makes
// some changes (--settings-change), then writes the state after them ("after:" lines) and the note shown, if any.
int MainWindow::run_settings_selftest()
{
    flush_accessible_names();
    std::string text;
    auto dump = [&](const char* tag) {
        const std::string body = app::serialize_settings(current_settings());
        text += std::string("[") + tag + "]\n" + body;
    };
    dump("start");
    text += "note=" + controller_->view().file_info + "\n";
    text += std::string("note_on_screen=") + (own_visible_style(info_label_) ? "1" : "0") + "\n";   // a note was only in the file name's tooltip
    text += "output_selected=" + std::to_string(controller_->view().output_selected) + "\n";
    text += "few_cpu_offered=" + std::to_string(midibn::win32::few_cpu_yield_option_available() ? 1 : 0) + " usable=" +
        std::to_string(midibn::win32::usable_logical_processors()) + " few_cpu_on=" + std::to_string(few_cpu_yield_ ? 1 : 0) + "\n";
    if (options_.settings_change) {
        SendMessageW(window_, WM_SYSCOMMAND, CmdScale150, 0);
        SendMessageW(window_, WM_SYSCOMMAND, CmdAlwaysOnTop, 0);
        SendMessageW(window_, WM_SYSCOMMAND, CmdChase, 0);
        SendMessageW(window_, WM_SYSCOMMAND, CmdShowStatistics, 0);
        controller_->set_kdmapi(true);
        const int last = static_cast<int>(controller_->view().output_items.size()) - 1;
        if (last > 0) controller_->select_output(last);
        after_action();
        if (midibn::win32::few_cpu_yield_option_available()) SendMessageW(window_, WM_SYSCOMMAND, CmdFewCpuYield, 0);
        text += "note_after=" + controller_->view().file_info + "\n";
        dump("after");
    }
    if (!options_.result_file.empty()) {
        HANDLE file = CreateFileW(options_.result_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            DWORD written;
            WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            CloseHandle(file);
        }
    }
    return 0;
}

#ifndef MIDIBN_WIN98_BUILD
static DWORD g_autoclose_exit_code = 0xFFFFFFFF;   // the last child's exit code, shown in a failing check's text
// start this program again (output None, no window kept, no sound) and say how long it ran and what its
// report says. The tiny song (one quarter-second note) is written to the temporary folder; nothing of the user's is touched.
static bool autoclose_child(const std::wstring& extraArgs, const std::wstring& tag, DWORD& elapsedMs, std::string& report)
{
    wchar_t temp[MAX_PATH] = L"", self[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring dir = temp;
    // the file names carry this process's id, so two self-tests running at once on one PC (two builds, two helpers) never
    // delete or read each other's song and report (the fixed names "a" and "b" were shared by every self-test on the PC).
    const std::wstring unique = tag + L"-" + std::to_wstring(static_cast<unsigned long>(GetCurrentProcessId()));
    const std::wstring mid = dir + L"mb-autoclose-" + unique + L".mid", rep = dir + L"mb-autoclose-" + unique + L".txt";
    g_autoclose_exit_code = 0xFFFFFFFF;
    static const unsigned char kSong[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 1, 0xE0, 'M', 'T', 'r', 'k', 0, 0, 0, 13,
        0x00, 0x90, 0x3C, 0x64, 0x81, 0x70, 0x80, 0x3C, 0x40, 0x00, 0xFF, 0x2F, 0x00 };
    HANDLE f = CreateFileW(mid.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    WriteFile(f, kSong, sizeof(kSong), &w, nullptr);
    CloseHandle(f);
    DeleteFileW(rep.c_str());
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" --open \"" + mid + L"\" --report \"" + rep + L"\" " + extraArgs;
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWMINNOACTIVE;
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    const DWORD t0 = GetTickCount();
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { DeleteFileW(mid.c_str()); return false; }
    const bool done = WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0;
    elapsedMs = GetTickCount() - t0;
    if (done) GetExitCodeProcess(pi.hProcess, &g_autoclose_exit_code);
    if (!done) TerminateProcess(pi.hProcess, 9);   // our own child, found by its handle
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    report.clear();
    if (FILE* rf = _wfopen(rep.c_str(), L"rb")) {
        char chunk[512];
        size_t n;
        while ((n = std::fread(chunk, 1, sizeof(chunk), rf)) > 0) report.append(chunk, n);
        std::fclose(rf);
    }
    DeleteFileW(mid.c_str());
    DeleteFileW(rep.c_str());
    return done;
}
#endif

// ---- the song submenu's own test files, written to the temporary folder
static std::string song_test_midi(int format, const std::vector<std::string>& names)   // one track each, one note; track i is a quarter note times i + 1 long
{
    std::string s("MThd\0\0\0\6\0", 9);
    s += static_cast<char>(format); s += '\0'; s += static_cast<char>(names.size()); s += '\x01'; s += '\xE0';
    for (size_t i = 0; i < names.size(); ++i) {
        std::string t("\0\xFF\x03", 3);
        const size_t n = names[i].size();
        if (n > 127) t += static_cast<char>(0x80 | (n >> 7));
        t += static_cast<char>(n & 127);
        t += names[i];
        t.append("\0\x90\x3C\x64", 4);
        const size_t ticks = 480 * (i + 1);
        t += static_cast<char>(0x80 | (ticks >> 7)); t += static_cast<char>(ticks & 127);
        t.append("\x80\x3C\x40\0\xFF\x2F\0", 7);
        s += "MTrk"; s += '\0'; s += '\0'; s += static_cast<char>(t.size() >> 8); s += static_cast<char>(t.size() & 255);
        s += t;
    }
    return s;
}

static std::string song_test_zip(const std::vector<std::pair<std::string, std::string>>& files)   // stored, not packed
{
    auto le = [](std::string& to, unsigned long v, int bytes) { for (int i = 0; i < bytes; ++i) to += static_cast<char>((v >> (8 * i)) & 255); };
    std::string out, directory;
    for (const auto& f : files) {
        unsigned long crc = 0xFFFFFFFFul;
        for (char ch : f.second) { crc ^= static_cast<unsigned char>(ch); for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320ul : 0); }
        crc = (crc ^ 0xFFFFFFFFul) & 0xFFFFFFFFul;
        std::string common;
        le(common, 20, 2); le(common, 0, 2); le(common, 0, 2); le(common, 0, 2); le(common, 0x21, 2); le(common, crc, 4);
        le(common, static_cast<unsigned long>(f.second.size()), 4); le(common, static_cast<unsigned long>(f.second.size()), 4);
        le(common, static_cast<unsigned long>(f.first.size()), 2); le(common, 0, 2);
        const unsigned long at = static_cast<unsigned long>(out.size());
        out += std::string("PK\3\4", 4) + common + f.first + f.second;
        directory += std::string("PK\1\2\x14\0", 6) + common;
        le(directory, 0, 2); le(directory, 0, 2); le(directory, 0, 2); le(directory, 0, 4); le(directory, at, 4);
        directory += f.first;
    }
    const unsigned long at = static_cast<unsigned long>(out.size());
    out += directory + std::string("PK\5\6\0\0\0\0", 8);
    le(out, static_cast<unsigned long>(files.size()), 2); le(out, static_cast<unsigned long>(files.size()), 2);
    le(out, static_cast<unsigned long>(directory.size()), 4); le(out, at, 4); le(out, 0, 2);
    return out;
}

static std::string song_menu_text(HMENU sys)   // the third entry's submenu as it is: "title|*ticked|other", or "" when the third entry is another one
{
    wchar_t text[256] = L"";
    HMENU sub = GetSubMenu(sys, 2);
    if (sub == nullptr) return std::string();
    GetMenuStringW(sys, 2, text, 256, MF_BYPOSITION);
    std::string s = U(text);
    for (int i = 0; i < GetMenuItemCount(sub); ++i) {
        text[0] = 0;
        GetMenuStringW(sub, static_cast<UINT>(i), text, 256, MF_BYPOSITION);
        s += ((GetMenuState(sub, static_cast<UINT>(i), MF_BYPOSITION) & MF_CHECKED) != 0 ? "|*" : "|") + U(text);
    }
    return s;
}

int MainWindow::run_selftest()
{
    if (!options_.settings_path.empty() || options_.settings_default) return run_settings_selftest();
    flush_accessible_names();   // DD-058: normally done from the first idle moment; the self-test never pumps messages first
    win32::selftest_progress_file(options_.result_file);   // P21-386HANG5: each check's line is appended as it is made; rewritten whole at the end
    win32::selftest_marks_file(options_.selftest_marks);   // P21-386FRZ: long steps' progress marks for the VM watch
    Report r;
    const std::wstring fixture = options_.open_file;
    // ---- controls exist
    struct Named { const char* name; HWND window; };
    Named named[] = {
        { "Open MIDI", open_ }, { "file name", file_label_ }, { "file info", info_label_ }, { "output combo", output_ },
        { "KDMAPI check", kdmapi_ }, { "queue check", queue_check_ }, { "queue value", queue_value_ }, { "overflow combo", overflow_ },
        { "rate combo", rate_ }, { "processing value", processing_value_ }, { "rate slider", slider_ }, { "timeline", timeline_ },
        { "Play", play_ }, { "Stop", stop_ }, { "-5 sec", back5_ }, { "+5 sec", forward5_ }, { "Analysis", analysis_ }, { "Reset statistics", reset_ },
        { "statistics", stats_ }, { "state", state_ }
    };
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); ++i) r.check(named[i].window != nullptr && IsWindow(named[i].window), std::string("control exists: ") + named[i].name);

    // the synth page lets only keyboard messages reach the dialog manager (a title-bar click used to hang the window)
    r.check(!win32::synth_page_hook_takes_message(WM_NCLBUTTONDOWN) && !win32::synth_page_hook_takes_message(WM_LBUTTONUP) &&
            !win32::synth_page_hook_takes_message(WM_MOUSEMOVE) && !win32::synth_page_hook_takes_message(WM_SYSCOMMAND) &&
            win32::synth_page_hook_takes_message(WM_KEYDOWN) && win32::synth_page_hook_takes_message(WM_SYSKEYDOWN) && win32::synth_page_hook_takes_message(WM_CHAR),
        "synth page: only keyboard messages go to the dialog manager (title-bar click hang)");
    {   // Dropped is the sum of its parts; LIMIT counts limited blocks
        std::string why;
        const bool ok_ = win32::synth_page_selftest_figures(why);
        r.check(ok_, "synth page: Dropped equals the sum of its parts, LIMIT counts limited blocks " + why);
    }

    {   // the status line (decision 12) reads the synth page's own figures
        std::string why;
        const bool ok_ = win32::synth_page_selftest_status_line(why);
        r.check(ok_, "synth page: the status line reads the page's figures " + why);
    }

    {   // every synth/settings form opens on the main window's monitor, never the primary one by default
        std::string why;
        const bool ok_ = win32::synth_form_selftest_placement(window_, why);   // first the check, then its reason: written as one call, the text was put together before the check had run
        r.check(ok_, "synth windows: an ownerless and an owned form open on the main window's monitor " + why);
        std::string why2;
        const bool ok2_ = win32::synth_page_selftest_window_place(window_, why2);
        r.check(ok2_, "synth windows: the Sonivox window opens on the main window's monitor " + why2);
    }

    {   // a test's "--synth-set fm.s0400=32" plays at 32 notes (Trial 18's Pentium played those runs at 16)
        std::string why;
        const bool ok_ = win32::synth_page_selftest_explicit_fm_voices(why);   // called first: the reason used to be read before the check had set it
        r.check(ok_, "FM: a voice limit given with --synth-set is applied, an old saved 32 still moves once " + why);
    }

    {   // row 3: the Synth page timer's remembered answer follows a refill of the output list
        std::string why;
        const bool ok_ = win32::synth_page_selftest_answer_memo(why);
        r.check(ok_, "synth page: a refill of the output list with the same count and another name at the same line changes the timer's answer " + why);
    }

    {   // a synth window taller than its screen scrolls with its bottom buttons pinned; a short one is unchanged
        std::string why;
        const bool ok_ = win32::synth_form_selftest_fit(why);   // (as above: the reason used to be read before the check had set it)
        r.check(ok_, "synth windows: a form taller than the screen scrolls with its bottom buttons visible, a short one keeps its size " + why);
    }

    {   // the list of common values of a number box
        std::string why;
        const bool ok_ = win32::synth_page_selftest_common_values(why);
        r.check(ok_, "synth page: a number box's list of common values (default marked, a pick fills the box as typed, Custom focuses it) " + why);
    }

    {   // the "not enough free memory" sentence is not overwritten by the refresh after Apply
        std::string why;
        const bool ok_ = win32::synth_page_selftest_no_memory(why);
        r.check(ok_, "synth page: when Apply cannot get the memory, the sentence stays until the size changes " + why);
    }

    {   // the Sonivox window's columns (1, 2, 3, 1 by width), no overlaps, pinned header and footer
        std::string why;
        const bool ok_ = win32::synth_page_selftest_layout(why);
        r.check(ok_, "synth page: the window shows 1, 2 and 3 columns by its width, no setting controls overlap, header and footer stay clear " + why);
    }

    {   // the message at the bottom of the Sonivox page
        std::string why;
        const bool ok_ = win32::synth_page_selftest_message_rows(why);
        r.check(ok_, "synth page: a long message at the bottom is shown whole, a short one gives the rows back " + why);
    }

#ifdef MIDIBN_FM_OUTPUT
    {   // the FM window's controls reach the engine, are saved and reloaded
        std::string why;
        const bool ok_ = win32::synth_page_selftest_fm(why);
        r.check(ok_, "FM synth window: its settings reach the engine after the sound thread applies them, are saved at once and reloaded, and every control is inside the window " + why);
    }
#endif

    {   // Voice limit and Reverb Amount scrub-or-type boxes reach the settings; Amount greyed while Reverb is Off
        std::string why;
        const bool ok_ = win32::synth_page_selftest_fields(why);
        r.check(ok_, "synth page: the Voice limit and Reverb Amount boxes set their values, held in range; Amount is greyed while Reverb is Off " + why);
    }

    {   // ADVANCED closed at first, opens and closes the Keep up box, the state is saved and restored
        std::string why;
        win32::selftest_mark("selftest synth page ADVANCED start");
        const bool ok_ = win32::synth_page_selftest_advanced(why);
        win32::selftest_mark("selftest synth page ADVANCED done");
        r.check(ok_, "synth page: ADVANCED is closed at first, hides and shows Keep up under heavy load, and its state is saved " + why);
    }
    const app::PlayerView& v0 = controller_->view();
    r.check(v0.output_items.size() >= 1 && v0.output_items[0] == "None", "output list starts with None");
    r.check(!v0.play_enabled, "Play disabled with no file");
    r.check(v0.rate_choice == app::RateModelChoice::None, "Rate model starts at None");
    r.check(v0.queue_value.value == 2000 && v0.queue_value.minimum == 1 && v0.queue_value.maximum == 1000000, "queue limit defaults 2000 in 1..1,000,000");
    r.check(v0.overflow_items.size() == 6, "six overflow choices");

    // ---- load
    controller_->open_file(U(fixture));
    after_action();
    // a file that cannot be opened reports its error from the loader thread; stop waiting as soon as the message is logged (no box)
    wait_until([&] { handle_wake(); show_pending_messages(); return controller_->has_song() || controller_->last_load_failed(); }, 20000);
    if (!controller_->has_song() && controller_->last_load_failed()) {   // the file did not open (REVIEW7 2: only its load error counts): fail now, no 20 s wait
        r.check(false, "file loads: " + U(fixture) + " did not open (" + messages_last_logged() + ")");
        r.text += "SELFTEST: FAIL (1 failure; the --open file could not be opened)\n";
        if (!options_.result_file.empty()) {
            HANDLE file = CreateFileW(options_.result_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) { DWORD written; WriteFile(file, r.text.data(), static_cast<DWORD>(r.text.size()), &written, nullptr); CloseHandle(file); }
        }
        return 1;
    }
    bool loaded = wait_until([&] { return controller_->has_song(); }, 20000);
    r.check(loaded, "file loads");
    handle_wake();
    const app::PlayerView& v1 = controller_->view();
    r.check(v1.play_enabled, "Play enabled after load");
    r.check(!v1.file_info.empty(), "file information shown");
    r.check(v1.duration_us > 0, "duration known");
    r.check(IsWindowEnabled(play_) != FALSE, "Play button enabled");

    // ---- a file dropped on any control loads (WM_DROPFILES is forwarded to the main window)
    {
        size_t bytes = sizeof(DROPFILES) + (fixture.size() + 2) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GHND, bytes);
        DROPFILES* drop = static_cast<DROPFILES*>(GlobalLock(memory));
        drop->pFiles = sizeof(DROPFILES);
        drop->fWide = TRUE;
        wchar_t* names = reinterpret_cast<wchar_t*>(reinterpret_cast<char*>(drop) + sizeof(DROPFILES));
        for (size_t i = 0; i < fixture.size(); ++i) names[i] = fixture[i];
        GlobalUnlock(memory);
        controller_->open_file(U(fixture));   // replace with the same file first so the drop has something to replace
        wait_until([&] { return controller_->has_song(); }, 20000);
        SendMessageW(stats_, WM_DROPFILES, reinterpret_cast<WPARAM>(memory), 0);
        r.check(controller_->loading(), "dropping a MIDI file on a control starts loading");
        r.check(wait_until([&] { return controller_->has_song(); }, 20000), "the dropped file finishes loading");
        handle_wake();
    }

    // ---- the large-file warning: Continue loads, Cancel does not
    {
        controller_->set_force_large_file_checks_for_tests(true, true);
        SetTimer(window_, 6, 100, nullptr);
        test_dialog_answer_ = 1;
        test_dialog_seen_ = false;
        controller_->open_file(U(fixture));
        r.check(wait_until([&] { return controller_->has_song(); }, 20000), "Continue at the large-file warning loads the file");
        r.check(test_dialog_seen_, "the large-file warning was shown");
        test_dialog_answer_ = 2;
        test_dialog_seen_ = false;
        controller_->open_file(U(fixture));
        wait_until([&] { return !controller_->loading(); }, 20000);
        handle_wake();
        r.check(test_dialog_seen_ && !controller_->has_song(), "Cancel at the large-file warning loads nothing");
        controller_->take_messages();
        KillTimer(window_, 6);
        test_dialog_answer_ = 0;
        controller_->set_force_large_file_checks_for_tests(false, false);
        controller_->open_file(U(fixture));
        r.check(wait_until([&] { return controller_->has_song(); }, 20000), "the file loads again without the warning");
        handle_wake();
    }

    // ---- layout sanity at several widths, scales and styles
    struct Case { int scale; int width; int borderless; };
    // every frame style (-1 = the native frame) in both layouts (790 standard, 560 compact) at 100, 75 and 50 %
    // and at the other scales, so the Direct WinMM checkbox and the playback state text are checked in every layout.
    std::vector<Case> cases;
    {
        const Case extra[] = { { 100, 600, -1 }, { 100, 450, -1 }, { 150, 1100, -1 }, { 50, 500, -1 }, { 75, 420, -1 }, { 200, 1500, -1 },
            { 125, 790, -1 }, { 125, 560, -1 }, { 150, 560, 1 }, { 200, 560, -1 }, { 200, 790, 1 } };
        const int scales[] = { 100, 75, 50 };
        for (size_t si = 0; si < 3; ++si)
            for (int style = -1; style < kBorderlessStyleCount; ++style) {   // styles 3 and 4 too
                Case std_ = { scales[si], 790, style }, compact = { scales[si], 560, style };
                cases.push_back(std_);
                cases.push_back(compact);
            }
        for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); ++i) cases.push_back(extra[i]);
    }
    for (size_t c = 0; c < cases.size(); ++c) {
        const Case& k = cases[c];
        if (borderless_) set_borderless(false);
        set_scale(k.scale);
        if (k.borderless >= 0) { set_borderless_style(static_cast<BorderlessStyle>(k.borderless)); set_borderless(true); }
        // set the client width
        RECT w, cl;
        GetWindowRect(window_, &w);
        GetClientRect(window_, &cl);
        int nc = (w.right - w.left) - cl.right;
        int target = std::max(ctx_.px(416) + 1, ctx_.px(k.width) / std::max(1, ctx_.scale_percent()) * 100 / std::max(1, 100));
        (void)target;
        int clientWidth = k.width * ctx_.dpi() / 96 * k.scale / 100;
        SetWindowPos(window_, nullptr, 0, 0, clientWidth + nc, w.bottom - w.top, ::midibn::back::swp(SWP_NOMOVE | SWP_NOZORDER));   //
        pump(60);
        relayout();
        GetClientRect(window_, &cl);
        std::string label = "scale " + std::to_string(k.scale) + " width " + std::to_string(k.width) + " style " + std::to_string(k.borderless);
        bool inside = true, noOverlap = true;
        std::vector<HWND> ids;
        HWND visibleControls[] = { open_, file_label_, output_label_, output_, direct_, kdmapi_, state_, queue_check_, queue_value_, overflow_, rate_, slider_,
            timeline_, play_, stop_, back5_, forward5_, analysis_, reset_, stats_ };
        std::vector<RECT> rects;
        std::string insideWho, overlapWho;
        for (size_t i = 0; i < sizeof(visibleControls) / sizeof(visibleControls[0]); ++i) {
            HWND h = visibleControls[i];
            if (!own_visible_style(h)) continue;
            RECT rr = rect_in(window_, h);
            if (rr.left < 0 || rr.top < 0 || rr.right > cl.right || rr.bottom > cl.bottom) { inside = false; insideWho += std::to_string(i) + " "; }
            rects.push_back(rr);
            ids.push_back(h);
        }
        for (size_t a = 0; a < rects.size(); ++a)
            for (size_t b = a + 1; b < rects.size(); ++b) {
                // The combo boxes' rectangles include only the closed height; labels are skipped.
                if (overlap(rects[a], rects[b])) { noOverlap = false; overlapWho += std::to_string(a) + "/" + std::to_string(b) + " "; }
            }
        {   // the checkbox and the playback state text fit their rectangles (measured, never clipped) and keep their places
            RECT dr = rect_in(window_, direct_), kr = rect_in(window_, kdmapi_), orr = rect_in(window_, output_), sr = rect_in(window_, state_);
            RECT pg = rect_in(window_, group_[2]);
            int widest = 0;
            for (const wchar_t* word : { L"Stopped", L"Playing", L"Paused", L"Completed" }) widest = std::max(widest, ctx_.text_width(word));
#ifdef MIDIBN_WIN98_BUILD
            r.skipping = true;
#endif
            r.check(own_visible_style(direct_) && ctx_.text_width(L"Direct WinMM") + ctx_.check_box_space() <= dr.right - dr.left &&
                    dr.right <= kr.left && dr.left >= orr.right && dr.top < kr.bottom && dr.bottom > kr.top,
                "Direct WinMM checkbox fits, left of KDMAPI, clear of the output list: " + label);
#ifdef MIDIBN_WIN98_BUILD
            r.skipping = false;
#endif
            r.check(own_visible_style(state_) && widest <= sr.right - sr.left && sr.top >= pg.top && sr.bottom <= pg.top + ctx_.px(40) &&
                    sr.left > pg.left + ctx_.text_width(L"Playback") + ctx_.px(10) && sr.right <= pg.right,
                "playback state text fits on the Playback heading line, clear of the heading: " + label);
        }
        r.check(inside, "controls inside client: " + label + " [" + insideWho + "]");
        r.check(noOverlap, "controls do not overlap: " + label + " [" + overlapWho + "]");
        RECT w2;
        GetWindowRect(window_, &w2);
        r.check(w2.bottom - w2.top == required_outer_height_, "window height equals the required height: " + label);
        {
            // the file information is either fully visible (every line's measured width fits its rectangle) or
            // moved into the file name's tooltip (and hidden); it is never clipped.
            RECT ir = rect_in(window_, info_label_);
            wchar_t text[512] = L"";
            GetWindowTextW(info_label_, text, 512);
            std::wstring t = text;
            int widest = 0;
            for (size_t cut = 0; cut <= t.size();) {
                size_t next = t.find_first_of(L"\r\n", cut);
                widest = std::max(widest, ctx_.text_width(t.substr(cut, next == std::wstring::npos ? std::wstring::npos : next - cut)));
                if (next == std::wstring::npos) break;
                cut = next + 1;
            }
            bool shown = own_visible_style(info_label_);
            r.check(t.empty() || (shown && widest <= ir.right - ir.left) || (!shown && info_in_file_tooltip_),
                "file information fully visible or in the file name's tooltip: " + label);
        }
    }
    if (borderless_) set_borderless(false);
    set_scale(100);
    set_borderless_style(BorderlessStyle::ClassicStrip);

    // ---- Rate model choices
    for (int i = 0; i < app::kRateModelChoiceCount; ++i) {
        SendMessageW(rate_, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
        SendMessageW(window_, WM_COMMAND, MAKEWPARAM(IdRate, CBN_SELCHANGE), reinterpret_cast<LPARAM>(rate_));
        const app::PlayerView& v = controller_->view();
        r.check(v.rate_choice == rate_index_to_choice(i), "rate model " + std::to_string(i) + " selected");
        r.check((v.processing_value.visible) == (i != 0), "rate model " + std::to_string(i) + " value field visibility");
    }
    SendMessageW(rate_, CB_SETCURSEL, 0, 0);
    SendMessageW(window_, WM_COMMAND, MAKEWPARAM(IdRate, CBN_SELCHANGE), reinterpret_cast<LPARAM>(rate_));

    // ---- typing into the numeric fields (click, type, Enter) and the arrow keys
    auto type_into = [&](HWND field, const wchar_t* text) {
        SendMessageW(field, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
        SendMessageW(field, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
        SetWindowTextW(field, text);
        SendMessageW(field, WM_KEYDOWN, VK_RETURN, 0);
        SendMessageW(field, WM_CHAR, VK_RETURN, 0);
    };
    SendMessageW(queue_check_, BM_CLICK, 0, 0);
    r.check(controller_->view().queue_value.enabled, "queue limit check enables the value field");
    type_into(queue_value_, L"500");
    r.check(controller_->view().queue_value.value == 500 && controller_->engine().queue_length_limit() == 500, "typing 500 sets the queue limit");
    type_into(queue_value_, L"99999999");
    r.check(controller_->view().queue_value.value == 500, "an out-of-range value is rejected");
    SendMessageW(queue_value_, WM_KEYDOWN, VK_UP, 0);
    r.check(controller_->view().queue_value.value == 600, "Up arrow adds 100");
    {   // without a visual style a number box is white (greyed: the face colour) with a sunken edge, its digits stay in place and
        // clear of the edge, and it follows a change of the look while the program runs (switched for this process only)
        HMODULE ux = LoadLibraryW(L"uxtheme.dll");   // absent on Windows 95, 98 and 2000: always the classic look
        typedef DWORD (WINAPI* GetPropsFn)();
        typedef void (WINAPI* SetPropsFn)(DWORD);
        GetPropsFn get_props = ux ? reinterpret_cast<GetPropsFn>(GetProcAddress(ux, "GetThemeAppProperties")) : nullptr;
        SetPropsFn set_props = ux ? reinterpret_cast<SetPropsFn>(GetProcAddress(ux, "SetThemeAppProperties")) : nullptr;
        struct Shot { RECT box; std::vector<COLORREF> px; int w, h; COLORREF at(int x, int y) const { return px[static_cast<size_t>(y * w + x)]; } };
        auto shot = [&] {
            Shot s;
            GetWindowRect(queue_value_, &s.box);
            s.w = s.box.right - s.box.left; s.h = s.box.bottom - s.box.top;
            HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
            HBITMAP bitmap = CreateCompatibleBitmap(screen, s.w, s.h);
            HGDIOBJ old = SelectObject(dc, bitmap);
            if (GetVersion() & 0x80000000u) {   // Windows 95/98: a box that draws itself into a picture leaves its edge's width out there; from the screen
                SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                RedrawWindow(queue_value_, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ERASE | RDW_UPDATENOW);
                BitBlt(dc, 0, 0, s.w, s.h, screen, s.box.left, s.box.top, SRCCOPY);
                SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            else SendMessageW(queue_value_, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
            for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) s.px.push_back(GetPixel(dc, x, y));
            SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr, screen);
            return s;
        };
        auto grey = [](COLORREF c) { return GetRValue(c) + GetGValue(c) + GetBValue(c); };
        const DWORD props = get_props ? get_props() : 0;
        const Shot before = shot();
        HWND list = FindWindowExW(window_, nullptr, L"COMBOBOX", nullptr);
        if (ui::number_boxes_classic() || !list) r.check(list != nullptr, "a drop-down list to compare the number box with");
        else {   // with a visual style the number box has the thin edge of the drop-down lists, in each of their states
            auto list_edge = [&](bool enabled) {
                const BOOL was = IsWindowEnabled(list);
                EnableWindow(list, enabled);
                RECT lr;
                GetWindowRect(list, &lr);
                const int w = lr.right - lr.left, h = lr.bottom - lr.top;
                HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
                HBITMAP bitmap = CreateCompatibleBitmap(screen, w, h);
                HGDIOBJ old = SelectObject(dc, bitmap);
                COLORREF c = CLR_INVALID;
                for (int i = 0; i < 40; ++i) {   // (the list fades to its new state)
                    SendMessageW(list, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
                    c = GetPixel(dc, 0, h / 2);
                    Sleep(10);
                }
                SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr, screen);
                EnableWindow(list, was);
                return c;
            };
            auto ring = [](const Shot& s, COLORREF c) {
                int same = 0;
                for (int x = 0; x < s.w; ++x) same += (s.at(x, 0) == c) + (s.at(x, s.h - 1) == c);
                for (int y = 1; y < s.h - 1; ++y) same += (s.at(0, y) == c) + (s.at(s.w - 1, y) == c);
                return same == 2 * s.w + 2 * (s.h - 2);
            };
            const COLORREF on = list_edge(true), off = list_edge(false);
            r.check(ring(before, on) && on != ui::scrub_field_back_color(true), "the number box has the drop-down lists' edge on all four sides");
            EnableWindow(queue_value_, FALSE);
            const Shot greyed = shot();
            EnableWindow(queue_value_, TRUE);
            r.check(ring(greyed, off), "a greyed number box has a greyed drop-down list's edge");
            SendMessageW(queue_value_, WM_MOUSEMOVE, 0, MAKELPARAM(3, 3));
            const Shot hot = shot();
            SendMessageW(queue_value_, WM_MOUSELEAVE, 0, 0);
            const bool vista = (GetVersion() & 0xFF) >= 6;   // on Windows XP a drop-down list keeps its edge colour under the mouse
            r.check(ring(hot, hot.at(0, 0)) && (hot.at(0, 0) != before.at(0, 0) || !vista) && shot().px == before.px, "the mouse over a number box colours its whole edge, and leaving it gives the old look back");
            const LRESULT hit = SendMessageW(queue_value_, WM_NCHITTEST, 0, MAKELPARAM(before.box.left, before.box.top));
            r.check(hit == HTCLIENT, "the edge belongs to the number box for the mouse");
        }
        if (set_props) { set_props(0); SendMessageW(queue_value_, WM_THEMECHANGED, 0, 0); }
        const Shot classic = shot();
        const int up = before.box.top - classic.box.top;   // 1 at the smallest scale: the box is a pixel higher, the number is not
        r.check(up >= 0 && up <= 1 && classic.w == before.w && classic.h == before.h, "classic look: the number box keeps its size");
        r.check(ui::scrub_field_back_color(true) == GetSysColor(COLOR_WINDOW) && ui::scrub_field_back_color(false) == GetSysColor(COLOR_BTNFACE),
                "classic look: number boxes have the window colour, greyed ones the face colour");
        const COLORREF shadow = GetSysColor(COLOR_BTNSHADOW), light = GetSysColor(COLOR_BTNHIGHLIGHT);
        r.check(classic.at(0, 2) == shadow && classic.at(2, 0) == shadow && classic.at(classic.w - 1, 2) == light && classic.at(1, classic.h - 1) == light,
                "classic look: the number box has a sunken edge");
        const int edge = classic.at(1, 2) == GetSysColor(COLOR_3DDKSHADOW) ? 2 : 1;
        int moved = 0, touching = 0, ink = 0;
        for (int y = 2; y < before.h - 2; ++y)
            for (int x = 2; x < before.w - 2; ++x) {
                const bool was = grey(before.at(x, y)) < 330, is = y + up < classic.h && grey(classic.at(x, y + up)) < 330;
                if (was) ++ink;
                if (was != is) ++moved;
            }
        for (int x = edge; x < classic.w - edge; ++x) if (grey(classic.at(x, edge)) < 330) ++touching;
        r.check(ink > 0 && moved == 0, "classic look: the number stays where it was (" + std::to_string(ink) + " dark pixels, " + std::to_string(moved) + " moved)");
        r.check(touching == 0, "classic look: a free row between the edge and the digits (" + std::to_string(touching) + " dark pixels in it)");
        {   // one free row above the text line, as at the 50 % scale: a thin edge, whole at the bottom too, and all of the number's pixels
            const int lh = ctx_.font_height() + 2, wide = classic.w;
            wchar_t text[32] = {};
            GetWindowTextW(queue_value_, text, 32);
            ui::scrub_field_lift(queue_value_, lh);
            SetWindowPos(queue_value_, nullptr, 0, 0, wide, lh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            SetWindowTextW(queue_value_, L"2,0");
            const Shot low = shot();
            int white = 0, dark = 0;
            for (int x = 0; x < low.w; ++x) { if (low.at(x, lh - 1) == light) ++white; if (grey(low.at(x, lh - 1)) < 330) ++dark; }
            r.check(low.at(0, 2) == shadow && low.at(1, 2) != GetSysColor(COLOR_3DDKSHADOW) && white >= low.w - 4 && white + dark >= low.w - 3,
                    "classic look, low box: a thin edge with its bottom line (" + std::to_string(white) + " of " + std::to_string(low.w) + " pixels, " + std::to_string(dark) + " of the number)");
            SetWindowTextW(queue_value_, text);
            const int full = classic.h;
            ui::scrub_field_lift(queue_value_, full);
            SetWindowPos(queue_value_, nullptr, 0, 0, wide, full, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (set_props) { set_props(props); SendMessageW(queue_value_, WM_THEMECHANGED, 0, 0); }
        const Shot after = shot();
        r.check(after.px == before.px && EqualRect(&after.box, &before.box), "the number box is as before when the look changes back");
        if (ux) FreeLibrary(ux);
    }
    {   // a drop-down arrow beside a field with a list while it is typing; gone when typing ends
        r.check(ui::scrub_field_arrow(queue_value_) == nullptr, "no drop-down arrow before typing");
        SendMessageW(queue_value_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
        SendMessageW(queue_value_, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
        HWND arrow = ui::scrub_field_arrow(queue_value_);
        RECT f = {}, a = {};
        if (arrow) { GetWindowRect(queue_value_, &f); GetWindowRect(arrow, &a); }
        r.check(arrow != nullptr && a.left == f.right && a.top == f.top && a.bottom == f.bottom && a.right > a.left, "typing in a field with a list shows the drop-down arrow right of the box");
        if (arrow) {   // the arrow itself is there at every height (at the 50 % scale the button had only its two tips): in the
                       // button's middle something clearly darker than the face stands in at least two rows
            const int width = a.right - a.left, heights[] = { 11, 13, 16, 22, 33 };
            for (int k = 0; k < 5; ++k) {
                SetWindowPos(arrow, nullptr, 0, 0, width, heights[k], SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
                HBITMAP bitmap = CreateCompatibleBitmap(screen, width, heights[k]);
                HGDIOBJ old = SelectObject(dc, bitmap);
                SendMessageW(arrow, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
                int rows = 0;
                for (int y = 2; y < heights[k] - 2; ++y) {
                    bool dark = false;
                    for (int x = width / 5; x < width - width / 5; ++x) { const COLORREF c = GetPixel(dc, x, y); if (GetRValue(c) + GetGValue(c) + GetBValue(c) < 450) dark = true; }
                    if (dark) ++rows;
                }
                SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr, screen);
                r.check(rows >= 2, "the drop-down button " + std::to_string(heights[k]) + " pixels high shows its arrow (" + std::to_string(rows) + " rows)");
            }
        }
        SendMessageW(queue_value_, WM_KEYDOWN, VK_ESCAPE, 0);
        r.check(ui::scrub_field_arrow(queue_value_) == nullptr, "Escape hides the drop-down arrow");
        SendMessageW(queue_value_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
        SendMessageW(queue_value_, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
        SendMessageW(queue_value_, WM_KEYDOWN, VK_RETURN, 0);
        r.check(ui::scrub_field_arrow(queue_value_) == nullptr, "Enter hides the drop-down arrow");
    }
    {   // Return through the dialog loop's IsDialogMessageW starts typing in a number field (it used to be consumed as "default button")
        SendMessageW(queue_check_, BM_CLICK, 0, 0);   // enable the field
        MSG key = {};
        key.hwnd = queue_value_; key.message = WM_KEYDOWN; key.wParam = VK_RETURN; key.lParam = 0;
        const BOOL handled = IsDialogMessageW(window_, &key);
        r.check(handled && (GetWindowLongW(queue_value_, GWL_STYLE) & ES_READONLY) == 0, "Return sent through the dialog loop starts typing in a number field");
        SendMessageW(queue_value_, WM_KEYDOWN, VK_ESCAPE, 0);
        SendMessageW(queue_check_, BM_CLICK, 0, 0);
    }
    SendMessageW(queue_check_, BM_CLICK, 0, 0);
    SendMessageW(rate_, CB_SETCURSEL, 1, 0);
    SendMessageW(window_, WM_COMMAND, MAKEWPARAM(IdRate, CBN_SELCHANGE), reinterpret_cast<LPARAM>(rate_));
    type_into(processing_value_, L"0.250");   // the box is in milliseconds
    r.check(controller_->engine().processing_microseconds() == 250, "typing 0.250 (ms) sets the processing time of 250 us");
    r.check(controller_->view().slider_value == app::microseconds_to_slider(250), "the slider follows the typed value");
    SendMessageW(slider_, TBM_SETPOS, TRUE, 6000);
    SendMessageW(window_, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 6000), reinterpret_cast<LPARAM>(slider_));
    r.check(controller_->engine().processing_microseconds() == app::slider_to_microseconds(6000), "the slider sets the processing time");
    {   // a press on the marker at 90 %, 95 % and 100 % of the track grabs it, and dragging moves it (window messages, no real mouse)
        RECT sc;
        GetClientRect(slider_, &sc);
        const int span = sc.right - 16;   // the click mapping's usable width (8 px edge each side)
        const int fractions[3] = { 90, 95, 100 };
        for (int f : fractions) {
            const int startX = 8 + span * f / 100;
            SendMessageW(slider_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(startX, 10));
            const int atPress = static_cast<int>(SendMessageW(slider_, TBM_GETPOS, 0, 0));
            const int towardsX = 8 + span * 50 / 100;
            SendMessageW(slider_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(towardsX, 10));
            const int afterDrag = static_cast<int>(SendMessageW(slider_, TBM_GETPOS, 0, 0));
            SendMessageW(slider_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(startX, 10));
            const int backAgain = static_cast<int>(SendMessageW(slider_, TBM_GETPOS, 0, 0));
            SendMessageW(slider_, WM_LBUTTONUP, 0, MAKELPARAM(startX, 10));
            const int moved = static_cast<int>(SendMessageW(slider_, TBM_GETPOS, 0, 0));
            const std::string label = "Rate model slider, " + std::to_string(f) + " %: ";
            r.check(atPress >= (f == 90 ? 8500 : 9000), label + "press puts the marker at the pointer");
            r.check(afterDrag > 4000 && afterDrag < 6000, label + "drag moves the marker with the pointer");
            r.check(backAgain == atPress && moved == atPress, label + "drag back and release keep following the pointer");
            r.check(GetCapture() != slider_, label + "release lets go of the mouse");
        }
    }
    SendMessageW(rate_, CB_SETCURSEL, 0, 0);
    SendMessageW(window_, WM_COMMAND, MAKEWPARAM(IdRate, CBN_SELCHANGE), reinterpret_cast<LPARAM>(rate_));

    // ---- ticking Output-paced timeline in the menu opens its window; the box sets the allowance; unticking turns it off
    {
        const bool pacedBefore = controller_->output_paced_timeline();
        const int64_t allowanceBefore = controller_->output_paced_allowance_us();
        if (pacedBefore) SendMessageW(window_, WM_SYSCOMMAND, CmdOutputPaced, 0);   // start from off
        r.check(!controller_->output_paced_timeline(), "Output-paced timeline is off before the menu test");
        if (output_paced_window_) output_paced_window_->close();
        SendMessageW(window_, WM_SYSCOMMAND, CmdOutputPaced, 0);   // the menu click
        pump(50);
        const bool opened = output_paced_window_ && output_paced_window_->visible();
        r.check(controller_->output_paced_timeline(), "the menu item turns Output-paced timeline on");
        r.check(opened, "ticking Output-paced timeline in the menu opens its window");
        if (opened) {
            HWND pw = output_paced_window_->hwnd();
            RECT pr;
            GetWindowRect(pw, &pr);
            const POINT mid = { (pr.left + pr.right) / 2, (pr.top + pr.bottom) / 2 };
            r.check(MonitorFromPoint(mid, MONITOR_DEFAULTTONULL) == MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), "the Output-paced window opens on the player's monitor");
            r.check(GetWindow(pw, GW_OWNER) == window_, "the Output-paced window is owned by the player");
            HWND tick = output_paced_window_->check_hwnd();
            HWND box = output_paced_window_->box_hwnd();
            r.check(SendMessageW(tick, BM_GETCHECK, 0, 0) == BST_CHECKED && IsWindowEnabled(box), "its tick is on and the allowance box is usable");
            type_into(box, L"20");
            r.check(controller_->output_paced_allowance_us() == 20000 && controller_->engine().output_paced_allowance_microseconds() == 20000, "typing 20 (ms) sets an allowance of 20,000 us");
            const std::vector<app::CommonEntry> list = app::common_values(app::CommonBox::OutputPacedAllowanceUs, 0, engine::EngineCore::kMaximumOutputPacedAllowanceMicroseconds, app::kDefaultOutputPacedAllowanceUs, 20000);
            r.check(list.size() == 7 && list[0].label == "0 (None)" && list[1].label == "5 ms" && list[5].label == "100 ms" && list[6].label == "125 ms (default)", "the common values are 0 (None), 5, 10, 20, 50, 100, 125 (default) ms");
            type_into(box, L"1500");
            r.check(controller_->output_paced_allowance_us() == 20000, "1,500 ms is refused (the box takes 0 to 1,000 ms)");
            type_into(box, L"37.5");
            r.check(controller_->output_paced_allowance_us() == 37500, "a custom value (37.5 ms) is taken");
            SendMessageW(tick, BM_CLICK, 0, 0);
            pump(20);
            r.check(!controller_->output_paced_timeline() && !controller_->view().menu.output_paced_checked, "unticking in the window turns Output-paced timeline off (menu too)");
            r.check(!IsWindowEnabled(box), "the allowance box is greyed while it is off");
            output_paced_window_->close();
        }
        if (controller_->output_paced_timeline()) controller_->toggle_output_paced_timeline();
        controller_->set_output_paced_allowance_us(allowanceBefore);
        if (pacedBefore) controller_->toggle_output_paced_timeline();
        after_action();
    }

    // ---- Playback > Timer mode...: the menu item exists, opens the window, the list has four entries, a choice changes the
    // setting at once and is saved through the real settings path (a temporary settings file stands in for the user's, which a self-test never touches)
    {
        HMENU sys = GetSystemMenu(window_, FALSE);
        r.check(GetMenuState(sys, CmdTimerMode, MF_BYCOMMAND) != static_cast<UINT>(-1), "Playback menu has the Timer mode item");
        if (timer_mode_window_) timer_mode_window_->close();
        SendMessageW(window_, WM_SYSCOMMAND, CmdTimerMode, 0);   // the menu click
        pump(50);
        const bool opened = timer_mode_window_ && timer_mode_window_->visible();
        r.check(opened, "choosing Timer mode in the menu opens its window");
        if (opened) {
            HWND box = timer_mode_window_->box_hwnd();
            r.check(box != nullptr && SendMessageW(box, CB_GETCOUNT, 0, 0) == 4, "the Timer mode list has four entries");
            r.check(box != nullptr && SendMessageW(box, CB_GETCURSEL, 0, 0) == timer_mode_in_force(), "the list shows the mode in force");
            const int storedBefore = timer_mode_stored_, overrideBefore = timer_mode_override_;
            wchar_t temp[MAX_PATH] = L"";
            GetTempPathW(MAX_PATH, temp);
            const std::wstring path = std::wstring(temp) + L"mb-timerdd2-settings-" + std::to_wstring(static_cast<unsigned long>(GetCurrentProcessId())) + L".txt";   // this process's own file (two self-tests at once shared the fixed name)
            DeleteFileW(path.c_str());
            std::unique_ptr<app::SettingsStore> realStore = std::move(settings_store_);
            settings_store_.reset(new app::SettingsStore(win32::make_settings_io(path)));
            settings_store_->load();
            const int order[4] = { 1, 3, 2, 0 };
            for (int k = 0; k < 4 && box; ++k) {
                const int mode = order[k];
                SendMessageW(box, CB_SETCURSEL, static_cast<WPARAM>(mode), 0);
                SendMessageW(GetParent(box), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(box), CBN_SELCHANGE), reinterpret_cast<LPARAM>(box));
                pump(20);
                r.check(timer_mode_in_force() == mode && current_settings().timer_mode == mode, std::string("choosing Timer mode entry ") + std::to_string(mode) + " changes the setting");
                app::SettingsStore reread(win32::make_settings_io(path));
                const app::SettingsLoad timerLoaded = reread.load();
                r.check(timerLoaded.settings.timer_mode == mode, std::string("Timer mode entry ") + std::to_string(mode) + " is saved to the settings file");
            }
            settings_store_ = std::move(realStore);
            timer_mode_stored_ = storedBefore;
            timer_mode_override_ = overrideBefore;
            midibn::win32::apply_timer_mode_setting(timer_mode_in_force());
            DeleteFileW(path.c_str());
            timer_mode_window_->close();
        }
        after_action();
    }

    // ---- play / pause / resume / stop on output None
    SendMessageW(output_, CB_SETCURSEL, 0, 0);
    SendMessageW(window_, WM_COMMAND, MAKEWPARAM(IdOutput, CBN_SELCHANGE), reinterpret_cast<LPARAM>(output_));
    // the view applied while a list is open leaves the line under the pointer highlighted; after it closes (Escape: nothing
    // is chosen) the list shows the value in force again. The output list's last line is pointed at (a built-in synth, never chosen).
    {
        // the when-full list is only enabled with the queue limit ticked (a disabled list closes): ticked for this check, then put back
        const bool limitWas = controller_->view().queue_check_checked;
        controller_->set_queue_limit_checked(true);
        after_action();
        apply_view(true);
        const std::pair<HWND, const char*> lists[] = { { output_, "output" }, { overflow_, "when-full" } };
        for (const auto& l : lists) {
            const int count = static_cast<int>(SendMessageW(l.first, CB_GETCOUNT, 0, 0));
            const int before = static_cast<int>(SendMessageW(l.first, CB_GETCURSEL, 0, 0));
            const int target = before == count - 1 ? count - 2 : count - 1;
            const int hovered = ui::test_combo_open_and_hover(l.first, target);
            last_view_.play_text += " ";   // a changed control: the view writes every control again, as when playback starts or ends
            apply_view(false);
            const bool stillOpen = SendMessageW(l.first, CB_GETDROPPEDSTATE, 0, 0) != 0;
            const int after = static_cast<int>(SendMessageW(l.first, CB_GETCURSEL, 0, 0));
            // the when-full value changes while its list is open: the cancelled list must not write its old line back
            const bool changeIt = l.first == overflow_;
            const int expected = changeIt ? (before == 0 ? 1 : 0) : before;
            if (changeIt) controller_->set_overflow_selection(expected);
            ui::test_combo_cancel(l.first);
            MSG msg;
            while (PeekMessageW(&msg, window_, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            const int closed = static_cast<int>(SendMessageW(l.first, CB_GETCURSEL, 0, 0));
            r.check(hovered == target && stillOpen && after == target && closed == expected && !combo_apply_deferred_,
                std::string("an open ") + l.second + " list keeps its highlight when the view is applied (line pointed at " + std::to_string(target) +
                ", highlighted " + std::to_string(hovered) + ", after the view " + std::to_string(after) + (stillOpen ? " still open" : " LIST CLOSED") + ", closed " + std::to_string(closed) + " of " + std::to_string(expected) + ")");
            if (changeIt) { controller_->set_overflow_selection(before); after_action(); }
        }
        controller_->set_queue_limit_checked(limitWas);
        after_action();
    }
    // Fail closed: never press Play unless the output reads back as None (and KDMAPI is off); a failure here
    // skips the whole play part, so a test can never make sound through a real device.
    const bool outputIsNone = controller_->output_selection() == 0 && !controller_->view().kdmapi_checked;
    r.check(outputIsNone, "output None selected (Play is skipped otherwise)");
    if (outputIsNone) {
    SendMessageW(play_, BM_CLICK, 0, 0);
    pump(250);
    app::PlayerView vp = controller_->view();
    r.check(vp.state_text == "Playing" || vp.state_text == "Completed", "Play starts playback (state " + vp.state_text + ")");
    if (vp.state_text == "Playing") {
        r.check(vp.play_text == "Pause", "Play button reads Pause while playing");
        SendMessageW(play_, BM_CLICK, 0, 0);
        pump(50);
        r.check(controller_->view().state_text == "Paused", "Pause pauses");
        SendMessageW(play_, BM_CLICK, 0, 0);
        pump(50);
        r.check(controller_->view().state_text == "Playing" || controller_->view().state_text == "Completed", "Resume resumes");
    }
    int64_t seekTarget = std::max<int64_t>(0, controller_->view().duration_us / 2);
    SendMessageW(window_, WM_MIDIBN_SEEK, IdTimeline, reinterpret_cast<LPARAM>(&seekTarget));
    pump(50);
    r.check(std::llabs(controller_->selected_position() - seekTarget) < 2000000 || controller_->view().state_text == "Completed", "seek moves the position");
    SendMessageW(stop_, BM_CLICK, 0, 0);
    pump(50);
    r.check(controller_->view().state_text == "Stopped", "Stop stops");
    r.check(controller_->selected_position() == 0, "Stop returns to the start");
    }

    // ---- system menu options
    struct Toggle { UINT command; const char* name; };
    Toggle toggles[] = { { CmdChase, "chase" }, { CmdPreserve, "preserve queue" }, { CmdOutputPaced, "output-paced timeline" },
        { CmdScaleInterval, "scale interval by traffic" }, { CmdApplyQueueLimit, "apply queue limit without slowdown" }, { CmdQueueAge, "queue age limit" } };
    for (size_t i = 0; i < sizeof(toggles) / sizeof(toggles[0]); ++i) {
        app::SystemMenuState before = controller_->view().menu;
        SendMessageW(window_, WM_SYSCOMMAND, toggles[i].command, 0);
        app::SystemMenuState after = controller_->view().menu;
        r.check(!(before == after), std::string("system menu toggles: ") + toggles[i].name);
        SendMessageW(window_, WM_SYSCOMMAND, toggles[i].command, 0);
        r.check(before == controller_->view().menu, std::string("system menu toggles back: ") + toggles[i].name);
    }
    {   // DD-112 (decision): the yield option exists only on a one-physical-core PC (or with --force-one-core) and starts off.
        HMENU sys = GetSystemMenu(window_, FALSE);
        UINT st = GetMenuState(sys, CmdFewCpuYield, MF_BYCOMMAND);
        r.check((st != static_cast<UINT>(-1)) == midibn::win32::few_cpu_yield_option_available(), "few-processor yield menu item present exactly when offered");
        if (st != static_cast<UINT>(-1)) {
            // Remembered-settings rule: on at the start only with exactly one usable logical processor (nothing is read in the self-test)
            const bool expectOn = midibn::win32::usable_logical_processors() == 1;
            r.check(((st & MF_CHECKED) != 0) == expectOn, "few-processor yield option starts at its automatic default (on only with one usable logical processor)");
            SendMessageW(window_, WM_SYSCOMMAND, CmdFewCpuYield, 0);
            r.check(((GetMenuState(sys, CmdFewCpuYield, MF_BYCOMMAND) & MF_CHECKED) != 0) == !expectOn, "few-processor yield option toggles");
            SendMessageW(window_, WM_SYSCOMMAND, CmdFewCpuYield, 0);
            r.check(((GetMenuState(sys, CmdFewCpuYield, MF_BYCOMMAND) & MF_CHECKED) != 0) == expectOn, "few-processor yield option toggles back");
        }
    }
    // ---- the "Direct WinMM" checkbox (it replaced the system-menu item and the status text)
    {
#ifdef MIDIBN_WIN98_BUILD
        r.skipping = true;   // hidden in the 9x window (Q1)
#endif
        HMENU sys = GetSystemMenu(window_, FALSE);
        bool oldItem = false;
        for (int i = 0; i < GetMenuItemCount(sys); ++i) {
            wchar_t text[256] = L"";
            GetMenuStringW(sys, static_cast<UINT>(i), text, 256, MF_BYPOSITION);
            if (std::wstring(text).find(L"Direct WinMM") != std::wstring::npos || std::wstring(text).find(L"ModMessage") != std::wstring::npos) oldItem = true;
        }
        r.check(!oldItem, "the system menu no longer has a Direct WinMM item");
        r.check(IsWindow(direct_) && own_visible_style(direct_), "Direct WinMM checkbox exists and is visible");
        wchar_t label[64] = L"";
        GetWindowTextW(direct_, label, 64);
        r.check(std::wstring(label) == L"Direct WinMM", "Direct WinMM checkbox text");
        r.check(SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_UNCHECKED && !controller_->direct_winmm(), "Direct WinMM starts off");
        r.check(!IsWindowEnabled(direct_) && !controller_->view().direct_enabled, "output None: Direct WinMM is greyed out");
        r.check(tooltip_for(direct_).find(L"output is None") != std::wstring::npos, "output None: the tooltip says why Direct mode is not in use");
        r.check(GetWindow(output_, GW_HWNDNEXT) == direct_ && GetWindow(direct_, GW_HWNDNEXT) == kdmapi_, "tab order: output list, Direct WinMM, KDMAPI");
        RECT d = rect_in(window_, direct_), k = rect_in(window_, kdmapi_), o = rect_in(window_, output_);
        r.check(d.right <= k.left && d.left >= o.right && d.top < k.bottom && d.bottom > k.top, "Direct WinMM sits between the output list and KDMAPI, on the same row");
        r.check(ctx_.text_width(L"Direct WinMM") + ctx_.check_box_space() <= d.right - d.left, "Direct WinMM text fits its checkbox");
        // what ticking does: the same as the old menu item (the controller flips its session-only choice)
        if (controller_->view().output_items.size() > 1) {
            // R1: greying is decided when the selection changes, with stand-ins for the check (the real one depends on this PC's drivers)
            auto standin = [&](int mode) {
                MainWindow::direct_probe_standin = mode;
                controller_->forget_direct_checks();
                for (int i = 0; i < 300 && controller_->direct_check_pending(); ++i) pump(10);
                pump(20);
                after_action();
            };
            controller_->select_output(1);   // nothing is opened by selecting
            after_action();
            standin(1);   // a stand-in "Windows' own driver" device
            r.check(!IsWindowEnabled(direct_) && SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "selecting a device that is Windows' own driver: Direct WinMM greyed out at once (no Play)");
            r.check(tooltip_for(direct_).find(L"cannot be used with") != std::wstring::npos && tooltip_for(direct_).find(L"Windows' own MIDI driver") != std::wstring::npos, "that device: the tooltip says why");
            controller_->toggle_direct_winmm();
            after_action();
            r.check(!IsWindowEnabled(direct_) && SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_CHECKED, "Windows' own driver with the tick set: greyed out, tick kept");
            controller_->toggle_direct_winmm();
            standin(2);   // a stand-in usable driver
            r.check(IsWindowEnabled(direct_) && controller_->view().direct_enabled, "selecting a device with a usable driver: Direct WinMM enabled");
            controller_->select_output(0);
            after_action();
            r.check(!IsWindowEnabled(direct_), "output None: greyed out");
            controller_->select_output(1);
            after_action();
            r.check(IsWindowEnabled(direct_), "back to the usable device: enabled again (cached answer)");
            r.check(IsWindowEnabled(direct_) && controller_->view().direct_enabled, "a MIDI device selected: Direct WinMM is enabled");
            r.check(tooltip_for(direct_).find(L"Direct mode is off") != std::wstring::npos, "enabled and off: the tooltip explains the option");
            SendMessageW(direct_, BM_CLICK, 0, 0);
            pump(40);
            r.check(controller_->direct_winmm() && SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_CHECKED, "clicking the checkbox turns Direct WinMM on");
            r.check(tooltip_for(direct_).find(L"checks the selected device when you press Play") != std::wstring::npos, "on, not yet played: the tooltip says the device is checked at Play");
            controller_->set_kdmapi(true);
            after_action();
            r.check(!IsWindowEnabled(direct_) && SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_CHECKED, "KDMAPI ticked: Direct WinMM greyed out, tick kept");
            r.check(tooltip_for(direct_).find(L"KDMAPI is ticked") != std::wstring::npos, "KDMAPI ticked: the tooltip says why");
            controller_->set_kdmapi(false);
            controller_->select_output(0);
            after_action();
            r.check(!IsWindowEnabled(direct_) && SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_CHECKED, "output None: Direct WinMM greyed out, tick kept");
            controller_->select_output(1);
            after_action();
            SendMessageW(direct_, BM_CLICK, 0, 0);
            pump(40);
            r.check(!controller_->direct_winmm() && SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "clicking again turns Direct WinMM off");
            MainWindow::direct_probe_standin = 0;
            controller_->forget_direct_checks();
            controller_->select_output(0);
            after_action();
        }
        else {
            controller_->toggle_direct_winmm();   // no MIDI device in this PC's list: exercise the controller path only
            after_action();
            r.check(controller_->direct_winmm() && SendMessageW(direct_, BM_GETCHECK, 0, 0) == BST_CHECKED && !IsWindowEnabled(direct_), "no MIDI device: ticked state shown, greyed out");
            controller_->toggle_direct_winmm();
            after_action();
        }
#ifdef MIDIBN_WIN98_BUILD
        r.skipping = false;
#endif
        // the playback state text sits on the Playback frame's heading line, at the right end, in the standard layout
        RECT s = rect_in(window_, state_), pg = rect_in(window_, group_[2]);
        r.check(own_visible_style(state_) && s.top >= pg.top && s.bottom <= pg.top + ctx_.px(40) && pg.right - s.right <= ctx_.px(12) &&
                s.left > pg.left + ctx_.text_width(L"Playback") + ctx_.px(10), "the playback state sits at the right end of the Playback heading line");
    }

    // ---- DD-090: a width change repaints every control whose size changed completely (a resize used to leave the
    // old pixels of right-aligned labels, the statistics columns and frame lines behind; only the uncovered strip was
    // repainted). The update region is read right after the change, before anything is painted.
    if (IsWindowVisible(window_)) {
        HWND sized[] = { file_label_, info_label_, state_, stats_, group_[0], group_[1], group_[2], group_[3] };
        const char* names[] = { "file name", "file info", "state", "statistics", "File and output frame", "Processing model frame",
            "Playback frame", "Statistics frame" };
#ifdef MIDIBN_WIN98_BUILD
        {
            // Trial 6 (11-23): Windows 98 clips a window's update region to the screen (NT does not), so a control reaching past the
            // screen edge is never repainted "whole" (the user's 640x480: every update was 589 wide). The window is first narrowed
            // so that it still fits on the screen after growing by 70 px; the checks themselves are unchanged.
            RECT w, work = {};
            GetWindowRect(window_, &w);
            if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) && w.right + ctx_.px(70) > work.right) {
                const int narrower = (w.right - w.left) - (w.right + ctx_.px(70) - work.right);
                if (narrower > ctx_.px(200)) {
                    SetWindowPos(window_, nullptr, 0, 0, narrower, w.bottom - w.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                    pump(40);
                }
            }
        }
#endif
        for (int step = 0; step < 2; ++step) {
            RedrawWindow(window_, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);   // everything painted and valid
            RECT before[8];
            for (int i = 0; i < 8; ++i) before[i] = rect_in(window_, sized[i]);
            RECT w;
            GetWindowRect(window_, &w);
            int delta = step == 0 ? -ctx_.px(70) : ctx_.px(70);   // shrink, then grow back
            SetWindowPos(window_, nullptr, 0, 0, (w.right - w.left) + delta, w.bottom - w.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            for (int i = 0; i < 8; ++i) {
                RECT now = rect_in(window_, sized[i]);
                if (!own_visible_style(sized[i]) || now.right - now.left == before[i].right - before[i].left) continue;
                RECT client, update;
                GetClientRect(sized[i], &client);
                GetUpdateRect(sized[i], &update, FALSE);
                // Windows only invalidates the part of a resized control that is on a screen (a window placed
                // beside or below every monitor gets an empty update region; that part is painted when it comes into
                // view). So the check asks for the whole control where all of it is visible, otherwise for every pixel
                // of it that is visible, read from the control's visible region.
                RECT visible = client;
                if (HDC dc = GetDCEx(sized[i], nullptr, DCX_CACHE | DCX_CLIPSIBLINGS)) {
                    HRGN vis = CreateRectRgn(0, 0, 0, 0);
#ifdef MIDIBN_WIN98_BUILD
                    // Windows 95 gdi32 is not known to export GetRandomRgn: looked up at run time; without it the whole control is asked for.
                    typedef int (WINAPI* GetRandomRgnFn)(HDC, HRGN, INT);
                    GetRandomRgnFn getRandomRgn = reinterpret_cast<GetRandomRgnFn>(GetProcAddress(GetModuleHandleA("gdi32.dll"), "GetRandomRgn"));
                    if (getRandomRgn != nullptr && getRandomRgn(dc, vis, SYSRGN) == 1) {
#else
                    if (GetRandomRgn(dc, vis, SYSRGN) == 1) {
#endif
                        POINT origin = { 0, 0 };
                        ClientToScreen(sized[i], &origin);
                        OffsetRgn(vis, -origin.x, -origin.y);   // SYSRGN is in screen coordinates
                        HRGN box = CreateRectRgnIndirect(&client);
                        if (CombineRgn(vis, vis, box, RGN_AND) == NULLREGION) SetRectEmpty(&visible);
                        else GetRgnBox(vis, &visible);
                        DeleteObject(box);
                    }
                    DeleteObject(vis);
                    ReleaseDC(sized[i], dc);
                }
                RECT joined;
                UnionRect(&joined, &update, &visible);
                const bool inside = update.left >= 0 && update.top >= 0 && update.right <= client.right && update.bottom <= client.bottom;
                const bool whole = IsRectEmpty(&visible) || (EqualRect(&joined, &update) != FALSE && inside);
                r.check(whole, std::string(step == 0 ? "shrinking" : "growing") + " the window repaints the whole " +
                    names[i] + " where it is on screen (update " + std::to_string(update.left) + "," + std::to_string(update.top) + "-" +
                    std::to_string(update.right) + "," + std::to_string(update.bottom) + " of " + std::to_string(client.right) + "x" +
                    std::to_string(client.bottom) + ", visible " + std::to_string(visible.left) + "," + std::to_string(visible.top) + "-" +
                    std::to_string(visible.right) + "," + std::to_string(visible.bottom) + ")");
            }
            pump(40);
        }
    }
    SendMessageW(window_, WM_SYSCOMMAND, CmdShowProcessing, 0);
    r.check(!show_processing_ && !IsWindowVisible(rate_), "Processing model can be hidden");
    SendMessageW(window_, WM_SYSCOMMAND, CmdShowProcessing, 0);
    r.check(show_processing_ && IsWindowVisible(rate_), "Processing model can be shown again");
    SendMessageW(window_, WM_SYSCOMMAND, CmdShowStatistics, 0);
    r.check(!show_statistics_ && !IsWindowVisible(stats_), "Statistics can be hidden");
    SendMessageW(window_, WM_SYSCOMMAND, CmdShowStatistics, 0);
    r.check(show_statistics_ && IsWindowVisible(stats_), "Statistics can be shown again");

    // ---- borderless hit testing
    for (int style = 0; style < kBorderlessStyleCount; ++style) {
        set_borderless_style(static_cast<BorderlessStyle>(style));
        set_borderless(true);
        pump(40);
        RECT w;
        GetWindowRect(window_, &w);
        std::string label = " (style " + std::to_string(style) + ")";
        auto hit = [&](int x, int y) { return static_cast<int>(SendMessageW(window_, WM_NCHITTEST, 0, MAKELPARAM(x, y))); };
        r.check(hit(w.left + 1, w.top + (w.bottom - w.top) / 2) == HTLEFT, "left edge resizes" + label);
        r.check(hit(w.right - 2, w.top + (w.bottom - w.top) / 2) == HTRIGHT, "right edge resizes" + label);
        r.check(hit(w.left + 1, w.top + 1) == HTTOPLEFT, "top-left corner resizes" + label);
        r.check(hit(w.right - 2, w.bottom - 2) == HTBOTTOMRIGHT, "bottom-right corner resizes" + label);
        r.check(hit(w.left + (w.right - w.left) / 2, w.bottom - 2) == HTBOTTOM, "bottom edge resizes" + label);
        // children covering the edge must pass the hit test through
        HWND probe = stats_;
        RECT cr;
        GetWindowRect(probe, &cr);
        int edge = ctx_.px(6);
        if (cr.left - w.left < edge) {
            int childHit = static_cast<int>(SendMessageW(probe, WM_NCHITTEST, 0, MAKELPARAM(w.left + 1, cr.top + 5)));
            r.check(childHit == HTTRANSPARENT, "child covering the edge passes the hit test through" + label);
        }
        HWND buttonProbe = play_;
        GetWindowRect(buttonProbe, &cr);
        r.check(static_cast<int>(SendMessageW(buttonProbe, WM_NCHITTEST, 0, MAKELPARAM(cr.left + 3, cr.top + 3))) != HTTRANSPARENT,
            "a button away from the edge keeps its own hit test" + label);
        if (style == 0 || style == 3 || style == 4 || style == 5) r.check(hit(w.left + 300, w.top + strip_rect_.bottom / 2) == HTCAPTION, "strip drags the window" + label);
        if (style == 0 || style == 3 || style == 4 || style == 5) {
            // the window-menu button answers for every pixel of its drawn area, also its corner at the window's edge
            RECT mb;
            GetWindowRect(caption_[0][0], &mb);
            bool whole = mb.right > mb.left && mb.bottom > mb.top;
            for (int yy = mb.top; yy < mb.bottom && whole; ++yy)
                for (int xx = mb.left; xx < mb.right; ++xx)
                    if (static_cast<int>(SendMessageW(caption_[0][0], WM_NCHITTEST, 0, MAKELPARAM(xx, yy))) == HTTRANSPARENT) { whole = false; break; }
            r.check(whole, "the window-menu button's click area covers the whole drawn button at " + std::to_string(ctx_.scale_percent()) + " %" + label);
        }
        r.check(title_bar_right_click_opens_system_menu(HTCAPTION) && !title_bar_right_click_opens_system_menu(HTCLIENT) &&
                !title_bar_right_click_opens_system_menu(HTMINBUTTON) && !title_bar_right_click_opens_system_menu(HTMAXBUTTON) &&
                !title_bar_right_click_opens_system_menu(HTCLOSE) && !title_bar_right_click_opens_system_menu(HTTOP),
            "title-bar right-click menu only on the drag zone" + label);
        if (style == 1) {
            RECT row = file_row_rect_;
            POINT p = { row.left + (row.right - row.left) / 2, row.top + 2 };
            ClientToScreen(window_, &p);
            r.check(hit(p.x, p.y) == HTCAPTION, "header row drags the window" + label);
        }
        if (style == 0 || style == 3 || style == 4 || style == 5) {
            // the strip's maximize button maximizes and restores (the new strip styles too)
            SendMessageW(window_, WM_COMMAND, MAKEWPARAM(IdCaptionBase + 2, BN_CLICKED), reinterpret_cast<LPARAM>(caption_[0][2]));
            pump(40);
            r.check(IsZoomed(window_) != FALSE, "the strip's maximize button maximizes" + label);
            SendMessageW(window_, WM_COMMAND, MAKEWPARAM(IdCaptionBase + 2, BN_CLICKED), reinterpret_cast<LPARAM>(caption_[0][2]));
            pump(40);
            r.check(IsZoomed(window_) == FALSE, "the strip's maximize button restores" + label);
        }
        // the window menu opens right under this style's window-menu button (also the overlay's, hidden or not)
        {
            const int s = style == 1 ? 1 : style == 2 ? 2 : 0;
            RECT a = system_menu_anchor(), b = sys_button_rect_[s];
            MapWindowPoints(window_, nullptr, reinterpret_cast<POINT*>(&b), 2);
            r.check(b.right > b.left && EqualRect(&a, &b) != FALSE, "the window menu opens at the window-menu button" + label);
            if (IsWindowVisible(caption_[s][0])) {
                RECT c;
                GetWindowRect(caption_[s][0], &c);
                r.check(EqualRect(&a, &c) != FALSE, "the window menu's place is the visible button" + label);
            }
        }
        set_borderless(false);
    }
    // ---- every control with a tooltip is known to it, and the tooltip gets its text through Windows (old libraries refuse a
    // newer, larger structure without a word, and then no tooltip ever shows)
    {
        const HWND tips = tooltips_.window();
        r.check(SendMessageW(tips, TTM_GETTOOLCOUNT, 0, 0) == 26, "tooltips: Windows knows 26 controls with one, has " + std::to_string(static_cast<long>(SendMessageW(tips, TTM_GETTOOLCOUNT, 0, 0))));
        for (HWND control : { output_, queue_check_, rate_, reset_ }) {
            wchar_t text[2048] = L"";
            TOOLINFOW tool = {};
            tool.cbSize = sizeof(tool);
            tool.hwnd = window_;
            tool.uId = reinterpret_cast<UINT_PTR>(control);
            tool.lpszText = text;
            SendMessageW(tips, TTM_GETTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
            const std::string got = U(text).substr(0, 40), want = U(tooltip_for(control)).substr(0, 40);   // (old libraries hand back 79 characters)
            r.check(!want.empty() && got == want, "tooltips: Windows gets the text \"" + want + "\"" + (got == want ? std::string() : ", got \"" + got + "\""));
        }
    }
    // ---- a feedback tooltip at the screen's corner stays on the screen
    {
        const int right = GetSystemMetrics(SM_CXSCREEN), bottom = GetSystemMetrics(SM_CYSCREEN);
        HWND box = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, right - 60, bottom - 22, 50, 20, window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        ShowWindow(box, SW_SHOWNOACTIVATE);
        ui::show_transient_tip(box, L"Enter a value from 0 through 127.", 5000);
        pump(100);
        HWND tip = nullptr;
        for (HWND h = FindWindowExW(nullptr, nullptr, TOOLTIPS_CLASSW, nullptr); h && !tip; h = FindWindowExW(nullptr, h, TOOLTIPS_CLASSW, nullptr))
            if (IsWindowVisible(h) && GetWindowThreadProcessId(h, nullptr) == GetCurrentThreadId()) tip = h;
        RECT at = {};
        if (tip) GetWindowRect(tip, &at);
        r.check(tip && at.right - at.left > 60 && at.right <= right && at.bottom <= bottom - 22 && at.left >= 0 && at.top >= 0, "a message under a box in the screen's corner stays on the screen, above the box (" +
            std::to_string(at.left) + "," + std::to_string(at.top) + "-" + std::to_string(at.right) + "," + std::to_string(at.bottom) + " of " + std::to_string(right) + "x" + std::to_string(bottom) + ")");
        ui::show_transient_tip(box, L".", 1);
        pump(100);
        DestroyWindow(box);
    }
    // ---- "Songs in this file" / "Songs in this zip": hidden without a choice, the names, the tick, choosing while a song plays
    {
        wchar_t temp[MAX_PATH] = L"";
        GetTempPathW(MAX_PATH, temp);
        const std::wstring base = temp + std::wstring(L"mb-songs-") + std::to_wstring(static_cast<unsigned long>(GetCurrentProcessId()));
        const std::wstring plain = base + L"-plain.mid", several = base + L"-several.mid", zip = base + L"-zip.zip", alike = base + L"-alike.mid";
        const std::string longName = "A very long song name " + std::string(70, 'x') + " and its end";
        const std::string one = song_test_midi(1, { "Only song" }), four = song_test_midi(2, { "Salt & pepper", longName, "Same", "Same" });
        const std::string start(50, 'a'), end(50, 'b'), pair = song_test_midi(2, { start + "1" + end, start + "2" + end });
        auto write = [](const std::wstring& path, const std::string& bytes) {
            HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            DWORD n = 0;
            const bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) && n == bytes.size();
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            return ok;
        };
        r.check(write(plain, one) && write(several, four) && write(alike, pair) && write(zip, song_test_zip({ { "a.mid", one }, { "folder/b.mid", one } })), "song menu: the test files are written");
        HMENU sys = GetSystemMenu(window_, FALSE);
        auto expect = [&](const std::string& want, const std::string& what) {
            update_system_menu_states();
            const std::string got = song_menu_text(sys);
#if defined(MIDIBN_WIN98_BUILD)
            // where the menu's font has no "...", three dots stand in the menu (w98_shown_text.h)
            std::string plain = want;
            for (size_t at; (at = plain.find("\xE2\x80\xA6")) != std::string::npos;) plain.replace(at, 3, "...");
            if (got == plain && GetVersion() >= 0x80000000u) { r.check(true, "song menu: " + what); return; }
#endif
            r.check(got == want, "song menu: " + what + (got == want ? std::string() : ": shows \"" + got + "\", expected \"" + want + "\""));
        };
        auto wait = [&] { const bool ok = wait_until([&] { handle_wake(); return !controller_->loading(); }, 20000) && controller_->has_song(); handle_wake(); return ok; };
        auto open = [&](const std::wstring& path) { controller_->open_file(U(path)); after_action(); return wait(); };
        auto choose = [&](int position) { SendMessageW(window_, WM_SYSCOMMAND, GetMenuItemID(GetSubMenu(sys, 2), position), 0); };   // what choosing the line sends
        const std::string shortName = longName.substr(0, 40) + "\xE2\x80\xA6" + longName.substr(longName.size() - 39);
        const std::string rest = "|" + shortName + "|Same (song 3)|Same (song 4)";
        r.check(open(plain), "song menu: an ordinary file opens");
        expect("", "not there for an ordinary file");
        r.check(open(several), "song menu: a file with four songs opens");
        expect("Songs in this &file|*Salt && pepper" + rest, "four songs, the first ticked, a long name shortened in the middle, shared names numbered");
        if (controller_->view().menu.track_routing_enabled) r.check(GetMenuItemID(sys, 3) == CmdTrackRouting, "song menu: Track routing comes right under it");

        controller_->select_output(0);
        SendMessageW(play_, BM_CLICK, 0, 0);
        pump(60);
        r.check(controller_->view().state_text != "Stopped", "song menu: a song plays (" + controller_->view().state_text + ")");
        choose(1);
        r.check(controller_->loading(), "song menu: choosing a song while another plays starts loading it");
        r.check(wait() && controller_->view().state_text == "Stopped" && controller_->view().duration_us == 1000000,
            "song menu: the chosen song is loaded and stopped (" + controller_->view().state_text + ", " + std::to_string(static_cast<long long>(controller_->view().duration_us)) + " us)");
        expect("Songs in this &file|Salt && pepper|*" + rest.substr(1), "the tick moves to the chosen song");

        auto tip = [&](int position) {   // the tooltip's text half a second after a line is selected, "" while it is hidden
            HMENU sub = GetSubMenu(sys, 2);
            SendMessageW(window_, WM_MENUSELECT, MAKEWPARAM(GetMenuItemID(sub, position), MF_HILITE), reinterpret_cast<LPARAM>(sub));
            pump(800);
            if (song_tip_ == nullptr || !IsWindowVisible(song_tip_)) return std::string();
            wchar_t text[1024] = L"";
            TOOLINFOW tool = song_tip_tool();
            tool.lpszText = text;
            SendMessageW(song_tip_, TTM_GETTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
            return U(text);
        };
        std::string whole = tip(1);
#if defined(MIDIBN_WIN98_BUILD)
        // Some of these libraries hand back only the text's beginning: 79 characters (Windows 95) or 80 (Windows 98 SE, seen 12-23).
        // Then the tooltip's own size says whether all of it is shown.
        if ((whole.size() == 79 || whole.size() == 80) && longName.compare(0, whole.size(), whole) == 0 && song_tip_ != nullptr) {
            HDC dc = GetDC(nullptr);
            HFONT font = reinterpret_cast<HFONT>(SendMessageW(song_tip_, WM_GETFONT, 0, 0));
            HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
            RECT need = { 0, 0, 420, 0 }, part = need, is;
            const std::wstring wide = W(longName);
            DrawTextW(dc, wide.c_str(), -1, &need, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            DrawTextW(dc, wide.substr(0, whole.size()).c_str(), -1, &part, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            if (old) SelectObject(dc, old);
            ReleaseDC(nullptr, dc);
            GetWindowRect(song_tip_, &is);
            r.text += "NOTE song menu: tooltip " + std::to_string(is.right - is.left) + "x" + std::to_string(is.bottom - is.top) + ", the whole name needs " + std::to_string(need.right) + "x" +
                std::to_string(need.bottom) + ", its first " + std::to_string(whole.size()) + " characters " + std::to_string(part.right) + "x" + std::to_string(part.bottom) + "\n";
            // the whole name is wider than its beginning, or wraps onto one more line (411x30 for 405x26, Windows 98 SE at 640x480)
            if ((need.right > part.right + 10 || need.bottom > part.bottom) && is.right - is.left >= need.right && is.bottom - is.top >= need.bottom) whole = longName;
        }
#endif
  // (Windows 95's first control library has no such tooltip: main_window.cpp, song_tip_possible)
        r.check(whole == (song_tip_possible() ? longName : std::string()), "song menu: the shortened name's tooltip has all of it" + (whole == longName ? std::string() : ", got \"" + whole + "\""));
        r.check(tip(2).empty(), "song menu: a name shown whole has no tooltip");
        tip(1);
        SendMessageW(window_, WM_MENUSELECT, MAKEWPARAM(0, 0xFFFF), 0);   // the menu closed
        pump(500);   // it may fade out
        r.check(song_tip_ == nullptr || !IsWindowVisible(song_tip_), "song menu: the tooltip goes when the menu closes");

        r.check(open(alike), "song menu: a file with two long names that differ only in the middle opens");
        const std::string dots = "\xE2\x80\xA6", left = start.substr(24) + dots + "aaaaaa", right = std::string(19, 'b') + dots + end.substr(24);
        expect("Songs in this &file|*" + left + "1" + right + "|" + left + "2" + right, "the part in which they differ is shown");

        r.check(open(zip), "song menu: a zip with two MIDI files opens");
        const bool second = controller_->listed_song_index() == 1;
        expect(second ? "Songs in this &zip|a.mid  (1 KB)|*folder/b.mid  (1 KB)" : "Songs in this &zip|*a.mid  (1 KB)|folder/b.mid  (1 KB)", "a zip's files with their sizes");
        choose(second ? 0 : 1);
        r.check(wait(), "song menu: the zip's other file opens");
        expect(second ? "Songs in this &zip|*a.mid  (1 KB)|folder/b.mid  (1 KB)" : "Songs in this &zip|a.mid  (1 KB)|*folder/b.mid  (1 KB)", "the tick moves in a zip");
        r.check(open(plain), "song menu: an ordinary file opens again");
        expect("", "gone again");
        DeleteFileW(plain.c_str());
        DeleteFileW(several.c_str());
        DeleteFileW(alike.c_str());
        DeleteFileW(zip.c_str());
        controller_->open_file(U(fixture));
        after_action();
        r.check(wait(), "song menu: the test's own song is back");
    }

    // ---- Window, Playback (and Track routing while available) at the top, About and Help at the
    // bottom, no separate Restore item: Maximize reads Restore while maximized, in the normal frame and every borderless style.
    {
        HMENU sys = GetSystemMenu(window_, FALSE);
        update_system_menu_states();
        const int n = GetMenuItemCount(sys);
        r.check(n > 6 && GetSubMenu(sys, 0) != nullptr && GetSubMenu(sys, 1) != nullptr, "system menu: Window and Playback first");
        r.check(GetMenuItemID(sys, n - 1) == CmdHelp && GetMenuItemID(sys, n - 2) == CmdAbout, "system menu: About and Help last");
        const bool routingShown = GetMenuState(sys, CmdTrackRouting, MF_BYCOMMAND) != static_cast<UINT>(-1);
        r.check(routingShown == controller_->view().menu.track_routing_enabled, "Track routing item shown exactly when available");
        if (routingShown) r.check(GetMenuItemID(sys, 2) == CmdTrackRouting, "Track routing item third, under Window and Playback");
        int closePos = -1, movePos = -1;
        for (int i = 0; i < n; ++i) {
            if (GetMenuItemID(sys, i) == SC_CLOSE) closePos = i;
            if (GetMenuItemID(sys, i) == SC_MOVE) movePos = i;
        }
        r.check(movePos > (routingShown ? 3 : 2) && closePos > movePos && closePos < n - 2, "system menu: Windows' items between the two groups");
        for (int mode = -1; mode < kBorderlessStyleCount; ++mode) {
            if (mode >= 0) { set_borderless_style(static_cast<BorderlessStyle>(mode)); set_borderless(true); }
            pump(40);
            const std::string label = mode < 0 ? " (framed)" : " (borderless " + std::to_string(mode) + ")";
            update_system_menu_states();
            r.check(GetMenuState(sys, SC_RESTORE, MF_BYCOMMAND) == static_cast<UINT>(-1) &&
                (GetMenuState(sys, SC_MAXIMIZE, MF_BYCOMMAND) & (MF_GRAYED | MF_DISABLED)) == 0, "Maximize offered, no Restore item" + label);
            SendMessageW(window_, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
            pump(40);
            update_system_menu_states();
            UINT st = GetMenuState(sys, SC_RESTORE, MF_BYCOMMAND);
            r.check(IsZoomed(window_) != FALSE && st != static_cast<UINT>(-1) && (st & (MF_GRAYED | MF_DISABLED)) == 0 &&
                GetMenuState(sys, SC_MAXIMIZE, MF_BYCOMMAND) == static_cast<UINT>(-1), "maximized: the item reads Restore and is usable" + label);
            r.check((GetMenuState(sys, SC_MOVE, MF_BYCOMMAND) & MF_GRAYED) != 0, "maximized: Move greyed as in Windows" + label);
            SendMessageW(window_, WM_SYSCOMMAND, SC_RESTORE, 0);
            pump(40);
            update_system_menu_states();
            r.check(IsZoomed(window_) == FALSE && GetMenuState(sys, SC_MAXIMIZE, MF_BYCOMMAND) != static_cast<UINT>(-1) &&
                (GetMenuState(sys, SC_MOVE, MF_BYCOMMAND) & MF_GRAYED) == 0, "restored: the item reads Maximize again" + label);
            if (mode >= 0) set_borderless(false);
        }
        // "Borderless main window" submenu: On, a line, Classic strip (four variants), Integrated header, Auto-hide overlay;
        // a style chosen while borderless is off turns it on.
        HMENU windowMenu = GetSubMenu(sys, 0), borderMenu = nullptr;
        for (int i = 0; windowMenu && i < GetMenuItemCount(windowMenu); ++i)
            if (GetSubMenu(windowMenu, i) == style_menu_) borderMenu = style_menu_;
        HMENU stripMenu = borderMenu ? GetSubMenu(borderMenu, 2) : nullptr;
        r.check(borderMenu && GetMenuItemID(borderMenu, 0) == CmdBorderless && GetMenuItemCount(borderMenu) == 5 &&
            GetMenuItemID(borderMenu, 3) == CmdStyleIntegrated && GetMenuItemID(borderMenu, 4) == CmdStyleOverlay, "Borderless main window submenu: On, line, styles");
        r.check(stripMenu && GetMenuItemCount(stripMenu) == 3 && GetMenuItemID(stripMenu, 0) == CmdStyleSystemSize &&
            GetMenuItemID(stripMenu, 1) == CmdStyleRetro && GetMenuItemID(stripMenu, 2) == CmdStyleBevelled, "Classic strip submenu: Modern title bar, Retro title bar, Bevelled strip (no Modern size)");
        set_borderless_style(BorderlessStyle::ClassicStrip);   // an old saved style 0 ("Modern size") loads as the Modern title bar
        r.check(style_ == BorderlessStyle::SystemSizeStrip, "a saved Modern size (style 0) loads as the Modern title bar");
        SendMessageW(window_, WM_SYSCOMMAND, CmdStyleSystemSize, 0);
        pump(40);
        r.check(borderless_ && style_ == BorderlessStyle::SystemSizeStrip, "a style chosen while borderless is off turns it on");
        update_system_menu_states();
        r.check((GetMenuState(stripMenu, CmdStyleSystemSize, MF_BYCOMMAND) & MF_CHECKED) && (GetMenuState(borderMenu, 2, MF_BYPOSITION) & MF_CHECKED) &&
            (GetMenuState(borderMenu, CmdBorderless, MF_BYCOMMAND) & MF_CHECKED), "the chosen strip variant, Classic strip and On are ticked");
        set_borderless(false);
        set_borderless_style(BorderlessStyle::ClassicStrip);
    }
    // ---- the strip's size follows the system title bar where Windows draws classic title bars (user,
    // 11-26: "it's just the size of the strip that looks wrong"), and the Retro title bar and the Bevelled strip
    // keep the classic button layout (minimize and maximize side by side, a gap before close and after it)
    for (int themed = 1; themed >= 0; --themed) {
        set_caption_visual_styles_override(themed);
        const int scales[] = { 100, 150 };
        for (int scale : scales) {
            set_scale(scale);
            const int styles[] = { 5, 3, 4 };   // style 0 (Modern size) is retired and loads as 5
            for (int style : styles) {
                // with a visual style, 5 takes the themed title bar (31 high at 100 % on Windows 10/11) and the
                // Retro title bar Windows 2000's metrics
                const SystemCaptionMetrics m = style == 3 ? windows2000_caption_metrics(ctx_.scale_percent())   /* every system */
                    : !themed ? system_caption_metrics(ctx_.scale_percent())
                    : style == 5 ? themed_title_bar_metrics(ctx_.scale_percent())
                    : style == 3 ? windows2000_caption_metrics(ctx_.scale_percent()) : system_caption_metrics(ctx_.scale_percent());
                set_borderless_style(static_cast<BorderlessStyle>(style));
                set_borderless(true);
                pump(30);
                std::string label = " (style " + std::to_string(style) + (themed ? ", visual styles" : ", classic") + ", " + std::to_string(scale) + " %)";
                RECT c, rc[4];
                GetClientRect(window_, &c);
                for (int k = 0; k < 4; ++k) { GetWindowRect(caption_[0][k], &rc[k]); MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&rc[k]), 2); }
                const int expectH = m.height;
                r.check(strip_rect_.bottom == expectH, "strip height " + std::to_string(strip_rect_.bottom) + " = " + std::to_string(expectH) + label);
                bool inside = true;
                for (int k = 0; k < 4; ++k) inside = inside && rc[k].top >= 0 && rc[k].bottom <= strip_rect_.bottom && IsWindowVisible(caption_[0][k]);
                r.check(inside, "strip buttons shown inside the strip" + label);
                if (style == 5) {   // 5 the system title-bar size everywhere (the Modern title bar)
                    const int expectW = m.button_w;
                    r.check(rc[3].right == c.right && rc[3].right - rc[3].left == expectW && rc[2].right == rc[3].left && rc[1].right == rc[2].left,
                        "flat strip buttons side by side at the right edge, " + std::to_string(expectW) + " wide" + label);
                }
                else {
                    r.check(m.gap > 0 && rc[3].right == c.right - m.gap && rc[3].left - rc[2].right == m.gap && rc[1].right == rc[2].left,
                        "classic button layout: gap before close and after it, minimize and maximize side by side" + label);
                    r.check(rc[3].right - rc[3].left == m.button_w - m.gap && rc[3].bottom - rc[3].top == std::min(m.height - std::max(1, (scale + 50) / 100), m.button_h - 2 * m.gap),
                        "classic button size (the system cell less 2 x 4 pixels)" + label);
                }
                if (style == 3 && scale == 100)
                    r.check(strip_rect_.bottom == 19 && rc[3].right - rc[3].left == 16 && rc[3].bottom - rc[3].top == 14,
                        "Retro title bar on every system, with or without a visual style: Windows 2000's 19-pixel caption and 16 x 14 buttons");
                if (style == 5 && themed && scale == 100) {
                    RECT a = { 0, 0, 100, 100 };
                    AdjustWindowRectEx(&a, WS_OVERLAPPEDWINDOW, FALSE, 0);
                    r.check(strip_rect_.bottom == -a.top && rc[3].right - rc[3].left == 46,
                        "Modern title bar with a visual style: the framed window's title bar (" + std::to_string(-a.top) + " pixels), 46-wide buttons");
                }
                if (style == 3 && scale == 100) {
                    // (project decision): pressed look only while the pointer is over the button, the action only on
                    // release over it, no keyboard focus from a click; the window-menu button's double-click closes
                    HWND minimize = caption_[0][1];
                    RECT b;
                    GetClientRect(minimize, &b);
                    const LPARAM in = MAKELPARAM(b.right / 2, b.bottom / 2), out = MAKELPARAM(b.right / 2, b.bottom + 40);
                    SetFocus(window_);
                    SendMessageW(minimize, WM_LBUTTONDOWN, MK_LBUTTON, in);
                    const bool downIn = caption_button_shows_pressed(minimize);
                    SendMessageW(minimize, WM_MOUSEMOVE, MK_LBUTTON, out);
                    const bool downOut = caption_button_shows_pressed(minimize);
                    SendMessageW(minimize, WM_MOUSEMOVE, MK_LBUTTON, in);
                    const bool downBack = caption_button_shows_pressed(minimize);
                    SendMessageW(minimize, WM_MOUSEMOVE, MK_LBUTTON, out);
                    SendMessageW(minimize, WM_LBUTTONUP, 0, out);
                    pump(10);
                    r.check(downIn && !downOut && downBack && !caption_button_shows_pressed(minimize) && !IsIconic(window_),
                        "caption button: pressed look follows the pointer while held; released off the button does nothing" + label);
                    r.check(GetFocus() != minimize, "caption button: a click does not take the keyboard focus (no dotted outline)" + label);
                    HWND menuButton = caption_[0][0];
                    SendMessageW(menuButton, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(2, 2));
                    ReleaseCapture();
                    RECT mb;
                    GetWindowRect(menuButton, &mb);
                    const DWORD first = caption_button_last_press_time(menuButton);
                    const POINT inside = { mb.left + 2, mb.top + 2 }, away = { mb.right + 50, mb.top + 2 };
                    r.check(menu_double_click_test(menuButton, first + 100, inside) && !menu_double_click_test(menuButton, first + GetDoubleClickTime() + 100, inside) &&
                        !menu_double_click_test(menuButton, first + 100, away),
                        "window-menu button: a second press inside within the double-click time closes; later or elsewhere it does not" + label);
                }
                set_borderless(false);
            }
        }
    }
    set_caption_visual_styles_override(-1);
    set_scale(100);
    set_borderless_style(BorderlessStyle::ClassicStrip);

    // ---- the companion windows open from the main window and close with it
    {
        SendMessageW(analysis_, BM_CLICK, 0, 0);
        pump(300);
        r.check(analysis_windows_.size() == 1 && IsWindow(analysis_windows_[0]->hwnd()), "Analysis opens from the Analysis button");
        wait_until([&] { return IsWindow(analysis_windows_.empty() ? nullptr : analysis_windows_[0]->hwnd()) != FALSE; }, 1000);
        pump(1500);   // let the first calculation run
        if (!analysis_windows_.empty()) {
            // The zoom buttons (a two-button mouse without a scroll wheel can zoom; the Android version's zoom bar).
            // Windows 98 has no FindWindowExW (check C1): its narrow twin finds the same ASCII-titled buttons.
#ifdef MIDIBN_WIN98_BUILD
#define FIND_BUTTON(parent, text) FindWindowExA(parent, nullptr, "BUTTON", text)
#else
#define FIND_BUTTON(parent, text) FindWindowExW(parent, nullptr, L"BUTTON", L"" text)
#endif
            HWND aw = analysis_windows_[0]->hwnd();
            HWND zoomIn = FIND_BUTTON(aw, "Zoom in");
            HWND zoomOut = FIND_BUTTON(aw, "Zoom out");
            HWND zoomReset = FIND_BUTTON(aw, "Reset zoom");
            r.check(zoomIn && zoomOut && zoomReset && IsWindowVisible(zoomIn) && IsWindowVisible(zoomOut), "Analysis: Zoom in and Zoom out buttons shown");
            AnalysisCompanion* ac = dynamic_cast<AnalysisCompanion*>(analysis_windows_[0].get());
            if (ac && zoomIn && zoomOut && zoomReset && ac->model().graph().has_analysis()) {
                const auto& g = ac->model().graph();
                int64_t whole = g.view_end() - g.view_start();
                SendMessageW(zoomIn, BM_CLICK, 0, 0);
                pump(50);
                int64_t in1 = g.view_end() - g.view_start();
                r.check(in1 < whole, "Analysis: Zoom in zooms in");
                SendMessageW(zoomOut, BM_CLICK, 0, 0);
                pump(50);
                r.check(g.view_end() - g.view_start() > in1, "Analysis: Zoom out zooms out");
                SendMessageW(zoomIn, BM_CLICK, 0, 0);
                SendMessageW(zoomReset, BM_CLICK, 0, 0);
                pump(50);
                r.check(g.view_start() == 0 && g.view_end() - g.view_start() == whole, "Analysis: Reset zoom after Zoom in shows the whole song");
            }
        }
        SendMessageW(analysis_, BM_CLICK, 0, 0);
        pump(100);
        r.check(analysis_windows_.size() == 2, "a second Analysis window can be opened (open: " + std::to_string(analysis_windows_.size()) + ", button on: " +
            std::to_string(IsWindowEnabled(analysis_) ? 1 : 0) + ", song: " + std::to_string(controller_->has_song() ? 1 : 0) + ")");
        open_channels();
        pump(300);
        r.check(channels_window_ && IsWindow(channels_window_->hwnd()), "Channels opens");
        open_channels();
        r.check(channels_window_ != nullptr, "opening Channels again reuses the window");
        // Track routing: the modal editor opens and is dismissed through the close box.
        SetTimer(window_, 6, 150, nullptr);
        test_dialog_answer_ = 3;
        test_dialog_seen_ = false;
        update_system_menu_states();
        r.check((GetMenuState(GetSystemMenu(window_, FALSE), CmdTrackRouting, MF_BYCOMMAND) != static_cast<UINT>(-1)) ==
            controller_->view().menu.track_routing_enabled, "Track routing item shown exactly when available (file loaded)");
        SendMessageW(window_, WM_SYSCOMMAND, CmdTrackRouting, 0);
        KillTimer(window_, 6);
        test_dialog_answer_ = 0;
        r.check(test_dialog_seen_, "Track routing editor opens from the system menu");
        r.check(!controller_->track_route(), "cancelling the Track routing editor leaves the routing unchanged");
        // The Channels window's "Track routing..." button (control id 0x7303): visible exactly while routing is available,
        // and pressing it opens the same editor.
        HWND routingButton = channels_window_ ? GetDlgItem(channels_window_->hwnd(), 0x7303) : nullptr;
        r.check(routingButton != nullptr, "Channels window has a Track routing button");
        if (routingButton) {
            channels_window_->on_refresh();
            r.check((IsWindowVisible(routingButton) != FALSE) == controller_->track_routing_available(), "Track routing button shown exactly when routing is available");
            if (controller_->track_routing_available()) {
                SetTimer(window_, 6, 150, nullptr);
                test_dialog_answer_ = 3;
                test_dialog_seen_ = false;
                SendMessageW(routingButton, BM_CLICK, 0, 0);
                KillTimer(window_, 6);
                test_dialog_answer_ = 0;
                r.check(test_dialog_seen_, "Track routing editor opens from the Channels window button");
            }
        }
        close_companions();
        pump(100);
        r.check(analysis_windows_.empty() && !channels_window_, "companion windows close");
    }

    // ---- effective-speed window: changes within the session (the remembered copy is checked by the unit tests and the settings round trip)
    {
        int64_t previous = controller_->effective_speed_window();
        controller_->set_effective_speed_window(500000);
        r.check(controller_->effective_speed_window() == 500000, "the effective-speed window can be changed within the session");
        controller_->set_effective_speed_window(previous);
        r.check(controller_->effective_speed_window() == previous, "the previous value is restored");
    }

    // ---- close path
#ifndef MIDIBN_WIN98_BUILD
    {   // --close-when-done closes the player a moment after Completed, well before the safety limit, and says so;
        // a run that never completes closes at the limit and says that instead
        DWORD ms = 0;
        std::string rep;
        const bool ran = autoclose_child(L"--play --close-when-done 400 --auto-close-ms 20000", L"a", ms, rep);
        r.check(ran && ms < 15000 && rep.find("close_reason=closed after Completed") != std::string::npos && rep.find("play_completed=1") != std::string::npos,
            "close when done: a short song on output None closes after Completed, before the safety limit (" + std::to_string(ms) + " ms)");
        r.check(ran && rep.find("close_reason=closed after Completed") != std::string::npos, "close when done: the report says 'closed after Completed'");
        ms = 0;
        const bool ran2 = autoclose_child(L"--close-when-done 400 --auto-close-ms 1500", L"b", ms, rep);
        r.check(ran2 && ms >= 1300 && ms < 15000 && rep.find("close_reason=closed at the safety limit") != std::string::npos,
            "close when done: a run that never completes closes at the safety limit and says so (" + std::to_string(ms) + " ms, child exit code " + std::to_string(static_cast<long>(g_autoclose_exit_code)) + ", report " +
                (rep.empty() ? std::string("empty") : rep.substr(rep.find("close_reason") == std::string::npos ? 0 : rep.find("close_reason"), 60)) + ")");
    }
#endif
    r.check(true, "reached the end of the checks");
    char summary[128];
#ifdef MIDIBN_WIN98_BUILD
    std::snprintf(summary, sizeof(summary), "SELFTEST: %s (%d checks, %d failures, %d skipped: hidden in the 9x window)\n", r.failures == 0 ? "PASS" : "FAIL", r.checks, r.failures, r.skipped);
    // Trial 9: trial 8's result-2 and result-3 were identical byte for byte, so the result now names the song it used.
    r.text += "Song used: " + U(fixture) + "\n";
#else
    std::snprintf(summary, sizeof(summary), "SELFTEST: %s (%d checks, %d failures)\n", r.failures == 0 ? "PASS" : "FAIL", r.checks, r.failures);
#endif
    r.text += summary;
    if (!options_.result_file.empty()) {
        HANDLE file = CreateFileW(options_.result_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            DWORD written;
            WriteFile(file, r.text.data(), static_cast<DWORD>(r.text.size()), &written, nullptr);
            CloseHandle(file);
        }
    }
    return r.failures == 0 ? 0 : 1;
}

} // namespace ui
} // namespace midibn
