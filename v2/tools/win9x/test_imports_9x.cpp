// Windows 98 / 95 i586 and 386 TEST programs only (12-03); never linked into a player or package.
// Same mechanism as platform/win9x/w98_kernel32_stubs.cpp: the definition of the import symbol "__imp__<Name>@<bytes>" given here
// wins over the import library, so the test .exe no longer imports the function (Windows 95 and 98 refuse to start a program
// that imports something they lack or only stub). The tests call the "W" (UTF-16) functions directly; Windows 9x has no working
// ones, so on Windows 9x each is answered by the ANSI function with conversion, and on Windows NT and later the real function is
// looked up and called unchanged (so the results on Windows 10 do not change). Functions Windows 95/98 lack are looked up at run
// time with a plain fallback. What the tests check is not changed; on 9x only how the test reaches the system differs.
#include <windows.h>
#include <mmsystem.h>

#include <cstring>
#include <string>

namespace {

bool nt() { return (GetVersion() & 0x80000000u) == 0; }

void* proc(const char* dll, const char* name)
{
    HMODULE m = GetModuleHandleA(dll);
    if (!m) m = LoadLibraryA(dll);
    return m ? reinterpret_cast<void*>(GetProcAddress(m, name)) : nullptr;
}

std::string narrow(const wchar_t* t)
{
    if (!t) return std::string();
    int n = WideCharToMultiByte(CP_ACP, 0, t, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 1, '\0');
    if (n > 0) WideCharToMultiByte(CP_ACP, 0, t, -1, &s[0], n, nullptr, nullptr);
    s.resize(std::strlen(s.c_str()));
    return s;
}

void widen_into(const char* t, wchar_t* out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    MultiByteToWideChar(CP_ACP, 0, t, -1, out, static_cast<int>(cap));
    out[cap - 1] = 0;
}

#define NT_CALL(self, dll, name, ...)                                                                                            \
    if (nt()) {                                                                                                                  \
        static auto real = reinterpret_cast<decltype(&self)>(proc(dll, name));                                                              \
        if (real) return real(__VA_ARGS__);                                                                                      \
    }

BOOL WINAPI s_CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa)
{
    NT_CALL(s_CreateDirectoryW, "kernel32.dll", "CreateDirectoryW", path, sa);
    return CreateDirectoryA(narrow(path).c_str(), sa);
}

BOOL WINAPI s_DeleteFileW(LPCWSTR path)
{
    NT_CALL(s_DeleteFileW, "kernel32.dll", "DeleteFileW", path);
    return DeleteFileA(narrow(path).c_str());
}

void find_to_wide(const WIN32_FIND_DATAA& a, WIN32_FIND_DATAW* w)
{
    std::memset(w, 0, sizeof *w);
    w->dwFileAttributes = a.dwFileAttributes;
    w->ftCreationTime = a.ftCreationTime;
    w->ftLastAccessTime = a.ftLastAccessTime;
    w->ftLastWriteTime = a.ftLastWriteTime;
    w->nFileSizeHigh = a.nFileSizeHigh;
    w->nFileSizeLow = a.nFileSizeLow;
    widen_into(a.cFileName, w->cFileName, MAX_PATH);
    widen_into(a.cAlternateFileName, w->cAlternateFileName, 14);
}

HANDLE WINAPI s_FindFirstFileW(LPCWSTR pattern, LPWIN32_FIND_DATAW data)
{
    NT_CALL(s_FindFirstFileW, "kernel32.dll", "FindFirstFileW", pattern, data);
    WIN32_FIND_DATAA a;
    HANDLE h = FindFirstFileA(narrow(pattern).c_str(), &a);
    if (h != INVALID_HANDLE_VALUE) find_to_wide(a, data);
    return h;
}

BOOL WINAPI s_FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW data)
{
    NT_CALL(s_FindNextFileW, "kernel32.dll", "FindNextFileW", h, data);
    WIN32_FIND_DATAA a;
    if (!FindNextFileA(h, &a)) return FALSE;
    find_to_wide(a, data);
    return TRUE;
}

BOOL WINAPI s_GetVolumeInformationW(LPCWSTR root, LPWSTR volName, DWORD volSize, LPDWORD serial, LPDWORD maxComp, LPDWORD flags,
                                    LPWSTR fsName, DWORD fsSize)
{
    NT_CALL(s_GetVolumeInformationW, "kernel32.dll", "GetVolumeInformationW", root, volName, volSize, serial, maxComp, flags, fsName, fsSize);
    char v[MAX_PATH + 1] = {0}, f[MAX_PATH + 1] = {0};
    std::string r = narrow(root);
    if (!GetVolumeInformationA(root ? r.c_str() : nullptr, v, MAX_PATH, serial, maxComp, flags, f, MAX_PATH)) return FALSE;
    if (volName) widen_into(v, volName, volSize);
    if (fsName) widen_into(f, fsName, fsSize);
    return TRUE;
}

UINT WINAPI s_GetWindowsDirectoryW(LPWSTR buffer, UINT size)
{
    NT_CALL(s_GetWindowsDirectoryW, "kernel32.dll", "GetWindowsDirectoryW", buffer, size);
    char a[MAX_PATH + 1] = {0};
    UINT n = GetWindowsDirectoryA(a, MAX_PATH);
    if (n == 0 || n >= size) return n ? n + 1 : 0;
    widen_into(a, buffer, size);
    return n;
}

// Run-time lookups with a plain fallback for functions Windows 95/98 lack.
BOOL WINAPI s_GetFileSizeEx(HANDLE h, PLARGE_INTEGER size)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, PLARGE_INTEGER);
    static Fn fn = reinterpret_cast<Fn>(proc("kernel32.dll", "GetFileSizeEx"));
    if (fn) return fn(h, size);
    DWORD high = 0;
    DWORD low = GetFileSize(h, &high);
    if (low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) return FALSE;
    size->u.LowPart = low;
    size->u.HighPart = static_cast<LONG>(high);
    return TRUE;
}

BOOL WINAPI s_SetFilePointerEx(HANDLE h, LARGE_INTEGER move, PLARGE_INTEGER newPos, DWORD method)
{
    typedef BOOL(WINAPI * Fn)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
    static Fn fn = reinterpret_cast<Fn>(proc("kernel32.dll", "SetFilePointerEx"));
    if (fn) return fn(h, move, newPos, method);
    LONG high = move.u.HighPart;
    DWORD low = SetFilePointer(h, static_cast<LONG>(move.u.LowPart), &high, method);
    if (low == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) return FALSE;
    if (newPos) {
        newPos->u.LowPart = low;
        newPos->u.HighPart = high;
    }
    return TRUE;
}

BOOL WINAPI s_GlobalMemoryStatusEx(LPMEMORYSTATUSEX ex)
{
    typedef BOOL(WINAPI * Fn)(LPMEMORYSTATUSEX);
    static Fn fn = reinterpret_cast<Fn>(proc("kernel32.dll", "GlobalMemoryStatusEx"));
    if (fn) return fn(ex);
    MEMORYSTATUS m;
    m.dwLength = sizeof m;
    GlobalMemoryStatus(&m);
    ex->dwMemoryLoad = m.dwMemoryLoad;
    ex->ullTotalPhys = m.dwTotalPhys;
    ex->ullAvailPhys = m.dwAvailPhys;
    ex->ullTotalPageFile = m.dwTotalPageFile;
    ex->ullAvailPageFile = m.dwAvailPageFile;
    ex->ullTotalVirtual = m.dwTotalVirtual;
    ex->ullAvailVirtual = m.dwAvailVirtual;
    ex->ullAvailExtendedVirtual = 0;
    return TRUE;
}

void WINAPI s_GetNativeSystemInfo(LPSYSTEM_INFO info)
{
    typedef void(WINAPI * Fn)(LPSYSTEM_INFO);
    static Fn fn = reinterpret_cast<Fn>(proc("kernel32.dll", "GetNativeSystemInfo"));
    if (fn) fn(info); else GetSystemInfo(info);
}

BOOL WINAPI s_GetVolumePathNameW(LPCWSTR file, LPWSTR out, DWORD size)
{
    NT_CALL(s_GetVolumePathNameW, "kernel32.dll", "GetVolumePathNameW", file, out, size);
    // 9x: the drive root of the path ("C:\"), or the UNC share start is not handled (not needed by the tests).
    std::wstring p = file ? file : L"";
    if (p.size() >= 2 && p[1] == L':' && size >= 4) {
        out[0] = p[0]; out[1] = L':'; out[2] = L'\\'; out[3] = 0;
        return TRUE;
    }
    char a[MAX_PATH + 1] = {0};
    if (!GetCurrentDirectoryA(MAX_PATH, a) || a[1] != ':' || size < 4) return FALSE;
    out[0] = static_cast<wchar_t>(a[0]); out[1] = L':'; out[2] = L'\\'; out[3] = 0;
    return TRUE;
}

BOOL WINAPI s_GetDiskFreeSpaceExW(LPCWSTR dir, PULARGE_INTEGER avail, PULARGE_INTEGER total, PULARGE_INTEGER freeBytes)
{
    NT_CALL(s_GetDiskFreeSpaceExW, "kernel32.dll", "GetDiskFreeSpaceExW", dir, avail, total, freeBytes);
    std::string d = narrow(dir);
    typedef BOOL(WINAPI * ExA)(LPCSTR, PULARGE_INTEGER, PULARGE_INTEGER, PULARGE_INTEGER);
    static ExA ex = reinterpret_cast<ExA>(proc("kernel32.dll", "GetDiskFreeSpaceExA"));
    if (ex) return ex(dir ? d.c_str() : nullptr, avail, total, freeBytes);
    DWORD spc = 0, bps = 0, fc = 0, tc = 0;   // original Windows 95: cluster counts (at most 2 GB volumes)
    char root[4] = { 0, 0, 0, 0 };
    if (d.size() >= 2 && d[1] == ':') { root[0] = d[0]; root[1] = ':'; root[2] = '\\'; }
    if (!GetDiskFreeSpaceA(root[0] ? root : nullptr, &spc, &bps, &fc, &tc)) return FALSE;
    unsigned long long unit = static_cast<unsigned long long>(spc) * bps;
    if (avail) avail->QuadPart = unit * fc;
    if (freeBytes) freeBytes->QuadPart = unit * fc;
    if (total) total->QuadPart = unit * tc;
    return TRUE;
}

// No processor-feature query on Windows 95/98: "no feature" (the probe then reports it as absent).
BOOL WINAPI s_IsProcessorFeaturePresent(DWORD feature)
{
    typedef BOOL(WINAPI * Fn)(DWORD);
    static Fn fn = reinterpret_cast<Fn>(proc("kernel32.dll", "IsProcessorFeaturePresent"));
    return fn ? fn(feature) : FALSE;
}

// msvcrt's wcscpy_s is not in Windows 95/98's msvcrt: always the plain copy here (same result; the length is checked).
extern "C" int __cdecl s_wcscpy_s(wchar_t* dest, size_t size, const wchar_t* src)
{
    if (!dest || size == 0) return 22;
    if (!src) { dest[0] = 0; return 22; }
    size_t i = 0;
    for (; i + 1 < size && src[i]; ++i) dest[i] = src[i];
    dest[i] = 0;
    return src[i] ? 34 : 0;   // EINVAL / ERANGE
}

// gdi32 EnumFontFamiliesExW: the 9x path enumerates with the ANSI function and hands the W callback converted face names.
struct FontEnumCtx { FONTENUMPROCW proc; LPARAM param; };

int CALLBACK font_enum_a(const LOGFONTA* lf, const TEXTMETRICA*, DWORD type, LPARAM param)
{
    FontEnumCtx* ctx = reinterpret_cast<FontEnumCtx*>(param);
    ENUMLOGFONTEXW w;
    NEWTEXTMETRICEXW tm;
    std::memset(&w, 0, sizeof w);
    std::memset(&tm, 0, sizeof tm);
    w.elfLogFont.lfCharSet = lf->lfCharSet;
    w.elfLogFont.lfWeight = lf->lfWeight;
    w.elfLogFont.lfHeight = lf->lfHeight;
    widen_into(lf->lfFaceName, w.elfLogFont.lfFaceName, LF_FACESIZE);
    return ctx->proc(&w.elfLogFont, reinterpret_cast<const TEXTMETRICW*>(&tm), type, ctx->param);
}

int WINAPI s_EnumFontFamiliesExW(HDC dc, LPLOGFONTW lf, FONTENUMPROCW fn, LPARAM param, DWORD flags)
{
    NT_CALL(s_EnumFontFamiliesExW, "gdi32.dll", "EnumFontFamiliesExW", dc, lf, fn, param, flags);
    LOGFONTA a;
    std::memset(&a, 0, sizeof a);
    a.lfCharSet = lf->lfCharSet;
    a.lfPitchAndFamily = lf->lfPitchAndFamily;
    std::string face = narrow(lf->lfFaceName);
    std::strncpy(a.lfFaceName, face.c_str(), LF_FACESIZE - 1);
    FontEnumCtx ctx = { fn, param };
    return EnumFontFamiliesExA(dc, &a, reinterpret_cast<FONTENUMPROCA>(font_enum_a), reinterpret_cast<LPARAM>(&ctx), flags);
}

// user32 window functions: on 9x an ANSI window class and window (the tests' window procedures are not used for text).
ATOM WINAPI s_RegisterClassExW(const WNDCLASSEXW* wc)
{
    NT_CALL(s_RegisterClassExW, "user32.dll", "RegisterClassExW", wc);
    WNDCLASSEXA a;
    std::memset(&a, 0, sizeof a);
    a.cbSize = sizeof a; a.style = wc->style; a.lpfnWndProc = wc->lpfnWndProc; a.cbClsExtra = wc->cbClsExtra;
    a.cbWndExtra = wc->cbWndExtra; a.hInstance = wc->hInstance; a.hIcon = wc->hIcon; a.hCursor = wc->hCursor;
    a.hbrBackground = wc->hbrBackground; a.hIconSm = wc->hIconSm;
    std::string cls = narrow(wc->lpszClassName), menu = narrow(wc->lpszMenuName);
    a.lpszClassName = cls.c_str();
    a.lpszMenuName = wc->lpszMenuName ? menu.c_str() : nullptr;
    return RegisterClassExA(&a);
}

BOOL WINAPI s_UnregisterClassW(LPCWSTR cls, HINSTANCE inst)
{
    NT_CALL(s_UnregisterClassW, "user32.dll", "UnregisterClassW", cls, inst);
    return UnregisterClassA(narrow(cls).c_str(), inst);
}

LRESULT WINAPI s_DefWindowProcW(HWND h, UINT m, WPARAM w, LPARAM l)
{
    NT_CALL(s_DefWindowProcW, "user32.dll", "DefWindowProcW", h, m, w, l);
    return DefWindowProcA(h, m, w, l);
}

HWND WINAPI s_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR title, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu,
                              HINSTANCE inst, LPVOID param)
{
    NT_CALL(s_CreateWindowExW, "user32.dll", "CreateWindowExW", ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
    return CreateWindowExA(ex, narrow(cls).c_str(), narrow(title).c_str(), style, x, y, w, h, parent, menu, inst, param);
}

// winmm: MIDI input name and error text.
UINT WINAPI s_midiInGetDevCapsW(UINT_PTR device, LPMIDIINCAPSW caps, UINT size)
{
    NT_CALL(s_midiInGetDevCapsW, "winmm.dll", "midiInGetDevCapsW", device, caps, size);
    MIDIINCAPSA a;
    std::memset(&a, 0, sizeof a);
    UINT r = midiInGetDevCapsA(device, &a, sizeof a);
    if (r != MMSYSERR_NOERROR) return r;
    std::memset(caps, 0, size);
    caps->wMid = a.wMid; caps->wPid = a.wPid; caps->vDriverVersion = a.vDriverVersion; caps->dwSupport = a.dwSupport;
    widen_into(a.szPname, caps->szPname, MAXPNAMELEN);
    return MMSYSERR_NOERROR;
}

UINT WINAPI s_midiInGetErrorTextW(UINT code, LPWSTR buffer, UINT size)
{
    NT_CALL(s_midiInGetErrorTextW, "winmm.dll", "midiInGetErrorTextW", code, buffer, size);
    char a[256] = {0};
    UINT r = midiInGetErrorTextA(code, a, sizeof a);
    if (r == MMSYSERR_NOERROR) widen_into(a, buffer, size);
    return r;
}

}   // namespace

#define W98_IMPORT(symbol, fn) extern "C" void* const w98t_import_##fn __asm__(symbol) = reinterpret_cast<void*>(&fn)
W98_IMPORT("__imp__CreateDirectoryW@8", s_CreateDirectoryW);
W98_IMPORT("__imp__DeleteFileW@4", s_DeleteFileW);
W98_IMPORT("__imp__FindFirstFileW@8", s_FindFirstFileW);
W98_IMPORT("__imp__FindNextFileW@8", s_FindNextFileW);
W98_IMPORT("__imp__GetVolumeInformationW@32", s_GetVolumeInformationW);
W98_IMPORT("__imp__GetWindowsDirectoryW@8", s_GetWindowsDirectoryW);
W98_IMPORT("__imp__GetFileSizeEx@8", s_GetFileSizeEx);
W98_IMPORT("__imp__SetFilePointerEx@20", s_SetFilePointerEx);
W98_IMPORT("__imp__GlobalMemoryStatusEx@4", s_GlobalMemoryStatusEx);
W98_IMPORT("__imp__GetNativeSystemInfo@4", s_GetNativeSystemInfo);
W98_IMPORT("__imp__GetVolumePathNameW@12", s_GetVolumePathNameW);
W98_IMPORT("__imp__wcscpy_s", s_wcscpy_s);
W98_IMPORT("__imp__GetDiskFreeSpaceExW@16", s_GetDiskFreeSpaceExW);
W98_IMPORT("__imp__IsProcessorFeaturePresent@4", s_IsProcessorFeaturePresent);
W98_IMPORT("__imp__EnumFontFamiliesExW@20", s_EnumFontFamiliesExW);
W98_IMPORT("__imp__RegisterClassExW@4", s_RegisterClassExW);
W98_IMPORT("__imp__UnregisterClassW@8", s_UnregisterClassW);
W98_IMPORT("__imp__DefWindowProcW@16", s_DefWindowProcW);
W98_IMPORT("__imp__CreateWindowExW@48", s_CreateWindowExW);
W98_IMPORT("__imp__midiInGetDevCapsW@12", s_midiInGetDevCapsW);
W98_IMPORT("__imp__midiInGetErrorTextW@12", s_midiInGetErrorTextW);
// Direct (non-dllimport) callers in the toolchain's libraries use the import library's jump thunk, whose member also defines
// the __imp_ symbol above (duplicate definition); defining the thunk symbol here keeps that member out of the link.
extern "C" BOOL WINAPI w98t_thunk_IsProcessorFeaturePresent(DWORD feature) __asm__("_IsProcessorFeaturePresent@4");
extern "C" BOOL WINAPI w98t_thunk_IsProcessorFeaturePresent(DWORD feature) { return s_IsProcessorFeaturePresent(feature); }
