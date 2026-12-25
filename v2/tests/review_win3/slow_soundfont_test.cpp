// a soundfont that takes 3 seconds to read, and the player's window: does it stand still?
//   slow_soundfont_test <player.exe> <a MIDI file of over 60 seconds> <a soundfont Sonivox can load> [outputs to play, in this order]     (run it on the hidden desktop)
// The soundfont is held back with an exclusive file lock (an "oplock"): the player's opening of it waits until this program lets go.
// Cases: Play; Stop while it loads and Play again; changing to it during a song; another output chosen while it loads; the window closed
// while it loads; and every other output in the list (Play, then Stop), each on the same window. exit 0 = pass, 1 = fail, 2 = could not run.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace {
const int kOutput = 111, kState = 113, kPlay = 127, kStop = 128;   // main_window.h
const DWORD kHold = 3000, kMayStand = 1000;   // the player waits a moment for a quick opening before it carries on; a busy PC adds to it
int g_checks = 0, g_failed = 0;
bool g_error = false;
void check(bool ok, const std::string& what) { ++g_checks; if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); }
void error(const std::string& what) { g_error = true; std::printf("ERROR: %s\n", what.c_str()); }
std::string narrow(const std::wstring& w) { std::string s; for (wchar_t c : w) s += c < 128 ? static_cast<char>(c) : '?'; return s; }

// Holds back the first opening of the file from arm() on, for kHold milliseconds.
class HeldFile {
public:
    explicit HeldFile(const std::wstring& p) : path_(p) {}
    ~HeldFile() { finish(); }
    bool arm()
    {
        finish();
        opened = false;
        released = false;
        file_ = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) return false;
        ZeroMemory(&o_, sizeof o_);
        o_.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        cancel_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (DeviceIoControl(file_, FSCTL_REQUEST_OPLOCK_LEVEL_1, nullptr, 0, nullptr, 0, nullptr, &o_) || GetLastError() != ERROR_IO_PENDING) { shut(); return false; }
        thread_ = std::thread([this] {
            HANDLE h[2] = { o_.hEvent, cancel_ };
            if (WaitForMultipleObjects(2, h, FALSE, INFINITE) == WAIT_OBJECT_0) { opened = true; WaitForSingleObject(cancel_, kHold); }
            CloseHandle(file_);   // whoever waits goes on
            released = true;
        });
        return true;
    }
    void finish()
    {
        if (!thread_.joinable()) return;
        SetEvent(cancel_);
        thread_.join();
        CloseHandle(o_.hEvent);
        CloseHandle(cancel_);
    }
    std::atomic<bool> opened{ false }, released{ false };
private:
    void shut() { CloseHandle(file_); CloseHandle(o_.hEvent); CloseHandle(cancel_); }
    std::wstring path_;
    HANDLE file_ = INVALID_HANDLE_VALUE, cancel_ = nullptr;
    OVERLAPPED o_ = {};
    std::thread thread_;
};

struct Find { DWORD pid; HWND w; };
BOOL CALLBACK main_window(HWND w, LPARAM l)
{
    Find* f = reinterpret_cast<Find*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    RECT r = {};
    if (pid == f->pid && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == nullptr && GetWindowRect(w, &r) && r.right - r.left > 300) { f->w = w; return FALSE; }
    return TRUE;
}

struct Box { DWORD pid; HWND main; HWND box; std::wstring text; };
BOOL CALLBACK box_text(HWND w, LPARAM l) { wchar_t t[1024] = L""; GetWindowTextW(w, t, 1024); if (t[0]) reinterpret_cast<Box*>(l)->text += std::wstring(t) + L" | "; return TRUE; }
BOOL CALLBACK box_window(HWND w, LPARAM l)
{
    Box* b = reinterpret_cast<Box*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == b->pid && w != b->main && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == b->main) { b->box = w; EnumChildWindows(w, box_text, l); return FALSE; }
    return TRUE;
}

class Player {
public:
    Player(const std::wstring& exe, const std::wstring& song, const std::wstring& root, const std::string& output) : ini(root + L"\\settings.ini")
    {
        if (FILE* f = _wfopen(ini.c_str(), L"wb")) { std::fprintf(f, "format=1\noutput=%s\nkdmapi=0\n", output.c_str()); std::fclose(f); }
        std::wstring line = L"\"" + exe + L"\" --settings \"" + ini + L"\" --stay-in-back \"" + song + L"\"";
        STARTUPINFOW si = { sizeof si };
        if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
        Find f = { pi.dwProcessId, nullptr };
        for (int i = 0; i < 400 && !f.w; ++i) { Sleep(25); EnumWindows(main_window, reinterpret_cast<LPARAM>(&f)); }
        w = f.w;
        for (int i = 0; w && i < 400 && !IsWindowEnabled(GetDlgItem(w, kPlay)); ++i) Sleep(25);
        ready = w && IsWindowEnabled(GetDlgItem(w, kPlay));
        Sleep(700);   // the list of devices comes after the window
    }
    ~Player()
    {
        if (!pi.hProcess) return;
        if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0) { PostMessageW(w, WM_CLOSE, 0, 0); if (WaitForSingleObject(pi.hProcess, 15000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 9); }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DeleteFileW(ini.c_str());
    }
    void press(int id) { PostMessageW(w, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(w, id))); }
    std::wstring text(HWND c)
    {
        wchar_t t[512] = L"";
        DWORD_PTR done = 0;
        SendMessageTimeoutW(c, WM_GETTEXT, 512, reinterpret_cast<LPARAM>(t), SMTO_NORMAL, 10000, &done);
        return t;
    }
    std::wstring state() { return text(GetDlgItem(w, kState)); }
    std::vector<std::wstring> outputs()
    {
        std::vector<std::wstring> v;
        const HWND c = GetDlgItem(w, kOutput);
        const LRESULT n = SendMessageW(c, CB_GETCOUNT, 0, 0);
        for (LRESULT i = 0; i < n; ++i) { wchar_t t[512] = L""; SendMessageW(c, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(t)); v.push_back(t); }
        return v;
    }
    bool choose(const std::wstring& name)
    {
        const std::vector<std::wstring> v = outputs();
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i] == name) {
                const HWND c = GetDlgItem(w, kOutput);
                SendMessageW(c, CB_SETCURSEL, i, 0);
                PostMessageW(w, WM_COMMAND, MAKEWPARAM(kOutput, CBN_SELCHANGE), reinterpret_cast<LPARAM>(c));
                return true;
            }
        return false;
    }
    // The longest time the window left a message unanswered during `ms` (or until `until` is the state's text and the file is let go).
    DWORD stood(DWORD ms, const wchar_t* until = nullptr, HeldFile* held = nullptr)
    {
        DWORD longest = 0;
        for (const DWORD start = GetTickCount(); GetTickCount() - start < ms; Sleep(10)) {
            const DWORD t = GetTickCount();
            DWORD_PTR done = 0;
            SendMessageTimeoutW(w, WM_NULL, 0, 0, SMTO_NORMAL, 20000, &done);
            longest = (std::max)(longest, GetTickCount() - t);
            if (until && (!held || held->released) && state().find(until) == 0) break;
        }
        return longest;
    }
    PROCESS_INFORMATION pi = {};
    std::wstring ini;
    HWND w = nullptr;
    bool ready = false;
};
std::string ms(DWORD n) { return std::to_string(n) + " ms"; }
}

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    for (int i = 1; i < 4; ++i)
        if (argc < 4 || GetFileAttributesW(argv[i]) == INVALID_FILE_ATTRIBUTES) { std::puts("ERROR: give the player, a MIDI file and a soundfont"); return 2; }
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"review_win3_slow_" + std::to_wstring(GetCurrentProcessId()), font = root + L"\\slow.sf2", synths = root + L"\\synths.ini";
    CreateDirectoryW(root.c_str(), nullptr);
    if (!CopyFileW(argv[3], font.c_str(), FALSE)) { std::puts("ERROR: the soundfont could not be copied"); return 2; }
    std::string font8 = narrow(font);
    if (font8.find('?') != std::string::npos) { std::puts("ERROR: the temporary folder's name has letters this test cannot write"); return 2; }
    const std::wstring exe = argv[1], song = argv[2], sonivox = L"Built-in synth (Sonivox)";
    auto write_synths = [&] { if (FILE* f = _wfopen(synths.c_str(), L"wb")) { std::fprintf(f, "sonivox.bank_mode=1\nsonivox.bank_path=%s\nbassmidi.font.count=1\nbassmidi.font.0.path=%s\n", font8.c_str(), font8.c_str()); std::fclose(f); } };
    SetEnvironmentVariableW(L"MIDIBN_SYNTHS_INI", synths.c_str());
    HeldFile held(font);

    for (int part = argc > 4 ? 4 : 0; part < 5; ++part) {   // (outputs named: the last part only)
        write_synths();
        Player p(exe, song, root, part == 2 ? "" : "Built-in synth (Sonivox)");
        if (!p.ready) { error("the player did not start with its song"); break; }
        if (part == 2) {   // a song on another output first
            std::vector<std::wstring> v = p.outputs();
            if (!v.empty()) p.choose(v[0]);
            p.press(kPlay);
            p.stood(4000, L"Playing");
            if (p.state().find(L"Playing") != 0) { error("the song did not start on " + narrow(v.empty() ? L"(no outputs)" : v[0])); continue; }
        }
        if (part < 4 && !held.arm()) { error("the soundfont could not be locked"); break; }
        if (part == 0) {
            p.press(kPlay);
            const DWORD t = p.stood(15000, L"Playing", &held);
            if (!held.opened) { error("the soundfont was not read at Play"); continue; }
            check(t < kMayStand, "Play: the window stood still for " + ms(t) + " of the " + ms(kHold) + " the soundfont took");
            check(p.state().find(L"Playing") == 0, "Play: then it plays (" + narrow(p.state()) + ")");
        } else if (part == 1) {
            p.press(kPlay);
            Sleep(600);
            p.press(kStop);
            const DWORD t = p.stood(kHold + 2500);
            if (!held.opened) { error("the soundfont was not read at Play"); continue; }
            check(t < kMayStand, "Stop while it loads: the window stood still for " + ms(t));
            check(p.state().find(L"Playing") != 0, "Stop while it loads: nothing plays afterwards (" + narrow(p.state()) + ")");
            p.press(kPlay);
            p.stood(6000, L"Playing");
            check(p.state().find(L"Playing") == 0, "Stop while it loads: the next Play plays (" + narrow(p.state()) + ")");
        } else if (part == 2) {
            if (!p.choose(sonivox)) { error("no Sonivox in the list"); continue; }
            const DWORD t = p.stood(15000, L"Playing", &held);
            if (!held.opened) { error("the soundfont was not read at the change"); continue; }
            check(t < kMayStand, "changed to it during a song: the window stood still for " + ms(t));
            check(p.state().find(L"Playing") == 0, "changed to it during a song: the song goes on (" + narrow(p.state()) + ")");
        } else if (part == 3) {
            p.press(kPlay);
            Sleep(600);
            const DWORD asked = GetTickCount();   // (a window that stands still does not answer these questions either)
            const std::vector<std::wstring> v = p.outputs();
            if (v.empty() || !p.choose(v[0])) { error("no list of outputs"); continue; }
            const DWORD answered = GetTickCount() - asked, t = (std::max)(answered, p.stood(15000, L"Playing", &held));
            if (!held.opened) { error("the soundfont was not read at Play"); continue; }
            check(t < kMayStand, "another output chosen while it loads: the window stood still for " + ms(t));
            check(p.state().find(L"Playing") == 0 && p.text(GetDlgItem(p.w, kOutput)) == v[0], "another output chosen while it loads: it plays on " + narrow(v[0]) + " (" + narrow(p.state()) + ")");
        } else {
            // the window closed while it loads, five times with a different moment: the program must end by itself without a fault
            for (int n = 0; n < 5 && argc <= 4; ++n) {
                Player q(exe, song, root, "Built-in synth (Sonivox)");
                if (!q.ready || !held.arm()) { error("the player or the lock was not ready"); break; }
                q.press(kPlay);
                Sleep(250 + 650 * n);   // the last time 2850 ms: just before the soundfont is let go
                const DWORD t = GetTickCount();
                PostMessageW(q.w, WM_CLOSE, 0, 0);
                const bool ended = WaitForSingleObject(q.pi.hProcess, 20000) == WAIT_OBJECT_0;
                DWORD code = 0;
                GetExitCodeProcess(q.pi.hProcess, &code);
                if (!held.opened) { error("the soundfont was not read at Play"); break; }
                char hex[32];
                std::snprintf(hex, sizeof hex, "0x%lX", code);
                check(ended && code == 0, "closed " + ms(250 + 650 * n) + " after Play: the program ended after " + ms(GetTickCount() - t) + ", code " + hex);
            }
            // every other output, on the window of this part
            std::vector<std::wstring> names = p.outputs();
            if (argc > 4) names.assign(argv + 4, argv + argc);
            for (const std::wstring& name : names) {
                if (!p.choose(name)) { error("no output " + narrow(name)); continue; }
                Sleep(300);
                p.press(kPlay);
                const DWORD t = p.stood(8000, L"Playing");
                if (p.state().find(L"Playing") != 0) {
                    Box b = { p.pi.dwProcessId, p.w, nullptr, std::wstring() };
                    EnumWindows(box_window, reinterpret_cast<LPARAM>(&b));
                    std::printf("     the program says: %s\n", b.box ? narrow(b.text).c_str() : "(no message)");
                    if (b.box) { PostMessageW(b.box, WM_CLOSE, 0, 0); Sleep(300); }
                }
                check(p.state().find(L"Playing") == 0, "Play on " + narrow(name) + " (" + narrow(p.state()) + "), stood still for " + ms(t));
                p.press(kStop);
                p.stood(4000, L"Stopped");
            }
        }
        held.finish();
    }
    held.finish();
    for (int i = 0; i < 20 && !DeleteFileW(font.c_str()); ++i) Sleep(100);
    DeleteFileW(synths.c_str());
    RemoveDirectoryW(root.c_str());
    std::printf("%d of %d failed%s\n", g_failed, g_checks, g_error ? ", and something could not be run" : "");
    return g_error ? 2 : g_failed ? 1 : 0;
}
