// Where the bridge finds the synth app and whether the app's "Start this synth by itself when a program asks for it" box is ticked.
// Header only, kernel32 only (the registry is reached through advapi32 loaded at run time), so the bridge DLL, the player's message and
// the tests share one lookup (finding F1).
#pragma once
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

namespace mbbridge {

inline bool read_small_file(const wchar_t* path, char* buf, DWORD cap, DWORD& got)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    got = 0;
    BOOL ok = ReadFile(f, buf, cap - 1, &got, nullptr);
    CloseHandle(f);
    buf[ok ? got : 0] = 0;
    return ok != FALSE;
}
// Value of `key` in a UTF-8 key=value file (copied into out as UTF-16). False when absent.
inline bool ini_value(const char* text, const char* key, wchar_t* out, int cap)
{
    const size_t klen = strlen(key);
    for (const char* line = text; *line;) {
        const char* end = line;
        while (*end && *end != '\n' && *end != '\r') ++end;
        if (static_cast<size_t>(end - line) > klen && strncmp(line, key, klen) == 0 && line[klen] == '=') {
            const int n = MultiByteToWideChar(CP_UTF8, 0, line + klen + 1, static_cast<int>(end - line - klen - 1), out, cap - 1);
            out[n > 0 ? n : 0] = 0;
            return true;
        }
        line = *end ? end + 1 : end;
    }
    return false;
}
inline void folder_of(wchar_t* path)
{
    wchar_t* cut = nullptr;
    for (wchar_t* p = path; *p; ++p) if (*p == L'\\' || *p == L'/') cut = p;
    if (cut) *cut = 0;
}

// The installed copy's settings file: SettingsPath from HKLM\SOFTWARE\MIDIBottleneck Synth (environment-expanded), else
// %APPDATA%\MIDIBottleneck Synth\MIDIBottleneckSynth.ini. `registryValue` (may be null) replaces the registry read, for tests.
inline bool installed_settings_path(const wchar_t* registryValue, wchar_t* out, DWORD cap)
{
    wchar_t raw[MAX_PATH + 32];
    raw[0] = 0;
    if (registryValue) {
        wcsncpy_s(raw, registryValue, _TRUNCATE);
    } else {
        HMODULE adv = LoadLibraryW(L"advapi32.dll");
        if (adv) {
            typedef LONG (WINAPI* OpenFn)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
            typedef LONG (WINAPI* QueryFn)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
            typedef LONG (WINAPI* CloseFn)(HKEY);
            OpenFn op = reinterpret_cast<OpenFn>(GetProcAddress(adv, "RegOpenKeyExW"));
            QueryFn q = reinterpret_cast<QueryFn>(GetProcAddress(adv, "RegQueryValueExW"));
            CloseFn cl = reinterpret_cast<CloseFn>(GetProcAddress(adv, "RegCloseKey"));
            HKEY key = nullptr;
            if (op && q && cl && op(HKEY_LOCAL_MACHINE, L"SOFTWARE\\MIDIBottleneck Synth", 0, KEY_QUERY_VALUE | 0x0100 /*KEY_WOW64_64KEY*/, &key) == ERROR_SUCCESS) {
                DWORD type = 0, bytes = sizeof(raw) - sizeof(wchar_t);
                if (q(key, L"SettingsPath", nullptr, &type, reinterpret_cast<BYTE*>(raw), &bytes) != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ))
                    raw[0] = 0;
                else
                    raw[bytes / sizeof(wchar_t)] = 0;
                cl(key);
            }
        }
    }
    if (!raw[0]) wcscpy_s(raw, L"%APPDATA%\\MIDIBottleneck Synth\\MIDIBottleneckSynth.ini");
    const DWORD n = ExpandEnvironmentStringsW(raw, out, cap);
    return n > 0 && n <= cap;
}

// True when the box is ticked: start_when_asked=1 in the ini beside the app, or (that ini missing) in the installed copy's settings.
inline bool start_when_asked(const wchar_t* app, const wchar_t* registryValue = nullptr)
{
    static wchar_t appIni[MAX_PATH + 32], inst[MAX_PATH + 32];
    static char text[8192];
    DWORD got = 0;
    wchar_t flag[8];
    // a path that does not fit must never reach wcscpy_s/wcscat_s, which then end the program that asked for the synth.
    // No app (app_path_for found no usable path): nothing to start.
    if (!app[0] || wcslen(app) >= MAX_PATH) return false;
    wcscpy_s(appIni, app);
    folder_of(appIni);
    wcscat_s(appIni, L"\\MIDIBottleneckSynth.ini");   // 24 characters: always fits. Longer than Windows opens = missing
    if (!read_small_file(appIni, text, sizeof text, got)) {
        if (!installed_settings_path(registryValue, inst, MAX_PATH + 32) || !read_small_file(inst, text, sizeof text, got)) return false;
    }
    return ini_value(text, "start_when_asked", flag, 8) && flag[0] == L'1';
}

// The app the bridge in `bridgeFolder` plays through: "app=" in MBSynthBridge.ini there, else MIDIBottleneckSynth.exe in that folder.
// Empty when that path does not fit in `cap` characters (half a path would name another file).
inline void app_path_for(const wchar_t* bridgeFolder, wchar_t* app, DWORD cap)
{
    static char text[8192];
    static wchar_t tmp[32768 + 32];   // the bridge may stand in a folder of 260 characters or more, beside the program that uses it
    DWORD got = 0;
    // Windows opens such a path only in its long form (the prefix below, then the drive); any other path stays as it is
    const bool longForm = wcslen(bridgeFolder) + 24 >= MAX_PATH && bridgeFolder[1] == L':';
    _snwprintf_s(tmp, 32768 + 32, _TRUNCATE, L"%s%s\\MBSynthBridge.ini", longForm ? L"\\\\?\\" : L"", bridgeFolder);
    if (!(read_small_file(tmp, text, sizeof text, got) && ini_value(text, "app", app, static_cast<int>(cap))))
        if (_snwprintf_s(app, cap, _TRUNCATE, L"%s\\MIDIBottleneckSynth.exe", bridgeFolder) < 0) app[0] = 0;
}

} // namespace mbbridge
