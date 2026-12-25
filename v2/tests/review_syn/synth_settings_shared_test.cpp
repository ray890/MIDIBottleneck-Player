// two programs with the same settings file, with the real Synth app. Start it on the hidden desktop only:
//   run-hidden.ps1 -Command "& '<...>\synth_settings_shared_test.exe' '<...>\MIDIBottleneckSynth.exe'"
// The app is copied into a new folder in TEMP (its settings stay there) and started with --null-sink: no sound, nothing installed. While it runs,
// the test changes its settings file as a second copy (another Windows account, the same folder) would; then a setting is changed in the app.
// exit 0 = pass, 1 = fail, 2 = could not run (no program, or another copy of the synth is running)
#include <windows.h>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); } }

const UINT kIdEffects = 114;   // main.cpp's control number (IdStatus = 100 and on)
typedef std::map<std::string, std::string> Keys;

struct Windows { DWORD pid; HWND main, panel; };
static BOOL CALLBACK each(HWND h, LPARAM l)
{
    Windows& w = *reinterpret_cast<Windows*>(l);
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != w.pid) return TRUE;
    wchar_t c[80] = L""; GetClassNameW(h, c, 80);
    if (!wcscmp(c, L"MIDIBottleneckSynthWindow")) w.main = h;
    else if (IsWindowVisible(h) && (GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) w.panel = h;
    return TRUE;
}
template <class F> static bool wait_for(int ms, F f) { for (int t = 0; t < ms; t += 50) { if (f()) return true; Sleep(50); } return f(); }

static Keys read(const std::wstring& path)
{
    Keys k;
    std::ifstream f(path.c_str(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq != std::string::npos && eq > 0 && line[0] != '#') k[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return k;
}
static bool write(const std::wstring& path, const Keys& k)
{
    std::ofstream f(path.c_str(), std::ios::binary | std::ios::trunc);
    f << "# MIDIBottleneck Synth: settings\r\n";
    for (const auto& kv : k) f << kv.first << "=" << kv.second << "\r\n";
    return static_cast<bool>(f.flush());
}
static std::string of(const Keys& k, const char* key) { const auto at = k.find(key); return at == k.end() ? std::string("(none)") : at->second; }
static ULONGLONG written_at(const std::wstring& path)
{
    WIN32_FILE_ATTRIBUTE_DATA d = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    return (static_cast<ULONGLONG>(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime;
}

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR no program given\n"); return 2; }
    wchar_t temp[MAX_PATH]; GetTempPathW(MAX_PATH, temp);
    const std::wstring folder = std::wstring(temp) + L"winsyn-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring exe = folder + L"\\MIDIBottleneckSynth.exe", ini = folder + L"\\MIDIBottleneckSynth.ini";
    CreateDirectoryW(folder.c_str(), nullptr);
    if (!CopyFileW(argv[1], exe.c_str(), TRUE)) { std::printf("ERROR copy\n"); return 2; }
    Keys first;
    first["mode"] = "0"; first["effects"] = "0"; first["volume"] = "100"; first["voices"] = "256";
    first["bass_font.count"] = "2"; first["bass_font.0"] = "C:\\not there\\one.sf2"; first["bass_font.1"] = "C:\\not there\\two.sf2";
    if (!write(ini, first)) { std::printf("ERROR settings file\n"); return 2; }

    int result = 0;
    DWORD code = 0;
    std::wstring line = L"\"" + exe + L"\" --null-sink --stay-in-back --exit-after-ms 8000";
    STARTUPINFOW si = {}; si.cb = sizeof si;
    PROCESS_INFORMATION p = {};
    Windows w = {};
    if (!CreateProcessW(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &p)) { std::printf("ERROR start\n"); return 2; }
    const bool up = wait_for(6000, [&] { w = Windows{ p.dwProcessId, nullptr, nullptr }; EnumWindows(each, reinterpret_cast<LPARAM>(&w)); return w.main && w.panel; });
    if (!up) result = 2;
    else {
        Sleep(500);   // the saves of the start are over
        Keys other = read(ini);   // as the second copy saves: its own changes, everything else as it stands
        other["volume"] = "55"; other["voices"] = "1000";
        other["bass_font.count"] = "3"; other["bass_font.0"] = "C:\\not there\\three.sf2"; other["bass_font.1"] = "C:\\not there\\one.sf2"; other["bass_font.2"] = "C:\\not there\\two.sf2";
        if (!write(ini, other)) result = 2;
        const ULONGLONG before = written_at(ini);
        const std::string effects = of(other, "effects");
        Sleep(50);
        // the app's own change: the tick box "Reverb and chorus" turned over, then its command, as a click gives it (the box itself is in the panel)
        HWND box = nullptr;
        struct Find { HWND found; } find = { nullptr };
        EnumChildWindows(w.panel, [](HWND h, LPARAM l) -> BOOL {
            wchar_t t[80] = L""; GetWindowTextW(h, t, 80);
            if (wcscmp(t, L"Reverb and chorus") == 0) { reinterpret_cast<Find*>(l)->found = h; return FALSE; }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&find));
        box = find.found;
        if (!box) EnumChildWindows(w.main, [](HWND h, LPARAM l) -> BOOL {
            wchar_t t[80] = L""; GetWindowTextW(h, t, 80);
            if (wcscmp(t, L"Reverb and chorus") == 0) { reinterpret_cast<Find*>(l)->found = h; return FALSE; }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&find));
        box = find.found;
        if (!box) { std::printf("ERROR the tick box was not found\n"); result = 2; }
        else {
            DWORD_PTR r = 0;
            SendMessageTimeoutW(box, BM_SETCHECK, effects == "1" ? BST_UNCHECKED : BST_CHECKED, 0, SMTO_ABORTIFHUNG, 2000, &r);
            PostMessageW(w.main, WM_COMMAND, kIdEffects, 0);
            if (!wait_for(4000, [&] { return written_at(ini) != before; })) { std::printf("ERROR the app did not save\n"); result = 2; }
            else {
                Sleep(200);
                const Keys now = read(ini);
                std::printf("after the app's save: effects %s, volume %s, voices %s, soundfonts %s: %s | %s | %s\n", of(now, "effects").c_str(), of(now, "volume").c_str(),
                            of(now, "voices").c_str(), of(now, "bass_font.count").c_str(), of(now, "bass_font.0").c_str(), of(now, "bass_font.1").c_str(), of(now, "bass_font.2").c_str());
                check(of(now, "effects") != effects, "the app's own change is saved");
                check(of(now, "volume") == "55" && of(now, "voices") == "1000", "the other program's volume and voices stay");
                check(of(now, "bass_font.count") == "3" && of(now, "bass_font.0") == "C:\\not there\\three.sf2" && of(now, "bass_font.2") == "C:\\not there\\two.sf2",
                      "the other program's list of soundfonts stays whole");
            }
        }
    }
    const bool gone = WaitForSingleObject(p.hProcess, 14000) == WAIT_OBJECT_0;
    if (!gone) TerminateProcess(p.hProcess, 99);   // the program this test started
    WaitForSingleObject(p.hProcess, 5000);
    GetExitCodeProcess(p.hProcess, &code); CloseHandle(p.hThread); CloseHandle(p.hProcess);
    if (!up) std::printf("ERROR the program's window did not come (exit %lu; 1 = another copy is running)\n", code);
    if (!result) {
        check(gone && code == 0, "the program ends by itself with 0");
        const Keys end = read(ini);
        check(of(end, "volume") == "55" && of(end, "bass_font.count") == "3", "the other program's settings are still there after the end");
    }
    DeleteFileW(ini.c_str()); DeleteFileW(exe.c_str()); RemoveDirectoryW(folder.c_str());
    if (result) return result;
    std::printf("synth_settings_shared_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
