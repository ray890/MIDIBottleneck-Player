// Windows 11 slows down a program whose window is minimised or covered (slower processor cores, a coarser timer). While a
// song plays the player asks it not to; when no song plays the choice goes back to Windows. This concerns the player's own process only: no
// power plan and no setting of the PC is changed. Before Windows 11 nothing is asked.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace midibn {
namespace win32 {

class MinimisedSpeed {
public:
    // PROCESS_POWER_THROTTLING_STATE, spelled out: older SDKs (the Windows XP build) do not have it.
    struct State { ULONG version, control, state; };
    typedef BOOL(WINAPI* Ask)(HANDLE process, int kind, void* data, DWORD size);
    static const int kProcessPowerThrottling = 4;
    static const ULONG kExecutionSpeed = 1, kIgnoreTimerResolution = 4;
    static const DWORD kWindows11 = 22000;   // its first build number

    MinimisedSpeed() : ask_(find_ask()) {}
    MinimisedSpeed(DWORD build, Ask ask) : ask_(build >= kWindows11 ? ask : nullptr) {}   // tests

    // Called at every look at the player's state; Windows is asked only when it changes.
    void song_plays(bool plays)
    {
        if (plays == plays_) return;
        plays_ = plays;
        if (!ask_) return;
        // control: what the program decides itself; state 0: not slowed. Nothing in control: Windows decides again.
        State s = { 1, plays ? kExecutionSpeed | kIgnoreTimerResolution : 0, 0 };
        ask_(GetCurrentProcess(), kProcessPowerThrottling, &s, sizeof(s));   // a refusal changes nothing for the user
    }

private:
    static Ask find_ask()
    {
        struct Version { ULONG size, major, minor, build, platform; WCHAR pack[128]; };
        typedef LONG(WINAPI* GetVersionFn)(Version*);
        const HMODULE ntdll = GetModuleHandleA("ntdll.dll"), kernel = GetModuleHandleA("kernel32.dll");
        const GetVersionFn get = ntdll ? reinterpret_cast<GetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion"))) : nullptr;
        Version v = {};
        v.size = sizeof(v);
        if (!get || !kernel || get(&v) != 0 || v.major < 10 || v.build < kWindows11) return nullptr;
        return reinterpret_cast<Ask>(reinterpret_cast<void*>(GetProcAddress(kernel, "SetProcessInformation")));
    }
    Ask ask_;
    bool plays_ = false;
};

} // namespace win32
} // namespace midibn
