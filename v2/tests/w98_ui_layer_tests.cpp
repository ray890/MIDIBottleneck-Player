// the Windows 95/98 window layer (platform/win9x/w98_wapi_ui.cpp) on a modern PC, with the two parts of an old
// Windows it depends on played by stand-ins:
//  * WideCharToMultiByte as Windows 98 SE's behaves (vm9x/CRASH9X.md): given length -1 it also reads the text
//    up to the size of the output buffer, past the end mark. The text under test ends right before a page that cannot be read,
//    so the extra read stops the test program as it stopped the player;
//  * a tab control, a progress bar and an up-down control that do not know the messages added after the first Windows 95 control
//    library (TCM_INSERTITEMW, PBM_SETRANGE32, UDM_SETRANGE32, UDM_SETPOS32): they are answered 0 and do nothing.
// The layer file itself is compiled in, unchanged. It needs the 32-bit GCC of the 9x builds, so it is built by run-ui-layer-test.sh
// (tools/win9x), not by CMake. Windows are children of a message-only window: nothing is ever shown.
// Exit code: 0 all pass, 1 a check failed, 2 the test could not run.
#include "../platform/win9x/w98_wapi_ui.cpp"

extern "C" void w98_note_escaped_exception(const char*, unsigned) {}

namespace {

int g_failed = 0;
void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
    if (!ok) ++g_failed;
}

typedef int(WINAPI* ConvertFn)(UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
volatile wchar_t g_sink;
bool g_japan = false;   // the PC's own code page answers as a Japanese one (932), where a character's second byte can be "\"
int WINAPI convert_like_98(UINT cp, DWORD flags, LPCWSTR w, int n, LPSTR out, int size, LPCSTR def, LPBOOL used)
{
    static ConvertFn real = reinterpret_cast<ConvertFn>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "WideCharToMultiByte"));
    if (n == -1) for (int i = 0; i < size; ++i) g_sink = w[i];
    return real(cp == CP_ACP && g_japan ? 932 : cp, flags, w, n, out, size, def, used);
}
typedef int(WINAPI* WidenFn)(UINT, DWORD, LPCSTR, int, LPWSTR, int);
int WINAPI widen_as_told(UINT cp, DWORD flags, LPCSTR a, int n, LPWSTR out, int size)
{
    static WidenFn real = reinterpret_cast<WidenFn>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "MultiByteToWideChar"));
    return real(cp == CP_ACP && g_japan ? 932 : cp, flags, a, n, out, size);
}
// The Open box: notes the folder it was asked to start in and "picks" C:\songs\<hyou>.mid, whose name is the bytes 95 5C.
const char kPicked[] = "C:\\songs\\\x95\x5C.mid";
std::string g_started_in;
int g_boxes = 0;
BOOL WINAPI open_box(LPOPENFILENAMEA o)
{
    ++g_boxes;
    g_started_in = o->lpstrInitialDir ? o->lpstrInitialDir : "(no folder)";
    if (o->nMaxFile < sizeof kPicked) return FALSE;
    memcpy(o->lpstrFile, kPicked, sizeof kPicked);
    return TRUE;
}
DWORD WINAPI only_songs_is_there(LPCSTR path)
{
    if (strstr(path, "midibn-layer-")) { WIN32_FILE_ATTRIBUTE_DATA d; return GetFileAttributesExA(path, GetFileExInfoStandard, &d) ? d.dwFileAttributes : INVALID_FILE_ATTRIBUTES; }   // the "files" part

    if (lstrcmpA(path, "C:\\songs") == 0) return FILE_ATTRIBUTE_DIRECTORY;
    SetLastError(ERROR_PATH_NOT_FOUND);
    return INVALID_FILE_ATTRIBUTES;
}

wchar_t* g_cell = nullptr;   // the row text, its end mark in the last readable place

LRESULT CALLBACK list_owner(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_NOTIFY && reinterpret_cast<NMHDR*>(l)->code == LVN_GETDISPINFOW) {
        reinterpret_cast<NMLVDISPINFOW*>(l)->item.pszText = g_cell;   // as LaneGrid::handle_notify does: its own string
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

LONG WINAPI stopped(EXCEPTION_POINTERS* e)
{
    std::printf("FAIL the program was stopped: exception %08lX (a read past the end of the row's text)\n", e->ExceptionRecord->ExceptionCode);
    std::fflush(stdout);
    ExitProcess(1);
    return EXCEPTION_EXECUTE_HANDLER;
}

WNDPROC g_real_proc = nullptr;
LRESULT CALLBACK first_library(HWND h, UINT m, WPARAM w, LPARAM l)
{
    char cls[32] = {};
    GetClassNameA(h, cls, sizeof cls);
    if (lstrcmpiA(cls, WC_TABCONTROLA) == 0 && m == TCM_INSERTITEMW) return 0;
    if (lstrcmpiA(cls, PROGRESS_CLASSA) == 0 && m == PBM_SETRANGE32) return 0;
    if (lstrcmpiA(cls, UPDOWN_CLASSA) == 0 && (m == UDM_SETRANGE32 || m == UDM_SETPOS32)) return 0;
    return CallWindowProcA(g_real_proc, h, m, w, l);
}

HWND old_control(HWND parent, const wchar_t* cls)
{
    HWND h = CreateWindowExW(0, cls, L"", WS_CHILD, 0, 0, 100, 30, parent, nullptr, GetModuleHandleA(nullptr), nullptr);
    if (h) g_real_proc = reinterpret_cast<WNDPROC>(SetWindowLongA(h, GWL_WNDPROC, reinterpret_cast<LONG>(first_library)));
    return h;
}

} // namespace

// The layer's own calls go through this import symbol, so they all reach the stand-in.
extern "C" void* const test_convert_slot __asm__("__imp__WideCharToMultiByte@32") = reinterpret_cast<void*>(&convert_like_98);
extern "C" void* const test_widen_slot __asm__("__imp__MultiByteToWideChar@24") = reinterpret_cast<void*>(&widen_as_told);
extern "C" void* const test_open_slot __asm__("__imp__GetOpenFileNameA@4") = reinterpret_cast<void*>(&open_box);
extern "C" void* const test_there_slot __asm__("__imp__GetFileAttributesA@4") = reinterpret_cast<void*>(&only_songs_is_there);

int main(int argc, char** argv)
{
    // "list", "controls", "names" or "files" runs one part (the list part may stop the program); nothing = all, controls first.
    const std::string part = argc > 1 ? argv[1] : "all";
    if (part != "all" && part != "list" && part != "controls" && part != "names" && part != "files") { std::printf("ERROR unknown part %s\n", argv[1]); return 2; }
    InitCommonControls();
    WNDCLASSW c = {};
    c.lpfnWndProc = list_owner; c.hInstance = GetModuleHandleA(nullptr); c.lpszClassName = L"MidibnLayerTest";
    if (!RegisterClassW(&c)) { std::printf("ERROR the class could not be registered\n"); return 2; }
    HWND owner = CreateWindowExW(0, L"MidibnLayerTest", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, c.hInstance, nullptr);
    if (!owner) { std::printf("ERROR the owner window could not be made\n"); return 2; }

    if (part == "all" || part == "files") {   // the settings file's last step: the new file takes the old one's place
        char dir[MAX_PATH] = {};
        GetTempPathA(sizeof dir, dir);
        const std::string base = std::string(dir) + "midibn-layer-" + std::to_string(GetCurrentProcessId());
        const std::string from = base + ".tmp", to = base + ".json", aside = to + ".old";
        const auto wide = [](const std::string& s) { return std::wstring(s.begin(), s.end()); };
        const auto write = [](const std::string& f, const char* text) { FILE* h = std::fopen(f.c_str(), "wb"); if (h) { std::fputs(text, h); std::fclose(h); } };
        const auto read = [](const std::string& f) { char b[32] = {}; FILE* h = std::fopen(f.c_str(), "rb"); if (!h) return std::string("(gone)"); std::fread(b, 1, 31, h); std::fclose(h); return std::string(b); };
        const auto move = [&] { return MoveFileExW(wide(from).c_str(), wide(to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE; };
        write(from, "first");
        check(move() && read(to) == "first" && read(from) == "(gone)", "a first save makes the file");
        write(from, "second");
        check(move() && read(to) == "second" && read(from) == "(gone)" && read(aside) == "(gone)", "a later save takes the old file's place and leaves nothing behind");
        write(from, "third");
        HANDLE held = CreateFileA(from.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);   // as a virus checker does
        check(held != INVALID_HANDLE_VALUE && !move() && GetLastError() == ERROR_SHARING_VIOLATION, "a new file another program holds: the save says it failed");
        check(read(to) == "second" && read(aside) == "(gone)", "a failed save leaves the old settings");
        CloseHandle(held);
        check(move() && read(to) == "third", "the next try works");
        check(!move() && read(to) == "third", "no new file: the old one stays");
        write(from, "fourth"); write(aside, "left by a power cut");
        check(move() && read(to) == "fourth" && read(aside) == "(gone)", "a file left by an interrupted save is no obstacle");
        write(from, "fifth"); SetFileAttributesA(to.c_str(), FILE_ATTRIBUTE_READONLY);
        check(!move() && read(to) == "fourth" && read(aside) == "(gone)", "a write-protected file is not replaced");
        SetFileAttributesA(to.c_str(), FILE_ATTRIBUTE_NORMAL);
        held = CreateFileA(to.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        check(!move() && read(from) == "fifth" && read(to) == "fourth", "an old file another program reads is not replaced, and the new one is kept");
        CloseHandle(held);
        DeleteFileA(from.c_str()); DeleteFileA(to.c_str()); DeleteFileA(aside.c_str());
    }
    if (part == "all" || part == "controls") {
        HWND tab = old_control(owner, WC_TABCONTROLW);
        if (!tab) { std::printf("ERROR no tab control\n"); return 2; }
        const wchar_t* names[3] = { L"Sound", L"Effects", L"Statistics" };
        for (int i = 0; i < 3; ++i) {
            TCITEMW it = {};
            it.mask = TCIF_TEXT; it.pszText = const_cast<wchar_t*>(names[i]);
            SendMessageW(tab, TCM_INSERTITEMW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&it));
        }
        check(SendMessageA(tab, TCM_GETITEMCOUNT, 0, 0) == 3, "the tab control has its 3 tabs");
        char text[40] = {};
        TCITEMA got = {};
        got.mask = TCIF_TEXT; got.pszText = text; got.cchTextMax = sizeof text;
        SendMessageA(tab, TCM_GETITEMA, 2, reinterpret_cast<LPARAM>(&got));
        check(lstrcmpA(text, "Statistics") == 0, "the third tab reads Statistics");

        HWND bar = old_control(owner, PROGRESS_CLASSW);
        if (!bar) { std::printf("ERROR no progress bar\n"); return 2; }
        SendMessageW(bar, PBM_SETRANGE32, 0, 1000);
        SendMessageW(bar, PBM_SETPOS, 250, 0);
        check(SendMessageA(bar, PBM_GETPOS, 0, 0) == 250, "the loading bar stands at 250 of 1000, not at its end");

        HWND spin = old_control(owner, UPDOWN_CLASSW);
        if (!spin) { std::printf("ERROR no up-down control\n"); return 2; }
        SendMessageW(spin, UDM_SETRANGE32, 1, 16);
        check(static_cast<DWORD>(SendMessageA(spin, UDM_GETRANGE, 0, 0)) == static_cast<DWORD>(MAKELONG(16, 1)), "the up-down control runs from 1 to 16");
        SendMessageW(spin, UDM_SETPOS32, 0, 7);
        check(LOWORD(SendMessageA(spin, UDM_GETPOS, 0, 0)) == 7, "the up-down control stands at 7");

        // Values the older messages cannot carry stay with the newer message (the control here is a modern one).
        HWND modern = CreateWindowExW(0, UPDOWN_CLASSW, L"", WS_CHILD, 0, 0, 20, 20, owner, nullptr, c.hInstance, nullptr);
        SendMessageW(modern, UDM_SETRANGE32, 0, 65535);
        SendMessageW(modern, UDM_SETPOS32, 0, 40000);
        check(SendMessageA(modern, UDM_GETPOS32, 0, 0) == 40000, "a position above 32,767 is kept as it is");
        // The numbers are shared with other controls' messages: another kind of window gets the message unchanged.
        HWND edit = CreateWindowExW(0, L"EDIT", L"abc", WS_CHILD, 0, 0, 50, 20, owner, nullptr, c.hInstance, nullptr);
        SendMessageW(edit, UDM_SETPOS32, 0, 9);
        char kept[8] = {};
        GetWindowTextA(edit, kept, sizeof kept);
        check(lstrcmpA(kept, "abc") == 0, "a control of another kind is left alone");
    }

    if (part == "all" || part == "names") {   //
        g_japan = true;
        wchar_t file[300] = L"";
        OPENFILENAMEW o = {};
        o.lStructSize = sizeof o; o.lpstrFile = file; o.nMaxFile = 300; o.Flags = OFN_NOCHANGEDIR;
        const BOOL first = GetOpenFileNameW(&o);
        check(first && lstrcmpW(file, L"C:\\songs\\\x8868.mid") == 0, "a Japanese file name picked in the Open box arrives whole");
        file[0] = 0;
        GetOpenFileNameW(&o);
        if (g_boxes != 2) { std::printf("ERROR the made-up Open box was asked %d times, not 2\n", g_boxes); return 2; }
        check(g_started_in == "C:\\songs", "the next Open box starts in the folder of that file");
        g_japan = false;

        HWND tips = CreateWindowExW(0, TOOLTIPS_CLASSW, L"", WS_POPUP, 0, 0, 10, 10, owner, nullptr, c.hInstance, nullptr);
        if (!tips) { std::printf("ERROR no tooltip window\n"); return 2; }
        // Every font here has the bullet, so the layer's note "shown as - , given as a bullet" is made by the test.
        const wchar_t given[] = L"Tempo \x2022 120";
        const std::string standIn = "Tempo - 120";
        remember_real(tips, true, &standIn, given);
        TOOLINFOW t = {};
        t.cbSize = TTTOOLINFOW_V1_SIZE; t.hwnd = owner; t.uId = 7; t.lpszText = const_cast<wchar_t*>(L"Tempo - 120");
        if (!SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&t))) { std::printf("ERROR the tooltip was not taken\n"); return 2; }
        char shown[100] = {};
        TOOLINFOA ta = {};
        ta.cbSize = TTTOOLINFOA_V1_SIZE; ta.hwnd = owner; ta.uId = 7; ta.lpszText = shown;
        SendMessageA(tips, TTM_GETTOOLINFOA, 0, reinterpret_cast<LPARAM>(&ta));
        if (standIn != shown) { std::printf("ERROR the tooltip shows \"%s\"\n", shown); return 2; }
        wchar_t back[100] = L"";
        t.lpszText = back;
        SendMessageW(tips, TTM_GETTOOLINFOW, 0, reinterpret_cast<LPARAM>(&t));
        check(lstrcmpW(back, given) == 0, "a tooltip's text read back is the one the program gave");
    }

    if (part == "all" || part == "list") {
        SetUnhandledExceptionFilter(stopped);
        char* pages = static_cast<char*>(VirtualAlloc(nullptr, 8192, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        DWORD old = 0;
        if (!pages || !VirtualProtect(pages + 4096, 4096, PAGE_NOACCESS, &old)) { std::printf("ERROR no guarded page\n"); return 2; }
        const wchar_t cell[] = L"Lead guitar";
        g_cell = reinterpret_cast<wchar_t*>(pages + 4096) - sizeof cell / sizeof cell[0];
        memcpy(g_cell, cell, sizeof cell);
        const auto ask = [&](char* out, int size) {
            NMLVDISPINFOA a = {};
            a.hdr.hwndFrom = owner; a.hdr.code = LVN_GETDISPINFOA;
            a.item.mask = LVIF_TEXT; a.item.pszText = out; a.item.cchTextMax = size;
            SendMessageA(owner, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&a));
        };
        char big[260] = {}, small[5] = { 'x', 'x', 'x', 'x', 'x' };
        ask(big, sizeof big);
        check(lstrcmpA(big, "Lead guitar") == 0, "a row's text reaches the list, no read past its end");
        ask(small, sizeof small);
        check(lstrcmpA(small, "Lead") == 0, "a text longer than the list's buffer is cut short with an end mark");
    }
    std::printf("%s (%d failed)\n", g_failed ? "FAIL" : "PASS", g_failed);
    return g_failed ? 1 : 0;
}
