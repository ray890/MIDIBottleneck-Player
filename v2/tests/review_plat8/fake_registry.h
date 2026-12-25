// Forced into the build of midi_driver_discovery.cpp only: the list of MIDI drivers is made up in small_faults_test.cpp.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
LONG WINAPI fake_RegEnumValueW(HKEY key, DWORD index, LPWSTR name, LPDWORD nameLength, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD dataLength);
#define RegEnumValueW fake_RegEnumValueW
