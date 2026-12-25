// Forced into the build of winusb_midi_output.cpp only: its WinUSB calls go to the made-up device in usb_comes_back_test.cpp.
#pragma once
#include <windows.h>
#include <winusb.h>
HANDLE WINAPI fake_CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD how, DWORD flags, HANDLE other);
BOOL WINAPI fake_CloseHandle(HANDLE handle);
BOOL WINAPI fake_Initialize(HANDLE file, PWINUSB_INTERFACE_HANDLE handle);
BOOL WINAPI fake_Free(WINUSB_INTERFACE_HANDLE handle);
BOOL WINAPI fake_GetAssociatedInterface(WINUSB_INTERFACE_HANDLE handle, UCHAR index, PWINUSB_INTERFACE_HANDLE other);
BOOL WINAPI fake_QueryInterfaceSettings(WINUSB_INTERFACE_HANDLE handle, UCHAR setting, PUSB_INTERFACE_DESCRIPTOR descriptor);
BOOL WINAPI fake_QueryPipe(WINUSB_INTERFACE_HANDLE handle, UCHAR setting, UCHAR index, PWINUSB_PIPE_INFORMATION pipe);
BOOL WINAPI fake_SetPipePolicy(WINUSB_INTERFACE_HANDLE handle, UCHAR pipe, ULONG policy, ULONG length, PVOID value);
BOOL WINAPI fake_WritePipe(WINUSB_INTERFACE_HANDLE handle, UCHAR pipe, PUCHAR data, ULONG length, PULONG written, LPOVERLAPPED overlapped);
BOOL WINAPI fake_AbortPipe(WINUSB_INTERFACE_HANDLE handle, UCHAR pipe);
#undef CreateFileW
#define CreateFileW fake_CreateFileW
#define CloseHandle fake_CloseHandle
#define WinUsb_Initialize fake_Initialize
#define WinUsb_Free fake_Free
#define WinUsb_GetAssociatedInterface fake_GetAssociatedInterface
#define WinUsb_QueryInterfaceSettings fake_QueryInterfaceSettings
#define WinUsb_QueryPipe fake_QueryPipe
#define WinUsb_SetPipePolicy fake_SetPipePolicy
#define WinUsb_WritePipe fake_WritePipe
#define WinUsb_AbortPipe fake_AbortPipe
