// a stand-in for a program that sends one GS reset in two buffers to the running Synth app (no note, so nothing sounds):
//   synth_send_parts.exe <process id of the Synth app it may talk to>        exit 0 = sent, 2 = not run
// It stops when the copy named does not run or another MIDIBottleneckSynth.exe runs too, so it never reaches the user's own Synth.
// finished_app_parts.ps1 beside this file starts the app and reads its figures.
#include "mbsynth_client.h"

#include <tlhelp32.h>
#include <cstdio>
#include <cstdlib>

int wmain(int argc, wchar_t** argv)
{
    using namespace mbsynth;
    const DWORD want = argc > 1 ? static_cast<DWORD>(_wtoi(argv[1])) : 0;
    if (!want) { std::printf("NOT RUN: name the Synth app's process id\n"); return 2; }
    int copies = 0; bool found = false;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e = { sizeof e };
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
        if (_wcsicmp(e.szExeFile, L"MIDIBottleneckSynth.exe") == 0) { ++copies; found = found || e.th32ProcessID == want; }
    CloseHandle(snap);
    if (!found || copies != 1) { std::printf("NOT RUN: %d copies of the Synth run, the one named %s\n", copies, found ? "is among them" : "is not"); return 2; }
    Connection c(kDefaultPrefix);
    bool on = false;
    for (int i = 0; i < 100 && !(on = c.connect()); ++i) Sleep(100);
    if (!on) { std::printf("NOT RUN: not connected\n"); return 2; }
    const uint8_t gs[] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    const bool a = c.producer.send_sysex(gs, 6, qpc_now(), false) == kOk;
    Sleep(300);   // several rounds of the app's reader between the two
    const bool b = c.producer.send_sysex(gs + 6, 5, qpc_now(), false) == kOk;
    Sleep(500);
    c.disconnect();
    std::printf("%s\n", a && b ? "sent" : "NOT RUN: refused");
    return a && b ? 0 : 2;
}
