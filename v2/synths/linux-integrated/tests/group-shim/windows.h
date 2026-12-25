// the few Windows calls of fm_group_test.cpp (see fm_win_output.h in this folder), written with the C++ library, for the
// Linux build of that test only. Not a general replacement: only what the test uses (its "bench" measurement and one wait loop).
#pragma once
#include <chrono>
#include <thread>

inline void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct LARGE_INTEGER { long long QuadPart; };
inline int QueryPerformanceFrequency(LARGE_INTEGER* f) { f->QuadPart = 1000000000LL; return 1; }
inline int QueryPerformanceCounter(LARGE_INTEGER* c)
{
    c->QuadPart = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return 1;
}

// The bench's sound thread asks for a high priority on Windows; here it keeps the usual one (no system setting is touched).
const int THREAD_PRIORITY_TIME_CRITICAL = 15;
inline int GetCurrentThread() { return 0; }
inline int SetThreadPriority(int, int) { return 1; }

// The bench's sound-thread time: not read here; returning 0 leaves the test's own figure at 0 (the lead, 12:03 AM 12-11).
struct FILETIME { unsigned long dwLowDateTime; unsigned long dwHighDateTime; };
template <typename H> inline int GetThreadTimes(H, FILETIME*, FILETIME*, FILETIME*, FILETIME*) { return 0; }
