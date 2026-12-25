// Stand-in for the POSIX <unistd.h> so the Android synth sources (dls_bank.cpp, sonivox_synth.cpp, Sonivox' eas_hostmm.c) compile
// unchanged with MSVC. Only what they name is provided. pread (used by DlsBank::load_fd, which this build never calls: it loads
// banks from memory with load_memory) always fails.
#pragma once
#ifdef _WIN32
#include <errno.h>
#include <io.h>
#include <stddef.h>
#include <sys/types.h>
#ifndef _SSIZE_T_DEFINED
#define _SSIZE_T_DEFINED
typedef intptr_t ssize_t;
#endif
static __inline ssize_t pread(int fd, void* buf, size_t n, off_t off) { (void)fd; (void)buf; (void)n; (void)off; errno = ENOSYS; return -1; }
#endif
