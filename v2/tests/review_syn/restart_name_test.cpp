// the name Windows gets for a file it must delete at the next restart. A 32-bit Synth names the real System32 "Sysnative", which
// Windows' own start-up does not know. Nothing is written: the Windows call that makes the entry is replaced by a stand-in.
//   restart_name_test.exe        exit 0 = pass, 1 = fail, 2 = could not run
#include "system_install.h"
#include <cstdio>

static int g_failed = 0, g_checks = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failed; std::printf("FAIL %s\n", what); } }
static std::wstring g_name;
static int g_off = 0, g_moves = 0;
static bool g_wasOff = false, g_refuse = false, g_reaches = false;
static BOOL WINAPI off(PVOID* old) { if (g_refuse) return FALSE; ++g_off; *old = &g_off; return TRUE; }
static BOOL WINAPI on(PVOID old) { if (old == &g_off) --g_off; return TRUE; }
static BOOL WINAPI move_stand_in(LPCWSTR from, LPCWSTR to, DWORD flags)
{
    ++g_moves; g_wasOff = g_off == 1;
    g_name = to || flags != MOVEFILE_DELAY_UNTIL_REBOOT ? L"wrong call" : from;
    g_reaches = GetFileAttributesW(from) != INVALID_FILE_ATTRIBUTES;
    SetLastError(5);
    return from[wcslen(from) - 1] != L'!';
}

int main()
{
    using namespace mbsynth;
    const RestartCalls wow = { off, on, move_stand_in }, plain = { nullptr, nullptr, move_stand_in };
    const std::wstring w = L"C:\\Windows";
    check(remove_at_restart_with(wow, w, L"C:\\Windows\\Sysnative\\mbsynthdrv.dll.1.old") && g_name == L"C:\\Windows\\System32\\mbsynthdrv.dll.1.old" && g_wasOff && !g_off,
          "Sysnative becomes System32, with the redirection off for the call and back on after it");
    check(remove_at_restart_with(wow, w, L"c:\\WINDOWS\\sysnative\\a.dll") && g_name == L"C:\\Windows\\System32\\a.dll", "upper and lower case");
    for (const wchar_t* p : { L"C:\\Windows\\System32\\a.dll", L"C:\\Windows\\SysWOW64\\a.dll", L"C:\\Program Files (x86)\\MIDIBottleneck Synth", L"C:\\Windows\\SysnativeX\\a.dll" })
        check(remove_at_restart_with(wow, w, p) && g_name == p && !g_wasOff && remove_at_restart_with(plain, w, p) && g_name == p, "any other path is unchanged");
    check(!remove_at_restart_with(wow, w, L"C:\\Windows\\Sysnative\\a!") && GetLastError() == 5 && !g_off, "a refusal: the redirection is back on, Windows' reason is kept");
    const int before = g_moves;
    check(!remove_at_restart_with(plain, w, L"C:\\Windows\\Sysnative\\a.dll"), "no way to turn the redirection off: refused");
    g_refuse = true;
    check(!remove_at_restart_with(wow, w, L"C:\\Windows\\Sysnative\\a.dll") && g_moves == before, "the redirection stays on: refused, SysWOW64 is not touched");
    // A 32-bit test on 64-bit Windows: with Windows' own redirection calls the real name reaches a file that SysWOW64 does not have.
    BOOL is32on64 = FALSE;
    IsWow64Process(GetCurrentProcess(), &is32on64);
    if (is32on64) {
        wchar_t win[MAX_PATH] = L"";
        GetWindowsDirectoryW(win, MAX_PATH);
        const HMODULE k = GetModuleHandleW(L"kernel32.dll");
        const RestartCalls real = { reinterpret_cast<RestartCalls::Disable>(GetProcAddress(k, "Wow64DisableWow64FsRedirection")),
                                    reinterpret_cast<RestartCalls::Revert>(GetProcAddress(k, "Wow64RevertWow64FsRedirection")), move_stand_in };
        const std::wstring only64 = std::wstring(win) + L"\\System32\\smss.exe";
        check(GetFileAttributesW(only64.c_str()) == INVALID_FILE_ATTRIBUTES, "smss.exe is not in SysWOW64");
        check(remove_at_restart_with(real, win, std::wstring(win) + L"\\Sysnative\\smss.exe") && g_reaches, "the call reaches the real System32");
        check(GetFileAttributesW(only64.c_str()) == INVALID_FILE_ATTRIBUTES, "the redirection is back on");
    } else std::printf("NOT CHECKED: Windows' own redirection calls (only a 32-bit test on 64-bit Windows has them)\n");
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "PASS", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
