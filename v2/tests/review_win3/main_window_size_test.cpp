// the player's main window while it is maximized, minimized, made wider or narrower, and at every Application scale.
//   main_window_size_test <player.exe> [fail|gone]     (run it on the hidden desktop)
//   fail: a width is spoiled on purpose (must end with 1); gone: the player is ended on purpose (must end with 2)
// Drives the real program with window messages (its own settings file). Rules: every frame lies inside the window and the window ends
// just below the last one; a maximized window keeps its screen's width; the Rate model names are the ones that fit the box now; the
// borderless resizing edge is as wide as the scale asks; a minimized window comes back as it was. exit 0 = pass, 1 = fail, 2 = could not run.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
const int kGroup = 100, kOutput = 111, kRate = 120, kPlay = 127;   // main_window.h
const UINT kBorderless = 0x2040, kStatistics = 0x1F80, kProcessing = 0x1F70, kOverlay = 0x2080, kModern = 0x20E0;
const UINT kComboApply = WM_APP + 19;   // main_window.cpp: the view is applied afresh
int g_checks = 0, g_failed = 0;
class Player;
Player* g_player = nullptr;
void still_there();   // a figure of a window that is gone is no result: ERROR, exit 2
void check(bool ok, const std::string& what) { still_there(); ++g_checks; if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); }
std::string n(long v) { return std::to_string(v); }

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

[[noreturn]] void stop_with_error(const std::string& what);
class Player {
public:
    explicit Player(const std::wstring& exe, const std::wstring& root) : ini(root + L"\\settings.ini")
    {
        if (FILE* f = _wfopen(ini.c_str(), L"wb")) { std::fprintf(f, "format=1\noutput=None\nkdmapi=0\nborderless=0\n"); std::fclose(f); }
        std::wstring line = L"\"" + exe + L"\" --settings \"" + ini + L"\" --stay-in-back";
        STARTUPINFOW si = { sizeof si };
        if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
        Find f = { pi.dwProcessId, nullptr };
        for (int i = 0; i < 400 && !f.w; ++i) { Sleep(25); EnumWindows(main_window, reinterpret_cast<LPARAM>(&f)); }
        w = f.w;
        g_player = this;
        Sleep(1500);   // the list of devices comes after the window
        if (w && (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) != WS_CAPTION) command(kBorderless);
    }
    ~Player()
    {
        g_player = nullptr;
        if (!pi.hProcess) return;
        PostMessageW(w, WM_CLOSE, 0, 0);
        if (WaitForSingleObject(pi.hProcess, 15000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 99);
        DWORD code = 99;
        GetExitCodeProcess(pi.hProcess, &code);
        check(code == 0, "the player closes normally (code " + n(static_cast<long>(code)) + ")");
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DeleteFileW(ini.c_str());
    }
    bool send(UINT m, WPARAM a, LPARAM b = 0) { DWORD_PTR r = 0; if (!SendMessageTimeoutW(w, m, a, b, SMTO_NORMAL, 10000, &r)) stop_with_error("message " + n(static_cast<long>(m)) + " got no answer (error " + n(static_cast<long>(GetLastError())) + ")"); Sleep(120); return true; }
    bool command(UINT c) { return send(WM_SYSCOMMAND, c); }
    void scale(int i) { const UINT c[6] = { 0x1FB0, 0x1FC0, 0x1FD0, 0x1FE0, 0x1FF0, 0x2000 }; command(c[i]); }
    void show(int how) { ShowWindow(w, how); Sleep(200); }
    RECT rect() { RECT r = {}; if (!GetWindowRect(w, &r)) stop_with_error("the window's place could not be read (error " + n(static_cast<long>(GetLastError())) + ")"); return r; }
    void width(int x) { const RECT r = rect(); SetWindowPos(w, nullptr, 0, 0, x, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); Sleep(150); }
    long wide() { const RECT r = rect(); return r.right - r.left; }
    long high() { const RECT r = rect(); return r.bottom - r.top; }
    // free room between the last visible frame and the window's lower edge (negative: cut off)
    long room()
    {
        RECT c = {};
        if (!GetClientRect(w, &c)) stop_with_error("the window's size could not be read");
        long last = 0;
        for (int i = 0; i < 4; ++i) {
            const HWND g = GetDlgItem(w, kGroup + i);
            RECT r;
            if (!g || !(GetWindowLongW(g, GWL_STYLE) & WS_VISIBLE) || !GetWindowRect(g, &r)) continue;
            MapWindowPoints(nullptr, w, reinterpret_cast<POINT*>(&r), 2);
            last = std::max<long>(last, r.bottom);
        }
        return c.bottom - last;
    }
    std::vector<std::wstring> rates()
    {
        std::vector<std::wstring> v;
        const HWND c = GetDlgItem(w, kRate);
        for (int i = 0; i < 8; ++i) {
            wchar_t t[256] = L"";
            if (SendMessageW(c, CB_GETLBTEXTLEN, static_cast<WPARAM>(i), 0) < 256) SendMessageW(c, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(t));
            v.push_back(t);
        }
        return v;
    }
    // how many points of the controls (not the frames and labels, which never answer) are left to the window's resizing edge
    int edge()
    {
        int count = 0;
        for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            RECT k;
            if (!IsWindowVisible(c) || !IsWindowEnabled(c) || !(GetWindowLongW(c, GWL_STYLE) & WS_TABSTOP) || !GetWindowRect(c, &k)) continue;
            for (int x = k.left; x < k.right; ++x)
                if (SendMessageW(c, WM_NCHITTEST, 0, MAKELPARAM(x, (k.top + k.bottom) / 2)) == HTTRANSPARENT) ++count;
        }
        return count;
    }
    PROCESS_INFORMATION pi = {};
    HWND w = nullptr;
    std::wstring ini;
};
void stop_with_error(const std::string& what)
{
    Player* const p = g_player;
    g_player = nullptr;
    std::string state;
    if (p && p->pi.hProcess) {
        DWORD code = 0;
        if (WaitForSingleObject(p->pi.hProcess, 500) == WAIT_OBJECT_0 && GetExitCodeProcess(p->pi.hProcess, &code)) {
            char t[120];
            std::snprintf(t, sizeof t, "; the player ended with code %lu (0x%08lX)%s", code, code, code >= 0xC0000000 || code == 3 ? ": it CRASHED" : "");
            state = t;
        } else { TerminateProcess(p->pi.hProcess, 99); WaitForSingleObject(p->pi.hProcess, 5000); state = "; the player was still running and was ended"; }
        DeleteFileW(p->ini.c_str());
        RemoveDirectoryW(p->ini.substr(0, p->ini.find_last_of(L'\\')).c_str());
    }
    std::printf("ERROR: %s%s. %d checks before it, %d failed\n", what.c_str(), state.c_str(), g_checks, g_failed);
    std::exit(2);
}
void still_there()
{
    if (g_player && (!IsWindow(g_player->w) || WaitForSingleObject(g_player->pi.hProcess, 0) != WAIT_TIMEOUT)) stop_with_error("the player's window is gone");
}
const int kPercent[6] = { 50, 75, 100, 125, 150, 200 };
} // namespace

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR: say the player's program file\n"); return 2; }
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"midibn_size_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(root.c_str(), nullptr);
    {
        Player p(argv[1], root);
        if (!p.w || !GetDlgItem(p.w, kPlay)) { std::printf("ERROR: the player's window did not come\n"); return 2; }
        MONITORINFO mi = { sizeof mi };
        GetMonitorInfoW(MonitorFromWindow(p.w, MONITOR_DEFAULTTONEAREST), &mi);
        const long work = mi.rcWork.right - mi.rcWork.left;
        std::printf("     screen's working width %ld\n", work);
        const auto fits = [&](const std::string& what) {
            const long r = p.room();
            check(r >= 0 && r <= 24, what + ": room under the last frame " + n(r));
        };
        const auto fullWidth = [&](const std::string& what) {
            const long x = p.wide();
            check(IsZoomed(p.w) && x >= work && x <= work + 32, what + ": maximized, width " + n(x));
        };
        const auto names = [&](const std::string& what) {
            const std::vector<std::wstring> now = p.rates();
            p.send(kComboApply, 0);
            const std::vector<std::wstring> fresh = p.rates();
            int other = 0;
            for (size_t i = 0; i < now.size(); ++i) if (now[i] != fresh[i]) ++other;
            check(other == 0 && !now[0].empty(), what + ": Rate model names that do not match the box's width " + n(other));
        };

        std::printf("-- maximized\n");
        for (int from : { 460, 900 }) {
            p.width(from);
            fits("width " + n(from));
            p.show(SW_MAXIMIZE);
            fullWidth("from width " + n(from));
            fits("maximized from width " + n(from));
            p.command(kStatistics);
            fits("maximized, Statistics hidden");
            p.command(kStatistics);
            fits("maximized, Statistics shown");
            p.command(kProcessing);
            fits("maximized, Processing model hidden");
            p.command(kProcessing);
            fits("maximized, Processing model shown");
            p.show(SW_RESTORE);
            fits("restored to width " + n(from));
            if (argc > 2 && std::wstring(argv[2]) == L"fail") p.width(from + 40);
            if (argc > 2 && std::wstring(argv[2]) == L"gone") { TerminateProcess(p.pi.hProcess, 1); Sleep(300); }
            check(p.wide() == from, "restored width " + n(p.wide()) + " of " + n(from));
        }
        std::printf("-- the scale of a maximized window\n");
        p.show(SW_MAXIMIZE);
        for (int i : { 0, 1, 4, 5, 3, 2 }) {
            p.scale(i);
            fullWidth("scale " + n(kPercent[i]));
            fits("scale " + n(kPercent[i]));
        }
        p.show(SW_RESTORE);
        fits("restored after the scales");
        check(p.wide() == 900, "restored after the scales: width " + n(p.wide()) + " of 900");
        p.show(SW_MAXIMIZE);
        p.scale(4);
        p.show(SW_RESTORE);
        check(p.wide() >= 1335 && p.wide() <= 1350, "made larger while maximized: restored width " + n(p.wide()) + " (900 at 100 %)");
        p.scale(2);

        std::printf("-- made wider and narrower\n");
        for (int x : { 440, 520, 600, 640, 700, 900, 640, 560, 480, 440, 1000, 440 }) {
            p.width(x);
            names("width " + n(x));
        }
        for (int i : { 0, 5, 1, 4, 3 }) {
            p.scale(i);
            size_t kinds = 0;
            std::wstring last;
            for (int x : { 300, 1500, 700, 300, 900, 1100, 500 }) {
                p.width(x);
                names("scale " + n(kPercent[i]) + ", width " + n(p.wide()));
                std::wstring all;
                for (const std::wstring& t : p.rates()) all += t + L"|";
                if (all != last) ++kinds;
                last = all;
            }
            std::printf("     (the names changed %d times)\n", static_cast<int>(kinds) - 1);
        }
        p.scale(2);
        p.width(900);

        std::printf("-- a list that is open while the view is applied afresh\n");
        {
            const HWND list = GetDlgItem(p.w, kOutput);
            SendMessageW(list, CB_SHOWDROPDOWN, TRUE, 0);
            const LRESULT was = SendMessageW(list, CB_GETCURSEL, 0, 0);
            p.send(kComboApply, 0);
            const LRESULT is = SendMessageW(list, CB_GETCURSEL, 0, 0);
            const bool open = SendMessageW(list, CB_GETDROPPEDSTATE, 0, 0) != 0;
            check(open && was >= 0 && is == was, "the open output list keeps its marked line (" + n(static_cast<long>(was)) + " -> " + n(static_cast<long>(is)) + ")");
            SendMessageW(list, CB_SHOWDROPDOWN, FALSE, 0);
            Sleep(200);
            check(SendMessageW(list, CB_GETCURSEL, 0, 0) == was, "and the chosen output when it closes");
        }

        std::printf("-- the resizing edge of the borderless window\n");
        p.command(kModern);
        check(!(GetWindowLongW(p.w, GWL_STYLE) & WS_DLGFRAME), "borderless");
        for (int i : { 5, 0, 1, 4, 0, 2 }) {
            p.scale(i);
            const int now = p.edge();
            p.command(kBorderless);
            p.command(kBorderless);
            const int fresh = p.edge();
            check(now == fresh, "scale " + n(kPercent[i]) + ": points of the controls in the edge " + n(now) + ", switched on afresh " + n(fresh));
        }
        p.show(SW_MAXIMIZE);
        fits("borderless, maximized");
        p.scale(1);
        check(IsZoomed(p.w) && p.wide() == work, "borderless, maximized, scale 75: width " + n(p.wide()));
        fits("borderless, maximized, scale 75");
        p.scale(2);
        p.show(SW_RESTORE);

        std::printf("-- minimized\n");
        for (int frame = 0; frame < 2; ++frame) {   // borderless first, then the usual frame
            const std::string kind = frame ? "framed" : "borderless";
            p.width(300);   // the smallest it takes
            const long x = p.wide(), y = p.high();
            p.show(SW_SHOWMINNOACTIVE);
            p.show(SW_SHOWNOACTIVATE);
            check(p.wide() == x && p.high() == y, kind + ": came back " + n(p.wide()) + " x " + n(p.high()) + " of " + n(x) + " x " + n(y));
            p.width(700);
            RECT a = {}, b = {}, k = {};
            GetWindowRect(p.w, &a);
            GetClientRect(p.w, &k);
            p.show(SW_SHOWMINNOACTIVE);
            p.command(kBorderless);
            p.show(SW_SHOWNOACTIVATE);
            GetWindowRect(p.w, &b);
            RECT m = {};
            GetClientRect(p.w, &m);
            std::printf("     %s: %ld,%ld client %ld -> %ld,%ld client %ld\n", kind.c_str(), a.left, a.top, k.right, b.left, b.top, m.right);
            check(!IsIconic(p.w) && m.right >= 640 && m.right <= 760 && b.left > -200 && b.top > -200, kind + ", frame changed while minimized: the window comes back whole");
            fits(kind + ", frame changed while minimized");
        }
        p.width(700);
        p.show(SW_SHOWMINNOACTIVE);
        p.scale(4);
        p.show(SW_SHOWNOACTIVATE);
        check(p.wide() > 1000 && p.wide() < 1080, "scale 150 while minimized: width " + n(p.wide()) + " (700 at 100 %)");
        fits("scale 150 while minimized");
        p.scale(2);
    }
    RemoveDirectoryW(root.c_str());
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
