// A made-up MIDI driver file: it says whether it is started, and its close takes a while. Copied under a name with
// "hang" in it, the close takes 6 seconds. It opens no device.
#include <windows.h>
#include <wchar.h>

static volatile LONG g_started = 0;

static DWORD close_milliseconds()
{
    HMODULE self = nullptr;
    wchar_t path[1024] = L"";
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(const_cast<LONG*>(&g_started)), &self);
    GetModuleFileNameW(self, path, 1023);
    return wcsstr(path, L"hang") != nullptr ? 6000 : 700;
}

extern "C" LRESULT WINAPI DriverProc(DWORD_PTR, HANDLE, UINT message, LPARAM, LPARAM)
{
    if (message == 3) InterlockedExchange(&g_started, 1);   // DRV_OPEN
    if (message == 4) {                                     // DRV_CLOSE
        HANDLE closing = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Local\\midibn_review_driver_closing");
        if (closing != nullptr) { SetEvent(closing); CloseHandle(closing); }
        Sleep(close_milliseconds());
        InterlockedExchange(&g_started, 0);
    }
    return 1;
}

// Every message answers 1 while the driver is started, 0 when it is not.
extern "C" DWORD WINAPI modMessage(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR) { return static_cast<DWORD>(g_started); }
