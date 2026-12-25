// test-only sender for the idle-CPU measurement of the synth app (tools/idle-conn.ps1 style runs).
// Loads the KDMAPI bridge DLL (MBSynthBridge64.dll) by path, opens the stream, optionally sends one note-on and note-off,
// stays idle for N seconds (own time limit), terminates the stream and exits. Prints nothing but short status lines.
// usage: midibn-bridge-idle <bridge dll> [idle-seconds=90] [--note]
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

typedef BOOL (WINAPI* BoolFn)();
typedef unsigned int (WINAPI* ShortFn)(DWORD);

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: midibn-bridge-idle <bridge dll> [idle-seconds=90] [--note]\n"); return 2; }
    int idle = 90; bool note = false;
    for (int i = 2; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--note")) note = true;
        else idle = _wtoi(argv[i]);
    }
    if (idle < 0) idle = 0;
    if (idle > 3600) idle = 3600;
    HMODULE m = LoadLibraryW(argv[1]);
    if (!m) { std::fprintf(stderr, "cannot load bridge (error %lu)\n", GetLastError()); return 3; }
    BoolFn init = reinterpret_cast<BoolFn>(GetProcAddress(m, "InitializeKDMAPIStream"));
    BoolFn term = reinterpret_cast<BoolFn>(GetProcAddress(m, "TerminateKDMAPIStream"));
    ShortFn send = reinterpret_cast<ShortFn>(GetProcAddress(m, "SendDirectData"));
    if (!init || !term || !send) { std::fprintf(stderr, "bridge exports missing\n"); return 4; }
    if (!init()) { std::fprintf(stderr, "InitializeKDMAPIStream failed\n"); return 5; }
    std::printf("connected\n"); std::fflush(stdout);
    if (note) { send(0x007F3C90); Sleep(200); send(0x00003C80); }
    Sleep(static_cast<DWORD>(idle) * 1000);
    term();
    std::printf("closed after %d s idle\n", idle);
    return 0;
}
