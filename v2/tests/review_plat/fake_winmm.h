// Forced into the build of winmm_midi_output.cpp only: its Windows MIDI calls go to the made-up device in driver_gives_back_test.cpp.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
MMRESULT WINAPI fake_midiOutOpen(LPHMIDIOUT handle, UINT device, DWORD_PTR callback, DWORD_PTR instance, DWORD flags);
MMRESULT WINAPI fake_midiOutClose(HMIDIOUT handle);
MMRESULT WINAPI fake_midiOutReset(HMIDIOUT handle);
MMRESULT WINAPI fake_midiOutShortMsg(HMIDIOUT handle, DWORD message);
MMRESULT WINAPI fake_midiOutLongMsg(HMIDIOUT handle, LPMIDIHDR header, UINT size);
MMRESULT WINAPI fake_midiOutPrepareHeader(HMIDIOUT handle, LPMIDIHDR header, UINT size);
MMRESULT WINAPI fake_midiOutUnprepareHeader(HMIDIOUT handle, LPMIDIHDR header, UINT size);
UINT WINAPI fake_midiOutGetNumDevs(void);
MMRESULT WINAPI fake_midiOutGetDevCapsW(UINT_PTR device, LPMIDIOUTCAPSW caps, UINT size);
#define midiOutOpen fake_midiOutOpen
#define midiOutClose fake_midiOutClose
#define midiOutReset fake_midiOutReset
#define midiOutShortMsg fake_midiOutShortMsg
#define midiOutLongMsg fake_midiOutLongMsg
#define midiOutPrepareHeader fake_midiOutPrepareHeader
#define midiOutUnprepareHeader fake_midiOutUnprepareHeader
#define midiOutGetNumDevs fake_midiOutGetNumDevs
#undef midiOutGetDevCapsW
#define midiOutGetDevCapsW fake_midiOutGetDevCapsW
