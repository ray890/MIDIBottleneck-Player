// a song in the player's main window as a user meets it: dropped on the window, played, closed while it plays.
//   main_window_play_test <player.exe> [fail|gone|shot <folder for two pictures>]     (run it on the hidden desktop)
//   fail: one expectation is wrong on purpose (must end with 1); gone: the player is ended on purpose (must end with 2)
// Drives the real program with window messages (its own settings file, output None: no sound, no device). Rules: a dropped song's whole
// name is in the file line, also a long or a foreign one; the tempo readout follows the song, also back to a tempo it showed before;
// closing during playback ends the program normally. exit 0 = pass, 1 = fail, 2 = could not run.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace {
const int kFile = 105, kState = 113, kPlay = 127, kReadout = 137, kTrackRouting = 0x2030;   // main_window.h
int g_checks = 0, g_failed = 0;
PROCESS_INFORMATION g_player = {};
HWND g_window = nullptr;

[[noreturn]] void error(const std::string& what)
{
    std::printf("ERROR %s\n", what.c_str());
    if (g_player.hProcess) TerminateProcess(g_player.hProcess, 99);
    std::exit(2);
}
void check(bool ok, const std::string& what)
{
    if (g_player.hProcess && WaitForSingleObject(g_player.hProcess, 0) == WAIT_OBJECT_0) error("the player is gone before: " + what);
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
}
std::string utf8(const std::wstring& w)
{
    std::string s(w.size() * 3 + 1, '\0');
    s.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], static_cast<int>(s.size()), nullptr, nullptr)));
    return s;
}
BOOL CALLBACK main_window(HWND w, LPARAM)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    RECT r = {};
    if (pid == g_player.dwProcessId && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == nullptr && GetWindowRect(w, &r) && r.right - r.left > 300) { g_window = w; return FALSE; }
    return TRUE;
}
std::wstring text(int id)
{
    const HWND control = GetDlgItem(g_window, id);
    if (!control) error("control " + std::to_string(id) + " is not there");
    wchar_t t[2048] = {};
    DWORD_PTR got = 0;
    if (!SendMessageTimeoutW(control, WM_GETTEXT, 2048, reinterpret_cast<LPARAM>(t), SMTO_NORMAL, 10000, &got)) error("control " + std::to_string(id) + " gave no answer");
    return t;
}
struct Named { const wchar_t* title; HWND found; };
BOOL CALLBACK by_title(HWND w, LPARAM l)
{
    Named* n = reinterpret_cast<Named*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    wchar_t t[200] = {};
    if (pid != g_player.dwProcessId || !IsWindowVisible(w)) return TRUE;
    SendMessageTimeoutW(w, WM_GETTEXT, 200, reinterpret_cast<LPARAM>(t), SMTO_NORMAL, 5000, nullptr);
    if (!std::wcsstr(t, n->title)) return TRUE;
    n->found = w;
    return FALSE;
}
int width_of(const wchar_t* title)   // of the visible window with this title; 0: there is none
{
    Named n = { title, nullptr };
    EnumWindows(by_title, reinterpret_cast<LPARAM>(&n));
    RECT r = {};
    return n.found && GetClientRect(n.found, &r) ? r.right : 0;
}
void close_window(const wchar_t* title)
{
    Named n = { title, nullptr };
    EnumWindows(by_title, reinterpret_cast<LPARAM>(&n));
    if (n.found) SendMessageTimeoutW(n.found, WM_CLOSE, 0, 0, SMTO_NORMAL, 10000, nullptr);
}
void choose(UINT command) { if (!SendMessageTimeoutW(g_window, WM_SYSCOMMAND, command, 0, SMTO_NORMAL, 20000, nullptr)) error("a menu command got no answer"); Sleep(300); }
void press(int id) { SendMessageTimeoutW(g_window, WM_COMMAND, static_cast<WPARAM>(id), 0, SMTO_NORMAL, 10000, nullptr); }

void drop(const std::vector<std::wstring>& files)
{
    std::wstring path;   // each name with its end; the memory's own zero ends the list
    for (const std::wstring& f : files) { path += f; path += L'\0'; }
    const size_t bytes = sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GHND, bytes);
    if (!memory) error("no memory for the drop");
    DROPFILES* d = static_cast<DROPFILES*>(GlobalLock(memory));
    d->pFiles = sizeof(DROPFILES);
    d->fWide = TRUE;
    std::memcpy(reinterpret_cast<char*>(d) + sizeof(DROPFILES), path.c_str(), (path.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(memory);
    if (!PostMessageW(g_window, WM_DROPFILES, reinterpret_cast<WPARAM>(memory), 0)) error("the drop could not be sent (" + std::to_string(GetLastError()) + ")");
}

void drop(const std::wstring& path) { drop(std::vector<std::wstring>(1, path)); }

void picture(const std::wstring& path)   // the window's own drawing, as a BMP file
{
    RECT r = {};
    GetWindowRect(g_window, &r);
    BITMAPINFO info = {};
    info.bmiHeader = { sizeof(BITMAPINFOHEADER), r.right - r.left, r.bottom - r.top, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr;
    const HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) error("no memory for a picture");
    SelectObject(dc, bitmap);
    if (!PrintWindow(g_window, dc, 0)) error("the window gave no picture");
    GdiFlush();
    const DWORD size = static_cast<DWORD>(info.bmiHeader.biWidth * info.bmiHeader.biHeight * 4);
    BITMAPFILEHEADER head = { 0x4D42, static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)) + size, 0, 0, static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)) };
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f || std::fwrite(&head, sizeof head, 1, f) != 1 || std::fwrite(&info.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f) != 1 || std::fwrite(bits, 1, size, f) != size) error("a picture could not be written");
    std::fclose(f);
    DeleteDC(dc);
    DeleteObject(bitmap);
    ReleaseDC(nullptr, screen);
}

void write_song(const std::wstring& path)   // 120 BPM for 2 s, 140 BPM for 2 s, 120 BPM for 4 s
{
    std::string t;
    auto varlen = [&](unsigned v) { if (v >= 128) t += static_cast<char>(0x80 | (v >> 7)); t += static_cast<char>(v & 127); };
    auto tempo = [&](unsigned us) { t += '\0'; t += "\xFF\x51\x03"; t += static_cast<char>(us >> 16); t += static_cast<char>(us >> 8); t += static_cast<char>(us); };
    auto notes = [&](int count, unsigned ticks) { for (int i = 0; i < count; ++i) { t += '\0'; t += "\x90\x3C\x40"; varlen(ticks); t += "\x80\x3C\x40"; } };
    tempo(500000); notes(8, 240);
    tempo(428571); notes(8, 280);
    tempo(500000); notes(16, 240);
    t += '\0'; t += "\xFF\x2F"; t += '\0';
    std::string all("MThd\0\0\0\6\0\0\0\1\1\xE0MTrk", 18);
    for (int s = 24; s >= 0; s -= 8) all += static_cast<char>(t.size() >> s);
    all += t;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f || std::fwrite(all.data(), 1, all.size(), f) != all.size()) error("the test song could not be written: " + utf8(path));
    std::fclose(f);
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) error("say the player's program file");
    const std::wstring mode = argc > 2 ? argv[2] : L"";
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"mbn-play-" + std::to_wstring(GetCurrentProcessId());
    if (!CreateDirectoryW(root.c_str(), nullptr)) error("no folder for the test's files");
    const std::wstring ini = root + L"\\settings.ini";
    if (FILE* f = _wfopen(ini.c_str(), L"wb")) { std::fprintf(f, "format=1\noutput=None\nkdmapi=0\nborderless=0\n"); std::fclose(f); }
    std::wstring line = L"\"" + std::wstring(argv[1]) + L"\" --settings \"" + ini + L"\" --stay-in-back --auto-close-ms 170000";   // (with a close time, messages go to the log: no box, no sound)
    STARTUPINFOW si = { sizeof si };
    if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &g_player)) error("the player did not start");
    for (int i = 0; i < 400 && !g_window; ++i) { Sleep(25); EnumWindows(main_window, 0); }
    if (!g_window) error("the player showed no window");
    Sleep(1500);   // the list of devices comes after the window
    if (mode == L"gone") { TerminateProcess(g_player.hProcess, 5); WaitForSingleObject(g_player.hProcess, 5000); }

    std::printf("-- songs dropped on the window\n");
    const std::vector<std::wstring> names = {
        L"Rock & Roll && more.mid", L"\x6771\x65B9\x3000\x7D05\x9B54\x90F7.mid", L"\x0416\x0443\x043A \x05E9\x05DC\x05D5\x05DD.MID",
        L"\xD83C\xDFB5 e\x0301t\x00E9 \x0E40\x0E1E\x0E25\x0E07.midi", std::wstring(200, L'\x97F3') + L" end.mid", L"--open 100 % %s.mid" };
    std::vector<std::wstring> paths;
    for (const std::wstring& name : names) {
        paths.push_back(root + L"\\" + name);
        write_song(paths.back());
        drop(paths.back());
        std::wstring shown;
        for (int i = 0; i < 100 && shown.find(name) == std::wstring::npos; ++i) { Sleep(50); shown = text(kFile); }
        check(shown.find(name) != std::wstring::npos, "file line: \"" + utf8(shown).substr(0, 90) + "\"");
    }

    std::printf("-- a file that is no song, dropped after them\n");
    {
        const std::wstring bad = root + L"\\broken.mid", good = text(kFile);
        paths.push_back(bad);
        FILE* f = _wfopen(bad.c_str(), L"wb");
        if (!f) error("the broken file could not be written");
        std::fputs("this is no MIDI file", f);
        std::fclose(f);
        drop(bad);
        for (int i = 0; i < 60 && text(kFile) == good; ++i) Sleep(50);
        Sleep(500);
        check(text(kFile) == L"No file loaded" && !IsWindowEnabled(GetDlgItem(g_window, kPlay)), "no song, and Play is grey: \"" + utf8(text(kFile)).substr(0, 90) + "\"");
        drop(paths[0]);
        for (int i = 0; i < 100 && (text(kFile).find(names[0]) == std::wstring::npos || !IsWindowEnabled(GetDlgItem(g_window, kPlay))); ++i) Sleep(50);
        check(text(kFile).find(names[0]) != std::wstring::npos && IsWindowEnabled(GetDlgItem(g_window, kPlay)), "the next good song opens and can be played");
    }

    std::printf("-- what cannot be opened is said in a short line; the song stays\n");   //
    {
        const std::wstring song = text(kFile);
        auto said = [&](const std::vector<std::wstring>& files, const wchar_t* words) {
            drop(files);
            std::wstring line;
            for (int i = 0; i < 60 && line.find(words) == std::wstring::npos; ++i) { Sleep(50); line = text(kFile); }
            check(line.find(words) != std::wstring::npos && IsWindowEnabled(GetDlgItem(g_window, kPlay)), "\"" + utf8(line).substr(0, 110) + "\"");
        };
        said({ paths[0], paths[1], paths[2] }, L"one file at a time. 3 were dropped");
        said({ ini }, L"This is not a MIDI file: settings.ini");
        if (mode == L"shot" && argc > 3) {   // pictures of the line, wide and at the smallest width
            const std::wstring to = argv[3];
            RECT r = {};
            GetWindowRect(g_window, &r);
            said({ root + L"\\gone.mid" }, L"was not found");
            picture(to + L"\\wide.bmp");
            SetWindowPos(g_window, nullptr, 0, 0, 100, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            said({ paths[0], paths[1] }, L"2 were dropped");
            picture(to + L"\\narrow.bmp");
            SetWindowPos(g_window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        said({ root }, L"A folder cannot be opened");
        said({ root + L"\\gone.mid" }, L"was not found");
        for (int i = 0; i < 120 && text(kFile) != song; ++i) Sleep(100);
        check(text(kFile) == song, "the song's name comes back by itself: \"" + utf8(text(kFile)) + "\"");
        // a settings file damaged while the player runs: the next change copies it aside and says so
        const std::string damaged = "format=1\nscale_percent=many\nfuture_option=7\n";
        const std::wstring copy = root + L"\\settings (damaged copy).ini";
        FILE* f = _wfopen(ini.c_str(), L"wb");
        if (!f) error("the settings file could not be written");
        std::fputs(damaged.c_str(), f);
        std::fclose(f);
        choose(0x1FF0);
        check(text(kFile).find(L"Your settings file was damaged") == 0, "\"" + utf8(text(kFile)) + "\"");
        char read[300] = {};
        if ((f = _wfopen(copy.c_str(), L"rb")) != nullptr) { (void)!std::fread(read, 1, 299, f); std::fclose(f); }
        check(damaged == read, "the copy beside it holds the damaged file");
        std::memset(read, 0, sizeof read);
        std::string now;
        if ((f = _wfopen(ini.c_str(), L"rb")) != nullptr) { char all[4000] = {}; (void)!std::fread(all, 1, 3999, f); std::fclose(f); now = all; }
        check(now.find("future_option=7") != std::string::npos && now.find("scale_percent=150") != std::string::npos, "the new file has the change and the line this version does not know");
        DeleteFileW(copy.c_str());
        choose(0x1FD0);
    }

    std::printf("-- a song dropped on the main window while the Track routing window is open\n");   //
    {
        const std::wstring other = paths[5];
        for (int i = 0; i < 150 && text(kFile).find(names[0]) == std::wstring::npos; ++i) Sleep(100);   // the short line above goes by itself
        const std::wstring song = text(kFile);
        if (!PostMessageW(g_window, WM_SYSCOMMAND, kTrackRouting, 0)) error("Track routing could not be asked for");
        for (int i = 0; i < 100 && width_of(L"Track routing") == 0; ++i) Sleep(50);
        check(width_of(L"Track routing") > 0 && !IsWindowEnabled(g_window), "the Track routing window is open for \"" + utf8(song).substr(0, 60) + "\"");
        drop(other);
        Sleep(2000);
        check(text(kFile) == song, "the song it belongs to stays: \"" + utf8(text(kFile)).substr(0, 60) + "\"");
        close_window(L"Track routing");
        for (int i = 0; i < 100 && width_of(L"Track routing") != 0; ++i) Sleep(50);
        check(width_of(L"Track routing") == 0 && IsWindowEnabled(g_window), "the Track routing window is closed");
        const std::wstring name = names[5];
        drop(other);
        for (int i = 0; i < 100 && (text(kFile).find(name) == std::wstring::npos || !IsWindowEnabled(GetDlgItem(g_window, kPlay))); ++i) Sleep(50);
        check(text(kFile).find(name) != std::wstring::npos, "dropped again after it, the other song opens");
    }

    std::printf("-- small windows and another Application scale (100, 150, 200 %%)\n");
    const struct { const wchar_t* title; UINT command; } windows[] = { { L"MIDI In", 0x20B0 }, { L"Timer", 0x20F0 } };
    for (const auto& w : windows) {
        const std::string name = utf8(w.title);
        choose(w.command);
        const int at100 = width_of(w.title);
        check(at100 > 100, name + " window at 100 %: " + std::to_string(at100) + " wide inside");
        choose(0x1FF0);
        const int at150 = width_of(w.title);
        check(at150 >= at100 * 145 / 100 && at150 <= at100 * 155 / 100, name + " window, scale 150 % chosen while it is open: " + std::to_string(at150));
        close_window(w.title);
        check(width_of(w.title) == 0, name + " window closed");
        choose(0x2000);
        check(width_of(w.title) == 0, name + " window stays closed with another scale");
        choose(w.command);
        const int at200 = width_of(w.title);
        check(at200 >= at100 * 195 / 100 && at200 <= at100 * 205 / 100, name + " window, opened again at 200 %: " + std::to_string(at200));
        close_window(w.title);
        choose(0x1FD0);
    }

    std::printf("-- the tempo readout while the song plays (120, 140 and 120 BPM again)\n");
    press(kPlay);
    std::vector<std::string> seen;
    const DWORD start = GetTickCount();
    while (GetTickCount() - start < 6000) {   // the song is 8 s long; its last tempo begins at 4 s
        const std::string now = utf8(text(kReadout));
        if (seen.empty() || seen.back() != now) seen.push_back(now);
        Sleep(40);
    }
    std::string all;
    for (const std::string& s : seen) all += (all.empty() ? "" : " | ") + s;
    const std::wstring state = text(kState);
    check(state == L"Playing", "the song still plays (" + utf8(state) + ")");
    const char* last = mode == L"fail" ? "150 BPM" : "120 BPM";
    check(seen.size() == 3 && seen[0].compare(0, 7, "120 BPM") == 0 && seen[1].compare(0, 7, "140 BPM") == 0 && seen[2].compare(0, 7, last) == 0, "shown: " + all);

    std::printf("-- a second song dropped while the first plays\n");
    const std::wstring second = root + L"\\second.mid";
    write_song(second);
    const std::wstring playButton = text(kPlay);
    drop(second);
    for (int i = 0; i < 100 && text(kFile).find(L"second.mid") != 0; ++i) Sleep(50);
    Sleep(300);
    check(playButton == L"Pause" && text(kFile).find(L"second.mid") == 0, "the second song is shown: " + utf8(text(kFile)));
    check(text(kState) == L"Stopped" && text(kPlay) == L"Play", "it waits for Play (" + utf8(text(kState)) + ")");
    press(kPlay);
    Sleep(700);
    check(text(kState) == L"Playing" && text(kReadout).find(L"120 BPM") == 0, "Play starts it from its beginning (" + utf8(text(kState)) + ", " + utf8(text(kReadout)) + ")");

    std::printf("-- closed while it plays\n");
    PostMessageW(g_window, WM_CLOSE, 0, 0);
    DWORD code = 99;
    if (WaitForSingleObject(g_player.hProcess, 15000) != WAIT_OBJECT_0) TerminateProcess(g_player.hProcess, 99);
    WaitForSingleObject(g_player.hProcess, 5000);
    GetExitCodeProcess(g_player.hProcess, &code);
    CloseHandle(g_player.hProcess);
    g_player.hProcess = nullptr;
    check(code == 0, "the player ended normally (code " + std::to_string(code) + ")");
    for (const std::wstring& p : paths) DeleteFileW(p.c_str());
    DeleteFileW(second.c_str());
    DeleteFileW(ini.c_str());
    RemoveDirectoryW(root.c_str());
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
