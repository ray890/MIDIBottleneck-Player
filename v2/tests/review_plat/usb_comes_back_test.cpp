// the private Direct USB (WinUSB) output after its device was unplugged and plugged in again. The device is made up:
// no USB device is looked for or opened.     exit 0 = pass, 1 = fail
#include "fake_winusb.h"
#include "winusb_midi_output.h"

#include <cstdio>

static uintptr_t g_live = 0;      // the handle that works
static int g_opens = 0, g_closes = 0, g_writes = 0;
HANDLE WINAPI fake_CreateFileW(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) { ++g_opens; g_live += 16; return reinterpret_cast<HANDLE>(g_live); }
BOOL WINAPI fake_CloseHandle(HANDLE) { ++g_closes; return TRUE; }
BOOL WINAPI fake_Initialize(HANDLE file, PWINUSB_INTERFACE_HANDLE h) { *h = file; return TRUE; }
BOOL WINAPI fake_Free(WINUSB_INTERFACE_HANDLE) { return TRUE; }
BOOL WINAPI fake_GetAssociatedInterface(WINUSB_INTERFACE_HANDLE, UCHAR, PWINUSB_INTERFACE_HANDLE) { return FALSE; }
BOOL WINAPI fake_QueryInterfaceSettings(WINUSB_INTERFACE_HANDLE, UCHAR, PUSB_INTERFACE_DESCRIPTOR d) { d->bInterfaceClass = 1; d->bInterfaceSubClass = 3; d->bNumEndpoints = 1; return TRUE; }
BOOL WINAPI fake_QueryPipe(WINUSB_INTERFACE_HANDLE, UCHAR, UCHAR, PWINUSB_PIPE_INFORMATION p) { p->PipeType = UsbdPipeTypeBulk; p->PipeId = 2; p->MaximumPacketSize = 64; return TRUE; }
BOOL WINAPI fake_SetPipePolicy(WINUSB_INTERFACE_HANDLE, UCHAR, ULONG, ULONG, PVOID) { return TRUE; }
BOOL WINAPI fake_WritePipe(WINUSB_INTERFACE_HANDLE h, UCHAR, PUCHAR, ULONG n, PULONG written, LPOVERLAPPED)
{
    if (reinterpret_cast<uintptr_t>(h) != g_live) { SetLastError(ERROR_BAD_COMMAND); return FALSE; }
    ++g_writes; *written = n; return TRUE;
}
BOOL WINAPI fake_AbortPipe(WINUSB_INTERFACE_HANDLE, UCHAR) { return TRUE; }

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); } }

int main()
{
    midibn::win32::WinUsbMidiOutput out;
    midibn::win32::WinUsbDeviceInfo device;
    device.path = L"made-up";
    out.select(device, 1);
    check(out.open(0).ok() && out.send_short(0x643C90).ok() && g_writes == 1, "usb: the device plays");
    out.reset(); out.panic();
    check(out.open(0).ok() && g_opens == 1, "usb: a healthy device stays open for the next Play");
    g_live += 16;                 // unplugged: the open handle is dead
    check(!out.send_short(0x643C90).ok(), "usb: the unplugged device is reported");
    out.reset(); out.panic();
    const int before = g_writes;
    check(out.open(0).ok() && out.send_short(0x643C90).ok() && g_writes == before + 1, "usb: Play after plugging it in again sounds");
    check(g_opens == 2 && g_closes == 1, "usb: the dead handle was given back");
    std::printf("usb_comes_back_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
