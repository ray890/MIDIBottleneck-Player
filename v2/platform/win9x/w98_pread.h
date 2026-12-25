// Sonivox step S2: dls_bank.cpp (the phone player's sound-bank reader) calls pread(), which MinGW's unistd.h lacks. The Windows builds
// get it from synths/win-integrated/shim/unistd.h as a stub that fails (ENOSYS: the Windows player loads banks another way); the 98
// build uses the same stub, force-included for that one file only (build-port-b-i586.sh), so its behaviour matches Windows exactly.
#pragma once
#include <errno.h>
#include <stddef.h>
#include <sys/types.h>
#include <unistd.h>
static inline ssize_t pread(int fd, void* buf, size_t n, off_t off) { (void)fd; (void)buf; (void)n; (void)off; errno = ENOSYS; return -1; }
