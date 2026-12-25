// (c): keeps Windows' own "the program can't start because X.dll is missing" box from appearing when the player loads a
// third-party DLL (a KDMAPI provider such as OmniMIDI.dll, a MIDI driver from the registry, BASS) that needs a runtime the computer
// does not have (project decision of 12-16: Windows 7 SP1 VM, two boxes saying msvcr120.dll is missing). While one of these objects lives the
// process has SEM_FAILCRITICALERRORS on, so LoadLibrary just fails (and our own message says so); the earlier setting is put back.
// SetErrorMode exists on every Windows from 95 on, so no run-time lookup is needed.
#pragma once
#include <windows.h>

namespace midibn {
namespace platform {

class LoaderErrorBoxOff {
public:
    LoaderErrorBoxOff() : previous_(SetErrorMode(SEM_FAILCRITICALERRORS)) { SetErrorMode(previous_ | SEM_FAILCRITICALERRORS); }
    ~LoaderErrorBoxOff() { SetErrorMode(previous_); }
    LoaderErrorBoxOff(const LoaderErrorBoxOff&) = delete;
    LoaderErrorBoxOff& operator=(const LoaderErrorBoxOff&) = delete;
private:
    UINT previous_;
};

} // namespace platform
} // namespace midibn
