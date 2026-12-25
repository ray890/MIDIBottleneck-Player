// the synths' settings file (synth.ini) is read, changed and written back at each small change; when it could not be
// read, only that one change was left in it. Usage: review_core18_ini_tests <folder for its own file>   (Windows)
#include "synth_midi_output.h"

#include <windows.h>

#include <cstdio>
#include <string>

using midibn::synths::IniFile;

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("ERROR: NOT RUN, no folder given\n"); return 2; }
    const std::string folder = argv[1];
    const std::wstring path = std::wstring(folder.begin(), folder.end()) + L"\\review18-synth.ini";
    int checks = 0, failures = 0;
    auto check = [&](bool ok, const char* what) { ++checks; if (!ok) { ++failures; std::printf("FAIL %s\n", what); } };
    DeleteFileW(path.c_str());
    IniFile first;
    check(!first.load(path), "no file yet: nothing read");
    first.set("bank", "mine");
    if (!first.save(path)) { std::printf("ERROR: NOT RUN, cannot write into the folder\n"); return 2; }
    check(true, "no file yet: it is made");
    // Held by another program (a backup, a virus scanner) just while it is read.
    HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (held == INVALID_HANDLE_VALUE) { std::printf("ERROR: NOT RUN, cannot hold the file\n"); return 2; }
    IniFile change;
    check(!change.load(path), "held: not read");
    CloseHandle(held);
    change.set_int("window_x", 5);
    const bool saved = change.save(path);
    IniFile after;
    after.load(path);
    check(after.get("bank") == "mine", "held: the user's settings are still in the file");
    check(!saved, "held: the caller is told that nothing was saved");
    check(change.load(path), "readable again: read");
    change.set_int("window_x", 5);
    check(change.save(path) && after.load(path) && after.get("bank") == "mine" && after.get("window_x") == "5", "readable again: the change is added");
    DeleteFileW(path.c_str());
    std::printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "PASSED", checks, failures);
    return failures ? 1 : 0;
}
