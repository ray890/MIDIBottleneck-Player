// the Open and Save boxes of the channel presets, and Open for the synths' files, with a path of over 1,040 characters.
// The test makes its own folders and one small file under the folder it is given, and takes them away again. Run it on the hidden desktop.
//   file_box_test <an empty or new folder> [short]        exit 0 = pass, 1 = fail, 2 = could not run        short: a short path (must pass everywhere)
#include REVIEW_CHANNELS
#include "synth_page.h"
#include <cstdio>
#include <string>
#include <vector>

namespace {
int g_checks = 0, g_failed = 0;
bool g_error = false;
struct Answer { std::wstring path; std::wstring said; bool seen = false; volatile bool over = false; };
BOOL CALLBACK find_box(HWND h, LPARAM p)
{
    DWORD pid = 0;
    wchar_t cls[32] = {};
    GetWindowThreadProcessId(h, &pid);
    GetClassNameW(h, cls, 32);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && std::wcscmp(cls, L"#32770") == 0) reinterpret_cast<std::vector<HWND>*>(p)->push_back(h);
    return TRUE;
}
BOOL CALLBACK texts(HWND h, LPARAM p)
{
    wchar_t t[4000] = {};
    SendMessageTimeoutW(h, WM_GETTEXT, 3999, reinterpret_cast<LPARAM>(t), SMTO_ABORTIFHUNG, 1000, nullptr);
    if (t[0]) { std::wstring s = t; if (s.size() > 160) s.resize(160); *reinterpret_cast<std::wstring*>(p) += s + L" | "; }
    return TRUE;
}
// types the path into the box and presses its button by message (no key, no mouse); a second box is a refusal: its words are kept
DWORD WINAPI answer(void* p)
{
    Answer& a = *static_cast<Answer*>(p);
    HWND box = nullptr;
    for (int i = 0; i < 300 && !a.over; i++) {
        Sleep(100);
        std::vector<HWND> v;
        EnumWindows(find_box, reinterpret_cast<LPARAM>(&v));
        if (!box) {
            if (v.empty()) continue;
            HWND name = GetDlgItem(v[0], 0x47C);           // the file name: Open's box (cmb13)
            if (!name) {                                     // Save's box: the edit field inside its own combo box
                struct F { static BOOL CALLBACK one(HWND h, LPARAM q) { wchar_t c[32] = {}; GetClassNameW(h, c, 32); if (!std::wcscmp(c, L"Edit") && GetDlgCtrlID(h) == 1001) { *reinterpret_cast<HWND*>(q) = h; return FALSE; } return TRUE; } };
                EnumChildWindows(v[0], F::one, reinterpret_cast<LPARAM>(&name));
            }
            if (!name) continue;
            Sleep(700);
            box = v[0];
            a.seen = true;
            SendMessageW(name, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(a.path.c_str()));
            PostMessageW(box, WM_COMMAND, IDOK, reinterpret_cast<LPARAM>(GetDlgItem(box, IDOK)));
            i = 200;                                         // ten more seconds
            continue;
        }
        for (HWND h : v) if (h != box) {
            EnumChildWindows(h, texts, reinterpret_cast<LPARAM>(&a.said));
            PostMessageW(h, WM_CLOSE, 0, 0);
            Sleep(500);
            PostMessageW(box, WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
    }
    if (box && !a.over) { a.said = L"(the box stayed open without a word)"; PostMessageW(box, WM_COMMAND, IDCANCEL, 0); }
    return 0;
}
template <class F> void with_box(const char* what, const std::wstring& path, F open)
{
    Answer a;
    a.path = path;
    HANDLE t = CreateThread(nullptr, 0, answer, &a, 0, nullptr);
    std::wstring got = open();
    a.over = true;
    WaitForSingleObject(t, 20000);
    CloseHandle(t);
    if (!a.seen) { g_error = true; std::printf("ERROR %s: no box was seen\n", what); return; }
    // Windows puts \\\\?\\ before a very long path; the same path without it, and a place where the program can open or make a file
    bool ok = got == path || got == L"\\\\?\\" + path;
    if (ok) {
        HANDLE f = CreateFileW(got.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) ok = false; else CloseHandle(f);
    }
    ++g_checks; if (!ok) ++g_failed;
    std::printf("%s %s: %u characters given, %u came back%s\n", ok ? "ok  " : "FAIL", what, static_cast<unsigned>(path.size()), static_cast<unsigned>(got.size()), a.said.empty() ? "" : "; the box said:");
    if (!a.said.empty()) std::printf("     %ls\n", a.said.c_str());
    if (!ok && !got.empty()) std::printf("     came back: %.300ls\n", got.c_str());
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || argc > 3 || (argc == 3 && std::wcscmp(argv[2], L"short") != 0)) { std::printf("ERROR: say a folder\n"); return 2; }
    std::wstring dir = argv[1];
    for (wchar_t& c : dir) if (c == L'/') c = L'\\';
    if (dir.size() < 4 || dir[1] != L':') { std::printf("ERROR: say a whole path\n"); return 2; }
    std::vector<std::wstring> made;
    const std::wstring raw = L"\\\\?\\";
    if (CreateDirectoryW((raw + dir).c_str(), nullptr)) made.push_back(dir);
    // (names of eight letters: a longer name comes back as its short one, DDDDDD~1, and the path is then no long one any more)
    if (argc == 2) while (dir.size() < 1060) { dir += L"\\" + std::wstring(8, L'd'); if (CreateDirectoryW((raw + dir).c_str(), nullptr)) made.push_back(dir); }
    const std::wstring file = dir + L"\\rev18.txt", fresh = dir + L"\\new18.txt";
    HANDLE h = CreateFileW((raw + file).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { std::printf("ERROR: the folder cannot be made, error %lu\n", GetLastError()); return 2; }
    CloseHandle(h);
    CoInitialize(nullptr);
    with_box("a synth's file, Open", file, [&] { return midibn::win32::synth_open_file_dialog(nullptr, L"Open", L"All files\0*.*\0"); });
    with_box("channel presets, Open", file, [&] { std::wstring p; return midibn::ui::pick_file(nullptr, false, p) ? p : std::wstring(); });
    with_box("channel presets, Save", fresh, [&] { std::wstring p; return midibn::ui::pick_file(nullptr, true, p) ? p : std::wstring(); });
    DeleteFileW((raw + file).c_str());
    DeleteFileW((raw + fresh).c_str());
    for (size_t i = made.size(); i-- > 0;) RemoveDirectoryW((raw + made[i]).c_str());
    std::printf("%d checks, %d failed%s\n", g_checks, g_failed, g_error ? ", could not run all" : "");
    return g_error ? 2 : g_failed ? 1 : 0;
}
