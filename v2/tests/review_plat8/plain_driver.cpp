// A made-up MIDI driver without any device: it answers every start-up message with yes. Only loaded by small_faults_test.
#include <windows.h>
#ifdef _M_IX86
#pragma comment(linker, "/export:modMessage=_modMessage@20")
#pragma comment(linker, "/export:DriverProc=_DriverProc@20")
#else
#pragma comment(linker, "/export:modMessage")
#pragma comment(linker, "/export:DriverProc")
#endif
extern "C" DWORD __stdcall modMessage(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR) { return 0; }
extern "C" LRESULT __stdcall DriverProc(DWORD_PTR, HANDLE, UINT, LPARAM, LPARAM) { return 1; }
