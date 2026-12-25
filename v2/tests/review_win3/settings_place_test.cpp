// the settings files beside the program in a folder with a very long name, and a synth settings file that cannot be written.
//   settings_place_test <player.exe>     (run it on the hidden desktop)
// 1. A copy of the player in a made-up folder of 238 letters, with its settings file beside it: an option changed in the window is written
//    there, and so are the synth settings (a box ticked in the Sonivox window). The same first in a short folder (the known good case).
// 2. In the short folder the synth settings file is made impossible to write: the player must say that settings could not be saved, and
//    stop saying so once the file can be written again. exit 0 = pass, 1 = fail, 2 = could not run.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {
const int kOutput = 111;
int g_checks = 0, g_failed = 0;
void check(bool ok, const std::string& what) { ++g_checks; if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); }
std::wstring big(const std::wstring& p) { return L"\\\\?\\" + p; }
std::string read(const std::wstring& path)
{
    HANDLE f = CreateFileW(big(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return std::string();
    std::string s(1 << 20, '\0');
    DWORD got = 0;
    ReadFile(f, &s[0], static_cast<DWORD>(s.size()), &got, nullptr);
    CloseHandle(f);
    s.resize(got);
    return s;
}
bool write(const std::wstring& path, const std::string& s)
{
    HANDLE f = CreateFileW(big(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const BOOL ok = WriteFile(f, s.data(), static_cast<DWORD>(s.size()), &n, nullptr);
    CloseHandle(f);
    return ok && n == s.size();
}
struct Seen { DWORD pid; HWND owner, found; std::wstring text; int id; };
std::wstring text_of(HWND w) { wchar_t t[1024] = L""; DWORD_PTR r = 0; SendMessageTimeoutW(w, WM_GETTEXT, 1024, reinterpret_cast<LPARAM>(t), SMTO_NORMAL, 5000, &r); return t; }
BOOL CALLBACK top(HWND w, LPARAM l)
{
    Seen* s = reinterpret_cast<Seen*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    RECT r = {};
    if (pid != s->pid || !IsWindowVisible(w) || w == s->owner || !GetWindowRect(w, &r) || r.right - r.left < 250) return TRUE;
    s->found = w;
    return FALSE;
}
BOOL CALLBACK child_text(HWND w, LPARAM l) { Seen* s = reinterpret_cast<Seen*>(l); const std::wstring t = text_of(w); if (t == s->text) { s->found = w; return FALSE; } return TRUE; }
BOOL CALLBACK all_text(HWND w, LPARAM l) { reinterpret_cast<Seen*>(l)->text += text_of(w) + L" | "; return TRUE; }
BOOL CALLBACK first_box(HWND w, LPARAM l)
{
    wchar_t c[32] = L"";
    GetClassNameW(w, c, 32);
    if (_wcsicmp(c, L"Button") == 0 && (GetWindowLongW(w, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX && IsWindowVisible(w) && IsWindowEnabled(w)) { reinterpret_cast<Seen*>(l)->found = w; return FALSE; }
    return TRUE;
}
HWND wait_top(DWORD pid, HWND owner) { Seen s = { pid, owner, nullptr, L"", 0 }; for (int i = 0; i < 300 && !s.found; ++i) { Sleep(25); EnumWindows(top, reinterpret_cast<LPARAM>(&s)); } return s.found; }

struct Player {
    PROCESS_INFORMATION pi = {};
    HWND w = nullptr, page = nullptr, box = nullptr;
    bool start(const std::wstring& exe)
    {
        std::wstring line = L"\"" + exe + L"\" --stay-in-back";
        STARTUPINFOW si = { sizeof si };
        if (!CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { std::printf("ERROR: the copy did not start (%lu)\n", GetLastError()); return false; }
        w = wait_top(pi.dwProcessId, nullptr);
        Sleep(1500);
        return w != nullptr;
    }
    bool open_sonivox()
    {
        const HWND list = GetDlgItem(w, kOutput);
        const LRESULT n = SendMessageW(list, CB_GETCOUNT, 0, 0);
        for (LRESULT i = 0; i < n; ++i) {
            wchar_t t[512] = L"";
            SendMessageW(list, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(t));
            if (std::wstring(t).find(L"Sonivox") == std::wstring::npos) continue;
            SendMessageW(list, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
            SendMessageW(w, WM_COMMAND, MAKEWPARAM(kOutput, CBN_SELCHANGE), reinterpret_cast<LPARAM>(list));
            Sleep(500);
            Seen b = { 0, nullptr, nullptr, L"Synth...", 0 };
            EnumChildWindows(w, child_text, reinterpret_cast<LPARAM>(&b));
            if (!b.found) return false;
            PostMessageW(b.found, BM_CLICK, 0, 0);
            page = wait_top(pi.dwProcessId, w);
            Sleep(500);
            Seen k = { 0, nullptr, nullptr, L"", 0 };
            if (page) EnumChildWindows(page, first_box, reinterpret_cast<LPARAM>(&k));
            box = k.found;
            return box != nullptr;
        }
        return false;
    }
    void tick() { DWORD_PTR r = 0; SendMessageTimeoutW(box, BM_CLICK, 0, 0, SMTO_NORMAL, 5000, &r); Sleep(900); }
    std::wstring words() { Seen s = { 0, nullptr, nullptr, L"", 0 }; EnumChildWindows(w, all_text, reinterpret_cast<LPARAM>(&s)); return s.text; }
    void stop()
    {
        if (!pi.hProcess) return;
        PostMessageW(w, WM_CLOSE, 0, 0);
        if (WaitForSingleObject(pi.hProcess, 15000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 99);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        pi = PROCESS_INFORMATION();
    }
};
} // namespace

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR: say the player's program file\n"); return 2; }
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring shortOne = std::wstring(temp) + L"midibn_place_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(shortOne.c_str(), nullptr);
    const std::wstring longOne = shortOne + L"\\" + std::wstring(238 - shortOne.size() - 1, L'l');
    CreateDirectoryW(big(longOne).c_str(), nullptr);
    bool error = false;
    for (int turn = 0; turn < 2 && !error; ++turn) {
        const std::wstring dir = turn ? longOne : shortOne;
        const std::string kind = turn ? "long folder" : "short folder";
        const std::wstring exe = dir + L"\\p.exe", ini = dir + L"\\MIDIBottleneck Player.ini", synth = dir + L"\\MIDIBottleneck Player synth.ini";
        const std::string first = "format=1\noutput=None\nkdmapi=0\nshow_statistics=1\n";
        if (!CopyFileW(argv[1], big(exe).c_str(), FALSE) || !write(ini, first)) { std::printf("ERROR: could not prepare the %s (%lu)\n", kind.c_str(), GetLastError()); error = true; break; }
        Player p;
        if (!p.start(exe)) { std::printf("ERROR: no window, %s\n", kind.c_str()); error = true; }
        else {
            SendMessageW(p.w, WM_SYSCOMMAND, 0x1F80, 0);   // Show Statistics off
            Sleep(500);
            const std::string now = read(ini);
            check(now != first && !now.empty(), kind + ": the changed option is in the settings file beside the program");
            if (!p.open_sonivox()) { std::printf("ERROR: the Sonivox window or a box in it was not found, %s\n", kind.c_str()); error = true; }
            else {
                p.tick();
                check(!read(synth).empty(), kind + ": the synth settings are in their file beside the program");
                if (turn == 0) {
                    const std::wstring says = L"could not be saved";
                    check(p.words().find(says) == std::wstring::npos, "no word about saving while it works");
                    DeleteFileW(synth.c_str());
                    CreateDirectoryW(synth.c_str(), nullptr);   // a folder of that name: the file cannot be written
                    p.tick();
                    check(p.words().find(says) != std::wstring::npos, "a synth settings file that cannot be written is told in the window");
                    RemoveDirectoryW(synth.c_str());
                    p.tick();
                    check(p.words().find(says) == std::wstring::npos && !read(synth).empty(), "the word goes away once it is written again");
                }
            }
        }
        if (turn == 0 && !error) {   // the player's own settings file, in the same way
            SendMessageW(p.w, WM_SYSCOMMAND, 0x1F80, 0);
            DeleteFileW(ini.c_str());
            CreateDirectoryW(ini.c_str(), nullptr);
            SendMessageW(p.w, WM_SYSCOMMAND, 0x1F30, 0);   // Always on top: nothing else in the window changes
            Sleep(300);
            check(p.words().find(L"could not be saved") != std::wstring::npos, "a player settings file that cannot be written is told in the window");
            RemoveDirectoryW(ini.c_str());
            SendMessageW(p.w, WM_SYSCOMMAND, 0x1F30, 0);
            Sleep(300);
            check(p.words().find(L"could not be saved") == std::wstring::npos && !read(ini).empty(), "and the word goes away once it is written again");
        }
        p.stop();
        Sleep(200);
        for (const std::wstring& f : { exe, ini, synth }) DeleteFileW(big(f).c_str());
    }
    RemoveDirectoryW(big(longOne).c_str());
    if (!RemoveDirectoryW(shortOne.c_str())) std::printf("     (the made-up folder stayed: %lu)\n", GetLastError());
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return error ? 2 : g_failed ? 1 : 0;
}
