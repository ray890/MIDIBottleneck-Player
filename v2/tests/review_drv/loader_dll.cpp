// A DLL that plays a note while Windows is loading it (inside DllMain, under Windows' loader lock), as some programs' plug-ins do.
// The address of the driver's modMessage comes in the environment variable MBREVDRV_MOD (review_drv_tests sets it for itself).
#include <windows.h>
#include <mmsystem.h>
#include <mmddk.h>
#include <stdlib.h>

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    typedef DWORD (APIENTRY* ModFn)(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);
    char text[32];
    if (!GetEnvironmentVariableA("MBREVDRV_MOD", text, sizeof text)) return FALSE;
    ModFn mod = reinterpret_cast<ModFn>(static_cast<ULONG_PTR>(_strtoui64(text, nullptr, 16)));
    MIDIOPENDESC desc = {};
    DWORD_PTR o = 0;
    if (mod(0, MODM_OPEN, reinterpret_cast<DWORD_PTR>(&o), reinterpret_cast<DWORD_PTR>(&desc), CALLBACK_NULL) != MMSYSERR_NOERROR) return FALSE;
    mod(0, MODM_DATA, o, 0x00644D9F, 0);   // channel 16, key 77
    return mod(0, MODM_CLOSE, o, 0, 0) == MMSYSERR_NOERROR;
}
