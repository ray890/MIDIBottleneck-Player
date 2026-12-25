// Stand-in for dlfcn.h: the test hands out its own AAudio functions by name (see aaudio_reopen_test.cpp).
#pragma once
#include <time.h>
enum { RTLD_NOW = 2, RTLD_LOCAL = 0 };
void* dlopen(const char* name, int flags);
void* dlsym(void* lib, const char* name);
#ifdef _WIN32
typedef int clockid_t;
enum { CLOCK_MONOTONIC = 1 };
inline int clock_gettime(clockid_t, timespec* t) { return timespec_get(t, TIME_UTC) ? 0 : -1; }
#endif
