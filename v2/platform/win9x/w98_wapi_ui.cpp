// MIDIBottleneck Player 9x, stage B step B2: the text layer for the window code (blueprint 5.1, 5.2, 5.3).
// How it attaches (decision made for project decision of 11-22): instead of a #define per function, this file DEFINES the import slots
// (__imp__Name@N) that the compiler's calls go through, pointing at the wrappers below. Every object file, shared or not, then uses
// the wrapper without a single shared-file edit or macro, and the program imports only the ANSI functions. Each wrapper converts
// UTF-16 to the ANSI code page and calls the A function; the windows are ANSI windows (intended).
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mmsystem.h>
#include "w98_text_cache.h"   //

#include "w98_shown_text.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

extern "C" void w98_note_escaped_exception(const char* where, unsigned message);   // w98_throw_log.cpp (trial 9)

namespace {

std::string A(const wchar_t* w, int n = -1)
{
    if (!w) return std::string();
    // Trial 12: a few symbols in our labels are outside the Windows 95/98 ANSI code page and came out as "?" ("ADVANCED ?",
    // project decision). They are replaced with plain characters first; everything else converts as before.
    std::wstring plain;
    for (int i = 0; n < 0 ? w[i] != 0 : i < n; ++i) {
        wchar_t c = w[i];
        if (const wchar_t* r = w98tc::plain_symbol(c)) { plain += r; continue; }
        plain += c;
    }
    w = plain.c_str();
    n = static_cast<int>(plain.size());
    int len = WideCharToMultiByte(CP_ACP, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string s(len > 0 ? len : 0, '\0');
    if (len > 0) WideCharToMultiByte(CP_ACP, 0, w, n, &s[0], len, nullptr, nullptr);
    if (n < 0 && !s.empty() && s.back() == '\0') s.pop_back();
    return s;
}
std::wstring W(const char* a, int n = -1)
{
    if (!a) return std::wstring();
    int len = MultiByteToWideChar(CP_ACP, 0, a, n, nullptr, 0);
    std::wstring s(len > 0 ? len : 0, L'\0');
    if (len > 0) MultiByteToWideChar(CP_ACP, 0, a, n, &s[0], len);
    if (n < 0 && !s.empty() && s.back() == L'\0') s.pop_back();
    return s;
}
// A resource or class name may be a number (MAKEINTRESOURCE / atom): passed through.
bool is_int(const void* p) { return (reinterpret_cast<ULONG_PTR>(p) >> 16) == 0; }
struct Name {
    std::string s; const char* p;
    explicit Name(const wchar_t* w) : s(is_int(w) ? std::string() : A(w)), p(is_int(w) ? reinterpret_cast<const char*>(w) : s.c_str()) {}
};
// Copies `text` into a wide buffer of `size` characters; returns the characters written (without the end mark).
int put(wchar_t* out, int size, const std::wstring& text)
{
    if (!out || size <= 0) return 0;
    int n = static_cast<int>(text.size()) < size - 1 ? static_cast<int>(text.size()) : size - 1;
    if (n > 0) memcpy(out, text.data(), n * sizeof(wchar_t));
    out[n] = 0;
    return n;
}
void font_a2w(const LOGFONTA& a, LOGFONTW& w)
{
    memcpy(&w, &a, offsetof(LOGFONTA, lfFaceName));
    put(w.lfFaceName, LF_FACESIZE, W(a.lfFaceName));
}
void font_w2a(const LOGFONTW& w, LOGFONTA& a)
{
    memcpy(&a, &w, offsetof(LOGFONTW, lfFaceName));
    lstrcpynA(a.lfFaceName, A(w.lfFaceName).c_str(), LF_FACESIZE);
}
std::string filter_a(const wchar_t* f)   // a double-NUL list
{
    std::string out;
    if (!f) return out;
    while (*f) { out += A(f); out += '\0'; f += wcslen(f) + 1; }
    out += '\0';
    return out;
}

// ---- texts that are only shown (w98_shown_text.h): characters the font there lacks (a thick bar on the screen) get plain
// stand-ins. A window or list whose text was changed so still answers with its real text, so nothing that compares or reads texts notices.
enum SystemFont { CaptionFont, MenuFont, MessageFont };
HFONT system_font(SystemFont which)   // made once: a changed appearance is followed at the next start
{
    static HFONT made[3] = {};
    if (!made[which]) {
        NONCLIENTMETRICSA m; ZeroMemory(&m, sizeof m); m.cbSize = sizeof m;
        HFONT f = nullptr;
        if (SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0)
            || (m.cbSize = sizeof m - sizeof(int), SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, m.cbSize, &m, 0)))
            f = CreateFontIndirectA(which == CaptionFont ? &m.lfCaptionFont : which == MenuFont ? &m.lfMenuFont : &m.lfMessageFont);
        made[which] = f ? f : static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
    }
    return made[which];
}
HFONT font_of(HWND h)
{
    if (HFONT f = reinterpret_cast<HFONT>(SendMessageA(h, WM_GETFONT, 0, 0))) return f;
    const LONG style = GetWindowLongA(h, GWL_STYLE);
    if ((style & WS_CAPTION) == WS_CAPTION && !(style & WS_CHILD)) return system_font(CaptionFont);
    return static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
}
// Boxes the user types into keep every character.
bool only_shows(HWND h)
{
    char cls[32] = {};
    GetClassNameA(h, cls, sizeof cls);
    if (lstrcmpiA(cls, "Edit") == 0) return (GetWindowLongA(h, GWL_STYLE) & ES_READONLY) != 0;
    if (lstrcmpiA(cls, "ComboBox") == 0) return (GetWindowLongA(h, GWL_STYLE) & 3) == CBS_DROPDOWNLIST;
    return true;
}
bool is_rich(HWND h)   // rich text here is only read (Help, the analysis)
{
    char cls[32] = {};
    GetClassNameA(h, cls, sizeof cls);
    return _strnicmp(cls, "RichEdit", 8) == 0;
}
typedef std::map<std::string, std::wstring> RealTexts;   // as shown -> as given
std::map<HWND, RealTexts> g_real;
volatile LONG g_real_count = 0;
void remember_real(HWND h, bool list, const std::string* shown, const wchar_t* real)   // a window has one text, a list many
{
    if (!shown && g_real_count == 0) return;
    w98shown::Lock lock;
    if (!list) g_real.erase(h);
    if (shown) {
        if (g_real.size() > 200) for (auto it = g_real.begin(); it != g_real.end();) { if (IsWindow(it->first)) ++it; else g_real.erase(it++); }
        RealTexts& texts = g_real[h];
        if (texts.size() > 1000) texts.clear();   // (a long list asks for its lines again as it draws them)
        texts[*shown] = real;
    }
    g_real_count = static_cast<LONG>(g_real.size());
}
bool real_of(HWND h, const char* a, std::wstring& real)
{
    if (!a || g_real_count == 0) return false;
    w98shown::Lock lock;
    const auto w = g_real.find(h);
    if (w == g_real.end()) return false;
    const auto t = w->second.find(a);
    if (t == w->second.end()) return false;
    real = t->second;
    return true;
}
std::wstring W_of(HWND h, const char* a)   // the text `a` read from `h`, as the program gave it
{
    std::wstring real;
    return real_of(h, a, real) ? real : W(a);
}
std::string shown_in(HWND h, const wchar_t* text, bool list = false)
{
    std::string a = A(text);
    if (!w98shown::may_need(text) || !only_shows(h)) { if (!list) remember_real(h, false, nullptr, nullptr); return a; }
    const bool rich = is_rich(h);   // (its font comes after its text)
    std::string s = w98shown::shown(a, rich ? system_font(MessageFont) : font_of(h), rich);
    if (s != a || !list) remember_real(h, list, s != a ? &s : nullptr, text);
    return s;
}
std::string shown_with(SystemFont which, const wchar_t* text)
{
    std::string a = A(text);
    return w98shown::may_need(text) ? w98shown::shown(a, system_font(which)) : a;
}

} // namespace

#define WR(ret) static ret WINAPI

// ---------------------------------------------------------------- 5.1 files and system
WR(BOOL) w98_CreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES s) { return CreateDirectoryA(A(p).c_str(), s); }
WR(BOOL) w98_DeleteFileW(LPCWSTR p) { return DeleteFileA(A(p).c_str()); }
WR(BOOL) w98_MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags)
{
    // Windows 98 has no working MoveFileEx: replace = set the old file aside, move, then delete the old one (not atomic; the settings
    // file's replace step). When the move fails the old file comes back, so a save that fails never loses the settings.
    std::string a = A(from), b = to ? A(to) : std::string();
    if (!to) return DeleteFileA(a.c_str());
    const std::string old = b + ".old";
    const DWORD there = (flags & MOVEFILE_REPLACE_EXISTING) ? GetFileAttributesA(b.c_str()) : INVALID_FILE_ATTRIBUTES;
    const bool aside = there != INVALID_FILE_ATTRIBUTES;
    if (aside) {
        if (there & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
        DeleteFileA(old.c_str());   // left by a power cut
        if (!MoveFileA(b.c_str(), old.c_str())) return FALSE;
    }
    if (MoveFileA(a.c_str(), b.c_str())) { if (aside) DeleteFileA(old.c_str()); return TRUE; }
    if ((flags & MOVEFILE_COPY_ALLOWED) && CopyFileA(a.c_str(), b.c_str(), FALSE)) { DeleteFileA(a.c_str()); if (aside) DeleteFileA(old.c_str()); return TRUE; }
    const DWORD error = GetLastError();
    if (aside) { DeleteFileA(b.c_str()); MoveFileA(old.c_str(), b.c_str()); }   // (a copy may have stopped half way)
    SetLastError(error);
    return FALSE;
}
WR(DWORD) w98_GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD size)
{
    char tmp[4096];
    DWORD n = GetEnvironmentVariableA(A(name).c_str(), tmp, sizeof tmp);
    if (n == 0 || n >= sizeof tmp) return n;
    std::wstring w = W(tmp);
    if (!buf || size <= w.size()) return static_cast<DWORD>(w.size() + 1);
    return static_cast<DWORD>(put(buf, size, w));
}
WR(int) w98_GetLocaleInfoW(LCID lcid, LCTYPE type, LPWSTR buf, int size)
{
    char tmp[256];
    int n = GetLocaleInfoA(lcid, type, tmp, sizeof tmp);
    if (n <= 0) return 0;
    std::wstring w = W(tmp);
    if (size == 0) return static_cast<int>(w.size() + 1);
    return put(buf, size, w) + 1;
}
WR(HMODULE) w98_LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags)
{
    // LoadLibraryExA is on the Windows 98 deny list (its flags are unreliable there): a plain load, and the two
    // "don't run the library" flags are refused rather than silently running its start-up code.
    (void)file;
    if (flags & (DONT_RESOLVE_DLL_REFERENCES | LOAD_LIBRARY_AS_DATAFILE)) { SetLastError(ERROR_NOT_SUPPORTED); return nullptr; }
    return LoadLibraryA(A(name).c_str());
}
WR(BOOL) w98_GetModuleHandleExW_ui(DWORD flags, LPCWSTR name, HMODULE* out)
{
    // Windows XP's function; on 98 the module is found by address (VirtualQuery) or by name, and "pin" or "add a reference"
    // is one extra LoadLibraryA that is never released.
    if (!out) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    *out = nullptr;
    HMODULE m = nullptr;
    if (flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(name, &mbi, sizeof mbi) == 0 || !mbi.AllocationBase) { SetLastError(ERROR_MOD_NOT_FOUND); return FALSE; }
        m = static_cast<HMODULE>(mbi.AllocationBase);
        char path[MAX_PATH];
        if (GetModuleFileNameA(m, path, MAX_PATH) == 0) { SetLastError(ERROR_MOD_NOT_FOUND); return FALSE; }
        if ((flags & GET_MODULE_HANDLE_EX_FLAG_PIN) || !(flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)) LoadLibraryA(path);
    } else {
        m = name ? GetModuleHandleA(A(name).c_str()) : GetModuleHandleA(nullptr);
        if (!m) return FALSE;
        if (name && ((flags & GET_MODULE_HANDLE_EX_FLAG_PIN) || !(flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)))
            LoadLibraryA(A(name).c_str());
    }
    *out = m;
    return TRUE;
}
WR(BOOL) w98_CreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags,
                            LPVOID env, LPCWSTR dir, LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi)
{
    STARTUPINFOA sa; ZeroMemory(&sa, sizeof sa); sa.cb = sizeof sa;
    if (si) { sa.dwFlags = si->dwFlags; sa.wShowWindow = si->wShowWindow; sa.hStdInput = si->hStdInput; sa.hStdOutput = si->hStdOutput;
              sa.hStdError = si->hStdError; sa.dwX = si->dwX; sa.dwY = si->dwY; sa.dwXSize = si->dwXSize; sa.dwYSize = si->dwYSize; }
    std::string a = A(app), c = A(cmd), d = A(dir);
    return CreateProcessA(app ? a.c_str() : nullptr, cmd ? &c[0] : nullptr, pa, ta, inherit, flags & ~CREATE_UNICODE_ENVIRONMENT, env,
                          dir ? d.c_str() : nullptr, &sa, pi);
}
WR(LPWSTR) w98_GetCommandLineW()
{
    static std::wstring line = W(GetCommandLineA());
    return &line[0];
}
WR(int) w98_lstrcmpW(LPCWSTR a, LPCWSTR b) { return lstrcmpA(A(a).c_str(), A(b).c_str()); }
WR(int) w98_lstrcmpiW(LPCWSTR a, LPCWSTR b) { return lstrcmpiA(A(a).c_str(), A(b).c_str()); }
WR(LPWSTR*) w98_CommandLineToArgvW(LPCWSTR line, int* count)
{
    // The usual rules: spaces split, quotes group, backslashes before a quote halve.
    std::vector<std::wstring> args;
    const wchar_t* p = line ? line : L"";
    while (*p) {
        while (*p == L' ' || *p == L'\t') ++p;
        if (!*p) break;
        std::wstring arg; bool quoted = false;
        while (*p && (quoted || (*p != L' ' && *p != L'\t'))) {
            int slashes = 0;
            while (*p == L'\\') { ++slashes; ++p; }
            if (*p == L'"') {
                arg.append(slashes / 2, L'\\');
                if (slashes % 2) { arg += L'"'; ++p; continue; }
                if (quoted && p[1] == L'"') { arg += L'"'; p += 2; continue; }
                quoted = !quoted; ++p; continue;
            }
            arg.append(slashes, L'\\');
            if (*p && (quoted || (*p != L' ' && *p != L'\t'))) arg += *p++;
        }
        args.push_back(arg);
    }
    size_t bytes = (args.size() + 1) * sizeof(LPWSTR);
    for (const auto& a : args) bytes += (a.size() + 1) * sizeof(wchar_t);
    LPWSTR* out = static_cast<LPWSTR*>(LocalAlloc(LMEM_FIXED, bytes));
    if (!out) return nullptr;
    wchar_t* text = reinterpret_cast<wchar_t*>(out + args.size() + 1);
    for (size_t i = 0; i < args.size(); ++i) { out[i] = text; memcpy(text, args[i].c_str(), (args[i].size() + 1) * sizeof(wchar_t)); text += args[i].size() + 1; }
    out[args.size()] = nullptr;
    if (count) *count = static_cast<int>(args.size());
    return out;
}
WR(UINT) w98_DragQueryFileW(HDROP drop, UINT index, LPWSTR buf, UINT size)
{
    // Trial 6 (11-23): a drop list in wide characters (DROPFILES.fWide, as the self-test makes it and NT-family sources send)
    // is read here; Windows 98's DragQueryFileA reads only the ANSI form, so such a drop used to load nothing.
    if (const DROPFILES* df = static_cast<const DROPFILES*>(GlobalLock(reinterpret_cast<HGLOBAL>(drop)))) {
        if (df->fWide) {
            std::vector<std::wstring> names;
            for (const wchar_t* p = reinterpret_cast<const wchar_t*>(reinterpret_cast<const char*>(df) + df->pFiles); *p; p += lstrlenW(p) + 1) names.push_back(p);
            GlobalUnlock(reinterpret_cast<HGLOBAL>(drop));
            if (index == 0xFFFFFFFFu) return static_cast<UINT>(names.size());
            if (index >= names.size()) return 0;
            if (!buf) return static_cast<UINT>(names[index].size());
            return static_cast<UINT>(put(buf, static_cast<int>(size), names[index]));
        }
        GlobalUnlock(reinterpret_cast<HGLOBAL>(drop));
    }
    if (index == 0xFFFFFFFFu) return DragQueryFileA(drop, index, nullptr, 0);
    char tmp[MAX_PATH * 2];
    if (!DragQueryFileA(drop, index, tmp, sizeof tmp)) return 0;
    std::wstring w = W(tmp);
    if (!buf) return static_cast<UINT>(w.size());
    return static_cast<UINT>(put(buf, static_cast<int>(size), w));
}
WR(HRESULT) w98_SHGetFolderPathW(HWND owner, int csidl, HANDLE token, DWORD flags, LPWSTR path)
{
    (void)token; (void)flags;
    // shell32 of Windows 98 has SHGetSpecialFolderPathA (version 4.71), not SHGetFolderPath (that is in shfolder.dll).
    typedef BOOL (WINAPI* Fn)(HWND, LPSTR, int, BOOL);
    HMODULE shell = GetModuleHandleA("shell32.dll");
    Fn fn = shell ? reinterpret_cast<Fn>(GetProcAddress(shell, "SHGetSpecialFolderPathA")) : nullptr;
    char tmp[MAX_PATH] = {};
    bool create = (csidl & CSIDL_FLAG_CREATE) != 0;
    if (!fn || !fn(owner, tmp, csidl & 0xFF, create ? TRUE : FALSE)) {
        if ((csidl & 0xFF) != CSIDL_APPDATA) return E_FAIL;
        // Without a profile folder: the Windows folder's "Application Data" (as Windows 98 itself does).
        GetWindowsDirectoryA(tmp, MAX_PATH);
        lstrcatA(tmp, "\\Application Data");
        if (create) CreateDirectoryA(tmp, nullptr);
    }
    put(path, MAX_PATH, W(tmp));
    return S_OK;
}
WR(HINSTANCE) w98_ShellExecuteW(HWND h, LPCWSTR op, LPCWSTR file, LPCWSTR params, LPCWSTR dir, INT show)
{
    std::string o = A(op), f = A(file), p = A(params), d = A(dir);
    return ShellExecuteA(h, op ? o.c_str() : nullptr, f.c_str(), params ? p.c_str() : nullptr, dir ? d.c_str() : nullptr, show);
}
WR(MMRESULT) w98_midiInGetDevCapsW(UINT_PTR dev, LPMIDIINCAPSW caps, UINT size)
{
    MIDIINCAPSA a; ZeroMemory(&a, sizeof a);
    MMRESULT r = midiInGetDevCapsA(dev, &a, sizeof a);
    if (r != MMSYSERR_NOERROR || !caps || size < sizeof(MIDIINCAPSW)) return r;
    caps->wMid = a.wMid; caps->wPid = a.wPid; caps->vDriverVersion = a.vDriverVersion; caps->dwSupport = a.dwSupport;
    put(caps->szPname, MAXPNAMELEN, W(a.szPname));
    return r;
}
WR(MMRESULT) w98_midiInGetErrorTextW(MMRESULT code, LPWSTR buf, UINT size)
{
    char tmp[MAXERRORLENGTH * 2] = {};
    MMRESULT r = midiInGetErrorTextA(code, tmp, sizeof tmp);
    if (r == MMSYSERR_NOERROR) put(buf, static_cast<int>(size), W(tmp));
    return r;
}

// ---------------------------------------------------------------- 5.2 text notifications (TTN_/LVN_GETDISPINFO)
// The windows are ANSI, so tooltips and list views ask them with TTN_GETDISPINFOA / LVN_GETDISPINFOA, while the window
// code answers only the W codes. Instead of one #ifdef per WM_NOTIFY handler (blueprint 5.2), every class the program
// registers gets this procedure in front of its own: it turns the A request into the W one, calls the window's own
// procedure, and copies the answer back as ANSI. No shared file changes.
namespace {
// Per-thread objects through the Windows TLS slots, never destroyed: C++ thread_local objects with destructors made the
// program crash in exit() with this toolchain (win32 threads, emulated TLS).
template <class T> T& per_thread()
{
    static DWORD slot = TlsAlloc();
    T* p = static_cast<T*>(TlsGetValue(slot));
    if (!p) { p = new T(); TlsSetValue(slot, p); }
    return *p;
}
struct ClassProc { ATOM atom; WNDPROC proc; };
ClassProc g_class_procs[128];
volatile LONG g_class_count = 0;
WNDPROC class_proc_of(HWND h)
{
    ATOM atom = static_cast<ATOM>(GetClassWord(h, GCW_ATOM));
    LONG n = g_class_count;
    for (LONG i = 0; i < n; ++i) if (g_class_procs[i].atom == atom) return g_class_procs[i].proc;
    return nullptr;
}
LRESULT tooltip_text_a(WNDPROC orig, HWND h, WPARAM w, NMTTDISPINFOA* a)
{
    NMTTDISPINFOW wi; ZeroMemory(&wi, sizeof wi);
    wi.hdr = a->hdr; wi.hdr.code = TTN_GETDISPINFOW;
    wi.uFlags = a->uFlags; wi.lParam = a->lParam; wi.hinst = a->hinst; wi.lpszText = wi.szText;
    LRESULT r = orig(h, WM_NOTIFY, w, reinterpret_cast<LPARAM>(&wi));
    a->uFlags = wi.uFlags;
    if (wi.hinst && IS_INTRESOURCE(wi.lpszText)) { a->hinst = wi.hinst; a->lpszText = reinterpret_cast<LPSTR>(wi.lpszText); return r; }
    struct TipText { std::string s; };
    std::string& text = per_thread<TipText>().s;
    text = shown_in(a->hdr.hwndFrom, wi.lpszText ? wi.lpszText : L"", true);
    a->hinst = nullptr; a->lpszText = const_cast<char*>(text.c_str());
    return r;
}
LRESULT listview_text_a(WNDPROC orig, HWND h, WPARAM w, NMLVDISPINFOA* a)
{
    NMLVDISPINFOW wi; ZeroMemory(&wi, sizeof wi);
    wi.hdr = a->hdr; wi.hdr.code = LVN_GETDISPINFOW;
    memcpy(&wi.item, &a->item, sizeof wi.item);   // LVITEMA and LVITEMW have the same layout
    bool text = (a->item.mask & LVIF_TEXT) && a->item.pszText && a->item.cchTextMax > 0;
    std::vector<wchar_t> buf(text ? a->item.cchTextMax : 1, L'\0');
    wi.item.pszText = text ? buf.data() : nullptr;
    LRESULT r = orig(h, WM_NOTIFY, w, reinterpret_cast<LPARAM>(&wi));
    LPSTR keep = a->item.pszText; int keepMax = a->item.cchTextMax;
    memcpy(&a->item, &wi.item, sizeof a->item);
    a->item.pszText = keep; a->item.cchTextMax = keepMax;
    if (text) {
        // converted by its own length. With length -1 Windows 98 SE's WideCharToMultiByte also reads as many characters
        // as the output buffer has room for (260 here), past the end of the window's own string: the start-up crash of CRASH9X.md.
        lstrcpynA(keep, shown_in(a->hdr.hwndFrom, wi.item.pszText, true).c_str(), keepMax);   // cut short when it does not fit
    }
    return r;
}
LRESULT class_front_body(WNDPROC orig, HWND h, UINT m, WPARAM w, LPARAM l);
// Trial 9: a C++ exception must never leave a window procedure on Windows 98. Windows' own code between our window
// procedure and the code that dispatched the message has no unwind information, so gcc's unwinder guesses a frame there and reads
// a wild address (the trial 6 and trial 8 crashes, both at the same place in libgcc's unwind-dw2.o). Catching it here keeps the
// program running; w98_throw_log.cpp has already written what was thrown and from where to midibn9x-exceptions.txt.
LRESULT CALLBACK class_front_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    WNDPROC orig = class_proc_of(h);
    if (!orig) return DefWindowProcA(h, m, w, l);
    try {
        return class_front_body(orig, h, m, w, l);
    } catch (...) {
        w98_note_escaped_exception("window procedure", m);
        return DefWindowProcA(h, m, w, l);
    }
}
LRESULT class_front_body(WNDPROC orig, HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_NOTIFY && l) {
        NMHDR* hdr = reinterpret_cast<NMHDR*>(l);
        if (hdr->code == TTN_GETDISPINFOA) return tooltip_text_a(orig, h, w, reinterpret_cast<NMTTDISPINFOA*>(l));
        if (hdr->code == LVN_GETDISPINFOA) return listview_text_a(orig, h, w, reinterpret_cast<NMLVDISPINFOA*>(l));
    }
    return orig(h, m, w, l);
}
// Called before RegisterClass; the class atom is filled in after it succeeds.
WNDPROC front_for(WNDPROC proc) { return proc ? class_front_proc : proc; }
void remember_class(ATOM atom, WNDPROC proc)
{
    if (!atom || !proc) return;
    LONG n = g_class_count;
    for (LONG i = 0; i < n; ++i) if (g_class_procs[i].atom == atom) { g_class_procs[i].proc = proc; return; }
    if (n >= static_cast<LONG>(sizeof g_class_procs / sizeof g_class_procs[0])) return;
    g_class_procs[n].atom = atom; g_class_procs[n].proc = proc;
    InterlockedExchange(&g_class_count, n + 1);
}
} // namespace

// ---------------------------------------------------------------- 5.1 window classes, creation, message loop
WR(ATOM) w98_RegisterClassW(const WNDCLASSW* c)
{
    WNDCLASSA a; memcpy(&a, c, sizeof a);
    Name menu(c->lpszMenuName), cls(c->lpszClassName);
    a.lpszMenuName = menu.p; a.lpszClassName = cls.p;
    a.lpfnWndProc = front_for(c->lpfnWndProc);
    ATOM atom = RegisterClassA(&a);
    remember_class(atom, c->lpfnWndProc);
    return atom;
}
WR(ATOM) w98_RegisterClassExW(const WNDCLASSEXW* c)
{
    WNDCLASSEXA a; memcpy(&a, c, sizeof a); a.cbSize = sizeof a;
    Name menu(c->lpszMenuName), cls(c->lpszClassName);
    a.lpszMenuName = menu.p; a.lpszClassName = cls.p;
    a.lpfnWndProc = front_for(c->lpfnWndProc);
    ATOM atom = RegisterClassExA(&a);
    remember_class(atom, c->lpfnWndProc);
    return atom;
}
WR(BOOL) w98_GetClassInfoExW(HINSTANCE inst, LPCWSTR name, LPWNDCLASSEXW out)
{
    WNDCLASSEXA a; ZeroMemory(&a, sizeof a); a.cbSize = sizeof a;
    Name n(name);
    BOOL got = GetClassInfoExA(inst, n.p, &a);   // the class atom on success
    if (!got) return FALSE;
    if (a.lpfnWndProc == class_front_proc) {        // our own class: report the window's own procedure, never the front one
        LONG count = g_class_count;
        for (LONG i = 0; i < count; ++i)
            if (g_class_procs[i].atom == static_cast<ATOM>(got)) { a.lpfnWndProc = g_class_procs[i].proc; break; }
    }
    LPCWSTR keepClass = out->lpszClassName;
    memcpy(out, &a, sizeof a); out->cbSize = sizeof *out;
    out->lpszMenuName = nullptr; out->lpszClassName = keepClass;
    return TRUE;
}
static BOOL WINAPI w98_SetWindowTextW(HWND h, LPCWSTR t);
WR(HWND) w98_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR text, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu,
                             HINSTANCE inst, LPVOID param)
{
    Name c(cls); std::string t = A(text);
    if (!is_int(cls) && lstrcmpiA(c.p, "RichEdit20W") == 0) c.p = "RichEdit20A";   // Windows 98: the A class takes ANSI text (B6)
    HWND made = CreateWindowExA(ex, c.p, text ? t.c_str() : nullptr, style, x, y, w, h, parent, menu, inst, param);
    if (made && text && w98shown::may_need(text) && only_shows(made)) w98_SetWindowTextW(made, text);   // (again when its font comes: WM_SETFONT below)
    return made;
}
static int WINAPI w98_GetWindowTextW(HWND h, LPWSTR buf, int size);
// A window whose title is shown with plain characters is found by its real title as before.
static HWND find_by_real_text(HWND parent, HWND after, const char* cls, const wchar_t* title)
{
    const std::string shown = shown_with(CaptionFont, title);
    const std::wstring want = title;
    for (HWND h = FindWindowExA(parent, after, cls, nullptr); h; h = FindWindowExA(parent, h, cls, nullptr)) {
        wchar_t is[512] = L"";
        w98_GetWindowTextW(h, is, 512);
        if (want == is || W(shown.c_str()) == is) return h;
    }
    return nullptr;
}
WR(HWND) w98_FindWindowW(LPCWSTR cls, LPCWSTR title)
{
    Name c(cls); std::string t = A(title);
    if (w98shown::may_need(title)) return find_by_real_text(nullptr, nullptr, cls ? c.p : nullptr, title);
    return FindWindowA(cls ? c.p : nullptr, title ? t.c_str() : nullptr);
}
WR(int) w98_GetClassNameW(HWND h, LPWSTR buf, int size)
{
    char tmp[256];
    if (!GetClassNameA(h, tmp, sizeof tmp)) return 0;
    return put(buf, size, W(tmp));
}
WR(UINT) w98_RegisterWindowMessageW(LPCWSTR name) { return RegisterWindowMessageA(A(name).c_str()); }
WR(LRESULT) w98_DefWindowProcW(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcA(h, m, w, l); }
WR(LRESULT) w98_CallWindowProcW(WNDPROC p, HWND h, UINT m, WPARAM w, LPARAM l) { return CallWindowProcA(p, h, m, w, l); }
WR(BOOL) w98_GetMessageW(LPMSG msg, HWND h, UINT lo, UINT hi) { return GetMessageA(msg, h, lo, hi); }
WR(BOOL) w98_PeekMessageW(LPMSG msg, HWND h, UINT lo, UINT hi, UINT remove) { return PeekMessageA(msg, h, lo, hi, remove); }
WR(LRESULT) w98_DispatchMessageW(const MSG* msg) { return DispatchMessageA(msg); }
WR(BOOL) w98_IsDialogMessageW(HWND h, LPMSG msg) { return IsDialogMessageA(h, msg); }
WR(BOOL) w98_PostMessageW(HWND h, UINT m, WPARAM w, LPARAM l) { return PostMessageA(h, m, w, l); }
WR(LONG) w98_GetWindowLongW(HWND h, int i) { return GetWindowLongA(h, i); }
WR(LONG) w98_SetWindowLongW(HWND h, int i, LONG v) { return SetWindowLongA(h, i, v); }
WR(BOOL) w98_SetPropW(HWND h, LPCWSTR n, HANDLE v) { Name a(n); return SetPropA(h, a.p, v); }
WR(HANDLE) w98_GetPropW(HWND h, LPCWSTR n) { Name a(n); return GetPropA(h, a.p); }
WR(HANDLE) w98_RemovePropW(HWND h, LPCWSTR n) { Name a(n); return RemovePropA(h, a.p); }
WR(HHOOK) w98_SetWindowsHookExW(int id, HOOKPROC p, HINSTANCE inst, DWORD thread) { return SetWindowsHookExA(id, p, inst, thread); }
WR(HCURSOR) w98_LoadCursorW(HINSTANCE inst, LPCWSTR n) { Name a(n); return LoadCursorA(inst, a.p); }
WR(HICON) w98_LoadIconW(HINSTANCE inst, LPCWSTR n) { Name a(n); return LoadIconA(inst, a.p); }
// Trial 13: the main window loads its 16-pixel icon by size (the title bar and taskbar picture).
WR(HANDLE) w98_LoadImageW(HINSTANCE inst, LPCWSTR n, UINT type, int cx, int cy, UINT flags) { Name a(n); return LoadImageA(inst, a.p, type, cx, cy, flags); }

// ---------------------------------------------------------------- 5.1 window text
// P21-386DRAW: the live updates read and set well over a hundred labels per refresh. A text of up to 255 characters is converted
// on the stack (no heap blocks) and read with one message instead of two; longer texts, and any text whose read fills the buffer,
// take the old way. The characters converted are the same (A_small below makes the same replacements as A).
namespace {
// Converts as A() does into `out` (size `cap`); false when the text does not fit (the caller then uses A()).
// the conversion itself moved unchanged to w98_text_cache.h, which also keeps the last text and its converted form per control.)
bool A_small(HWND h, const wchar_t* w, char* out, int cap) { return w98tc::convert_cached(h, w, out, cap); }
} // namespace
WR(BOOL) w98_SetWindowTextW(HWND h, LPCWSTR t)
{
    if (w98shown::may_need(t)) return SetWindowTextA(h, shown_in(h, t).c_str());
    remember_real(h, false, nullptr, nullptr);
    char small[520];
    if (A_small(h, t, small, static_cast<int>(sizeof small))) return SetWindowTextA(h, small);
    return SetWindowTextA(h, A(t).c_str());
}
WR(int) w98_GetWindowTextW(HWND h, LPWSTR buf, int size)
{
    if (buf && size > 0) {
        char small[512];
        const int got = GetWindowTextA(h, small, static_cast<int>(sizeof small));
        if (got >= 0 && got < static_cast<int>(sizeof small) - 1) {
            if (got == 0) { buf[0] = 0; return 0; }
            std::wstring real;
            if (real_of(h, small, real)) return put(buf, size, real);
            const int wn = MultiByteToWideChar(CP_ACP, 0, small, got, nullptr, 0);
            if (wn > 0 && wn < size) {   // (it fits: converted straight into the caller's buffer)
                MultiByteToWideChar(CP_ACP, 0, small, got, buf, wn);
                buf[wn] = 0;
                return wn;
            }
        }
    }
    int n = GetWindowTextLengthA(h);
    std::string tmp(n + 1, '\0');
    GetWindowTextA(h, &tmp[0], n + 1);
    return put(buf, size, W_of(h, tmp.c_str()));
}
WR(int) w98_GetWindowTextLengthW(HWND h)
{
    int n = GetWindowTextLengthA(h);
    if (n <= 0) return n;
    if (n < 511) {   // P21-386DRAW: on the stack, no heap blocks
        char small[512];
        const int got = GetWindowTextA(h, small, static_cast<int>(sizeof small));
        std::wstring real;
        if (got > 0 && real_of(h, small, real)) return static_cast<int>(real.size());
        if (got >= 0 && got < static_cast<int>(sizeof small) - 1) return got == 0 ? 0 : MultiByteToWideChar(CP_ACP, 0, small, got, nullptr, 0);
    }
    std::string tmp(n + 1, '\0');
    GetWindowTextA(h, &tmp[0], n + 1);
    return static_cast<int>(W_of(h, tmp.c_str()).size());
}

// ---------------------------------------------------------------- 5.1 system metrics and monitors
WR(BOOL) w98_SystemParametersInfoW(UINT action, UINT param, PVOID data, UINT win)
{
    if (action == SPI_GETNONCLIENTMETRICS && data) {
        NONCLIENTMETRICSW* w = static_cast<NONCLIENTMETRICSW*>(data);
        NONCLIENTMETRICSA a; ZeroMemory(&a, sizeof a);
        a.cbSize = offsetof(NONCLIENTMETRICSA, lfMessageFont) + sizeof(LOGFONTA);   // the Windows 98 size (no padded border)
        if (!SystemParametersInfoA(action, a.cbSize, &a, win)) return FALSE;
        UINT keep = w->cbSize;
        w->iBorderWidth = a.iBorderWidth; w->iScrollWidth = a.iScrollWidth; w->iScrollHeight = a.iScrollHeight;
        w->iCaptionWidth = a.iCaptionWidth; w->iCaptionHeight = a.iCaptionHeight; font_a2w(a.lfCaptionFont, w->lfCaptionFont);
        w->iSmCaptionWidth = a.iSmCaptionWidth; w->iSmCaptionHeight = a.iSmCaptionHeight; font_a2w(a.lfSmCaptionFont, w->lfSmCaptionFont);
        w->iMenuWidth = a.iMenuWidth; w->iMenuHeight = a.iMenuHeight; font_a2w(a.lfMenuFont, w->lfMenuFont);
        font_a2w(a.lfStatusFont, w->lfStatusFont); font_a2w(a.lfMessageFont, w->lfMessageFont);
        w->cbSize = keep;
        return TRUE;
    }
    if (action == SPI_GETICONTITLELOGFONT && data) {
        LOGFONTA a;
        if (!SystemParametersInfoA(action, sizeof a, &a, win)) return FALSE;
        font_a2w(a, *static_cast<LOGFONTW*>(data));
        return TRUE;
    }
    return SystemParametersInfoA(action, param, data, win);
}
WR(BOOL) w98_GetMonitorInfoW(HMONITOR mon, LPMONITORINFO info)
{
    typedef BOOL (WINAPI* Fn)(HMONITOR, LPMONITORINFO);
    static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleA("user32.dll"), "GetMonitorInfoA"));
    if (!info) return FALSE;
    bool ex = info->cbSize >= sizeof(MONITORINFOEXW);
    MONITORINFOEXA a; ZeroMemory(&a, sizeof a); a.cbSize = sizeof a;
    if (fn && fn(mon, &a)) {
        info->rcMonitor = a.rcMonitor; info->rcWork = a.rcWork; info->dwFlags = a.dwFlags;
        if (ex) put(reinterpret_cast<MONITORINFOEXW*>(info)->szDevice, CCHDEVICENAME, W(a.szDevice));
        return TRUE;
    }
    // Windows 95 style (one screen): the whole screen and the work area.
    SetRect(&info->rcMonitor, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &info->rcWork, 0)) info->rcWork = info->rcMonitor;
    info->dwFlags = MONITORINFOF_PRIMARY;
    if (ex) put(reinterpret_cast<MONITORINFOEXW*>(info)->szDevice, CCHDEVICENAME, L"DISPLAY");
    return TRUE;
}

// ---------------------------------------------------------------- 5.1 drawing text and fonts
WR(int) w98_DrawTextW(HDC dc, LPCWSTR text, int n, LPRECT r, UINT fmt)
{
    std::string a = A(text, n < 0 ? -1 : n);
    if (n >= 0) while (!a.empty() && a.back() == '\0') a.pop_back();
    if (w98shown::may_need(text, n < 0 ? -1 : n)) a = w98shown::shown(a, static_cast<HFONT>(GetCurrentObject(dc, OBJ_FONT)));
    if (fmt & DT_MODIFYSTRING) fmt &= ~DT_MODIFYSTRING;   // the ellipsis is drawn, the caller's text is left as it is
    return DrawTextA(dc, a.c_str(), static_cast<int>(a.size()), r, fmt);
}
// Windows 95/98 have this one and the message box themselves; only a text drawn otherwise than given goes the other way.
WR(BOOL) w98_GetTextExtentPoint32W(HDC dc, LPCWSTR text, int n, LPSIZE size)
{
    bool plain = true;
    for (int i = 0; text && i < n && plain; ++i) plain = text[i] <= 0xFF;
    if (plain) {
        typedef BOOL(WINAPI * Fn)(HDC, LPCWSTR, int, LPSIZE);
        static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleA("gdi32.dll"), "GetTextExtentPoint32W"));
        if (fn) return fn(dc, text, n, size);
    }
    std::string a = A(text, n);
    if (w98shown::may_need(text, n)) a = w98shown::shown(a, static_cast<HFONT>(GetCurrentObject(dc, OBJ_FONT)));
    return GetTextExtentPoint32A(dc, a.c_str(), static_cast<int>(a.size()), size);
}
WR(int) w98_MessageBoxW(HWND owner, LPCWSTR text, LPCWSTR title, UINT flags)
{
    const std::string a = shown_with(MessageFont, text), t = shown_with(CaptionFont, title);
    return MessageBoxA(owner, text ? a.c_str() : nullptr, title ? t.c_str() : nullptr, flags);
}
WR(HFONT) w98_CreateFontIndirectW(const LOGFONTW* w) { LOGFONTA a; font_w2a(*w, a); return CreateFontIndirectA(&a); }
WR(int) w98_GetObjectW(HANDLE h, int size, LPVOID out)
{
    if (out && size == static_cast<int>(sizeof(LOGFONTW))) {
        LOGFONTA a;
        int r = GetObjectA(h, sizeof a, &a);
        if (r == static_cast<int>(sizeof a)) { font_a2w(a, *static_cast<LOGFONTW*>(out)); return size; }
        if (r) return GetObjectA(h, size, out);
        return 0;
    }
    return GetObjectA(h, size, out);
}
WR(BOOL) w98_GetTextMetricsW(HDC dc, LPTEXTMETRICW w)
{
    TEXTMETRICA a;
    if (!GetTextMetricsA(dc, &a)) return FALSE;
    w->tmHeight = a.tmHeight; w->tmAscent = a.tmAscent; w->tmDescent = a.tmDescent; w->tmInternalLeading = a.tmInternalLeading;
    w->tmExternalLeading = a.tmExternalLeading; w->tmAveCharWidth = a.tmAveCharWidth; w->tmMaxCharWidth = a.tmMaxCharWidth;
    w->tmWeight = a.tmWeight; w->tmOverhang = a.tmOverhang; w->tmDigitizedAspectX = a.tmDigitizedAspectX;
    w->tmDigitizedAspectY = a.tmDigitizedAspectY; w->tmFirstChar = static_cast<BYTE>(a.tmFirstChar); w->tmLastChar = static_cast<BYTE>(a.tmLastChar);
    w->tmDefaultChar = static_cast<BYTE>(a.tmDefaultChar); w->tmBreakChar = static_cast<BYTE>(a.tmBreakChar); w->tmItalic = a.tmItalic;
    w->tmUnderlined = a.tmUnderlined; w->tmStruckOut = a.tmStruckOut; w->tmPitchAndFamily = a.tmPitchAndFamily; w->tmCharSet = a.tmCharSet;
    return TRUE;
}
// Trial 13 (merge of an earlier change, controls.cpp: is Tahoma really installed?): Windows 9x has no GetTextFaceW.
WR(int) w98_GetTextFaceW(HDC dc, int count, LPWSTR out)
{
    char a[LF_FACESIZE * 2] = {};
    if (!GetTextFaceA(dc, static_cast<int>(sizeof a), a)) return 0;
    const std::wstring w = W(a);
    if (!out) return static_cast<int>(w.size()) + 1;
    if (count <= 0) return 0;
    const int n = static_cast<int>(w.size()) < count - 1 ? static_cast<int>(w.size()) : count - 1;
    for (int i = 0; i < n; ++i) out[i] = w[static_cast<size_t>(i)];
    out[n] = L'\0';
    return n + 1;
}
namespace {
struct EnumW { FONTENUMPROCW fn; LPARAM l; };
int CALLBACK enum_a(const LOGFONTA* lf, const TEXTMETRICA*, DWORD type, LPARAM l)
{
    EnumW* e = reinterpret_cast<EnumW*>(l);
    ENUMLOGFONTEXW w; ZeroMemory(&w, sizeof w);
    font_a2w(*lf, w.elfLogFont);
    const ENUMLOGFONTEXA* ea = reinterpret_cast<const ENUMLOGFONTEXA*>(lf);
    put(w.elfFullName, LF_FULLFACESIZE, W(reinterpret_cast<const char*>(ea->elfFullName)));
    NEWTEXTMETRICEXW tm; ZeroMemory(&tm, sizeof tm);   // the program only asks whether a font is there (left empty)
    return e->fn(&w.elfLogFont, reinterpret_cast<const TEXTMETRICW*>(&tm), type, e->l);
}
} // namespace
WR(int) w98_EnumFontFamiliesExW(HDC dc, LPLOGFONTW lf, FONTENUMPROCW fn, LPARAM l, DWORD flags)
{
    LOGFONTA a; font_w2a(*lf, a);
    EnumW e = { fn, l };
    return EnumFontFamiliesExA(dc, &a, enum_a, reinterpret_cast<LPARAM>(&e), flags);
}

// ---------------------------------------------------------------- 5.1 menus and file dialogs
WR(BOOL) w98_AppendMenuW(HMENU m, UINT flags, UINT_PTR id, LPCWSTR text)
{
    if ((flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR)) || !text) return AppendMenuA(m, flags, id, reinterpret_cast<LPCSTR>(text));
    return AppendMenuA(m, flags, id, shown_with(MenuFont, text).c_str());
}
// Trial 12 (the merged system menu and v2-rewrite code): InsertMenuW, ModifyMenuW, Get/SetMenuItemInfoW, FindWindowExW and
// GetClassLongW, which Windows 98 does not implement. The menu item structure is the same in both forms except the text.
// On Windows 95 Get/SetMenuItemInfo refuse MIIM_STRING/MIIM_BITMAP; the callers then use GetMenuString/ModifyMenu.
WR(BOOL) w98_InsertMenuW(HMENU m, UINT pos, UINT flags, UINT_PTR id, LPCWSTR text)
{
    if ((flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR)) || !text) return InsertMenuA(m, pos, flags, id, reinterpret_cast<LPCSTR>(text));
    return InsertMenuA(m, pos, flags, id, shown_with(MenuFont, text).c_str());
}
WR(BOOL) w98_ModifyMenuW(HMENU m, UINT pos, UINT flags, UINT_PTR id, LPCWSTR text)
{
    if ((flags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR)) || !text) return ModifyMenuA(m, pos, flags, id, reinterpret_cast<LPCSTR>(text));
    return ModifyMenuA(m, pos, flags, id, shown_with(MenuFont, text).c_str());
}
namespace {
bool menu_text_in(const MENUITEMINFOW& w)
{
    if (w.fMask & MIIM_STRING) return true;
    return (w.fMask & MIIM_TYPE) && !(w.fType & (MFT_BITMAP | MFT_OWNERDRAW | MFT_SEPARATOR));
}
UINT menu_info_bytes(const MENUITEMINFOW& w) { return w.cbSize < sizeof(MENUITEMINFOA) ? w.cbSize : sizeof(MENUITEMINFOA); }
} // namespace
WR(BOOL) w98_SetMenuItemInfoW(HMENU m, UINT item, BOOL byPos, LPCMENUITEMINFOW w)
{
    if (!w) return FALSE;
    MENUITEMINFOA a; ZeroMemory(&a, sizeof a);
    memcpy(&a, w, menu_info_bytes(*w));
    std::string t;
    if (menu_text_in(*w) && w->dwTypeData) { t = shown_with(MenuFont, w->dwTypeData); a.dwTypeData = &t[0]; a.cch = static_cast<UINT>(t.size()); }
    return SetMenuItemInfoA(m, item, byPos, &a);
}
WR(BOOL) w98_GetMenuItemInfoW(HMENU m, UINT item, BOOL byPos, LPMENUITEMINFOW w)
{
    if (!w) return FALSE;
    MENUITEMINFOA a; ZeroMemory(&a, sizeof a);
    const UINT bytes = menu_info_bytes(*w);
    memcpy(&a, w, bytes);
    const bool text = menu_text_in(*w) && w->dwTypeData;
    char tmp[512] = {};
    if (text) { a.dwTypeData = tmp; a.cch = sizeof tmp - 1; }
    if (!GetMenuItemInfoA(m, item, byPos, &a)) return FALSE;
    LPWSTR buf = w->dwTypeData; const UINT size = w->cch;
    memcpy(w, &a, bytes);
    if (text) { w->dwTypeData = buf; w->cch = static_cast<UINT>(put(buf, static_cast<int>(size), W(tmp))); }
    return TRUE;
}
WR(HWND) w98_FindWindowExW(HWND parent, HWND after, LPCWSTR cls, LPCWSTR title)
{
    Name c(cls); std::string t = A(title);
    if (w98shown::may_need(title)) return find_by_real_text(parent, after, cls ? c.p : nullptr, title);
    return FindWindowExA(parent, after, cls ? c.p : nullptr, title ? t.c_str() : nullptr);
}
WR(DWORD) w98_GetClassLongW(HWND h, int index) { return GetClassLongA(h, index); }
WR(int) w98_GetMenuStringW(HMENU m, UINT item, LPWSTR buf, int size, UINT flags)
{
    char tmp[512] = {};
    int n = GetMenuStringA(m, item, tmp, sizeof tmp, flags);
    if (!buf) return n ? static_cast<int>(W(tmp).size()) : 0;
    return n ? put(buf, size, W(tmp)) : 0;
}
namespace {
// the folder of the last file chosen in an Open or Save dialog. Windows 2000 and later remember it themselves; for older
// Windows Microsoft describes no such memory, and with OFN_NOCHANGEDIR the program's current folder no longer follows the choice.
std::string g_last_folder;
bool folder_there(const std::string& dir)
{
    const UINT old = SetErrorMode(SEM_FAILCRITICALERRORS);   // (no "insert a disk" box for a diskette taken out)
    const DWORD a = dir.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesA(dir.c_str());
    SetErrorMode(old);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}
BOOL file_dialog(LPOPENFILENAMEW w, bool save)
{
    OPENFILENAMEA a; ZeroMemory(&a, sizeof a);
    a.lStructSize = 76;   // OPENFILENAME_SIZE_VERSION_400A: what Windows 98 accepts (trial 3)
    std::string filter = filter_a(w->lpstrFilter), title = shown_with(CaptionFont, w->lpstrTitle), dir = A(w->lpstrInitialDir), ext = A(w->lpstrDefExt);
    // Trial 6 (11-23, "I can pick it but then the program doesn't read it"): the player asks with a 32768-character buffer,
    // which became 65538 bytes here. Likely cause (not proven on 98): Windows 98's file dialog passes the size through 16-bit
    // code (65538 -> 2), reports "buffer too small" after the pick and returns FALSE, so nothing loads. A 98 path is at most 260
    // characters; 2048 bytes is ample and stays below 32 K. A failure other than Cancel is now shown with its code.
    std::vector<char> file(std::min<DWORD>(w->nMaxFile * 2 + 2, 2048), '\0');
    if (w->lpstrFile && w->lpstrFile[0]) lstrcpynA(file.data(), A(w->lpstrFile).c_str(), static_cast<int>(file.size()));
    a.hwndOwner = w->hwndOwner; a.hInstance = w->hInstance;
    a.lpstrFilter = w->lpstrFilter ? filter.c_str() : nullptr; a.nFilterIndex = w->nFilterIndex;
    a.lpstrFile = file.data(); a.nMaxFile = static_cast<DWORD>(file.size());
    a.lpstrTitle = w->lpstrTitle ? title.c_str() : nullptr; a.lpstrInitialDir = w->lpstrInitialDir ? dir.c_str() : nullptr;
    if (!a.lpstrInitialDir && (w->Flags & OFN_NOCHANGEDIR) && W(file.data()).find_first_of(L"\\/:") == std::wstring::npos && folder_there(g_last_folder)) a.lpstrInitialDir = g_last_folder.c_str();
    a.lpstrDefExt = w->lpstrDefExt ? ext.c_str() : nullptr;
    a.Flags = w->Flags & ~(OFN_ENABLEHOOK | OFN_ENABLETEMPLATE | OFN_ENABLETEMPLATEHANDLE | OFN_ENABLESIZING);
    BOOL ok = save ? GetSaveFileNameA(&a) : GetOpenFileNameA(&a);
    if (!ok) {
        const DWORD err = CommDlgExtendedError();
        if (err != 0) {
            char text[160];
            wsprintfA(text, "The file dialog could not return the chosen file (Windows file dialog error 0x%04lX).", static_cast<unsigned long>(err));
            MessageBoxA(w->hwndOwner, text, "MIDIBottleneck Player 9x", MB_OK | MB_ICONWARNING);
        }
        return FALSE;
    }
    // looked for in the wide text: in a Japanese or Chinese name the second byte of a character can be a "\".
    const std::wstring chosen = W(file.data());
    const size_t cut = chosen.find_last_of(L"\\/");
    if (cut != std::wstring::npos) g_last_folder = A(chosen.substr(0, cut > 0 && chosen[cut - 1] == L':' ? cut + 1 : cut).c_str());   // ("A:\" keeps its mark)
    put(w->lpstrFile, static_cast<int>(w->nMaxFile), W(file.data()));
    w->nFilterIndex = a.nFilterIndex;
    std::wstring wide = w->lpstrFile;
    size_t slash = wide.find_last_of(L"\\/"), dot = wide.find_last_of(L'.');
    w->nFileOffset = static_cast<WORD>(slash == std::wstring::npos ? 0 : slash + 1);
    w->nFileExtension = static_cast<WORD>(dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash) ? 0 : dot + 1);
    return TRUE;
}
} // namespace
WR(BOOL) w98_GetOpenFileNameW(LPOPENFILENAMEW w) { return file_dialog(w, false); }
WR(BOOL) w98_GetSaveFileNameW(LPOPENFILENAMEW w) { return file_dialog(w, true); }

// ---------------------------------------------------------------- 5.2 messages that carry text
namespace {
LRESULT get_text(HWND h, UINT lenMsg, UINT getMsg, WPARAM index, wchar_t* out, int outSize, bool indexed)
{
    LRESULT n = indexed ? SendMessageA(h, lenMsg, index, 0) : SendMessageA(h, lenMsg, 0, 0);
    if (n < 0) return n;
    std::string tmp(static_cast<size_t>(n) + 1, '\0');
    LRESULT r = indexed ? SendMessageA(h, getMsg, index, reinterpret_cast<LPARAM>(&tmp[0]))
                        : SendMessageA(h, getMsg, static_cast<WPARAM>(n + 1), reinterpret_cast<LPARAM>(&tmp[0]));
    if (r < 0) return r;
    std::wstring w = W_of(h, tmp.c_str());
    return put(out, outSize, w);
}
LRESULT text_length(HWND h, UINT lenMsg, UINT getMsg, WPARAM index, bool indexed)
{
    LRESULT n = indexed ? SendMessageA(h, lenMsg, index, 0) : SendMessageA(h, lenMsg, 0, 0);
    if (n <= 0) return n;
    std::string tmp(static_cast<size_t>(n) + 1, '\0');
    if (indexed) SendMessageA(h, getMsg, index, reinterpret_cast<LPARAM>(&tmp[0]));
    else SendMessageA(h, getMsg, static_cast<WPARAM>(n + 1), reinterpret_cast<LPARAM>(&tmp[0]));
    return static_cast<LRESULT>(W_of(h, tmp.c_str()).size());
}
// TOOLINFO, LVCOLUMN and LVITEM have the same layout in W and A; only the text pointer differs.
template <class TA, class TW> LRESULT with_text(HWND h, UINT msgA, WPARAM w, TW* in, LPWSTR TW::*field, LPSTR TA::*afield, bool get, int getSize,
                                                UINT cbSizeA = 0)
{
    TA a; memcpy(&a, in, sizeof a < sizeof *in ? sizeof a : sizeof *in);
    if (cbSizeA) *reinterpret_cast<UINT*>(&a) = cbSizeA;
    LPWSTR text = in->*field;
    std::string buf;
    if (get) { buf.assign(static_cast<size_t>(getSize > 0 ? getSize * 2 + 2 : 2), '\0'); a.*afield = &buf[0]; }
    else if (text == LPSTR_TEXTCALLBACKW) a.*afield = LPSTR_TEXTCALLBACKA;
    else if (text && !is_int(text)) { buf = shown_in(h, text, true); a.*afield = &buf[0]; }
    LRESULT r = SendMessageA(h, msgA, w, reinterpret_cast<LPARAM>(&a));
    if (get && text && !is_int(text)) put(text, getSize, W_of(h, buf.c_str()));   // the real text, as every other reading gives
    return r;
}
} // namespace
WR(LRESULT) w98_SendMessageW(HWND h, UINT m, WPARAM w, LPARAM l)
{
    const wchar_t* s = reinterpret_cast<const wchar_t*>(l);
    // The tooltip messages are WM_USER + n and share their numbers with other controls' messages: TTM_NEWTOOLRECTW is
    // EM_EXGETSEL (WM_USER + 52), TTM_UPDATETIPTEXTW is EM_FORMATRANGE (WM_USER + 57). They are translated only for a
    // tooltip window; for any other window the message goes through unchanged. Before (12-11), the analysis window's
    // EM_EXGETSEL on its rich edit was read as a TOOLINFOW: the CHARRANGE's neighbouring stack bytes were taken as the
    // text pointer, A() read them and the program crashed at start on Windows 10 (0xC0000005 / 0xC000041D), and on
    // Windows 9x the rich edit got WM_USER + 6 with a copy instead of EM_EXGETSEL, so the selection was never read.
    switch (m) {
    case TTM_ADDTOOLW: case TTM_DELTOOLW: case TTM_NEWTOOLRECTW: case TTM_UPDATETIPTEXTW: case TTM_GETTOOLINFOW:
    case TTM_GETTEXTW: case TTM_TRACKACTIVATE: {
        char cls[32] = {};
        GetClassNameA(h, cls, sizeof cls);
        if (lstrcmpiA(cls, TOOLTIPS_CLASSA) != 0) return SendMessageA(h, m, w, l);
        break;
    }
    // the 32-bit range and position messages came with later control libraries (UDM_SETPOS32 with 5.80; the first
    // Windows 98 has 4.72, the first Windows 95 has 4.00); an older library ignores them. The older messages say the same for
    // values that fit in 16 bits and work in every version, so those are sent; larger values keep the newer message.
    case PBM_SETRANGE32: case UDM_SETRANGE32: case UDM_SETPOS32: {
        char cls[32] = {};
        GetClassNameA(h, cls, sizeof cls);
        const int lo = static_cast<int>(w), hi = static_cast<int>(l);
        if (m == PBM_SETRANGE32 && lstrcmpiA(cls, PROGRESS_CLASSA) == 0 && lo >= 0 && lo <= 65535 && hi >= 0 && hi <= 65535)
            return SendMessageA(h, PBM_SETRANGE, 0, MAKELPARAM(lo, hi));
        if (m == UDM_SETRANGE32 && lstrcmpiA(cls, UPDOWN_CLASSA) == 0 && lo >= -32767 && lo <= 32767 && hi >= -32767 && hi <= 32767)
            return SendMessageA(h, UDM_SETRANGE, 0, MAKELPARAM(hi, lo));   // (the older message takes the upper end first)
        if (m == UDM_SETPOS32 && lstrcmpiA(cls, UPDOWN_CLASSA) == 0 && hi >= -32767 && hi <= 32767)
            return SendMessageA(h, UDM_SETPOS, 0, MAKELPARAM(hi, 0));
        return SendMessageA(h, m, w, l);
    }
    default: break;
    }
    switch (m) {
    case WM_SETTEXT: case CB_ADDSTRING: case CB_INSERTSTRING: case CB_FINDSTRINGEXACT: case CB_FINDSTRING: case CB_SELECTSTRING:
    case LB_ADDSTRING: case LB_INSERTSTRING: case LB_FINDSTRINGEXACT: case EM_REPLACESEL: {
        if (!s) return SendMessageA(h, m, w, l);
        // An owner-drawn list without strings keeps the value itself (no text).
        if ((m == CB_ADDSTRING || m == CB_INSERTSTRING) && (GetWindowLongA(h, GWL_STYLE) & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE))
            && !(GetWindowLongA(h, GWL_STYLE) & CBS_HASSTRINGS)) return SendMessageA(h, m, w, l);
        if (m == WM_SETTEXT) {   // same conversion, remembered per control
            if (w98shown::may_need(s)) { const std::string t = shown_in(h, s); return SendMessageA(h, m, w, reinterpret_cast<LPARAM>(t.c_str())); }
            remember_real(h, false, nullptr, nullptr);
            char small[520];
            if (A_small(h, s, small, static_cast<int>(sizeof small))) return SendMessageA(h, m, w, reinterpret_cast<LPARAM>(small));
        }
        std::string a = m == EM_REPLACESEL ? A(s) : shown_in(h, s, true);
        return SendMessageA(h, m, w, reinterpret_cast<LPARAM>(a.c_str()));
    }
    case WM_SETFONT: {   // which characters are missing depends on the font: the window's own text is looked at again
        const LRESULT r = SendMessageA(h, m, w, l);
        wchar_t text[512];
        const int n = GetWindowTextLengthA(h);
        if (n > 0 && n < 500 && w98_GetWindowTextW(h, text, 512) > 0 && w98shown::may_need(text) && only_shows(h)) {
            char cls[32] = {};
            GetClassNameA(h, cls, sizeof cls);
            if (lstrcmpiA(cls, "ComboBox") != 0) w98_SetWindowTextW(h, text);
        }
        return r;
    }
    case WM_GETTEXT: return get_text(h, WM_GETTEXTLENGTH, WM_GETTEXT, 0, reinterpret_cast<wchar_t*>(l), static_cast<int>(w), false);
    case WM_GETTEXTLENGTH: return text_length(h, WM_GETTEXTLENGTH, WM_GETTEXT, 0, false);
    case CB_GETLBTEXT: return get_text(h, CB_GETLBTEXTLEN, CB_GETLBTEXT, w, reinterpret_cast<wchar_t*>(l), 0x7FFFFFFF, true);
    case CB_GETLBTEXTLEN: return text_length(h, CB_GETLBTEXTLEN, CB_GETLBTEXT, w, true);
    case LB_GETTEXT: return get_text(h, LB_GETTEXTLEN, LB_GETTEXT, w, reinterpret_cast<wchar_t*>(l), 0x7FFFFFFF, true);
    case LB_GETTEXTLEN: return text_length(h, LB_GETTEXTLEN, LB_GETTEXT, w, true);
    case TTM_ADDTOOLW: return with_text<TOOLINFOA, TOOLINFOW>(h, TTM_ADDTOOLA, w, reinterpret_cast<TOOLINFOW*>(l), &TOOLINFOW::lpszText, &TOOLINFOA::lpszText, false, 0, TTTOOLINFOA_V1_SIZE);
    case TTM_DELTOOLW: return with_text<TOOLINFOA, TOOLINFOW>(h, TTM_DELTOOLA, w, reinterpret_cast<TOOLINFOW*>(l), &TOOLINFOW::lpszText, &TOOLINFOA::lpszText, false, 0, TTTOOLINFOA_V1_SIZE);
    // A tooltip the program places itself: an old library refuses the newer, larger structure, and the tooltip never shows.
    case TTM_TRACKACTIVATE: return with_text<TOOLINFOA, TOOLINFOW>(h, TTM_TRACKACTIVATE, w, reinterpret_cast<TOOLINFOW*>(l), &TOOLINFOW::lpszText, &TOOLINFOA::lpszText, false, 0, TTTOOLINFOA_V1_SIZE);
    case TTM_NEWTOOLRECTW: return with_text<TOOLINFOA, TOOLINFOW>(h, TTM_NEWTOOLRECTA, w, reinterpret_cast<TOOLINFOW*>(l), &TOOLINFOW::lpszText, &TOOLINFOA::lpszText, false, 0, TTTOOLINFOA_V1_SIZE);
    case TTM_UPDATETIPTEXTW: return with_text<TOOLINFOA, TOOLINFOW>(h, TTM_UPDATETIPTEXTA, w, reinterpret_cast<TOOLINFOW*>(l), &TOOLINFOW::lpszText, &TOOLINFOA::lpszText, false, 0, TTTOOLINFOA_V1_SIZE);
    case TTM_GETTOOLINFOW: return with_text<TOOLINFOA, TOOLINFOW>(h, TTM_GETTOOLINFOA, w, reinterpret_cast<TOOLINFOW*>(l), &TOOLINFOW::lpszText, &TOOLINFOA::lpszText, true, 80, TTTOOLINFOA_V1_SIZE);
    case TTM_GETTEXTW: return with_text<TOOLINFOA, TOOLINFOW>(h, TTM_GETTEXTA, w, reinterpret_cast<TOOLINFOW*>(l), &TOOLINFOW::lpszText, &TOOLINFOA::lpszText, true, w ? static_cast<int>(w) : 2047, TTTOOLINFOA_V1_SIZE);
    // the tab names went out unconverted; a control library without the wide form (Windows 95) then adds no tab.
    case TCM_INSERTITEMW: return with_text<TCITEMA, TCITEMW>(h, TCM_INSERTITEMA, w, reinterpret_cast<TCITEMW*>(l), &TCITEMW::pszText, &TCITEMA::pszText, false, 0);
    case LVM_INSERTCOLUMNW: return with_text<LVCOLUMNA, LVCOLUMNW>(h, LVM_INSERTCOLUMNA, w, reinterpret_cast<LVCOLUMNW*>(l), &LVCOLUMNW::pszText, &LVCOLUMNA::pszText, false, 0);
    case LVM_INSERTITEMW: return with_text<LVITEMA, LVITEMW>(h, LVM_INSERTITEMA, w, reinterpret_cast<LVITEMW*>(l), &LVITEMW::pszText, &LVITEMA::pszText, false, 0);
    case LVM_SETITEMW: return with_text<LVITEMA, LVITEMW>(h, LVM_SETITEMA, w, reinterpret_cast<LVITEMW*>(l), &LVITEMW::pszText, &LVITEMA::pszText, false, 0);
    case LVM_SETITEMTEXTW: return with_text<LVITEMA, LVITEMW>(h, LVM_SETITEMTEXTA, w, reinterpret_cast<LVITEMW*>(l), &LVITEMW::pszText, &LVITEMA::pszText, false, 0);
    case LVM_GETITEMW: {
        LVITEMW* it = reinterpret_cast<LVITEMW*>(l);
        bool text = it && (it->mask & LVIF_TEXT);
        return with_text<LVITEMA, LVITEMW>(h, LVM_GETITEMA, w, it, &LVITEMW::pszText, &LVITEMA::pszText, text, text ? it->cchTextMax : 0);
    }
    case LVM_GETSTRINGWIDTHW: { std::string a = shown_in(h, s, true); return SendMessageA(h, LVM_GETSTRINGWIDTHA, 0, reinterpret_cast<LPARAM>(a.c_str())); }
    case EM_SETCHARFORMAT: {   // RichEdit 2.0 (A class): CHARFORMAT2W to CHARFORMAT2A (B6)
        char cls[32] = {};
        GetClassNameA(h, cls, sizeof cls);
        const CHARFORMAT2W* in = reinterpret_cast<const CHARFORMAT2W*>(l);
        if (!in || lstrcmpiA(cls, "RichEdit20A") != 0 || in->cbSize != sizeof(CHARFORMAT2W)) return SendMessageA(h, m, w, l);
        CHARFORMAT2A a; ZeroMemory(&a, sizeof a);
        a.cbSize = sizeof a; a.dwMask = in->dwMask; a.dwEffects = in->dwEffects; a.yHeight = in->yHeight; a.yOffset = in->yOffset;
        a.crTextColor = in->crTextColor; a.bCharSet = in->bCharSet; a.bPitchAndFamily = in->bPitchAndFamily;
        WideCharToMultiByte(CP_ACP, 0, in->szFaceName, -1, a.szFaceName, LF_FACESIZE, nullptr, nullptr);
        a.wWeight = in->wWeight; a.sSpacing = in->sSpacing; a.crBackColor = in->crBackColor; a.lcid = in->lcid;
        a.bUnderlineType = in->bUnderlineType; a.bAnimation = in->bAnimation;
        return SendMessageA(h, m, w, reinterpret_cast<LPARAM>(&a));
    }
    default: return SendMessageA(h, m, w, l);
    }
}

// ---------------------------------------------------------------- 5.3 window subclassing (comctl32 5.80 of Windows 98 has none)
namespace {
struct SubEntry { SUBCLASSPROC proc; UINT_PTR id; DWORD_PTR data; };
struct SubChain { WNDPROC orig; std::vector<SubEntry> list; int busy = 0; };
const char kSubProp[] = "MIDIBN98.Subclass";
struct ChainPos { std::vector<int> v; };   // the chain position of each call in progress (DefSubclassProc goes one further)
SubChain* chain_of(HWND h) { return reinterpret_cast<SubChain*>(GetPropA(h, kSubProp)); }
LRESULT call_at(SubChain* c, HWND h, UINT m, WPARAM w, LPARAM l, int index)
{
    if (index < 0 || index >= static_cast<int>(c->list.size())) return CallWindowProcA(c->orig, h, m, w, l);
    SubEntry e = c->list[index];
    per_thread<ChainPos>().v.push_back(index);
    LRESULT r = 0;
    try {
        r = e.proc(h, m, w, l, e.id, e.data);
    } catch (...) {
        per_thread<ChainPos>().v.pop_back();
        throw;   // caught in master_proc (trial 9)
    }
    per_thread<ChainPos>().v.pop_back();
    return r;
}
LRESULT CALLBACK master_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    SubChain* c = chain_of(h);
    if (!c) return DefWindowProcA(h, m, w, l);
    ++c->busy;
    LRESULT r = 0;
    try {
        r = call_at(c, h, m, w, l, static_cast<int>(c->list.size()) - 1);
    } catch (...) {   // trial 9: see class_front_proc
        w98_note_escaped_exception("subclassed window procedure", m);
        r = CallWindowProcA(c->orig, h, m, w, l);
    }
    --c->busy;
    if (m == WM_NCDESTROY || (c->list.empty() && c->busy == 0)) {
        SetWindowLongA(h, GWL_WNDPROC, reinterpret_cast<LONG>(c->orig));
        RemovePropA(h, kSubProp);
        if (c->busy == 0) delete c;
    }
    return r;
}
} // namespace
WR(BOOL) w98_SetWindowSubclass(HWND h, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR data)
{
    SubChain* c = chain_of(h);
    if (!c) {
        c = new SubChain();
        c->orig = reinterpret_cast<WNDPROC>(GetWindowLongA(h, GWL_WNDPROC));
        if (!SetPropA(h, kSubProp, c)) { delete c; return FALSE; }
        SetWindowLongA(h, GWL_WNDPROC, reinterpret_cast<LONG>(master_proc));
    }
    for (auto& e : c->list) if (e.proc == proc && e.id == id) { e.data = data; return TRUE; }
    c->list.push_back(SubEntry{ proc, id, data });
    return TRUE;
}
WR(BOOL) w98_RemoveWindowSubclass(HWND h, SUBCLASSPROC proc, UINT_PTR id)
{
    SubChain* c = chain_of(h);
    if (!c) return FALSE;
    for (size_t i = 0; i < c->list.size(); ++i)
        if (c->list[i].proc == proc && c->list[i].id == id) {
            c->list.erase(c->list.begin() + i);
            if (c->list.empty() && c->busy == 0) {
                SetWindowLongA(h, GWL_WNDPROC, reinterpret_cast<LONG>(c->orig));
                RemovePropA(h, kSubProp);
                delete c;
            }
            return TRUE;
        }
    return FALSE;
}
WR(LRESULT) w98_DefSubclassProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    SubChain* c = chain_of(h);
    if (!c) return DefWindowProcA(h, m, w, l);
    int next = per_thread<ChainPos>().v.empty() ? -1 : per_thread<ChainPos>().v.back() - 1;
    if (next >= static_cast<int>(c->list.size())) next = static_cast<int>(c->list.size()) - 1;
    return call_at(c, h, m, w, l, next);
}

WR(BOOL) w98_GetWindowSubclass(HWND h, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR* data)
{
    SubChain* c = chain_of(h);
    if (c) for (auto& e : c->list) if (e.proc == proc && e.id == id) { if (data) *data = e.data; return TRUE; }
    if (data) *data = 0;
    return FALSE;
}

// ---------------------------------------------------------------- 5.3 C library functions the Windows 98 msvcrt lacks
extern "C" {
static FILE* __cdecl w98__wfopen(const wchar_t* name, const wchar_t* mode) { return fopen(A(name).c_str(), A(mode).c_str()); }
static int __cdecl w98_vswprintf_s(wchar_t* buf, size_t size, const wchar_t* fmt, va_list args)
{
    if (!buf || size == 0) return -1;
    // the 9x programs' C runtime is CRTDLL.DLL (1993), whose formatter is not known to read 64-bit sizes ("%llu",
    // used for byte counts in sonivox_panel.cpp); a format with "ll" or "I64" goes to mingw-w64's own formatter, which does,
    // and the rest stays with the C runtime's (its "%s" means a wide string, as the callers expect).
    if (wcsstr(fmt, L"ll") || wcsstr(fmt, L"I64")) {
        const int m = __mingw_vsnwprintf(buf, size, fmt, args);
        if (m < 0 || static_cast<size_t>(m) >= size) { buf[size - 1] = 0; return -1; }
        return m;
    }
    int n = _vsnwprintf(buf, size, fmt, args);
    if (n < 0 || static_cast<size_t>(n) >= size) { buf[size - 1] = 0; return -1; }
    return n;
}
static int __cdecl w98_wcsncpy_s(wchar_t* dst, size_t size, const wchar_t* src, size_t count)
{
    if (!dst || size == 0) return 22;   // EINVAL
    if (!src) { dst[0] = 0; return 22; }
    size_t n = 0;
    while (n < count && src[n] && n + 1 < size) { dst[n] = src[n]; ++n; }
    dst[n] = 0;
    return (n < count && src[n] && count != static_cast<size_t>(-1)) ? 80 : 0;   // STRUNCATE when cut short
}
// 11-22: Windows 98 SE's msvcrt.dll (6.00.8397) has no _wtof (it came with msvcrt 7); main.cpp's
// --display-budget-pct uses it. wcstod is in the 98 msvcrt and gives the same number (_wtof is wcstod without the end pointer).
static double __cdecl w98__wtof(const wchar_t* text) { return text ? wcstod(text, nullptr) : 0.0; }
}

// 11-22: PrintWindow is Windows XP and later (absent from 98 SE's user32); main_window.cpp's menu picture for the
// self-test uses it. Called when the system has it; otherwise the window is asked to draw itself into the picture (WM_PRINT).
WR(BOOL) w98_PrintWindow(HWND h, HDC dc, UINT flags)
{
    typedef BOOL(WINAPI * Fn)(HWND, HDC, UINT);
    static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleA("user32.dll"), "PrintWindow"));
    if (fn) return fn(h, dc, flags);
    if (!h || !dc) return FALSE;
    SendMessageA(h, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CHECKVISIBLE | PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
    return TRUE;
}

// ---------------------------------------------------------------- the import slots
#define W98_SLOT(name, bytes) extern "C" { void* w98_slot_##name __asm__("__imp__" #name "@" #bytes) = reinterpret_cast<void*>(&w98_##name); }
#define W98_SLOT_C(name) extern "C" { void* w98_slot_##name __asm__("__imp__" #name) = reinterpret_cast<void*>(&w98_##name); }
W98_SLOT(CreateDirectoryW, 8) W98_SLOT(DeleteFileW, 4) W98_SLOT(MoveFileExW, 12) W98_SLOT(GetEnvironmentVariableW, 12)
W98_SLOT(GetLocaleInfoW, 16) W98_SLOT(LoadLibraryExW, 12) W98_SLOT(CreateProcessW, 40) W98_SLOT(GetCommandLineW, 0)
W98_SLOT(lstrcmpW, 8) W98_SLOT(lstrcmpiW, 8) W98_SLOT(CommandLineToArgvW, 8) W98_SLOT(DragQueryFileW, 16)
W98_SLOT(SHGetFolderPathW, 20) W98_SLOT(ShellExecuteW, 24) W98_SLOT(midiInGetDevCapsW, 12) W98_SLOT(midiInGetErrorTextW, 12)
W98_SLOT(RegisterClassW, 4) W98_SLOT(RegisterClassExW, 4) W98_SLOT(GetClassInfoExW, 12) W98_SLOT(CreateWindowExW, 48)
W98_SLOT(FindWindowW, 8) W98_SLOT(GetClassNameW, 12) W98_SLOT(RegisterWindowMessageW, 4) W98_SLOT(DefWindowProcW, 16)
W98_SLOT(CallWindowProcW, 20) W98_SLOT(GetMessageW, 16) W98_SLOT(PeekMessageW, 20) W98_SLOT(DispatchMessageW, 4)
W98_SLOT(IsDialogMessageW, 8) W98_SLOT(PostMessageW, 16) W98_SLOT(GetWindowLongW, 8) W98_SLOT(SetWindowLongW, 12)
W98_SLOT(SetPropW, 12) W98_SLOT(GetPropW, 8) W98_SLOT(RemovePropW, 8) W98_SLOT(SetWindowsHookExW, 16)
W98_SLOT(LoadCursorW, 8) W98_SLOT(LoadIconW, 8) W98_SLOT(LoadImageW, 24) W98_SLOT(SetWindowTextW, 8) W98_SLOT(GetWindowTextW, 12)
W98_SLOT(GetWindowTextLengthW, 4) W98_SLOT(SystemParametersInfoW, 16) W98_SLOT(GetMonitorInfoW, 8) W98_SLOT(DrawTextW, 20)
W98_SLOT(CreateFontIndirectW, 4) W98_SLOT(GetObjectW, 12) W98_SLOT(GetTextMetricsW, 8) W98_SLOT(EnumFontFamiliesExW, 20) W98_SLOT(GetTextFaceW, 12)
W98_SLOT(AppendMenuW, 16) W98_SLOT(GetMenuStringW, 20) W98_SLOT(GetOpenFileNameW, 4) W98_SLOT(GetSaveFileNameW, 4)
W98_SLOT(SendMessageW, 16) W98_SLOT(SetWindowSubclass, 16) W98_SLOT(RemoveWindowSubclass, 12) W98_SLOT(DefSubclassProc, 16)
W98_SLOT(GetWindowSubclass, 16) W98_SLOT(PrintWindow, 12)
W98_SLOT(InsertMenuW, 20) W98_SLOT(ModifyMenuW, 20) W98_SLOT(SetMenuItemInfoW, 16) W98_SLOT(GetMenuItemInfoW, 16)
W98_SLOT(FindWindowExW, 16) W98_SLOT(GetClassLongW, 8) W98_SLOT(GetTextExtentPoint32W, 16) W98_SLOT(MessageBoxW, 16)
// w98_wapi.h (port A) already has a cdecl w98_GetModuleHandleExW of its own; the stdcall slot target here has another name.
extern "C" { void* w98_slot_GetModuleHandleExW __asm__("__imp__GetModuleHandleExW@12") = reinterpret_cast<void*>(&w98_GetModuleHandleExW_ui); }
W98_SLOT_C(_wfopen) W98_SLOT_C(vswprintf_s) W98_SLOT_C(wcsncpy_s) W98_SLOT_C(_wtof)
// Direct-call stubs: comctl32's subclass functions and msvcrt's vswprintf_s are declared without dllimport, so callers
// reach them through a jump stub; the import library's stub member would also bring its own import slot (a duplicate).
// Defining the stub here keeps that member out.
#define W98_JUMP(sym, slot) __asm__(".text\n.globl " sym "\n" sym ":\n\tjmp *" slot "\n");
W98_JUMP("_SetWindowSubclass@16", "__imp__SetWindowSubclass@16")
W98_JUMP("_RemoveWindowSubclass@12", "__imp__RemoveWindowSubclass@12")
W98_JUMP("_DefSubclassProc@16", "__imp__DefSubclassProc@16")
W98_JUMP("_GetWindowSubclass@16", "__imp__GetWindowSubclass@16")
W98_JUMP("_vswprintf_s", "__imp__vswprintf_s")
