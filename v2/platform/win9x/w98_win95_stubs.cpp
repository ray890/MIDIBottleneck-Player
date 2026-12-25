// Windows 98 SE fork only (player, not the console tests): Windows 95 support where it is cheap (trial 11).
//
// project decision of 11-26
//
// Windows refuses to start a program that imports a function its DLLs do not export ("linked to missing export"). These are the
// imports of the player that Windows 98 has and Windows 95 (as far as known: Microsoft's documentation lists them as
// "Windows 98 / NT 4.0" or later) lacks. Each is replaced by a run-time lookup (same mechanism as w98_kernel32_stubs.cpp: the
// definition of the import symbol "__imp__<Name>@<bytes>" here wins over the import library, so the .exe no longer imports it).
// On Windows 98 the lookup finds the real function and nothing changes. When it is missing, a fallback answers and
// midibn9x-missing.txt gets one line (w98_note_missing). Windows 95 is not a target and is untested.
#include <windows.h>
#include <commctrl.h>

extern "C" void w98_note_missing(const char* dll, const char* name, const char* fallback);   // w98_kernel32_stubs.cpp

namespace {

void* proc(const char* dll, const char* name)
{
    HMODULE m = GetModuleHandleA(dll);
    if (!m) m = LoadLibraryA(dll);
    return m ? reinterpret_cast<void*>(GetProcAddress(m, name)) : nullptr;
}

// Looks a function up once; notes it once when missing.
#define W95_LOOKUP(type, dll, name, fallback_text)                                                                               \
    static type fn = reinterpret_cast<type>(proc(dll, name));                                                                    \
    static bool noted = false;                                                                                                    \
    if (!fn && !noted) { noted = true; w98_note_missing(dll, name, fallback_text); }

// The multimon convention (multimon.h): one screen, a fixed handle that GetMonitorInfo's fallback (w98_wapi_ui.cpp) understands
// as "the whole screen".
HMONITOR const kPrimary = reinterpret_cast<HMONITOR>(static_cast<LONG_PTR>(0x12340042));

// a place that does not touch the one screen is on no screen when the caller asks so (DEFAULTTONULL), as multimon.h does:
// the Sonivox window's kept place is ignored after the screen was made smaller. Before, every place counted as on the screen.
HMONITOR one_screen(const RECT& r, DWORD flags)
{
    const bool touches = r.right > 0 && r.bottom > 0 && r.left < GetSystemMetrics(SM_CXSCREEN) && r.top < GetSystemMetrics(SM_CYSCREEN);
    return touches || (flags & (MONITOR_DEFAULTTOPRIMARY | MONITOR_DEFAULTTONEAREST)) ? kPrimary : nullptr;
}

HWND WINAPI s_GetAncestor(HWND hwnd, UINT flags)
{
    typedef HWND(WINAPI * Fn)(HWND, UINT);
    W95_LOOKUP(Fn, "USER32.DLL", "GetAncestor", "walks the parent windows itself");
    if (fn) return fn(hwnd, flags);
    if (!hwnd || !IsWindow(hwnd)) return nullptr;
    const auto is_child = [](HWND w) { return (GetWindowLongA(w, GWL_STYLE) & WS_CHILD) != 0; };
    if (flags == GA_PARENT) return is_child(hwnd) ? GetParent(hwnd) : nullptr;
    HWND w = hwnd;
    while (is_child(w)) { HWND p = GetParent(w); if (!p) break; w = p; }
    if (flags == GA_ROOTOWNER) { for (HWND o = GetParent(w); o; o = GetParent(o)) w = o; }
    return w;
}

HMONITOR WINAPI s_MonitorFromPoint(POINT pt, DWORD flags)
{
    typedef HMONITOR(WINAPI * Fn)(POINT, DWORD);
    W95_LOOKUP(Fn, "USER32.DLL", "MonitorFromPoint", "one screen");
    if (fn) return fn(pt, flags);
    const RECT r = { pt.x, pt.y, pt.x + 1, pt.y + 1 };
    return one_screen(r, flags);
}

HMONITOR WINAPI s_MonitorFromRect(LPCRECT rc, DWORD flags)
{
    typedef HMONITOR(WINAPI * Fn)(LPCRECT, DWORD);
    W95_LOOKUP(Fn, "USER32.DLL", "MonitorFromRect", "one screen");
    return fn ? fn(rc, flags) : one_screen(*rc, flags);
}

HMONITOR WINAPI s_MonitorFromWindow(HWND hwnd, DWORD flags)
{
    typedef HMONITOR(WINAPI * Fn)(HWND, DWORD);
    W95_LOOKUP(Fn, "USER32.DLL", "MonitorFromWindow", "one screen");
    if (fn) return fn(hwnd, flags);
    RECT r = {};
    return GetWindowRect(hwnd, &r) ? one_screen(r, flags) : flags ? kPrimary : nullptr;
}

BOOL WINAPI s_EnumDisplayMonitors(HDC dc, LPCRECT clip, MONITORENUMPROC cb, LPARAM data)
{
    typedef BOOL(WINAPI * Fn)(HDC, LPCRECT, MONITORENUMPROC, LPARAM);
    W95_LOOKUP(Fn, "USER32.DLL", "EnumDisplayMonitors", "one screen");
    if (fn) return fn(dc, clip, cb, data);
    if (!cb) return FALSE;
    RECT r;
    SetRect(&r, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    cb(kPrimary, dc, &r, data);
    return TRUE;
}

BOOL WINAPI s_TrackMouseEvent(LPTRACKMOUSEEVENT tme)
{
    typedef BOOL(WINAPI * Fn)(LPTRACKMOUSEEVENT);
    static Fn fn = reinterpret_cast<Fn>(proc("USER32.DLL", "TrackMouseEvent"));
    // Windows 95 with Internet Explorer 3 or later: the common controls' _TrackMouseEvent does the same.
    static Fn cc = fn ? nullptr : reinterpret_cast<Fn>(proc("COMCTL32.DLL", "_TrackMouseEvent"));
    static bool noted = false;
    if (fn) return fn(tme);
    if (!noted) { noted = true; w98_note_missing("USER32.DLL", "TrackMouseEvent", cc ? "uses COMCTL32's _TrackMouseEvent" : "mouse-leave and hover tips do not work"); }
    return cc ? cc(tme) : FALSE;
}

BOOL WINAPI s_EndMenu()
{
    typedef BOOL(WINAPI * Fn)();
    W95_LOOKUP(Fn, "USER32.DLL", "EndMenu", "an open menu is not closed by the program");
    return fn ? fn() : FALSE;
}

// Trial 18 (12-01): the output list's divider line (set_list_dividers, ui_common.cpp, 11-30) imported
// GetComboBoxInfo, which Windows 95's USER32 lacks: on the user's 386 every player stopped at load ("linked to missing export
// USER32.DLL:GetComboBoxInfo"). Without it the list simply has no divider line.
BOOL WINAPI s_GetComboBoxInfo(HWND combo, PCOMBOBOXINFO info)
{
    typedef BOOL(WINAPI * Fn)(HWND, PCOMBOBOXINFO);
    W95_LOOKUP(Fn, "USER32.DLL", "GetComboBoxInfo", "no divider line in the output list");
    return fn ? fn(combo, info) : FALSE;
}

// the Sonivox page asks whether a menu is open before it takes a key for itself (sonivox_panel.cpp, in_menu, 12-22).
// GetGUIThreadInfo came with Windows 98 and NT 4.0 SP3; with a plain import the player did not start on Windows 95. The fallback
// answers only that question: a menu is open when a visible menu window (class "#32768") belongs to the thread asked about.
BOOL CALLBACK open_menu_window(HWND w, LPARAM found)
{
    char name[16];
    if (!GetClassNameA(w, name, sizeof name) || lstrcmpA(name, "#32768") != 0 || !IsWindowVisible(w)) return TRUE;
    *reinterpret_cast<bool*>(found) = true;
    return FALSE;
}

BOOL WINAPI s_GetGUIThreadInfo(DWORD thread, PGUITHREADINFO info)
{
    typedef BOOL(WINAPI * Fn)(DWORD, PGUITHREADINFO);
    W95_LOOKUP(Fn, "USER32.DLL", "GetGUIThreadInfo", "looks for an open menu window itself");
    if (fn) return fn(thread, info);
    if (!info || info->cbSize < sizeof(GUITHREADINFO) || thread == 0) return FALSE;
    const DWORD size = info->cbSize;
    ZeroMemory(info, sizeof *info);
    info->cbSize = size;
    bool found = false;
    EnumThreadWindows(thread, open_menu_window, reinterpret_cast<LPARAM>(&found));
    if (found) info->flags = GUI_INMENUMODE | GUI_POPUPMENUMODE;
    return TRUE;
}

LPARAM WINAPI s_SetMessageExtraInfo(LPARAM value)
{
    typedef LPARAM(WINAPI * Fn)(LPARAM);
    W95_LOOKUP(Fn, "USER32.DLL", "SetMessageExtraInfo", "ignored");
    return fn ? fn(value) : 0;
}

BOOL WINAPI s_InitCommonControlsEx(const INITCOMMONCONTROLSEX* icc)
{
    typedef BOOL(WINAPI * Fn)(const INITCOMMONCONTROLSEX*);
    W95_LOOKUP(Fn, "COMCTL32.DLL", "InitCommonControlsEx", "uses the older InitCommonControls");
    if (fn) return fn(icc);
    typedef void(WINAPI * Old)();
    static Old old = reinterpret_cast<Old>(proc("COMCTL32.DLL", "InitCommonControls"));
    if (old) old();
    return TRUE;
}


// Trial 12: Windows 95 has no UTF-8 code page in MultiByteToWideChar / WideCharToMultiByte (Windows 98 added it). The program
// keeps its words and names in UTF-8, so on Windows 95 every such text came out empty: the "Window" and "Playback" menu titles
// (an "&" alone, drawn as "_"), blank menu items, no "Reset statistics" text, no "Synth..." button (the output name never
// matched). The real function is always asked first (Windows 98 and later: unchanged); only when it refuses UTF-8 does the
// program convert itself.
int utf8_to_wide(const char* s, int n, wchar_t* out, int size)
{
    if (n < 0) n = lstrlenA(s) + 1;
    int count = 0;
    for (int i = 0; i < n;) {
        unsigned c = static_cast<unsigned char>(s[i]);
        unsigned cp = 0xFFFD;
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (len == 1) cp = c < 0x80 ? c : 0xFFFD;
        else if (i + len <= n) {
            cp = c & (0x7F >> len);
            for (int k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        } else len = n - i;
        i += len;
        const int units = cp >= 0x10000 ? 2 : 1;
        if (size > 0) {
            if (count + units > size) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
            if (units == 2) { cp -= 0x10000; out[count] = static_cast<wchar_t>(0xD800 + (cp >> 10)); out[count + 1] = static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)); }
            else out[count] = static_cast<wchar_t>(cp);
        }
        count += units;
    }
    return count;
}

int wide_to_utf8(const wchar_t* w, int n, char* out, int size)
{
    if (n < 0) n = lstrlenW(w) + 1;
    int count = 0;
    for (int i = 0; i < n; ++i) {
        unsigned cp = w[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (w[++i] - 0xDC00);
        char b[4];
        int len = 0;
        if (cp < 0x80) b[len++] = static_cast<char>(cp);
        else if (cp < 0x800) { b[len++] = static_cast<char>(0xC0 | (cp >> 6)); b[len++] = static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { b[len++] = static_cast<char>(0xE0 | (cp >> 12)); b[len++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); b[len++] = static_cast<char>(0x80 | (cp & 0x3F)); }
        else { b[len++] = static_cast<char>(0xF0 | (cp >> 18)); b[len++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); b[len++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); b[len++] = static_cast<char>(0x80 | (cp & 0x3F)); }
        if (size > 0) {
            if (count + len > size) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
            for (int k = 0; k < len; ++k) out[count + k] = b[k];
        }
        count += len;
    }
    return count;
}

int WINAPI s_MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR s, int n, LPWSTR out, int size)
{
    typedef int(WINAPI * Fn)(UINT, DWORD, LPCSTR, int, LPWSTR, int);
    static Fn fn = reinterpret_cast<Fn>(proc("KERNEL32.DLL", "MultiByteToWideChar"));
    int r = fn ? fn(cp, flags, s, n, out, size) : 0;
    if (r != 0 || cp != CP_UTF8 || !s || n == 0 || (fn && GetLastError() == ERROR_INSUFFICIENT_BUFFER)) return r;
    static bool noted = false;
    if (!noted) { noted = true; w98_note_missing("KERNEL32.DLL", "MultiByteToWideChar(UTF-8)", "converts UTF-8 itself"); }
    return utf8_to_wide(s, n, out, size);
}

int WINAPI s_WideCharToMultiByte(UINT cp, DWORD flags, LPCWSTR w, int n, LPSTR out, int size, LPCSTR def, LPBOOL used)
{
    typedef int(WINAPI * Fn)(UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
    static Fn fn = reinterpret_cast<Fn>(proc("KERNEL32.DLL", "WideCharToMultiByte"));
    int r = fn ? fn(cp, flags, w, n, out, size, def, used) : 0;
    if (r != 0 || cp != CP_UTF8 || !w || n == 0 || (fn && GetLastError() == ERROR_INSUFFICIENT_BUFFER)) return r;
    static bool noted = false;
    if (!noted) { noted = true; w98_note_missing("KERNEL32.DLL", "WideCharToMultiByte(UTF-8)", "converts UTF-8 itself"); }
    return wide_to_utf8(w, n, out, size);
}

} // namespace

#define W95_IMPORT(symbol, fn) extern "C" void* const w95_import_##fn __asm__(symbol) = reinterpret_cast<void*>(&fn)
W95_IMPORT("__imp__GetAncestor@8", s_GetAncestor);
W95_IMPORT("__imp__MonitorFromPoint@12", s_MonitorFromPoint);
W95_IMPORT("__imp__MonitorFromRect@8", s_MonitorFromRect);
W95_IMPORT("__imp__MonitorFromWindow@8", s_MonitorFromWindow);
W95_IMPORT("__imp__EnumDisplayMonitors@16", s_EnumDisplayMonitors);
W95_IMPORT("__imp__TrackMouseEvent@4", s_TrackMouseEvent);
W95_IMPORT("__imp__EndMenu@0", s_EndMenu);
W95_IMPORT("__imp__GetComboBoxInfo@8", s_GetComboBoxInfo);
W95_IMPORT("__imp__GetGUIThreadInfo@8", s_GetGUIThreadInfo);   //
W95_IMPORT("__imp__SetMessageExtraInfo@4", s_SetMessageExtraInfo);
W95_IMPORT("__imp__InitCommonControlsEx@4", s_InitCommonControlsEx);
W95_IMPORT("__imp__MultiByteToWideChar@24", s_MultiByteToWideChar);
W95_IMPORT("__imp__WideCharToMultiByte@32", s_WideCharToMultiByte);
