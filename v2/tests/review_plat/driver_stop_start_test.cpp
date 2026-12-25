// one thread stops a MIDI driver while another asks for the same driver. Uses the made-up slow_driver.dll.
// Run: driver_stop_start_test.exe <folder of slow_driver.dll>      exit 0 = pass, 1 = fail, 2 = could not run
#include "midi_driver_discovery.h"

#include <windows.h>

#include <cstdio>
#include <memory>
#include <string>
#include <thread>

using namespace midibn::win32;

static int g_failures = 0;
static void check(bool ok, const char* what)
{
    if (!ok) ++g_failures;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
}

static DriverEntry entry_for(const std::wstring& folder, const wchar_t* file)
{
    DriverEntry e;
    e.kind = DriverEntryKind::UserModeDriver;
    e.file_exists = true;
    e.name = L"midi9";
    e.file_name = file;
    e.path = folder + L"\\" + file;
    return e;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) { std::printf("COULD NOT RUN: name the folder of slow_driver.dll\n"); return 2; }
    wchar_t folder[1024];
    if (GetFullPathNameW(argv[1], 1024, folder, nullptr) == 0) return 2;
    const DriverEntry slow = entry_for(folder, L"slow_driver.dll"), hang = entry_for(folder, L"hang_driver.dll");
    if (!CopyFileW(slow.path.c_str(), hang.path.c_str(), FALSE)) { std::printf("COULD NOT RUN: no slow_driver.dll there\n"); return 2; }
    HANDLE closing = CreateEventW(nullptr, FALSE, FALSE, L"Local\\midibn_review_driver_closing");
    std::string error;

    std::shared_ptr<MidiDriverModule> first = MidiDriverModule::acquire(slow, error);
    if (!first || closing == nullptr) { std::printf("COULD NOT RUN: %s\n", error.c_str()); return 2; }
    check(!first->borrowed() && first->mod_message()(0, 0, 0, 0, 0) == 1, "the first user starts the driver");
    std::thread stopper([&] { first.reset(); });
    if (WaitForSingleObject(closing, 5000) != WAIT_OBJECT_0) { std::printf("COULD NOT RUN: the driver was not closed\n"); std::fflush(stdout); ExitProcess(2); }
    std::shared_ptr<MidiDriverModule> second = MidiDriverModule::acquire(slow, error);   // while the close runs
    stopper.join();
    check(second != nullptr, "a second user gets the driver");
    check(second && !second->borrowed(), "... started for it, not taken for one Windows started");
    check(second && second->mod_message()(0, 0, 0, 0, 0) == 1, "... and it is still started when the first user's stop is over");

    // A driver whose close hangs: others are not held up, and asking for it again ends with a reason.
    std::shared_ptr<MidiDriverModule> stuck = MidiDriverModule::acquire(hang, error);
    if (!stuck) { std::printf("COULD NOT RUN: %s\n", error.c_str()); return 2; }
    ResetEvent(closing);
    std::thread hanging([&] { stuck.reset(); });
    WaitForSingleObject(closing, 5000);
    DWORD start = GetTickCount();
    std::shared_ptr<MidiDriverModule> other = MidiDriverModule::acquire(slow, error);
    check(other == second && GetTickCount() - start < 1500, "another driver is available at once while one hangs in its close");
    start = GetTickCount();
    error.clear();
    std::shared_ptr<MidiDriverModule> again = MidiDriverModule::acquire(hang, error);
    const DWORD took = GetTickCount() - start;
    std::printf("     (%lu ms, \"%s\")\n", took, error.c_str());
    check(!again && error.find("still closing") != std::string::npos && took < 5000, "the hanging driver is refused with a reason, in limited time");
    hanging.join();
    again.reset();
    again = MidiDriverModule::acquire(hang, error);
    check(again && !again->borrowed() && again->mod_message()(0, 0, 0, 0, 0) == 1, "once its close has ended it starts again");
    again.reset();
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
