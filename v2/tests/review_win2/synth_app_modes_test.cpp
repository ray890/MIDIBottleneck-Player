// the Synth app itself: its EVENT BUFFER rows after the mode is really switched, and pictures of the whole page from top to
// bottom in both modes. Nothing is saved (--no-save), no soundfont is loaded, so nothing sounds. Run it on the hidden desktop.
//   synth_app_modes_test <MIDIBottleneckSynth.exe> <a folder with bass.dll and bassmidi.dll, or without> <an existing folder for the pictures>
//   exit 0 = pass, 1 = fail, 2 = could not run
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

namespace {
int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what) { ++g_checks; if (!ok) ++g_failed; std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); std::fflush(stdout); }
std::wstring item(HWND c, int i)
{
    const LRESULT n = SendMessageW(c, CB_GETLBTEXTLEN, static_cast<WPARAM>(i), 0);
    if (n <= 0 || n > 400) return std::wstring();
    std::vector<wchar_t> t(static_cast<size_t>(n) + 1, L'\0');
    SendMessageW(c, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(t.data()));
    return t.data();
}
struct Look { int kind; HWND found; int count; };
BOOL CALLBACK look(HWND h, LPARAM l)   // 0 the mode, 1 "When full", 2 "Take events", 3 "Timing", 4 the scrolled part
{
    Look& k = *reinterpret_cast<Look*>(l);
    wchar_t cls[32] = {};
    GetClassNameW(h, cls, 32);
    bool hit = false;
    if (k.kind == 4) hit = lstrcmpW(cls, L"MidiBnSynthView") == 0;
    else if (lstrcmpiW(cls, L"ComboBox") == 0 && IsWindowVisible(h)) {
        const LRESULT n = SendMessageW(h, CB_GETCOUNT, 0, 0);
        hit = k.kind == 0 ? n == 2 && item(h, 0).find(L"Sonivox (") == 0 : k.kind == 1 ? (n == 5 || n == 6) && item(h, 1).find(L"oldest") != std::wstring::npos
            : k.kind == 2 ? n == 3 && item(h, 2).find(L", every") != std::wstring::npos : n == 2 && item(h, 1).find(L"Bursts") == 0;
    }
    if (hit) { k.found = h; ++k.count; }
    return TRUE;
}
HWND find(HWND w, int kind) { Look k = { kind, nullptr, 0 }; EnumChildWindows(w, look, reinterpret_cast<LPARAM>(&k)); if (k.count > 1) std::printf("     (%d windows of kind %d)\n", k.count, kind); return k.found; }
int chosen(HWND w, int kind) { const HWND c = find(w, kind); return c ? static_cast<int>(SendMessageW(c, CB_GETCURSEL, 0, 0)) : -9; }
bool choose(HWND w, int kind, int i)   // as a choice made with the keyboard on the closed list: no list opens
{
    const HWND c = find(w, kind);
    if (!c) return false;
    SendMessageW(c, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
    SendMessageW(GetParent(c), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(c), CBN_SELCHANGE), reinterpret_cast<LPARAM>(c));
    Sleep(1200);
    return true;
}
bool picture(HWND w, const std::wstring& file)
{
    RECT r;
    GetWindowRect(w, &r);
    const int cx = r.right - r.left, cy = r.bottom - r.top;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = cx; bi.bmiHeader.biHeight = cy; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC s = GetDC(nullptr), m = CreateCompatibleDC(s);
    HBITMAP b = CreateDIBSection(s, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) return false;
    HGDIOBJ old = SelectObject(m, b);
    const bool got = PrintWindow(w, m, 0) != 0;
    GdiFlush();
    BITMAPFILEHEADER fh = {};
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bi.bmiHeader; fh.bfSize = fh.bfOffBits + static_cast<DWORD>(cx * cy * 4);
    FILE* f = nullptr;
    if (got) _wfopen_s(&f, file.c_str(), L"wb");
    if (f) { fwrite(&fh, sizeof fh, 1, f); fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f); fwrite(bits, 4, static_cast<size_t>(cx) * cy, f); fclose(f); }
    SelectObject(m, old); DeleteObject(b); DeleteDC(m); ReleaseDC(nullptr, s);
    return f != nullptr;
}
int pages(HWND w, const std::wstring& base)
{
    const HWND v = find(w, 4);
    if (!v) { std::printf("     no scrolled part: the page fits\n"); return picture(w, base + L"-1.bmp") ? 1 : 0; }
    SendMessageW(v, WM_VSCROLL, SB_TOP, 0);
    int n = 0, before = -1;
    for (; n < 9;) {
        const int at = GetScrollPos(v, SB_VERT);
        if (at == before) break;
        before = at;
        if (!picture(w, base + L"-" + std::to_wstring(++n) + L".bmp")) return 0;
        SendMessageW(v, WM_VSCROLL, SB_PAGEDOWN, 0);
        Sleep(200);
    }
    SendMessageW(v, WM_VSCROLL, SB_TOP, 0);
    return n;
}
// (the figures' names are lines the page draws itself: whether they are whole is seen in the pictures only)
struct Pick { DWORD pid; HWND found; };
BOOL CALLBACK of_process(HWND h, LPARAM l)
{
    Pick& p = *reinterpret_cast<Pick*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    if (pid != p.pid || lstrcmpW(cls, L"MidiBnSynthForm") != 0 || !IsWindowVisible(h)) return TRUE;
    p.found = h;
    return FALSE;
}
bool title_has(HWND w, const wchar_t* word) { wchar_t t[200] = {}; SendMessageW(w, WM_GETTEXT, 200, reinterpret_cast<LPARAM>(t)); return std::wstring(t).find(word) != std::wstring::npos; }
bool rows(HWND w, int full, int take, int timing)
{
    const int a = chosen(w, 1), b = chosen(w, 2), c = chosen(w, 3);
    if (a != full || b != take || c != timing) std::printf("     shown %d %d %d, wanted %d %d %d\n", a, b, c, full, take, timing);
    return a == full && b == take && c == timing;
}
int run(HWND w, const std::wstring& folder)
{
    if (!title_has(w, L"Sonivox") || !find(w, 0) || !find(w, 1) || !find(w, 2) || !find(w, 3)) { std::printf("ERROR: not in Sonivox mode, or a list is missing\n"); return 2; }
    choose(w, 1, 4); choose(w, 2, 2); choose(w, 3, 1);
    check(rows(w, 4, 2, 1), "Sonivox mode: the three rows take a choice");
    const int n = pages(w, folder + L"\\modes-sonivox");
    choose(w, 0, 1);
    if (!title_has(w, L"BASSMIDI")) { std::printf("ERROR: the mode did not switch\n"); return 2; }
    check(rows(w, 4, 2, 1), "after the switch to BASSMIDI mode the rows show the same settings");
    Sleep(4000);
    check(rows(w, 4, 2, 1), "and four seconds later");
    choose(w, 0, 0);
    check(rows(w, 4, 2, 1), "back in Sonivox mode without a change there: still the same settings");
    choose(w, 0, 1);
    choose(w, 1, 1); choose(w, 2, 0); choose(w, 3, 0);
    check(rows(w, 1, 0, 0), "BASSMIDI mode: the rows take a choice");
    const int k = pages(w, folder + L"\\modes-bassmidi");
    choose(w, 0, 0);
    if (!title_has(w, L"Sonivox")) { std::printf("ERROR: the mode did not switch back\n"); return 2; }
    check(rows(w, 1, 0, 0), "back in Sonivox mode the rows show what was chosen there");
    choose(w, 0, 1); choose(w, 0, 0);
    check(rows(w, 1, 0, 0), "two more switches change nothing");
    std::printf("     pictures: %d and %d\n", n, k);
    return n && k ? 0 : 2;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(argv[2]) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(argv[3]) == INVALID_FILE_ATTRIBUTES) {
        std::printf("ERROR: synth_app_modes_test <Synth app> <folder with BASS> <folder for the pictures>\n");
        return 2;
    }
    std::wstring line = L"\"" + std::wstring(argv[1]) + L"\" --mode sonivox --no-save --stay-in-back --exit-after-ms 70000 --bass-folder \"" + argv[2] + L"\"";
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(argv[1], &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { std::printf("ERROR: the Synth app did not start\n"); return 2; }
    Pick p = { pi.dwProcessId, nullptr };
    for (int i = 0; i < 100 && !p.found; ++i) { Sleep(100); EnumWindows(of_process, reinterpret_cast<LPARAM>(&p)); }
    int rc = 2;
    if (p.found) { Sleep(1500); rc = run(p.found, argv[3]); PostMessageW(p.found, WM_CLOSE, 0, 0); }
    else std::printf("ERROR: the Synth app shows no window\n");
    if (WaitForSingleObject(pi.hProcess, 8000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 3);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return rc ? rc : g_failed ? 1 : 0;
}
