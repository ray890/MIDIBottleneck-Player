// Test of the keyboard and the screen reader names in the Track routing window, in the running player.      routing_keys_test <player.exe>
// exit 0 = pass, 1 = fail, 2 = could not run.      Opens the player with a small song it writes itself into the temporary folder (settings
// are not read or saved, nothing is played): run it on the hidden desktop (run-hidden.ps1).
#include "routing_dialog.h"
#include "screen_reader_names.h"
#include <cstdio>
#include <string>

namespace {
int g_failures = 0, g_checks = 0;
void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL: %s\n", what); } }
struct Find { DWORD pid; bool dialog; HWND w; };
BOOL CALLBACK find_window(HWND w, LPARAM l)
{
    Find* f = reinterpret_cast<Find*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    const bool dialog = std::wstring(cls) == midibn::ui::kRoutingDialogClass;
    RECT r = {};
    if (pid == f->pid && IsWindowVisible(w) && dialog == f->dialog && GetWindowRect(w, &r) && r.right - r.left > 300 &&
        (dialog || GetWindow(w, GW_OWNER) == nullptr)) { f->w = w; return FALSE; }
    return TRUE;
}
HWND wait_window(DWORD pid, bool dialog, int seconds)
{
    Find f = { pid, dialog, nullptr };
    for (int i = 0; i < seconds * 40 && !f.w; ++i) { EnumWindows(find_window, reinterpret_cast<LPARAM>(&f)); if (!f.w) Sleep(25); }
    return f.w;
}
HWND focus_of(HWND w)
{
    GUITHREADINFO info = { sizeof info };
    return GetGUIThreadInfo(GetWindowThreadProcessId(w, nullptr), &info) ? info.hwndFocus : nullptr;
}
bool wait_apply(HWND dialog)
{
    for (int i = 0; i < 400; ++i) { if ((SendMessageW(dialog, midibn::ui::WM_ROUTING_STATE, 0, 0) & 3) == 2) return true; Sleep(25); }
    return false;
}
bool write_song(const std::wstring& path)
{
    const unsigned char song[] = { 'M','T','h','d',0,0,0,6,0,1,0,3,0,96,
        'M','T','r','k',0,0,0,4, 0,0xFF,0x2F,0,
        'M','T','r','k',0,0,0,12, 0,0x90,60,100, 96,0x80,60,0, 0,0xFF,0x2F,0,
        'M','T','r','k',0,0,0,12, 0,0x91,64,100, 96,0x81,64,0, 0,0xFF,0x2F,0 };
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = WriteFile(f, song, sizeof song, &n, nullptr) && n == sizeof song;
    CloseHandle(f);
    return ok;
}
}

int wmain(int argc, wchar_t** argv)
{
    using namespace midibn::ui;
    CoInitialize(nullptr);
    if (argc < 2 || GetFileAttributesW(argv[1]) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR: give the player's path\n"); return 2; }
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring song = std::wstring(temp) + L"routing_keys_test.mid";
    if (!write_song(song)) { std::printf("ERROR: the song could not be written\n"); return 2; }
    std::wstring line = std::wstring(L"\"") + argv[1] + L"\" --no-settings --stay-in-back --auto-close-ms 40000 --open \"" + song + L"\"";
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { std::printf("ERROR: the player did not start\n"); return 2; }
    const UINT kTrackRouting = 0x2030;   // MainWindow::CmdTrackRouting
    HWND main = wait_window(pi.dwProcessId, false, 10), dialog = nullptr;
    bool ran = false;
    for (int i = 0; main && i < 10 && !dialog; ++i) {   // (does nothing until the song is there)
        PostMessageW(main, WM_SYSCOMMAND, kTrackRouting, 0);
        dialog = wait_window(pi.dwProcessId, true, 1);
    }
    if (dialog && wait_apply(dialog)) {
        ran = true;
        HWND capacity = GetDlgItem(dialog, RdCapacity), choice = GetDlgItem(dialog, RdPlaysOn);
        check(focus_of(dialog) == capacity, "the window opens with the keyboard in the channel count");
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(RdMoreChoices, BN_CLICKED), 0);
        int plain = 0, narrator = 0, in_use = 0;
        for (int c = 0; c < 16; ++c) {
            HWND box = GetDlgItem(dialog, RdUsableFirst + c);
            const std::wstring want = L"Channel " + std::to_wstring(c + 1), a = msaa_name(box), b = uia_name(box);
            wchar_t shown[32] = {};
            SendMessageW(box, WM_GETTEXT, 32, reinterpret_cast<LPARAM>(shown));
            const bool used = std::wstring(shown).find(L'\x2022') != std::wstring::npos;   // the dot of a channel the plan uses
            const std::wstring full = want + (used ? L", used by this plan" : L"");
            in_use += used; plain += a == full; narrator += b == full;
            if (c < 3) std::printf("     box %d: \"%ls\" / \"%ls\"\n", c + 1, a.c_str(), b.c_str());
        }
        std::printf("     channels the plan uses: %d\n", in_use);
        check(plain == 16 && narrator == 16, "each channel box is read as \"Channel N\"");
        check(in_use > 0 && in_use < 16, "the song uses some channels and leaves others");
        const struct { int id; const wchar_t* name; } others[] = { { RdCapacity, L"Channels for instruments:" }, { RdLanes, L"Parts of the song" },
            { RdPlaysOn, L"Plays on" }, { RdPreview, L"Full plan details" }, { RdProgress, L"Calculating" } };
        for (const auto& o : others) {
            const std::wstring a = msaa_name(GetDlgItem(dialog, o.id));
            std::printf("     control %d is read as \"%ls\"\n", o.id, a.c_str());
            check(a == o.name, "the list, the choice, the details and the moving bar have their own names");
        }
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(RdMoreChoices, BN_CLICKED), 0);
        check(SendMessageW(dialog, WM_ROUTING_EDIT, 0, 1) == 1 && IsWindowVisible(choice), "the \"Plays on\" choice opens");
        check(focus_of(dialog) == choice, "it has the keyboard");
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(RdTierFirst + 2, BN_CLICKED), 0);   // a new plan and layout while it is open
        wait_apply(dialog);
        HWND focus = focus_of(dialog);
        check(!IsWindowVisible(choice), "a new plan closes the choice");
        check(focus && IsWindowVisible(focus), "the keyboard is on something that can be seen");
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(RdTierFirst, BN_CLICKED), 0);
        wait_apply(dialog);
        // a changed count: Enter takes the number and stays; Enter again applies
        DWORD_PTR done = 0;
        const DWORD me = GetCurrentThreadId(), its = GetWindowThreadProcessId(dialog, nullptr);
        AttachThreadInput(me, its, TRUE);
        SetFocus(capacity);
        AttachThreadInput(me, its, FALSE);
        check(focus_of(dialog) == capacity, "the keyboard is back in the channel count");
        SendMessageW(capacity, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"8"));
        SendMessageTimeoutW(dialog, WM_COMMAND, IDOK, 0, SMTO_NORMAL, 5000, &done);
        check(IsWindow(dialog) && !(SendMessageW(dialog, WM_ROUTING_STATE, 0, 0) & 16), "Enter after typing a new count takes the count first");
        wait_apply(dialog);
        SendMessageTimeoutW(dialog, WM_COMMAND, IDOK, 0, SMTO_NORMAL, 5000, &done);   // what Enter sends
        for (int i = 0; i < 80 && IsWindow(dialog); ++i) Sleep(25);
        check(!IsWindow(dialog), "Enter with the count unchanged applies and closes");
    }
    if (dialog && IsWindow(dialog)) { PostMessageW(dialog, WM_CLOSE, 0, 0); Sleep(500); }
    if (main) PostMessageW(main, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(pi.hProcess, 15000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 9);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    DeleteFileW(song.c_str());
    if (!ran) { std::printf("ERROR: %s\n", !main ? "the player's window was not found" : !dialog ? "the Track routing window did not open" : "no plan came"); return 2; }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
