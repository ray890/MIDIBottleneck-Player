// Windows 98 SE fork only (never part of the main build): an A-API shim.
//
// Windows 98 has no working "W" (UTF-16) entry points for most of the Win32 functions this player calls: they exist in
// the DLLs only as stubs that fail. This header is force-included (g++ -include) into every fork source file; after
// <windows.h> it redefines each W function the program uses as an inline function that converts UTF-16 to the ANSI code
// page, calls the A function, and (where needed) converts back. The program's own source keeps calling the W names.
// Limit: characters that the ANSI code page of the PC cannot hold become "?" (file names, device names).
// Functions that Windows 98 lacks entirely (SwitchToThread, SetFilePointerEx, ...) are looked up at run time.
#pragma once

#include <windows.h>
#include <mmsystem.h>
#include <process.h>
#include <tlhelp32.h>

#include <cstring>
#include <string>
#include <vector>

namespace w98 {

inline std::string to_ansi(const wchar_t* text, int length = -1)
{
    if (text == nullptr) return std::string();
    int needed = WideCharToMultiByte(CP_ACP, 0, text, length, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return std::string();
    std::string result(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_ACP, 0, text, length, &result[0], needed, nullptr, nullptr);
    if (length < 0 && !result.empty()) result.resize(result.size() - 1);   // drop the terminating NUL
    return result;
}

inline std::wstring to_wide(const char* text, int length = -1)
{
    if (text == nullptr) return std::wstring();
    int needed = MultiByteToWideChar(CP_ACP, 0, text, length, nullptr, 0);
    if (needed <= 0) return std::wstring();
    std::wstring result(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text, length, &result[0], needed);
    if (length < 0 && !result.empty()) result.resize(result.size() - 1);
    return result;
}

inline void* kernel_proc(const char* name)
{
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    return kernel ? reinterpret_cast<void*>(GetProcAddress(kernel, name)) : nullptr;
}

} // namespace w98

static inline HANDLE w98_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition,
    DWORD flags, HANDLE templateFile)
{
    return CreateFileA(w98::to_ansi(name).c_str(), access, share, security, disposition, flags, templateFile);
}

static inline HANDLE w98_CreateEventW(LPSECURITY_ATTRIBUTES security, BOOL manual, BOOL initial, LPCWSTR name)
{
    return CreateEventA(security, manual, initial, name ? w98::to_ansi(name).c_str() : nullptr);
}

// Waitable timers exist from Windows 98 on (not on 95): looked up at run time so that a PC without them gives a
// clear message instead of a start-up failure.
static inline HANDLE w98_CreateWaitableTimerW(LPSECURITY_ATTRIBUTES security, BOOL manual, LPCWSTR name)
{
    typedef HANDLE(WINAPI * Fn)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
    Fn fn = reinterpret_cast<Fn>(w98::kernel_proc("CreateWaitableTimerA"));
    return fn ? fn(security, manual, name ? w98::to_ansi(name).c_str() : nullptr) : nullptr;
}
static inline BOOL w98_SetWaitableTimer(HANDLE timer, const LARGE_INTEGER* due, LONG period, PTIMERAPCROUTINE routine, LPVOID arg,
    BOOL resume)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, const LARGE_INTEGER*, LONG, PTIMERAPCROUTINE, LPVOID, BOOL);
    Fn fn = reinterpret_cast<Fn>(w98::kernel_proc("SetWaitableTimer"));
    return fn ? fn(timer, due, period, routine, arg, resume) : FALSE;
}
static inline BOOL w98_CancelWaitableTimer(HANDLE timer)
{
    typedef BOOL(WINAPI * Fn)(HANDLE);
    Fn fn = reinterpret_cast<Fn>(w98::kernel_proc("CancelWaitableTimer"));
    return fn ? fn(timer) : FALSE;
}

// Port A, step A5: on Windows 95/98/Me the SwitchToThread export may be a placeholder that returns at once, so a playback
// thread that is behind would spin without letting the window run; there Sleep(0) is used and the system function is
// never called.
static inline BOOL w98_SwitchToThread(void)
{
    typedef BOOL(WINAPI * Fn)(void);
    static Fn fn = (GetVersion() & 0x80000000u) != 0 ? nullptr : reinterpret_cast<Fn>(w98::kernel_proc("SwitchToThread"));
    if (fn) return fn();
    Sleep(0);
    return TRUE;
}

static inline HMODULE w98_GetModuleHandleW(LPCWSTR name)
{
    return GetModuleHandleA(name ? w98::to_ansi(name).c_str() : nullptr);
}

static inline DWORD w98_GetModuleFileNameW(HMODULE module, LPWSTR buffer, DWORD size)
{
    char narrow[MAX_PATH * 2];
    DWORD length = GetModuleFileNameA(module, narrow, sizeof narrow);
    if (length == 0) return 0;
    std::wstring wide = w98::to_wide(narrow, static_cast<int>(length));
    DWORD count = static_cast<DWORD>(wide.size() < size ? wide.size() : size - 1);
    std::memcpy(buffer, wide.data(), count * sizeof(wchar_t));
    buffer[count] = L'\0';
    return count;
}

static inline DWORD w98_GetFullPathNameW(LPCWSTR path, DWORD size, LPWSTR buffer, LPWSTR* filePart)
{
    char narrow[MAX_PATH * 2];
    DWORD length = GetFullPathNameA(w98::to_ansi(path).c_str(), sizeof narrow, narrow, nullptr);
    if (length == 0 || length >= sizeof narrow) return 0;
    std::wstring wide = w98::to_wide(narrow, static_cast<int>(length));
    if (size <= wide.size()) return static_cast<DWORD>(wide.size() + 1);
    std::memcpy(buffer, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
    if (filePart) *filePart = nullptr;
    return static_cast<DWORD>(wide.size());
}

static inline DWORD w98_GetFileAttributesW(LPCWSTR path) { return GetFileAttributesA(w98::to_ansi(path).c_str()); }

static inline UINT w98_GetSystemDirectoryW(LPWSTR buffer, UINT size)
{
    char narrow[MAX_PATH];
    UINT length = GetSystemDirectoryA(narrow, sizeof narrow);
    if (length == 0) return 0;
    std::wstring wide = w98::to_wide(narrow, static_cast<int>(length));
    UINT count = static_cast<UINT>(wide.size() < size ? wide.size() : size - 1);
    std::memcpy(buffer, wide.data(), count * sizeof(wchar_t));
    buffer[count] = L'\0';
    return count;
}

// The version resource of a driver file is not read in the fork (only used to recognise a private winmm provider, which
// the fork never loads).
static inline DWORD w98_GetFileVersionInfoSizeW(LPCWSTR, LPDWORD) { return 0; }
static inline BOOL w98_GetFileVersionInfoW(LPCWSTR, DWORD, DWORD, LPVOID) { return FALSE; }
static inline BOOL w98_VerQueryValueW(LPCVOID, LPCWSTR, LPVOID*, PUINT) { return FALSE; }

static inline DWORD w98_FormatMessageW(DWORD flags, LPCVOID source, DWORD id, DWORD lang, LPWSTR buffer, DWORD size, va_list* args)
{
    char narrow[512];
    DWORD length = FormatMessageA(flags & ~static_cast<DWORD>(FORMAT_MESSAGE_ALLOCATE_BUFFER), source, id, lang, narrow, sizeof narrow, args);
    if (length == 0) return 0;
    std::wstring wide = w98::to_wide(narrow, static_cast<int>(length));
    DWORD count = static_cast<DWORD>(wide.size() < size ? wide.size() : size - 1);
    std::memcpy(buffer, wide.data(), count * sizeof(wchar_t));
    buffer[count] = L'\0';
    return count;
}

static inline UINT w98_midiOutGetDevCapsW(UINT_PTR device, LPMIDIOUTCAPSW caps, UINT size)
{
    MIDIOUTCAPSA narrow;
    std::memset(&narrow, 0, sizeof narrow);
    UINT result = midiOutGetDevCapsA(device, &narrow, sizeof narrow);
    if (result != MMSYSERR_NOERROR) return result;
    std::memset(caps, 0, size);
    caps->wMid = narrow.wMid;
    caps->wPid = narrow.wPid;
    caps->vDriverVersion = narrow.vDriverVersion;
    std::wstring name = w98::to_wide(narrow.szPname);
    for (size_t i = 0; i < name.size() && i + 1 < MAXPNAMELEN; ++i) caps->szPname[i] = name[i];
    caps->wTechnology = narrow.wTechnology;
    caps->wVoices = narrow.wVoices;
    caps->wNotes = narrow.wNotes;
    caps->wChannelMask = narrow.wChannelMask;
    caps->dwSupport = narrow.dwSupport;
    return MMSYSERR_NOERROR;
}

static inline UINT w98_midiOutGetErrorTextW(UINT code, LPWSTR buffer, UINT size)
{
    char narrow[MAXERRORLENGTH];
    UINT result = midiOutGetErrorTextA(code, narrow, sizeof narrow);
    std::wstring wide = w98::to_wide(narrow);
    UINT count = static_cast<UINT>(wide.size() < size ? wide.size() : size - 1);
    std::memcpy(buffer, wide.data(), count * sizeof(wchar_t));
    buffer[count] = L'\0';
    return result;
}

// Sonivox step S2: the waveOut sink (waveout_sink.cpp) and the synth panel's temporary folder.
static inline UINT w98_waveOutGetDevCapsW(UINT_PTR device, LPWAVEOUTCAPSW caps, UINT size)
{
    WAVEOUTCAPSA narrow;
    std::memset(&narrow, 0, sizeof narrow);
    UINT result = waveOutGetDevCapsA(device, &narrow, sizeof narrow);
    if (result != MMSYSERR_NOERROR) return result;
    std::memset(caps, 0, size);
    caps->wMid = narrow.wMid;
    caps->wPid = narrow.wPid;
    caps->vDriverVersion = narrow.vDriverVersion;
    std::wstring name = w98::to_wide(narrow.szPname);
    for (size_t i = 0; i < name.size() && i + 1 < MAXPNAMELEN; ++i) caps->szPname[i] = name[i];
    caps->dwFormats = narrow.dwFormats;
    caps->wChannels = narrow.wChannels;
    caps->dwSupport = narrow.dwSupport;
    return MMSYSERR_NOERROR;
}

static inline UINT w98_waveOutGetErrorTextW(UINT code, LPWSTR buffer, UINT size)
{
    char narrow[MAXERRORLENGTH];
    narrow[0] = '\0';
    UINT result = waveOutGetErrorTextA(code, narrow, sizeof narrow);
    std::wstring wide = w98::to_wide(narrow);
    UINT count = static_cast<UINT>(wide.size() < size ? wide.size() : size - 1);
    std::memcpy(buffer, wide.data(), count * sizeof(wchar_t));
    buffer[count] = L'\0';
    return result;
}

static inline DWORD w98_GetTempPathW(DWORD size, LPWSTR buffer)
{
    char narrow[MAX_PATH];
    DWORD length = GetTempPathA(sizeof narrow, narrow);
    if (length == 0 || length >= sizeof narrow) return 0;
    std::wstring wide = w98::to_wide(narrow, static_cast<int>(length));
    if (size <= wide.size()) return static_cast<DWORD>(wide.size() + 1);
    std::memcpy(buffer, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
    return static_cast<DWORD>(wide.size());
}

// GetEnvironmentVariableW: Windows 95/98 lack it (the test programs, which do not link the UI shim's import slots, imported it:
// P21-9XTESTIMP). Same contract as the real call: returns the length without the NUL, or the size needed when the buffer is
// too small or absent, or 0 when the variable is not set. Variables up to 4095 characters.
static inline DWORD w98_GetEnvVarW(LPCWSTR name, LPWSTR buffer, DWORD size)
{
    char narrow[4096];
    DWORD length = GetEnvironmentVariableA(w98::to_ansi(name).c_str(), narrow, sizeof narrow);
    if (length == 0 || length >= sizeof narrow) return length;
    std::wstring wide = w98::to_wide(narrow, static_cast<int>(length));
    if (buffer == nullptr || size <= wide.size()) return static_cast<DWORD>(wide.size() + 1);
    std::memcpy(buffer, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
    return static_cast<DWORD>(wide.size());
}

#define GetEnvironmentVariableW w98_GetEnvVarW
#define waveOutGetDevCapsW w98_waveOutGetDevCapsW
#define waveOutGetErrorTextW w98_waveOutGetErrorTextW
#define GetTempPathW w98_GetTempPathW

// The driver pin of winmm_midi_output.cpp (DriverModulePin): Windows 98 has no working W module walk and no
// GetModuleHandleEx. Module32FirstW/NextW and GetModuleHandleExW are looked up at run time: absent on 98, so
// "no module" and the pin code pins nothing, by its own design ("no snapshot: pin nothing").
// on Windows 2000/XP/10 (the 98 program run there) the real functions are used, so the libraries a
// driver loads are pinned as in the Windows player. Without it OmniMIDI unloaded its BASSWASAPI at every close while
// that library's device-change listener stayed registered with Windows' audio service (MMDevAPI); the next plugged-in
// sound device then made Windows call into the unloaded library and the player closed (crash dumps 12-01 8:07 and
// 8:38 PM: MMDevAPI CDeviceEnumerator::OnPropertyValueChanged reading BASSWASAPI.dll+604c after it was unloaded).
static inline BOOL w98_Module32FirstW(HANDLE snapshot, LPMODULEENTRY32W entry)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, LPMODULEENTRY32W);
    static Fn fn = reinterpret_cast<Fn>(w98::kernel_proc("Module32FirstW"));
    if (fn) return fn(snapshot, entry);
    SetLastError(ERROR_NO_MORE_FILES);
    return FALSE;
}
static inline BOOL w98_Module32NextW(HANDLE snapshot, LPMODULEENTRY32W entry)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, LPMODULEENTRY32W);
    static Fn fn = reinterpret_cast<Fn>(w98::kernel_proc("Module32NextW"));
    if (fn) return fn(snapshot, entry);
    SetLastError(ERROR_NO_MORE_FILES);
    return FALSE;
}
static inline BOOL w98_GetModuleHandleExW(DWORD flags, LPCWSTR name, HMODULE* module)
{
    typedef BOOL(WINAPI * Fn)(DWORD, LPCWSTR, HMODULE*);
    static Fn fn = reinterpret_cast<Fn>(w98::kernel_proc("GetModuleHandleExW"));
    if (fn) return fn(flags, name, module);
    if (module) *module = nullptr;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

#define Module32FirstW w98_Module32FirstW
#define Module32NextW w98_Module32NextW
#define GetModuleHandleExW w98_GetModuleHandleExW
#define CreateFileW w98_CreateFileW
#define CreateEventW w98_CreateEventW
#define CreateWaitableTimerW w98_CreateWaitableTimerW
#define SetWaitableTimer w98_SetWaitableTimer
#define CancelWaitableTimer w98_CancelWaitableTimer
#define SwitchToThread w98_SwitchToThread
#define GetModuleHandleW w98_GetModuleHandleW
#define GetModuleFileNameW w98_GetModuleFileNameW
#define GetFullPathNameW w98_GetFullPathNameW
#define GetFileAttributesW w98_GetFileAttributesW
#define GetSystemDirectoryW w98_GetSystemDirectoryW
#define GetFileVersionInfoSizeW w98_GetFileVersionInfoSizeW
#define GetFileVersionInfoW w98_GetFileVersionInfoW
#define VerQueryValueW w98_VerQueryValueW
#define FormatMessageW w98_FormatMessageW
#define midiOutGetDevCapsW w98_midiOutGetDevCapsW
#define midiOutGetErrorTextW w98_midiOutGetErrorTextW
