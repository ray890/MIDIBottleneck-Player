// Stand-in for bass.dll and bassmidi.dll (bass_load_box_test.cpp): notes the process's error mode, then refuses to load. No BASS code.
#include <windows.h>
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    const UINT mode = SetErrorMode(0);
    SetErrorMode(mode);
    const wchar_t digit[2] = { static_cast<wchar_t>(L'0' + (mode & 7)), 0 };
    SetEnvironmentVariableW(L"REVIEW_ERROR_MODE", digit);
    return FALSE;
}
