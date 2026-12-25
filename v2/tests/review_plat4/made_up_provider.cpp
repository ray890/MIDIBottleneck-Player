// A made-up KDMAPI provider: makes no sound; says in the program's environment when it is unloaded while the program runs.
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID ending)
{
    if (reason == DLL_PROCESS_DETACH && ending == nullptr) SetEnvironmentVariableW(L"MIDIBN_PROVIDER_UNLOADED", L"1");
    return TRUE;
}
extern "C" int WINAPI IsKDMAPIAvailable() { return 1; }
extern "C" int WINAPI InitializeKDMAPIStream() { return 1; }
extern "C" int WINAPI TerminateKDMAPIStream() { return 1; }
extern "C" void WINAPI ResetKDMAPIStream() {}
extern "C" void WINAPI SendDirectData(unsigned long) {}
