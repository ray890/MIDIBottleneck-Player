// force-included (/FI) into the Windows build of v2/platform/android/synth/tests/synth_tests.cpp (target midibn-synth-tests,
// tests only, never in the player): the POSIX calls those tests use, on top of shim/unistd.h. pread works here (the shim's always fails), because the
// tests load sound banks from a file descriptor; dls_bank.cpp is compiled again in the test target with this header.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <stdio.h>
#include "unistd.h"
static __inline ssize_t midibn_test_pread(int fd, void* buf, size_t n, off_t off)
{
    __int64 back;
    int got;
    if (GetFileType((HANDLE)_get_osfhandle(fd)) != FILE_TYPE_DISK) { errno = ESPIPE; return -1; }   // a pipe cannot seek, as with POSIX pread (Windows' _lseeki64 does not report it)
    back = _telli64(fd);
    if (back < 0 || _lseeki64(fd, off, SEEK_SET) < 0) return -1;
    got = _read(fd, buf, (unsigned)n);
    _lseeki64(fd, back, SEEK_SET);
    return got;
}
#define pread midibn_test_pread
static __inline off_t midibn_test_lseek(int fd, off_t off, int from)   // Windows' _lseek succeeds on a pipe; POSIX lseek fails
{
    if (GetFileType((HANDLE)_get_osfhandle(fd)) != FILE_TYPE_DISK) { errno = ESPIPE; return -1; }
    return _lseek(fd, off, from);
}
#define lseek midibn_test_lseek
#define fileno _fileno
#define close _close
static __inline int midibn_test_pipe(int* p) { return _pipe(p, 4096, _O_BINARY); }
#define pipe midibn_test_pipe
static __inline int usleep(unsigned us) { Sleep((us + 999) / 1000); return 0; }
