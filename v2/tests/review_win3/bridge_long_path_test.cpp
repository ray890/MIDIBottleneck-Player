// the KDMAPI bridge in a folder whose path is longer than 260 characters: does it start the synth app when asked, and does the
// player's message fit?  bridge_long_path_test <the bridge DLL of this program's size>
// The synth app is played by a copy of this program (it only sets an event); the user's own app is never started: every settings file and
// every app path here is in this test's own folder under the temporary folder, which is removed at the end.
// Exit 0 = pass, 1 = fail, 2 = could not run (a synth app that is running already included).
#include <windows.h>
#include "kdmapi_midi_output.h"
#include "win32_platform.h"
#include <cstdio>
#include <string>
using namespace midibn;
namespace {
int fails = 0;
const std::wstring lf = L"\\\\?\\";
void check(bool ok, const char* what) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++fails; }
bool write(const std::wstring& path, const std::string& text)
{
    HANDLE f = CreateFileW((lf + path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    const bool ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &got, nullptr) && got == text.size();
    CloseHandle(f);
    return ok;
}
// 1 = the stand-in app was started, 0 = not, -1 = the trial could not be made
int started(const std::wstring& dll, HANDLE event)
{
    ResetEvent(event);
    const HMODULE m = LoadLibraryW((dll.size() < 260 ? dll : lf + dll).c_str());
    if (!m) { std::printf("ERROR: the bridge could not be loaded (%lu)\n", GetLastError()); return -1; }
    typedef BOOL(WINAPI* Available)();
    const Available available = reinterpret_cast<Available>(GetProcAddress(m, "IsKDMAPIAvailable"));
    const BOOL there = available ? available() : TRUE;
    const int r = there ? -1 : WaitForSingleObject(event, 5000) == WAIT_OBJECT_0 ? 1 : 0;
    if (there) std::printf("ERROR: a synth app is running already: no trial\n");
    FreeLibrary(m);
    return r;
}
std::string message(const std::wstring& dll) { const std::string s = win32::kdmapi_unavailable_message(win32::wide_to_utf8(dll)); return s.substr(0, s.rfind(": ")); }
bool says(const std::string& s, const char* t) { return s.find(t) != std::string::npos; }
} // namespace

int wmain(int argc, wchar_t** argv)
{
    wchar_t name[80] = L"";
    if (argc > 1 && std::wstring(argv[1]) == L"--started-by-bridge") {   // the stand-in app
        GetEnvironmentVariableW(L"MB_BRIDGE_TRIAL", name, 80);
        if (HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, name)) SetEvent(e);
        return 0;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR: say the bridge DLL\n"); return 2; }
    wchar_t temp[MAX_PATH], self[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp) || !GetModuleFileNameW(nullptr, self, MAX_PATH)) return 2;
    swprintf_s(name, L"Local\\MbBridgeTrial%lu", GetCurrentProcessId());
    SetEnvironmentVariableW(L"MB_BRIDGE_TRIAL", name);
    const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, name);
    const std::wstring top = std::wstring(temp) + L"mb-bridge-long-" + std::to_wstring(GetCurrentProcessId()), part(120, L'k');
    const std::wstring app = top + L"\\app", mid = top + L"\\" + part, deep = mid + L"\\" + part, link = mid + L"\\" + part + L"2";
    const std::wstring dll = L"\\MBSynthBridge.dll", exe = L"\\MIDIBottleneckSynth.exe", ini = L"\\MIDIBottleneckSynth.ini", own = L"\\MBSynthBridge.ini";
    bool made = event != nullptr;
    for (const std::wstring& d : { top, app, mid, deep, link }) made = made && CreateDirectoryW((lf + d).c_str(), nullptr);
    for (const std::wstring& d : { app, deep, link }) made = made && CopyFileW(argv[1], (lf + d + dll).c_str(), FALSE);
    for (const std::wstring& d : { app, deep }) made = made && CopyFileW(self, (lf + d + exe).c_str(), FALSE) && write(d + ini, "start_when_asked=1\r\n");
    made = made && write(link + own, "app=" + win32::wide_to_utf8(app + exe) + "\r\n");
    int result = 2;
    if (!made) std::printf("ERROR: the test files could not be made (%lu)\n", GetLastError());
    else {
        const int a = started(app + dll, event), b = started(deep + dll, event), c = started(link + dll, event);
        std::printf("      the app is started: short folder %d, long folder with the app in it %d, long folder that names an app elsewhere %d\n", a, b, c);
        if (a == 1 && b >= 0 && c >= 0) {   // (the short folder is the known case: without it this trial says nothing)
            check(c == 1, "a bridge in a long folder starts the app its settings file names");
            const std::string s = message(app + dll), d = message(deep + dll), l = message(link + dll);
            std::printf("      short: %s\n      long: %s\n      long, app elsewhere: %s\n", s.c_str(), d.c_str(), l.c_str());
            check(says(s, "did not start when asked"), "short folder, box ticked: asked, but did not start");
            check(!says(d, "tick \"") && (b == 1 ? says(d, "did not start when asked") : says(d, "too long a path")), "long folder: the message says why it does not start");
            check(says(l, "did not start when asked"), "long folder that names an app elsewhere: asked, but did not start");
            write(app + ini, "start_when_asked=0\r\n");
            check(says(message(app + dll), "tick \""), "short folder, box not ticked: tick it");
            result = fails ? 1 : 0;
        } else std::printf("ERROR: the known case did not work\n");
    }
    Sleep(300);
    for (const std::wstring& d : { app, deep, link }) for (const std::wstring& f : { dll, exe, ini, own }) DeleteFileW((lf + d + f).c_str());
    for (const std::wstring& d : { link, deep, mid, app, top }) RemoveDirectoryW((lf + d).c_str());
    if (GetFileAttributesW(top.c_str()) != INVALID_FILE_ATTRIBUTES) std::printf("note: something is left in %ls\n", top.c_str());
    std::printf("%d failed\n", fails);
    return result;
}
