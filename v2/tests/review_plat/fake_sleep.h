// Forced into the build of win32_timing.cpp only: the calls that show a sleep go to the made-up PC in sleep_during_song.cpp.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
BOOL WINAPI fake_QueryPerformanceCounter(LARGE_INTEGER* value);
FARPROC WINAPI fake_GetProcAddress(HMODULE module, LPCSTR name);
DWORD WINAPI fake_WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL all, DWORD milliseconds);
#define QueryPerformanceCounter fake_QueryPerformanceCounter
#define GetProcAddress fake_GetProcAddress
#define WaitForMultipleObjects fake_WaitForMultipleObjects
